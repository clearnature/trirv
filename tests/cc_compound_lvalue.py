#!/usr/bin/env python3
"""trirv_cc 复合赋值 × 非平凡左值：地址恰求值一次 契约（2026-12-05）。

背景（L6 变异模糊 fz0046 挖出）：复合赋值在解析期展开成
N_ASSIGN{l=lv, s=op, r=Bin(op, lv, r)}，r 与 l 共享同一 lv 节点；通用路径
eval(n->r) 与存储路径各走一遍 lv，`*getp() += 5`、`p[i++] += 1`、`get()->b += …`
的地址副作用执行两次（tri-tcc/宿主一次）。tri-tcc 第二列一直正确，主路线静默错编。

修法：collect_decls 为每个"复合赋值 × 非平凡左值"语句站点分配帧内地址槽
（右值可含调用，t/a 寄存器会被踩）；eval 时地址求一次入槽，两侧左值换成 *槽。
同批：_Complex 的 Bin 落到通用数值路径（声明初始化式 `s = a + b` 等）由静默错编
改诚实拒绝。W4.1d A1 起 `_Complex` 在解析期显式拒绝（`UNSUPPORTED: _Complex`），
原 `_Complex` 复合赋值成功形态全部迁入 C 组拒绝表。

契约：
  A. 运行正确：宿主 gcc 跑同一 C 源取 stdout+exit（8 位），VM 须一致
  B. 编译确定性：同一源连编 5 次产物逐字节相同
  C. 诚实拒绝：报错 + 不出产物
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

# 输出组共用：不链 libc，直接 write 系统调用（宿主与 guest 同一份源）。
HELPERS = r'''
long write(int, const void*, unsigned long);
static void w(const char*s){ long n=0; while(s[n]) n++; write(1,s,n); }
static void wi(long v){
    char b[24]; int i=24; int neg=v<0; unsigned long u;
    if(neg) u=(unsigned long)(-(v+1))+1; else u=(unsigned long)v;
    if(!u) b[--i]='0';
    while(u){ b[--i]=(char)('0'+(int)(u%10)); u/=10; }
    if(neg) b[--i]='-';
    write(1,b+i,(unsigned long)(24-i));
}
static void wl(long v){ wi(v); w("\n"); }
static void wt(long v){ wi(v); w(" "); }
'''

# (标签, 源码)——A 组·exit 口径：返回值须与宿主一致
EXIT_CASES = [
    ("`*getp() += 5`：函数返回指针解引用", """int n = 0; int x = 1;
int* getp(void) { n++; return &x; }
int main(void){ int r = *getp() += 5; return r * 10 + n; }
"""),
    ("`p[f()] += 5`：下标含调用", """int n = 0; int x = 1; int idx = 0;
int f(void) { n++; return idx; }
int main(void){ int* p = &x; int r = p[f()] += 5; return r * 10 + n; }
"""),
    ("`p[f()] += 3 + f()`；`(p[f()] += 2) + (p[f()] *= 2)`", """int n = 0; int x = 1; int idx = 0;
int f(void) { n++; return idx; }
int main(void){ int* p = &x; int r = p[f()] += 3 + f();
int q = (p[f()] += 2) + (p[f()] *= 2); return r * 1000 + q * 10 + n; }
"""),
    ("`get()->b += get()->a`：成员访问含调用", """struct S { int a; int b; };
int n = 0;
struct S g;
struct S* get(void) { n++; return &g; }
int main(void){ get()->a = 4; int r = get()->b += get()->a; return r * 10 + n; }
"""),
    ("循环内 `s += a[idx()] += k`：站点每轮复用同一槽", """int n = 0; int a[4];
int idx(void) { int r = n; n++; return r; }
int main(void){ int i; for (i = 0; i < 4; i++) a[i] = i * 10;
int s = 0; s += a[idx()] += 1; s += a[idx()] += 2; return s * 10 + n; }
"""),
    ("`a[i++] += b[j++] += c`：索引副作用各恰一次", """int a[8], b[8]; int i = 0; int j = 0;
