#define __TRIRV_NO_BINARY_INT__ 1
/* bin.c —— B1.0 二进制值语义运行时（TriRV C 方言）。
 *
 * 表示：unsigned long（40 trit）承载 0..2^n-1 的二进制 raw。
 * 所有函数显式取 n（8/16/32/64），内部只用整数 + - * / % 与比较，
 * 不依赖 TriRV 的三值 & | ^ ~ << >>（那些是逐 trit 语义）。
 *
 * 目的：给 `_BinInt(N)` 代码生成/自举 TCC 提供可差分的二进制运算
 * 地基；不是完整 binary C 内存模型（byte 寻址/ELF 在 B2）。
 *
 * 2026-12-02 性能根修：
 *   - bin_mod 由每次 32/64 次乘 2 改为 2^0..2^64 查表（每个 helper
 *     调用都用到，自举时是最热路径之一）；
 *   - 无符号除法/取余改用原生 / %（操作数 <2^64 < 3^40，精确）；
 *   - n<=32 乘法用原生乘后取模；n=64 拆 32-bit 高低半计算低 64 位；
 *   - 左移用乘法、右移用除法、算术右移用带符号 floor 除法；
 *   - 语义与旧逐位实现逐项一致（bin_runtime 816 项差分验收）。
 *
 * ADR-01 v2（40-trit）悬点（2026-12-29 如实记录）：guest 字 = 3^40 ≈ 1.22e19 < 2^64，
 * 上面「操作数 <2^64 < 3^45 单字精确」的恒等式在 guest 自举侧不再成立——
 * n=64 路径（2^64 查表项、原生 / % 精确除）在 40-trit unsigned long 上会回绕。
 * 宿主列（gcc 编译，bin_uw=64 位）不受影响；guest 自举的 _BinInt(64) /
 * long long 位型语义为已知受损项，待立项重推导（分段或跨字承载）。
 */
typedef unsigned long bin_uw;

/* 2^0..2^64。n=64 时 2^64 < 3^40，单字精确。 */
static bin_uw bin_mod(int n)
{
    static bin_uw p2[65];
    static int ready;
    if (!ready) {
        bin_uw p = 1;
        int i;
        for (i = 0; i <= 63; i++) {
            p2[i] = p;
            p *= 2;   /* 最大 2^63 < 3^40−1：逐倍表全域内精确（旧 2^64 项回绕已退役） */
        }
        ready = 1;
    }
    /* S2 63 位承载（ADR-01 v2 细化，2026-12-30）：2^63−1 < 3^40−1，单字
     * 精确承载 63 位——n=64 的 mod 基取 2^63（有符号语义 |v| < 2^62 全
     * 精确；64 位全域 2^64−1 > 3^40−1 仍超域=最高位损耗如实登记）。
     * MOD 宏 m!=0 分支自然接管，x % 2^63 幂等截断。 */
    return p2[n >= 64 ? 63 : n];
}
#define MOD(x, m) ((m) ? ((x) % (m)) : (bin_uw)(x))

bin_uw __bin_mask(bin_uw a, int n)
{
    return MOD(a, bin_mod(n));
}

/* 混合宽度符号扩展（raw 域，P0-1/W2）：wn 位 raw a 按有符号值语义
 * 重编码到 n 位 raw（n > wn）。全程域内（n ≤ 32；n=64 走哨兵损耗路径，
 * ADR-01 v2 词域口径一致）。raw_n = a（正/零）或 2^n - 2^wn + a（负，
 * 符号位为 1）。调用契约：gen_binop 仅在「两侧有符号、宽度不同」时
 * 发射——无符号/混合符号性提升下窄 raw 恒等（值 mod 2^n = raw），无需
 * 调用。 */
bin_uw __bin_sext(bin_uw a, int wn, int n)
{
    bin_uw mw, mn;
    if (wn <= 0 || wn >= n || n > 64)
        return a;
    mw = bin_mod(wn);
    mn = bin_mod(n);
    a = MOD(a, mw);
    if (a < mw / 2)
        return a;
    return mn - mw + a;   /* n=64：mn=2^63 域内，63 位 sext 精确（S2） */
}


/* 规范表示：raw 是 64-bit 数值（负数 = 2^64+v），低 n 位承载目标类型。
 * 有符号 n<64 时把结果符号扩展到 64 位；无符号只保留 n 位。 */
bin_uw __bin_canon(bin_uw a, int n, int uns)
{
    /* P0-1/W2 统一 raw 域口径：canonical raw 恒 0..2^n-1，纯 mod 2^n
     * 截断；符号解释在读路径（__bin_to_native/__bin_cmps）。旧「有符号
     * 扩展到 64 位 raw」分支（u += bin_mod(64) − m）随 bin_mod(64)=0
     * 哨兵一并退役——哨兵下回绕成 u −= 2^n（s2 取证实证）。窄→宽
     * signed 的值语义由 tccgen 发射 __bin_sext 显式承载。 */
    (void)uns;
    return MOD(a, bin_mod(n));
}

