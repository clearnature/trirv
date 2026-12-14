#!/usr/bin/env python3
"""0.1.18 L1 自举构建契约：trirv_cc + guest libc/stdio 产出 tricpp.trv。

口径（主路线=trirv_cc）：
  1. 三个 guest 库 TRVO：trirv_libc / trirv_musl / tri_port_rt
  2. cpp/c/*.c 全量 amalgam → tricpp.trv
  3. VM `--version` = tricpp <TRICPP_VERSION>，exit 0
  4. VM `selftest-types` 7 PASS / 0 FAIL
  5. `selftest-units` 15 PASS / 0 FAIL

产物落仓库 tmp/selfhost_build/（不写系统 /tmp）。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def run(cmd, timeout=180):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout,
                          cwd=ROOT)


def build_tricpp(out=None):
    """构建 guest libc/musl/port_rt + cpp/c amalgam → tricpp.trv。
    返回 (trv, None) 或 (None, 错误串)。"""
    if out is None:
        out = _bootstrap.project_tmp("selfhost_l2")
    os.makedirs(out, exist_ok=True)
    libc = os.path.join(out, "trirv_libc.trvo")
    musl = os.path.join(out, "trirv_musl.trvo")
    rt = os.path.join(out, "tri_port_rt.trvo")
    trv = os.path.join(out, "tricpp.trv")

    steps = [
        ("libc", [CC, "cc/trirv_libc.c", libc]),
        ("musl", [CC, "cc/trirv_musl.c", musl]),
        ("port_rt", [CC, "cpp/c/port/tri_port_rt.c", rt, "-I", "cpp/c/port"]),
    ]
    for name, cmd in steps:
        r = run(cmd)
        if r.returncode != 0:
            return None, f"[{name}] {r.stderr.strip()[:160]}"

    amalgam = os.path.join(out, "allcpp.c")
    srcs = sorted(f for f in os.listdir(os.path.join(ROOT, "cpp", "c"))
                  if f.endswith(".c"))
    with open(amalgam, "w") as fp:
        for f in srcs:
            fp.write(open(os.path.join(ROOT, "cpp", "c", f), errors="replace").read())
            fp.write("\n")
        # W1b：共享类型层与 arena 与前端同一 TU（S2 构建窗口）
        for m in ("cc/trirv_type.c", "cc/trirv_arena.c"):
            fp.write(open(os.path.join(ROOT, m), errors="replace").read())
            fp.write("\n")

    env = dict(os.environ, TRV_FORMAT="1")
    r = subprocess.run([CC, amalgam, trv, "-l", libc, "-l", musl, "-l", rt,
                        "-I", "cpp/c/port", "-I", "cpp/c", "-I", "cc"],
                       capture_output=True, text=True, timeout=300, cwd=ROOT,
                       env=env)
    if r.returncode != 0:
        return None, f"[amalgam] {r.stderr.strip()[:200]}"
    if not os.path.exists(trv):
        return None, "[artifact] tricpp.trv 未生成"
    return trv, None


def main():
    out = _bootstrap.project_tmp("selfhost_build")
    trv, err = build_tricpp(out)
    if err:
        print(f"  FAIL {err}")
        return 1
    r = run([VM, trv, "--", "--version"])
    if not (("tricpp 0.1.9" in r.stdout) and r.returncode == 0):
        print(f"  FAIL [--version] rc={r.returncode} out={r.stdout!r}")
        return 1

    r = run([VM, trv, "--", "selftest-types"])
    if not (("7 PASS / 0 FAIL" in r.stdout) and r.returncode == 0):
        print(f"  FAIL [selftest-types] rc={r.returncode}")
        return 1

    r = run([VM, trv, "--", "selftest-units"])
    if not (("units: 15 PASS / 0 FAIL" in r.stdout) and r.returncode == 0):
        print(f"  FAIL [selftest-units] rc={r.returncode} out={r.stdout[-160:]!r}")
        return 1
    print("L1 自举构建契约：PASS（tricpp.trv + --version + types 7/0 + units 15/0）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
