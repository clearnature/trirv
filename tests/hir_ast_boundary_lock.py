#!/usr/bin/env python3
"""RFC-M4-04 W2.4-①c 边界锁：AST 准入/降低 Node* 允许表只降不增 + HIR 容器去 Node*。

口径（docs/rfc/RFC-M4-04-符号表与Typed-HIR的AST边界.md）：
  - HIR 族（hir_/hr_/hirl_）函数定义体里带 Node* 的只允许 30 个准入/降低函数、合计 ≤42 次；
    每函数必须有 `/* RFC-M4-04 boundary: ... */` 理由注释（逐条注释）。
  - HIR 族前置原型带 Node* 只允许 6 处；同样带理由注释。
  - 装载/函数容器 `hirl_endfunc` / `gen_func_hir` 定义体 0 个 `Node *`；`HirlRec` 结构 0 个 Node 字段；
    `--hir` 不再伪造 N_FUNC/N_BLOCK 假 AST（源锁查 hirl_endfunc 体内无 nnew(N_FUNC)/N_BLOCK）。
  - --red 变异：新增边界外 hir_ 函数、给允许表函数加 Node*、删理由注释，各必报。

运行：python3 tests/hir_ast_boundary_lock.py [--red]
"""
import os
import re
import sys

import _bootstrap
import _ccsrc

ROOT = _bootstrap._R
CC = os.path.join(ROOT, "cc", "cc.c")

# 30 个 C AST→HIR 准入/降低函数及基线 Node* 次数（合计 42）；只降不增。
ALLOW = {
    "hir_leaf_ok": 1, "hir_call_arg_adt": 1, "hir_call_fast_ok": 3,
    "hir_dot_chain_ok": 1, "hir_index_addr_ok": 1, "hir_expr_tree": 4,
    "hir_ret_expr_ok": 1, "hir_expr_mentions": 1, "hir_self_update_ok": 1,
    "hir_agg_copy_rhs_ok": 1, "hir_assign_stmt_ok": 1, "hir_init_list_ok": 1,
    "hir_decl_stmt_ok": 2, "hir_incdec_mem_ok": 1, "hir_incdec_lv_ok": 1,
    "hir_incdec_stmt_ok": 1, "hir_compound_lv_ok": 1, "hir_assign_val_ok": 1,
    "hir_compound_val_ok": 1, "hir_incdec_val_ok": 1, "hir_expr_stmt_ok": 1,
    "hir_cond_tree_ok": 1, "hir_tree_ok": 2, "hr_index_addr": 1,
    "hir_lvalue_addr": 1, "hr_compound_node": 1, "hir_expr_chain_lower": 1,
    "hr_init_build": 1, "hir_tree_lower": 3, "hr_lower": 4,
}
MAX_DEF_OCC = 42
MAX_PROTO = 6
BOUNDARY_MARK = "RFC-M4-04 boundary:"


