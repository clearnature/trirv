#!/usr/bin/env python3
"""ADR-63 长指令前缀（opcode 26）+ FMA 端到端契约。

覆盖：
  1. 8 条 FMA 编码往返、40-trit 字段排布、保留字段/寄存器非法；
  2. 汇编器 FMADD.TF20/.TF40 等 8 条（4 freg + 可选 rm），跨长指令标签/分支；
  3. PyVM 槽制与流制：4 变体 × 5 舍入模式 × 2 精度，含 NaN/±0/Inf×0/
     次正规/上溢下溢/精确抵消；与 float.py 精确 oracle 逐位一致；
  4. CVM TRV1（长指令拆低/高 20-trit 槽）与 TRV2（8 tryte）逐字节一致；
  5. 非法长指令在槽制下触发 CAUSE_ILLEGAL 陷阱（双 VM）。
"""
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401（模块路径引导——统一 sys.path）
import isa
import asm
import float as tf
import vm
from _build_cache import build_host_cc


R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CVM = os.environ.get("TRIRV_VM_BIN", os.path.join(R, "vm", "bin", "trirv_vm"))
FMT = {0: tf.TF20, 1: tf.TF40}
VARS = ("FMADD", "FMSUB", "FNMSUB", "FNMADD")
RM_NAMES = ("RNE", "RTZ", "RDN", "RUP", "RMM")
EXIT_TRAP = 1
EXIT_NO_TRAP = 7

passed = 0
failed = 0


def check(name, ok, detail=""):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print("FAIL %s%s" % (name, ("：" + str(detail)) if detail else ""))


def fma_name(var, prec):
    return "%s.TF%s" % (VARS[var], "20" if prec == 0 else "40")


def enc_fma(var, prec, rm, rd=3, rs1=0, rs2=1, rs3=2):
    return isa.encode(fma_name(var, prec), rd=rd, rs1=rs1, rs2=rs2,
                      rs3=rs3, rm=rm)


# ===========================================================================
# 1. 编码/解码
# ===========================================================================
check("INST=119（A=11 + FMA 8）", len(isa.INST) == 119, len(isa.INST))
for var in range(4):
    for prec in (0, 1):
        name = fma_name(var, prec)
        w = enc_fma(var, prec, rm=(var + prec) % 5, rd=1, rs1=2, rs2=3, rs3=4)
        d = isa.decode(w)
        ok = (d["inst"] == name and d["opcode"] == 26 and d["class"] == 0
              and d["rd"] == 1 and d["rs1"] == 2 and d["rs2"] == 3 and d["rs3"] == 4
              and d["var"] == var and d["rm"] == (var + prec) % 5 and d["prec"] == prec
              and d["long"] is True and len(d["trits"]) == 40)
        check("编码往返 " + name, ok, d)

# 全零寄存器/rm 的合法长指令值可能 <3^20：必须仍按 opcode 26 解码为长指令
w_zero = isa.encode("FMADD.TF20")
check("FMADD.TF20 全零域值=26 且 decode 仍为长指令",
      w_zero == 26 and isa.decode(w_zero)["inst"] == "FMADD.TF20", hex(w_zero))

base = enc_fma(1, 1, 2, rd=5, rs1=6, rs2=7, rs3=8)


def mut(w, lo, hi, val):
    return w - isa.get_field(w, lo, hi) * (3 ** lo) + val * (3 ** lo)


for label, bad in [
    ("reserved!=0", base + 3 ** 27),
    ("var=4", mut(base, 22, 23, 4)),
    ("rm=5", mut(base, 24, 25, 5)),
    ("prec=2", mut(base, 26, 26, 2)),
    ("class=1", mut(base, 3, 5, 1)),
    ("rd=32", mut(base, 6, 9, 32)),
    ("rs3=32", mut(base, 18, 21, 32)),
]:
    check("非法长编码 %s → inst None" % label,
          isa.decode(bad)["inst"] is None, isa.decode(bad)["inst"])

try:
    isa.encode("FMADD.TF40", rd=32, rs1=0, rs2=1, rs3=2)
    _rej_reg = False
except ValueError:
    _rej_reg = True
