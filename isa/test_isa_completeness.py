#!/usr/bin/env python3
"""TriRV ISA 完整性回归测试。

覆盖上一轮体检发现的全部缺口：
  A. 编解码往返：INST 全表 encode->decode 自洽（含 TSEXT / EBREAK）
  B. Python VM：9 条补齐指令 + TSEXT + LB/LH 符号扩展 + MULH 负数
  C. C VM 差分对照：同一程序在 Python VM 与 C VM 上结果一致
  D. 汇编器：U/J 13-trit 立即数不再截断

用法：python3 test_isa_completeness.py
"""
import os, struct, subprocess, sys, tempfile
_HERE = os.path.dirname(os.path.abspath(os.path.realpath(__file__)))  # isa/（经根符号链接调用时也要落到真身）
_ROOT = os.path.dirname(_HERE)                            # 仓库根
sys.path.insert(0, _ROOT)
for _d in ("isa", "vm", "float", "cc", "tools", "wasm"):
    _p = os.path.join(_ROOT, _d)
    if _p not in sys.path:
        sys.path.insert(0, _p)
sys.path.append(os.path.join(_ROOT, "tests"))
import _bootstrap  # noqa: E402,F401  临时目录钉在仓库 tmp/（NamedTemporaryFile 不再落系统临时目录；tests/test_script_paths.py）
import isa as isa
from vm import VM, s

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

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

def run_py(insts, init_regs=None, init_mem=None, max_steps=20):
    v = VM(list(insts))
    if init_regs:
        for r, val in init_regs.items():
            v.regs[r] = val % isa.MOD_X
    if init_mem:
        for addr, val in init_mem.items():
            v.mem[addr] = val % 243
    v.run(max_steps=max_steps)
    return v

def sign5(t):   return t if t <= 121 else t - 243
def sign10(t):  return t if t <= (3**10-1)//2 else t - 3**10

e = isa.encode

# ---------------------------------------------------------------- A. 编解码往返
print("\n=== A. 编解码往返（全指令表）===")
rt_ok = rt_bad = 0
for name, (op, fn, f2, fmt) in isa.INST.items():
    # 为每种格式构造一组代表性参数
    if fmt == "R":
        kw = dict(rd=5, rs1=3, rs2=7)
    elif fmt == "L":
        kw = dict(rd=5, rs1=3, rs2=7, rs3=9, rm=0)
    elif fmt == "I":
        kw = dict(rd=5, rs1=3, imm=11)
    elif fmt in ("S", "B"):
        kw = dict(rs1=3, rs2=7, imm=11)
    else:  # U / J
        kw = dict(rd=5, imm=3000)
    raw = isa.encode(name, **kw)
    d = isa.decode(raw)
    if d["inst"] == name:
        rt_ok += 1
    else:
        rt_bad += 1
        print(f"    往返失败: {name} -> {d['inst']} (trits={d['trits']})")
check(f"全部 {len(isa.INST)} 条指令 encode->decode 自洽", rt_bad == 0,
      f"(ok={rt_ok}, bad={rt_bad})")
check("EBREAK 不再退化为 ECALL", isa.decode(e("EBREAK"))["inst"] == "EBREAK")
check("TSEXT 已在指令表", "TSEXT" in isa.INST and isa.decode(e("TSEXT", rd=1, rs1=2))["inst"] == "TSEXT")

# ---------------------------------------------------------------- B. Python VM 语义
print("\n=== B. Python VM 补齐指令语义 ===")
# SRA (寄存器) / SRAI (立即数): 向零取整
for val, sh, exp in [(-90, 1, -30), (90, 1, 30), (-6, 1, -2)]:
    v = run_py([e("SRA", rd=1, rs1=2, rs2=3), e("ECALL")], {2: val, 3: sh})
    check(f"SRA({val},{sh})={exp}", s(v.regs[1]) == exp, f"got {s(v.regs[1])}")
for val, imm, exp in [(-91, 1, -30), (91, 1, 30)]:
    v = run_py([e("SRAI", rd=1, rs1=2, imm=imm), e("ECALL")], {2: val})
    check(f"SRAI({val},{imm})={exp} (向零)", s(v.regs[1]) == exp, f"got {s(v.regs[1])}")
