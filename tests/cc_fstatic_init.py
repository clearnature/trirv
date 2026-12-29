#!/usr/bin/env python3
"""B4.5-a 契约锁：静态存储期的浮点初值（DEF-FLOAT-STATIC-INIT-01）。

缺陷（2026-12-13 实测，基线 4795732）：静态初值的编码器 init_encode 没有浮点概念——
  `double g=-3.0;` 得 0（一元负按整数取负 −raw 再编码）、`double g=3;` 得 0（整数当 raw 写）、
  `double g=1.0-4.0;` 得垃圾（raw 相减）、`double g=-1e-14131;` 丢负号、`int g=(int)3.9;`
  得 492401016461391971905（TF40 raw 当整数）。运行期路径（gen_init_at，B4-0）是对的，
  只有「文件作用域对象 + 函数内 static」这一条静态路径错。

判据（期望值不取自任何被测实现）：
  浮点字面量      tests/_tf40_dec.py 的 judge()（精确有理数、半升）
  整数 → TF40     exact_round(n, 1)：e ≤ 33 精确、否则除法取尾数且 2r ≥ den 进位
                  ——与 float/float.h 的 tf_from_i128 同算法
  TF40 → 整数     value_of(raw) 向零截断；Inf → 0（运行期 FCVT.W.T 的既定行为）；
                  有限值越出 45-trit 有符号范围 → 编译期必须响亮拒绝（C 未定义行为；
                  运行期给的是回绕值，编译期不复现垃圾）
  收窄            同整数静态初值的既有口径：char 模 243（读回零扩展，`(char)-3` 得 240）
  _Bool ← 浮点    C 语义：值 ≠ 0 即 1。运行期今天是「截断后非零」（DEF-F2BOOL-CAST-01，
                  B4.5-c 修）；本锁 C 段的静态/运行期对拍因此不含 _Bool，那一项归 B4.5-c 的锁
  三目            条件表达式的类型现在恒报 int（expr_type_calc 没有 N_IF 分支，DEF-COND-TYPE-01）：
                  两臂同为浮点的静态初值按结构取选中一臂，不依赖该类型（A23 / A24）；混合类型的
                  `1 ? 2.5 : 3`、`int g=1 ? 2.5 : 9;` 语义层现在就拒，运行期 `double g=1?2.5:9.0;`
                  静默错编——都归 DEF-COND-TYPE-01 那一批

段：
  A  浮点目标 ← 常量：逐 tryte 对拍判据（标量 / 聚合体 / 函数内 static / 舍入边界）
  B  整数目标 ← 浮点常量：整值对拍判据
  C  静态初值 vs 运行期同值：逐 tryte / 逐值相等（编译期换算与 VM 的 FCVT 互为交叉证据），
     且两者都等于判据
  D  折叠不了 / 越界的：编译必须响亮拒绝（退出码非 0、无产物、带指定标记），不得静默出值
  E  结构判据：修复落在 init_encode 的类型分派上
  --red  变异自证，每条四个前置，缺一记「未命中」（编译失败不算红）：
         锚恰好一次 → 变异体编译成功 → 探针产物与原样逐字节不同 → 指定判据红

用法：cc_fstatic_init.py [--only=A,B,C,D,E] [--red]
环境变量 TRV_FSTATIC_CC 指定被测编译器（基线对照用）；TRV_FSTATIC_CC_SRC 指定被测源码。
"""
import hashlib
import os
import shutil
import subprocess
import sys

import _bootstrap  # noqa: F401
import _ccsrc

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, ensure_trvo, unity_deps  # noqa: E402
import _tf40_dec as D  # noqa: E402

