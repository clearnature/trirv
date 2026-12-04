#!/usr/bin/env python3
"""tri-tcc VLA（C99 变长数组）契约。

TriRV 栈向上生长：分配抬高 SP，数组基址=旧 SP，栈顶=新 SP；通用
TCC VLA 模型的 vla.loc/vla.locorig 不能同时表示两者，因此增加
vla.topslot 分槽保存。覆盖简单/嵌套/多 VLA/循环/参数/二维/跨调用/
sizeof+对齐/return+break。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
FLAGS = ["-nostdlib", "-nostdinc", "-D__TRIRV__=1", "-DNULL=0",
         "-Dsize_t=unsigned", "-Dbool=int", "-I", "cpp/c/port_tcc",
         "-I", "cpp/c", "-I", "tinycc", "-I", ".", "-I", "tinycc/include"]

CASES = [
    ("简单", r'''
int main(void){ int n=5; int a[n]; int i; for(i=0;i<n;i++) a[i]=i*i; return a[3]; }
''', 9),
    ("嵌套作用域", r'''
int main(void){
  int n=4; int a[n]; int i;
  for(i=0;i<n;i++) a[i]=i+10;
  { int m=3; int b[m]; int j; for(j=0;j<m;j++) b[j]=j+20;
    if (a[3] != 13 || b[2] != 22) return 1;
  }
  a[3] = a[3] + 1;
  return a[0] + a[3];
}
''', 24),
    ("同作用域多 VLA", r'''
int main(void){
  int n=3; int m=4;
  int a[n]; int b[m]; int i;
  for(i=0;i<n;i++) a[i]=i+1;
  for(i=0;i<m;i++) b[i]=i+5;
  return a[2]*10 + b[3];
}
''', 38),
    ("循环内 VLA", r'''
int main(void){
  int k; int s=0;
  for(k=1;k<=3;k++){
    int a[k+1]; int i;
    for(i=0;i<=k;i++) a[i]=k;
    s = s + a[k];
  }
  return s;
}
''', 6),
    ("VLA 参数", r'''
int sum(int n, int a[n]){ int i; int s=0; for(i=0;i<n;i++) s+=a[i]; return s; }
int main(void){ int n=4; int a[n]; int i; for(i=0;i<n;i++) a[i]=i+1; return sum(n,a); }
''', 10),
    ("二维 VLA", r'''
int main(void){ int n=3; int m=4; int a[n][m]; int i,j;
  for(i=0;i<n;i++) for(j=0;j<m;j++) a[i][j]=i*10+j; return a[2][3]; }
''', 23),
    ("跨调用", r'''
int id(int x){ return x; }
int deep(int n){ int a[n]; int i; for(i=0;i<n;i++) a[i]=i+1; return a[n-1]; }
int main(void){
  int n=id(5); int a[n]; int i;
  for(i=0;i<n;i++) a[i]=i;
  if (deep(4) != 4) return 1;
  a[4]=9;
  return id(2)+a[4];
}
''', 11),
    ("sizeof 与 9 对齐", r'''
int main(void){
  int n=5; int a[n];
  if (sizeof(a) != 45) return 1;
  if (((long)a) % 9 != 0) return 2;
  char c[n+3];
  if (sizeof(c) != 8) return 3;
  if (((long)c) % 9 != 0) return 4;
  a[4]=7; c[7]=3;
  return a[4]+c[7];
}
''', 10),
    ("return 与 break 恢复", r'''
int f(int n){ int a[n]; int i; for(i=0;i<n;i++) a[i]=i; if(n>2) return a[n-1]; return -1; }
int main(void){
  int s=0; int k;
  for(k=1;k<=3;k++){ int b[k+1]; int i; for(i=0;i<=k;i++) b[i]=k;
    s+=b[k]; if(k==2) break; }
  if (f(4)!=3) return 1;
  return s;
}
''', 3),
]


def main():
    d = _bootstrap.run_dir()
    bad = 0
    for idx, (tag, src, want) in enumerate(CASES):
        stem = "vla_%02d" % idx
        cf = os.path.join(d, stem + ".c")
        trv = os.path.join(d, stem + ".trv")
        open(cf, "w").write(src)
        cmd = [TCC] + FLAGS + [os.path.relpath(cf, ROOT),
                               "-o", os.path.relpath(trv, ROOT)]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=180)
        got = None
        if r.returncode == 0 and os.path.exists(trv):
            got = subprocess.run([VM, "-m", "200000000", trv], cwd=ROOT,
                                 capture_output=True, text=True,
                                 timeout=60).returncode
        ok = got == want
        bad += 0 if ok else 1
        print(f"PASS {tag}: exit={want}" if ok else
              f"FAIL {tag}: got={got} rc={r.returncode} "
              f"{((r.stdout or '') + (r.stderr or ''))[-200:]}")
    print(f"tri-tcc VLA: {len(CASES)-bad} PASS / {bad} FAIL")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
