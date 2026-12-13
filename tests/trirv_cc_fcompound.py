#!/usr/bin/env python3
"""B4-d 契约锁：浮点复合赋值 += -= *= /= 与 ++/--（展开 a = a op b）。

前置 docs/B4-FCMP-PREFLIGHT.md §3 B4-d 行 + ADR-56 B4-c 段；用户 2026-12-12 裁决的三道关
（红锁判据对齐 → 编译跑锁 → 回归 fast 提交）。

开工验真：
  - 解析层把 `a += b` 展开为 N_ASSIGN{l=a, r=Bin('+', a, b)}，l 与 Bin 的左操作数是同一个节点
    （parse_assign 的复合赋值表）——所以复合赋值的 F 路径 = B4-a 的 eval_bin 浮点算术
    + B4-0 的 eval_store 通用路径整浮转换。本笔的工作是「让 fsem 放行 + 逐形态端到端证明展开无静默错编」。
  - 非平凡左值（*p / v[d] / s.m）的复合赋值走「地址只求一次」路径（eval_store 开头把地址落进帧槽、
    两侧左值换成 *槽）——右值的副作用只执行一次，端到端用计数器证明。
  - ++/-- 的整数路径是 inc_step_add（ADDI/ADD，步长 = 元素大小）；浮点变量的步长是 TF45 raw(1.0)
    （非 0！整数 +1 是错编），必须走 FADD/FSUB 借 freg 搬运。postfix 返回旧值、prefix 返回新值。
  - eval_store 变量快路径里的三条整数捷径（x ± 小常量 → ADDI / x * 小常量 → 加法链 / x = x ± y）
    只对「左右都不是浮点标量」成立：左值是浮点时 a+=b 命中 ADDI 会拿整数加 raw（实测 a=-3+=2 得 0）；
    右操作数是浮点时 i=i+a 做成整数加 raw（HEAD 5da4258 实测 i=5 得 4+raw(1.0)）。
  - 全局 / static 局部变量的 ++/-- 不能走局部寄存器路径；后缀返回的旧值寄存器仍占池位
    （TDN 回到进入时的基址 +1，不能清零）。
  - 浮点 → _Bool 的转换只有赋值通用路径一处：_Bool 局部变量恒走帧槽（collect_decls 的 spilled
    判据），变量快路径的 tg&&!tg->spilled 见不到 _Bool 左值。2026-12-13 变异自证量到：在字面量
    快路径加 emit_ftruth 的变异体与工作树产物逐字节相同（那一处不可达，已删）。
  - -0.0 的符号传播：TF45 的 ±0 在 + - * / 下与 IEEE 一致（开工探针 11 例实测），
    `a += -0.0` 涉及符号，须有显式用例。观察符号用「不加 (int) 的比较直接打印」。
  - 复合赋值的放行不能只看运算符：C 6.5.16.2 要求两操作数都是算术类型（或左值是指针、右值是整数）。
    首版 GREEN 只按 += -= *= /= 放行，XPASS 扫掠（2026-12-13，锁外 45 个形态对拍宿主）量到
    指针 / 数组 / 字符串 / 聚合体 / 函数指针作某一侧配浮点的 10 个形态从「基线拒绝」变成
    「编译通过并静默算成垃圾值」。fsem 复合赋值分支加 type_is_arith_scalar ×2，R04–R13 入永久拒绝。

不在本笔（开工探针量到、已登记，独立批修）：
  - DEF-FLOAT-STATIC-INIT-01：负浮点字面量（double g=-3.0 得 0）、折叠表达式（g=1.0-4.0 得垃圾）、
    -0.0（符号丢）作全局 / static / 聚合体的静态初值时编码错——静态路径还在用整数取负 raw、
    拿 raw 做整数折叠。所以本锁里全局 / static 的初值只用正字面量，负值在运行期赋。
  - DEF-FCMP-TYPE-01：浮点比较 / && 的结果节点被 expr_type_adt 算成操作数类型，
    存进整型变量或强转时被当 TF45 raw 再转一次（int r=(a==b) 得 0）。所以本锁的观察一律不把
    比较结果存进整型变量、不加 (int)。
  - DEF-FNEG-CONTEXT-01：x = -a、b + (-a)、return -a 被错拒，诊断误写成 double -> double
    （声明 double x=-a、(-a)<b、return (int)-a 是对的；fsem 逐形态放行，独立批）。

裁判：printf 捕获 VM stdout 全文，期望值宿主 gcc 现跑。宿主是二进制 double、TF45 是三进制，
  1.5 / 2.5 / 0.5 这类值在三进制下是循环小数——读数只用三元表示下稳定的量（整数，或 n+0.5 这类
  离截断边界足够远的值；乘 10 的读数先加 0.5），否则 (int) 会落在边界上随舍入方向翻转
  （实测 a=1.5+(-2.0) 即 -0.5，宿主 -5、TF45 -4，那是表示差异不是编译器缺陷）。
  对抗值含负值（1.0-4.0 与负字面量）、
  异指数（1e-10 / 1e10）、-0.0、混合 int、整型左值 × 浮点右值。tri-tcc 列按 ADR-17 登记豁免。
永久拒绝：% / %= / ~ 对浮点是 C 约束违规，不转正。--red 变异真红（变异体编译失败记未命中）。
TRV_CC_BIN 可覆盖被测编译器（红自证用）。
"""
import os
import re
import subprocess
import sys
import zlib