VM = os.path.join(R, "vm/bin/trirv_vm")
CC_SRC = os.environ.get("TRV_FSTATIC_CC_SRC") or os.path.join(R, "cc/cc.c")
UNITS = (("libc", "cc/libc.c", None), ("musl", "cc/musl.c", None),
         ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
P33, P34, P35 = 3 ** 28, 3 ** 29, 3 ** 30   # TF40：尾数 29 trit，尺度哨兵随档位走
HALF = (3 ** 40 - 1) // 2                    # TF40 字半域
MARK_FOLD = "N-M4-1"          # 折叠不了的浮点常量表达式：诊断里的票据号
MARK_RANGE = "超出 40-trit"    # 浮点常量转整数越界（TF40，ADR-01 v2）
_LIBS = None


def runtime_libs():
    """运行库单元的 -l 参数：按内容键现编（_build_cache.ensure_trvo），不读别的套件留下的产物。"""
    global _LIBS
    if _LIBS is None:
        d = _bootstrap.scratch("units")
        os.makedirs(d, exist_ok=True)            # scratch() 只建父目录
        args = []
        for name, src, extra in UNITS:
            out = os.path.join(d, "unit_%s.trvo" % name)
            _, r = ensure_trvo(out, os.path.join(R, src), extra)
            if not os.path.exists(out):
                raise SystemExit("运行库单元 %s 编不出：%s" % (name, ((getattr(r, "stderr", "") or "")[-200:])))
            args += ["-l", out]
        _LIBS = args
    return _LIBS


# ---------------------------------------------------------------- 判据
def J(lit):
    """浮点字面量（源码形态，可带符号）→ TF40 raw。"""
    return D.judge(lit)


def I(n):
    """整数 → TF40 raw：与运行期 FCVT.F（tf_from_i128）同算法。"""
    if n == 0:
        return 0
    raw = D.exact_round(abs(n), 1)
    return raw + D.PSN if n < 0 else raw


def T(lit):
    """浮点字面量的 TF40 值向零截断。Inf → 0；有限值越出 40-trit → None（编译期须拒绝）。"""
    v = D.value_of(J(lit))
    if v is None:
        return 0
    t = int(v)                                  # Fraction → int 向零截断
    return None if abs(t) > HALF else t


def narrow(kind, v):
    """目标整数类型的收窄（同整数静态初值的既有口径）。"""
    if kind == "bool":
        return 1 if v != 0 else 0
    if kind == "char":
        return v % 243
    return v


READ = '    fsi_rp=(unsigned char*)&%s; for(fsi_k=0;fsi_k<%d;fsi_k++) printf("%%d ", fsi_rp[fsi_k]); printf("\\n");\n'
PRINT = '    printf("%%d\\n", %s);\n'


def prog(cc, d, tag, pre, local, body, libs=True):
    """编 + 跑一个 guest 程序。→ ("ok", 输出行, "") / ("reject", [], 诊断尾部)。"""
    src, trv = os.path.join(d, tag + ".c"), os.path.join(d, tag + ".trv")
    with open(src, "w") as f:
        f.write("int printf(const char*,...);\n" + pre + "int main(void){\n" + local
                + "unsigned char *fsi_rp; int fsi_k;\n" + body + "return 0; }\n")
    if os.path.exists(trv):
        os.remove(trv)
    cmd = [cc, src, trv, "-I", "cpp/c/port"] + (runtime_libs() if libs else [])
    try:
        c = subprocess.run(cmd, cwd=R, capture_output=True, text=True, timeout=300)
    except subprocess.TimeoutExpired:
        return "hang", [], "编译超时"
    if c.returncode or not os.path.exists(trv):
        return "reject", [], " ".join((c.stderr or c.stdout).split())[-260:]
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=120)
    lines = [[int(x) for x in ln.split()] for ln in v.stdout.strip().split("\n")] if v.stdout.strip() else []
    if v.returncode or not lines:
        return "vmfail", lines, (v.stderr or "").strip()[-120:]
    return "ok", lines, ""


def ints(s):
    return [int(x) for x in s.split()]


# ---------------------------------------------------------------- A：浮点目标 ← 常量
def A(cid, pre, reads, raws, local=""):
    """reads：[(取址表达式, 字数)]；raws：每个字期望的 raw。"""
    return (cid, pre, local, reads, sum((D.trytes_of(r) for r in raws), []))


