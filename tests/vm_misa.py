#!/usr/bin/env python3
"""D-06 `misa`（CSR 0x301）双 VM 回归：只读固定值 + MXL/扩展位。"""
import os
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import isa
import vm
from isa.misa import misa_value
from isa.targets import get_profile


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CVM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
EXPECT = misa_value(get_profile("tri_rv40g"))


def word_trytes(v):
    return bytes((v // (243 ** i)) % 243 for i in range(8))


def write_trv1(path, prog):
    buf = bytearray(b"TRV1")
    buf += struct.pack("<III", 1, len(prog), 0)
    for raw in prog:
        buf += struct.pack("<I", raw & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(buf)


def main():
    e = isa.encode
    c = isa.CSR
    prog = [
        e("ADDI", rd=1, rs1=0, imm=7),
        e("CSRRW", rd=0, rs1=1, imm=c["misa"]),   # 只读：写应忽略
        e("CSRRS", rd=5, rs1=0, imm=c["misa"]),   # 读扩展发现值
        e("ADDI", rd=11, rs1=0, imm=512),
        e("SW", rs1=11, rs2=5, imm=0),            # 写入内存供 CVM -o 对拍
        e("ADDI", rd=10, rs1=0, imm=0),           # 清 a0，退出码=0
        e("ADDI", rd=17, rs1=0, imm=93),
        e("ECALL"),
    ]
    expected = word_trytes(EXPECT)
    checks = []

    cpu = vm.create_vm("tri_rv40g", prog).run(max_steps=50)
    checks.append(("PyVM 退出", cpu.exit_code == 0, "exit=%s" % cpu.exit_code))
    checks.append(("PyVM misa 读值", cpu.regs[5] == EXPECT, hex(cpu.regs[5])))
    checks.append(("PyVM 写忽略", cpu.regs[5] == EXPECT, "写被忽略/读回固定值"))
    checks.append(("PyVM 存储 trytes", bytes(cpu.mem[512:520]) == expected,
                   bytes(cpu.mem[512:520]).hex()))
    checks.append(("misa MXL=TriRV40", (EXPECT >> 62) & 3 == 1, "MXL=%d" % ((EXPECT >> 62) & 3)))
    for bit, name in ((0, "TA"), (2, "TC"), (5, "TF"), (8, "TI"), (12, "TM"),
                      (20, "U"), (26, "TT"), (27, "T-PACK"), (28, "T-LIT"),
                      (29, "TLW4"), (30, "Zicsr"), (31, "Zifencei")):
        checks.append(("misa bit%d %s" % (bit, name), (EXPECT >> bit) & 1 == 1, "bit"))
    checks.append(("misa 未实现位=0", (EXPECT & ((1 << 32) - 1)) & ((1 << 7) | (1 << 18)) == 0,
                   "H/S 位为 0"))

    fd, path = tempfile.mkstemp(prefix="vm_misa_", suffix=".trv")
    os.close(fd)
    try:
        write_trv1(path, prog)
        r = subprocess.run([CVM, "--target", "tri_rv40g", "-o", "512", path, "/dev/null"],
                           capture_output=True, timeout=20)
        checks.append(("CVM 退出", r.returncode == 0, "rc=%d" % r.returncode))
        checks.append(("CVM misa trytes", r.stdout == expected, r.stdout.hex()))
        checks.append(("双 VM misa 一致", r.stdout == bytes(cpu.mem[512:520]),
                       "py=%s c=%s" % (expected.hex(), r.stdout.hex())))
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass

    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("VM_MISA %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