import _bootstrap  # noqa: F401

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc, ensure_trvo  # noqa: E402

CCSRC = os.environ.get("TRV_CC_SRC") or os.path.join(R, "cc/trirv_cc.c")   # TRV_CC_SRC：红自证时指向旧源码
GUARD = os.path.join(R, "tests/trirv_cc_float_guard.py")
VM = os.path.join(R, "vm/bin/trirv_vm")

PASS = FAIL = 0


def emit(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-62s %s" % (name, detail))


def fn_block(text, signature):
    i = text.find(signature)
    if i < 0:
        return ""                           # 签名不在（旧源码上红自证时就是这种情形）
    while i >= 0:
        j = text.find("{", i)
        k = text.find(";", i)
        if j < 0:
            return ""
        if k >= 0 and k < j:
            i = text.find(signature, i + len(signature))
            continue
        break
    depth = 0
    for p in range(j, len(text)):
        if text[p] == "{":
            depth += 1
        elif text[p] == "}":
            depth -= 1
            if depth == 0:
                return text[i:p + 1]
    return ""


LIBS = None


def guest_src(pre, body, post):
    return pre + "int main(void){ " + body + " return 0; }\n" + post


def compile_guest(cc, src, d, tag):
    """返回 (status, 输出, 诊断)。status ∈ ok / reject / crash / noout。
    编译器自身崩溃（信号或 128 以上退出）不算拒绝——拒绝必须是带诊断的正常出错。"""
    cf = os.path.join(d, tag + ".c")
    trv = os.path.join(d, tag + ".trv")
    if os.path.exists(trv):
        os.remove(trv)                        # 不留上一次的产物
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([cc, "-I", "cpp/c/port"] + LIBS + [cf, trv], cwd=R,
                       capture_output=True, text=True, timeout=120)
    msg = (c.stderr or c.stdout or "").strip()
    if c.returncode < 0 or c.returncode >= 128:
        return "crash", "", msg
    if c.returncode or not os.path.exists(trv):
        return "reject", "", msg
    v = subprocess.run([VM, trv], cwd=R, capture_output=True, text=True, timeout=60)
    return "ok", "\n".join(v.stdout.strip().split("\n")), (v.stderr or "").strip()[-120:]


def host_expect(case):
    src = guest_src(case[1], case[2], case[3])
    cf = os.path.join(R, "tmp", "b4d_host_%06d.c" % (zlib.crc32(src.encode()) & 0xFFFFFF))
    with open(cf, "w") as f:
        f.write("int printf(const char*, ...);\n" + src)
    exe = cf + ".bin"
    r0 = subprocess.run(["gcc", "-O0", "-w", "-o", exe, cf], capture_output=True, text=True, timeout=120)
    if r0.returncode:
        raise SystemExit("host compile failed: %s\n%s" % (case[2][:60], r0.stderr[-300:]))
    r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
    return "\n".join(r.stdout.strip().split("\n"))


# (标题, 文件作用域前置, main 体, 其后函数定义)
CASES = [
    # ---- A. 四则 × 负值 / 异指数 / -0.0 / 混合 int ----
    ("A00 a+=b 负值", "", "double a=1.0-4.0,b=2.0; a+=b; printf(\"%d\\n\",(int)a);", ""),
    ("A01 a-=2.0 负值", "", "double a=1.0-4.0; a-=2.0; printf(\"%d\\n\",(int)a);", ""),
    ("A02 a*=b 负值", "", "double a=1.0-4.0,b=2.0; a*=b; printf(\"%d\\n\",(int)a);", ""),
    ("A03 a/=b 负值（向零截断）", "", "double a=1.0-4.0,b=2.0; a/=b; printf(\"%d\\n\",(int)a);", ""),
    ("A04 异指数小数被吸收", "", "double a=1e-10; a+=1.0; printf(\"%d\\n\",(int)a);", ""),
    ("A05 大数附近的小增量", "", "double a=-1000000000.0; a+=1.0; printf(\"%d\\n\",(int)(a/1000000000));", ""),
    ("A06 -0.0 += 1.0", "", "double a=-0.0; a+=1.0; printf(\"%d\\n\",(int)a);", ""),
    ("A07 -0.0 -= 1.0", "", "double a=-0.0; a-=1.0; printf(\"%d\\n\",(int)(a*1000));", ""),
    ("A08 右值负值 a*=-3.0", "", "double a=3.0; a*=1.0-4.0; printf(\"%d\\n\",(int)a);", ""),
    ("A09 右值表达式 a/=(-3.0)/3.0", "", "double a=3.0; a/=(1.0-4.0)/3.0; printf(\"%d\\n\",(int)a);", ""),
    ("A10 混合 int 右值 a*=i", "", "double a=1.0-4.0; int i=2; a*=i; printf(\"%d\\n\",(int)a);", ""),
    ("A11 混合 int 右值 a/=i（2.5 读数加半个单位避开截断边界）", "",
     "double a=5.0; int i=2; a/=i; printf(\"%d\\n\",(int)(a*10+0.5));", ""),
    ("A12 负字面量右值 a+=-2.0", "", "double a=1.0-4.0; a+=-2.0; printf(\"%d\\n\",(int)a);", ""),
    ("A13 异指数右值 a*=1e-10", "", "double a=5.0; a*=1e-10; printf(\"%d\\n\", a > 1e-11);", ""),
    ("A14 异指数右值 a/=1e10", "", "double a=5.0; a/=1e10; printf(\"%d\\n\", a < 1e-9);", ""),
    ("A15 整数字面量右值 a+=2", "", "double a=6.5; a+=2; printf(\"%d\\n\",(int)a);", ""),
    ("A16 整数字面量右值 a-=1", "", "double a=6.5; a-=1; printf(\"%d\\n\",(int)a);", ""),
    ("A17 除以负值 a/=-3.0", "", "double a=2.0; a/=(1.0-4.0); printf(\"%d\\n\",(int)(a*1000));", ""),
    # ---- B. a op= b 与 a = a op b 逐值一致 ----
    ("B00 四则复合赋值 = 展开式", "",
     "double a=1.0-4.0,b=1.5,x,y; x=a; y=a; x+=b; y=y+b; printf(\"%d\\n\", x == y);"
     " x=a; y=a; x-=b; y=y-b; printf(\"%d\\n\", x == y);"
     " x=a; y=a; x*=b; y=y*b; printf(\"%d\\n\", x == y);"
     " x=a; y=a; x/=b; y=y/b; printf(\"%d\\n\", x == y);", ""),
    ("B01 混合 int 的复合赋值 = 展开式", "",
     "double a=1.5,x,y; int i=3; x=a; y=a; x*=i; y=y*i; printf(\"%d\\n\", x == y);", ""),
    # ---- C. 非平凡左值（地址只求一次路径） ----
    ("C00 v[0]+=2.0", "", "double v[3]; v[0]=1.0-4.0; v[0]+=2.0; printf(\"%d\\n\",(int)v[0]);", ""),
    ("C01 v[1]*=-3.0", "", "double v[3]; v[1]=6.0; v[1]*=1.0-4.0; printf(\"%d\\n\",(int)v[1]);", ""),
    ("C02 *p-=1.0", "", "double v[2]={0.0,0.0}; double *p=v; v[0]=1.0-4.0; *p-=1.0; printf(\"%d\\n\",(int)v[0]);", ""),
    ("C03 成员 s.v/=2.0", "struct S{ double v; int t; };\n",
     "struct S s; s.v=3.0; s.t=7; s.v/=2.0; printf(\"%d\\n\",(int)(s.v*10+0.5)*100+s.t);", ""),
    # ---- D. 副作用只执行一次 / 累加 ----
    ("D00 右值函数只调一次 + 累加三次", "int k=0;\ndouble f(void){ k++; return 1.0; }\n",
     "double a=1.0; a+=f(); a+=f(); a+=1.0; a+=1.0; a+=1.0; printf(\"%d\\n\", k*10+(int)a);", ""),
    ("D01 下标副作用只一次 v[i++]+=5.0", "",
     "int i=0; double v[3]; v[0]=1.0; v[i++]+=5.0; printf(\"%d\\n\", i*10+(int)v[0]);", ""),
    ("D02 地址函数只调一次 *getp()+=2.0", "int c=0;\ndouble g=1.0;\ndouble *getp(void){ c++; return &g; }\n",
     "*getp()+=2.0; printf(\"%d\\n\", c*10+(int)g);", ""),
    # ---- E. ++/--：postfix 旧值 / prefix 新值；负值与 -0.0 ----
    ("E00 b=a++", "", "double a=1.0-4.0; double b=a++; printf(\"%d\\n\",(int)(b*10+a));", ""),
    ("E01 b=a--", "", "double a=1.0-4.0; double b=a--; printf(\"%d\\n\",(int)(b*10+a));", ""),
    ("E02 b=++a", "", "double a=1.0-4.0; double b=++a; printf(\"%d\\n\",(int)(b*10+a));", ""),
    ("E03 b=--a", "", "double a=1.0-4.0; double b=--a; printf(\"%d\\n\",(int)(b*10+a));", ""),
    ("E04 b=a++（a=-0.0）", "", "double a=-0.0; double b=a++; printf(\"%d\\n\",(int)(b*1000+a));", ""),
    ("E05 异指数 a++", "", "double a=1e-10; a++; printf(\"%d\\n\",(int)a);", ""),
    ("E06 连增三次", "", "double a=1.0-4.0; a++; a++; a++; printf(\"%d\\n\",(int)a);", ""),
    ("E07 数组元素 v[0]++", "", "double v[2]; v[0]=1.0-4.0; v[0]++; printf(\"%d\\n\",(int)v[0]);", ""),
    ("E08 同一变量 b=a++; c=++a", "", "double a=1.0-4.0; double b=a++; double c=++a; printf(\"%d\\n\",(int)(b*100+c*10+a));", ""),
    ("E09 同一变量 b=a--; c=--a", "", "double a=1.0-4.0; double b=a--; double c=--a; printf(\"%d\\n\",(int)(b*100+c*10+a));", ""),
    ("E10 a-- 与新值同式", "", "double a=1.0-4.0; printf(\"%d\\n\", (int)(a--) + (int)a);", ""),
    ("E11 --a 与新值同式", "", "double a=1.0-4.0; printf(\"%d\\n\", (int)(--a) + (int)a);", ""),
    ("E12 a++ 参与更大表达式（前有活临时）", "",
     "double a=1.0-4.0,x=2.0,y=3.0; double t=(x+1.0)+(a++)+(y*2.0); printf(\"%d\\n\",(int)(t*10+a));", ""),
    ("E13 ++a 参与更大表达式（前有活临时）", "",
     "double a=1.0-4.0,x=2.0,y=3.0; double t=(x+1.0)+(++a)+(y*2.0); printf(\"%d\\n\",(int)(t*10+a));", ""),
    ("E22 a-- 参与更大表达式（前有活临时）", "",
     "double a=1.0-4.0,x=2.0,y=3.0; double t=(x+1.0)+(a--)+(y*2.0); printf(\"%d\\n\",(int)(t*10+a));", ""),
    ("E23 --a 参与更大表达式（前有活临时）", "",
     "double a=1.0-4.0,x=2.0,y=3.0; double t=(x+1.0)+(--a)+(y*2.0); printf(\"%d\\n\",(int)(t*10+a));", ""),
    # 全局 / static 的初值用正字面量、负值在运行期赋：负浮点字面量与折叠表达式作静态初值
    # 在 HEAD 上就错编（DEF-FLOAT-STATIC-INIT-01，独立批修），这里只考 ++/--。
    ("E14 全局 g++ / g++ / --g", "double g=3.0;\n",
     "g=1.0-4.0; g++; double b=g++; double c=--g; printf(\"%d\\n\",(int)(b*100+c*10+g));", ""),
    ("E15 函数内 static s++ s-- ++s", "",
     "static double s=3.0; s=1.0-4.0; s++; s--; ++s; printf(\"%d\\n\",(int)s);", ""),
    ("E16 形参 return x++", "double inc(double x){ return x++; }\n",
     "double b=inc(1.0-4.0); printf(\"%d\\n\",(int)(b*10));", ""),
    ("E17 形参 return --x / ++x", "double dec(double x){ return --x; }\ndouble inc2(double x){ return ++x; }\n",
     "double b=dec(1.0-4.0); double c=inc2(1.0-4.0); printf(\"%d\\n\",(int)(b*10+c));", ""),
    ("E18 指针解引用 (*p)++", "",
     "double v[2]={0.0,0.0}; double *p=v; v[0]=1.0-4.0; (*p)++; printf(\"%d\\n\",(int)v[0]);", ""),
    ("E19 成员 s.v--（相邻成员不动）", "struct S{ double v; int t; };\n",
     "struct S s; s.v=1.0-4.0; s.t=7; s.v--; printf(\"%d\\n\",(int)s.v*10+s.t);", ""),
    ("E20 (*getp())++ 地址只求一次", "int c=0;\ndouble g=3.0;\ndouble *getp(void){ c++; return &g; }\n",
     "g=1.0-4.0; (*getp())++; printf(\"%d\\n\", c*10+(int)g);", ""),
    ("E21 a--（a=-0.0）", "", "double a=-0.0; a--; printf(\"%d\\n\", (int)a*10 + (int)(1.0/a<0.0)*0);", ""),
    # ---- F. -0.0 的符号（观察用不加 (int) 的比较；第二个数是 1.0/a<0.0，即 a 是不是 -0.0） ----
    ("F00 -0.0 += -0.0 → -0.0", "", "double a=-0.0; a+=-0.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F01 +0.0 += -0.0 → +0.0", "", "double a=0.0; a+=-0.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F02 -0.0 += +0.0 → +0.0", "", "double a=-0.0; a+=0.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F03 -0.0 -= +0.0 → -0.0", "", "double a=-0.0; a-=0.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F04 +0.0 -= +0.0 → +0.0", "", "double a=0.0; a-=0.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F05 +0.0 -= -0.0 → +0.0", "", "double a=0.0; a-=-0.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F06 -0.0 *= 2.0 → -0.0", "", "double a=-0.0; a*=2.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F07 -0.0 *= -3.0 → +0.0", "", "double a=-0.0; a*=-3.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    ("F08 -0.0 /= 2.0 → -0.0", "", "double a=-0.0; a/=2.0; printf(\"%d %d\\n\", a == 0.0, 1.0/a < 0.0);", ""),
    # ---- G. 整型左值 × 浮点右值（整数快路径必须让路；结果向零截断） ----
    ("G00 i+=a（a=1.5）", "", "int i=5; double a=1.5; i+=a; printf(\"%d\\n\", i);", ""),
    ("G01 i+=1.5", "", "int i=5; i+=1.5; printf(\"%d\\n\", i);", ""),
    ("G02 展开式 i=i+a（HEAD 上错编）", "", "int i=5; double a=1.5; i = i + a; printf(\"%d\\n\", i);", ""),
    ("G03 展开式 i=i+1.0（HEAD 上错编）", "", "int i=5; i = i + 1.0; printf(\"%d\\n\", i);", ""),
    ("G04 i+=1e-10（raw 是小整数）", "", "int i=5; i+=1e-10; printf(\"%d\\n\", i);", ""),
    ("G05 展开式 i=i+1e-10（HEAD 上错编）", "", "int i=5; i = i + 1e-10; printf(\"%d\\n\", i);", ""),
    ("G06 i-=1e-10", "", "int i=5; i-=1e-10; printf(\"%d\\n\", i);", ""),
    ("G07 展开式 i=i-1e-10（HEAD 上错编）", "", "int i=5; i = i - 1e-10; printf(\"%d\\n\", i);", ""),
    ("G08 i*=a（a=1.5）", "", "int i=5; double a=1.5; i*=a; printf(\"%d\\n\", i);", ""),
    ("G09 展开式 i=i*1.5", "", "int i=5; i = i * 1.5; printf(\"%d\\n\", i);", ""),
    ("G10 i*=1e-10", "", "int i=5; i*=1e-10; printf(\"%d\\n\", i);", ""),
    ("G11 展开式 i=i*1e-10", "", "int i=5; i = i * 1e-10; printf(\"%d\\n\", i);", ""),
    ("G12 i/=2.0", "", "int i=5; i/=2.0; printf(\"%d\\n\", i);", ""),
    ("G13 展开式 i=i/2.0", "", "int i=5; i = i / 2.0; printf(\"%d\\n\", i);", ""),
    ("G14 负数 i/=2.0（向零截断）", "", "int i=-5; i/=2.0; printf(\"%d\\n\", i+10);", ""),
    ("G15 负浮点右值 i+=a（a=-1.5）", "", "int i=5; double a=-1.5; i+=a; printf(\"%d\\n\", i+10);", ""),
    ("G16 char c+=1.5", "", "char c=2; c+=1.5; printf(\"%d\\n\", (int)c);", ""),
    ("G17 _Bool b+=0.5", "", "_Bool b=0; b+=0.5; printf(\"%d\\n\", (int)b);", ""),
    ("G18 unsigned u+=1.5", "", "unsigned u=5; u+=1.5; printf(\"%d\\n\", (int)u);", ""),
    ("G19 i+=a（a=2.5，7.5→7）", "", "int i=5; double a=2.5; i+=a; printf(\"%d\\n\", i);", ""),
    # 对照：收紧放行判据（两操作数都是算术标量）不得误伤指针 ± 整数
    ("G20 指针 p += 1; p++（整数右值，对照）", "double v[3];\n",
     "double *p=v; p += 1; p++; printf(\"%d\\n\", (int)(p-v));", ""),
    # ---- H. 浮点 → _Bool：与 0 比较不等即真（C 6.3.1.2），不是向零截断 ----
    ("H00 b=0.5（字面量）", "", "_Bool b=0; b=0.5; printf(\"%d\\n\", (int)b);", ""),
    ("H01 b=a（a=0.5）", "", "_Bool b=0; double a=0.5; b=a; printf(\"%d\\n\", (int)b);", ""),
    ("H02 b=a（a=-0.5）", "", "_Bool b=0; double a=-0.5; b=a; printf(\"%d\\n\", (int)b);", ""),
    ("H03 b=a（a=0.0）", "", "_Bool b=1; double a=0.0; b=a; printf(\"%d\\n\", (int)b);", ""),
    ("H04 b=a（a=-0.0）", "", "_Bool b=1; double a=-0.0; b=a; printf(\"%d\\n\", (int)b);", ""),
    ("H05 b=a（a=1e-10）", "", "_Bool b=0; double a=1e-10; b=a; printf(\"%d\\n\", (int)b);", ""),
    ("H06 b*=0.5（b=1）", "", "_Bool b=1; b*=0.5; printf(\"%d\\n\", (int)b);", ""),
    ("H07 b-=0.5（b=1）", "", "_Bool b=1; b-=0.5; printf(\"%d\\n\", (int)b);", ""),
    ("H08 b/=0.5（b=0）", "", "_Bool b=0; b/=0.5; printf(\"%d\\n\", (int)b);", ""),
    ("H09 b+=a 三次（0.5 + 0.5 + 0.5 仍是真）", "", "_Bool b=0; double a=0.5; b+=a; b+=a; b+=a; printf(\"%d\\n\", (int)b);", ""),
]

# 永久拒绝（C 约束违规）：(标题, 前置, main 体, 其后定义, 诊断须含的子串)
REJECT = [
    ("R00 a %= b", "double g;\n", "double a=g,b=g; a%=b;", "", "arithmetic '%='"),
    ("R01 a %= 3", "double g;\n", "double a=g; a%=3;", "", "'%='"),
    ("R02 a %= 1e-10", "double g;\n", "double a=g; a%=1e-10;", "", "'%='"),
    ("R03 ~a", "double g;\n", "double a=g; a=~a;", "", "floating-point operation"),
    # C 6.5.16.2：复合赋值的两个操作数必须都是算术类型（或左值是指针、右值是整数）。
    # 2026-12-13 XPASS 扫掠：只按运算符放行时这 10 个形态编译通过并静默算成垃圾值
    #（基线 5da4258 全部拒绝）；fsem 复合赋值分支改为两操作数都过 type_is_arith_scalar。
    ("R04 指针 p += 1.0", "double v[3];\n", "double *p=v; p += 1.0;", "", "arithmetic '+='"),
    ("R05 int *p -= 0.5", "int v[3];\n", "int *p=v; p -= 0.5;", "", "arithmetic '-='"),
    ("R06 函数指针 fp += 1.0", "int f(void){ return 1; }\n", "int (*fp)(void)=f; fp += 1.0;", "", "arithmetic '+='"),
    ("R07 指针成员 s.p += 1.0", "double g=1.0;\nstruct S{ double *p; };\n",
     "struct S s; s.p=&g; s.p += 1.0;", "", "arithmetic '+='"),
    ("R08 二级指针 *pp += 1.0", "double g=1.0;\n", "double *q=&g, **pp=&q; *pp += 1.0;", "", "arithmetic '+='"),
    ("R09 指针 p *= 1.0", "double v[3];\n", "double *p=v; p *= 1.0;", "", "arithmetic '*='"),
    ("R10 聚合体 s /= 2.0", "struct S{ double x; };\n", "struct S s; s.x=4.0; s /= 2.0;", "", "compound assignment '/='"),
    ("R11 浮点左值配指针右值 a += p", "double g=1.0;\n", "double a=1.0, *p=&g; a += p;", "", "arithmetic '+='"),
    ("R12 数组右值 a += arr", "", "double a=1.0, arr[2]; a += arr;", "", "arithmetic '+='"),
    ("R13 字符串右值 a += \"x\"", "", "double a=1.0; a += \"x\";", "", "arithmetic '+='"),
]


def audit_text(text):
    st = fn_block(text, "static int eval_store(Node*n){")
    post = fn_block(st, "case N_POSTINC: {")
    pre = fn_block(st, "case N_PREINC: {")
    inc = fn_block(text, "static int float_incdec(Node*lv,int dec,int postfix,int*res){")
    emit("S1 eval_store 的 N_POSTINC / N_PREINC 各走浮点公共体 float_incdec",
         "float_incdec(lv,d<0,1,&rv)" in post and "float_incdec(lv,d<0,0,&rv)" in pre and bool(inc),
         "post=%d pre=%d inc=%d" % (len(post), len(pre), len(inc)))
    emit("S1b 公共体返回前 TDN 回到基址 +1（结果仍占池位，不清零）",
         "CG.TDN=0" not in inc and re.search(r"CG\.TDN\s*=\s*base\s*\+\s*1", inc) is not None, "TDN")
    emit("S1c 四类存储各写一次：全局 / static 走 load_glob+store_glob，经地址的左值地址只求一次",
         "load_glob" in inc and "store_glob" in inc and inc.count("addr_of(lv)") == 1 and inc.count("emit_fincdec(") == 1,
         "addr_of ×%d" % inc.count("addr_of(lv)"))
    finc = fn_block(text, "static int emit_fincdec(int oldv,int d0,int dec){")
    emit("S2 emit_fincdec：FADD / FSUB ±1.0 借 freg，步长不是 ADDI 1",
         bool(finc) and 'emit_farith_v("FADD"' in finc and 'emit_farith_v("FSUB"' in finc and "facq(" in finc,
         "emit_fincdec helper")
    fsem = fn_block(text, "static int fsem(Node *n, int line){")
    m = re.search(r"b4d_ok\s*=\s*(\(.*?\))\s*&&\s*!expr_has_cx_part\(n\)", fsem, re.S)
    emit("S3 fsem 复合赋值放行恰为 + - * / 四则（不含 %）且排除复数分量",
         m is not None and all(('"%s"' % op) in m.group(1) for op in ("+", "-", "*", "/")) and '"%"' not in m.group(1),
         "b4d_ok 表达式")
    arith = fn_block(text, "static int type_is_arith_scalar(Type *t){")
    emit("S3c 复合赋值放行要求两操作数都是算术标量（C 6.5.16.2）：fsem 调 type_is_arith_scalar ×2，"
         "白名单只含整数 / 浮点 / 枚举 / _BitInt / 三值整数",
         bool(arith) and fsem.count("type_is_arith_scalar(") == 2
         and "k>=TY_BOOL&&k<=TY_LDOUBLE" in arith and "TY_ENUM" in arith
         and all(w not in arith for w in ("TY_PTR", "TY_ARRAY", "TY_STRUCT", "TY_UNION", "TY_FUNC", "TY_COMPLEX")),
         "fsem ×%d" % fsem.count("type_is_arith_scalar("))
    emit("S3b fsem 的 ++/-- 结果按浮点计（外层表达式据此判类型）",
         re.search(r"case N_PREINC: case N_POSTINC:.*?return \(n->e&&type_is_float_t\(expr_type_adt\(n->e\)\)&&!expr_has_cx_part\(n->e\)\)\?1:0;",
                   fsem, re.S) is not None, "fsem inc/dec 返回值")
    walk = fn_block(text, "static int farith_slot_walk(")
    emit("S4 walker 对浮点 ++/-- 预留搬运槽（带浮点类型判据）；没有只按运算符置位的复合赋值捷径"
         "——整数 += 也占 F 槽会改帧布局（差分恒等实测 5 个目标文件变不同）",
         bool(walk) and "n->k==N_PREINC||n->k==N_POSTINC" in walk and "B4-d" in walk
         and re.search(r"N_PREINC\|\|n->k==N_POSTINC\).*?type_is_float_t\(expr_type_adt\(n->e\)\)", walk, re.S) is not None
         and "n->r->k==N_BIN && n->r->l==n->l" not in walk, "walk=%d" % len(walk))
    fast = fn_block(st, "if(lv->k==N_VAR&&n->r){")
    n_ok = fast.count("fast_int_ok")
    emit("S5 eval_store 变量快路径：三条整数捷径都受 fast_int_ok 约束（左值或右操作数为浮点即让路）",
         n_ok >= 4 and "type_is_float_t(lvty)" in fast and "expr_type_adt(rhs->r)" in fast, "fast_int_ok ×%d" % n_ok)
    emit("S6 浮点 → _Bool 走真值 emit_ftruth，只在赋值通用路径一处（_Bool 局部变量恒走帧槽，变量快路径见不到 _Bool 左值）",
         st.count("emit_ftruth(v,d1)") == 1 and st.count("emit_ftruth(tmp,d0)") == 0, "f2bool sites")
    guard = open(GUARD, encoding="utf-8", errors="replace").read()
    emit("S7 永久豁免仍在负例表：%= 与 ~ 对浮点仍拒（float_guard）",
         '("复合赋值 %="' in guard and '("一元 ~"' in guard, "float_guard NEG_SEM")


def run_checks(cc, d, want):
    for idx, case in enumerate(CASES):
        status, val, err = compile_guest(cc, guest_src(case[1], case[2], case[3]), d, "c%d" % idx)
        emit("%s" % case[0], status == "ok" and val == want[idx],
             "status=%s val=%r want=%s %s" % (status, str(val)[:60], want[idx], err[:70] if status != "ok" else ""))
    for idx, (title, pre, body, post, needle) in enumerate(REJECT):
        status, val, err = compile_guest(cc, guest_src(pre, body, post), d, "r%d" % idx)
        emit("%s 仍拒绝（诊断含 %r）" % (title, needle), status == "reject" and needle in err,
             "status=%s %s" % (status, err[:110]))


def mutation_selfcheck(cc, d, want):
    src = open(CCSRC, encoding="utf-8", errors="replace").read()
    mutants = []                                   # (标题, 变异后源码, 构造失败原因)

    def add(tag, mutated, why=""):
        # 变异体必须真的改了源码，且与已有变异体两两不同——两体相同说明锚打重了。
        # 2026-12-13 实测：锚 "v=(type_kind(lvty)==TY_BOOL)?" 是另一行 "int cv=(type_kind…"
        # 的尾部子串，replace(count=1) 打到了那一行，两条变异成了同一条，通用路径等于没测。
        if not why and (mutated == src or any(mutated == m for _, m, _ in mutants)):
            why = "变异体与源码或另一变异体相同（锚打重）"
        mutants.append((tag, mutated, why))

    def swap(tag, old, new):
        # 锚必须在源码里恰有一处；没有或不止一处都不出变异体，记未命中
        n = src.count(old)
        add(tag, src.replace(old, new) if n == 1 else src, "" if n == 1 else "锚出现 %d 次（须恰 1 处）" % n)

    def count1(pat):
        return len(re.findall(pat, src))

    a = src.find("static int emit_fincdec(int oldv,int d0,int dec){")
    if a >= 0:
        b = src.find("\n}\n", a) + 3
        add("inc/dec 恒等（不写回新值）",
            src[:a] + "static int emit_fincdec(int oldv,int d0,int dec){ CG.TDN=d0+1; return oldv; }\n" + src[b:])
    swap("fsem 重拦 ++/--",
         'if(fsem(n->e,line)>0\n'
         '           && !(type_is_float_t(expr_type_adt(n->e)) && !expr_has_cx_part(n->e)))',
         'if(fsem(n->e,line)>0)  /* mutation: re-block */')
    swap("fsem 重拦复合赋值",
         'int b4d_ok = (!strcmp(n->r->s,"+")||!strcmp(n->r->s,"-")',
         'int b4d_ok = 0 && (!strcmp(n->r->s,"+")||!strcmp(n->r->s,"-")')
    if count1(r"int fast_int_ok = ") == 1:
        p = src.find("int fast_int_ok = ")
        add("整数快路径对浮点不让路",
            src[:p] + "int fast_int_ok = 1; int b4d_mut = " + src[p + len("int fast_int_ok = "):])
    else:
        add("整数快路径对浮点不让路", src, "锚出现 %d 次（须恰 1 处）" % count1(r"int fast_int_ok = "))
    swap("后缀 ++/-- 返回新值", "int rv=postfix?oldv:nv;", "int rv=nv;")
    dec_hits = list(re.finditer(r"if\(dec\)\{(\s*/\* B4-d: -- 走 FSUB 正步长 \*/)", src))
    if len(dec_hits) == 1:
        m = dec_hits[0]
        add("-- 不取负（恒 FADD）", src[:m.start()] + "if(0){" + m.group(1) + src[m.end():])
    else:
        add("-- 不取负（恒 FADD）", src, "锚出现 %d 次（须恰 1 处）" % len(dec_hits))
    swap("fsem 的 ++/-- 结果又按整数计",
         "return (n->e&&type_is_float_t(expr_type_adt(n->e))&&!expr_has_cx_part(n->e))?1:0;", "return 0;")
    # 只把条件换成恒假，三目的冒号与另一支原样保留（第一版把冒号吃掉了，变异体自己编不过）。
    # 锚带换行与缩进：裸 "v=(type_kind…" 是 "int cv=(type_kind…" 的尾部子串，会打重。
    swap("通用路径浮点 → _Bool 退回向零截断",
         "\n                v=(type_kind(lvty)==TY_BOOL)?", "\n                v=(0)?")
    # 放行判据退回「只看运算符」：R04–R13 应当被拒的形态变成编译通过
    swap("复合赋值放行不查操作数类型",
         "static int type_is_arith_scalar(Type *t){\n    if(!t) return 0;",
         "static int type_is_arith_scalar(Type *t){\n    return 1; if(!t) return 0;")

    results = []
    dd = os.path.join(d, "red")
    os.makedirs(dd, exist_ok=True)
    for tag, mutated, why in mutants:
        if why:
            results.append((tag, False, why))
            continue
        safe = re.sub(r"\W", "_", tag)[:22]
        mf = os.path.join(dd, safe + ".c")
        exe = os.path.join(dd, safe)
        with open(mf, "w") as f:
            f.write(mutated)
        # unity 里 include 的 trirv_arena.c / trirv_type.c 经 -I cc 解析；变异体编译失败记未命中，不算红
        rb = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", "cc",
                             "-I", os.path.join(R, "cpp/c/port_host"),
                             "-o", exe, mf], cwd=R, capture_output=True, text=True, timeout=300)
        if rb.returncode:
            results.append((tag, False, "变异体编译失败（记未命中）: " + rb.stderr.strip()[-160:]))
            continue
        reds = []
        for idx, case in enumerate(CASES):
            status, val, err = compile_guest(exe, guest_src(case[1], case[2], case[3]), dd, "%s_%d" % (safe, idx))
            if not (status == "ok" and val == want[idx]):
                reds.append(case[0].split()[0])
        for idx, (title, pre, body, post, needle) in enumerate(REJECT):
            status, val, err = compile_guest(exe, guest_src(pre, body, post), dd, "%s_r%d" % (safe, idx))
            if not (status == "reject" and needle in err):
                reds.append(title.split()[0])
        results.append((tag, bool(reds), "端到端红 %d/%d：%s" % (len(reds), len(CASES) + len(REJECT), " ".join(reds[:9]))))
    return results


