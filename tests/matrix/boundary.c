/* tests/matrix/boundary.c —— 模块形态矩阵：能力边界（贴着上限的被接受，越过上限的硬报错）。

格式与规则见 tests/matrix/README.md。这一页收的是跨模块的「上限」与硬错误：
设计器链步数、设计器路径层数、设计器展开的槽数（初始化落位引擎）、形参个数（声明符 / 定长表）、
函数式宏形参个数（预处理），以及超出 45 trit 字域的整数字面量（字域上界 = 45 trit 全 2 = 3^45-1；
首个越界值 = 3^45，需要 46 trit；第二原生进制下 12^19 在内、12^20 越界）。
  · MATRIX_SHAPES 里：贴着上限、宿主与 trirv_cc 都必须接受的形状。
  · @reject 块：语义/词法非法形状，宿主与 trirv_cc 都必须拒绝，诊断含标记且不产出文件。
  · @limit 块：宿主接受、trirv_cc 硬报错的形状——必须是诊断 + 非零退出 + 不产出文件，不许静默丢条
    （架构治理硬规则 2）。上限值改了，同一笔改这里。
深层嵌套的两个形状（设计器链 32 步、匿名 struct 嵌套 40 层）由脚本一次性生成后固化在这里；
再生成的式子与 tests/trirv_cc_init_matrix.py 的 chain() / anon() 相同。
没放进来的一个：设计器展开槽数的贴界形状（65536 槽）。65536 个 int 是 590,028 tryte，超过 VM 数据区
（200..262143），编得过也放不下，所以槽数这一项只有越界的 @limit 例。
定长表的超限行为逐表见 docs/arch/m3-fixed-table-lifecycle.md；不变量见 docs/INVARIANTS.md（G-1、I-7、H-2）。
*/
/* ---- 深层嵌套（生成后固化）---- */
/* 设计器链用的嵌套结构体 L0..L33：L0 存值 v，其余各含一个成员 a。正向形状取 L31（32 步链），@limit 取 L32 */
struct L0 { int v; };
struct L1 { struct L0 a; };
struct L2 { struct L1 a; };
struct L3 { struct L2 a; };
struct L4 { struct L3 a; };
struct L5 { struct L4 a; };
struct L6 { struct L5 a; };
struct L7 { struct L6 a; };
struct L8 { struct L7 a; };
struct L9 { struct L8 a; };
struct L10 { struct L9 a; };
struct L11 { struct L10 a; };
struct L12 { struct L11 a; };
struct L13 { struct L12 a; };
struct L14 { struct L13 a; };
struct L15 { struct L14 a; };
struct L16 { struct L15 a; };
struct L17 { struct L16 a; };
struct L18 { struct L17 a; };
struct L19 { struct L18 a; };
struct L20 { struct L19 a; };
struct L21 { struct L20 a; };
struct L22 { struct L21 a; };
struct L23 { struct L22 a; };
struct L24 { struct L23 a; };
struct L25 { struct L24 a; };
struct L26 { struct L25 a; };
struct L27 { struct L26 a; };
struct L28 { struct L27 a; };
struct L29 { struct L28 a; };
struct L30 { struct L29 a; };
struct L31 { struct L30 a; };
struct L32 { struct L31 a; };
struct L33 { struct L32 a; };
/* 设计器路径深度 41（正例，硬上限 41）：匿名 struct 嵌套 40 层，`.v` 一步穿过 40 层 + 自己这一步 */
struct T { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { int v; int w; };};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};}; };

#define MATRIX_SHAPES(X) \
    X(bnd_chain_32, sh_chain_max) \
    X(bnd_path_depth_41, sh_anon_max) \
    X(bnd_params_32, sh_params_32) \
    X(bnd_params_33, sh_params_33) \
    X(bnd_macro_16, sh_macro_16)

