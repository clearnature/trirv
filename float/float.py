#!/usr/bin/env python3
"""TF 三进制浮点编解码（P1 参考实现，纯 Python 大整数精确算尾数）。

值 = (-1)^s × (M / 3^(k-1)) × 3^(E - bias),  M ∈ [3^(k-1), 3^k) 为正规化尾数
（k trit 恰好存下 M；最高 trit ∈{1,2}，等价于 base-3 的隐含前导 1，值域 [1,3)）

档位：
  TF20: 1 符号 + 5 阶码 + 14 尾数 = 20 trit, bias=121,  max_exp=3^5-1=242
  TF40: 1 符号 + 10 阶码 + 29 尾数 = 40 trit, bias=29524, max_exp=3^10-1=59048（ADR-01 v2）

raw 布局（trit 位从高到低）：
  TF20: [s:1][E:5][M:14]   → raw = s·3^19 + E·3^14 + M
  TF40: [s:1][E:10][M:29]  → raw = s·3^39 + E·3^29 + M

特殊值：
  E=0,            M=0     → ±0      （符号由 s 决定）
  E=max_exp,      M=0     → ±Inf
  E=max_exp,      M≠0     → NaN
  其余                     → 正规/次正规数

穿透模型（立项书 §3，2026-11-20 更正）：
  - binary64 的"64 位"是 IEEE 软件规范，不是 CPU 物理事实；不拿 double 值域当格式天花板
  - 格式的规范表示是 (sign, M 整数, E 整数)；算术全部走整数尾数，
    不把格式尾数交给宿主 FPU（对齐/乘除/开方均整数化）。值 = ±M × 3^(E-bias-(k-1))
  - decompose()/compose() 是该表示的可执行定义：任何 raw（哪怕 exp3=29523）都能
    无损拆成有限 mant + 整数 exp3，没有一步需要把 3^exp3 装进 double —— 无穿透缺口
  - encode()/decode() 是 double↔raw 的便利桥：double 值域外的 decode 返回 ±Inf/0，
    那是"单个 double 装不下"的桥接限制，不是格式限制（格式用 decompose 表示全值域）
  - 尾数用整数 M 精确表示，绝不转 float 再乘 3^k（会丢精度）
  - 舍入 round-to-nearest（数学规则，与 base-2 的 ties-to-even 在 tie 点不同，P1 先锁定）
"""
import math

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)


