#!/usr/bin/env python3
"""M3-06b 双轨恒等锁：TRV_HIR_EXPR=0（旧 eval 路径）与 =1（IR 路径）产物逐字节相同。

覆盖：
  C  构造形态：字面量返回函数（int / 无参 / 带参 / 多函数互调）——这些函数真的走 IR 路径；
  R  回归：char/_Bool/聚合体返回等不满足谓词的函数必须回退旧路径，两轨仍相同；
  S  corpus 扫掠：tests/corpus/*.c 两轨编译，接受数与产物字节都必须一致。
"""
import glob
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CASES = [
    ("single_int", "int f(void){ return 7; }\nint main(void){ return f(); }\n"),
    ("zero", "int f(void){ return 0; }\nint main(void){ return f(); }\n"),
    ("multi", "int a(void){ return 1; }\nint b(void){ return 2; }\n"
              "int main(void){ return a()*10 + b(); }\n"),
    ("param_ret", "int f(int x){ return x; }\nint main(void){ return f(5); }\n"),
    ("char_fallback", "char f(void){ return 300; }\nint main(void){ return f(); }\n"),
    ("bool_fallback", "_Bool f(void){ return 5; }\nint main(void){ return f(); }\n"),
    ("global_use", "int g;\nint f(void){ return 3; }\nint main(void){ g = f(); return g; }\n"),
    # M3-06c 算术组：+ - * / % 与嵌套，全字面量（含乘法两侧都是字面量）
    ("arith_add", "int f(void){ return 1+2; }\nint main(void){ return f(); }\n"),
    ("arith_sub", "int f(void){ return 10-3; }\nint main(void){ return f(); }\n"),
    ("arith_mul", "int f(void){ return 6*7; }\nint main(void){ return f(); }\n"),
    ("arith_div", "int f(void){ return 100/7; }\nint main(void){ return f(); }\n"),
    ("arith_mod", "int f(void){ return 100%7; }\nint main(void){ return f(); }\n"),
    ("arith_nest", "int f(void){ return 1+2*3; }\nint main(void){ return f(); }\n"),
    ("arith_deep", "int f(void){ return (10-3)*(2+2); }\nint main(void){ return f(); }\n"),
    ("arith_mul_var_fallback", "int x=3;\nint f(void){ return x*4; }\nint main(void){ return f(); }\n"),
    # M3-06c 比较与一元组
    ("cmp_lt", "int f(void){ return 1<2; }\nint main(void){ return f(); }\n"),
    ("cmp_le", "int f(void){ return 2<=2; }\nint main(void){ return f(); }\n"),
    ("cmp_gt", "int f(void){ return 1>2; }\nint main(void){ return f(); }\n"),
    ("cmp_ge", "int f(void){ return 2>=2; }\nint main(void){ return f(); }\n"),
    ("cmp_eq", "int f(void){ return 3==3; }\nint main(void){ return f(); }\n"),
    ("cmp_ne", "int f(void){ return 3!=3; }\nint main(void){ return f(); }\n"),
    ("un_neg", "int f(void){ return -5; }\nint main(void){ return f(); }\n"),
    ("un_lnot", "int f(void){ return !0; }\nint main(void){ return f(); }\n"),
    ("un_bnot", "int f(void){ return ~0; }\nint main(void){ return f(); }\n"),
    ("cmp_in_arith", "int f(void){ return (1<2)+(3>4); }\nint main(void){ return f(); }\n"),
    ("lnot_of_cmp", "int f(void){ return !(1<2); }\nint main(void){ return f(); }\n"),
    ("mul_literal_one_side_fallback", "int f(void){ return (2+3)*4; }\nint main(void){ return f(); }\n"),
    # M3-06c 转换组
    ("cast_int", "int f(void){ return (int)5; }\nint main(void){ return f(); }\n"),
    ("cast_long", "int f(void){ return (long)5; }\nint main(void){ return f(); }\n"),
    ("cast_short", "int f(void){ return (short)5; }\nint main(void){ return f(); }\n"),
    ("cast_unsigned", "int f(void){ return (unsigned)7; }\nint main(void){ return f(); }\n"),
    ("cast_char_300", "int f(void){ return (char)300; }\nint main(void){ return f(); }\n"),
    ("cast_char_small", "int f(void){ return (char)5; }\nint main(void){ return f(); }\n"),
    ("cast_of_arith", "int f(void){ return (int)(1+2); }\nint main(void){ return f(); }\n"),
    ("cast_of_cmp", "int f(void){ return (char)(1<2); }\nint main(void){ return f(); }\n"),
    ("cast_nested", "int f(void){ return (int)(char)300 + 1; }\nint main(void){ return f(); }\n"),
    ("cast_double_fallback", "int f(void){ return (int)(double)5; }\nint main(void){ return f(); }\n"),
    # M3-06c 访存组
    ("mem_global_scalar", "int g;\nint f(void){ return g; }\nint main(void){ return f(); }\n"),
    ("mem_deref_ptr", "int *p;\nint f(void){ return *p; }\nint main(void){ return f(); }\n"),
    ("mem_array_index", "int a[3];\nint f(void){ return a[1]; }\nint main(void){ return f(); }\n"),
    ("mem_member_arrow", "struct S { int x; };\nstruct S *ps;\nint f(void){ return ps->x; }\nint main(void){ return f(); }\n"),
    ("mem_mixed", "int g; int a[3]; struct S { int x; }; struct S *ps;\n"
                  "int f(void){ return g + a[2] + ps->x; }\nint main(void){ return f(); }\n"),
    ("mem_local_fallback", "int f(void){ int x=3; return x; }\nint main(void){ return f(); }\n"),
]