# SLLI / SRLI
v = run_py([e("SLLI", rd=1, rs1=2, imm=2), e("ECALL")], {2: 5})
check("SLLI(5,2)=45", s(v.regs[1]) == 45, f"got {s(v.regs[1])}")
v = run_py([e("SRLI", rd=1, rs1=2, imm=1), e("ECALL")], {2: 90})
check("SRLI(90,1)=30", s(v.regs[1]) == 30, f"got {s(v.regs[1])}")
# 分支 BGE / BLTU / BGEU：构造 taken 时跳到 x1=1，not taken 时 x1=0
def branch_test(mn, r1, r2, exp_taken):
    prog = [e(mn, rs1=1, rs2=2, imm=2),          # taken -> pc+2 (跳过下条)
            e("ADDI", rd=3, rs1=0, imm=1),       # not taken 路径: x3=1
            e("ADDI", rd=4, rs1=0, imm=9),       # taken 目标: x4=9
            e("ECALL")]
    v = run_py(prog, {1: r1, 2: r2})
    taken = s(v.regs[3]) == 0
    return taken == exp_taken
check("BGE 有符号 >= 正确", branch_test("BGE", 5, 5, True))
check("BGE 不低于时不跳", branch_test("BGE", 3, 5, False))
check("BLTU 无符号 < 正确", branch_test("BLTU", 0, 2, True))  # 0 < 2
check("BGEU 无符号 >= 正确", branch_test("BGEU", 3, 2, True))
# AUIPC
v = run_py([e("AUIPC", rd=1, imm=3), e("ECALL")])
check("AUIPC(imm=3)=3*3^7", s(v.regs[1]) == 3 * 3**7, f"got {s(v.regs[1])}")
# FENCE 不抛异常
v = run_py([e("FENCE"), e("ADDI", rd=1, rs1=0, imm=7), e("ECALL")])
check("FENCE 作为 NOP 不中断执行", s(v.regs[1]) == 7)
# TSEXT
for raw, exp in [(242, -1), (5, 5), (200, -43)]:
    v = run_py([e("TSEXT", rd=1, rs1=2), e("ECALL")], {2: raw})
    check(f"TSEXT({raw})={exp}", s(v.regs[1]) == exp, f"got {s(v.regs[1])}")
# EBREAK 现在可触发断点陷入（U 态 mtvec 需先设置；这里只验证不抛"未实现指令"）
v = VM([e("EBREAK"), e("ECALL")]); v.priv = 3
try:
    v.run(max_steps=3); ebreak_ok = True
except RuntimeError as ex:
    ebreak_ok = False
check("EBREAK 不再抛未实现异常", ebreak_ok)
# LB/LH 与 RISC-V 完全一致：LB/LH 符号扩展，LBU/LHU 零扩展。
# 5 trit 半阈值 (3^5-1)//2 = 121；10 trit 半阈值 (3^10-1)//2 = 29524。
for raw, exp in [(242, -1), (122, -121), (121, 121), (100, 100), (0, 0)]:
    v = run_py([e("LB", rd=1, rs1=2, imm=0), e("ECALL")], {2: 100}, {100: raw})
    check(f"LB({raw})={exp} 符号扩展", s(v.regs[1]) == exp, f"got {s(v.regs[1])}")
for raw in (242, 200, 121):
    v = run_py([e("LBU", rd=1, rs1=2, imm=0), e("ECALL")], {2: 100}, {100: raw})
    check(f"LBU({raw})={raw} 零扩展", v.regs[1] == raw, f"got {v.regs[1]}")
for w, exp_lh, exp_lhu in [(59048, -1, 59048),        # 10 trit 全 2
                           (29524, 29524, 29524),     # 正半区上界
                           (29525, -29524, 29525),    # 负半区下界
                           (12345, 12345, 12345)]:
    lo10, hi10 = w % 243, w // 243
    v = run_py([e("LH", rd=1, rs1=2, imm=0), e("ECALL")], {2: 100}, {100: lo10, 101: hi10})
    check(f"LH({w})={exp_lh} 符号扩展", s(v.regs[1]) == exp_lh, f"got {s(v.regs[1])}")
    v = run_py([e("LHU", rd=1, rs1=2, imm=0), e("ECALL")], {2: 100}, {100: lo10, 101: hi10})
    check(f"LHU({w})={exp_lhu} 零扩展", v.regs[1] == exp_lhu, f"got {v.regs[1]}")