class FloatFormat:
    def __init__(self, name, exp_trits, mant_trits, bias):
        self.name = name
        self.sign_trits = 1
        self.exp_trits = exp_trits
        self.mant_trits = mant_trits
        self.total_trits = 1 + exp_trits + mant_trits
        self.bias = bias
        self.max_exp = 3 ** exp_trits - 1
        self.P_MANT = 3 ** mant_trits          # 3^k（尾数字段容量，M ∈ [3^(k-1), 3^k)）
        self.P_NORM = 3 ** (mant_trits - 1)    # 3^(k-1)，归一化分母
        self.P_SIGN = 3 ** (exp_trits + mant_trits)  # 符号位权重
        # 特殊值 raw（符号 0/1）
        self.ZERO_POS = 0
        self.ZERO_NEG = self.P_SIGN
        self.INF_POS = self.max_exp * self.P_MANT
        self.INF_NEG = self.P_SIGN + self.max_exp * self.P_MANT
        self.NAN = self.max_exp * self.P_MANT + 1

    def parts(self, raw):
        """拆成 (s, E, M) 三元组（ trit 整数）。"""
        s = raw // self.P_SIGN
        rest = raw % self.P_SIGN
        E = rest // self.P_MANT
        M = rest % self.P_MANT
        return s, E, M

    def is_nan(self, raw):
        s, E, M = self.parts(raw)
        return E == self.max_exp and M != 0

    def is_inf(self, raw):
        s, E, M = self.parts(raw)
        return E == self.max_exp and M == 0

    def decompose(self, raw):
        """raw → (sign, mant, exp3)：格式的规范表示，穿透模型的核心。

        sign ∈ {-1, +1}；mant ∈ [1,3) 的 host double（唯一进 FPU 的量，永远装得下）；
        exp3 是 base-3 整数指数（走整数 ALU，Python int 无上限）。
        值 = sign × mant × 3^exp3。

        特殊值：Inf → (sign, None, 'inf')；NaN → (sign, None, 'nan')；
        ±0 → (sign, 1.0, None) 由 sign 区分（调用方看 exp3 is None 判断零）。

        关键：任何正规 raw（哪怕 exp3=29523，3^exp3 远超 double）都能拆成有限 mant
        + 整数 exp3，全程不把 3^exp3 塞进 double —— 这就是"无穿透缺口"的证明。
        """
        s, E, M = self.parts(raw)
        sign = -1 if s else 1
        if E == self.max_exp:
            return (sign, None, "nan" if M != 0 else "inf")
        if E == 0 and M == 0:
            return (sign, 1.0, None)              # ±0，靠 sign 区分
        mant = M / self.P_NORM                    # ∈ [1,3)，有限 double
        exp3 = E - self.bias                      # 整数，无 double 范围约束
        return (sign, mant, exp3)

    def compose(self, sign, mant, exp3):
        """(sign, mant∈[1,3), exp3 整数) → raw，decompose 的逆（格式精度内）。

        mant 回量化到 M = round(mant × 3^(k-1))，全程 Python 整数精确算，
        不经过 3^exp3 的浮点乘方 —— exp3 多大都不溢出 double。
        """
        if exp3 == "inf":
            return self.INF_NEG if sign < 0 else self.INF_POS
        if exp3 == "nan":
            return self.NAN
        if exp3 is None:
            return self.ZERO_NEG if sign < 0 else self.ZERO_POS
        mi, e2 = _double_to_int_pow2(mant)
        M = _round_mantissa(mi, e2, 0, self.mant_trits - 1)  # round(mant×3^(k-1))
        E = exp3 + self.bias
        if M >= self.P_MANT:                      # 舍入进位到 3^k
            M //= 3
            E += 1
        if E >= self.max_exp:
            return self.INF_NEG if sign < 0 else self.INF_POS
        if E <= 0:
            return self.ZERO_NEG if sign < 0 else self.ZERO_POS
        s = 1 if sign < 0 else 0
        return s * self.P_SIGN + E * self.P_MANT + M

    def decode(self, raw):
        """便利桥：raw → 单个 host double。

        注意这只是"装进一个 double"的便利接口：double 值域外返回 ±Inf/0。
        完整格式值（含 double 装不下的大阶码）请用 decompose()，它是规范表示。
        """
        s, E, M = self.parts(raw)
        sign = -1.0 if s else 1.0
        if E == self.max_exp:
            if M == 0:
                return sign * float("inf")
            return float("nan")
        if E == 0 and M == 0:
            return sign * 0.0
        # 值 = (M / 3^(k-1)) × 3^(E-bias)
        # 分步算，先算 M/3^(k-1)（double），再乘 3^(E-bias)
        mant = M / self.P_NORM                       # ∈ [0, 3)
        exp = E - self.bias
        try:
            scale = 3.0 ** exp                       # double 承载能力上限 ~3^646
        except OverflowError:
            return sign * float("inf")
        if scale == 0.0:                             # 下溢
            return sign * 0.0
        v = mant * scale
        if math.isinf(v):
            return sign * float("inf")
        return sign * v

    def encode(self, value):
        """host double → raw。round-to-nearest，正规化到 M∈[3^k, 2·3^k)。"""
        if math.isnan(value):
            return self.NAN
        if math.isinf(value):
            return self.INF_NEG if value < 0 else self.INF_POS
        if value == 0.0:
            return self.ZERO_NEG if math.copysign(1, value) < 0 else self.ZERO_POS

        s = 1 if value < 0 else 0
        a = abs(value)

        # 把 double 精确拆成 mant_int × 2^exp2（mant_int 是整数，无精度损失）
        mant_int, exp2 = _double_to_int_pow2(a)

        # 求 e 使 3^e <= a < 3^(e+1)：用整数位长估计 + 精确比较修正
        # log2(a) ≈ (mant_int.bit_length()-1 + exp2) + frac，e ≈ log2(a)/log2(3)
        approx_bits = (mant_int.bit_length() - 1) + exp2
        e = int(math.floor(approx_bits / math.log2(3)))
        while e > -700 and _cmp_a_pow3(mant_int, exp2, e) < 0:
            e -= 1
        while _cmp_a_pow3(mant_int, exp2, e + 1) >= 0:
            e += 1

        E = e + self.bias
        if E >= self.max_exp:                        # 上溢
            return self.INF_NEG if s else self.INF_POS
        if E <= 0:                                   # 下溢 → 0（次正规实现留 P2）
            return self.ZERO_NEG if s else self.ZERO_POS

        # M = round(a × 3^(k-1-e)) = round(mant_int × 2^exp2 × 3^(k-1-e))，整数精确
        # 目标 M ∈ [3^(k-1), 3^k)，对应归一化分数 ∈ [1,3)
        M = _round_mantissa(mant_int, exp2, e, self.mant_trits - 1)
        if M >= self.P_MANT:                         # 舍入进位：M 到 3^k，右移一位、阶码 +1
            M //= 3
            E += 1
            if E >= self.max_exp:
                return self.INF_NEG if s else self.INF_POS
        if M < self.P_NORM:                          # 舍入下溢到归一化下界
            M = self.P_NORM

        return s * self.P_SIGN + E * self.P_MANT + M


