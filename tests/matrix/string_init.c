/* tests/matrix/string_init.c —— 模块形态矩阵：字符串初始化（char 系数组 × 字符串字面量）。

形态矩阵按模块维护，不按缺陷（架构治理硬规则 3）。规则（C11 6.7.9p13–14）：元素类型是 char 系
（plain / signed / unsigned，可带 const）的数组由字符串字面量初始化——逐字符拷入、不足补 NUL；
数组恰好装下字符、装不下结尾 NUL 时不要 NUL；包着它的花括号可省（{ "ab" }）。
两条路径都要对：运行期（局部自动对象，gen_init_at）与静态期（static / 全局，init_encode）。
DEF-INIT-STR-02（2026-12-10）：静态期此前只认 plain char——signed / unsigned char 的 "pq" 被按串地址记重定位
（link error: 重定位越界），成员位置则截成 3 个 tryte 的错值。
穷举版：tests/trirv_cc_init_matrix.py 的 S02 组（12 个形态 × 全局 / 局部 / static）。
动字符串初始化的任一段（声明处的 unwrap_char_str、展开器、gen_init_at、init_encode）时在这里加形状。
*/
struct SU { unsigned char n[3]; int x; };   /* 成员是 char 系数组 */

#define MATRIX_SHAPES(X) \
    /* ---- 正例 ---- */ \
    X(pos_char_local,        sh_char_local) \
    X(pos_uchar_static,      sh_uchar_static) \
    X(pos_schar_static,      sh_schar_static) \
    X(pos_const_uchar_2d,    sh_const_uchar_2d) \
    X(pos_uchar_member,      sh_uchar_member) \
    X(pos_uchar_elided,      sh_uchar_elided) \
    /* ---- 边界 ---- */ \
    X(bnd_uchar_no_nul,      sh_uchar_no_nul) \
    X(bnd_uchar_braced,      sh_uchar_braced) \
    X(bnd_uchar_incomplete,  sh_uchar_incomplete)

/* ---- 正例 ---- */
static int sh_char_local(void){                      /* 运行期路径：三种 char 系都认 */
    char a[6] = "ab"; unsigned char b[4] = "cd"; signed char c[3] = "e";
    volatile char *qa = a; volatile unsigned char *qb = b; volatile signed char *qc = c;
    return (qa[0] - 96) + (qa[1] - 96) * 2 + qa[2] * 3 + qa[5] * 4 + (qb[0] - 96) * 5 + (qb[1] - 96) * 6
         + qb[3] * 7 + (qc[0] - 96) * 8 + qc[2] * 9; }
static int sh_uchar_static(void){                    /* 静态期路径：DEF-INIT-STR-02 的原形态 */
    static unsigned char a4[3] = "pq"; volatile unsigned char *q = a4;
    return (q[0] - 111) + (q[1] - 111) * 2 + q[2] * 3; }
static int sh_schar_static(void){
    static signed char b4[2] = "r"; volatile signed char *q = b4;
    return (q[0] - 111) + q[1] * 2; }
static int sh_const_uchar_2d(void){
    static const unsigned char c4[2][3] = { "st", "u" }; const volatile unsigned char (*q)[3] = c4;
    return (q[0][0] - 111) + (q[0][1] - 111) * 2 + q[0][2] * 3 + (q[1][0] - 111) * 4 + q[1][1] * 5 + q[1][2] * 6; }
static int sh_uchar_member(void){
    static struct SU s = { "pq", 1 }; volatile struct SU *q = &s;
    return (q->n[0] - 111) + (q->n[1] - 111) * 2 + q->n[2] * 3 + q->x * 4; }
static int sh_uchar_elided(void){                    /* 省花括号 + char 系：两个规则叠在一起 */
    static struct SU s[2] = { "ab", 1, "cd", 2 }; volatile struct SU *q = s;
    return (q[0].n[0] - 96) + (q[0].n[1] - 96) * 2 + q[0].n[2] * 3 + q[0].x * 4
         + (q[1].n[0] - 96) * 5 + (q[1].n[1] - 96) * 6 + q[1].n[2] * 7 + q[1].x * 8; }

/* ---- 边界 ---- */
static int sh_uchar_no_nul(void){                    /* 数组恰好装下字符、装不下结尾 NUL：不要 NUL */
    static unsigned char a4[2] = "pq"; volatile unsigned char *q = a4;
    return (q[0] - 111) + (q[1] - 111) * 2; }
static int sh_uchar_braced(void){                    /* 花括号包着的字符串 */
    static unsigned char a4[3] = { "pq" }; volatile unsigned char *q = a4;
    return (q[0] - 111) + (q[1] - 111) * 2 + q[2] * 3; }
static int sh_uchar_incomplete(void){                /* 空维度由串长回填 */
    unsigned char a4[] = "pq"; volatile unsigned char *q = a4;
    return (q[0] - 111) + (q[1] - 111) * 2 + q[2] * 3; }

#ifdef MATRIX_ONLY
int main(void){ return MATRIX_ONLY(); }
#else
#include <stdio.h>
#define MATRIX_RUN(name, fn) printf("%s %d\n", #name, (int)(fn()));
int main(void){ MATRIX_SHAPES(MATRIX_RUN) return 0; }
#endif
