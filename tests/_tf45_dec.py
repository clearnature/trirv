#!/usr/bin/env python3
"""TF45 的十进制文本 → raw 精确判据（B4.5-0′，2026-12-13）。四套测试共用这一份：

  tests/trirv_cc_fparse_edge.py    编译器字面量 + guest strtod 的同构锁（S/E 系列 + 变异自证）
  tests/trirv_cc_float_parse.py    U1-1 常规形态锁
  tests/trirv_cc_float_threeway.py 三列对拍
  tests/trirv_float_libc_e2e.py     libc（strtod/atof/ecvt）端到端

为什么要有它：此前三份 Fraction「oracle」是各自实现的转写——与编译器侧同错（进位方向 x += 1）、
与 libc 侧同错（只取前 20 位有效数字、小数指数却照数全部小数位），实现错了它们跟着错。
本模块只做数学，不看任何被测实现：

  格式：raw = sign·3^44 + E·3^34 + q，q ∈ [3^33, 3^34)，E ∈ [1, 59047]，值 = q·3^(E − 29524 − 33)
  舍入：round-to-nearest 半升（float/trirv_float.py:239 的 2r ≥ den；提案 §6.3「不照搬 IEEE」）
  值域：|值| 的十进制数量级 mag ≥ 14100 → ±Inf；≤ −14130 → ±0；
        舍入后 E ≥ 59048 → ±Inf；E ≤ 0 → ±0（无次正规，下溢冲零）
  精度：全部有效数字参与的精确有理数，没有位数上限
"""
from fractions import Fraction

P33 = 3 ** 33
P34 = 3 ** 34
PSN = 3 ** 44
INF_POS = 59048 * P34
INF_NEG = PSN + INF_POS
NAN = INF_POS + 1
BIAS = 29524
MAXE = 59048
MAG_INF, MAG_ZERO = 14100, -14130      # |值| 的十进制数量级 mag：≥ → ±Inf；≤ → ±0（值 = q×3^(E−BIAS−33)，q ∈ [3^33, 3^34)）
WIN = 4                                # 内核 cc/trirv_declit.c 的窗口 limb 数（TRV_DL_WIN）
KMAX = 1000                            # 进大数的有效数字上限（TRV_DL_KMAX）；其余走尾部精确细化
PATH_EXACT, PATH_WIN, PATH_FALLBACK = 0, 1, 2   # 内核的路径码：精确 / 窗口 / 窗口判定不了后精确
KIND_FIN, KIND_INF, KIND_ZERO = 0, 1, 2         # 内核的类别码：有限 / 上溢 ±Inf / 零（合法零串或下溢，保号）
ERR_UNC = 4                                      # 窗口路径「判定不了」的返回码（TRV_DL_ERR_UNC）


def _norm_x(num, den):
    """最小的 x 使 num×3^x ≥ den×3^33（对 x 单调）——二分求，不用被测实现的「bitlen 粗估 + 逐 ×3」。"""
    def ge(x):
        if x >= 0:
            return num * 3 ** x >= den * P33
        return num >= den * P33 * 3 ** (-x)
    lo, hi = -64000, 64000
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if ge(mid):
            hi = mid
        else:
            lo = mid
    return hi


def exact_round(num, den):
    """正有理数 num/den → TF45 raw（正确舍入，半升；越界 → +Inf / +0）。num/den > 0。"""
    if num == 0:
        return 0
    x = _norm_x(num, den)
    n, d = (num * 3 ** x, den) if x >= 0 else (num, den * 3 ** (-x))
    q, r = divmod(n, d)
    if 2 * r >= d:
        q += 1
    if q >= P34:                      # 进位：3^34 = 3^33×3，值 = q×3^(E−BIAS−33) → 指数升一档
        q = P33
        x -= 1
    e = BIAS + 33 - x
    if e >= MAXE:
        return INF_POS
    if e <= 0:
        return 0
    return q + e * P34


def scan(lit, allow_sep=False):
    """十进制主体序列 → dict。规则与 C 库 strtod 的主体序列一致，另可选接受数字分隔符 '：
    可选空白与正负号；数字；一个小数点；e/E[±]数字（后面没有数字则不消费）。"""
    i, n = 0, len(lit)
    while i < n and lit[i] in " \t\n\v\f\r":
        i += 1
    neg = False
    if i < n and lit[i] in "+-":
        neg = lit[i] == "-"
        i += 1
    digs, exp10, sfrac, lzfrac, dot, has_digit = [], 0, 0, 0, False, False
    seen = False
    while i < n:
        c = lit[i]
        if allow_sep and c == "'" and i + 1 < n and lit[i + 1].isdigit():
            i += 1
            continue
        if c == "." and not dot:
            dot = True
            i += 1
            continue
        if not c.isdigit():
            break
        i += 1
        has_digit = True
        if not seen:
            if c == "0":
                if dot:
                    lzfrac += 1
                continue
            seen = True
        digs.append(c)
        if dot:
            sfrac += 1
    if i < n and lit[i] in "eE":
        j = i + 1
        if j < n and lit[j] in "+-":
            j += 1
        k = j
        ev = 0
        while k < n and (lit[k].isdigit() or (allow_sep and lit[k] == "'" and k + 1 < n and lit[k + 1].isdigit())):
            if lit[k] != "'":
                ev = min(ev * 10 + int(lit[k]), 999999999)
            k += 1
        if k > j:
            exp10 = -ev if lit[j - 1] == "-" else ev      # lit[j−1] 是符号（若有），否则是 e/E
            i = k
    return dict(neg=neg, has_digit=has_digit, A=int("".join(digs) or "0"), n=len(digs), exp10=exp10,
                sfrac=sfrac, lzfrac=lzfrac, consumed=i if has_digit else 0)


