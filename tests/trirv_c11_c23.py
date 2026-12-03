#!/usr/bin/env python3
"""A3 门禁：TriRV 目标集 C11/C23 探针（15 正例 + 3 拒绝）。"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
RUNNER = os.path.join(ROOT, "tools/c11_c23_probe.py")


def main():
    r = subprocess.run([sys.executable, RUNNER, "--strict"], cwd=ROOT,
                       capture_output=True, text=True, timeout=300)
    out = (r.stdout or "") + (r.stderr or "")
    print(out, end="")
    if r.returncode != 0:
        print("C11/C23 门禁失败")
        return 1
    print("C11/C23 门禁通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
