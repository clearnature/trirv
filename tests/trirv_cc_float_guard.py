#!/usr/bin/env python3
"""门禁：trirv_cc 目标语言侧的临时浮点拦截（TRV-TEMP-FLOAT-GUARD）。

ADR-45 配套（2026-12-06 用户拍板）：trirv_cc 还没有浮点后端——TF45（VM 硬件 F 扩展）排在里程碑 M3
之后接入。在此之前，独立的 float / double / long double 与浮点字面量必须在解析期**响亮报错**。此前只有
字面量被拦，不带字面量的程序（`double a = 1, b = 2; a / b`、`(double)1 / 2`）编得过，在 VM 里静默按
9-tryte 整数算（宿主 5、guest 0）。P5 `_Complex` 豁免必须保留。这是**目标语言的临时缺口**，不是能力
口径；TF45 落地后 grep 标记一次性拆除（本套件随之删除）。

四段：
  A 正例：整型程序（含词法邻域：后缀 / 十六进制 / 二进制 / 数字分隔符）不受影响 + P5 _Complex 各拼写，
          编译 + VM 运行，期望 = 退出码。
  B 负例：独立浮点类型 32 种写法 + 浮点字面量 8 种形态——必须编译失败、诊断带统一标记与拼写、不产出 .trv。
  C 宿主对照：用户点名的两例在宿主上的真实答案——拦截所防的静默错值是可观测的。
  D 能红自证：把类型卡还原成改动前的放行 → 负例必红（两例重新静默得 0）；把 `_Complex` 豁免拆掉 →
          正例必红；拦截点标记齐全（定义 1 + 调用 ≥ 4，逐处带 TRV-TEMP-FLOAT-GUARD）。
"""
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, CCSRC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
MARK = "TRV-TEMP-FLOAT-GUARD"

# (标签, 源码, VM 期望退出码)
POS = [
    ("int 除法", "int main(void){ int a = 1, b = 2; return a / b * 10 + b / a; }", 2),
    ("long 族", """
int main(void){
  long a = 1; long long b = 2; long int c = 3; long long int d = 4;
  unsigned long e = 5; signed long f = 6; unsigned long long g = 7; long h[2]; h[0] = 8; h[1] = 9;
  return (int)(a + b + c + d + e + f + g + h[0] + h[1]);
}
""", 45),
    ("标识符含 double/float 子串",
     "int main(void){ int doubles = 1, floated = 2, along = 3, _float = 4; return doubles + floated + along + _float; }", 10),
    ("整型字面量邻域：后缀/十六进制/二进制/八进制/分隔符",
     "int main(void){ long a = 1L; unsigned long b = 1UL; long long c = 1LL; int d = 0x1F; int e = 0XFE;"
     " int f = 0xE5; int g = 0x1E; int h = 0b101; int i = 0755; int j = 1'000;"
     " return (int)((a + b + c + d + e + f + g + h + i + j) % 251); }", 37),     # 宿主 clang -std=gnu23 实测 37
    ("整型强转",
     "int main(void){ long x = (long)1; int y = (int)3; char c = (char)65; unsigned u = (unsigned)7;"
     " return (int)(x / 2 + y + c + u); }", 75),
    ("_Complex double 加法", """
int main(void){
  _Complex double a = {1, 2}; _Complex double b = {3, 4}; _Complex double c; c = a + b;
  if (sizeof(c) != 18) return 1;
  return (int)(__real__ c * 10 + __imag__ c);
}
""", 46),
    ("_Complex double 减法", """
int main(void){
  _Complex double a = {3, 4}; _Complex double b = {1, 2}; _Complex double c; c = a - b;
  return (int)(__real__ c * 10 + __imag__ c);
}
""", 22),
    ("double _Complex 拼写",
     "int main(void){ double _Complex z = {2, 3}; return (int)(__real__ z + __imag__ z); }", 5),
    ("_Complex float", """
int main(void){
  _Complex float a = {1, 2}; _Complex float b = {3, 4}; _Complex float c; c = a + b;
  if (sizeof(c) != 18) return 1;
  return (int)(__real__ c * 10 + __imag__ c);
}
""", 46),
    ("float _Complex 拼写",
     "int main(void){ float _Complex z = {3, 4}; return (int)(__real__ z * 10 + __imag__ z); }", 34),
    ("_Complex long double", """
int main(void){
  _Complex long double a = {1, 2};
  if (sizeof(a) != 18) return 1;
  return (int)(__real__ a * 10 + __imag__ a);
}
""", 12),
    ("long double _Complex 拼写（与 _Complex long double 同一类型）", """
int main(void){
  long double _Complex a = {1, 2};
  if (sizeof(a) != 18) return 1;
  return (int)(__real__ a * 10 + __imag__ a);
}
""", 12),
    ("复数按值形参与返回", """
_Complex double a = {1, 2}; _Complex double b = {10, 20};
_Complex double addc(_Complex double x, _Complex double y){ return x + y; }
int main(void){ _Complex double c = addc(a, b); if (__real__ c != 11 || __imag__ c != 22) return 1; return 3; }
""", 3),
    ("复数按值形参与返回（long double _Complex）", """
long double _Complex a = {1, 2}; long double _Complex b = {10, 20};
long double _Complex addc(long double _Complex x, long double _Complex y){ return x + y; }
int main(void){ long double _Complex c = addc(a, b); if (__real__ c != 11 || __imag__ c != 22) return 1; return 3; }
""", 3),
    ("虚实写回",
     "int main(void){ _Complex double z = {0, 0}; __real__ z = 5; __imag__ z = 7;"
     " return (int)(__real__ z * 10 + __imag__ z); }", 57),
    ("复数指针与解引用",
     "int main(void){ _Complex double z = {1, 2}; _Complex double *p = &z;"
     " if (__real__ *p != 1 || __imag__ *p != 2) return 1; return 4; }", 4),
]

