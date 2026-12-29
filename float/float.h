/* float.h —— TF 三进制浮点的 C 实现（P2）。
 * 与 float.py 逐位对齐；Python 版作差分 oracle。
 * freg 存 TF40 的 40-trit raw（分离表示 (sign,mant,exp3) 的无损打包）。
 * 穿透模型：mant 走宿主 FPU（恒在 [1,3)），exp3 走整数 ALU。
 *
 * 作为头文件被 vm.c #include（单翻译单元，无链接烦恼）。
 */
#ifndef TRIRV_FLOAT_H
#define TRIRV_FLOAT_H
#include <math.h>
#include <stdint.h>

/* ---- TF40 常量：1 符号 + 10 阶码 + 29 尾数 = 40 trit（ADR-01 v2） ---- */
#define TF40_EXP_TRITS 10
#define TF40_MANT_TRITS 29
#define TF40_BIAS 29524                 /* (3^10-1)/2 */
#define TF40_MAX_EXP 59048              /* 3^10 - 1 */
#define TF40_P_MANT 68630377364883ULL /* 3^29 */
#define TF40_P_NORM 22876792454961ULL  /* 3^28 */
#define TF40_P_SIGN 0                    /* 3^39≈4.05e18，运行时用 POW3[39] */

/* 说明：3^29=68630377364883 < 2^64(1.8e19)，可用 uint64。
 * 各档位权重统一用 __uint128_t POW3[]（由 vm.c 传入，按需查表）。
 * 为避免重复定义，本头文件的函数接收 POW3 表指针。 */

typedef struct {
    __uint128_t P_MANT, P_NORM, P_SIGN;  /* 3^mant, 3^(mant-1), 3^(exp+mant) */
    __uint128_t ZERO_POS, ZERO_NEG, INF_POS, INF_NEG, QNAN;
    long bias, max_exp;                   /* P3：档位参数化，替代硬编码 TF40_* 宏 */
    int mant_trits;
} TFFmt;

static inline void tf40_init(TFFmt *f, const __uint128_t *POW3) {
    f->P_MANT = POW3[TF40_MANT_TRITS];
    f->P_NORM = POW3[TF40_MANT_TRITS - 1];
    f->P_SIGN = POW3[TF40_EXP_TRITS + TF40_MANT_TRITS];
    f->bias = TF40_BIAS;
    f->max_exp = TF40_MAX_EXP;
    f->mant_trits = TF40_MANT_TRITS;
    f->ZERO_POS = 0;
    f->ZERO_NEG = f->P_SIGN;
    f->INF_POS = (__uint128_t)TF40_MAX_EXP * f->P_MANT;
    f->INF_NEG = f->P_SIGN + f->INF_POS;
    f->QNAN = f->INF_POS + 1;
}

/* P3：TF20 档位 = 1 符号 + 5 阶码 + 14 尾数 = 20 trit（wasm f32 对应）。
 * 与 TF40 共用同一套 tf_* 函数，仅格式常量不同——这是档位参数化的意义。 */
#define TF20_EXP_TRITS 5
#define TF20_MANT_TRITS 14
#define TF20_BIAS 121                    /* (3^5-1)/2 */
#define TF20_MAX_EXP 242                 /* 3^5 - 1 */
static inline void tf20_init(TFFmt *f, const __uint128_t *POW3) {
    f->P_MANT = POW3[TF20_MANT_TRITS];
    f->P_NORM = POW3[TF20_MANT_TRITS - 1];
    f->P_SIGN = POW3[TF20_EXP_TRITS + TF20_MANT_TRITS];
    f->bias = TF20_BIAS;
    f->max_exp = TF20_MAX_EXP;
    f->mant_trits = TF20_MANT_TRITS;
    f->ZERO_POS = 0;
    f->ZERO_NEG = f->P_SIGN;
    f->INF_POS = (__uint128_t)TF20_MAX_EXP * f->P_MANT;
    f->INF_NEG = f->P_SIGN + f->INF_POS;
    f->QNAN = f->INF_POS + 1;
}

