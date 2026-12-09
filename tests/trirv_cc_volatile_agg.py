#!/usr/bin/env python3
"""trirv_cc 带限定符聚合体契约（DEF-QUAL-AGG-01 回归，2026-12-09）。

宿主 gcc 构建 trirv_cc，再用它编译 C 夹具并交给 VM 执行——测的是**生成代码的语义**；期望值取宿主实测。

缺陷：布局表反查 struct_of(Type*) 按 Type 指针恒等，而限定形态（type_qualified）是**共享 sdef 的
浅拷贝**——`volatile struct P` 成员 / 变量的语义类型与布局表里那份不是同一个指针，反查落空。
  - B2-a（9d9cb46）把聚合体目标判定从类型串改成只认 Type* 之后：volatile 聚合体的括号初始化被当成
    标量，只填第一个成员（成员 / 局部 / 全局三种位置都错），链式设计器 `.p.y` 直接报 unknown field。
    基线 8bb701f 全对。差分语料 / L3 / 锁 / 10 套定向都没有 volatile 聚合体，全部放过。
  - 更早（C2-a 起按指针恒等）就有的同根错编：volatile 结构体按值传参、作返回类型、用调用返回值初始化。
修法：struct_of 按聚合体定义（TypeStruct）恒等反查。

覆盖：volatile 聚合体成员与变量的括号初始化（设计器 / 链式 / 复合字面量 / 数组 / 嵌套 / 指针写入 /
typedef）；按值传参与返回；以及不许被破坏的邻接形态（volatile 联合、volatile 数组成员、普通赋值）。
不在内：const 成员（本编译器不把 const 记进成员类型，走不到这条路）。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    from _build_cache import build_host_cc
    return build_host_cc()


def compile_run(binp, name, src, want_exit, want_reject=False):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=180)
    if want_reject:
        if c.returncode == 0:
            return False, "compile accepted (want reject)"
        return True, "rejected"
    if c.returncode != 0:
        return False, f"compile rc={c.returncode}: {c.stderr.strip()[:100]}"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=180)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:80]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return (got == want_exit), f"exit={got} want={want_exit}"


PQ = 'struct P { int x; int y; };\nstruct V { volatile struct P p; int k; };\n'
MK = PQ + 'struct P mk(int v){ struct P r; r.x = v; r.y = v + 1; return r; }\n'

CASES = [
    # 一、volatile 聚合体成员的括号初始化（B2-a 回归）
    ("m_local_braces",
     PQ + """
int main(void){ struct V v = { { 1, 2 }, 3 }; return v.p.x + v.p.y + v.k; }
""",
     6, False),
    ("m_global_braces",
     PQ + """
struct V g = { { 1, 2 }, 3 };
int main(void){ return g.p.x + g.p.y + g.k; }
""",
     6, False),
    ("m_designator",
     PQ + """
int main(void){ struct V v = { .p = { 4, 5 }, .k = 6 }; return v.p.x + v.p.y + v.k; }
""",
     15, False),
    ("m_chained_designator",
     PQ + """
int main(void){ struct V v = { .p.y = 5, .k = 6 }; return v.p.x + v.p.y + v.k; }
""",
     11, False),
    ("m_compound_stmt",
     PQ + """
int main(void){ struct V v; v = (struct V){ { 4, 5 }, 6 }; return v.p.x + v.p.y + v.k; }
""",
     15, False),
    ("m_compound_arg",
     PQ + """
int f(struct V a){ return a.p.x + a.p.y + a.k; }
int main(void){ return f((struct V){ { 4, 5 }, 6 }); }
""",
     15, False),
    ("m_outer_array",
     PQ + """
struct V a[2] = { { { 1, 2 }, 3 }, { { 4, 5 }, 6 } };
int main(void){ return a[0].p.x + a[0].p.y + a[1].p.x + a[1].p.y + a[1].k; }
""",
     18, False),
    ("m_nested_volatile",
     PQ + """
struct W { volatile struct V v; int z; };
int main(void){ struct W w = { { { 1, 2 }, 3 }, 4 }; return w.v.p.x + w.v.p.y + w.v.k + w.z; }
""",
     10, False),
    ("m_ptr_write",
     PQ + """
