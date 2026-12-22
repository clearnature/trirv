/* tests/matrix/abi_callconv.c —— 模块形态矩阵：ABI / 调用约定。

格式与规则见 tests/matrix/README.md。图见 docs/arch/abi-boundary.md；机读表 abi/abi.json、
三方锁 tests/abi_lock.py、HIR 调用签名/sret 负例 tests/cc_hir_f4_lock.py、TRVO 往返
tests/cc_trvo_link.py、C++ ABI tests/t2b3_vroot.py 与 tests/cpp_vcall_agg_ret.py。

读数只用字段值/函数返回值（宿主与 TriRV 的聚合体偏移/对齐不同，不拿 sizeof 或成员地址差当读数）。
*/

struct P { int a; int b; };
struct Q { char c; int n; };
struct R { int a; int b; int c; };
struct N { struct P p; int k; };

static int add2(int a, int b) { return a + b; }
static int sum4(int a, int b, int c, int d) { return a + b + c + d; }
static int sum9(int a, int b, int c, int d, int e, int f, int g, int h, int i) {
    return a + b + c + d + e + f + g + h + i;
}
static int setp(int *p, int v) { *p = v; return *p; }
static struct P makeP(int a, int b) { struct P p; p.a = a; p.b = b; return p; }
static struct R makeR(int a, int b, int c) { struct R r; r.a = a; r.b = b; r.c = c; return r; }
static int takeP(struct P p) { return p.a * 10 + p.b; }
static int takeQ(struct Q q) { return q.c * 10 + q.n; }
static int takeR(struct R r) { return r.a + r.b * 2 + r.c * 3; }
static int takeN(struct N n) { return n.p.a * 100 + n.p.b * 10 + n.k; }
static int modP(struct P p) { p.a = 9; return p.a * 10 + p.b; }

#define MATRIX_SHAPES(X) \
    /* ---- 正例 ---- */ \
    X(abi_scalar_sum4,       sh_scalar_sum4) \
    X(abi_scalar_sum9,       sh_scalar_sum9) \
    X(abi_ptr_write,         sh_ptr_write) \
    X(abi_struct_byval,      sh_struct_byval) \
    X(abi_struct_sret,       sh_struct_sret) \
    X(abi_fnptr_call,        sh_fnptr_call) \
    /* ---- 边界（char/int 混合 / 多字段 sret / 嵌套聚合体 / 按值副本隔离）---- */ \
    X(bnd_abi_mixed_char,    sh_mixed_char) \
    X(bnd_abi_sret_three,    sh_sret_three) \
    X(bnd_abi_nested_agg,    sh_nested_agg) \
    X(bnd_abi_copy_isolat,   sh_copy_isolated)

/* ---- 正例 ---- */
static int sh_scalar_sum4(void) { return sum4(1, 2, 3, 4); }
static int sh_scalar_sum9(void) { return sum9(1, 2, 3, 4, 5, 6, 7, 8, 9); }
static int sh_ptr_write(void) { int x = 0; int r = setp(&x, 11); return (x == 11) * 10 + (r == 11); }
static int sh_struct_byval(void) { struct P p = makeP(4, 2); return takeP(p); }
static int sh_struct_sret(void) { struct P p = makeP(4, 2); return p.a * 10 + p.b; }
static int sh_fnptr_call(void) {
    int (*fp)(int, int) = add2;
    return fp(6, 7);
}

/* ---- 边界 ---- */
static int sh_mixed_char(void) { return sum4('A' % 10, 2, 3, 4); }
static int sh_sret_three(void) { struct R r = makeR(5, 1, 2); return takeR(r); }
static int sh_nested_agg(void) {
    struct N n;
    n.p.a = 1; n.p.b = 2; n.k = 3;
    return takeN(n);
}
static int sh_copy_isolated(void) {
    struct P p = makeP(4, 2);
    int r = modP(p);
    return (r == 92 && p.a == 4 && p.b == 2) ? 1 : 0;
}

#ifdef MATRIX_ONLY
int main(void) { return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void) { MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
