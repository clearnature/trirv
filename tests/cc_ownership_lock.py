#!/usr/bin/env python3
"""LOCK-OWNERSHIP-01 / 02（M3-3d-1，2026-12-11）：O-1a 登记完整 + O-1b 借用不越界。

## 为什么要有这条锁

`docs/OWNERSHIP.md` 是「手工生命周期标注」——把 Rust 式约束**写下来**。但**登记表本身不会变红**：
文档写了「释放点是 `arena_destroy(f->fx->ext_arena)`」，源码里把这行删掉，文档还是那句话，
测试也还是绿的（只要没有用例恰好跑到 lower 之后读旧负载）。所以真正起作用的不是表，是**对账锁**。

这条锁做两件事，守的是**同一个对象的两面**：

- `O-1a`（`G-MEM-2`）：登记表每一组，源码里都能对上「分配点存在 / 释放点存在（或显式登记进程级不释放）/
  至少一个使用路径」。缺一即红。
- `O-1b`（`G-MEM-3`）：借用纪律的静态形态——标「只读」的入参体内无写；校验器不用记录文本；
  `Token*` 不进静态变量 / 不新增持有结构体；头文件不暴露全局可写裸指针。外加「动态兜底设施还在」。

**它不检查什么**（防高估）：跨函数别名、堆对象生命周期长短、泄漏。见 `arch/memory-safety-model.md` §三。

## 判据口径（两条不许违反）

1. **按形态锚定，不按行号**。`OWNERSHIP.md` 里的行号是快照口径（「行号取自 <sha>」），源码一动就漂；
   锁若核行号，每次改码都要先改文档，红就成了噪音。锁核**形态**（`arena_destroy(f->fx->ext_arena)` 这类
   只此一处的表达式），行号只做人读参考。
2. **条数必须独立重算**（I-13 教训）：文档有几组、锁就核几组，并且**双向**核——文档多一组而锁没跟上 → 红
   （`A0`）；锁多一组而文档没有 → 红。只核一个方向等于「加组不影响绿」，那是假绿。
3. **使用路径计数 ≥2**：`≥1` 会被「只有定义、没有调用点」蒙混过关（函数写完没人调，等于死代码）。
   定义 + 至少一处调用 = 2。

## 测试手法

纯静态：读 `cc/cc.c` / `cc/*.h` / `docs/OWNERSHIP.md` 源码本体，不复制第二份表。
`--red` 用内存变异（改字符串副本）证明每条判据真能报出——**不落盘、不构建**，几秒跑完。
"""
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")
DOC_SRC = os.path.join(ROOT, "docs", "OWNERSHIP.md")
HDRS = [os.path.join(ROOT, "cc", "type.h"), os.path.join(ROOT, "cc", "arena.h")]

ok = 0
bad = 0


def check(name, cond, detail=""):
    global ok, bad
    if cond:
        ok += 1
    else:
        bad += 1
        print("  FAIL %s%s" % (name, ("  <<< " + str(detail)[-260:]) if detail else ""))