A_CASES = [
    A("A01 double g=-3.0", "double g=-3.0;\n", [("g", 1)], [J("-3.0")]),
    A("A02 double g=-3（整数字面量）", "double g=-3;\n", [("g", 1)], [I(-3)]),
    A("A03 double g=-3.9", "double g=-3.9;\n", [("g", 1)], [J("-3.9")]),
    A("A04 double g=-0.0", "double g=-0.0;\n", [("g", 1)], [J("-0.0")]),
    A("A05 double g=-1e10", "double g=-1e10;\n", [("g", 1)], [J("-1e10")]),
    A("A06 double g=-(3.0)", "double g=-(3.0);\n", [("g", 1)], [J("-3.0")]),
    A("A07 double g=-1e300", "double g=-1e300;\n", [("g", 1)], [J("-1e300")]),
    A("A08 double g=-3.0f", "double g=-3.0f;\n", [("g", 1)], [J("-3.0")]),
    A("A09 float g=-3.0", "float g=-3.0;\n", [("g", 1)], [J("-3.0")]),
    A("A10 long double g=-3.0", "long double g=-3.0;\n", [("g", 1)], [J("-3.0")]),
    A("A11 double g=3", "double g=3;\n", [("g", 1)], [I(3)]),
    A("A12 double g=3+4", "double g=3+4;\n", [("g", 1)], [I(7)]),
    A("A13 double g=2147483647", "double g=2147483647;\n", [("g", 1)], [I(2147483647)]),
    A("A14 double g=1234567890123456789（TF40 域内大整数）", "double g=1234567890123456789;\n", [("g", 1)], [I(1234567890123456789)]),
    A("A15 double g=-2147483647-1", "double g=-2147483647-1;\n", [("g", 1)], [I(-2147483648)]),
    A("A16 double g=+3.0", "double g=+3.0;\n", [("g", 1)], [J("3.0")]),
    A("A17 double g=- -3.0", "double g=- -3.0;\n", [("g", 1)], [J("3.0")]),
    A("A18 double g=-(-3.0)", "double g=-(-3.0);\n", [("g", 1)], [J("3.0")]),
    A("A19 double g=- -3", "double g=- -3;\n", [("g", 1)], [I(3)]),
    A("A20 double g=(double)3", "double g=(double)3;\n", [("g", 1)], [I(3)]),
    A("A21 double g=(int)3.9", "double g=(int)3.9;\n", [("g", 1)], [I(3)]),
    A("A22 double g=-(int)3.9", "double g=-(int)3.9;\n", [("g", 1)], [I(-3)]),
    A("A23 double g=1 ? 2.5 : 9.0", "double g=1 ? 2.5 : 9.0;\n", [("g", 1)], [J("2.5")]),
    A("A24 double g=0 ? 2.5 : 9.0", "double g=0 ? 2.5 : 9.0;\n", [("g", 1)], [J("9.0")]),
    A("A25 double g=-1e-10", "double g=-1e-10;\n", [("g", 1)], [J("-1e-10")]),
    A("A26 double g=-123456.789", "double g=-123456.789;\n", [("g", 1)], [J("-123456.789")]),
    A("A27 double g=-3.141592653589793", "double g=-3.141592653589793;\n", [("g", 1)], [J("-3.141592653589793")]),
    A("A28 double g=-1e-14131（下溢保号 −0）", "double g=-1e-14131;\n", [("g", 1)], [D.PSN]),
    A("A28b double g=1e-14131（下溢 +0）", "double g=1e-14131;\n", [("g", 1)], [0]),
    A("A29 double g=-1e14100（上溢 −Inf）", "double g=-1e14100;\n", [("g", 1)], [J("-1e14100")]),
    A("A30 double g=1e14100（上溢 +Inf）", "double g=1e14100;\n", [("g", 1)], [J("1e14100")]),
    A("A31 enum{E=5}; double g=-E", "enum{E=5}; double g=-E;\n", [("g", 1)], [I(-5)]),
    A("A32 double g=sizeof(double)", "double g=sizeof(double);\n", [("g", 1)], [I(8)]),
    A("A33 double a[3]={-1.0,-2.0,-3.0}", "double a[3]={-1.0,-2.0,-3.0};\n", [("a", 3)], [J("-1.0"), J("-2.0"), J("-3.0")]),
    A("A34 double a[4]={-1.5,2.5}（余下补零）", "double a[4]={-1.5,2.5};\n", [("a", 4)], [J("-1.5"), J("2.5"), 0, 0]),
    A("A35 double a[4]={[2]=-2.5}", "double a[4]={[2]=-2.5};\n", [("a", 4)], [0, 0, J("-2.5"), 0]),
    A("A36 struct S{double v[2];} s={{-1.0,-2.0}}", "struct S{double v[2];} s={{-1.0,-2.0}};\n", [("s.v", 2)], [J("-1.0"), J("-2.0")]),
    A("A37 struct P{int n;double x;} p={7,-2.5}", "struct P{int n;double x;} p={7,-2.5};\n", [("p.x", 1)], [J("-2.5")]),
    A("A38 union U{int i;double d;} u={.d=-4.5}", "union U{int i;double d;} u={.d=-4.5};\n", [("u.d", 1)], [J("-4.5")]),
    A("A39 double m[2][2]={{-1.0,-2.0},{-3.0,-4.0}}", "double m[2][2]={{-1.0,-2.0},{-3.0,-4.0}};\n", [("m", 4)],
      [J("-1.0"), J("-2.0"), J("-3.0"), J("-4.0")]),
    A("A40 double g=-3.0, h=-4.0, k=5", "double g=-3.0, h=-4.0, k=5;\n", [("g", 1), ("h", 1), ("k", 1)],
      [J("-3.0"), J("-4.0"), I(5)]),
    A("A41 double g=(double){-3.5}", "double g=(double){-3.5};\n", [("g", 1)], [J("-3.5")]),
    A("A42 double g=-0.5", "double g=-0.5;\n", [("g", 1)], [J("-0.5")]),
    A("A43 double g=-0.1", "double g=-0.1;\n", [("g", 1)], [J("-0.1")]),
    A("A44 double g=0.1", "double g=0.1;\n", [("g", 1)], [J("0.1")]),
    A("A45 double g=3^29+1（e=29，r=1 不进位）", "double g=%d;\n" % (P34 + 1), [("g", 1)], [I(P34 + 1)]),
    A("A46 double g=-(3^29+2)（r=2，2r ≥ div 进位）", "double g=-%d;\n" % (P34 + 2), [("g", 1)], [I(-(P34 + 2))]),
    A("A47 double g=2·3^30+14（div=9，r=5 进位）", "double g=%d;\n" % (2 * P35 + 14), [("g", 1)], [I(2 * P35 + 14)]),
    A("A48 double g=2·3^30+13（div=9，r=4 不进位）", "double g=%d;\n" % (2 * P35 + 13), [("g", 1)], [I(2 * P35 + 13)]),
    A("A49 double g=3^28（e=28 精确）", "double g=%d;\n" % P33, [("g", 1)], [I(P33)]),
    A("A50 函数内 static double s=-3.5", "", [("s", 1)], [J("-3.5")], local="    static double s=-3.5;\n"),
    A("A51 函数内 static double t[2]={-1.0,-2.0}", "", [("t", 2)], [J("-1.0"), J("-2.0")],
      local="    static double t[2]={-1.0,-2.0};\n"),
]


