#!/usr/bin/env python3
"""Host TF40 精确编码回归：binary64 -> raw 对 trirv_float oracle。

逐字面量单独编译（避免 rodata 其他数据干扰），读取 TRV1 首段前 9 tryte，
与 float/float.py 的 TF40.encode 比较。覆盖 2.5/100.5/1e300 等
边界 + 固定 seed 的 32 个随机 binary64。
"""
import os
import random
import struct
import subprocess
import sys

import _bootstrap  # noqa: F401
import float as tf

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
OUT = os.path.join(ROOT, "tmp", "host_tf45")
FIXED = [2.5, 100.0, 100.5, 1e8, 1e300, -1e-300, -0.0, 1e-300]


def raw9(path):   # noqa: 名称保留（历史）；现读 8 tryte = 40-trit word（ADR-01 v2）
    d = open(path, "rb").read()
    n = struct.unpack_from("<I", d, 8)[0]
    off = 16 + 4 * n
    ns = struct.unpack_from("<I", d, 12)[0]
    if not ns:
        return None
    addr, ln = struct.unpack_from("<II", d, off)
    b = d[off + 8:off + 8 + ln]
    if len(b) < 8:
        return None
    return sum(b[k] * 243 ** k for k in range(8))   # ADR-01 v2：word = 8 tryte


def main():
    if not os.path.exists(TCC):
        print("SKIP: host trirv-tcc not built")
        return 0
    os.makedirs(OUT, exist_ok=True)
    rng = random.Random(20261203)
    vals = list(FIXED)
    while len(vals) < 40:
        x = struct.unpack("<d", rng.getrandbits(64).to_bytes(8, "little"))[0]
        if x == x and x not in (float("inf"), float("-inf")):
            vals.append(x)
    bad = 0
    for i, x in enumerate(vals):
        src = os.path.join(OUT, "f%d.c" % i)
        trv = os.path.join(OUT, "f%d.trv" % i)
        open(src, "w").write("double v = %a;\nint main(void){return 0;}\n" % x)
        r = subprocess.run([TCC, "-nostdlib", "-nostdinc", "-D__TRIRV__=1",
                            src, "-o", trv], cwd=ROOT,
                           capture_output=True, text=True, timeout=30)
        if r.returncode != 0:
            print("FAIL compile %r: %s" % (x, r.stderr[-200:]))
            bad += 1
            continue
        got = raw9(trv)
        want = tf.TF40.encode(x)
        if got != want:
            print("FAIL %r: got=%s want=%s" % (x, got and hex(got), hex(want)))
            bad += 1
    print("host TF40 exact: %d cases / %d bad" % (len(vals), bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