/* 非 _BinInt 的原生整数（可能是三值负数）转规范 raw。
 * 坑实录：曾写 `bin_uw u = a % m; if (u < 0) u += m;`——u 无符号，
 * 负判断恒假，-1 原样返回 3^40-1，后续 __bin_canon 全错：
 * 负浮点→整数（61.0L→61 修好后 -61.0L 仍坏）、负指数 e→float 的
 * powl 溢出（0.5/0.1/1e-300 常量 e-underflow）都由此而来。
 * 必须用有符号 long 暂存余数再归一。 */
bin_uw __bin_from_native(long a, int n)
{
    bin_uw m = bin_mod(n);
    if (!m)
        return (bin_uw)a;   /* n=64 哨兵：x % 2^64 = x 恒等（MOD 宏同语义） */
    long r = a % (long)m;
    if (r < 0)
        r += (long)m;
    return (bin_uw)r;
}

bin_uw __bin_add(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return m ? (MOD(a, m) + MOD(b, m)) % m : a + b;   /* n=64 哨兵恒等 */
}

bin_uw __bin_sub(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return m ? (MOD(a, m) + m - MOD(b, m)) % m : a - b;   /* n=64 哨兵恒等 */
}

/* 低 n 位乘法。
 * n<=32：两个 <2^32 的 raw 乘积 <2^64 < 3^40，原生乘一次再取模；
 * n=64：拆 32-bit 高低半，mod 2^64 只需 al*bl 与 (al*bh+ah*bl) 的低 32 位。 */
bin_uw __bin_mul(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    a = MOD(a, m);
    b = MOD(b, m);
    if (n <= 16)
        return m ? (a * b) % m : a * b;   /* <2^32 <3^40 域内精确 */
    if (n <= 32) {
        /* P0-1/W2：40-trit native 乘回绕——2^64 > 3^40，45 时代
         * 「2^64 < 3^45 单字精确」恒等式失效。16 位基分解：块乘积
         * <2^32、cross <2^33，全程域内。 */
        bin_uw a0 = a % 65536, a1 = (a / 65536) % 65536;
        bin_uw b0 = b % 65536, b1 = (b / 65536) % 65536;
        bin_uw lo = a0 * b0;
        bin_uw cross = a0 * b1 + a1 * b0;          /* <2^33 域内 */
        bin_uw r = lo + (cross % 65536) * 65536;
        return m ? r % m : r;
    }
    {
        /* n=64：哨兵损耗路径（确定性保留 32 分解形态，ADR-01 v2）。 */
        bin_uw m32 = bin_mod(32);
        bin_uw al = a % m32, ah = (a / m32) % m32;
        bin_uw bl = b % m32, bh = (b / m32) % m32;
        bin_uw lo = al * bl;
        bin_uw cross = (al * bh + ah * bl) % m32;
        return m ? (lo + cross * m32) % m : lo + cross * m32;
    }
}

/* S2/B1 层 5 性能：3 位一组 LUT（8x8，纯二进制真值表——与 trit 编码无关，
   raw 的二进制位由 a%8 直接取）。循环 32/3=11 次（n=32）/ 21 次（n=63），
   vs 旧逐位 32/63 次（JAL 分布 bin_bitop 56.9% 主热点）。B1.0 612 项差分兜底。 */
static const unsigned char bin_lut_and[64] = {
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 0, 1, 0, 1, 0, 1,
    0, 0, 2, 2, 0, 0, 2, 2,
    0, 1, 2, 3, 0, 1, 2, 3,
    0, 0, 0, 0, 4, 4, 4, 4,
    0, 1, 0, 1, 4, 5, 4, 5,
    0, 0, 2, 2, 4, 4, 6, 6,
    0, 1, 2, 3, 4, 5, 6, 7 };
static const unsigned char bin_lut_or[64] = {
    0, 1, 2, 3, 4, 5, 6, 7,
    1, 1, 3, 3, 5, 5, 7, 7,
    2, 3, 2, 3, 6, 7, 6, 7,
    3, 3, 3, 3, 7, 7, 7, 7,
    4, 5, 6, 7, 4, 5, 6, 7,
    5, 5, 7, 7, 5, 5, 7, 7,
    6, 7, 6, 7, 6, 7, 6, 7,
    7, 7, 7, 7, 7, 7, 7, 7 };
static const unsigned char bin_lut_xor[64] = {
    0, 1, 2, 3, 4, 5, 6, 7,
    1, 0, 3, 2, 5, 4, 7, 6,
    2, 3, 0, 1, 6, 7, 4, 5,
    3, 2, 1, 0, 7, 6, 5, 4,
    4, 5, 6, 7, 0, 1, 2, 3,
    5, 4, 7, 6, 1, 0, 3, 2,
    6, 7, 4, 5, 2, 3, 0, 1,
    7, 6, 5, 4, 3, 2, 1, 0 };

