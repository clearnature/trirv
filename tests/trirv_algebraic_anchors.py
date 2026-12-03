#!/usr/bin/env python3
"""代数边界 anchors：45-trit 满字 / 梅森 / 费马 / 普罗斯 + TF45 有理锚点。

C 侧用宿主 tri-tcc 编译到 TRV1，C VM 跑 exit；TF45 侧用 trirv_float
精确 oracle 验证 1/3、1/243 的有限三进制表示。
"""
import os
import subprocess
import sys

import _bootstrap
import trirv_float as tf

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
FLAGS = ["-nostdlib", "-nostdinc", "-D__TRIRV__=1"]
CASES = [
    ("M61 等于", "long m=2305843009213693951; return m==2305843009213693951;", 1),
    ("M61 +1 = 2^61", "long m=2305843009213693951; return (m+1)==2305843009213693952;", 1),
    ("M61 乘 3", "long m=2305843009213693951; return (m*3)==6917529027641081853;", 1),
    ("3^45-1 = -1", "long x=2954312706550833698642; return x==-1;", 1),
    ("3^45-2 = -2", "long x=2954312706550833698641; return x==-2;", 1),
    ("INT_MAX +1 回绕", "long h=1477156353275416849321; return (h+1)<0;", 1),
    ("Fermat 65537", "long f=65537; return f==65537;", 1),
    ("Proth 3*2^20+1", "long p=3145729; return p==3145729;", 1),
    ("满字减法回绕", "long x=2954312706550833698642; return (x-1)==-2;", 1),
]


def main():
    if not os.path.exists(TCC) or not os.path.exists(VM):
        print("SKIP: host tcc or C VM missing")
        return 0
    d = _bootstrap.scratch("algebraic_anchors")
    os.makedirs(d, exist_ok=True)
    bad = 0
    for i, (name, body, want) in enumerate(CASES):
        src = os.path.join(d, "a%d.c" % i)
        trv = os.path.join(d, "a%d.trv" % i)
        open(src, "w").write("int main(void){ %s }\n" % body)
        r = subprocess.run([TCC] + FLAGS + [src, "-o", trv], cwd=ROOT,
                           capture_output=True, text=True, timeout=30)
        if r.returncode != 0:
            print("FAIL compile %s: %s" % (name, r.stderr[-160:]))
            bad += 1
            continue
        rr = subprocess.run([VM, "-m", "1000000", trv], cwd=ROOT,
                            capture_output=True, text=True, timeout=20)
        if rr.returncode != want:
            print("FAIL %s: exit=%d want=%d" % (name, rr.returncode, want))
            bad += 1
    # TF45 有限三进制有理锚点：1/3、1/9、1/243 精确
    F = tf.TF45
    for k in (1, 2, 5):
        raw = tf.f_div(F.encode(1.0), F.encode(3.0 ** k), F)
        s, E, M = F.parts(raw)
        ok = s == 0 and E == F.bias - k and M == F.P_NORM
        if not ok:
            print("FAIL TF45 1/3^%d: parts=%r" % (k, (s, E, M)))
            bad += 1
    print("algebraic anchors: %d C cases + 3 TF45 rationals / %d bad" %
          (len(CASES), bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