def strip_comments_strings(text):
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join("\n" if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c in "\"'":
            q = c
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == q:
                    j += 1
                    break
                j += 1
            out.append("".join("\n" if ch == "\n" else " " for ch in text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def definitions(clean):
    """返回 (name, start, end, body) 定义列表（静态函数，花括号匹配）。"""
    pat = re.compile(r"(?m)^static\s+[^\n;{]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{")
    res = []
    for m in pat.finditer(clean):
        br = m.end() - 1
        d = 0
        j = br
        while j < len(clean):
            if clean[j] == "{":
                d += 1
            elif clean[j] == "}":
                d -= 1
                if d == 0:
                    break
            j += 1
        res.append((m.group(1), m.start(), j, clean[m.start():j + 1]))
    return res


def scan(text):
    clean = strip_comments_strings(text)
    defs = definitions(clean)
    bad = []
    seen = {}
    for name, start, end, body in defs:
        if not re.match(r"^(hir_|hr_|hirl_)", name):
            continue
        cnt = len(re.findall(r"(?<![A-Za-z0-9_])Node\s*\*", body))
        if not cnt:
            continue
        seen[name] = seen.get(name, 0) + cnt
        if name not in ALLOW:
            bad.append("HIR 边界外函数出现 Node*：%s（%d 次）" % (name, cnt))
        elif cnt > ALLOW[name]:
            bad.append("边界允许表回升：%s %d > 基线 %d" % (name, cnt, ALLOW[name]))
        # 理由注释必须出现在该定义之前的 260 个字符里（插入注释紧贴定义）
        pre = text[max(0, start - 300):start + 1]
        if BOUNDARY_MARK not in pre:
            bad.append("缺少 RFC-M4-04 boundary 理由注释：%s" % name)
    total = sum(seen.values())
    if total > MAX_DEF_OCC:
        bad.append("HIR 准入/降低 Node* 总数 %d > 基线 %d" % (total, MAX_DEF_OCC))
    if len(seen) > len(ALLOW):
        bad.append("边界函数个数 %d > 允许表 %d" % (len(seen), len(ALLOW)))
    # 6 个前置原型（只数 AST Node*，不数 HirNode*）
    protos = []
    for ln in text.splitlines():
        if re.search(r"(?<![A-Za-z0-9_])Node\s*\*", ln) and re.match(r"^\s*static\s", ln) and ";" in ln and ")" in ln:
            m = re.match(r"^\s*static\s+[^;(]*?\b([A-Za-z_]\w*)\s*\([^;]*\);", ln)
            if m and re.match(r"^(hir_|hr_|hirl_)", m.group(1)):
                protos.append((m.group(1), ln))
    if len(protos) > MAX_PROTO:
        bad.append("HIR 前置原型 Node* 数 %d > 基线 %d" % (len(protos), MAX_PROTO))
    for name, _ln in protos:
        # 原型行前 200 字符内找理由标记
        idx = text.find(_ln)
        pre = text[max(0, idx - 200):idx + 1]
        if BOUNDARY_MARK not in pre:
            bad.append("前置原型缺理由注释：%s" % name)
    # 容器/装载器去 AST
    for name, start, end, body in defs:
        if name in ("hirl_endfunc", "gen_func_hir"):
            if re.search(r"(?<![A-Za-z0-9_])Node\s*\*", body):
                bad.append("%s 定义体仍出现 AST Node*" % name)
        if name == "hirl_endfunc":
            if "nnew(N_FUNC)" in body or "nnew(N_BLOCK)" in body:
                bad.append("hirl_endfunc 仍在伪造 N_FUNC/N_BLOCK 假 AST")
    m = re.search(r"struct HirlRec\s*\{(.*?)\};", clean, re.S)
    if not m:
        bad.append("找不到 struct HirlRec")
    elif re.search(r"(?<![A-Za-z0-9_])Node\s*\*", m.group(1)):
        bad.append("HirlRec 仍含 Node* 字段")
    return bad, seen, protos


def main():
    ok = badn = 0

    def check(tag, cond, detail=""):
        nonlocal ok, badn
        ok += bool(cond)
        badn += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:300]) if detail and not cond else ""))

    text = _ccsrc.read_unity(CC)
    bad, seen, protos = scan(text)
    check("A HIR 边界允许表：30 函数/42 次、6 原型、逐条理由注释", not bad, bad)
    check("B 实测边界计数 ≤ 基线（函数 %d/%d，Node* %d/%d，原型 %d/%d）"
          % (len(seen), len(ALLOW), sum(seen.values()), MAX_DEF_OCC, len(protos), MAX_PROTO),
          len(seen) <= len(ALLOW) and sum(seen.values()) <= MAX_DEF_OCC and len(protos) <= MAX_PROTO)
    check("B 装载器/容器去假 AST：hirl_endfunc/gen_func_hir/HirlRec 0 AST Node*",
          not any("hirl_endfunc" in b or "gen_func_hir" in b or "HirlRec" in b for b in bad))

    if "--red" in sys.argv:
        mut1 = text.replace("static int hir_leaf_ok(Node *n){", "static int hir_extra_bad(Node *n){ return 0; }\nstatic int hir_leaf_ok(Node *n){", 1)
        b1, _, _ = scan(mut1)
        check("C 红自证：新增边界外 hir_ 函数 + Node* 必被报出", any("边界外函数" in x for x in b1), b1)
        mut2 = text.replace("static int hir_leaf_ok(Node *n){", "static int hir_leaf_ok(Node *n, Node *z){ (void)z;", 1)
        b2, _, _ = scan(mut2)
        check("C 红自证：允许表函数增加 Node* 必报回升", any("回升" in x for x in b2), b2)
        # remove first boundary comment
        idx = text.find("/* RFC-M4-04 boundary:")
        if idx >= 0:
            j = text.find("*/", idx) + 2
            mut3 = text[:idx] + " " * (j - idx) + text[j:]
            b3, _, _ = scan(mut3)
            check("C 红自证：删理由注释必报", any("理由注释" in x for x in b3), b3)

    print("HIR_AST_BOUNDARY_LOCK %d PASS / %d FAIL" % (ok, badn))
    return 0 if badn == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
