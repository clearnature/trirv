#!/usr/bin/env python3
"""TriRV ISA ↔ 离散数学库 Trit.agda 代数对齐契约。

对照 docs/trirv-isa-math-alignment.md。锁定：
  1) Trit 编码 0/1/2（非平衡，tritToℤ T₂=+2）
  2) XOR == Trit.agda `_⊕_`（逐 trit 模 3 加）
  3) LIT1 == c3-cw，LIT2 == c3-ccw（逐 trit；**不是** negate）
  4) ⊕³ = T₀（逐 trit）；库 negate 与通用 ⊗ 均由现有指令复合表出（无需新增 ISA）
  5) TAND/TOR = 自然序 min/max（表示层扩展，库无）
  6) TNOT = 2−t（C `~` 的对应，≠ negate；库无）
  7) 词级 ADD 与逐 trit XOR 是不同代数层（3x ≠ 0 vs x⊕x⊕x = 0）
  8) SLT/SLTU 是编码序（有/无符号），不是 GF(3) 域序
  9) TSEXT 用 (3^n−1)/2 数值符号阈值，不是 Trit 值符号
 10) tryte = 5 trit = 243 态（库 PackedByte），非 Foundation.Base.Tryte(6 trit/T⁶)
"""
import os
import random
import sys

import _bootstrap  # noqa: F401  （统一测试环境）
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "isa"))
sys.path.insert(0, os.path.join(ROOT, "vm"))

import trirv_isa as isa
import trirv_vm as vm

MEM = 1 << 16
PASS = 0
FAIL = 0


def check(name, cond, detail=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"  [PASS] {name}")
    else:
        FAIL += 1
        print(f"  [FAIL] {name} {detail}")


# ---------- Trit.agda 参考实现（逐 trit，0/1/2 非平衡） ----------
def ref(op, x, y=0):
    res, p = 0, 1
    for _ in range(isa.XLEN):
        a = x % 3
        b = y % 3
        x //= 3
        y //= 3
        if op == "xor":
            t = (a + b) % 3          # _⊕_
        elif op == "lit1":
            t = (a + 1) % 3          # c3-cw
        elif op == "lit2":
            t = (a + 2) % 3          # c3-ccw / negate
        elif op == "not":
            t = 2 - a                # ISA 扩展：补到 2
        elif op == "min":
            t = a if a < b else b
        elif op == "max":
            t = a if a > b else b
        else:
            raise AssertionError(op)
        res += t * p
        p *= 3
    return res


def ref_neg(x):
    """Trit.agda 的 negate（加法逆/手征共轭）：0→0，1↔2，逐 trit。"""
    res, p = 0, 1
    for _ in range(isa.XLEN):
        a = x % 3
        x //= 3
        t = 0 if a == 0 else (2 if a == 1 else 1)
        res += t * p
        p *= 3
    return res


_V = vm.VM([], mem_size=MEM)


def tw(op, x, y=0):
    return _V._tritwise(op, x, y)


def exec1(name, regs, rd=1, rs1=2, rs2=3, steps=1):
    prog = [isa.encode(name, rd=rd, rs1=rs1, rs2=rs2)]
    m = vm.VM(prog, mem_size=MEM)
    for r, val in regs.items():
        m.regs[r] = val
    m.run(max_steps=steps)
    return m.regs[rd]


