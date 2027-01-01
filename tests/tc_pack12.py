#!/usr/bin/env python3
"""D-03/G-06：TRV2 可选 12-tryte 包契约的 Python pack_stream 校验。"""
import sys

import _bootstrap  # noqa: F401
import isa


def main():
    checks = []

    def check(name, cond, detail=""):
        checks.append((name, bool(cond), detail))

    e = isa.encode
    ti = e("ADDI", rd=1, rs1=0, imm=1)
    tc = isa.encode_c_word(0, 0, 0)  # sf0 C-ADDI，合法 TC 词

    s3 = isa.pack_stream([ti, ti, ti], require_12tryte=True)
    check("3 TI = 12 tryte 包", len(s3) == 12 and isa.stream_to_words(s3) == [ti, ti, ti],
          "len=%d" % len(s3))
    s4 = isa.pack_stream([tc, tc, tc, tc], require_12tryte=True)
    check("4 TC = 12 tryte 包", len(s4) == 12 and isa.stream_to_words(s4) == [tc, tc, tc, tc],
          "len=%d" % len(s4))
    s2 = isa.pack_stream([ti, ti, ti, tc, tc, tc, tc], require_12tryte=True)
    check("两包混合排列（包内纯）", len(s2) == 24, "len=%d" % len(s2))

    for name, words in (
        ("TI+TC 混合包拒绝", [ti, tc, tc, tc]),
        ("不足 3 TI 拒绝", [ti, ti]),
        ("不足 4 TC 拒绝", [tc, tc, tc]),
        ("尾部残余拒绝", [ti, ti, ti, ti]),
    ):
        try:
            isa.pack_stream(words, require_12tryte=True)
            rejected = False
        except ValueError:
            rejected = True
        check(name, rejected)

    # 默认模式保持混合流（向后兼容）
    s_mix = isa.pack_stream([ti, tc])
    check("默认模式仍允许混合", len(s_mix) == 7 and isa.stream_to_words(s_mix) == [ti, tc],
          "len=%d" % len(s_mix))

    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("TC_PACK12 %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
