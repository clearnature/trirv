#!/usr/bin/env python3
"""门禁 B3-4/U1-1：浮点字面量的三进制原生解析（十进制输入文本 → TF40 raw）。

路线修正（2026-12-12，用户裁决）：本项目三进制/十二进制原生，无二进制/十进制执行层。
字面量解析**不得**引入 binary64 位模式作中间件（旧错误路线：文本→binary64→trv_tf40_enc_bits），
改用纯整数走位：字符累加 → ×10^k / ÷10^k → ×3 归一化 → 取 3^29 尾数舍入 → 直接 TF40 raw。
全程整数，无浮点关键字、无 binary64、无 struct.pack。

B4.5-0′（2026-12-13，用户裁决升级为架构级重写，DEF-FPARSE-01）：实现只剩 cc/declit.c 一份
（本文件与 libc 各 #include 一次）；判据只剩 tests/_tf40_dec.py 一份。此前的两样都是转写：
U1-1 的解析器是 uint64 累加器 + 80 limb 的 TriBn，本套件的 Fraction oracle 只取 20 位、进位行 x += 1
——实现错了它跟着错，于是这套锁全绿而实现带病。

四段：
  1. 源码文本锁：转换链无 binary64/IEEE754 + 纯整数走位特征 + 词法/语义层解封；S1–S8 结构判据
     复用 G-FLOAT-PARSE 同构锁（tests/cc_fparse_edge.audit），不另抄一份
  2. 共享判据复算 15 组固化期望（防期望表自身写错）+ 进位 / 20 位两条事实
  3. C 侧 tfparse_selftest（编译器自检表）全绿
  4. 端到端：double x = lit 编过 + VM 读回 9 tryte 逐位对拍
  --red：源码文本变异真生效 → 命中对应断言（不靠编译失败偷懒）。
"""
import os
import re
import subprocess
import sys
from fractions import Fraction

import _bootstrap
import _ccsrc
import _tf40_dec as D                    # 共享判据：十进制文本 → TF40 raw 的精确有理数舍入，只做数学
import cc_fparse_edge as L         # G-FLOAT-PARSE 同构锁：S1–S8 的源码结构判据在这里复用
from _build_cache import HOSTCC, CCSRC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
C_SRC = os.path.join(ROOT, CCSRC)
K_SRC = L.KERNEL                         # cc/declit.c——唯一实现

# 固化期望（2026-12-12 生成；B4.5-0′ 起由共享判据 tests/_tf40_dec.py 独立复算，见 §2）
# raw = sign*3^39 + E*3^29 + q（TF40 布局，q ∈ [3^28, 3^29)），由精确有理数正确舍入得到，非 struct.pack
ORACLE = [
    ("1.5", 2026277576509488134),
    ("0.5", 2026208946132123251),
    ("1.0", 2026266138113260653),
    ("1.", 2026266138113260653),
    ("2.5", 2026300453301943095),
    ("0.1", 2026099137528339438),
    ("1e5", 2026968307143354522),
    ("1.5e-3", 2025856494829165894),
    ("3.141592653589793", 2026335848219208643),
    ("100.0", 2026546025783913324),
    ("0.75", 2026226103726464471),
    ("1e-5", 2025528852721322169),
    ("1e10", 2027681478868103352),
    ("123.456", 2026552650451121022),
    ("0.0", 0),
]

PASS = 0
FAIL = 0


def check(name, ok):
    global PASS, FAIL
    if ok:
        PASS += 1
        print("PASS", name)
    else:
        FAIL += 1
        print("FAIL", name)


def strip_c(src):
    return re.sub(r'/\*.*?\*/', '', src, flags=re.S)


def fn_block(text, sig):
    """跳过前向声明，定位真正的函数体（签名后 { ... } 配平）。"""
    start = 0
    while True:
        i = text.find(sig, start)
        if i < 0:
            return ""
        b = text.find("{", i + len(sig))
        semi = text.find(";", i + len(sig))
        if b > 0 and (semi < 0 or b < semi):
            break
        start = i + len(sig)
    depth = 0
    j = b
    while j < len(text):
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                return text[i:j + 1]
        j += 1
    return text[i:i + 4000]


def case_block(text, marker):
    i = text.find(marker)
    if i < 0:
        return ""
    j = text.find("case ", i + len(marker))
    return text[i:j if j > 0 else i + 600]


