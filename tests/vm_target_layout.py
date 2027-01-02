#!/usr/bin/env python3
"""VM 多 Profile 目录/目标绑定契约（P1-6 第一批）。

锁定：
  1. 7 个 Profile 的 isa/targets、vm/targets、tests/targets 目录与文件齐全；
  2. 目标 ID 与规范名一一对应，宽度/word_trytes 与 ISA 规范 §12 一致；
  3. 只有既有 TriRV40 子集可运行（tri_rv40g）；其余 Profile 显式拒绝，
     不得静默降级到 TriRV40；
  4. 旧 `import vm; vm.VM(...)` 兼容入口保持不变。
"""
import os
import subprocess
import sys
from dataclasses import replace

import _bootstrap  # noqa: F401
import isa
import vm
from isa import targets as target_registry
from vm.core.errors import ProfileNotImplementedError, UnknownTargetError


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

EXPECTED = {
    # id: (规范名, XLEN, word_trytes, nreg, 当前状态)
    "tri_rv20e": ("TriRV20E", 20, 4, 16, "planned"),
    "tri_rv20_mcu": ("TriRV20-MCU", 20, 4, 16, "planned"),
    "tri_rv40g": ("TriRV40G", 40, 8, 32, "partial"),
    "tri_rv40a": ("TriRV40A", 40, 8, 32, "planned"),
    "tri_rv80": ("TriRV80", 80, 16, 32, "planned"),
    "tri_rv320v": ("TriRV320V", 320, 64, 32, "planned"),
    "tri_rv640v": ("TriRV640V", 640, 128, 32, "planned"),
}