# ---------------------------------------------------------------- 登记表对账数据
# 每组核四样：alloc（分配点形态）/ free_pat + free_policy（释放点）/ calls（使用路径，计数 ≥2）
# free_policy：must=必须命中；never=必须 0 命中（进程级不释放）；debt=0 命中且文档写明「从未被调用」
GROUPS = [
    dict(id="1", title="持久池（SYM.EXT_POOL / CX.perm）", kind="pool",
         alloc=[r"SYM\.EXT_POOL"],
         free_policy="never", free_pat=r"arena_destroy\s*\(\s*&?\s*SYM\.EXT_POOL",
         calls=[r"\bext_alloc\b"]),
    dict(id="2", title="函数体池（NodeFuncExt.ext_arena）", kind="pool",
         alloc=[r"ext_arena\s*=\s*a\b"],
         free_policy="must",
         free_pat=r"arena_destroy\s*\(\s*f->fx->ext_arena\s*\)\s*;\s*free\s*\(\s*f->fx->ext_arena\s*\)",
         calls=[r"\bext_alloc\b"]),
    dict(id="3", title="静态局部初值池（SYM.GINIT_POOL）", kind="pool",
         alloc=[r"arena_init\s*\(\s*&SYM\.GINIT_POOL"],
         free_policy="never", free_pat=r"arena_destroy\s*\(\s*&?\s*SYM\.GINIT_POOL",
         calls=[r"SYM\.GINIT_POOL"]),
    dict(id="4", title="Node 结构本体（含子数组）", kind="pool",
         alloc=[r"calloc\(1,sizeof\(Node\)\)"],
         free_policy="must", free_pat=r"free\(n->lx->items\)",
         calls=[r"\bast_release_flush\b"]),
    dict(id="5", title="记录块（RecBlock.recs）", kind="pool",
         alloc=[r"\brec_block_end_keep\b"],
         free_policy="must", free_pat=r"free\(CG\.(?:F)?BLOCKS\[b\]\.recs\)",
         calls=[r"\brec_block_end_keep\b"]),
    dict(id="6", title="字符串池（CG.RAW_TXT）", kind="pool",
         alloc=[r"CG\.RAW_TXT\[CG\.NRAW\]\s*=\s*strdup"],
         free_policy="must", free_pat=r"free\(CG\.RAW_TXT\[i\]\)",
         calls=[r"CG\.RAW_TXT"]),
    dict(id="7", title="词法 token 段表（LEX.SEG[]）", kind="pool",
         alloc=[r"LEX\.SEG\[s\]\.tok=malloc"],
         free_policy="must", free_pat=r"\btok_release\b",
         calls=[r"\btok_at\b"]),
    dict(id="8", title="类型对象与 TypeCtx（CX.types）", kind="debt",
         alloc=[r"\btype_ctx_new\b"],
         free_policy="debt", free_pat=r"\btype_ctx_free\b",
         calls=[r"CX\.types"]),
    dict(id="9", title="定长表", kind="pool",
         alloc=[r"\bALND\b"],
         free_policy="never", free_pat=r"free\s*\(\s*ALND\b",
         calls=[r"\bALND\b"]),
    dict(id="10", title="叶子视图", kind="view",
         alloc=[],
         free_policy="never", free_pat=r"free\s*\(\s*\w*leaf\w*\s*\)",
         calls=[r"\bagg_leaf\b"]),
    dict(id="11", title="HIR 校验器入参", kind="view",
         alloc=[],
         free_policy="never", free_pat=r"free\s*\(\s*(?:obj|blk|o)\s*\)",
         calls=[r"\bhir_verify_stage\b"]),
]

# 只读入参清单（O-1b）：hir_* 函数里 `const T *name` 形式的入参。
# 集合必须与实际扫到的**完全相等**——新增只读入参要登记（否则「新写的函数漏检」），
# 少一个也要红（否则正则失效会静默变成「扫了 0 个 = 全绿」）。
READONLY_PARAMS = {
    "hir_l2_report:why",
    "hir_l2_frame:blk",
    "hir_ptr_in_blocks:o",
    "hir_verify_stage:obj",
    "hir_cmp_op:op",          # M3-06c：双轨比较算子名（只读字符串入参）
    "hir_expr_mentions:name", # F3-a-3：赋值左值名（只读字符串入参）
    "hir_self_update_ok:name", # F3-a-3：自更新左值名（只读字符串入参）
    # 层 3（M3-3d-2）新增的三个只读入参。这一笔**当场被自己的锁抓了一次**——
    # 「新增只读入参要登记」这条判据不是装饰：集合不等就红，逼着人表态「它到底只读还是可写」。
    "hir_l3_width:d",
    "hir_l3_report:what",
    "hir_l3_scan_block:blk",
    # W2.2-S10 新增两个查表助手（只读 name 入参；随全量门禁补登记）
    "hir_fn_defined:name",
    "hir_via_var_ok:name",
    # W2.2-S24 新增两个 va_list 准入谓词（只读 name 入参；随全量门禁补登记）
    "hir_va_state_ok:name",
    "hir_vaarg_ok:name",
}

# 允许带 `Token *` 成员的结构体白名单：段表是**所有者**（段级 malloc/free），不是借用者。
TOKEN_HOLDER_WHITELIST = {"TokSeg"}

