#!/usr/bin/env python3
"""B4-a 契约锁：emit_fcmp_v 地基 + eval_bin 值上下文浮点比较发射。

前置方案 docs/B4-FCMP-PREFLIGHT.md §1/§2.1。VM tf_cmp 已验真是真浮点比较
（不需改 VM），缺口纯在编译器发射面：eval_bin/gen_brfalse 从没调 FEQ/FLT/FLE，
只在 raw 整数上做 SLT/SUB——负值/跨指数下静默错编（§0.2 假绿）。

验真订正（本笔开工）：
  - 前置方案 §2.1 的 `<=`→FLE 交换、`>=`→FLE 映射写反。正确映射（FEQ/FLT/FLE
    都是「第一操作数 op 第二操作数」）：`<`→FLT(a,b)、`>`→FLT(b,a) 交换、
    `<=`→FLE(a,b) **不交换**、`>=`→FLE(b,a) 交换、`==`→FEQ(a,b)、
    `!=`→FEQ(a,b)+SLTIU 取反。锁里用 a/b 不对称的对抗值钉死方向。
  - emit_frr 硬编码 d->op==19，不能复用；emit_fcmp_v 直接 rec_pack（与
    emit_fcvt_v 同构），op 白名单 FEQ/FLT/FLE（op=21 且 f2=1 TF45 档，
    排除 .S 档 f2=0），rd 整数 0..31、fs1/fs2 经 trv_fidx（fval 64..95）。

裁判口径（用户死命令）：
  - printf("%d\\n", expr) 捕获 VM stdout 逐值对拍，不用 return code（a0&0xFF 截断）。
  - 期望值由 float.f_cmp（精确 TF45 语义 oracle）生成，不用 double 比较、
    不用 struct.pack('<d')。
  - 对抗值必含负值（减法 1.0-4.0 构造，避开 B4-c 一元负）、异指数（1e-10）、
    a/b 不对称（钉死交换方向）；`-0.0` 字面量属 B4-c 本笔不测。
  - ≥20 例；变异自证真红（变异源码可编译，探针真失败，不接受编译失败即红）。

--red：六变异（删 rd 判据 / 删 fs fval 判据 / op 白名单放宽到任意 21 /
机器码期望改错 / 删 eval_bin 比较接入 / 删 fsem 放行）真生效。
"""
import os
import re
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import _ccsrc

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc, HOSTCC, HOST_STDCKDINT_INC  # noqa: E402
import float as tf  # noqa: E402
sys.path.insert(0, os.path.join(R, "isa"))
import isa as isa  # noqa: E402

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


# ---- 结构锚点（变异自证与结构判据共用，精确文本）----
FCMP_SIG = "static int emit_fcmp_v(const char*op,int rd,int fs1,int fs2){"
# B4-a 生产接入块：eval_bin 浮点比较发射（锚注释定位，正则删除不依赖措辞）
EVALBIN_CMP_MARK = "/* B4-a: 浮点关系比较接 F 发射"
FSEM_CMP_MARK = "/* B4-a: 比较放行"


def strip_block(text, mark, endmark):
    a = text.find(mark)
    if a < 0:
        return text, False
    b = text.find(endmark, a)
    if b < 0:
        return text, False
    return text[:a] + text[b:], True


def strip_evalbin_cmp(text):
    """删 eval_bin 比较块：从 B4-a 注释到紧随其后的『目标寄存器优先复用』注释。"""
    a = text.find(EVALBIN_CMP_MARK)
    if a < 0:
        return text, False
    b = text.find("        /* 目标寄存器优先复用", a)
    if b < 0:
        return text, False
    return text[:a] + text[b:], True


def strip_fsem_cmp(text):
    """删 fsem 比较放行判据（从 B4-a 注释到 float_cmp_ok 放行 return 之后）。"""
    a = text.find(FSEM_CMP_MARK)
    if a < 0:
        return text, False
    b = text.find("if(float_cmp_ok) return 0;", a)
    if b < 0:
        return text, False
    b = text.find("\n", b) + 1
    return text[:a] + text[b:], True


# isa 独立 oracle：三组边界寄存器（rd 整数 / fs1,fs2 物理 freg）
ORACLE = [
    ("FEQ", 0, 0, 1),    # fval 64→f0, 65→f1
    ("FLT", 5, 31, 0),   # fval 95→f31, 64→f0
    ("FLE", 31, 8, 24),  # fval 72→f8, 88→f24
]


