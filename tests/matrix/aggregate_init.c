/* tests/matrix/aggregate_init.c —— 模块形态矩阵：聚合体初始化（初始化落位引擎）。

形态矩阵按模块维护，不按缺陷（架构治理硬规则 3；用户 2026-12-10 裁决）。一个模块一个文件，三类形态：
  · 正例 / 边界：写在 MATRIX_SHAPES(X) 里，一个形状一个函数，返回值取 0..255；
    期望值 = clang 编译本文件跑出来的输出，不手写。
  · 错误形态（@reject）：宿主与 trirv_cc 都必须拒绝，注释里是完整程序，`|` 后是 trirv_cc 诊断必须包含的子串。
  · 能力上限（@limit）：宿主接受、trirv_cc 硬报错——放 boundary.c。
运行器：tests/trirv_cc_matrix.py（每个形状在 trirv_cc 上单独编一个程序，VM 退出码与宿主读数逐形状比对）。

这个文件是给人读、给人扩的「代表形态」；逐形态穷举的机器检查在三个套件里：
  tests/trirv_cc_init_designator.py 529 项、trirv_cc_init_matrix.py 632 项（含花括号省略 168）、trirv_cc_zero_contract.py 19 项。
动初始化落位引擎（解析 / 脱糖 / 展开任一段）时：在这里加形状（至少 3 正例 + 3 边界），在套件里加穷举，
不变量见 docs/INVARIANTS.md §二，图见 docs/arch/aggregate-init-engine.md。
*/
struct P { int a; int b[3]; };
typedef struct { int p; int q; } IN;
struct O { IN in; int z; };
struct C { int t; struct { int p; int q; }; int z; };       /* 匿名 struct */
struct D { int t; union { int u; int v; }; int z; };         /* 匿名 union */
struct F { int a[2]; struct { int m; int n; } s; int z; };   /* 匿名 struct 作多叶子槽 */
struct SF { double x; int mark; };                         /* 静态 TF45 叶子与聚合体成员 */
struct CXH { _Complex double z; };
struct CXD { _Complex double z; int tail; };
struct CXA { _Complex double z[2]; };
union CXU { _Complex double z; int tag; };
union U { int u; char c[4]; };
union V { char c[4]; int v; };
/* 花括号省略 / 下一个子对象（C11 6.7.9p17–20）用的类型 */
struct E1 { int x; char n[4]; };                      /* 字符数组成员：字符串可以省花括号落到它 */
struct E2 { char n[3]; };                             /* 首成员是 char 数组 */
struct E3 { int x; int m[2]; };                       /* 多叶子成员：子列表可以省花括号落到它 */
struct E5 { int p; int y; };
struct E6w { struct E5 v; int z; };
struct E6 { int x; struct E6w w; };                   /* 嵌套的聚合体值：src 落到 s.w.v，不落到 s.w */
struct E7 { char n[2][3]; };                          /* 二维 char 数组：字符串按一维落 */
union E8 { struct { char n[4]; int y; } w; int x; };  /* 首成员是聚合体的 union */

