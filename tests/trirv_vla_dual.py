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
    extras = [
        ("VMT 数组形参", r'''
int sum(int m,int a[][m]){return a[1][2];}
int main(void){int a[2][4];a[1][2]=42;return sum(4,a);}
''', 42),
        ("VMT 指针形参", r'''
int sum(int m,int (*p)[m]){return p[1][2];}
int main(void){int a[2][4];a[1][2]=42;return sum(4,a);}
''', 42),
        ("VMT 行宽 sizeof", r'''
int f(int m,int (*p)[m]){
  if (sizeof(*p)!=m*9) return 1;
  if (sizeof(p[0])!=m*9) return 2;
  return 0;
}
int main(void){int a[2][4];return f(4,a);}
''', 0),
        ("VMT 指针算术", r'''
int f(int m,int (*p)[m]){ return (int)(p+1)-(int)p; }
int main(void){int a[2][4];return f(4,a);}
''', 36),
        ("3D VMT 指针形参", r'''
int f(int m,int k,int (*p)[m][k]){ return p[1][2][3]; }
int main(void){int a[2][4][5];a[1][2][3]=42;return f(4,5,a);}
''', 42),
        ("4D VMT 指针形参", r'''
int f(int m,int k,int j,int (*p)[m][k][j]){ return p[1][2][3][4]; }
int main(void){int a[2][4][5][6];a[1][2][3][4]=42;return f(4,5,6,a);}
''', 42),
        ("3D 局部 VLA", r'''
int main(void){int n=2,m=3,k=4;int a[n][m][k];int i,j,q;
for(i=0;i<n;i++)for(j=0;j<m;j++)for(q=0;q<k;q++)a[i][j][q]=i*100+j*10+q;
return a[1][2][3];}
''', 123),
        ("4D 局部 VLA", r'''
int main(void){int n=2,m=3,k=4,j=5;int a[n][m][k][j];int i,p,q,r;
for(i=0;i<n;i++)for(p=0;p<m;p++)for(q=0;q<k;q++)for(r=0;r<j;r++)a[i][p][q][r]=i+j;
return a[1][2][3][4];}
''', 6),
        ("3D 局部 VLA sizeof", r'''
int main(void){int n=2,m=3,k=4;int a[n][m][k];
if(sizeof(a)!=n*m*k*9)return 1;
if(sizeof(a[0])!=m*k*9)return 2;
if(sizeof(a[0][0])!=k*9)return 3;
return 0;}
''', 0),
    ]
    d = _bootstrap.run_dir()
    bad = 0
    allc = CASES + extras
    for i, (tag, src, want) in enumerate(allc):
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
    print("VLA/VMT 双前端差分：%d PASS / %d FAIL" % (len(allc) - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
