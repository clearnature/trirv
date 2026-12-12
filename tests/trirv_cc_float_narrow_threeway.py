#!/usr/bin/env python3
"""B3-4/U4-a 三列对拍笔：窄化整浮转换（trirv_cc / tri-tcc / VM）逐值对拍。

三列语义分工（按 docs/B3-4-D4-UNBLOCK-PLAN.md §7 + ADR-17 冻结口径）：
  * trirv_cc 列：eval_narrow_src 在窄化运算前插 f2i（FCVT.W.T 向零截断），
    再按目标窄化（char/tbool mod 243、bool 归一、bitint 位宽还原、tint2 mod 3^20）；
  * tri-tcc 列：ADR-17 冻结口径，binary64 经宿主 cast → tri 整数，真实 F 后端；
  * VM 列：两列产物各自在 C VM 实跑，退出码逐值一致（小值域两口径同值）。

裁判：退出码硬断言三列全等（窄化结果都是小整数，二进制与三进制向零截断同值）；
禁 struct.pack('<d') 进前端判定。20 例覆盖五种窄化目标（char/_Bool/__tbool/
__tint2/_BitInt）的源浮点→窄化与窄化源→浮点双向。

--red：源码文本变异自证——拆掉 eval_narrow_src 的 f2i / 拆窄化目标判据须命中。
"""
import os
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc  # noqa: E402

TCC = os.path.join(R, "tinycc/trirv-tcc")
VM = os.path.join(R, "vm/bin/trirv_vm")
CCSRC = os.path.join(R, "cc/trirv_cc.c")
DEFS = ["-D__TRIRV__", "-I", os.path.join(R, "cpp/c/port_tcc"),
        "-I", os.path.join(R, "cpp/c"), "-I", os.path.join(R, "tinycc")]
LIBS = [os.path.join(R, "cpp/c/port_tcc/syscall_shim.c")]

PASS = FAIL = 0
_EMIT_SINK = None


def emit(name, ok, detail=""):
    if _EMIT_SINK is not None:
        _EMIT_SINK.append((name, ok))
        return
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-52s %s" % (name, detail))


# (标签, 源码, 期望退出码) —— 与 tests/trirv_cc_float_convert.py U4A_CASES 同源
# 第 4 位为 tri-tcc 列豁免原因（ADR-17 双列豁免，不藏 XFAIL）；None = 三列全断言。
CASES = [
    ("char 3.9", "int main(void){ double a=3.9; return (char)a; }", 3),
    ("char 0.0", "int main(void){ double a=0.0; return (char)a; }", 0),
    ("char 7.9", "int main(void){ double a=7.9; return (char)a; }", 7),
    ("char 4.9var", "int main(void){ double a=4.9; char c=a; return c; }", 4),
    ("bool 0.0", "int main(void){ double a=0.0; return (_Bool)a; }", 0),
    ("bool 2.5", "int main(void){ double a=2.5; return (_Bool)a; }", 1),
    ("bool 9.9", "int main(void){ double a=9.9; return (_Bool)a; }", 1),
    ("bool 1.5var", "int main(void){ double a=1.5; _Bool b=a; return b; }", 1),
    ("tbool 6", "int main(void){ double a=6; __tbool b=a; return b; }", 6),
    ("tbool 0", "int main(void){ double a=0; __tbool b=a; return b; }", 0),
    ("tint2 6", "int main(void){ double a=6; return (__tint2)a; }", 6),
    ("tint2 0", "int main(void){ double a=0; return (__tint2)a; }", 0),
    ("bitint8 3.9", "int main(void){ double a=3.9; return (_BitInt(8))a; }", 3,
     "ADR-17 豁免：tri-tcc 的 _BitInt 经 binary64 cast 需 __bin_from_native，符号未实现"),
    ("bitint4 5", "int main(void){ double a=5; return (_BitInt(4))a; }", 5,
     "ADR-17 豁免：tri-tcc 的 _BitInt 经 binary64 cast 需 __bin_from_native，符号未实现"),
    ("char src→double", "int main(void){ char c=3; double d=c; return (int)d; }", 3),
    ("bool src→double", "int main(void){ _Bool b=1; double d=b; return (int)d; }", 1),
    ("char cast→float", "int main(void){ char c=5; return (int)(double)c; }", 5),
    ("nest char(int)", "int main(void){ double a=7.9; return (char)(int)a; }", 7),
    ("char 1", "int main(void){ double a=1; return (char)a; }", 1),
    ("bool 1", "int main(void){ double a=1; return (_Bool)a; }", 1),
]