/* DEF-FLOAT-STATIC-INIT-01：文件作用域静态叶子与聚合体成员；每个入口函数都读真实对象。 */
static double mat_static_fneg = -3.0;
static double mat_static_i2f = 3;
static struct SF mat_static_member = { -4.0, 2 };
static double mat_static_cond = 1 ? 2.5 : 9.0;
static int mat_static_f2i = (int)-3.9;
static char mat_static_fchar = (char)65.9;
static double mat_static_negzero = -0.0;
/* P5 复数分量是整数载荷；矩阵只读整值组件，Clang 与目标结果相等。含复数聚合体的同级 double raw 边界由 fstatic 专锁验证。 */
static _Complex double mat_static_cx = { 1, 2 };
static struct CXH mat_static_cx_nested = (struct CXH){ { 3, 4 } };
static _Complex double mat_static_cx_array[2] = { { 1, 2 }, { 3, 4 } };
static struct CXD mat_static_cx_sibling = { { 1, 2 }, 3 };
static union CXU mat_static_cx_union = { .z = { 2, 5 } };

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
    X(pos_elide_string,     sh_elide_string) \
    X(pos_elide_struct_arr, sh_elide_struct_arr) \
    X(pos_elide_sublist,    sh_elide_sublist) \
    X(pos_braced_string,    sh_braced_string) \
    X(pos_elide_struct_val,       sh_elide_struct_val) \
    X(pos_static_float_negative,  sh_static_float_negative) \
    X(pos_static_int_to_float,   sh_static_int_to_float) \
    X(pos_static_float_member,   sh_static_float_member) \
    X(pos_static_float_cond,     sh_static_float_cond) \
    X(pos_static_complex_scalar, sh_static_complex_scalar) \
    X(pos_static_complex_nested, sh_static_complex_nested) \
    X(pos_static_complex_array,  sh_static_complex_array) \
    /* ---- 边界（宿主只给 warning 或刚好贴着规则边） ---- */ \
    X(bnd_array_excess,      sh_array_excess) \
    X(bnd_last_designator,   sh_last_designator) \
    X(bnd_back_then_forward, sh_back_then_forward) \
    X(bnd_union_exhausted,   sh_union_exhausted) \
    X(bnd_union_member_tail, sh_union_member_tail) \
    X(bnd_multi_leaf_slot,   sh_multi_leaf_slot) \
    X(bnd_elide_midway,      sh_elide_midway) \
    X(bnd_elide_2d_string,   sh_elide_2d_string) \
    X(bnd_elide_desig_mix,        sh_elide_desig_mix) \
    X(bnd_union_elide,            sh_union_elide) \
    X(bnd_static_float_to_int,    sh_bnd_static_float_to_int) \
    X(bnd_static_float_char_cast, sh_bnd_static_float_char_cast) \
    X(bnd_static_negative_zero,   sh_bnd_static_negative_zero) \
    X(bnd_static_complex_sibling, sh_bnd_static_complex_sibling) \
    X(bnd_static_complex_union,   sh_bnd_static_complex_union) \
    X(bnd_static_local_complex,   sh_bnd_local_static_complex)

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
static int sh_static_float_negative(void){ volatile double *q=&mat_static_fneg; return (int)*q + 5; }
static int sh_static_int_to_float(void){ volatile double *q=&mat_static_i2f; return (int)*q + 4; }
static int sh_static_float_member(void){ volatile struct SF *q=&mat_static_member; return (int)q->x + q->mark * 2 + 5; }
static int sh_static_float_cond(void){ static double v=1 ? 2.5 : 9.0; volatile double *q=&v; return (int)*q + 6; }
static int sh_static_complex_scalar(void){ return (int)__real__ mat_static_cx * 10 + (int)__imag__ mat_static_cx; }
static int sh_static_complex_nested(void){ return (int)__real__ mat_static_cx_nested.z * 10 + (int)__imag__ mat_static_cx_nested.z; }
static int sh_static_complex_array(void){
    return (int)__real__ mat_static_cx_array[0] * 10 + (int)__imag__ mat_static_cx_array[0]
         + (int)__real__ mat_static_cx_array[1] * 10 + (int)__imag__ mat_static_cx_array[1];
}
static int sh_2d_array(void){
    int m[2][3] = { { 1 }, { 0, 0, 4 } };
    int r = 0;
    for(int i = 0; i < 2; i++) for(int j = 0; j < 3; j++) r += m[i][j] * (i * 3 + j + 1);
    return r;
}

/* ---- 正例：花括号省略，项落到「下一个子对象」（DEF-INIT-STR-01；char 系数组的字符串初始化在 string_init.c）----
   位置决策在 init_slot_place：标量落第 pos 个叶子；子列表落从 pos 开始的最大子对象；字符串落从 pos 起第一个 char 数组；
   聚合体值落从 pos 起第一个同定义的聚合体；char 数组的列表首项是字符串 → 整个数组由它填。 */
static int sh_elide_string(void){ struct E1 a[2] = { 1, "ab", { 2, "c" } };
    volatile struct E1 *q = a; return q[0].x + (q[0].n[0] - 96) * 2 + (q[0].n[1] - 96) * 3 + q[1].x * 4 + (q[1].n[0] - 96) * 5; }
static int sh_elide_struct_arr(void){ struct E2 s[2] = { "ab", "cd" };
    volatile struct E2 *q = s; return (q[0].n[0] - 96) + (q[0].n[1] - 96) * 2 + (q[1].n[0] - 96) * 4 + (q[1].n[1] - 96) * 8; }
