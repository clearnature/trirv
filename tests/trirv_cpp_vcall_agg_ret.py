#!/usr/bin/env python3
"""C++ 前端 × trirv_cc：虚函数经基类指针按值返回类对象（ADR-48 止血的 C++ 侧核查，2026-12-06）。

背景：trirv_cc 里函数指针的签名不进类型系统，经函数指针按值返回聚合体时没有返回缓冲区
（见 tests/trirv_cc_fnptr_agg_ret.py）。C++ 前端把「虚函数返回类对象、经基类指针调用」降级成
`v = (*(struct B_v **)b)->mk(b, 2);`——正是这个形态。实测（期望值取 clang++）：栈对象经基类
指针调用应得 9，trirv_cc 编出的程序在 VM 里得 1；`new` 出来的对象应得 24，实得 8，都没有诊断。
现有语料里没有这类用例，门禁一直没碰到。成员函数指针与普通函数指针在 C++ 子集里解析期就拒绝，
不涉及。

契约（M2-3a 根治前）：这类降级 C 必须被 trirv_cc 拒绝、不留产物（不再静默算错）；非虚的成员
函数直接调用返回类对象不受影响。M2-3a 让函数指针携带签名后，这里的负例转正例（期望 9 / 24）。

管线：cpp/transpiler.py（降级 C）→ 宿主 gcc 构建的 trirv_cc → C VM。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc, ensure_trvo

ROOT = _bootstrap._R
CPP = os.path.join(ROOT, "cpp", "transpiler.py")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBC_SRC = os.path.join(ROOT, "cc", "trirv_libc.c")
NEEDLE = "经函数指针按值返回聚合体"

PRELUDE = """struct V { int x, y, z; };
class B { public: virtual V mk(int a) = 0; };
class D : public B { public: V mk(int a) { V v; v.x = a; v.y = a + 1; v.z = a + 2; return v; } };
"""
# (名字, clang++ 的退出码, main, 需要 libc)
NEG = [
    ("vcall_stack_base_ptr", 9, "int main() { D d; B *b = &d; V v = b->mk(2); return v.x + v.y + v.z; }", False),
    ("vcall_new_base_ptr", 24, "int main() { B *b = new D; V v = b->mk(7); return v.x + v.y + v.z; }", True),
]
POS = [
    ("direct_member_call", 15,
     "struct V { int x, y, z; };\n"
     "struct D { V mk(int a) { V v; v.x = a; v.y = a + 1; v.z = a + 2; return v; } };\n"
     "int main() { D d; V v = d.mk(4); return v.x + v.y + v.z; }"),
]


def run(cmd, cwd=ROOT, timeout=180):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(trv):
    rc, msg = run([VM, trv], timeout=60)
    if "exit=" not in msg:
        return None
    return int(msg.split("exit=")[-1].split()[0]) & 0xff


def find_cxx():
    from shutil import which
    for c in ("clang++", "c++"):
        if which(c):
            return c
    return None


def main():
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()   # TRV_CC_BIN：换一个编译器二进制（对基线跑红用）
    d = _bootstrap.run_dir()
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:260]))

    cxx = find_cxx()
    libc = os.path.join(ROOT, "tmp", "trirv_libc.trvo")

    def build(name, src, need_libc):
        cppf = os.path.join(d, name + ".cpp")
        cf = os.path.join(d, name + ".c")
        trv = os.path.join(d, name + ".trv")
        with open(cppf, "w") as fp:
            fp.write(src)
        for p in (trv,):
            if os.path.exists(p):
                os.remove(p)
        link = []
        if need_libc:
            _, r = ensure_trvo(libc, LIBC_SRC)
            assert r is None or r.returncode == 0, "libc trvo 构建失败"
            link = ["-l", libc]
        return cppf, cf, trv, link

    for name, want, body, need_libc in NEG:
        cppf, cf, trv, link = build(name, PRELUDE + body + "\n", need_libc)
        if cxx:
            exe = os.path.join(d, name + ".host")
            rc, msg = run([cxx, "-std=c++23", "-w", "-o", exe, cppf])
            hv = subprocess.run([exe], cwd=d, capture_output=True, timeout=60).returncode & 0xff if rc == 0 else None
            check("负例 %s：是合法 C++，clang++ oracle = %d" % (name, want), hv == want,
                  "clang++ %r %s" % (hv, msg.strip()[-160:]))
        rc, msg = run([sys.executable, CPP, cppf, cf])
        check("负例 %s：C++ 前端降级成功（命中后才轮到后端）" % name, rc == 0, msg.strip()[-200:])
        rc, msg = run([cc, cf, trv] + link)
        check("负例 %s：trirv_cc 报错退出、不留产物" % name,
              rc != 0 and NEEDLE in msg and not os.path.exists(trv),
              "rc=%r msg=%r" % (rc, msg.strip()[-240:]))

    for name, want, src in POS:
        cppf, cf, trv, link = build(name, src + "\n", False)
        if cxx:
            exe = os.path.join(d, name + ".host")
            rc, msg = run([cxx, "-std=c++23", "-w", "-o", exe, cppf])
            hv = subprocess.run([exe], cwd=d, capture_output=True, timeout=60).returncode & 0xff if rc == 0 else None
            check("正例 %s：clang++ oracle = %d" % (name, want), hv == want, "clang++ %r" % hv)
        rc, msg = run([sys.executable, CPP, cppf, cf])
        rc2, msg2 = run([cc, cf, trv]) if rc == 0 else (1, msg)
        got = vm_exit(trv) if rc2 == 0 else None
        check("正例 %s：降级 + trirv_cc 编译并在 VM 里得 %d" % (name, want), rc == 0 and rc2 == 0 and got == want,
              "降级 rc=%r 编译 rc=%r vm=%r %s" % (rc, rc2, got, (msg + msg2).strip()[-200:]))

    print("C++ 前端 × trirv_cc：虚函数按值返回类对象（诚实拒绝）：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