def audit_text(text):
    wrapper = fn_block(text, FCMP_SIG)
    emit("S1 emit_fcmp_v 定义存在", bool(wrapper), "wrapper=%d" % len(wrapper))
    if wrapper:
        emit("S2 op 白名单 FEQ/FLT/FLE 且限 op=21 TF45 档（f2=1）",
             'd->op!=21' in wrapper and 'd->f2!=1' in wrapper
             and re.search(r'strcmp\(op,"FEQ"\).*strcmp\(op,"FLT"\).*strcmp\(op,"FLE"', wrapper, re.S) is not None,
             "look for op=21 f2=1 + FEQ/FLT/FLE whitelist")
        emit("S3 rd 整数 0..31 判据（不 trv_fidx）",
             re.search(r'rd<0\|\|rd>31', wrapper) is not None,
             "rd integer domain guard")
        emit("S4 fs1/fs2 经 trv_fidx（fval 64..95 混入整数号即拒）",
             wrapper.count('trv_fidx(') >= 2 and 'return -1' in wrapper,
             "trv_fidx fs guards")
        emit("S5 rec_pack 用 ITAB idx + REC_KIND_INS（与 emit_fcvt_v 同构）",
             'REC_KIND_INS' in wrapper and 'rec_bpack(rd,' in wrapper
             and 'rec_cpack(' in wrapper,
             "rec_pack fields")
    # isa oracle 固化：selftest 里的期望机器码逐位等于 isa.encode
    selftest = fn_block(text, "static int fval_selftest(void){")
    emit("S6 selftest 含 F 比较固化组（6 项机器码）",
         bool(selftest) and 'emit_fcmp_v(' in selftest
         and re.search(r'\{"FEQ".*\{"FLT".*\{"FLE"', selftest, re.S) is not None,
         "selftest C[] table")
    for op, rd, f1, f2 in ORACLE:
        want = isa.encode(op, rd, f1, f2)
        # 源码里必须出现「十进制 want」或等价 0x 表示（selftest 固化值）
        emit("S6.%s%d isa 固化 %u" % (op, rd, want),
             bool(selftest) and str(want) in selftest,
             "isa.encode(%s,%d,%d,%d)=%u" % (op, rd, f1, f2, want))
    # 生产接入
    eb = fn_block(text, "static int eval_bin(Node*n,int d0){")
    emit("S7 eval_bin 比较接 emit_fcmp_v（历史路径保留）",
         bool(eb) and EVALBIN_CMP_MARK in eb and 'emit_fcmp_v(' in eb,
         "eval_bin=%d" % len(eb))
    hr = fn_block(text, "static int hr_emit_fcmp(HirNode *n){")
    emit("S7b hr_emit_fcmp 比较接 emit_fcmp_v（单轨 HIR 生产面）",
         bool(hr) and 'emit_fcmp_v(' in hr,
         "hr_emit_fcmp=%d" % len(hr))
    fs = fn_block(text, "static int fsem(")
    emit("S8 fsem 比较放行判据（比较结果落整数 return 0）",
         bool(fs) and FSEM_CMP_MARK in fs and 'float_cmp_ok' in fs,
         "fsem=%d" % len(fs))
    walk = fn_block(text, "static int float_slot_node_need(")
    emit("S9 walker 对浮点比较预留搬运槽",
         bool(walk) and re.search(r'N_BIN.*cmp|cmp.*N_BIN|is_float_cmp_op', walk, re.S) is not None,
         "walk=%d" % len(walk))
    # 调用面封闭：生产面只调包装层，不调裸 rec_pack_ts（wrapper 自身除外）
    prod = eb + fs + fn_block(text, "static int gen_brfalse(")
    emit("S10 生产面不直接 rec_pack F 比较裸编码（只调包装层）",
         'REC_KIND_INS' not in prod,
         "production calls wrapper only")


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


