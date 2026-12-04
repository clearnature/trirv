#!/usr/bin/env python3
"""P1 Type ADT 主机单元测试（TDD）。

先红后绿：cc/trirv_type.c 未实现时编译失败；实现后应 PASS。
不依赖 TriRV VM，直接由宿主 cc 编译 cc/trirv_type.c + 测试源。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
SRC = os.path.join(ROOT, "tests/corpus/trirv_type_unit.c")
MOD = os.path.join(ROOT, "cc/trirv_type.c")


def host_cc():
    for c in ("gcc", "clang"):
        if subprocess.run(["sh", "-c", "command -v " + c],
                          capture_output=True).returncode == 0:
            return c
    return "cc"


def main():
    if not os.path.exists(MOD):
        print("FAIL: missing " + os.path.relpath(MOD, ROOT))
        return 1
    d = _bootstrap.run_dir()
    exe = os.path.join(d, "trirv_type_unit")
    cmd = [host_cc(), "-std=c11", "-Wall", "-Wextra", "-I", "cc",
           SRC, MOD, "-o", exe]
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=120)
    if r.returncode != 0:
        print("FAIL: compile")
        print(((r.stdout or "") + (r.stderr or ""))[-1200:])
        return 1
    r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    out = (r.stdout or "") + (r.stderr or "")
    print(out.strip())
    return 0 if r.returncode == 0 and "type unit: PASS" in out else 1


if __name__ == "__main__":
    sys.exit(main())
