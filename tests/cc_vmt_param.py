#!/usr/bin/env python3
"""trirv_cc VMT 形参 / VLA 的运行期步长契约。

TRV-RESTRICTED-SYNTAX: 2D-VLA-param | scope: 仅本套件隔离用例，禁止复制进 tests/corpus、自举源码或其它套件 | intent: VMT 能力支持（动态扩容已修静默错码），但写法不推荐；边界风险再现时升级为门禁必跑

支持：1D VLA 形参 / 首维运行时+内维静态 / 省略首维+内维静态 /
指向静态数组的指针形参；N 维 runtime VMT（内层维度 ≤8，int a[][m][k]、
int (*p)[m][k]、静态内维混合）在 prolog 逐层求值 stride，
sizeof 各层行宽可读；p±k / p-q 用对应层的 stride。
2026-12-07 起步长按「深度」统一取：取下标、解引用（(*p)[i] 等价于 p[0][i]）、
取地址、指针 ± 整数，下标 / sizeof / 指针运算三处共用同一张步长表，
VMT 形参与局部 VLA 同口径；步长表按函数登记（此前后面的函数会拿到
前面函数同序号形参的条目）。2026-12-07 晚补的门禁（用户批准的四项 VLA/VMT 规范）：非叶函数 + 纯运行期二维指针形参、
循环内局部 VLA 的作用域栈水位（普通退出 / 内层 break / goto 跳出带 VLA 的块，不触 VM 栈上限
护栏）、未支持组合的诚实拒绝负例（只限类型形态的 VLA sizeof：`sizeof(int[n])`、`sizeof(int[f()])`；
表达式形态 `sizeof(a[f()])` 是正确支持的——C11 6.5.3.4 只有 VLA 类型操作数才求值，宿主与 trirv_cc
同为「不调用 f()」）。这批用例（后 14 项）的期望值取宿主编译器实测。
REJECT 现为空：三维及以上运行期维度已在 ALLOWED 里按正例收着。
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
  if (sizeof(*p) != m*8) return 1;
  if (sizeof(p[0]) != m*8) return 2;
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
  if ((int)(p+1) - (int)p != m*8) return 1;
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
  if (sizeof(*p) != m*k*8) return 1;
  if (sizeof(p[0]) != m*k*8) return 2;
  if (sizeof(p[0][0]) != k*8) return 3;
  return 0;
}
int main(void){int a[2][4][5];return f(4,5,a);}
''', 0),
    ("3D 指针算术", r'''
int f(int m,int k,int (*p)[m][k]){ return (int)(p+1)-(int)p; }
int main(void){int a[2][4][5];return f(4,5,a);}
''', 160),   # 3D stride = 4*5*8
    ("4D 指针形参", r'''
int f(int m,int k,int j,int (*p)[m][k][j]){ return p[1][2][3][4]; }
int main(void){int a[2][4][5][6];a[1][2][3][4]=42;return f(4,5,6,a);}
''', 42),
    ("解引用下标 (*p)[i][j]", r'''
int sum_deref(int n,int (*p)[2][n]){int s=0,i,j;for(i=0;i<2;i++)for(j=0;j<n;j++)s+=(*p)[i][j];return s;}
int main(void){static int g[2][4];int i,j;for(i=0;i<2;i++)for(j=0;j<4;j++)g[i][j]=i*4+j+1;return sum_deref(4,g);}
''', 36),
    ("三维解引用与 (*(q+1))[i][j][l]", r'''
int sum3(int n,int (*q)[2][n][3]){int s=0,i,j,l;for(i=0;i<2;i++)for(j=0;j<n;j++)for(l=0;l<3;l++)s+=(*q)[i][j][l];return s;}
int sum_next(int n,int (*q)[2][n][3]){int s=0,i,j,l;for(i=0;i<2;i++)for(j=0;j<n;j++)for(l=0;l<3;l++)s+=(*(q+1))[i][j][l];return s;}
int main(void){static int g[2][2][2][3];int i,j,k,l,c=1;
  for(i=0;i<2;i++)for(j=0;j<2;j++)for(k=0;k<2;k++)for(l=0;l<3;l++)g[i][j][k][l]=c++;
  return (sum3(2,g)==78)+(sum_next(2,g)==222)*2+(sum3(2,g+1)==222)*4;}
''', 7),
    ("数组别名的解引用 G (*p)[2][n]", r'''
typedef int G[2][3];
int sum(int n,G (*p)[2][n]){int s=0,i,j,a,b;for(i=0;i<2;i++)for(j=0;j<n;j++)for(a=0;a<2;a++)for(b=0;b<3;b++)s+=(*p)[i][j][a][b];return s;}
int main(void){static G a[1][2][3];int i,j,k,l,m,c=1;
  for(i=0;i<1;i++)for(j=0;j<2;j++)for(k=0;k<3;k++)for(l=0;l<2;l++)for(m=0;m<3;m++)a[i][j][k][l][m]=c++;
  return (sum(3,a)==666)+(sum(2,a)==300)*2;}
''', 3),
    ("解引用与指针运算的落点", r'''
static int g[2][3];
int addr2(int n,int (*p)[2][n],int *base){
  int r=0;
  r += ((int*)((*p) + 1) - base == n);
  r += ((int*)(&(*p)[1]) - base == n) * 2;
  r += ((int*)((*p)[0] + 1) - base == 1) * 4;
  r += ((int*)(p[0] + 1) - base == n) * 8;
  r += ((int*)(&p[0][1]) - base == n) * 16;
  r += ((*p + 2) - (*p + 1) == 1) * 32;
  r += ((int*)(&(*p)[1][0]) - base == n) * 64;
  r += ((int*)(*(*p + 1)) - base == n) * 128;
  return r; }
int main(void){int i,j;for(i=0;i<2;i++)for(j=0;j<3;j++)g[i][j]=i*3+j+1;return addr2(3,g,&g[0][0]);}
''', 255),
    ("解引用后的 sizeof 与行指针遍历", r'''
static int g[2][3];
int sizes2(int n,int (*p)[2][n]){
  int r=0;
  r += (sizeof(*p) == sizeof(g));
  r += (sizeof((*p)[0]) == sizeof(g[0])) * 2;
  r += (sizeof((*p)[0][0]) == sizeof(g[0][0])) * 4;
  r += (sizeof(p[0]) == sizeof(g)) * 8;
  r += (sizeof(*(*p + 1)) == sizeof(g[0])) * 16;
  return r; }
int walk(int n,int (*p)[2][n]){int s=0,i,j;for(i=0;i<2;i++){int *row=(*p)[i];for(j=0;j<n;j++)s+=row[j];}return s;}
int main(void){int i,j;for(i=0;i<2;i++)for(j=0;j<3;j++)g[i][j]=i*3+j+1;return sizes2(3,g)+(walk(3,g)==21)*32;}
''', 63),
    ("局部 VLA 解引用（二维）", r'''
int vla2(int n){int a[2][n];int c=1,s=0,t=0,u=0,r=0;int *base=&a[0][0];int i,j;
  for(i=0;i<2;i++)for(j=0;j<n;j++)a[i][j]=c++;
  for(j=0;j<n;j++)s+=(*a)[j];
  for(j=0;j<n;j++)t+=(*(a+1))[j];
  for(j=0;j+1<n;j++)u+=(*a + 1)[j];
  r += (a + 1 == &a[1]);
  r += ((*a) + 1 == &(*a)[1]) * 2;
  r += (a[0] + 1 == &a[0][1]) * 4;
  r += ((int*)(a + 1) - base == n) * 8;
  r += ((int*)(*(a + 1)) - base == n) * 16;
  r += ((int*)((*a) + 1) - base == 1) * 32;
  return (s==10)+(t==26)*2+(u==9)*4+(r==63)*8; }
int main(void){return vla2(4);}
''', 15),
    ("局部 VLA 解引用（三维）", r'''
int vla3(int n,int k){int a[2][n][k];int c=1,s=0,s0=0,s1=0,s2=0,s3=0,r=0;int *base=&a[0][0][0];int i,j,l;
  for(i=0;i<2;i++)for(j=0;j<n;j++)for(l=0;l<k;l++)a[i][j][l]=c++;
  for(i=0;i<2;i++)for(j=0;j<n;j++)for(l=0;l<k;l++)s+=a[i][j][l];
  for(j=0;j<n;j++)for(l=0;l<k;l++)s0+=(*a)[j][l];
  for(j=0;j<n;j++)for(l=0;l<k;l++)s1+=(*(a+1))[j][l];
  for(l=0;l<k;l++)s2+=(*(a + 1))[1][l];
  for(j=0;j+1<n;j++)for(l=0;l<k;l++)s3+=(*a + 1)[j][l];
  r += ((*a) + 1 == &(*a)[1]);
  r += (a + 1 == &a[1]) * 2;
  r += ((int*)(a[0] + 1) - base == k) * 4;
  r += ((int*)(*a + 1) - base == k) * 8;
  r += ((int*)(*(a + 1)) - base == n * k) * 16;
  return (s==78)+(s0==21)*2+(s1==57)*4+(s2==33)*8+(s3==15)*16+(r==31)*32; }
int main(void){return vla3(2,3);}
''', 63),
    ("取地址再相减", r'''
static int g[2][3];
int pdiff_vmt(int n, int k, int a[n][k]){
  return (&a[3] - a == 3) + (&a[1][2] - &a[1][0] == 2) * 2 + (a + 3 - a == 3) * 4 + ((int*)&a[1] - (int*)a == k) * 8; }
int pdiff_vla(int n, int k){ int a[n][k];
  return (&a[3] - a == 3) + (&a[1][2] - &a[1][0] == 2) * 2 + (a + 3 - a == 3) * 4 + ((int*)&a[1] - (int*)a == k) * 8; }
int pdiff_ptr(int n, int (*p)[2][n]){
  return (&(*p)[1] - *p == 1) + (&p[0][1] - p[0] == 1) * 2 + ((int*)&(*p)[1] - (int*)*p == n) * 4
       + ((*p + 2) - (*p + 1) == 1) * 8 + (&(*p)[0] + 1 == &(*p)[1]) * 16; }
int main(void){return (pdiff_vmt(5,3,g)==15)+(pdiff_vla(5,3)==15)*2+(pdiff_ptr(3,g)==31)*4;}
''', 7),
    ("步长表按函数登记（维度数不同）", r'''
static int g[2][2][3];
int sumX(int n, int k, int m, int a[n][k]){int s=0,i,j;for(i=0;i<n;i++)for(j=0;j<k;j++)s+=a[i][j];return s;}
int sumY(int n, int k, int m, int b[n][k][m]){int s=0,i,j,l;for(i=0;i<n;i++)for(j=0;j<k;j++)for(l=0;l<m;l++)s+=b[i][j][l];return s;}
int main(void){int i,j,l,c=1;for(i=0;i<2;i++)for(j=0;j<2;j++)for(l=0;l<3;l++)g[i][j][l]=c++;
  return (sumX(2,2,3,g)==10)+(sumY(2,2,3,g)==78)*2;}
''', 3),
    ("步长表按函数登记（指向数组的指针）", r'''
int sum4(int n,int (*p)[n]){int s=0,i;for(i=0;i<n;i++)s+=(*p)[i];return s;}
int sum5(int n,int (*p)[2][n]){int s=0,i,j;for(i=0;i<2;i++)for(j=0;j<n;j++)s+=(*p)[i][j];return s;}
int main(void){int a[12];int i;for(i=0;i<12;i++)a[i]=i+1;
  return (sum4(10,a)==55)+(sum5(6,a)==78)*2;}
''', 3),
    ("自增自减的运行期步长", r'''
static int g[3][2][3];
int a2(int n,int (*p)[2][n]){ p -= 1; return (*p)[1][n-1]; }
int a4(int n,int (*p)[2][n]){ p++; return (*p)[1][n-1]; }
int a5(int n,int (*p)[2][n]){ ++p; return p[0][1][0]; }
int a6(int n,int (*p)[2][n]){ p--; return (*p)[0][1]; }
int a7(int n,int (*p)[2][n]){ --p; return (*p)[1][0]; }
int a9(int n,int (*p)[2][n]){ return (*p++)[1][2]; }
int main(void){int c=1,i,j,l;for(i=0;i<3;i++)for(j=0;j<2;j++)for(l=0;l<3;l++)g[i][j][l]=c++;
  return (a2(3,g+2)==12)+(a4(3,g)==12)*2+(a5(3,g)==10)*4+(a6(3,g+2)==8)*8+(a7(3,g+2)==10)*16+(a9(3,g)==6)*32;}
''', 63),
    ("取地址后自增自减（形参落栈）", r'''
static int g[3][2][3];
long sid(long x){ return x; }
int c1(int n,int (*p)[2][n]){ long a=sid((long)&p); p++; return ((*p)[0][0]==7)+(a!=0)*2; }
int c2(int n,int (*p)[2][n]){ long a=sid((long)&p); ++p; return (p[0][1][0]==10)+(a!=0)*2; }
int c3(int n,int (*p)[2][n]){ long a=sid((long)&p); p--; return ((*p)[0][1]==8)+(a!=0)*2; }
int main(void){int c=1,i,j,l;for(i=0;i<3;i++)for(j=0;j<2;j++)for(l=0;l<3;l++)g[i][j][l]=c++;
  return c1(3,g)+c2(3,g)*4+c3(3,g+2)*16;}
''', 63),
    ("非叶函数 + 纯运行期二维指针形参", r'''
/* 非叶函数 + 纯运行期二维指针形参：int (*p)[n][m] 的各层步长 */
static int sid(int x){ return x; }
int f(int n,int m,int (*p)[n][m], int *base){ int t=sid(1);
  int r = ((int*)((*p) + 1) - base == m);
  r += ((int*)((*p)[0] + 1) - base == 1) * 2;
  r += ((*p)[1][m-1] == 6) * 4;
  r += (sizeof(*p) == n*m*sizeof(int)) * 8;
  r += (sizeof((*p)[0]) == m*sizeof(int)) * 16;
  return r*t; }
int main(void){ static int g[2][3]; int i,j,c=1; for(i=0;i<2;i++) for(j=0;j<3;j++) g[i][j]=c++;
  return f(2,3,g,&g[0][0]); }
''', 31),
    ("循环内局部 VLA（十万次迭代，块退出还原 sp）", r'''
/* 循环内局部 VLA：十万次迭代，块退出把 sp 还原（不触碰 VM 栈上限护栏） */
int wl(int n){ int i,s=0; for(i=0;i<100000;i++){ int a[n]; a[0]=i%251; a[n-1]=(i+1)%127; s+=a[0]+a[n-1]; } return s%9973; }
int main(void){ return wl(64); }
''', 102),
    ("循环内局部 VLA + 内层 break", r'''
/* 循环内局部 VLA + 内层 break：块退出与 break 都回卷 sp */
int wb(int n){ int i,s=0,j; for(i=0;i<50000;i++){ int a[n]; for(j=0;j<n;j++) a[j]=j%7; for(j=0;j<n;j++){ if(j==n/2) break; s+=a[j]; } s+=a[n-1]; } return s%9973; }
int main(void){ return wb(64); }
''', 129),
    ("循环内局部 VLA + goto 跳出带 VLA 的块", r'''
/* 循环内局部 VLA + goto 跳出带 VLA 的块：二十万次迭代无水位累积 */
int wg(int n){ int i,s=0; for(i=0;i<100000;i++){ int a[n]; a[0]=i%251; if(a[0]==7) goto out; s+=a[0]; out: a[n-1]=i%127; s+=a[n-1]; } return s%9973; }
int main(void){ return wg(64); }
''', 63),
]

REJECT = [
    ("sizeof 运行期维度的 VLA 类型（int[n]）", r'''
int f(int n){ return (int)sizeof(int[n]); }
''', "array size must be a constant expression"),
    ("sizeof VLA 类型（维度带副作用，标准要求执行，未支持须拒绝）", r'''
static int cnt=0;
int f(void){ cnt++; return 2; }
int main(void){ return (int)sizeof(int[f()]) + cnt; }
''', "array size must be a constant expression"),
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
    for i, (tag, src, needle_txt) in enumerate(REJECT):
        cf = os.path.join(d, "vmt_no_%d.c" % i)
        open(cf, "w").write(src)
        r = subprocess.run([cc, os.path.relpath(cf, ROOT),
                            os.path.relpath(os.path.join(d, "vmt_no_%d.trv" % i), ROOT)],
                           cwd=ROOT, capture_output=True, text=True,
                           timeout=180)
        msg = (r.stdout or "") + (r.stderr or "")
        ok = r.returncode != 0 and needle_txt in msg
        bad += 0 if ok else 1
        print("PASS %s: 诚实拒绝" % tag if ok else
              "FAIL %s: rc=%d %s" % (tag, r.returncode, msg[-160:]))
    total = len(ALLOWED) + len(REJECT)
    print("trirv_cc VMT 形参边界：%d PASS / %d FAIL" % (total - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