NON_FUNC = {"if", "for", "while", "switch", "return", "sizeof", "do", "else"}


def func_slices(txt):
    """切出 (name, header, body)。body 含花括号，用配对计数取，避免正则跨函数。"""
    out = []
    pat = re.compile(r"^(?:static\s+)?[A-Za-z_][\w\s\*]*?\b(\w+)\s*\([^;{]*?\)\s*\{", re.M)
    for m in pat.finditer(txt):
        name = m.group(1)
        if name in NON_FUNC:
            continue
        j = txt.index("{", m.end() - 1)
        d = 0
        k = j
        while k < len(txt):
            c = txt[k]
            if c == "{":
                d += 1
            elif c == "}":
                d -= 1
                if d == 0:
                    break
            k += 1
        out.append((name, txt[m.start():j], txt[j:k + 1]))
    return out


def parse_doc(doc):
    """返回 (组 id 列表, {id: 节正文})。"""
    ids = []
    body = {}
    cur = None
    buf = []
    for line in doc.split("\n"):
        m = re.match(r"^### (\d+)\.\s+(.+)$", line)
        if m:
            if cur:
                body[cur] = "\n".join(buf)
            cur = m.group(1)
            ids.append(cur)
            buf = [line]
        elif cur is not None:
            if re.match(r"^## ", line):
                body[cur] = "\n".join(buf)
                cur = None
                buf = []
            else:
                buf.append(line)
    if cur:
        body[cur] = "\n".join(buf)
    return ids, body


# ---------------------------------------------------------------- O-1a
def o1a_report(cc, doc):
    """对账，返回问题列表（空 = 全绿）。纯函数，供 --red 复用。"""
    probs = []
    ids, body = parse_doc(doc)
    want = [g["id"] for g in GROUPS]
    if ids != want:
        probs.append("A0 文档分组 %s 与锁表 %s 不一致（双向核对）" % (ids, want))
    for g in GROUPS:
        gid = g["id"]
        if gid not in body:
            probs.append("A0 文档缺第 %s 组「%s」" % (gid, g["title"]))
            continue
        sec = body[gid]
        for col in ("所有者", "借用者", "生命周期", "违反检测"):
            if col not in sec:
                probs.append("A1 第 %s 组缺「%s」栏" % (gid, col))
        if g["kind"] == "pool":
            for p in g["alloc"]:
                n = len(re.findall(p, cc))
                if n < 1:
                    probs.append("A2 第 %s 组分配点不存在（/%s/ 命中 %d）" % (gid, p, n))
        fp = g["free_pat"]
        nf = len(re.findall(fp, cc))
        if g["free_policy"] == "must" and nf < 1:
            probs.append("A3 第 %s 组释放点不存在（/%s/ 命中 %d）" % (gid, fp, nf))
        if g["free_policy"] in ("never", "debt") and nf != 0:
            probs.append("A3 第 %s 组登记为不释放却出现释放形态（命中 %d）" % (gid, nf))
        if g["free_policy"] == "debt" and "从未被调用" not in sec:
            probs.append("A3 第 %s 组是欠账，文档必须写明「从未被调用」" % gid)
        for p in g["calls"]:
            n = len(re.findall(p, cc))
            if n < 2:
                probs.append("A4 第 %s 组使用路径不足（/%s/ 命中 %d，要求 ≥2：定义 + 至少一处调用）"
                             % (gid, p, n))
    return probs


# ---------------------------------------------------------------- O-1b
def readonly_params(cc):
    """扫 hir_* 函数的 `const T *name` 入参，返回 [(函数, 入参名)]。"""
    got = []
    for name, hdr, _b in func_slices(cc):
        if not name.startswith("hir_"):
            continue
        got += [(name, pname) for _t, pname in
                re.findall(r"const\s+([A-Za-z_]\w*)\s*\*\s*(\w+)\s*[,)]", hdr)]
    return got