/* raw → (s, E, M)：s∈{0,1}, E 阶码, M 尾数整数 */
typedef struct { int s; long E; __uint128_t M; } TFParts;
static inline TFParts tf_parts(const TFFmt *f, __uint128_t raw) {
    TFParts p;
    p.s = (int)(raw / f->P_SIGN);
    __uint128_t rest = raw % f->P_SIGN;
    p.E = (long)(rest / f->P_MANT);
    p.M = rest % f->P_MANT;
    return p;
}

/* M/P_NORM 的正确舍入 double（对齐 Python int.__truediv__）。
 * 直接 (double)M/(double)P 会把 M>2^53 先舍入一次；q+r/P 有二次舍入
 * （M=5×3^32 时给 1.6666666666666665，Python 给 ...67，差 1 ulp）。
 * 这里用整数移位 + round-to-nearest-even 一次到位：
 *   e = floor(M/P) ∈ {1,2}（正规化尾数 M∈[P,3P)）
 *   q = round(M / P × 2^(52-e))，53-bit，可精确转 double
 *   result = q × 2^-(52-e)，乘 2 的幂精确。 */
static inline double tf_ratio(const __uint128_t M, const __uint128_t P) {
    int e = (M < (P << 1)) ? 0 : 1;
    int sh = 52 - e;
    __uint128_t q = (M << sh) / P, r = (M << sh) % P;
    __uint128_t twice = r << 1;
    if (twice > P || (twice == P && (q & 1))) q += 1;
    double scale = 1.0;
    for (int i = 0; i < sh; i++) scale *= 0.5;   /* 2^-sh，精确 */
    return (double)q * scale;
}

/* 分离表示分类 */
enum { TF_NUM, TF_ZERO, TF_INF, TF_NAN };
typedef struct { int kind, sign; double mant; long exp3; } TFVal;

static inline TFVal tf_dec(const TFFmt *f, __uint128_t raw, long max_exp) {
    TFParts p = tf_parts(f, raw);
    TFVal v;
    v.sign = p.s ? -1 : 1;
    if (p.E == max_exp) {
        v.kind = (p.M != 0) ? TF_NAN : TF_INF;
        v.mant = 0; v.exp3 = 0;
        return v;
    }
    if (p.E == 0 && p.M == 0) {
        v.kind = TF_ZERO; v.mant = 1.0; v.exp3 = 0;
        return v;
    }
    v.kind = TF_NUM;
    /* 精确对齐 float.py 的 M/P_NORM（Python 大整数真除法一次舍入）。
     * P2 曾用 q + r/P，但 5.0 的 M=5×3^32 走这条路给 1.6666666666666665，
     * Python 给 ...67，差 1 ulp（5.0+3.0 在 C VM 里偏 -3，PyVM 偏 +2）。
     * P3 改用 tf_ratio() 的整数正确舍入，彻底消除跨 VM 精度漂移。 */
    v.mant = tf_ratio(p.M, f->P_NORM);                     /* [1,3) */
    v.exp3 = p.E - f->bias;                       /* 整数，无 double 约束（P3 档位参数化） */
    return v;
}

/* raw → 整数，向零截断（C cast 语义 rtz），整数精确、不经 double。
 * v = ±M × 3^(E-bias-k)，k = mant_trits-1。旧实现 tf_dec 后转 double 再
 * 截断：61.0 的 mant 是 2.259259…（double 舍入）×27 = 60.999…→60；零经
 * tf_dec（mant=1.0）→1。二进制自带举的 _BinInt↔long double 转换全错位
 * 即源于此（tccpp.c:2884 的 2^96 常量触发 e-underflow）。
 * - |v| 超出 __int128：饱和（C 出界本为 UB；饱和保证容器不溢出）
 * - Inf/NaN：沿用旧行为返回 0
 * - e3<0 且 |e3| ≥ mant_trits：M < 3^mant_trits ≤ 3^-e3，商必为 0 */
