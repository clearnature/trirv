/* tests/matrix/aggregate_init.c —— 模块形态矩阵：聚合体初始化（初始化落位引擎）。

形态矩阵按模块维护，不按缺陷（架构治理硬规则 3；用户 2026-12-10 裁决）。一个模块一个文件，三类形态：
  · 正例 / 边界：写在 MATRIX_SHAPES(X) 里，一个形状一个函数，返回值取 0..255；
    期望值 = clang 编译本文件跑出来的输出，不手写。
  · 错误形态（@reject）：宿主与 trirv_cc 都必须拒绝，注释里是完整程序，`|` 后是 trirv_cc 诊断必须包含的子串。
  · 能力上限（@limit）：宿主接受、trirv_cc 硬报错——放 boundary.c。
运行器：tests/trirv_cc_matrix.py（每个形状在 trirv_cc 上单独编一个程序，VM 退出码与宿主读数逐形状比对）。

这个文件是给人读、给人扩的「代表形态」；逐形态穷举的机器检查在三个套件里：
  tests/trirv_cc_init_designator.py 529 项、trirv_cc_init_matrix.py 464 项、trirv_cc_zero_contract.py 19 项。
动初始化落位引擎（解析 / 脱糖 / 展开任一段）时：在这里加形状（至少 3 正例 + 3 边界），在套件里加穷举，
不变量见 docs/INVARIANTS.md §二，图见 docs/arch/aggregate-init-engine.md。
*/
struct P { int a; int b[3]; };
typedef struct { int p; int q; } IN;
struct O { IN in; int z; };
struct C { int t; struct { int p; int q; }; int z; };       /* 匿名 struct */
struct D { int t; union { int u; int v; }; int z; };         /* 匿名 union */
struct F { int a[2]; struct { int m; int n; } s; int z; };   /* 匿名 struct 作多叶子槽 */
union U { int u; char c[4]; };
union V { char c[4]; int v; };

#define MATRIX_SHAPES(X) \
    /* ---- 正例 ---- */ \
    X(pos_positional,        sh_positional) \
    X(pos_designator,        sh_designator) \
    X(pos_anon_struct,       sh_anon_struct) \
    X(pos_anon_struct_desig, sh_anon_struct_desig) \
    X(pos_anon_union,        sh_anon_union) \
    X(pos_anon_union_desig,  sh_anon_union_desig) \
    X(pos_brace_elision,     sh_brace_elision) \
    X(pos_designator_chain,  sh_designator_chain) \
    X(pos_struct_as_item,    sh_struct_as_item) \
    X(pos_union_switch,      sh_union_switch) \
    X(pos_union_switch_inv,  sh_union_switch_inv) \
    X(pos_array_designator,  sh_array_designator) \
    X(pos_string_init,       sh_string_init) \
    X(pos_compound_literal,  sh_compound_literal) \
    X(pos_static_designated, sh_static_designated) \
    X(pos_2d_array,          sh_2d_array) \
    /* ---- 边界（宿主只给 warning 或刚好贴着规则边） ---- */ \
    X(bnd_array_excess,      sh_array_excess) \
    X(bnd_last_designator,   sh_last_designator) \
    X(bnd_back_then_forward, sh_back_then_forward) \
    X(bnd_union_exhausted,   sh_union_exhausted) \
    X(bnd_union_member_tail, sh_union_member_tail) \
    X(bnd_multi_leaf_slot,   sh_multi_leaf_slot)

