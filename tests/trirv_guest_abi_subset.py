#!/usr/bin/env python3
"""Guest ABI 可执行子集：setjmp/longjmp、变参、qsort、malloc、深层 include。

A2.2/A2.3/A2.4 的验收套件。所有用例经宿主 tri-tcc + guest 运行库编译成
TRV1，再由 C VM 执行；每个用例**编译两次并逐字节比较 SHA**，两次产物
都执行，以同时验证 ABI 语义和编译器确定性。

覆盖：
  - setjmp 简单/16 层递归 + canary + 64 轮深度/返回值/浮点局部 fuzz；
  - va_list int/long long/double/struct/指针 + 12 组随机布局 fuzz；
  - qsort 结构体回调（排序 + 元素保持 + 回调次数）；
  - malloc/realloc/free 32×2000 与 1×100000 随机压力；
  - 24 层嵌套 #include。
"""
import hashlib
import os
import random
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
OUT = os.path.join(_bootstrap.run_dir(), "guest_abi_subset")
DEEP_INC_DIR = os.path.join(OUT, "deepinc")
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
static double g_fcanary[20];
static int dive(int n) {
    int local = n * 7 + 3;
    double flocal = n * 0.5 + 1.0;
    g_depth = n;
    g_canary[n] = local;
    g_fcanary[n] = flocal;
    if (n == 16) longjmp(env, 42);
    return dive(n + 1) + local;
}
int main(void) {
    int local[32];
    double flocal[16];
    int i;
    for (i = 0; i < 32; i++) local[i] = 1000 + i;
    for (i = 0; i < 16; i++) flocal[i] = i * 0.5 + 1.0;
    {
        int r = setjmp(env);
        if (r == 0) { int v = dive(0); (void)v; return 1; }
        if (r != 42) return 2;
        if (g_depth != 16) return 3;
        for (i = 0; i < 17; i++) if (g_canary[i] != i * 7 + 3) return 4;
        for (i = 0; i < 17; i++) if (g_fcanary[i] != i * 0.5 + 1.0) return 6;
        for (i = 0; i < 32; i++) if (local[i] != 1000 + i) return 5;
        for (i = 0; i < 16; i++) if (flocal[i] != i * 0.5 + 1.0) return 7;
        return 42;
    }
}
'''

SETJMP_FUZZ = r'''
#include <setjmp.h>
static jmp_buf env;
static volatile int g_depth;
static volatile int g_value;
static int dive(int d) {
    double x = d * 1.25;
    int a = d * 7 + 3;
    if (d == g_depth) longjmp(env, g_value);
    return dive(d + 1) + (int)x + a;
}
int main(void) {
    unsigned r = 12345;
    int iter;
    for (iter = 0; iter < 64; iter++) {
        int i;
        double dmain[8];
        int local[16];
        double scalar;
        int v;
        r = (r * 1103515245u + 12345u) % 2147483647u;
        g_depth = (int)(r % 12);
        g_value = (int)(r % 60) + 1;
        scalar = 2.5 + (double)iter;
        for (i = 0; i < 8; i++) dmain[i] = i * 0.5 + 1.0;
        for (i = 0; i < 16; i++) local[i] = 1000 + i;
        v = setjmp(env);
        if (v == 0) { (void)dive(0); return 1; }
        if (v != g_value) return 2;
        for (i = 0; i < 8; i++) if (dmain[i] != i * 0.5 + 1.0) return 3;
        for (i = 0; i < 16; i++) if (local[i] != 1000 + i) return 4;
        if (scalar != 2.5 + (double)iter) return 5;
    }
    return 0;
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

# double 用相等比较验证“传输”；不把 TF45 double→int 的数值舍入问题
# 混进 ABI 断言（该问题已单独记录）。
VARARG_DOUBLE = r'''
#include <stdarg.h>
struct P { int a, b; };
static int f(int n, ...) {
    va_list ap;
    int a; double d; long long l; double e; struct P p;
    va_start(ap, n);
    a = va_arg(ap, int);
    d = va_arg(ap, double);
    l = va_arg(ap, long long);
    e = va_arg(ap, double);
    p = va_arg(ap, struct P);
    va_end(ap);
    if (a != 3) return 1;
    if (d != 2.5) return 2;
    if (l != 11) return 3;
    if (e != 0.75) return 4;
    if (p.a != 7 || p.b != 9) return 5;
    return 0;
}
int main(void) {
    struct P p; p.a = 7; p.b = 9;
    return f(0, 3, 2.5, 11LL, 0.75, p);
}
'''

QSORT_CB = r'''
int qsort(void *, int, int, int (*)(const void *, const void *));
struct E { int key, tag; };
static int calls;
static int cmp(const void *a, const void *b) {
    const struct E *x = a, *y = b;
    calls++;
    if (x->key < y->key) return -1;
    if (x->key > y->key) return 1;
    return 0;
}
int main(void) {
    struct E a[64];
    int i, j, seed = 12345;
    for (i = 0; i < 64; i++) {
        seed = (seed * 1103515245 + 12345) % 2147483647;
        a[i].key = seed % 1000;
        a[i].tag = i;
    }
    qsort(a, 64, sizeof(struct E), cmp);
    for (i = 1; i < 64; i++) if (a[i-1].key > a[i].key) return 1;
    for (i = 0; i < 64; i++) {
        int found = 0;
        for (j = 0; j < 64; j++) if (a[j].tag == i) found = 1;
        if (!found) return 2;
    }
    if (calls < 64) return 3;
    return 0;
}
'''

MALLOC_32X2000 = r'''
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

MALLOC_100K = r'''
int *malloc(int); void free(int *); int *realloc(int *, int);
int main(void) {
    int *p[4096]; int stamp[4096]; int sz[4096];
    int i, k, r, n, seed, *np;
    for (seed = 1; seed <= 1; seed++) {
        for (i = 0; i < 4096; i++) { p[i]=0; stamp[i]=0; sz[i]=0; }
        r = seed * 7919 + 17;
        for (k = 0; k < 100000; k++) {
            r = (r * 1103515245 + 12345) % 2147483647;
            i = r % 4096;
            if (stamp[i] == 0) {
                n = 8 + (r / 4096) % 512;
                p[i] = malloc(n);
                if (!p[i]) return 10;
                stamp[i] = k + 1; sz[i] = n; p[i][0] = stamp[i];
                if (n >= 18) p[i][1] = stamp[i] * 3;
            } else if ((r / 7) % 5 == 0) {
                n = 8 + (r / 11) % 400;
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
        for (i = 0; i < 4096; i++) if (stamp[i]) {
            if (p[i][0] != stamp[i]) return 40;
            if (sz[i] >= 18 && p[i][1] != stamp[i] * 3) return 41;
            free(p[i]);
        }
    }
    return 0;
}
'''


def make_vararg_fuzz():
    """固定种子生成 12 组随机变参布局（int/ll/double/struct/指针）。"""
    rnd = random.Random(1234)
    types = ["int", "long long", "double", "struct P",
             "struct Q", "struct P*"]
    out = ["#include <stdarg.h>", "struct P { int a, b; };",
           "struct Q { int x, y, z; };", ""]
    calls = []
    maindecl = []
    for case in range(12):
        if case == 0:
            seq = ["int", "double", "struct P", "long long", "double"]
        elif case == 1:
            seq = ["double", "struct P*", "struct Q", "long long"]
        elif case == 2:
            seq = ["struct P", "double", "int", "struct Q"]
        else:
            seq = [rnd.choice(types) for _ in range(rnd.randint(3, 7))]
        decl, checks, args = [], [], []
        for idx, t in enumerate(seq):
            code = case * 20 + idx + 1
            if t == "int":
                v = rnd.randint(1, 90)
                decl.append(f"    int v{idx} = va_arg(ap, int);")
                checks.append(f"    if (v{idx} != {v}) return {code};")
                args.append(str(v))
            elif t == "long long":
                v = rnd.randint(1000, 9000)
                decl.append(f"    long long v{idx} = va_arg(ap, long long);")
                checks.append(f"    if (v{idx} != {v}) return {code};")
                args.append(f"{v}LL")
            elif t == "double":
                q = rnd.randint(1, 40)
                lit = f"{q // 4}.{(q % 4) * 25:02d}"
                decl.append(f"    double v{idx} = va_arg(ap, double);")
                checks.append(f"    if (v{idx} != {lit}) return {code};")
                args.append(lit)
            elif t == "struct P":
                a, b = rnd.randint(1, 90), rnd.randint(1, 90)
                name = f"p{case}_{idx}"
                decl.append(f"    struct P v{idx} = va_arg(ap, struct P);")
                checks.append(f"    if (v{idx}.a != {a} || v{idx}.b != {b}) return {code};")
                maindecl.append(f"    struct P {name} = {{ {a}, {b} }};")
                args.append(name)
            elif t == "struct Q":
                a, b, c = (rnd.randint(1, 90) for _ in range(3))
                name = f"q{case}_{idx}"
                decl.append(f"    struct Q v{idx} = va_arg(ap, struct Q);")
                checks.append(f"    if (v{idx}.x != {a} || v{idx}.y != {b} || v{idx}.z != {c}) return {code};")
                maindecl.append(f"    struct Q {name} = {{ {a}, {b}, {c} }};")
                args.append(name)
            elif t == "struct P*":
                a, b = rnd.randint(1, 90), rnd.randint(1, 90)
                name = f"p{case}_{idx}"
                decl.append(f"    struct P *v{idx} = va_arg(ap, struct P *);")
                checks.append(f"    if (!v{idx} || v{idx}->a != {a} || v{idx}->b != {b}) return {code};")
                maindecl.append(f"    struct P {name} = {{ {a}, {b} }};")
                args.append("&" + name)
        out.append(f"static int f{case}(int n, ...) {{")
        out.append("    va_list ap; va_start(ap, n);")
        out.extend(decl)
        out.extend(checks)
        out.append("    va_end(ap); return 0;")
        out.append("}")
        calls.append(f"    if (f{case}(0, {', '.join(args)})) return {case + 1};")
    out.append("int main(void) {")
    out.extend(maindecl)
    out.extend(calls)
    out.append("    return 0;")
    out.append("}")
    return "\n".join(out) + "\n"


DEEP_INCLUDE = '#include "h0.h"\nint main(void) { return DEEP_LAST; }\n'

# (名称, 源码, 期望 exit, 步数上限, 额外编译参数)
CASES = [
    ("setjmp 简单往返", SETJMP_SIMPLE, 7, 100_000_000, []),
    ("setjmp 16 层递归 canary", SETJMP_DEEP, 42, 100_000_000, []),
    ("setjmp 64 轮深度/浮点 fuzz", SETJMP_FUZZ, 0, 200_000_000, []),
    ("varargs int + long long", VARARG_INT_LL, 0, 100_000_000, []),
    ("varargs struct 按值混合", VARARG_STRUCT, 0, 100_000_000, []),
    ("varargs double + struct 混合", VARARG_DOUBLE, 0, 100_000_000, []),
    ("varargs 12 组随机布局 fuzz", make_vararg_fuzz(), 0, 200_000_000, []),
    ("qsort 结构体回调", QSORT_CB, 0, 200_000_000, []),
    ("malloc 32x2000 随机", MALLOC_32X2000, 0, 2_000_000_000, []),
    ("malloc 1x100000 随机", MALLOC_100K, 0, 5_000_000_000, []),
    ("24 层嵌套 include", DEEP_INCLUDE, 24, 10_000_000, ["-I", DEEP_INC_DIR]),
]


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for b in iter(lambda: fp.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def make_deep_include():
    d = os.path.join(OUT, "deepinc")
    os.makedirs(d, exist_ok=True)
    n = 24
    for i in range(n):
        nxt = '#include "h%d.h"\n' % (i + 1) if i + 1 < n else "#define DEEP_LAST 24\n"
        with open(os.path.join(d, "h%d.h" % i), "w") as fp:
            fp.write(nxt + "#define DEEP_%d %d\n" % (i, i))
    return d


def build_twice(name, src, extra):
    safe = name.replace("/", "_").replace(" ", "_")
    srcpath = os.path.join(OUT, safe + ".c")
    with open(srcpath, "w") as fp:
        fp.write(src)
    outs = []
    for attempt in (1, 2):
        out = os.path.join(OUT, safe + ".%d.trv" % attempt)
        cmd = ([TCC] + DEFS + extra +
               [os.path.relpath(srcpath, ROOT), "-o", os.path.relpath(out, ROOT)] +
               LIBS)
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=120)
        if r.returncode != 0 or not os.path.exists(out):
            return None, r, None
        outs.append(out)
    h1, h2 = sha(outs[0]), sha(outs[1])
    if h1 != h2:
        return outs, None, (h1, h2)
    return outs, None, h1


def main():
    os.makedirs(OUT, exist_ok=True)
    make_deep_include()
    passed = failed = 0
    for name, src, want, steps, extra in CASES:
        outs, err, h = build_twice(name, src, extra)
        if outs is None:
            print(f"FAIL {name}: 编译失败 {((err.stdout or '') + (err.stderr or ''))[-200:]}")
            failed += 1
            continue
        if err is None and not isinstance(h, str):
            print(f"FAIL {name}: 双跑 SHA 不一致 {h[0]} != {h[1]}")
            failed += 1
            continue
        ok = True
        for out in outs:
            rr = subprocess.run([VM, "-m", str(steps), out], cwd=ROOT,
                                capture_output=True, text=True, timeout=180)
            if rr.returncode != want:
                print(f"FAIL {name}: {os.path.basename(out)} got={rr.returncode} want={want}")
                ok = False
                break
        if ok:
            print(f"PASS {name}: exit={want} sha={h[:16]} 双跑一致")
            passed += 1
        else:
            failed += 1
    print(f"guest ABI subset: {passed} PASS / {failed} FAIL")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
