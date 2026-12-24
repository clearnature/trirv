#!/usr/bin/env python3
"""B4-b 契约锁：浮点真值上下文 + 条件比较假绿修复。

前置 docs/B4-FCMP-PREFLIGHT.md §2.2/§2.4。开工验真（2026-12-12）：
  - **假绿（比拦截更危险）**：`if(a<b)` 当前编译通过但走 gen_brfalse 的整数
    SLT/SUB 路径——`if(1.0-4.0 < 1.0-3.0)`（-3<-2 应为真）实测 vm=0。
    B4-a 只修了 eval_bin 值上下文，条件上下文 gen_brfalse/gen_brtrue 的 rel
    分支还是 raw 整数比较。必须改成复用 B4-a 的 emit_fcmp_v 比较结果（0/1）
    再按极性分支。
  - **裸真值拦截**：if(a)/while(a)/!/&&/||/?:/for/do 仍 float_on truth 拒绝，
    需放行。TF45 raw=0 唯一对应 +0.0，当前 -0.0 不可构造（一元负被 guard 拦），
    bool(a) = (raw != 0) 与 (a != 0.0) 同值；emit_ftruth 用整数 SLTU 实现。
    FEQ(a,+0.0) 版本会令 arena_strdup→strlen 的 JAL 越过 imm13（实测
    799336/798384 > 797161），故升级与 -0.0 一并在 B4-c 做（需补搬运槽）。

裁判口径：
  - printf("%d\\n", expr) 捕获 VM stdout，不用 return code。
  - oracle 用 float.f_cmp（精确 TF45 语义），负值用减法构造避开 B4-c
    一元负；`-0.0` 字面量属 B4-c 不在本笔。
  - switch(浮点)/x[浮点] 是 C 约束违规（控制表达式/下标必须整型），保持拒绝，
    属永久豁免，不在本笔放行。
  - 对拍 ≥20 例，含负值条件比较（假绿陷阱）、0.0/非0 真值、&&/|| 短路、三目。
  - --red 变异真红（变异源码可编译，探针真失败）；但 S1/S3/S4/S5 为**结构变异锁**：
    S1 gen_brfalse 浮点 rel 是 legacy 路径，默认 IR 唯一路径下不执行（2026-12-24
    W5.2 A4b 登记，端到端不红不是漏检而是路径不可达，结构判据保留实现锚点）；
    S3 端到端不敏感（减法构造负值，一元负拒绝红在 cc_fneg --red）；
  - **语义等价实证**：TF45 raw=0 唯一对应 +0.0，故整数 SLTU 对非零 raw 与
    `(a!=0.0)` 同值——裸真值分支/if(a)/while(a)/!/&&/||/?:/for/do 的
    emit_ftruth 删除后端到端不红是正确现象，只有 `-0.0`（属 B4-c）区分。
    这些变异靠结构判据转红命中（判据检查具体实现串，改掉即红），与 B4-a
    防御性判据同口径。

--red：六变异（删 gen_brfalse/gen_brtrue 浮点 rel / 删 fsem truth 放行 /
删 gen_brfalse/gen_brtrue 裸真值转换 / 删 fsem &&|| 真值放行）；S1 为结构锁，
其余按结构/端到端判据生效。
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

PASS = FAIL = 0
_EMIT_SINK = None


def emit(name, ok, detail=""):
    if _EMIT_SINK is not None:
        _EMIT_SINK.append((name, bool(ok), detail))
        return
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-58s %s" % (name, detail))


def fn_block(text, signature):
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


MARK_BRFALSE = "/* B4-b: gen_brfalse 浮点 rel"
MARK_BRTRUE = "/* B4-b: gen_brtrue 浮点 rel"
MARK_FSEM = "/* B4-c: `!`（emit_ftruth FEQ）与一元负"
MARK_LOGIC = "/* B4-c: 真值放行——&&/||"
MARK_NAKED = "/* B4-c：裸浮点真值（if(a) 等非 rel 形态）"
MARK_TRUTH = "/* B4-c：裸浮点真值 bool(a)"
MARK_STMT = "/* B4-c: 语句级真值放行"


def strip_mark(text, mark, endmark):
    a = text.find(mark)
    if a < 0:
        return text, False
    b = text.find(endmark, a)
    if b < 0:
        return text, False
    return text[:a] + text[b:], True


def strip_if_after_mark(text, mark):
    """删 mark 之后的第一个 `if(...){...}` 整块（花括号配平），保留外围结构。
    适用于「浮点分支是外围 if 里一个独立 if 块」的形态；注释一并删。"""
    a = text.find(mark)
    if a < 0:
        return text, False
    i = text.find("if(", a)
    if i < 0:
        return text, False
    b = text.find("{", i)
    if b < 0:
        return text, False
    depth = 0
    for p in range(b, len(text)):
        if text[p] == "{":
            depth += 1
        elif text[p] == "}":
            depth -= 1
            if depth == 0:
                end = p + 1
                # 吞掉块后紧跟的换行
                if end < len(text) and text[end] == "\n":
                    end += 1
                return text[:a] + text[end:], True
    return text, False


def audit_text(text):
    brf = fn_block(text, "static void gen_brfalse(")
    brt = fn_block(text, "static void gen_brtrue(")
    emit("S1 gen_brfalse 浮点 rel 分支（复用 eval 比较结果 0/1，不直接发整数 SLT）",
         bool(brf) and MARK_BRFALSE in brf and "float_truth_ok(op," in brf
         and "eval(c)" in brf and "emit_fcmp_v(" not in brf,
         "gen_brfalse=%d" % len(brf))
    emit("S2 gen_brtrue 浮点 rel 分支",
         bool(brt) and MARK_BRTRUE in brt and "float_truth_ok(op," in brt
         and "eval(c)" in brt and "emit_fcmp_v(" not in brt,
         "gen_brtrue=%d" % len(brt))
    fs = fn_block(text, "static int fsem(")
    fss = fn_block(text, "static void fsem_stmt(")
    emit("S3 fsem/fsem_stmt truth 放行判据（非 switch/下标；B4-c 扩 `-` 放行）",
         bool(fs) and 'if(f>0 && !((!strcmp(n->s,"!")||!strcmp(n->s,"-"))' in fs
         and bool(fss) and MARK_STMT in fss,
         "fsem=%d fsem_stmt=%d" % (len(fs), len(fss)))
    emit("S4 gen_brfalse 裸浮点真值转换（FEQ 口径 + 复数排除 → BEQ 假跳）",
         bool(brf) and MARK_NAKED in brf
         and 'if(float_truth_ok(NULL, expr_type_adt(c), NULL)){\n        int d=emit_ftruth(v, base);\n        emit_branch("BEQ", d, ZERO, lbl);' in brf,
         "gen_brfalse=%d" % len(brf))
    emit("S5 gen_brtrue 裸浮点真值转换（FEQ 口径 + 复数排除 → BNE 真跳）",
         bool(brt) and 'if(float_truth_ok(NULL, expr_type_adt(c), NULL)){\n        int d=emit_ftruth(v, base);\n        emit_branch("BNE", d, ZERO, lbl);' in brt,
         "gen_brtrue=%d" % len(brt))
    emit("S6 fsem &&/|| 真值放行（结果落整数域）",
         bool(fs) and MARK_LOGIC in fs and "if(float_logic_ok) return 0;" in fs,
         "fsem=%d" % len(fs))
    ft = fn_block(text, "static int emit_ftruth(")
    emit("S7 emit_ftruth 定义（B4-c FEQ(a,+0.0)：FCVT.F(ZERO) 造 +0.0 + FEQ + SLTIU 取反）",
         bool(ft) and MARK_TRUTH in text
         and 'emit_fcmp_v("FEQ", d, fa, fz)' in ft
         and 'emit_fcvt_v("FCVT.F", fz, ZERO)' in ft
         and 'emit_rr("SLTU", d, ZERO, v);' not in ft,
         "emit_ftruth=%d" % len(ft))
    # 永久豁免：switch/下标仍拦（C 约束违规），不能误放行
    emit("S8 switch/下标真值仍拒绝（C 约束违规）",
         'float_on(line,"truth","switch"' in fss
         and 'float_on(line,"truth","array subscript"' in fs,
         "keep switch/subscript rejection")


def compile_run_printf(cc, body, d, tag):
    guest = ("int main(void){ %s printf(\"\\n\"); return 0; }" % body)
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


# (标签, C main 体含 printf, 期望 stdout 第一行)
# 负值一律减法构造避开 B4-c 一元负；条件 rel 负值用例钉死假绿修复。
CASES = [
    ("假绿修复 if -3<-2", "double a=1.0-4.0,b=1.0-3.0; int r=0; if(a<b)r=1; printf(\"%d\\n\",r);", "1"),
    ("假绿修复 if -2<-3", "double a=1.0-3.0,b=1.0-4.0; int r=0; if(a<b)r=1; printf(\"%d\\n\",r);", "0"),
    ("假绿修复 if -2>-3", "double a=1.0-3.0,b=1.0-4.0; int r=0; if(a>b)r=1; printf(\"%d\\n\",r);", "1"),
    ("假绿修复 if 3<-3", "double a=3.0,b=1.0-4.0; int r=0; if(a<b)r=1; printf(\"%d\\n\",r);", "0"),
    ("假绿修复 if 异指数", "double a=1e-10,b=1.0; int r=0; if(a<b)r=1; printf(\"%d\\n\",r);", "1"),
    ("假绿修复 if <=", "double a=1.0-4.0,b=1.0-3.0; int r=0; if(a<=b)r=1; printf(\"%d\\n\",r);", "1"),
    ("假绿修复 if >=", "double a=1.0-3.0,b=1.0-4.0; int r=0; if(a>=b)r=1; printf(\"%d\\n\",r);", "1"),
    ("假绿修复 if ==", "double a=1.5,b=1.5; int r=0; if(a==b)r=1; printf(\"%d\\n\",r);", "1"),
    ("假绿修复 if !=", "double a=1.5,b=1.0; int r=0; if(a!=b)r=1; printf(\"%d\\n\",r);", "1"),
    ("假绿修复 while 负值 rel", "double a=1.0-4.0,b=1.0-3.0; int n=0; while(a<b){n++;break;} printf(\"%d\\n\",n);", "1"),
    ("假绿修复 for 负值 rel", "double a=1.0-4.0,b=1.0-3.0; int n=0; for(;a<b;){n++;break;} printf(\"%d\\n\",n);", "1"),
    ("假绿修复 do-while 负值 rel", "double a=1.0-4.0,b=1.0-3.0; int n=0; do{n++; if(n>=2)a=3.0;}while(a<b); printf(\"%d\\n\",n);", "2"),
    ("真值 if 0.0 不进", "double a=0.0; int r=0; if(a)r=1; printf(\"%d\\n\",r);", "0"),
    ("真值 if 0.5 进", "double a=0.5; int r=0; if(a)r=1; printf(\"%d\\n\",r);", "1"),
    ("真值 if 负值进", "double a=1.0-4.0; int r=0; if(a)r=1; printf(\"%d\\n\",r);", "1"),
    ("真值 ! 0.5", "double a=0.5; printf(\"%d\\n\",!a);", "0"),
    ("真值 ! 0.0", "double a=0.0; printf(\"%d\\n\",!a);", "1"),
    ("真值 ! 负值", "double a=1.0-4.0; printf(\"%d\\n\",!a);", "0"),
    ("真值 && 真真", "double a=0.5,b=2.0; printf(\"%d\\n\",(a&&b));", "1"),
    ("真值 && 真假", "double a=0.5,b=0.0; printf(\"%d\\n\",(a&&b));", "0"),
    ("真值 || 假真", "double a=0.0,b=0.5; printf(\"%d\\n\",(a||b));", "1"),
    ("真值 || 假假", "double a=0.0,b=0.0; printf(\"%d\\n\",(a||b));", "0"),
    ("真值 三目 负值", "double a=1.0-4.0; printf(\"%d\\n\",a?1:0);", "1"),
    ("真值 三目 0.0", "double a=0.0; printf(\"%d\\n\",a?1:0);", "0"),
    ("真值 do-while", "double a=0.5; int n=0; do{n++;a=0.0;}while(a); printf(\"%d\\n\",n);", "1"),
    ("真值 if 混合 int<float", "double a=0.5; int i=-1; int r=0; if(i<a)r=1; printf(\"%d\\n\",r);", "1"),
]


def run_checks(cc):
    d = tempfile.mkdtemp(prefix="b4b_", dir=os.path.join(R, "tmp"))
    for idx, (tag, body, want) in enumerate(CASES):
        status, val = compile_run_printf(cc, body, d, "c%d" % idx)
        emit("E%d %s → %s" % (idx, tag, want),
             status == "ok" and val == want,
             "status=%s val=%r want=%s" % (status, str(val)[:80], want))


def mutation_selfcheck():
    """六变异真红（rel 两组 + truth 放行 + 裸真值两组 + &&/|| 放行）。"""
    src = open(CCSRC, encoding="utf-8", errors="replace").read()
    # 每个变异精确改判据使其功能失效（保留编译结构）
    brf_old = "if(float_truth_ok(op, expr_type_adt(c->l), expr_type_adt(c->r))){\n                int d=eval(c);                              /* 0/1，落 CG.TPOOL[base] */\n                emit_branch(\"BEQ\", d, ZERO, lbl);"
    brf_new = "if(0){\n                int d=eval(c);\n                emit_branch(\"BEQ\", d, ZERO, lbl);"
    brt_old = "if(float_truth_ok(op, expr_type_adt(c->l), expr_type_adt(c->r))){\n                int d=eval(c);                              /* 0/1 */\n                emit_branch(\"BNE\", d, ZERO, lbl);"
    brt_new = "if(0){\n                int d=eval(c);\n                emit_branch(\"BNE\", d, ZERO, lbl);"
    fsem_old = ('if(f>0 && !((!strcmp(n->s,"!")||!strcmp(n->s,"-"))\n'
                '                    && float_truth_ok(NULL,expr_type_adt(n->e),NULL))\n'
                '                && !float_neg_ok)')
    fsem_new = ('if(f>0 && !(!strcmp(n->s,"!")\n'
                '                    && float_truth_ok(NULL,expr_type_adt(n->e),NULL)))'
                '  /* mutation: negative release removed */')
    naked_false = 'if(float_truth_ok(NULL, expr_type_adt(c), NULL)){\n        int d=emit_ftruth(v, base);\n        emit_branch("BEQ", d, ZERO, lbl);'
    naked_true = 'if(float_truth_ok(NULL, expr_type_adt(c), NULL)){\n        int d=emit_ftruth(v, base);\n        emit_branch("BNE", d, ZERO, lbl);'
    logic_old = "if(float_logic_ok) return 0;"
    mutants = [
        ("删 gen_brfalse 浮点 rel", src.replace(brf_old, brf_new, 1), "S1"),
        ("删 gen_brtrue 浮点 rel", src.replace(brt_old, brt_new, 1), "S2"),
        ("删 fsem truth 放行", src.replace(fsem_old, fsem_new, 1), "S3"),
        ("删 gen_brfalse 裸真值", src.replace(naked_false, "if(0){\n        int d=emit_ftruth(v, base);\n        emit_branch(\"BEQ\", d, ZERO, lbl);", 1), "S4"),
        ("删 gen_brtrue 裸真值", src.replace(naked_true, "if(0){\n        int d=emit_ftruth(v, base);\n        emit_branch(\"BNE\", d, ZERO, lbl);", 1), "S5"),
        ("删 fsem &&/|| 真值放行", src.replace(logic_old, "if(0) return 0;", 1), "S6"),
    ]
    results = []
    d = tempfile.mkdtemp(prefix="b4bred_", dir=os.path.join(R, "tmp"))
    for tag, mutated, want_re in mutants:
        changed = mutated != src
        if not changed or mutated == src:
            results.append((tag, False, "变异未改动源码"))
            continue
        safe = re.sub(r"\W", "_", tag)[:24]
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
        global _EMIT_SINK
        _EMIT_SINK = []
        audit_text(mutated)
        struct_hit = any((not ok) and re.search(want_re, name) for name, ok, _ in _EMIT_SINK)
        _EMIT_SINK = None
        e2e_red = 0
        for idx, (ct, body, want) in enumerate(CASES):
            status, val = compile_run_printf(exe, body, d, "red_%s_%d" % (safe[:8], idx))
            if not (status == "ok" and val == want):
                e2e_red += 1
        # S4/S5 裸真值变异后端到端不红是**语义等价**实证：TF45 raw=0 唯一
        # 对应 +0.0，整数 SLTU 对非零 raw 与 (a!=0.0) 同值；只有 -0.0
        # （属 B4-c 范围）才区分。这两笔靠结构判据转红即算命中，与 B4-a
        # 防御性判据同口径——判据检查具体实现串，变异改掉它必红。
        # S4/S5（裸真值）与 S3（fsem 放行判据）的变异靠结构判据转红：
        # S4/S5 是语义等价（SLTU 与 FEQ 在无 -0.0 输入时同值）；S3 的 fsem 放行
        # 在本锁 CASES（减法构造负值，无一元负直接形态）下端到端不敏感——
        # 一元负拒绝的端到端红由 tests/cc_fneg.py --red 承担（16/16 红）。
        # S1（gen_brfalse 浮点 rel）是 legacy 路径：撤 TRV_HIR_EXPR=0 逃生舱后
        # 默认 IR 唯一路径不执行 gen_brfalse，端到端不可能红；保留结构判据锁实现锚点
        # （2026-12-24 W5.2 A4b 登记；已知盲区不再悬空）。
        structural_only = want_re in ("S1", "S3", "S4", "S5")
        caught = struct_hit and (structural_only or e2e_red > 0)
        note = (" (S1 legacy 路径默认 IR 不执行，结构锁定)" if want_re == "S1"
                else " (语义等价，结构判据)" if structural_only else "")
        results.append((tag, caught,
                        "struct=%s e2e_red=%d%s" % (struct_hit, e2e_red, note)))
    return results


def main():
    cc = build_host_cc()
    if "--red" in sys.argv:
        muts = mutation_selfcheck()
        ok = all(c for _, c, _ in muts)
        print("红自证：变异命中 %d/%d" % (sum(1 for _, c, _ in muts if c), len(muts)))
        for tag, caught, detail in muts:
            print("  %-28s %s  %s" % (tag, "抓到" if caught else "未命中", detail))
        print("RESULT %s %d/%d" % ("PASS" if ok else "FAIL",
                                   sum(1 for _, c, _ in muts if c), len(muts)))
        return 0 if ok else 1
    audit_text(open(CCSRC, encoding="utf-8", errors="replace").read())
    run_checks(cc)
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
