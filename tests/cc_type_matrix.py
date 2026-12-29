#!/usr/bin/env python3
"""trirv_cc 类型变体矩阵——括号初始化 × 类型变体（DEF-QUAL-AGG-01 / DEF-CL-CTX-01 的教训，2026-12-09）。

宿主 gcc 构建 trirv_cc，再用它编译 C 夹具并交给 VM 执行——测的是**生成代码的语义**；期望值取宿主实测
（宿主编不过的 4 例是 TriRV 专有类型与 _Alignas(18)，期望值手写）。

为什么要有这套：把「类型串判定」换成「Type* 语义判定」时，语料代表「写过的类型」，不代表类型空间。
M3-3b B2-a 的差分 44/44 逐字节相同 + L3 + 锁全绿，却带着两个静默错编（volatile 聚合体的括号初始化只填
第一个成员；语句位置的带设计器复合字面量报 unknown field）。按「形态」出题才会撞到这类缺口。

矩阵维度：限定（volatile）/ 别名（结构体别名、匿名结构体别名、数组别名、成员别名）/ 作用域（块内同名
标签遮蔽、两个同布局的结构体、先声明后定义）/ 联合（首成员、设计器、嵌套结构、结构体里的联合成员）/
数组（二维、扁平、三维部分、结构体数组、联合数组、指针数组、函数指针数组、结构体二维数组、指向数组的
指针、空首维、空中间维、柔性成员、数组设计器）/ 成员种类（各整型、枚举、__tbool、__tint2、__tint、_Bool、
_BitInt、函数指针、结构体指针、_Complex、_Alignas、结构体数组、字符数组、二维字符数组、volatile / const
标量、_Static_assert）/ 标量目标的花括号 / 复合字面量（别名、二维数组、联合、嵌套、成员初值）/ 跨函数
（用调用返回值初始化、用另一个聚合体初始化、成员与成员数组由调用返回值初始化）。
不在内：匿名成员的括号初始化（既有缺陷 DEF-INIT-ANON-01/02，另行处理）。
用例表来源：tmp/routeb/m23b/tvm.py（生成脚本 gen_matrix.py）；改动用例请同步两处。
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


CASES = [
    ("typedef_struct_var",
     """
struct P { int x; int y; };
typedef struct P T;
int main(void){ T t = { 3, 4 }; return t.x + t.y; }
""",
     7, False),
    ("typedef_anon_struct",
     """
typedef struct { int x; int y; } T;
T g = { 1, 2 };
int main(void){ T t = { 3, 4 }; return t.x + t.y + g.x + g.y; }
""",
     10, False),
    ("typedef_array_alias",
     """
typedef int A[3];
int main(void){ A a = { 1, 2, 3 }; a[1] = 5; return a[0] + a[1] + a[2]; }
""",
     9, False),
    ("typedef_member",
     """
typedef struct { int x; int y; } T;
struct S { T t; int k; };
int main(void){ struct S s = { { 1, 2 }, 3 }; return s.t.x + s.t.y + s.k; }
""",
     6, False),
    ("shadow_local_tag",
     """
struct S { int a; };
int main(void){ struct S { int b[2]; int c; }; struct S s = { { 1, 2 }, 3 }; return s.b[0] + s.b[1] + s.c; }
""",
     6, False),
    ("shadow_global_local",
     """
struct S { int a; } g = { 7 };
int main(void){ struct S { int b[2]; int c; }; struct S s = { { 1, 2 }, 3 }; return s.b[0] + s.b[1] + s.c + g.a; }
""",
     13, False),
    ("shadow_both_init",
     """
struct S { int a[2]; };
struct S G = { { 5, 6 } };
int main(void){ struct S G2 = { { 1, 2 } }; struct S { int b; int c; } L = { 3, 4 }; return G.a[0] + G.a[1] + G2.a[0] + G2.a[1] + L.b + L.c; }
""",
     21, False),
    ("two_structs_same_layout",
     """
struct A { int x; int y; };
struct B { int x; int y; };
int main(void){ struct A a = { 1, 2 }; struct B b = { 3, 4 }; return a.x + a.y + b.x + b.y; }
""",
     10, False),
    ("forward_then_def",
     """
struct F;
struct F *fp;
struct F { int x; int y; };
int main(void){ struct F f = { 1, 2 }; fp = &f; return f.x + f.y + fp->x; }
""",
     4, False),
    ("union_first_member",
     """
union U { int a; int b[2]; };
int main(void){ union U u = { 7 }; return u.a; }
""",
     7, False),
    ("union_designated",
     """
union U { int a; int b; };
int main(void){ union U u = { .b = 9 }; return u.b; }
""",
     9, False),
    ("union_nested_struct",
     """
union U { int a; struct { int x; int y; } s; };
int main(void){ union U u = { .s = { 1, 2 } }; return u.s.x + u.s.y; }
""",
     3, False),
    ("struct_with_union_mem",
     """
