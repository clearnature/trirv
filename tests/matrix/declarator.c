/* tests/matrix/declarator.c —— 模块形态矩阵：声明符文法（递归下降声明符，M2-3a B1）。

格式与规则见 tests/matrix/README.md。逐形态穷举的机器检查在 tests/trirv_cc_declarator.py、
tests/trirv_cc_c_constructs.py、tests/trirv_cc_param_count.py；形参个数的能力边界在 tests/matrix/boundary.c。
不变量见 docs/INVARIANTS.md（G-1 定长表、H-2），图见 docs/arch/m3-pipeline.md ① Parse。
布局不能拿宿主比对（指针 9 tryte 对 8 字节），所以每个形状只用与字长无关的读数。
*/
typedef int F(int, int);
typedef int A3[3];
typedef int (*G)(int (*)(int, int), int);
struct S { int (*f)(int, int); int k; };

#define MATRIX_SHAPES(X) \
    /* ---- 正例 ---- */ \
    X(decl_fnptr,               sh_fnptr) \
    X(decl_fnptr_array,         sh_fnptr_array) \
    X(decl_ptr_to_array,        sh_ptr_to_array) \
    X(decl_fn_type_typedef,     sh_fn_type_typedef) \
    X(decl_block_array_typedef, sh_block_array_typedef) \
    X(decl_multi_declarators,   sh_multi_declarators) \
    X(decl_static_param,        sh_static_param) \
    X(decl_return_ptr_to_array, sh_return_ptr_to_array) \
    X(decl_fnptr_param,         sh_fnptr_param) \
    X(decl_member_fnptr,        sh_member_fnptr) \
    X(decl_qualified_array_param, sh_qualified_array_param) \
    X(decl_ptr_array,           sh_ptr_array) \
    /* ---- 边界（嵌套得更深或形态更绕的声明符） ---- */ \
    X(bnd_fnptr_in_fnptr_sig,   sh_fnptr_in_fnptr_sig) \
    X(bnd_array_typedef_extra_dim, sh_array_typedef_extra_dim) \
    X(bnd_unnamed_proto_param,  sh_unnamed_proto_param)

static int add(int a, int b){ return a + b; }
static int sub(int a, int b){ return a - b; }

/* ---- 正例 ---- */
static int sh_fnptr(void){ int (*fp)(int, int) = add; return fp(3, 4); }
static int sh_fnptr_array(void){ int (*tab[2])(int, int) = { add, sub }; return tab[0](10, 4) * 10 + tab[1](10, 4); }
static int sh_ptr_to_array(void){
    int m[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    int (*p)[3] = m;
    return p[1][2];
}
static int sh_fn_type_typedef(void){ F *q = add; return q(5, 6); }
static int sh_block_array_typedef(void){ A3 a = { 1, 2, 3 }; return a[0] + a[1] * 2 + a[2] * 3; }
static int sh_multi_declarators(void){
    int x = 5, arr[2] = { 6, 7 }, *p = &x, (*pa)[2] = &arr;
    return *p + (*pa)[1];
}
static int take_static(int a[static 3]){ return a[0] + a[2]; }
static int sh_static_param(void){ return take_static((int[]){ 9, 0, 2 }); }
static int (*pick(int m[2][3], int i))[3] { return &m[i]; }
static int sh_return_ptr_to_array(void){
    int m[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    return (*pick(m, 1))[2];
}
static int apply(int (*g)(int, int), int x, int y){ return g(x, y); }
static int sh_fnptr_param(void){ return apply(add, 2, 3); }
static int sh_member_fnptr(void){ struct S s = { add, 4 }; return s.f(s.k, 5); }
static int take_const(const int a[4]){ return a[0] + a[3]; }
static int take_const_dim(int a[const 4]){ return a[0] + a[3]; }
static int sh_qualified_array_param(void){
    return take_const((int[]){ 1, 0, 0, 2 }) + take_const_dim((int[]){ 3, 0, 0, 4 }) * 10;
}
static int sh_ptr_array(void){ int x = 1, y = 2; int *ap[2] = { &x, &y }; return *ap[0] + *ap[1] * 2; }

/* ---- 边界 ---- */
static int apply2(int (*g)(int, int), int x){ return g(x, x); }
static int sh_fnptr_in_fnptr_sig(void){ G gg = apply2; return gg(add, 8); }
static int sh_array_typedef_extra_dim(void){
    A3 m2[2] = { { 1, 2, 3 }, { 4, 5, 6 } };
    return m2[1][0];
}
static int twice(int (*)(int, int), int);                 /* 原型里形参无名 */
static int twice(int (*g)(int, int), int x){ return g(x, x); }
static int sh_unnamed_proto_param(void){ return twice(add, 9); }

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
