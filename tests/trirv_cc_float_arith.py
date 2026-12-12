#!/usr/bin/env python3
"""B3-4/U2 对拍笔：同类型浮点基础算术发射（FADD/FSUB/FMUL/FDIV）。

U1-1 已让浮点字面量以 TF45 raw 落整数栈槽；本笔把**同类型**浮点二元算术
（`double + double` 等，无整浮转换、无比较/真值）接到 B3-1/2/3b 已验证的
F 发射设施：eval_bin 按 expr_type 分派 → facq 取 freg 虚拟号(64..95) →
FSW 存 raw / FLW 载入 freg → emit_farith_v 发 FADD/FSUB/FMUL/FDIV → 结果搬回
整数栈槽维持 TPOOL 不变量。

硬约束：freg 虚拟号 >=64 绝不进整数 TPOOL；eval 返回寄存器号 >=64 时
in_tpool 必须判否。比较/真值/一元负/整浮转换属 U3/U4，本笔仍须诚实拒绝。

裁判：Fraction 精确有理数 oracle（TF45 精确算术），禁 struct.pack('<d')。

--red：源码文本变异自证（删浮点分派 / 删 freg 隔离 / 算术拦截恢复 / 删搬运）。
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
        print("PASS %s" % name)
    else:
        FAIL += 1
        print("FAIL %s: %s" % (name, detail[:200]))


def fn_block(text, sig):
    """取函数**定义**（跳过前向声明）到配平右花括号的完整体（去注释后）。"""
    i = text.find(sig)
    if i < 0:
        return ""
    # 跳过形如 `sig...;` 的前向声明，找真正带函数体的定义
    while i >= 0:
        semi = text.find(";", i)
        brace = text.find("{", i)
        if brace >= 0 and (semi < 0 or brace < semi):
            break
        i = text.find(sig, i + len(sig))
    if i < 0:
        return ""
    j = text.find("{", i)
    if j < 0:
        return ""
    depth = 0
    k = j
    while k < len(text):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[i:k + 1]
        k += 1
    return text[i:]


def audit_text(src):
    nc = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    eb = fn_block(nc, "static int eval_bin(")
    # 1. eval_bin 浮点分派：识别两个操作数都是浮点 → 接 emit_farith_v
    #    收紧：U1-0 的常量折叠判据也含 type_is_float_t，不能算 U2 分派（假绿教训）；
    #    须识别「lt/rt 双操作数浮点」的算术分派结构。
    emit("1 eval_bin 浮点算术分派（左右操作数 type_is_float_t 判定）",
         bool(eb) and re.search(r'type_is_float_t\s*\(\s*lt\s*\).*type_is_float_t\s*\(\s*rt\s*\)', eb, re.S) is not None)
    emit("1 eval_bin 接 F 算术发射原语 emit_farith_v",
         bool(eb) and "emit_farith_v" in eb)
    emit("1 eval_bin 有 freg 虚拟号获取 facq", bool(eb) and "facq()" in eb)
    emit("1 eval_bin 有 FSW/FLW 搬运（raw↔freg）",
         bool(eb) and "emit_fsw_v" in eb and "emit_flw_v" in eb)
    # 2. freg 隔离硬约束：in_tpool 不认 64..95
    itp = fn_block(nc, "static int in_tpool(")
    # 词边界：裸子串会把变异体 TRV_FVAL_BASE_GONE 也算绿（假绿教训同 type_is_float_t）
    emit("1 in_tpool 显式排除 freg 虚拟号（>=64）",
         bool(itp) and (re.search(r'\bTRV_FVAL_BASE\b', itp) is not None
                        or re.search(r'\b64\b', itp) is not None))
    # 3. fsem 算术放行：N_BIN 的 arithmetic 不再一律 float_on，但 comparison/truth 仍在
    fs = fn_block(nc, "static int fsem(")
    nbin = fs[fs.find("case N_BIN:"):fs.find("case N_ASSIGN:")] if "case N_BIN:" in fs else ""
    emit("3 fsem N_BIN 算术有放行判据（不再无条件 float_on arithmetic）",
         bool(nbin) and "FADD" not in nbin and ("strcmp(op,\"+\")" in nbin or "float_arith_ok" in nbin
                                                or "is_arith" in nbin))
    emit("3 fsem N_BIN 比较/真值仍拦（U4 前）",
         bool(nbin) and "comparison" in nbin and "truth" in nbin)


# TF45 raw 裁判：raw = sign*3^44 + E*3^34 + M，值 = ±M*3^(E-29557)。
# 注意：不能拿「精确十进制结果再编码」当期望——1.5=3/2 在三进制是无限小数，
# 字面量已舍入成 raw，F 算术是 raw 上的精确运算，与十进制精确结果再编码差 1 ulp。
# 这正是 U1-2 登记的表示层差异；本笔裁判必须是 TF45 raw 精确算术（D3 口径）。
_P34 = 3 ** 34
_P33 = 3 ** 33
_P44 = 3 ** 44
_BIAS = 29524 + 33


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
    return q + (_BIAS - x) * _P34


def _tf45_from_text(s):
    neg = s.startswith('-')
    s = s.lstrip('+-')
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
    return raw + _P44 if neg else raw


def _tf45_decode(raw):
    neg = raw >= _P44
    if neg:
        raw -= _P44
    E, M = raw // _P34, raw % _P34
    e = E - _BIAS                       # 值 = ±M*3^e（指数符号由编码 q*3^x=值 反推）
    num, den = (M * 3 ** e, 1) if e >= 0 else (M, 3 ** (-e))
    return (-num if neg else num), den


def _tf45_eval(sa, sb, op):
    n1, d1 = _tf45_decode(_tf45_from_text(sa))
    n2, d2 = _tf45_decode(_tf45_from_text(sb))
    if op == '+':
        num, den = n1 * d2 + n2 * d1, d1 * d2
    elif op == '-':
        num, den = n1 * d2 - n2 * d1, d1 * d2
    elif op == '*':
        num, den = n1 * n2, d1 * d2
    else:
        num, den = n1 * d2, d1 * n2
    raw = _exact_round(abs(num), den)
    return raw + _P44 if num < 0 else raw


# (字面量 a, 字面量 b, op, TF45 raw 精确算术期望)
ORACLE_SRC = [
    ("1.5", "2.25", "+", 492400738508363644129),
    ("1.5", "2.25", "-", 1477143845389142099394),
    ("1.5", "2.25", "*", 492400043625792824689),
    ("4.5", "2.0",  "/", 492389620387230533084),
]
ORACLE = [("%s %s %s" % (a, op, b),
           "double a=%s,b=%s,c; c=a%s b;" % (a, b, op), want)
          for a, b, op, want in ORACLE_SRC]


def read_c_raw(cc, d, expr, want, tag):
    """编译 `int main(void){ <expr> ... }` 把目标 double 的 9 tryte 逐位对拍 oracle。"""
    trytes = [(want // (243 ** i)) % 243 for i in range(9)]
    lines = ["int main(void){", expr,
             "unsigned char*p=(unsigned char*)&c; int bad=0;"]
    for i, t in enumerate(trytes):
        lines.append(" if(p[%d]!=%d)bad++;" % (i, t))
    lines.append(" return bad; }")
    s = os.path.join(d, "fa_%s.c" % tag)
    trv = os.path.join(d, "fa_%s.trv" % tag)
    open(s, "w").write("\n".join(lines))
    c = subprocess.run([cc, s, trv], cwd=R, capture_output=True, text=True, timeout=60)
    if c.returncode != 0:
        return "compile rc=%d: %s" % (c.returncode, c.stderr.strip().split("\n")[0][:120])
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60)
    return None if v.returncode == 0 else "VM bad=%d" % v.returncode


def red_selfcheck(base):
    global _EMIT_SINK
    specs = [
        ("删浮点分派 type_is_float_t", "type_is_float_t", "TYPE_FLOAT_GONE", "左右操作数 type_is_float_t 判定"),
        ("删 F 算术发射", "emit_farith_v", "EMIT_FARITH_GONE", "F 算术发射原语"),
        ("删 freg 获取 facq", "facq()", "facq_gone()", "freg 虚拟号获取"),
        ("删 FSW 搬运", "emit_fsw_v", "EMIT_FSW_GONE", "FSW/FLW 搬运"),
        ("删 freg 隔离", "TRV_FVAL_BASE", "TRV_FVAL_BASE_GONE", "in_tpool 显式排除 freg"),
        ("恢复算术无条件拦截", "float_arith_ok", "float_arith_bad", "算术有放行判据"),
    ]
    for tag, old, new, want in specs:
        mut = base.replace(old, new)
        emit("红 %s：变异真生效" % tag, mut != base)
        if mut == base:
            continue
        acc = []
        _EMIT_SINK = acc
        audit_text(mut)
        _EMIT_SINK = None
        emit("红 %s：命中判据（%s）" % (tag, want),
             any(want in n and not ok for n, ok in acc))
    acc = []
    _EMIT_SINK = acc
    audit_text(base)
    _EMIT_SINK = None
    emit("红 基线未变异时判据全绿（非恒红）", all(ok for _, ok in acc))


def main():
    global _EMIT_SINK
    if "--red" in sys.argv:
        red_selfcheck(open(CCSRC, encoding="utf-8", errors="replace").read())
        print("\n--red 变异自证：%d PASS / %d FAIL" % (PASS, FAIL))
        return 1 if FAIL else 0

    audit_text(open(CCSRC, encoding="utf-8", errors="replace").read())

    # 固化期望自证：4 组均由独立精确有理数 → TF45 raw 算术复算得出（禁 struct.pack）
    emit("2 期望表由独立 TF45 raw 精确算术复算确认（非十进制再编码）",
         all(_tf45_eval(a, b, op) == want for a, b, op, want in ORACLE_SRC))

    cc = build_host_cc()
    d = tempfile.mkdtemp(prefix="u2_", dir=os.path.join(R, "tmp"))
    for label, expr, want in ORACLE:
        why = read_c_raw(cc, d, expr, want, re.sub(r"\W", "_", label))
        emit("2 端到端 %s → TF45 raw 逐位一致" % label, why is None, why or "")

    # 整数侧不回归：1+2*3 仍按整数语义 = 7
    s = os.path.join(d, "int.c")
    trv = os.path.join(d, "int.trv")
    open(s, "w").write("int main(void){ return 1+2*3; }")
    c = subprocess.run([cc, s, trv], cwd=R, capture_output=True, text=True, timeout=60)
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60) if c.returncode == 0 else None
    emit("3 整数侧不回归 1+2*3=7", c.returncode == 0 and v is not None and v.returncode == 7)

    print("\n%d PASS / %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
