#!/usr/bin/env python3
"""门禁 B3-4/U1-1：浮点字面量的三进制原生解析（十进制输入文本 → TF45 raw）。

路线修正（2026-12-12，用户裁决）：本项目三进制/十二进制原生，无二进制/十进制执行层。
字面量解析**不得**引入 binary64 位模式作中间件（旧错误路线：文本→binary64→trv_tf45_enc_bits），
改用照搬 libc-musl/musl_tri/strtod_tri.c 的纯整数走位：字符累加 → base-10^N → ×3 归一化
→ 终除到 3^34 尾数 → 直接 TF45 raw。全程整数，无浮点关键字、无 binary64、无 struct.pack。

四段：
  1. 源码文本锁（走位链无 binary64/IEEE754 + 纯整数走位特征 + 三缺口解封）
  2. C 侧 tfparse_selftest：15 组文本经 trv_dec_to_tf45 与 D3 Fraction oracle 固化期望逐位一致
  3. Python Fraction oracle 独立复算（禁 struct.pack）固化期望（防期望表自身写错）
  4. 端到端：double x = lit 编过 + VM 读回 9 tryte 逐位对拍
  --red：源码文本变异真生效 → 命中对应断言（不靠编译失败偷懒）。
"""
import os
import re
import subprocess
import sys
from fractions import Fraction

import _bootstrap
from _build_cache import HOSTCC, CCSRC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
C_SRC = os.path.join(ROOT, CCSRC)

# D3 Fraction oracle 固化期望（generated from oracle_strtod, 2026-12-12）
# raw = sign*3^44 + E*3^34 + M（TF45 布局），由精确有理数正确舍入得到，非 struct.pack
ORACLE = [
    ("1.5", 492385451091805616441),
    ("0.5", 492368773910105949872),
    ("1.0", 492382671561522338679),
    ("1.", 492382671561522338679),
    ("2.5", 492391010152372171964),
    ("0.1", 492342090419386483361),
    ("1e5", 492553298635835148846),
    ("1.5e-3", 492283128243487312206),
    ("3.141592653589793", 492399611117267700240),
    ("100.0", 492450684265490937732),
    ("0.75", 492372943205530866514),
    ("1e-5", 492203511211281287009),
    ("1e10", 492726599364949114536),
    ("123.456", 492452294059622408428),
    ("0.0", 0),
]

_P34 = 3 ** 34
_P33 = 3 ** 33