# (标签, 源码, 诊断里必须出现的拼写)
NEG_TYPE = [
    ("用户例 1：double 声明后相除", "int main(void){ double a = 1, b = 2; a / b; return 0; }", "double"),
    ("用户例 1：结果带出", "int main(void){ double a = 1, b = 2; return (int)(a / b * 10); }", "double"),
    ("用户例 2：(double) 强转", "int main(void){ return (int)((double)1 / 2 * 10); }", "double"),
    ("局部 float", "int main(void){ float x; x = 1; return (int)x; }", "float"),
    ("局部 long double", "int main(void){ long double x; return 0; }", "long double"),
    ("全局 double", "double g; int main(void){ g = 1; return 0; }", "double"),
    ("static double", "static double s; int main(void){ return 0; }", "double"),
    ("extern double", "extern double e; int main(void){ return 0; }", "double"),
    ("const double 初始化", "int main(void){ const double c = 3; return (int)c; }", "double"),
    ("double 数组", "int main(void){ double v[4]; v[0] = 1; return (int)v[0]; }", "double"),
    ("double 指针", "int main(void){ double *p; return p == 0; }", "double"),
    ("多声明符里的第二个", "int main(void){ int i; double a, b = 2; return i + (int)b; }", "double"),
    ("结构体成员", "struct S { double re; int im; }; int main(void){ struct S s; s.re = 1; s.im = 2; return (int)s.re + s.im; }",
     "double"),
    ("联合体成员", "union U { int i; float f; }; int main(void){ union U u; u.f = 1; return (int)u.f; }", "float"),
    ("函数定义的形参", "double half(double x){ return x / 2; } int main(void){ return (int)half(1); }", "double"),
    ("原型形参", "void g(float); int main(void){ g(1); return 0; }", "float"),
    ("返回类型", "double one(void){ return 1; } int main(void){ return (int)one(); }", "double"),
    ("long double 形参", "long double f(long double x); int main(void){ return 0; }", "long double"),
    ("(float) 强转", "int main(void){ return (int)(float)2; }", "float"),
    ("(long double) 强转", "int main(void){ return (int)(long double)3; }", "long double"),
    ("double 复合字面量", "int main(void){ return *(double){7}; }", "double"),
    ("typedef double", "typedef double real; int main(void){ real r = 1; return (int)r; }", "double"),
    ("sizeof(double)", "int main(void){ return (int)sizeof(double); }", "double"),
    ("_Generic 关联", "int main(void){ return _Generic(1, double: 1, default: 0); }", "double"),
    ("宏展开出的 double", "#define R double\nint main(void){ R x = 1; return (int)x; }", "double"),
    ("for 初始化声明", "int main(void){ int n = 0; for (double x = 0; n < 1; n = n + 1) x = x; return n; }", "double"),
    ("返回 double 的函数指针", "double (*fp)(void); int main(void){ return fp == 0; }", "double"),
    ("K&R 形参声明", "double f(a) double a; { return a; } int main(void){ return (int)f(1); }", "double"),
    ("_Alignof(double)", "int main(void){ return (int)_Alignof(double); }", "double"),
    ("typeof(double)", "int main(void){ typeof(double) x = 1; return (int)x; }", "double"),
    ("double 接住 __real__", "int main(void){ _Complex double z = {3, 4}; double r = __real__ z; return (int)r; }", "double"),
    ("行号落在出错 token", "int main(void){\n  int ok = 1;\n  float bad;\n  return ok;\n }", "L3:"),
]

