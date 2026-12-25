#!/usr/bin/env python3
"""W2.4-③c 文本发射收口锁：0.4% emitf 调用点全部转 typed record（显式 NA）。"""
import os
import re
import sys

import _bootstrap
import _ccsrc
ROOT = _bootstrap._R
CC = os.path.join(ROOT, "cc", "cc.c")


def calls_by_fn(text, pat):
    """×(函数名, 行) — 简化：按最近前置 `static ... name(...) {` 行归属。"""
    out = []
    fn = "?"
    for i, l in enumerate(text.splitlines(), 1):
        m = re.match(r"^(?:static\s+)?(?:const\s+)?[A-Za-z_][\w \*]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{", l)
        if m and m.group(1) not in ("if", "for", "while", "switch"):
            fn = m.group(1)
        if re.search(pat, l) and not l.lstrip().startswith(("*", "//", "extern ")):
            out.append((fn, i, l.strip()))
    return out


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:300]) if not cond else ""))

    text = _ccsrc.read_unity(CC)
    code = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    code = re.sub(r"//[^\n]*", "", code)
    emitf = [x for x in calls_by_fn(code, r"\bemitf\s*\(") if x[0] != "emitf"]
    check("A 直接 emitf 文本发射调用点 = 0", not emitf, emitf[:5])
    check("B emitf 辅助函数已退役（源码不再出现函数定义/调用）",
          "static void emitf(" not in code and re.search(r"\bemitf\s*\(", code) is None)
    check("C JALR/LIT typed 转录助手在源内（显式 TY_SRC_NA）",
          "static void emit_jalr0(" in code and "static void emit_tlit(" in code
          and "TY_SRC_NA" in code)
    # rec_from_line 只许留在发射助手异常回退 / TRVO 导入 / 窥孔重建；不得新增热点文本发射
    allowed = ("emit_rr", "emit_rr1", "emit_ri", "emit_ri_sym", "emit_ldst", "emit_branch",
               "emit_jal", "emit_label", "emit_lui", "emit0", "out_emit_line", "peephole",
               "emit_jalr0", "emit_tlit")
    calls = [x for x in calls_by_fn(code, r"\brec_from_line\s*\(") if x[0] != "rec_from_line"]
    outside = [x for x in calls if x[0] not in allowed]
    check("D rec_from_line 调用点全在异常回退/导入/窥孔白名单内", not outside, outside[:6])
    check("E 文本记录入口 rec_from_line 仍存在（TRVO 导入/标签/RAW 依赖）",
          "static void rec_from_line(" in code)
    print("EMITF_TEXT_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