def compile_artifact(cc, scratch, tag, src, mode):
    cf = os.path.join(scratch, tag + ".c")
    tf = os.path.join(scratch, tag + "_%d.trvo" % mode)
    open(cf, "w").write(src)
    env = dict(os.environ, TRV_HIR_EXPR=str(mode))
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True, text=True,
                       env=env, timeout=180)
    return r.returncode, tf


def main():
    cc = os.environ.get("TRV_HIRDUAL_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    rows = []

    def check(tag, ok, detail=""):
        rows.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", tag,
                           (": " + str(detail)[-240:]) if not ok else ""))

    for tag, src in CASES:
        ra, fa = compile_artifact(cc, scratch, tag, src, 0)
        rb, fb = compile_artifact(cc, scratch, tag, src, 1)
        same = (ra == rb == 0 and os.path.exists(fa) and os.path.exists(fb)
                and open(fa, "rb").read() == open(fb, "rb").read())
        check("C %s 两轨产物逐字节相同" % tag, same,
              "rc=%r/%r exists=%r/%r" % (ra, rb, os.path.exists(fa), os.path.exists(fb)))

    nfiles = ndiff = 0
    for f in sorted(glob.glob(os.path.join(ROOT, "tests", "corpus", "*.c"))):
        rel = os.path.relpath(f, ROOT)
        outs, rcs = [], []
        for mode in (0, 1):
            tf = os.path.join(scratch, "corpus_%d.trvo" % mode)
            if os.path.exists(tf):
                os.remove(tf)
            env = dict(os.environ, TRV_HIR_EXPR=str(mode))
            r = subprocess.run([cc, rel, os.path.relpath(tf, ROOT), "-I", "cpp/c/port",
                                "-I", ".", "-I", "cc"], cwd=ROOT, capture_output=True,
                               text=True, env=env, timeout=180)
            rcs.append(r.returncode)
            outs.append(open(tf, "rb").read() if os.path.exists(tf) else None)
        nfiles += 1
        if rcs[0] != rcs[1] or (rcs[0] == 0 and outs[0] != outs[1]):
            ndiff += 1
            check("S corpus %s 两轨一致" % os.path.basename(f), False, rcs)
    check("S corpus 扫掠 %d 个输入、两轨 0 差异" % nfiles, ndiff == 0, "%d 差异" % ndiff)

    passed = sum(rows)
    print("hir dual-track lock: RESULT PASS %d / FAIL %d" % (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
