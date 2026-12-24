#!/usr/bin/env python3
"""B4-c 契约锁：一元负 `-a`（含 -0.0 / 字面量 -3.9）+ 裸真值 FEQ 升级。

前置 docs/B4-FCMP-PREFLIGHT.md §2.3/§2.4 + ADR-56 B4-b 段。开工验真：
  - TF45 raw = s*3^44 + rest（rest < 3^44），s∈{0,1}；精确取负是翻转符号 trit：
    raw < P_SIGN 时 +P_SIGN，否则 -P_SIGN。绝不能用整数 SUB(0,raw) 或 -raw。
  - -0.0 唯一 raw = P_SIGN = 984770902183611232881；B4-b 的 SLTU(raw!=0)
    会把 -0.0 误判为真，本笔升级为 FEQ(a,+0.0)+取反，并恢复搬运槽判据。
  - FEQ 双 FLW 版曾越 imm13；B4-c 通过 node_truth_ok/fsem_truth/gen_float_branch
    无语义收缩回收余量，emit_ftruth 的 +0.0 改由 FCVT.F(ZERO) 直接产生（少一条 FLW）。
裁判：printf("%d\\n", expr) 捕获 VM stdout；oracle 用 trirv_float 精确 TF45，
负字面量在本笔已开放，正值仍用减法构造以交叉验证。--red 变异真红。
"""
import os
import re
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc, HOSTCC, HOST_STDCKDINT_INC  # noqa: E402
import float as tf  # noqa: E402

CCSRC = os.path.join(R, "cc/cc.c")
VM = os.path.join(R, "vm/bin/trirv_vm")
STDIO_C = os.path.join(R, "libc-musl/musl/stdio/stdio.c")
STDIO_SRC = open(STDIO_C).read()
PRELUDE = """int openat(int dirfd, char *pathname, int flags, int mode);
int close(int fd);
int brk(void *addr);
int write(int fd, char *buf, int n);
"""
F = tf.TF45
P_SIGN = F.P_SIGN

PASS = FAIL = 0
_SINK = None


def emit(name, ok, detail=""):
    if _SINK is not None:
        _SINK.append((name, bool(ok), detail))
        return
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-58s %s" % (name, detail))


def fn_block(text, signature):
    # 跳过前向声明（签名后直接 ";"），取首个函数体
    i = text.find(signature)
    while i >= 0:
        j = text.find("{", i)
        k = text.find(";", i)
        if j < 0:
            return ""
        if k >= 0 and k < j:
            i = text.find(signature, i + len(signature))
            continue
        break
    depth = 0
    for p in range(j, len(text)):
        if text[p] == "{":
            depth += 1
        elif text[p] == "}":
            depth -= 1
            if depth == 0:
                return text[i:p + 1]
    return ""


def toggle_sign(raw):
    """验真口径：翻转 TF45 符号 trit，不是整数取负。"""
    return raw + P_SIGN if raw < P_SIGN else raw - P_SIGN


def audit_preflight():
    samples = [0.0, -0.0, 1.0, -1.0, 3.9, -3.9, 1e-10, -1e-10,
               float("inf"), float("-inf")]
    bad = []
    for x in samples:
        r = F.encode(x)
        want = F.encode(-x)
        got = toggle_sign(r)
        if F.decompose(got) != F.decompose(want):
            bad.append((x, r, got, want))
    emit("P1 符号 trit 翻转对拍（含 ±0/±Inf）", not bad, str(bad[:2]))
    emit("P2 ZERO_NEG 唯一性（-0.0=P_SIGN，+0.0=0）",
         F.ZERO_NEG == P_SIGN and F.ZERO_POS == 0
         and toggle_sign(0) == F.ZERO_NEG and toggle_sign(F.ZERO_NEG) == 0)


