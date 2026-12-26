#!/usr/bin/env python3
"""selfhost dialect diff —— stage0 与 stage1 的逐文件字节差分。

目的：固定点（stage1≡stage2）只证明自举编译器**自洽**；本工具证明它在
宿主 gcc 语义与三值方言语义下**等价**：
  stage0 = gcc 编译的 trirv_cc（编译器实现按 gcc 语义执行）
  stage1 = stage0 编译 cc.c 得到的 TRV 编译器（按方言语义执行）
对同一 C 语料分别产出 .trvo，逐字节比较。任何差异都是编译器源码里
残留的「二进制语义假设」（如 d->fu^1 的 XOR：gcc 二进制、方言逐 trit）。

语料：cpp/c/*.c + cc/cc.c + cc/libc.c + cc/musl.c
+ cpp/c/port/port_rt.c。用 .trvo 目标（免 main/免链接）。
"""
import glob
import os
import subprocess
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger", "tests"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
from _build_cache import HOSTCC  # noqa: E402
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
SRC = os.path.join(ROOT, "cc", "cc.c")
OUT = os.path.join(ROOT, "tmp", "dialect_diff")
INC = ["-I", "cpp/c/port", "-I", "cpp/c", "-I", "cc"]


def run(cmd, timeout=600):
    return subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT, timeout=timeout)


def corpus():
    fs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "*.c")))
    fs += [os.path.join(ROOT, p) for p in
           ("cc/cc.c", "cc/libc.c", "cc/musl.c",
            "cpp/c/port/port_rt.c")]
    return fs


def rel(p):
    return os.path.relpath(p, ROOT)


def main():
    os.makedirs(OUT, exist_ok=True)
    stage0 = os.path.join(OUT, "stage0")
    r = run([HOSTCC, "-std=gnu11", "-O2", "-o", stage0, SRC], timeout=120)
    if r.returncode != 0:
        print(f"stage0 构建失败: {r.stderr[:300]}")
        return 1
    # stage1 是可执行编译器：需要最小运行库（与 L3 同口径）
    libs = []
    for nm, src, extra in [
            ("libc", "cc/libc.c", []),
            ("musl", "cc/musl.c", []),
            ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])]:
        lib = os.path.join(OUT, nm + ".trvo")
        r = run([stage0, src, rel(lib)] + extra, timeout=120)
        if r.returncode != 0:
            print(f"guest {nm} 构建失败: {r.stderr[-200:]}")
            return 1
        libs += ["-l", rel(lib)]
    stage1 = os.path.join(OUT, "stage1.trv")
    r = run([stage0, rel(SRC), rel(stage1)] + libs + INC, timeout=300)
    if r.returncode != 0:
        print(f"stage1 构建失败: {r.stderr[-300:]}")
        return 1
    print(f"stage1 = {os.path.getsize(stage1)} B", flush=True)

    files = corpus()
    ok = diff = err = 0
    for src in files:
        name = rel(src)
        a = os.path.join(OUT, "stage0.trvo")
        b = os.path.join(OUT, "stage1.trvo")
        for p in (a, b):
            if os.path.exists(p):
                os.remove(p)
        ra = run([stage0, name, rel(a)] + INC, timeout=300)
        rb = run([VM, "-m", "60000000000", rel(stage1), "--",
                  name, rel(b)] + INC, timeout=600)
        if ra.returncode != 0 or rb.returncode != 0 or not os.path.exists(a) \
                or not os.path.exists(b):
            err += 1
            why = "stage0" if ra.returncode != 0 else "stage1"
            msg = (ra.stderr if ra.returncode != 0 else rb.stderr).strip().splitlines()
            print(f"  ERR  {name:26s} {why} rc="
                  f"{ra.returncode if ra.returncode else rb.returncode} "
                  f"{msg[-1][:80] if msg else ''}", flush=True)
            continue
        ba, bb = open(a, "rb").read(), open(b, "rb").read()
        if ba == bb:
            ok += 1
            print(f"  OK   {name:26s} {len(ba)} B", flush=True)
        else:
            diff += 1
            print(f"  DIFF {name:26s} {len(ba)} B vs {len(bb)} B", flush=True)
            # 首个差异偏移 + 上下文
            for k in range(min(len(ba), len(bb))):
                if ba[k] != bb[k]:
                    lo = max(0, k - 40)
                    print(f"        first@{k}: stage0={ba[lo:k+40]!r}", flush=True)
                    print(f"                  stage1={bb[lo:k+40]!r}", flush=True)
                    break
    total = len(files)
    print(f"\n方言差分：{total} 文件，恒等 {ok}，差异 {diff}，错误 {err}")
    return 0 if diff == 0 and err == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