# MULH 负数: (-1)*2 高半 = -1 (floor)
v = run_py([e("MULH", rd=1, rs1=2, rs2=3), e("ECALL")], {2: -1, 3: 2})
check("MULH(-1,2)=-1 (floor)", s(v.regs[1]) == -1, f"got {s(v.regs[1])}")

# ---------------------------------------------------------------- D. 汇编器
print("\n=== D. 汇编器 13-trit 立即数 ===")
import asm
out, _ = asm.assemble("LUI x1, 74565")
check("LUI 74565 不截断", isa.decode(out[0])["imm"] == 74565)
out, _ = asm.assemble("AUIPC x2, -1")
check("AUIPC -1 = 3^13-1", isa.decode(out[0])["imm"] == 3**13 - 1)

# ---------------------------------------------------------------- C. C VM 差分
print("\n=== C. Python VM vs C VM 差分对照 ===")
ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))     # 仓库根（经根目录符号链接调用时 abspath 不解引用）
CVM = os.path.join(ROOT, "vm", "bin", "trirv_vm")                       # 与回归其余套件同一份，受构建管理
CVM_DEPS = (os.path.join(ROOT, "vm", "c", "vm.c"), os.path.join(ROOT, "float", "float.h"))

def ensure_cvm():
    """vm/bin/trirv_vm 缺失或比源码旧就重建（口径同 tests/run_all_tests.py）。

    不回退到系统 /tmp 里的残留件：/tmp 重启即清，那里的旧二进制还会把「C VM 一致」
    验在过期的实现上。构建不出来返回 False，由调用处判 FAIL，不静默跳过。"""
    if os.path.exists(CVM) and all(os.path.getmtime(CVM) >= os.path.getmtime(d) for d in CVM_DEPS):
        return True
    os.makedirs(os.path.dirname(CVM), exist_ok=True)
    for c in ("clang", "gcc", "cc"):
        try:
            r = subprocess.run([c, "-O2", "-I", ROOT, "-o", CVM, CVM_DEPS[0], "-lm"], capture_output=True)
        except OSError:                # 该编译器未安装
            continue
        if r.returncode == 0:
            return True
    return False

if ensure_cvm():
    def dump_trv(insts, seg=None):
        """生成 TRV1 程序；在末尾放 SW 把 x1..x3 写入结果区，供 -o dump。"""
        raws = list(insts)
        data = b"TRV1" + struct.pack("<III", 1, len(raws), 0)
        for r in raws:
            data += struct.pack("<I", r & 0xFFFFFFFF)
        return data

    # 结果写内存地址 1000（8 tryte/字，可用单条 ADDI 装载）。构造：算出 x1，SW x1,0(x2),ECALL
    RESULT = 1000
    def cvm_case(name, setup, op_insts, expected):
        # setup: (regs dict) ; op 计算到 x1
        prog = []
        for r, val in setup.items():
            prog.append(e("ADDI", rd=r, rs1=0, imm=val % 2187))  # 小数用 ADDI 装载
        prog += op_insts
        prog.append(e("ADDI", rd=2, rs1=0, imm=RESULT % 2187))
        prog.append(e("SW", rs2=1, rs1=2, imm=0))
        prog.append(e("ECALL"))
        # Python 侧
        pv = run_py(prog, max_steps=40)
        py_word = pv._load_word(RESULT)
        # C 侧
        trv = dump_trv(prog)
        with tempfile.NamedTemporaryFile(suffix=".trv", delete=False) as f:
            f.write(trv); path = f.name
        try:
            r = subprocess.run([CVM, "-o", str(RESULT), path], capture_output=True, timeout=10)
            c_bytes = r.stdout[:8]
            c_word = sum(c_bytes[i] * 3**(5*i) for i in range(8)) % isa.MOD_X if len(c_bytes) == 8 else None
        finally:
            os.unlink(path)
        check(f"C/Python 一致: {name}", c_word == py_word == expected % isa.MOD_X,
              f"(py={s(py_word)}, c={s(c_word) if c_word is not None else 'ERR'}, exp={s(expected)})")

    # 用能让 ADDI 装载的小立即数做 setup；SRA(6,1) 等
    # setup x2=6(ADDI), x3=1(ADDI)
    cvm_case("SRA(6,1)=2", {2: 6, 3: 1}, [e("SRA", rd=1, rs1=2, rs2=3)], 2)
    cvm_case("SLLI(5,2)=45", {2: 5}, [e("SLLI", rd=1, rs1=2, imm=2)], 45)
    cvm_case("TSEXT(5)=5", {2: 5}, [e("TSEXT", rd=1, rs1=2)], 5)
    cvm_case("SRLI(90,1)=30", {2: 90}, [e("SRLI", rd=1, rs1=2, imm=1)], 30)
