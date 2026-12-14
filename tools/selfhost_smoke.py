#!/usr/bin/env python3
"""Stage-level smoke: compile+run a small corpus with a given guest compiler.

Usage: python3 tools/selfhost_smoke.py --compiler tmp/probe/stage1o.trv
Only links cc/bin.c (BinInt helpers); no libc, fast (<30s).
"""
import argparse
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
FASTVM = os.path.join(ROOT, "tmp/probe/trirv_vm_fast")
CVM = os.path.join(ROOT, "vm/bin/trirv_vm")
LIBS = ["cc/bin.c", "cc/mem_bytes.c"]
DEFS = ["-nostdlib", "-nostdinc", "-DNULL=0", "-Dsize_t=unsigned",
        "-Dbool=int", "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
        "-D__TRIRV_BINARY__=1", "-D__TRIRV_MEM_BYTES__=1",
        "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc",
        "-I", ".", "-I", "tinycc/include"]
CASES = [
    ("farith", "tmp/probe/farith.c", 7),
    ("flits", "tmp/probe/flits.c", 0),
    ("a9", "tmp/probe/abi_s1/a9.c", 45),
    ("a12", "tmp/probe/abi_s1/a12.c", 78),
    ("sret", "tmp/probe/abi_s1/sret.c", 34),
    ("va", "tmp/probe/abi_s1/va.c", 55),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--compiler", required=True)
    ap.add_argument("--steps", type=int, default=20000000000)
    ap.add_argument("--vm", default=FASTVM)
    args = ap.parse_args()
    cc = os.path.abspath(args.compiler)
    if not os.path.exists(cc):
        sys.exit(f"compiler not found: {cc}")
    vm = os.path.abspath(args.vm)
    if not os.path.exists(vm):
        sys.exit(f"vm not found: {vm}")
    bad = 0
    for name, src, want in CASES:
        out = os.path.join(ROOT, "tmp/probe/smoke_%s.trv" % name)
        relout = os.path.relpath(out, ROOT)
        cmd = [vm, "-m", str(args.steps), cc, "--"] + DEFS + [
            "-o", relout, src] + LIBS
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        got = None
        if r.returncode == 0 and os.path.exists(out):
            got = subprocess.run([CVM, out], capture_output=True,
                                 cwd=ROOT, timeout=60).returncode
        ok = got == want
        if not ok:
            bad += 1
            err = (r.stdout or "") + (r.stderr or "")
            print(f"  [FAIL] {name}: compile={r.returncode} exit={got} want={want}")
            print("    " + err.strip()[-200:])
        else:
            print(f"  [PASS] {name}: exit={got}")
    print(f"stage smoke: {len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
