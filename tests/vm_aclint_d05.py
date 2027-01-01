#!/usr/bin/env python3
"""D-05 ACLINT MTIMER MMIO（VM 平台 40-trit 适配）双 VM 回归。

平台基址：MTIME=0x10000000、MTIMECMP=0x10001000（见 isa/platform.py）。
  - MTIME 只读，返回 VM 步进钟；两次读取差值 = 2（中间隔一条 PAD）；
  - MTIMECMP 可读写，写入后 mtimer 中断路径使用同一 deadline；
  - MTIME 写忽略。
"""
import os
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import isa
import vm
from isa.platform import ACLINT_MTIMECMP_BASE, ACLINT_MTIME_BASE


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CVM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
E = isa.encode


def load_const(rd, val):
    hi = (val + 1093) // 2187
    lo = val - hi * 2187
    if hi == 0:
        return [E("ADDI", rd=rd, rs1=0, imm=lo)]
    return [E("LUI", rd=rd, imm=hi), E("ADDI", rd=rd, rs1=rd, imm=lo)]


def write_trv1(path, prog):
    buf = bytearray(b"TRV1")
    buf += struct.pack("<III", 1, len(prog), 0)
    for raw in prog:
        buf += struct.pack("<I", raw & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(buf)


def run_py(prog):
    return vm.create_vm("tri_rv40g", prog).run(max_steps=500).exit_code & 0xFF


def run_cvm(prog):
    fd, path = tempfile.mkstemp(prefix="vm_aclint_d05_", suffix=".trv")
    os.close(fd)
    try:
        write_trv1(path, prog)
        r = subprocess.run([CVM, "--target", "tri_rv40g", path, "/dev/null"],
                           capture_output=True, timeout=20)
        return r.returncode
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass


def main():
    checks = []

    def add(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    # 1) MTIME 步进钟：两次读取之间隔一条 PAD → 差值 2
    prog = (load_const(5, ACLINT_MTIME_BASE) + [
        E("LW", rd=10, rs1=5, imm=0),
        E("ADDI", rd=0, rs1=0, imm=0),
        E("LW", rd=11, rs1=5, imm=0),
        E("SUB", rd=12, rs1=11, rs2=10),
        E("ADDI", rd=10, rs1=12, imm=0),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ])
    pe, ce = run_py(prog), run_cvm(prog)
    add("PyVM MTIME 步进差值=2", pe == 2, "exit=%d" % pe)
    add("CVM MTIME 步进差值=2", ce == 2, "exit=%d" % ce)
    add("双 VM MTIME 一致", pe == ce, "py=%d c=%d" % (pe, ce))

    # 2) MTIMECMP 写/读
    prog = (load_const(5, ACLINT_MTIMECMP_BASE) + [
        E("ADDI", rd=10, rs1=0, imm=42),
        E("SW", rs1=5, rs2=10, imm=0),
        E("LW", rd=10, rs1=5, imm=0),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ])
    pe, ce = run_py(prog), run_cvm(prog)
    add("PyVM MTIMECMP 写读=42", pe == 42, "exit=%d" % pe)
    add("CVM MTIMECMP 写读=42", ce == 42, "exit=%d" % ce)

    # 3) MTIME 写忽略：写 0 后 mtime 仍按步进钟递增（两次差=2）
    prog = (load_const(5, ACLINT_MTIME_BASE) + [
        E("ADDI", rd=10, rs1=0, imm=0),
        E("SW", rs1=5, rs2=10, imm=0),
        E("LW", rd=10, rs1=5, imm=0),
        E("ADDI", rd=0, rs1=0, imm=0),
        E("LW", rd=11, rs1=5, imm=0),
        E("SUB", rd=12, rs1=11, rs2=10),
        E("ADDI", rd=10, rs1=12, imm=0),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ])
    pe, ce = run_py(prog), run_cvm(prog)
    add("PyVM MTIME 写忽略", pe == 2, "exit=%d" % pe)
    add("CVM MTIME 写忽略", ce == 2, "exit=%d" % ce)

    # 4) MMIO MTIMECMP 触发 mtimer handler
    H = 24
    m = []
    m += load_const(5, ACLINT_MTIMECMP_BASE)
    m += load_const(6, H * 4)
    m.append(E("CSRRW", rd=0, rs1=6, imm=isa.CSR["mtvec"]))
    m.append(E("ADDI", rd=1, rs1=0, imm=1))
    m.append(E("SW", rs1=5, rs2=1, imm=0))          # deadline=1
    m.append(E("CSRRSI", rd=0, rs1=8, imm=isa.CSR["mstatus"]))  # MIE=1
    m.append(E("ADDI", rd=10, rs1=0, imm=1))        # no-trap fallback
    m += [E("ADDI", rd=17, rs1=0, imm=93), E("ECALL")]
    prog = m + [E("ADDI", rd=0, rs1=0, imm=0)] * (H - len(m)) + [
        E("ADDI", rd=10, rs1=0, imm=77),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ]
    pe, ce = run_py(prog), run_cvm(prog)
    add("PyVM MMIO MTIMECMP 触发(77)", pe == 77, "exit=%d" % pe)
    add("CVM MMIO MTIMECMP 触发(77)", ce == 77, "exit=%d" % ce)

    for name, ok, detail in checks:
        print("%-4s %-30s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("VM_ACLINT_D05 %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
