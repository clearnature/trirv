/* tests/matrix/cond_expr.c —— 模块形态矩阵：条件表达式的结果类型。

形态矩阵按模块维护，不按缺陷（架构治理硬规则 3）。本模块登记 C23 6.5.15 条件表达式
结果类型：两臂整数提升后做常用算术转换；指针两臂取指针；char 两臂提升为 int；
结构体两臂按值拷贝；混合 unsigned / int 取 unsigned。
期望值 = clang -std=c11 编译本文件跑出的读数（宿主 oracle，不手写）；运行器见 tests/trirv_cc_matrix.py。
穷举版套件：tests/trirv_cc_cond_type.py（DEF-COND-TYPE-01，I-33）。
*/
struct S { int a; int b; };

#define MATRIX_SHAPES(X) \
    X(pos_double_arms,   sh_double_arms) \
    X(pos_mixed_arms,    sh_mixed_arms) \
    X(pos_pointer_arms,  sh_pointer_arms) \
    X(bnd_char_promote,  sh_char_promote) \
    X(bnd_struct_value,  sh_struct_value) \
    X(bnd_unsigned_mix,  sh_unsigned_mix)

static int sh_double_arms(void){
    int c = 1; double x = 3, y = 4;
    return _Generic(c ? x : y, double: 1, int: 2, default: 3);
}
static int sh_mixed_arms(void){
    int c = 1;
    return _Generic(c ? 1 : 2.5, double: 1, int: 2, default: 3);
}
static int sh_pointer_arms(void){
    int c = 1, i = 7, j = 8;
    return _Generic(c ? &i : &j, int *: 1, default: 2);
}
static int sh_char_promote(void){
    int c = 1;
    return _Generic(c ? (char)1 : (char)2, int: 1, char: 2, default: 3);
}
static int sh_struct_value(void){
    int c = 1; struct S x = {1, 2}, y = {3, 4};
    struct S z = c ? x : y;
    return z.a * 10 + z.b;
}
static int sh_unsigned_mix(void){
    int c = 1;
    return _Generic(c ? 1 : 2u, unsigned: 1, int: 2, default: 3);
}

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
