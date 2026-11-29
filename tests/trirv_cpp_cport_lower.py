#!/usr/bin/env python3
"""cpp cport lower 字节恒等套件（0.1.6 P9 收口）。
tricpp 产物 C vs transpiler.py 产物 C 逐字节恒等（tools/lower_diff.sh）。
正例 46 全量；REJECT 28=SKIP（0.1.7 对齐）。"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    r = subprocess.run(["bash", os.path.join(ROOT, "tools", "lower_diff.sh")],
                       capture_output=True, text=True, timeout=600,
                       cwd=ROOT, errors="replace")
    tail = r.stdout.strip().splitlines()[-1] if r.stdout.strip() else "(无输出)"
    print(tail)
    sys.exit(0 if r.returncode == 0 else 1)


if __name__ == "__main__":
    main()