/* 设计器链 32 步（上限 32） */
static int sh_chain_max(void){ struct L31 g = { .a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.v = 7 }; volatile struct L31 *q = &g; return q->a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.v; }
/* 匿名 struct 嵌套 40 层；`.v` 之后的 `2` 续接到 w */
static int sh_anon_max(void){ struct T g = { .v = 1, 2 }; volatile struct T *q = &g; return q->v * 10 + q->w; }
/* 函数形参 32 个：DEF-PARAM-01 修前第 33 个起越界写；多单元的 .trvo 导入路径另有上限 32（DEF-TRVO-PARAM-01） */
static int many32(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12, int a13, int a14, int a15, int a16, int a17, int a18, int a19, int a20, int a21, int a22, int a23, int a24, int a25, int a26, int a27, int a28, int a29, int a30, int a31){ return a0 * 100 + a31; }
static int sh_params_32(void){ return many32(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32); }
static int many33(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12, int a13, int a14, int a15, int a16, int a17, int a18, int a19, int a20, int a21, int a22, int a23, int a24, int a25, int a26, int a27, int a28, int a29, int a30, int a31, int a32){ return a0 * 100 + a32; }
static int sh_params_33(void){ return many33(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33); }
/* 函数式宏 16 个形参（上限 16） */
#define M16(p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15) ((p0) + (p1) + (p2) + (p3) + (p4) + (p5) + (p6) + (p7) + (p8) + (p9) + (p10) + (p11) + (p12) + (p13) + (p14) + (p15))
static int sh_macro_16(void){ return M16(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16); }
/* ---- 能力上限：宿主接受、trirv_cc 硬报错 ---- */
/* @limit 设计器链 33 步（上限 32） | designator chain too deep
struct L0 { int v; };
struct L1 { struct L0 a; };
struct L2 { struct L1 a; };
struct L3 { struct L2 a; };
struct L4 { struct L3 a; };
struct L5 { struct L4 a; };
struct L6 { struct L5 a; };
struct L7 { struct L6 a; };
struct L8 { struct L7 a; };
struct L9 { struct L8 a; };
struct L10 { struct L9 a; };
struct L11 { struct L10 a; };
struct L12 { struct L11 a; };
struct L13 { struct L12 a; };
struct L14 { struct L13 a; };
struct L15 { struct L14 a; };
struct L16 { struct L15 a; };
struct L17 { struct L16 a; };
struct L18 { struct L17 a; };
struct L19 { struct L18 a; };
struct L20 { struct L19 a; };
struct L21 { struct L20 a; };
struct L22 { struct L21 a; };
struct L23 { struct L22 a; };
struct L24 { struct L23 a; };
struct L25 { struct L24 a; };
struct L26 { struct L25 a; };
struct L27 { struct L26 a; };
struct L28 { struct L27 a; };
struct L29 { struct L28 a; };
struct L30 { struct L29 a; };
struct L31 { struct L30 a; };
struct L32 { struct L31 a; };
int main(void){ struct L32 g = { .a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.v = 7 }; volatile struct L32 *q = &g; return q->a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.a.v; }
*/
/* @limit 设计器路径深度 42 = 匿名 struct 嵌套 41 层（硬上限 41，用户 2026-12-10 裁决四） | designator nesting depth exceeds 41
struct T41 { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { struct { int v; int w; };};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};};}; };
int main(void){ struct T41 g = { .v = 1, 2 }; volatile struct T41 *q = &g; return q->v * 10 + q->w; }
*/
/* @limit 设计器展开 72000 槽（上限 65536） | designated initializer expands to too many elements
int a[72000] = { [71999] = 1 };
int main(void){ volatile int *q = a; return q[71999] * 10 + q[0]; }
*/
/* @limit 函数式宏 17 个形参（上限 16） | too many macro parameters
#define M17(p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15, p16) ((p0) + (p16))
int main(void){ return M17(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17); }
*/
/* @reject 46 trit 的字面量（3^45，字域上界是 45 trit 全 2） | literal overflow
int main(void){ return 2954312706550833698643ULL; }
*/
/* @reject 聚合体左值复合赋值 struct *= | compound assignment
struct S{ int a; };
int main(void){ struct S s = { 1 }; s *= 1; return s.a; }
*/
/* @reject 聚合体左值复合赋值 union += | compound assignment
union U{ int a; };
int main(void){ union U u; u.a = 1; u += 1; return u.a; }
*/
/* @reject 解引用聚合体复合赋值指针 /= | compound assignment
struct S{ int a; };
int main(void){ struct S s = { 1 }; struct S *p = &s; *p /= 1; return p->a; }
*/

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif

