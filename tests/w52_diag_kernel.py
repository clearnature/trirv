#!/usr/bin/env python3
"""W5.2-5 / B5 锁（2026-12-25）：统一诊断内核 + cpp_lexer getenv 上移 driver。

S 结构：cc/diag_kernel.h 提供 DiagState / 级别 / 类别码 / diag_init / diag_emit(v) /
  diag_limit_hit；cc/cc.c 的 CompileCtx 使用 DiagState，cx_errorf 走共享 emit/limit，
  旧 CX.err_* 字段撤除；cpp_lexer.c 不再直接 getenv("TRV_DIAG_COL")，改
  lex_diag_col + cpp_lex_set_col；cpp_parser.c（parse_err/P_expect）与
  cpp_sema_build.c（sema_error）走 diag_emit；tricpp.c driver 读 env 并传入 setter。
B 行为：内核状态驱动（首错计数/级联抑制/上限判定/NULL 状态仅输出不计数/默认文本）；
  tricpp selftest-lex 默认 `[LexError] L3:` 与 TRV_DIAG_COL=1 `[LexError] L3:15:`
  （driver 传入列开关，默认文案不变）。
R 变异：删 cc.c diag_emitv / 改坏 cpp_lexer setter / 删 tricpp setter 调用 /
  改坏 diag_emit 级联判断，必须被结构判据报出。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_cport

ROOT = _bootstrap._R
HDR = os.path.join(ROOT, "cc", "diag_kernel.h")
CC = os.path.join(ROOT, "cc", "cc.c")
LEX = os.path.join(ROOT, "cpp", "c", "cpp_lexer.c")
LEXH = os.path.join(ROOT, "cpp", "c", "cpp_lexer.h")
PAR = os.path.join(ROOT, "cpp", "c", "cpp_parser.c")
SEM = os.path.join(ROOT, "cpp", "c", "cpp_sema_build.c")
DRV = os.path.join(ROOT, "cpp", "c", "tricpp.c")
CTX_H = os.path.join(ROOT, "cc", "ctx.h")
CTX_C = os.path.join(ROOT, "cc", "ctx.c")

DRIVER = r'''#include "diag_kernel.h"
#include <stdio.h>

int main(void) {
    DiagState d;
    int a, b, c, l1, l2, n;
    diag_init(&d, 2);
    a = diag_emit(&d, DIAG_SEVERITY_ERROR, DIAG_CODE_PARSE, "first\n");
    b = diag_emit(&d, DIAG_SEVERITY_ERROR, DIAG_CODE_PARSE, "second\n");
    l1 = diag_limit_hit(&d);
    d.bad = 0;
    c = diag_emit(&d, DIAG_SEVERITY_ERROR, DIAG_CODE_SEMA, "third\n");
    l2 = diag_limit_hit(&d);
    n = diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_LEX, "fourth\n");
    printf("%d %d %d %d %d %d %d\n", a, b, c, l1, l2, d.count, n);
    return 0;
}
'''


def source_problems(hdr, cc, lex, lexh, par, sem, drv):
    bad = []
    for needle, why in (
        ("} DiagState;", "共享头缺 DiagState"),
        ("static void diag_init(DiagState *d, int limit)", "共享头缺 diag_init"),
        ("static int diag_emitv(DiagState *d, int severity, int code, const char *fmt, va_list ap)",
         "共享头缺 diag_emitv"),
        ("static int diag_emit(DiagState *d, int severity, int code, const char *fmt, ...)",
         "共享头缺 diag_emit"),
        ("static int diag_limit_hit(const DiagState *d)", "共享头缺 diag_limit_hit"),
        ("if (d != NULL && d->bad != 0) {", "diag_emit 缺级联抑制判断"),
        ("DIAG_CAP_DEFAULT = 20", "共享头缺错误上限常量 20"),
    ):
        if needle not in hdr:
            bad.append(why)
    for needle, why in (
        ('#include "diag_kernel.h"', "cc.c 未 include 诊断内核"),
        ("DiagState diag;", "CompileCtx 未使用 DiagState"),
        ("diag_init(&CX.diag,DIAG_CAP_DEFAULT)", "cx_init 未初始化 DiagState"),
        ("diag_emitv(&CX.diag, DIAG_SEVERITY_ERROR, DIAG_CODE_GENERIC, fmt, ap)", "cx_errorf 未走共享输出"),
        ("diag_limit_hit(&CX.diag)", "cx_errorf 未走共享上限判定"),
    ):
        if needle not in cc:
            bad.append(why)
    for old in ("CX.err_cnt", "CX.err_cap", "CX.err_bad"):
        if old in cc:
            bad.append("cc.c 仍保留旧字段 " + old)
    for needle, why in (
        ("#include \"diag_kernel.h\"", "cpp_lexer.c 未 include 诊断内核"),
        ("static int lex_diag_col;", "缺 lex_diag_col 驱动标志"),
        ("void cpp_lex_set_col(int on)", "缺 cpp_lex_set_col 接口"),
        ('diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_LEX, "[LexError] L%d: %s\\n", line, what);',
         "默认 lex_error 文本/共享输出缺失"),
        ('diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_LEX, "[LexError] L%d:%d: %s\\n", line, col, what);',
         "列模式 lex_error 文本/共享输出缺失"),
    ):
        if needle not in lex:
            bad.append(why)
    if 'getenv("TRV_DIAG_COL")' in lex:
        bad.append("cpp_lexer.c 仍直接 getenv")
    if "void cpp_lex_set_col(int on);" not in lexh:
        bad.append("cpp_lexer.h 缺 setter 原型")
    if "#include \"diag_kernel.h\"" not in par or "DIAG_CODE_PARSE" not in par:
        bad.append("cpp_parser.c 未走共享诊断")
    if "DIAG_CODE_SEMA" not in sem or "#include \"diag_kernel.h\"" not in sem:
        bad.append("cpp_sema_build.c 未走共享诊断")
    if 'getenv("TRV_DIAG_COL")' not in drv or "cpp_lex_set_col(" not in drv:
        bad.append("tricpp.c driver 未读取 env 并传入 cpp_lex_set_col")
    return bad


def compile_driver(d, tag, inc):
    drv = os.path.join(d, tag + ".c")
    exe = os.path.join(d, tag)
    with open(drv, "w", encoding="utf-8") as fp:
        fp.write(DRIVER)
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", inc, drv, "-o", exe],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    return exe, r


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS " + tag)
        else:
            bad += 1
            print("FAIL " + tag + (("  " + str(detail)[-400:]) if detail else ""))

    hdr = open(HDR, encoding="utf-8").read()
    # SPLIT-CC ctx 前置片：CompileCtx/cx_errorf 在 cc/ctx.{h,c}；cc 锚点按模块清单拼接
    cc = "\n".join(open(p, encoding="utf-8").read() for p in (CC, CTX_H, CTX_C,
                                                             os.path.join(ROOT, "cc", "driver", "be_runtime.c"),
                                                             os.path.join(ROOT, "cc", "driver", "cc_driver.c")) if os.path.isfile(p))
    lex = open(LEX, encoding="utf-8").read()
    lexh = open(LEXH, encoding="utf-8").read()
    par = open(PAR, encoding="utf-8").read()
    sem = open(SEM, encoding="utf-8").read()
    drv = open(DRV, encoding="utf-8").read()
    sp = source_problems(hdr, cc, lex, lexh, par, sem, drv)
    check("S 共享诊断内核与 C/C++ 接入锚完整、旧 CX.err_* 与词法 getenv 撤除", not sp, "; ".join(sp))

    d = os.path.dirname(_bootstrap.scratch("w52_diag_kernel_dir", "x"))
    exe, r = compile_driver(d, "diag_ok", os.path.join(ROOT, "cc"))
    run = subprocess.run([exe], capture_output=True, text=True, timeout=60) if r.returncode == 0 else None
    check("B 内核状态驱动（计数/级联抑制/上限/NULL 状态/默认输出）",
          r.returncode == 0 and run is not None and run.returncode == 0
          and run.stdout.strip() == "1 0 1 0 1 2 1"
          and run.stderr == "first\nthird\nfourth\n",
          (r.stderr or "") + (run.stdout + "|" + run.stderr if run else ""))

    tricpp = build_cport()
    src = os.path.join(d, "bad.cpp")
    with open(src, "w", encoding="utf-8") as fp:
        fp.write("int main(void)\n{\n    int x = 1 @ 2;\n}\n")
    env = dict(os.environ)
    env.pop("TRV_DIAG_COL", None)
    r0 = subprocess.run([tricpp, "selftest-lex", src], cwd=ROOT, env=env,
                        capture_output=True, text=True, timeout=60)
    env1 = dict(env, TRV_DIAG_COL="1")
    r1 = subprocess.run([tricpp, "selftest-lex", src], cwd=ROOT, env=env1,
                        capture_output=True, text=True, timeout=60)
    check("B tricpp selftest-lex 默认 [LexError] L3 与 TRV_DIAG_COL=1 L3:15（driver 传入开关）",
          r0.returncode == 2 and "[LexError] L3: 非法字符" in r0.stderr
          and r1.returncode == 2 and "[LexError] L3:15: 非法字符" in r1.stderr,
          "default=%r col=%r" % (r0.stderr[-160:], r1.stderr[-160:]))

    if "--red" in sys.argv:
        m1 = cc.replace("diag_emitv(&CX.diag, DIAG_SEVERITY_ERROR, DIAG_CODE_GENERIC, fmt, ap);",
                        "(void)ap;", 1)
        p1 = source_problems(hdr, m1, lex, lexh, par, sem, drv)
        check("R 删 cx_errorf 共享输出调用必被报出", any("cx_errorf" in x for x in p1), p1)
        m2 = lex.replace("void cpp_lex_set_col(int on) {", "void cpp_lex_set_col_off(int on) {", 1)
        p2 = source_problems(hdr, cc, m2, lexh, par, sem, drv)
        check("R 改坏 cpp_lex_set_col 定义必被报出", any("cpp_lex_set_col" in x for x in p2), p2)
        m3 = drv.replace("cpp_lex_set_col(", "cpp_lex_set_col_off(", 1)
        p3 = source_problems(hdr, cc, lex, lexh, par, sem, m3)
        check("R 删 driver setter 调用必被报出", any("driver" in x for x in p3), p3)
        m4 = hdr.replace("if (d != NULL && d->bad != 0) {", "if (d == NULL) {", 1)
        p4 = source_problems(m4, cc, lex, lexh, par, sem, drv)
        check("R 改坏 diag_emit 级联判断必被报出", any("diag_emit" in x for x in p4), p4)

    print("W5.2_DIAG_KERNEL_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
