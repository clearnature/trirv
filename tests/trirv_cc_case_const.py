#!/usr/bin/env python3
"""0.1.38 trirv_cc switch/case 大整数常量契约。

背景（0.1.37 后审计）：case 分发把常量 `(int)num` 后直接发 ADDI，
  - 2^31 被截成 -2147483648 → IMM7 overflow 编译失败；
  - 2^63/2^64−1/2^64 被截成 0/-1/0 → 编译过但永不匹配（静默错码）。
正确语义：case 常量是 45-trit 字，应与 controlling expression 同宽比较；
codegen 用 load_imm128 物化，不得经 int 截断。

覆盖：
  - 2^31 / 2^63 / 2^64−1 / 2^64 / 3^45−1 单 case 匹配；
  - 负常量 -1 回归；
  - 多 case 分发（临时寄存器复用不得覆写 controlling value）；
  - 无匹配落 default/end；
  - enum 3^45−1 回归（审计时已正确，防回退）；
  - const 标识符作 case 常量（C 里不是常量表达式）必须明确拒绝，不得静默按 0 比较；
  - case 常量表达式（括号算式等，M2-3a B3）：按值分发——此前被拒（更早被静默当成 0）。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    from _build_cache import build_host_cc
    return build_host_cc()


def compile_run(binp, name, src, want):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True,
                       timeout=60)
    if c.returncode != 0:
        if want == "REJECT":
            return True, f"compile rc={c.returncode}（拒绝）"
        return False, f"compile rc={c.returncode}: {c.stderr.strip()[:120]}"
    if want == "REJECT":
        return False, "编译通过（应拒绝非字面量 case 常量）"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=60)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:100]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return got == want, f"exit={got} want={want}"


CASES = [
    ("case_2_31", """
int main(void) { long x = 2147483648; switch (x) { case 2147483648: return 7; } return 3; }
""", 7),
    ("case_2_63", """
int main(void) { long x = 9223372036854775808; switch (x) {
    case 9223372036854775808: return 7; } return 3; }
""", 7),
    ("case_2_64_m1", """
int main(void) { long x = 18446744073709551615; switch (x) {
    case 18446744073709551615: return 7; } return 3; }
""", 7),
    ("case_2_64", """
int main(void) { long x = 18446744073709551616; switch (x) {
    case 18446744073709551616: return 7; } return 3; }
""", 7),
    ("case_3_45_m1", """
int main(void) { long x = 2954312706550833698642; switch (x) {
    case 2954312706550833698642: return 7; } return 3; }
""", 7),
    ("case_neg1", """
int main(void) { long x = -1; switch (x) { case -1: return 7; } return 3; }
""", 7),
    ("case_multi_big", """
int main(void) { long x = 9223372036854775808; switch (x) {
    case 2147483648: return 5;
    case 9223372036854775808: return 7;
    case 18446744073709551615: return 9;
    case 18446744073709551616: return 11;
    } return 3; }
""", 7),
    ("case_no_match", """
int main(void) { long x = 42; switch (x) {
    case 2147483648: return 5;
    case 9223372036854775808: return 7;
    } return 3; }
""", 3),
    ("enum_3_45_m1", """
enum E { A = 2954312706550833698642 }; int main(void) { return (int)A; }
""", 255),  # P2：enum 走 45-trit 全精度；3^45-1 signed = -1 → exit 255
    ("case_const_ident", """
const int K = 5;
int main(void) { long x = 5; switch (x) { case K: return 7; } return 3; }
""", "REJECT"),
    # M2-3a B3：case 常量表达式按值分发（此前这里断言「拒绝」——更早的版本把它静默当成 0）
    ("case_paren_expr", """
int main(void) { long x = 3; switch (x) { case (1+2): return 7; } return 3; }
""", 7),
    ("case_expr_not_zero", """
int main(void) { switch (0) { case (1+2): return 7; case 2 * 3: return 5; } return 3; }
""", 3),
]


def main():
    binp = build()
    passed = 0
    for name, src, want in CASES:
        ok, note = compile_run(binp, name, src, want)
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}: {note}")
        passed += 1 if ok else 0
    print(f"trirv_cc case 常量契约：{passed}/{len(CASES)}")
    return 0 if passed == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
