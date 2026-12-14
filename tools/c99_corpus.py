#!/usr/bin/env python3
"""c-testsuite single-exec 外部 C 语料 runner（tri-tcc + C VM）。

用法：
  python3 tools/c99_corpus.py [--corpus third_party/c-testsuite] [--strict]

默认语料目录是 gitlink 子模块 third_party/c-testsuite（上游 github.com/c-testsuite/c-testsuite
@ 5c72756，2026-12-06 入库，ADR-48）；缺失时先 git submodule update --init third_party/c-testsuite。
本脚本只读取 .c/.tags/.expected。
先跑 portable/no-libc 子集（瘦运行库），再跑 needs-libc/needs-cpp
子集（完整 guest 运行库）。--strict 时任一非预期失败 exit 1；默认只
打印分类报告，便于把失败归入目标模型/缺失库。
"""
import argparse
import glob
import json
import os
import subprocess
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "tmp/probe/trirv_vm_fast")
SLIM = ["cc/bin.c", "cc/mem_bytes.c"]
FULL = ["cc/bin.c", "cc/guest_math.c", "cc/mem_bytes.c",
        "cpp/c/port/tri_port_rt.c", "cc/musl.c", "cc/libc.c",
        "cpp/c/port_tcc/syscall_shim.c"]
DEFS = ["-nostdlib", "-nostdinc", "-DNULL=0", "-Dsize_t=unsigned",
        "-Dbool=int", "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
        "-D__TRIRV_BINARY__=1", "-D__TRIRV_MEM_BYTES__=1",
        "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc",
        "-I", ".", "-I", "tinycc/include"]


def run_one(src, libs, outdir, steps):
    out = os.path.join(outdir, os.path.basename(src)[:-2] + ".trv")
    r = subprocess.run([TCC] + DEFS + [src, "-o", out] + libs,
                       cwd=ROOT, capture_output=True, text=True, timeout=60)
    if r.returncode != 0 or not os.path.exists(out):
        return "compile", (r.stderr or "")[-200:]
    rr = subprocess.run([VM, "-m", str(steps), out], cwd=ROOT,
                        capture_output=True, text=True, timeout=20)
    if rr.returncode != 0:
        return "run", "exit=%d" % rr.returncode
    exp = os.path.join(ROOT, src + ".expected")
    want = open(exp, "rb").read() if os.path.exists(exp) else b""
    got = (rr.stdout or "").encode()
    if got != want:
        return "stdout", got[:120]
    return "pass", ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--corpus", default=os.path.join(ROOT, "third_party/c-testsuite"))
    ap.add_argument("--strict", action="store_true")
    args = ap.parse_args()
    files = sorted(glob.glob(os.path.join(args.corpus, "tests/single-exec/*.c")))
    if not files:
        print("corpus not found: %s（git submodule update --init third_party/c-testsuite）" % args.corpus)
        return 2
    outdir = os.path.join(ROOT, "tmp/c99_corpus_out")
    os.makedirs(outdir, exist_ok=True)
    expfile = os.path.join(ROOT, "tests/c_testsuite_expectations.json")
    expect = {}
    if os.path.exists(expfile):
        for cat, names in json.load(open(expfile)).items():
            if cat == "note":
                continue
            for n in names:
                expect[n] = cat
    stats = {"pass": 0, "compile": 0, "run": 0, "stdout": 0,
             "expected": 0, "unexpected": 0}
    bad = []
    for src in files:
        tags = open(src + ".tags").read().split() if os.path.exists(src + ".tags") else []
        full = "needs-libc" in tags or "needs-cpp" in tags
        kind, detail = run_one(src, FULL if full else SLIM, outdir,
                               50000000 if full else 5000000)
        stats[kind] += 1
        if kind != "pass":
            name = os.path.basename(src)
            if name in expect:
                stats["expected"] += 1
            else:
                stats["unexpected"] += 1
                bad.append((name, kind, detail))
    print("c-testsuite: %d files" % len(files))
    print("PASS %d | expected_fail %d | unexpected %d | compile %d | run %d | stdout %d" %
          (stats["pass"], stats["expected"], stats["unexpected"],
           stats["compile"], stats["run"], stats["stdout"]))
    for name, kind, detail in bad:
        print("  UNEXPECTED %-10s %-6s %s" % (name, kind, str(detail)[:120]))
    return 0 if not args.strict or not bad else 1


if __name__ == "__main__":
    sys.exit(main())
