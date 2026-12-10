#!/usr/bin/env python3
"""trirv_cc 清零契约（ADR-52 第二节；不变量 I-1 的机检；union 规则 U2「只写被初始化的成员」的前提）。

契约：带初始化列表的对象，在套用列表之前整体清零一次；没被列表写到的成员读出来是 0。三类对象都算：
局部自动聚合体、全局 / 静态（含函数内 static）、复合字面量。

验证办法（局部）：脏栈——先调一个同深度的 dirty() 把那块栈写成非零值，再在紧随其后的同深度调用里
声明并部分初始化对象，读没被写到的成员。对照（control）：同位置声明但不初始化，读出来必须是脏值——
否则「读到 0」可能只是栈碰巧干净，这份证明就不成立。对照在 VM 上失效（读到 0 或与宿主不同）同样报 FAIL，
提示的是「栈布局变了、本套件此刻证明不了清零」，不是编译器清零错了。

期望值 = clang 现跑。全局 / 静态的退出码 = 读数 + 128（128 即全 0）；局部的退出码 = 读数本身。

用法：python3 tests/trirv_cc_zero_contract.py
      TRV_CC_BIN=<二进制> 指定别的编译器。
"""
import os
import subprocess
import sys

import _bootstrap
from _host_oracle import Case, host_status

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

S = "struct S { int a; int b[3]; };\n"
DIRTY = ("int dirty(void){ struct S t; volatile struct S *q = &t;\n"
         "  q->a = 17; q->b[0] = 34; q->b[1] = 51; q->b[2] = 68; return q->a; }\n")

# 局部（自动存储期）：(标题, probe 函数体, 是否对照)。函数体里的 return 值 = 未列成员之和
LOCAL = [
    ("对照：声明不初始化（应读到脏值）",
     "int probe(void){ struct S t; volatile struct S *q = &t; return q->b[0] + q->b[1] + q->b[2]; }", True),
    ("struct：{ .a = 1 }，b[0..2] 未列",
     "int probe(void){ struct S s = { .a = 1 }; volatile struct S *q = &s; return q->b[0] + q->b[1] + q->b[2]; }", False),
    ("struct：{ 1 }，位置项之后未列",
     "int probe(void){ struct S s = { 1 }; volatile struct S *q = &s; return q->b[0] + q->b[1] + q->b[2]; }", False),
    ("struct：{ .b[1] = 3 }，其余未列",
     "int probe(void){ struct S s = { .b[1] = 3 }; volatile struct S *q = &s; return q->a + q->b[0] + q->b[2]; }", False),
    ("嵌套块里：{ .a = 1 }",
     "int probe(void){ int x = 7; { struct S s = { .a = 1 }; volatile struct S *q = &s; x += q->b[0] + q->b[1] + q->b[2]; } return x - 7; }",
     False),
    ("数组：int a[5] = { 1 }",
     "int probe(void){ int a[5] = { 1 }; volatile int *q = a; return q[1] + q[2] + q[3] + q[4]; }", False),
    ("union：{ .u = 1 }，c[1..3] 未列",
     "int probe(void){ union U { int u; char c[4]; } u = { .u = 1 }; volatile union U *q = &u; return q->c[1] + q->c[2] + q->c[3]; }",
     False),
    ("union：{ .c = { 1 } }，读 c[1..3]",
     "int probe(void){ union U { int u; char c[4]; } u = { .c = { 1 } }; volatile union U *q = &u; return q->c[1] + q->c[2] + q->c[3]; }",
     False),
    ("含 union 的 struct：{ .t = 1, .c = { 2 } }，z 未列",
     "int probe(void){ struct W { int t; union { int u; char c[4]; }; int z; } w = { .t = 1, .c = { 2 } };"
     " volatile struct W *q = &w; return q->z; }", False),
    ("char 数组：char b[6] = \"ab\"",
     "int probe(void){ char b[6] = \"ab\"; volatile char *q = b; return q[2] + q[3] + q[4] + q[5]; }", False),
    ("函数内 static struct：{ .a = 1 }",
     "int probe(void){ static struct S s = { .a = 1 }; volatile struct S *q = &s; return q->b[0] + q->b[1] + q->b[2]; }", False),
    ("复合字面量连用两次：第二个 { .a = 2 }，b 未列",
     "int probe(void){ volatile struct S *q; q = &(struct S){ .a = 1, .b = { 5, 6, 7 } };"
     " q = &(struct S){ .a = 2 }; return q->b[0] + q->b[1] + q->b[2]; }", False),
    ("复合字面量嵌在 struct 初始化里",
     "int probe(void){ struct P { struct S s; int k; } p = { (struct S){ .a = 3 }, 4 };"
     " volatile struct P *q = &p; return q->s.b[0] + q->s.b[1] + q->s.b[2]; }", False),
    ("二维数组：int m[2][3] = { { 1 } }",
     "int probe(void){ int m[2][3] = { { 1 } }; volatile int (*q)[3] = m; int r = 0;"
     " for(int i = 0; i < 2; i++) for(int j = 0; j < 3; j++) if(i || j) r += q[i][j]; return r; }", False),
]

