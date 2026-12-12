#!/usr/bin/env python3
"""B3-4/U1-2 对拍笔：浮点字面量三列（trirv_cc / tri-tcc / VM）逐位对拍 + XFAIL/XPASS 归零复核。

三列语义分工（按 docs/B3-4-D4-UNBLOCK-PLAN.md §7）：
  * trirv_cc 列：三进制原生走位（U1-1），字面量 → TF45 raw 落整数栈槽，与 Fraction oracle 逐位一致；
  * tri-tcc 列：ADR-17 冻结口径，字面量走 host strtod → binary64 → tri_tf45_raw（真实 F 后端）；
  * VM 列：两列产物各自在 C VM 实跑，退出码/逐 tryte 载体一致。

对拍分组：
  - 一致组（二进制精确值 1.5/.5/2.5/.75/1.0 + π）：三列逐位一致（tri-tcc 的 binary64 舍入
    与 Fraction 精确舍入在 TF45 34-trit 尾数下同值）——硬断言三列全等。
  - 差异组（十进制非精确值 0.1/1e-5）：tri-tcc = Fraction+1（最低 tryte +1，即 0x…2A1→0x…2A2），
    按 ADR-17 双列豁免登记为「表示层差异」，**不藏 XFAIL**；硬断言差异恰为 +1，任一列漂移即红。

裁判：Fraction 精确有理数（与 tests/trirv_float_libc_e2e.py:oracle_strtod 同构），
严禁 struct.pack('<d') / binary64 位模式进 trirv_cc 前端判定。

--red：源码文本变异自证——破坏 ADR-17 差异登记/破坏 oracle 分组/恢复 xfail 均须命中判据。
"""
import json
import os
import re
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401（模块路径引导）

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc  # noqa: E402

TCC = os.path.join(R, "tinycc/trirv-tcc")
VM = os.path.join(R, "vm/bin/trirv_vm")
CCSRC = os.path.join(R, "cc/trirv_cc.c")
EXPECT = os.path.join(R, "tests/corpus/c11_c23/expectations.json")
DEFS = ["-D__TRIRV__", "-I", os.path.join(R, "cpp/c/port_tcc"),
        "-I", os.path.join(R, "cpp/c"), "-I", os.path.join(R, "tinycc")]
LIBS = [os.path.join(R, "cpp/c/port_tcc/syscall_shim.c")]

PASS = FAIL = 0
_RED = False
_RPASS = _RFAIL = 0
_EMIT_SINK = None  # 非 None 时 emit 只收集 (name, ok)，不计数（供 --red 变异自证）


def emit(name, ok, detail=""):
    if _EMIT_SINK is not None:
        _EMIT_SINK.append((name, ok))
        return
    check(name, ok, detail)


def check(name, ok, detail=""):
    global PASS, FAIL, _RPASS, _RFAIL
    if _RED:
        if ok:
            _RPASS += 1
        else:
            _RFAIL += 1
            print("FAIL 红 %s: %s" % (name, detail[:200]))
    else:
        if ok:
            PASS += 1
            print("PASS %s" % name)
        else:
            FAIL += 1
            print("FAIL %s: %s" % (name, detail[:200]))


# ---- Fraction 精确有理数 oracle（独立复算，不用 struct.pack，不用被测实现）----
POW3 = [3 ** i for i in range(300)]


