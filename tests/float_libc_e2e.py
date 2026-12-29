#!/usr/bin/env python3
"""float_libc_e2e —— musl 浮点 libc 五函数契约（P4）。

被测：musl/strtod.c（strtod+atof）、musl/ecvt.c（ecvt+fcvt+gcvt）。
Oracle：Fraction 精确算术（宿主 Python 大整数）——"正确舍入"的定义本身，
不依赖任何浮点实现。Oracle 自校验：对随机 double 的精确值必须与
float.encode 逐位一致（见 §0）。
差分：guest（PyVM × C VM）字节级一致 + 对 oracle 一致。
已知编译器限制：未初始化全局量从零页 207 号字线性铺开，超过 ~1000 词会
踩进字符串/初始化全局区——本套件按 ≤40 case 分块规避（记入立项书 §5.6）。

语义要点（契约锁定，详见 TERNARY_FLOAT_PROPOSAL.md §5.6）：
  - double 形参/返回值 = TF40 raw（45-trit 字，guest 视角就是 int）
  - strtod：任意长度十进制输入正确舍入——全部有效数字参与，没有位数上限（B4.5-0′ 起与编译器
    字面量共用内核 cc/declit.c；此前自述「≤20 位正确」，实测恰 20 位小 10 倍）；
    inf/infinity/nan 接受（不区分大小写）；十六进制浮点不接受
  - ecvt：n∈{1..16} 保留否则 15（musl 无符号钳制怪癖）；±Inf/NaN →
    全 '0' 串 decpt=0 sign=符号位（TriRV 定义，musl 此处未定义）
  - fcvt：n≤lz 返回静态零串切片；有效位 >40 clamp（TriRV 定义）
  - gcvt：%g 规则（X<-4 或 X≥n → e 形态；去尾零）；±0 → "0"/"-0"
"""
import itertools
import os
import random
import subprocess
import sys
import threading
from concurrent.futures import ThreadPoolExecutor
from fractions import Fraction

import _bootstrap  # noqa: F401（模块路径引导——统一 sys.path）
import _tf40_dec as D               # 共享判据（十进制文本 → TF40 raw 的精确有理数舍入）
import _trvio
import float as tf
import vm as vm

QUICK = False
def qcut(seq):
    """--quick 模式下只取前 8 例（TDD 快速迭代）"""
    return seq[:8] if QUICK else seq

HERE = os.path.dirname(os.path.abspath(__file__))
CC = os.path.join(HERE, "..", "cc", "bin", "trirv_cc")
CVM = os.path.join(HERE, "..", "vm", "bin", "trirv_vm")

passed = 0
failed = 0
_check_lock = threading.Lock()
_SEQ = itertools.count()


def check(name, got, want):
    global passed, failed
    with _check_lock:
        if got == want:
            passed += 1
        else:
            failed += 1
            print("FAIL %s: got=%r want=%r" % (name, got, want))


# ============ §0 oracle ============
POW3N = [3 ** i for i in range(0, 700)]


def pow3(x):
    return POW3N[x] if x >= 0 else Fraction(1, POW3N[-x])


_P34 = 3 ** 34
_P33 = 3 ** 33
_P29 = 3 ** 29          # TF40：P_MANT（ADR-01 v2）
_P28 = 3 ** 28          # TF40：P_NORM
_PSIGN = 3 ** 39        # TF40：符号位权重（1 符号 + 10 阶码 + 29 尾数）


def exact_round(num, den):
    """正确舍入 num/den → TF40 raw（半升，对齐 trirv_float）。转调共享判据 tests/_tf40_dec.py。
    B4.5-0′ 前这里是一份转写：进位行写成 x += 1（与 libc 实现同错）。num/den > 0"""
    return D.exact_round(num, den)


def oracle_strtod(s):
    """strtod 主体序列 → (raw, consumed, kind)。转调共享判据 tests/_tf40_dec.py（只做数学，不看实现）。
    kind: 'num'/'inf'/'nan'/'zero'（zero = 无转换，或合法的零串——保号）。
    B4.5-0′ 前这里是 libc 实现的转写：只取前 20 位有效数字、小数指数却照数全部小数位、
    '-0' 的期望写成 +0——实现错了它跟着错。"""
    return D.oracle_strtod(s)


