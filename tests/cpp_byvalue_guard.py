#!/usr/bin/env python3
"""0.1.42 类值形参语义守卫：用户拷贝构造/析构类不得静默 C 结构复制。

背景：C 签名 struct T p 的按值复制不会调用用户 copy ctor，也没有参数
作用域 dtor（探针 5 vs clang 50）。在 ABI 级 pointer-arg + 局部
copy ctor + 参数 dtor 实现前，前端必须明确拒绝，而不是静默错值。

覆盖：
  - 普通类按值传参：接受且结果正确；
  - 用户拷贝构造类按值传参：E0 拒绝；
  - 用户析构类按值传参：E0 拒绝；
  - 普通拷贝初始化 T b = a（非形参）：仍接受，copy ctor 生效；
  - 局部构造 W w(a) 的 CtorStmt 路径：同样拒绝（不可绕过）。
"""
import glob
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PY = os.path.join(ROOT, "cpp", "transpiler.py")
CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

CASES = [
    ("plain_value_ok", """
class P { public: int x; int y; P(int a, int b) { x = a; y = b; }
    int get() { return x + y; } };
int take(P p) { return p.get(); }
int main() { P a(3, 4); return take(a); }
""", 7),
    ("user_copy_byvalue_reject", """
class T { int t; public: T(int v) { t = v; }
    T(const T& o) { t = o.t * 10; } int get() { return t; } };
int take(T x) { return x.get(); }
int main() { T a(5); return take(a); }
""", "REJECT"),
    ("user_dtor_byvalue_reject", """
class D { int v; public: D(int x) { v = x; } ~D() { v = 0; }
    int get() { return v; } };
int take(D x) { return x.get(); }
int main() { D a(5); return take(a); }
""", "REJECT"),
    ("copy_init_still_ok", """
class T { int t; public: T(int v) { t = v; }
    T(const T& o) { t = o.t * 10; } int get() { return t; } };
int main() { T a(5); T b = a; return b.get(); }
""", 50),
    ("ctorstmt_value_reject", """
class T { int t; public: T(int v) { t = v; }
    T(const T& o) { t = o.t * 10; } int get() { return t; } };
class W { public: W(T v) { } };
int main() { T a(5); W w(a); return 0; }
""", "REJECT"),
]


def build_cport(out):
    binp = os.path.join(out, "tricpp")
    srcs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "*.c")))
    srcs += [os.path.join(ROOT, "cc", "type.c"), os.path.join(ROOT, "cc", "arena.c"),
             os.path.join(ROOT, "cc", "hir.c")]
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I",
                        os.path.join(ROOT, "cpp", "c"), "-I", os.path.join(ROOT, "cc"), "-o", binp] + srcs,
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        raise SystemExit(f"cport 构建失败: {r.stderr[:300]}")
    return binp


def main():
    out = _bootstrap.project_tmp("cpp_byvalue_guard")
    os.makedirs(out, exist_ok=True)
    cport = build_cport(out)
    passed = 0
    for name, src, want in CASES:
        cpp = os.path.join(out, name + ".cpp")
        cfile = os.path.join(out, name + ".c")
        trv = os.path.join(out, name + ".trv")
        with open(cpp, "w") as fp:
            fp.write(src)
        p = subprocess.run([sys.executable, PY, cpp, cfile],
                           capture_output=True, text=True, cwd=ROOT,
                           timeout=60)
        if want == "REJECT":
            ok = p.returncode != 0 and "E0" in (p.stderr or "") and \
                 "按值" in (p.stderr or "")
            pc = subprocess.run([cport, cpp, cfile],
                                capture_output=True, text=True, cwd=ROOT,
                                timeout=60)
            ok = ok and pc.returncode != 0 and "E0" in (pc.stderr or "") \
                and "按值" in (pc.stderr or "")
            print(f"  [{'PASS' if ok else 'FAIL'}] {name}: "
                  f"py={'rej' if p.returncode else 'acc'} "
                  f"c={'rej' if pc.returncode else 'acc'}")
            passed += 1 if ok else 0
            continue
        if p.returncode != 0:
            print(f"  [FAIL] {name}: {(p.stderr or '').strip()[:120]}")
            continue
        c = subprocess.run([CC, cfile, trv], capture_output=True, text=True,
                           cwd=ROOT, timeout=60)
        if c.returncode != 0:
            print(f"  [FAIL] {name}: cc {(c.stdout + c.stderr)[:120]}")
            continue
        v = subprocess.run([VM, trv], capture_output=True, text=True,
                           cwd=ROOT, timeout=60)
        got = v.stderr.split("exit=")[-1].split()[0] if "exit=" in v.stderr else "?"
        ok = got == str(want)
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}: exit={got} want={want}")
        passed += 1 if ok else 0
    print(f"类值形参语义守卫：{passed}/{len(CASES)}")
    return 0 if passed == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