# 全局 / 静态存储期：(标题, 类型前置, 对象声明, main 里读未列成员的 return 表达式)
GLOBAL = [
    ("全局 struct：{ .a = 1 }，b 未列", S, "struct S g = { .a = 1 };", "q->b[0] + q->b[1] + q->b[2]"),
    ("全局 struct：{ .b[1] = 3 }，其余未列", S, "struct S g = { .b[1] = 3 };", "q->a + q->b[0] + q->b[2]"),
    ("全局 union：{ .u = 1 }，c[1..3] 未列", "union U { int u; char c[4]; };\n", "union U g = { .u = 1 };",
     "q->c[1] + q->c[2] + q->c[3]"),
    ("全局含 union 的 struct：{ .t = 1, .c = { 2 } }，z 未列",
     "struct W { int t; union { int u; char c[4]; }; int z; };\n", "struct W g = { .t = 1, .c = { 2 } };", "q->z"),
    ("全局不初始化：struct S g;", S, "struct S g;", "q->a + q->b[0] + q->b[1] + q->b[2]"),
]


def build():
    """默认取当前源码的规范构建；TRV_CC_BIN 可指定别的二进制（红自证、按提交二分时用）。"""
    from _build_cache import build_host_cc
    return os.environ.get("TRV_CC_BIN") or build_host_cc()


def vm_run(binp, src, name, env):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    if os.path.exists(tf):
        os.remove(tf)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, errors="replace", timeout=300, env=env)
    if c.returncode:
        return None, "编译被拒 rc=%d: %s" % (c.returncode, (c.stderr or "").strip()[-100:])
    v = subprocess.run([VM, tf], capture_output=True, text=True, errors="replace", timeout=300)
    e = v.stderr or ""
    if "exit=" not in e:
        return None, "VM 异常: " + e.strip()[-80:]
    return int(e.split("exit=")[-1].split()[0]) & 0xFF, ""