def section_a(cc, d, emit, only=None):
    emit("A", "A00 判据自检：1e14100 / -1e14100 是 ±Inf，±1e-14131 是 ±0，3^29 / 3^30 的值对",
         J("1e14100") == D.INF_POS and J("-1e14100") == D.INF_NEG and J("1e-14131") == 0 and J("-1e-14131") == D.PSN
         and D.value_of(I(P34)) == P34 and D.value_of(I(2 * P35 + 13)) is not None,
         "1e14100 → %d（INF_POS %d）" % (J("1e14100"), D.INF_POS))
    for cid, pre, local, reads, want in A_CASES:
        if only and cid.split()[0] not in only:
            continue
        body = "".join(READ % (obj, 8 * n) for obj, n in reads)          # 每字 8 tryte（TF40）
        st, lines, err = prog(cc, d, cid.split()[0], pre, local, body)
        emit("A", cid, st == "ok" and len(lines) == len(reads) and sum(lines, []) == want,
             err if st != "ok" else "得 %s" % " ".join("/".join(str(x) for x in ln) for ln in lines))


# ---------------------------------------------------------------- B：整数目标 ← 浮点常量
def B(cid, pre, expr, want):
    return (cid, pre, expr, want)


B_CASES = [
    B("B01 int g=(int)3.9", "int g=(int)3.9;\n", "g", T("3.9")),
    B("B02 int g=(int)-3.9", "int g=(int)-3.9;\n", "g", T("-3.9")),
    B("B03 int g=3.9（无强转）", "int g=3.9;\n", "g", T("3.9")),
    B("B04 int g=-3.9（无强转）", "int g=-3.9;\n", "g", T("-3.9")),
    B("B05 int g=(int)0.9", "int g=(int)0.9;\n", "g", T("0.9")),
    B("B06 int g=(int)-0.9", "int g=(int)-0.9;\n", "g", T("-0.9")),
    B("B07 int g=(int)1e10", "int g=(int)1e10;\n", "g", T("1e10")),
    B("B08 int g=(int)-1e10", "int g=(int)-1e10;\n", "g", T("-1e10")),
    B("B09 int g=(int)1e18（TF40 舍入后的值再截断）", "int g=(int)1e18;\n", "g", T("1e18")),
    B("B10 int g=(int)-1e18", "int g=(int)-1e18;\n", "g", T("-1e18")),
    B("B11 long long v=(long long)-1234567890123456789.0",
      "long long v=(long long)-1234567890123456789.0;\n", "v", T("-1234567890123456789.0")),
    B("B12 int g=(int)(int)3.9", "int g=(int)(int)3.9;\n", "g", T("3.9")),
    B("B13 int g=-(int)3.9", "int g=-(int)3.9;\n", "g", -T("3.9")),
    B("B14 int g=1?(int)3.9:(int)9.9", "int g=1?(int)3.9:(int)9.9;\n", "g", T("3.9")),
    B("B15 char c=(char)65.9", "char c=(char)65.9;\n", "(int)c", narrow("char", T("65.9"))),
    B("B16 char c=(char)-3.9（模 243，同 (char)-3）", "char c=(char)-3.9;\n", "(int)c", narrow("char", T("-3.9"))),
    B("B17 _Bool b=(_Bool)0.5（C 语义：非零即 1）", "_Bool b=(_Bool)0.5;\n", "(int)b", 1),
    B("B18 _Bool b=0.5（无强转）", "_Bool b=0.5;\n", "(int)b", 1),
    B("B19 _Bool b=(_Bool)0.0", "_Bool b=(_Bool)0.0;\n", "(int)b", 0),
    B("B20 _Bool b=(_Bool)-0.0", "_Bool b=(_Bool)-0.0;\n", "(int)b", 0),
    B("B21 _Bool b=(_Bool)0.4", "_Bool b=(_Bool)0.4;\n", "(int)b", 1),
    B("B22 int g=(int)1e20000（Inf 字面量 → 0，同运行期）", "int g=(int)1e20000;\n", "g", 0),
    B("B23 int a[2]={(int)3.9,(int)-3.9}", "int a[2]={(int)3.9,(int)-3.9};\n", "a[0]", T("3.9")),
    B("B24 struct Q{int n;char c;} q={(int)2.9,(char)66.9}",
      "struct Q{int n;char c;} q={(int)2.9,(char)66.9};\n", "q.n", T("2.9")),
    B("B25 int g=(int)3.0", "int g=(int)3.0;\n", "g", T("3.0")),
    B("B26 int g=-(int)0.9", "int g=-(int)0.9;\n", "g", -T("0.9")),
    B("B27 long long v=(long long)1e10", "long long v=(long long)1e10;\n", "v", T("1e10")),
]


def section_b(cc, d, emit):
    extra = {"B23": ("a[1]", T("-3.9")), "B24": ("(int)q.c", narrow("char", T("66.9")))}
    for cid, pre, expr, want in B_CASES:
        st, lines, err = prog(cc, d, cid.split()[0], pre, "", PRINT % expr)
        ok = st == "ok" and lines == [[want]]
        detail = err if st != "ok" else "得 %s 期望 %s" % (lines[0] if lines else None, want)
        if ok and cid.split()[0] in extra:
            e2, w2 = extra[cid.split()[0]]
            st2, lines2, err2 = prog(cc, d, cid.split()[0] + "b", pre, "", PRINT % e2)
            ok = st2 == "ok" and lines2 == [[w2]]
            detail = "" if ok else (err2 if st2 != "ok" else "第二个成员得 %s 期望 %s" % (lines2, w2))
        emit("B", cid, ok, detail)