/* ---- 正例 ---- */
static int sh_positional(void){ struct P p = { 1, 2, 3, 4 }; return p.a + p.b[0] * 2 + p.b[1] * 3 + p.b[2] * 4; }
static int sh_designator(void){ struct P p = { .b[1] = 5 }; return p.b[1] * 10 + p.a + p.b[0] + p.b[2]; }
static int sh_anon_struct(void){ struct C c = { 1, { 2, 3 }, 4 }; return c.t + c.p * 2 + c.q * 3 + c.z * 4; }
static int sh_anon_struct_desig(void){ struct C c = { .t = 1, .q = 3, .z = 4 }; return c.t + c.p * 2 + c.q * 3 + c.z * 4; }
static int sh_anon_union(void){ struct D d = { 1, { 2 }, 3 }; return d.t + d.u * 2 + d.z * 4; }
static int sh_anon_union_desig(void){ struct D d = { .t = 1, .v = 2, .z = 3 }; return d.t + d.u * 2 + d.z * 4; }
static int sh_brace_elision(void){ struct O o = { 1, 2, 3 }; return o.in.p + o.in.q * 2 + o.z * 3; }
static int sh_designator_chain(void){ struct O o = { .in.q = 8, .z = 2 }; return o.in.p + o.in.q * 2 + o.z * 3; }
static int sh_struct_as_item(void){ IN w = { 5, 6 }; struct O o = { w, 7 }; return o.in.p + o.in.q * 2 + o.z * 3; }
static int sh_union_switch(void){ union U u = { .c = { 1, 2 }, .u = 7 }; return u.u; }
/* U5′：设计器换到另一个成员，前一个成员的初始化整个作废——这里读的是最后写的成员，两边同值 */
static int sh_union_switch_inv(void){ union U u = { .u = 7, .c = { 1 } }; return u.u; }
static int sh_array_designator(void){ int a[6] = { [4] = 9, 1 }; return a[4] * 4 + a[5] * 5; }
static int sh_string_init(void){ char b[6] = "ab"; return (b[1] - b[0]) * 10 + b[2] + b[3] + b[4] + b[5]; }
static int sh_compound_literal(void){ struct P *q = &(struct P){ .b = { 1, 2, 3 } }; return q->b[0] + q->b[1] * 2 + q->b[2] * 3; }
static int sh_static_designated(void){ static struct P g = { .b[0] = 3 }; return g.b[0] * 10 + g.a + g.b[1] + g.b[2]; }
static int sh_2d_array(void){
    int m[2][3] = { { 1 }, { 0, 0, 4 } };
    int r = 0;
    for(int i = 0; i < 2; i++) for(int j = 0; j < 3; j++) r += m[i][j] * (i * 3 + j + 1);
    return r;
}

/* ---- 边界 ---- */
static int sh_array_excess(void){ int a[2] = { 1, 2, 3 }; return a[0] * 10 + a[1]; }            /* 多余项不写 */
static int sh_last_designator(void){ int a[3] = { [2] = 9 }; return a[2] * 10 + a[0]; }
static int sh_back_then_forward(void){ int a[4] = { [2] = 3, [0] = 1, 2 }; return a[0] * 100 + a[1] * 10 + a[2]; }
static int sh_union_exhausted(void){ union U u = { 1, 2 }; return u.u; }                        /* union 耗尽后的多余项 */
static int sh_union_member_tail(void){ union V v = { .c[1] = 3, 4 }; return v.c[1] * 10 + v.c[2]; } /* 续接到成员末 */
static int sh_multi_leaf_slot(void){ struct F f = { 1, 2, 3, 4, 5 }; return f.a[1] + f.s.m * 2 + f.s.n * 3 + f.z * 4; }

/* ---- 错误形态：宿主与 trirv_cc 都必须拒绝 ---- */
/* @reject 数组设计器越界 | array designator index
int a[3] = { [3] = 1 };
int main(void){ volatile int *q = a; return q[0]; }
*/
/* @reject 标量初始化式里的成员设计器 | unknown field
int x = { .a = 1 };
int main(void){ volatile int *q = &x; return *q; }
*/
/* @reject 不存在的成员 | unknown field
struct S { int p; int q; } s = { .r = 1 };
int main(void){ volatile struct S *q = &s; return q->p; }
*/
/* @reject 非数组上用数组设计器 | used on non-array type
struct S { int p; int q; } s = { [0] = 1 };
int main(void){ volatile struct S *q = &s; return q->p; }
*/
/* @reject 数组设计器不是常量 | must be a non-negative integer constant
int main(void){ int n = 1; int a[2] = { [n] = 1 }; volatile int *q = a; return q[0]; }
*/

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
