#!/usr/bin/env python3
"""trirv_cc 诚实拒绝契约：经函数指针按值返回聚合体（ADR-48 止血，2026-12-06）。

背景：函数指针的签名不进类型系统（一律 int*），调用点不知道被调返回什么，返回缓冲区（sret）
无从建立。此前值语境要聚合体时，把 a0 当标量静默取回——`struct V (*f)(int) = mk;
struct V v = f(2);` 应得 9、实得 3，零诊断（直接调用 `mk(2)` 正确）。违反蓝图
STD-TRV-LANG-02「零静默错编」。

契约（M2-3a 的声明符文法让函数指针携带签名之前）：调用目标是函数指针、当前上下文要聚合体
按值返回时，必须报错退出、不留产物。M2-3a 根治后，这里的负例转正例。

覆盖：
  - 负例：函数指针的五种形态（局部变量 / 形参 / 结构体成员 / 全局 / typedef）× 值语境
    （初始化、赋值、return、做实参、成员访问、嵌套块、数组元素与成员作目标）；每个负例都先在
    宿主编译器上跑出正确值，证明它是合法 C、被拒的原因确实是这项缺口。
  - 正例不受影响：直接调用返回结构体（初始化 / 赋值 / 做实参 / 成员访问 / 初始化表 / 省略花括号）、
    经函数指针返回标量或结构体指针、经函数指针按值传结构体实参、初始化表里返回标量的函数指针调用。
  - 有意保守拒绝（合法 C，写成显式花括号即可）：花括号省略时，聚合体成员位置上的裸函数指针调用
    ——它既可能整体初始化该成员，也可能只填第一个标量成员；函数指针的返回类型未知，分不出来。

编译器 = trirv_cc（宿主 gcc 构建），产物交 VM 运行。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
NEEDLE = "经函数指针按值返回聚合体"

PRELUDE = """struct V { int x, y, z; };
static struct V mk(int a){ struct V v; v.x = a; v.y = a + 1; v.z = a + 2; return v; }
static int use(struct V v){ return v.x * 100 + v.y * 10 + v.z; }
static int g(int a){ return a * 7; }
static struct V *getp(void){ static struct V t; t.x = 5; return &t; }
"""

# (名字, 期望的进程退出码【宿主编译器实测】, 源码正文)
POS = [
    ("direct_init", 9, "int main(void){ struct V v = mk(2); return v.x + v.y + v.z; }"),
    ("direct_assign", 18, "int main(void){ struct V v; v = mk(5); return v.x + v.y + v.z; }"),
    ("direct_arg", 34, "int main(void){ return use(mk(2)) % 100; }"),
    ("fnptr_scalar_ret", 21, "int main(void){ int (*f)(int) = g; return f(3); }"),
    ("fnptr_struct_ptr_ret", 5,
     "int main(void){ struct V *(*f)(void) = getp; struct V *p = f(); return p->x; }"),
    ("fnptr_struct_arg", 45,
     "int main(void){ struct V v = mk(3); int (*f)(struct V) = use; return f(v) % 100; }"),
    ("direct_member", 2, "int main(void){ return mk(2).x; }"),
    ("direct_deref_target", 4,
     "int main(void){ struct V v; struct V *p = &v; *p = mk(4); return v.x; }"),
    ("direct_array_init", 5,
     "int main(void){ struct V a[2] = { mk(1), mk(2) }; return a[0].x + a[1].z; }"),
    ("direct_elided_member", 6,
     "struct T { struct V v; };\n"
     "int main(void){ struct T t = { mk(2) }; return t.v.x + t.v.z; }"),
    ("flat_list_scalar_fnptr", 7,
     "int main(void){ int (*g2)(int) = g; struct V v = { g2(1) % 5, 2, 3 }; return v.x + v.y + v.z; }"),
    ("nested_list_scalar_fnptr", 12,
     "struct T { struct V v; };\n"
     "int main(void){ int (*g2)(int) = g; struct T t = { { g2(1), 2, 3 } }; return t.v.x + t.v.y + t.v.z; }"),
    ("elided_expr_not_bare_call", 5,
     "struct T { struct V v; };\n"
     "int main(void){ int (*g2)(int) = g; struct T t = { g2(1) % 7, 2, 3 }; return t.v.x + t.v.y + t.v.z; }"),
]
NEG = [
    ("local_init", 9,
     "int main(void){ struct V (*f)(int) = mk; struct V v = f(2); return v.x + v.y + v.z; }"),
    ("param_init", 15,
     "static int call(struct V (*f)(int)){ struct V v = f(4); return v.x + v.y + v.z; }\n"
     "int main(void){ return call(mk); }"),
    ("member_init", 12,
     "struct O { struct V (*mk)(int); };\n"
     "int main(void){ struct O o; o.mk = mk; struct V v = o.mk(3); return v.x + v.y + v.z; }"),
    ("global_init", 9,
     "static struct V (*gp)(int);\n"
     "int main(void){ gp = mk; struct V v = gp(2); return v.x + v.y + v.z; }"),
    ("typedef_init", 9,
     "typedef struct V (*F)(int);\n"
     "int main(void){ F f = mk; struct V v = f(2); return v.x + v.y + v.z; }"),
    ("assign", 9,
     "int main(void){ struct V (*f)(int) = mk; struct V v; v = f(2); return v.x + v.y + v.z; }"),
    ("return_stmt", 6,
     "static struct V id(struct V (*f)(int)){ return f(6); }\n"
     "int main(void){ struct V v = id(mk); return v.x; }"),
    ("arg_to_direct_call", 34,
     "int main(void){ struct V (*f)(int) = mk; return use(f(2)) % 100; }"),
    ("member_access", 2,
     "int main(void){ struct V (*f)(int) = mk; return f(2).x; }"),
    ("deref_call_form", 2,
     "int main(void){ struct V (*f)(int) = mk; struct V v = (*f)(2); return v.x; }"),
    ("union_ret", 4,
     "union U { int a; int b[2]; };\n"
     "static union U mu(int a){ union U u; u.a = a; return u; }\n"
     "int main(void){ union U (*f)(int) = mu; union U u = f(4); return u.a; }"),
    ("nested_block", 9,
     "int main(void){ struct V (*f)(int) = mk; int s = 0;\n"
     "    if(f){ struct V v = f(2); s = v.x + v.y + v.z; } return s; }"),
    ("array_elem_assign", 4,
     "int main(void){ struct V (*f)(int) = mk; struct V a[2]; a[0] = f(1); return a[0].x + a[0].z; }"),
    ("member_assign", 3,
     "struct W { struct V v; int k; };\n"
     "int main(void){ struct V (*f)(int) = mk; struct W w; w.v = f(2); return w.v.y; }"),
    ("typedef_target", 9,
     "typedef struct V Vt;\n"
     "int main(void){ struct V (*f)(int) = mk; Vt v = f(2); return v.x + v.y + v.z; }"),
    ("array_init", 5,
     "int main(void){ struct V (*f)(int) = mk; struct V a[2] = { f(1), f(2) }; return a[0].x + a[1].z; }"),
    ("elided_member", 6,
     "struct T { struct V v; };\n"
     "int main(void){ struct V (*f)(int) = mk; struct T t = { f(2) }; return t.v.x + t.v.z; }"),
    ("elided_member_with_tail", 9,
     "struct W { struct V v; int k; };\n"
     "int main(void){ struct V (*f)(int) = mk; struct W w = { f(2), 7 }; return w.v.x + w.k; }"),
]
# 有意保守拒绝：花括号省略时聚合体成员位置上的裸函数指针调用——它可能整体初始化该成员，也可能只填
# 第一个标量成员；函数指针的返回类型未知，分不出来。合法 C，写成显式花括号（nested_list_scalar_fnptr）即可。
CONS = [
    ("elided_scalar_fnptr_at_agg_member", 12,
     "struct T { struct V v; };\n"
     "int main(void){ int (*g2)(int) = g; struct T t = { g2(1), 2, 3 }; return t.v.x + t.v.y + t.v.z; }"),
]


def run(cmd, timeout=180):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(trv):
    rc, msg = run([VM, trv], 60)
    if "exit=" not in msg:
        return None
    return int(msg.split("exit=")[-1].split()[0]) & 0xff


def host_oracle(cc, src, exe):
    """宿主编译器编译并运行同一份源码，返回进程退出码（合法 C 的正确值）。"""
    rc, msg = run([cc, "-std=c23", "-w", "-o", exe, src], 120)
    if rc != 0:
        return None, msg.strip()[-160:]
    r = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True, timeout=60)
    return r.returncode & 0xff, ""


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

    def put(name, text):
        p = os.path.join(d, name)
        with open(p, "w") as fp:
            fp.write(text)
        return p

    for name, want, body in POS:
        s = put("pos_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        check("正例 %s：宿主 oracle = %d" % (name, want), hval == want,
              "宿主 %r %s" % (hval, herr))
        rc, msg = run([cc, s, trv])
        got = vm_exit(trv) if rc == 0 else None
        check("正例 %s：trirv_cc 编译并在 VM 里得 %d" % (name, want), rc == 0 and got == want,
              "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    for name, want, body in NEG:
        s = put("neg_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        check("负例 %s：是合法 C，宿主 oracle = %d" % (name, want), hval == want,
              "宿主 %r %s" % (hval, herr))
        rc, msg = run([cc, s, trv])
        check("负例 %s：trirv_cc 报错退出、不留产物" % name,
              rc != 0 and NEEDLE in msg and not os.path.exists(trv),
              "rc=%r msg=%r" % (rc, msg.strip()[-240:]))

    for name, want, body in CONS:
        s = put("cons_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        check("保守拒绝 %s：是合法 C，宿主 oracle = %d" % (name, want), hval == want,
              "宿主 %r %s" % (hval, herr))
        rc, msg = run([cc, s, trv])
        check("保守拒绝 %s：trirv_cc 报错退出、不留产物（有意为之，见文件头）" % name,
              rc != 0 and NEEDLE in msg and not os.path.exists(trv),
              "rc=%r msg=%r" % (rc, msg.strip()[-240:]))

    print("trirv_cc 经函数指针按值返回聚合体（诚实拒绝）：正例 %d / 负例 %d / 保守拒绝 %d，共 %d PASS / %d FAIL"
          % (len(POS), len(NEG), len(CONS), ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