static inline __int128 tf_to_i128_trunc(const TFFmt *f, __uint128_t raw, long max_exp) {
    TFParts p = tf_parts(f, raw);
    const __int128 imax = (__int128)(((__uint128_t)1 << 127) - 1);
    __uint128_t x, d;
    long e3, i;
    if (p.E == max_exp)
        return 0;
    if (p.E == 0 && p.M == 0)
        return 0;
    e3 = p.E - f->bias - (f->mant_trits - 1);
    if (e3 >= 0) {
        x = p.M;
        for (i = 0; i < e3; i++) {
            if (x > (__uint128_t)imax / 3)
                return p.s ? -imax : imax;
            x *= 3;
        }
    } else {
        if (-e3 >= f->mant_trits)
            return 0;
        d = 1;
        for (i = 0; i < -e3; i++)
            d *= 3;
        x = p.M / d;
    }
    return p.s ? -(__int128)x : (__int128)x;
}

/* double a>0 → (mant_int, exp2) 使 a == mant_int × 2^exp2，精确（对齐 Python frexp 版） */
static inline void tf_double_pow2(double a, uint64_t *mi, int *e2) {
    int p;
    double m = frexp(a, &p);                       /* m∈[0.5,1) */
    *mi = (uint64_t)(m * 9007199254740992.0);      /* ×2^53 */
    *e2 = p - 53;
}

/* round(mant_int × 2^exp2 × 3^k)，整数精确。k = mant_trits-1（TF40 为 28）。
 * 返回 __uint128_t（结果 < 3^mant_trits，任何档位都装得下）。 */
static inline __uint128_t tf_round_mant(uint64_t mi, int e2, int k) {
    __uint128_t num = mi, den = 1;
    __uint128_t p3 = 1;
    for (int i = 0; i < k; i++) p3 *= 3;           /* 3^k */
    num *= p3;
    if (e2 >= 0) num <<= e2;
    else den <<= (-e2);
    __uint128_t q = num / den, r = num % den;
    if (2 * r >= den) q += 1;
    return q;
}

/* (sign, mant∈[1,3), exp3) → raw（compose），含上/下溢。 */
static inline __uint128_t tf_compose(const TFFmt *f, int sign, double mant, long exp3,
                                     long max_exp) {
    if (exp3 == 999999) return sign < 0 ? f->INF_NEG : f->INF_POS;  /* +inf 标记 */
    if (exp3 == -999999) return sign < 0 ? f->ZERO_NEG : f->ZERO_POS; /* 0 标记 */
    uint64_t mi; int e2;
    tf_double_pow2(mant, &mi, &e2);
    __uint128_t M = tf_round_mant(mi, e2, f->mant_trits - 1);
    long E = exp3 + f->bias;
    if (M >= f->P_MANT) { M /= 3; E += 1; }
    if (E >= max_exp) return sign < 0 ? f->INF_NEG : f->INF_POS;
    if (E <= 0) return sign < 0 ? f->ZERO_NEG : f->ZERO_POS;
    if (M < f->P_NORM) M = f->P_NORM;
    __uint128_t raw = (__uint128_t)(sign < 0 ? 1 : 0) * f->P_SIGN;
    raw += (__uint128_t)E * f->P_MANT + M;
    return raw;
}

/* 整数（__int128 有符号值）→ TF40 raw，全程整数精确，不经 double 往返。
 * 与 vm 侧整数转 raw 指令的十进制口径一致；用于 FCVT.F。 */
static inline __uint128_t tf_from_i128(const TFFmt *f, __int128 a) {
    int sign = a < 0;
    __uint128_t x = sign ? -(__uint128_t)a : (__uint128_t)a;
    __uint128_t p = 1, M, div, r;
    long e = 0, E;
    int i, k = f->mant_trits - 1;
    if (!x) return sign ? f->ZERO_NEG : f->ZERO_POS;
    while (x >= p * 3) { p *= 3; e++; }
    if (e <= k) {
        __uint128_t mul = 1;
        for (i = (int)e; i < k; i++) mul *= 3;
        M = x * mul;
    } else {
        div = 1;
        for (i = k; i < (int)e; i++) div *= 3;
        M = x / div;
        r = x % div;
        if (2 * r >= div) M += 1;
    }
    E = e + f->bias;
    if (M >= f->P_MANT) { M /= 3; E += 1; }
    if (E >= f->max_exp) return sign ? f->INF_NEG : f->INF_POS;
    if (E <= 0) return sign ? f->ZERO_NEG : f->ZERO_POS;
    return (__uint128_t)(sign ? 1 : 0) * f->P_SIGN
         + (__uint128_t)E * f->P_MANT + M;
}

