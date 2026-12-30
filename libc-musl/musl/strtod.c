/* strtod/atof —— musl src/stdlib/strtod.c + atof.c 的三进制原生改编。
 *
 * 定位：C 标准库 ABI 的十进制输入兼容层，不是 TriRV 原生表示层。
 * 原生表示层用十二进制（base12.py）；本文件只为 C 标准库/外部
 * 文本互通保留十进制解析。
 *
 * 与上游差异：
 *   1. 上游经 stdio 内部 __floatscan（shgetc + 精确大数）——TriRV 无 FILE 子系统，
 *      直接字符解析。十进制 → TF40 的换算不在本文件里：
 *      #include "../../cc/declit.c"——与编译器的浮点字面量解析是**同一份源码**
 *      （B4.5-0′，DEF-FPARSE-01；docs/hard-gates.md G-FLOAT-PARSE）。
 *      此前这里是一套 base-10^16 的 96 位十进制大数 + 有损 sticky 走位，自述「≤20 位
 *      有效数字正确舍入」，2026-12-13 VM 实测：恰 20 位有效数字的输入小 10 倍
 *      （98765432109876543210.0 → 9.87e18）、超过累加上限后平局舍错
 *      （16677181699666568.6000 比 .6 少 1 ulp）、100 位的 π 与 20 位的 π 差 1 ulp、
 *      大指数慢到 VM 触顶。测试里的 oracle 是它的转写，跟着一起错。
 *   2. 返回值是 TF40 raw（40-trit 字，guest 视角就是 int）；
 *      musl 的 double 形参/返回值在 TriRV ABI 里就是 TF40 raw，无需编译器浮点支持。
 *   3. 不支持：十六进制浮点 0x1p3（IEEE 位语义的表示层）、errno/ERANGE。
 *      支持：空白、±、inf/infinity/nan（不区分大小写，nan 可带 (...)——括号内容
 *      不校验，与 musl 的 n-char-sequence 校验不同，契约锁定）、十进制、小数点、
 *      e/E 指数。
 *
 * 精度声明（B4.5-0′ 起）：任意长度十进制输入正确舍入——全部有效数字参与，没有位数
 *   上限；舍入 = TF40 的 round-to-nearest 半升（float/float.py:239），与编译器
 *   字面量同源同值。±Inf / ±0 的值域规则（数量级捷径 + 指数检查）在内核里，两边同一条。
 *   内核内部错（容量 / 循环上限 / 除法不变量，按定容推导到不了）返回 NaN——不静默成 0。
 *   主体序列里没有数字分隔符 '（那是源码字面量的 C23 语法）：内核以 allow_sep = 0 调用。
 */

/* 3^39 级常量运行时化（ADR-01 v2 TF40：符号权重 3^39 = 59049×3^29）。
   历史坑实录（TF45 时代）：字面量 > uint64（CValue.i 容器 2^64=1.8e19），
   tri-tcc 前端截断 + 只给 warning。解法：小因子编译期给定，运行时 MUL/ADD
   精确合成（积 < 3^40）。契约：消费前必调 sd_big_init()。 */
int SD_P29  = 68630377364883;          /* 3^29（TF40 尾数字段容量） */
int SD_P10  = 59049;                   /* 3^10（P39 合成因子） */
int SD_P39  = 0;                       /* 3^39 = SD_P29*SD_P10（运行时合成，符号权重） */
int SD_INF  = 0;                       /* +Inf = 59048*SD_P29（运行时合成） */
int SD_NINF = 0;                       /* −Inf = SD_P39+SD_INF（运行时合成） */
int SD_NAN  = 0;                       /* NaN = SD_INF+1（运行时合成） */
int SD_BIG_INIT = 0;

void sd_big_init(void)
{
    if (SD_BIG_INIT) return;
    SD_P39  = SD_P29 * SD_P10;
    SD_INF  = 59048 * SD_P29;
    SD_NINF = SD_P39 + SD_INF;
    SD_NAN  = SD_INF + 1;
    SD_BIG_INIT = 1;
}

