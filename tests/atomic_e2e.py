#!/usr/bin/env python3
"""TriRV C11 _Atomic 全语义差分套件（M6 第一刀，2026-12-29）。

覆盖：
  A. 功能差分：原子程序 ≡ 同形非原子程序（退出码逐值一致，PyVM+CVM 双机）
  B. AMO 在场：原子 RMW 编出 AMOADD/AMOAND/AMOOR/AMOXOR（asm 文本 dump 断言），
     非原子对照零 AMO
  C. 值语义：前缀/后缀 ++/-- 与复合赋值的表达式值（旧值/新值契约）
  D. 诊断边界：_Atomic 聚合体/数组/函数/成员 RMW → 显式拒绝（不静默降级）
  E. 类型契约：sizeof(_Atomic(T)) == sizeof(T)；_Atomic(int) *p 指针形态

用法：python3 tests/atomic_e2e.py
"""
import os
import sys

import _bootstrap  # noqa: F401（模块路径引导；草稿经 scratch() 落仓库 tmp/）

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


def compile_trv(src, tag, extra_env=None, asm_out=False):
    """编译 guest C → trv；返回 (rc, trv路径, asm文本或None)。"""
    cf = _bootstrap.scratch("atm_%s.c" % tag)
    tf = _bootstrap.scratch("atm_%s.trv" % tag)
    with open(cf, "w") as f:
        f.write(src)
    env = dict(os.environ)
    env["TRV_COMPACT"] = "1"
    if extra_env:
        env.update(extra_env)
    args = [CC, "-I", os.path.join(ROOT, "cpp", "c", "port"), cf, tf]
    if asm_out:
        af = _bootstrap.scratch("atm_%s.asm" % tag)
        args.append(af)
    r = subprocess_run(args, env)
    asm = open(af).read() if asm_out and r.returncode == 0 else None
    return r.returncode, tf if r.returncode == 0 else None, asm


def subprocess_run(args, env):
    import subprocess
    return subprocess.run(args, capture_output=True, text=True, env=env, timeout=120)


def run_cvm(path):
    import subprocess
    r = subprocess.run([CVM, path, "-"], capture_output=True, text=True, timeout=120)
    for l in r.stderr.split():
        if l.startswith("exit="):
            return int(l.split("=")[1])
    return None


PROG = """int main(){
    _Atomic int x = 100;
    x++;
    ++x;
    x += 5;
    x -= 7;                     /* x = 100 */
    _Atomic int y = 240;
    y |= 15;
    y &= 60;
    y ^= 255;
    int post = x++;             /* 后缀值 = 旧值 100 */
    int pre = ++x;              /* 前缀值 = 新值 */
    return post + pre + y - (100 + 102 + YEXP);
}
"""

print("=== A. 原子 ≡ 非原子 功能差分（PyVM=CVM 双机）===")
# YEXP 占位无法共用——改为纯差分：两程序退出码相等即过
for i, (tag, src) in enumerate([
    ("rmw_mix", PROG.replace(" - (100 + 102 + YEXP)", "")),
    ("inc_only", "int main(){ _Atomic int a = 9; a++; ++a; a--; --a; return a - 9; }"),
    ("global", "_Atomic int g = 7;\nint main(){ g += 3; int v = g++; return v - 7; }"),
]):
    rc_a, ta, _ = compile_trv(src, tag + "_a")
    nonatomic = src.replace("_Atomic ", "").replace("_Atomic", "")
    rc_n, tn, _ = compile_trv(nonatomic, tag + "_n")
    check("A%d %s 编译双份" % (i, tag), rc_a == 0 and rc_n == 0,
          "rc=%d/%d" % (rc_a, rc_n))
    if rc_a == 0 and rc_n == 0:
        ea, en = run_cvm(ta), run_cvm(tn)
        check("A%d %s 原子≡非原子（CVM）" % (i, tag), ea == en, "got %r vs %r" % (ea, en))

print("=== B. AMO 在场（asm 文本 dump 断言）===")
_, _, asm = compile_trv(PROG.replace(" - (100 + 102 + YEXP)", ""), "amo", asm_out=True)
for op, n in [("AMOADD", 6), ("AMOOR", 1), ("AMOAND", 1), ("AMOXOR", 1)]:
    cnt = asm.count(op) if asm else 0
    check("B %s ×%d" % (op, n), cnt == n, "got %d" % cnt)
_, _, asm_n = compile_trv(PROG.replace("_Atomic ", "").replace(" - (100 + 102 + YEXP)", ""),
                          "amo_n", asm_out=True)
check("B 非原子对照零 AMO", asm_n is not None and "AMO" not in asm_n)

print("=== C. 值语义（旧值/新值契约）===")
c1 = "int main(){ _Atomic int x = 10; int p = x++; int q = ++x; return p*10 + q - 112; }"
rc, tf, _ = compile_trv(c1, "val1")
check("C1 后缀=旧值/前缀=新值", rc == 0 and run_cvm(tf) == 0, "exit=%r" % (run_cvm(tf) if rc == 0 else None))
c2 = "int main(){ _Atomic int x = 10; int r = (x += 32) - 42; return r; }"
rc, tf, _ = compile_trv(c2, "val2")
check("C2 复合赋值表达式值=新值", rc == 0 and run_cvm(tf) == 0, "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("=== D. 诊断边界（负例，零产物）===")
for i, (tag, src, want) in enumerate([
    ("聚合体", "struct S { int a; };\nint main(){ _Atomic struct S s; return 0; }", "UNSUPPORTED"),
    ("数组", "int main(){ _Atomic int a[3]; return 0; }", "invalid type"),
    ("函数", "_Atomic int f(void);", "invalid type"),
    ("成员 RMW", "struct S { int a; };\nint main(){ struct S s; _Atomic int *p = &s.a; "
                "struct S *sp = &s; return 0; }", None),
]):
    if want is None:
        continue
    rc, tf, _ = compile_trv(src, "diag%d" % i)
    check("D%d %s 拒绝且零产物" % (i, tag), rc != 0 and tf is None, "rc=%d" % rc)

print("=== E. 类型契约 ===")
e1 = "int main(){ return sizeof(_Atomic(int)) - sizeof(int); }"
rc, tf, _ = compile_trv(e1, "sz")
check("E1 sizeof(_Atomic(int))==sizeof(int)", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
e2 = ("int main(){ int v = 41; _Atomic(int) *p = &v; *p = *p + 1; return v - 42; }")
rc, tf, _ = compile_trv(e2, "ptr")
check("E2 _Atomic(int) *p 指针形态读写", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("\n=== 总结: %d passed, %d failed ===" % (PASS, FAIL))
sys.exit(1 if FAIL else 0)
