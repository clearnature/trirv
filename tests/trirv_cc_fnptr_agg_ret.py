"""trirv_cc 经函数指针按值返回聚合体（M2-3a B2 根治，2026-12-07；前身为 ADR-48 止血门禁）。

背景：函数指针的签名曾不进类型系统（一律 int*），调用点不知道被调返回什么，返回缓冲区（sret）无从
建立——`struct V (*f)(int) = mk; struct V v = f(2);` 应得 9、实得 3，零诊断。ADR-48 先把它改成报错
（止血，03bb00b）；M2-3a B1 的声明符文法让函数指针带完整签名，B2 在调用点按被调的函数类型建立返回
缓冲区，经函数指针返回聚合体与直接调用走同一套。本门禁的 18 个负例与 1 个保守拒绝因此转正例。

契约：
  - 正例：每个程序先在宿主编译器上跑出正确值（期望值现测，不写死），trirv_cc 必须接受它、产物在 VM
    上的退出码与宿主相同。覆盖函数指针的五种形态（局部变量 / 形参 / 结构体成员 / 全局 / typedef）
    × 值语境（初始化、赋值、return、做实参、成员访问、嵌套块、数组元素与成员作目标、初始化表、
    省略花括号），以及止血当时查不到的三处：被调函数定义在后面、没见过原型时的做实参语境；省略花括号
    的聚合体成员之后带尾项；结果被丢弃（带金丝雀验证不破坏邻居）。
  - 强转：强转到函数指针类型再调用（((struct V (*)(int))q)(2)，q 是 void *）是合法 C，类型名里的抽象
    声明符带签名——按正例验证。
  - 负例：被调对象的类型里没有函数签名（直接拿 void * 当函数调——C 里是未定义行为），值语境要聚合体
    必须报错退出、不留产物——不能回到把 a0 当标量取回的静默错编。

编译器 = trirv_cc（宿主 gcc 构建），产物交 VM 运行。TRV_CC_BIN 可换成别的编译器二进制（对基线跑红用）。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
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
# 止血时期的 18 个负例 + 1 个保守拒绝（期望值 = 宿主实测）
NEG_TO_POS = [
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
    ("elided_scalar_fnptr_at_agg_member", 12,
     "struct T { struct V v; };\n"
     "int main(void){ int (*g2)(int) = g; struct T t = { g2(1), 2, 3 }; return t.v.x + t.v.y + t.v.z; }"),
]
# 止血当时查不到的三处（当时是静默错编），现在必须是正确代码
RESIDUAL = [
    ("late_proto_arg", 34,
     "static int use2(struct V v);\n"
     "int main(void){ struct V (*f)(int) = mk; return use2(f(2)) % 100; }\n"
     "static int use2(struct V v){ return v.x * 100 + v.y * 10 + v.z; }"),
    ("discarded_canary", 89,
     "int main(void){ struct V (*f)(int) = mk; struct V c; c.x = 3; c.y = 4; c.z = 5; f(9);\n"
     "  return c.x * 100 + c.y * 10 + c.z; }"),
    ("discarded_array_canary", 6,
     "int main(void){ struct V (*f)(int) = mk; struct V a[3]; int i; for(i = 0; i < 3; i++) a[i] = mk(i);\n"
     "  f(9); return a[0].x * 100 % 256 + a[1].y + a[2].z; }"),
    ("two_calls_one_expr", 9,
     "static int add(struct V a, struct V b){ return a.x + b.z; }\n"
     "int main(void){ struct V (*f)(int) = mk; return add(f(2), f(5)) % 100; }"),
    ("fnptr_array_elem_call", 14,
     "static struct V mk2(int a){ struct V v; v.x = a * 2; v.y = 0; v.z = 0; return v; }\n"
     "int main(void){ struct V (*tab[2])(int) = {mk, mk2}; struct V a = tab[0](3), b = tab[1](3);\n"
     "  return a.x + b.x + a.z + b.z; }"),
]
# 强转到函数指针类型再调用（合法 C；类型名里的抽象声明符带签名）
CAST = [
    ("cast_target_init", 2,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; struct V v = ((struct V (*)(int))q)(2); return v.x; }"),
    ("cast_target_assign", 3,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; struct V v; v = ((struct V (*)(int))q)(2); return v.y; }"),
    ("cast_target_discarded", 6,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; struct V v = mk(1);\n"
     "  ((struct V (*)(int))q)(2); return v.x + v.y + v.z; }"),
    ("cast_typedef_alias", 7,
     "typedef struct V (*F)(int);\n"
     "int main(void){ struct V (*f)(int) = mk; void *q = f; struct V v = ((F)q)(2); return v.y + v.z; }"),
]
# 被调对象的类型里没有函数签名：拿 void * 当函数调（C 里是未定义行为）。值语境要聚合体必须报错。
NEEDLE = "no function type where a struct/union value is required"
NEG = [
    ("void_ptr_call_init", 2,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; struct V v = q(2); return v.x; }"),
    ("void_ptr_call_assign", 3,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; struct V v; v = q(2); return v.y; }"),
    ("void_ptr_call_arg", 34,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; return use(q(2)) % 100; }"),
    ("void_ptr_call_member", 2,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; return q(2).x; }"),
    ("void_ptr_call_return", 6,
     "static struct V id(void *q){ return q(6); }\n"
     "int main(void){ struct V (*f)(int) = mk; struct V v = id(f); return v.x; }"),
    ("void_ptr_call_nested", 9,
     "int main(void){ struct V (*f)(int) = mk; void *q = f; int s = 0;\n"
     "  if(q){ struct V v = q(2); s = v.x + v.y + v.z; } return s; }"),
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

    def positive(name, want, body, tag):
        s = put("%s_%s.c" % (tag, name), PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        check("正例 %s：宿主 oracle = %d" % (name, want), hval == want,
              "宿主 %r %s" % (hval, herr))
        rc, msg = run([cc, s, trv])
        got = vm_exit(trv) if rc == 0 else None
        check("正例 %s：trirv_cc 编译并在 VM 里得 %d" % (name, want), rc == 0 and got == hval,
              "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    for name, want, body in POS:
        positive(name, want, body, "pos")
    for name, want, body in NEG_TO_POS:
        positive(name, want, body, "flip")
    for name, want, body in RESIDUAL:
        positive(name, want, body, "resid")
    for name, want, body in CAST:
        positive(name, want, body, "cast")

    for name, want, body in NEG:
        s = put("neg_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        check("负例 %s：宿主也拒绝（未定义行为的写法）" % name, hval is None, "宿主 %r" % hval)
        rc, msg = run([cc, s, trv])
        check("负例 %s：trirv_cc 报错退出、不留产物" % name,
              rc != 0 and NEEDLE in msg and not os.path.exists(trv),
              "rc=%r msg=%r" % (rc, msg.strip()[-240:]))

    print("trirv_cc 经函数指针按值返回聚合体（根治）：原正例 %d / 止血负例转正 %d / 残留三处等 %d / 强转 %d / 无签名负例 %d，共 %d PASS / %d FAIL"
          % (len(POS), len(NEG_TO_POS), len(RESIDUAL), len(CAST), len(NEG), ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