else:
    check("C VM 二进制就绪（vm/bin/trirv_vm 可构建）", False,
          f"{CVM} 缺失或过期，且自动构建失败（需要 clang/gcc/cc）")

# ---------------------------------------------------------------- E. 第二轮深度审查修复
print("\n=== E. 第二轮审查修复（编译器大栈帧/大常量/短路 + VM 边界）===")
import cc_backend as cc

def run_c(src, steps=3000000):
    """C 源码 -> 编译 -> Python VM 执行，返回 (a0有符号值, cpu)。"""
    prog, labels, txt, strs = cc.compile_c(src)
    cpu = VM(prog, mem_init=strs or None).run(max_steps=steps)
    return s(cpu.regs[10]), cpu

# E1. 大栈帧：单个函数局部变量区 > 1093（7-trit 上限）时，prologue 抬栈、
#     访存偏移都不能当 7-trit 立即数，否则踩栈/访错地址。跨调用验证局部保留。
BIG = ("void g(){ int b[200]; int i=0; while(i<200){ b[i]=99; i=i+1; } }\n"
       "int main(){ int a[200]; a[150]=11; g(); return a[150]; }")
got, _ = run_c(BIG)
check("大栈帧：跨调用后 a[150] 仍为 11", got == 11, f"got {got}")

# E2. 大常量 >= 3^20：分段装载，覆盖到 40-trit 边界与回绕（ADR-01 v2：3^40 恰装 uint64）
# 注意：>3^40 的字面量在 C 编译器被正确拒绝（40-trit 值域检查）——mod 行为经分段装载间接覆盖
for n in (3**20, 3**20-1, 3**21, 10**12, 3**40-1, 3**40-2):
    got, _ = run_c(f"int main(){{ return {n}; }}")
    check(f"大常量 {n} 装载正确", got == s(n % isa.MOD_X), f"got {got}, exp {s(n % isa.MOD_X)}")

# E3. 短路求值：左边定结果时不求值右边（右边函数有副作用）
PRE = "int f(int*p){ *p=*p+1; return 1; } "
for expr, exp in [("0 && f(&side)", 0), ("1 || f(&side)", 1),
                  ("1 && f(&side)", 11), ("0 || f(&side)", 11)]:
    src = PRE + f"int main(){{ int side; int r; side=0; r=({expr}); return side*10+r; }}"
    got, _ = run_c(src)
    check(f"短路求值 {expr} (f 副作用={exp//10})", got == exp, f"got {got}, exp {exp}")

# E4. VM 边界（Python 侧）：负移位、负 PC、write 负 count
for op in ("SLLI", "SRLI", "SRAI"):
    v = run_py([e("ADDI", rd=2, rs1=0, imm=5), e(op, rd=1, rs1=2, imm=2186), e("ECALL")])
    check(f"{op} 负移位立即数 -> 0（无符号解释）", v.regs[1] == 0, f"got {v.regs[1]}")
v = run_py([e("ADDI", rd=1, rs1=0, imm=2186), e("JALR", rd=0, rs1=1, imm=0),
            e("ADDI", rd=10, rs1=0, imm=99), e("ECALL")])
check("负 PC（JALR->-1）停机且后续指令不执行", v.halted and v.regs[10] == 0,
      f"halted={v.halted}, x10={v.regs[10]}")
v = run_py([e("ADDI", rd=10, rs1=0, imm=1), e("ADDI", rd=12, rs1=0, imm=2186),
            e("ADDI", rd=17, rs1=0, imm=64), e("ECALL")])
check("write(count=-1) 返回 -EINVAL", s(v.regs[10]) == -22, f"got {s(v.regs[10])}")