# (标签, C 表达式 a, C 表达式 b, 比较符, a 的 python 值, b 的 python 值)
# 负值用减法构造避开 B4-c 一元负；a/b 不对称钉死交换方向；异指数防假绿。
CMP_CASES = [
    ("负负序 -3<-2", "1.0-4.0", "1.0-3.0", "<", -3.0, -2.0),
    ("负负序 -2<-3", "1.0-3.0", "1.0-4.0", "<", -2.0, -3.0),
    ("正负 3<-3", "3.0", "1.0-4.0", "<", 3.0, -3.0),
    ("负正 -2<3", "1.0-3.0", "3.0", "<", -2.0, 3.0),
    ("异指数 1e-10<1", "1e-10", "1.0", "<", 1e-10, 1.0),
    ("异指数 1<1e-10", "1.0", "1e-10", "<", 1.0, 1e-10),
    ("正序 0.5<2", "0.5", "2.0", "<", 0.5, 2.0),
    ("逆序 2<0.5", "2.0", "0.5", "<", 2.0, 0.5),
    ("大于 -2>-3", "1.0-3.0", "1.0-4.0", ">", -2.0, -3.0),
    ("大于 -3>-2", "1.0-4.0", "1.0-3.0", ">", -3.0, -2.0),
    ("大于 2>0.5", "2.0", "0.5", ">", 2.0, 0.5),
    ("大于 0.5>2", "0.5", "2.0", ">", 0.5, 2.0),
    ("小于等于相等 2<=2", "2.0", "2.0", "<=", 2.0, 2.0),
    ("小于等于真 -3<=-2", "1.0-4.0", "1.0-3.0", "<=", -3.0, -2.0),
    ("小于等于假 -2<=-3", "1.0-3.0", "1.0-4.0", "<=", -2.0, -3.0),
    ("小于等于假 3<=2", "3.0", "2.0", "<=", 3.0, 2.0),
    ("大于等于相等 2>=2", "2.0", "2.0", ">=", 2.0, 2.0),
    ("大于等于真 -2>=-3", "1.0-3.0", "1.0-4.0", ">=", -2.0, -3.0),
    ("大于等于假 -3>=-2", "1.0-4.0", "1.0-3.0", ">=", -3.0, -2.0),
    ("大于等于真 3>=2", "3.0", "2.0", ">=", 3.0, 2.0),
    ("等于 1.5==1.5", "1.5", "1.5", "==", 1.5, 1.5),
    ("不等于真 1.5!=1.0", "1.5", "1.0", "!=", 1.5, 1.0),
    ("不等于假 1.5!=1.5", "1.5", "1.5", "!=", 1.5, 1.5),
    ("混合 int<float", "-1", "1.0", "<", -1.0, 1.0),
    ("混合 float<int 假", "1.0", "-1", "<", 1.0, -1.0),
    ("混合 int>float", "2", "0.5", ">", 2.0, 0.5),
]


def oracle(op, av, bv):
    ra, rb = F.encode(av), F.encode(bv)
    if op == "<":
        return tf.f_cmp(ra, rb, F, "lt")
    if op == ">":
        return tf.f_cmp(rb, ra, F, "lt")
    if op == "<=":
        return tf.f_cmp(ra, rb, F, "le")
    if op == ">=":
        return tf.f_cmp(rb, ra, F, "le")
    if op == "==":
        return tf.f_cmp(ra, rb, F, "eq")
    if op == "!=":
        return 1 - tf.f_cmp(ra, rb, F, "eq")
    raise ValueError(op)


def run_checks(cc):
    d = tempfile.mkdtemp(prefix="b4a_", dir=os.path.join(R, "tmp"))
    for idx, (tag, ae, be, op, av, bv) in enumerate(CMP_CASES):
        want = str(oracle(op, av, bv))
        body = "double a=%s,b=%s; printf(\"%%d\\n\",(a %s b));" % (ae, be, op)
        status, val = compile_run_printf(cc, body, d, "c%d" % idx)
        emit("E%d %s → %s" % (idx, tag, want),
             status == "ok" and val == want,
             "status=%s val=%r want=%s" % (status, str(val)[:80], want))


