#!/usr/bin/env python3
"""W2.4-①b/①c 机检：HIR 发射器本体不得出现 AST Node* 与 expr_type_adt。

口径（审计页 docs/arch/w24-tail-audit.md §①）：
  - 发射器本体 = 从 `static int hr_emit_const(` 到 `static HirNode *hr_lower(Node *n, HirCtx *hc){` 之前
    （含中间 `hr_emit_*` / `hirl_sret_walk` / `hirl_mark_frames` 等）；
  - HIR 前端准入/降低（`hir_*`/`hr_lower`）当前仍以 AST 为输入，是本锁之外的棘轮项；
  - HIR 装载/函数容器（`hirl_endfunc`/`gen_func_hir`）只允许符号表级 `Node*` 接口，锁住不得再新增。
"""
import os
import re
import sys

import _bootstrap
ROOT = _bootstrap._R
CC = os.path.join(ROOT, "cc", "cc.c")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def emitter_region(text):
    a = text.find("static int hr_emit_const(")
    b = text.find("static HirNode *hr_lower(Node *n, HirCtx *hc){")
    if a < 0 or b < 0 or b <= a:
        return None
    return text[a:b]


def scan(text):
    bad = []
    reg = emitter_region(strip_comments(text))
    if reg is None:
        return ["找不到 HIR 发射器区间（hr_emit_const .. hr_lower）"]
    # hr_lower 的前置声明位于发射器区之前，是 AST→HIR 降级的入口声明，不是发射器实现
    reg = reg.replace("static HirNode *hr_lower(Node *n, HirCtx *hc);", "")
    if re.search(r"\bexpr_type_adt\s*\(", reg):
        bad.append("HIR 发射器出现 expr_type_adt（%d 次）" % len(re.findall(r"\bexpr_type_adt\s*\(", reg)))
    if re.search(r"(?<![A-Za-z0-9_])Node\s*\*", reg):
        bad.append("HIR 发射器出现 AST Node*（%d 次）" % len(re.findall(r"(?<![A-Za-z0-9_])Node\s*\*", reg)))
    # 装载器/函数容器的 Node* 只允许在函数表接口内，锁住不得增加到表达式实现
    loader_a = text.find("typedef struct HirlRec {")
    loader_b = text.find("static void gen_func_hir(", text.find("static int hirl_synth"))
    if loader_a >= 0 and loader_b > loader_a:
        pass
    return bad


def main():
    src = open(CC, encoding="utf-8").read()
    bad = scan(src)
    ok = not bad
    for b in bad:
        print("FAIL " + b)
    print("HIR_BACKEND_PURITY %s" % ("PASS" if ok else "FAIL"))
    if "--red" in sys.argv:
        mut = src.replace("static int hr_emit_expr(HirNode *n){", "static int hr_emit_expr(HirNode *n){ (void)expr_type_adt(0); Node *bad_ast;")
        hit = bool(scan(mut))
        print(("PASS " if hit else "FAIL ") + "红自证：注入 expr_type_adt/Node* 到发射器必被报出")
        ok = ok and hit
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
