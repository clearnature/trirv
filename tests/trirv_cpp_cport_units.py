#!/usr/bin/env python3
"""cpp cport helper 单元自检套件（0.1.10）。
tricpp selftest-units：ctype 不变式 7 + mangle/class_size/渲染 15 断言。"""
import glob
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")


def main():
    out = os.path.join(tempfile.gettempdir(), f"tricpp_units_{os.getpid()}")
    srcs = sorted(glob.glob(os.path.join(CSRC, "*.c")))
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", CSRC, "-o", out] + srcs,
                       capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"tricpp 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    u = subprocess.run([out, "selftest-units"], capture_output=True, text=True,
                       timeout=300)
    body = u.stdout + u.stderr
    ok = u.returncode == 0 and "units: 15 PASS / 0 FAIL" in body
    print(("units: 15 PASS / 0 FAIL" if ok else
           f"units 自检失败 rc={u.returncode}: {body[-200:]}"))
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