def _double_to_int_pow2(a):
    """a (正 double) → (mant_int, exp2) 使 a == mant_int × 2^exp2，精确无损失。"""
    m, p = math.frexp(a)                             # a = m×2^p, m∈[0.5,1)
    # m × 2^53 必为整数（double 有效位 ≤53）
    mant_int = int(m * (1 << 53))
    return mant_int, p - 53


def _cmp_a_pow3(mant_int, exp2, e):
    """比较 mant_int×2^exp2 与 3^e：返回 <0 / 0 / >0，全程整数精确。

    e 可能为负（3^e = 1/3^|e|），此时两边同乘 3^|e| 化为整数比较：
      mant_int × 2^exp2 × 3^|e|  vs  1
    再把 2^exp2 移到对侧（exp2<0 时左乘 2^(-exp2)）即可全整数。
    """
    lhs = mant_int
    rhs = 1
    if e >= 0:
        rhs = 3 ** e
    else:
        lhs *= 3 ** (-e)
    if exp2 >= 0:
        lhs <<= exp2
    else:
        rhs <<= (-exp2)
    return (lhs > rhs) - (lhs < rhs)


def _round_mantissa(mant_int, exp2, e, k):
    """round(mant_int × 2^exp2 × 3^(k-e))，整数精确，round-to-nearest。

    调用方传 k=mant_trits-1，结果落在 [3^(k), 3^(k+1))（调用方处理边界进位）。
    """
    shift = k - e
    if shift >= 0:
        num = mant_int * (3 ** shift)
        if exp2 >= 0:
            return num << exp2
        den = 1 << (-exp2)
    else:
        num = mant_int
        den = (3 ** (-shift))
        if exp2 >= 0:
            num = num << exp2
        else:
            den = den << (-exp2)
    # round-to-nearest：floor(num/den + 1/2)
    q, r = divmod(num, den)
    if 2 * r >= den:
        q += 1
    return q


TF20 = FloatFormat("TF20", exp_trits=5, mant_trits=14, bias=121)
TF40 = FloatFormat("TF40", exp_trits=10, mant_trits=29, bias=29524)  # ADR-01 v2：40-trit（阶码 10 不变、尾数 34→29）

