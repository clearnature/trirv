#!/usr/bin/env python3
"""selfhost_tcc_column —— L1′ 第二列探针（tri-tcc 构建 tricpp）。

报告模式（不阻断门禁）：用 tri-tcc + cpp/c/port_tcc 适配层构建 tricpp，
跑 VM 自检与 3 个 L2 语料样例，输出第二列当前状态。

当前结论（2026-11-30）：**编译可达，语义阻塞**——
  - 构建：37 个 cpp/c/*.c + 运行库 + syscall shim → TRV 成功；
  - 语义：--version 版本串为空、selftest-types 计数乱码、units 失败、
    L2 样例 0/3 产出。根因是 tri-tcc 的 varargs 仍是 spike 桩
    （tri-gen.c gen_va_start）+ int/long 32 位而 trirv_cc 是 45-trit。
详见 docs/TCC-SECOND-COLUMN.md。

前置：tinycc/trirv-tcc 已含 553b9d26（VT_LLOCAL/大帧/静态前向）。
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
PY = os.path.join(ROOT, "cpp", "transpiler.py")
OUT = os.path.join(ROOT, "tmp", "tcc_column")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]
LIBS = ["cpp/c/port/tri_port_rt.c", "cc/trirv_libc.c", "cc/trirv_musl.c",
        "cpp/c/port_tcc/syscall_shim.c"]


def run(cmd, timeout=300):
    return subprocess.run(cmd, capture_output=True, text=True,
                          errors="replace", cwd=ROOT, timeout=timeout)


def build(out_trv):
    srcs = sorted(os.path.join("cpp", "c", f)
                  for f in os.listdir(os.path.join(ROOT, "cpp", "c"))
                  if f.endswith(".c"))
    r = run([TCC] + CFLAGS + srcs + LIBS + ["-o", os.path.relpath(out_trv, ROOT)],
            timeout=300)
    return r


def guest(trv, args, steps=200000000):
    return run([VM, "-m", str(steps), os.path.relpath(trv, ROOT), "--"] + args,
               timeout=120)


def main():
    os.makedirs(OUT, exist_ok=True)
    trv = os.path.join(OUT, "tricpp_tcc.trv")
    if os.path.exists(trv):
        os.remove(trv)
    rev = run(["git", "-C", "tinycc", "rev-parse", "--short", "HEAD"]).stdout.strip()
    print(f"tri-tcc: {rev}  ({TCC})")
    r = build(trv)
    if r.returncode != 0:
        print(f"BUILD FAIL rc={r.returncode}")
        print((r.stdout + r.stderr).strip()[-400:])
        return 0
    print(f"BUILD OK: {os.path.getsize(trv)} B")

    for a in ("--version", "selftest-types", "selftest-units"):
        g = guest(trv, [a])
        body = [ln for ln in (g.stdout or "").splitlines() if ln.strip()]
        tail = body[-1] if body else "(no output)"
        print(f"  {a}: rc={g.returncode} -> {tail[:120]}")

    # L2 样例三例（与 Python 原型逐字节对照）
    same = 0
    for fn in ("test01_counter.cpp", "test02_vector.cpp", "test03_inherit.cpp"):
        src = os.path.join("cpp", "tests", fn)
        pyc = os.path.join(OUT, fn + ".py.c")
        tcc_out = os.path.join(OUT, fn + ".tcc.c")
        for p in (pyc, tcc_out):
            if os.path.exists(p):
                os.remove(p)
        run([sys.executable, PY, src, pyc], timeout=60)
        guest(trv, [src, os.path.relpath(tcc_out, ROOT)], steps=200000000)
        ok = (os.path.exists(pyc) and os.path.exists(tcc_out)
              and open(pyc, "rb").read() == open(tcc_out, "rb").read())
        same += 1 if ok else 0
        got = os.path.getsize(tcc_out) if os.path.exists(tcc_out) else 0
        print(f"  L2 {fn}: {'IDENT' if ok else 'FAIL'} (out {got} B)")

    print(f"L1′ 第二列：编译可达，语义 {'可用' if same == 3 else '阻塞'} "
          f"（样例 {same}/3）；详见 docs/TCC-SECOND-COLUMN.md")
    return 0


if __name__ == "__main__":
    sys.exit(main())
