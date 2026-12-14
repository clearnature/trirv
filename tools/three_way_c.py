#!/usr/bin/env python3
"""C 三向差分：宿主 clang / tri-tcc / nc_v30 / parallel1_vla。

同一可移植 C 源四列执行，比较 exit 与 stdout（guest 运行器的 VM 状态行
从 stderr 剔除）。语料刻意避开 TriRV 目标模型差异（三值位运算、9-tryte
int 尺寸、二进制浮点格式），目标是验证“宿主原生 vs 客种子 vs 自举产物”
的公共 C 语义一致，而不是把目标模型差异伪装成 bug。

缺 selfhost 产物时显式 SKIP；`--require-selfhost` 用于发布证据模式。
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import types

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CORPUS = os.path.join(ROOT, "tests/corpus/three_way_c")
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
NC = os.path.join(ROOT, "tmp/probe/nc_v30.trv")
PAR = os.path.join(ROOT, "tmp/probe/parallel1_vla.trv")
DEFS = ["-nostdlib", "-nostdinc", "-DNULL=0", "-Dsize_t=unsigned",
        "-Dbool=int", "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
        "-D__TRIRV_BINARY__=1", "-D__TRIRV_MEM_BYTES__=1",
        "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc",
        "-I", ".", "-I", "tinycc/include"]
LIBS = ["cc/bin.c", "cc/guest_math.c", "cc/mem_bytes.c",
        "cpp/c/port/tri_port_rt.c", "cc/musl.c", "cc/libc.c",
        "cpp/c/port_tcc/syscall_shim.c"]
VM_LINE = re.compile(r"^\[TriRV[^\n]*\n?", re.M)


def run(cmd, timeout=180, cwd=ROOT):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          timeout=timeout)


def clean_err(s):
    return VM_LINE.sub("", s or "").strip()


def compile_native(src, out):
    for cc in ("clang", "cc", "gcc"):
        r = run([cc, "-std=c11", "-O0", "-o", out, src])
        if r.returncode == 0:
            return None
    return r


def compile_tcc(src, out):
    cmd = [TCC] + DEFS + [src, "-o", out] + LIBS
    return run(cmd)


RT_DIR = os.path.join(ROOT, "tmp/three_way_c/rt")
CACHE_DIR = os.path.join(ROOT, "tmp/three_way_c/cache")
RUNTIME_SRCS = LIBS


def _sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def ensure_runtime():
    """运行库 TRVOBJ 只构建一次：guest 列每例只编源 TU，再 guest 链接。"""
    os.makedirs(RT_DIR, exist_ok=True)
    objs = []
    for src in RUNTIME_SRCS:
        base = os.path.basename(src)[:-2] + ".trvo"
        out = os.path.join(RT_DIR, base)
        objs.append(out)
        if (os.path.exists(out) and os.path.exists(TCC)
                and os.path.getmtime(out) >= os.path.getmtime(TCC)):
            continue
        r = run([TCC] + DEFS + ["-c", src, "-o", os.path.relpath(out, ROOT)])
        if r.returncode != 0:
            return None, "runtime " + os.path.basename(src) + ": " + clean_err(r.stderr)[-200:]
    return objs, None


def compile_guest(compiler, src, out, runtime):
    """源 TU 用 guest -c，再和 host 预编运行库对象做 guest link。

    运行库对象是同一 TriRV 目标格式；guest 编译器负责源 TU 与链接，
    避免每例重编 7 个运行库（旧做法 >10B 步/例）。"""
    # 内容缓存：同编译器/源/DEFS/运行库/VM 直接复用 guest 产物。
    h = hashlib.sha256()
    h.update(_sha(compiler).encode())
    h.update(_sha(VM).encode())
    h.update(_sha(src).encode())
    h.update("\0".join(DEFS).encode())
    for o in runtime:
        h.update(_sha(o).encode())
    key = h.hexdigest()[:24]
    os.makedirs(CACHE_DIR, exist_ok=True)
    cached = os.path.join(CACHE_DIR, key + ".trv")
    if os.path.exists(cached):
        shutil.copyfile(cached, out)
        return types.SimpleNamespace(returncode=0, stdout="", stderr="")
    mainobj = out + ".main.trvo"
    relsrc = os.path.relpath(src, ROOT)
    relmain = os.path.relpath(mainobj, ROOT)
    r = run([VM, "-m", "4000000000", compiler, "--"] + DEFS +
            ["-c", "-o", relmain, relsrc])
    if r.returncode != 0 or not os.path.exists(mainobj):
        return r
    objs = [relmain] + [os.path.relpath(o, ROOT) for o in runtime]
    r = run([VM, "-m", "4000000000", compiler, "--", "-o",
             os.path.relpath(out, ROOT)] + objs)
    if r.returncode == 0 and os.path.exists(out):
        tmp = cached + ".tmp.%d" % os.getpid()
        shutil.copyfile(out, tmp)
        os.replace(tmp, cached)
    return r


def run_native(binpath):
    r = run([binpath], timeout=60)
    return r.returncode & 0xFF, r.stdout, clean_err(r.stderr)


def run_trv(path):
    r = run([VM, "-m", "200000000", path], timeout=60)
    return r.returncode & 0xFF, r.stdout, clean_err(r.stderr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--require-selfhost", action="store_true")
    args = ap.parse_args()
    out = os.path.join(ROOT, "tmp/three_way_c")
    os.makedirs(out, exist_ok=True)
    runtime, rterr = ensure_runtime()
    if rterr:
        print("FAIL runtime: " + rterr)
        return 1
    cols = [("clang", None), ("tri-tcc", "tcc")]
    if os.path.exists(NC):
        cols.append(("nc_v30", "guest"))
    elif args.require_selfhost:
        print("FAIL: missing " + NC)
        return 1
    else:
        print("SKIP nc_v30: missing " + NC)
    if os.path.exists(PAR):
        cols.append(("parallel1_vla", "guest"))
    elif args.require_selfhost:
        print("FAIL: missing " + PAR)
        return 1
    else:
        print("SKIP parallel1_vla: missing " + PAR)

    files = sorted(f for f in os.listdir(CORPUS) if f.endswith(".c"))
    total = bad = 0
    for name in files:
        src = os.path.join(CORPUS, name)
        got = {}
        errors = {}
        for col, kind in cols:
            stem = os.path.join(out, name[:-2] + "." + col)
            exe = stem + (".native" if kind is None else ".trv")
            if kind is None:
                r = compile_native(src, exe)
                if r is not None:
                    errors[col] = "compile " + ((r.stdout or "") + (r.stderr or ""))[-160:]
                    continue
                got[col] = run_native(exe)
            elif kind == "tcc":
                r = compile_tcc(src, exe)
                if r.returncode != 0 or not os.path.exists(exe):
                    errors[col] = "compile " + ((r.stdout or "") + (r.stderr or ""))[-160:]
                    continue
                got[col] = run_trv(exe)
            else:
                compiler = NC if col == "nc_v30" else PAR
                r = compile_guest(compiler, src, exe, runtime)
                if r.returncode != 0 or not os.path.exists(exe):
                    errors[col] = "compile " + ((r.stdout or "") + (r.stderr or ""))[-160:]
                    continue
                got[col] = run_trv(exe)
        total += 1
        if errors:
            print(f"FAIL {name}: {errors}")
            bad += 1
            continue
        ref = got["clang"]
        mismatch = {c: got[c] for c in got if got[c] != ref}
        if mismatch:
            print(f"FAIL {name}: ref={ref!r} mismatch={mismatch!r}")
            bad += 1
        else:
            print(f"PASS {name}: exit={ref[0]} stdout={ref[1]!r} cols={len(got)}")
    print(f"C 三向差分：{total-bad} PASS / {bad} FAIL，列={','.join(c for c,_ in cols)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
