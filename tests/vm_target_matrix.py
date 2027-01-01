#!/usr/bin/env python3
"""VM 目标矩阵最小闭环：TriRV40G 的 PyVM/CVM 独立对拍 + 未实现目标拒绝。

这是后续 7 Profile 独立矩阵的入口骨架：
  1. 用 isa.encode 生成最小程序（a0=42; a7=exit(93); ECALL）；
  2. PyVM 通过 vm.create_vm("tri_rv40g", ...) 执行并断言退出码 42；
  3. CVM 以默认目标与显式 --target tri_rv40g 执行同一 TRV1 文件，退出码一致；
  4. 其余 6 个 Profile 必须明确拒绝（PyVM 抛 ProfileNotImplementedError / CVM exit 2），
     不得静默按 TriRV40 运行。
"""
import os
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import isa
import vm
from vm.core.errors import ProfileNotImplementedError


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CVM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
EXPECT_EXIT = 42


def write_trv1(path, prog):
    """最小 TRV1：magic + segs(1)+nprog+ndata(0)+指令字；与既有测试同格式。"""
    buf = bytearray(b"TRV1")
    buf += struct.pack("<III", 1, len(prog), 0)
    for raw in prog:
        buf += struct.pack("<I", raw & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(buf)


def main():
    checks = []

    def check(name, cond, detail=""):
        checks.append((name, bool(cond), detail))

    profiles = vm.list_targets()
    check("7 Profile 目标表", len(profiles) == 7, str(len(profiles)))

    prog = [
        isa.encode("ADDI", rd=10, rs1=0, imm=EXPECT_EXIT),
        isa.encode("ADDI", rd=17, rs1=0, imm=93),  # a7 = exit
        isa.encode("ECALL"),
    ]

    # PyVM 目标实例
    try:
        cpu = vm.create_vm("tri_rv40g", prog)
        cpu.run(max_steps=20)
        check("PyVM tri_rv40g 最小退出", cpu.exit_code == EXPECT_EXIT and cpu.halted,
              "exit=%s halted=%s" % (cpu.exit_code, cpu.halted))
        check("PyVM 目标身份", getattr(cpu, "profile", None) is not None
              and cpu.profile.id == "tri_rv40g", str(getattr(cpu, "profile", None)))
    except Exception as exc:  # 保持失败可见，不吞异常
        check("PyVM tri_rv40g 最小退出", False, repr(exc))
        check("PyVM 目标身份", False, repr(exc))

    # CVM 独立实现（二进制若不存在按 SKIP，不伪造 PASS）
    cvm_ok = os.path.isfile(CVM)
    if cvm_ok:
        fd, path = tempfile.mkstemp(prefix="vm_target_matrix_", suffix=".trv")
        os.close(fd)
        try:
            write_trv1(path, prog)
            for label, args in (
                ("CVM 默认目标", []),
                ("CVM --target tri_rv40g", ["--target", "tri_rv40g"]),
            ):
                r = subprocess.run([CVM] + args + [path, "/dev/null"],
                                   capture_output=True, text=True, timeout=20)
                check(label, r.returncode == EXPECT_EXIT, "rc=%d" % r.returncode)
            r = subprocess.run([CVM, "--target", "tri_rv20e", path, "/dev/null"],
                               capture_output=True, text=True, timeout=20)
            check("CVM 非 40G 明确拒绝", r.returncode == 2 and "尚未实现" in r.stderr,
                  "rc=%d" % r.returncode)
        finally:
            try:
                os.unlink(path)
            except OSError:
                pass
    else:
        check("CVM 二进制存在", False, CVM)

    for p in profiles:
        if p.id == "tri_rv40g":
            check("tri_rv40g 可用", vm.target_available(p), "target_available")
            continue
        rejected = False
        try:
            vm.create_vm(p, prog)
        except ProfileNotImplementedError:
            rejected = True
        check("%s 明确拒绝" % p.id, rejected and not vm.target_available(p),
              "available=%s rejected=%s" % (vm.target_available(p), rejected))

    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("VM_TARGET_MATRIX %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