def raw_of(st):
    """scan() 的结果 → raw（已含符号与值域）。"""
    neg = st["neg"]
    if st["n"] == 0:
        return PSN if neg else 0
    mag = st["exp10"] - st["sfrac"] - st["lzfrac"] + st["n"]
    if mag >= MAG_INF:
        return INF_NEG if neg else INF_POS
    if mag <= MAG_ZERO:
        return PSN if neg else 0
    e = st["exp10"] - st["sfrac"] - st["lzfrac"]
    num, den = (st["A"] * 10 ** e, 1) if e >= 0 else (st["A"], 10 ** (-e))
    raw = exact_round(num, den)
    return raw + PSN if neg else raw


def kind_of(raw):
    """raw → 内核的类别码：有限 0 / ±Inf 1 / 零 2。"""
    if raw in (INF_POS, INF_NEG):
        return KIND_INF
    if raw in (0, PSN):
        return KIND_ZERO
    return KIND_FIN


def value_of(raw):
    """raw → 精确有理数值（Fraction）。只做解码，不涉及舍入；±Inf / NaN 返回 None。"""
    neg = raw >= PSN                    # 符号 trit：负数 = 3^44 + 绝对值的 raw
    if neg:
        raw -= PSN
    q, e = raw % P34, raw // P34
    if e >= MAXE:
        return None
    v = Fraction(q) * Fraction(3) ** (e - BIAS - 33)
    return -v if neg else v


def host_equal(text, raw):
    """「与宿主等价值一致」的可操作定义：TF45 值取最近的 binary64 == 文本的 binary64 值。
    不能拿十进制字符串比（1000.5 在 TF45 里不精确而 binary64 精确）。
    不是普遍性质：十进制恰在某个 binary64 中点附近时，先舍到 TF45 再转 binary64 会落到另一侧
    （双重舍入，如 1.5e-3、123.456e-2）——这类字面量只能对判据，不能对宿主。"""
    v = value_of(raw)
    return v is not None and float(v) == float(text)


def boundary_gap(lit):
    """字面量的精确值到最近一条「有限宽度窗口判不了」的边界的相对距离。
    边界两类：半格点（舍入平局）与 3 的幂（归一化循环比较 num 对 den×3^k 的指数边界）。
    随机字面量离边界 ~10^-1 量级；构造出来的贴平局 / 贴 3 的幂可以到 10^-50 以下。
    返回 None = 零或越界（不走换算）。"""
    st = scan(lit, allow_sep=True)
    if st["n"] == 0:
        return None
    e = st["exp10"] - st["sfrac"] - st["lzfrac"]
    mag = e + st["n"]
    if mag >= MAG_INF or mag <= MAG_ZERO:
        return None
    num, den = (st["A"] * 10 ** e, 1) if e >= 0 else (st["A"], 10 ** (-e))
    x = _norm_x(num, den)
    n, d = (num * 3 ** x, den) if x >= 0 else (num, den * 3 ** (-x))
    q, rem = divmod(n, d)                      # r = n/d ∈ [3^33, 3^34)
    return float(min(abs(Fraction(2 * rem - d)), 2 * (n - P33 * d), 2 * (P34 * d - n)) / (2 * n))



def judge(lit):
    """十进制浮点字面量（源码形态，可含数字分隔符 '）→ TF45 raw。"""
    return raw_of(scan(lit, allow_sep=True))


def oracle_strtod(s):
    """strtod 主体序列的独立模型 → (raw, consumed, kind)。kind: 'num' / 'inf' / 'nan' / 'zero'。
    'zero' = 没有有效数字：没消费任何数字则 consumed = 0（无转换），否则是合法的零串。"""
    i = 0
    while i < len(s) and s[i] in " \t\n\v\f\r":
        i += 1
    neg = False
    if i < len(s) and s[i] in "+-":
        neg = s[i] == "-"
        i += 1
    low = s[i:].lower()
    if low.startswith("infinity"):
        return (INF_NEG if neg else INF_POS), i + 8, "inf"
    if low.startswith("inf"):
        return (INF_NEG if neg else INF_POS), i + 3, "inf"
    if low.startswith("nan"):
        j = i + 3
        if j < len(s) and s[j] == "(":
            k = s.find(")", j)
            j = (k + 1) if k != -1 else j
        return NAN, j, "nan"
    st = scan(s[i:])
    if not st["has_digit"]:
        return 0, 0, "zero"                       # 没有转换：符号不算消费，返回 +0
    if st["n"] == 0:
        return (PSN if neg else 0), i + st["consumed"], "zero"   # 合法的零串保号
    raw = raw_of(dict(st, neg=False))
    mag = st["exp10"] - st["sfrac"] - st["lzfrac"] + st["n"]
    if mag >= MAG_INF:
        return (INF_NEG if neg else INF_POS), i + st["consumed"], "inf"
    return (raw + PSN if neg else raw), i + st["consumed"], "num"


def trytes_of(raw):
    """raw 的 9 个 tryte（小端），guest 程序里 (unsigned char*)&x 的读回序。"""
    return [(raw // 243 ** i) % 243 for i in range(9)]


def sci(M, P):
    """M×10^P（M 无前导零）→ 规范科学记数串 d.ddd…eYYY。"""
    s = str(M)
    return (s[0] + "." + s[1:] if len(s) > 1 else s) + "e%d" % (P + len(s) - 1)
