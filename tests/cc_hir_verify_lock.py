#!/usr/bin/env python3
"""A14 + A12（2026-12-11）：HIR 变更后验证的契约锁（G-M3-5a/5b/5c）+ 层 1 自检。

## 为什么是「锁契约」而不是「锁功能」

LLVM Verifier 之所以有效，不是因为「会检查」，而是因为**Pass Manager 继续往下走之前强制跑**。
这个项目此前三个改记录字的函数（`drop_jump_to_next` / `relabel_fns_order` / `peephole`）**一个都没被校验**，
只靠 diffid + L3 间接兜底。A14 落的是「改完必须证明改对了」这条契约；层 1（A12）/ 层 2（A13）
的检查强度是后面两笔的验收，**不属于本锁**——本锁只保证**入口接得住、且绕不过去**。

## 三条锁（与 docs/hard-gates.md G-M3-5a/b/c 逐条对应）

- **5a 名单内必调**：`MUTATOR_REGISTRY[]` 登记的每个函数，函数体内必须出现 `hir_verify_stage(...)`。
- **5b 入口唯一**：`hir_verify_record` / `hir_verify_function` 只许被 `hir_verify_stage` 调用；
  源码里其他位置出现即红（形态同 H-4 的 `rec_text` 黑名单）。
- **5c 反向扫描**：所有「写记录字」的函数必须 ⊆ `MUTATOR_REGISTRY ∪ 结构辅助 ∪ emit 前缀`。
  判据分两档，防「改个名字绕过」：
    · 命中 `recs[..]=` / `rec_setv(` ——**真的改写既有记录**，必须在登记表里，**前缀不能豁免**；
    · 只命中 `rec_reset(` / `rec_from_line(` ——整体重建 / 追加，允许 `rec_reset`、`rec_from_line`
      与 `emit*` 发射点（它们只追加，不改既有），其余一律要登记。

## 另外两条（契约的配套，不写在 5a/b/c 里但同源）

- **登记表与调用点不许漂移**：登记表里的 `expect` 阶段必须与函数体内 `hir_verify_stage(HIR_xxx,"函数名")`
  的字面量一致；`who` 字符串必须就是函数名（防复制粘贴错位）。两处漂移比漏登记更难发现。
- **开关只能加严**：源码里不许出现「关校验」类开关（`TRV_VERIFY_OFF` / `NO_VERIFY` / `SKIP_VERIFY`）；
  `TRV_VERIFY=strict` 必须存在。

## 状态语义

A14 时层 1 / 层 2 返回 `HIR_UNIMPL`（**显式**的「契约已接、检查未实现」，不是 CLOSED）；A12 / A13 落地后归零，
本锁据此断言「`unimpl==0` 且 `stage_bad=0`」——若哪天有人把某层退回桩实现，这条会立刻红。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")

# 结构辅助 + 发射点：只动容器/追加，不改既有记录内容。前缀豁免只对「只追加」有效（见 5c 两档）。
# out_emit_line 是 TRVO 导入体的批量追加口（走 rec_from_line 追加，不改既有记录），
# 名字不带 emit 前缀所以单独列出——不列就得改名字，改名字会动 TRVO 导入路径，不值得。
STRUCT_HELPERS = {"rec_reset", "rec_from_line", "out_emit_line"}
EMIT_PREFIX = "emit"

# 命中这两个模式 = 真的改写既有记录字（前缀不豁免）
WRITE_PAT = [r"recs\s*\[[^\]]*\]\s*=", r"rec_setv\("]
REBUILD_PAT = [r"rec_reset\(", r"rec_from_line\("]

FORBID_OFF_SWITCH = ["TRV_VERIFY_OFF", "NO_VERIFY", "SKIP_VERIFY", "TRV_NO_VERIFY"]


def parse_registry(text):
    """读 MUTATOR_REGISTRY[]：[(函数名, 期望阶段字面量)]。读源码本体，不复制第二份表。"""
    i = text.index("static const MutatorDef MUTATOR_REGISTRY[] = {")
    j = text.index("};", i)
    rows = re.findall(r'\{\s*"([A-Za-z_]\w*)"\s*,\s*(HIR_[A-Z0-9_]+)\s*\}', text[i:j])
    return rows


def fn_bodies(text):
    """函数名 -> 函数体文本（花括号配平）。只认定义行（行尾 `{` 且签名里没有 `=`）。"""
    lines = text.split("\n")
    out = {}
    keywords = {"if", "for", "while", "switch", "return", "else", "do", "sizeof"}
    for i, l in enumerate(lines):
        m = re.match(r"^(?:static\s+)?(?:const\s+)?[A-Za-z_][\w \*]*?\b([A-Za-z_]\w*)\s*"
                     r"\([^;{}]*\)\s*\{", l)
        if not m or l.lstrip().startswith(("//", "*")):
            continue
        name = m.group(1)
        if name in keywords:
            continue
        # `=` 只允许出现在函数体里；签名（`(` 之前）带 `=` 说明是变量初始化，不是函数定义
        if "=" in l.split("(", 1)[0]:
            continue
        d = 0
        started = False
        buf = []
        for line in lines[i:i + 900]:
            buf.append(line)
            d += line.count("{") - line.count("}")
            if "{" in line:
                started = True
            if started and d <= 0:
                break
        if started:
            out.setdefault(name, "\n".join(buf))
    return out


def scan(text):
    """返回一次违规清单（空 = 全绿）。--red 就是拿变异文本喂这个函数。"""
    bad = []
    registry = parse_registry(text)
    reg_names = {n for n, _e in registry}
    bodies = fn_bodies(text)

    # ---- 5a 名单内必调 ----
    for name, _expect in registry:
        body = bodies.get(name)
        if body is None:
            bad.append("5a 登记表里的 %s 在源码中找不到定义" % name)
        elif "hir_verify_stage(" not in body:
            bad.append("5a %s 已登记但函数体内没有 hir_verify_stage 调用" % name)

    # ---- 5a' 登记表与调用点不许漂移（签名：hir_verify_stage(对象, 期望阶段, DiagSink*)）----
    sinks = dict(re.findall(r'static RecDiag\s+(\w+)\s*=\s*\{"([^"]+)",0,NULL\};', text))
    for name, expect in registry:
        body = bodies.get(name, "")
        calls = re.findall(r'hir_verify_stage\(\s*[^,]+,\s*(HIR_[A-Z0-9_]+)\s*,\s*&(\w+)\s*\)', body)
        if not calls:
            continue                      # 5a 已报
        for stage, var in calls:
            if stage != expect:
                bad.append("5a' %s 登记表 expect=%s，调用点写的是 %s" % (name, expect, stage))
            if sinks.get(var) != name:
                bad.append("5a' %s 用的 DiagSink %s 登记的是 %r（应是函数名）"
                           % (name, var, sinks.get(var)))

    # ---- 5b 入口唯一 ----
    # 定义行与 hir_verify_stage 函数体是合法位置，其余一律不许出现
    stage_body = bodies.get("hir_verify_stage", "")
    rest = text
    for fn in ("hir_verify_record", "hir_verify_function"):
        # 去掉定义行、去掉 hir_verify_stage 的函数体，再数调用
        for line in text.split("\n"):
            # 定义行（签名参数随便，A12 起层 1 带 (stage,dg)）与前置声明都不算调用
            if re.match(r"^(?:static\s+)?int %s\s*\(" % fn, line):
                rest = rest.replace(line, "", 1)
        if stage_body:
            rest = rest.replace(stage_body, "")
        hits = re.findall(r"\b%s\s*\(" % fn, rest)
        if hits:
            bad.append("5b %s 在 hir_verify_stage 之外被调用 %d 处（入口必须唯一）" % (fn, len(hits)))

    # ---- 5c 反向扫描 ----
    for name, body in bodies.items():
        # 去掉签名行里的名字，再匹配——否则 `static void rec_setv(...)` 会被自己的定义命中
        inner = body.split("{", 1)[1] if "{" in body else body
        writes = any(re.search(p, inner) for p in WRITE_PAT)
        rebuilds = any(re.search(p, inner) for p in REBUILD_PAT)
        if not (writes or rebuilds):
            continue
        if name in reg_names:
            continue
        if writes:
            bad.append("5c %s 改写既有记录字但未登记 MUTATOR_REGISTRY（前缀不豁免）" % name)
        elif name in STRUCT_HELPERS or name.startswith(EMIT_PREFIX):
            continue
        else:
            bad.append("5c %s 重建/追加记录但未登记，也不在结构辅助或 emit 前缀内" % name)

    # ---- 开关只能加严 ----
    for sw in FORBID_OFF_SWITCH:
        if sw in text:
            bad.append("开关 %s 是「关校验」口子，只允许加严（TRV_VERIFY=strict）" % sw)
    # 通用口径：任何 TRV_VERIFY* / *VERIFY* 环境变量名以 OFF/NO/SKIP/DISABLE/NONE 结尾都算关校验口子
    for mm in re.finditer(r'"([A-Z][A-Z0-9_]*VERIFY[A-Z0-9_]*)"', text):
        nm = mm.group(1)
        if re.search(r"(OFF|NO|SKIP|DISABLE|NONE)$", nm):
            bad.append("开关 %s 是「关校验」口子，只允许加严（TRV_VERIFY=strict）" % nm)
    if '"strict"' not in text:
        bad.append("缺少加严开关 TRV_VERIFY=strict")
    return bad


def run(cmd, timeout=240, env=None):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout, env=env)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond else ""))

    text = _ccsrc.read_unity(CC_SRC)
    registry = parse_registry(text)
    check("A 登记表非空（mutator=%d）" % len(registry), bool(registry), registry)
    check("A 登记表覆盖当前三个 mutator",
          {n for n, _e in registry} == {"drop_jump_to_next", "relabel_fns_order", "peephole"},
          sorted({n for n, _e in registry}))

    for msg in scan(text):
        check(msg, False)
    check("B 契约扫描全绿（5a/5a'/5b/5c + 开关方向）", not scan(text), scan(text))

    # ---------- C. 行为：钩子真被调用、阶段判据正确、产物零影响 ----------
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    d = _bootstrap.run_dir()
    src = os.path.join(d, "hirv_sample.c")
    with open(src, "w") as fp:
        fp.write("int f(int a){ return a+1; }\n"
                 "int g(int a){ int s=0; for(int i=0;i<8;i++) s+=f(i+a); return s; }\n"
                 "int main(void){ return g(1)==44?0:1; }\n")

    plain = os.path.join(d, "hirv_plain.trv")
    noise = os.path.join(d, "hirv_report.trv")
    for p in (plain, noise):
        if os.path.exists(p):
            os.remove(p)
    r0 = run([cc, src, plain])
    check("C 正常编译 rc=0", r0.returncode == 0, (r0.stdout + r0.stderr)[-200:])

    env = dict(os.environ)
    env["TRV_VERIFY_REPORT"] = "1"
    r1 = run([cc, src, noise], env=env)
    msg = r1.stdout + r1.stderr
    m = re.search(r"HIRV calls=(\d+) pass=(\d+) unimpl=(\d+) partial=(\d+) reject=(\d+) stage_bad=(\d+)", msg)
    check("C TRV_VERIFY_REPORT 打印 HIRV 统计", bool(m), msg[-260:])
    if m:
        calls, unimpl, stage_bad, reject = (int(m.group(1)), int(m.group(3)),
                                            int(m.group(6)), int(m.group(5)))
        check("C 钩子真被调用（calls=%d ≥ 登记表条数-1；peephole 默认关闭，由下一项单独验）" % calls,
              calls >= len(registry) - 1, calls)
        check("C 阶段判据零误报（stage_bad=%d）" % stage_bad, stage_bad == 0, stage_bad)
        check("C 两层都已实现（unimpl=0，A12/A13 后不留 UNIMPL 中间态）", unimpl == 0, unimpl)
        check("C 未出现 reject（契约未破）", reject == 0, reject)
    if os.path.exists(plain) and os.path.exists(noise):
        check("C 钩子零影响产物（逐字节相同）",
              open(plain, "rb").read() == open(noise, "rb").read())

    # strict 只能加严、不许误伤合法编译
    env2 = dict(os.environ)
    env2["TRV_VERIFY"] = "strict"
    strict_out = os.path.join(d, "hirv_strict.trv")
    if os.path.exists(strict_out):
        os.remove(strict_out)
    r2 = run([cc, src, strict_out], env=env2)
    check("C strict 模式不误伤合法编译（rc=%d）" % r2.returncode, r2.returncode == 0,
          (r2.stdout + r2.stderr)[-200:])

    # peephole 路径（默认关闭）也必须过钩子：开了 peephole 后 calls 应 +1 且 stage_bad 仍 0
    env3 = dict(os.environ)
    env3["TRV_PEEP"] = "1"
    env3["TRV_VERIFY_REPORT"] = "1"
    r3 = run([cc, src, os.path.join(d, "hirv_peep.trv")], env=env3)
    m3 = re.search(r"HIRV calls=(\d+) .*stage_bad=(\d+)", r3.stdout + r3.stderr)
    if m:
        check("C peephole 开启后多一次校验且阶段正确（calls %d→%d, stage_bad=%s）"
              % (int(m.group(1)), int(m3.group(1)) if m3 else -1, m3.group(2) if m3 else "?"),
              bool(m3) and int(m3.group(1)) == int(m.group(1)) + 1 and int(m3.group(2)) == 0,
              (r3.stdout + r3.stderr)[-200:])

    # ---------- E. 层 1（A12）：白盒自检 8/8 + 违规样本必拒 ----------
    env4 = dict(os.environ)
    env4["TRV_HIR_SELFTEST"] = "1"
    r4 = run([cc], env=env4)
    m4 = r4.stdout + r4.stderr
    m1n = re.search(r"HIR_L1_SELFTEST (\d+)/\1", m4)      # 条数随自检表增长，不写死
    m2n = re.search(r"HIR_L2_SELFTEST (\d+)/\1", m4)
    check("E 层 1 自检全通过（%s）" % (m1n.group(0) if m1n else m4[-60:]),
          r4.returncode == 0 and bool(m1n), m4[-260:])
    check("E 层 2 自检全通过（%s）" % (m2n.group(0) if m2n else m4[-60:]),
          r4.returncode == 0 and bool(m2n), m4[-260:])
    check("E 层 1 覆盖五类判据（NONE 漏标 / type_src 域 / kind 空洞 / 指令索引越界 / 打包不可逆）",
          all(k in _ccsrc.read_unity(CC_SRC) for k in
              ("type_src 未设置（NONE）", "type_src 越界", "kind 落在保留空洞",
               "指令 kind 索引超出 ITAB", "打包不可逆")))
    check("E 层 2 覆盖三类判据（帧下界 / 标签定义唯一 / 本地标签可解析）",
          all(k in _ccsrc.read_unity(CC_SRC) for k in
              ("s0 相对偏移低于帧底", "同一标签被定义两次", "本地标签被引用但未定义")))
    check("E 尾段整程序校验有独立调用点（G-M3-1：拼接后 S2、Pass 链前后 pre/post 两遍，非 mutator）",
          "hir_verify_stage(NULL, HIR_S2_CONCAT, &HIRV_DG_PASS_PRE)" in _ccsrc.read_unity(CC_SRC)
          and "hir_verify_stage(NULL, HIR_S2_CONCAT, &HIRV_DG_PASS_POST)" in _ccsrc.read_unity(CC_SRC)
          and "if(!hir_pass_gate()) return 1;" in _ccsrc.read_unity(CC_SRC))
    # F3-b 第二片（T11 帧槽）：范围/类型自检 7 例（原 5 例 + DEF-HIR-ARRDECAY-SCALE-01 的数组槽退化两面）+ 发射前调用点
    env_slot = dict(os.environ)
    env_slot["TRV_HIR_SLOT_SELFTEST"] = "1"
    r_slot = run([cc], env=env_slot)
    m_slot = r_slot.stdout + r_slot.stderr
    mslot = re.search(r"HIR_SLOT_SELFTEST (\d+)/\1", m_slot)
    check("E T11 帧槽自检全通过（%s）" % (mslot.group(0) if mslot else m_slot[-60:]),
          r_slot.returncode == 0 and bool(mslot), m_slot[-260:])
    check("E T11 判据含槽号越界/数组槽/未落栈三面",
          all(k in _ccsrc.read_unity(CC_SRC) for k in
              ("槽号越界：", "H_LOCAL 指向数组槽", "H_FRAME 槽对象未落栈")))   # 聚合体 ABI 批 A：聚合体槽的 H_LOCAL 已合法，T11 判据面改为数组槽

    # ---------- F. 阶段方言（A15）：五个常量 + S1a/S1b 不合并 + frame=0 不是违规判据 ----------
    src_now = _ccsrc.read_unity(CC_SRC) + "\n" + open(os.path.join(ROOT, "cc", "cg", "be_cg_types.h")).read()
    stage_vals = dict(re.findall(r"(HIR_S[0-3]_[A-Z]+)\s*=\s*(\d+)", src_now))
    check("F 阶段常量五档齐全（%s）" % ",".join(sorted(stage_vals)),
          set(stage_vals) == {"HIR_S0_OPEN", "HIR_S1_FN", "HIR_S1_ORD",
                              "HIR_S2_CONCAT", "HIR_S3_DONE"}, sorted(stage_vals))
    check("F 五档取值互不相同", len(set(stage_vals.values())) == 5, stage_vals)
    check("F S1 拆成 S1a/S1b 两个常量，旧的单个 HIR_S1_BLOCKS 已退役",
          "HIR_S1_BLOCKS" not in src_now)
    check("F 阶段判据含块归属位 isfn（不再拿 frame 当阶段依据）",
          re.search(r"typedef struct \{[^}]*int isfn; \} RecBlock", src_now) is not None
          and "CG.FBLOCKS[fnsidx].isfn=1" in src_now
          and "CG.BLOCKS[CG.NBLOCKS].isfn=0" in src_now)
    check("F frame==0 只记 PARTIAL、不判 REJECT（H-9：0 不是违规判据）",
          "if(blk->frame==0){ hir_l2_skipped++; return 0; }" in src_now)
    check("F 普通块（isfn=0）不跑层 2 帧检查、也不记 PARTIAL",
          "if(!blk->isfn) return 0;" in src_now)
    check("F S3 请求校验被显式拒绝（对象已释放，不许说 CLOSED）",
          "bad_stage = -3" in src_now and "S3 已编码/已释放，不允许校验" in src_now)
    check("F 层 1 阶段视图并上 FBLOCKS 残留（活块视图，S1a 的函数体不再漏校）",
          "static const RecBlock* hir_live_at(int k)" in src_now
          and "hir_live_at(b)" in src_now)
    envS = dict(os.environ)
    envS["TRV_HIR_SELFTEST"] = "1"
    rS = run([cc], env=envS)
    mS = rS.stdout + rS.stderr
    m3n = re.search(r"HIR_STAGE_SELFTEST (\d+)/\1", mS)
    check("F 阶段自检全通过（%s）" % (m3n.group(0) if m3n else mS[-60:]),
          rS.returncode == 0 and bool(m3n), mS[-260:])
    check("F 阶段自检覆盖五类负例（S0 跑块级 / 普通块跑层 2 / 普通块带帧 / S2 给块 / S3 校验）",
          all(k in src_now for k in ("S1a 对象上声明 S0 阶段必须 REJECT",
                                     "普通块（frame=0）必须不跑帧内偏移校验",
                                     "普通块带 frame!=0 必须 REJECT",
                                     "S2 阶段给块对象必须 REJECT",
                                     "对 S3 跑校验必须 REJECT")))
    check("F 块级判据顺序是「先 isfn 后 frame」（反序会把平移进 BLOCKS 的函数块全部打红）",
          "if(!blk->isfn && blk->frame!=0)" in src_now)
    check("F 钩子报告带覆盖面口径（l1recs）——「全绿」要说清看了多少条",
          "l1recs=%d" in src_now)

    # ---------- G. RFC-M4-02：hir_verify 最小真实现（T1–T5/T9/T10） ----------
    # G1 源锁：cc/hir.c 不再是 `(void)fn; (void)dg; return -1;` 的 stub，且判据族在源内。
    hir_src_path = os.path.join(ROOT, "cc", "hir.c")
    hir_src = open(hir_src_path).read()
    hir_stub = re.search(r"int hir_verify\([^)]*\)\s*\{\s*\(void\)fn;\s*\(void\)dg;\s*return -1;", hir_src) is not None
    hir_rules = all(k in hir_src for k in ("T1 ", "T2 ", "T3 ", "T4 ", "T5 ", "T9 ", "T10 ",
                                           "hir_conv_classify("))
    check("G hir_verify 最小真实现：cc/hir.c 非 stub 且 T1–T5/T9/T10 判据在源内",
          (not hir_stub) and hir_rules, "stub=%r rules=%r" % (hir_stub, hir_rules))

    probe_src = (
        "#include <stdio.h>\n#include <string.h>\n"
        "#include \"wide.h\"\n#include \"arena.h\"\n#include \"type.h\"\n#include \"hir.h\"\n"
        "int main(void){\n"
        "    TypeCtx *ty=type_ctx_new(NULL);\n"
        "    Type *it=type_basic(ty,TY_INT); Type *pt=type_ptr(ty,it,0);\n"
        "    HirCtx *hc=hir_ctx_new(ty); HirWord w; memset(&w,0,sizeof w);\n"
        "    HirNode *c=hir_const(hc,it,w); HirFunction fn; memset(&fn,0,sizeof fn);\n"
        "    fn.fty=type_func(ty,it,NULL,0,0);\n"
        "    fn.body=hir_stmt(hc,H_S_RETURN,c,NULL,NULL);\n"
        "    int good=hir_verify(&fn,NULL);\n"
        "    fn.body=hir_stmt(hc,H_S_IF,hir_const(hc,pt,w),NULL,NULL);\n"
        "    int bad=hir_verify(&fn,NULL);\n"
        "    /* T1 细化（T0b-1）：void 只许是 H_CALL 的结果类型。HV2 四个读数依次为：\n"
        "     * void 调用（须 0）/ 非 CALL 的 void 值节点（须 >0）/ 无类型的 CALL（须 >0）/ 数组类型的 CALL（须 >0）。 */\n"
        "    Type *vt=type_basic(ty,TY_VOID); Type *pvt=type_ptr(ty,vt,0);\n"
        "    HirNode *fs=hir_sym(hc,\"f\",w); fs->ty=pvt;\n"
        "    HirNode *vc=hir_call(hc,type_func(ty,vt,NULL,0,0),fs,NULL,NULL,0); vc->ty=vt;\n"
        "    fn.body=hir_stmt(hc,H_S_EVAL,vc,NULL,NULL);\n"
        "    int vcall=hir_verify(&fn,NULL);\n"
        "    HirNode *bv=hir_bin(hc,H_OP_ADD,c,c); bv->ty=vt;\n"
        "    fn.body=hir_stmt(hc,H_S_EVAL,bv,NULL,NULL);\n"
        "    int vother=hir_verify(&fn,NULL);\n"
        "    HirNode *nc=hir_call(hc,type_func(ty,vt,NULL,0,0),fs,NULL,NULL,0); nc->ty=NULL;\n"
        "    fn.body=hir_stmt(hc,H_S_EVAL,nc,NULL,NULL);\n"
        "    int vnull=hir_verify(&fn,NULL);\n"
        "    HirNode *ac=hir_call(hc,type_func(ty,vt,NULL,0,0),fs,NULL,NULL,0); ac->ty=type_array(ty,it,3,0);\n"
        "    fn.body=hir_stmt(hc,H_S_EVAL,ac,NULL,NULL);\n"
        "    int varr=hir_verify(&fn,NULL);\n"
        "    printf(\"HV %d %d\\n\",good,bad);\n"
        "    printf(\"HV2 %d %d %d %d\\n\",vcall,vother,vnull,varr);\n"
        "    return (good==0 && bad>0 && vcall==0 && vother>0 && vnull>0 && varr>0)?0:1;\n}\n")
    gdir = os.path.join(_bootstrap.run_dir(), "hirv_probe")
    os.makedirs(gdir, exist_ok=True)
    gprobe = os.path.join(gdir, "probe.c")
    with open(gprobe, "w") as fp:
        fp.write(probe_src)
    gbin = os.path.join(gdir, "probe")
    rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", os.path.join(ROOT, "cc"),
                         "-I", os.path.join(ROOT, "cpp", "c", "port_host"),
                         "-o", gbin, gprobe, hir_src_path,
                         os.path.join(ROOT, "cc", "type.c"), os.path.join(ROOT, "cc", "arena.c")],
                        capture_output=True, text=True)
    if rb.returncode == 0:
        rr = subprocess.run([gbin], capture_output=True, text=True)
        check("G hir_verify 行为探针：良型返回 0、类型违规返回 >0（HV 0 N，N>0）",
              rr.returncode == 0 and re.search(r"HV 0 [1-9][0-9]*", rr.stdout) is not None,
              "rc=%d out=%r" % (rr.returncode, rr.stdout[-120:]))
        # T1 细化（T0b-1 接上真实模块后立的）：C 前端把 void 函数的调用降低成 ty=void 的 H_CALL，
        # T0a 最小实现对一切值节点拒绝 void，真实模块里的每一次 void 调用都被拦。规格 §五 的 T1 本就
        # 没有排除 void；例外只开给 H_CALL——「BIN 结果 void」负例（tests/cpp_ir_dual.py）必须照旧被拒。
        check("G T1 细化：void 只许是 H_CALL 的结果类型（HV2 0 N N N）",
              rr.returncode == 0 and re.search(r"HV2 0 [1-9][0-9]* [1-9][0-9]* [1-9][0-9]*", rr.stdout) is not None,
              "rc=%d out=%r" % (rr.returncode, rr.stdout[-120:]))
    else:
        check("G hir_verify 行为探针构建", False, rb.stderr[-260:])

    # ---------- D. 能红自证：三种注入各必须被报出 ----------
    if "--red" in sys.argv:
        base = text

        def red(tag, mutated, must_contain):
            hits = [b for b in scan(mutated) if must_contain in b]
            check("D 红自证：%s 被报出（%s）" % (tag, hits[:1]), bool(hits), scan(mutated))

        red("删掉 drop_jump_to_next 的钩子调用",
            re.sub(r"[ \t]*hir_verify_stage\(NULL,HIR_S1_ORD,&HIRV_DG_DROP\);.*\n", "", base, count=1),
            "5a")
        red("在名单外新增一处 hir_verify_record 调用",
            base.replace('    hir_verify_report();     /* A14',
                        '    hir_verify_record();\n    hir_verify_report();     /* A14'),
            "5b")
        red("新增未登记的记录改写函数",
            base.replace("static void rec_finalize(void){",
                        "static void sneaky_rewrite(void){ CG.RECF[0]=0; rec_setv(0,0); }\n"
                        "static void rec_finalize(void){"),
            "sneaky_rewrite")
        red("登记表的 expect 与调用点漂移",
            base.replace('{"peephole",          HIR_S0_OPEN}', '{"peephole",          HIR_S2_CONCAT}'),
            "5a'")
        red("加一个「关校验」开关",
            base.replace('const char *vm=getenv("TRV_VERIFY");',
                         'const char *vm=getenv("TRV_VERIFY_OFF");'),
            "关校验")

        # ---- A15 阶段方言的三条红自证：阶段分流若被改坏，阶段自检必须红 ----
        import shutil

        def stage_red(tag, mutated, must_contain=None):
            """编一个变异体，跑 TRV_HIR_SELFTEST，阶段自检必须报 FAIL（或非零退出）。"""
            d3 = os.path.join(_bootstrap.run_dir(), "stage_red")
            shutil.rmtree(d3, ignore_errors=True)
            shutil.copytree(os.path.join(ROOT, "cc"), d3)
            _ccsrc.write_mutation(d3, mutated, CC_SRC, original=text)
            sp = os.path.join(d3, "cc.c")
            bin3 = os.path.join(d3, "cc_stage_red")
            rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", d3, "-I",
                                 os.path.join(ROOT, "cpp", "c", "port_host"), "-o", bin3, sp],
                                capture_output=True, text=True)
            if rb.returncode != 0:
                check("D 红自证：%s 变异体构建成功" % tag, False, rb.stderr[-200:])
                return
            rr = subprocess.run([bin3], env=envS, capture_output=True, text=True)
            msg = rr.stdout + rr.stderr
            hit = ("HIR_STAGE_SELFTEST" in msg and "FAIL" in msg) or rr.returncode != 0
            detail = msg[-260:]
            if must_contain:
                hit = hit and must_contain in msg
            check("D 红自证：%s → 阶段自检必红" % tag, hit, detail)

        stage_red("去掉普通块的 isfn 闸门（让层 2 对普通块跑帧检查）",
                  base.replace("if(!blk->isfn) return 0;", "if(0) return 0;"),
                  "普通块")
        stage_red("把 S3 校验从「拒绝」改成「放行」",
                  base.replace("bad_stage = -3;", "bad_stage = 0;"))
        stage_red("把 S1a 与 S1b 的判定合并（S1b 也报成 S1a）",
                  base.replace("if(CG.NBLOCKS>0)   return HIR_S1_ORD;",
                               "if(CG.NBLOCKS>0)   return HIR_S1_FN;"),
                  "S1b-ORD")
        stage_red("去掉「普通块不得带帧」的块级判据",
                  base.replace("if(!blk->isfn && blk->frame!=0){", "if(0){"),
                  "普通块带")

        # 层 1 能红自证：把「type_src 域」这一条关掉，自检必须红（否则「全绿」只说明没跑过违规样本）
        import shutil
        d2 = os.path.join(_bootstrap.run_dir(), "l1red")
        if os.path.isdir(d2):
            shutil.rmtree(d2, ignore_errors=True)
        shutil.copytree(os.path.join(ROOT, "cc"), d2)
        src2 = os.path.join(d2, "cc.c")
        # G-NOT-VACUOUS 补充（2026-12-17）：D 组变异必须真的让层 1 自检变红。原变异只关
        # `if(ts==TY_SRC_NONE) why=`，但 ts=0 仍被 `ts<sp->ts_lo`（TS_OK_LO=TY_SRC_ADT=1）兜住 →
        # 变异语义上未生效、D 组假绿。现在同时关两道守卫（NONE 分支 + TS_OK_LO 下界）。
        n_none_anchors = base.count("if(ts==TY_SRC_NONE) why=")
        n_lo_anchors = base.count("#define TS_OK_LO TY_SRC_ADT")
        check("D 红自证：NONE 漏标变异锚在当前源码恰 1 处（实测 %d/%d）" % (n_none_anchors, n_lo_anchors),
              n_none_anchors == 1 and n_lo_anchors == 1)
        l1_mut = (base.replace("if(ts==TY_SRC_NONE) why=", "if(0) why=")
                      .replace("#define TS_OK_LO TY_SRC_ADT", "#define TS_OK_LO TY_SRC_NONE"))
        check("D 红自证：NONE 漏标变异体真生效（与工作树不同，两道守卫都关）", l1_mut != base)
        _ccsrc.write_mutation(d2, l1_mut, CC_SRC, original=text)
        bin2 = os.path.join(d2, "cc_l1red")
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", d2, "-I",
                             os.path.join(ROOT, "cpp", "c", "port_host"), "-o", bin2, src2],
                            capture_output=True, text=True)
        if rb.returncode == 0:
            e2 = dict(os.environ)
            e2["TRV_HIR_SELFTEST"] = "1"
            rr = subprocess.run([bin2], env=e2, capture_output=True, text=True)
            msg2 = rr.stdout + rr.stderr
            check("D 红自证：关掉 NONE 漏标检查后层 1 自检必须红（rc=%d）" % rr.returncode,
                  rr.returncode != 0 or "FAIL" in msg2, msg2[-260:])
            # 层 2 红自证：把帧下界改成永真，层 2 自检必须红
            n_l2_anchors = base.count("if(imm < -18)")
            check("D 红自证：帧下界变异锚在当前源码恰 1 处（实测 %d）" % n_l2_anchors, n_l2_anchors == 1)
            l2_mut = base.replace("if(imm < -18)", "if(0 && imm < -18)")
            check("D 红自证：帧下界变异体真生效（与工作树不同）", l2_mut != base)
            _ccsrc.write_mutation(d2, l2_mut, CC_SRC, original=text)
            rb2 = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", d2, "-I",
                                  os.path.join(ROOT, "cpp", "c", "port_host"), "-o", bin2, src2],
                                 capture_output=True, text=True)
            if rb2.returncode == 0:
                rr2 = subprocess.run([bin2], env=e2, capture_output=True, text=True)
                msg3 = rr2.stdout + rr2.stderr
                check("D 红自证：关掉帧下界检查后层 2 自检必须红（rc=%d）" % rr2.returncode,
                      rr2.returncode != 0 or "FAIL" in msg3, msg3[-260:])
            else:
                check("D 红自证：层 2 变异体构建成功（rc=%d）" % rb2.returncode, False, rb2.stderr[-200:])
        else:
            check("D 红自证：层 1 变异体构建成功（rc=%d）" % rb.returncode, False, rb.stderr[-200:])

        # G-red：把 cc/hir.c 的 T9 条件判据关掉，行为探针必须变红（violation 归 0）
        import shutil as _sh
        dg = os.path.join(_bootstrap.run_dir(), "hirv_gred")
        _sh.rmtree(dg, ignore_errors=True)
        _sh.copytree(os.path.join(ROOT, "cc"), dg)
        gp = os.path.join(dg, "hir.c")
        hsrc = open(gp, encoding="utf-8").read()
        hmut = hsrc.replace('if (n->a && !hv_int_ty(n->a->ty)) hv_bad(c, "T9 条件须为整数标量");',
                            'if (0 && n->a && !hv_int_ty(n->a->ty)) hv_bad(c, "T9 条件须为整数标量");')
        check("G-red 变异生效：cc/hir.c 的 T9 条件判据被关掉", hmut != hsrc)
        with open(gp, "w", encoding="utf-8") as fp:
            fp.write(hmut)
        gbin2 = os.path.join(dg, "probe")
        rb2 = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", dg,
                              "-I", os.path.join(ROOT, "cpp", "c", "port_host"),
                              "-o", gbin2, gprobe, gp,
                              os.path.join(dg, "type.c"), os.path.join(dg, "arena.c")],
                             capture_output=True, text=True)
        if rb2.returncode == 0:
            rr2 = subprocess.run([gbin2], capture_output=True, text=True)
            check("G-red hir_verify T9 判据关掉后行为探针必须红（bad 归 0）",
                  rr2.returncode != 0 or re.search(r"HV 0 [1-9]", rr2.stdout) is None,
                  "rc=%d out=%r" % (rr2.returncode, rr2.stdout[-120:]))
        else:
            check("G-red 变异体构建成功", False, rb2.stderr[-200:])

    print("HIR_VERIFY_LOCK %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