/* 正规化 mant 到 [1,3) 后 compose */
static inline __uint128_t tf_norm(const TFFmt *f, int sign, double mant, long exp3,
                                  long max_exp) {
    if (mant == 0.0) return sign < 0 ? f->ZERO_NEG : f->ZERO_POS;
    while (mant < 1.0) { mant *= 3.0; exp3 -= 1; }
    while (mant >= 3.0) { mant /= 3.0; exp3 += 1; }
    return tf_compose(f, sign, mant, exp3, max_exp);
}

static inline __uint128_t tf_add(const TFFmt *f, __uint128_t a, __uint128_t b,
                                 int subtract, long max_exp, const __uint128_t *P) {
    (void)P;
    TFVal va = tf_dec(f, a, max_exp), vb = tf_dec(f, b, max_exp);
    if (subtract) vb.sign = -vb.sign;
    if (va.kind == TF_NAN || vb.kind == TF_NAN) return f->QNAN;
    if (va.kind == TF_INF) {
        if (vb.kind == TF_INF && va.sign != vb.sign) return f->QNAN;
        return va.sign < 0 ? f->INF_NEG : f->INF_POS;
    }
    if (vb.kind == TF_INF) return vb.sign < 0 ? f->INF_NEG : f->INF_POS;
    if (va.kind == TF_ZERO && vb.kind == TF_ZERO)
        return (va.sign < 0 && vb.sign < 0) ? f->ZERO_NEG : f->ZERO_POS;
    /* 单侧为零：返回另一侧 raw（零元不改变值）。旧实现用
       tf_compose(mant=1.0, exp3) 把 ~4.394 重编码成 3^exp3=3.0——
       logl 的 sum=0 起步级数、任何 x+0 全错（自举 tccpp.c 2^96 常量
       触发 e-underflow 的上游）。减法时第二操作数已翻转符号：0-b 需
       按 vb.sign 重装符号位，不能直接返回 b。 */
    if (va.kind == TF_ZERO) {
        if (!subtract)
            return b;
        return vb.sign < 0 ? f->P_SIGN + (b % f->P_SIGN) : b % f->P_SIGN;
    }
    if (vb.kind == TF_ZERO)
        return a;
    /* 指数差不大时整数精确对阶：100+0.5 的旧 double 路径会少 1 raw ulp，
       使 guest 常量池的 100.5 与 host 编码不一致；乘法改成整数精确后
       100.5×2 就会把该误差暴露成 200 而非 201。这里只在 3^gap 能装进
       __uint128_t 时走精确路径，指数差超过 44 仍用旧 fallback（差 >1ulp）。 */
    {
        TFParts pa = tf_parts(f, a), pb = tf_parts(f, b);
        /* 取较小阶码做公共指数：M' = M × 3^(E-E0)。取较大阶码会反向
           除 3，必须把 M 变成非整数；这是精确对阶的关键。 */
        long E0 = (long)pa.E < (long)pb.E ? (long)pa.E : (long)pb.E;
        long da = (long)pa.E - E0, db = (long)pb.E - E0;
        if (da <= 44 && db <= 44) {
            __uint128_t A = pa.M, B = pb.M;
            __int128 S;
            __uint128_t x, q, d, r;
            long k = 0, i, E;
            for (i = 0; i < da; i++) A *= 3;
            for (i = 0; i < db; i++) B *= 3;
            if (pa.s) A = (__uint128_t)0 - A;          /* 2's complement */
            if (pb.s ^ (subtract ? 1 : 0)) B = (__uint128_t)0 - B;
            S = (__int128)(A + B);                     /* 对齐后精确和 */
            if (S == 0) return f->ZERO_POS;
            x = S < 0 ? (__uint128_t)(-(S + 1)) + 1 : (__uint128_t)S;
            q = x;
            while (q >= f->P_MANT) { q /= 3; k++; }
            d = 1;
            for (i = 0; i < k; i++) d *= 3;
            q = x / d;
            r = x % d;
            if (2 * r >= d) q += 1;
            if (q >= f->P_MANT) { q /= 3; k += 1; }
            E = E0 + k;
            /* 和可能远小于公共阶（如 1.5-2.25=-0.75）：q<P_NORM 时必须
               左移尾数并降阶，不能让 P_NORM 顶替（那会把 -0.75 变成 -1）。 */
            while (q < f->P_NORM) {
                q *= 3;
                E -= 1;
                if (E <= 0)
                    return S < 0 ? f->ZERO_NEG : f->ZERO_POS;
            }
            if (E >= max_exp)
                return S < 0 ? f->INF_NEG : f->INF_POS;
            return (__uint128_t)(S < 0 ? 1 : 0) * f->P_SIGN
                 + (__uint128_t)E * f->P_MANT + q;
        }
    }
    /* 指数差 >44：小项 < 3^(mant_trits-45) 个 ulp（TF40 为 3^-16），
       远小于 0.5 ulp，
       对最近舍入不可能改变结果 → 精确结果就是较大操作数。旧 double
       fallback 反而可能引入额外舍入误差。 */
    {
        TFParts pa2 = tf_parts(f, a), pb2 = tf_parts(f, b);
        if (pa2.E != pb2.E)
            return pa2.E > pb2.E ? a : b;
    }
    return a;
}

