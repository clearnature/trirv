#!/usr/bin/env python3
"""trirv_cc VMT 形参边界契约（P3 诚实边界）。

支持：1D VLA 形参 / 首维运行时+内维静态 / 省略首维+内维静态 /
指向静态数组的指针形参。
拒绝：内层维度运行时的多维 VLA 形参、指针到 VLA 形参（当前无
runtime stride 求值，必须诚实拒绝，不能静默错码）。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")

ALLOWED = [
    ("1D VLA 形参", r'''
int sum(int n,int a[n]){int i,s=0;for(i=0;i<n;i++)s+=a[i];return s;}
int main(void){int n=4;int a[n];int i;for(i=0;i<n;i++)a[i]=i+1;return sum(n,a);}
''', 10),
    ("首维运行时内维静态", r'''
int sum(int n,int a[n][5]){return a[1][2];}
int main(void){int n=2;int a[n][5];a[1][2]=42;return sum(n,a);}
''', 42),
    ("省略首维内维静态", r'''
int sum(int a[][5]){return a[1][2];}
int main(void){int a[2][5];a[1][2]=42;return sum(a);}
''', 42),
    ("指向静态数组指针", r'''
int sum(int (*p)[5]){return p[1][2];}
int main(void){int a[2][5];a[1][2]=42;return sum(a);}
''', 42),
]

REJECT = [
    ("省略首维内维运行时", r'''
int f(int m,int a[][m]){return a[1][2];}
int main(void){return 0;}
'''),
    ("两维都运行时", r'''
int f(int n,int m,int a[n][m]){return a[1][2];}
int main(void){return 0;}
'''),
    ("指针到 VLA", r'''
int f(int m,int (*p)[m]){return p[1][2];}
int main(void){return 0;}
'''),
]


def main():
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    bad = 0
    for i, (tag, src, want) in enumerate(ALLOWED):
        cf = os.path.join(d, "vmt_ok_%d.c" % i)
        trv = os.path.join(d, "vmt_ok_%d.trv" % i)
        open(cf, "w").write(src)
        r = subprocess.run([cc, os.path.relpath(cf, ROOT),
                            os.path.relpath(trv, ROOT)],
                           cwd=ROOT, capture_output=True, text=True,
                           timeout=180)
        got = None
        if r.returncode == 0 and os.path.exists(trv):
            got = subprocess.run([VM, "-m", "100000000", trv], cwd=ROOT,
                                 capture_output=True, text=True,
                                 timeout=60).returncode
        ok = got == want
        bad += 0 if ok else 1
        print("PASS %s: exit=%d" % (tag, want) if ok else
              "FAIL %s: got=%r want=%d rc=%d %s" %
              (tag, got, want, r.returncode,
               ((r.stdout or "") + (r.stderr or ""))[-160:]))
    for i, (tag, src) in enumerate(REJECT):
        cf = os.path.join(d, "vmt_no_%d.c" % i)
        open(cf, "w").write(src)
        r = subprocess.run([cc, os.path.relpath(cf, ROOT),
                            os.path.relpath(os.path.join(d, "vmt_no_%d.trv" % i), ROOT)],
                           cwd=ROOT, capture_output=True, text=True,
                           timeout=180)
        msg = (r.stdout or "") + (r.stderr or "")
        ok = r.returncode != 0 and "runtime stride" in msg
        bad += 0 if ok else 1
        print("PASS %s: 诚实拒绝" % tag if ok else
              "FAIL %s: rc=%d %s" % (tag, r.returncode, msg[-160:]))
    total = len(ALLOWED) + len(REJECT)
    print("trirv_cc VMT 形参边界：%d PASS / %d FAIL" % (total - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
