/* stdckdint.h —— ISO C23 7.20 checked integer arithmetic：ckd_add / ckd_sub / ckd_mul。
 *
 * 自包含的可移植实现：不依赖 <limits.h>，不依赖 __builtin_*，除无符号模运算之外不依赖任何
 * 由实现定义的行为。同一份源码编进三列——宿主（二进制补码）、trirv_cc 与 tri-tcc
 * （45-trit 平衡三进制，在 VM 上运行）——给出同一套语义。
 * 三列差分门禁：tests/trirv_stdckdint_diff.py（宿主对 __builtin_*_overflow + Python 精确模型）。
 * 各列经自己的入口找到同一份头（三列同源）：trirv_cc 自举 -I cpp/c/port；tri-tcc 经
 * cpp/c/port_tcc/stdckdint.h 转发（它自带的 tinycc/include/stdckdint.h 走 __tcc_*_overflow，是 64 位
 * 二进制模型，在 45-trit 目标上不对）；宿主构建经 cpp/c/port_host/stdckdint.h 转发（不用工具链恰好
 * 自带的那个——Apple clang 21 自带一个走 __builtin_*_overflow 的）。编译器源码 cc/trirv_arena.c 自用
 * ckd_add 做两处尺寸计算（ADR-45 v2 步骤 2）。
 *
 * 语义（C23 7.20.1）：把 a、b 当作无限精度的整数算出精确结果 E。E 落在 *result 类型的值域内 →
 * 存入 *result、返回 false；否则把「按 *result 位宽回绕」的值存入 *result、返回 true。
 * 三个入口对 result / a / b 各求值一次，表达式的类型是 bool。
 *
 * 支持的结果类型：signed char / unsigned char / short / unsigned short / int / unsigned / long /
 * unsigned long / long long / unsigned long long。plain char 与 _Bool 作结果类型是编译期诊断
 * （_Generic 关联表里没有对应的臂；C23 7.20.1 把它们排除在外，只建议诊断）。枚举类型按它与
 * 底层整数类型的兼容关系落到 int / unsigned 臂——clang 自带的实现同样如此。
 * 操作数可以是任何不宽于 long long 的整数类型（更宽的位精确整数类型不在 C23 7.20.1 的约定之内）。
 *
 * 写法受以下实测事实约束（2026-12-06，VM 运行期）：
 *  · guest 的 char 是 1 tryte = 5 trit（有符号 ±121、无符号 0..242），short/int/long/long long
 *    都是 45 trit；有符号值域对称（没有补码那种多出来的一个负数）。结果类型的值域一律在运行期
 *    从类型自己求（0 赋给该类型的变量再取反），不走 <limits.h>，也不走常量折叠。
 *  · tri-tcc 的常量折叠按 64 位二进制模型——常量表达式里的 ~0ULL 会折成 2^64-1。界值只从
 *    「已赋值 0 的变量」求。
 *  · trirv_cc 在表达式里对 char 族的强转不收窄（(unsigned char)729 仍是 729），只有赋值落回
 *    char 左值时才收窄：回绕值在这里显式取模落进值域，不靠编译器收窄。
 *  · 全程只用无符号模运算、比较、除法；不做越界的有符号 ↔ 无符号转换，不做可能溢出的有符号运算
 *    （宿主 UBSan 下零报告）。
 *  · trirv_cc 不支持宏的 ##：类型分派全靠 _Generic。
 *  · tri-tcc 的 TriRV 目标把 short 当作 int、unsigned short 当作 unsigned（同一类型）：_Generic 的
 *    关联表里不能同时列它们（type match twice）。short 的结果在 tri-tcc 列落到 int 臂，值域相同。
 *  · 有符号值域是否对称看 UMAX 的奇偶：二进制补码的 UMAX 为奇（SMIN = -SMAX - 1），平衡三进制的
 *    UMAX 为偶（SMIN = -SMAX）。
 */
#ifndef PORT_STDCKDINT_H
#define PORT_STDCKDINT_H
#define __STDC_VERSION_STDCKDINT_H__ 202311L

typedef struct { _Bool neg; unsigned long long mag; } tri_ckd_op;        /* 操作数：符号 + 幅值 */
typedef struct { unsigned long long hi; unsigned long long loneg; _Bool wide; } tri_ckd_lim;
/* hi：结果类型的上界（无符号像）；loneg：有符号结果类型的 |SMIN|，无符号结果类型为 0；
 * wide：结果类型与 unsigned long long 同宽——回绕值不必再取模 */
typedef struct { unsigned long long w; _Bool ovf; } tri_ckd_res;         /* E mod Q 的无符号像 + 是否越界 */

/* ---- 各无符号类型的最大值：运行期求，不走常量折叠 ---- */
static inline unsigned long long tri_ckd_umax_uc(void)
{
    unsigned char z = 0;
    z = ~z;                                     /* ~ 在提升后的 int 里算，赋值落回 unsigned char */
    return z;
}
static inline unsigned long long tri_ckd_umax_us(void)
{
    unsigned short z = 0;
    z = ~z;
    return z;
}
static inline unsigned long long tri_ckd_umax_u(void)
{
    unsigned z = 0;
    z = ~z;
    return z;
}
static inline unsigned long long tri_ckd_umax_ul(void)
{
    unsigned long z = 0;
    z = ~z;
    return z;
}
static inline unsigned long long tri_ckd_umax_ull(void)
{
    unsigned long long z = 0;
    z = ~z;
    return z;
}

