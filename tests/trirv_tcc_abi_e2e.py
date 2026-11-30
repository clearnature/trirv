#!/usr/bin/env python3
"""tri-tcc 后端 ABI 端到端（T1 struct / T2 >8 参数+变参 / T3 45-trit 字面量）。

口径：同一 C 源分别交 **tri-tcc** 与 **trirv_cc**（主路线参考实现）编译，
双 VM 运行，比较 exit 与 stdout；任何分歧都是后端语义缺陷，先修根因，
不改期望。T3 按方言 45-trit 字语义（3^45−1 = −1），不是数学正数口径。

覆盖：
  T1  struct 按值传参隔离、sret 返回、参数+返回、f().x 链式；
  T2  9/10/12 参数、8 参数边界、sret+9 参数、struct+9 参数、
      变参 10 个、printf 9 参数；
  T3  3^45−1、有符号边界、回绕、常量折叠、十六进制、超域拒绝。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

from trirv_selfhost_l2_tcc import CFLAGS, LIBS, ROOT, TCC, VM, run, tcc_fresh

CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
OUT = _bootstrap.project_tmp("tcc_abi")

# (名称, 源码, 期望 ret（None=只做双列差分）, 期望 stdout（None=不限）)
CASES = [
    # ---------------- T1 struct 按值 / sret ----------------
    ("按值传参修改隔离",
     "struct P{int x;}; int bump(struct P p){ p.x=p.x+100; return p.x; } "
     "int main(){ struct P s; s.x=7; int r=bump(s); return s.x*10+r; }", None, None),
    ("struct 返回 sret",
     "struct P{int x;int y;}; struct P mk(int a,int b){ struct P p; p.x=a; p.y=b; return p; } "
     "int main(){ struct P s=mk(3,4); return s.x*10+s.y; }", 34, None),
    ("参数+返回组合",
     "struct P{int x;int y;}; "
     "struct P add(struct P a,struct P b){ struct P r; r.x=a.x+b.x; r.y=a.y+b.y; return r; } "
     "int main(){ struct P p; p.x=1; p.y=2; struct P q; q.x=10; q.y=20; "
     "struct P s=add(p,q); return s.x*100+s.y; }", 1122 & 0xFF, None),
    ("含 char 整块拷贝",
     "struct P{int x;char c;int y;}; struct P mk(int a){ struct P p; p.x=a; p.c=65; p.y=a*2; return p; } "
     "int main(){ struct P s=mk(5); return s.x+s.y+s.c; }", 80, None),
    ("f().x 链式读",
     "struct P{int x;int y;}; struct P mk(){ struct P p; p.x=12; p.y=34; return p; } "
     "int main(){ return mk().x; }", 12, None),
    ("返回再传参",
     "struct P{int x;}; struct P mk(int a){ struct P p; p.x=a; return p; } "
     "int twice(struct P p){ return p.x*2; } int main(){ return twice(mk(21)); }", 42, None),

    # ---------------- T2 >8 参数 / 变参 ----------------
    ("9参数求和",
     "int f(int a,int b,int c,int d,int e,int f,int g,int h,int i)"
     "{return a+b+c+d+e+f+g+h+i;} int main(){return f(1,2,3,4,5,6,7,8,9);}", 45, None),
    ("10参数混合",
     "int f(int a,int b,int c,int d,int e,int f,int g,int h,int i,int j)"
     "{return a*100+j*10+i;} int main(){return f(1,2,3,4,5,6,7,8,9,10);}", 209, None),
    ("12参数求和",
     "int f(int a,int b,int c,int d,int e,int f,int g,int h,int i,int j,int k,int l)"
     "{return a+b+c+d+e+f+g+h+i+j+k+l;} int main(){return f(1,2,3,4,5,6,7,8,9,10,11,12);}", 78, None),
    ("8参数仍走寄存器",
     "int f(int a,int b,int c,int d,int e,int f,int g,int h)"
     "{return a+b+c+d+e+f+g+h;} int main(){return f(1,2,3,4,5,6,7,8);}", 36, None),
    ("sret+9参数",
     "struct P{int x;int y;}; struct P mk(int a,int b,int c,int d,int e,int f,int g,int h,int i)"
     "{struct P p;p.x=i;p.y=a+h;return p;} "
     "int main(){struct P s=mk(1,2,3,4,5,6,7,8,9);return s.x*10+s.y;}", 99, None),
    ("struct按值+9参数",
     "struct P{int x;}; int add(struct P p,int a,int b,int c,int d,int e,int f,int g,int h)"
     "{return p.x+a+b+c+d+e+f+g+h;} "
     "int main(){struct P s;s.x=100;return add(s,1,2,3,4,5,6,7,8);}", 136, None),
    ("变参10个",
     "#include <stdarg.h>\n"
     "int sum(int n,...){va_list ap;va_start(ap,n);int s=0;int i=0;"
     "while(i<n){s=s+va_arg(ap,int);i=i+1;}va_end(ap);return s;} "
     "int main(){return sum(10,1,2,3,4,5,6,7,8,9,10);}", 55, None),
    ("printf 9参数",
     'int main(){return printf("%d%d%d%d%d%d%d%d%d",1,2,3,4,5,6,7,8,9);}',
     9, "123456789"),

    # ---------------- T3 45-trit 字面量（字语义） ----------------
    ("3^45-1 即 -1",
     "int main(){ long x=2954312706550833698642; return (int)(x/1000000000000000000000); }",
     0, None),
    ("3^45-1 相等",
     "int main(){ long x=2954312706550833698642; "
     "return x==2954312706550833698642; }", 1, None),
    ("3^45-1 大于有符号上限",
     "int main(){ long x=2954312706550833698642; "
     "return x>1477156353275416849321; }", 0, None),
    ("有符号上限 +1 回绕",
     "int main(){ long x=1477156353275416849321; return (int)((x+1)/1000000000000000000000); }",
     None, None),
    ("3^45-1 常量折叠 +1",
     "int main(){ return (int)((2954312706550833698642+1)==0); }", 1, None),
    ("有符号上限除 1e21 再乘 2",
     "int main(){ long x=1477156353275416849321; return (int)((x/1000000000000000000000)*2); }",
     2, None),
    ("3^45-1 除 3 为 0",
     "int main(){ long x=2954312706550833698642; return (int)(x/3); }", 0, None),
    ("3^45-1 模 3 为 -1",
     "int main(){ long x=2954312706550833698642; return (int)(x%3); }", 255, None),
    ("大字面量十六进制",
     "int main(){ long x=0xa0275329fd09495752; return (int)(x==2954312706550833698642); }",
     1, None),
    ("全局无符号大字面量",
     "unsigned long g=2954312706550833698642; int main(){return (int)(g/1000000000000000000000);}",
     2, None),
    ("static 有符号大字面量",
     "static long g=2954312706550833698642; int main(){return (int)(g%3);}",
     255, None),
    ("switch case 大字面量必须拒绝",
     "int main(){ long x=2954312706550833698642; "
     "switch(x){case 2954312706550833698642: return 7;} return 3; }", "REJECT", None),
    ("位域必须拒绝",
     "struct S{int a:3;int b:5;}; int main(){struct S s;s.a=1;s.b=2;return s.a+s.b;}",
     "REJECT", None),
    ("_BitInt 必须拒绝",
     "int main(){ _BitInt(16) x=300; return (int)x; }", "REJECT", None),
    ("超域字面量必须拒绝",
     "int main(){ long x=2954312706550833698643; return (int)x; }", "REJECT", None),
]


def build_cc_libs(out):
    libs = {}
    for name, src in (("libc", "cc/trirv_libc.c"),
                      ("musl", "cc/trirv_musl.c"),
                      ("rt", "cpp/c/port/tri_port_rt.c")):
        dst = os.path.join(out, name + ".trvo")
        r = run([CC, src, os.path.relpath(dst, ROOT),
                 "-I", "cpp/c/port"], timeout=120)
        if r.returncode != 0:
            return None, f"[{name}] {(r.stdout + r.stderr).strip()[-160:]}"
        libs[name] = os.path.relpath(dst, ROOT)
    return libs, None


def compile_run_tcc(src, tag):
    csrc = os.path.join(OUT, tag + ".c")
    trv = os.path.join(OUT, tag + ".tcc.trv")
    with open(csrc, "w") as fp:
        fp.write(src + "\n")
    if os.path.exists(trv):
        os.remove(trv)
    r = run([TCC] + CFLAGS + [os.path.relpath(csrc, ROOT)] + LIBS
            + ["-o", os.path.relpath(trv, ROOT)], timeout=180)
    if r.returncode != 0:
        return None, None, (r.stdout + r.stderr).strip()[-240:]
    g = run([VM, os.path.relpath(trv, ROOT)], timeout=120)
    out = "\n".join(ln for ln in (g.stdout or "").splitlines()
                    if not ln.startswith("[TriRV"))
    return g.returncode, out, None


def compile_run_cc(src, tag, libs):
    csrc = os.path.join(OUT, tag + ".c")
    trv = os.path.join(OUT, tag + ".cc.trv")
    if os.path.exists(trv):
        os.remove(trv)
    r = run([CC, os.path.relpath(csrc, ROOT), os.path.relpath(trv, ROOT),
             "-l", libs["libc"], "-l", libs["musl"], "-l", libs["rt"],
             "-I", "cpp/c/port"], timeout=180)
    if r.returncode != 0:
        return None, None, (r.stdout + r.stderr).strip()[-240:]
    g = run([VM, os.path.relpath(trv, ROOT)], timeout=120)
    out = "\n".join(ln for ln in (g.stdout or "").splitlines()
                    if not ln.startswith("[TriRV"))
    return g.returncode, out, None


def main():
    os.makedirs(OUT, exist_ok=True)
    ok, why = tcc_fresh()
    print(f"  · tri-tcc：{why}")
    if not ok:
        print(f"  FAIL [tri-tcc] {why}")
        return 1
    libs, err = build_cc_libs(OUT)
    if err:
        print(f"  FAIL [cc-libs] {err}")
        return 1

    bad = 0
    for idx, (name, src, want_ret, want_out) in enumerate(CASES):
        tag = f"c{idx:02d}"
        tr, tout, terr = compile_run_tcc(src, tag)
        cr, cout, cerr = compile_run_cc(src, tag, libs)
        good = True
        detail = ""
        if want_ret == "REJECT":
            if terr is None:
                good, detail = False, f"tri-tcc 接受（ret={tr}）"
            elif cr is not None:
                good, detail = False, "trirv_cc 未拒绝（参考实现口径异常）"
        else:
            if terr is not None:
                good, detail = False, f"tri-tcc 编译失败: {terr}"
            elif cerr is not None:
                good, detail = False, f"trirv_cc 编译失败: {cerr}"
            elif tr != cr or tout != cout:
                good, detail = False, f"tcc=({tr},{tout!r}) cc=({cr},{cout!r})"
            elif want_ret is not None and tr != want_ret:
                good, detail = False, f"ret={tr} 期望 {want_ret}"
            elif want_out is not None and tout != want_out:
                good, detail = False, f"out={tout!r} 期望 {want_out!r}"
        print(f"  [{'PASS' if good else 'FAIL'}] {name}" + (f" — {detail}" if detail else ""))
        bad += 0 if good else 1
    print(f"tri-tcc ABI 契约：{len(CASES)-bad} PASS / {bad} FAIL / {len(CASES)} 用例")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
