#!/usr/bin/env python3
"""门禁：trirv_cc 目标语言侧的临时浮点拦截（TRV-TEMP-FLOAT-GUARD，语义层）。

ADR-45 配套。2026-12-06 用户拍板（取代同日步骤 3 初版「解析期见浮点类型名就拒」）：trirv_cc 还没有
浮点后端——TF45（VM 硬件 F 扩展）排在里程碑 M3 之后接入。在此之前：

  放行——同类型 9-tryte 载体搬运与声明：float / double / long double 在本目标同一表示（TF45，9 tryte），
        仅做参数传递、返回值转发、va_arg 提取、同类型赋值时是原样拷贝，不存在语义失真；一刀切封杀会
        让 guest libc 的浮点接口单元（ecvt/fcvt/gcvt 的 `double value` 形参）与跨单元 .trvo 互操作断掉。
  拒绝——浮点字面量（词法层）；浮点算术、一元负号、关系/相等比较；整数↔浮点数值转换（显式强转与隐式，
        含初始化、赋值、传参、返回）。这些一旦编过就是静默的 9-tryte 整数语义错编（宿主 5、guest 0）。
  附加——真值判断（if/while/for/do/三目条件、!、&&、||、switch、下标）即与 0.0 比较，同样拒绝。
  豁免——P5 `_Complex` 及其分量（__real__/__imag__）：既有 P5 套件对分量做整数语义运算，保持零回归。

这是**目标语言的临时缺口**，不是能力口径；TF45 落地后 grep 标记一次性拆除（本套件随之删除）。

五段：
  A 正例：整型程序不受影响；载体搬运与声明（位型逐 trit 自检：原样进、原样出）；guest libc 浮点接口
          单元原生编出 .trvo（不再经 long long 载体副本）；P5 _Complex 各拼写。
  B 负例：浮点字面量；算术/复合赋值/++/--/一元负号；比较与真值；显式与隐式整浮转换；经函数指针的浮点实参。
          必须编译失败、诊断带统一标记与类别、不产出 .trv。
  C 宿主对照：被拦下的程序在宿主上的真实答案——拦截所防的静默错值是可观测的。
  D 能红自证：关掉语义检查 → 负例泄漏、用户两例重新「编得过 + 静默 exit 0」；拆 _Complex 豁免、
     拆 P5 分量豁免 → 正例转红；标记齐全（编译器的拦截点与放行分支、guest libc 浮点接口单元）。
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
MUSL_TRI = os.path.join(ROOT, "libc-musl", "musl_tri")

# (标签, 源码, VM 期望退出码)
POS_INT = [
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
]

# 载体搬运与声明：全部自检（raw 经指针别名写入浮点对象，搬运后读回必须相等），全对 exit 0。
# 宿主不能做 oracle：宿主 double 是 IEEE-754，别名写入不是位型搬运；期望值由「位型不变」这一契约给出。
POS_CARRIER = [
    ("原型 + 传参 + 返回 + 指针解引用", """
double id(double x){ return x; }
double load(double *p){ return *p; }
int main(void){
  long long raw = 123456789012345LL, back = 0;
  double a, b, c;
  *(long long *)&a = raw;
  b = id(a);
  c = load(&a);
  back = *(long long *)&b; if (back != raw) return 1;
  back = *(long long *)&c; if (back != raw) return 2;
  return 0;
}
""", 0),
    ("va_arg(ap, double) 提取（1 个与第 2 个）", """
#include <stdarg.h>
double pick(int i, ...){ va_list ap; double r; va_start(ap, i); r = va_arg(ap, double); va_end(ap); return r; }
double pick2(int i, ...){ va_list ap; double r; va_start(ap, i); r = va_arg(ap, double); r = va_arg(ap, double); va_end(ap); return r; }
int main(void){
  double a, b, c, d; long long raw = 987654321098765432LL, raw2 = 123456789123456789LL;
  *(long long *)&a = raw; *(long long *)&b = raw2;
  c = pick(1, a);
  if (*(long long *)&c != raw) return 1;
  d = pick2(1, a, b);
  if (*(long long *)&d != raw2) return 2;
  return 0;
}
""", 0),
    ("数组元素 / 结构体成员 / 全局", """
