/* tests/matrix/type_qualifier.c —— 模块形态矩阵：类型限定词（const / volatile）。

格式与规则见 tests/matrix/README.md。逐形态穷举的机器检查在 tests/trirv_cc_volatile_agg.py（28 项）与
tests/trirv_cc_type_matrix.py（57 项）；volatile 形参表的定长表纪律见 tests/trirv_cc_param_count.py 与
docs/arch/m3-fixed-table-lifecycle.md。不变量见 docs/INVARIANTS.md（G-1、H-2）。

已知缺口（不作为本文件的错误形态）：const 写保护没有做——`const int c = 1; c = 2;` trirv_cc 照编，
见 docs/FEATURE-WIDTH-SUPPORT.md「赋值 / ++ 目标左值检查」一行。
*/
struct S { int a; int b[3]; };
struct M { volatile int v; int k; };
const int CG = 12;

#define MATRIX_SHAPES(X) \
    /* ---- 正例 ---- */ \
    X(qual_volatile_local,     sh_volatile_local) \
    X(qual_volatile_ptr_write, sh_volatile_ptr_write) \
    X(qual_ptr_to_const,       sh_ptr_to_const) \
    X(qual_const_ptr,          sh_const_ptr) \
    X(qual_const_global,       sh_const_global) \
    X(qual_volatile_struct,    sh_volatile_struct) \
    X(qual_volatile_member,    sh_volatile_member) \
    X(qual_volatile_param,     sh_volatile_param) \
    /* ---- 边界（两个限定词叠加、经过函数返回的 volatile 聚合体） ---- */ \
    X(bnd_const_volatile_ptr,  sh_const_volatile_ptr) \
    X(bnd_volatile_agg_read,   sh_volatile_agg_read) \
    X(bnd_const_member_write,  sh_const_member_write)

/* ---- 正例 ---- */
static int sh_volatile_local(void){ volatile int v = 3; v = v + 4; return v; }
static int sh_volatile_ptr_write(void){ int x = 0; volatile int *p = &x; *p = 9; return x; }
static int sh_ptr_to_const(void){ int x = 5; const int *p = &x; return *p; }
static int sh_const_ptr(void){ int x = 1, y = 2; int *const p = &x; *p = 7; return x + y; }
static int sh_const_global(void){ return CG; }
static int sh_volatile_struct(void){ volatile struct S s; s.a = 1; s.b[0] = 2; return s.a * 10 + s.b[0]; }
static int sh_volatile_member(void){ struct M m; m.v = 4; m.k = 3; return m.v * m.k; }
static int addv(volatile int a){ a = a + 2; return a; }
static int sh_volatile_param(void){ return addv(5); }

/* ---- 边界 ---- */
static int sh_const_volatile_ptr(void){
    volatile int x = 1;
    const volatile int *p = &x;
    x = *p + 6;
    return x;
}
static int first(volatile struct S *q){ return q->a; }
static int sh_volatile_agg_read(void){ volatile struct S s; s.a = 8; s.b[0] = 1; return first(&s) + s.b[0]; }
static int sh_const_member_write(void){ struct N { const int c; int k; }; struct N n = { 6, 2 }; return n.c * n.k; }

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