WRITE_FORMS = [
    r"\b%s\s*->\s*\w+\s*(?:\+\+|--|[-+*/%%&|^]?=(?!=))",   # obj->f = / += / ++（排除 ==）
    r"(?:\+\+|--)\s*%s\s*->",                              # ++obj->f
    r"\bfree\s*\(\s*%s\s*\)",                              # free(obj)
    r"\bmemset\s*\(\s*%s\b",                               # memset(obj, ...)
    r"\bmemcpy\s*\(\s*%s\s*,",                             # memcpy(obj, ...)
    r"\(\s*[A-Za-z_]\w*\s*\*\s*\)\s*%s",                   # (T*)obj 去 const 强转
]


def readonly_write_hits(cc):
    """返回 [(函数, 入参, 命中形态)]——体内对 const 入参指向内容做了写。"""
    hits = []
    for name, _hdr, body in func_slices(cc):
        if not name.startswith("hir_"):
            continue
        for pname in [p for _t, p in re.findall(r"const\s+([A-Za-z_]\w*)\s*\*\s*(\w+)\s*[,)]", _hdr)]:
            for wf in WRITE_FORMS:
                pat = wf % re.escape(pname)
                if re.search(pat, body):
                    hits.append((name, pname, pat))
                    break
    return hits


def rec_text_in_verifier(cc):
    """校验器族体内出现 rec_text 调用 = H-4 同族违规（记录文本只生成不解析）。"""
    hits = []
    for name, _hdr, body in func_slices(cc):
        if not name.startswith("hir_verify_"):
            continue
        if re.search(r"\brec_text\s*\(", body):
            hits.append(name)
    return hits


def token_holders(hdrs_text, cc):
    """找带 `Token *name;` 成员的结构体（typedef struct 与非 typedef 两种形态）。"""
    names = []
    for m in re.finditer(r"typedef\s+struct\s*\{([^}]*)\}\s*(\w+)\s*;", cc):
        if re.search(r"\bToken\s*\*\s*\w+\s*;", m.group(1)):
            names.append(m.group(2))
    for m in re.finditer(r"struct\s+(\w+)\s*\{([^}]*)\}\s*;", cc):
        if re.search(r"\bToken\s*\*\s*\w+\s*;", m.group(2)):
            names.append(m.group(1))
    return names


def header_externs(text):
    """头文件里的 extern 声明行。"""
    return [ln.strip() for ln in text.split("\n") if re.match(r"^\s*extern\b", ln)]


def o1b_report(cc, docs_texts, gate_text, runner_text):
    probs = []
    rp = readonly_params(cc)
    got = {"%s:%s" % (f, p) for f, p in rp}
    if got != READONLY_PARAMS:
        probs.append("B1 只读入参集合变了：实际 %s，登记 %s（新增/删除都要改登记）"
                     % (sorted(got), sorted(READONLY_PARAMS)))
    for f, p, wf in readonly_write_hits(cc):
        probs.append("B1 只读入参被写：%s(%s) 命中 /%s/" % (f, p, wf))
    for f in rec_text_in_verifier(cc):
        probs.append("B2 校验器体内调用 rec_text（H-4 同族）：%s" % f)
    # 只禁**变量声明**：`static Token *p;` / `= NULL` / 数组。`static Token *cur(void)` 是返回
    # Token* 的函数（vid 局部借出，本身就是 tok_at 通道），不是缓存——「格式相同 ≠ 语义相同」。
    if re.search(r"\bstatic\s+Token\s*\*\s*\w+\s*[;=\[,]", cc):
        probs.append("B3 出现 static Token* 缓存（段回收后必悬垂）")
    hold = token_holders("", cc)
    if sorted(set(hold)) != sorted(TOKEN_HOLDER_WHITELIST):
        probs.append("B3 带 Token* 成员的结构体 %s 与白名单 %s 不一致（新增即需登记）"
                     % (sorted(set(hold)), sorted(TOKEN_HOLDER_WHITELIST)))
    for m in re.finditer(r"#define\s+TOK_SAVE\w*[^\n]*", cc):
        if "Token" in m.group(0):
            probs.append("B3 TOK_SAVE 宏体含 Token（约定只存 int 下标）：%s" % m.group(0)[:70])
    ext_all = []
    ext_bad = []
    for t in docs_texts:
        for ln in header_externs(t):
            ext_all.append(ln)
            if "*" in ln and "const" not in ln:
                ext_bad.append(ln)
    if not ext_all:
        probs.append("B4 头文件里读不到任何 extern（判据失效即假绿）")
    for ln in ext_bad:
        probs.append("B4 头文件暴露全局可写裸指针：%s" % ln)
    if "-fsanitize=address" not in gate_text:
        probs.append("B5 动态兜底：gate_fast.sh 里找不到 -fsanitize=address")
    if "--san" not in runner_text:
        probs.append("B5 动态兜底：run_all_tests.py 里找不到 --san")
    return probs