def main():
    from concurrent.futures import ThreadPoolExecutor
    binp = build()
    env = dict(os.environ)
    env["TRV_CC_STRICT"] = env.get("TRV_CC_STRICT", "1")
    hd = _bootstrap.run_dir()
    # 局部：VM 程序一例一个（dirty(); return probe();）；宿主并编 = 全部 probe 函数 + 一个 main 逐个 EMIT
    items = []                                   # (标题, 是否对照, VM 程序, 宿主用例)
    for k, (title, body, control) in enumerate(LOCAL):
        src = S + DIRTY + body + "int main(void){ dirty(); return probe(); }\n"
        fn = body.replace("int probe(void){", "int probe%d(void){" % k, 1)
        items.append((title, control, src, fn))
    host_local = ("#include <stdio.h>\n#define EMIT(x) printf(\"%d\\n\", (int)(x) & 255)\n"
                  + S + DIRTY + "".join(fn for _, _, _, fn in items)
                  + "int main(void){ int r;\n" + "".join("  dirty(); r = probe%d(); EMIT(r);\n" % k for k in range(len(items)))
                  + "  return 0;\n}\n")
    # 全局：VM 程序一例一个（对象叫 g）；宿主并编 = 各例不同名的对象
    gitems = []
    for k, (title, pre, gdecl, expr) in enumerate(GLOBAL):
        ty = gdecl.split()[0] + " " + gdecl.split()[1]          # 'struct S' / 'union U' / 'struct W'
        src = pre + gdecl + "\nint main(void){ volatile %s *q = &g; return %s + 128; }\n" % (ty, expr)
        gd = gdecl.replace(" g ", " g%d " % k, 1) if " g " in gdecl else gdecl.replace(" g;", " g%d;" % k, 1)
        gitems.append((title, src, pre, gd, "volatile %s *q = &g%d;" % (ty, k), expr))
    prelude_g = S + "union U { int u; char c[4]; };\nstruct W { int t; union { int u; char c[4]; }; int z; };\n"
    cases_g = [Case(prelude_g, gd, bd, ex) for _, _, _, gd, bd, ex in gitems]
    status_g = host_status(cases_g, hd, _bootstrap.inner_jobs(4), base=128)
    cf = os.path.join(hd, "zero_local.c")
    with open(cf, "w", encoding="utf-8") as f:
        f.write(host_local)
    exe = os.path.join(hd, "zero_local")
    r = subprocess.run(["clang", "-std=c11", "-O0", "-w", "-o", exe, cf], capture_output=True, timeout=300)
    if r.returncode:
        print("FAIL 局部宿主 oracle 编不过：%s" % r.stderr.decode("utf-8", "replace")[-300:])
        return 1
    vals = subprocess.run([exe], capture_output=True, timeout=120).stdout.split()
    if len(vals) != len(items):
        print("FAIL 局部宿主 oracle 读数行数 %d ≠ %d" % (len(vals), len(items)))
        return 1
    want_local = [int(v) for v in vals]
    progs = ([(src, "zl%d" % i) for i, (_, _, src, _) in enumerate(items)]
             + [(src, "zg%d" % i) for i, (_, src, _, _, _, _) in enumerate(gitems)])
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        got = list(ex.map(lambda p: vm_run(binp, p[0], p[1], env), progs))
    ok = bad = 0
    for k, (title, control, _, _) in enumerate(items):
        g, why = got[k]
        if g == want_local[k] and g is not None:
            ok += 1
            continue
        bad += 1
        if control:
            print("  FAIL [对照｜%s] 宿主 %d / VM %s —— 对照失效：VM 上这块栈不是脏的，本套件此刻证明不了清零"
                  % (title, want_local[k], why if why else str(g)))
        else:
            print("  FAIL [局部｜%s] 宿主 %d / VM %s —— 未列成员应为 0" % (title, want_local[k], why if why else str(g)))
    for k, (title, _, _, _, _, _) in enumerate(gitems):
        g, why = got[len(items) + k]
        if status_g[k] is None:
            bad += 1
            print("  MISS [全局｜%s] 宿主编不过——用例本身无效" % title)
        elif g == status_g[k]:                    # 两边都是退出码（读数 + 128）
            ok += 1
        else:
            bad += 1
            print("  FAIL [全局｜%s] 宿主 %d / VM %s" % (title, status_g[k] - 128, why if why else str(g)))
    total = ok + bad
    print("trirv_cc 清零契约：%d PASS / %d FAIL（%d 项 = 局部自动存储期 %d，其中对照 1；全局 / 静态存储期 %d）"
          % (ok, bad, total, len(items), len(gitems)))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