def _exact_round(num, den):
    if num == 0:
        return 0
    x = 0
    k = max(0, (num.bit_length() - den.bit_length()) * 6309 // 10000 - 33)
    if k:
        den *= 3 ** k
        x -= k
    while num >= den * _P34:
        den *= 3
        x -= 1
    while num < den * _P33:
        num *= 3
        x += 1
    q, r = divmod(num, den)
    if 2 * r >= den:
        q += 1
    if q >= _P34:
        q = _P33
        x += 1
    return q + (29524 + 33 - x) * _P34


def _oracle(s):
    neg = False
    s = s.lstrip()
    if s[:1] == '-':
        neg = True
        s = s[1:]
    elif s[:1] == '+':
        s = s[1:]
    if 'e' in s.lower():
        mant, ex = s.lower().split('e')
        P = int(ex)
    else:
        mant, P = s, 0
    if '.' in mant:
        a, b = mant.split('.')
        digs = (a + b).lstrip('0') or '0'
        P -= len(b)
    else:
        digs = mant.lstrip('0') or '0'
    acc = int(digs[:20]) if digs else 0
    num, den = (acc * 10 ** P, 1) if P >= 0 else (acc, 10 ** (-P))
    raw = _exact_round(num, den)
    return raw + 3 ** 44 if neg else raw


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


def audit_text(src, sink=None):
    """§1 源码文本判据，纯内存字符串，可被 --red 变异注入。
    sink 给定时用它收集 (name, ok)，静默不打印（供变异自证）。"""
    emit = sink if sink is not None else (lambda n, o: check(n, o))
    nc = strip_c(src)
    emit("1 存在 trv_dec_to_tf45 解析函数（十进制文本→TF45 raw）",
         re.search(r'static\s+tri_uw\s+trv_dec_to_tf45\s*\(', nc) is not None)
    body = fn_block(nc, "static tri_uw trv_dec_to_tf45(")
    emit("1 解析函数体无 binary64/IEEE754/struct 痕迹",
         bool(body) and not re.search(r'binary64|IEEE|struct\.pack|0x3[fF][fF]8|0x1p', body, re.I))
    emit("1 解析函数体无浮点类型关键字与浮点字面量（ADR-50 零浮点锁）",
         bool(body) and not re.search(r'\b(double|float|long\s+double)\b|\d+\.\d+[fFlL]?', body))
    emit("1 走位算法含 ×3 归一化（trv_bn_mul3）", "trv_bn_mul3" in body)
    emit("1 走位算法含 base-10^N（trv_bn_mul10pow）", "trv_bn_mul10pow" in body)
    emit("1 走位算法含 3^34 尾数归一化与半升舍入",
         "trv_tf_p3(34)" in body or "3^34" in body or "P34" in body)
    # 十进制主路径解封；hex-float（base==16）保留拒绝（语义不同，防静默错编，U3 再实现）
    emit("1 十进制浮点字面量主路径解封（hex-float 保留拒绝）",
         't.s=TRV_FLT_MARK; t.kind=TK_NUM' in nc
         and 'if(base==16){ float_guard(LEX.LEXLINE,"literal"' in nc)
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

    specs = [
        ("删 ×3 归一化（全量替换，真命中判据）", "trv_bn_mul3", "TRV_MUL3_GONE",
         ["走位算法含 ×3 归一化"]),
        ("删 base-10^N（全量替换，真命中判据）", "trv_bn_mul10pow", "TRV_MUL10_GONE",
         ["走位算法含 base-10^N"]),
        ("重引 binary64 标识符（违规中间件，代码级非注释）",
         "static tri_uw trv_dec_to_tf45(const char *s,int len){",
         "static tri_uw trv_dec_to_tf45(const char *s,int len){ int binary64_bridge=0;",
         ["解析函数体无 binary64"]),
        ("词法十进制主路径重新拒绝字面量",
         "t.s=TRV_FLT_MARK; t.kind=TK_NUM; tok_push(t); p=g; continue;",
         "t.kind=TK_ERR; t.s=\"<error>\"; tok_push(t); p=g; continue;",
         ["十进制浮点字面量主路径解封"]),
        ("expr_type_calc 去掉浮点标记识别",
         "if(n->s&&!strcmp(n->s,TRV_FLT_MARK)) return type_basic(CX.types,TY_DOUBLE);", "",
         ["expr_type_calc 的 N_NUM 块识别浮点标记"]),
        ("fsem N_NUM 恢复恒 return 0",
         "case N_NUM: return (n->s&&!strcmp(n->s,TRV_FLT_MARK))?1:0;",
         "case N_NUM: case N_STR: return 0;",
         ["fsem 的 N_NUM 不再与 N_STR 并列"]),
    ]
    for tag, old, new, want_fail in specs:
        # 全量替换（trv_bn_mul3/mul10pow 在函数体有多处，只换一处命中不了判据）
        mutated = base.replace(old, new)
        vcheck("红 %s：变异真生效" % tag, mutated != base)
        if mutated == base:
            continue
        acc = []
        audit_text(mutated, sink=lambda n, o: acc.append((n, o)))
        failed = [n for n, ok in acc if not ok]
        hit = any(any(w in n for n in failed) for w in want_fail)
        vcheck("红 %s：命中判据" % tag, hit)

    print("\n--red 变异自证：%d PASS / %d FAIL" % (vpass[0], vfail[0]))
    return vfail[0]


def main():
    global PASS, FAIL
    red = '--red' in sys.argv
    src = open(C_SRC, encoding='utf-8', errors='replace').read()

    if red:
        return red_selfcheck(src)

    audit_text(src)

    # §2 Fraction oracle 独立复算固化期望（防期望表自身写错）
    bad = [s for s, want in ORACLE if _oracle(s) != want]
    check("2 Fraction oracle 独立复算 15 组期望值全一致（禁 struct.pack）", not bad)
    check("2 零字面量 0.0 的 oracle 为 +0", _oracle("0.0") == 0)

    # §3 C 侧 tfparse_selftest
    exe = build_host_cc()
    r = subprocess.run([exe], capture_output=True, text=True,
                       env={**os.environ, 'TRV_FPARSE_SELFTEST': '1'}, timeout=120)
    out = r.stdout + r.stderr
    mm = re.search(r'FPARSE_SELFTEST\s+(\d+)/(\d+)', out)
    check("3 C 侧 tfparse_selftest 存在且全绿", mm is not None and mm.group(1) == mm.group(2))
    if mm:
        check("3 C 侧 tfparse_selftest 覆盖 15 组", int(mm.group(2)) >= 15)

    # §4 端到端：编过 + VM 读回 9 tryte 逐位对拍
    import tempfile
    d = tempfile.mkdtemp(prefix="u1parse_")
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
        csrc = os.path.join(d, "e.c")
        trv = os.path.join(d, "e.trv")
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