union U { int a; int b; };
struct S { int k; union U u; };
int main(void){ struct S s = { 1, { 2 } }; s.u.b = 3; return s.k + s.u.a; }
""",
     4, False),
    ("array_2d",
     """
int main(void){ int a[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } }; return a[0][1] + a[1][2]; }
""",
     8, False),
    ("array_2d_flat",
     """
int main(void){ int a[2][2] = { 1, 2, 3, 4 }; return a[0][1] + a[1][0]; }
""",
     5, False),
    ("array_3d_partial",
     """
int main(void){ int a[2][2][2] = { { { 1 } }, { { 2, 3 } } }; return a[0][0][0] + a[1][0][1] + a[1][1][0]; }
""",
     4, False),
    ("array_of_struct",
     """
struct P { int x; int y; };
int main(void){ struct P a[3] = { { 1, 2 }, { 3 } }; return a[0].x + a[0].y + a[1].x + a[2].x; }
""",
     6, False),
    ("array_of_union",
     """
union U { int a; int b; };
int main(void){ union U a[2] = { { 1 }, { 2 } }; return a[0].a + a[1].a; }
""",
     3, False),
    ("array_of_ptr",
     """
int g = 4;
int main(void){ int *a[2] = { &g, 0 }; return *a[0] + (a[1] == 0); }
""",
     5, False),
    ("array_of_fnptr",
     """
int f(int v){ return v + 1; }
int main(void){ int (*a[2])(int) = { f, 0 }; return a[0](4); }
""",
     5, False),
    ("array_of_array_of_struct",
     """
struct P { int x; int y; };
int main(void){ struct P a[2][2] = { { { 1, 2 }, { 3, 4 } }, { { 5, 6 }, { 7, 8 } } }; return a[1][0].x + a[0][1].y; }
""",
     9, False),
    ("ptr_to_array",
     """
int main(void){ int a[2][2] = { { 1, 2 }, { 3, 4 } }; int (*p)[2] = a; return p[1][0] + (*p)[1]; }
""",
     5, False),
    ("empty_first_dim",
     """
int main(void){ int a[] = { 1, 2, 3, 4 }; return a[3]; }
""",
     4, False),
    ("empty_first_dim_struct",
     """
struct P { int x; int y; };
int main(void){ struct P a[] = { { 1, 2 }, { 3, 4 } }; return a[1].x + a[0].y; }
""",
     5, False),
    ("empty_mid_dim_struct",
     """
struct P { int x; int y; };
struct P G[][2] = { { { 1, 2 }, { 3, 4 } }, { { 5, 6 }, { 7, 8 } } };
int main(void){ return G[1][0].x + G[0][1].y; }
""",
     9, False),
    ("flex_array_member",
     """
struct F { int n; int a[]; };
int main(void){ struct F f = { 2 }; return f.n; }
""",
     2, False),
    ("array_designator_mix",
     """
int main(void){ int a[6] = { [4] = 9, 1, [0] = 2 }; return a[0] + a[1] + a[4] + a[5]; }
""",
     12, False),
    ("nested_array_designator",
     """
int main(void){ int a[2][2] = { [1] = { [1] = 4 }, [0][0] = 1 }; return a[0][0] + a[1][1]; }
""",
     5, False),
    ("member_kinds",
     """
struct S { char c; unsigned u; long l; short s; };
int main(void){ struct S v = { 'a', 2, 3, 4 }; return v.c + v.u + (int)v.l + v.s; }
""",
     106, False),
    ("member_enum",
     """
enum E { A, B, C };
struct S { enum E e; int k; };
int main(void){ struct S v = { C, 5 }; return v.e + v.k; }
""",
     7, False),
    # 宿主编不过：TriRV 专有类型 / _Alignas(18)，期望值手写
    ("member_tbool",
     """
struct S { __tbool b; int k; };
int main(void){ struct S v = { 1, 5 }; v.b = 0; return (int)v.b + v.k; }
""",
     5, False),
    # 宿主编不过：TriRV 专有类型 / _Alignas(18)，期望值手写
    ("member_tint2",
     """
struct S { __tint2 a; __tint2 b; int k; };
int main(void){ struct S v = { 3, 4, 5 }; return (int)v.a + (int)v.b + v.k; }
""",
     12, False),
    # 宿主编不过：TriRV 专有类型 / _Alignas(18)，期望值手写
    ("member_tint",
     """
struct S { __tint a; int k; };
int main(void){ struct S v = { 3, 5 }; return (int)v.a + v.k; }
""",
     8, False),
    ("member_bool",
     """
struct S { _Bool b; int k; };
int main(void){ struct S v = { 1, 5 }; return (int)v.b + v.k; }
""",
     6, False),
    ("member_bitint",
     """
struct S { _BitInt(9) a; _BitInt(18) b; int k; };
int main(void){ struct S v = { 3, 4, 5 }; return (int)v.a + (int)v.b + v.k; }
""",
     12, False),
    ("member_fnptr",
     """