static bin_uw bin_bitop(bin_uw a, bin_uw b, int n, int op)
{
    const unsigned char *lut = (op == 0) ? bin_lut_and : (op == 1) ? bin_lut_or : bin_lut_xor;
    bin_uw r = 0, p = 1, m = bin_mod(n);
    int rem = n;
    a = MOD(a, m);
    b = MOD(b, m);
    while (rem > 0) {
        unsigned xa = (unsigned)(a % 8), xb = (unsigned)(b % 8);
        r += (bin_uw)lut[xa * 8 + xb] * p;
        a /= 8;
        b /= 8;
        p *= (rem >= 3) ? 8 : ((rem == 2) ? 4 : 2);
        rem -= 3;
    }
    return r;
}

bin_uw __bin_and(bin_uw a, bin_uw b, int n) { return bin_bitop(a, b, n, 0); }
bin_uw __bin_or (bin_uw a, bin_uw b, int n) { return bin_bitop(a, b, n, 1); }
bin_uw __bin_xor(bin_uw a, bin_uw b, int n) { return bin_bitop(a, b, n, 2); }

bin_uw __bin_not(bin_uw a, int n)
{
    bin_uw m = bin_mod(n);
    return m ? m - 1 - a % m : ~a;
}

/* 左移 = 乘 2^k mod 2^n；k>=n 归零，k<=0 为原值。 */
bin_uw __bin_shl(bin_uw a, int k, int n)
{
    if (k >= n)
        return 0;
    if (k <= 0)
        return MOD(a, bin_mod(n));
    return __bin_mul(a, bin_mod(k), n);
}

/* 无符号右移 = 除 2^k（a<2^64<3^40，原生除法精确）。 */
bin_uw __bin_shr(bin_uw a, int k, int n)
{
    if (k >= n)
        return 0;
    a = MOD(a, bin_mod(n));
    if (k <= 0)
        return a;
    return a / bin_mod(k);
}

/* 算术右移：负数按 floor；k>=n 时为 -1/0。 */
bin_uw __bin_sar(bin_uw a, int k, int n)
{
    bin_uw m = bin_mod(n), half = m / 2, p, mag, f;
    int neg;
    a = MOD(a, m);
    neg = a >= half;
    if (k >= n)
        return neg ? (m ? m - 1 : 0) : 0;
    if (k <= 0)
        return a;
    if (!neg)
        return a / bin_mod(k);
    /* a 表示负数，幅值 mag=m-a；floor(-mag/2^k) = -ceil(mag/2^k). */
    p = bin_mod(k);
    mag = m - a;
    f = (mag + p - 1) / p;
    return m - f;
}

/* 无符号除法/取余：canonical raw <2^64 <3^40，原生 / % 即精确二进制
 * 商余（操作数非负）。旧实现逐位 64 次试商，是自举热点之一。 */
static bin_uw bin_udivmod(bin_uw a, bin_uw b, int n, bin_uw *rem)
{
    bin_uw m = bin_mod(n);
    a = MOD(a, m);
    b = MOD(b, m);
    if (!b) {
        *rem = 0;
        return 0;
    }
    *rem = a % b;
    return a / b;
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
    if (!m)
        return a;                       /* n=64：native 恒等（有符号语义损耗，立项已记） */
    a = MOD(a, m);
    b = MOD(b, m);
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
    if (!m)
        return b;                       /* n=64：native 恒等 */
    a = MOD(a, m);
    b = MOD(b, m);
    neg = a >= half;
    bin_udivmod(bin_abs(a, m, half), bin_abs(b, m, half), n, &r);
    if (neg)
        r = m - r;
    return r % m;
}

int __bin_eq(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return MOD(a, m) == MOD(b, m) ? 1 : 0;
}

int __bin_cmpu(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n);
    return MOD(a, m) < MOD(b, m) ? 1 : 0;
}

int __bin_cmps(bin_uw a, bin_uw b, int n)
{
    bin_uw m = bin_mod(n), half = m / 2;
    long sa, sb;
    a = MOD(a, m);
    b = MOD(b, m);
    sa = a >= half ? (long)(a - m) : (long)a;
    sb = b >= half ? (long)(b - m) : (long)b;
    return sa < sb ? 1 : 0;
}

/* _BinInt 规范 raw → 原生 40-trit 有符号值（指针索引/长度用）。 */
long __bin_to_native(bin_uw a, int n)
{
    bin_uw m = bin_mod(n), half = m / 2;
    a = MOD(a, m);
    return a >= half ? (long)(a - m) : (long)a;
}