FORMATS = {"TF20": TF20, "TF40": TF40}


def _dec(raw, fmt):
    """raw → 规范分类 (kind, sign, mant, exp3)。
    kind ∈ {'num','zero','inf','nan'}；num 时 mant∈[1,3)、exp3 整数。"""
    sign, mant, exp3 = fmt.decompose(raw)
    if exp3 == "nan":
        return ("nan", sign, None, None)
    if exp3 == "inf":
        return ("inf", sign, None, None)
    if exp3 is None:
        return ("zero", sign, None, None)
    return ("num", sign, mant, exp3)


def _norm(sign, mant, exp3, fmt):
    """兜底：mant 正规化到 [1,3) 后 compose（仅 sqrt 极端 fallback 使用）。"""
    if mant == 0.0:
        return fmt.ZERO_NEG if sign < 0 else fmt.ZERO_POS
    while mant < 1.0:
        mant *= 3.0
        exp3 -= 1
    while mant >= 3.0:
        mant /= 3.0
        exp3 += 1
    return fmt.compose(sign, mant, exp3)


# ===========================================================================
# F 扩展算术：规范表示 (sign, M, E) 上的整数运算。
# add/mul/div/sqrt/cmp 均走整数尾数与 guard trit；宿主 FPU 不再参与
# 有限数的舍入。C 版 float.h 同步。
# ===========================================================================

def f_add(raw_a, raw_b, fmt, subtract=False):
    """分离表示加法（subtract=True 即 a-b）。穿透：对阶差值进 FPU，指数走整数。"""
    ka, sa, ma, ea = _dec(raw_a, fmt)
    kb, sb, mb, eb = _dec(raw_b, fmt)
    if subtract:
        sb = -sb
    if ka == "nan" or kb == "nan":
        return fmt.NAN
    if ka == "inf":
        if kb == "inf" and sa != sb:
            return fmt.NAN                       # (+inf)+(-inf)
        return fmt.INF_NEG if sa < 0 else fmt.INF_POS
    if kb == "inf":
        return fmt.INF_NEG if sb < 0 else fmt.INF_POS
    if ka == "zero" and kb == "zero":
        return fmt.ZERO_NEG if (sa < 0 and sb < 0) else fmt.ZERO_POS
    if ka == "zero":
        if not subtract:
            return raw_b                        # 恒等，不重编码
        rb = raw_b % fmt.P_SIGN                 # 0-b：保留 b 尾数，翻转符号
        return rb if raw_b >= fmt.P_SIGN else fmt.P_SIGN + rb
    if kb == "zero":
        return raw_a                            # a+0 / a-0 恒等
    # 指数差不大时整数精确对阶；与 C tf_add 的 44 上限一致。取较小阶码
    # 做公共指数，把较大尾数乘 3^(E-E0)，避免非整数尾数。
    pa = fmt.parts(raw_a)
    pb = fmt.parts(raw_b)
    E0 = min(pa[1], pb[1])
    da = pa[1] - E0
    db = pb[1] - E0
    if da <= 44 and db <= 44:
        A = pa[2] * (3 ** da)
        B = pb[2] * (3 ** db)
        if sa < 0:
            A = -A
        if sb < 0:
            B = -B
        S = A + B
        if S == 0:
            return fmt.ZERO_POS
        sign = -1 if S < 0 else 1
        x = abs(S)
        q = x
        k = 0
        while q >= fmt.P_MANT:
            q //= 3
            k += 1
        d = 3 ** k
        q, r = divmod(x, d)
        if 2 * r >= d:
            q += 1
        if q >= fmt.P_MANT:
            q //= 3
            k += 1
        E = E0 + k
        # 和可能远小于公共阶（1.5-2.25=-0.75）：左移尾数并降阶，不能
        # 用 P_NORM 顶替（那会把 -0.75 变成 -1）。
        while q < fmt.P_NORM:
            q *= 3
            E -= 1
            if E <= 0:
                return fmt.ZERO_NEG if sign < 0 else fmt.ZERO_POS
        if E >= fmt.max_exp:
            return fmt.INF_NEG if sign < 0 else fmt.INF_POS
        return (1 if sign < 0 else 0) * fmt.P_SIGN + E * fmt.P_MANT + q
    # 指数差 >44：小项 <3^-11 ulp，不足以改变最近舍入 → 较大操作数。
    pa2 = fmt.parts(raw_a)
    pb2 = fmt.parts(raw_b)
    if pa2[1] != pb2[1]:
        return raw_a if pa2[1] > pb2[1] else raw_b
    return raw_a


