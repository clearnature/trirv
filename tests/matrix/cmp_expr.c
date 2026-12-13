/* tests/matrix/cmp_expr.c —— 模块形态矩阵：比较与逻辑运算的结果类型。

C23 6.5.8 / 6.5.9 / 6.5.13 / 6.5.14：关系、相等、逻辑与、逻辑或的结果类型恒为 int，
与操作数类型无关。期望值 = clang -std=c11 编译本文件跑出的读数（宿主 oracle，不手写）。
穷举版套件：tests/trirv_cc_cmp_type.py（DEF-FCMP-TYPE-01，I-34）。
*/
#define MATRIX_SHAPES(X) \
    X(pos_float_generic, sh_float_generic) \
    X(pos_float_store,   sh_float_store) \
    X(pos_float_arith,   sh_float_arith) \
    X(bnd_logical_int,   sh_logical_int) \
    X(bnd_ll_compare,    sh_ll_compare) \
    X(bnd_ptr_compare,   sh_ptr_compare)

static int sh_float_generic(void){
    double a = 1.5, b = 1.5;
    return _Generic(a == b, int: 1, double: 2, default: 3);
}
static int sh_float_store(void){
    double a = 1.5, b = 2.5;
    int r = (a < b);
    return r;
}
static int sh_float_arith(void){
    double a = 1.5, b = 1.5;
    return (int)((a == b) + 7);
}
static int sh_logical_int(void){
    double a = 1.5, b = 2.5, c = 3.5;
    return (a < b) && (b < c);
}
static int sh_ll_compare(void){
    return _Generic(1LL == 2LL, int: 1, long long: 2, default: 3);
}
static int sh_ptr_compare(void){
    int i = 1, j = 2;
    return _Generic(&i == &j, int: 1, int *: 2, default: 3);
}

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
