#!/usr/bin/env python3
"""L7 跨后端运行时差分（W3.6）：C 前端（host tricpp）→ C，trirv_cc 与
tri-tcc 各编一份，同一 VM 运行，比较 exit + stdout。

L0 已由 selfhost_l2_tcc.py 做产物恒等；本套件补运行期证据，
并为 L7 的「tricpp / trirv_cc / tri-tcc 三路运行输出」提供入口。
慢套件（77 正例 × 两套后端 + tri-tcc 重新编运行库）。
"""
import os
import subprocess
import sys
import time

import _bootstrap
from _build_cache import build_cport

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
TCC_CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
              "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
              "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]
TCC_LIBS = ["cpp/c/port/port_rt.c", "cc/libc.c",
            "cc/musl.c", "cpp/c/port_tcc/syscall_shim.c"]


def run(cmd, timeout=180, env=None):
    return subprocess.run(cmd, capture_output=True, text=True,
                          errors="replace", cwd=ROOT, timeout=timeout,
                          env=env)


def vm_exit(path):
    v = run([VM, os.path.relpath(path, ROOT)], timeout=120)
    if "exit=" not in v.stderr:
        return None, ""
    return int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF, v.stdout


def build_cc_libs(out):
    libs = []
    for nm, src, extra in (
            ("libc", "cc/libc.c", []),
            ("musl", "cc/musl.c", []),
            ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])):
        dst = os.path.join(out, nm + ".trvo")
        r = run([CC, src, os.path.relpath(dst, ROOT)] + extra, timeout=120)
        if r.returncode != 0:
            raise SystemExit(f"guest {nm} 构建失败: {r.stderr[:200]}")
        libs += ["-l", os.path.relpath(dst, ROOT)]
    return libs


def main():
    out = _bootstrap.project_tmp("cpp_cross_backend")
    os.makedirs(out, exist_ok=True)
    if not os.path.exists(TCC):
        print(f"FAIL tri-tcc 不存在：{TCC}")
        return 1
    cc_libs = build_cc_libs(out)
    tricpp = build_cport()
    tests = sorted(f for f in os.listdir(os.path.join(ROOT, "cpp", "tests"))
                   if f.endswith(".cpp"))
    same = neg = diff = fail = 0
    t0 = time.time()
    for fn in tests:
        src = os.path.join("cpp", "tests", fn)
        csrc = os.path.join(out, fn + ".c")
        p = run([tricpp, src, os.path.relpath(csrc, ROOT)], env=dict(os.environ, TRV_CPP_IR="0"))
        if p.returncode != 0:
            neg += 1
            continue
        trv1 = os.path.join(out, fn + ".cc.trv")
        c = run([CC, os.path.relpath(csrc, ROOT),
                 os.path.relpath(trv1, ROOT)] + cc_libs
                + ["-I", "cpp/c/port"], timeout=120)
        if c.returncode != 0:
            fail += 1
            print(f"  [FAIL] {fn}: trirv_cc 编译失败")
            continue
        e1, o1 = vm_exit(trv1)
        trv2 = os.path.join(out, fn + ".tcc.trv")
        t = run([TCC] + TCC_CFLAGS + [os.path.relpath(csrc, ROOT)]
                + TCC_LIBS + ["-o", os.path.relpath(trv2, ROOT)], timeout=180)
        if t.returncode != 0:
            fail += 1
            print(f"  [FAIL] {fn}: tri-tcc 编译失败 {(t.stdout + t.stderr).strip()[-100:]}")
            continue
        e2, o2 = vm_exit(trv2)
        if e1 is None or e2 is None:
            fail += 1
            print(f"  [FAIL] {fn}: VM 未产出 exit")
        elif e1 != e2 or o1 != o2:
            diff += 1
            print(f"  [FAIL] {fn}: trirv_cc=({e1},{o1!r}) "
                  f"tri-tcc=({e2},{o2!r})")
        else:
            same += 1
    print(f"L7 跨后端运行时：{same} 一致 / {neg} 反例跳过 / "
          f"{diff} 差异 / {fail} 失败（{time.time()-t0:.1f}s）")
    return 0 if diff == 0 and fail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
