#!/usr/bin/env python3
"""B4-e 契约锁：fsem 与 float_guard 的暂时拦截清零（M3.5 执行表 ⑤ E1）。

对账页见 docs/B4E-CONTRACT.md。两组：

  T 暂时清单（本次修复目标）：修复前红（拒绝或静默错值），修后必须编译、
    在 VM 上运行，stdout 与宿主同源程序逐字节相同。期望值由宿主现跑给出，
    不手写数字（浮点宿主 binary64 与 guest TF45 在截断到 int 的用例上口径一致；
    用例只取小整数/整数化读数）。基线（`0349cb7` 后的编译器）：21 PASS / 22 FAIL，
    其中 T19 是活的静默错传（已知签名函数指针收整数实参）。
  R 保留项：必须拒绝、诊断带标记（聚合体复合赋值用其专用诊断）且不产出。
    host_ok=True 的类别是实现边界（宿主合法），False 是 C 约束（宿主也拒绝）——
    这条区分保证「永久拒绝」不被误当成语言能力口径。

用法：python3 tests/cc_b4e_contract.py [--red]
--red：结构锚点检查 + 6 个变异（逐项撤掉放行/转换判据），被点名的 T 用例
必须从「与宿主一致」变成拒绝或错值；变异体自身必须构建成功。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc

ROOT = _bootstrap._R
CCSRC = os.path.join(ROOT, "cc/cc.c")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
STDIO_C = os.path.join(ROOT, "libc-musl/musl/stdio/stdio.c")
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
    ("T09 f(g) 实参 f2i（局部变量走快路径）",
     "int f(int x){ return x; }"
     " int main(void){ double g = 3.9; printf(\"%d\\n\", f(g)); return 0; }"),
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
    ("R09 复数→实数转换（M6 第三刀：隐式转换保持诚实拒绝——显式取分量用 __real__）",
     "_Complex double c = {1,2}; int main(void){ double x = c; return (int)x; }",
     "floating-point conversion 'struct __trv_complex -> double' is not supported", True),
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
              and (MARK in gmsg or needle == "compound assignment" or needle == "UNSUPPORTED: _Complex"))
        emit(tag + " 拒绝且带诊断", ok, "guest=%s %r" % (gs, str(gmsg)[:180]))
        hs, hmsg = host_run(src, "b4e_rh%d" % i, d)
        emit(tag + " 宿主类别（%s）" % ("合法" if host_ok else "约束违规"),
             (hs == "ok") == host_ok, "host=%s %r" % (hs, str(hmsg).splitlines()[0][:160] if hmsg else ""))


# --red 变异：每项 (标签, [(旧串, 新串)...], 必须变红的 T 标签前缀)。
# 变异体必须构建成功；被点名的 T 用例必须从「与宿主一致」变成拒绝或错值。
MUTS = [
    ("M1 N_UN 浮点性回退（fsem 恒 0）",
     [("return float_neg_ok;", "return 0;")],
     ["T01", "T02", "T03", "T04"]),
    ("M2 混合逻辑回退（fsem 要求两侧浮点）",
     [("truth_scalar_ok(expr_type_adt(n->l))", "float_truth_ok(NULL,expr_type_adt(n->l),NULL)"),
      ("truth_scalar_ok(expr_type_adt(n->r))", "float_truth_ok(NULL,expr_type_adt(n->r),NULL)")],
     ["T10", "T11", "T12", "T13"]),
    ("M3 返回值转换删除",
     [("r=emit_fcvt_raw(r,type_is_float_t(CG.FUNC_RET_ADT),CG.TDN);", "r=r;")],
     ["T06", "T07", "T20"]),
    ("M4 实参转换删除",
     [("if((ck==H_CONV_TRUTH&&type_is_float_t(at))||ck==H_CONV_I2F||ck==H_CONV_F2I){", "if(0){")],
     ["T08", "T09", "T19", "T21"]),
    ("M5 三目两臂转换删除",
     [("d=emit_fcvt_raw(d,type_is_float_t(trt),d0);", "d=d;")],
     ["T15", "T16"]),
    ("M6 快路径让路删除",
     [("if(c->args[i]->op!=H_LOCAL) fast=0;", "if(0) fast=0;")],
     ["T08", "T09"]),
]

# 结构锚点：放行/转换判据必须在（删除靠变异证明，存在靠这里钉住）。
ANCHORS = [
    ("N_UN 返回 float_neg_ok", "return float_neg_ok;"),
    ("truth_scalar_ok 判据", "static int truth_scalar_ok(Type *t)"),
    ("返回值 FCVT", "r=emit_fcvt_raw(r,type_is_float_t(CG.FUNC_RET_ADT),CG.TDN);"),
    ("实参 FCVT", "r=emit_fcvt_raw(r,type_is_float_t(pa),CG.TDN);"),
    ("三目 FCVT", "d=emit_fcvt_raw(d,type_is_float_t(trt),d0);"),
    ("walker N_RETURN 槽", "n->k==N_RETURN && n->expr && CG.FUNC_RET_ADT"),
    ("walker N_CALL 槽", "n->k==N_CALL && n->cx"),
    ("walker N_IF 槽", "n->k==N_IF && n->then && n->els"),
]


def mutant_builds(tag, repls, d):
    src = _ccsrc.read_unity(CCSRC)
    for old, new in repls:
        n = src.count(old)
        if n < 1:
            return None, "变异锚点未命中：%r" % old[:60]
        src = src.replace(old, new)
    exe = os.path.join(d, "b4e_mut_%s" % re.sub(r"\W", "_", tag)[:20])
    entry = _ccsrc.build_mutated_tree(exe + "_src", src, original=_ccsrc.read_unity(CCSRC), entry=CCSRC)
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", "cpp/c/port_host", "-I", exe + "_src"]
                       + HOST_STDCKDINT_INC + ["-o", exe, entry],
                       cwd=ROOT, capture_output=True, text=True, timeout=300)
    if r.returncode:
        return None, "变异体编译失败（不算红）：" + r.stderr.strip().splitlines()[-1][:160]
    return exe, ""


def mutation_selfcheck(d):
    bad = 0
    for tag, repls, want_red in MUTS:
        exe, why = mutant_builds(tag, repls, d)
        if not exe:
            emit("变异 " + tag, False, why)
            bad += 1
            continue
        red = []
        green = []
        for i, (ctag, src) in enumerate(CASES_T):
            pref = ctag.split()[0]
            if pref not in want_red:
                continue
            hs, hout = host_run(src, "b4e_mh%d" % i, d)
            gs, gout = guest_run(exe, src, "b4e_mt%d" % i, d)
            if hs == "ok" and not (gs == "ok" and gout == hout):
                red.append(pref)
            else:
                green.append(pref)
        emit("变异 %s：%d/%d 真红" % (tag, len(red), len(want_red)),
             len(red) == len(want_red), "未红=%s" % green)
        if len(red) != len(want_red):
            bad += 1
    return bad


def audit_anchors():
    src = _ccsrc.read_unity(CCSRC)
    for tag, anchor in ANCHORS:
        emit("锚点 " + tag, anchor in src, "缺少 %r" % anchor[:60])


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    if "--red" in sys.argv:
        audit_anchors()
        bad = mutation_selfcheck(d)
        print("RESULT %s %d/%d" % ("PASS" if bad == 0 else "FAIL", len(MUTS) - bad, len(MUTS)))
        return 0 if bad == 0 else 1
    run_t(cc, d)
    run_r(cc, d)
    print("RESULT %d PASS / %d FAIL" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