# E5. C VM 差分：负移位与 Python 一致
CVM2 = CVM
if os.path.exists(CVM2):
    def _dump_trv(insts):
        return b"TRV1" + struct.pack("<III", 1, len(insts), 0) + \
               b"".join(struct.pack("<I", r & 0xFFFFFFFF) for r in insts)
    for op in ("SLLI", "SRLI", "SRAI"):
        prog = [e("ADDI", rd=2, rs1=0, imm=5), e(op, rd=1, rs1=2, imm=2186),
                e("ADDI", rd=3, rs1=0, imm=1000), e("SW", rs2=1, rs1=3, imm=0), e("ECALL")]
        pv = run_py(prog, max_steps=40)
        pyw = pv._load_word(1000)
        with tempfile.NamedTemporaryFile(suffix=".trv", delete=False) as f:
            f.write(_dump_trv(prog)); path = f.name
        try:
            r = subprocess.run([CVM2, "-o", "1000", path], capture_output=True, timeout=5)
            cb = r.stdout[:8]
            cw = sum(cb[i]*3**(5*i) for i in range(8)) % isa.MOD_X if len(cb) == 8 else None
        finally:
            os.unlink(path)
        check(f"C/Python 一致: {op} 负移位 -> 0", cw == pyw == 0,
              f"(py={pyw}, c={cw})")
else:
    print(f"  [SKIP] C VM 二进制不存在，无法做边界差分")

print("\n=== F. PC 按 tryte 编址（指令 i 地址 = 4*i）===")
# F1. JAL 链接地址 = old_pc + 4（下一条 tryte 地址）
v = run_py([e("JAL", rd=1, imm=1), e("ECALL")], max_steps=5)
check("JAL 链接地址=4(tryte)", v.regs[1] == 4, f"ra={v.regs[1]}")
# F2. 分支目标 = old_pc + 4*imm（+2 槽 -> +8 tryte，跳过 99）
v = run_py([e("ADDI", rd=1, rs1=0, imm=1), e("BEQ", rs1=1, rs2=0, imm=2),
            e("ADDI", rd=10, rs1=0, imm=99), e("ADDI", rd=10, rs1=0, imm=7), e("ECALL")],
           max_steps=10)
check("分支 +2 槽跳到 +8 tryte", s(v.regs[10]) == 7, f"x10={s(v.regs[10])}")
# F3. AUIPC 基于 tryte PC（在槽1=地址4 执行，imm=1 -> 4+3^7）
v = run_py([e("ADDI", rd=0, rs1=0, imm=0), e("AUIPC", rd=1, imm=1), e("ECALL")], max_steps=5)
check("AUIPC 基于 tryte PC", s(v.regs[1]) == 4 + 3**7, f"x1={s(v.regs[1])}")
# F4. 负 JALR 目标向下对齐（floor），非法 PC 停机而非回绕到 0
v = run_py([e("ADDI", rd=1, rs1=0, imm=2186), e("JALR", rd=0, rs1=1, imm=0),
            e("ADDI", rd=10, rs1=0, imm=99), e("ECALL")], max_steps=20)
check("负 JALR 停机不回绕", v.halted and v.regs[10] == 0,
      f"halted={v.halted} x10={s(v.regs[10])}")
# F5. mepc/mtvec 存 tryte 地址：非法指令在槽2 -> mepc=8；mtvec=槽3 地址 12
v = run_py([e("ADDI", rd=1, rs1=0, imm=12), e("CSRRW", rd=0, rs1=1, imm=isa.CSR["mtvec"]),
            25, e("MRET")], max_steps=10)   # 槽2 用保留 opcode 25（26 已是 ADR-63 长指令前缀）；槽3 MRET 返回 mepc=8
if v.trap_log:
    check("mepc 存 tryte 地址(8)", v.csr[isa.CSR["mepc"]] == 8, f"mepc={v.csr[isa.CSR['mepc']]}")
    check("mtvec tryte 地址(12)跳转", v.trap_log[0][2] == 12, f"to={v.trap_log[0][2]}")
else:
    check("非法指令触发 trap", False, "trap_log 空")