static inline __uint128_t tf_mul(const TFFmt *f, __uint128_t a, __uint128_t b,
                                 long max_exp) {
    /* 尾数必须整数相乘：旧实现经 tf_dec 把 M 变成 double 再乘，34-trit
       尾数乘积 >53-bit 时会被宿主 FPU 舍入一次，再 tf_norm 编码又舍入
       一次。2.0×8.0 因此得到比精确值低 1 ulp 的 raw：tf_cmp 的 double
       近似仍判等于 16.0，但 (int) 按真实 raw 截断得 15。 */
    TFParts pa = tf_parts(f, a), pb = tf_parts(f, b);
    int sign = pa.s ^ pb.s;
    int a_inf = (pa.E == max_exp), b_inf = (pb.E == max_exp);
    int a_nan = a_inf && pa.M != 0, b_nan = b_inf && pb.M != 0;
    int a_zero = (pa.E == 0 && pa.M == 0), b_zero = (pb.E == 0 && pb.M == 0);
    __uint128_t M, q, d, r;
    long E, k;
    if (a_nan || b_nan) return f->QNAN;
    if ((a_inf && b_zero) || (b_inf && a_zero)) return f->QNAN;
    if (a_inf || b_inf)
        return sign ? f->INF_NEG : f->INF_POS;
    if (a_zero || b_zero)
        return sign ? f->ZERO_NEG : f->ZERO_POS;
    M = pa.M * pb.M;                      /* < 3^(2·mant)，__uint128_t 精确装下 */
    /* 把 M 归一到 [3^(mant-1), 3^mant)；先确定要丢弃的 3 的幂 k。 */
    q = M;
    k = 0;
    while (q >= f->P_MANT) {
        q /= 3;
        k++;
    }
    d = 1;
    for (long i = 0; i < k; i++) d *= 3;
    q = M / d;
    r = M % d;
    if (2 * r >= d) q += 1;               /* round-to-nearest，half-up */
    if (q >= f->P_MANT) {                 /* 进位到 3^mant：右移一位、阶码 +1 */
        q /= 3;
        k += 1;
    }
    if (q < f->P_NORM) q = f->P_NORM;     /* 防御性归一化下界 */
    E = (long)pa.E + (long)pb.E - f->bias - (f->mant_trits - 1) + k;
    if (E >= max_exp) return sign ? f->INF_NEG : f->INF_POS;
    if (E <= 0) return sign ? f->ZERO_NEG : f->ZERO_POS;
    return (__uint128_t)sign * f->P_SIGN
         + (__uint128_t)E * f->P_MANT + q;
}

