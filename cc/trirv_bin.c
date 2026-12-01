#define __TRIRV_NO_BINARY_INT__ 1
/* trirv_bin.c —— B1.0 二进制值语义运行时（TriRV C 方言）。
 *
 * 表示：unsigned long（45 trit）承载 0..2^n-1 的二进制 raw。
 * 所有函数显式取 n（8/16/32/64），内部只用整数 + - * / % 与比较，
 * 不依赖 TriRV 的三值 & | ^ ~ << >>（那些是逐 trit 语义）。
 *
 * 目的：给 `_BinInt(N)` 代码生成/自举 TCC 提供可差分的二进制运算
 * 地基；不是完整 binary C 内存模型（byte 寻址/ELF 在 B2）。
 */
typedef unsigned long bin_uw;

static bin_uw bin_mod(int n)
{
    bin_uw m = 1;
    while (n-- > 0)
        m *= 2;
    return m;
}

bin_uw __bin_mask(bin_uw a, int n)
{
    return a % bin_mod(n);
}

/* 规范表示：raw 是 64-bit 数值（负数 = 2^64+v），低 n 位承载目标类型。
 * 有符号 n<64 时把结果符号扩展到 64 位；无符号只保留 n 位。 */
bin_uw __bin_canon(bin_uw a, int n, int uns)
{
    bin_uw m = bin_mod(n), u = a % m;
    if (!uns && n < 64 && u >= m / 2)
        u += bin_mod(64) - m;
    return u;
}

/* 非 _BinInt 的原生整数（可能是三值负数）转规范 raw。
 * 坑实录：曾写 `bin_uw u = a % m; if (u < 0) u += m;`——u 无符号，
 * 负判断恒假，-1 原样返回 3^45-1，后续 __bin_canon 全错：
 * 负浮点→整数（61.0L→61 修好后 -61.0L 仍坏）、负指数 e→float 的
 * powl 溢出（0.5/0.1/1e-300 常量 e-underflow）都由此而来。
 * 必须用有符号 long 暂存余数再归一。 */
bin_uw __bin_from_native(long a, int n)
{
    bin_uw m = bin_mod(n);
    long r = a % (long)m;
    if (r < 0)
        r += (long)m;
    return (bin_uw)r;
}

bin_uw __bin_add(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return ((a % m) + (b % m)) % m;
}

bin_uw __bin_sub(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return ((a % m) + m - (b % m)) % m;
}

/* 逐位 shift-add，避免 a*b 超过 45-trit 字域（n=64 时乘积可达 2^128）。 */
bin_uw __bin_mul(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n), r = 0;
    int i;
    a %= m;
    b %= m;
    for (i = 0; i < n; i++) {
        if (b % 2)
            r = (r + a) % m;
        b /= 2;
        a = (a * 2) % m;
    }
    return r;
}

static bin_uw bin_bitop(bin_uw a, bin_uw b, int n, int op)
{
    bin_uw r = 0, p = 1;
    int i;
    a %= bin_mod(n);
    b %= bin_mod(n);
    for (i = 0; i < n; i++) {
        bin_uw ba = a % 2, bb = b % 2, bit;
        if (op == 0)
            bit = (ba && bb) ? 1 : 0;          /* AND */
        else if (op == 1)
            bit = (ba || bb) ? 1 : 0;          /* OR  */
        else
            bit = (ba != bb) ? 1 : 0;          /* XOR */
        r += bit * p;
        a /= 2;
        b /= 2;
        p *= 2;
    }
    return r;
}

bin_uw __bin_and(bin_uw a, bin_uw b, int n) { return bin_bitop(a, b, n, 0); }
bin_uw __bin_or (bin_uw a, bin_uw b, int n) { return bin_bitop(a, b, n, 1); }
bin_uw __bin_xor(bin_uw a, bin_uw b, int n) { return bin_bitop(a, b, n, 2); }

bin_uw __bin_not(bin_uw a, int n)
{
    bin_uw m = bin_mod(n);
    return m - 1 - a % m;
}

bin_uw __bin_shl(bin_uw a, int k, int n)
{
    bin_uw m = bin_mod(n);
    if (k >= n)
        return 0;
    a %= m;
    while (k-- > 0)
        a = (a * 2) % m;
    return a;
}

bin_uw __bin_shr(bin_uw a, int k, int n)
{
    if (k >= n)
        return 0;
    a %= bin_mod(n);
    while (k-- > 0)
        a /= 2;
    return a;
}

/* 算术右移：负数按向下取整（clang 对 2 补码的 >> 行为）。 */
bin_uw __bin_sar(bin_uw a, int k, int n)
{
    bin_uw m = bin_mod(n), half = m / 2, q;
    int neg;
    a %= m;
    neg = a >= half;
    if (k >= n)
        return neg ? m - 1 : 0;
    q = a;
    while (k-- > 0) {
        q /= 2;
        if (neg)
            q += half;                       /* 算术右移：每步补符号位 */
    }
    return q % m;
}

/* 无符号二进制除法/取余：bit 提取用原生 / %（值 <2^64，45-trit 字可精确
 * 承载），余数每步 <2b <2^(n+1)，不越过字域。 */
static bin_uw bin_udivmod(bin_uw a, bin_uw b, int n, bin_uw *rem)
{
    bin_uw m = bin_mod(n), pw = 1, q = 0, r = 0;
    int i;
    a %= m;
    b %= m;
    if (!b) {
        *rem = 0;
        return 0;
    }
    for (i = 1; i < n; i++)
        pw *= 2;
    for (;;) {
        r *= 2;
        r += (a / pw) % 2;
        if (r >= b) {
            r -= b;
            q += pw;
        }
        if (pw == 1)
            break;
        pw /= 2;
    }
    *rem = r;
    return q;
}

static bin_uw bin_abs(bin_uw a, bin_uw m, bin_uw half)
{
    return a >= half ? m - a : a;
}

bin_uw __bin_udiv(bin_uw a, bin_uw b, int n)
{
    bin_uw r;
    return bin_udivmod(a, b, n, &r);
}

bin_uw __bin_umod(bin_uw a, bin_uw b, int n)
{
    bin_uw r;
    bin_udivmod(a, b, n, &r);
    return r;
}

/* 有符号除法：C 语义向零截断，余数符号跟被除数。 */
bin_uw __bin_sdiv(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n), half = m / 2, r, q;
    int neg, negb;
    a %= m;
    b %= m;
    neg = a >= half;
    negb = b >= half;
    q = bin_udivmod(bin_abs(a, m, half), bin_abs(b, m, half), n, &r);
    if (neg != negb)
        q = m - q;
    return q % m;
}

bin_uw __bin_smod(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n), half = m / 2, r;
    int neg;
    a %= m;
    b %= m;
    neg = a >= half;
    bin_udivmod(bin_abs(a, m, half), bin_abs(b, m, half), n, &r);
    if (neg)
        r = m - r;
    return r % m;
}

int __bin_eq(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return a % m == b % m ? 1 : 0;
}

int __bin_cmpu(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return a % m < b % m ? 1 : 0;
}

int __bin_cmps(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n), half = m / 2;
    long sa, sb;
    a %= m;
    b %= m;
    sa = a >= half ? (long)(a - m) : (long)a;
    sb = b >= half ? (long)(b - m) : (long)b;
    return sa < sb ? 1 : 0;
}

/* _BinInt 规范 raw → 原生 45-trit 有符号值（指针索引/长度用）。 */
long __bin_to_native(bin_uw a, int n)
{
    bin_uw m = bin_mod(n), half = m / 2;
    a %= m;
    return a >= half ? (long)(a - m) : (long)a;
}
