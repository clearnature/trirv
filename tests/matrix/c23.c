/* tests/matrix/c23.c —— 模块形态矩阵：C23 关键字 / 属性 / 预处理与类型推断。

格式与规则见 tests/matrix/README.md。宿主列用 clang -std=c23（见 tests/cc_matrix.py 的
C23 模块标准档）；逐特性穷举在 tests/c11_c23_cc.py、tests/c23_features_diff.py 与
tests/corpus/c11_c23/。图/不变量见 docs/arch/m4-c23.md 与 docs/INVARIANTS.md N-M4-6。

读数只依赖值语义，不用 sizeof/指针宽度参与算术（宿主与 TriRV 目标模型不同）。
*/

static_assert(2 + 2 == 4, "c23 matrix static_assert");
_Alignas(16) char c23_align_global = 5;

#define MATRIX_SHAPES(X) \
    /* ---- 正例 ---- */ \
    X(c23_bool_norm,         sh_bool_norm) \
    X(c23_generic_select,    sh_generic_select) \
    X(c23_static_assert,     sh_static_assert) \
    X(c23_typeof_unqual,     sh_typeof_unqual) \
    X(c23_nullptr_cmp,       sh_nullptr_cmp) \
    X(c23_digit_binary,      sh_digit_binary) \
    /* ---- 边界（auto / constexpr / _BitInt / 属性 / bool 数组 / _Alignas）---- */ \
    X(bnd_c23_auto_infer,    sh_auto_infer) \
    X(bnd_c23_constexpr,     sh_constexpr) \
    X(bnd_c23_bitint_small,  sh_bitint_small) \
    X(bnd_c23_attr_unused,   sh_attr_unused) \
    X(bnd_c23_bool_array,    sh_bool_array) \
    X(bnd_c23_alignas_global, sh_alignas_global)

/* ---- 正例 ---- */
static int sh_bool_norm(void) { bool a = 5; bool b = 0; b = 7; return a * 10 + b; }
static int sh_generic_select(void) {
    int x = 1;
    char *p = 0;
    int a = _Generic(x, int: 2, long: 3, default: 4);
    int b = _Generic(p, int: 4, char *: 5, default: 6);
    return a * 10 + b;
}
static int sh_static_assert(void) {
    _Static_assert(3 + 4 == 7, "static assert in function");
    struct S { int x; };
    _Static_assert(sizeof(struct S) > 0, "complete object size");
    return 7;
}
static int sh_typeof_unqual(void) { const int ci = 3; typeof_unqual(ci) u = 4; u = 5; return u; }
static int sh_nullptr_cmp(void) {
    int *p = nullptr;
    int x = 0;
    int *q = &x;
    return (p == nullptr) + (p == 0) * 2 + (q != nullptr) * 4;
}
static int sh_digit_binary(void) {
    int a = 1'000;
    int b = 0b1010;
    return (a == 1000) * 10 + (b == 10) * 3;
}

/* ---- 边界 ---- */
static int sh_auto_infer(void) { auto v = 7; return v; }
static int sh_constexpr(void) { constexpr int c = 9; return c; }
static int sh_bitint_small(void) { _BitInt(8) v = 9; return (int)v; }
static int sh_attr_unused(void) { [[maybe_unused]] int u = 9; int x = 4; return x + 1; }
static int sh_bool_array(void) {
    bool a[3] = { false, true, true };
    return a[0] * 100 + a[1] * 10 + a[2];
}
static int sh_alignas_global(void) { return c23_align_global; }

#ifdef MATRIX_ONLY
int main(void) { return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void) { MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