/* ---- 结果类型的值域 ---- */
static inline tri_ckd_lim tri_ckd_lim_u(unsigned long long umax)
{
    tri_ckd_lim L;
    L.hi = umax;
    L.loneg = 0;
    L.wide = (umax == tri_ckd_umax_ull());
    return L;
}
static inline tri_ckd_lim tri_ckd_lim_s(unsigned long long umax)
{
    tri_ckd_lim L;
    L.hi = umax / 2;
    L.loneg = L.hi + umax % 2;                  /* 奇 UMAX（补码）：|SMIN| = SMAX + 1；偶（三进制）：= SMAX */
    L.wide = (umax == tri_ckd_umax_ull());
    return L;
}

/* ---- 操作数规范化：符号 + 幅值（幅值取无符号像，避开 -LLMIN 的有符号溢出） ---- */
static inline tri_ckd_op tri_ckd_norm_s(long long v)
{
    tri_ckd_op o;
    o.neg = (v < 0);
    o.mag = o.neg ? (0 - (unsigned long long)v) : (unsigned long long)v;
    return o;
}
static inline tri_ckd_op tri_ckd_norm_u(unsigned long long v)
{
    tri_ckd_op o;
    o.neg = 0;
    o.mag = v;
    return o;
}

/* ---- 核心：E = (±m1) + (±m2) 与 E = ±(m1·m2)。w = E mod Q；ovf = E 越出 [−loneg, hi] ---- */
static inline tri_ckd_res tri_ckd_add_core(tri_ckd_op a, tri_ckd_op b, tri_ckd_lim L)
{
    tri_ckd_res r;
    unsigned long long wa = a.neg ? (0 - a.mag) : a.mag;
    unsigned long long wb = b.neg ? (0 - b.mag) : b.mag;
    r.w = wa + wb;
    if (!a.neg && !b.neg) {                     /* E = m1 + m2 ≥ 0：回绕（≥ Q）或越过上界 */
        r.ovf = (r.w < a.mag) || (r.w > L.hi);
    } else if (a.neg && b.neg) {                /* E = -(m1 + m2)：和本身回绕或超过 |SMIN| */
        unsigned long long s = a.mag + b.mag;
        r.ovf = (s < a.mag) || (s > L.loneg);
    } else {                                    /* 一负一非负：|E| = |m1 − m2|，按 E 的符号比界 */
        unsigned long long d = (a.mag >= b.mag) ? (a.mag - b.mag) : (b.mag - a.mag);
        _Bool pos = a.neg ? (b.mag > a.mag) : (a.mag >= b.mag);
        r.ovf = pos ? (d > L.hi) : (d > L.loneg);
    }
    return r;
}

static inline tri_ckd_res tri_ckd_sub_core(tri_ckd_op a, tri_ckd_op b, tri_ckd_lim L)
{
    if (b.mag != 0) b.neg = !b.neg;             /* 减去一个数 = 加上它的相反数；0 的符号无所谓 */
    return tri_ckd_add_core(a, b, L);
}

static inline tri_ckd_res tri_ckd_mul_core(tri_ckd_op a, tri_ckd_op b, tri_ckd_lim L)
{
    tri_ckd_res r;
    _Bool neg = (a.neg != b.neg);
    unsigned long long lim = neg ? L.loneg : L.hi;
    unsigned long long p = a.mag * b.mag;       /* |E| mod Q */
    if (a.mag == 0 || b.mag == 0) r.ovf = 0;
    else r.ovf = (a.mag > lim / b.mag);         /* m1·m2 > lim ⟺ m1 > ⌊lim / m2⌋（m2 ≥ 1） */
    r.w = neg ? (0 - p) : p;
    return r;
}

/* ---- 落值：先按结果类型的位宽取模，再在无转换越界的前提下得到有符号值 ---- */
static inline unsigned long long tri_ckd_mod(tri_ckd_lim L, unsigned long long w)
{
    if (L.wide) return w;
    return w % (L.loneg ? (L.hi + L.loneg + 1) : (L.hi + 1));
}
static inline long long tri_ckd_sval(tri_ckd_lim L, unsigned long long w)   /* w 须已取模 */
{
    unsigned long long k;
    if (w <= L.hi) return (long long)w;
    k = L.wide ? (~w + 1) : (L.hi + L.loneg + 1) - w;     /* |值| = M − w */
    if (k <= L.hi) return -(long long)k;
    return -(long long)L.hi - 1;                          /* 仅补码：k = SMAX + 1 → SMIN */
}

