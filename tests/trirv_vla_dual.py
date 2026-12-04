#!/usr/bin/env python3
"""P3：trirv_cc VLA 与 tri-tcc VLA 双前端差分（9 例）。

同一 C 源分别经主路线 trirv_cc 与第二列 tri-tcc 编译，在 C VM 运行，
两侧 exit code 必须等于期望且彼此一致。覆盖简单/嵌套/多 VLA/循环/
VLA 参数/二维/跨调用/sizeof+9 对齐/return+break。
"""
import os
import subprocess
import sys

import _bootstrap
from trirv_tcc_vla import CASES, FLAGS

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")


def run(cmd, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          timeout=timeout)


def main():
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    bad = 0
    for i, (tag, src, want) in enumerate(CASES):
        cf = os.path.join(d, "vla_dual_%d.c" % i)
        open(cf, "w").write(src)
        rel = os.path.relpath(cf, ROOT)
        got = {}
        for name, cmd in (
            ("cc", [cc, rel, os.path.relpath(os.path.join(d, "cc_%d.trv" % i), ROOT)]),
            ("tcc", [TCC] + FLAGS + [rel, "-o",
                     os.path.relpath(os.path.join(d, "tcc_%d.trv" % i), ROOT)]),
        ):
            trv = cmd[-1]
            r = run(cmd)
            if r.returncode == 0 and os.path.exists(os.path.join(ROOT, trv)):
                got[name] = run([VM, "-m", "200000000", trv], timeout=60).returncode
            else:
                got[name] = None
        ok = got.get("cc") == want and got.get("tcc") == want
        bad += 0 if ok else 1
        print("PASS %s: cc=%s tcc=%s exit=%d" %
              (tag, got.get("cc"), got.get("tcc"), want) if ok else
              "FAIL %s: cc=%s tcc=%s want=%d" %
              (tag, got.get("cc"), got.get("tcc"), want))
    print("VLA 双前端差分：%d PASS / %d FAIL" % (len(CASES) - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