def main():
    checks = []

    def check(name, cond, detail=""):
        checks.append((name, bool(cond), detail))

    profiles = vm.list_targets()
    check("Profile 数 = 7", len(profiles) == 7, str(len(profiles)))
    check("Profile 顺序/ID", [p.id for p in profiles] == list(EXPECTED), str([p.id for p in profiles]))
    check("注册表一致", tuple(vm.TARGET_IDS) == target_registry.TARGET_IDS, str(vm.TARGET_IDS))

    for p in profiles:
        exp_name, exp_xlen, exp_trytes, exp_nreg, exp_status = EXPECTED[p.id]
        check(f"{p.id}.name", p.name == exp_name, p.name)
        check(f"{p.id}.xlen/word", p.xlen_trit == exp_xlen and p.word_trytes == exp_trytes,
              f"{p.xlen_trit}/{p.word_trytes}")
        check(f"{p.id}.nreg", p.nreg == exp_nreg, str(p.nreg))
        check(f"{p.id}.status", p.implementation_status == exp_status, p.implementation_status)

        isa_dir = os.path.join(ROOT, "isa", "targets", p.id)
        vm_dir = os.path.join(ROOT, "vm", "targets", p.id)
        test_dir = os.path.join(ROOT, "tests", "targets", p.id)
        check(f"{p.id}.isa dir", os.path.isfile(os.path.join(isa_dir, "__init__.py")), isa_dir)
        for fn in ("__init__.py", "vm.py", "README.md"):
            check(f"{p.id}.vm/{fn}", os.path.isfile(os.path.join(vm_dir, fn)), vm_dir)
        check(f"{p.id}.tests README", os.path.isfile(os.path.join(test_dir, "README.md")), test_dir)

        mod = __import__(f"vm.targets.{p.id}", fromlist=["VM", "PROFILE"])
        check(f"{p.id}.bind", mod.PROFILE == p and mod.VM is not None, p.id)
        check(f"{p.id}.name lookup", vm.get_target(p.name).id == p.id, p.name)

    check("已登记 ID 查询", vm.get_target("tri_rv40g").name == "TriRV40G", "tri_rv40g")
    # P0-1 冻结字段（2027-01-02 用户批复）：40G 不含 PMP/TF-full；40A 承接；
    # 20E/20-MCU 同为 nreg=16 且 ISA 集合一致（20-MCU 是平台 Profile，不新增指令）。
    p20e = vm.get_target("tri_rv20e")
    p20mcu = vm.get_target("tri_rv20_mcu")
    p40g = vm.get_target("tri_rv40g")
    p40a = vm.get_target("tri_rv40a")
    check("P0-1 20E/20-MCU nreg=16", p20e.nreg == 16 and p20mcu.nreg == 16,
          "%s/%s" % (p20e.nreg, p20mcu.nreg))
    check("P0-1 20-MCU ISA = 20E ISA",
          set(p20mcu.extension_modules) == set(p20e.extension_modules),
          "%s vs %s" % (p20mcu.extension_modules, p20e.extension_modules))
    check("P0-1 D-1 20E 含 T-PACK/T-LIT/TC",
          all(m in p20e.extension_modules for m in ("T-PACK", "T-LIT", "TC")),
          str(p20e.extension_modules))
    check("P0-1 20-MCU 平台约定在 notes",
          "平台 Profile" in p20mcu.notes and "不新增指令" in p20mcu.notes,
          p20mcu.notes[:80])
    check("P0-1 40G 不含 PMP", "PMP" not in p40g.extension_modules,
          str(p40g.extension_modules))
    check("P0-1 40G 不含 TF-full", "TF-full" not in p40g.extension_modules,
          str(p40g.extension_modules))
    check("P0-1 40A 承接 PMP/TF-full",
          "PMP" in p40a.extension_modules and "TF-full" in p40a.extension_modules,
          str(p40a.extension_modules))
    # P1-1 目标模型：WidthFamily/TargetABI/BackendTarget 单一真源、校验器与生成器。
    wf40 = target_registry.width_family_of(p40g)
    check("P1-1 40G WidthFamily 派生",
          wf40.xlen_trit == 40 and wf40.word_trytes == 8 and wf40.mod_x == 3 ** 40
          and wf40.half_x == (3 ** 40 - 1) // 2 and wf40.nreg_field_trits == 4,
          "xlen=%d mod_ok=%s nreg_field=%s" % (wf40.xlen_trit, wf40.mod_x == 3 ** 40, wf40.nreg_field_trits))
    check("P1-1 40G ABI 完整",
          p40g.abi is not None and p40g.abi.ptr_trytes == 8 and p40g.abi.int_trytes == 8
          and p40g.abi.align_trytes == 8 and p40g.abi.stack_growth == "up"
          and p40g.abi.arg_regs == ("a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7")
          and p40g.abi.ret_regs == ("a0", "a1"),
          str(p40g.abi))
    check("P1-1 40G BackendTarget",
          p40g.backend is not None and p40g.backend.backend == "legacy_tri_rv40"
          and p40g.backend.default is True,
          str(p40g.backend))
    check("P1-1 未冻结 ABI 保持 None",
          all(p.abi is None for p in profiles if p.id != "tri_rv40g"),
          ",".join(p.id for p in profiles if p.abi is not None))
    check("P1-1 registry 校验器", target_registry.validate_registry(profiles) == tuple(profiles),
          "validate_registry")

    def rejects(fn):
        try:
            fn()
        except ValueError:
            return True
        return False

    check("P1-1 非法 xlen 拒绝",
          rejects(lambda: replace(p40g, xlen_trit=41)), "xlen=41")
    check("P1-1 非法 word_trytes 拒绝",
          rejects(lambda: replace(p40g, word_trytes=7)), "word_trytes=7")
    check("P1-1 非法 nreg_field_trits 拒绝",
          rejects(lambda: replace(p40g, nreg=32, nreg_field_trits=2)), "3^2 装不下 32")
    check("P1-1 非法 ABI 拒绝",
          rejects(lambda: replace(p40g, abi=replace(p40g.abi, stack_growth="sideways"))),
          "stack_growth=sideways")
    check("P1-1 非法 backend target_id 拒绝",
          rejects(lambda: replace(p40g, backend=replace(p40g.backend, target_id="tri_rv9999"))),
          "target_id 不一致")
    check("P1-1 可运行 Profile 缺 ABI 拒绝",
          rejects(lambda: replace(p40g, abi=None)), "partial 缺 abi")
    try:
        vm.get_target("tri_rv9999x")
        unknown_ok = False
    except UnknownTargetError:
        unknown_ok = True
    check("未知目标拒绝", unknown_ok, "tri_rv9999x")

    # 语言实现目录隔离：CVM 在 vm/c/，PyVM 在 vm/py/，vm/core 只做目标运行时。
    cvm_src = os.path.join(ROOT, "vm", "c", "vm.c")
    cvm_readme = os.path.join(ROOT, "vm", "c", "README.md")
    pyvm_src = os.path.join(ROOT, "vm", "py", "vm.py")
    pyvm_readme = os.path.join(ROOT, "vm", "py", "README.md")
    check("CVM 独立目录 vm/c", os.path.isfile(cvm_src) and os.path.isfile(cvm_readme), cvm_src)
    check("CVM 旧根路径已清空", not os.path.exists(os.path.join(ROOT, "vm", "vm.c")), "vm/vm.c")
    check("PyVM 独立目录 vm/py", os.path.isfile(pyvm_src) and os.path.isfile(pyvm_readme), pyvm_src)
    check("vm/core 无语言引擎", not os.path.exists(os.path.join(ROOT, "vm", "core", "vm.py")),
          "vm/core/vm.py")
    check("CVM include 相对路径", "../../float/float.h" in open(cvm_src, encoding="utf-8").read(),
          "vm/c → ../../float/float.h")
    gen = os.path.join(ROOT, "isa", "gen_cvm_targets.py")
    r = subprocess.run([sys.executable, gen, "--check"], capture_output=True, text=True, timeout=20)
    check("CVM 目标表同步", r.returncode == 0 and "7 个 Profile" in r.stdout,
          (r.stdout.strip() or r.stderr.strip()))
    gen_params = os.path.join(ROOT, "isa", "gen_target_params.py")
    rp = subprocess.run([sys.executable, gen_params, "--check"], capture_output=True, text=True, timeout=20)
    check("P1-1 目标参数生成器同步",
          rp.returncode == 0 and "7 个 Profile" in rp.stdout,
          (rp.stdout.strip() or rp.stderr.strip()))
    import json
    with open(os.path.join(ROOT, "tests", "targets", "target_params.json"), encoding="utf-8") as fp:
        tdoc = json.load(fp)
    check("P1-1 生成参数表 7 Profile",
          tdoc.get("schema") == "trirv-target-params-v1" and len(tdoc.get("profiles", [])) == 7,
          str(tdoc.get("schema")))
    cvm_bin = os.path.join(ROOT, "vm", "bin", "trirv_vm")
    if os.path.isfile(cvm_bin):
        r = subprocess.run([cvm_bin, "--target", "tri_rv20e"], capture_output=True, text=True, timeout=10)
        check("CVM 非 40G 目标明确拒绝", r.returncode == 2 and "尚未实现" in r.stderr,
              "rc=%d" % r.returncode)
        r = subprocess.run([cvm_bin, "--target", "TriRV40G"], capture_output=True, text=True, timeout=10)
        check("CVM 接受 40G 目标", r.returncode == 1 and "用法:" in r.stderr,
              "rc=%d" % r.returncode)
        r = subprocess.run([cvm_bin, "--target", "no_such_target"], capture_output=True, text=True, timeout=10)
    check("CVM 未知目标拒绝", r.returncode == 1 and "未知目标" in r.stderr,
              "rc=%d" % r.returncode)

    # PyVM 的数据宽度/寄存器数/word trytes 已从 ProfileSpec 派生（40-等价）。
    from vm.py import vm as pyvm
    p40 = vm.get_target("tri_rv40g")
    check("PyVM 默认目标", pyvm._PROFILE.id == "tri_rv40g", pyvm._PROFILE.id)
    check("PyVM XLEN/MOD/HALF", pyvm.XLEN == p40.xlen_trit and pyvm.MOD == 3 ** p40.xlen_trit
          and pyvm.HALF == (pyvm.MOD - 1) // 2, "%s/%s/%s" % (pyvm.XLEN, pyvm.MOD, pyvm.HALF))
    check("PyVM NREG/word_trytes", pyvm.NREG == p40.nreg and pyvm.VM.WORD_TRYTES == p40.word_trytes,
          "%s/%s" % (pyvm.NREG, pyvm.VM.WORD_TRYTES))
    probes = (0, 1, pyvm.HALF, pyvm.HALF + 1, pyvm.MOD - 1)
    check("PyVM s/u 40-等价", all(pyvm.s(v) == isa.to_signed_word(v) and
                                  pyvm.u(v) == isa.from_signed_word(v) for v in probes),
          "probes=%r" % (probes,))

    for p in profiles:
        should = p.id == "tri_rv40g"
        check(f"{p.id}.available", vm.target_available(p) is should, str(vm.target_available(p)))
        if should:
            check(f"{p.id}.backend", vm.backend_for(p) == "legacy_tri_rv40", str(vm.backend_for(p)))
        else:
            try:
                vm.create_vm(p, [])
                rejected = False
            except ProfileNotImplementedError:
                rejected = True
            check(f"{p.id}.reject", rejected and vm.backend_for(p) is None, p.id)

    # TriRV40G 复用既有 TriRV40 子集：必须能执行最小程序。
    prog = [isa.encode("ADDI", rd=1, rs1=0, imm=5),
            isa.encode("ADDI", rd=2, rs1=1, imm=1)]
    from vm.targets.tri_rv40g import VM as VM40G
    cpu = VM40G(prog)
    cpu.run(max_steps=2)
    check("TriRV40G 可执行", cpu.regs[2] == 6 and getattr(cpu, "profile", None) == profiles[2],
          f"regs2={cpu.regs[2]}")
    legacy = vm.VM(prog)
    legacy.run(max_steps=2)
    check("legacy vm.VM 兼容", legacy.regs[2] == 6, f"regs2={legacy.regs[2]}")

    # 导入 vm.targets 聚合入口不产生副作用/错误。
    import vm.targets as target_pkg
    check("vm.targets 聚合入口", hasattr(target_pkg, "VM40G"), "VM40G")

    for name, ok, detail in checks:
        print("%-4s %-30s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("VM_TARGET_LAYOUT %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
