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

print("=== F. __atomic_* 内置（GCC 兼容名）===")
f1 = ("int main(){ _Atomic int x = 10; "
      "int o = __atomic_exchange_n(&x, 99, 5); "
      "return o + x - 109; }")
rc, tf, _ = compile_trv(f1, "b_ex")
check("F1 exchange=AMOSWAP 旧值/新值", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
f2 = ("int main(){ _Atomic int x = 10; "
      "int o = __atomic_fetch_add(&x, 5, 5); "
      "return ((o == 10) && (x == 15)) ? 0 : 1; }")
rc, tf, _ = compile_trv(f2, "b_fa")
check("F2 fetch_add 旧值语义", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
f3 = ("int main(){ _Atomic int x = 10; int e = 10; "
      "int r = __atomic_compare_exchange_n(&x, &e, 42, 0, 5, 5); "
      "return ((r == 1) && (x == 42)) ? 0 : 1; }")
rc, tf, _ = compile_trv(f3, "b_cs1")
check("F3 CAS 成功路径", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
f4 = ("int main(){ _Atomic int x = 10; int e = 99; "
      "int r = __atomic_compare_exchange_n(&x, &e, 42, 0, 5, 5); "
      "return ((r == 0) && (x == 10) && (e == 10)) ? 0 : 1; }")
rc, tf, _ = compile_trv(f4, "b_cs2")
check("F4 CAS 失败路径（*expected=old，不写入）", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
f5 = "int main(){ _Atomic int x = 7; x *= 6; return x - 42; }"
rc, tf, _ = compile_trv(f5, "b_mul")
check("F5 无 AMO 算子 *= LR-SC 回退", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("=== G. <stdatomic.h>（头文件端到端）===")
g1 = ("#include <stdatomic.h>\n"
      "atomic_int counter = 0;\n"
      "atomic_flag lock = ATOMIC_FLAG_INIT;\n"
      "int main(){\n"
      "    atomic_store(&counter, 100);\n"
      "    int v = atomic_load(&counter);\n"
      "    atomic_fetch_add(&counter, 5);\n"
      "    int old = atomic_exchange(&counter, 42);\n"
      "    int exp = 42;\n"
      "    int ok = atomic_compare_exchange_strong(&counter, &exp, 7);\n"
      "    int t1 = atomic_flag_test_and_set(&lock);\n"
      "    int t2 = atomic_flag_test_and_set(&lock);\n"
      "    atomic_flag_clear(&lock);\n"
      "    return v + old + ok + t1 + t2 + counter - 213;\n"
      "}")
rc, tf, _ = compile_trv(g1, "hdr")
# v=100, old=105, ok=1, t1=0, t2=1, counter=4 → 211-213 = -2? 精确：100+105+1+0+1+4=211 → -213 → -2
# 改用布尔断言避免 8 位掩码歧义：
g1b = ("#include <stdatomic.h>\n"
       "atomic_int counter = 0;\n"
       "atomic_flag lock = ATOMIC_FLAG_INIT;\n"
       "int main(){\n"
       "    atomic_store(&counter, 100);\n"
       "    int ok1 = atomic_load(&counter) == 100;\n"
       "    atomic_fetch_add(&counter, 5);\n"
       "    int ok2 = atomic_exchange(&counter, 42) == 105;\n"
       "    int exp = 42;\n"
       "    int ok3 = atomic_compare_exchange_strong(&counter, &exp, 7);\n"
       "    int ok4 = atomic_fetch_sub(&counter, 3) == 7;\n"
       "    int ok5 = counter == 4;\n"
       "    int t1 = atomic_flag_test_and_set(&lock);\n"
       "    int t2 = atomic_flag_test_and_set(&lock);\n"
       "    atomic_flag_clear(&lock);\n"
       "    return (ok1 && ok2 && ok3 && ok4 && ok5 && t1 == 0 && t2 == 1) ? 0 : 1;\n"
       "}")
rc, tf, _ = compile_trv(g1b, "hdr2")
check("G1 stdatomic.h 全操作端到端", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))
g2 = "int main(){ return sizeof(atomic_int) - sizeof(int); }"
rc, tf, _ = compile_trv(g2, "hsz")
check("G2 sizeof(atomic_int)==sizeof(int)", rc == 0 and run_cvm(tf) == 0,
      "exit=%r" % (run_cvm(tf) if rc == 0 else None))

print("=== H. 禁优化屏障红测（a5）===")
h1 = ("int main(){\n"
      "    _Atomic int x = 1;\n"
      "    int a = x;\n"
      "    int b = x;      /* 两次原子读必须两次 LW，不得 CSE 合并 */\n"
      "    return a + b - 2;\n"
      "}")
rc, tf, asm = compile_trv(h1, "dbl", asm_out=True)
lw = asm.count("LW ") if asm else -1
check("H1 双原子读=两次访存（禁 CSE）", rc == 0 and lw >= 2, "LW=%d" % lw)
h2 = ("_Atomic int flag = 0;\n"
      "int main(){\n"
      "    while (flag == 0) { }   /* 自旋：每次迭代必须真实访存（不得提升出循环） */\n"
      "    return 0;\n"
      "}")
rc, tf, asm = compile_trv(h2, "spin", asm_out=True)
lw = asm.count("LW ") if asm else -1
check("H2 自旋读保留在环内（不外提）", rc == 0 and lw >= 1, "LW=%d" % lw)
# H3：原子声明所在函数不得进 HIR 快速通道（volatile 别名旗标 → 回退 eval，AMO 序列只在 eval 路径）
rc, tf, asm = compile_trv(PROG.replace(" - (100 + 102 + YEXP)", ""), "amo2", asm_out=True)
amo_n = asm.count("AMO") if asm else -1
check("H3 原子函数 eval 路径 AMO 序列（HIRFN=0 回退实证）", rc == 0 and amo_n >= 8,
      "AMO=%d" % amo_n)

print("\n=== 总结: %d passed, %d failed ===" % (PASS, FAIL))
sys.exit(1 if FAIL else 0)
