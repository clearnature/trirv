/* tests/matrix/float.c —— 模块形态矩阵：TF45 浮点数据流（Lower 段 / 发射 / 调用约定）。

格式与规则见 tests/matrix/README.md。逐形态穷举在 tests/cc_float_*.py、tests/float_*.py；
本模块只放宿主 clang 与 trirv_cc→VM 读数一致的跨目标代表形状（读数避开二元/三进制尾数差异，
不使用 sizeof/指针宽度参与算术）。图见 docs/arch/m4-float-dataflow.md，
不变量/门禁见 docs/INVARIANTS.md N-M4-1（已转 M3）与 docs/M4-pending.md 图 2 销项。
*/
static double half(double x) { return x / 2.0; }
static double mix_args(int i, double d, int j, double e) { return i + d + j + e; }

#define MATRIX_SHAPES(X) \
    /* ---- 正例 ---- */ \
    X(float_add_eq,          sh_add_eq) \
    X(float_mul_div,         sh_mul_div) \
    X(float_cmp_rel,         sh_cmp_rel) \
    X(float_mixed_conv,      sh_mixed_conv) \
    X(float_call_return,     sh_call_return) \
    /* ---- 边界（精确小数 / 向零截断 / 形参与返回值跨调用 / 负零比较）---- */ \
    X(bnd_dyadic_eq,         sh_dyadic_eq) \
    X(bnd_trunc_zero,        sh_trunc_zero) \
    X(bnd_mix_call_args,     sh_mix_call_args) \
    X(bnd_neg_zero_cmp,      sh_neg_zero_cmp) \
    X(bnd_negative_unary,    sh_negative_unary)

/* ---- 正例 ---- */
static int sh_add_eq(void) { double a = 1.5, b = 2.5; return (a + b == 4.0) ? 11 : 0; }
static int sh_mul_div(void) {
    double x = 3.0;
    if (!(x * 2.0 == 6.0)) return 1;
    if (!(x / 2.0 == 1.5)) return 2;
    return 3;
}
static int sh_cmp_rel(void) {
    double a = 1.5, b = 2.5;
    int r = 0;
    if (a < b) r += 1;
    if (b > a) r += 2;
    if (a <= a) r += 4;
    if (-0.5 < 0.0) r += 8;
    return r;
}
static int sh_mixed_conv(void) { int i = 3; double d = i + 0.5; return (int)(d * 2.0); }
static int sh_call_return(void) { double h = half(9.0); return (h == 4.5) ? 1 : 0; }

/* ---- 边界 ---- */
static int sh_dyadic_eq(void) { double a = 0.125, b = 0.25; return (a + b == 0.375) ? 12 : 0; }
static int sh_trunc_zero(void) {
    double a = 3.9, b = -3.9;
    return ((int)a == 3 && (int)b == -3) ? 13 : 0;
}
static int sh_mix_call_args(void) {
    double r = mix_args(1, 0.5, 2, 0.25);
    return (int)(r * 4.0);
}
static int sh_neg_zero_cmp(void) {
    double n = -0.0;
    return (n == 0.0) * 10 + (n < 0.0) + (-n == 0.0);
}
static int sh_negative_unary(void) { double a = 2.5; double b = -a; return (b == -2.5) ? 1 : 0; }

#ifdef MATRIX_ONLY
int main(void) { return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void) { MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