# ---------------------------------------------------------------- C：静态 vs 运行期（逐位一致）
C_INTS = [3, 7, 8, 1000000, 1234567890123456789, -7, 0, 1, P33, P33 + 1, P33 - 1,
          P34 + 1, P34 + 2, 2 * P35 + 13, 2 * P35 + 14, 2 * P35 + 40, 3 ** 39 + 5, -1234567890123456789]
C_LITS = ["3.9", "-3.9", "1e10", "-1e10", "1e18", "-1e18", "0.9", "-0.9", "123456.789",
          "-123456.789", "-1234567890123456789.0", "3.0", "-0.5", "65.9"]


def section_c(cc, d, emit):
    for n in C_INTS:
        cid = "C1 整数 %d → 浮点" % n
        pre = "double g=%d;\n" % n
        local = "    long long rn=%d; double ra=rn;\n" % n
        st, lines, err = prog(cc, d, "C1", pre, local, READ % ("g", 8) + READ % ("ra", 8))
        want = D.trytes_of(I(n))
        emit("C", cid, st == "ok" and lines == [want, want],
             err if st != "ok" else "静态 %s / 运行期 %s / 判据 %s" % tuple("/".join(map(str, x)) for x in (lines + [want])[:3]))
    for lit in C_LITS:
        cid = "C2 浮点 %s → 整数" % lit
        pre = "int g=(int)%s;\n" % lit
        local = "    double ra=%s; int rx=(int)ra;\n" % lit
        st, lines, err = prog(cc, d, "C2", pre, local, PRINT % "g" + PRINT % "rx")
        want = T(lit)
        emit("C", cid, st == "ok" and lines == [[want], [want]],
             err if st != "ok" else "静态 %s / 运行期 %s / 判据 %s" % (lines[0] if lines else None, lines[1] if len(lines) > 1 else None, want))


# ---------------------------------------------------------------- D：响亮拒绝
D_CASES = [
    ("D01 double g=1.0-4.0（浮点减法）", "double g=1.0-4.0;\n", MARK_FOLD),
    ("D02 double g=2.0*3.0", "double g=2.0*3.0;\n", MARK_FOLD),
    ("D03 double g=1.0/3.0", "double g=1.0/3.0;\n", MARK_FOLD),
    ("D04 double g=(double)3/2", "double g=(double)3/2;\n", MARK_FOLD),
    ("D05 double g=(1.0<2.0)（浮点比较）", "double g=(1.0<2.0);\n", MARK_FOLD),
    ("D06 double g=3.0/1（碰巧算对的恒等式也不再放行）", "double g=3.0/1;\n", MARK_FOLD),
    ("D07 double g=6.0/2", "double g=6.0/2;\n", MARK_FOLD),
    ("D08 int g=(int)1e22（越出 40-trit）", "int g=(int)1e22;\n", MARK_RANGE),
    ("D09 int g=(int)1e30", "int g=(int)1e30;\n", MARK_RANGE),
    ("D10 int g=(int)-1e22", "int g=(int)-1e22;\n", MARK_RANGE),
    ("D11 int g=3*(int)2.0（含浮点字面量的整数算术组合）", "int g=3*(int)2.0;\n", MARK_FOLD),
    ("D12 double g=(int)(1.0/0.0)", "double g=(int)(1.0/0.0);\n", MARK_FOLD),
    ("D13 constexpr double x=-3.0; double g=x;", "constexpr double x=-3.0; double g=x;\n", MARK_FOLD),
    ("D14 double a[2]={1.0,3.0/1.5}（聚合体里的元素，诊断须报出数据偏移 8）", "double a[2]={1.0,3.0/1.5};\n", MARK_FOLD),
    ("D15 double g=-(1.0-4.0)", "double g=-(1.0-4.0);\n", MARK_FOLD),
    ("D16 struct S{double x;} s={1.0+2.0};", "struct S{double x;} s={1.0+2.0};\n", MARK_FOLD),
]


D_EXTRA = {"D14": "数据偏移 8 tryte"}     # 诊断里还必须出现的文本（元素位置；TF40 double=8 tryte）