# F6. C/Python 差分：JAL/分支/负JALR 两版一致
CVM3 = CVM
if os.path.exists(CVM3):
    def _pc_diff(prog, slot):
        # 把寄存器 x10 存到 mem[1000] 供 C VM dump；slot=存 x10 前已完成的跳转
        pv = run_py(prog, max_steps=60)
        pyw = pv._load_word(1000)
        data = b"TRV1" + struct.pack("<III", 1, len(prog), 0) + \
               b"".join(struct.pack("<I", r & 0xFFFFFFFF) for r in prog)
        with tempfile.NamedTemporaryFile(suffix=".trv", delete=False) as f:
            f.write(data); path = f.name
        try:
            r = subprocess.run([CVM3, "-o", "1000", path], capture_output=True, timeout=5)
            cb = r.stdout[:8]
            cw = sum(cb[i]*3**(5*i) for i in range(8)) % isa.MOD_X if len(cb) == 8 else None
        finally:
            os.unlink(path)
        return pyw, cw
    # 分支 +2 槽: x10=7 存 mem[1000]
    prog = [e("ADDI", rd=1, rs1=0, imm=1), e("BEQ", rs1=1, rs2=0, imm=2),
            e("ADDI", rd=10, rs1=0, imm=99), e("ADDI", rd=10, rs1=0, imm=7),
            e("ADDI", rd=3, rs1=0, imm=1000), e("SW", rs2=10, rs1=3, imm=0), e("ECALL")]
    pyw, cw = _pc_diff(prog, 4)
    check("C/Python 一致: tryte 分支", pyw == cw == 7, f"(py={pyw}, c={cw})")

# ---------------------------------------------------------------- G. ISA 决策固化一致性
print("\n=== G. ISA 设计决策固化（§9 D1–D5 已拍板）===")
D = getattr(isa, "ISA_DECISIONS", {})
check("决策表 D1–D5 齐全", set(D) == {"D1", "D2", "D3", "D4", "D5"}, f"keys={sorted(D)}")
check("每项决策含理由与被否决方案",
      all(d.get("reason") and d.get("rejected") for d in D.values()))
# D1：字长 20 trit 恰好填满 4 tryte 容器
check("D1 字长决策 = 实现 W = 20", D.get("D1", {}).get("word_trits") == isa.W == 20)
check("D1 20 trit 恰好填满 4 tryte 容器", isa.W == 4 * 5)
check("D1 否决依据: 3^21 != 2^32（无精确 32-bit 等效）", 3**21 != 2**32)
# D2：显式 3 补码符号扩展
check("D2 方案 = 显式 3 补码规整", "3's-complement" in D.get("D2", {}).get("scheme", ""))
check("D2 全 2 的 7-trit 立即数符号扩展为 -1",
      isa.sign_extend_imm(3**7 - 1) == (-1) % isa.MOD_X)
check("D2 正数符号扩展保持原值", isa.sign_extend_imm(5) == 5)
# D3（2026-11-19 撤销 27 方案）：32 寄存器 / 4-trit 字段，对齐 RISC-V x0-x31
import asm as _asm
check("D3 寄存器数决策 = 汇编器唯一寄存器号 = 32",
      D.get("D3", {}).get("regs") == len(set(_asm.REG.values())) == isa.NREG == 32)
check("D3 字段宽度决策 = 实现 rd 字段 4 trit",
      D.get("D3", {}).get("field_trits") == isa.F["rd"][1] - isa.F["rd"][0] + 1 == 4)
check("D3 4-trit 字段恰好填满 20 trit（3+4+2+4+4+3）", 3 + 4 + 2 + 4 + 4 + 3 == isa.W == 20)
check("D3 立即数布局未动: I=13..19 / S,B=3..6+17..19 / U,J=7..19",
      isa.F["rs2"] == (13, 16) and isa.F["rs1"] == (9, 12) and isa.F["rd"] == (3, 6))
check("D3 ABI 别名对齐 RISC-V: t3-t6=28..31, s2-s11=18..27",
      all(_asm.REG[k] < 32 for k in
          ["t0","t1","t2","t3","t4","t5","t6","a0","a7","s0","sp","ra","zero"])
      and _asm.REG["t3"] == 28 and _asm.REG["t6"] == 31
      and _asm.REG["s2"] == 18 and _asm.REG["s11"] == 27
      and _asm.REG["a0"] == 10 and _asm.REG["a7"] == 17)
# D4：I 型 7-trit / U 型 13-trit 立即数
check("D4 I 型立即数决策 = 实现 7 trit",
      D.get("D4", {}).get("i_imm_trits") == 7 and isa.decode(e("ADDI", imm=3**7-1))["imm"] == 3**7-1)
