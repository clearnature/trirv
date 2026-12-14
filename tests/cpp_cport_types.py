#!/usr/bin/env python3
"""cpp C 移植 types ADT 自检套件（0.1.2）。
L8：套件内动态构建 tricpp 产物落 tmp/（无 bin 缓存——cc/bin 假阴性
教训）。TDD：ADT 不变式 7 项 = cpp_types.py ADT 契约的 C 镜像。"""
import os
import glob
import subprocess
import sys
import tempfile

from _build_cache import build_cport

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")


def build_tricpp():
    return build_cport()


def main():
    binp = build_tricpp()
    r = subprocess.run([binp, "selftest-types"], capture_output=True,
                       text=True, timeout=60)
    out = r.stdout + r.stderr
    if r.returncode != 0 or "FAIL" in out.replace("0 FAIL", ""):
        print(out.strip()[:400])
        print("cpp cport types 契约：0 PASS / 1 FAIL")
        sys.exit(1)
    print(out.strip())
    sys.exit(0)


if __name__ == "__main__":
    main()