int main(void){ volatile struct V v; volatile struct V *pv = &v; *pv = (struct V){ { 1, 2 }, 3 }; return v.p.x + v.p.y + v.k; }
""",
     6, False),
    # 二、volatile 聚合体变量的括号初始化（B2-a 回归）
    ("v_local_braces",
     PQ + """
int main(void){ volatile struct P vp = { 3, 4 }; return vp.x + vp.y; }
""",
     7, False),
    ("v_global_braces",
     PQ + """
volatile struct P g = { 3, 4 };
int main(void){ return g.x + g.y; }
""",
     7, False),
    ("v_designator",
     PQ + """
int main(void){ volatile struct P vp = { .y = 4 }; return vp.x + vp.y; }
""",
     4, False),
    ("v_typedef",
     PQ + """
typedef struct P T;
int main(void){ volatile T t = { 7, 8 }; return t.x + t.y; }
""",
     15, False),
    ("v_ptr_deref_init",
     PQ + """
volatile struct P g = { 2, 3 };
int main(void){ volatile struct P *p = &g; return p->x + p->y; }
""",
     5, False),
    # 三、volatile 结构体按值传参 / 返回（基线即错，同一根因）
    ("v_arg_by_value",
     MK + """
int f(struct P a){ return a.x + a.y; }
int main(void){ volatile struct P vp = { 3, 4 }; return f(vp); }
""",
     7, False),
    ("v_param_by_value",
     PQ + """
int f(volatile struct P a){ return a.x + a.y; }
int main(void){ struct P w = { 5, 6 }; return f(w); }
""",
     11, False),
    ("v_ret_type",
     PQ + """
volatile struct P rk(void){ volatile struct P r = { 1, 2 }; return r; }
int main(void){ volatile struct P vp = rk(); return vp.x + vp.y; }
""",
     3, False),
    ("v_call_return_init",
     MK + """
int main(void){ volatile struct P vp = mk(9); return vp.x + vp.y; }
""",
     19, False),
    # 四、不许被破坏的邻接形态
    ("m_volatile_union",
     """union U { int a; int b; };
struct Q { volatile union U u; int k; };
int main(void){ struct Q q = { { 7 }, 8 }; q.u.b = 9; return q.u.a + q.k; }
""",
     17, False),
    ("m_volatile_array_member",
     """struct A { volatile int a[3]; int k; };
int main(void){ struct A s = { { 1, 2, 3 }, 4 }; return s.a[0] + s.a[1] + s.a[2] + s.k; }
""",
     10, False),
    ("v_local_array",
     PQ + """
int main(void){ volatile struct P a[2] = { { 1, 2 }, { 3, 4 } }; return a[0].x + a[0].y + a[1].x + a[1].y; }
""",
     10, False),
    ("v_global_array",
     PQ + """
volatile struct P g[2] = { { 1, 2 }, { 3, 4 } };
int main(void){ return g[0].x + g[0].y + g[1].x + g[1].y; }
""",
     10, False),
    ("v_compound_stmt",
     PQ + """
int main(void){ volatile struct P vp; vp = (volatile struct P){ 5, 6 }; return vp.x + vp.y; }
""",
     11, False),
    ("v_assign_plain",
     PQ + """
int main(void){ struct P w = { 5, 6 }; volatile struct P vp; vp = w; return vp.x + vp.y; }
""",
     11, False),
    ("v_call_return",
     MK + """
int main(void){ volatile struct P vp; vp = mk(7); return vp.x + vp.y; }
""",
     15, False),
    ("v_partial_zero",
     PQ + """
int main(void){ volatile struct P vp = { 9 }; return vp.x + vp.y; }
""",
     9, False),
    ("v_union_braces",
     """union U { int a; int b; };
int main(void){ volatile union U u = { 7 }; u.b = 8; return u.a; }
""",
     8, False),
    ("plain_control",
     """struct P { int x; int y; };
int main(void){ struct P v = { 1, 2 }; return v.x + v.y; }
""",
     3, False),
]


def main():
    binp = build()
    ok = 0
    for name, src, want, reject in CASES:
        good, msg = compile_run(binp, name, src, want, reject)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    print(f"带限定符聚合体契约：{ok} PASS / {len(CASES)-ok} FAIL")
    return 0 if ok == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
