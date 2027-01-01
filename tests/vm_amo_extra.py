#!/usr/bin/env python3
"""A 扩展补齐：AMOMINU/AMOMAXU 的 PyVM/CVM 双跑语义。"""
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
E = isa.encode


def build(op):
    return [
        E("ADDI", rd=5, rs1=0, imm=512),      # addr
        E("ADDI", rd=6, rs1=0, imm=5),        # old = 5
        E("SW", rs1=5, rs2=6, imm=0),
        E("ADDI", rd=7, rs1=0, imm=3 if op == "AMOMINU" else 9),  # src
        E(op, rd=8, rs1=5, rs2=7),             # new=min/max, rd=old
        E("LW", rd=9, rs1=5, imm=0),           # new value
        E("ADD", rd=10, rs1=8, rs2=9),         # old+new -> exit code
        E("ADDI", rd=17, rs1=0, imm=93),
        E("ECALL"),
    ]


def write_trv1(path, prog):
    buf = bytearray(b"TRV1")
    buf += struct.pack("<III", 1, len(prog), 0)
    for raw in prog:
        buf += struct.pack("<I", raw & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(buf)


def run_cvm(prog):
    fd, path = tempfile.mkstemp(prefix="vm_amo_extra_", suffix=".trv")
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
    for op, src, new, want in (("AMOMINU", 3, 3, 8), ("AMOMAXU", 9, 9, 14)):
        prog = build(op)
        pe = vm.create_vm("tri_rv40g", prog).run(max_steps=100).exit_code & 0xFF
        ce = run_cvm(prog)
        checks.append(("PyVM %s" % op, pe == want, "exit=%d want=%d" % (pe, want)))
        checks.append(("CVM %s" % op, ce == want, "exit=%d want=%d" % (ce, want)))
        checks.append(("双 VM %s 一致" % op, pe == ce, "py=%d c=%d" % (pe, ce)))
    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("VM_AMO_EXTRA %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
