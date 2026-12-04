#!/usr/bin/env python3
"""T6b 自举探针：tri-tcc（host 种子）→ guest tri-tcc → 样例。

2026-12-02 状态：guest tri-tcc（native char + binary int）可构建、
--version、编译真实 .c；guest 全量自编译已产出 stage1（363.4B 步），
stage1 --version / 样例 / farith 均通过。stage1→stage2 字节固定点
验证中。本快检只验构建/--version/样例（约 1 分钟）；全量自举为
opt-in 长任务（~76 分钟/段），不放进常规门禁。"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBS = [
    "cc/trirv_bin.c",
    "cc/trirv_guest_math.c",
    "cc/trirv_mem_bytes.c",
    "cpp/c/port/tri_port_rt.c",
    "cc/trirv_musl.c",
    "cc/trirv_libc.c",
    "cpp/c/port_tcc/syscall_shim.c",
]


def build_guest(d):
    out = os.path.join(d, "guest_tcc.trv")
    cmd = [TCC, "-nostdlib", "-DONE_SOURCE=1",
           "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
           "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
           "-D__TRIRV_BINARY__=1", "-DTCC_TARGET_TRIRV=1",
           "-D__TRIRV_MEM_BYTES__=1",
           "-I", "cpp/c/port_tcc", "-I", "cpp/c",
           "-I", "tinycc", "-I", ".", "-I", "tinycc/include",
           os.path.relpath(os.path.join(ROOT, "tinycc", "tcc.c"), ROOT)]
    cmd += LIBS
    cmd += ["-o", os.path.relpath(out, ROOT)]
    env = dict(os.environ, TRV_BINARY_INT="1")
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT,
                       timeout=300, env=env)
    return out, r


def vm_run(args, steps):
    env = dict(os.environ)
    return subprocess.run([VM, "-m", str(steps)] + args, capture_output=True,
                          text=True, cwd=ROOT, timeout=120, env=env)


def main():
    d = _bootstrap.run_dir()
    out, r = build_guest(d)
    if r.returncode != 0 or not os.path.exists(out):
        err = (r.stdout or "") + (r.stderr or "")
        first = [ln for ln in err.splitlines() if "error" in ln.lower()
                 or "unresolved" in ln.lower() or "exceeds" in ln]
        print("  T6b 阶段：guest tri-tcc 源码构建失败")
        print("  " + (first[0][:200] if first else err.strip()[-200:]))
        return 1

    v = vm_run([out, "--", "--version"], 5000000)
    if "tcc version" not in (v.stdout or ""):
        print("  T6b 阶段：guest tri-tcc --version 失败")
        print("  " + (v.stdout or v.stderr or "")[-200:])
        return 1

    sample = os.path.join(d, "one.c")
    with open(sample, "w") as fp:
        fp.write("int main(void){ return 7; }\n")
    target = os.path.join(d, "one.trv")
    vm_run([out, "--", "-nostdlib", "-nostdinc",
            "-I", "cpp/c/port_tcc", "-I", "cpp/c",
            "-I", "tinycc/include",
            "-o", os.path.relpath(target, ROOT),
            os.path.relpath(sample, ROOT)], 500000000)
    if not os.path.exists(target):
        print("  T6b 阻塞类：guest 编译源文件失败（native char/Section 已就位）")
        return 1
    tr = subprocess.run([VM, target], capture_output=True)
    got = tr.returncode
    if got != 7:
        print(f"  T6b 阶段：guest 产物运行 exit={got} want=7 size={os.path.getsize(target)}")
        print("  " + (tr.stdout + tr.stderr).decode(errors="replace")[-300:])
        return 1

    print("  T6b：guest tri-tcc 已能编译真实 .c 并运行产物（native char + byte-accurate Section）；")
    print("  全量链已归档：W 2c32ac40…、X 25d5bc1c…、R2–R4 4ca3221d…、"
          "R5–R6 ecc0be61…、VLA 2867bd60…（828,793 B，seed nc_v30；"
          "本快检不重跑 ~28min/代）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