check("encode 拒绝 rd=32", _rej_reg)
try:
    isa.encode("FMADD.TF40", rd=0, rs1=0, rs2=1, rs3=2, rm=5)
    _rej_rm = False
except ValueError:
    _rej_rm = True
check("encode 拒绝 rm=5", _rej_rm)

# 流宽 8、偏移 0、往返
w_mix = enc_fma(2, 0, 4, rd=5, rs1=6, rs2=7, rs3=8)
stream = isa.pack_stream([isa.encode("ADDI", rd=10, rs1=0, imm=7), w_mix])
words_back = isa.stream_to_words(stream)
offs = isa.stream_offsets(stream)
check("长指令 pack/stream_to_words 往返",
      words_back[1] == w_mix and offs == [0, 4] and len(stream) == 12,
      (offs, len(stream)))
try:
    isa.pack_stream([w_mix], require_12tryte=True)
    _rej_pack = False
except ValueError:
    _rej_pack = True
check("12-tryte 包契约拒绝长指令", _rej_pack)


# ===========================================================================
# 2. 汇编器
# ===========================================================================
src = ("FMADD.TF40 f3, f0, f1, f2, rne\n"
       "ADDI x10, x0, 7\nECALL\n")
prog, labels = asm.assemble(src)
check("汇编器 FMA 编码",
      len(prog) == 3 and prog[0] == enc_fma(0, 1, 0, 3, 0, 1, 2),
      prog[:1])
p = vm.VM(prog, mem_size=1 << 20)
p.freg[0], p.freg[1], p.freg[2] = tf.TF40.encode(2.0), tf.TF40.encode(3.0), tf.TF40.encode(4.0)
p.step()
p.step()
check("汇编 FMA 槽制执行（f3=10，x10=7）",
      p.freg[3] == tf.TF40.encode(10.0) and p.regs[10] == 7,
      (tf.TF40.decode(p.freg[3]), p.regs[10]))

# 可选 rm 缺省 RNE；符号名与数字都接受
rm_ok = all(
    asm.assemble("FMADD.TF40 f3, f0, f1, f2%s\nECALL\n" % (", " + tok if tok else ""))[0][0]
    == enc_fma(0, 1, rm)
    for tok, rm in [("", 0), ("rne", 0), ("rtz", 1), ("rdn", 2), ("rup", 3),
                    ("rmm", 4), ("0", 0), ("4", 4)]
)
check("汇编器 rm 缺省/符号/数字", rm_ok)
for bad_line in ("FMADD.TF40 f3, f0, f1, f2, 5\n", "FMADD.TF40 f3, f0, f1\n",
                 "FMADD.TF40 x3, f0, f1, f2\n"):
    try:
        asm.assemble(bad_line)
        _bad_raised = False
    except ValueError:
        _bad_raised = True
    check("汇编器拒绝非法 FMA 行: " + bad_line.strip().split()[0] + " / " + str(len(bad_line)),
          _bad_raised)

# 分支跨长指令：长指令占 2 槽（labels=4），BEQ 目标正确跳过
src_br = ("BEQ x0, x0, skip\n"
          "FMADD.TF40 f3, f0, f1, f2, rne\n"
          "ADDI x10, x0, 1\n"
          "skip: ADDI x10, x0, 7\n"
          "ECALL\n")
pbr, lbr = asm.assemble(src_br)
vbr = vm.VM(pbr, mem_size=1 << 20)
for _ in range(4):
    if vbr.halted:
        break
    vbr.step()
check("汇编器跨长指令分支（label 槽位=2）", lbr.get("skip") == 4 and vbr.regs[10] == 7,
      (lbr, vbr.regs[10]))
sm = isa.migrate_trv1_stream(pbr)
vsm = vm.VM.from_stream(sm, mem_size=1 << 20)
for _ in range(5):
    if vsm.halted:
        break
    vsm.step()
check("migrate_trv1_stream 跨长指令分支", vsm.regs[10] == 7, vsm.regs[10])

