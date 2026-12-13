#!/usr/bin/env python3
"""B4-e 契约锁：fsem 与 float_guard 的暂时拦截清零（M3.5 执行表 ⑤ E1）。

对账页见 docs/B4E-CONTRACT.md。两组：

  T 暂时清单（本次修复目标）：当前编译器红（拒绝或静默错值），修后必须编译、
    在 VM 上运行，stdout 与宿主同源程序逐字节相同。期望值由宿主现跑给出，
    不手写数字（浮点宿主 binary64 与 guest TF45 在截断到 int 的用例上口径一致；
    用例只取小整数/整数化读数）。
  R 保留项：必须拒绝、诊断带标记（聚合体复合赋值用其专用诊断）且不产出。
    host_ok=True 的类别是实现边界（宿主合法），False 是 C 约束（宿主也拒绝）——
    这条区分保证「永久拒绝」不被误当成语言能力口径。

用法：python3 tests/trirv_cc_b4e_contract.py [--red]
--red 在修复落地后加：逐项撤掉放行/转换判据，T 组必须真红。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
CCSRC = os.path.join(ROOT, "cc/trirv_cc.c")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
STDIO_C = os.path.join(ROOT, "libc-musl/musl_tri/stdio_tri/tri_stdio.c")
STDIO_SRC = open(STDIO_C).read()
MARK = "TRV-TEMP-FLOAT-GUARD"
PRELUDE = """int openat(int dirfd, char *pathname, int flags, int mode);
int close(int fd);
int brk(void *addr);
int write(int fd, char *buf, int n);
"""

# T 组：当前暂时拦截 / 静默错值；修后编译运行且与宿主 stdout 相同。
CASES_T = [
    # ---- DEF-FNEG-CONTEXT-01：一元负的浮点性 ----
    ("T01 x=-a 赋值",
     "int main(void){ double a=3.9, x; x = -a;"
     " printf(\"%d\\n\", (int)(x*10.0)); return 0; }"),
    ("T02 b+(-a)",
     "int main(void){ double a=3.9, b=7.0, c; c = b + (-a);"
     " printf(\"%d\\n\", (int)(c*10.0)); return 0; }"),
    ("T03 b*(-a)",
     "int main(void){ double a=3.9, b=7.0, c; c = b * (-a);"
     " printf(\"%d\\n\", (int)c); return 0; }"),
    ("T04 return -a",
     "double f(void){ double a=3.9; return -a; }"
     " int main(void){ printf(\"%d\\n\", (int)(f()*10.0)); return 0; }"),
    ("T05 i=-a 回归",
     "int main(void){ double a=3.9; int i; i = -a;"
     " printf(\"%d\\n\", i); return 0; }"),
    # ---- 返回值整浮转换 ----
    ("T06 return 1 给 double",
     "double f(void){ return 1; }"
     " int main(void){ printf(\"%d\\n\", (int)(f()*10.0)); return 0; }"),
    ("T07 return g 给 int",
     "double g = 3.9; int f(void){ return g; }"
     " int main(void){ printf(\"%d\\n\", f()); return 0; }"),
    # ---- 实参整浮转换 ----
    ("T08 f(65) 实参 i2f",
     "double f(double x){ return x; }"
     " int main(void){ printf(\"%d\\n\", (int)f(65)); return 0; }"),
    ("T09 f(g) 实参 f2i",
     "int f(int x){ return x; } double g = 3.9;"
     " int main(void){ printf(\"%d\\n\", f(g)); return 0; }"),
    # ---- 混合 && / ||（含 -0.0 每侧真值）----
    ("T10 a&&i",
     "int main(void){ double a=1.5; int i=1;"
     " printf(\"%d\\n\", a && i); return 0; }"),
    ("T10b -0.0&&1",
     "int main(void){ double z=-0.0;"
     " printf(\"%d\\n\", z && 1); return 0; }"),
    ("T11 i||a",
     "int main(void){ double a=0.0; int i=1;"
     " printf(\"%d\\n\", i || a); return 0; }"),
    ("T11b -0.0||0",
     "int main(void){ double z=-0.0;"
     " printf(\"%d\\n\", z || 0); return 0; }"),
    ("T12 指针&&浮点",
     "double g; int main(void){ double *p=&g; double a=1.5;"
     " printf(\"%d\\n\", p && a); return 0; }"),
    ("T13 数组&&浮点",
     "double g; int main(void){ double arr[2]; double a=1.5;"
     " printf(\"%d\\n\", arr && a); return 0; }"),
    # ---- 三目混合臂 ----
    ("T14 c?a:1 真臂",
     "int main(void){ double a=3.9; int c=1;"
     " printf(\"%d\\n\", (int)(c ? a : 1)); return 0; }"),
    ("T15 c?a:1 假臂",
     "int main(void){ double a=3.9; int c=0;"
     " printf(\"%d\\n\", (int)(c ? a : 1)); return 0; }"),
    ("T16 c?1:a 真臂",
     "int main(void){ double a=3.9; int c=1;"
     " printf(\"%d\\n\", (int)(c ? 1 : a)); return 0; }"),
    ("T17 c?1:a 假臂",
     "int main(void){ double a=3.9; int c=0;"
     " printf(\"%d\\n\", (int)(c ? 1 : a)); return 0; }"),
    # ---- 已知签名的函数指针 ----
    ("T18 fp(a) 同型",
     "double id(double x){ return x; } int main(void){"
     " double (*fp)(double) = id; double a=3.9;"
     " printf(\"%d\\n\", (int)(fp(a)*10.0)); return 0; }"),
    ("T19 fp(65) i2f（当前静默错传）",
     "double id(double x){ return x; } int main(void){"
     " double (*fp)(double) = id;"
     " printf(\"%d\\n\", (int)fp(65)); return 0; }"),
    # ---- return f() 的 A0_DIRECT 让路 ----
    ("T20 double h(){ return f(); }（f 返 int）",
     "int f(void){ return 65; } double h(void){ return f(); }"
     " int main(void){ printf(\"%d\\n\", (int)h()); return 0; }"),
    ("T21 嵌套实参转换",
     "double f(double x){ return x; }"
     " int main(void){ printf(\"%d\\n\", (int)f(f(65))); return 0; }"),
]

# R 组：保留项。host_ok=False 是 C 约束（宿主编译必须同样拒绝）；
# host_ok=True 是实现边界（宿主合法，本编译器诚实拒绝）。
CASES_R = [
    ("R01 浮点 %", "double g; int main(void){ double a=g,b=g; a = a % b; return 0; }",
     "arithmetic '%'", False),
    ("R02 浮点 %=", "double g; int main(void){ double a=g; a %= 3; return 0; }",
     "arithmetic '%='", False),
    ("R03 浮点 ~", "double g; int main(void){ double a=g; ~a; return 0; }",
     "operation '~'", False),
    ("R04 switch(浮点)", "double g; int main(void){ double a=g; switch(a){ case 1: break; } return 0; }",
     "truth 'switch'", False),
    ("R05 浮点下标", "double g; int main(void){ double a=g; int x[2]; return x[a]; }",
     "truth 'array subscript'", False),
    ("R06 指针→浮点强转", "double g; int main(void){ double a; a = (double)&g; return 0; }",
     "conversion", False),
    ("R07 浮点→指针强转", "double g; int main(void){ double a=g; int i; i=(int)(void*)a; return i; }",
     "conversion", False),
    ("R08 聚合体复合赋值", "double g; int main(void){ struct S{double v;} s; s /= 2.0; return 0; }",
     "compound assignment", False),
    ("R09 复数→实数转换", "_Complex double c = {1,2}; int main(void){ double x = c; return (int)x; }",
     "conversion", True),
    ("R10 十六进制浮点字面量", "int main(void){ double a = 0x1p3; return (int)a; }",
     "0x1p3", True),
]

PASS = 0
FAIL = 0


def emit(tag, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-52s %s" % (tag, detail[:260]))


def guest_run(cc, src, tag, d):
    cf = os.path.join(d, tag + ".c")
    trv = os.path.join(d, tag + ".trv")
    if os.path.exists(trv):
        os.remove(trv)
    with open(cf, "w") as f:
        f.write(PRELUDE + "\n" + STDIO_SRC + "\n" + src + "\n")
    c = subprocess.run([cc, "-I", "cpp/c/port", os.path.relpath(cf, ROOT), os.path.relpath(trv, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    if c.returncode != 0 or not os.path.exists(trv):
        return ("reject", (c.stderr or "").strip())
    v = subprocess.run([VM, os.path.relpath(trv, ROOT)], cwd=ROOT, capture_output=True, text=True, timeout=60)
    out = "\n".join(ln.strip() for ln in (v.stdout or "").strip().splitlines() if ln.strip())
    return ("ok", out)


def host_run(src, tag, d):
    cf = os.path.join(d, tag + ".c")
    exe = os.path.join(d, tag + ".host")
    with open(cf, "w") as f:
        f.write("#include <stdio.h>\n" + src + "\n")
    c = subprocess.run([HOSTCC, "-std=c11", "-O0", "-o", exe, cf],
                       capture_output=True, text=True, timeout=120)
    if c.returncode != 0:
        return ("reject", (c.stderr or "").strip())
    v = subprocess.run([exe], capture_output=True, text=True, timeout=30)
    out = "\n".join(ln.strip() for ln in (v.stdout or "").strip().splitlines() if ln.strip())
    return ("ok", out)


def run_t(cc, d):
    for i, (tag, src) in enumerate(CASES_T):
        hs, hout = host_run(src, "b4e_h%d" % i, d)
        gs, gout = guest_run(cc, src, "b4e_t%d" % i, d)
        if hs != "ok":
            emit(tag + " 宿主基准", False, "宿主编译失败：" + hout[:160])
            continue
        emit(tag + " = 宿主 %r" % hout, gs == "ok" and gout == hout,
             "guest=%s %r" % (gs, str(gout)[:120]))


def run_r(cc, d):
    for i, (tag, src, needle, host_ok) in enumerate(CASES_R):
        gs, gmsg = guest_run(cc, src, "b4e_r%d" % i, d)
        ok = (gs == "reject" and needle in gmsg
              and (MARK in gmsg or needle == "compound assignment"))
        emit(tag + " 拒绝且带诊断", ok, "guest=%s %r" % (gs, str(gmsg)[:180]))
        hs, hmsg = host_run(src, "b4e_rh%d" % i, d)
        emit(tag + " 宿主类别（%s）" % ("合法" if host_ok else "约束违规"),
             (hs == "ok") == host_ok, "host=%s %r" % (hs, str(hmsg).splitlines()[0][:160] if hmsg else ""))


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    if "--red" in sys.argv:
        print("--red 需要修复落地后再启用变异组（锚点随源码确定）")
        return 2
    run_t(cc, d)
    run_r(cc, d)
    print("RESULT %d PASS / %d FAIL" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