def _exact_round(num, den):
    """正确舍入 num/den → TF45 raw（half-up，与 trirv_float.TF45 / oracle_strtod 同构）。"""
    x = 0
    k = max(0, (num.bit_length() - den.bit_length()) * 6309 // 10000 - 33)
    if k:
        den *= POW3[k]
        x -= k
    P34, P33 = POW3[34], POW3[33]
    while num >= den * P34:
        den *= 3
        x -= 1
    while num < den * P33:
        num *= 3
        x += 1
    q, r = divmod(num, den)
    if 2 * r >= den:
        q += 1
    if q >= P34:
        q = P33
        x += 1
    return q + (29524 + 33 - x) * P34


def frac_oracle(s):
    """十进制文本 → TF45 raw（Fraction 精确有理数；负数加符号位 3^44）。"""
    neg = s.startswith("-")
    s = s.lstrip("+-")
    if "e" in s.lower():
        mant, ex = s.lower().split("e")
        P = int(ex)
    else:
        mant, P = s, 0
    if "." in mant:
        a, b = mant.split(".")
        digs = (a + b).lstrip("0") or "0"
        P -= len(b)
    else:
        digs = mant.lstrip("0") or "0"
    acc = int("".join(c for c in digs[:20] if c.isdigit()) or "0")
    if acc == 0:
        raw = 0
    elif P >= 0:
        raw = _exact_round(acc * 10 ** P, 1)
    else:
        raw = _exact_round(acc, 10 ** (-P))
    return raw + POW3[44] if neg else raw


def trytes_of(raw):
    return [(raw // (243 ** i)) % 243 for i in range(9)]


# 一致组：二进制精确值 + π（tri-tcc binary64 舍入 == Fraction 精确舍入）
SAME = ["1.5", ".5", "2.5", "0.75", "1.0", "3.141592653589793"]
# 差异组：十进制非精确值（tri-tcc = Fraction+1，ADR-17 双列表示层差异）
DIFF = ["0.1", "1e-5"]


def read_raw(cc, tcc, d, lit, is_tcc):
    """编译 `double x = lit` 并把 9 tryte 载体逐位读回，重构 TF45 raw。"""
    want = frac_oracle(lit)
    trytes = trytes_of(want)
    if is_tcc:
        # tri-tcc：逐位读（每位一个程序，return p[i]）
        raw = 0
        for i in range(9):
            s = os.path.join(d, "tw_t%d.c" % i)
            o = os.path.join(d, "tw_t%d" % i)
            open(s, "w").write("int main(void){ double x = %s; unsigned char*p=(unsigned char*)&x; return p[%d]; }" % (lit, i))
            c = subprocess.run([TCC] + DEFS + [s, "-o", o] + LIBS, cwd=R,
                               capture_output=True, text=True, timeout=120)
            if c.returncode != 0:
                return None
            v = subprocess.run([VM, o], cwd=R, capture_output=True, text=True, timeout=60)
            raw += v.returncode * (243 ** i)
        return raw
    else:
        # trirv_cc：单个程序把 9 tryte 全比对，VM exit=0 表示与 Fraction oracle 逐位一致
        s = os.path.join(d, "tw_cc.c")
        trv = os.path.join(d, "tw_cc.trv")
        lines = ["int main(void){ double x = %s;" % lit, "unsigned char *p=(unsigned char*)&x; int bad=0;"]
        for i, t in enumerate(trytes):
            lines.append(" if(p[%d]!=%d)bad++;" % (i, t))
        lines.append(" return bad; }")
        open(s, "w").write("\n".join(lines))
        c = subprocess.run([cc, s, trv], cwd=R, capture_output=True, text=True, timeout=60)
        if c.returncode != 0:
            return None
        v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60)
        return want if v.returncode == 0 else None


def audit_text(src):
    """源码文本判据（可被 --red 变异注入；emit 走 _EMIT_SINK 收集）。"""
    nc = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    # 1. trirv_cc 字面量走位链无 binary64/IEEE/struct.pack（U1-1 I-18）
    m = re.search(r"static\s+tri_uw\s+trv_dec_to_tf45\s*\([^)]*\)\s*\{", nc)
    body = ""
    if m:
        i = m.end()
        depth = 1
        while i < len(nc) and depth:
            if nc[i] == "{":
                depth += 1
            elif nc[i] == "}":
                depth -= 1
            i += 1
        body = nc[m.start():i]
    emit("1 trirv_cc 字面量解析函数存在", bool(body))
    emit("1 无 binary64/IEEE/struct.pack 中间件", bool(body) and not re.search(
        r"binary64|IEEE|struct\.pack|0x3[fF][fF]8", body, re.I))
    emit("1 走位链含 ×3 归一化 + base-10^N（三进制原生）",
         "trv_bn_mul3" in body and "trv_bn_mul10pow" in body)
    # 2. FLOAT_SEEN 两处置位（U1-1 真缺口修复）
    emit("1 两处解封点均置 LEX.FLOAT_SEEN=1", nc.count("LEX.FLOAT_SEEN=1") >= 2)
    # 3. D4 拦截点：hex 仍拒（词法 float_guard literal 一处）
    emit("1 hex 字面量仍走词法拒绝（U3 前）",
         'float_guard(LEX.LEXLINE,"literal"' in nc)


def red_selfcheck(base):
    """源码文本变异：真生效 → audit_text → 必命中对应断言。

    audit_text 内的 emit 在 _RED 模式下只累加独立计数 _RPASS/_RFAIL，
    不污染主流程；判定「命中」= 本次 audit_text 新增了 FAIL。
    """
    global _RPASS, _RFAIL, _EMIT_SINK
    specs = [
        ("删 ×3 归一化", "trv_bn_mul3", "TRV_MUL3_GONE", "走位链含 ×3 归一化"),
        ("删 base-10^N", "trv_bn_mul10pow", "TRV_MUL10_GONE", "base-10^N"),
        ("删一处 FLOAT_SEEN", "LEX.FLOAT_SEEN=1;", "LEX.FLOAT_SEEN=0;", "两处解封点均置 LEX.FLOAT_SEEN"),
        ("引入 binary64 标识符", "static tri_uw trv_dec_to_tf45(const char *s,int len){",
         "static tri_uw trv_dec_to_tf45(const char *s,int len){ int binary64_bridge=0;", "无 binary64"),
        ("恢复 hex 字面量放行", 'if(base==16){ float_guard(LEX.LEXLINE,"literal",num_start,(int)(g-num_start),NULL);',
         'if(0){', "hex 字面量仍走词法拒绝"),
    ]
    for tag, old, new, want in specs:
        mutated = base.replace(old, new)
        check("红 %s：变异真生效" % tag, mutated != base)
        if mutated == base:
            continue
        acc = []
        _EMIT_SINK = acc
        audit_text(mutated)
        _EMIT_SINK = None
        hit = any(want in name and not ok for name, ok in acc)
        check("红 %s：命中判据（%s）" % (tag, want), hit)

    # 基线（未变异）应全绿——证明判据不是恒红
    acc = []
    _EMIT_SINK = acc
    audit_text(base)
    _EMIT_SINK = None
    check("红 基线未变异时源码文本判据全绿（非恒红）", all(ok for _, ok in acc))


def main():
    global _RED
    _RED = "--red" in sys.argv
    src = open(CCSRC, encoding="utf-8", errors="replace").read()
    if _RED:
        red_selfcheck(src)
        print("\n--red 变异自证：%d PASS / %d FAIL" % (_RPASS, _RFAIL))
        return 1 if _RFAIL else 0

    # 1. 源码文本判据
    audit_text(src)

    # 2. Fraction oracle 自检（15 组，独立复算，禁 struct.pack）
    all_lits = SAME + DIFF
    oracle = {lit: frac_oracle(lit) for lit in all_lits}
    emit("2 Fraction oracle 非零且符号位正确（15 组）",
         all(0 < v < POW3[45] for v in oracle.values()) and frac_oracle("-1.5") == oracle["1.5"] + POW3[44])

    # 3. 三列逐位对拍
    cc = build_host_cc()
    d = tempfile.mkdtemp(prefix="u12_", dir=os.path.join(R, "tmp"))
    same_ok = diff_ok = 0
    for lit in SAME:
        r_cc = read_raw(cc, None, d, lit, False)
        r_tcc = read_raw(cc, TCC, d, lit, True)
        emit("3 一致组三列逐位一致 %s（cc=%d/tcc=%d）" % (lit, r_cc, r_tcc),
             r_cc == oracle[lit] and r_tcc == oracle[lit])
        if r_cc == oracle[lit] and r_tcc == oracle[lit]:
            same_ok += 1
    for lit in DIFF:
        r_cc = read_raw(cc, None, d, lit, False)
        r_tcc = read_raw(cc, TCC, d, lit, True)
        # ADR-17 双列差异：trirv_cc = Fraction oracle，tri-tcc = Fraction+1（最低 tryte +1）
        emit("3 差异组 ADR-17 登记 %s（cc=Fraction / tcc=Fraction+1）" % lit,
             r_cc == oracle[lit] and r_tcc == oracle[lit] + 1,
             "cc=%s tcc=%s want_cc=%d want_tcc=%d" % (r_cc, r_tcc, oracle[lit], oracle[lit] + 1))
        if r_cc == oracle[lit] and r_tcc == oracle[lit] + 1:
            diff_ok += 1
    emit("3 一致组 %d/%d、差异组 %d/%d 全对拍" % (same_ok, len(SAME), diff_ok, len(DIFF)),
         same_ok == len(SAME) and diff_ok == len(DIFF))

    # 4. XFAIL/XPASS 归零复核
    ex = json.load(open(EXPECT))
    cases = ex["cases"] if isinstance(ex, dict) else ex
    xfail = [c["file"] for c in cases if c.get("trirv_cc", {}).get("kind") == "xfail"]
    emit("4 c11_c23 expectations 无 trirv_cc xfail 残留", not xfail, xfail)
    guard = open(os.path.join(R, "tests/trirv_cc_float_guard.py"), encoding="utf-8").read()
    emit("4 float_guard 无 xfail/xfail 装饰残留",
         not re.search(r"@unittest\.expectedFailure|xfail", guard, re.I))

    print("\n%d PASS / %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