def audit_text(src, kernel=None, sink=None):
    """§1 源码文本判据，纯内存字符串，可被 --red 变异注入（src = 编译器，kernel = cc/declit.c）。
    sink 给定时用它收集 (name, ok)，静默不打印（供变异自证）。"""
    emit = sink if sink is not None else (lambda n, o: check(n, o))
    kernel = L.rd(K_SRC) if kernel is None else kernel              # 基线上内核文件不存在 → 空串，判据照常判红
    nc = strip_c(src)
    nk = L.strip_c(kernel)                                   # 注释 / 字符串 / 字符字面量一并剥掉
    emit("1 存在 trv_dec_to_tf40 解析函数（十进制文本→TF40 raw）",
         re.search(r'static\s+tri_uw\s+trv_dec_to_tf40\s*\(', nc) is not None)
    body = fn_block(nc, "static tri_uw trv_dec_to_tf40(")
    whole = body + nk
    emit("1 解析函数体与内核无 binary64/IEEE754/struct 痕迹",
         bool(body) and not re.search(r'binary64|IEEE|struct\.pack|0x3[fF][fF]8|0x1p', whole, re.I))
    emit("1 解析函数体与内核无浮点类型关键字与浮点字面量（ADR-50 零浮点锁）",
         bool(body) and not re.search(r'\b(double|float|long\s+double)\b|\d+\.\d+[fFlL]?', whole))
    emit("1 走位算法含 ×3 归一化（trv_dl_mul_pow3）", "trv_dl_mul_pow3(" in nk)
    emit("1 走位算法含 10^k 分块（trv_dl_mul_pow10）", "trv_dl_mul_pow10(" in nk)
    emit("1 走位算法含 3^28 / 3^29 尾数归一化与半升舍入（TRV_DL_P28 / TRV_DL_P29 / TRV_DL_TIE_UP）",
         "TRV_DL_P28" in nk and "TRV_DL_P29" in nk and "TRV_DL_TIE_UP" in nk)
    for sid, name, ok, detail in L.audit(dict(cc=src, kernel=kernel, libc=L.rd(L.LIBC_SRC),
                                              cc_path=C_SRC, kernel_path=K_SRC, libc_path=L.LIBC_SRC)):
        emit(name, ok)
    # 十进制主路径解封；hex-float（base==16）保留拒绝（语义不同，防静默错编，U3 再实现）
    emit("1 十进制浮点字面量主路径解封（hex-float 保留拒绝）",
         't.s=TRV_FLT_MARK; t.kind=TK_NUM' in nc
         and 'if(base==16){ float_guard(lex_loc(),"literal"' in nc)
    etb = case_block(fn_block(nc, "static Type *expr_type_calc("), "case N_NUM:")
    emit("1 expr_type_calc 的 N_NUM 块识别浮点标记（块内 FLT_MARK/float 判据）",
         bool(etb) and re.search(r'FLT_MARK|FLT|is_float|float', etb) is not None)
    fsb = case_block(fn_block(nc, "static int fsem("), "case N_NUM:")
    emit("1 fsem 的 N_NUM 不再与 N_STR 并列恒 return 0（浮点性单独判）",
         bool(fsb) and 'N_STR' not in fsb.split('return')[0]
         and re.search(r'FLT_MARK|float|FLT|is_float', fsb) is not None)


def _silent_check(acc, name, ok):
    acc.append((name, ok))


def red_selfcheck(base):
    """源码文本变异：真生效 → audit_text → 必命中对应断言（不靠编译失败偷懒）。
    命中判据产生的 FAIL 是预期红，用独立计数，不污染全局 PASS/FAIL。"""
    vpass = [0]
    vfail = [0]

    def vcheck(name, ok):
        if ok:
            vpass[0] += 1
            print("PASS", name)
        else:
            vfail[0] += 1
            print("FAIL", name)

    ksrc = L.rd(K_SRC)
    specs = [
        ("删 ×3 归一化", "trv_dl_mul_pow3(", "TRV_MUL3_GONE(", "kernel", ["走位算法含 ×3 归一化"]),
        ("删 10^k 分块", "trv_dl_mul_pow10(", "TRV_MUL10_GONE(", "kernel", ["走位算法含 10^k 分块"]),
        ("有效数字进大数改回定宽累加器（同构锁 R1）", None, None, "kernel", ["S1 有效数字逐位进大数"]),
        ("重引 binary64 标识符（违规中间件，代码级非注释）",
         "static tri_uw trv_dec_to_tf40(const char *s,int len){",
         "static tri_uw trv_dec_to_tf40(const char *s,int len){ int binary64_bridge=0;", "cc",
         ["无 binary64/IEEE754"]),
        ("词法十进制主路径重新拒绝字面量",
         "t.s=TRV_FLT_MARK; t.kind=TK_NUM; tok_push(t); p=g; continue;",
         "t.kind=TK_ERR; t.s=\"<error>\"; tok_push(t); p=g; continue;", "cc",
         ["十进制浮点字面量主路径解封"]),
        ("expr_type_calc 去掉浮点标记识别",
         "if(n->s&&!strcmp(n->s,TRV_FLT_MARK)) return type_basic(CX.types,TY_DOUBLE);", "", "cc",
         ["expr_type_calc 的 N_NUM 块识别浮点标记"]),
        ("fsem N_NUM 恢复恒 return 0",
         "case N_NUM: return (n->s&&!strcmp(n->s,TRV_FLT_MARK))?1:0;",
         "case N_NUM: case N_STR: return 0;", "cc",
         ["fsem 的 N_NUM 不再与 N_STR 并列"]),
    ]
    for tag, old, new, target, want_fail in specs:
        src, kernel = base, ksrc
        if target == "kernel" and old is None:                 # 复用同构锁 R1 的三处替换
            for o, n in L.MUTATIONS[0]["subs"]:
                kernel = kernel.replace(o, n)
        elif target == "kernel":
            kernel = kernel.replace(old, new)                  # 全量替换：函数体多处，只换一处命中不了判据
        else:
            src = src.replace(old, new)
        vcheck("红 %s：变异真生效" % tag, (src, kernel) != (base, ksrc))
        if (src, kernel) == (base, ksrc):
            continue
        acc = []
        audit_text(src, kernel, sink=lambda n, o: acc.append((n, o)))
        failed = [n for n, ok in acc if not ok]
        hit = any(w in n for n in failed for w in want_fail)
        vcheck("红 %s：命中判据" % tag, hit)

    print("\n--red 变异自证：%d PASS / %d FAIL" % (vpass[0], vfail[0]))
    return vfail[0]


