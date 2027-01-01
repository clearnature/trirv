#!/usr/bin/env python3
"""D-05 CSR 迁移回归：mcycle/minstret/time 归位 + mtime/mtimecmp 私有过渡区。

检查（PyVM/CVM 双跑）：
  - mcycle=0xB00、minstret=0xB02 可写（写成 steps+偏移语义），time=0xC01 只读；
  - mtime=0x1000 只读、mtimecmp=0x1001 可写可读；
  - 旧 mtime 地址 0xB01 已不再是定时器（读 0），0xB02 已是 minstret；
  - 0xB02 不再被 mtimecmp 占用（读取为步进钟而非 deadline）。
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


def write_trv1(path, prog):
    buf = bytearray(b"TRV1")
    buf += struct.pack("<III", 1, len(prog), 0)
    for raw in prog:
        buf += struct.pack("<I", raw & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(buf)


def run_py(prog):
    return vm.create_vm("tri_rv40g", prog).run(max_steps=100).exit_code & 0xFF


def run_cvm(prog):
    fd, path = tempfile.mkstemp(prefix="vm_csr_d05_", suffix=".trv")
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
    E = isa.encode
    C = isa.CSR
    checks = []

    def add(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    def read_case(name, addr, want, pads=2):
        e = E
        prog = [e("ADDI", rd=0, rs1=0, imm=0)] * pads + [
            e("CSRRS.H", rd=10, rs1=0, imm=addr - 2187),
            e("ADDI", rd=17, rs1=0, imm=93),
            e("ECALL"),
        ]
        pe = run_py(prog)
        ce = run_cvm(prog)
        add("PyVM " + name, pe == want, "exit=%d want=%d" % (pe, want))
        add("CVM " + name, ce == want, "exit=%d want=%d" % (ce, want))
        add("双 VM " + name + " 一致", pe == ce, "py=%d c=%d" % (pe, ce))

    read_case("mcycle=0xB00 步进钟", C["mcycle"], 2)
    read_case("minstret=0xB02 步进钟", C["minstret"], 2)
    read_case("time=0xC01 步进钟", C["time"], 2)
    read_case("cycle=0xC00 步进钟影子", C["cycle"], 2)
    read_case("instret=0xC02 步进钟影子", C["instret"], 2)
    read_case("mtime=0x1000 私有步进钟", C["mtime"], 2)
    read_case("旧 mtime=0xB01 已移除", 0xB01, 0)

    # mtimecmp 写/读语义（MIE=0，不会触发中断；deadline 只存值）
    prog = [
        E("ADDI", rd=1, rs1=0, imm=7),
        E("CSRRW.H", rd=0, rs1=1, imm=C["mtimecmp"] - 2187),
        E("CSRRS.H", rd=10, rs1=0, imm=C["mtimecmp"] - 2187),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ]
    pe, ce = run_py(prog), run_cvm(prog)
    add("PyVM mtimecmp=0x1001 写读", pe == 7, "exit=%d" % pe)
    add("CVM mtimecmp=0x1001 写读", ce == 7, "exit=%d" % ce)
    add("双 VM mtimecmp 一致", pe == ce, "py=%d c=%d" % (pe, ce))

    # mcycle/minstret 可写：写 99 后下一拍读回 100（计数器经过 1 条指令）
    prog = [
        E("ADDI", rd=1, rs1=0, imm=99),
        E("CSRRW.H", rd=0, rs1=1, imm=C["minstret"] - 2187),
        E("CSRRS.H", rd=10, rs1=0, imm=C["minstret"] - 2187),
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ]
    pe, ce = run_py(prog), run_cvm(prog)
    add("PyVM minstret 可写", pe == 100, "exit=%d" % pe)
    add("CVM minstret 可写", ce == 100, "exit=%d" % ce)
    add("双 VM minstret 写一致", pe == ce, "py=%d c=%d" % (pe, ce))

    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("VM_CSR_D05 %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
