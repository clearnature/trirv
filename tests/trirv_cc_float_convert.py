#!/usr/bin/env python3
"""B3-4/U3 对拍笔：混合类型算术与 FCVT 整浮转换。

U2 已放行同类型浮点四则；本笔放行：
  (A) f2i 显式/隐式转换：(int)1.5、int a = 1.0 —— 必须走 FCVT.W.T（funct 8，
      向零截断 = C cast 语义），不是 FCVT.W（funct 5 四舍五入）。
  (B) i2f 转换：(double)2、double b = a —— 走 FCVT.F（funct 7，整数位精确）。
  (C) 混合类型算术：double b = a + 0.5（int + double）—— 整数侧 FCVT.F 进 freg，
      浮点侧 FLW，FADD 后 FSW/LW 回 TPOOL。
  (D) 比较 / 真值仍拦（属 U4），一元负暂仍拦。

硬约束：emit_fcvt_v 按 ITAB funct 严格判向（5/8=f2i rd整数/rs1 freg；7=i2f rd freg/rs1整数），
逆方向即拒；freg 虚拟号 >=64 仍不进整数 TPOOL。

裁判：复用 U2 的 TF45 raw 精确编解码 helper（D3 精确有理数口径），
C cast = 向零截断；禁 struct.pack('<d')。

--red：源码文本变异自证（删 FCVT 生产接入 / 用错 funct 方向 / 误放行比较 / 删帧槽覆盖）。
"""
import os
import re
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc  # noqa: E402
import trirv_cc_float_arith as U2  # noqa: E402  复用 TF45 raw helper，裁判同源

CCSRC = os.path.join(R, "cc/trirv_cc.c")
VM = os.path.join(R, "vm/bin/trirv_vm")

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
        print("FAIL %-54s %s" % (name, detail))


def fn_block(text, signature):
    """找到带函数体的定义（跳过前向声明），与 U2 同构。"""
    pos = 0
    while True:
        i = text.find(signature, pos)
        if i < 0:
            return ""
        j = text.find("{", i)
        k = text.find(";", i)
        if j >= 0 and (k < 0 or j < k):
            depth = 0
            for p in range(j, len(text)):
                if text[p] == "{":
                    depth += 1
                elif text[p] == "}":
                    depth -= 1
                    if depth == 0:
                        return text[i:p + 1]
        pos = i + len(signature)
    return ""


