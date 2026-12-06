#!/usr/bin/env python3
"""trirv_cc 静态初值常量折叠契约（第一批 1.4，2026-12-04）。

文件作用域对象与 static 局部对象的初值必须是常量表达式。2026-12-04 前
trirv_cc 只认三种形态（整数字面量 / 取负字面量 / 取全局地址与数组名），
`int *p=&g;` `T *p=(T*)0;` `2+3` `(char*)"s"` `&a[2]` 一律报"必须是编译期
常量"（40 例基本形态仅 13 例可编译，tri-tcc 40/40）。现在按运行期指令同一
口径折叠（s_static），并要求非法初值仍然诚实拒绝。

值口径：三值本征方言——`1<<3` 是 ×3^3=27，`& | ^` 是逐 trit min/max/(a+b) mod 3，
两例的期望值与 tri-tcc 一致、与二进制 C 不同（目标模型差异，非 bug）。

函数地址作静态初值（M2-3a B4，2026-12-07）：此前没有这条通道、只能拒（本套件当时把它列在 REJECTS 里）；
现在记重定位、汇编后按标签地址回填，按值工作。完整的覆盖面在 tests/trirv_cc_fn_addr_static.py，
这里留两项防回退。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

# (标签, 源码, 期望退出码)
CASES = [
    ("num", "int x=5;\nint main(void){return x;}", 5),
    ("neg", "int x=-5;\nint main(void){return x+20;}", 15),
    ("arith", "int x=2+3*4;\nint main(void){return x;}", 14),
    ("paren", "int x=(2+3)*4;\nint main(void){return x;}", 20),
    ("shift_dialect", "int x=1<<3;\nint main(void){return x;}", 27),
    ("bitop_dialect", "int x=(7&3)|(8^1);\nint main(void){return x;}", 6),
    ("cmp", "int x=3<4;\nint y=3==4;\nint main(void){return x*10+y;}", 10),
    ("cmp_all", "int a=(5>=5)+(5<=4)+(5>4)+(5!=5)+(4<5);\nint main(void){return a;}", 3),
    ("sizeof", "int x=sizeof(int);\nint main(void){return x==sizeof(int);}", 1),
    ("sizeof_expr", "int a[3];\nint n=sizeof a;\nint main(void){return n==sizeof a;}", 1),
    ("ternary", "int x=1?2:3;\nint main(void){return x;}", 2),
    ("unary", "int x=~0;\nint y=!0;\nint main(void){return (x+1)*10+y;}", 1),
    ("neg_expr", "int x=-(3+4);\nint main(void){return x+20;}", 13),
    ("div", "int x=7/2;\nint main(void){return x;}", 3),
    ("rem_neg", "int x=-7%3;\nint main(void){return x+10;}", 9),
    ("logic", "int x=(2&&0)+(0||3)+(3&&2);\nint main(void){return x;}", 2),
    ("cast_ptr0", "int *p=(int*)0;\nint main(void){return p==0;}", 1),
    ("cast_int", "int x=(int)5;\nchar c=(char)65;\nint main(void){return x+(c==65);}", 6),
    ("cast_narrow", "char c=(char)300;\nint main(void){return c;}", 57),
    ("addr_global", "int g;\nint *p=&g;\nint main(void){return p==&g;}", 1),
    ("cast_addr", "int g;\nchar *p=(char*)&g;\nint main(void){return p==(char*)&g;}", 1),
    ("addr_index", "int a[4];\nint *p=&a[2];\nint main(void){return p==&a[2];}", 1),
    ("addr_member", "struct S{int a;int b;}; struct S s;\nint *p=&s.b;\nint main(void){return p==&s.b;}", 1),
    ("addr_index2d", "int m[2][3];\nint *p=&m[1][2];\nint main(void){return p==&m[1][2];}", 1),
    ("arr_name", "int a[4];\nint *p=a;\nint main(void){return p==a;}", 1),
    ("str_ptr", "char *m=\"hi\";\nint main(void){return m[1];}", 105),
    ("cast_str", "char *m=(char*)\"hi\";\nint main(void){return m[0];}", 104),
    ("str_arr", "char *n[]={\"ab\",\"cd\"};\nint main(void){return n[1][0];}", 99),
    ("ptr_arr", "int g,h;\nint *q[]={&g,&h};\nint main(void){return q[1]==&h;}", 1),
    ("struct_ptr", "int g;\nstruct S{int a;int *p;};\nstruct S s={7,&g};\n"
                   "int main(void){return s.a+(s.p==&g);}", 8),
    ("arr2d", "int m[2][2]={{1,2},{3,4}};\nint main(void){return m[1][0];}", 3),
    ("str_arr_c", "char b[]=\"abc\";\nint main(void){return b[2];}", 99),
    ("partial", "int a[4]={1,2};\nint main(void){return a[0]+a[1]+a[2]+a[3];}", 3),
    ("static_local", "int f(void){ static int c=3; return c; }\nint main(void){return f();}", 3),
    ("static_local_addr", "int g;\nint f(void){ static int *p=&g; return p==&g; }\nint main(void){return f();}", 1),
    ("enum_const", "enum E{A=2,B};\nint x=B;\nint main(void){return x;}", 3),
    ("off_addr", "int a[4];\nint *p=a+1;\nint main(void){return p==a+1;}", 1),
    ("cast_off", "char b[8];\nchar *p=(char*)b+4;\nint main(void){return p==b+4;}", 1),
    ("off_member", "struct S{int a;int b;}; struct S s;\nint *p=&s.a+1;\nint main(void){return p==&s.b;}", 1),
    ("char_arr_num", "char d[3]={1,2,3};\nint main(void){return d[1];}", 2),
    ("struct_nested", "struct A{int x;int y;}; struct B{struct A a; int z;};\n"
                      "struct B b={{1,2},3};\nint main(void){return b.a.y+b.z;}", 5),
    ("long_num", "long x=12345678901L;\nint main(void){return (int)(x%100);}", 1),
    ("const_global", "const int c=9;\nint *p=(int*)&c;\nint main(void){return c;}", 9),
    ("fnptr_zero", "int f(void){return 4;}\nint (*pf)(void) = 0;\n"
                   "int main(void){ if(pf) return 1; pf = f; return pf(); }", 4),
    # M2-3a B4：函数地址作静态初值。这两项此前列在 REJECTS 里（当时没有这条通道，只能拒）；
    # 现在按值工作：经 typedef 的函数指针、&f、强转成整数（本 ABI 指针与 long 同为 9 tryte）。
    ("fn_addr_typedef", "int f(void){return 4;}\ntypedef int (*fn_t)(void);\nfn_t g=f;\n"
                        "int main(void){return g();}", 4),
    ("fn_addr_as_integer", "int f(void){return 4;}\nint k(void){return 9;}\nlong g=(long)&f;\n"
                           "long h=(long)f;\nlong m=(long)k;\n"
                           "int main(void){return (g==h) + (g!=m) + (g!=0)*2 + (m!=0)*4;}", 8),
]

# (标签, 源码, 报错必须包含的关键字)——非法/未支持初值必须非零退出且不留产物
REJECTS = [
    ("div_zero", "int x=1/0;\nint main(void){return x;}", "除数为零"),
    ("mod_zero", "int x=1%0;\nint main(void){return x;}", "除数为零"),
    ("read_nonconst", "int a=1;\nint b=a;\nint main(void){return b;}", "非常量"),
    ("neg_shift", "int x=1<<-1;\nint main(void){return x;}", "移位量为负"),
    ("shift_overflow", "long x=3<<44;\nint main(void){return (int)x;}", "超出 45-trit"),
    ("static_to_auto", "int f(void){ int x=1; static int *p=&x; return p!=0; }\n"
                       "int main(void){return f();}", "编译期常量"),
    ("unknown_symbol", "extern_undefined int *p=&no_such;\nint main(void){return 0;}", ""),
]


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = 0
    for i, (tag, src, want) in enumerate(CASES):
        cf = os.path.join(d, "si_%d.c" % i)
        trv = cf[:-2] + ".trv"
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        if os.path.exists(trv):
            os.remove(trv)
        r = subprocess.run([cc, cf, trv], cwd=ROOT, capture_output=True, text=True, timeout=180)
        got = None
        if r.returncode == 0:
            v = subprocess.run([VM, trv], cwd=ROOT, capture_output=True, text=True, timeout=120)
            for tok in (v.stdout + v.stderr).split():
                if tok.startswith("exit="):
                    got = int(tok[5:]) & 0xff
        good = got == want
        ok += good
        bad += not good
        if not good:
            print("FAIL %s：rc=%d exit=%r 期望 %d %s"
                  % (tag, r.returncode, got, want, (r.stdout + r.stderr).strip()[:140]))
    for i, (tag, src, needle) in enumerate(REJECTS):
        cf = os.path.join(d, "sj_%d.c" % i)
        trv = cf[:-2] + ".trv"
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        if os.path.exists(trv):
            os.remove(trv)
        r = subprocess.run([cc, cf, trv], cwd=ROOT, capture_output=True, text=True, timeout=180)
        msg = r.stdout + r.stderr
        good = r.returncode != 0 and needle in msg and not os.path.exists(trv)
        ok += good
        bad += not good
        if not good:
            print("FAIL reject %s：rc=%d needle=%r msg=%s" % (tag, r.returncode, needle, msg.strip()[:140]))
    print("trirv_cc 静态初值常量折叠契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