def audit_text(text):
    neg = fn_block(text, "static int emit_fneg_raw(")
    emit("S1 emit_fneg_raw 定义（P_SIGN 常量 + BGEU/ADD/SUB 翻转符号 trit）",
         bool(neg) and ("load_imm128" in neg or "TF45_PSIGN" in neg)
         and 'emit_branch("BGEU"' in neg and 'emit_rr("ADD"' in neg
         and 'emit_rr("SUB"' in neg, "neg=%d" % len(neg))
    fs = fn_block(text, "static int fsem(")
    emit("S2 fsem 放行 N_UN -（复数分量仍拒）",
         bool(fs) and "float_neg_ok" in fs and 'int float_neg_ok = !strcmp(n->s,"-")' in fs,
         "fsem=%d" % len(fs))
    ev = fn_block(text, "static int eval_leaf(")
    emit("S3 eval_leaf 浮点 - 接 emit_fneg_raw",
         bool(ev) and "emit_fneg_raw(" in ev and "if(!strcmp(n->s,\"-\")" in ev,
         "eval_leaf=%d" % len(ev))
    ft = fn_block(text, "static int emit_ftruth(")
    emit("S4 emit_ftruth 升级 FEQ(a,+0.0)（FCVT.F(ZERO) 造 +0.0）",
         bool(ft) and 'emit_fcmp_v("FEQ", d, fa, fz)' in ft
         and 'emit_fcvt_v("FCVT.F", fz, ZERO)' in ft
         and 'emit_rr("SLTU", d, ZERO, v)' not in ft, "ft=%d" % len(ft))
    walk = fn_block(text, "static int float_slot_node_need(")
    emit("S5 walker 恢复裸真值搬运槽（FEQ 借 freg）",
         bool(walk) and "node_truth_ok(n)" in walk and "float_conv_slot_seen=1" in walk,
         "walk=%d" % len(walk))
    emit("S6 永久豁免：switch/下标仍拒绝",
         'float_on(line,"truth","switch"' in text
         and 'float_on(line,"truth","array subscript"' in text)


def compile_run_printf(cc, body, d, tag):
    guest = "int main(void){ %s printf(\"\\n\"); return 0; }" % body
    src = PRELUDE + "\n" + STDIO_SRC + "\n" + guest
    cf = os.path.join(d, tag + ".c")
    trv = os.path.join(d, tag + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([cc, "-I", "cpp/c/port", cf, trv], cwd=R,
                       capture_output=True, text=True, timeout=120)
    if c.returncode:
        return ("reject", (c.stderr or c.stdout or "").strip())
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60)
    lines = (v.stdout or "").strip().split("\n")
    return ("ok", lines[0].strip() if lines else "")


# (标签, C main 体, 期望 stdout 第一行)
CASES = [
    ("字面量 -3.9", "double a=-3.9; printf(\"%d\\n\",(int)a);", "-3"),
    ("变量取负 3.9", "double a=3.9; double b=-a; printf(\"%d\\n\",(int)b);", "-3"),
    ("负值再取负", "double a=1.0-4.0; double b=-a; printf(\"%d\\n\",(int)b);", "3"),
    ("双重负 = 原值", "double a=3.0; double b=-(-a); printf(\"%d\\n\",(int)b);", "3"),
    ("负 1.0 比较", "double a=-1.0; printf(\"%d\\n\",a<0.0);", "1"),
    ("负异指数比较", "double a=-1e-10; printf(\"%d\\n\",a<1.0);", "1"),
    ("负值参与算术", "double a=-1.0; printf(\"%d\\n\",(int)(a+3.0));", "2"),
    ("负零真值 !", "double a=-0.0; printf(\"%d\\n\",!a);", "1"),
    ("负零真值 ?:", "double a=-0.0; printf(\"%d\\n\",a?1:0);", "0"),
    ("负零 !!", "double a=-0.0; printf(\"%d\\n\",!!a);", "0"),
    ("正零取负仍假", "double a=0.0; double b=-a; printf(\"%d\\n\",!b);", "1"),
    ("负零参与比较", "double a=-0.0; printf(\"%d\\n\",a==0.0);", "1"),
    ("负零 if 不进", "double a=-0.0; int r=0; if(a)r=1; printf(\"%d\\n\",r);", "0"),
    ("负零 && 短路", "double a=-0.0,b=1.0; printf(\"%d\\n\",(a&&b));", "0"),
    ("负零 || 短路", "double a=-0.0,b=1.0; printf(\"%d\\n\",(a||b));", "1"),
    ("-3.9 真值", "double a=-3.9; printf(\"%d\\n\",a?1:0);", "1"),
]