int f(int v){ return v + 1; }
struct S { int (*fp)(int); int k; };
int main(void){ struct S v = { f, 5 }; return v.fp(4) + v.k; }
""",
     10, False),
    ("member_ptr_to_struct",
     """
struct P { int x; };
struct S { struct P *p; int k; };
int main(void){ struct P q = { 3 }; struct S v = { &q, 5 }; return v.p->x + v.k; }
""",
     8, False),
    ("member_complex",
     """
struct S { double _Complex z; int k; };
int main(void){ struct S v = { { 4, 5 }, 6 }; return __real__ v.z + __imag__ v.z + v.k; }
""",
     15, False),   # M6 第三刀：翻正（原 A1 拒绝钉 → 复数成员初始化+分量读取）
    # 宿主编不过：TriRV 专有类型 / _Alignas(18)，期望值手写
    ("member_alignas",
     """
struct S { char c; _Alignas(18) int k; };
int main(void){ struct S v = { 1, 5 }; return v.c + v.k; }
""",
     6, False),
    ("member_array_of_struct",
     """
struct P { int x; int y; };
struct S { struct P a[2]; int k; };
int main(void){ struct S v = { { { 1, 2 }, { 3, 4 } }, 5 }; return v.a[0].x + v.a[1].y + v.k; }
""",
     10, False),
    ("member_char_array",
     """
struct S { char n[4]; int k; };
int main(void){ struct S v = { "ab", 5 }; return v.n[0] + v.n[1] + v.n[2] + v.k; }
""",
     200, False),
    ("member_char_2d",
     """
struct S { char n[2][3]; int k; };
int main(void){ struct S v = { { "ab", "c" }, 5 }; return v.n[0][1] + v.n[1][0] + v.n[1][1] + v.k; }
""",
     202, False),
    ("member_volatile_scalar",
     """
struct S { volatile int a; volatile int b; };
int main(void){ struct S v = { 3, 4 }; return v.a + v.b; }
""",
     7, False),
    ("member_const_scalar",
     """
struct S { const int a; const int b; };
int main(void){ struct S v = { 3, 4 }; return v.a + v.b; }
""",
     7, False),
    ("member_static_assert",
     """
struct S { int a; int b; };
int main(void){ _Static_assert(1, "x"); struct S v = { 3, 4 }; return v.a + v.b; }
""",
     7, False),
    ("scalar_braces",
     """
int main(void){ int x = { 5 }; int y = { { 6 } }; return x + y; }
""",
     11, False),
    ("scalar_braces_global",
     """
int g = { 7 };
int main(void){ return g; }
""",
     7, False),
    ("ptr_braces",
     """
int main(void){ int a = 3; int *p = { &a }; return *p; }
""",
     3, False),
    ("cl_typedef",
     """
typedef struct { int x; int y; } T;
int main(void){ T t; t = (T){ 3, 4 }; return t.x + t.y; }
""",
     7, False),
    ("cl_2d_array",
     """
int main(void){ int (*a)[2] = (int[2][2]){ { 1, 2 }, { 3, 4 } }; return a[1][0] + a[0][1]; }
""",
     5, False),
    ("cl_union",
     """
union U { int a; int b; };
int main(void){ union U u = (union U){ .b = 7 }; return u.a; }
""",
     7, False),
    ("cl_nested",
     """
struct Q { int k; };
struct R { int a[2]; struct Q q; };
int main(void){ struct R r = (struct R){ { 1, 2 }, (struct Q){ .k = 3 } }; return r.a[0] + r.a[1] + r.q.k; }
""",
     6, False),
    ("cl_member_init",
     """
struct P { int x; int y; };
struct R { struct P p; int k; };
int main(void){ struct R r = { .p = (struct P){ 1, 2 }, .k = 3 }; return r.p.x + r.p.y + r.k; }
""",
     6, False),
    ("init_from_call",
     """
struct P { int x; int y; };
struct P mk(int v){ struct P r = { v, v + 1 }; return r; }
int main(void){ struct P a = mk(3); return a.x + a.y; }
""",
     7, False),
    ("init_from_another",
     """
struct P { int x; int y; };
int main(void){ struct P a = { 3, 4 }; struct P b = a; return b.x + b.y; }
""",
     7, False),
    ("init_member_from_call",
     """
struct P { int x; int y; };
struct P mk(int v){ struct P r = { v, v + 1 }; return r; }
struct R { struct P p; int k; };
int main(void){ struct R r = { mk(3), 5 }; return r.p.x + r.p.y + r.k; }
""",
     12, False),
    ("init_arr_member_call",
     """
struct P { int x; int y; };
struct P mk(int v){ struct P r = { v, v + 1 }; return r; }
struct R { struct P a[2]; int k; };
int main(void){ struct R r = { { mk(1), mk(3) }, 5 }; return r.a[0].x + r.a[0].y + r.a[1].x + r.a[1].y + r.k; }
""",
     15, False),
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
    print(f"类型变体矩阵（括号初始化 × 类型变体）：{ok} PASS / {len(CASES)-ok} FAIL")
    return 0 if ok == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