int main(void){ int i0 = i, j0 = j;
int r = a[i++] += b[j++] += 1 + (i0 + j0);
return r * 100 + i * 10 + j + a[0] * 7 + b[0] * 3; }
"""),
    ("对照：`*getp() = 5` 普通赋值 / `(*getp())++` / `++*getp()`（本就一次）", """int n = 0; int x = 1;
int* getp(void) { n++; return &x; }
int main(void){ int r = *getp() = 5; int p = (*getp())++; int q = ++*getp();
return r + p * 10 + q + n; }
"""),
]

# (标签, 源码)——A 组·输出口径：stdout + exit 须与宿主一致（源前拼 HELPERS）
OUT_CASES = [
    ("同站点递归：各帧各槽", r'''int a[64]; int n = 0;
int idx(void) { n++; return n; }
int rec(int d) {
    if (d == 0) return 0;
    int r = a[idx()] += d;
    int q = rec(d - 1);
    return r * 100 + q;
}
int main(void) {
    int r = rec(5);
    w("r="); wt(r); w("n="); wl(n);
    for (int i = 0; i < 8; i++) wt(a[i]);
    w("\n");
    return 0;
}
'''),
    ("嵌套复合赋值 `a[f()] -= (b[f()] *= 2) + 1`", r'''int a[8], b[8]; int i = 0; int n = 0;
int f(void) { n++; return i; }
int main(void) {
    i = 1;
    int s = a[f()] -= (b[f()] *= 2) + 1;
    w("s="); wt(s); w("i="); wt(i); w("a1="); wt(a[1]); w("b1="); wt(b[1]); w("n="); wl(n);
    return 0;
}
'''),
    ("表达式位置全覆盖：实参/return/if/while/for/switch/三目/do/短路/块内", r'''int g[16]; int n = 0; int k = 0;
int f(void) { n++; return k; }
int id(int x) { return x; }
int side(int s) { int r = g[f()] += s; return r; }
int ret1(void) { return g[f()] += 4; }
int main(void) {
    int s = 0;
    s += id(g[f()] += 1);
    w("A s="); wt(s); w("n="); wl(n);
    w("B "); wl(ret1());
    if ((g[f()] += 1) == 6) s += 10;
    g[1] = 7; k = 1;
    while ((g[f()] *= 2) < 100) { }
    for (g[f()] = 0; (g[f()] += 1) < 4; g[f()] += 1) s++;
    switch (g[f()] += 3) { case 8: s += 100; break; default: s += 1000; }
    s += (k == 1) ? (g[f()] += 7) : 0;
    s += (g[f()] += 1) + (g[f()] += 1);
    do { s += 2; } while ((g[f()] -= 1) > 3);
    s += (k == 1) && ((g[f()] += 1) == 4);
    s += (k == 9) && ((g[f()] += 1) == 1);
    s += (k == 9) || ((g[f()] += 1) > 0);
    { int q[3]; q[0] = q[1] = q[2] = 0; q[f()] += 5; q[f()] += 6; s += q[0] + q[1] * 10; }
    w("C s="); wt(s); w("n="); wt(n); w("g0="); wt(g[0]); w("g1="); wl(g[1]);
    w("D "); wl(side(9));
    return 0;
}
'''),
    ("类型面：char/signed char/unsigned char/指针元素/成员/2D/静态局部/VLA", r'''int n = 0; int k = 0;
int f(void) { n++; return k; }
char gc[4]; signed char gs[4]; unsigned char gu[4];
int *gp[4]; int x = 5;
typedef struct { int m; } T;
typedef struct { int a; char c[3]; T t; } S;
typedef struct { int v; int w; } P;
S gs1;
P sp[3];
static int sa[3];
int main(void) {
    char lc[3]; signed char ls[3]; unsigned char lu[3];
    S ls1;
    int m[3][4];
    int q;
    for (int i = 0; i < 3; i++) { lc[i] = 0; ls[i] = 0; lu[i] = 0; }
    for (int i = 0; i < 4; i++) { gc[i] = 0; gs[i] = 0; gu[i] = 0; }
    for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) m[i][j] = 0;
    gs1.a = 0; gs1.t.m = 0; gs1.c[0] = gs1.c[1] = gs1.c[2] = 0;
    ls1.a = 0; ls1.t.m = 0; ls1.c[0] = ls1.c[1] = ls1.c[2] = 0;
    for (int i = 0; i < 3; i++) { sp[i].v = 0; sp[i].w = 0; }
    k = 1;
    lc[f()] += 100; ls[f()] += 100; lu[f()] += 200;
    gc[f()] += 101; gs[f()] += 101; gu[f()] += 201;
    gp[1] = &x - 1;
    gp[f()] += 1;                          /* 指针元素：按 int 缩放 → 指向 x */
    gs1.c[f()] += 102;
    ls1.c[f()] += 103;
    ls1.t.m += (int)lc[f()];
    sp[f()].v += 3; sp[f()].w += 4;
    sp[f()].v += sp[f()].w;
    sa[f()] += 9;
    m[f()][f()] += 7;
    int vl = 2 + k;
    int vla[vl];
    for (int i = 0; i < vl; i++) vla[i] = 0;
    vla[f()] += 11;
    q = *gp[f()] += 40;                    /* gp[1] 现指向 x */
    w("A"); wt(lc[1]); wt(ls[1]); wt(lu[1]); w("\n");
    w("B"); wt(gc[1]); wt(gs[1]); wt(gu[1]); w("\n");
    w("C"); wt(x); wt(q); w("\n");
    w("D"); wt(gs1.c[1]); wt(gs1.t.m); wt(gs1.a); w("\n");
    w("E"); wt(ls1.c[1]); wt(ls1.t.m); wt(ls1.a); w("\n");
    w("F"); wt(sp[1].v); wt(sp[1].w); wt(sa[1]); wt(m[1][1]); wt(vla[1]); wt(n); w("\n");
    return 0;
}
'''),
    ("算术运算符 `+= -= *= /= %=`", r'''int g[16]; int n = 0; int k = 0;
int f(void) { n++; return k; }
int main(void) {
    g[0] = 100;
    long s = 0;
    s = s * 31 + (g[f()] += 7);
    s = s * 31 + (g[f()] -= 30);
    s = s * 31 + (g[f()] *= 3);
    s = s * 31 + (g[f()] /= 5);
    s = s * 31 + (g[f()] %= 13);
    w("s="); wt(s); w("g0="); wt(g[0]); w("n="); wl(n);
    return 0;
}
'''),
    ("叶子函数（此前无帧）：地址无调用但非平凡", r'''int a[8] = {1,2,3,4,5,6,7,8};
typedef struct { int x; int y; } S;
S gs = {10, 20};
int x = 100;
int leaf1(int i) { int r = a[i + 1] += 2; return r; }
int leaf2(int *p, int i) { int r = p[i * 2] -= 3; return r; }
int leaf3(int **pp) { int r = **pp += 4; return r; }
int leaf4(int i) { return gs.x += i; }
int leaf5(int *p) { return (*p) *= 2; }
int leaf6(int i) {
    int v0 = i, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14;
    v1 = i + 1; v2 = i + 2; v3 = i + 3; v4 = i + 4; v5 = i + 5; v6 = i + 6; v7 = i + 7;
    v8 = i + 8; v9 = i + 9; v10 = i + 10; v11 = i + 11; v12 = i + 12; v13 = i + 13; v14 = i + 14;
    a[v0] += v7; a[v1] += v8; a[v2] += v9; a[v3] += v10;
    return v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 + v11 + v12 + v13 + v14 + a[v5] + a[v6];
}
int main(void) {
    int *px = &x;
    int r1 = leaf1(1); int r2 = leaf2(a, 2); int r3 = leaf3(&px); int r4 = leaf4(5);
    int r5 = leaf5(&x); int r6 = leaf6(0);
    wt(r1); wt(r2); wt(r3); wt(r4); wt(r5); wt(r6); wt(x); wt(gs.x); wt(a[1]); w("\n");
    return 0;
}
'''),
    ("VLA 元素 / VMT 形参 / VLA 维度表达式里的复合赋值", r'''int n = 0; int k = 0; int g[4];
int f(void) { n++; return k; }
int vmt(int m, int p[][m]) { int r = p[f()][f()] += 3; return r; }
int body(int nn) {
    int s = 0;
    for (int i = 1; i <= 3; i++) {
        int v[nn + i];
        for (int j = 0; j < nn + i; j++) v[j] = 0;
        k = i;
        v[f()] += i;
        {
            int wl = f() + 1;              /* 维度先定，再清零 */
            int w[wl];
            for (int j = 0; j < wl; j++) w[j] = 0;
            w[f()] += i * 2;
            s += w[i] + v[i];
        }
    }
    k = 1;
    {
        int wl = g[f()] += 2;              /* 维度表达式里的复合赋值 */
        int w[wl];
        w[0] = 5; w[1] = 6; s += w[0] + w[1];
    }
    return s;
}
int main(void) {
    int a[2][3] = {{1,2,3},{4,5,6}};
    int r = vmt(3, a);
    wt(r); wt(a[1][1]); wt(n); w("\n");
    wt(body(2)); wt(n); wt(g[1]); w("\n");
    return 0;
}
'''),
    ("右值含嵌套调用 / struct 按值实参与返回", r'''int g[32]; int n = 0; int k = 0; int c = 3;
int f(void) { n++; return k; }
int h(int x) { return x + 1; }
int add(int x, int y) { return x + y; }
int mul(int x, int y) { return x * y; }
typedef struct { int a[12]; } Big;
Big big(int x) { Big b; for (int i = 0; i < 12; i++) b.a[i] = x + i; return b; }
int sum(Big b) { int s = 0; for (int i = 0; i < 12; i++) s += b.a[i]; return s; }
int main(void) {
    int r = g[f()] += add(h(mul(3, c)), add(mul(c, 5), h(h(c)))) * 2;
    int q = g[f()] += sum(big(7));
    int t = g[f()] += big(3).a[f() + 1];
    wt(r); wt(q); wt(t); wt(n); w("\n");
    return 0;
}
'''),
    ("volatile 左值 / 指针算术缩放", r'''int x = 5; int n = 0;
typedef struct { int a; int b; int c; } S;
S sarr[4];
S *sp[2];
int *getp(void) { n++; return &x; }
int **getpp(void) { n++; static int *q; q = &x; return &q; }
S *getsp(void) { n++; return &sarr[1]; }
int main(void) {
    int r = *getp() += 5;
    int q = **getpp() += 7;
    int wv = getsp()->b += 3;
    int z = *(volatile int*)getp() += 2;
    sp[0] = &sarr[0]; sp[1] = 0;
    int idx = 1;
    sp[idx - 1] += 1;                      /* 按 sizeof(S) 缩放 */
    wt(r); wt(q); wt(wv); wt(z); wt(x); wt(n); w("\n");
    w("sp0==&sarr[1]:"); wl(sp[0] == &sarr[1]);
    return 0;
}
'''),
]


def many_sites(nsite):
    body = "".join("    g[f(%d)] += %d;\n" % (i, (i % 7) + 1) for i in range(nsite))
    nest = "    s += " + "".join("g[f(%d)] += (" % i for i in range(8)) + "100" + ")" * 8 + ";\n"
    nest += "    s = (s * 31 + (g[f(8)] -= (g[f(9)] *= (g[f(10)] += (g[f(11)] /= (g[f(12)] %= (g[f(13)] += 5))))))) % 1000003;\n"
    return ("int g[64]; int n = 0;\nint f(int i) { n++; return i; }\nint main(void) {\n"
            "    int s = 0;\n" + body + nest
            + "    for (int i = 0; i < 64; i++) s = (s * 3 + g[i]) % 1000003;\n"
            "    wt(s); wt(n); w(\"\\n\");\n    return 0;\n}\n")


OUT_CASES.append(("单函数 48 站点 + 8 层嵌套 + 混算符嵌套", many_sites(48)))

# 三值移位模型：`1 << 2` = 1·3² = 9（宿主二进制为 4，不可对拍）；cc 期望值由目标模型给出，
# tri-tcc 第二列同值（2026-12-05 实测）。
TERNARY_ONLY = [
    ("`*getp() <<= 2`（三值移位模型，期望 91）",
     "int n = 0; int x = 1;\nint* getp(void) { n++; return &x; }\n"
     "int main(void){ int r = *getp() <<= 2; return r * 10 + n; }\n", 91),
]

# (标签, 源码, stderr 必含)——C 组：诚实拒绝
NEG = [
    ("复合赋值给右值 `(x + 1) += 2`",
     "int main(void){ int x = 1; int y = (x + 1) += 2; return y; }\n", "lvalue required"),
    ("复合赋值给函数调用结果 `getp() += 1`",
     "int x = 1; int* getp(void) { return &x; }\n"
     "int main(void){ int y = getp() += 1; return y; }\n", "lvalue required"),
    ("复合赋值给数组名 `arr += 1`",
     "int main(void){ int arr[3]; int y = arr += 1; return y; }\n", "lvalue required"),
    ("_Complex 声明初始化式 `s = a + b`（通用数值路径静默错编 → 拒绝）",
     "int main(void){ _Complex double a = {1, 2}; _Complex double b = {3, 4};\n"
     " _Complex double s = a + b; return (int)__real__ s; }\n", "UNSUPPORTED: _Complex"),
    ("_Complex 实参 `id(a + b)`",
     "int id(_Complex double z) { return (int)__real__ z; }\n"
     "int main(void){ _Complex double a = {1, 2}; _Complex double b = {3, 4}; return id(a + b); }\n",
     "UNSUPPORTED: _Complex"),
    # W4.1d A1：原 OUT_CASES 的 _Complex 复合赋值成功形态改判显式拒绝
    ("_Complex 复合赋值 `*getpc() += z1` / `-= mkc()` / `ca[f()] += mkc()`（W4.1d A1 显式拒绝）", r'''
_Complex double gz = {10, 20};
_Complex double ca[3] = {{1,1},{2,2},{3,3}};
int n = 0; int k = 0;
_Complex double *getpc(void) { n++; return &gz; }
int f(void) { n++; return k; }
_Complex double mkc(int re, int im) { _Complex double z; __real__ z = re; __imag__ z = im; return z; }
int main(void) {
    _Complex double z1 = {1, 2};
    _Complex double r = *getpc() += z1;
    wt((int)__real__ r); wt((int)__imag__ r); wt(n); w("\n");
    _Complex double q = *getpc() -= mkc(3, 4);
    wt((int)__real__ q); wt((int)__imag__ q); wt((int)__real__ gz); wt((int)__imag__ gz); wt(n); w("\n");
    k = 1;
    _Complex double wv = ca[f()] += mkc(10, 10);
    wt((int)__real__ wv); wt((int)__imag__ wv); wt((int)__real__ ca[1]); wt((int)__imag__ ca[1]); wt(n); w("\n");
    return 0;
}
''', "UNSUPPORTED: _Complex"),
    ("_Complex 受支持形态不回归：`c = a ± b` / `c = mkc() + mkc()` / `c = f(a, b)` / `d[0] = a + b`（W4.1d A1 显式拒绝）", r'''
_Complex double mkc(int re, int im) { _Complex double z; __real__ z = re; __imag__ z = im; return z; }
_Complex double cadd(_Complex double a, _Complex double b) { return a + b; }
int main(void) {
    _Complex double a = {1, 2};
    _Complex double b = {3, 4};
    _Complex double c;
    c = a + b;
    wt((int)__real__ c); wt((int)__imag__ c); w("\n");
    c = mkc(5, 6) + mkc(7, 8);
    wt((int)__real__ c); wt((int)__imag__ c); w("\n");
    c = cadd(mkc(1, 1), mkc(2, 2));
    c = c - b;
    wt((int)__real__ c); wt((int)__imag__ c); w("\n");
    _Complex double d[2];
    d[1] = a + b;
    wt((int)__real__ d[1]); wt((int)__imag__ d[1]); w("\n");
    return 0;
}
''', "UNSUPPORTED: _Complex"),
]


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fp:
        fp.write(text)
    return path


def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=180, **kw)
    return r.returncode, (r.stdout + r.stderr)


def vm_run(path):
    r = subprocess.run([VM, path], cwd=ROOT, capture_output=True, text=True, timeout=180)
    ex = None
    for ln in r.stderr.splitlines():
        if "exit=" in ln:
            ex = int(ln.split("exit=")[-1].split()[0]) & 0xFF
    out = [l for l in r.stdout.split("\n") if l and not l.startswith("[TriRV C VM]")]
    return ex, out


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    sub = os.path.join(d, "clv")
    os.makedirs(sub, exist_ok=True)
    inc = ["-I", "cpp/c/port"]
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:400]))

    def build(name, src):
        s = put(os.path.join(sub, name + ".c"), src)
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        rc, msg = run([cc, s, trv] + inc)
        return s, trv, rc, msg

    def host_run(src, name, with_inc):
        s = put(os.path.join(sub, name + "_host.c"), src)
        exe = s[:-2]
        if os.path.exists(exe):
            os.remove(exe)
        cmd = [HOSTCC, "-std=gnu11", "-O0", "-w"] + (["-include", "unistd.h"] if with_inc else []) + ["-o", exe, s]
        rc, msg = run(cmd)
        if rc != 0:
            return None, None, msg
        rc, _ = run([exe])
        return rc & 0xFF, None, ""

    # ---------- A1. exit 口径 ----------
    for i, (tag, src) in enumerate(EXIT_CASES):
        name = "e%d" % (i + 1)
        want, _, hmsg = host_run(src, name, False)
        if want is None:
            check(tag, False, "宿主 oracle 编译失败 %s" % hmsg.strip()[-200:])
            continue
        s, trv, rc, msg = build(name, src)
        if rc != 0:
            check(tag, False, "compile rc=%r %s" % (rc, msg.strip()[-200:]))
            continue
        got = vm_run(trv)[0]
        check(tag, got == want, "vm exit=%r host=%r" % (got, want))

    # ---------- A2. stdout + exit 口径 ----------
    for i, (tag, body) in enumerate(OUT_CASES):
        name = "o%d" % (i + 1)
        src = HELPERS + body
        hw = subprocess.run([HOSTCC, "-std=gnu11", "-O0", "-w", "-include", "unistd.h", "-x", "c", "-",
                             "-o", os.path.join(sub, name + "_host")], input=src, text=True,
                            capture_output=True, cwd=ROOT)
        if hw.returncode != 0:
            check(tag, False, "宿主 oracle 编译失败 %s" % hw.stderr.strip()[-200:])
            continue
        hr = subprocess.run([os.path.join(sub, name + "_host")], capture_output=True, text=True, timeout=60)
        want = (hr.returncode & 0xFF, [l for l in hr.stdout.split("\n") if l])
        s, trv, rc, msg = build(name, src)
        if rc != 0:
            check(tag, False, "compile rc=%r %s" % (rc, msg.strip()[-200:]))
            continue
        got = vm_run(trv)
        check(tag, got == want, "vm=%r host=%r" % (got, want))

    # ---------- A3. 三值移位模型（cc 固定期望） ----------
    for i, (tag, src, want) in enumerate(TERNARY_ONLY):
        name = "t%d" % (i + 1)
        s, trv, rc, msg = build(name, src)
        got = vm_run(trv)[0] if rc == 0 else None
        check(tag, rc == 0 and got == want, "rc=%r vm=%r want=%r %s" % (rc, got, want, msg.strip()[-160:]))

    # ---------- B. 编译确定性 ----------
    src = HELPERS + many_sites(48)
    digests = set()
    exits = set()
    fail = None
    for t in range(5):
        s, trv, rc, msg = build("det%d" % t, src)
        if rc != 0:
            fail = "第 %d 次编译失败 rc=%r %s" % (t + 1, rc, msg.strip()[-200:])
            break
        with open(trv, "rb") as fp:
            digests.add(fp.read())
        ex, lines = vm_run(trv)
        exits.add((ex, tuple(lines)))
    if fail:
        check("48 站点程序：连编 5 次", False, fail)
    else:
        check("48 站点程序：连编 5 次产物逐字节相同", len(digests) == 1, "distinct=%d" % len(digests))
        check("48 站点程序：5 次运行输出一致", len(exits) == 1, "variants=%d" % len(exits))

    # ---------- C. 诚实拒绝 ----------
    for i, (tag, src, needle) in enumerate(NEG):
        name = "n%d" % (i + 1)
        s, trv, rc, msg = build(name, src)
        check(tag, rc != 0 and needle in msg and not os.path.exists(trv),
              "rc=%r artifact=%s msg=%r" % (rc, os.path.exists(trv), msg.strip()[-200:]))

    print("trirv_cc 复合赋值 × 非平凡左值契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