def section_d(cc, d, emit, only=None):
    # M6 第三刀（2026-12-29）：原 A52-A55/P5 _Complex 静态初始化翻正——值验证
    # （载体=两 TF40 字聚合体；静态/全局初值走 B4.5-a 同款逐常量数据通道）
    cx_pos = [
        ("CX1 _Complex double g={1,2}",
         '_Complex double g={1,2};\nint main(void){ return (int)__real__ g*10+(int)__imag__ g-12; }', 0),
        ("CX2 (struct H){{3,4}} 强转初始化",
         'struct H{_Complex double z;}; struct H g=(struct H){{3,4}};\n'
         'int main(void){ return (int)__real__ g.z*10+(int)__imag__ g.z-34; }', 0),
        ("CX3 函数内 static z={5,6}",
         'int f(void){ static _Complex double z={5,6}; return ((int)__real__ z==5 && (int)__imag__ z==6) ? 0 : 1; }\n'
         'int main(void){ return f(); }', 0),
        ("CX4 聚合体含复数与同级 double",
         'struct H{_Complex double z; double tail;}; struct H g={{1,2},3};\n'
         'int main(void){ return ((int)__real__ g.z==1 && (int)__imag__ g.z==2 && (int)g.tail==3) ? 0 : 1; }', 0),
    ]
    import subprocess as _sp
    for cid, pre, want_rc in cx_pos:
        if only and cid.split()[0] not in only:
            continue
        src, trv = os.path.join(d, "cxpos.c"), os.path.join(d, "cxpos.trv")
        with open(src, "w") as f:
            f.write("int printf(const char*,...);\n" + pre)
        if os.path.exists(trv):
            os.remove(trv)
        c = _sp.run([cc, src, trv, "-I", "cpp/c/port"] + runtime_libs(), cwd=R,
                    capture_output=True, text=True, timeout=180)
        if c.returncode != 0:
            emit("D+", cid, False, "编译 rc=%d %s" % (c.returncode, (c.stderr or "")[-160:]))
            continue
        v = _sp.run([os.path.join(R, "vm", "bin", "trirv_vm"), trv, "-"],
                    cwd=R, capture_output=True, text=True, timeout=120)
        got = None
        for l in (v.stderr or "").split():
            if l.startswith("exit="):
                got = int(l.split("=")[1])
        emit("D+", cid, got == want_rc, "exit=%r want=%d" % (got, want_rc))

    for cid, pre, mark in D_CASES:
        if only and cid.split()[0] not in only:
            continue
        src, trv = os.path.join(d, "rej.c"), os.path.join(d, "rej.trv")
        with open(src, "w") as f:
            f.write("int printf(const char*,...);\n" + pre + "int main(void){ printf(\"%d\\n\", 1); return 0; }\n")
        if os.path.exists(trv):
            os.remove(trv)
        c = subprocess.run([cc, src, trv, "-I", "cpp/c/port"] + runtime_libs(), cwd=R, capture_output=True, text=True, timeout=300)
        diag = " ".join((c.stderr or c.stdout).split())
        hit = c.returncode != 0 and not os.path.exists(trv) and mark in diag and D_EXTRA.get(cid.split()[0], "") in diag
        emit("D", cid, hit,
             "退出码 %d / 产物 %s / 诊断 %s" % (c.returncode, "有" if os.path.exists(trv) else "无", diag[-200:]))


# ---------------------------------------------------------------- E：结构判据
DISPATCH = "if(!cxinit&&((adt&&type_is_float_t(adt))||fnum_in(init))){"
E_ANCHORS = [  # (名, 源码锚, 期望出现次数)
    ("E1 浮点常量求值器 s_fval 定义", "static int s_fval(Node*n,tri_wide*out,const char**why){", 1),
    ("E2 含浮点字面量的整数常量求值器 s_ival 定义", "static int s_ival(Node*n,Type*tgt,tri_wide*out,const char**why){", 1),
    ("E3 整数 → TF40 编译期换算 tf_raw_from_int", "static tri_wide tf_raw_from_int(tri_wide a){", 1),
    ("E4 TF40 → 整数编译期换算 tf_int_from_raw", "static tri_wide tf_int_from_raw(tri_wide raw,int*ok){", 1),
    ("E5 init_encode 按目标类型分派（浮点目标走 s_fval，否则 s_ival）",
     "(ff?s_fval(init,&fv,&why):s_ival(init,adt,&fv,&why))", 1),
    ("E6 分派判据：非 P5 复数载荷上下文才走浮点感知求值", DISPATCH, 1),
    ("E7 运行期换算算法被点名同源（两条换算各引一处运行期实现）", "同 tf_from_i128", 1),
    ("E8 TF40 → 整数换算点名运行期实现", "同 tf_to_i128_trunc", 1),
]


def fn_body(text, sig):
    i = text.find(sig)
    if i < 0:
        return ""
    j = text.find("{", i)
    depth = 0
    for p in range(j, len(text)):
        if text[p] == "{":
            depth += 1
        elif text[p] == "}":
            depth -= 1
            if depth == 0:
                return text[i:p + 1]
    return text[i:]


def section_e(text, emit):
    for name, anchor, n in E_ANCHORS:
        emit("E", name, text.count(anchor) == n, "出现 %d 次，期望 %d：%r" % (text.count(anchor), n, anchor[:60]))
    body = fn_body(text, "static void init_encode(")
    i = body.find(DISPATCH)
    blk = body[i:] if i >= 0 else ""
    j = blk.find("    if(init->k==N_NUM){")
    blk = blk[:j] if j >= 0 else ""
    emit("E", "E9 分派块自足：求值成功即编码返回，失败经 cx_errorf 诊断后返回，不落到旧的直写路径",
         i >= 0 and j >= 0 and blk.count("cx_errorf(") == 1 and "enc_word(fv,d,size<9?size:9); else enc_scalar(adt,fv,d,size);" in blk
         and blk.rstrip().endswith("return;\n    }"),
         "块长 %d" % len(blk))
    enc = fn_body(text, "static void init_encode(")
    k = enc.find("    if(init->k==N_NUM){ enc_scalar(adt,init->numw,d,size); return; }")
    emit("E", "E10 分派在 N_NUM 直写之前（正字面量的直写不再绕过求值器）", 0 <= i < k, "分派 %d / 直写 %d" % (i, k))