# C 编译器对象输入：.trvo LINE 的 FMA 长指令（ITAB fmt=6，双槽）→ TRV2/TRV1 执行
def test_cc_fma_object():
    if not os.path.isfile(CVM):
        check("C 编译器 FMA 对象输入（CVM 存在）", False, CVM)
        return
    ccbin = build_host_cc()
    d = tempfile.mkdtemp(prefix="fma_cc_")
    try:
        libp = os.path.join(d, "fma_lib.trvo")
        mainp = os.path.join(d, "fma_main.c")
        open(libp, "w", encoding="utf-8").write(
            "TRVO 1\nFUNC tf_fma 0\n"
            "LINE ADDI t0, x0, 2\n"
            "LINE ADDI t1, x0, 3\n"
            "LINE ADDI t2, x0, 4\n"
            "LINE FCVT.F f0, t0\n"
            "LINE FCVT.F f1, t1\n"
            "LINE FCVT.F f2, t2\n"
            "LINE FMADD.TF40 f3, f0, f1, f2, rne\n"
            "LINE FCVT.W.T a0, f3\n"
            "LINE JALR zero, 0(ra)\n"
            "ENDFUNC\nEND\n")
        open(mainp, "w", encoding="utf-8").write(
            "int tf_fma(void);\nint main(void){ return tf_fma(); }\n")
        for tag, fmt_env in (("TRV2", None), ("TRV1", "1")):
            outp = os.path.join(d, "fma_main_%s.trv" % tag)
            env = dict(os.environ)
            env.pop("TRV_FORMAT", None)
            env.pop("TRV_PACK12", None)
            env.pop("TRV_COMPACT", None)
            if fmt_env:
                env["TRV_FORMAT"] = fmt_env
            r = subprocess.run([ccbin, mainp, outp, "-l", libp], env=env,
                               capture_output=True, text=True, timeout=90)
            check("C 编译器 .trvo FMA 编译（%s）" % tag, r.returncode == 0,
                  (r.stderr or r.stdout)[-200:])
            if r.returncode == 0 and os.path.exists(outp):
                rc = subprocess.run([CVM, outp, "/dev/null"], capture_output=True,
                                    timeout=30).returncode
                check("C 编译器 .trvo FMA CVM 执行（%s）" % tag, rc == 10, rc)
    finally:
        shutil.rmtree(d, ignore_errors=True)


test_cc_fma_object()


# ===========================================================================
# 3. PyVM：4 变体 × 5 舍入 × 2 精度 + 边界（与 float.py oracle 逐位）
# ===========================================================================
_cpu_cache = {}


def run_py_direct(a, b, c, rm, var, prec, stream=False):
    name = fma_name(var, prec)
    w = enc_fma(var, prec, rm, rd=3, rs1=0, rs2=1, rs3=2)
    key = (name, rm, stream)
    if key not in _cpu_cache:
        if stream:
            cpu = vm.VM.from_stream(isa.pack_stream([w]), mem_size=4096)
        else:
            cpu = vm.VM([w], mem_size=4096)
        _cpu_cache[key] = cpu
    cpu = _cpu_cache[key]
    cpu.pc = 0
    cpu.halted = False
    cpu.steps = 0
    cpu.regs[0] = 0
    cpu.freg[0], cpu.freg[1], cpu.freg[2], cpu.freg[3] = a, b, c, 0
    cpu.step()
    return cpu.freg[3]


for var in range(4):
    for prec in (0, 1):
        f = FMT[prec]
        a, b, c = f.encode(2.0), f.encode(3.0), f.encode(4.0)
        want = tf.f_fma(a, b, c, f, 0, var)
        got_slot = run_py_direct(a, b, c, 0, var, prec, False)
        got_stream = run_py_direct(a, b, c, 0, var, prec, True)
        check("PyVM %s 2*3+4 槽/流" % fma_name(var, prec),
              got_slot == want and got_stream == want, (hex(got_slot), hex(want)))

# 舍入模式差异用例（非 base-3 有限小数）
for prec in (0, 1):
    f = FMT[prec]
    cases = [(f.encode(1.5), f.encode(2.25), f.encode(0.0)),
             (f.encode(1.0), f.encode(1.0), f.encode(0.5))]
    for a, b, c in cases:
        outs = []
        for rm in range(5):
            want = tf.f_fma(a, b, c, f, rm, 0)
            got = run_py_direct(a, b, c, rm, 0, prec, rm % 2 == 1)
            outs.append(got)
            check("PyVM §舍入 %s rm=%s" % (f.name, RM_NAMES[rm]), got == want,
                  (hex(got), hex(want)))
        check("PyVM %s 舍入模式确有差异（RTZ/RDN 与 RUP/RNE）" % f.name,
              len(set(outs)) >= 2, [hex(x) for x in outs])