# oracle ecvt 数字生成（精确）
def oracle_digits(v, n):
    """正 Fraction v → (digits str of length n, decpt)。half-up + sticky 视作 exact。"""
    num, den = v.numerator, v.denominator
    D = 0
    while num >= den * 10:
        den *= 10
        D += 1
    while num < den:
        num *= 10
        D -= 1
    # [1,10)：取 n 位 + 舍入
    num2, den2 = num, den
    for _ in range(n - 1):
        num2 *= 10
    q, r = divmod(num2, den2)
    if 2 * r >= den2:
        q += 1
    ds = str(q)
    if len(ds) > n:
        D += 1
        ds = ds[:n]
    ds = ds + '0' * (n - len(ds))
    return ds, D + 1


def oracle_ecvt_parts(raw):
    """raw → (sign 0/1, is_special, Fraction |None)"""
    s = 1 if raw >= _PSIGN else 0
    rest = raw - s * _PSIGN
    E = rest // _P29
    M = rest - E * _P29
    if E >= 59048:
        return s, True, None
    if E == 0 and M == 0:
        return s, True, Fraction(0)
    e3 = E - 29524
    if e3 >= 0:
        v = Fraction(M * 3 ** e3, _P28)
    else:
        v = Fraction(M, _P28 * 3 ** (-e3))
    return s, False, v


def oracle_ecvt(raw, n):
    s, special, v = oracle_ecvt_parts(raw)
    if n < 1 or n > 16:
        n = 15
    if special:
        # ±0 → decpt=1（TriRV 定义）；±Inf/NaN → decpt=0
        return '0' * n, (1 if v == 0 else 0), s
    ds, D = oracle_digits(v, n)
    return ds, D, s


def oracle_fcvt(raw, n):
    s, special, v = oracle_ecvt_parts(raw)
    if n > 1400:
        n = 1400
    if n < 0:
        n = 0
    if special and v != 0:
        ds, D, sg = oracle_ecvt(raw, n)
        return ds, 0, s, 'ecvt'
    if v == 0:
        # 零串切片 "000..."+14-n：可见字符 = n+1（musl +1 quirk）
        if n > 14:
            n = 14
        return '0' * (n + 1), 1, (1 if raw >= _PSIGN else 0), 'zeros'
    D = oracle_ecvt(raw, 1)[1]
    lz = -D
    if n <= lz:
        # 零串切片：可见字符 = n+1（musl +1 quirk）
        if n > 14:
            n = 14
        if n < 0:
            n = 0
        return '0' * (n + 1), 1, s, 'zeros'
    ds, DD, sg = oracle_ecvt(raw, n + D)
    return ds, DD, sg, 'ecvt'


def oracle_gcvt(raw, nd):
    if nd <= 0:
        nd = 1
    if nd > 16:
        nd = 16
    s, special, v = oracle_ecvt_parts(raw)
    # NaN 判定：E==max && M!=0（必须在 Inf 早退前分清）
    rest = raw - (1 if raw >= _PSIGN else 0) * _PSIGN
    E = rest // _P29
    if E >= 59048:
        M = rest - E * _P29
        head = '-' if raw >= _PSIGN else ''
        return head + ('nan' if M != 0 else 'inf')
    if v == 0:
        return ('-0' if s else '0')
    ds, D, sg = oracle_ecvt(raw, nd)
    X = D - 1
    body = None
    if X < -4 or X >= nd:
        last = nd - 1
        while last > 0 and ds[last] == '0':
            last -= 1
        frac = ds[1:last + 1]
        body = ds[0] + ('.' + frac if frac else '')
        e = X
        body += 'e' + ('+' if e >= 0 else '-')
        e = abs(e)
        body += '%02d' % e if e < 100 else str(e)
    else:
        if D <= 0:
            body = '0.' + '0' * (-D) + ds
            body = body.rstrip('0')
            if body.endswith('.'):
                body += '0'
        elif D >= nd:
            body = ds + '0' * (D - nd)
        else:
            body = ds[:D] + '.' + ds[D:]
            body = body.rstrip('0')
            if body.endswith('.'):
                body = body[:-1]
    return ('-' if s else '') + body