double g;
struct S { int tag; double v; double w[2]; };
int main(void){
  double a[3]; struct S s; double t; long long r1 = 555555555555555555LL, r2 = 777777777777777777LL;
  *(long long *)&a[1] = r1; a[2] = a[1]; t = a[2];
  if (*(long long *)&t != r1) return 1;
  s.v = a[1]; s.w[0] = s.v; g = s.w[0];
  if (*(long long *)&g != r1) return 2;
  *(long long *)&s.w[1] = r2; a[0] = s.w[1];
  if (*(long long *)&a[0] != r2) return 3;
  return 0;
}
""", 0),
    ("float / double / long double 同表示：sizeof 与互赋", """
int main(void){
  double d; float f; long double ld; long long raw = 424242424242424242LL;
  double arr[2]; struct P { float x; long double y; } p;
  if (sizeof(float) != 9 || sizeof(double) != 9 || sizeof(long double) != 9) return 1;
  if (sizeof arr != 18 || sizeof(struct P) != 18) return 2;
  *(long long *)&f = raw; d = f; ld = d;
  if (*(long long *)&ld != raw) return 3;
  p.x = f; p.y = ld; d = p.y;
  return *(long long *)&d == raw ? 0 : 4;
}
""", 0),
    ("typedef + 只给原型的调用 + 函数指针声明", """
typedef double real;
real echo(real x);
double (*fp)(double);
int main(void){
  real a, b; long long raw = 313131313131313131LL;
  *(long long *)&a = raw; b = echo(a); fp = echo;
  if (*(long long *)&b != raw) return 1;
  if (fp == 0) return 2;
  return 0;
}
real echo(real x){ return x; }
""", 0),
    ("指针运算与 (void)", """
int main(void){
  double d, e, *p, *q; long long raw = 202020202020202020LL;
  *(long long *)&d = raw;
  p = &d; *p = d; q = p + 1; q[-1] = e = *p;
  if (*(long long *)&e != raw) return 1;
  if (&d != p) return 2;
  (void)d;
  return 0;
}
""", 0),
    ("guest libc 载体惯用法：raw = *(int *)&value", """
int core(int raw){ return raw % 251; }
int take(double value){ int raw; raw = *(int *)&value; return core(raw); }
long long roundtrip(double value){ return *(long long *)&value; }
int main(void){
  double a; long long raw = 98765432109876543LL;
  *(long long *)&a = raw;
  if (take(a) != (int)(raw % 251)) return 1;
  if (roundtrip(a) != raw) return 2;
  return 0;
}
""", 0),
    ("含 double 成员的结构体按值返回", """
struct S { int tag; double v; };
struct S make(double v){ struct S s; s.tag = 7; s.v = v; return s; }
int main(void){
  double a; struct S s; long long raw = 606060606060606060LL;
  *(long long *)&a = raw;
  s = make(a);
  if (s.tag != 7) return 1;
  return *(long long *)&s.v == raw ? 0 : 2;
}
""", 0),
    ("同类型复合字面量与三目", """
int main(void){
  double a, b, c; long long raw = 151515151515151515LL; int cond = 1;
  *(long long *)&a = raw;
  b = (double){a};
  c = cond ? a : b;
  if (*(long long *)&b != raw) return 1;
  if (*(long long *)&c != raw) return 2;
  return 0;
}
""", 0),
    ("声明初始化式取自调用与同类型对象", """
double src(void){ double z; *(long long *)&z = 111111111111111111LL; return z; }
double g0;
int main(void){
  double a = src();
  double b = a;
  double *p = &a;
  if (*(long long *)&a != 111111111111111111LL) return 1;
  if (*(long long *)&b != 111111111111111111LL) return 2;
  if (p == 0) return 3;
  return sizeof g0 == 9 ? 0 : 4;
}
""", 0),
    ("声明面：全局 / static / 指针 / sizeof / _Alignof / typeof / 宏展开", """
#define R double
double e;
static double s;
int main(void){
  R x; typeof(double) y = x; typeof(y) z = y;
  double *p = &e; const double *q = &s;
  if (p == 0 || q == 0) return 1;
  if (sizeof(double) != 9 || sizeof(x) != 9) return 2;
  if (_Alignof(double) != 9) return 3;
  if (sizeof s != 9) return 4;
  z = y;
  return 0;
}
""", 0),
    ("联合体成员同类型搬运", """