def f_mul(raw_a, raw_b, fmt):
    """乘法：29-trit 尾数整数相乘后按格式舍入，指数整数相加。

    旧实现把两个尾数转成 host double 再乘：尾数乘积超过 53-bit 时先被
    FPU 舍入一次，compose 又舍入一次；1.5×2.25、2.0×8.0 等会得到比精确
    值低 1 ulp 的 raw，和“尾数用整数精确表示”的格式定义不一致。C VM 的
    tf_mul 同步改为整数算法。"""
    sa, Ea, Ma = fmt.parts(raw_a)
    sb, Eb, Mb = fmt.parts(raw_b)
    sign = sa ^ sb
    a_inf = Ea == fmt.max_exp
    b_inf = Eb == fmt.max_exp
    a_nan = a_inf and Ma != 0
    b_nan = b_inf and Mb != 0
    a_zero = Ea == 0 and Ma == 0
    b_zero = Eb == 0 and Mb == 0
    if a_nan or b_nan:
        return fmt.NAN
    if (a_inf and b_zero) or (b_inf and a_zero):
        return fmt.NAN
    if a_inf or b_inf:
        return fmt.INF_NEG if sign else fmt.INF_POS
    if a_zero or b_zero:
        return fmt.ZERO_NEG if sign else fmt.ZERO_POS
    M = Ma * Mb
    q = M
    k = 0
    while q >= fmt.P_MANT:
        q //= 3
        k += 1
    d = 3 ** k
    q, r = divmod(M, d)
    if 2 * r >= d:
        q += 1
    if q >= fmt.P_MANT:
        q //= 3
        k += 1
    if q < fmt.P_NORM:
        q = fmt.P_NORM
    E = Ea + Eb - fmt.bias - (fmt.mant_trits - 1) + k
    if E >= fmt.max_exp:
        return fmt.INF_NEG if sign else fmt.INF_POS
    if E <= 0:
        return fmt.ZERO_NEG if sign else fmt.ZERO_POS
    return sign * fmt.P_SIGN + E * fmt.P_MANT + q


def f_div(raw_a, raw_b, fmt):
    """除法：整数商 + 40 guard trit + 余数舍入；不再进宿主 FPU。"""
    pa = fmt.parts(raw_a)
    pb = fmt.parts(raw_b)
    sign = pa[0] ^ pb[0]
    a_inf = pa[1] == fmt.max_exp
    b_inf = pb[1] == fmt.max_exp
    a_nan = a_inf and pa[2] != 0
    b_nan = b_inf and pb[2] != 0
    a_zero = pa[1] == 0 and pa[2] == 0
    b_zero = pb[1] == 0 and pb[2] == 0
    if a_nan or b_nan:
        return fmt.NAN
    if (a_inf and b_inf) or (a_zero and b_zero):
        return fmt.NAN
    if a_inf:
        return fmt.INF_NEG if sign else fmt.INF_POS
    if b_inf:
        return fmt.ZERO_NEG if sign else fmt.ZERO_POS
    if b_zero:
        return fmt.INF_NEG if sign else fmt.INF_POS
    if a_zero:
        return fmt.ZERO_NEG if sign else fmt.ZERO_POS
    num = pa[2] * (3 ** 40)
    Q, R = divmod(num, pb[2])
    k = 0
    q = Q
    while q >= fmt.P_MANT:
        q //= 3
        k += 1
    while q < fmt.P_NORM:
        q *= 3
        k -= 1
    d = 3 ** k
    q, rem = divmod(Q, d)
    if 2 * (rem * pb[2] + R) >= d * pb[2]:
        q += 1
    if q >= fmt.P_MANT:
        q //= 3
        k += 1
    E = pa[1] - pb[1] - 40 + k + fmt.bias + (fmt.mant_trits - 1)
    if E >= fmt.max_exp:
        return fmt.INF_NEG if sign else fmt.INF_POS
    if E <= 0:
        return fmt.ZERO_NEG if sign else fmt.ZERO_POS
    return sign * fmt.P_SIGN + E * fmt.P_MANT + q