def main():
    # 1) 编码 0/1/2 非平衡
    check("Trit 编码 0/1/2（XLEN=45，非平衡）",
          isa.XLEN == 45 and ref("lit1", 0) % 3 == 1
          and ref("lit1", 2) % 3 == 0
          and ref("lit2", 0) % 3 == 2 and ref("lit2", 1) % 3 == 0)

    # 2) XOR == _⊕_：3×3 真值表（指令级）+ 随机字
    ok = True
    for a in range(3):
        for b in range(3):
            got = exec1("XOR", {2: a, 3: b})
            ok = ok and got == (a + b) % 3
    check("XOR 3×3 真值表 == _⊕_", ok)

    rnd = random.Random(0)
    ok = all(tw("xor", x, y) == ref("xor", x, y)
             for x, y in ((rnd.randrange(3 ** 45), rnd.randrange(3 ** 45))
                          for _ in range(300)))
    check("XOR 随机 300 对 == _⊕_", ok)

    # 3) LIT1 == c3-cw；LIT2 == c3-ccw（**不是** negate）；周期
    ok1 = all(tw("lit1", x) == ref("lit1", x) for x in range(243))
    ok2 = all(tw("lit2", x) == ref("lit2", x) for x in range(243))
    check("LIT1 == c3-cw（243 值）", ok1)
    check("LIT2 == c3-ccw（243 值；x⊕T₂）", ok2)
    check("c3-cw³ = id", all(tw("lit1", tw("lit1", tw("lit1", x))) == x
                             for x in range(243)))
    check("c3-ccw³ = id", all(tw("lit2", tw("lit2", tw("lit2", x))) == x
                              for x in range(243)))

    # 3b) 真问题：库的 negate（加法逆，0→0、1↔2）没有 ISA 指令。
    #     LIT2 是 c3-ccw（0→2），不是 negate；库注释「negate = c3-ccw」
    #     在 T₀ 处不成立（negate 固定 0，c3-ccw 把 0 移到 2）。
    check("negate² = id（参考实现）",
          all(ref_neg(ref_neg(x)) == x for x in range(243)))
    check("库注释勘误：negate≠c3-ccw（T₀: 0 vs 2）",
          ref_neg(0) % 3 == 0 and ref("lit2", 0) % 3 == 2)
    gap = all(any(tw(m, x) != ref_neg(x) for x in range(243))
              for m in ("min", "max", "not", "xor", "lit1", "lit2"))
    check("negate 无单条指令（现有 6 模式均不匹配）", gap)
    check("negate = TNOT∘LIT2（243 值）",
          all(tw("not", tw("lit2", x)) == ref_neg(x) for x in range(243)))
    check("negate = LIT1∘TNOT（243 值）",
          all(tw("lit1", tw("not", x)) == ref_neg(x) for x in range(243)))

    # 3c) ⊗ 可复合：显式构造（逐 trit GF(3) 乘法）
    def chi1(a):
        return tw("min", a, tw("not", a))

    def chi2(a):
        return chi1(tw("lit2", a))

    def two_of(chi):
        return tw("lit1", tw("not", chi))

    def mask(b, chi):
        return tw("min", b, two_of(chi))

    def negw(b):
        return tw("not", tw("lit2", b))

    def mulc(a, b):
        return tw("xor", mask(b, chi1(a)), mask(negw(b), chi2(a)))

    def ref_mul(a, b):
        r, p = 0, 1
        for _ in range(isa.XLEN):
            r += ((a % 3) * (b % 3) % 3) * p
            a //= 3
            b //= 3
            p *= 3
        return r

    check("⊗ 9×9 真值表可复合",
          all(mulc(a, b) == (a * b) % 3 for a in range(3) for b in range(3)))
    rnd2 = random.Random(1)
    check("⊗ 随机 300 组 45-trit 字可复合",
          all(mulc(a, b) == ref_mul(a, b)
              for a, b in ((rnd2.randrange(3 ** 45), rnd2.randrange(3 ** 45))
                           for _ in range(300))))

    # 4) ⊕³ = T₀；x ⊕ negate x = T₀（库定理，参考实现）
    check("x ⊕ x ⊕ x = T₀（243 值）",
          all(tw("xor", tw("xor", x, x), x) == 0 for x in range(243)))
    check("x ⊕ negate x = T₀（参考 negate，243 值）",
          all(ref("xor", x, ref_neg(x)) == 0 for x in range(243)))
    check("LIT2(c3-ccw) 不满足该定理（x=0 反例：0⊕T₂ 全 2s）",
          tw("xor", 0, tw("lit2", 0)) == isa.MOD_X - 1)
    check("x ⊕ (TNOT∘LIT2)(x) = T₀（243 值）",
          all(tw("xor", x, tw("not", tw("lit2", x))) == 0 for x in range(243)))

    # 5) TAND/TOR = 自然序 min/max（扩展；库无）
    ok = all(tw("min", x, y) == ref("min", x, y)
             for x, y in ((rnd.randrange(243), rnd.randrange(243))
                          for _ in range(300)))
    ok = ok and all(tw("max", x, y) == ref("max", x, y)
                    for x, y in ((rnd.randrange(243), rnd.randrange(243))
                                 for _ in range(300)))
    check("TAND/TOR = 自然序 min/max（300 对）", ok)

    # 6) TNOT = 2−t（扩展；≠ negate；≠ c3-ccw）
    check("TNOT = 2−t（243 值）",
          all(tw("not", x) == ref("not", x) for x in range(243)))
    check("TNOT ≠ negate（x=0：全 2s vs 0）",
          tw("not", 0) == isa.MOD_X - 1 and ref_neg(0) == 0)
    check("词级 TNOT(0) = −1（45 trit 全 2）",
          tw("not", 0) == isa.MOD_X - 1)

    # 7) 词级 ADD 与逐 trit XOR 是不同层
    p = [isa.encode("ADDI", rd=1, rs1=0, imm=1),
         isa.encode("ADD", rd=2, rs1=1, rs2=1),
         isa.encode("ADD", rd=2, rs1=2, rs2=1)]
    m = vm.VM(p, mem_size=MEM)
    m.run(max_steps=3)
    add3 = m.regs[2]
    p = [isa.encode("ADDI", rd=1, rs1=0, imm=1),
         isa.encode("XOR", rd=2, rs1=1, rs2=1),
         isa.encode("XOR", rd=2, rs1=2, rs2=1)]
    m = vm.VM(p, mem_size=MEM)
    m.run(max_steps=3)
    xor3 = m.regs[2]
    check("词级 1+1+1=3；逐 trit 1^1^1=0（不同层）",
          add3 == 3 and xor3 == 0, f"add={add3} xor={xor3}")

    # 8) SLT/SLTU = 编码序（三补码有符号 / 无符号），非域序
    neg1 = isa.MOD_X - 1
    slt = exec1("SLT", {2: neg1, 3: 0})     # -1 < 0
    sltu = exec1("SLTU", {2: 0, 3: neg1})   # 0 < 3^45-1
    check("SLT(-1,0)=1；SLTU(0,3^45-1)=1（编码序）",
          slt == 1 and sltu == 1, f"slt={slt} sltu={sltu}")

    # 9) TSEXT 数值符号阈值（(3^5−1)/2=121）
    check("TSEXT(2)=2（T₂ 仍为正）；TSEXT(242)=−1",
          exec1("TSEXT", {2: 2}) == 2
          and exec1("TSEXT", {2: 242}) == isa.MOD_X - 1)
    check("TSEXT 阈值 121/122",
          exec1("TSEXT", {2: 121}) == 121
          and exec1("TSEXT", {2: 122}) == isa.MOD_X - 121)

    # 10) tryte 宽度：5 trit = 243 态（库 PackedByte），非 6 trit Tryte/T⁶
    check("tryte=5 trit/243 态；word=9 tryte；非 T⁶(729)",
          isa.XLEN == 45 and 45 // 9 == 5 and 3 ** 5 == 243
          and 3 ** 6 == 729)

    print(f"三值代数对齐契约：{PASS} PASS / {FAIL} FAIL")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
