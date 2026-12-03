#!/usr/bin/env python3
"""Guest ABI 可执行子集：setjmp/longjmp、变参（int/struct/long long）、malloc 压力。

A2.2/A2.3/A2.4 的验收套件。所有用例经宿主 tri-tcc + guest 运行库编译成
TRV1，再由 C VM 执行；exit 为唯一判据。setjmp 用 <setjmp.h> 的调用点宏
（syscall 5100/5101），不依赖 C 栈帧包装。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
OUT = os.path.join(_bootstrap.run_dir(), "guest_abi_subset")
DEFS = [
    "-nostdlib", "-nostdinc", "-DNULL=0", "-Dsize_t=unsigned",
    "-Dbool=int", "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
    "-D__TRIRV_BINARY__=1", "-D__TRIRV_MEM_BYTES__=1",
    "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc",
    "-I", ".", "-I", "tinycc/include",
]
LIBS = [
    "cc/trirv_bin.c", "cc/trirv_guest_math.c", "cc/trirv_mem_bytes.c",
    "cpp/c/port/tri_port_rt.c", "cc/trirv_musl.c", "cc/trirv_libc.c",
    "cpp/c/port_tcc/syscall_shim.c",
]

SETJMP_SIMPLE = r'''
#include <setjmp.h>
static jmp_buf env;
int main(void) {
    int r = setjmp(env);
    if (r == 0) { longjmp(env, 7); return 1; }
    return r;
}
'''

SETJMP_DEEP = r'''
#include <setjmp.h>
static jmp_buf env;
static volatile int g_depth;
static int g_canary[20];
static int dive(int n) {
    int local = n * 7 + 3;
    g_depth = n;
    g_canary[n] = local;
    if (n == 16) longjmp(env, 42);
    return dive(n + 1) + local;
}
int main(void) {
    int local[32];
    int i;
    for (i = 0; i < 32; i++) local[i] = 1000 + i;
    {
        int r = setjmp(env);
        if (r == 0) { int v = dive(0); (void)v; return 1; }
        if (r != 42) return 2;
        if (g_depth != 16) return 3;
        for (i = 0; i < 17; i++) if (g_canary[i] != i * 7 + 3) return 4;
        for (i = 0; i < 32; i++) if (local[i] != 1000 + i) return 5;
        return 42;
    }
}
'''

VARARG_INT_LL = r'''
#include <stdarg.h>
static int f(int n, ...) {
    va_list ap; int a; long long m;
    va_start(ap, n);
    a = va_arg(ap, int);
    m = va_arg(ap, long long);
    va_end(ap);
    if (a != 3) return 1;
    if (m != 11) return 2;
    return 0;
}
int main(void) { return f(1, 3, 11LL); }
'''

VARARG_STRUCT = r'''
#include <stdarg.h>
struct P { int a, b; };
struct Q { int x, y, z; };
static int f(int n, ...) {
    va_list ap; int a; struct P p; long long m; struct Q q; int b;
    va_start(ap, n);
    a = va_arg(ap, int);
    p = va_arg(ap, struct P);
    m = va_arg(ap, long long);
    q = va_arg(ap, struct Q);
    b = va_arg(ap, int);
    va_end(ap);
    if (a != 3) return 1;
    if (p.a != 5 || p.b != 7) return 2;
    if (m != 11) return 3;
    if (q.x != 13 || q.y != 17 || q.z != 19) return 4;
    if (b != 23) return 5;
    return 0;
}
int main(void) {
    struct P p; struct Q q;
    p.a = 5; p.b = 7;
    q.x = 13; q.y = 17; q.z = 19;
    return f(1, 3, p, 11LL, q, 23);
}
'''

MALLOC_STRESS = r'''
int *malloc(int); void free(int *); int *realloc(int *, int);
int main(void) {
    int *p[2000]; int stamp[2000]; int sz[2000];
    int i, k, r, n, seed, *np;
    for (seed = 1; seed <= 32; seed++) {
        for (i = 0; i < 2000; i++) { p[i]=0; stamp[i]=0; sz[i]=0; }
        r = seed * 7919 + 17;
        for (k = 0; k < 2000; k++) {
            r = (r * 1103515245 + 12345) % 2147483647;
            i = r % 2000;
            if (stamp[i] == 0) {
                n = 8 + (r / 2000) % 400;
                p[i] = malloc(n);
                if (!p[i]) return 10;
                stamp[i] = k + 1; sz[i] = n;
                p[i][0] = stamp[i];
                if (n >= 18) p[i][1] = stamp[i] * 3;
            } else if ((r / 7) % 5 == 0) {
                n = 8 + (r / 11) % 300;
                np = realloc(p[i], n);
                if (!np) return 20;
                if (np[0] != stamp[i]) return 21;
                if (n >= 18 && sz[i] >= 18 && np[1] != stamp[i] * 3) return 22;
                p[i] = np; sz[i] = n;
                if (n >= 18) p[i][1] = stamp[i] * 3;
            } else {
                if (p[i][0] != stamp[i]) return 30;
                if (sz[i] >= 18 && p[i][1] != stamp[i] * 3) return 31;
                free(p[i]); p[i]=0; stamp[i]=0; sz[i]=0;
            }
        }
        for (i = 0; i < 2000; i++) if (stamp[i]) {
            if (p[i][0] != stamp[i]) return 40;
            if (sz[i] >= 18 && p[i][1] != stamp[i] * 3) return 41;
            free(p[i]);
        }
    }
    return 0;
}
'''

# (名称, 源码, 期望 exit, 步数上限)
CASES = [
    ("setjmp 简单往返", SETJMP_SIMPLE, 7, 100_000_000),
    ("setjmp 16 层递归 canary", SETJMP_DEEP, 42, 100_000_000),
    ("varargs int + long long", VARARG_INT_LL, 0, 100_000_000),
    ("varargs struct 按值混合", VARARG_STRUCT, 0, 100_000_000),
    ("malloc/realloc 32×2000 压力", MALLOC_STRESS, 0, 2_000_000_000),
]


def build(name, src):
    safe = name.replace("/", "_").replace(" ", "_")
    path = os.path.join(OUT, safe + ".c")
    out = os.path.join(OUT, safe + ".trv")
    with open(path, "w") as fp:
        fp.write(src)
    cmd = ([TCC] + DEFS + [os.path.relpath(path, ROOT), "-o",
                           os.path.relpath(out, ROOT)] + LIBS)
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=120)
    return out, r


def main():
    os.makedirs(OUT, exist_ok=True)
    passed = failed = 0
    for name, src, want, steps in CASES:
        out, r = build(name, src)
        if r.returncode != 0 or not os.path.exists(out):
            print(f"FAIL {name}: 编译失败 {((r.stdout or '') + (r.stderr or ''))[-200:]}")
            failed += 1
            continue
        rr = subprocess.run([VM, "-m", str(steps), out], cwd=ROOT,
                            capture_output=True, text=True, timeout=120)
        got = rr.returncode
        if got == want:
            print(f"PASS {name}: exit={got}")
            passed += 1
        else:
            print(f"FAIL {name}: got={got} want={want}")
            print((rr.stdout or rr.stderr or "")[-200:])
            failed += 1
    print(f"guest ABI subset: {passed} PASS / {failed} FAIL")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
