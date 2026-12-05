#!/usr/bin/env python3
"""trirv_type 覆盖率门禁——M1 退出闸门：cc/trirv_type.c 行覆盖 ≥90%、分支覆盖 ≥80%（实测）。

数字来自 tools/type_coverage.py（clang 插桩 + llvm-cov，语料 = tests/corpus/trirv_type_whitebox.c，
与三列单测同一份源）。找不到成套的 clang/llvm-cov 时显式 SKIP（不计入 PASS）。

自证：阈值判定在 89.9% / 79.9% 必须变红；拿一份只 include 模块、不调任何函数的空壳语料去测，
覆盖率必须低于阈值（证明这个门真的会拦）。
"""
import os
import sys

import _bootstrap  # noqa: F401

ROOT = _bootstrap._R
sys.path.insert(0, os.path.join(ROOT, "tools"))
import type_coverage as tc  # noqa: E402

MIN_LINE = 90.0
MIN_BRANCH = 80.0


def passes(line_pct, branch_pct, min_line=MIN_LINE, min_branch=MIN_BRANCH):
    return line_pct >= min_line and branch_pct >= min_branch


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-500:]) if detail else ""))

    if tc.toolchain() is None:
        print("SKIP trirv_type 覆盖率门禁：找不到成套的 clang + llvm-cov + llvm-profdata（不计入 PASS）")
        return 0

    res = tc.measure()
    L, B, F = res["lines"], res["branches"], res["functions"]
    print("  · %s：行 %.1f%%（%d/%d）  分支 %.1f%%（%d/%d）  函数 %.1f%%（%d/%d）  工具链 %s"
          % (tc.MOD, L["percent"], L["covered"], L["count"], B["percent"], B["covered"], B["count"],
             F["percent"], F["covered"], F["count"], res["toolchain"]))
    check("A 行覆盖 ≥ %.0f%%（实测 %.1f%%，%d/%d）" % (MIN_LINE, L["percent"], L["covered"], L["count"]),
          L["percent"] >= MIN_LINE)
    check("A 分支覆盖 ≥ %.0f%%（实测 %.1f%%，%d/%d）" % (MIN_BRANCH, B["percent"], B["covered"], B["count"]),
          B["percent"] >= MIN_BRANCH)
    check("A 函数全部执行过（%d/%d）" % (F["covered"], F["count"]), F["covered"] == F["count"])
    check("A 数字自洽：0 < 已覆盖 ≤ 总数，且被测文件就是 cc/trirv_type.c",
          0 < L["covered"] <= L["count"] and 0 < B["covered"] <= B["count"] and tc.MOD == os.path.join("cc", "trirv_type.c"))

    # ---------- D. 自证：阈值判定与「空壳语料必须被拦」 ----------
    check("D 阈值判定：90/80 达标", passes(90.0, 80.0))
    check("D 阈值判定：行 89.9 不达标", not passes(89.9, 80.0))
    check("D 阈值判定：分支 79.9 不达标", not passes(90.0, 79.9))
    shell = _bootstrap.scratch("type_cov_shell", "shell.c")
    with open(shell, "w", encoding="utf-8") as fp:
        # M1 ③ 起 trirv_type.c 依赖 Arena：空壳同样并入 trirv_arena.c（unity 依赖闭包）
        fp.write('#include "trirv_arena.h"\n#include "trirv_arena.c"\n'
                 '#include "trirv_type.h"\n#include "trirv_type.c"\n'
                 'int main(void) { printf("type unit: PASS\\n"); return 0; }\n')
    try:
        low = tc.measure(shell)
        check("D 能红：空壳语料（不调任何函数）的覆盖率低于阈值（行 %.1f%% / 分支 %.1f%%）"
              % (low["lines"]["percent"], low["branches"]["percent"]),
              not passes(low["lines"]["percent"], low["branches"]["percent"]))
    except SystemExit as e:                     # 空壳语料自身编译/运行失败 = 自证失效
        check("D 能红：空壳语料可测", False, e)

    print("trirv_type 覆盖率门禁：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