def run_col_trirv(cc, src, d, tag):
    s = os.path.join(d, tag + "_cc.c")
    trv = os.path.join(d, tag + "_cc.trv")
    open(s, "w").write(src)
    c = subprocess.run([cc, s, trv], cwd=R, capture_output=True, text=True, timeout=60)
    if c.returncode:
        return None, "cc reject: " + c.stderr.strip()[:90]
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60)
    return v.returncode, None


def run_col_tcc(src, d, tag):
    s = os.path.join(d, tag + "_tcc.c")
    o = os.path.join(d, tag + "_tcc.out")
    open(s, "w").write(src)
    c = subprocess.run([TCC] + DEFS + [s, "-o", o] + LIBS, cwd=R,
                       capture_output=True, text=True, timeout=60)
    if c.returncode:
        return None, "tcc reject: " + c.stderr.strip()[:90]
    v = subprocess.run([VM, o], cwd=R, capture_output=True, text=True, timeout=60)
    return v.returncode, None


def audit_text(text):
    def a(name, ok, detail=""):
        emit(name, ok, detail)
    helper = text[text.find("static int eval_narrow_src("):]
    a("S1 eval_narrow_src 存在并接 f2i",
      "static int eval_narrow_src(" in text and "emit_fcvt_raw(v,0," in helper[:400])
    conv = text[text.find("static int float_conv_ok("):]
    conv = conv[:conv.find("\n}")]
    a("S2 float_conv_ok 窄化不再无条件拒",
      "is_narrow_int_type(tt)) return 0" not in conv
      and "is_narrow_int_type(fs)) return 0" not in conv)
    a("S3 ADR-17 豁免行有实证登记（__bin_from_native 缺失）",
      sum(1 for r in CASES if len(r) > 3 and "__bin_from_native" in r[3]) == 2)


def run_checks():
    cc = build_host_cc()
    d = tempfile.mkdtemp(prefix="u4a3_", dir=os.path.join(R, "tmp"))
    audit_text(open(CCSRC, encoding="utf-8", errors="replace").read())
    for row in CASES:
        tag, src, want = row[0], row[1], row[2]
        waive = row[3] if len(row) > 3 else None
        r_cc, err = run_col_trirv(cc, src, d, tag.replace(" ", "_")[:18])
        if waive:
            emit("T %s → %d (cc/vm 两列，tcc ADR-17 豁免登记)" % (tag, want),
                 r_cc == want and err is None,
                 "cc=%r err=%s 豁免=%s" % (r_cc, err or "", waive))
        else:
            r_tcc, err2 = run_col_tcc(src, d, tag.replace(" ", "_")[:18])
            emit("T %s → %d (cc/tcc/vm 三列)" % (tag, want),
                 r_cc == want and r_tcc == want and err is None and err2 is None,
                 "cc=%r tcc=%r err=%s%s" % (r_cc, r_tcc, err or "", err2 or ""))


def mutation_selfcheck():
    src = open(CCSRC, encoding="utf-8", errors="replace").read()
    mutants = [
        ("拆 eval_narrow_src 的 f2i",
         src.replace("return emit_fcvt_raw(v,0,d0);            /* f2i：向零截断 */", "return v;"),
         "S1 eval_narrow_src"),
        ("窄化恢复无条件拒",
         src.replace("    if((fn&&expr_has_cx_part(fn))||(tn&&expr_has_cx_part(tn))) return 0;",
                     "    if(!t && is_narrow_int_type(tt)) return 0;\n"
                     "    if((fn&&expr_has_cx_part(fn))||(tn&&expr_has_cx_part(tn))) return 0;"),
         "S2 float_conv_ok"),
    ]
    global _EMIT_SINK
    out = []
    for tag, mut, want in mutants:
        _EMIT_SINK = []
        audit_text(mut)
        caught = any((not ok) and want.split()[0] in name for name, ok in _EMIT_SINK)
        _EMIT_SINK = None
        out.append((tag, caught))
    return out


def main():
    if "--red" in sys.argv:
        muts = mutation_selfcheck()
        ok = all(c for _, c in muts)
        print("红自证：变异命中 %d/%d" % (sum(1 for _, c in muts if c), len(muts)))
        for tag, caught in muts:
            print("  %-30s %s" % (tag, "抓到" if caught else "未命中"))
        print("RESULT %s %d/%d" % ("PASS" if ok else "FAIL",
                                   sum(1 for _, c in muts if c), len(muts)))
        return 0 if ok else 1
    run_checks()
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
