#!/usr/bin/env python3
"""D-07 非法指令完整性：双 VM 的保留寄存器码 / TC 子格式 6..8 陷阱。

规范（docs/isa/trirv-isa-spec-v1.0.md §2.4/§7，D-07）：
  - R/I/S/B 的合法寄存器字段 >=32（4-trit 字段的 32..80）必须触发
    CAUSE_ILLEGAL_INSTRUCTION；I 的 rs2、S/B 的 rd、U/J 的 rs1/rs2 是
    立即数片段，不属于寄存器检查；
  - TC 子格式 6/7/8 必须触发 CAUSE_ILLEGAL_INSTRUCTION；
  - CVM 与 PyVM 必须一致。

测试程序：mtvec 指向槽 6（tryte 24）的 handler；坏指令在槽 2。
  trap → handler a0=1, exit(93) → 返回 1
  未 trap → 槽3 a0=7, exit(93) → 返回 7
"""
import os
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import isa
import vm


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CVM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
EXIT_TRAP = 1
EXIT_NO_TRAP = 7


def build_prog(bad_inst):
    e = isa.encode
    c = isa.CSR
    return [
        e("ADDI", rd=1, rs1=0, imm=24),          # mtvec = slot 6 * 4
        e("CSRRW", rd=0, rs1=1, imm=c["mtvec"]),
        bad_inst,                                 # 槽 2：应陷入
        e("ADDI", rd=10, rs1=0, imm=EXIT_NO_TRAP),
        e("ADDI", rd=17, rs1=0, imm=93),          # a7 = exit
        e("ECALL"),
        e("ADDI", rd=10, rs1=0, imm=EXIT_TRAP),   # 槽 6：陷阱 handler
        e("ADDI", rd=17, rs1=0, imm=93),
        e("ECALL"),
    ]


def write_trv1(path, prog):
    buf = bytearray(b"TRV1")
    buf += struct.pack("<III", 1, len(prog), 0)
    for raw in prog:
        buf += struct.pack("<I", raw & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(buf)


def py_exit(prog):
    cpu = vm.create_vm("tri_rv40g", prog).run(max_steps=100)
    return cpu.exit_code & 0xFF, cpu


def cvm_exit(prog):
    fd, path = tempfile.mkstemp(prefix="vm_illegal_d07_", suffix=".trv")
    os.close(fd)
    try:
        write_trv1(path, prog)
        r = subprocess.run([CVM, "--target", "tri_rv40g", path, "/dev/null"],
                           capture_output=True, text=True, timeout=20)
        return r.returncode
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass


def main():
    cases = [
        ("R rs1=32", isa.encode("ADD", rd=1, rs1=32, rs2=0)),
        ("R rs2=32", isa.encode("ADD", rd=1, rs1=0, rs2=32)),
        ("I rs1=32", isa.encode("ADDI", rd=1, rs1=32, imm=1)),
        ("S rs2=32", isa.encode("SW", rs1=10, rs2=32, imm=0)),
        ("B rs2=32", isa.encode("BEQ", rs1=0, rs2=32, imm=0)),
        ("U rd=32", isa.encode("LUI", rd=32, imm=0)),
        ("TC sf6", isa.encode_c_word(6, 0, 0)),
        ("TC sf7", isa.encode_c_word(7, 0, 0)),
        ("TC sf8", isa.encode_c_word(8, 0, 0)),
    ]
    no_trap = [
        ("CSRRSI uimm=40", isa.encode("CSRRSI", rd=0, rs1=40, imm=isa.CSR["misa"])),
        ("CSRRWI uimm=40", isa.encode("CSRRWI", rd=0, rs1=40, imm=isa.CSR["misa"])),
    ]
    checks = []
    cvm_ok = os.path.isfile(CVM)
    for name, bad in cases:
        prog = build_prog(bad)
        pe, _ = py_exit(prog)
        checks.append(("PyVM " + name + " → trap", pe == EXIT_TRAP, "exit=%d" % pe))
        if cvm_ok:
            ce = cvm_exit(prog)
            checks.append(("CVM " + name + " → trap", ce == EXIT_TRAP, "exit=%d" % ce))
            checks.append(("双 VM " + name + " 一致", pe == ce, "py=%d c=%d" % (pe, ce)))
        else:
            checks.append(("CVM 二进制存在", False, CVM))

    for name, good in no_trap:
        prog = build_prog(good)
        pe, _ = py_exit(prog)
        checks.append(("PyVM " + name + " 不误陷", pe == EXIT_NO_TRAP, "exit=%d" % pe))
        if cvm_ok:
            ce = cvm_exit(prog)
            checks.append(("CVM " + name + " 不误陷", ce == EXIT_NO_TRAP, "exit=%d" % ce))
            checks.append(("双 VM " + name + " 一致", pe == ce, "py=%d c=%d" % (pe, ce)))

    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("VM_ILLEGAL_D07 %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
