#!/usr/bin/env python3
"""TriRV [[packed]]/[[aligned(N)]] 布局属性差分套件（M6 第二刀，2026-12-29）。

覆盖：
  A. 布局：packed 偏移/尺寸（紧排无 9 槽垫）、aligned(N) 尺寸圆整、组合
  B. GNU 拼写：__attribute__((packed)) / ((aligned(N))) 双括号、tag 后位
  C. 访存正确性：packed 成员读写逐位一致（布局变化不破坏存取）
  D. 非 packed 对照：默认 9 槽 ABI 不变（回归锚）
  E. 诊断负例：[[packed]] 非定义位泄漏拒绝（零产物）

用法：python3 tests/packed_e2e.py
"""
import os
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
CVM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

PASS = 0
FAIL = 0


def check(name, cond, detail=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print("  [PASS] %s" % name)
    else:
        FAIL += 1
        print("  [FAIL] %s %s" % (name, detail))


def compile_trv(src, tag, asm_out=False):
    import subprocess
    cf = _bootstrap.scratch("pk_%s.c" % tag)
    tf = _bootstrap.scratch("pk_%s.trv" % tag)
    with open(cf, "w") as f:
        f.write(src)
    env = dict(os.environ)
    env["TRV_COMPACT"] = "1"
    args = [CC, "-I", os.path.join(ROOT, "cpp", "c", "port"), cf, tf]
    if asm_out:
        args.append(_bootstrap.scratch("pk_%s.asm" % tag))
    r = subprocess.run(args, capture_output=True, text=True, env=env, timeout=120)
    return r.returncode, tf if r.returncode == 0 else None


def run_cvm(path):
    import subprocess
    r = subprocess.run([CVM, path, "-"], capture_output=True, text=True, timeout=120)
    for l in r.stderr.split():
        if l.startswith("exit="):
            return int(l.split("=")[1])
    return None


print("=== A. 布局 ===")
a1 = ("struct [[packed]] S { char a; int b; };\n"
      "int main(){ struct S s; int off=(int)((char*)&s.b-(char*)&s); "
      "return off*100 + sizeof(struct S) - 109; }")
rc, tf = compile_trv(a1, "lay1")
check("A1 packed: b 偏移=1、sizeof=9（40-trit: int=8）", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
a2 = ("struct [[aligned(18)]] A { char c; };\n"
      "int main(){ return sizeof(struct A) - 18; }")
rc, tf = compile_trv(a2, "lay2")
check("A2 aligned(18): sizeof 圆整=18", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
a3 = ("struct [[packed, aligned(9)]] C { char a; int b; };\n"
      "int main(){ struct C c; c.a=3; c.b=9; "
      "int sz=sizeof(struct C); int off=(int)((char*)&c.b-(char*)&c); "
      "/* GNU 语义：成员紧排 off=1；40-trit 紧排累计 1+8=9，按对齐 9 圆整 align_up(9,9)=9 */ "
      "return (sz==9 && off==1 && c.a==3 && c.b==9) ? 0 : 1; }")
rc, tf = compile_trv(a3, "lay3")
check("A3 packed+aligned(9) 组合（off=1 紧排、size=9 圆整）", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("=== B. GNU 拼写 ===")
b1 = ("struct __attribute__((packed)) G { char a; int b; };\n"
      "int main(){ struct G g; g.a=1; g.b=2; "
      "int off=(int)((char*)&g.b-(char*)&g); return off*10 + sizeof(struct G) - 19; }")
rc, tf = compile_trv(b1, "gnu1")
check("B1 __attribute__((packed)) 双括号（off=1、size=9）", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
b2 = ("struct T __attribute__((packed)) { char a; int b; };\n"
      "int main(){ struct T t; int off=(int)((char*)&t.b-(char*)&t); "
      "return off*10 + sizeof(struct T) - 19; }")
rc, tf = compile_trv(b2, "gnu2")
check("B2 tag 后 GNU 位（off=1、size=9）", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
b3 = ("struct [[gnu::packed]] U { char a; int b; };\n"
      "int main(){ int off=(int)((char*)&((struct U*)0)->b); return off - 1; }")
rc, tf = compile_trv(b3, "gnu3")
check("B3 [[gnu::packed]] 拼写", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
b4 = ("struct __attribute__((aligned(18))) B { char c; };\n"
      "int main(){ return sizeof(struct B) - 18; }")
rc, tf = compile_trv(b4, "gnu4")
check("B4 __attribute__((aligned(18)))", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("=== C. packed 访存正确性 ===")
c1 = ("struct [[packed]] P { char a; char b; int c; };\n"
      "int main(){ struct P p; p.a=1; p.b=2; p.c=300; "
      "int o1=(int)((char*)&p.b-(char*)&p); int o2=(int)((char*)&p.c-(char*)&p); "
      "return (o1==1 && o2==2 && p.a==1 && p.b==2 && p.c==300) ? 0 : 1; }")
rc, tf = compile_trv(c1, "acc1")
check("C1 三成员紧排偏移(1,2)与读写", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
c2 = ("struct [[packed]] MM { volatile int ctrl; volatile int stat; char data[4]; };\n"
      "int main(){ struct MM m; m.ctrl=5; m.stat=7; m.data[0]=1; m.data[3]=2; "
      "int o1=(int)((char*)&m.stat-(char*)&m); int o2=(int)((char*)&m.data-(char*)&m); "
      "return (o1==8 && o2==16 && m.ctrl==5 && m.stat==7 && m.data[3]==2) ? 0 : 1; }")
rc, tf = compile_trv(c2, "acc2")
check("C2 MMIO 型：volatile int 成员紧排 off=(8,16) + char 数组尾随", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("=== D. 非 packed 对照（默认 8 槽 ABI 不变）===")
d1 = ("struct S { char a; int b; };\n"
      "int main(){ struct S s; int off=(int)((char*)&s.b-(char*)&s); "
      "return off*100 + sizeof(struct S) - 816; }")
rc, tf = compile_trv(d1, "ctl")
check("D1 对照：b 偏移=8、sizeof=16（40-trit 默认 8 槽 ABI）", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("=== E. 诊断负例（零产物）===")
e1 = "[[packed]] int x;\nint main(){ return 0; }\n"
rc, tf = compile_trv(e1, "neg1")
check("E1 [[packed]] 非定义位泄漏拒绝", rc != 0 and tf is None, "rc=%d" % rc)
e2 = ("struct S { char a; __attribute__((packed)) int b; };\n"
      "int main(){ return 0; }\n")
rc, tf = compile_trv(e2, "neg2")
check("E2 成员级 packed 拒绝（struct 级排期外——诚实）", rc != 0 and tf is None, "rc=%d" % rc)

print("\n=== 总结: %d passed, %d failed ===" % (PASS, FAIL))
sys.exit(1 if FAIL else 0)