LITS = ["1.5", ".5", "1e5", "1.0", "0x1p3", "1f", "1.5e-3L", "1.", "1.f", "2F", ".5e3"]
NEG_LIT = [("字面量 %s" % l, "int main(void){ int x = %s; return x; }" % l, l) for l in LITS]

HOST_CASES = [
    ("宿主：double a = 1, b = 2; a / b", "int main(void){ double a = 1, b = 2; return (int)(a / b * 10); }", 5),
    ("宿主：(double)1 / 2", "int main(void){ return (int)((double)1 / 2 * 10); }", 5),
]


class G:
    bad = 0
    n = 0


def check(tag, ok, detail=""):
    G.n += 1
    if not ok:
        G.bad += 1
    print(("PASS " if ok else "FAIL ") + tag + ("" if ok else "  ← " + str(detail)[:260]))
    return ok


def compile_c(cc, d, name, src):
    cf = os.path.join(d, name + ".c")
    trv = os.path.join(d, name + ".trv")
    if os.path.exists(trv):
        os.remove(trv)
    with open(cf, "w") as f:
        f.write(src)
    r = subprocess.run([cc, "-I", "cpp/c/port", os.path.relpath(cf, ROOT), os.path.relpath(trv, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=180)
    return r.returncode, (r.stderr or ""), os.path.exists(trv), trv


def run_vm(trv):
    return subprocess.run([VM, trv], cwd=ROOT, capture_output=True, text=True, timeout=60).returncode


def run_pos(cc, d, tag, src, want, i):
    rc, err, produced, trv = compile_c(cc, d, "fg_p%d" % i, src)
    if rc != 0 or not produced:
        return "编译失败 rc=%d %s" % (rc, err.strip().split("\n")[0][:160])
    got = run_vm(trv)
    return None if got == want else "VM exit=%r want=%d" % (got, want)


def run_neg(cc, d, tag, src, spell, i):
    rc, err, produced, _ = compile_c(cc, d, "fg_n%d" % i, src)
    if rc == 0:
        return "编译通过（rc=0）——本该响亮报错"
    miss = [x for x in (MARK, spell, "error:") if x not in err]
    if miss:
        return "诊断缺 %r：%s" % (miss, err.strip().split("\n")[0][:160])
    if produced:
        return "报错了却仍产出 .trv"
    return None


def build_mutant(d, tag, repls):
    """从 cc/trirv_cc.c 的临时副本构建变异编译器。每个 (正则, 替换) 必须恰好命中 1 处——锚点失效时
    报失败而不是静默跳过（逼着本套件随源码演进）。"""
    with open(CCSRC) as f:
        src = f.read()
    for pat, rep in repls:
        src, n = re.subn(pat, rep, src)
        if n != 1:
            check("D 变异 %s 锚点唯一命中" % tag, False, "正则 %r 命中 %d 处（应为 1）" % (pat, n))
            return None
    mf = os.path.join(d, "fg_mut_%s.c" % tag)
    exe = os.path.join(d, "fg_mut_%s" % tag)
    with open(mf, "w") as f:
        f.write(src)
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", "cc"] + HOST_STDCKDINT_INC + ["-o", exe, mf],
                       cwd=ROOT, capture_output=True, text=True, timeout=300)
    if r.returncode != 0:
        check("D 变异 %s 构建" % tag, False, r.stderr[:200])
        return None
    return exe


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()

    # ---- A 正例 ----
    for i, (tag, src, want) in enumerate(POS):
        why = run_pos(cc, d, tag, src, want, i)
        check("A 正例 %s" % tag, why is None, why)

    # ---- B 负例 ----
    for i, (tag, src, spell) in enumerate(NEG_TYPE):
        why = run_neg(cc, d, tag, src, spell, i)
        check("B 负例·独立浮点类型 %s" % tag, why is None, why)
    for i, (tag, src, spell) in enumerate(NEG_LIT):
        why = run_neg(cc, d, tag, src, spell, 100 + i)
        check("B 负例·浮点字面量 %s" % tag, why is None, why)

    # ---- C 宿主对照：被拦下的程序在宿主上的真实答案 ----
    for i, (tag, src, want) in enumerate(HOST_CASES):
        cf = os.path.join(d, "fg_host%d.c" % i)
        exe = os.path.join(d, "fg_host%d" % i)
        with open(cf, "w") as f:
            f.write(src)
        r = subprocess.run([HOSTCC, "-std=c11", "-o", exe, cf], capture_output=True, text=True, timeout=120)
        got = subprocess.run([exe], capture_output=True, text=True, timeout=30).returncode if r.returncode == 0 else None
        check("C %s → exit %d（guest 此前静默得 0）" % (tag, want), got == want, "got=%r" % got)

    # ---- D 能红自证 ----
    # D1 还原类型卡 = 改动前的放行：parse_type 两处 float_guard(...) 换回原先的 snprintf。
    m1 = build_mutant(d, "noguard", [
        (r'float_guard\(dl,"type","long double",-1\)', r'snprintf(base,sizeof(base),"double")'),
        (r'float_guard\(kwl,"type",kw,-1\)', r'snprintf(base,sizeof(base),"%s",kw)'),
    ])
    if m1:
        leaked = [tag for i, (tag, src, spell) in enumerate(NEG_TYPE)
                  if compile_c(m1, d, "fg_m1_%d" % i, src)[0] == 0]
        # 更直接的证据：用户两例在变异体上重新「编得过 + 静默得 0」。
        rc1, _, prod1, trv1 = compile_c(m1, d, "fg_m1_user1", NEG_TYPE[0][1])
        vm1 = run_vm(trv1) if prod1 else None
        rc2, _, prod2, trv2 = compile_c(m1, d, "fg_m1_user2", NEG_TYPE[1][1])
        vm2 = run_vm(trv2) if prod2 else None
        check("D1 能红：还原类型卡后独立浮点类型负例被放行至少 30 个（共 %d 个，实际 %d）" % (len(NEG_TYPE), len(leaked)),
              len(leaked) >= 30, leaked[:5])
        check("D1 能红：还原后 `double a = 1, b = 2; a / b` 重新编得过且 VM 静默 exit 0", rc1 == 0 and vm1 == 0,
              "rc=%r vm=%r" % (rc1, vm1))
        check("D1 能红：还原后 `(double)1 / 2 * 10` 重新编得过且 VM 静默 exit 0（宿主 5）", rc2 == 0 and vm2 == 0,
              "rc=%r vm=%r" % (rc2, vm2))
        # 字面量卡不受 D1 影响（词法层各自带标记）。
        still = [tag for i, (tag, src, spell) in enumerate(NEG_LIT)
                 if run_neg(m1, d, tag, src, spell, 200 + i) is not None]
        check("D1 字面量拦截仍在（变异体上 %d/%d 仍被拒）" % (len(NEG_LIT) - len(still), len(NEG_LIT)), not still, still)

    # D2 拆掉 _Complex 豁免：double/float 分支的 accept("_Complex") 恒假 → 后缀拼写的复数正例必红
    #    （`_Complex double` / `_Complex long double` 前缀拼写走的是另外两个分支，不受影响）。
    m2 = build_mutant(d, "nocx", [
        (r'if\(accept\("_Complex"\)\) snprintf\(base,sizeof\(base\),"struct __trv_complex"\);\s+else float_guard\(kwl',
         r'if(0) snprintf(base,sizeof(base),"struct __trv_complex"); else float_guard(kwl'),
    ])
    if m2:
        red = [tag for i, (tag, src, want) in enumerate(POS) if run_pos(m2, d, tag, src, want, i) is not None]
        check("D2 能红：拆掉 _Complex 豁免后复数正例转红（后缀拼写 2 例，实际 %d）" % len(red), len(red) >= 2, red)

    # D3 标记齐全：每个 float_guard( 出现处（定义 + 调用）附近都带 TRV-TEMP-FLOAT-GUARD。
    with open(CCSRC) as f:
        lines = f.read().split("\n")
    sites = [i for i, l in enumerate(lines) if "float_guard(" in l]
    unmarked = [i + 1 for i in sites
                if not any(MARK in lines[j] for j in range(max(0, i - 12), i + 1))]
    check("D3 拦截点标记齐全：float_guard 出现 %d 处（定义 1 + 调用 ≥ 4），逐处带 %s" % (len(sites), MARK),
          len(sites) >= 5 and not unmarked, "未标记行 %r" % unmarked)

    # 末行用 runner 的 SUMMARY_PATS 优先格式（N/N 通过）：本套件输出里天然有 `(double)1 / 2` 这样的文本，
    # 落到兜底的「从末尾找 N/N」会被抓成 1/2。
    print("临时浮点拦截契约（TRV-TEMP-FLOAT-GUARD）：%d/%d 通过" % (G.n - G.bad, G.n))
    return 0 if G.bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