def f_sqrt(raw, fmt):
    """平方根：整数 isqrt + 4A vs (2q+1)^2×3^(2j) 舍入；不进 FPU。"""
    sgn, E, M = fmt.parts(raw)
    a_inf = E == fmt.max_exp
    a_nan = a_inf and M != 0
    a_zero = E == 0 and M == 0
    if a_nan:
        return fmt.NAN
    if a_inf:
        return fmt.NAN if sgn else fmt.INF_POS
    if a_zero:
        return raw
    if sgn:
        return fmt.NAN
    ee = E - fmt.bias - (fmt.mant_trits - 1)
    k = fmt.mant_trits + ((ee - fmt.mant_trits) & 1)  # 保证 ee-k 为偶（尾数奇偶随档位变化）
    A = M * (3 ** k)
    s = math.isqrt(A)
    j = 0
    q = s
    while q >= fmt.P_MANT:
        q //= 3
        j += 1
    while q < fmt.P_NORM:
        q *= 3
        j -= 1
    if j < 0:
        return _norm(1, math.sqrt(float(M)) * (3.0 ** (ee / 2.0)), 0, fmt)
    d = 3 ** j
    q, rem = divmod(s, d)
    lhs = 4 * A
    rhs = (2 * q + 1) * (2 * q + 1) * (3 ** (2 * j))
    if lhs >= rhs:
        q += 1
    if q >= fmt.P_MANT:
        q //= 3
        j += 1
    h = (ee - k) // 2
    E2 = h + j + fmt.bias + (fmt.mant_trits - 1)
    if E2 >= fmt.max_exp:
        return fmt.INF_POS
    if E2 <= 0:
        return fmt.ZERO_POS
    return E2 * fmt.P_MANT + q


def f_cmp(raw_a, raw_b, fmt, op):
    """比较：op ∈ {'eq','lt','le'} → 1/0。NaN 比较全为 0（除 eq 也 0）。"""
    ka, sa, ma, ea = _dec(raw_a, fmt)
    kb, sb, mb, eb = _dec(raw_b, fmt)
    if ka == "nan" or kb == "nan":
        return 0
    # 精确比较：按 (符号, 指数, 尾数) 三元组
    def cmp_num(x, y):
        # x,y 为 (raw sign, E, M) 三元组；精确比较，不用 log/double。
        if x[0] != y[0]:
            return -1 if x[0] else 1
        if x[1] != y[1]:
            c = 1 if x[1] > y[1] else -1
        else:
            c = (x[2] > y[2]) - (x[2] < y[2])
        return -c if x[0] else c
    # 分类比较
    order = {"zero": 1, "num": 2, "inf": 3}
    if ka != kb:
        # 负 inf < 负 num < 负 zero < 正 zero < 正 num < 正 inf
        def full(t):
            k, s, m, e = t
            if k == "zero":
                base = 0
            elif k == "inf":
                base = 3 if s > 0 else -3
            else:
                base = 2 if s > 0 else -2
            return base
        fa, fb = full((ka, sa, ma, ea)), full((kb, sb, mb, eb))
        if fa != fb:
            c = (fa > fb) - (fa < fb)
        else:
            c = cmp_num(fmt.parts(raw_a), fmt.parts(raw_b)) if ka == "num" and kb == "num" else 0
    elif ka == "num":
        c = cmp_num(fmt.parts(raw_a), fmt.parts(raw_b))
    elif ka == "inf":
        c = (sa > sb) - (sa < sb)
    else:  # zero
        c = 0
    if op == "eq":
        return 1 if c == 0 else 0
    if op == "lt":
        return 1 if c < 0 else 0
    return 1 if c <= 0 else 0


