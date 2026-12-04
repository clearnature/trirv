#!/usr/bin/env python3
"""trirv_cc VMT 形参边界契约（P3 诚实边界）。

支持：1D VLA 形参 / 首维运行时+内维静态 / 省略首维+内维静态 /
指向静态数组的指针形参；2D runtime VMT（int a[][m]、int a[n][m]、
int (*p)[m]）在 prolog 求值 stride，sizeof(*p)/sizeof(p[0]) 可用。
拒绝：三维及以上 runtime 内维（仅 2D VMT；诚实拒绝，不静默错码）。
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
    ("省略首维内维运行时", r'''
int sum(int m,int a[][m]){return a[1][2];}
int main(void){int a[2][4];a[1][2]=42;return sum(4,a);}
''', 42),
    ("两维都运行时", r'''
int sum(int n,int m,int a[n][m]){return a[1][2];}
int main(void){int a[2][4];a[1][2]=42;return sum(2,4,a);}
''', 42),
    ("指针到 VLA", r'''
int sum(int m,int (*p)[m]){return p[1][2];}
int main(void){int a[2][4];a[1][2]=42;return sum(4,a);}
''', 42),
    ("全局维度指针到 VLA", r'''
int m=4;
int sum(int (*p)[m]){return p[1][2];}
int main(void){int a[2][4];a[1][2]=42;return sum(a);}
''', 42),
    ("VMT sizeof 行宽", r'''
int f(int m,int (*p)[m]){
  if (sizeof(*p) != m*9) return 1;
  if (sizeof(p[0]) != m*9) return 2;
  return 0;
}
int main(void){int a[2][4];return f(4,a);}
''', 0),
    ("char VMT stride", r'''
int f(int m,char (*p)[m]){
  if (sizeof(*p) != m) return 1;
  return p[1][2];
}
int main(void){char a[2][4];a[1][2]=42;return f(4,a);}
''', 42),
    ("VMT 指针算术", r'''
int f(int m,int (*p)[m]){
  if ((int)(p+1) - (int)p != m*9) return 1;
  return 0;
}
int main(void){int a[2][4];return f(4,a);}
''', 0),
    ("VMT p=p+1", r'''
int f(int m,int (*p)[m]){ p = p + 1; return p[0][2]; }
int main(void){int a[2][4];a[1][2]=42;return f(4,a);}
''', 42),
    ("3D 数组形参", r'''
int f(int m,int k,int a[][m][k]){ return a[1][2][3]; }
int main(void){int a[2][4][5];a[1][2][3]=42;return f(4,5,a);}
''', 42),
    ("3D 指针形参", r'''
int f(int m,int k,int (*p)[m][k]){ return p[1][2][3]; }
int main(void){int a[2][4][5];a[1][2][3]=42;return f(4,5,a);}
''', 42),
    ("3D 混合静态内维", r'''
int f(int m,int a[][5][m]){ return a[1][2][3]; }
int main(void){int a[2][5][4];a[1][2][3]=42;return f(4,a);}
''', 42),
    ("3D sizeof 行宽", r'''
int f(int m,int k,int (*p)[m][k]){
  if (sizeof(*p) != m*k*9) return 1;
  if (sizeof(p[0]) != m*k*9) return 2;
  if (sizeof(p[0][0]) != k*9) return 3;
  return 0;
}
int main(void){int a[2][4][5];return f(4,5,a);}
''', 0),
    ("3D 指针算术", r'''
int f(int m,int k,int (*p)[m][k]){ return (int)(p+1)-(int)p; }
int main(void){int a[2][4][5];return f(4,5,a);}
''', 180),
    ("4D 指针形参", r'''
int f(int m,int k,int j,int (*p)[m][k][j]){ return p[1][2][3][4]; }
int main(void){int a[2][4][5][6];a[1][2][3][4]=42;return f(4,5,6,a);}
''', 42),
]

REJECT = [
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
