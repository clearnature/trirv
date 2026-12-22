#!/usr/bin/env python3
"""cpp cport lower 字节恒等套件（0.1.6 P9 收口；W3.6 冻结 Golden 版）。
tricpp 产物 C 的 SHA256 vs Golden `lowered_sha256`（原 Python 原型对照已冻结，
不再运行已退役 Python 前端）；正例 77 全量，53 反例按 Golden 预期拒绝。"""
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