# ===========================================================================
# ADR-63 FMA：4 变体 + 5 舍入模式 + 两档精度（精确整数/大整数算法）
# ===========================================================================
FMA_FMADD, FMA_FMSUB, FMA_FNMSUB, FMA_FNMADD = 0, 1, 2, 3
FMA_RNE, FMA_RTZ, FMA_RDN, FMA_RUP, FMA_RMM = 0, 1, 2, 3, 4


def _fma_max_finite(fmt):
    return (fmt.max_exp - 1) * fmt.P_MANT + (fmt.P_MANT - 1)


def _fma_overflow(sign, fmt, rm):
    """溢出按 IEEE 舍入方向返回 Inf 或最大有限数。sign∈{0,1}。"""
    if rm in (FMA_RNE, FMA_RMM):
        return fmt.INF_NEG if sign else fmt.INF_POS
    if rm == FMA_RTZ:
        raw = _fma_max_finite(fmt)
        return fmt.P_SIGN + raw if sign else raw
    if rm == FMA_RDN:
        if sign:
            return fmt.INF_NEG
        return _fma_max_finite(fmt)
    # RUP
    if sign:
        return fmt.P_SIGN + _fma_max_finite(fmt)
    return fmt.INF_POS


def _floor_log3(n):
    """floor(log_3(n))，n>0，大整数安全（用 bit_length 估计后精确修正）。"""
    top = int((n.bit_length() - 1) / 1.584962500721156)  # log2(3)
    p = 3 ** top
    while p > n:
        top -= 1
        p //= 3
    while p * 3 <= n:
        top += 1
        p *= 3
    return top


def _fma_round_exact(sign, N, e, fmt, rm):
    """把精确量级 N×3^e（N>0，sign∈{0,1}）按 rm 舍入到 fmt。"""
    top_val = e + _floor_log3(N)
    min_normal_top = 1 - fmt.bias
    k = fmt.mant_trits

    if top_val < min_normal_top:
        E = 0
        s = -fmt.bias - (k - 1)          # 次正规步进 q0 = 3^s
    else:
        E = top_val + fmt.bias
        if E >= fmt.max_exp:
            return _fma_overflow(sign, fmt, rm)
        s = E - fmt.bias - (k - 1)       # = top_val - k + 1

    t = s - e
    if t >= 0:
        Q = 3 ** t
        q, rem = divmod(N, Q)
        if rem:
            if rm in (FMA_RNE, FMA_RMM):
                twice = 2 * rem
                if twice > Q:
                    inc = 1
                elif twice < Q:
                    inc = 0
                else:                     # base-3 下整数 rem 不会出现（Q 奇），保留定义
                    if rm == FMA_RMM:
                        inc = 1
                    else:
                        inc = 1 if (q % 3) % 2 == 0 else 0
            elif rm == FMA_RTZ:
                inc = 0
            elif rm == FMA_RUP:
                inc = 1 if sign == 0 else 0
            else:
                inc = 1 if sign == 1 else 0
        else:
            inc = 0
    else:
        q = N * (3 ** (-t))
        inc = 0
    q += inc

    if E == 0:
        if q >= fmt.P_MANT:
            E = 1
            q = fmt.P_NORM
    else:
        if q >= fmt.P_MANT:
            q //= 3
            E += 1
            if E >= fmt.max_exp:
                return _fma_overflow(sign, fmt, rm)
        if q < fmt.P_NORM:
            q = fmt.P_NORM
    if q == 0:
        return fmt.ZERO_NEG if sign else fmt.ZERO_POS
    return (fmt.P_SIGN if sign else 0) + E * fmt.P_MANT + q


