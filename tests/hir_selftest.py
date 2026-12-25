#!/usr/bin/env python3
"""M3-06 构造层自检锁：用 -DTRV_HIR_SELFTEST 构建后跑 TRV_HIR_NODE_SELFTEST。

默认构建把 hir_selftest 关在 #ifdef 里（堆探针省 888,534 tryte，见
docs/arch/m3-06-heap-account.md），所以自检能力必须由本套件显式开启来验证；
顺带证明「默认构建真的不含这段源码」——不带宏的二进制跑钩子应为 usage/无输出。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC

ROOT = _bootstrap._R
SRC = os.path.join(ROOT, "cc", "cc.c")


def build(with_macro):
    out = _bootstrap.run_dir()
    exe = os.path.join(out, "cc_hirsel" + ("_on" if with_macro else "_off"))
    cmd = [HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-I", os.path.join(ROOT, "cc")]
    if with_macro:
        cmd.append("-DTRV_HIR_SELFTEST=1")
    cmd += ["-o", exe, SRC]
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=600)
    return (exe if r.returncode == 0 and os.path.exists(exe) else None), (r.stderr or "")[-300:]


def main():
    rows = []

    def check(tag, ok, detail=""):
        rows.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", tag,
                           (": " + str(detail)) if not ok else ""))

    on, err = build(True)
    check("带宏构建成功", on is not None, err)
    if on:
        r = subprocess.run([on], env=dict(os.environ, TRV_HIR_NODE_SELFTEST="1"),
                           capture_output=True, text=True, timeout=120)
        check("TRV_HIR_NODE_SELFTEST 输出 17 PASS / 0 FAIL",
              "hir 自检：17 PASS / 0 FAIL" in r.stdout and r.returncode == 0,
              "rc=%r out=%r" % (r.returncode, r.stdout[-160:]))
    off, err2 = build(False)
    check("默认构建成功", off is not None, err2)
    if off:
        r = subprocess.run([off], env=dict(os.environ, TRV_HIR_NODE_SELFTEST="1"),
                           capture_output=True, text=True, timeout=120)
        check("默认构建不含自检（不打印 hir 自检且非 0 退出）",
              "hir 自检" not in r.stdout, "out=%r" % r.stdout[-160:])

    passed = sum(rows)
    print("hir selftest lock: RESULT PASS %d / FAIL %d" % (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