static int sh_elide_sublist(void){ struct E3 b[2] = { 1, { 7, 8 }, 2, { 9, 10 } };
    volatile struct E3 *q = b; return q[0].x + q[0].m[0] * 2 + q[0].m[1] * 3 + q[1].x * 4 + q[1].m[0] * 5 + q[1].m[1] * 6; }
static int sh_braced_string(void){ struct E1 a[2] = { 1, { "ab" } };        /* 成员位置的 { "ab" }：花括号可省 */
    volatile struct E1 *q = a; return q[0].x + (q[0].n[0] - 96) * 2 + (q[0].n[1] - 96) * 3 + q[1].x * 4; }
static int sh_elide_struct_val(void){ struct E5 src = { 3, 4 }; struct E6 s = { 1, src };
    volatile struct E6 *q = &s; return q->x + q->w.v.p * 2 + q->w.v.y * 3 + q->w.z * 4; }

/* ---- 边界 ---- */
static int sh_elide_midway(void){ int c[2][3] = { 1, 2, { 3 }, { 5, 6 } };   /* 子对象填到一半又来子列表：叶子的花括号标量初始化式 */
    volatile int (*q)[3] = c; return q[0][0] + q[0][1] * 2 + q[0][2] * 3 + q[1][0] * 4 + q[1][1] * 5 + q[1][2] * 6; }
static int sh_elide_2d_string(void){ struct E7 x = { "ab", "cd" };
    volatile struct E7 *q = &x; return (q->n[0][0] - 96) + (q->n[0][1] - 96) * 2 + (q->n[1][0] - 96) * 3 + (q->n[1][1] - 96) * 4; }
static int sh_elide_desig_mix(void){ struct E1 a[2] = { 1, "ab", 2, [1].n[2] = 9 };   /* 设计器与位置项混用：光标与展开器同一判法 */
    volatile struct E1 *q = a; return q[0].x + (q[0].n[0] - 96) * 2 + (q[0].n[1] - 96) * 3 + q[1].x * 4 + q[1].n[2] * 5; }
static int sh_union_elide(void){ union E8 u = { "ab", 5 };
    volatile union E8 *q = &u; return (q->w.n[0] - 96) + (q->w.n[1] - 96) * 2 + q->w.y * 3; }
static int sh_array_excess(void){ int a[2] = { 1, 2, 3 }; return a[0] * 10 + a[1]; }            /* 多余项不写 */
static int sh_last_designator(void){ int a[3] = { [2] = 9 }; return a[2] * 10 + a[0]; }
static int sh_back_then_forward(void){ int a[4] = { [2] = 3, [0] = 1, 2 }; return a[0] * 100 + a[1] * 10 + a[2]; }
static int sh_union_exhausted(void){ union U u = { 1, 2 }; return u.u; }                        /* union 耗尽后的多余项 */
static int sh_union_member_tail(void){ union V v = { .c[1] = 3, 4 }; return v.c[1] * 10 + v.c[2]; } /* 续接到成员末 */
static int sh_multi_leaf_slot(void){ struct F f = { 1, 2, 3, 4, 5 }; return f.a[1] + f.s.m * 2 + f.s.n * 3 + f.z * 4; }
static int sh_bnd_static_float_to_int(void){ volatile int *q=&mat_static_f2i; return *q + 5; }
static int sh_bnd_static_float_char_cast(void){ volatile char *q=&mat_static_fchar; return (unsigned char)*q; }
static int sh_bnd_static_negative_zero(void){ volatile double *q=&mat_static_negzero; return *q ? 1 : 0; }
static int sh_bnd_static_complex_sibling(void){
    return (int)__real__ mat_static_cx_sibling.z * 100 + (int)__imag__ mat_static_cx_sibling.z * 10
         + (int)mat_static_cx_sibling.tail;
}
static int sh_bnd_static_complex_union(void){
    return (int)__real__ mat_static_cx_union.z * 10 + (int)__imag__ mat_static_cx_union.z;
}
static int sh_bnd_local_static_complex(void){
    static _Complex double z = { 5, 6 };
    return (int)__real__ z * 10 + (int)__imag__ z;
}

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
