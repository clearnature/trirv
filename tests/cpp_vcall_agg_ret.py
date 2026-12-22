"""C++ 前端 × trirv_cc：虚函数经基类指针按值返回类对象（M2-3a B2 根治的 C++ 侧验收，2026-12-07）。

背景：trirv_cc 里函数指针的签名曾不进类型系统，经函数指针按值返回聚合体时没有返回缓冲区
（见 tests/cc_fnptr_agg_ret.py）。C++ 前端把「虚函数返回类对象、经基类指针调用」降级成
`v = (*(struct B_v **)b)->mk(b, 2);`——正是这个形态。实测（期望值取 clang++）：栈对象经基类
指针调用应得 9，trirv_cc 编出的程序在 VM 里曾得 1；`new` 出来的对象应得 24，实得 8，都没有诊断。
ADR-48 先把这类降级 C 改成报错（止血）；M2-3a B1 的声明符文法让虚表槽位带完整签名，B2 在调用点按
被调的函数类型建立返回缓冲区。C++ 前端本就发出带签名的槽位声明符，根治不需要改前端、降级 C 不变。

契约：这些程序降级后必须被 trirv_cc 接受，产物在 VM 上的退出码等于 clang++ 编译运行的退出码
（期望值每次现跑 clang++ 取）。非虚的成员函数直接调用返回类对象照常。

管线（W3.6）：冻结的降级 C（W3.6 一次性快照）→ 宿主 gcc 构建的 trirv_cc → C VM。
TRV_CC_BIN 可换编译器二进制。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc, ensure_trvo
from _frozen_frontend import snapshot

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBC_SRC = os.path.join(ROOT, "cc", "libc.c")

PRELUDE = """struct V { int x, y, z; };
class B { public: virtual V mk(int a) = 0; };
class D : public B { public: V mk(int a) { V v; v.x = a; v.y = a + 1; v.z = a + 2; return v; } };
class E : public B { public: V mk(int a) { V v; v.x = a * 10; v.y = 0; v.z = a; return v; } };
"""
# (名字, 入库时 clang++ 的退出码【每次运行再对 clang++ 复核】, main, 需要 libc)
CASES = [
    ("vcall_stack_base_ptr", 9, "int main() { D d; B *b = &d; V v = b->mk(2); return v.x + v.y + v.z; }", False),
    ("vcall_new_base_ptr", 24, "int main() { B *b = new D; V v = b->mk(7); return v.x + v.y + v.z; }", True),
    ("vcall_assign", 18, "int main() { D d; B *b = &d; V v; v = b->mk(5); return v.x + v.y + v.z; }", False),
    ("vcall_member_access", 3, "int main() { D d; B *b = &d; return b->mk(2).y; }", False),
    ("vcall_two_targets", 31,
     "int use(V v) { return v.x + v.y + v.z; }\n"
     "int main() { D d; E e; B *b = &d; int s = use(b->mk(2)); b = &e; s += use(b->mk(2)); return s; }", False),
    ("vcall_discarded_canary", 89,
     "int main() { D d; B *b = &d; V c; c.x = 3; c.y = 4; c.z = 5; b->mk(9);\n"
     "  return c.x * 100 % 256 + c.y * 10 + c.z; }", False),
    ("direct_member_call", 15,
     "struct V { int x, y, z; };\n"
     "struct D { V mk(int a) { V v; v.x = a; v.y = a + 1; v.z = a + 2; return v; } };\n"
     "int main() { D d; V v = d.mk(4); return v.x + v.y + v.z; }", False),
]
# 前 6 个用 PRELUDE；最后一个自带定义
NO_PRELUDE = {"direct_member_call"}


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

    frozen_c = snapshot().get("vcall_agg_ret_c", {})
    for name, want, body, need_libc in CASES:
        src = body if name in NO_PRELUDE else PRELUDE + body
        cppf, cf, trv, link = build(name, src + "\n", need_libc)
        if cxx:
            exe = os.path.join(d, name + ".host")
            rc, msg = run([cxx, "-std=c++23", "-w", "-o", exe, cppf])
            hv = subprocess.run([exe], cwd=d, capture_output=True, timeout=60).returncode & 0xff if rc == 0 else None
            check("正例 %s：clang++ oracle = %d" % (name, want), hv == want,
                  "clang++ %r %s" % (hv, msg.strip()[-160:]))
        ctext = frozen_c.get(name)
        if ctext is None:
            check("正例 %s：冻结降级 C 存在" % name, False, "frontend-frozen 缺条目")
            continue
        with open(cf, "w") as fp:
            fp.write(ctext)
        rc, msg = 0, ""
        rc2, msg2 = run([cc, cf, trv] + link)
        got = vm_exit(trv) if rc2 == 0 else None
        check("正例 %s：冻结降级 C + trirv_cc 编译并在 VM 里得 %d" % (name, want),
              rc2 == 0 and got == want,
              "编译 rc=%r vm=%r %s" % (rc2, got, (msg + msg2).strip()[-200:]))

    print("C++ 前端 × trirv_cc：虚函数经基类指针按值返回类对象（根治）：%d 例，共 %d PASS / %d FAIL"
          % (len(CASES), ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