# ---------------------------------------------------------------- --red：变异自证
HEAD = "int printf(const char*,...);\n"
TAIL = 'int main(void){ printf("%%d\\n", %s); return 0; }\n'
PROBES = {   # 探针源：tag → (源码, 表达式)。原样下 p2 / p3 被拒绝——变异让它们编过也算「生效」
    "p1": ("double a=-3.0, b=7, c=-(3.0), f=16677181699666571;\nint d=(int)3.9;\n_Bool e=(_Bool)0.5;\n",
           "(int)a+(int)b+(int)c+d+(int)e+(f>0.0)"),
    "p2": ("double a=-3.0;\nint h=(int)1e22;\n", "(int)a"),
    "p3": ("double z=1.0-4.0;\n", "3"),
    "p4": ("double a=1.0, b=7, c=-(3.0), f=16677181699666571;\nint d=(int)3.9;\n_Bool e=(_Bool)0.5;\n",
           "(int)a+(int)b+(int)c+d+(int)e+(f>0.0)+(1 ? 2.5 : 9.0 > 1.0)"),
}
FLIP = "*out=(*out<TF40_PSIGN)?*out+TF40_PSIGN:*out-TF40_PSIGN;"
MUTATIONS = [
    dict(tag="M1 一元负不翻符号 trit（退回整数取负）", probe="p1", s=("A01", "A04"), e=(),
         subs=[(FLIP, "*out=*out;")]),
    dict(tag="M2 整数 → 浮点不换算（整数直接当 raw）", probe="p1", s=("A11",), e=(),
         subs=[("*out=tf_raw_from_int(*out); return 1;", "return 1;")]),
    dict(tag="M3 整数 → 浮点去掉最近舍入进位（2r ≥ 除数）", probe="p1", s=("A46", "A47"), e=(),
         subs=[("if(2*r>=d3) M+=1;", "")]),
    dict(tag="M4 浮点 → 整数不截断（raw 直接当整数）", probe="p1", s=("B01",), e=(),
         subs=[("*out=tf_int_from_raw(rv,&inr);", "*out=rv;")]),
    dict(tag="M5 _Bool ← 浮点退回「截断后非零」", probe="p1", s=("B17",), e=(),
         subs=[("*out=!(rv==0||rv==TF40_PSIGN); return 1;", "*out=(tf_int_from_raw(rv,&inr)!=0); return 1;")]),
    dict(tag="M6 越界不拒绝（照运行期的回绕值出数）", probe="p2", s=(), e=("D08", "D09", "D10"),
         subs=[("if(!inr){ *why=FSI_WHY_RANGE; return 0; }", "if(!inr){ inr=1; }")]),
    dict(tag="M7 折叠失败不诊断（静默写 0）", probe="p3", s=(), e=("D01", "D03", "D14", "D15"),
         subs=[("cx_errorf(\"error: 初始化 '%s'（数据偏移 %d tryte）：%s\\n\",",
                "if(0) cx_errorf(\"error: 初始化 '%s'（数据偏移 %d tryte）：%s\\n\",")]),
]


def _sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def run_ids(exe, d, ids):
    """用 exe 重跑指定用例。→ (红了几条, 明细首条)。"""
    red, first = 0, ""
    for cid in ids:
        rows = []

        def emit(_s, name, ok, detail=""):
            rows.append((ok, detail))

        if cid[0] == "A":
            for c in A_CASES:
                if c[0].split()[0] == cid.split()[0]:
                    body = "".join(READ % (o, 8 * n) for o, n in c[3])
                    st, lines, err = prog(exe, d, "m_" + cid, c[1], c[2], body)
                    emit("A", c[0], st == "ok" and lines == [c[4]], err)
        elif cid[0] == "B":
            for c in B_CASES:
                if c[0].split()[0] == cid.split()[0]:
                    st, lines, err = prog(exe, d, "m_" + cid, c[1], "", PRINT % c[2])
                    emit("B", c[0], st == "ok" and lines == [[c[3]]], err or "得 %s" % lines)
        elif cid[0] == "D":
            section_d(exe, d, emit, only={cid.split()[0]})
        if rows and not rows[0][0]:
            red += 1
            first = first or "%s：%s" % (cid, rows[0][1])
    return red, first