# ============ §1 oracle 自校验（vs encode）============
def self_check():
    random.seed(7)
    bad = 0
    n = 0
    for i in range(300):
        d = abs(random.uniform(-1e6, 1e6)) * 10 ** random.randint(-280, 280)
        d = float(d)
        if d == 0 or d == float('inf'):
            continue
        n += 1
        oraw = exact_round(*d.as_integer_ratio())
        if oraw != tf.TF40.encode(d):
            bad += 1
    check("oracle 自校验 vs encode", bad, 0)


# ============ §2 guest 程序构造与运行 ============
CACHE_DIR = _bootstrap.project_tmp("float_cache")
_CACHE_ON = os.environ.get("TRV_FLOAT_CACHE", "1") != "0"
_TOOLS_DIGEST = None


def _tools_digest():
    global _TOOLS_DIGEST
    if _TOOLS_DIGEST is None:
        import hashlib
        h = hashlib.sha256()
        for p in (CC, CVM):
            with open(p, "rb") as fp:
                h.update(fp.read())
        h.update(sys.version.encode())
        _TOOLS_DIGEST = h.hexdigest()
    return _TOOLS_DIGEST


def _cache_key(src_path, link_paths):
    import hashlib
    h = hashlib.sha256()
    h.update(_tools_digest().encode())
    for p in [src_path] + list(link_paths):
        h.update(b"\0")
        with open(p, "rb") as fp:
            h.update(fp.read())
    h.update(("\0out=%d" % G_OUT_BYTES).encode())
    return h.hexdigest()[:32]