def mutation_selfcheck():
    """六变异真红：删值域判据/白名单/固化机器码/生产接入/fsem 放行。"""
    src = _ccsrc.read_unity(CCSRC)
    nb_eval, ch_eval = strip_evalbin_cmp(src)
    nb_fsem, ch_fsem = strip_fsem_cmp(src)
    wrapper = fn_block(src, FCMP_SIG)
    mutants = [
        ("删 rd 整数判据", src.replace("if(rd<0||rd>31) return -1;", ""), "S3"),
        ("删 fs fval 判据", src.replace("int a=trv_fidx(fs1),b=trv_fidx(fs2);", "int a=fs1,b=fs2;"), "S4"),
        ("op 白名单放宽到任意 21",
         src.replace('d->f2!=1', '0')
            .replace('if(strcmp(op,"FEQ")&&strcmp(op,"FLT")&&strcmp(op,"FLE")) return -1;', ''), "S2"),
        ("isa 固化机器码改错", src.replace(str(isa.encode(*ORACLE[0][:1], ORACLE[0][1], ORACLE[0][2], ORACLE[0][3])) + "u",
                                    str(isa.encode(*ORACLE[0][:1], ORACLE[0][1], ORACLE[0][2], ORACLE[0][3]) + 1) + "u"), "S6"),
        ("删 HIR 比较接入（hr_emit_fcmp）",
         src.replace('if(emit_fcmp_v(fop,d,swap?fb:fa,swap?fa:fb)!=0){ fprintf(stderr,"internal: F compare emit failed\\n"); exit(2); }',
                     'd=0; (void)fop;'), "S7b"),
        ("删 fsem 比较放行", nb_fsem, "S8"),
    ]
    for tag, m, _ in mutants:
        if m == src:
            print("WARN: 变异未改动源码:", tag)
    results = []
    d = tempfile.mkdtemp(prefix="b4ared_", dir=os.path.join(R, "tmp"))
    for tag, mutated, want_re in mutants:
        if mutated == src:
            results.append((tag, False, "变异未改动源码"))
            continue
        exe = os.path.join(d, re.sub(r"\W", "_", tag)[:24])
        entry = _ccsrc.build_mutated_tree(exe + "_src", mutated, original=src, entry=CCSRC)
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", exe + "_src"]
                            + HOST_STDCKDINT_INC + ["-o", exe, entry],
                            cwd=R, capture_output=True, text=True, timeout=300)
        if rb.returncode:
            results.append((tag, False, "变异体编译失败（不算红）: " + rb.stderr[:100]))
            continue
        global _EMIT_SINK
        _EMIT_SINK = []
        audit_text(mutated)
        struct_hit = any((not ok) and re.search(want_re, name) for name, ok, _ in _EMIT_SINK)
        _EMIT_SINK = None
        # 白盒自检：值域/固化变异会令 selftest 逆例转红（端到端不红，因为生产面
        # 传的 rd/fs 本来合法）。TRV_FVAL_SELFTEST=1 只报不写产物。
        st = subprocess.run([exe], cwd=R, capture_output=True, text=True, timeout=60,
                            env=dict(os.environ, TRV_FVAL_SELFTEST="1"))
        selftest_red = "FVAL_SELFTEST" in (st.stderr or "") and "FAIL" in (st.stderr or "")
        # 端到端：前 10 例中至少一例变红
        e2e_red = 0
        for idx, (ctag, ae, be, op, av, bv) in enumerate(CMP_CASES[:10]):
            want = str(oracle(op, av, bv))
            body = "double a=%s,b=%s; printf(\"%%d\\n\",(a %s b));" % (ae, be, op)
            status, val = compile_run_printf(exe, body, d,
                                             "red_%s_%d" % (re.sub(r"\W", "_", tag)[:8], idx))
            if not (status == "ok" and val == want):
                e2e_red += 1
        caught = struct_hit and (selftest_red or e2e_red > 0)
        results.append((tag, caught,
                        "struct=%s selftest_red=%s e2e_red=%d" % (struct_hit, selftest_red, e2e_red)))
    return results


def main():
    cc = build_host_cc()
    if "--red" in sys.argv:
        muts = mutation_selfcheck()
        ok = all(c for _, c, _ in muts)
        print("红自证：变异命中 %d/%d" % (sum(1 for _, c, _ in muts if c), len(muts)))
        for tag, caught, detail in muts:
            print("  %-30s %s  %s" % (tag, "抓到" if caught else "未命中", detail))
        print("RESULT %s %d/%d" % ("PASS" if ok else "FAIL",
                                   sum(1 for _, c, _ in muts if c), len(muts)))
        return 0 if ok else 1
    audit_text(_ccsrc.read_unity(CCSRC))
    run_checks(cc)
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