/* 128-bit 整数平方根（A < 3^69，初值 2^60 必为高估，Newton 收敛）。 */
static inline __uint128_t tf_isqrt(__uint128_t x) {
    __uint128_t r, nr;
    if (x == 0) return 0;
    r = (__uint128_t)1 << 60;
    for (;;) {
        nr = (r + x / r) >> 1;
        if (nr >= r) break;
        r = nr;
    }
    while ((r + 1) * (r + 1) <= x) r += 1;
    while (r * r > x) r -= 1;
    return r;
}

static inline __uint128_t tf_divf(const TFFmt *f, __uint128_t a, __uint128_t b,
                                  long max_exp) {
    TFParts pa = tf_parts(f, a), pb = tf_parts(f, b);
    int sign = pa.s ^ pb.s;
    int a_inf = (pa.E == max_exp), b_inf = (pb.E == max_exp);
    int a_nan = a_inf && pa.M != 0, b_nan = b_inf && pb.M != 0;
    int a_zero = (pa.E == 0 && pa.M == 0), b_zero = (pb.E == 0 && pb.M == 0);
    __uint128_t num, Q, R, d, q, rem, Mb;
    long k = 0, i, E;
    if (a_nan || b_nan) return f->QNAN;
    if ((a_inf && b_inf) || (a_zero && b_zero)) return f->QNAN;
    if (a_inf) return sign ? f->INF_NEG : f->INF_POS;
    if (b_inf) return sign ? f->ZERO_NEG : f->ZERO_POS;
    if (b_zero) return sign ? f->INF_NEG : f->INF_POS;
    if (a_zero) return sign ? f->ZERO_NEG : f->ZERO_POS;
    /* 商尾数：Ma*3^40/Mb，40 个 guard trit（≥ 任何档位尾数宽）；Q 约 3^39..3^41，
       R/Mb 保留完整余数用于正确舍入。 */
    num = pa.M;
    for (i = 0; i < 40; i++) num *= 3;
    Mb = pb.M;
    Q = num / Mb;
    R = num % Mb;
    q = Q;
    while (q >= f->P_MANT) { q /= 3; k++; }
    while (q < f->P_NORM) { q *= 3; k--; }
    d = 1;
    for (i = 0; i < k; i++) d *= 3;
    q = Q / d;
    rem = Q % d;
    if (2 * (rem * Mb + R) >= d * Mb) q += 1;
    if (q >= f->P_MANT) { q /= 3; k += 1; }
    E = (long)pa.E - (long)pb.E - 40 + k
      + f->bias + (f->mant_trits - 1);
    if (E >= max_exp) return sign ? f->INF_NEG : f->INF_POS;
    if (E <= 0) return sign ? f->ZERO_NEG : f->ZERO_POS;
    return (__uint128_t)sign * f->P_SIGN
         + (__uint128_t)E * f->P_MANT + q;
}

