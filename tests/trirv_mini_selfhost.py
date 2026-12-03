#!/usr/bin/env python3
"""Mini-Selfhost 门禁：单进程、多 TU、双跑 SHA 一致的快速压力用例。

覆盖：
  - 默认 binary-int TU 与 __TRIRV_NO_BINARY_INT__ opt-out TU 混编；
  - 浮点字面量（2.5；大常量回归见 trirv_guest_float_const.py）；
  - va_list 传递；
  - 多文件同进程编译与链接。

用法：
  python3 tests/trirv_mini_selfhost.py [--compiler SEED] [--no-cache]
"""
import argparse
import fcntl
import hashlib
import os
import shutil
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.environ.get("TRV_MINI_VM",
                    os.path.join(ROOT, "tmp/probe/trirv_vm_fast"))
FALLBACK_VM = os.path.join(ROOT, "vm/bin/trirv_vm")
# 源比 fast 探针新时回退规范 VM：否则新 guest 编译器可能触发 fast VM
# 尚未实现的 syscall（2026-12-03 setjmp 5100/5101 实证）。
if (os.path.exists(VM)
        and os.path.exists(os.path.join(ROOT, "vm/trirv_vm.c"))
        and os.path.getmtime(VM) < os.path.getmtime(os.path.join(ROOT, "vm/trirv_vm.c"))):
    VM = FALLBACK_VM
CACHE = os.path.join(ROOT, "tmp", "build_cache")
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
    ap.add_argument("--compiler")
    ap.add_argument("--steps", type=int, default=8_000_000_000)
    ap.add_argument("--no-cache", action="store_true")
    args = ap.parse_args()
    if args.compiler:
        cc = os.path.abspath(args.compiler)
    else:
        # 复用 guest_float 的内容哈希 seed 构建/缓存
        from trirv_guest_float_const import get_seed
        cc = get_seed(args.no_cache)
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

    def sha_file(p):
        h = hashlib.sha256()
        with open(p, "rb") as f:
            for b in iter(lambda: f.read(1 << 20), b""):
                h.update(b)
        return h.hexdigest()

    hkey = hashlib.sha256()
    hkey.update(sha_file(cc).encode())
    hkey.update(sha_file(vm).encode())
    hkey.update("\0".join(DEFS + LIBS).encode())
    for name in sorted(FILES):
        hkey.update(name.encode())
        hkey.update(FILES[name].encode())
    key = hkey.hexdigest()[:20]
    os.makedirs(CACHE, exist_ok=True)
    art = os.path.join(CACHE, "mini-" + key + ".trv")
    lock = art + ".lock"
    if os.path.exists(art) and not args.no_cache:
        shutil.copyfile(art, out)
        h1 = h2 = sha(out)
        r1 = r2 = None
    else:
        with open(lock, "w") as lf:
            fcntl.flock(lf, fcntl.LOCK_EX)
            if os.path.exists(art) and not args.no_cache:
                shutil.copyfile(art, out)
                h1 = h2 = sha(out)
                r1 = r2 = None
            else:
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
                shutil.copyfile(out, art + ".tmp")
                os.replace(art + ".tmp", art)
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