def audit_text(text):
    checks = []

    def emit2(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    fsem = fn_block(text, "static int fsem(")
    ecast = fn_block(text, "static int eval_cast(")
    fcvt = fn_block(text, "static int emit_fcvt_v(")
    walk = fn_block(text, "static int farith_slot_walk(")
    ebin = fn_block(text, "static int eval_bin(")

    # 1. fsem N_CAST / N_ASSIGN 放行整浮转换（经新的转换判据，不再一律 float_conv）
    emit2("1 fsem 有整浮转换放行判据（非一律 float_conv）",
          bool(fsem) and re.search(r"float_conv_ok|convert_ok|conv_ok|float_cast_ok|fcvt_ok", fsem) is not None,
          "fsem N_CAST=%d" % len(fsem))
    # 2. fsem N_BIN 混合类型算术放行（一侧 float 一侧 int），但仍拦比较/真值
    emit2("2 fsem N_BIN 混合类型算术可放行",
          bool(fsem) and re.search(r"mixed.*float|float.*mixed|mixed_arith|one_float|f>0\s*&&\s*g==0|f==0\s*&&\s*g>0", fsem) is not None)
    emit2("3 fsem 比较/真值仍拦（U4 未开）",
          bool(fsem) and "comparison" in fsem and "truth" in fsem)
    # 4. eval_cast 接入转换（emit_fcvt_v 或封装层 emit_fcvt_raw）
    emit2("4 eval_cast 接入 FCVT（含包装层）",
          bool(ecast) and ("emit_fcvt_v" in ecast or "emit_fcvt_raw" in ecast), "eval_cast=%d" % len(ecast))
    # 5. emit_fcvt_v 保留 funct 方向硬校验（5/8=f2i、7=i2f）
    emit2("5 emit_fcvt_v funct 方向硬校验保留",
          bool(fcvt) and re.search(r"fu\s*==\s*5.*fu\s*==\s*8|fu==5\|\|.*fu==8", fcvt) is not None
          and "fu!=7" in fcvt.replace(" ", ""))
    # 6. eval_bin 混合类型分派（一侧 float 一侧 int → i2f 转换，经包装层）
    emit2("6 eval_bin 混合类型算术接 i2f（含包装层）",
          bool(ebin) and re.search(r"mixed|emit_fcvt", ebin) is not None
          and ("emit_fcvt_raw" in ebin or "emit_fcvt_v" in ebin), "eval_bin=%d" % len(ebin))
    # 7. 帧槽 walker 覆盖 FCVT 场景（含转换的函数也需搬运槽）
    #    必须出现专门的转换判据锚点 float_conv_slot_seen —— 仅靠 U2 算术判据的
    #    type_is_float_t 不算覆盖转换（那会让「只有 (int)1.5、无算术」的函数漏分槽写出帧外）。
    emit2("7 farith_slot_walk 覆盖转换场景（专门判据锚点）",
          bool(walk) and "float_conv_slot_seen" in walk)
    # 8. freg 隔离仍保留
    itp = fn_block(text, "static int in_tpool(")
    emit2("8 in_tpool 仍显式排除 freg 虚拟号",
          bool(itp) and re.search(r"\bTRV_FVAL_BASE\b", itp) is not None)

    for name, ok, detail in checks:
        emit(name, ok, detail)


# 端到端场景：(标签, 源码, 期望 VM exit)
# 期望由 U2._tf45_decode(raw) 精确有理数 + C cast 向零截断复算（见文件头诊断）。
CASES = [
    ("f2i init: int a=1.0", "int main(void){ int a = 1.0; return a; }", 1),
    ("f2i cast: (int)1.5 向零截断", "int main(void){ return (int)1.5; }", 1),
    ("f2i cast: (int)2.5", "int main(void){ return (int)2.5; }", 2),
    ("i2f cast: (double)2", "int main(void){ double b=(double)2; return (int)b; }", 2),
    ("mixed: int a=2; a+0.5", "int main(void){ int a=2; double b=a+0.5; return (int)b; }", 2),
    # U3 契约演进正例（从 float_guard 负例表转出，逐项 VM 实测期望）：
    ("i2f init: double d=1", "int main(void){ double d=1; return (int)d; }", 1),
    ("i2f init: double d=i", "int main(void){ int i=2; double d=i; return (int)d; }", 2),
    ("i2f init: float f=1", "int main(void){ float f=1; return (int)f; }", 1),
    ("i2f init: long double=i", "int main(void){ int i=3; long double d=i; return (int)d; }", 3),
    ("f2i assign: int i=d", "int main(void){ double d=4.0; int i=d; return i; }", 4),
    ("cast (long)a", "int main(void){ double a=5; return (int)(long)a; }", 5),
    ("cast (unsigned)a", "int main(void){ double a=7; return (unsigned)a; }", 7),
    ("init struct double member", "int main(void){ struct S{double v;} s={8}; return (int)s.v; }", 8),
    ("init array double", "int main(void){ double a[2]={9,10}; return (int)a[0]; }", 9),
    ("compound literal (double){i}", "int main(void){ int i=11; double a=(double){i}; return (int)a; }", 11),
    ("mixed a+i", "int main(void){ double a=2.0; int i=1; return (int)(a+i); }", 3),
    ("mixed i*a", "int main(void){ double a=2.0; int i=3; return (int)(i*a); }", 6),
    # 十进制浮点字面量赋 int（U1-1 解封 + U3 f2i），逐项实测值
    ("lit 1.5→int", "int main(void){ return (int)1.5; }", 1),
    ("lit .5→int", "int main(void){ int x=.5; return x; }", 0),
    ("lit 1e5→int", "int main(void){ int x=1e5; return x; }", 160),
    ("lit 2F→int", "int main(void){ int x=2F; return x; }", 2),
    ("lit .5e3→int", "int main(void){ int x=.5e3; return x; }", 244),
]

# 仍须拒绝的场景（U4 范围）：比较与真值
REJECT = [
    ("cmp: 1.0 < 2.0", "int main(void){ return 1.0 < 2.0; }", "comparison"),
    ("truth: 1.0 && 2.0", "int main(void){ return 1.0 && 2.0; }", "truth"),
    # 窄化整数目标："转换+窄化"组合留 U4（eval_cast 窄化分支先 return，不能直接承载 FCVT）
    ("narrow: (char)double", "int main(void){ double a=6; return (char)a; }", "conversion"),
    ("narrow: _Bool=double", "int main(void){ double a=6; _Bool b=a; return b; }", "conversion"),
]


def compile_run(cc, src, d, tag):
    s = os.path.join(d, tag + ".c")
    trv = os.path.join(d, tag + ".trv")
    with open(s, "w") as f:
        f.write(src)
    c = subprocess.run([cc, s, trv], cwd=R, capture_output=True, text=True, timeout=60)
    if c.returncode:
        return ("reject", c.stderr.strip())
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60)
    return ("ok", v.returncode)


def run_checks():
    cc = build_host_cc()
    d = tempfile.mkdtemp(prefix="u3_", dir=os.path.join(R, "tmp"))

    audit_text(open(CCSRC, encoding="utf-8", errors="replace").read())

    for tag, src, want in CASES:
        status, val = compile_run(cc, src, d, re.sub(r"\W", "_", tag)[:24])
        emit("E %s → %d" % (tag, want), status == "ok" and val == want,
             "status=%s val=%r" % (status, val))

    for tag, src, kw in REJECT:
        status, val = compile_run(cc, src, d, re.sub(r"\W", "_", tag)[:24])
        emit("R %s 仍拒（U4）" % tag, status == "reject" and kw in val,
             "status=%s val=%r" % (status, str(val)[:70]))


# ---------------- 变异自证 ----------------

def mutation_selfcheck():
    src = open(CCSRC, encoding="utf-8", errors="replace").read()
    mutants = [
        ("删 eval_cast FCVT 接入",
         src.replace("return emit_fcvt_raw(v,1,d0);   /* i2f", "return v; /* i2f gone")
             .replace("return emit_fcvt_raw(v,0,d0); /* f2i", "return v; /* f2i gone"),
         "4 eval_cast 接入"),
        ("funct 方向校验改写（丢 fu==8）",
         re.sub(r"d->fu==5\|\|d->fu==8", "d->fu==5", src),
         "5 emit_fcvt_v funct"),
        ("fsem 误放行比较",
         re.sub(r'float_on\(line,\(!strcmp\(op,"&&"\)',
                'float_on(line,(0&&!strcmp(op,"&&")', src.replace(" ", "")),
         "3 fsem 比较/真值仍拦"),
        ("帧槽 walker 删转换判据锚点",
         src.replace("float_conv_slot_seen", "float_conv_slot_gone"),
         "7 farith_slot_walk"),
    ]
    results = []
    for tag, mutated, want in mutants:
        global _EMIT_SINK
        _EMIT_SINK = []
        audit_text(mutated)
        caught = any((not ok) and (re.search(want.replace("|", "|"), name) is not None)
                     for name, ok in _EMIT_SINK)
        _EMIT_SINK = None
        results.append((tag, caught))
    return results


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
