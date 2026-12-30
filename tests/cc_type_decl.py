#!/usr/bin/env python3
"""trirv_cc 声明/typedef Type ADT 规范化契约（P1.4c）。

覆盖 typedef 数组/指针/结构体、多声明符、typedef 字段；类型串在生产
路径经 Type ADT canonicalize，行为必须保持。"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")

CASES = [
    ("typedef 数组", r'''
typedef int A3[3];
int main(void){ A3 a; a[2]=7; return (int)sizeof(A3)+a[2]; }
''', 31),   # 40-trit：int[3]=3 槽×8
    ("typedef 指针", r'''
typedef char *CP;
int main(void){ char c=5; CP p=&c; return *p; }
''', 5),
    ("typedef 结构体", r'''
typedef struct S { char c; int x; } S;
int main(void){ S s; s.c=1; s.x=2; return (int)sizeof(S)+s.x; }
''', 18),   # S=2 槽×8
    ("多声明符", r'''
int a[2], *p;
int main(void){ int x=4; p=&x; a[1]=3; return (int)sizeof(a)+*p+a[1]; }
''', 23),  # a=2 槽×8
    ("typedef 指针数组", r'''
typedef int *A2P[2];
int main(void){ return (int)sizeof(A2P); }
''', 16),  # 2 指针槽×8
    ("typedef 多维", r'''
typedef int A23[2][3];
int main(void){ A23 a; a[1][2]=9; return (int)sizeof(A23)+a[1][2]; }
''', 57),  # 6 槽×8
]


def main():
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    bad = 0
    for i, (tag, src, want) in enumerate(CASES):
        cf = os.path.join(d, "decl_%d.c" % i)
        trv = os.path.join(d, "decl_%d.trv" % i)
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
               ((r.stdout or "") + (r.stderr or ""))[-200:]))
    print("trirv_cc decl/typedef ADT: %d PASS / %d FAIL" %
          (len(CASES) - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