/* 十进制 → TF40 的精确内核：与 cc/cc.c 包含的是同一个文件。 */
/* guest 垫片（2026-12-30）：内核入口的 TRV_DL_TRACE 诊断行引用 getenv/fprintf/stderr——
 * 那是宿主编译器侧的诊断面，guest 无 stdio/stdlib。包含点按常量 0 折叠成空语句
 * （trace 在 guest 恒关；宿主两列不经此处，不受影响）。 */
#define getenv(n) 0
#define fprintf(f, s) 0
#define stderr 0
#include "../../cc/declit.c"

/* ---- 解析辅助（字符码点风格，同 strtol_tri）---- */

int sd_isspace(int c)
{
    return c == 32 || c == 9 || c == 10 || c == 11 || c == 12 || c == 13;
}

int sd_low(int c)
{
    if (c >= 65 && c <= 90) return c + 32;
    return c;
}

/* 匹配 "inf"/"infinity"（返回 3 或 8 或 0）与 "nan"（返回 3 或 0） */
int sd_match(const char *s, int kind)
{
    if (kind == 2) {
        if (sd_low(s[0]) == 110 && sd_low(s[1]) == 97 && sd_low(s[2]) == 110) return 3;
        return 0;
    }
    if (sd_low(s[0]) == 105 && sd_low(s[1]) == 110 && sd_low(s[2]) == 102) {
        if (kind == 0) return 3;
        if (sd_low(s[3]) == 105 && sd_low(s[4]) == 110 &&
            sd_low(s[5]) == 105 && sd_low(s[6]) == 116 &&
            sd_low(s[7]) == 121) return 8;
        return 3;
    }
    return 0;
}

int strtod(const char *s, char **end)
{
    const char *start = s;
    TrvDlOut out;
    int neg = 0;
    int i;

    sd_big_init();
    while (sd_isspace(*s)) s++;
    if (*s == 43) s++;
    else if (*s == 45) { neg = 1; s++; }

    /* inf / infinity / nan */
    i = sd_match(s, 1);
    if (i == 0) i = sd_match(s, 0);
    if (i > 0) {
        s = s + i;
        if (end != 0) *end = (char *)s;
        return neg ? SD_NINF : SD_INF;
    }
    if (sd_match(s, 2) == 3) {
        s = s + 3;
        if (*s == 40) {
            const char *q = s + 1;
            while (*q != 41 && *q != 0) q++;
            if (*q == 41) s = q + 1;
        }
        if (end != 0) *end = (char *)s;
        return SD_NAN;
    }

    /* 十进制主体：交给内核（len = -1：以 NUL 结尾）。 */
    if (trv_declit(s, -1, 0, &out)) {
        /* 内核内部错：按定容推导到不了；到了不得静默成 0——返回 NaN。 */
        if (end != 0) *end = (char *)(out.has_digit ? s + out.consumed : start);
        return SD_NAN;
    }
    if (!out.has_digit) {
        /* 一个数字都没有（"."、"+e5"…）：无转换，end = nptr */
        if (end != 0) *end = (char *)start;
        return 0;
    }
    if (end != 0) *end = (char *)(s + out.consumed);   /* 含全零串（-0 / 0.000e99）：合法转换 */
    {
        /* M6 尾单（40-trit 修订）：hi×2^32×2^32 中间量在 guest 回绕（hi 可达 2^32 →
         * 乘积 ≈ 2^96 ≫ 3^40）。改用逐步合成避免中间溢出：先拼 lo 再移 hi（ternary
         * 加法在 mod 3^40 域内精确——所有 < 3^40 的值加法不回绕）。 */
        int raw = (int)(out.lo + out.hi * 4294967296);
        if (neg) raw = raw + SD_P39;                   /* 负零保号，有限值/±Inf 加符号 trit（权重 3^39） */
        return raw;
    }
}

int atof(const char *s)
{
    return strtod(s, 0);
}