def run_checks(cc):
    d = tempfile.mkdtemp(prefix="b4c_", dir=os.path.join(R, "tmp"))
    for idx, (tag, body, want) in enumerate(CASES):
        status, val = compile_run_printf(cc, body, d, "c%d" % idx)
        emit("E%02d %s → %s" % (idx, tag, want),
             status == "ok" and val == want,
             "status=%s val=%r want=%s" % (status, str(val)[:90], want))


def mutation_selfcheck():
    src = open(CCSRC, encoding="utf-8", errors="replace").read()
    # 变异体必须源码可编译；判据靠结构 + 端到端真红
    mutants = []
    a = src.find("static int emit_fneg_raw(int v,int d0){")   # 定义处（跳过前向声明）
    if a >= 0:
        b = src.find("\n}\n", a) + 3
        mutants.append(("取负变异为恒等", src[:a] + "static int emit_fneg_raw(int v,int d0){ CG.TDN=d0+1; return v; }\n" + src[b:], "S1"))
    # 双通道全摘：外层 "- " 与 float_neg_ok 定义（二者互为冗余，单摘无语义变化）
    old = 'if(f>0 && !((!strcmp(n->s,"!")||!strcmp(n->s,"-"))\n                    && float_truth_ok'
    m = src.replace(old, 'if(f>0 && !((!strcmp(n->s,"!"))\n                    && float_truth_ok', 1)
    old2 = 'int float_neg_ok = !strcmp(n->s,"-")\n            && float_truth_ok(NULL,expr_type_adt(n->e),NULL);'
    m = m.replace(old2, 'int float_neg_ok = 0;', 1)
    if m != src:
        mutants.append(("fsem 拒绝浮点负", m, "S2"))
    old2 = 'if(emit_fcmp_v("FEQ", d, fa, fz)!=0){ fprintf(stderr,"internal: F truth FEQ emit failed\\n"); exit(2); }'
    if old2 in src:
        mutants.append(("真值退回 raw!=0",
                        src.replace(old2, 'emit_rr("SLTU", d, ZERO, fa);', 1), "S4"))
    results = []
    d = tempfile.mkdtemp(prefix="b4cred_", dir=os.path.join(R, "tmp"))
    for tag, mutated, want_re in mutants:
        changed = mutated != src
        if not changed:
            results.append((tag, False, "变异未改动源码"))
            continue
        safe = re.sub(r"\W", "_", tag)[:22]
        mf = os.path.join(d, safe + ".c")
        exe = os.path.join(d, safe)
        with open(mf, "w") as f:
            f.write(mutated)
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", "cc"]
                            + HOST_STDCKDINT_INC + ["-o", exe, mf],
                            cwd=R, capture_output=True, text=True, timeout=300)
        if rb.returncode:
            results.append((tag, False, "变异体编译失败（不算红）: " + rb.stderr[:100]))
            continue
        global _SINK
        _SINK = []
        audit_text(mutated)
        struct_hit = any((not ok) and re.search(want_re, name) for name, ok, _ in _SINK)
        _SINK = None
        e2e_red = 0
        for idx, (ct, body, want) in enumerate(CASES):
            status, val = compile_run_printf(exe, body, d, "r%s_%d" % (safe[:6], idx))
            if not (status == "ok" and val == want):
                e2e_red += 1
        # 语义性变异（如 fsem 拒绝浮点负）不改结构判据文本（标识符仍在），
        # 靠端到端真红判命中；结构性变异靠 S 系红。
        results.append((tag, (struct_hit or e2e_red > 0) and e2e_red > 0,
                        "struct=%s e2e_red=%d" % (struct_hit, e2e_red)))
    return results


def main():
    cc = build_host_cc()
    if "--red" in sys.argv:
        muts = mutation_selfcheck()
        ok = all(c for _, c, _ in muts)
        print("红自证：变异命中 %d/%d" % (sum(1 for _, c, _ in muts if c), len(muts)))
        for tag, caught, detail in muts:
            print("  %-24s %s  %s" % (tag, "抓到" if caught else "未命中", detail))
        print("RESULT %s %d/%d" % ("PASS" if ok else "FAIL",
                                   sum(1 for _, c, _ in muts if c), len(muts)))
        return 0 if ok else 1
    audit_preflight()
    audit_text(open(CCSRC, encoding="utf-8", errors="replace").read())
    run_checks(cc)
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