def raw_to_trytes(raw):
    return bytes((raw // 243 ** i) % 243 for i in range(8))   # TF40：XLEN 40 trit = 8 tryte


def run_guest(src_path, link_paths, pyvm=None):
    import json
    if pyvm is None:
        # PyVM 双 VM 差分默认仅在 TRV_FLOAT_E2E_FULL=1 时跑
        # （per-call 隔离后 2350 个小程序 × PyVM ≈ +8 分钟；C VM × oracle 已是全量正确性主检）
        pyvm = (not QUICK) and os.environ.get("TRV_FLOAT_E2E_FULL") == "1"
    # 每个 call 程序的输出由 (源码, 链接库, trirv_cc, CVM, 截断长度) 唯一决定。
    # 缓存观测值后热跑不再逐 call 起编译器/VM；冷跑（TRV_FLOAT_CACHE=0）
    # 仍全量编译执行。PyVM 全量模式绕过缓存（需要 .trv 文件本体）。
    key = None
    if _CACHE_ON and not pyvm:
        key = _cache_key(src_path, link_paths)
        cp = os.path.join(CACHE_DIR, key + ".json")
        try:
            with open(cp) as fp:
                d = json.load(fp)
            if d.get("err"):
                return None, None, None, d["err"]
            return None, bytes.fromhex(d["out"]), 0, None
        except (OSError, ValueError):
            pass
    trv = src_path.replace('.c', '.trv')
    args = [CC, src_path, trv]
    for p in link_paths:
        args += ['-l', p]
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        err = "COMPILE: " + r.stderr.strip()[:300]
        if key:
            os.makedirs(CACHE_DIR, exist_ok=True)
            with open(cp + ".tmp.%d" % threading.get_ident(), "w") as fp:
                json.dump({"err": err}, fp)
            os.replace(cp + ".tmp.%d" % threading.get_ident(), cp)
        return None, None, None, err
    # C VM（quick 模式只跑这个；PyVM 双差分在全量模式）
    r2 = subprocess.run([CVM, trv], capture_output=True, timeout=300)
    c_out = r2.stdout[:G_OUT_BYTES]
    if key:
        os.makedirs(CACHE_DIR, exist_ok=True)
        tmp = cp + ".tmp.%d" % threading.get_ident()
        with open(tmp, "w") as fp:
            json.dump({"out": c_out.hex()}, fp)
        os.replace(tmp, cp)
    if not pyvm:
        return None, c_out, 0, None
    # PyVM
    data = open(trv, 'rb').read()
    prog, mem, _packed = _trvio.load_bytes(data)
    c = vm.VM(prog, mem_init=mem).run(max_steps=2000000000)
    py_out = bytes(c.output)[:G_OUT_BYTES]
    return py_out, c_out, c.exit_code, None


G_OUT_BYTES = 0


# ============ §3 strtod 套件 ============
def suite_strtod():
    global G_OUT_BYTES
    random.seed(421)
    cases = []
    # 随机数字串
    for i in range(300):
        ndig = random.randint(1, 20)
        digs = str(random.randint(1, 9)) + ''.join(random.choice('0123456789')
                                                   for _ in range(ndig - 1))
        style = random.choice(['plain', 'dot', 'lead', 'exp', 'dotexp'])
        dotpos = random.randint(0, ndig)
        nfrac = ndig - dotpos
        if style == 'plain':
            s = digs
            P = 0
        elif style == 'dot':
            s = digs[:dotpos] + '.' + digs[dotpos:]
            P = -nfrac
        elif style == 'lead':
            s = '0.' + '0' * random.randint(0, 3) + digs
            P = -nfrac - random.randint(0, 3)
        elif style == 'exp':
            s = digs + 'e%d' % random.randint(-30, 30)
            P = 0
        else:
            s = digs[:dotpos] + '.' + digs[dotpos:] + 'e%d' % random.randint(-30, 30)
            P = -nfrac
        cases.append((s, int(digs), P))
    # tie / 边界构造
    for s in ["0.5", "1.5", "2.5", "0.05", "12.5", "0.0005", "6.5e2", "0.025",
              "1.25e1", "0.1", "0.2", "0.3", "1e-1", "2e-1", "3e-1",
              "12345678901234567890", "0.12345678901234567890123456789",
              "99999999999999999999", "1e308", "1e-308", "4.9e-324",
              "8.9e307", "2.2250738585072014e-308", "0", "-0", "0.0", "-0.0",
              # B4.5-0′：恰 20 位有效数字（旧实现小 10 倍）、进位与精确平局、百位数字、值域两端与大指数
              "98765432109876543210.0", "18446744073709551616.0", "16677181699666568.6",
              "16677181699666568.5", "16677181699666568.4", "5559060566555522.6",
              "3.1415926535897932384626433832795028841971693993751058209749445923078164062862089986280348253421170679",
              "1e14086", "3e14086", "1e14087", "-1e14087", "1e-14086", "1e-14087", "-1e-14087",
              "1e20000", "1e-20000", "1e800", "1e-800", "1.0000000000000000000000000000000001e0"]:
        m, _, ex = s.partition('e')
        E = int(ex) if ex else 0
        if '.' in m:
            ip, fp = m.split('.')
        else:
            ip, fp = m, ''
        ds = (ip + fp)
        neg = ds.startswith('-')
        core = ds.lstrip('0') or '0'
        cases.append((s, int(core), E - len(fp)))
    # 特殊值
    for s in ["inf", "INF", "Infinity", "-inf", "nan", "NAN", "nan(abc)",
              "-nan", "abc", "", "  ", "  42x", "1e", "e5", "-", "+", "."]:
        cases.append((s, None, None))

    cases = qcut(cases)
    N = len(cases)
    print("-- suite_strtod (cases=%d) --" % N, flush=True)
    CHUNK = 50                         # 50-call 程序：PyVM 秒级、全局槽安全（见文件头）
    for c0 in range(0, N, CHUNK):
        cs = cases[c0:c0 + CHUNK]
        nc = len(cs)
        G_OUT_BYTES = 24 * nc                                   # 3 字 × 8 tryte
        lines = []
        for i, (s, acc, P) in enumerate(cs):
            lines.append('    { char *e = 0; const char *q = %s;'
                         ' out[3*%d] = strtod(q, &e); out[3*%d+1] = (int)(e - q);'
                         ' out[3*%d+2] = 0; }' % (repr_cstr(s), i, i, i))
        srcg = ("int strtod(const char *s, char **e);\n"
                "int out[%d];\n"
                "int main(void) {\n" % (3 * nc)
                + "\n".join(lines) +
                "\n    write(1, out, %d);\n    return 0;\n}\n" % (24 * nc))
        sp = _bootstrap.scratch("sd_e2e", "sd_main.c")       # 仓库草稿目录（项目文件不放系统 /tmp）
        with open(sp, 'w') as f:
            f.write(srcg)
        py_out, c_out, exitc, err = run_guest(sp, [os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "libc-musl", "musl", "strtod.c")])
        if err:
            check("strtod 编译/运行 chunk@%d" % c0, err, None)
            continue
        if py_out is not None:
            check("strtod PyVM/CVM 输出一致 chunk@%d" % c0, py_out == c_out, True)
        gbuf = py_out if py_out is not None else c_out
        if len(gbuf) < 24 * nc:
            # VM 崩溃/输出截断：不逐 case 比对（读窗会 IndexError），整 chunk 记红
            check("strtod 输出长度 chunk@%d" % c0, len(gbuf), 24 * nc)
            continue
        for i, (s, acc, P) in enumerate(cs):
            base = 8 * 3 * i
            def rd(k, gbuf=gbuf, base=base):
                return sum(gbuf[base + 8 * k + j] * 243 ** j for j in range(8))
            gr = rd(0)
            ge = rd(1)
            oraw, oend, kind = oracle_strtod(s)
            check("strtod %r raw" % s, gr, oraw)
            check("strtod %r end" % s, ge, oend)


def repr_cstr(s):
    out = '"'
    for ch in s:
        if ch == '"':
            out += '\\"'
        elif ch == '\\':
            out += '\\\\'
        else:
            out += ch
    return out + '"'


# ============ §4 ecvt/fcvt/gcvt 套件 ============
def suite_ecvt_fcvt_gcvt():
    global G_OUT_BYTES
    CH = 40                            # 分块防全局踩字符串区
    random.seed(97)
    raws = []
    for i in range(150):
        e3 = random.randint(-200, 200)
        M = random.randint(_P28, _P29 - 1)
        raws.append(M + (e3 + 29524) * _P29)
    raws += [0, tf.TF40.ZERO_NEG, tf.TF40.INF_POS, tf.TF40.INF_NEG, tf.TF40.NAN,
             _P28 + 29524 * _P29,               # 1.0
             2 * _P28 + 29524 * _P29]           # 2.0
    N = len(raws)

    # ---- ecvt/fcvt/gcvt：每 call 一个独立 guest 程序 ----
    # trirv 链接器对多单元全局槽不重定位：主文件的提升局部量/全局数组会与
    # 库单元全局在同一槽碰撞（实测 ec_core 的 g_ec_w 被踩后 ec_mul 死循环）。
    # 单 call 程序已证 48/48 全过（bisector），故按 call 隔离。
    import vm as tvm

    def rd_word(buf, word_off):
        return sum(buf[word_off * 8 + k] * 243 ** k for k in range(8))   # TF40：8 tryte/字

    def suite_one(fn_name, decl_head, call_specs, check_fn):
        MT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "libc-musl", "musl")
        # TRV-TEMP-FLOAT-GUARD：ecvt/fcvt/gcvt 的 musl 原型是 double 形参——在本目标上就是 TF40 raw 载体，
        # 库体是纯整数代码（strtod.c 头注释）。2026-12-06 用户拍板：trirv_cc 的临时浮点拦截改在语义层
        # （只拒浮点算术 / 比较 / 真值 / 整浮转换），同类型载体搬运放行——库单元原生编译，不再经 long long
        # 载体副本。调用程序按真接口写：`double v;` 经指针别名写入 raw 位型再传参（与库内
        # `raw = *(int *)&value;` 同一惯用法）。此前调用程序声明的是 `int raw` 形参、把整数直接传给
        # 库里的 double 形参——那是跨单元看不见的 int→double 隐式转换，正是语义层要拒的写法。
        LIBS = [os.path.join(MT, f) for f in ("ec_core.c", "ecvt.c", "fcvt.c", "gcvt.c")]

        def one(item):
            k, (call_src, oracle_args) = item
            srcg = (decl_head +
                    "int main(void) {\n" + call_src + "\n    return 0;\n}\n")
            sp = _bootstrap.scratch("ec_e2e", "%s_%d_main.c" % (fn_name, next(_SEQ)))   # 同名套件并发跑，文件名须唯一
            with open(sp, 'w') as f:
                f.write(srcg)
            py_out, c_out, exitc, err = run_guest(sp, LIBS)
            if err:
                check("%s#%d 编译/运行" % (fn_name, k), err, None)
                return
            if py_out is not None:
                check("%s#%d PyVM/CVM 输出一致" % (fn_name, k), py_out == c_out, True)
            check_fn(k, c_out, oracle_args)

        # 每个 call 是独立 trirv_cc 编译 + C VM 进程；串行 ~2500 次是
        # 本套件 74s 的主因。4 路并行后与门禁 --jobs 4 的核数匹配。
        with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
            list(ex.map(one, enumerate(call_specs)))

    # ---- ecvt ----
    ns = [1, 5, 15, 16, 0, 20]

    def ecvt_check(k, buf, oracle_args):
        raw, nn = oracle_args
        eff = nn if 1 <= nn <= 16 else 15
        dp = tvm.s(rd_word(buf, 0))
        sg = tvm.s(rd_word(buf, 1))
        digs = bytes(buf[16 + 8 * i] for i in range(eff)).decode(errors="replace")
        ods, odp, osg = oracle_ecvt(raw, nn)
        check("ecvt raw#%d n=%d digits" % (k, nn), digs, ods)
        check("ecvt raw#%d n=%d dp/sig" % (k, nn), (dp, sg), (odp, osg))

    call_specs = []
    for nn in ns:
        eff = nn if 1 <= nn <= 16 else 15      # musl 钳制：n<1||n>16 → 15
        for raw in raws:
            call_src = ('    { int rv = %d; double v; *(int *)&v = rv; int dp = -9, sg = -9;'
                        ' int *b = ecvt(v, %d, &dp, &sg);'
                        ' write(1, &dp, 8); write(1, &sg, 8);'
                        ' write(1, b, 8 * %d); }' % (raw, eff, eff + 1))
            call_specs.append((call_src, (raw, nn)))
    suite_one("ecvt", "char *ecvt(double value, int n, int *decpt, int *sign);\n",
              call_specs, ecvt_check)

    # ---- fcvt ----
    nsf = [0, 2, 6, 15, 1000]

    _fc_dbg = {"n": 0}

    def fcvt_check(k, buf, oracle_args):
        raw, nn = oracle_args
        try:
            _fc_inner(k, buf, raw, nn)
        except IndexError:
            print("FCVT OOB call#%d buflen=%d" % (k, len(buf)), flush=True)
            raise

    def _fc_inner(k, buf, raw, nn):
        dp = tvm.s(rd_word(buf, 0))
        sg = tvm.s(rd_word(buf, 1))
        chars = []
        wi = 0
        while 16 + 8 * wi < len(buf) and wi < 17:
            c = buf[16 + 8 * wi]
            if c == 0:
                break
            chars.append(chr(c))
            wi += 1
        ds = ''.join(chars)
        ods, odp, osg, _ = oracle_fcvt(raw, nn)
        check("fcvt raw#%d n=%d digits" % (k, nn), ds, ods)
        check("fcvt raw#%d n=%d dp/sig" % (k, nn), (dp, sg), (odp, osg))

    call_specs = []
    for nn in nsf:
        for raw in raws:
            call_src = ('    { int rv = %d; double v; *(int *)&v = rv; int dp = -9, sg = -9;'
                        ' char *b = fcvt(v, %d, &dp, &sg);'
                        ' write(1, &dp, 8); write(1, &sg, 8);'
                        ' write(1, b, 128); }' % (raw, nn))
            call_specs.append((call_src, (raw, nn)))
    suite_one("fcvt", "char *fcvt(double value, int n, int *decpt, int *sign);\n",
              call_specs, fcvt_check)

    # ---- gcvt ----
    nsg = [1, 6, 13, 17, 0]

    def gcvt_check(k, buf, oracle_args):
        raw, nn = oracle_args
        gs = bytes(buf[i] for i in range(64)).split(b'\x00')[0].decode(errors="replace")
        og = oracle_gcvt(raw, nn)
        check("gcvt raw#%d nd=%d" % (k, nn), gs, og)

    call_specs = []
    for nn in nsg:
        for raw in raws:
            call_src = ('    { int rv = %d; double v; *(int *)&v = rv; char GB[64]; char *b = gcvt(v, %d, GB);'
                        ' write(1, GB, 64); }' % (raw, nn))
            call_specs.append((call_src, (raw, nn)))
    suite_one("gcvt", "char *gcvt(double value, int n, char *buf);\n",
              call_specs, gcvt_check)


def main():
    global QUICK
    QUICK = '--quick' in sys.argv
    self_check()
    suite_strtod()
    suite_ecvt_fcvt_gcvt()
    print("\n浮点 libc 契约：%d PASS / %d FAIL" % (passed, failed))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
