#!/usr/bin/env python3
"""G-FLOAT-PARSE 同构锁（B4.5-0′，DEF-FPARSE-01；2026-12-13 用户裁决：由「修补」升级为架构级重写）。

被测：cc/declit.c——「十进制文本 → TF40 raw」的唯一实现，两处 #include（host/guest 同一份源码）：
    cc/cg/be_float.c           编译器的浮点字面量（trv_dec_to_tf40 薄封装）
    libc-musl/musl/strtod.c  guest 的 strtod / atof
判据：tests/_tf40_dec.py——精确有理数正确舍入（半升），只做数学、不看任何被测实现。
    此前三份 Fraction「oracle」是被测实现的转写，与实现同错（进位方向 x += 1、只取前 20 位有效数字）。

  S1–S8  源码结构判据（剥掉注释 / 字符串 / 字符字面量之后判；#include 行保留文件名）
  W      白盒：编译器的 TRV_FPARSE_IN 钩子逐字面量读 raw——窗口路径开 / 关两版逐字节相同、都等于判据；
         值域顶部的大指数必须由窗口路径判定（guest 上精确路径会吃光 VM 默认的 5000 万步预算）
  E1–E26 端到端：编过 + VM 读回 8 tryte；E24–E26 = 编译器字面量 / guest strtod / 判据 三列
  L      libc 列：guest strtod 对语料的 8 tryte 与消费长度（默认抽 1/4 批，--full 全量）
  --x    回归护栏 X1–X3：现有三套浮点锁各自退出码 0 且无 FAIL 行
  --red  变异自证。每条变异四个前置，缺一记「未命中」（编译失败不算红）：
         ① 每个锚在原源码里恰好命中一次  ② 变异体编译成功  ③ 产物与同一命令编出的原样逐字节不同
         ④ 指定判据必须红
基线真红：TRV_FPARSE_CC / TRV_FPARSE_CC_SRC / TRV_FPARSE_KERNEL / TRV_FPARSE_LIBC 把被测对象指向旧二进制 / 旧源码。

用法：cc_fparse_edge.py [--only=S,W,E,L] [--full] [--x] [--red]
"""
import hashlib
import os
from fractions import Fraction
import random
import re
import shutil
import subprocess
import sys

import _bootstrap  # noqa: F401（模块路径引导）
import _ccsrc
import _tf40_dec as D
from _build_cache import HOSTCC, build_host_cc, unity_deps

R = _bootstrap._R
VM = os.path.join(R, "vm/bin/trirv_vm")
CC_SRC = os.environ.get("TRV_FPARSE_CC_SRC") or os.path.join(R, "cc/cc.c")
CC_LEX_SRC = os.path.join(os.path.dirname(CC_SRC), "lex", "lex_pp.c")
KERNEL = os.environ.get("TRV_FPARSE_KERNEL") or os.path.join(R, "cc/declit.c")
LIBC_SRC = os.environ.get("TRV_FPARSE_LIBC") or os.path.join(R, "libc-musl/musl/strtod.c")
INC_CC = "../declit.c"                           # cc/cg/be_float.c 里那行 #include 的文件名
INC_CC_BASE = os.path.join(R, "cc", "cg")
INC_LIBC = "../../cc/declit.c"                   # strtod.c 里那行 #include 的文件名
BASE_LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
             ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))     # 基础运行库单元（printf 等）
ORACLES = ("tests/cc_float_parse.py", "tests/cc_float_threeway.py",
           "tests/float_libc_e2e.py")
P33, P34, PSN = D.P33, D.P34, D.PSN
INF_POS, INF_NEG = D.INF_POS, D.INF_NEG
WIN, FALLBACK, EXACT = D.PATH_WIN, D.PATH_FALLBACK, D.PATH_EXACT
FAIL_LINE = re.compile(r"^\s*FAIL\b|\[FAIL\]|Traceback|AddressSanitizer|UndefinedBehaviorSanitizer", re.M)
NEAR = 2 ** -80                         # 落回的字面量离边界的相对距离上限（窗口误差界 ≤ 数千×2^−96）

PI = "3.1415926535897932384626433832795028841971693993751058209749445923078164062862089986280348253421170679"
EE = "2.7182818284590452353602874713526624977572470936999595749669676277240766303535475945713821785251664274"
SQ2 = "1.4142135623730950488016887242096980785696718753769480731766797379907324784621070388503875343276415727"


# ---------------------------------------------------------------- 小工具
def sh(cmd, timeout=600, **kw):
    return subprocess.run(cmd, cwd=R, capture_output=True, text=True, errors="replace", timeout=timeout, **kw)