def main():
    global LIBS
    d = _bootstrap.project_tmp("b4d")
    os.makedirs(d, exist_ok=True)
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    # 运行库单元按内容键现编（_build_cache.ensure_trvo），不拿 tmp/selfhost_heap/ 的产物——那是堆探针
    # 留下的，冷缓存全量里本套件先于堆探针跑时它不存在（2026-12-13 冷缓存全量首跑暴露）。
    ud = _bootstrap.scratch("units")
    os.makedirs(ud, exist_ok=True)               # scratch() 只建父目录
    LIBS = []
    for name, src, extra in (("libc", "cc/trirv_libc.c", None), ("musl", "cc/trirv_musl.c", None),
                             ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"])):
        out = os.path.join(ud, "unit_%s.trvo" % name)
        _, r = ensure_trvo(out, os.path.join(R, src), extra)
        if not os.path.exists(out):
            raise SystemExit("运行库单元 %s 编不出：%s" % (name, ((getattr(r, "stderr", "") or "")[-200:])))
        LIBS += ["-l", out]
    want = [host_expect(c) for c in CASES]

    if "--red" in sys.argv:
        print("== 变异自证 ==")
        results = mutation_selfcheck(cc, d, want)
        all_ok = True
        for tag, okv, detail in results:
            print("%-28s %s %s" % (tag, "抓到" if okv else "未命中", detail))
            all_ok = all_ok and okv
        print("RESULT PASS %d/%d" % (sum(1 for _, o, _ in results if o), len(results)))
        return 0 if all_ok and results else 1

    audit_text(open(CCSRC, encoding="utf-8", errors="replace").read())
    run_checks(cc, d, want)
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
