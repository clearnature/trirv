#!/usr/bin/env python3
"""B1.1 `_BinInt(N)` 编译器降级契约（tri-tcc）。

`_BinInt(N)`（N=8/16/32/64）以 45-trit 字承载二进制 raw；`+ - * & | ^
~ << >>` 与比较在代码生成期降级到 `cc/trirv_bin.c` 的 `__bin_*`。
本套件只测编译器接线（B1.0 已单测运行时算法）。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIB = os.path.join(ROOT, "cc", "trirv_bin.c")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

CASES = [
    ("add32", "int main(void){ _BinInt(32) a=0xF0000000u,b=0x0F000000u;"
              " _BinInt(32) c=a+b; return c==0xFF000000u?7:1; }", 7),
    ("sub32", "int main(void){ _BinInt(32) a=1u,b=2u;"
              " return (a-b)==0xFFFFFFFFu?7:1; }", 7),
    ("mul32", "int main(void){ _BinInt(32) a=0x00010001u,b=0x00010001u;"
              " return (a*b)==0x00020001u?9:1; }", 9),
    ("and8", "int main(void){ _BinInt(8) a=0xF0u,b=0x3Cu;"
             " return (a&b)==0x30u?4:1; }", 4),
    ("or8", "int main(void){ _BinInt(8) a=0xF0u,b=0x0Fu;"
            " return (a|b)==0xFFu?5:1; }", 5),
    ("xor8", "int main(void){ _BinInt(8) a=0xFFu,b=0x0Fu;"
             " return (a^b)==0xF0u?6:1; }", 6),
    ("not8", "int main(void){ _BinInt(8) a=0x0Fu;"
             " return (~a)==0xF0u?3:1; }", 3),
    ("shl16", "int main(void){ unsigned _BinInt(16) a=1u; a=a<<15;"
              " return (a>>15); }", 1),
    ("sar16", "int main(void){ _BinInt(16) a=0x8000u;"
              " return a>>15; }", 255),
    ("ushr32", "int main(void){ unsigned _BinInt(32) a=0x80000000u;"
               " return a>>31; }", 1),
    ("cmp_signed", "int main(void){ _BinInt(16) a=0x8000u;"
                   " return (a<0)?5:1; }", 5),
    ("cmp_unsigned", "int main(void){ unsigned _BinInt(16) a=0x8000u;"
                     " return (a<0)?1:6; }", 6),
    ("le", "int main(void){ _BinInt(16) a=5u,b=5u;"
           " return (a<=b)?6:1; }", 6),
    ("ne", "int main(void){ _BinInt(16) a=5u,b=6u;"
           " return (a!=b)?8:1; }", 8),
    ("wide64", "int main(void){ _BinInt(64) a=0xFFFFFFFFFFFFFFFFu;"
               " _BinInt(64) b=3u; return ((a*b)==0xFFFFFFFFFFFFFFFDu)?9:1; }", 9),
    ("div_u32", "int main(void){ _BinInt(32) a=100u,b=7u;"
                " return (a/b==14u && a%b==2u)?7:1; }", 7),
    ("div_s32", "int main(void){ _BinInt(32) a=0-100,b=7;"
                " return (a/b==0-14 && a%b==0-2)?7:1; }", 7),
    ("div_s32_neg", "int main(void){ _BinInt(32) a=100,b=0-7;"
                    " return (a/b==0-14 && a%b==2)?7:1; }", 7),
    ("div_u64", "int main(void){ unsigned _BinInt(64) a=0xFFFFFFFFFFFFFFFFu;"
                " a=a/3u; return (a==0x5555555555555555u)?7:1; }", 7),
    ("mod_u64", "int main(void){ unsigned _BinInt(64) a=0xFFFFFFFFFFFFFFFFu;"
                " return (a%3u==0)?7:1; }", 7),
    ("mixed_width", "int main(void){ unsigned long long a=14; int b=1;"
                    " return (a+b==15 && a>b)?7:1; }", 7),
    ("neg_const", "int main(void){ int i=3; i=i+(-1); return i==2?7:1; }", 7),
    ("dec_loop", "int main(void){ int i,c=0; for(i=3;i>=0;i--) c++;"
                 " return c==4?7:1; }", 7),
    ("struct_field", "struct S{int a; int b;};"
                     "int main(void){ struct S s; s.a=255; s.b=7;"
                     " return s.a+s.b==262?7:1; }", 7),
    ("struct_call", "struct S{int a; int b;}; int f(int x){return x;}"
                    "int main(void){ struct S s; s.a=255; s.b=7;"
                    " int z=f(1); return (s.a+s.b==262 && z==1)?7:1; }", 7),
    ("neg_literal", "int main(void){ int i=-1; i++;"
                    " return (i==0 && (0-1)==-1)?7:1; }", 7),
    ("ternary_neg", "int f(int x){ return x<5?-1:1; }"
                    "int main(void){ return (f(3)==-1 && f(9)==1)?7:1; }", 7),
    ("noncomm_order", "int main(void){ int a=5,b=3;"
                      " return (a-b==2 && (0-a)==-5)?7:1; }", 7),
    ("ptr_neg_index", "int main(void){ int a[4]; a[0]=10; a[1]=20;"
                      " a[2]=30; a[3]=40; int *p=a+3; int n=-2;"
                      " return p[n]; }", 20),
    ("while_inc", "int main(void){ int i=0; while(i<3) i++;"
                  " return i==3?7:1; }", 7),
    ("switch_neg", "int main(void){ int x=-1; switch(x){"
                   " case -1: return 7; case 0: return 1; }"
                   " return 2; }", 7),
]


def main():
    d = _bootstrap.run_dir()
    bad = 0
    for tag, src, want in CASES:
        cf = os.path.join(d, tag + ".c")
        trv = os.path.join(d, tag + ".trv")
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        c = subprocess.run([TCC] + CFLAGS + [
            os.path.relpath(cf, ROOT), os.path.relpath(LIB, ROOT),
            "-o", os.path.relpath(trv, ROOT)],
            capture_output=True, text=True, cwd=ROOT, timeout=300)
        got = None
        if c.returncode == 0:
            got = subprocess.run([VM, trv], capture_output=True).returncode
        ok = got == want
        if not ok:
            bad += 1
            print("    " + c.stderr.strip()[:160])
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want={want}")
    print(f"_BinInt 契约：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
