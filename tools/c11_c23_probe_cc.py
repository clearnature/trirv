#!/usr/bin/env python3
"""C11/C23 目标集探针 runner（trirv_cc 主线 → TRV2 → C VM）。

与 tools/c11_c23_probe.py 共用同一批语料（tests/corpus/c11_c23/）与同一份期望
（expectations.json），但被测编译器是**主路线 trirv_cc**。

编译器之间的期望差异在 expectations.json 的 trirv_cc 对象里**显式登记**（tri-tcc runner
忽略该字段）：
  kind=positive / reject / exit / error   覆盖该例的基础期望（例：90 的 _Complex 拒绝是
                                         tri-tcc 专属，trirv_cc 已交付 _Complex → positive 18）；
  kind=xfail                             已知缺口：必须编译失败且诊断含 error，单列计数，
                                         不计入 PASS（例：14 的 auto x = 1.5——trirv_cc 无浮点后端）。

2026-12-05 之前的口径缺口：tools/c11_c23_probe.py 的被测对象写死为 tri-tcc，
门禁标签只写「C11/C23 目标集」，导致「tri-tcc 18/18」被读成「编译器支持 C23」，
而 trirv_cc 主线实测 1/15（docs/archive/audits/P8-AUDIT.md §3.2 早有记录，但不在门禁输出里可见）。
本 runner 把主线的真实覆盖面做成门禁。

用法：
  python3 tools/c11_c23_probe_cc.py              # 全量，任一非预期 exit 1
  python3 tools/c11_c23_probe_cc.py --list       # 逐例结果（不判失败）
  python3 tools/c11_c23_probe_cc.py --only 02    # 只跑文件名含该子串的用例
环境变量 TRV_CC_BIN 可覆盖被测二进制（默认 tests/_build_cache.build_host_cc()）。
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
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
CORPUS = os.path.join(ROOT, "tests/corpus/c11_c23")
INC = ["-I", os.path.join("cpp/c/port"), "-I", os.path.join("cc")]


def _cc():
    env = os.environ.get("TRV_CC_BIN")
    if env:
        return env
    sys.path.insert(0, os.path.join(ROOT, "tests"))
    import _build_cache
    return _build_cache.build_host_cc()


def expect_for(c):
    """trirv_cc 专属期望覆盖（expectations.json 的 trirv_cc 对象）。"""
    e = dict(c)
    e.update(c.get("trirv_cc", {}))
    return e


def run_case(cc, c, out_dir):
    c = expect_for(c)
    src = os.path.join(CORPUS, c["file"])
    out = os.path.join(out_dir, c["file"][:-2] + ".trv")
    if os.path.exists(out):
        os.remove(out)
    r = subprocess.run([cc] + INC + [src, out], cwd=ROOT, capture_output=True,
                       text=True, timeout=120)
    err = (r.stdout or "") + (r.stderr or "")
    if c["kind"] == "reject":
        ok = r.returncode != 0 and c["error"] in err
        return ok, ("reject（%s）" % c["error"] if ok else
                    "期望拒绝含 %r，rc=%d err=%s" % (c["error"], r.returncode, err.strip()[-200:]))
    if c["kind"] == "xfail":
        ok = r.returncode != 0 and c["error"] in err
        return ok, ("xfail：%s" % c.get("note", c["error"]) if ok else
                    "xfail 用例却编译通过了（rc=%d）——缺口已补？请把期望改回 positive" % r.returncode)
    if r.returncode != 0 or not os.path.exists(out):
        return False, "编译失败 rc=%d %s" % (r.returncode, err.strip()[-200:])
    rr = subprocess.run([VM, out], cwd=ROOT, capture_output=True, text=True, timeout=60)
    if rr.returncode == c["exit"]:
        return True, "exit=%d" % rr.returncode
    return False, "exit=%d≠期望 %d  %s" % (rr.returncode, c["exit"], rr.stderr.strip()[-160:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--list", action="store_true", help="只列逐例结果，不判失败")
    ap.add_argument("--only", default=None)
    ap.add_argument("--out", default=os.path.join(ROOT, "tmp/c11_c23_cc_out"))
    args = ap.parse_args()
    spec = json.load(open(os.path.join(CORPUS, "expectations.json")))
    os.makedirs(args.out, exist_ok=True)
    cc = _cc()
    passed = failed = xfail = 0
    for c in spec["cases"]:
        if args.only and args.only not in c["file"]:
            continue
        ok, msg = run_case(cc, c, args.out)
        is_x = expect_for(c)["kind"] == "xfail" and ok
        print("%s %s: %s" % ("XFAIL" if is_x else "PASS" if ok else "FAIL", c["file"], msg))
        if is_x:
            xfail += 1
        elif ok:
            passed += 1
        else:
            failed += 1
    print("C11/C23 目标集（trirv_cc 主线）: %d PASS / %d FAIL / %d XFAIL（已知缺口，不计入 PASS）  [%s]" %
          (passed, failed, xfail, os.path.basename(cc)))
    return 0 if (args.list or failed == 0) else 1


if __name__ == "__main__":
    sys.exit(main())
