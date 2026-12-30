#!/usr/bin/env python3
"""C11/C23 目标集探针 runner（tri-tcc → TRV1 → C VM）——被测编译器是 **tri-tcc 第二列**。

语料：tests/corpus/c11_c23/；期望：同目录 expectations.json。
positive 必须编译成功且 exit 精确匹配；reject 必须编译失败且诊断含
expectations 的 error 子串。`--strict` 任一非预期 exit 1。
expectations 里逐例的 trirv_cc 对象是主路线 trirv_cc 的专属期望覆盖，本 runner 忽略
（见 tools/c11_c23_probe_cc.py）。
"""
import argparse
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
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
CORPUS = os.path.join(ROOT, "tests/corpus/c11_c23")
MEMLIB = ["cc/mem_bytes.c", "cc/bin.c"]
DEFS = ["-nostdlib", "-nostdinc", "-D__TRIRV__=1",
        "-D__TRIRV_MEM_BYTES__=1", "-I", "tinycc/include", "-I", "."]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--only", default=None)
    ap.add_argument("--out", default=os.path.join(ROOT, "tmp/c11_c23_out"))
    args = ap.parse_args()
    spec = json.load(open(os.path.join(CORPUS, "expectations.json")))
    os.makedirs(args.out, exist_ok=True)
    passed = failed = 0
    for c in spec["cases"]:
        name = c["file"]
        if args.only and args.only not in name:
            continue
        src = os.path.join(CORPUS, name)
        out = os.path.join(args.out, name[:-2] + ".trv")
        cmd = [TCC, "-std=" + c["std"]] + DEFS + [src] + MEMLIB + ["-o", out]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=120)
        err = (r.stdout or "") + (r.stderr or "")
        if c["kind"] == "reject":
            ok = r.returncode != 0 and c["error"] in err
            if ok:
                print(f"PASS {name}: reject（{c['error']}）")
                passed += 1
            else:
                print(f"FAIL {name}: 期望拒绝 {c['error']}，rc={r.returncode} err={err.strip()[-160:]}")
                failed += 1
            continue
        if r.returncode != 0 or not os.path.exists(out):
            print(f"FAIL {name}: 编译失败 rc={r.returncode} {err.strip()[-200:]}")
            failed += 1
            continue
        rr = subprocess.run([VM, "-m", "200000000", out], cwd=ROOT,
                            capture_output=True, text=True, timeout=60)
        xfail_exit = c.get("tri_tcc_xfail_exit")
        if xfail_exit is not None and rr.returncode == xfail_exit:
            # tri-tcc 专属 XFAIL 登记（主路线 trirv_cc 期望不受影响）：
            # 已裁决的实现缺口，非 40 回归；修复后应移除登记并回归 PASS。
            print(f"XFAIL {name}: got={rr.returncode}（{c.get('tri_tcc_xfail_note','')}）")
            continue
        if rr.returncode == c["exit"]:
            print(f"PASS {name}: exit={rr.returncode}")
            passed += 1
        else:
            print(f"FAIL {name}: got={rr.returncode} want={c['exit']}")
            failed += 1
    print(f"C11/C23 目标集（tri-tcc）: {passed} PASS / {failed} FAIL")
    return 0 if failed == 0 or not args.strict else 1


if __name__ == "__main__":
    sys.exit(main())