def raw_pool(fmt, rng, n):
    pool = [fmt.ZERO_POS, fmt.ZERO_NEG, fmt.INF_POS, fmt.INF_NEG, fmt.NAN,
            1, fmt.P_NORM - 1, fmt.P_NORM, fmt.P_MANT - 1,
            (fmt.max_exp - 1) * fmt.P_MANT + (fmt.P_MANT - 1),
            fmt.max_exp - 1 and (fmt.max_exp - 1) * fmt.P_MANT,
            fmt.P_SIGN, fmt.P_SIGN + 1, fmt.P_SIGN + fmt.P_NORM]
    while len(pool) < n:
        kind = rng.randrange(4)
        if kind == 0:
            E = rng.randrange(0, fmt.max_exp)
            M = rng.randrange(0, fmt.P_MANT)
        elif kind == 1:
            E, M = 0, rng.randrange(0, fmt.P_NORM)
        elif kind == 2:
            E = rng.choice([0, 1, fmt.max_exp - 2, fmt.max_exp - 1])
            M = rng.randrange(0, fmt.P_MANT)
        else:
            E = fmt.max_exp
            M = rng.choice([0, 1, 2])
        s = rng.randrange(2)
        pool.append(s * fmt.P_SIGN + E * fmt.P_MANT + M)
    return pool


rng = random.Random(20270102)
dircases = 0
dirbad = 0
for prec in (0, 1):
    f = FMT[prec]
    pool = raw_pool(f, rng, 24)
    for var in range(4):
        for rm in range(5):
            for _ in range(4):
                a, b, c = rng.choice(pool), rng.choice(pool), rng.choice(pool)
                want = tf.f_fma(a, b, c, f, rm, var)
                got = run_py_direct(a, b, c, rm, var, prec, stream=(dircases % 3 == 2))
                dircases += 1
                if got != want:
                    dirbad += 1
                    if dirbad <= 3:
                        print("  fma mismatch", f.name, var, rm, hex(a), hex(b), hex(c),
                              hex(got), hex(want))
check("PyVM 随机 FMA oracle（%d 例，槽/流）" % dircases, dirbad == 0, dirbad)

# 特殊值/边界：NaN、Inf×0、Inf-Inf、±0 符号、精确抵消、次正规、上溢/下溢
for prec in (0, 1):
    f = FMT[prec]
    one, two, three = f.encode(1.0), f.encode(2.0), f.encode(3.0)
    maxfin = (f.max_exp - 1) * f.P_MANT + (f.P_MANT - 1)
    specials = [
        ("NaN 输入", f.NAN, one, two, 0, 0, f.NAN),
        ("Inf*0+5", f.INF_POS, f.ZERO_POS, f.encode(5.0), 0, 0, f.NAN),
        ("Inf*finite+ -Inf", f.INF_POS, one, f.INF_NEG, 0, 0, f.NAN),
        ("Inf*finite+5", f.INF_POS, one, f.encode(5.0), 0, 0, f.INF_POS),
        ("finite*finite+Inf", one, one, f.INF_NEG, 0, 0, f.INF_NEG),
        ("+0*+0 + +0", f.ZERO_POS, f.ZERO_POS, f.ZERO_POS, 0, 0, f.ZERO_POS),
        ("+0*+0 + -0 RNE", f.ZERO_POS, f.ZERO_POS, f.ZERO_NEG, 0, 0, f.ZERO_POS),
        ("+0*+0 + -0 RDN", f.ZERO_POS, f.ZERO_POS, f.ZERO_NEG, 2, 0, f.ZERO_NEG),
        ("2*3-6 精确抵消 RNE", two, three, f.encode(6.0), 0, 1, f.ZERO_POS),
        ("2*3-6 精确抵消 RDN", two, three, f.encode(6.0), 2, 1, f.ZERO_NEG),
        ("次正规+次正规", 1, one, 1, 0, 0, 2),
        ("次正规*2+0", 1, two, f.ZERO_POS, 0, 0, 2),
        ("上溢 RNE", maxfin, two, f.ZERO_POS, 0, 0, f.INF_POS),
        ("上溢 RTZ", maxfin, two, f.ZERO_POS, 1, 0, maxfin),
        ("上溢 RDN", maxfin, two, f.ZERO_POS, 2, 0, maxfin),
        ("上溢 RUP", maxfin, two, f.ZERO_POS, 3, 0, f.INF_POS),
        ("负上溢 RDN", f.P_SIGN + maxfin, two, f.ZERO_POS, 2, 0, f.INF_NEG),
        ("负上溢 RUP", f.P_SIGN + maxfin, two, f.ZERO_POS, 3, 0, f.P_SIGN + maxfin),
        ("下溢 RNE", 1, 1, f.ZERO_POS, 0, 0, f.ZERO_POS),
        ("下溢 RUP", 1, 1, f.ZERO_POS, 3, 0, 1),
        ("负下溢 RDN", f.P_SIGN + 1, 1, f.ZERO_POS, 2, 0, f.P_SIGN + 1),
        ("负下溢 RUP", f.P_SIGN + 1, 1, f.ZERO_POS, 3, 0, f.ZERO_NEG),
    ]
    for label, a, b, c, rm, var, want in specials:
        got = run_py_direct(a, b, c, rm, var, prec, stream=False)
        check("PyVM %s %s" % (f.name, label), got == want, (hex(got), hex(want)))