def mutation_selfcheck(text, d):
    """把被测源码的编译闭包拷进草稿目录，逐条变异。返回 [(名, 抓到没, 细节)]。"""
    dd = os.path.join(d, "mut")
    rel = os.path.relpath(CC_SRC, R).replace(os.sep, "/")
    if rel.startswith(".."):
        return [("变异自证", False, "被测源码不在仓库内——变异自证只对工作树跑")]
    files = [(p, os.path.relpath(p, R).replace(os.sep, "/")) for p in unity_deps(CC_SRC)]
    if any(r.startswith("..") for _, r in files):
        return [("变异自证", False, "编译闭包不全在仓库内")]

    def restore():
        for p, r in files:
            os.makedirs(os.path.dirname(os.path.join(dd, r)), exist_ok=True)
            shutil.copyfile(p, os.path.join(dd, r))

    def build():
        exe = os.path.join(dd, "cc_mut")
        if os.path.exists(exe):
            os.remove(exe)
        r = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                           + ["-I", os.path.join(dd, "cc"), "-o", exe, os.path.join(dd, rel)],
                           cwd=R, capture_output=True, text=True, timeout=600)
        return (_sha(exe), exe) if r.returncode == 0 and os.path.exists(exe) else (None, " ".join(r.stderr.split())[-200:])

    def probe(exe, key, tag):
        """固定探针源 → (sha256(.trv) 或 None, 编译退出码)。"""
        pre, expr = PROBES[key]
        src, trv = os.path.join(dd, tag + ".c"), os.path.join(dd, tag + ".trv")
        with open(src, "w") as f:
            f.write(HEAD + pre + TAIL % expr)
        if os.path.exists(trv):
            os.remove(trv)
        r = subprocess.run([exe, src, trv, "-I", "cpp/c/port"] + runtime_libs(), cwd=R, capture_output=True, text=True, timeout=300)
        return (_sha(trv) if os.path.exists(trv) else None), r.returncode

    restore()
    sha_ref, cc_ref = build()
    if sha_ref is None:
        return [("原样源码用同一命令重编", False, cc_ref)]
    ids = sorted({c for M in MUTATIONS for c in list(M["s"]) + list(M["e"])}, key=lambda c: (c[0], int(c[1:])))
    nred, first = run_ids(cc_ref, cc_ref and dd, ids)
    p1 = probe(cc_ref, "p1", "ref_p1")
    p2 = probe(cc_ref, "p2", "ref_p2")
    p3 = probe(cc_ref, "p3", "ref_p3")
    ok_ref = (p1[0] is not None and p1[1] == 0 and p2[0] is None and p2[1] != 0
              and p3[0] is None and p3[1] != 0)
    res = [("原样源码用同一命令重编：三个探针的接受性与预期一致，指定用例全绿", ok_ref and nred == 0,
           "探针 p1=%s p2=%s p3=%s；红 %d 条%s" % (p1, p2, p3, nred, ("：" + first) if first else ""))]
    for M in MUTATIONS:
        miss = ["锚出现 %d 次：%r" % (text.count(old), old[:48]) for old, _ in M["subs"] if text.count(old) != 1]
        if miss:
            res.append((M["tag"], False, "；".join(miss)))
            continue
        mut = text
        for old, nw in M["subs"]:
            mut = mut.replace(old, nw)
        restore()
        _ccsrc.write_mutation(dd, mut, entry=os.path.join(dd, "cc", "cc.c"), original=text)
        sha_mut, exe = build()
        if sha_mut is None:
            res.append((M["tag"], False, "变异体编译失败（记未命中）：" + exe))
            continue
        if sha_mut == sha_ref:
            res.append((M["tag"], False, "变异体与原样二进制逐字节相同（死代码，未真正生效）"))
            continue
        want, got = dict(p1=p1, p2=p2, p3=p3)[M["probe"]], probe(exe, M["probe"], "mut")
        if got == want:
            res.append((M["tag"], False, "探针产物与退出码都同原样（未真正生效）"))
            continue
        ids = list(M["s"]) + list(M["e"])
        n, first = run_ids(exe, dd, ids)
        res.append((M["tag"], n == len(ids), "指定判据红 %d/%d%s" % (n, len(ids), ("：" + first) if first else "——没抓到")))
    restore()
    return res


# ---------------------------------------------------------------- main
def main():
    argv = sys.argv[1:]
    only = set(next((a[7:] for a in argv if a.startswith("--only=")), "A,B,C,D,E").split(","))
    d = os.path.dirname(_bootstrap.scratch("fstatic_init", "placeholder"))
    os.makedirs(d, exist_ok=True)
    rows = []

    def emit(sec, name, ok, detail=""):
        rows.append((sec, ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", name, (": " + " ".join(str(detail).split())[:400]) if (detail and not ok) else ""))
        sys.stdout.flush()

    if "--red" in argv:
        cc = os.environ.get("TRV_FSTATIC_CC") or build_host_cc()
        text = _ccsrc.read_unity(CC_SRC)
        print("== 变异自证（被测源码：%s）==" % CC_SRC)
        res = mutation_selfcheck(text, d)
        for name, hit, detail in res:
            print("%-4s %s%s" % ("通过" if hit else "不通过", name, (": " + detail) if detail else ""))
        n = sum(1 for _, hit, _ in res if hit)
        print("RESULT PASS %d/%d" % (n, len(res)))
        return 0 if n == len(res) else 1

    cc = os.environ.get("TRV_FSTATIC_CC") or build_host_cc()
    if only & {"A", "B", "C", "D"}:
        st, lines, err = prog(cc, d, "smoke", "int g=1;\n", "", PRINT % "g")
        if st != "ok":
            emit("A", "运行库单元由被测编译器现编 + 最简程序可跑", False, err)
    if "A" in only:
        section_a(cc, d, emit)
    if "B" in only:
        section_b(cc, d, emit)
    if "C" in only:
        section_c(cc, d, emit)
    if "D" in only:
        section_d(cc, d, emit)
    if "E" in only:
        section_e(_ccsrc.read_unity(CC_SRC), emit)
    npass, nfail = sum(1 for _, ok in rows if ok), sum(1 for _, ok in rows if not ok)
    print("fstatic init：PASS %d / FAIL %d（被测：编译器 %s / 源码 %s）" % (npass, nfail,
          os.environ.get("TRV_FSTATIC_CC") or "工作树", CC_SRC))
    print("RESULT PASS %d / FAIL %d" % (npass, nfail))
    return 0 if nfail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