def f_fma(raw_a, raw_b, raw_c, fmt, rm=FMA_RNE, var=FMA_FMADD):
    """ADR-63 FMA：4 变体 × 5 舍入模式 × TF20/TF40。

    var: 0=FMADD, 1=FMSUB, 2=FNMSUB, 3=FNMADD。
    rm: 0=RNE, 1=RTZ, 2=RDN, 3=RUP, 4=RMM。
    精确计算 rs1×rs2 与 ±rs3 的和，最后一次性舍入；NaN 规范化为 fmt.NAN。
    """
    if rm not in (0, 1, 2, 3, 4):
        raise ValueError(f"f_fma: 非法 rm={rm!r}")
    if var not in (0, 1, 2, 3):
        raise ValueError(f"f_fma: 非法 var={var!r}")
    total = 3 ** fmt.total_trits
    raw_a %= total
    raw_b %= total
    raw_c %= total
    sa, Ea, Ma = fmt.parts(raw_a)
    sb, Eb, Mb = fmt.parts(raw_b)
    sc, Ec, Mc = fmt.parts(raw_c)
    a_inf = Ea == fmt.max_exp
    b_inf = Eb == fmt.max_exp
    c_inf = Ec == fmt.max_exp
    a_nan = a_inf and Ma != 0
    b_nan = b_inf and Mb != 0
    c_nan = c_inf and Mc != 0
    a_zero = (not a_inf) and Ma == 0
    b_zero = (not b_inf) and Mb == 0
    c_zero = (not c_inf) and Mc == 0

    if a_nan or b_nan or c_nan:
        return fmt.NAN

    sp = sa ^ sb
    scv = sc
    if var in (FMA_FNMSUB, FMA_FNMADD):
        sp ^= 1
    if var in (FMA_FMSUB, FMA_FNMADD):
        scv ^= 1

    if (a_inf and b_zero) or (b_inf and a_zero):
        return fmt.NAN
    p_inf = a_inf or b_inf
    if p_inf:
        if c_inf and scv != sp:
            return fmt.NAN
        return fmt.INF_NEG if sp else fmt.INF_POS
    if c_inf:
        return fmt.INF_NEG if scv else fmt.INF_POS

    p_zero = a_zero or b_zero
    if p_zero and c_zero:
        if sp == scv:
            zs = sp
        else:
            zs = 1 if rm == FMA_RDN else 0
        return fmt.ZERO_NEG if zs else fmt.ZERO_POS
    if p_zero:
        return raw_c                    # 乘积为零，结果为 c（已在本格式内）
    if c_zero:
        t1_s = sp
        t1_m = Ma * Mb
        t1_e = (Ea + Eb) - 2 * fmt.bias - 2 * (fmt.mant_trits - 1)
        S = t1_m if t1_s == 0 else -t1_m
        e = t1_e
    else:
        t1_s = sp
        t1_m = Ma * Mb
        t1_e = (Ea + Eb) - 2 * fmt.bias - 2 * (fmt.mant_trits - 1)
        t2_s = scv
        t2_m = Mc
        t2_e = Ec - fmt.bias - (fmt.mant_trits - 1)
        e = min(t1_e, t2_e)
        A = t1_m * (3 ** (t1_e - e))
        B = t2_m * (3 ** (t2_e - e))
        if t1_s:
            A = -A
        if t2_s:
            B = -B
        S = A + B
    if S == 0:
        return fmt.ZERO_NEG if rm == FMA_RDN else fmt.ZERO_POS
    sign = 1 if S < 0 else 0
    return _fma_round_exact(sign, abs(S), e, fmt, rm)