def main():
    global PASS, FAIL
    red = '--red' in sys.argv
    src = _ccsrc.read_unity(C_SRC)

    if red:
        return red_selfcheck(src)

    audit_text(src)

    # §2 共享判据独立复算固化期望（防期望表自身写错）+ 两条 U1-1 时期算不对的事实
    bad = [s for s, want in ORACLE if D.judge(s) != want]
    check("2 共享判据 tests/_tf40_dec.py 复算 15 组期望值全一致（禁 struct.pack）", not bad)
    check("2 零字面量 0.0 的判据为 +0、-0.0 为 PSN", D.judge("0.0") == 0 and D.judge("-0.0") == D.PSN)
    p28, p29 = D.P33, D.P34
    check("2 判据事实：3^34 − 0.4 舍入到 3^34 本身（TF40 下方格距 3^6=729，0.4 远小于半格；U1-1 时期进位方向写反，oracle 同错）",
          D.judge("16677181699666568.6") == p28 + (29524 + 34) * p29)
    check("2 判据事实：20 位有效数字不回绕（2^64 本身有限）",
          D.judge("18446744073709551616.0") not in (0, 3 ** 44))

    # §3 C 侧 tfparse_selftest
    exe = build_host_cc()
    r = subprocess.run([exe], capture_output=True, text=True,
                       env={**os.environ, 'TRV_FPARSE_SELFTEST': '1'}, timeout=120)
    out = r.stdout + r.stderr
    mm = re.search(r'F40PARSE_SELFTEST\s+(\d+)/(\d+)', out)
    check("3 C 侧 tfparse_selftest 存在且全绿", mm is not None and mm.group(1) == mm.group(2))
    if mm:
        check("3 C 侧 tfparse_selftest 覆盖 ≥ 15 组（B4.5-0′ 起含进位 / 20 位 / 分隔符 / 值域 / 百位 / 尾部）",
              int(mm.group(2)) >= 27)

    # §4 端到端：编过 + VM 读回 9 tryte 逐位对拍
    d = _bootstrap.run_dir()
    e2e_bad = []
    for lit, want in ORACLE:
        trytes = []
        t = want
        for _ in range(9):
            trytes.append(t % 243)
            t //= 243
        lines = ["int main(void){", "double x = %s;" % lit,
                 "unsigned char *p = (unsigned char*)&x;", "int bad=0;"]
        for i, tv in enumerate(trytes):
            lines.append("  if(p[%d]!=%d) bad++;" % (i, tv))
        lines += ["  return bad;", "}"]
        csrc = _bootstrap.scratch("u1parse", "e.c")
        trv = _bootstrap.scratch("u1parse", "e.trv")
        open(csrc, "w").write("\n".join(lines))
        c = subprocess.run([exe, csrc, trv], capture_output=True, text=True, timeout=60)
        if c.returncode != 0:
            e2e_bad.append("%s(compile)" % lit)
            continue
        run = subprocess.run([VM, trv], cwd=ROOT, capture_output=True, text=True, timeout=60)
        if run.returncode != 0:
            e2e_bad.append("%s(vm=%d)" % (lit, run.returncode))
    check("4 端到端 15 组字面量 raw 经 VM 逐 tryte 与 oracle 一致（编过+运行）", not e2e_bad)

    print("\n%d PASS / %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == '__main__':
    sys.exit(main())