# ===========================================================================
# 4. CVM（TRV1 槽制 + TRV2 流制）逐字节对拍
# ===========================================================================
def write_trv1(path, tokens, segs):
    slots = []
    for w in tokens:
        if (w % 27) == isa.LONG_OPCODE:
            slots.append(w % isa.MOD_W)
            slots.append((w // isa.MOD_W) % isa.MOD_W)
        else:
            slots.append(w)
    buf = bytearray(b"TRV1") + struct.pack("<III", 1, len(slots), len(segs))
    for w in slots:
        buf += struct.pack("<I", w & 0xFFFFFFFF)
    for addr, data in segs:
        buf += struct.pack("<II", addr, len(data)) + bytes(data)
    open(path, "wb").write(buf)


def write_trv2(path, tokens, segs):
    stream = isa.pack_stream(tokens)
    buf = bytearray(b"TRV2") + struct.pack("<III", 1, len(stream), len(segs))
    buf += bytes(stream)
    for addr, data in segs:
        buf += struct.pack("<II", addr, len(data)) + bytes(data)
    open(path, "wb").write(buf)


def raw_to_trytes(raw, n=8):
    """40-trit raw → n 个 base-243 tryte 字节（VM 内存按 tryte 编址）。"""
    return bytes((raw // (243 ** i)) % 243 for i in range(n))


def fma_prog(a, b, c, rm, var, prec):
    E = isa.encode
    longw = enc_fma(var, prec, rm, rd=3, rs1=0, rs2=1, rs3=2)
    return [
        E("FLW", rd=0, rs1=0, imm=100),
        E("FLW", rd=1, rs1=0, imm=108),
        E("FLW", rd=2, rs1=0, imm=116),
        longw,
        E("FSW", rs1=0, rs2=3, imm=124),
        E("ADDI", rd=10, rs1=0, imm=1),
        E("ADDI", rd=11, rs1=0, imm=124),
        E("ADDI", rd=12, rs1=0, imm=8),
        E("ADDI", rd=17, rs1=0, imm=64),
        E("ECALL"),
        E("ADDI", rd=10, rs1=0, imm=0),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ], [(100, raw_to_trytes(a) + raw_to_trytes(b) + raw_to_trytes(c) + bytes(8))]


def run_cvm(path):
    r = subprocess.run([CVM, path, "/dev/null"], capture_output=True, timeout=30)
    return r.returncode, bytes(r.stdout)


if os.path.isfile(CVM):
    cases = []
    # 8 条指令基本语义（每个变体覆盖两档）
    for var in range(4):
        for prec in (0, 1):
            f = FMT[prec]
            cases.append((f.encode(2.0), f.encode(3.0), f.encode(4.0), 0, var, prec))
    # 5 个舍入模式 × 2 精度（非精确值）
    for prec in (0, 1):
        f = FMT[prec]
        for rm in range(5):
            cases.append((f.encode(1.5), f.encode(2.25), f.encode(0.0), rm, 0, prec))
    # 特殊值/边界
    for prec in (0, 1):
        f = FMT[prec]
        maxfin = (f.max_exp - 1) * f.P_MANT + (f.P_MANT - 1)
        cases += [
            (f.NAN, f.encode(1.0), f.encode(2.0), 0, 0, prec),
            (f.INF_POS, f.ZERO_POS, f.encode(5.0), 0, 0, prec),
            (f.ZERO_POS, f.ZERO_POS, f.ZERO_NEG, 2, 0, prec),
            (1, 1, f.ZERO_POS, 3, 0, prec),
            (maxfin, f.encode(2.0), f.ZERO_POS, 1, 0, prec),
        ]

    bad1 = bad2 = total1 = total2 = 0
    for a, b, c, rm, var, prec in cases:
        f = FMT[prec]
        want = tf.f_fma(a, b, c, f, rm, var)
        exp = raw_to_trytes(want)
        tokens, segs = fma_prog(a, b, c, rm, var, prec)
        fd1, p1 = tempfile.mkstemp(prefix="fma_t1_", suffix=".trv")
        os.close(fd1)
        fd2, p2 = tempfile.mkstemp(prefix="fma_t2_", suffix=".trv2")
        os.close(fd2)
        try:
            write_trv1(p1, tokens, segs)
            write_trv2(p2, tokens, segs)
            rc1, out1 = run_cvm(p1)
            rc2, out2 = run_cvm(p2)
            total1 += 1
            total2 += 1
            if rc1 != 0 or out1 != exp:
                bad1 += 1
                if bad1 <= 3:
                    print("  CVM TRV1 mismatch", f.name, var, rm, rc1,
                          out1.hex(), exp.hex())
            if rc2 != 0 or out2 != exp:
                bad2 += 1
                if bad2 <= 3:
                    print("  CVM TRV2 mismatch", f.name, var, rm, rc2,
                          out2.hex(), exp.hex())
        finally:
            for p in (p1, p2):
                try:
                    os.unlink(p)
                except OSError:
                    pass
    check("CVM TRV1 FMA 全矩阵逐字节（%d 例）" % total1, bad1 == 0, bad1)
    check("CVM TRV2 FMA 全矩阵逐字节（%d 例）" % total2, bad2 == 0, bad2)

    # 非法长指令陷阱：TRV1 槽制，mtvec=slot7*4=28，handler exit 1；不 trap 路径 exit 7
    bad_long = enc_fma(0, 1, 0) + 3 ** 27      # reserved 非零
    E = isa.encode
    trap_prog = [
        E("ADDI", rd=1, rs1=0, imm=28),
        E("CSRRW", rd=0, rs1=1, imm=isa.CSR["mtvec"]),
        bad_long,
        E("ADDI", rd=10, rs1=0, imm=EXIT_NO_TRAP),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
        E("ADDI", rd=10, rs1=0, imm=EXIT_TRAP),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ]
    ptrap = vm.VM(trap_prog, mem_size=1 << 20)
    ptrap.run(max_steps=30)
    check("PyVM 非法长指令 → trap exit=1",
          ptrap.exit_code == EXIT_TRAP and bool(ptrap.trap_log),
          (ptrap.exit_code, ptrap.trap_log[:1]))
    fd, pt = tempfile.mkstemp(prefix="fma_trap_", suffix=".trv")
    os.close(fd)
    try:
        write_trv1(pt, trap_prog, [])
        rc, _ = run_cvm(pt)
        check("CVM 非法长指令 → trap exit=1", rc == EXIT_TRAP, rc)
    finally:
        try:
            os.unlink(pt)
        except OSError:
            pass
else:
    print("SKIP CVM：未找到 %s" % CVM)


print("FMA_E2E %s: %d PASS / %d FAIL" %
      ("OK" if failed == 0 else "FAIL", passed, failed))
sys.exit(0 if failed == 0 else 1)