check("D4 U 型立即数决策 = 实现 13 trit",
      D.get("D4", {}).get("u_imm_trits") == 13 and isa.decode(e("LUI", imm=3**13-1))["imm"] == 3**13-1)
# D5：40-trit 数据字长（ADR-01 v2，2026-12-29；见 §9）
check("D5 字长决策 = 实现 XLEN = 40", D.get("D5", {}).get("xlen") == isa.XLEN == 40)
import cc_backend as _cc
check("D5 字长 = 8 tryte (long=pointer 同宽)", _cc.WORD_TRYTES == 8 == isa.XLEN // 5)

# ---------------------------------------------------------------------------
# E. 安全加固回归（B1–B6 修复，2026-12-28 ISA 安全审计）
# ---------------------------------------------------------------------------
# B4：assert → 显式 raise（-O 下 assert 失效）
try:
    isa.put_field(0, 13, 19, 3**7)
    pf_ok = False
except ValueError:
    pf_ok = True
check("E1 put_field 越界 → ValueError（非 assert）", pf_ok)
try:
    isa.put_field(5, 0, 2, 0)   # v=5 的 [2:0] 区非零（=2），重叠写入必报
    pfz_ok = False
except ValueError:
    pfz_ok = True
check("E2 put_field 目标区非零 → ValueError", pfz_ok)
try:
    isa.trit_str(3**7, 7)
    ts_ok = False
except ValueError:
    ts_ok = True
check("E3 trit_str 溢出 → ValueError", ts_ok)
# B3：encode 静默截断 → raise；负数回绕语义保留
try:
    isa.encode("ADDI", rd=1, rs1=0, imm=3**21)
    b3a = False
except ValueError:
    b3a = True
check("E4 ADDI imm=3^21 → ValueError（B3 静默截断根除）", b3a)
try:
    isa.encode("LUI", rd=1, imm=3**13)
    b3b = False
except ValueError:
    b3b = True
check("E5 LUI imm=3^13 → ValueError", b3b)
_d = isa.decode(isa.encode("ADDI", rd=1, rs1=0, imm=-5))
check("E6 负数 -5 回绕位模式 = 2182（语义保留）", _d["imm"] == 2182, f"got {_d['imm']}")
# B1：.H 高区 CSR imm = 地址-2187（此前漏减 2187）
_h1, _ = asm.assemble("CSRRW.H x1, x2, 3000")
_h2, _ = asm.assemble("CSRRW x1, x2, 3000")
_h3, _ = asm.assemble("CSRRW.H x1, x2, 813")
check("E7 CSRRW.H 高区地址减 2187（B1 修复）", isa.decode(_h1[0])["imm"] == 813, f"got {isa.decode(_h1[0])['imm']}")
check("E8 无后缀高区自动映射一致", isa.decode(_h2[0])["imm"] == 813)
check("E9 CSRRW.H 低区地址 813 → imm=813（offset 语义）", isa.decode(_h3[0])["imm"] == 813)
try:
    asm.assemble("CSRRW.H x1, x2, 3000, extra")
    b1x = False
except Exception:
    b1x = True
check("E10 .H 多余操作数仍报错", b1x)
# B2/B6：保留首 tryte 24-26 → 全宽 4-tryte + decode inst=None（双 VM illegal trap 契约）
_w = 24
_words = isa.stream_to_words([_w, 0, 0, 0])   # 补满 4 tryte（截断流是 stream_to_words 另一健壮性问题）
check("E11 保留首 tryte=24 → 全宽 4-tryte（B2 修复）", len(_words) == 1 and _words[0] == _w)
check("E12 decode(24) → inst None（双 VM illegal trap 契约）", isa.decode(_w)["inst"] is None)
_vm_r = VM([_w, isa.encode("EBREAK")])
try:
    _vm_r.run(max_steps=10); _vm_trap = False
except RuntimeError:
    _vm_trap = False
_vm_trap = _vm_r.csr[isa.CSR["mcause"]] == isa.CAUSE_ILLEGAL
check("E13 Python VM 保留指令 → CAUSE_ILLEGAL 陷阱", _vm_trap,
      f"mcause={_vm_r.csr.get(isa.CSR['mcause']) if hasattr(_vm_r,'csr') else '?'}")
# B7：&sym 仅 ADDI —— 文档断言（docstring 含警告）
_src = open(os.path.join(_HERE, "asm.py"), encoding="utf-8").read()
check("E15 &sym 仅 ADDI 已文档化（B7）", "只支持 ADDI" in _src)
# B8：parse_int 位模式直写语义 + 文档已载（正数全幅）
check("E16 parse_int 正数全幅直写", asm.parse_int("1500", 7) == 1500)

# ---------------------------------------------------------------------------
# F. ISA 加固属性测试（T1–T5，2026-12-29 安全审计 P1）
# ---------------------------------------------------------------------------
import random as _rand
_f_rng = _rand.Random(20261229)   # 固定种子：确定性可复现

# F1：保留 opcode 25 decode → inst None（24 已在 E11 覆盖；26 = 长指令前缀，ADR-63）
for _rop in (25,):
    _d = isa.decode(_rop)
    check(f"F1 保留 opcode {_rop} → inst None", _d["inst"] is None and _d["opcode"] == _rop)
_d26 = isa.decode(26)
check("F1 opcode 26 是长指令前缀（全零域→FMADD.TF20）",
      _d26["inst"] == "FMADD.TF20" and _d26.get("long") is True, _d26.get("inst"))
# F1b：三值 C 判宽一致性（首 tryte 24-25 → 全宽 4-tryte；26 → 长指令 8-tryte）
for _rop in (24, 25):
    _ws = isa.stream_to_words([_rop, 0, 0, 0])
    check(f"F1b opcode {_rop} → 全宽 4-tryte", len(_ws) == 1 and _ws[0] == _rop)
_ws26 = isa.stream_to_words([26, 0, 0, 0, 0, 0, 0, 0])
check("F1b opcode 26 → 长指令 8-tryte", len(_ws26) == 1 and _ws26[0] == 26)

# F2：非法输入确定性 fuzz（固定种子 200 例）
_fuzz_bad = 0
_fuzz_none = 0
for _ in range(200):
    _w = _f_rng.randrange(3**20)
    try:
        _d = isa.decode(_w)
        if _d["inst"] is None:
            _fuzz_none += 1   # 未匹配 → inst None（VM 层 illegal trap 契约）✓
        # 有 name → 合法解码，静默成功也可接受（合法指令空间内）
    except Exception:
        _fuzz_bad += 1
check("F2 decode 200 随机字零 crash", _fuzz_bad == 0, f"crash={_fuzz_bad}")
# stream_to_words 截断 → ValueError（B2 修复配套）
for _trunc in ([1,2], [1,2,3,4,5], [23]):
    try:
        isa.stream_to_words(_trunc)
        _tr_ok = False
    except ValueError:
        _tr_ok = True
    check(f"F2b 截断流 {len(_trunc)} tryte → ValueError", _tr_ok)

# F3：立即数四格式边界值（对齐 parse_int 语义：负回绕 / 正全幅 / 越界 raise）
# I 型 7-trit：范围 [-1093, 1093]（平衡），全幅 [0, 2186]
for _imm, _want_raise in [(0,0),(1093,0),(1094,0),(-1093,0),(-1094,1),(2186,0),(2187,1)]:
    try:
        _w = isa.encode("ADDI", rd=1, rs1=0, imm=_imm)
        _raised = 0
        _d = isa.decode(_w)
        _got = _d["imm"]
    except ValueError:
        _raised = 1; _got = -1; _w = 0
    if _want_raise:
        _ok = _raised == 1
    else:
        _ok = _raised == 0 and _d["imm"] == (_imm % 2187)
    check(f"F3 I 型 imm={_imm} {'raise' if _want_raise else '编码'}", _ok, f"got {_got}")
# U 型 13-trit：全幅 [0, 3^13-1]，无负数（U 型无符号）
for _imm in (0, 3**13-1, 3**13):
    try:
        _w = isa.encode("LUI", rd=1, imm=_imm)
        _raised = 0
    except ValueError:
        _raised = 1; _w = 0
    if _imm == 3**13:
        _ok = _raised == 1
    else:
        _ok = _raised == 0 and _w != 0
    check(f"F3b U 型 imm={_imm} {'raise' if _imm==3**13 else '编码'}", _ok)

print(f"\n=== 总结: {PASS} passed, {FAIL} failed ===")
sys.exit(1 if FAIL else 0)
