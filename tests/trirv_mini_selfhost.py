#!/usr/bin/env python3
"""Mini-Selfhost 门禁：单进程、多 TU、双跑 SHA 一致的快速压力用例。

覆盖：
  - 默认 binary-int TU 与 __TRIRV_NO_BINARY_INT__ opt-out TU 混编；
  - 浮点字面量（2.5；guest 大字面量 100.0/1e8/1e300 另立已知缺口）；
  - va_list 传递；
  - 多文件同进程编译与链接。

用法：
  python3 tests/trirv_mini_selfhost.py [--compiler tmp/probe/nc_v11.trv]
"""
import argparse
import hashlib
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.environ.get("TRV_MINI_VM",
                    os.path.join(ROOT, "tmp/probe/trirv_vm_s"))
FALLBACK_VM = os.path.join(ROOT, "vm/bin/trirv_vm")
LIBS = ["cc/trirv_bin.c", "cc/trirv_mem_bytes.c"]
DEFS = ["-nostdlib", "-nostdinc", "-DNULL=0", "-Dsize_t=unsigned",
        "-Dbool=int", "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
        "-D__TRIRV_BINARY__=1", "-D__TRIRV_MEM_BYTES__=1",
        "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc",
        "-I", ".", "-I", "tinycc/include"]

FILES = {
    "main.c": r'''
extern int bin_add(int, int);
extern int nobin_add(int, int);
extern int vsum(int, ...);
extern int float_ok(void);
int main(void) {
    int s = bin_add(20, 22);
    s += nobin_add(1, 2);
    s += vsum(3, 1, 2, 3);
    s += float_ok() ? 1 : 0;
    return s;
}
''',
    "bin.c": r'''
int bin_add(int a, int b) { return a + b; }
''',
    "nobin.c": r'''
#define __TRIRV_NO_BINARY_INT__ 1
int nobin_add(int a, int b) { return a + b; }
''',
    "va.c": r'''
#include <stdarg.h>
int vsum(int n, ...) {
    va_list ap;
    int s = 0;
    int i;
    va_start(ap, n);
    for (i = 0; i < n; i++) s += va_arg(ap, int);
    va_end(ap);
    return s;
}
''',
    "float.c": r'''
int float_ok(void) {
    double a = 2.5;
    if (a != 2.5) return 0;
    return 1;
}
''',
}


def run(cmd, timeout=300):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          timeout=timeout)


def sha(path):
    return hashlib.sha256(open(path, "rb").read()).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--compiler", default=os.path.join(ROOT, "tmp/probe/nc_v11.trv"))
    ap.add_argument("--steps", type=int, default=8_000_000_000)
    args = ap.parse_args()
    cc = os.path.abspath(args.compiler)
    if not os.path.exists(cc):
        sys.exit(f"compiler not found: {cc}")
    vm = VM if os.path.exists(VM) else FALLBACK_VM

    outdir = _bootstrap.scratch("mini_selfhost")
    os.makedirs(outdir, exist_ok=True)
    srcs = []
    for name, text in FILES.items():
        p = os.path.join(outdir, name)
        open(p, "w").write(text)
        srcs.append(os.path.relpath(p, ROOT))
    out = os.path.join(outdir, "mini.trv")
    relout = os.path.relpath(out, ROOT)

    cmd = [vm, "-m", str(args.steps), cc, "--"] + DEFS + ["-o", relout] + srcs + LIBS
    r1 = run(cmd)
    if r1.returncode != 0 or not os.path.exists(out):
        print("mini compile FAIL")
        print((r1.stdout or "") + (r1.stderr or "")[-1000:])
        return 1
    h1 = sha(out)
    r2 = run(cmd)
    if r2.returncode != 0 or not os.path.exists(out):
        print("mini recompile FAIL")
        print((r2.stdout or "") + (r2.stderr or "")[-1000:])
        return 1
    h2 = sha(out)
    if h1 != h2:
        print(f"mini determinism FAIL: {h1} != {h2}")
        return 1
    rr = run([vm, "-m", "100000000", relout], timeout=60)
    if rr.returncode != 52:
        print(f"mini run FAIL: exit={rr.returncode} want=52")
        return 1
    print(f"mini selfhost PASS: sha={h1[:16]} exit=52")
    return 0


if __name__ == "__main__":
    sys.exit(main())
