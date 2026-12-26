#!/usr/bin/env python3
"""selfhost corpus diff —— 用门禁生成的 C 语料对 stage0/stage1 做逐字节差分。

stage0 = gcc 编译的 trirv_cc（实现按 gcc 语义执行）
stage1 = stage0 编译 cc.c 的 TRV 编译器（按三值方言语义执行）
同一 C 文件分别产出 .trvo；字节差异 = 自举编译器残留的语义/实现分歧。

语料来源：tmp/ 下全量门禁留下的 *.c（去重、限尺寸、哈希排序抽样）。
stage0 编译失败的文件跳过（语料可能是反例/需特定 -I）；stage1 失败记 ERR。
"""
import glob
import hashlib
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
OUT = os.path.join(ROOT, "tmp", "corpus_diff")
INC = ["-I", "cpp/c/port", "-I", "cpp/c", "-I", "cc"]
MAXSZ = 300_000
LIMIT = int(os.environ.get("CORPUS_DIFF_LIMIT", "600"))


def run(cmd, timeout=600):
    # 语料里可能有非 UTF-8 字节（测试故意构造的垃圾输入），解码必须容错
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace",
                          cwd=ROOT, timeout=timeout)


def rel(p):
    return os.path.relpath(p, ROOT)


def collect():
    seen = {}
    for p in glob.glob(os.path.join(ROOT, "tmp", "**", "*.c"), recursive=True):
        if "/corpus_diff/" in p or "/dialect_diff/" in p or "/fresh-clone/" in p:
            continue
        try:
            if os.path.getsize(p) > MAXSZ:
                continue
            b = open(p, "rb").read()
        except OSError:
            continue
        h = hashlib.sha1(b).hexdigest()
        if h not in seen:
            seen[h] = p
    files = sorted(seen.items())          # 按内容哈希排序：抽样面稳定且分散
    return [p for _h, p in files[:LIMIT]]


def main():
    os.makedirs(OUT, exist_ok=True)
    stage0 = os.path.join(OUT, "stage0")
    r = run([HOSTCC, "-std=gnu11", "-O2", "-o", stage0, SRC], timeout=120)
    if r.returncode != 0:
        print(f"stage0 构建失败: {r.stderr[:300]}")
        return 1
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

    files = collect()
    print(f"语料抽样 {len(files)} 个（去重后）", flush=True)
    ok = diff = err = skip = 0
    fails = []
    a = os.path.join(OUT, "a.trvo")
    b = os.path.join(OUT, "b.trvo")
    for i, src in enumerate(files):
        name = rel(src)
        for p in (a, b):
            if os.path.exists(p):
                os.remove(p)
        ra = run([stage0, name, rel(a)] + INC, timeout=120)
        if ra.returncode != 0 or not os.path.exists(a):
            skip += 1
            continue
        rb = run([VM, "-m", "20000000000", rel(stage1), "--",
                  name, rel(b)] + INC, timeout=300)
        if rb.returncode != 0 or not os.path.exists(b):
            err += 1
            msg = (rb.stdout + rb.stderr).strip().splitlines()
            print(f"  ERR  {name:40s} rc={rb.returncode} "
                  f"{msg[-1][:70] if msg else ''}", flush=True)
            fails.append(("ERR", name))
            continue
        ba, bb = open(a, "rb").read(), open(b, "rb").read()
        if ba == bb:
            ok += 1
        else:
            diff += 1
            fails.append(("DIFF", name))
            print(f"  DIFF {name:40s} {len(ba)} B vs {len(bb)} B", flush=True)
            for k in range(min(len(ba), len(bb))):
                if ba[k] != bb[k]:
                    lo = max(0, k - 50)
                    print(f"        @{k} A={ba[lo:k+60]!r}", flush=True)
                    print(f"             B={bb[lo:k+60]!r}", flush=True)
                    break
        if (i + 1) % 50 == 0:
            print(f"  ... {i+1}/{len(files)} ok={ok} diff={diff} err={err} skip={skip}",
                  flush=True)
    print(f"\n语料差分：总计 {len(files)}，恒等 {ok}，差异 {diff}，"
          f"错误 {err}，stage0 拒绝 {skip}")
    for k, n in fails[:20]:
        print(f"  {k} {n}")
    return 0 if diff == 0 and err == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