float g;
union U { int i; float f; };
int main(void){ union U u; u.f = g; if (sizeof u.f != 9) return 1; return 0; }
""", 0),
    ("double 接住 __real__（P5 分量豁免）",
     "int main(void){ _Complex double z = {3, 4}; double r = __real__ z; return *(long long *)&r == 3 ? 0 : 1; }", 0),
]

POS_CX = [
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

# guest libc 浮点接口单元：`double value` 形参 = TF45 raw 载体，必须原生编出 .trvo（不走载体副本）
LIBC_UNITS = ["ecvt_tri.c", "fcvt_tri.c", "gcvt_tri.c", "ecvt_mono_tri.c"]

LITS = ["1.5", ".5", "1e5", "1.0", "0x1p3", "1f", "1.5e-3L", "1.", "1.f", "2F", ".5e3"]
# U1-1 契约演进：十进制浮点字面量已解封（三进制原生解析→TF45 raw），本用例 `int x = <lit>`
# 的拦截点从「词法字面量拒绝」移到「语义整浮转换拒绝」（转换属 U3，本笔不解）——诊断文本改为
# `floating-point conversion 'double -> int'`。hex 浮点（0x1p3）仍由词法拒绝，保留原 needle。
# 位型逐位对拍由 trirv_cc_float_parse.py 的端到端 VM 探针覆盖，此处只钉死"仍被响亮拒绝"。
NEG_LIT = [
    ("字面量 %s" % l,
     "int main(void){ int x = %s; return x; }" % l,
     ("0x1p3" if l == "0x1p3" else "floating-point conversion"))
    for l in LITS
]

# 负例公共前缀：g 是已定义的 double 全局；a/b/arr 由 g 同类型初始化（合法），i 是 int。
PRE = ("double g;\n"
       "int main(void){ double a = g, b = g; int i = 1; double arr[2] = {g, g}; int x[2] = {0, 0};"
       " char c = 0; unsigned u = 0; _Bool bo = 0;\n"
       "  struct S { double v; int t; } s; struct S s2;\n"
       "  %s\n"
       "  return 0; }\n")


def pre(stmt):
    return PRE % stmt


CONV = "floating-point conversion"
ARITH = "floating-point arithmetic"
CMP = "floating-point comparison"
TRUTH = "floating-point truth"


def _neg_bin(kind, fmt):
    return [("二元 %s" % op, pre("a %s b;" % op), "%s '%s'" % (kind, op)) for op in fmt]


def _neg_cmp():
    return [("比较 %s" % op, pre("i = (a %s b);" % op), "%s '%s'" % (CMP, op))
            for op in ["<", ">", "<=", ">=", "==", "!="]]


NEG_SEM = [
    # ---- 用户点名的三例 ----
    ("用户例：double a = 1, b = 2; a / b（初始化处先报整→浮隐式转换）",
     "int main(void){ double a = 1, b = 2; a / b; return 0; }", CONV),
    # U2 契约演进：`double a, b; a / b` 等同类型四则已由 F 后端真实发射，从负例转出；
    # 对应端到端逐位对拍由 trirv_cc_float_arith.py 承担。这里只保留仍属 U3/U4 的用法。
    ("用户例：(double)1 / 2（显式强转）", "int main(void){ return (int)((double)1 / 2 * 10); }", CONV),
    ("(double)1 单独强转", "int main(void){ double a; a = (double)1; return 0; }", CONV),
    ("(int)d 浮→整强转", "double g;\nint main(void){ return (int)g; }", CONV),
] + _neg_bin(ARITH, ["%"]) + [   # U2：+ - * / 同类型四则已解封，仅 % 仍拦
    ("混合 int：a + i", pre("a + i;"), ARITH + " '+'"),
    ("混合 int（浮点在右）：i * a", pre("i * a;"), ARITH + " '*'"),
    ("复合赋值 +=", pre("a += b;"), ARITH + " '+='"),
    ("复合赋值 -=", pre("a -= i;"), ARITH + " '-='"),
    ("复合赋值 *=", pre("a *= 2;"), ARITH + " '*='"),
    ("复合赋值 /=", pre("a /= b;"), ARITH + " '/='"),
    ("复合赋值 %=", pre("a %= 3;"), ARITH + " '%='"),
    ("后缀 ++", pre("a++;"), ARITH + " '++'"),
    ("后缀 --", pre("b--;"), ARITH + " '--'"),
    ("前缀 ++", pre("++a;"), ARITH + " '++'"),
    ("前缀 --", pre("--b;"), ARITH + " '--'"),
    ("一元负号", pre("-a;"), "floating-point negation"),
    ("一元负号赋给 int", pre("i = -a;"), "floating-point negation"),
    ("一元 ~", pre("~a;"), "floating-point operation"),
] + _neg_cmp() + [
    ("比较：与 int（浮点在右）", pre("i = (0 == a);"), CMP + " '=='"),
    ("真值：if", pre("if (a) i = 2;"), TRUTH),
    ("真值：while", pre("while (a) break;"), TRUTH),
    ("真值：for", pre("for (; a; ) break;"), TRUTH),
    ("真值：do-while", pre("do { break; } while (a);"), TRUTH),
    ("真值：三目条件", pre("i = a ? 1 : 2;"), TRUTH),
    ("真值：!", pre("i = !a;"), TRUTH),
    ("真值：&&", pre("i = (a && i);"), TRUTH),
    ("真值：||", pre("i = (i || a);"), TRUTH),
    ("真值：switch", pre("switch (a) { case 1: break; }"), TRUTH),
    ("真值：数组下标", pre("i = x[a];"), TRUTH),
    # ---- 转换：显式 ----
    ("强转 (double)i", pre("a = (double)i;"), CONV),
    ("强转 (long)a", pre("i = (long)a;"), CONV),
    ("强转 (char)a", pre("c = (char)a;"), CONV),
    ("强转 (unsigned)a", pre("u = (unsigned)a;"), CONV),
    ("强转 (_Bool)a", pre("bo = (_Bool)a;"), CONV),
    ("强转 (float)i", pre("a = (float)i;"), CONV),
    ("强转 (long double)i", pre("a = (long double)i;"), CONV),
    ("强转 浮点→指针", pre("i = (int)(void *)a;"), CONV),
    ("强转 指针→浮点", pre("a = (double)&g;"), CONV),
    # ---- 转换：隐式（初始化 / 赋值 / 成员 / 聚合初始化 / 三目 / 复合字面量）----
    ("隐式 double d = 1", pre("double d = 1;"), CONV),
    ("隐式 double d = i", pre("double d = i;"), CONV),
    ("隐式 float f = 1", pre("float f = 1;"), CONV),
    ("隐式 long double ld = i", pre("long double ld = i;"), CONV),
    ("隐式 i = a", pre("i = a;"), CONV),
    ("隐式 char = a", pre("c = a;"), CONV),
    ("隐式 unsigned = a", pre("u = a;"), CONV),
    ("隐式 _Bool = a", pre("bo = a;"), CONV),
    ("隐式 a = 字符常量", pre("a = 'c';"), CONV),
    ("隐式 数组元素 arr[0] = 1", pre("arr[0] = 1;"), CONV),
    ("隐式 数组元素 x[0] = a", pre("x[0] = a;"), CONV),
    ("隐式 成员 s.v = 1", pre("s.v = 1;"), CONV),
    ("隐式 成员 s.t = a", pre("s.t = a;"), CONV),
    ("隐式 结构体初始化 {1, 2}（double 成员收 int）",
     "struct S { double v; int t; };\nint main(void){ struct S s = {1, 2}; return s.t; }", CONV),
    ("隐式 数组初始化 {1, 2}", "int main(void){ double a[2] = {1, 2}; return 0; }", CONV),
    ("隐式 复合字面量 (double){i}", pre("a = (double){i};"), CONV),
    ("隐式 复合字面量 (double){1}", pre("a = (double){1};"), CONV),
    ("隐式 三目两臂不合 a : 1", pre("a = i ? a : 1;"), CONV),
    ("隐式 三目两臂不合 1 : a", pre("a = i ? 1 : a;"), CONV),
    # ---- 转换：调用实参与返回 ----
    ("实参：原型 double f(double) 收 int", "double f(double);\nint main(void){ f(1); return 0; }\ndouble f(double x){ return x; }", CONV),
    ("实参：原型 int f(int) 收 double", "int f(int);\ndouble g;\nint main(void){ f(g); return 0; }\nint f(int x){ return x; }", CONV),
    ("实参：定义在前、无原型，double 形参收 int", "double f(double x){ return x; }\nint main(void){ int i = 1; f(i); return 0; }", CONV),
    ("返回：double 函数 return 1", "double r(void){ return 1; }\nint main(void){ return 0; }", CONV),
    ("返回：int 函数 return double", "double g;\nint r(void){ return g; }\nint main(void){ return 0; }", CONV),
    # ---- 经函数指针：签名不进类型系统，浮点实参一律拒绝 ----
    ("函数指针调用传 double",
     "double id(double);\ndouble (*fp)(double);\nint main(void){ double a; fp = id; fp(a); return 0; }\n"
     "double id(double x){ return x; }", "floating-point argument"),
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


def run_pos(cc, d, src, want, i):
    rc, err, produced, trv = compile_c(cc, d, "fg_p%d" % i, src)
    if rc != 0 or not produced:
        return "编译失败 rc=%d %s" % (rc, err.strip().split("\n")[0][:160])
    got = run_vm(trv)
    return None if got == want else "VM exit=%r want=%d" % (got, want)


def run_neg(cc, d, src, needle, i):
    rc, err, produced, _ = compile_c(cc, d, "fg_n%d" % i, src)
    if rc == 0:
        return "编译通过（rc=0）——本该响亮报错"
    miss = [x for x in (MARK, needle, "error:") if x not in err]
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
        src, n = re.subn(pat, rep, src, flags=re.S)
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
    pos = POS_INT + POS_CARRIER + POS_CX

    # ---- A 正例 ----
    for i, (tag, src, want) in enumerate(pos):
        why = run_pos(cc, d, src, want, i)
        check("A 正例 %s" % tag, why is None, why)
    # guest libc 浮点接口单元原生编出 .trvo：形参记录里就是 double（不是载体副本的 long long）
    for i, unit in enumerate(LIBC_UNITS):
        up = os.path.join(MUSL_TRI, unit)
        out = os.path.join(d, "fg_unit%d.trvo" % i)
        if os.path.exists(out):
            os.remove(out)
        r = subprocess.run([cc, os.path.relpath(up, ROOT), os.path.relpath(out, ROOT)], cwd=ROOT,
                           capture_output=True, text=True, timeout=180)
        text = open(out, errors="replace").read() if os.path.exists(out) else ""
        params = [ln for ln in text.splitlines() if ln.startswith("PARAM ") and ln.endswith(" double")]
        check("A guest libc 浮点接口单元原生编出 .trvo：%s（rc=%d，double 形参记录 %d 条）" % (unit, r.returncode, len(params)),
              r.returncode == 0 and len(params) >= 1, r.stderr.strip().split("\n")[0][:160])

    # ---- B 负例 ----
    for i, (tag, src, needle) in enumerate(NEG_LIT):
        why = run_neg(cc, d, src, needle, i)
        check("B 负例·浮点字面量 %s" % tag, why is None, why)
    for i, (tag, src, needle) in enumerate(NEG_SEM):
        why = run_neg(cc, d, src, needle, 100 + i)
        check("B 负例·语义 %s" % tag, why is None, why)

    # ---- C 宿主对照：被拦下的程序在宿主上的真实答案 ----
    host_cases = [
        ("double a = 1, b = 2; a / b", "int main(void){ double a = 1, b = 2; return (int)(a / b * 10); }", 5),
        ("(double)1 / 2", "int main(void){ return (int)((double)1 / 2 * 10); }", 5),
        ("double a = 7, b = 2; a / b", "int main(void){ double a = 7, b = 2; return (int)(a / b * 10); }", 35),
        ("-(double)3 / 2", "int main(void){ return (int)(-(double)3 / 2 * 10); }", -15),
    ]
    for i, (tag, src, want) in enumerate(host_cases):
        cf = os.path.join(d, "fg_host%d.c" % i)
        exe = os.path.join(d, "fg_host%d" % i)
        with open(cf, "w") as f:
            f.write(src)
        r = subprocess.run([HOSTCC, "-std=c11", "-o", exe, cf], capture_output=True, text=True, timeout=120)
        got = subprocess.run([exe], capture_output=True, text=True, timeout=30).returncode if r.returncode == 0 else None
        check("C 宿主 %s → exit %d" % (tag, want & 0xFF), got == (want & 0xFF), "got=%r" % got)

    # ---- D 能红自证 ----
    # D1 关掉语义检查（字面量拦截保留）：负例泄漏，用户两例重新「编得过 + 静默 exit 0」。
    m1 = build_mutant(d, "nosem", [
        (r'(static void float_guard\(int line, const char \*kind, const char \*name, int namelen, const char \*extra\)\{)',
         r'\1 if(strcmp(kind,"literal")) return;'),
    ])
    if m1:
        leaked = [tag for i, (tag, src, needle) in enumerate(NEG_SEM)
                  if compile_c(m1, d, "fg_m1_%d" % i, src)[0] == 0]
        check("D1 能红：关掉语义检查后语义负例全部被放行（共 %d 个，实际 %d）" % (len(NEG_SEM), len(leaked)),
              len(leaked) == len(NEG_SEM), [t for t, _, _ in NEG_SEM if t not in leaked][:6])
        # U1-1 契约演进：十进制字面量已解封，其拦截点迁移到语义层（kind=conversion），
        #   变异关掉语义检查后十进制 10 项应当泄漏（编过），印证它们确实走语义层；
        #   hex 浮点（0x1p3）仍在词法层（kind=literal），变异不碰，须仍被拒。
        hex_neg = [l for l in LITS if l.startswith("0x")]
        dec_neg = [l for l in LITS if not l.startswith("0x")]
        hex_still = [l for l in hex_neg
                     if run_neg(m1, d, "int main(void){ int x = %s; return x; }" % l,
                                "0x1p3", 200 + LITS.index(l)) is None]
        dec_leaked = [l for l in dec_neg
                      if compile_c(m1, d, "fg_m1_lit%d" % LITS.index(l),
                                   "int main(void){ int x = %s; return x; }" % l)[0] == 0]
        check("D1 能红：hex 词法拦截仍在（变异体上 %d/%d 仍被拒）"
              % (len(hex_still), len(hex_neg)), len(hex_still) == len(hex_neg), hex_neg)
        check("D1 能红：十进制字面量拦截已迁语义层，关掉后 %d/%d 泄漏（印证契约迁移）"
              % (len(dec_leaked), len(dec_neg)), len(dec_leaked) == len(dec_neg),
              [l for l in dec_neg if l not in dec_leaked][:6])
        # U2 契约演进：同类型 a / b 已合法，第三载体换成仍属 U4 的比较运算。
        # 源码显式写出而非按 NEG_SEM 下标取——负例表移动后下标会漂移（本次已踩）。
        for j, (tag, src, wvm) in enumerate([
                ("double a = 1, b = 2; a / b",
                 "int main(void){ double a = 1, b = 2; a / b; return 0; }", 0),
                ("(double)1 / 2 * 10",
                 "int main(void){ return (int)((double)1 / 2 * 10); }", 0),
                ("比较 a < b（U4 仍拦）",
                 "double g;\nint main(void){ double a = g, b = g; if (a < b) return 1; return 0; }", 0)]):
            rc, _, prod, trv = compile_c(m1, d, "fg_m1_user%d" % j, src)
            v = run_vm(trv) if prod else None
            check("D1 能红：关掉后 `%s` 重新编得过，VM exit %d%s" % (tag, wvm,
                  "（静默算错，宿主 5）" if j < 2 else "（比较退化为整数语义）"),
                  rc == 0 and v == wvm, "rc=%r vm=%r" % (rc, v))
        # 关掉后载体正例仍通过（语义检查不是载体搬运的必要条件）
        okc = sum(1 for i, (tag, src, want) in enumerate(POS_CARRIER)
                  if run_pos(m1, d, src, want, i) is None)
        check("D1 载体正例在变异体上照常通过 %d/%d" % (okc, len(POS_CARRIER)), okc == len(POS_CARRIER))

    # D2 拆掉 parse_type 的 _Complex 后缀豁免：`double _Complex` / `float _Complex` 拼写的正例必红
    # （M2-3b C1 起说明符按构造给类型：这一支是 `if(accept("_Complex")) t=complex_type(); else t=type_basic(…)`）
    m2 = build_mutant(d, "nocx", [
        (r'if\(accept\("_Complex"\)\) t=complex_type\(\);(\s+)else t=type_basic\(CX\.types,!strcmp\(kw,"double"\)\?TY_DOUBLE:TY_FLOAT\);',
         r'if(0) t=complex_type();\1else t=type_basic(CX.types,!strcmp(kw,"double")?TY_DOUBLE:TY_FLOAT);'),
    ])
    if m2:
        red = [tag for i, (tag, src, want) in enumerate(POS_CX) if run_pos(m2, d, src, want, i) is not None]
        check("D2 能红：拆掉 _Complex 豁免后复数正例转红（后缀拼写，实际 %d）" % len(red), len(red) >= 2, red)

    # D3 拆掉语义检查里的 P5 分量豁免：对分量做整数语义运算的复数正例必红
    m3 = build_mutant(d, "nocxpart", [
        (r'f=is_cx_part\(n\);', r'f=0;'),
    ])
    if m3:
        red = [tag for i, (tag, src, want) in enumerate(POS_CX) if run_pos(m3, d, src, want, i) is not None]
        check("D3 能红：拆掉 P5 分量豁免后复数正例转红（实际 %d）" % len(red), len(red) >= 8, red)

    # D4 标记齐全：编译器里每个拦截点（float_guard 调用）与放行分支附近都带 TRV-TEMP-FLOAT-GUARD；
    #    guest libc 的浮点接口单元（代码段出现 double 的）逐个文件带标记。
    with open(CCSRC) as f:
        lines = f.read().split("\n")
    sites = [i for i, l in enumerate(lines) if "float_guard(" in l]
    unmarked = [i + 1 for i in sites if not any(MARK in lines[j] for j in range(max(0, i - 12), i + 1))]
    # 放行分支（M2-3b C1 起按构造给类型）：独立的 double / float 那一支，与 long double 那一支
    allow = [i for i, l in enumerate(lines)
             if 'else t=type_basic(CX.types,!strcmp(kw,"double")?TY_DOUBLE:TY_FLOAT);' in l
             or 'else t=type_basic(CX.types,TY_LDOUBLE);' in l]
    allow_unmarked = [i + 1 for i in allow if not any(MARK in lines[j] for j in range(max(0, i - 4), i + 2))]
    # 语义层三个调用点：float_conv（转换）/ float_on（算术、比较、真值…）/ fsem_call（经函数指针的浮点实参）
    # U1-1 契约演进：十进制字面量两处解封，词法层只剩 hex 一处 guard；原题「定义1+字面量2+语义3=6」
    #   变为「定义1+hex字面量1+语义3=5」。语义调用点 3 处（conv/on/arg）仍全在。
    check("D4 拦截点标记齐全：float_guard 出现 %d 处（定义 1 + hex 字面量 1 + 语义调用 3），逐处带 %s" % (len(sites), MARK),
          len(sites) == 5 and not unmarked, "当前 %d 处；未标记行 %r" % (len(sites), unmarked))
    check("D4 放行分支带标记：parse_type 的 double/float 与 long double 两处（共 %d 处）" % len(allow),
          len(allow) == 2 and not allow_unmarked, "未标记行 %r" % allow_unmarked)
    float_units = []
    for fn in sorted(os.listdir(MUSL_TRI)):
        if not fn.endswith(".c"):
            continue
        text = open(os.path.join(MUSL_TRI, fn), errors="replace").read()
        code = _bootstrap._blank_noncode(text) if hasattr(_bootstrap, "_blank_noncode") else text
        if re.search(r"\b(double|float)\b", code):
            float_units.append(fn)
    check("D4 浮点接口单元识别：musl_tri 里代码段含 double/float 的单元 = %r" % float_units,
          sorted(float_units) == sorted(LIBC_UNITS), float_units)
    nomark = [fn for fn in float_units if MARK not in open(os.path.join(MUSL_TRI, fn), errors="replace").read()]
    check("D4 浮点接口单元逐个带 %s（%d 个文件）" % (MARK, len(float_units)), float_units and not nomark, nomark)

    # 末行用 runner 的 SUMMARY_PATS 优先格式（N/N 通过）：本套件输出里天然有 `(double)1 / 2` 这样的文本，
    # 落到兜底的「从末尾找 N/N」会被抓成 1/2。
    print("临时浮点拦截契约（TRV-TEMP-FLOAT-GUARD，语义层）：%d/%d 通过" % (G.n - G.bad, G.n))
    return 0 if G.bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