def main():
    # SPLIT-CC：词法段已迁到 cc/lex/lex_pp.c，所有权形态按模块清单拼接核对。
    srcs = [CC_SRC, os.path.join(ROOT, "cc", "lex", "lex_pp.c"),
            os.path.join(ROOT, "cc", "fe_c", "fe_c.c")]
    cgdir = os.path.join(ROOT, "cc", "cg")
    if os.path.isdir(cgdir):
        srcs += [os.path.join(cgdir, n) for n in sorted(os.listdir(cgdir)) if n.endswith(".c")]
    drvdir = os.path.join(ROOT, "cc", "driver")
    if os.path.isdir(drvdir):
        srcs += [os.path.join(drvdir, n) for n in sorted(os.listdir(drvdir)) if n.endswith(".c")]
    cc = "\n".join(open(p, encoding="utf-8").read() for p in srcs if os.path.isfile(p))
    doc = open(DOC_SRC, encoding="utf-8").read()
    hdr_texts = [open(p, encoding="utf-8").read() for p in HDRS if os.path.exists(p)]
    gate = open(os.path.join(ROOT, "tools", "gate_fast.sh"), encoding="utf-8").read()
    runner = open(os.path.join(ROOT, "tests", "run_all_tests.py"), encoding="utf-8").read()

    # ---------- A. O-1a 登记对账 ----------
    ids, _body = parse_doc(doc)
    check("A 登记表分 %d 组，与锁表一致（双向）" % len(ids), ids == [g["id"] for g in GROUPS],
          "doc=%s lock=%s" % (ids, [g["id"] for g in GROUPS]))
    a_probs = o1a_report(cc, doc)
    for p in a_probs:
        check(p.split("（")[0], False, p)
    if not a_probs:
        check("A 11 组 × 4 项（分配点 / 释放点 / 释放策略 / 使用路径）全部对上", True)
    for g in GROUPS:
        check("A 第 %s 组「%s」通过" % (g["id"], g["title"]),
              not [p for p in a_probs if p.startswith("A") and p.split(" ")[1] == g["id"]])

    # ---------- B. O-1b 借用纪律 ----------
    rp = readonly_params(cc)
    check("B1 只读入参扫到 %d 个（清单 %d 个）" % (len(rp), len(READONLY_PARAMS)),
          len(rp) == len(READONLY_PARAMS), rp)
    hits = readonly_write_hits(cc)
    check("B1 %d 个只读入参体内无写（命中 %d）" % (len(rp), len(hits)), not hits, hits)
    rt = rec_text_in_verifier(cc)
    check("B2 校验器族（%d 个 hir_verify_*）不调用 rec_text" % len(
        [1 for n, _h, _b in func_slices(cc) if n.startswith("hir_verify_")]), not rt, rt)
    st = re.findall(r"\bstatic\s+Token\s*\*\s*\w+\s*[;=\[,]", cc)
    check("B3 static Token* 缓存变量 0 处", not st, st)
    hold = sorted(set(token_holders("", cc)))
    check("B3 带 Token* 成员的结构体 = %s（白名单 1 个）" % hold,
          hold == sorted(TOKEN_HOLDER_WHITELIST), hold)
    tsm = [m.group(0) for m in re.finditer(r"#define\s+TOK_SAVE\w*[^\n]*", cc) if "Token" in m.group(0)]
    check("B3 TOK_SAVE 宏体只存 int 下标（不含 Token）", not tsm, tsm)
    ext_all = []
    ext_bad = []
    for t in hdr_texts:
        for ln in header_externs(t):
            ext_all.append(ln)
            if "*" in ln and "const" not in ln:
                ext_bad.append(ln)
    check("B4 头文件 extern %d 条，全部带 const（可写裸指针 0 条）" % len(ext_all),
          bool(ext_all) and not ext_bad, ext_bad)
    check("B5 动态兜底设施在：gate_fast.sh 有 -fsanitize=address", "-fsanitize=address" in gate)
    check("B5 动态兜底设施在：run_all_tests.py 有 --san", "--san" in runner)

    # ---------- R. 能红自证（--red）：内存变异，不落盘 ----------
    if "--red" in sys.argv:
        def red(tag, mutated_cc, want_sub, mutated_doc=None, docs=None, gate_t=None):
            md = mutated_doc if mutated_doc is not None else doc
            dcs = docs if docs is not None else hdr_texts
            gt = gate_t if gate_t is not None else gate
            # 变异必须真的落地：replace 没匹配到时「无变异也绿」= 假自证。
            check("R 变异生效：%s" % tag,
                  mutated_cc != cc or md != doc or dcs != hdr_texts or gt != gate)
            probs = o1a_report(mutated_cc, md)
            probs += o1b_report(mutated_cc, dcs, gt, runner)
            hit = [p for p in probs if want_sub in p]
            check("R 红自证：%s 被报出" % tag, bool(hit), probs[:3])

        red("删掉函数池释放点（lower 末不再销毁 ext_arena）",
            cc.replace("arena_destroy(f->fx->ext_arena); free(f->fx->ext_arena);",
                       "free(f->fx->ext_arena);"), "A3 第 2 组")
        red("删掉 RAW_TXT 池释放循环",
            cc.replace("for(int i=0;i<CG.NRAW;i++) free(CG.RAW_TXT[i]);", ""), "A3 第 6 组")
        red("把第 8 组的释放者写成不存在的函数名（欠账登记失真）",
            cc, "A3 第 8 组",
            mutated_doc=doc.replace("**从未被调用**", "已接进 main"))
        red("从登记表删掉第 3 组（文档少一组）",
            cc, "A0 文档分组",
            mutated_doc=doc.replace("### 3. 静态局部初值池（`SYM.GINIT_POOL`）",
                                    "### 30. 静态局部初值池（`SYM.GINIT_POOL`）"))
        red("给只读入参 obj 加一处写（(RecBlock*)obj 去 const 后改字段）",
            cc.replace("    int got=hir_stage_of();",
                       "    ((RecBlock*)obj)->nrec=0;\n    int got=hir_stage_of();"),
            "B1 只读入参被写")
        red("只读入参被 ++ 自增",
            cc.replace("    int got=hir_stage_of();", "    obj->frame++;\n    int got=hir_stage_of();"),
            "B1 只读入参被写")
        red("校验器体内改用 rec_text（H-4 同族）",
            cc.replace("    int got=hir_stage_of();",
                       "    char _b9[8]; rec_text(0,_b9,sizeof _b9);\n    int got=hir_stage_of();"),
            "B2 校验器体内调用 rec_text")
        red("新增 static Token* 缓存变量",
            cc.replace("static Token *tok_at(int i){",
                       "static Token *g_tok;\nstatic Token *tok_at(int i){"),
            "B3 出现 static Token*")
        red("新增一个带 Token* 成员的结构体",
            cc.replace("typedef struct { Token *tok; int cap; int base; } TokSeg;",
                       "typedef struct { Token *tok; int cap; int base; } TokSeg;\n"
                       "typedef struct { Token *keep; } TokBorrow;"),
            "B3 带 Token* 成员的结构体")
        red("头文件暴露全局可写裸指针",
            cc, "B4 头文件暴露全局可写裸指针",
            docs=[t + "\nextern Type *g_cur_type;\n" for t in hdr_texts])
        red("动态兜底被摘（gate 里删掉 address sanitizer）",
            cc, "B5 动态兜底", gate_t=gate.replace("-fsanitize=address", "-fsanitize=undefined"))

    print("OWNERSHIP_LOCK %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
