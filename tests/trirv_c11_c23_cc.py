#!/usr/bin/env python3
"""门禁：C11/C23 目标集探针——**主路线 trirv_cc**（tests/corpus/c11_c23/ 共享语料）。

与 trirv_c11_c23.py（被测=tri-tcc）并列存在：2026-12-05 之前门禁标签只写「C11/C23 目标集」，
「tri-tcc N/N」会被读成「编译器支持 C23」，而当时主路线 trirv_cc 实测 1/15 正例。
本门禁让主线的真实覆盖面可见：PASS / FAIL / XFAIL（已知缺口，如浮点后端）分列。
任一 FAIL 即门禁失败。"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
RUNNER = os.path.join(ROOT, "tools/c11_c23_probe_cc.py")


def main():
    r = subprocess.run([sys.executable, RUNNER], cwd=ROOT,
                       capture_output=True, text=True, timeout=600)
    out = (r.stdout or "") + (r.stderr or "")
    print(out, end="")
    if r.returncode != 0:
        print("C11/C23（trirv_cc 主线）门禁失败")
        return 1
    print("C11/C23（trirv_cc 主线）门禁通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