static inline _Bool tri_ckd_put_sc(signed char *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (signed char)tri_ckd_sval(L, tri_ckd_mod(L, x.w));
    return x.ovf;
}
static inline _Bool tri_ckd_put_uc(unsigned char *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (unsigned char)tri_ckd_mod(L, x.w);
    return x.ovf;
}
static inline _Bool tri_ckd_put_s(short *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (short)tri_ckd_sval(L, tri_ckd_mod(L, x.w));
    return x.ovf;
}
static inline _Bool tri_ckd_put_us(unsigned short *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (unsigned short)tri_ckd_mod(L, x.w);
    return x.ovf;
}
static inline _Bool tri_ckd_put_i(int *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (int)tri_ckd_sval(L, tri_ckd_mod(L, x.w));
    return x.ovf;
}
static inline _Bool tri_ckd_put_u(unsigned *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (unsigned)tri_ckd_mod(L, x.w);
    return x.ovf;
}
static inline _Bool tri_ckd_put_l(long *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (long)tri_ckd_sval(L, tri_ckd_mod(L, x.w));
    return x.ovf;
}
static inline _Bool tri_ckd_put_ul(unsigned long *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = (unsigned long)tri_ckd_mod(L, x.w);
    return x.ovf;
}
static inline _Bool tri_ckd_put_ll(long long *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = tri_ckd_sval(L, tri_ckd_mod(L, x.w));
    return x.ovf;
}
static inline _Bool tri_ckd_put_ull(unsigned long long *r, tri_ckd_lim L, tri_ckd_res x)
{
    *r = tri_ckd_mod(L, x.w);
    return x.ovf;
}

#ifdef __TINYC__
#define TRI_CKD_ARM_LIM_S                       /* tri-tcc：short 即 int，不能重复列 */
#define TRI_CKD_ARM_PUT_S
#define TRI_CKD_ARM_LIM_US                       /* tri-tcc：unsigned short 即 unsigned，同理 */
#define TRI_CKD_ARM_PUT_US
#define TRI_CKD_ARM_NORM_US(x)
#else
#define TRI_CKD_ARM_LIM_S short: tri_ckd_lim_s(tri_ckd_umax_us()),
#define TRI_CKD_ARM_PUT_S short: tri_ckd_put_s,
#define TRI_CKD_ARM_LIM_US unsigned short: tri_ckd_lim_u(tri_ckd_umax_us()),
#define TRI_CKD_ARM_PUT_US unsigned short: tri_ckd_put_us,
#define TRI_CKD_ARM_NORM_US(x) unsigned short: tri_ckd_norm_u(x),
#endif

#define TRI_CKD_NORM(x) _Generic(x, \
    unsigned char: tri_ckd_norm_u(x), TRI_CKD_ARM_NORM_US(x) \
    unsigned: tri_ckd_norm_u(x), \
    unsigned long: tri_ckd_norm_u(x), unsigned long long: tri_ckd_norm_u(x), default: tri_ckd_norm_s(x))
#define TRI_CKD_LIM(result) _Generic(*(result), \
    signed char: tri_ckd_lim_s(tri_ckd_umax_uc()), unsigned char: tri_ckd_lim_u(tri_ckd_umax_uc()), \
    TRI_CKD_ARM_LIM_S \
    TRI_CKD_ARM_LIM_US \
    int: tri_ckd_lim_s(tri_ckd_umax_u()), unsigned: tri_ckd_lim_u(tri_ckd_umax_u()), \
    long: tri_ckd_lim_s(tri_ckd_umax_ul()), unsigned long: tri_ckd_lim_u(tri_ckd_umax_ul()), \
    long long: tri_ckd_lim_s(tri_ckd_umax_ull()), unsigned long long: tri_ckd_lim_u(tri_ckd_umax_ull()))
#define TRI_CKD_PUT(result) _Generic(*(result), \
    signed char: tri_ckd_put_sc, unsigned char: tri_ckd_put_uc, \
    TRI_CKD_ARM_PUT_S \
    TRI_CKD_ARM_PUT_US \
    int: tri_ckd_put_i, unsigned: tri_ckd_put_u, \
    long: tri_ckd_put_l, unsigned long: tri_ckd_put_ul, \
    long long: tri_ckd_put_ll, unsigned long long: tri_ckd_put_ull)

/* 三个入口各只求值 result / a / b 一次（_Generic 的控制表达式不求值），表达式的类型是 bool。 */
#define ckd_add(result, a, b) \
    TRI_CKD_PUT(result)((result), TRI_CKD_LIM(result), \
                        tri_ckd_add_core(TRI_CKD_NORM(a), TRI_CKD_NORM(b), TRI_CKD_LIM(result)))
#define ckd_sub(result, a, b) \
    TRI_CKD_PUT(result)((result), TRI_CKD_LIM(result), \
                        tri_ckd_sub_core(TRI_CKD_NORM(a), TRI_CKD_NORM(b), TRI_CKD_LIM(result)))
#define ckd_mul(result, a, b) \
    TRI_CKD_PUT(result)((result), TRI_CKD_LIM(result), \
                        tri_ckd_mul_core(TRI_CKD_NORM(a), TRI_CKD_NORM(b), TRI_CKD_LIM(result)))

#endif /* PORT_STDCKDINT_H */