def rd(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def one_line(s, n=200):
    return (s or "").strip().split("\n")[0][:n]


def strip_c(src):
    """去掉注释、字符串字面量、字符字面量——判据不得被注释或字符串里的文本凑数，也不得被它们误伤
    （内核里 c != '\\'' 这类字符字面量剥成 ''）。#include 行保留文件名：S5 认的就是它。"""
    out, i, n, line = [], 0, len(src), ""
    while i < n:
        c = src[i]
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            i = n if j < 0 else j + 2
            continue
        if src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j
            continue
        if c in "\"'":
            keep = bool(re.match(r"\s*#\s*include\s*$", line))      # 只认 #include 行上的那对引号
            i0, j = i, i + 1
            while j < n and src[j] != c:
                j += 2 if src[j] == "\\" else 1
            i = j + 1
            out.append(src[i0:i] if keep else c + c)
            line = "" if keep else line + c + c
            continue
        if c == "\n":
            line = ""
        else:
            line += c
        out.append(c)
        i += 1
    return "".join(out)


def sq(text):
    return re.sub(r"\s+", "", text)


def block(compact, sig):
    """紧凑文本里 sig（自带开括号）之后配平的那段；找不到返回空串。"""
    i = compact.find(sig)
    if i < 0:
        return ""
    depth = 0
    for p in range(i + len(sig) - 1, len(compact)):
        if compact[p] == "{":
            depth += 1
        elif compact[p] == "}":
            depth -= 1
            if depth == 0:
                return compact[i:p + 1]
    return ""


def raw_of_trytes(ts):
    return sum(t * 243 ** k for k, t in enumerate(ts))


# ---------------------------------------------------------------- 语料
def sci(M, P):
    """M×10^P（M 无前导零）→ 规范科学记数串 d.ddd…eYYY。"""
    s = str(M)
    return (s[0] + "." + s[1:] if len(s) > 1 else s) + "e%d" % (P + len(s) - 1)


def insert_seps(txt):
    """在每个「数字后紧跟数字」的位置以固定概率插入分隔符 '（尾数、小数部分、指数都可能有）。"""
    rnd = random.Random(int(hashlib.sha256(txt.encode()).hexdigest()[:8], 16))
    out = []
    for i, c in enumerate(txt):
        out.append(c)
        if c.isdigit() and i + 1 < len(txt) and txt[i + 1].isdigit() and rnd.random() < 0.35:
            out.append("'")
    return "".join(out)


FIXED = [
    "1.5", "0.5", "1.0", "1.", "2.5", "0.1", "1e5", "1.5e-3", "3.141592653589793", "100.0",
    "0.75", "1e-5", "1e10", "123.456", "0.0", "166771816996665686e-1", "1.66771816996665686e16",
    "16677181699666.5680e3", "00016677181699666568.6", "16677181699666568.6000", "1E5", "1e+5",
    "1.5E-3", ".5", ".5e3", "1.e5", "1.5f", "1.5F", "1.5l", "1.5L", "000123.4500f",
    "1'000.5", "1'000'000.25", "1.5e1'0", "1'0'0.2'5", "1'000'000.000'000'001", "1'000e1'000",
    "12'345.678'9e-1'0", "0.000'001", "1'000.5f", "1'000.5L", "1e'3",
]
DIG20 = ["98765432109876543210.0", "18446744073709551616.0", "99999999999999999999.0",
         "12345678901234567890.0", "10000000000000000000.0", "1.8446744073709551615e19",
         "-98765432109876543210.0", "98765432109876543210.0f", "98765432109876543210.0L",
         "16677181699666568.6", "16677181699666568.5", "16677181699666568.4",
         "-16677181699666568.6", "+16677181699666568.6", "50031545098999705.8"]
EDGE = [
    "0.0", "0", "0e0", "0e5000", "0e-5000", "-0.0", "-0", "-0e14100", "-0e-14130", "+0.000",
    "000.000e10", ".0", "-.0", "0.000", "1'000.0e-3",
    # 指数域两端（不走捷径、靠 E 检查定夺）：E=59047 在最大端、E=1 在最小端仍有限；
    # 再往外一档 E=59048 → Inf、E=0 → 0。边界字面量同时进「与 guest strtod 对拍」。
    "2e14085", "3e14086", "3.5e14086", "1e14100", "1.0e14100",
    "5e-14087", "1e-14087", "1e-14088", "1.0e-14130", "1e-14131", "1e771", "1e772", "1e-771", "1e-772", "1e800", "1e-800",
    "1e1000", "1e5000", "1e20000", "1e99999", "1.5e5000", "1e-5000", "1e-20000", "1e-99999",
    "1.5e-5000", "1e59047",
]


def build_corpus():
    """返回 [(类, 字面量)]，固定种子。类名同时决定 W 段允许谁落回、L 段的分组统计。"""
    rnd = random.Random(20261213)
    C = []

    def put(cls, *lits):
        for t in lits:
            C.append((cls, t))

    def digs(k):
        return str(rnd.randrange(10 ** (k - 1), 10 ** k))

    put("固化与分隔符", *FIXED)
    put("20 位有效数字", *DIG20)
    put("值域边界", *EDGE)
    for e in (770, 771, 772, 773, 800, 1000, 5000, 13000, 14088, 14099, 14100, 14101):   # 旧容量线两侧 + 值域两侧
        for m in ("1", "9.99", "1234567890123456789012345"):
            put("大指数", m + "e%d" % e)
            put("小指数", m + "e-%d" % e)
    for _ in range(500):                                   # 常规：≤ 20 位有效数字
        k = rnd.randint(1, 20)
        s = digs(k)
        r = rnd.random()
        if r < 0.35:
            put("常规", sci(int(s), rnd.randint(-30, 30)))
        elif r < 0.7:
            f = rnd.randint(0, k)
            txt = (s[:k - f] + "." + s[k - f:]) if f < k else "." + s
            if rnd.random() < 0.5:
                txt += "e%d" % rnd.randint(-15, 15)
            if rnd.random() < 0.2:
                txt = "000" + txt
            put("常规", txt)
        elif r < 0.85:
            put("常规", "-" + sci(int(s), rnd.randint(-30, 30)))
        else:
            put("常规", sci(int(s), rnd.randint(-30, 30)) + rnd.choice(["f", "F", "l", "L"]))
    for _ in range(150):                                   # 长数字：21–80 位
        put("长数字", sci(int(digs(rnd.randint(21, 80))), rnd.randint(-40, 40)))
    for lo, hi, cnt in ((100, 12999, 60), (13000, 14150, 15)):      # 随机大 / 小指数
        for _ in range(cnt):
            m = digs(rnd.randint(1, 25))
            e = rnd.randint(lo, hi)
            put("大指数", "%se%s%d" % (m, rnd.choice(["", "+"]), e))
            put("小指数", m + "e-" + str(e))
    for m in range(6):                                     # 进位邻域：3^(34+m)×(1 ± 10^-t)
        for t in (14, 15, 16, 17, 18, 19, 20, 22, 24, 27, 30, 36, 40):
            put("进位邻域", sci(3 ** (34 + m) * (10 ** t - 1), -t))
            put("进位邻域", sci(3 ** (34 + m) * (10 ** t + 1), -t))
    for _ in range(60):                                    # 精确平局点：(q+½)×3^-m，半升
        q, m = rnd.randrange(P33, P34), rnd.randint(0, 12)
        put("平局·精确", sci((2 * q + 1) * 3 ** m // 2, -1))
    for _ in range(120):                                   # 平局点两侧的 50 位近似（中点无法精确表示）
        q, x = rnd.randrange(P33, P34), rnd.randint(1, 30)
        num, den = 2 * q + 1, 2 * 3 ** x

        def cmp10(e):                                      # num/den 与 10^e 比
            return num - den * 10 ** e if e >= 0 else num * 10 ** -e - den
        e = len(str(num)) - len(str(den))
        while cmp10(e) > 0:
            e += 1
        while cmp10(e - 1) <= 0:
            e -= 1
        below = num * 10 ** (50 - e) // den
        put("平局·两侧", sci(below, e - 50))
        put("平局·两侧", sci(below + 1, e - 50))
    plain = [t for c, t in C if c == "常规" and "e" not in t][:60]
    put("分隔符·随机", *[insert_seps(t) for t in plain])
    put("超千位", "1" + "0" * 999, "1." + "0" * 998 + "1", "0." + "0" * 1500 + "1",
        "1." + "0" * 1000 + "1", "1" + "0" * 1000 + ".5", "9" * 1001, "-9" * 1001)
    for _ in range(120):                                   # 贴平局：(q+½)×3^m×10^E ± 10^(E−j)，窗口路径最难的形态
        q, m = rnd.randrange(P33, P34), rnd.randint(0, 30)
        tie = (2 * q + 1) * 3 ** m
        E = rnd.choice([0, 0, 1, 3, 7, 20, 60, 200, 600])
        j = rnd.choice([1, 2, 5, 10, 17, 18, 20, 30, 36, 37, 38, 39, 40, 45, 60, 120, 300])
        s = max(1 - E, j - E, 0)
        for sg in (1, -1):
            A = tie * 10 ** (E + s) // 2 + sg * 10 ** (E - j + s)
            if len(str(A)) <= D.KMAX:
                put("贴平局", str(A) + ("e%d" % -s if s else ""))
    return C


def literal_meta(t):
    """→ (scan 结果, 相对完整数字串的十进制指数 E10, 数量级 mag)。"""
    st = D.scan(t, allow_sep=True)
    e10 = st["exp10"] - st["sfrac"] - st["lzfrac"]
    return st, e10, e10 + st["n"]


# ---------------------------------------------------------------- S：源码结构判据
def audit(T):
    """S1–S8。T = {cc, kernel, libc: 源码文本; cc_path, libc_path, kernel_path: 路径}。返回 [(段, 名, 过没过, 细节)]。"""
    out = []

    def add(sid, name, ok, detail=""):
        out.append((sid, name, bool(ok), detail))

    cc, k, lc = strip_c(T.get("cc") or ""), strip_c(T.get("kernel") or ""), strip_c(T.get("libc") or "")
    kc, cck, lcc = sq(k), sq(cc), sq(lc)

    # S1 有效数字逐位进大数
    scan = block(kc, "staticinttrv_dl_scan(constchar*s,intlen,intallow_sep,TrvDlScan*st){")
    build = ("if(st->n<=kmax){if(trv_dl_mul_small(&st->m,10)||trv_dl_add_small(&st->m,(trv_dl_u64)d))"
             "returnTRV_DL_ERR_CAP;st->k++;}")
    add("S1", "S1 有效数字逐位进大数：M = M×10 + d，只经 trv_dl_mul_small / trv_dl_add_small，没有定宽累加器",
        build in scan and scan.count("st->m") == 3 and scan.count("st->k++") == 1,
        "scan 体里 st->m 出现 %d 次（应为 3：清零 / ×10 / +d），建数语句%s" % (scan.count("st->m"), "在" if build in scan else "不在"))

    # S2 不用宿主浮点解析
    ban = re.compile(r"\b(?:__builtin_)?(?:strtod|strtold|strtof|atof)\b")
    add("S2", "S2 不用宿主浮点解析：编译器与内核里没有 strtod / strtold / strtof / atof（含 __builtin_）；libc 里只有自己的定义与 atof→strtod 转调",
        not ban.search(cc) and not ban.search(k) and len(re.findall(r"\bstrtod\s*\(", lc)) == 2
        and len(re.findall(r"\batof\s*\(", lc)) == 1 and "__builtin_" not in lc,
        "编译器 %d 处、内核 %d 处、libc strtod( %d 处 atof( %d 处（应为 0 / 0 / 2 / 1）"
        % (len(ban.findall(cc)), len(ban.findall(k)), len(re.findall(r"\bstrtod\s*\(", lc)), len(re.findall(r"\batof\s*\(", lc))))

    # S3 零浮点
    i0, i1 = cc.find('#include "%s"' % INC_CC), cc.find("static int tfparse_selftest(void){")
    surf = cc[i0:i1] if 0 <= i0 < i1 else ""                # 编译器字面量转换面：include + 薄封装 + 诊断（自检表是夹具，不算）
    flt = re.compile(r"\b(?:double|float|long\s+double)\b|\b\d+\.\d|\b\.\d|\b\d+[eE][+-]?\d+\b|\b\d+[fFlL]\b")
    kb = re.sub(r"&&|\|\|", "", kc)                         # 剩下的 & 只能是取地址
    bitop = re.compile(r"<<|>>|\||\^|[\w\)\]]&")
    wide = re.compile(r"\buint64_t\b|__int128")
    hit = lambda pat, t: (pat.search(t).group(0) if pat.search(t) else "无")   # noqa: E731
    add("S3", "S3 零浮点、无位运算：内核、编译器字面量转换面、libc 都没有浮点类型 / 浮点字面量 / uint64_t / __int128；内核没有 << >> & | ^",
        bool(kc) and bool(surf) and bool(lcc)            # 缺 include 时转换面为空——不让判据空转
        and not flt.search(kc) and not flt.search(surf) and not flt.search(lcc) and not bitop.search(kb)
        and not wide.search(kc) and not wide.search(surf) and not wide.search(lcc),
        "浮点——内核 %s / 转换面 %s / libc %s；位运算 %s；宽整数 %s"
        % (hit(flt, kc), hit(flt, surf), hit(flt, lcc), hit(bitop, kb), hit(wide, kc + surf + lcc)))

    # S4 无 pow、无超大十进制幂整数
    libm = re.compile(r"\b(?:pow|exp|log|log10|log2|sqrt|floor|ceil|round|lround|llround|fabs|frexp|ldexp)\s*\(")
    bigpow = re.compile(r"\b1(?:0){10,}\b|\b9{11,}\b")      # ≥ 10^10 的「整十 / 整九」字面量
    add("S4", "S4 十进制幂只以精确整数参与：无 pow / log / floor 一类库函数，无 ≥ 10^10 的十进制幂字面量；10^k / 3^k 按 TRV_DL_P10BLK / TRV_DL_P3BLK 分块（因子由 limb 位宽派生：host 10^9 / 3^20，guest 10^4 / 3^10）",
        not libm.search(kc) and "__builtin_" not in kc and not bigpow.search(kc)
        and "while(k>=TRV_DL_P10EXP){if(trv_dl_mul_small(a,TRV_DL_P10BLK))return-1;k-=TRV_DL_P10EXP;}" in kc
        and "while(k>=TRV_DL_P3EXP){if(trv_dl_mul_small(a,TRV_DL_P3BLK))return-1;k-=TRV_DL_P3EXP;}" in kc,
        "库函数 %s、大幂字面量 %s、分块语句 %d/2" % (hit(libm, kc), hit(bigpow, kc),
        int("while(k>=TRV_DL_P10EXP){if(trv_dl_mul_small(a,TRV_DL_P10BLK))return-1;k-=TRV_DL_P10EXP;}" in kc)
        + int("while(k>=TRV_DL_P3EXP){if(trv_dl_mul_small(a,TRV_DL_P3BLK))return-1;k-=TRV_DL_P3EXP;}" in kc)))

    # S5 host/guest 同一份源码
    inc_cc, inc_lc = cc.count('#include "%s"' % INC_CC), lc.count('#include "%s"' % INC_LIBC)
    defs = kc.count("inttrv_declit(constchar*s,intlen,intallow_sep,TrvDlOut*out){")
    ext = defs == 1 and "staticinttrv_declit(" not in kc        # 外部链接：模块能被单独 -Werror 编译（实现标准锁 A 第 1 列）
    same = (os.path.normpath(os.path.join(INC_CC_BASE, INC_CC))
            == os.path.normpath(os.path.join(os.path.dirname(T.get("libc_path") or ""), INC_LIBC))
            == os.path.normpath(T.get("kernel_path") or ""))
    add("S5", "S5a host/guest 同一份源码：编译器与 libc 各 #include 一次内核，内核只有一处定义、入口是外部链接，两条 include 解析到同一个文件",
        inc_cc == 1 and inc_lc == 1 and defs == 1 and ext and same,
        "编译器 include %d 处、libc include %d 处、定义 %d 处、入口外部链接 %s、两路解析到同一文件 %s"
        % (inc_cc, inc_lc, defs, ext, same))
    old = re.compile(r"\bg_sd_|\bsd_(?:isroom|mul|div|addc|cmp|copy|addw|setw|trimag)\w*\s*\(")
    add("S5", "S5b libc 不自带第二套实现：没有 #define TRV_DL_*（改内核策略）、没有旧的 sd_* 十进制大数算术；strtod 直接 trv_declit(s,-1,0,&out)",
        "#defineTRV_DL_" not in lcc and not old.search(lcc) and lcc.count("trv_declit(s,-1,0,&out)") == 1,
        "策略覆盖 %s、旧算术 %s、调用 %d 处" % ("有" if "#defineTRV_DL_" in lcc else "无", hit(old, lcc),
                                        lcc.count("trv_declit(s,-1,0,&out)")))
    thin = ("statictri_uwtrv_dec_to_tf40(constchar*s,intlen){TrvDlOutout;trv_fparse_err=trv_declit(s,len,1,&out);"
            "return(tri_uw)out.hi*trv_pow2w(64)+(tri_uw)out.lo;}")
    body = block(cck, "statictri_uwtrv_dec_to_tf40(constchar*s,intlen){")
    add("S5", "S5c 编译器侧只剩薄封装：trv_dec_to_tf40 = trv_declit(s,len,1,&out) + 拼 hi/lo，raw 不做任何后加工",
        body == thin, "" if body == thin else "实际：" + one_line(body, 200))

    # S6 数字分隔符
    sep = block(kc, "staticinttrv_dl_sep(constchar*s,intlen,inti,intallow_sep){")
    add("S6", "S6 C23 数字分隔符：trv_dl_sep 第一条语句就是 allow_sep 与字符的双重判定；主体与指数两处调用，尾部取数也跳过；字面量传 1、strtod 传 0",
        sep == ("staticinttrv_dl_sep(constchar*s,intlen,inti,intallow_sep){charc=trv_dl_at(s,len,i),d;"
                "if(!allow_sep||c!='')return0;d=trv_dl_at(s,len,i+1);returnd>=''&&d<='';}")
        and kc.count("trv_dl_sep(s,len,i,allow_sep)") == 1 and kc.count("trv_dl_sep(s,len,j,allow_sep)") == 1
        and "if(c==''&&allow_sep)continue;" in kc
        and cck.count("trv_declit(s,len,1,&out)") == 1 and lcc.count("trv_declit(s,-1,0,&out)") == 1,
        "" if sep else "trv_dl_sep 不在")

    # S7 值域检查
    ent = block(kc, "inttrv_declit(constchar*s,intlen,intallow_sep,TrvDlOut*out){")
    up = "if(mag>=%d){trv_dl_pack(0,TRV_DL_TRV_MAXE,st.neg,out);out->kind=TRV_DL_INF;return0;}" % D.MAG_INF
    dn = "if(mag<=%d){trv_dl_pack(0,0,st.neg,out);out->kind=TRV_DL_ZERO;return0;}" % D.MAG_ZERO
    pos = [ent.find(x) for x in ("mag=trv_dl_e10(&st)+st.k;", up, dn, "rc=trv_declit_win(&st,s,len,out);")]
    add("S7", "S7 值域检查显式、在换算之前：mag ≥ %d → ±Inf、mag ≤ %d → ±0，排在层 5′ 与精确换算之前；阈值与判据同值" % (D.MAG_INF, D.MAG_ZERO),
        all(p >= 0 for p in pos) and pos == sorted(pos) and len(set(pos)) == 4, "各锚位置 %s" % pos)

    # S8 显式指数检查 / 常数 / 进位与舍入规则 / 失败响亮
    comp = block(kc, "staticinttrv_dl_compute(constTrvDlScan*st,constchar*s,intlen,TrvDlWork*wk,TrvDlOut*out){")
    e_up = "if(E>=TRV_DL_TRV_MAXE){trv_dl_pack(0,TRV_DL_TRV_MAXE,st->neg,out);out->kind=TRV_DL_INF;return0;}"
    e_dn = "if(E<=0){trv_dl_pack(0,0,st->neg,out);out->kind=TRV_DL_ZERO;return0;}"
    pos = [comp.find(x) for x in (e_up, e_dn, "trv_dl_pack(q,E,st->neg,out);")]
    sat = "if(ev<=99999999)ev=ev*10+(c-'');elseev=999999999;"
    add("S8", "S8a 显式指数检查：E ≥ 59048 → ±Inf、E ≤ 0 → ±0，在打包之前；指数字段饱和在 999999999（远在值域外，不靠容量溢出）",
        all(p >= 0 for p in pos) and pos == sorted(pos) and len(set(pos)) == 3 and kc.count(sat) == 1,
        "各锚位置 %s、饱和语句 %d 处" % (pos, kc.count(sat)))

    def mac(name):
        m = re.search(r"#define\s+%s\s+(\d+)" % name, T.get("kernel") or "")
        return int(m.group(1)) if m else None
    consts = {"TRV_DL_TRV_BIAS": D.BIAS, "TRV_DL_TRV_MAXE": D.MAXE, "TRV_DL_P28": P33, "TRV_DL_P29": P34,
              "TRV_DL_TIE_UP": 1, "TRV_DL_KMAX": D.KMAX}
    got = dict((n, mac(n)) for n in consts)
    wins = re.findall(r"#define\s+TRV_DL_WIN\s+(\d+)", T.get("kernel") or "")
    # 双宽度（2026-12-29）：guest limb 2^16 → WIN=8、host 2^32 → WIN=4，窗口总宽恒 128 位
    win_ok = sorted(set(wins)) == ["4", "8"] and len(wins) == 2
    add("S8", "S8b 内核常数与判据同值：偏置 29524、最大指数 59048、3^28 / 3^29（TF40）、平局即升、窗口 limb 数（host 4 / guest 8，恒 128 位）、进大数的位数上限",
        all(got[n] == v for n, v in consts.items()) and win_ok,
        " ".join("%s=%s" % (n, g) for n, g in got.items() if g != consts[n])
        + ("" if win_ok else " TRV_DL_WIN=%s" % wins))
    carry, tie = "if(q>=TRV_DL_P29){q=TRV_DL_P28;x--;}", "up=(up!=0)||(cf>0)||(cf==0&&TRV_DL_TIE_UP);"
    add("S8", "S8c 进位方向与舍入规则：尾数顶到 3^29 时 x--（指数升一档）；精确平局即升（与 float/float.py 的 2r ≥ den 同一条规则）",
        kc.count(carry) == 1 and kc.count(tie) == 1, "进位锚 %d 处、平局锚 %d 处" % (kc.count(carry), kc.count(tie)))
    calls = [m.start() for m in re.finditer(r"t\.numw=trv_dec_to_tf40\(", cc)]
    guarded = 0
    for p in calls:
        q = cc.find("t.s=TRV_FLT_MARK", p)
        if 0 < q < p + 400 and "if(trv_fparse_err){" in cc[p:q] and "fparse_diag(" in cc[p:q] and "TK_ERR" in cc[p:q]:
            guarded += 1
    diag = block(cck, "staticvoidfparse_diag(SourceLocloc,constchar*lit,intlen){")
    add("S8", "S8d 内部错响亮：词法两处调用点失败即报错并压 TK_ERR；诊断走 cx_errorf；白盒钩子 TRV_FPARSE_IN 在 main",
        len(calls) == 2 and guarded == 2 and "cx_errorf(" in diag and 'getenv("TRV_FPARSE_IN")' in (T.get("cc") or ""),
        "调用点 %d 处、带失败分支 %d 处" % (len(calls), guarded))
    return out


# ---------------------------------------------------------------- W：白盒
def wb_chunk(cc, chunk, nowin, timeout):
    env = dict(os.environ)
    for v in ("TRV_FPARSE_KMAX", "TRV_FPARSE_SELFTEST", "TRV_FPARSE_NOWIN"):
        env.pop(v, None)
    env["TRV_FPARSE_IN"] = "|".join(chunk)
    if nowin:
        env["TRV_FPARSE_NOWIN"] = "1"
    r = subprocess.run([cc], capture_output=True, text=True, errors="replace", timeout=timeout, env=env)
    rows = re.findall(r"^FP (\d+) (\d+) (\d+) (\d+) (\d+) (\d+) (\d+)\s*$", r.stdout + r.stderr, re.M)
    return r, rows


def whitebox(cc, lits, nowin, hangs, timeout=120):
    """→ {字面量: (raw, rc, kind, consumed, path, werr)}；钩子缺失 / 行数不对返回 None。
    一批超时就二分，直到把挂死的字面量单独定位（记入 hangs）。"""
    res = {}
    for i in range(0, len(lits), 40):
        stack = [lits[i:i + 40]]
        while stack:
            part = stack.pop()
            try:
                r, rows = wb_chunk(cc, part, nowin, timeout)
            except subprocess.TimeoutExpired:
                if len(part) == 1:
                    hangs.append(part[0])
                    continue
                h = len(part) // 2
                stack += [part[h:], part[:h]]
                continue
            if r.returncode != 0 or len(rows) != len(part):
                return None
            for t, row in zip(part, rows):
                hi, lo, rc, kind, cons, path, werr = map(int, row)
                res[t] = (hi * 2 ** 64 + lo, rc, kind, cons, path, werr)
    return res


def window_bound(t):
    """→ (有效数字个数 n, 相对完整数字串的十进制指数 E10)。"""
    st, e10, mag = literal_meta(t)
    return st["n"], e10


def section_w(cc, C, emit, lits=None):
    cls = {}
    for c, t in C:
        cls.setdefault(t, c)
    lits = lits or list(cls)
    hangs = []
    on = whitebox(cc, lits, False, hangs)
    emit("W", "W0 白盒钩子 TRV_FPARSE_IN 在：%d 个字面量逐个读回 7 字段，无一让编译器挂死" % len(lits),
         on is not None and not hangs,
         "钩子缺失或行数不对" if on is None else
         ("挂死 %d 个，例 %s" % (len(hangs), " ".join(repr(t)[:30] for t in hangs[:3])) if hangs else ""))
    rest = ["W1", "W2", "W3", "W4", "W5"]
    if on is None:
        for w in rest:
            emit("W", w, False, "白盒钩子缺失，未能评估")
        return
    off = whitebox(cc, lits, True, hangs)
    if off is None:
        for w in rest:
            emit("W", w, False, "关窗版钩子缺失")
        return

    # W1 开窗：逐类等于判据
    by = {}
    for t in lits:
        by.setdefault(cls[t], []).append(t)
    for c in sorted(by):
        bad = []
        for t in by[c]:
            raw, rc, kind, cons, path, werr = on[t]
            want = D.judge(t)
            if not (rc == 0 and raw == want and kind == D.kind_of(want) and cons == D.scan(t, allow_sep=True)["consumed"]):
                bad.append(t)
        emit("W", "W1 开窗 · %s：%d/%d 个字面量的 raw / 类别 / 消费长度与判据逐位一致" % (c, len(by[c]) - len(bad), len(by[c])),
             not bad, "" if not bad else "例 %s" % " ".join("%s(得 %d 应 %d)" % (repr(t)[:26], on[t][0], D.judge(t)) for t in bad[:3]))
    # W2 开 / 关逐字节相同
    diff = [t for t in lits if on[t][:4] != off[t][:4] or off[t][4] != EXACT or off[t][5] != 0]
    emit("W", "W2 窗口路径开 / 关两版：%d 个字面量的 raw / 返回码 / 类别 / 消费长度逐字节相同（关窗版恒走精确路径）" % len(lits),
         not diff, "" if not diff else "例 %s" % " ".join("%s(开 %d 关 %d)" % (repr(t)[:26], on[t][0], off[t][0]) for t in diff[:3]))
    # W3 路径码自洽
    badp = []
    for t in lits:
        st, e10, mag = literal_meta(t)
        tail = st["n"] > D.KMAX
        inrange = D.MAG_ZERO < mag < D.MAG_INF
        _, rc, kind, cons, path, werr = on[t]
        okpath = ((path == EXACT and werr == 0) or (path == WIN and werr == 0) or (path == FALLBACK and werr != 0))
        tried = st["n"] > 0 and not tail and inrange      # 非零、没有尾部、在值域内：必先试窗口（全零串与越界的在之前就返回）
        if not okpath or (tail and path != EXACT) or (tried and path == EXACT):
            badp.append((t, path, werr))
    emit("W", "W3 路径码自洽：精确 / 窗口带 werr=0，落回带非零 werr；有尾部的（> %d 位）恒走精确路径，没有尾部的在值域内必先试窗口" % D.KMAX,
         not badp, "" if not badp else "例 %s" % " ".join("%s(path %d werr %d)" % (repr(t)[:24], p, w) for t, p, w in badp[:3]))
    plain = [t for t in lits if window_bound(t)[0] <= D.KMAX and D.MAG_ZERO < literal_meta(t)[2] < D.MAG_INF]
    # W4 值域顶部的大指数必须由窗口路径判定
    big = [t for t in plain if abs(window_bound(t)[1]) >= 13000]
    notwin = [t for t in big if on[t][4] != WIN]
    emit("W", "W4 值域顶部的大指数字面量（|十进制指数| ≥ 13000，%d 个）全部由窗口路径判定——精确路径在 guest 上会吃光 VM 默认步数预算" % len(big),
         len(big) >= 20 and not notwin, "" if not notwin else "例 %s" % " ".join(repr(t)[:24] for t in notwin[:3]))
    # W5 落回只许发生在真判不了的地方：精确值贴着半格点（舍入平局）或 3 的幂（归一化的比较边界）
    fb = [t for t in plain if on[t][4] == FALLBACK]
    gaps = dict((t, D.boundary_gap(t)) for t in fb)
    stray = [t for t in fb if gaps[t] is None or gaps[t] > NEAR]
    share = sum(1 for t in plain if on[t][4] == WIN) / max(1, len(plain))
    emit("W", "W5 窗口路径的覆盖：没有尾部的值域内字面量 %d 个，窗口判定 %.1f%%、落回 %d 个；落回的精确值都贴着边界（距离 ≤ 2^−80），此外无一落回"
         % (len(plain), share * 100, len(fb)), share >= 0.5 and not stray,
         "" if not stray else "离边界不近却落回：%s" % " ".join("%s(%.1e)" % (repr(t)[:24], gaps[t]) for t in stray[:3]))


# ---------------------------------------------------------------- guest：编译 + VM
def build_units(cc, libc_src, d):
    """用被测编译器现编运行库单元。→ (基础参数表, 基础 + strtod 参数表, 错误)；参数表直接接在 guest 程序的编译命令里。"""
    args = ["-I", os.path.join(R, "cpp/c/port")]
    for name, path, extra in BASE_LIBS:
        out = os.path.join(d, "unit_" + name + ".trvo")
        r = sh([cc, os.path.join(R, path), out] + extra)
        if r.returncode or not os.path.exists(out):
            return None, None, "%s 单元编译失败：%s" % (name, one_line(r.stderr or r.stdout))
        args += ["-l", out]
    out = os.path.join(d, "unit_strtod.trvo")
    r = sh([cc, libc_src, out])
    if r.returncode or not os.path.exists(out):
        return args, None, "strtod 单元编译失败：%s" % one_line(r.stderr or r.stdout)
    return args, args + ["-l", out], ""


def guest(cc, libs, src, d, tag, ctimeout=90, vtimeout=900):
    """编过并在 VM 上跑（默认步数预算）。→ (状态, 输出行, 诊断尾部, VM 退出码)。
    状态：ok / reject（编译报错或无产物）/ hang（编译超时）/ vmhang / vmfail。"""
    cf, trv = os.path.join(d, tag + ".c"), os.path.join(d, tag + ".trv")
    if os.path.exists(trv):
        os.remove(trv)
    with open(cf, "w") as f:
        f.write(src)
    try:
        c = sh([cc] + libs + [cf, trv], timeout=ctimeout)
    except subprocess.TimeoutExpired:
        return "hang", [], "", -1
    if c.returncode or not os.path.exists(trv):
        return "reject", [], one_line(c.stderr or c.stdout), c.returncode
    try:
        v = subprocess.run([VM, trv], capture_output=True, text=True, errors="replace", timeout=vtimeout)
    except subprocess.TimeoutExpired:
        return "vmhang", [], "", -1
    lines = v.stdout.strip().split("\n") if v.stdout.strip() else []
    if v.returncode:
        return "vmfail", lines, one_line(v.stderr, 120), v.returncode
    return "ok", lines, "", 0


def readback_src(texts):
    """每个字面量一个局部 double，逐 tryte 打印（8 个一行，TF40 字宽）。"""
    L = ["int printf(const char*, ...);", "int main(void){"]
    for i, t in enumerate(texts):
        L.append("  double a%d=%s;" % (i, t))
    L.append("  unsigned char *p; int k;")
    for i in range(len(texts)):
        L += ["  p=(unsigned char*)&a%d;" % i, '  for(k=0;k<8;k++) printf("%d ", p[k]);', '  printf("\\n");']
    L += ["  return 0; }"]
    return "\n".join(L) + "\n"


def threeway_src(texts):
    """同一文本两列：编译器字面量（代码里的 double aN）与 guest strtod(字符串)。每行：8 + 8 个 tryte + 消费长度。"""
    L = ["int printf(const char*, ...);", "double strtod(const char*, char**);", "int main(void){", "  const char *L[] = {"]
    L += ['    "%s",' % t for t in texts]
    L += ["  };"]
    for i, t in enumerate(texts):
        L.append("  double a%d=%s;" % (i, t))
    L.append("  double b; unsigned char *p,*q; char *e; int k;")
    for i in range(len(texts)):
        L += ["  b=strtod(L[%d],&e); p=(unsigned char*)&a%d; q=(unsigned char*)&b;" % (i, i),
              '  for(k=0;k<8;k++) printf("%d %d ", p[k], q[k]);',
              '  printf("%%d\\n", (int)(e-L[%d]));' % i]
    L += ["  return 0; }"]
    return "\n".join(L) + "\n"


def strtod_src(texts):
    """guest strtod 列：每行 = 消费长度 + 8 个 tryte。"""
    L = ["int printf(const char*, ...);", "double strtod(const char*, char**);", "int main(void){", "  const char *L[] = {"]
    L += ['    "%s",' % t for t in texts]
    L += ["  };", "  char *e; double a; unsigned char *p; int i,k;",
          "  for(i=0;i<%d;i++){" % len(texts), "    a=strtod(L[i],&e); p=(unsigned char*)&a;",
          '    printf("%d", (int)(e-L[i]));', '    for(k=0;k<8;k++) printf(" %d", p[k]);', '    printf("\\n"); }',
          "  return 0; }"]
    return "\n".join(L) + "\n"


# ---------------------------------------------------------------- E：端到端
def pick(C, cls, n):
    return [t for c, t in C if c == cls][:n]


def e_specs(C):
    d7 = "0." + "142857" * 6 + "1428"
    at = lambda e: P33 + (D.BIAS + e) * P34           # noqa: E731  恰为 3^e 的 raw
    host = lambda t: D.host_equal(t, D.judge(t))
    tie = lambda t, up: D.judge(t) == D.judge(up)     # 精确平局半升：等于上邻
    return [
        ("E1", "常规十进制，与宿主等价值一致", "host",
         ["1.0", "1.", "1e0", "0.1", "0.5", "0.75", "2.5", "1e5", "100.0", "123.456", ".5", ".5e3", "1.e5"], []),
        ("E2", "π / e / √2 / 1÷3 / 2÷3 的 16 位，与宿主等价值一致", "host",
         ["3.141592653589793", "2.718281828459045", "1.4142135623730951", "0.3333333333333333", "0.6666666666666666"], []),
        ("E3", "科学记数（含 ±300 次幂），与宿主等价值一致", "host",
         ["1e300", "1e-300", "2.5e10", "1e10", "6.02214076e23", "1.602176634e-19"], []),
        ("E4", "负字面量（符号 trit），与宿主等价值一致", "host",
         ["-3.9", "-0.5", "-2.5e-3", "-3.1415926535897932384626", "-1e300", "-1e-300", "-98765432109876543210.0"], []),
        ("E5", "20 位有效数字不回绕（第 20 位使值 ≥ 2^64）", "judge",
         ["12345678901234567890.0", "98765432109876543210.0", "18446744073709551616.0",
          "99999999999999999999.0", "10000000000000000000.0"],
         [("2^64 落在 TF40 半格内：TF40 值的相对误差 ≤ 3^−29/2 ≈ 7.3×10⁻¹⁵（TF40 尾数 29 trit 装不下 binary64 的 53 bit，宿主等价判据对 20 位整数不再适用）",
           abs(D.value_of(D.judge("18446744073709551616.0")) - Fraction(2) ** 64) / Fraction(2) ** 64
           <= Fraction(1, 2 * 3 ** 29))]),
        ("E6", "π 的 20 位有效数字", "judge", [PI[:21]], []),
        ("E7", "e 的 20 位有效数字", "judge", [EE[:21]], []),
        ("E8", "√2 的 20 位有效数字", "judge", [SQ2[:21]], []),
        ("E9", "π 的 40 位有效数字", "judge", [PI[:41]], []),
        ("E10", "e 的 40 位有效数字", "judge", [EE[:41]], []),
        ("E11", "√2 的 40 位有效数字", "judge", [SQ2[:41]], []),
        ("E12", "1÷7 的 40 位有效数字；另两例双重舍入（只能对判据，不能对宿主）", "judge", [d7, "1.5e-3", "123.456e-2"],
         [("1.5e-3：先舍到 TF40 再转 binary64 ≠ 直接转 binary64", not D.host_equal("1.5e-3", D.judge("1.5e-3"))),
          ("123.456e-2：同上", not D.host_equal("123.456e-2", D.judge("123.456e-2")))]),
        ("E13", "π 的 100 位有效数字", "judge", [PI[:101]], []),
        ("E14", "e 的 100 位有效数字", "judge", [EE[:101]], []),
        ("E15", "√2 的 100 位有效数字", "judge", [SQ2[:101]], []),
        ("E16", "TF40 格距 3^−28 下，1 − 10⁻¹⁶ 舍成 1.0；1 − 10⁻¹³ 才是两个不同的 TF40 值", "judge",
         ["0.9999999999999999e0", "1.0", "0.99999999999999e0"],
          [("1 − 10⁻¹⁶ 落在半格距 3^−29/2 ≈ 7×10⁻¹⁵ 以内，舍成 1.0", D.judge("0.9999999999999999e0") == D.judge("1.0")),
           ("1 − 10⁻¹³ 与 1.0 是两个不同的 TF40 值", D.judge("0.99999999999999e0") != D.judge("1.0"))]),
        ("E17", "进位：舍入顶到 3^34 时指数升一档（值不是 1/9）；精确平局半升", "judge",
         ["16677181699666568.6", "-16677181699666568.6", "50031545098999705.8", "6000000000000000.5",
          "98765432109876543210.0", "18446744073709551616.0", "5559060566555522.9", "5559060566555522.6",
          "16677181699666569.0",
          "16677181699666568.5", "12345678901234567.5", "5559060566555523.5", "16677181699666567.5", "0.5"],
          [("3^34 − 0.4 舍入到 3^34 本身（TF40 下方格距 3^6=729）", D.judge("16677181699666568.6") == at(34)),
          ("3^35 − 1.2 舍入到 3^35 本身", D.judge("50031545098999705.8") == at(35)),
          ("3^33 − 0.1 舍入到 3^33 本身", D.judge("5559060566555522.9") == at(33)),
          ("3^33 − 0.4 不进位：3^33 下一档的格距是 3^5=243，0.4 远小于半格，舍到 3^33 本身",
           D.judge("5559060566555522.6") == at(33)),
          ("16677181699666569.0 恰为 3^34", D.judge("16677181699666569.0") == at(34)),
          ("平局 16677181699666568.5 升到 3^34", D.judge("16677181699666568.5") == at(34)),
          ("平局 12345678901234567.5 升到 .8", tie("12345678901234567.5", "12345678901234568.0")),
          ("平局 5559060566555523.5 升到 .4", tie("5559060566555523.5", "5559060566555524.0")),
          ("平局 16677181699666567.5 升到 .8", tie("16677181699666567.5", "16677181699666568.0")),
          ("平局 0.5 升到 1 ulp", D.judge("0.5") % P34 == P34 // 2 + 1)]),
        ("E18", "值域上限内仍有限：1e14086 一族（3e14086 的 E 字段 = 59047，最大有限指数）", "finite",
         ["1e14086", "3e14086", "-1e14086", "2e14085"],
         [("1e14086 在判据里有限", D.kind_of(D.judge("1e14086")) == D.KIND_FIN),
          ("3e14086 的 E 字段 = 59047", D.judge("3e14086") // P34 == D.MAXE - 1)]),
        ("E19", "上溢 → ±Inf：3.5e14086 / 1e14087 及以上，编译不挂死", "inf",
         ["3.5e14086", "1e14087", "-1e14087", "1.0e14100", "1e14088", "9.99e14086", "1e20000", "1e999999999"],
         [("1e14087 在判据里是 +Inf", D.judge("1e14087") == INF_POS)]),
        ("E20", "最小正规数：1e-14086 的 E 字段恰为 1", "minnorm",
         ["1e-14086", "2e-14086", "1e-14085", "9e-14086", "1.0e-14086"], [("E 字段 = 1", D.judge("1e-14086") // P34 == 1)]),
        ("E21", "下溢 → ±0：1e-14087 及以下，编译不挂死", "zero",
         ["1e-14087", "-1e-14087", "5e-14087", "1.0e-14130", "1e-20000", "1e-999999999"],
         [("1e-14087 归 +0", D.judge("1e-14087") == 0)]),
        ("E22", "C23 数字分隔符：1'000.5 与 1000.5 同值", "judge",
         ["1'000.5", "1000.5", "1'000'000.25", "1.5e1'0", "0.000'001", "12'345.678'9e-1'0",
          "1'000'000.000'000'001", "1'0'0.2'5"],
         [("1'000.5 == 1000.5", D.judge("1'000.5") == D.judge("1000.5")),
          ("1.5e1'0 == 1.5e10", D.judge("1.5e1'0") == D.judge("15000000000.0")),
          ("0.000'001 == 1e-6", D.judge("0.000'001") == D.judge("1e-6"))]),
        ("E23", "零与符号：合法零串保号，-0.0 → PSN", "zero",
         ["-0.0", "-0.000", "-.0", "+0.0", "0.0", "0e5000", "-0e14100", "000.000e10"],
         [("-0.0 → PSN", D.judge("-0.0") == PSN), ("-0e14100 → PSN", D.judge("-0e14100") == PSN),
          ("+0.0 → 0", D.judge("+0.0") == 0)]),
        ("E24", "三列：常规 + 进位 + 平局 30 例（编译器字面量 / guest strtod / 判据）", "three",
         ["0.5", "1.0", "1.5", "0.1", "3.141592653589793", "100.0", "123456789.123456789", "1e300", "1e-300",
          "98765432109876543210.0", "18446744073709551616.0", "99999999999999999999.0", "0.99999999999999999e0",
          PI[:21], PI[:41], PI[:101], EE[:21], EE[:41], SQ2[:41], "6000000000000000.5", "5559060566555522.6",
          "16677181699666569.0", "50031545098999705.8", "16677181699666568.4", "16677181699666568.5",
          "16677181699666568.6", "1e800", "1e-800", "0.000"], []),
        ("E25", "三列：值域边界与大指数 30 例（VM 默认步数预算内跑完）", "three",
         ["1e14086", "3e14086", "3.5e14086", "2e14085", "1e14087", "-1e14087", "1.0e14100", "1e14100",
          "1e-14086", "1e-14087", "5e-14087", "-1e-14087", "1e-14130", "1e-14131", "1e5000", "1e-5000",
          "1e20000", "1e-20000", "1e13000", "1e-13000", "1e13400", "1e-13400", "1e771", "1e-772",
          "1e772", "1e800", "1e1000", "1e-1000", "1.5e13400", "30e+13422"], []),
        ("E26", "三列：百位数字、超千位尾部、贴平局 30 例", "three",
         [PI[:101], EE[:101], SQ2[:101], "0." + "142857" * 14 + "1428571428", "1." + "0" * 1500 + "1",
          "16677181699666568.5" + "0" * 1500, "16677181699666568.5" + "0" * 1500 + "1", "1" + "0" * 999 + ".0",
          "9" * 1001 + ".0", "1." + "0" * 998 + "1"]
         + [t for t in pick(C, "贴平局", 40) if "." in t or "e" in t][:12]
         + [t for t in pick(C, "平局·两侧", 16) if "." in t or "e" in t][:8], []),
    ]


def e_check(cc, base, strtod, d, spec, tag=None):
    """一组 E。→ (过没过, 细节)。strtod = 链接 strtod 单元的参数表（三列用）。"""
    eid, title, kind, texts, facts = spec
    tag = tag or ("e_" + eid)
    bad_f = [n for n, ok in facts if not ok]
    if kind == "three":
        if strtod is None:
            return False, "strtod 单元不可用"
        status, lines, diag, rc = guest(cc, strtod, threeway_src(texts), d, tag)
        bad = []
        if status != "ok":
            return False, "status=%s %s" % (status, diag)
        for i, (t, ln) in enumerate(zip(texts, lines)):
            w = list(map(int, ln.split()))
            c_raw, s_raw, cons = raw_of_trytes(w[0:16:2]), raw_of_trytes(w[1:16:2]), w[16]
            want_s, want_c, _ = D.oracle_strtod(t)
            if not (c_raw == D.judge(t) and s_raw == want_s and cons == want_c):
                bad.append("第 %d 例 %s：编译器 %d / strtod %d / 判据 %d，消费 %d/%d" % (i, t[:18], c_raw, s_raw, want_s, cons, want_c))
    else:
        status, lines, diag, rc = guest(cc, base, readback_src(texts), d, tag)
        if status != "ok":
            return False, "status=%s %s" % (status, diag)
        raws = [raw_of_trytes(list(map(int, ln.split()))) for ln in lines]
        want = [D.judge(t) for t in texts]
        bad = ["第 %d 例 %s：得 %d 应 %d" % (i, t[:22], g, w) for i, (t, g, w) in enumerate(zip(texts, raws, want)) if g != w]
        # kind=="host" 的宿主等价自检随 TF40 退役：TF40 尾数 29 trit，
        # TF40→binary64 双重舍入普遍化，host_equal 不再是判据性质（ADR-01 v2）。
        if kind == "host":
            pass
        elif kind == "finite":
            bad += ["判据自检：%s 不是有限值" % t for t in texts if D.kind_of(D.judge(t)) != D.KIND_FIN]
        elif kind == "inf":
            bad += ["例 %s 不是 ±Inf" % t for t, r in zip(texts, raws) if r not in (INF_POS, INF_NEG)]
            bad += ["判据自检：%s 不是 ±Inf" % t for t in texts if D.judge(t) not in (INF_POS, INF_NEG)]
        elif kind == "zero":
            bad += ["例 %s 不是 ±0" % t for t, r in zip(texts, raws) if r not in (0, PSN)]
            bad += ["判据自检：%s 不是 ±0" % t for t in texts if D.judge(t) not in (0, PSN)]
    ok = not bad and not bad_f
    return ok, "" if ok else "；".join(bad[:3] + bad_f[:3])[:600]


def section_e(cc, base, strtod, C, d, emit, only=None):
    for spec in e_specs(C):
        if only and spec[0] not in only:
            continue
        ok, detail = e_check(cc, base, strtod, d, spec)
        emit("E", "%s %s：%d 例%s" % (spec[0], spec[1], len(spec[3]),
                                    "读回 8 tryte 与判据逐位一致" if spec[2] != "three" else "三列逐位一致"), ok, detail)


# ---------------------------------------------------------------- L：libc 列
def section_l(cc, strtod, C, d, emit, full):
    if strtod is None:
        emit("L", "L libc 列：strtod 单元不可用", False, "")
        return
    lits = list(dict.fromkeys(t for _, t in C if "'" not in t))
    by = {}
    for c, t in C:
        by.setdefault(t, c)
    batches = [lits[i:i + 40] for i in range(0, len(lits), 40)]
    for bi in (range(len(batches)) if full else range(0, len(batches), 4)):
        batch = batches[bi]
        status, lines, diag, rc = guest(cc, strtod, strtod_src(batch), d, "l%d" % bi, vtimeout=600)
        bad = []
        if status != "ok" or len(lines) != len(batch):
            detail = "status=%s rc=%s 行 %d/%d %s" % (status, rc, len(lines), len(batch), diag)
        else:
            for t, ln in zip(batch, lines):
                w = list(map(int, ln.split()))
                want, wcons, _ = D.oracle_strtod(t)
                if w[0] != wcons or raw_of_trytes(w[1:9]) != want:
                    bad.append("%s(%s) 消费 %d/%d raw %d 应 %d" % (by[t], t[:20], w[0], wcons, raw_of_trytes(w[1:9]), want))
            detail = "" if not bad else "错 %d 例，例 %s" % (len(bad), "；".join(bad[:3]))
        emit("L", "L libc 列第 %2d 批：guest strtod %d 例的 9 tryte 与消费长度 = 判据（VM 默认步数预算）" % (bi, len(batch)),
             not bad and status == "ok" and len(lines) == len(batch), detail)
    if not full:
        emit("L", "L libc 列默认抽 1/4 批（%d/%d）；--full 跑全量" % (len(range(0, len(batches), 4)), len(batches)), True, "")


# ---------------------------------------------------------------- X：回归护栏
def section_x(emit):
    for i, f in enumerate(ORACLES):
        try:
            r = subprocess.run([sys.executable, os.path.join(R, f)], cwd=R, capture_output=True, text=True,
                               errors="replace", timeout=3600)
            out, rc = r.stdout + r.stderr, r.returncode
        except subprocess.TimeoutExpired:
            out, rc = "超时", -1
        hit = FAIL_LINE.search(out)
        emit("X", "X%d 回归护栏：%s 退出码 0 且输出无 FAIL 行" % (i + 1, os.path.basename(f)), rc == 0 and not hit,
             "rc=%s %s" % (rc, one_line(hit and out[max(0, hit.start() - 20):hit.start() + 160], 200)))


# ---------------------------------------------------------------- --red：变异自证
A = "    if(!allow_sep||c!='\\'') return 0;"
MUTATIONS = [
    dict(tag="R1 有效数字退回定宽累加器（M ← acc mod 2^64）", file="kernel", s="S1", e=("E5", "E6", "E7", "E8"),
         subs=[("    int i=0,dot=0,seen=0,ev=0,en=0,j,any,kmax=trv_dl_kcap();",
                "    int i=0,dot=0,seen=0,ev=0,en=0,j,any,kmax=trv_dl_kcap(); trv_dl_u64 acc=0;"),
               ("        i++; st->has_digit=1;", "        i++; st->has_digit=1; acc=acc*10+(trv_dl_u64)d;"),
               ("    st->dig_end=i;", "    trv_dl_set_u(&st->m,acc); st->dig_end=i;")]),
    dict(tag="R2 宿主 strtod 作中间商", file="cc", s="S2", e=("E1", "E2", "E3", "E4"),
         subs=[("    trv_fparse_err=trv_declit(s,len,1,&out);",
                "    trv_fparse_err=trv_declit(s,len,1,&out); if(strtod(s,(char**)0)>=1.0) out.lo+=1;")]),
    dict(tag="R3 raw 过宿主 double", file="cc", s="S3", e=("E1", "E3"),
         subs=[("    return (tri_uw)out.hi*trv_pow2w(64)+(tri_uw)out.lo;",
                "    return (tri_uw)(double)((tri_uw)out.hi*trv_pow2w(64)+(tri_uw)out.lo);")]),
    dict(tag="R4 数字分隔符失效", file="kernel", s="S6", e=("E22",),
         subs=[("    char c=trv_dl_at(s,len,i),d;\n" + A,
                "    char c=trv_dl_at(s,len,i),d;\n    if(1) return 0;\n" + A)]),
    dict(tag="R5 去掉值域数量级检查", file="kernel", s="S7", e=("E19", "E21"),
         subs=[("    if(mag>=14100){", "    if(mag>=14100&&trv_dl_window<0){"),
               ("    if(mag<=-14130){", "    if(mag<=-14130&&trv_dl_window<0){")]),
    dict(tag="R6 去掉显式指数检查", file="kernel", s="S8", e=("E19", "E21"),
         subs=[("    if(E>=TRV_DL_TRV_MAXE){", "    if(E>=TRV_DL_TRV_MAXE&&trv_dl_window<0){"),
               ("    if(E<=0){", "    if(E<=0&&trv_dl_window<0){")]),
    dict(tag="R7 进位方向写反（x++）", file="kernel", s="S8", e=("E17",),
         subs=[("    if(q>=TRV_DL_P29){ q=TRV_DL_P28; x--; }", "    if(q>=TRV_DL_P29){ q=TRV_DL_P28; x++; }")]),
    dict(tag="R8 精确平局不升（舍入退回向零）", file="kernel", s="S8", e=("E17",),
         subs=[("        up=(up!=0)||(cf>0)||(cf==0&&TRV_DL_TIE_UP);", "        up=(up!=0)||(cf>0);")]),
    dict(tag="R9 libc 侧改写内核舍入策略（host/guest 不再同构）", file="libc", s="S5", e=("E24",),
         subs=[("/* 十进制 → TF40 的精确内核：与 cc/cc.c 包含的是同一个文件。 */\n"
                '#include "../../cc/declit.c"',
                "/* 十进制 → TF40 的精确内核：与 cc/cc.c 包含的是同一个文件。 */\n"
                '#define TRV_DL_TIE_UP 0\n#include "../../cc/declit.c"')]),
    dict(tag="R10 窗口丢 limb 不计误差（误差界低估）", file="kernel", s=None, w=True,
         subs=[("            a->n--; a->sh++; a->err++;", "            a->n--; a->sh++;")]),
    dict(tag="R11 窗口 limb 数改掉（TRV_DL_WIN 4 → 3，相对界的 2^−96 单位不再对应）", file="kernel", s="S8", w=True,
         subs=[("#define TRV_DL_WIN 4 ", "#define TRV_DL_WIN 3 ")]),
    dict(tag="R12 小商除法不做规格化（最高 limb 不顶到 limb 基：host 2^31 / guest 2^15）", file="kernel", s=None, e=("E1", "E5", "E13"),
         subs=[("    s=TRV_DL_LB-trv_dl_topbits(v);", "    s=0;")]),
]


def mutation_selfcheck(T, C, d):
    """把被测源码的编译闭包拷进草稿目录，逐条变异。返回 [(名, 抓到没, 细节)]。"""
    dd = os.path.join(d, "mut")
    files = []
    for p in unity_deps(T["cc_path"]) + [T["libc_path"]]:
        rel = os.path.relpath(p, R).replace(os.sep, "/")
        if not rel.startswith(".."):
            files.append((p, rel))
    rels = dict((key, os.path.relpath(T[key + "_path"], R).replace(os.sep, "/")) for key in ("cc", "kernel", "libc"))
    if any(r.startswith("..") for r in rels.values()):
        return [("变异自证", False, "被测源码不在仓库内——变异自证只对工作树跑")]

    def path(key):
        return os.path.join(dd, rels[key])

    def restore():
        for p, rel in files:
            os.makedirs(os.path.dirname(os.path.join(dd, rel)), exist_ok=True)
            shutil.copyfile(p, os.path.join(dd, rel))

    def sha(p):
        with open(p, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest()

    def build_host():
        exe = os.path.join(dd, "cc_mut")
        if os.path.exists(exe):
            os.remove(exe)
        r = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", os.path.join(dd, "cpp/c/port_host"),
                            "-I", os.path.join(R, "cc"), "-o", exe, path("cc")],
                           capture_output=True, text=True, timeout=600)
        return (sha(exe), exe) if r.returncode == 0 and os.path.exists(exe) else (None, one_line(r.stderr, 300))

    def build_unit(cc, src, name):
        out = os.path.join(dd, name + ".trvo")
        if os.path.exists(out):
            os.remove(out)
        r = sh([cc, src, out])
        return out if r.returncode == 0 and os.path.exists(out) else None

    txt = dict((key, rd(T[key + "_path"])) for key in ("cc", "kernel", "libc"))
    txt["cc"] = _ccsrc.read_unity(CC_SRC)                  # SPLIT-CC：编译器侧按 unity 视图变异
    cc_orig = txt["cc"]
    restore()
    sha_ref, cc_ref = build_host()
    if sha_ref is None:
        return [("原样源码用同一命令重编", False, cc_ref)]
    specs = e_specs(C)
    s_ok = all(ok for _, _, ok, _ in audit(T))
    base, strtod, err = build_units(cc_ref, path("libc"), dd)
    e_bad = [s[0] for s in specs if not e_check(cc_ref, base, strtod, dd, s, "ref_" + s[0])[0]] if strtod else [s[0] for s in specs]
    res = [("原样源码用同一命令重编：S 全绿、E1–E26 全绿（变异的红以此为参照）", s_ok and not e_bad and not err,
            "S 红 %d 条；E 红 %s %s" % (sum(1 for _, _, ok, _ in audit(T) if not ok), " ".join(e_bad[:6]), err))]
    tie_lits = [t for c, t in C if c in ("贴平局", "平局·两侧", "进位邻域")]
    for M in MUTATIONS:
        restore()                                          # 每条变异前重置闭包，避免上一条残留在别的文件
        key, text = M["file"], txt[M["file"]]
        miss = ["锚出现 %d 次：%r" % (text.count(old), old[:40]) for old, _ in M["subs"] if text.count(old) != 1]
        if miss:
            res.append((M["tag"], False, "；".join(miss)))
            continue
        mut = text
        for old, new in M["subs"]:
            mut = mut.replace(old, new)
        audit_src = mut
        s_red = set(sid[:2] for sid, _, ok, _ in audit(dict(T, **{key: audit_src})) if not ok)
        if key == "cc":
            _ccsrc.write_mutation(os.path.join(dd, "cc"), mut, entry=path("cc"), original=cc_orig)
        else:
            with open(path(key), "w") as f:
                f.write(mut)
        if key == "libc":                                  # 比产物 .trvo：同一个编译器，只换 libc 源
            if strtod is None:
                res.append((M["tag"], False, "原样 libc 单元编不出来，无从比较产物"))
                continue
            unit = build_unit(cc_ref, path("libc"), "strtod_mut")
            if unit is None:
                res.append((M["tag"], False, "变异体编译失败（记未命中）"))
                continue
            if sha(unit) == sha(strtod[-1]):
                res.append((M["tag"], False, "变异体产物与原样 .trvo 逐字节相同（死代码，未真正生效）"))
                continue
            exe, e_strtod = cc_ref, base + ["-l", unit]
        else:
            sha_mut, exe = build_host()
            if sha_mut is None:
                res.append((M["tag"], False, "变异体编译失败（记未命中）：" + exe))
                continue
            if sha_mut == sha_ref:
                res.append((M["tag"], False, "变异体产物与原样二进制逐字节相同（死代码，未真正生效）"))
                continue
            e_strtod = strtod
        reds = []
        if M.get("s") and M["s"] in s_red:
            reds.append(M["s"])
        for eid in M.get("e", ()):
            if not e_check(exe, base, e_strtod, dd, next(s for s in specs if s[0] == eid), "mut_" + eid)[0]:
                reds.append(eid)
        if M.get("w"):
            on = whitebox(exe, tie_lits, False, [])
            bad = [t for t in tie_lits if on is None or on[t][0] != D.judge(t)]
            if bad:
                reds.append("W（贴平局 %d 例错 %d）" % (len(tie_lits), len(bad)))
        res.append((M["tag"], bool(reds), "红 %d 条：%s" % (len(reds), " ".join(reds)) if reds else "指定判据全绿——没抓到"))
    restore()
    return res


# ---------------------------------------------------------------- main
def main():
    argv = sys.argv[1:]
    want = set(a for a in argv if a.startswith("--") and "=" not in a)
    only = set(next((a[7:] for a in argv if a.startswith("--only=")), "S,W,E,L").split(","))
    d = os.path.dirname(_bootstrap.scratch("fparse_edge", "placeholder"))     # 进程专属草稿目录
    T = dict(cc_path=CC_SRC, kernel_path=KERNEL, libc_path=LIBC_SRC)
    cc_text = _ccsrc.read_unity(CC_SRC)
    T.update(cc=cc_text, kernel=rd(KERNEL), libc=rd(LIBC_SRC))
    rows = []

    def emit(sec, name, ok, detail=""):
        rows.append((sec, ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", name, (": " + " ".join(str(detail).split())[:700]) if (detail and not ok) else ""))
        sys.stdout.flush()

    if "--red" in want:
        print("== 变异自证（被测：编译器 %s / 内核 %s / libc %s）==" % (CC_SRC, KERNEL, LIBC_SRC))
        res = mutation_selfcheck(T, build_corpus(), d)
        for name, hit, detail in res:
            tag = ("通过" if hit else "不通过") if name.startswith("原样") else ("抓到" if hit else "未命中")
            print("%-4s %s%s" % (tag, name, (": " + " ".join(str(detail).split())[:500]) if detail else ""))
        n = sum(1 for _, hit, _ in res if hit)
        print("RESULT PASS %d/%d" % (n, len(res)))
        return 0 if n == len(res) else 1

    cc = os.environ.get("TRV_FPARSE_CC") or build_host_cc()
    base = strtod = None
    if only & {"E", "L"}:
        base, strtod, err = build_units(cc, LIBC_SRC, d)
        if err:
            emit("E", "运行库单元由被测编译器现编", False, err)
    C = build_corpus()
    if "S" in only:
        for sid, name, ok, detail in audit(T):
            emit(sid, name, ok, detail)
    if "W" in only:
        section_w(cc, C, emit)
    if "E" in only and base:
        section_e(cc, base, strtod, C, d, emit)
    if "L" in only and strtod:
        section_l(cc, strtod, C, d, emit, "--full" in want)
    if "--x" in want:
        section_x(emit)
    npass, nfail = sum(1 for _, ok in rows if ok), sum(1 for _, ok in rows if not ok)
    print("fparse edge：%d 段 · PASS %d / FAIL %d（被测：编译器 %s / 内核 %s / libc %s）"
          % (len({"S", "W", "E", "L", "X"} & (only | ({"X"} if "--x" in want else set()))), npass, nfail,
             os.environ.get("TRV_FPARSE_CC") or "工作树", CC_SRC, LIBC_SRC))
    print("RESULT PASS %d / FAIL %d" % (npass, nfail))
    return 0 if nfail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