static inline __uint128_t tf_sqrt(const TFFmt *f, __uint128_t a, long max_exp) {
    TFParts pa = tf_parts(f, a);
    int a_inf = (pa.E == max_exp);
    int a_nan = a_inf && pa.M != 0;
    int a_zero = (pa.E == 0 && pa.M == 0);
    __uint128_t A, s, q, d, rem, lhs, rhs;
    long ee, k, j, h, i, E;
    if (a_nan) return f->QNAN;
    if (a_inf) return pa.s ? f->QNAN : f->INF_POS;
    if (a_zero) return a;
    if (pa.s) return f->QNAN;
    /* 值 = M×3^ee，ee=E-bias-(m-1)。取 k 使 ee-k 为偶数且
       M×3^k 的平方根约 3^mant_trits（mant_trits 个 guard trit），再整数舍入。 */
    ee = (long)pa.E - f->bias - (f->mant_trits - 1);
    k = f->mant_trits + ((ee - f->mant_trits) & 1);  /* 保证 ee-k 为偶（尾数奇偶随档位变化） */
    A = pa.M;
    for (i = 0; i < k; i++) A *= 3;
    s = tf_isqrt(A);                 /* floor(sqrt(A)) */
    j = 0;
    q = s;
    while (q >= f->P_MANT) { q /= 3; j++; }
    while (q < f->P_NORM) { q *= 3; j--; }
    if (j < 0) {                     /* 防御：不允许负 j 进入整数分母 */
        return tf_norm(f, 1, sqrt((double)pa.M) *
                       pow(3.0, (double)ee / 2.0), 0, max_exp);
    }
    d = 1;
    for (i = 0; i < j; i++) d *= 3;
    q = s / d;
    rem = s % d;
    /* round(sqrt(A)/3^j)：4A 与 (2q+1)^2×3^(2j) 比较。 */
    lhs = 4 * A;
    rhs = (2 * q + 1) * (2 * q + 1);
    for (i = 0; i < 2 * j; i++) rhs *= 3;
    if (lhs >= rhs) q += 1;
    if (q >= f->P_MANT) { q /= 3; j += 1; }
    h = (ee - k) / 2;
    E = h + j + f->bias + (f->mant_trits - 1);
    if (E >= max_exp) return f->INF_POS;
    if (E <= 0) return f->ZERO_POS;
    return (__uint128_t)E * f->P_MANT + q;
}

/* 比较：op 0=eq 1=lt 2=le，返回 1/0 */
static inline int tf_cmp(const TFFmt *f, __uint128_t a, __uint128_t b, int op,
                         long max_exp) {
    TFVal va = tf_dec(f, a, max_exp), vb = tf_dec(f, b, max_exp);
    if (va.kind == TF_NAN || vb.kind == TF_NAN) return 0;
    /* 全序：负inf < 负数 < ±0 < 正数 < 正inf */
    int c;
    if (va.kind != vb.kind || va.kind != TF_NUM) {
        /* 全序键（对齐 float.py f_cmp）：zero=0、num=±2、inf=±3。
           坑实录：曾把 TF_NUM 也映射成 0——与 TF_ZERO 撞键 → 1e300 == 0
           判等（TF40 扩域探针 d>0 暴露；PyVM 参考实现一直正确）。 */
        int ka = va.kind == TF_ZERO ? 0
               : (va.kind == TF_INF ? (va.sign > 0 ? 3 : -3)
                                    : (va.sign > 0 ? 2 : -2));
        int kb = vb.kind == TF_ZERO ? 0
               : (vb.kind == TF_INF ? (vb.sign > 0 ? 3 : -3)
                                    : (vb.sign > 0 ? 2 : -2));
        if (ka != kb) c = (ka > kb) ? 1 : -1;
        else if (va.kind == TF_INF && vb.kind == TF_INF) c = (va.sign > vb.sign) - (va.sign < vb.sign);
        else c = 0;  /* 同键（±0 互等 / 同号同 kind 不可能到这） */
    } else {
        {
            /* 精确幅度序：正规化 M∈[3^(m-1),3^m)，故先比 E，再比 M；
               同号负数整体取反。不再经 log/double/scale_down。 */
            TFParts pa = tf_parts(f, a), pb = tf_parts(f, b);
            if (pa.s != pb.s) c = pa.s ? -1 : 1;
            else {
                if (pa.E != pb.E) c = pa.E > pb.E ? 1 : -1;
                else c = (pa.M > pb.M) - (pa.M < pb.M);
                if (pa.s) c = -c;
            }
        }
    }
    if (op == 0) return c == 0;
    if (op == 1) return c < 0;
    return c <= 0;
}

#endif /* TRIRV_FLOAT_H */
