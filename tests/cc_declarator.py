#!/usr/bin/env python3
"""trirv_cc 声明符文法门禁（M2-3a B1，ADR-48，2026-12-07）。

背景：此前声明符靠字面匹配 `( * 名 )`，函数指针在四处（局部、块作用域 typedef、结构体成员、文件作用域、
形参表）被抹成 "int*"，签名解析完就丢；括号嵌套、函数指针数组、函数类型别名、原型里的无名函数指针形参
一律报错或走错路。本批换成递归下降声明符（C11 6.7.6），函数指针带完整签名。这是 B2 根治
「经函数指针按值返回聚合体」的前提。

契约：每个程序先在宿主编译器上编译运行取正确值（期望值现测，不写死），再要求 trirv_cc 接受它、
产物在 VM 上的退出码与宿主相同。布局不能直接拿宿主比对（指针 9 tryte 对 8 字节），所以布局用
与字长无关的布尔不变量检查。

覆盖：
  - 局部声明：多声明符混排（指针 / 数组 / 指向数组的指针 / 指针数组 / 函数指针）、函数指针数组、
    指向函数指针的指针、返回「指向数组的指针」的函数。
  - 块作用域与文件作用域 typedef：函数指针、函数指针数组、指向数组的指针、数组别名、多声明符 typedef。
  - 文件作用域对象：函数指针、函数指针数组、与普通对象混排、带初值；括号形态的函数定义。
  - 结构体成员：函数指针、函数指针数组、指向数组的指针、typedef 成员、多声明符成员、布局不变量。
  - 形参：函数指针、函数指针数组、无名形态（原型）、嵌套签名里的函数指针形参、指向「函数指针数组」的指针、
    函数类型别名形参（按 C 语义调整成函数指针）、`[static N]` / `[const N]`；指向数组的指针形参仍走原路。
  - 多维数组的布局串外维在前：数组别名（typedef int G[2][3]）作形参 / 局部 / 文件作用域 / 成员、
    数组的数组别名（G x[2]、含空首维）、数组别名再带维度的形参（G x[2]、A[3]、G (*p)[2]）、别名上的抽象维度
    （sizeof(A[3])）、指向多维数组的指针别名（形参、返回、成员、数组）、带数组别名形参的函数指针签名、
    typeof 出来的指向数组的指针、三维、数组别名上的变长数组。
  - 数组别名带运行期维度当形参（M2-3b C1-2）：typedef int G[2][3]; int f(int n, G m[n]); 的 m 是指向 G 的指针；
    静态内维（G m[n][2]）、两个运行期维度（G m[n][k]）、指向数组的指针 G (*p)[n]。
  - 结构体类型登记（C1-2）：typedef 写在结构体定义之前、只经指针形参使用成员；前向声明 + 原型在定义之前；
    成员是指向后定义的结构体的指针。其中一例是跨单元：库单元只经指针形参使用结构体、导出 .trvo，主单元
    声明对象并链接。
  - 诊断：把函数本身声明成对象 / 成员必须报错、不留产物。

编译器 = trirv_cc（宿主 gcc 构建），产物交 VM 运行。TRV_CC_BIN 可换成别的编译器二进制（对基线跑红用）。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

PRELUDE = """static int inc(int x){ return x + 1; }
static int dbl(int x){ return x * 2; }
static int add2(int a, int b){ return a + b; }
static int sq(int x){ return x * x; }
static int tri(int a, int b, int c){ return a * 49 + b * 7 + c; }
"""

# (名字, 期望的进程退出码【入库时宿主编译器实测；每次运行再对宿主复核】, 源码正文)
CASES = [
    # ---- 局部声明 ----
    ("local_mixed_declarators", 55,
     "int main(void){ int t[2] = {5, 7}; int *a, b = 3, c[3] = {11, 0, 0}, (*d)[2] = &t, *e[4] = {&b, 0, 0, 0};\n"
     "  a = &b; c[1] = 13; e[1] = &c[1];\n"
     "  return *a + c[0] + c[1] + (*d)[0] + (*d)[1] + *e[0] + *e[1]; }"),
    ("local_fnptr_after_comma", 9,
     "int main(void){ int x = 2, (*f)(int) = dbl, y = 3; return x + f(x) + y; }"),
    ("local_fnptr_array_init", 8,
     "int main(void){ int (*tab[2])(int) = {inc, dbl}; return tab[1](tab[0](3)); }"),
    ("local_fnptr_array_assign", 8,
     "int main(void){ int (*tab[2])(int); tab[0] = inc; tab[1] = dbl; return tab[1](tab[0](3)); }"),
    ("local_ptr_to_array_2d", 11,
     "int main(void){ int m[2][3] = {{1, 2, 3}, {4, 5, 6}}; int (*p)[3] = m; int r = p[1][2]; p = m + 1;\n"
     "  return r + p[0][1]; }"),
    ("local_ptr_to_fnptr", 7,
     "int main(void){ int (*f)(int) = inc; int (**pp)(int) = &f; return (*pp)(6); }"),
    ("local_fnptr_three_params", 66,
     "int main(void){ int (*f)(int, int, int) = tri; return f(1, 2, 3); }"),
    ("local_fnptr_returning_ptr_to_array", 30,
     "static int buf[2] = {10, 20};\n"
     "static int (*pick(void))[2] { return &buf; }\n"
     "int main(void){ int (*(*q)(void))[2] = pick; int (*pa)[2] = q(); return (*pa)[0] + (*pa)[1]; }"),
    ("local_fnptr_decl_struct_ret", 3,
     "struct V { int x; };\n"
     "static struct V mk(int a){ struct V v; v.x = a; return v; }\n"
     "int main(void){ struct V (*f)(int) = mk; struct V (*tab[2])(int); tab[0] = f; tab[1] = 0;\n"
     "  return (f != 0) + (tab[0] != 0) + (tab[1] == 0); }"),
    # ---- 块作用域 typedef ----
    ("block_typedef_fnptr_pair", 5,
     "int main(void){ typedef int (*F)(int); F a = inc, b = dbl; return a(b(2)); }"),
    ("block_typedef_fnptr_array", 5,
     "int main(void){ typedef int (*FA[2])(int); FA t = {inc, dbl}; return t[0](t[1](2)); }"),
    ("block_typedef_ptr_to_array", 7,
     "int main(void){ typedef int (*PA)[3]; int m[2][3] = {{1, 2, 3}, {4, 5, 6}}; PA p = m;\n"
     "  return p[1][0] + p[0][2]; }"),
    ("block_typedef_array_alias", 6,
     "int main(void){ typedef int A3[3]; A3 a = {1, 2, 3}; return a[0] + a[1] + a[2]; }"),
    ("block_typedef_multi", 18,
     "int main(void){ typedef int *P, (*F)(int); int v = 6; P q = &v; F f = dbl; return *q + f(v); }"),
    ("block_typedef_ptr_to_fnptr", 8,
     "int main(void){ typedef int (*F)(int); F f = inc, *pf = &f; F g = dbl; *pf = g; return f(4); }"),
    # ---- 文件作用域 typedef ----
    ("file_typedef_fnptr", 16,
     "typedef int (*F)(int);\nstatic F gf;\nint main(void){ gf = sq; return gf(4); }"),
    ("file_typedef_fnptr_array", 4,
     "typedef int (*FT[2])(int);\nstatic FT tab;\nint main(void){ tab[0] = inc; tab[1] = dbl; return tab[1](tab[0](1)); }"),
    ("file_typedef_ptr_to_array", 5,
     "typedef int (*PA)[2];\nstatic int m[2][2] = {{1, 2}, {3, 4}};\nstatic PA p;\n"
     "int main(void){ p = m; return p[1][1] + (*p)[0]; }"),
    ("file_typedef_multi", 9,
     "typedef int *PI, (*FP)(int);\nstatic FP f;\nint main(void){ int v = 3; PI q = &v; f = dbl; return *q + f(v); }"),
    ("file_typedef_of_typedef", 7,
     "typedef int (*F)(int);\ntypedef F G;\ntypedef G GA[2];\n"
     "int main(void){ F f = dbl; GA t = {f, 0}; G g = t[0]; return g(3) + (t[1] == 0); }"),
    ("file_typedef_ptr_to_fnptr", 8,
     "typedef int (*F)(int);\ntypedef F *PF;\n"
     "int main(void){ F f = inc; PF pf = &f; F g = *pf; *pf = dbl; return g(3) + f(2); }"),
    # ---- 文件作用域对象 ----
    ("file_global_fnptr_pair", 13,
     "static int (*gp)(int), (*gq)(int);\nint main(void){ gp = sq; gq = inc; return gp(3) + gq(3); }"),
    ("file_global_fnptr_array", 13,
     "static int (*tab[2])(int);\nint main(void){ tab[0] = sq; tab[1] = inc; return tab[0](3) + tab[1](3); }"),
    ("file_global_mixed_objects", 9,
     "static int x = 5, (*f)(int), *q, y = 2;\nint main(void){ f = dbl; q = &x; return f(y) + *q; }"),
    ("file_global_ptr_to_array", 7,
     "static int m[2][2] = {{1, 2}, {3, 4}};\nstatic int (*p)[2];\nint main(void){ p = m + 1; return p[0][1] + (*p)[0]; }"),
    ("file_global_fnptr_init_zero", 10,
     "static int (*gp)(int) = 0;\nint main(void){ gp = inc; return gp(9); }"),
    ("file_extern_fnptr_proto", 6,
     "extern int (*gp)(int);\nint (*gp)(int);\nint main(void){ gp = dbl; return gp(3); }"),
    ("file_fn_def_paren_form", 6,
     "static int v6 = 6;\nstatic int (*six(void)) { return &v6; }\nint main(void){ return *six(); }"),
    ("file_fn_proto_after_complex_global", 3,
     "static int (*gp)(int);\nstatic int three(void);\nint main(void){ gp = 0; return three(); }\n"
     "static int three(void){ return 3; }"),
    # ---- 结构体成员 ----
    ("member_fnptr_mixed", 42,
     "struct Ops { int (*add)(int, int); int k; int (*tab[2])(int); int (*pa)[2]; };\n"
     "int main(void){ int t[2] = {20, 30}; struct Ops o; o.k = 4; o.add = add2; o.tab[0] = inc; o.tab[1] = sq; o.pa = t;\n"
     "  return o.add(1, 2) + o.k + o.tab[0](o.tab[1](2)) + (*o.pa)[1]; }"),
    ("member_multi_declarator", 16,
     "struct O { int (*f)(int), g, (*h)(int); };\n"
     "int main(void){ struct O o; o.g = 5; o.f = inc; o.h = dbl; return o.f(o.g) + o.h(o.g); }"),
    ("member_typedef_fnptr", 12,
     "typedef int (*F)(int);\nstruct O { F f; F tab[2]; };\n"
     "int main(void){ struct O o; o.f = sq; o.tab[0] = inc; o.tab[1] = o.f; return o.tab[0](2) + o.tab[1](3); }"),
    ("member_ptr_to_array", 10,
     "struct O { int (*pa)[3]; };\n"
     "int main(void){ int m[2][3] = {{1, 2, 3}, {4, 5, 6}}; struct O o; o.pa = m + 1; return (*o.pa)[0] + o.pa[0][2]; }"),
    ("member_fnptr_ptr_to_fn_array", 4,
     "struct O { int (*(*p)[2])(int); };\n"
     "int main(void){ int (*t[2])(int) = {inc, dbl}; struct O o; o.p = &t; int (*g)(int) = (*o.p)[0]; return g(3); }"),
    ("member_ptr_to_fnptr", 9,
     "struct O { int (**pp)(int); };\n"
     "int main(void){ int (*f)(int) = inc; struct O o; o.pp = &f; return (*o.pp)(8); }"),
    ("member_layout_invariants", 31,
     "struct O { int (*add)(int, int); char c; int (*tab[2])(int); };\n"
     "struct P { int (*pa)[3]; };\n"
     "int main(void){ int r = 0; int (*tab[2])(int); int (*f)(int);\n"
     "  if(sizeof(int (*)(int, int)) == sizeof(void *)) r += 1;\n"
     "  if(sizeof(tab) == 2 * sizeof(void *)) r += 2;\n"
     "  if(sizeof(f) == sizeof(void *)) r += 4;\n"
     "  if(sizeof(struct O) == 4 * sizeof(void *)) r += 8;\n"
     "  if(sizeof(struct P) == sizeof(void *) && sizeof(int (*)[3]) == sizeof(void *)) r += 16;\n"
     "  (void)f; return r; }"),
    # ---- 形参 ----
    ("param_fnptr_basic", 10,
     "static int apply(int (*f)(int), int x){ return f(x); }\nint main(void){ return apply(dbl, 5); }"),
    ("param_fnptr_array", 13,
     "static int pick(int (*tab[2])(int), int i, int x){ return tab[i](x); }\n"
     "int main(void){ int (*t[2])(int) = {inc, sq}; return pick(t, 1, 3) + pick(t, 0, 3); }"),
    ("param_abstract_fnptr_proto", 42,
     "static int apply(int (*)(int), int);\nstatic int apply(int (*f)(int), int x){ return f(x); }\n"
     "int main(void){ return apply(inc, 41); }"),
    ("param_fnptr_in_signature", 9,
     "static int twice(int (*f)(int (*)(int), int), int x){ int (*g)(int) = inc; return f(g, x); }\n"
     "static int use(int (*g)(int), int x){ return g(x) + g(g(x)); }\nint main(void){ return twice(use, 3); }"),
    ("param_ptr_to_fnptr_array", 10,
     "static int run(int (*(*p)[2])(int), int i, int x){ int (*g)(int) = (*p)[i]; return g(x); }\n"
     "int main(void){ int (*t[2])(int) = {inc, dbl}; return run(&t, 1, 5); }"),
    ("param_fn_type_alias", 12,
     "typedef int F(int);\nstatic int g(F f){ return f(6); }\nint main(void){ return g(dbl); }"),
    ("param_static_and_qual", 10,
     "static int f(int a[static 3]){ return a[2]; }\nstatic int g(const int a[const 3]){ return a[1]; }\n"
     "int main(void){ int t[3] = {1, 2, 8}; return f(t) + g(t); }"),
    ("param_static_abstract_proto", 8,
     "static int f(int a[static 3]);\nstatic int f(int a[3]){ return a[2]; }\n"
     "int main(void){ int t[3] = {1, 2, 8}; return f(t); }"),
    ("param_static_abstract", 8,
     "static int f(int[static 3]);\nstatic int f(int a[3]){ return a[2]; }\n"
     "int main(void){ int t[3] = {1, 2, 8}; return f(t); }"),
    ("param_ptr_to_array_static_dim", 6,
     "static int pick2(int (*p)[3], int i, int j){ int (*q)[3] = p + i; return (*q)[j]; }\n"
     "int main(void){ int m[2][3] = {{1, 2, 3}, {4, 5, 6}}; return pick2(m, 1, 2); }"),
    ("param_fnptr_typedef", 7,
     "typedef int (*F)(int);\nstatic int apply(F f, int x){ return f(x); }\nint main(void){ return apply(inc, 6); }"),
    ("param_fnptr_typedef_array", 6,
     "typedef int (*F)(int);\nstatic int first(F t[2]){ return t[0](3); }\n"
     "int main(void){ F t[2] = {dbl, inc}; return first(t); }"),
    # ---- 类型名里的抽象声明符 / 解引用调用 ----
    ("type_name_abstract", 7,
     "int main(void){ int r = 0; int (*tab[2])(void);\n"
     "  if(sizeof(int (*)(int)) == sizeof(void *)) r += 1;\n"
     "  if(sizeof(int (*)[3]) == sizeof(void *)) r += 2;\n"
     "  if(sizeof(int (*[2])(void)) == 2 * sizeof(void *)) r += 4;\n"
     "  (void)tab; return r; }"),
    ("cast_fnptr_type", 10,
     "int main(void){ int (*f)(int) = dbl; void (*g)(void) = (void (*)(void))f; return f(5) + (g == 0); }"),
    ("call_deref_ptr_to_fnptr", 7,
     "int main(void){ int (*f)(int) = inc; int (**pp)(int) = &f; return (*pp)(6) + (f == 0); }"),
    ("call_deref_index_arith", 8,
     "int main(void){ int (*tab[2])(int) = {inc, dbl}; return (*(tab + 1))(4); }"),
    ("call_result", 5,
     "static int (*pick(int i))(int){ int (*t[2])(int) = {inc, dbl}; return t[i]; }\n"
     "int main(void){ return pick(0)(4); }"),
    # ---- 多维抽象数组类型名（M2-3b C1）：说明符里的 T[N][M]、typedef、复合字面量、抽象形参、强转、typeof ----
    ("abs_sizeof_alignof_2d_3d", 38,
     "int main(void){ int a[2][3][4]; a[1][2][3] = 5; a[0][1][2] = 7;\n"
     "  return a[1][2][3] * a[0][1][2] + (sizeof(int[2][3][4]) == 24 * sizeof(int))\n"
     "       + (sizeof(int[2][3]) == 6 * sizeof(int)) + (_Alignof(int[2][3]) == _Alignof(int)); }"),
    ("abs_compound_literal_2d", 34,
     "int main(void){ int *e = (int[2][3]){{9, 8, 7}, {6, 5, 4}}; int *f = (int[][2]){{1, 2}, {3, 4}, {5, 6}};\n"
     "  return e[3] * e[5] + f[3] + f[5]; }"),
    ("abs_abstract_params_2d", 72,
     "static int m[2][3] = {{1, 2, 3}, {4, 5, 6}};\nstatic int c[2][3][4];\n"
     "static int f(int x[2][3]){ return x[1][2]; }\nstatic int h(int x[][3]){ return x[1][1]; }\n"
     "static int k(int (*x)[3][4]){ return x[1][2][3]; }\n"
     "int main(void){ c[1][2][3] = 7; return f(m) * 10 + h(m) + k(c); }"),
    ("abs_cast_ptr_to_2d_array", 65,
     "int main(void){ int a[2][3] = {{1, 2, 3}, {4, 5, 6}}; int (*p)[2][3] = (int (*)[2][3])a;\n"
     "  int *q = (int *)a; return (*p)[1][2] * 10 + q[4]; }"),
    ("abs_typedef_ptr_to_2d_array", 68,
     "typedef int (*PA)[3][4];\n"
     "int main(void){ int a[2][3][4]; PA p = a; p[1][2][3] = 6; p[0][1][2] = 8; return p[1][2][3] * 10 + p[0][1][2]; }"),
    ("abs_typeof_2d_array", 35,
     "int main(void){ typeof(int[2][3]) t; t[0][0] = 3; t[1][2] = 4; return t[0][0] * 10 + t[1][2]\n"
     "  + (sizeof(t) == 6 * sizeof(int)); }"),
    # ---- 多维数组的布局串一律外维在前（M2-3b 修复）：数组别名、指向多维数组的指针，经文法 / 文件作用域 /
    # 结构体成员 / 形参退化四条路。此前 typedef int G[2][3] 的类型串是 int[3][2]、G x[2] 是 int[2][3][2]，
    # 指向数组的指针别名当形参时被拆成 int[2]*：下面每个程序在修复前都算错（或被拒）。 ----
    ("md_td_2d_array_param", 32,
     "typedef int G[2][3];\nstatic G g = {{1, 2, 3}, {4, 5, 6}};\n"
     "static int total(G m){ int r = 0; for(int i = 0; i < 2; i++) for(int j = 0; j < 3; j++) r += m[i][j]; return r; }\n"
     "int main(void){ G l; l[1][2] = 9; l[0][0] = 1;\n"
     "  return total(g) + l[1][2] + l[0][0] + (sizeof(G) == 6 * sizeof(int)); }"),
    ("md_td_2d_param_read_write", 194,
     "typedef int G[2][3];\nstatic G g = {{1, 2, 3}, {4, 5, 6}};\n"
     "static int at(G m, int i, int j){ return m[i][j]; }\n"
     "static int fill(G x){ x[1][2] = 9; x[0][0] = 4; return x[1][2] + x[0][0]; }\n"
     "int main(void){ int r = fill(g); return at(g, 1, 2) * 10 + g[0][0] + (r == 13) * 100; }"),
    ("md_td_2d_block_scope", 31,
     "int main(void){ typedef int G[2][3]; G g = {{1, 2, 3}, {4, 5, 6}}; int s = 0;\n"
     "  for(int i = 0; i < 2; i++) for(int j = 0; j < 3; j++) s += g[i][j];\n"
     "  G h[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "  return (g[1][2] == 6) + (g[0][2] == 3) * 2 + (s == 21) * 4 + (h[1][1][2] == 12) * 8 + (h[0][1][0] == 4) * 16; }"),
    ("md_td_array_of_td_2d_file", 15,
     "typedef int G[2][3];\nstatic G x[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "int main(void){ return (x[1][1][2] == 12) + (x[0][1][0] == 4) * 2 + (x[1][0][1] == 8) * 4\n"
     "  + (sizeof(x) == 12 * sizeof(int)) * 8; }"),
    ("md_td_array_of_td_2d_local", 15,
     "typedef int G[2][3];\n"
     "int main(void){ G x[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "  return (x[1][1][2] == 12) + (x[0][1][0] == 4) * 2 + (x[1][0][1] == 8) * 4 + (sizeof(x) == 12 * sizeof(int)) * 8; }"),
    ("md_td_array_of_td_1d", 15,
     "typedef int A[3];\nstatic A y[2] = {{1, 2, 3}, {4, 5, 6}};\n"
     "int main(void){ A x[2] = {{1, 2, 3}, {4, 5, 6}};\n"
     "  return (x[1][0] == 4) + (x[0][2] == 3) * 2 + (y[1][0] == 4) * 4 + (sizeof(x) == 6 * sizeof(int)) * 8; }"),
    ("md_td_array_of_td_incomplete", 15,
     "typedef int A[2];\nstatic A x[] = {{1, 2}, {3, 4}, {5, 6}};\n"
     "int main(void){ return (x[2][1] == 6) + (x[0][1] == 2) * 2 + (x[1][0] == 3) * 4 + (sizeof(x) == 6 * sizeof(int)) * 8; }"),
    ("md_td_ptr_to_2d_param", 7,
     "typedef int (*PA)[2][3];\n"
     "static int m[3][2][3] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}, {{13, 14, 15}, {16, 17, 18}}};\n"
     "static int get(PA p){ return p[1][1][2] + p[0][1][0]; }\n"
     "int main(void){ PA p = m; return (get(p) == 16) + (p[2][0][1] == 14) * 2 + (sizeof(PA) == sizeof(int *)) * 4; }"),
    ("md_td_ptr_to_2d_uses", 15,
     "typedef int (*PA)[2][3];\n"
     "static int m[3][2][3] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}, {{13, 14, 15}, {16, 17, 18}}};\n"
     "static PA pick(int i){ return m + i; }\nstruct S { PA p; int z; };\n"
     "static int sum2(PA *pp, int n){ int r = 0; for(int i = 0; i < n; i++) r += (*pp)[i][1][2]; return r; }\n"
     "int main(void){ PA a[2]; a[0] = m; a[1] = m + 2; struct S s; s.p = m + 1; s.z = 0;\n"
     "  return (pick(2)[0][1][1] == 17) + (s.p[0][1][2] == 12) * 2 + (a[1][0][0][1] == 14) * 4 + (sum2(a, 1) == 6) * 8; }"),
    ("md_td_ptr_to_2d_array_param", 1,
     "typedef int (*PA)[2][3];\n"
     "static int m[3][2][3] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}, {{13, 14, 15}, {16, 17, 18}}};\n"
     "static int f(PA p[2]){ return p[1][0][1][2] * 100 + p[0][0][1][0] * 10 + p[1][1][0][1]; }\n"
     "int main(void){ PA a[2]; a[0] = m + 1; a[1] = m; return f(a) == 708; }"),
    ("md_td_2d_fnptr_signature", 7,
     "typedef int G[2][3];\nstatic int m[2][3] = {{1, 2, 3}, {4, 5, 6}};\n"
     "static int total(G x){ int r = 0; for(int i = 0; i < 2; i++) for(int j = 0; j < 3; j++) r += x[i][j]; return r; }\n"
     "static int at(G x, int i, int j){ return x[i][j]; }\n"
     "int main(void){ int (*tp)(G) = total; int (*ap)(G, int, int) = at; int (*tab[2])(G) = {total, total};\n"
     "  return (tp(m) == 21) + (ap(m, 1, 0) == 4) * 2 + (tab[1](m) == 21) * 4; }"),
    ("md_td_2d_ptr_arith", 15,
     "typedef int G[2][3];\nstatic G x[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "int main(void){ G *p = x; int *q = (int *)x;\n"
     "  return (p[1][0][2] == 9) + (&p[1][0][0] == q + 6) * 2 + (&p[0][1][0] == q + 3) * 4\n"
     "  + (sizeof(*p) == 6 * sizeof(int)) * 8; }"),
    ("md_td_ptr_param", 3,
     "typedef int G[2][3];\nstatic G x[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "static int f(G *p){ return p[0][1][2] * 100 + p[0][0][1] * 10; }\n"
     "int main(void){ return (f(x) == 620) + (f(x + 1) == 1280) * 2; }"),
    ("md_td_3d_and_ptr_param", 15,
     "typedef int G3[2][3][4];\nstatic G3 x[2];\nstatic int k(int (*q)[2][3][4]){ return q[1][1][2][3]; }\n"
     "int main(void){ int (*q)[2][3][4] = x; x[1][1][2][3] = 7; x[0][1][0][1] = 3;\n"
     "  return (k(x) == 7) + (x[0][1][0][1] == 3) * 2 + (q[0][1][2][0] == 0) * 4 + (sizeof(x) == 48 * sizeof(int)) * 8; }"),
    ("md_td_2d_member", 15,
     "typedef int G[2][3];\nstruct S { int a; G g; };\nstatic struct S s = {5, {{1, 2, 3}, {4, 5, 6}}};\n"
     "int main(void){ struct S t; t.a = 1; t.g[0][0] = 7; t.g[1][2] = 9;\n"
     "  return (s.g[1][2] == 6) + (s.g[0][1] == 2) * 2 + (t.g[0][0] + t.g[1][2] + t.a == 17) * 4\n"
     "  + (sizeof(struct S) == 7 * sizeof(int)) * 8; }"),
    ("md_member_array_of_td_2d", 15,
     "typedef int G[2][3];\nstruct S { int a; G g[2]; };\n"
     "static struct S s = {1, {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}}};\n"
     "int main(void){ struct S t; t.a = 0; t.g[1][1][2] = 5; t.g[0][1][0] = 7;\n"
     "  return (s.g[1][1][2] == 12) + (s.g[0][1][0] == 4) * 2 + (t.g[1][1][2] + t.g[0][1][0] == 12) * 4\n"
     "  + (sizeof(struct S) == 13 * sizeof(int)) * 8; }"),
    ("md_typeof_ptr_to_array_param", 15,
     "static int m[2][3] = {{1, 2, 3}, {4, 5, 6}};\n"
     "static int g(typeof(*m) *p){ return p[1][2] * 10 + p[0][1]; }\n"
     "static int h(typeof(m) (*p)){ return (*p)[1][0] * 10 + (*p)[0][2]; }\n"
     "int main(void){ typeof(*m) *p = m; typedef typeof(*m) *PQ; PQ q = m + 1;\n"
     "  return (g(m) == 62) + (p[1][0] == 4) * 2 + (q[0][2] == 6) * 4 + (h(m) == 43) * 8; }"),
    ("md_td_2d_flat_equivalence", 7,
     "typedef int G[2][3];\n"
     "int main(void){ G g = {{1, 2, 3}, {4, 5, 6}}; int *p = (int *)g; int same = 0, s = 0;\n"
     "  for(int i = 0; i < 2; i++) for(int j = 0; j < 3; j++){ same += g[i][j] == p[i * 3 + j]; s += g[i][j]; }\n"
     "  return (same == 6) + (s == 21) * 2 + (sizeof(g) == 6 * sizeof(int)) * 4; }"),
    ("md_ptr_to_td_2d_local", 15,
     "typedef int G[2][3];\n"
     "int main(void){ G g = {{1, 2, 3}, {4, 5, 6}}; G h[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "  G *q = &g; G (*pq)[2] = &h;\n"
     "  return ((*q)[1][2] == 6) + ((*pq)[1][1][2] == 12) * 2 + ((*pq)[0][0][1] == 2) * 4\n"
     "  + (sizeof(*pq) == 12 * sizeof(int)) * 8; }"),
    ("md_ptr_to_2d_deref", 7,
     "int main(void){ int m[2][3] = {{1, 2, 3}, {4, 5, 6}}; int (*q)[2][3] = &m;\n"
     "  return ((*q)[1][2] == 6) + ((*q)[0][1] == 2) * 2 + (sizeof(*q) == 6 * sizeof(int)) * 4; }"),
    ("md_param_array_of_td", 3,
     "typedef int G[2][3];\nstatic G a[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "static int f(G x[2]){ return x[1][1][2] * 100 + x[0][1][0] * 10 + x[1][0][1]; }\n"
     "static int proto(G x[2]);\n"
     "int main(void){ return (f(a) == 1248) + (proto(a) == 1248) * 2; }\n"
     "static int proto(G x[2]){ return x[1][1][2] * 100 + x[0][1][0] * 10 + x[1][0][1]; }"),
    ("md_param_array_of_td_1d", 3,
     "typedef int A[2];\nstatic A a[3] = {{1, 2}, {3, 4}, {5, 6}};\n"
     "static int f(A x[3]){ return x[2][1] * 100 + x[0][1] * 10 + x[1][0]; }\n"
     "static int g(A x[]){ return x[2][0] * 10 + x[1][1]; }\n"
     "int main(void){ return (f(a) == 623) + (g(a) == 54) * 2; }"),
    ("md_param_alias_abstract", 15,
     "typedef int A[2];\nstatic A a[3] = {{1, 2}, {3, 4}, {5, 6}};\n"
     "static int h(A[3]);\nstatic int k(A x[]){ return x[2][1] * 10 + x[1][0]; }\n"
     "static int h(A x[3]){ return x[2][0] * 10 + x[1][1]; }\n"
     "int main(void){ return (h(a) == 54) + (k(a) == 63) * 2 + (sizeof(A[3]) == 6 * sizeof(int)) * 4\n"
     "  + (_Alignof(A[3]) == _Alignof(int)) * 8; }"),
    ("md_alias_abstract_dims", 7,
     "typedef int G[2][3];\n"
     "int main(void){ return (sizeof(G[2]) == 12 * sizeof(int)) + (sizeof(G[2][2]) == 24 * sizeof(int)) * 2\n"
     "  + (_Alignof(G[2]) == _Alignof(int)) * 4; }"),
    ("md_param_ptr_to_array_of_td", 1,
     "typedef int G[2][3];\nstatic G a[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "static int f(G (*p)[2]){ return p[0][1][1][2] * 100 + p[0][0][1][0] * 10; }\n"
     "int main(void){ return f(&a) == 1240; }"),
    ("md_fn_ret_td_ptr", 3,
     "typedef int G[2][3];\nstatic G a[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "static G *pick(int i){ return a + i; }\nstatic G *(*tab[1])(int) = {pick};\n"
     "int main(void){ G *p = pick(1); return (p[0][1][2] == 12) + (tab[0](0)[0][0][1] == 2) * 2; }"),
    ("md_vla_of_td", 7,
     "typedef int A[2];\n"
     "int main(void){ int n = 3; A v[n]; int k = 0;\n"
     "  for(int i = 0; i < n; i++) for(int j = 0; j < 2; j++) v[i][j] = k++;\n"
     "  return (v[2][1] == 5) + (v[1][0] == 2) * 2 + (v[0][1] == 1) * 4; }"),
    # ---- 数组别名带运行期维度当形参：m 是指向 G 的指针，别名自带的维度不能丢 ----
    ("mr_td_vla_param_sum", 7,
     "typedef int G[2][3];\nstatic G a[2] = {{{1, 2, 3}, {4, 5, 6}}, {{7, 8, 9}, {10, 11, 12}}};\n"
     "static int sum(int n, G m[n]){ int s = 0; for(int i = 0; i < n; i++) for(int j = 0; j < 2; j++) for(int k = 0; k < 3; k++) s += m[i][j][k];\n"
     "  return s; }\n"
     "int main(void){ return (sum(2, a) == 78) + (sum(1, a) == 21) * 2 + (sum(0, a) == 0) * 4; }"),
    ("mr_td_vla_param_layout", 31,
     "typedef int G[2][3];\n"
     "static int eq(int n, G m[n]){ return (m + 1 == &m[1]) + (sizeof(m[0]) == sizeof(G)) * 2 + (sizeof(m[0][0]) == sizeof(int[3])) * 4\n"
     "  + (sizeof(m[0][0][0]) == sizeof(int)) * 8 + (sizeof(m) == sizeof(G *)) * 16; }\n"
     "int main(void){ static G a[3]; return eq(3, a); }"),
    ("mr_td_vla_param_static_inner", 3,
     "typedef int G[2][3];\nstatic G a[2][2];\n"
     "static int sum(int n, G m[n][2]){ int s = 0; for(int i = 0; i < n; i++) for(int j = 0; j < 2; j++) for(int r = 0; r < 2; r++) for(int c = 0; c < 3; c++) s += m[i][j][r][c];\n"
     "  return s; }\n"
     "static int eq(int n, G m[n][2]){ return (m + 1 == &m[1]) + (sizeof(m[0]) == 2 * sizeof(G)) * 2 + (sizeof(m[0][0]) == sizeof(G)) * 4; }\n"
     "int main(void){ int k = 1; for(int i = 0; i < 2; i++) for(int j = 0; j < 2; j++) for(int r = 0; r < 2; r++) for(int c = 0; c < 3; c++) a[i][j][r][c] = k++;\n"
     "  return (sum(2, a) == 300) + (eq(2, a) == 7) * 2; }"),
    ("mr_td_vla_param_two_runtime", 15,
     "typedef int G[2][3];\nstatic G a[3][2];\n"
     "static int sum(int n, int k, G m[n][k]){ int s = 0; for(int i = 0; i < n; i++) for(int j = 0; j < k; j++) for(int r = 0; r < 2; r++) for(int c = 0; c < 3; c++) s += m[i][j][r][c];\n"
     "  return s; }\n"
     "static int eq(int n, int k, G m[n][k]){ return (m + 1 == &m[1]) + (sizeof(m[0]) == k * sizeof(G)) * 2 + (sizeof(m[0][0]) == sizeof(G)) * 4; }\n"
     "int main(void){ int c = 1; for(int i = 0; i < 3; i++) for(int j = 0; j < 2; j++) for(int r = 0; r < 2; r++) for(int q = 0; q < 3; q++) a[i][j][r][q] = c++;\n"
     "  return (sum(3, 2, a) == 666) + (sum(1, 2, a) == 78) * 2 + (eq(3, 2, a) == 7) * 4 + (eq(1, 1, a) == 7) * 8; }"),
    ("mr_td_vla_ptr_param", 7,
     "typedef int G[2][3];\nstatic G a[3], b[2];\n"
     "static int sum(int n, G (*p)[n]){ int s = 0; for(int i = 0; i < n; i++) for(int j = 0; j < 2; j++) for(int k = 0; k < 3; k++) s += (*p)[i][j][k]; return s; }\n"
     "int main(void){ int c = 1; for(int i = 0; i < 3; i++) for(int j = 0; j < 2; j++) for(int k = 0; k < 3; k++) a[i][j][k] = c++;\n"
     "  for(int i = 0; i < 2; i++) for(int j = 0; j < 2; j++) for(int k = 0; k < 3; k++) b[i][j][k] = c++;\n"
     "  return (sum(3, &a) == 171) + (sum(2, &b) == 294) * 2 + (sizeof(*&a) == 3 * sizeof(G)) * 4; }"),
    # ---- 结构体类型登记：类型全程按构造传之后，成员表在定义完成时登记，不再靠生成期按类型串补 ----
    ("ms_typedef_before_def_no_local", 31,
     "typedef struct Node Node;\nstruct Node { int k; Node *left, *right; };\n"
     "static int total(Node *e){ return e ? e->k + total(e->left) + total(e->right) : 0; }\n"
     "int walk(Node **list, int n){ int s = 0; for(int i = 0; i < n; i++) s += list[i]->k; return s; }\n"
     "int main(void){ static Node t[4]; static Node *ptrs[4]; for(int i = 0; i < 4; i++){ t[i].k = i + 1; ptrs[i] = &t[i]; }\n"
     "  t[0].left = &t[1]; t[0].right = &t[2]; t[1].left = &t[3];\n"
     "  return (total(&t[0]) == 10) + (walk(ptrs, 4) == 10) * 2 + (t[0].left->k == 2) * 4 + (sizeof(Node) >= 3 * sizeof(int)) * 8 + (t[3].left == 0) * 16; }"),
    ("ms_fwd_proto_before_def", 5,
     "struct Node;\nint depth(struct Node *e);\nstruct Node { int k; struct Node *next; };\n"
     "int depth(struct Node *e){ return e ? 1 + depth(e->next) : 0; }\n"
     "int main(void){ static struct Node a, b; a.k = 1; b.k = 2; a.next = &b; return (depth(&a) == 2) + (depth(0) == 0) * 4; }"),
    ("ms_member_ptr_to_later_struct", 3,
     "struct B;\nstruct A { int id; struct B *b; };\nstruct B { int x; struct A *back; };\n"
     "static struct A a; static struct B b;\nint closed(struct A *p){ return p->b->back == p; }\nint val(struct B *q){ return q->x + q->back->id; }\n"
     "int main(void){ a.id = 4; a.b = &b; b.x = 5; b.back = &a; return closed(&a) + (val(&b) == 9) * 2; }"),
    # ---- 跨单元：(名字, 期望的进程退出码, 库单元源码, 主单元源码)。库单元只经指针形参使用结构体 ----
    ("xu_typedef_before_def_ptr_only_unit", 15,
     """typedef struct Node Node;
struct Node { int k; Node *next; };
int td_first(Node *e){ return e->k; }
int td_second(Node *e){ return e->next->k; }
int td_depth(Node *e){ return e ? 1 + td_depth(e->next) : 0; }
int td_sum(Node **list, int n){ int s = 0; for(int i = 0; i < n; i++) s += list[i]->k; return s; }
""",
     """struct Node { int k; struct Node *next; };
extern int td_first(struct Node *e);
extern int td_second(struct Node *e);
extern int td_depth(struct Node *e);
extern int td_sum(struct Node **list, int n);
int main(void){ static struct Node a, b, c; static struct Node *list[3];
  a.k = 3; b.k = 9; c.k = 5; a.next = &b; b.next = &c; c.next = 0; list[0] = &a; list[1] = &b; list[2] = &c;
  return (td_first(&a) == 3) + (td_second(&a) == 9) * 2 + (td_depth(&a) == 3) * 4 + (td_sum(list, 3) == 17) * 8; }
"""),
    # ---- B7-c：统一表两段式查找保序（块级 SK_TYPEDEF 反向 → 文件级 TYPEDEFS 正序）----
    # 遮蔽：文件级 T=int*，块内 T=int[3]；块内按数组别名用，块外按指针用。
    # 任一方向失守（遮蔽失败 / 出块未恢复）都是宿主编译错误，套件当场红。
    ("typedef_shadow_block_over_file", 0,
     "typedef int *T;\n"
     "int main(void){ { typedef int T[3]; T v = {1, 2, 3}; if(v[0] + v[1] + v[2] != 6) return 1; }\n"
     "  { T p; int x = 9; p = &x; if(*p != 9) return 2; }\n"
     "  T q = 0; return q == 0 ? 0 : 3; }"),
    # 同块同名同类型重复登记：C11 6.7p3 允许（同型重复定义合法）；统一表反向扫描按时间序取后者。
    # 同名不同型的同块重复是 C 错误、trirv_cc 现状宽松收下（反向取后者）——登记为已知宽松，
    # 无法进宿主实测正例集。
    ("typedef_same_scope_redef_same_type", 0,
     "typedef int T;\n"
     "int main(void){ typedef int T; typedef int T; T v = 300; if(v != 300) return 1; return 0; }"),
    # 跨块：块 A 的数组别名出块必须消失——块 B 引用 T 只能命中文件级 int*；
    # 若块 A 泄漏，块 B 的 T p 变成数组、p = &x 宿主报错。
    ("typedef_sibling_blocks_no_leak", 0,
     "typedef int *T;\n"
     "int main(void){ { typedef int T[3]; T v = {4, 5, 6}; if(v[2] != 6) return 1; }\n"
     "  { T p; int x = 9; p = &x; if(*p != 9) return 2; }\n"
     "  T q = 0; return q == 0 ? 0 : 3; }"),
    # 文件级回退：块内不定义 T，直接用文件级 int*；同时验证声明路径与形参路径同一查找。
    ("typedef_file_fallback_in_block", 0,
     "typedef int *T;\n"
     "static int probe(T p){ return *p; }\n"
     "int main(void){ { T v; int x = 300; v = &x; if(*v != 300) return 1; if(probe(v) != 300) return 2; }\n"
     "  T w = 0; return w == 0 ? 0 : 3; }"),
    # 前向结构体回填链：typedef struct S T 写在定义之前——别名条目持有的 Type* 必须与
    # 定义收尾时更新的驻留节点是同一个（就地补全），经别名访问成员才不落空。
    ("typedef_fwd_struct_complete_via_alias", 7,
     "typedef struct S T;\n"
     "static T *gp;\n"
     "struct S { int a; int b; };\n"
     "int main(void){ struct S v; v.a = 3; v.b = 4; gp = &v; return gp->a + gp->b; }"),

    # ---- 诊断 ----
    ("NEG_local_function_type_object", None,
     "int main(void){ typedef int F(int); F f = 0; return 0; }"),
    ("NEG_member_function_type", None,
     "typedef int F(int);\nstruct S { F m; int x; };\nint main(void){ return 0; }"),
    ("NEG_array_of_functions", None,
     "typedef int F(int);\nint main(void){ F a[2]; return 0; }"),
    ("NEG_function_returning_function", None,
     "typedef int F(int);\nint main(void){ F (g)(int); (void)g; return 0; }"),
]


def run(cmd, timeout=180):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(trv):
    rc, msg = run([VM, trv], 60)
    if "exit=" not in msg:
        return None
    return int(msg.split("exit=")[-1].split()[0]) & 0xff


def host_oracle(cc, *args):
    """宿主编译器编译并运行同一份源码（跨单元时库单元在前，见调用处），返回进程退出码（合法 C 的正确值）。"""
    srcs = list(args[:-1]); exe = args[-1]
    # 部分正例故意使用旧 Clang 宽容的数组名/复合字面量指针转换（TriRV 同样接受）；
    # Clang 23 把 -Wincompatible-pointer-types 默认升为 error，这里仅对 fixture oracle 降级。
    rc, msg = run([cc, "-std=c23", "-w", "-Wno-error=incompatible-pointer-types",
                   "-o", exe] + srcs, 120)
    if rc != 0:
        return None, msg.strip()[-160:]
    r = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True, timeout=60)
    return r.returncode & 0xff, ""


def main():
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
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

    npos = nneg = nmulti = 0
    for ent in CASES:
        name, want, body = ent[0], ent[1], ent[2]
        if name.startswith("xu_"):
            # 跨单元：库单元导出 .trvo（它自己没有该结构体类型的对象，成员只经指针形参触达），主单元 -l 它链接
            nmulti += 1
            lib = put("dcl_%s_lib.c" % name, body); main_src = put("dcl_%s_main.c" % name, ent[3])
            trv = main_src[:-2] + ".trv"; trvo = lib[:-2] + ".trvo"
            for stale in (trv, trvo):
                if os.path.exists(stale):
                    os.remove(stale)
            hval, herr = host_oracle(HOSTCC, lib, main_src, s[:-2] + ".host")
            check("跨单元 %s：宿主 oracle = %s" % (name, want), hval == want, "宿主 %r %s" % (hval, herr))
            rc, msg = run([cc, os.path.relpath(lib, ROOT), os.path.relpath(trvo, ROOT)])
            if rc == 0:
                rc, msg = run([cc, os.path.relpath(main_src, ROOT), os.path.relpath(trv, ROOT), "-l", os.path.relpath(trvo, ROOT)])
            got = vm_exit(trv) if rc == 0 and os.path.exists(trv) else None
            check("跨单元 %s：trirv_cc 导出 .trvo、主单元链接，VM 里得 %s" % (name, want), got == hval,
                  "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))
            continue
        s = put("dcl_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        if name.startswith("NEG_"):
            # 诊断用例：同样必须是宿主拒绝的非法 C，trirv_cc 报错退出、不留产物
            nneg += 1
            hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
            check("负例 %s：宿主也拒绝（非法 C）" % name[4:], hval is None, "宿主收了: %r" % hval)
            rc, msg = run([cc, s, trv])
            check("负例 %s：trirv_cc 报错退出、不留产物" % name[4:],
                  rc != 0 and not os.path.exists(trv) and "error" in msg,
                  "rc=%r msg=%r" % (rc, msg.strip()[-240:]))
            continue
        npos += 1
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        check("正例 %s：宿主 oracle = %s" % (name, want), hval == want,
              "宿主 %r %s" % (hval, herr))
        rc, msg = run([cc, s, trv])
        got = vm_exit(trv) if rc == 0 else None
        check("正例 %s：trirv_cc 编译并在 VM 里得 %s" % (name, want), rc == 0 and got == hval,
              "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    print("trirv_cc 声明符文法（运行期对拍宿主）：正例 %d / 负例 %d / 跨单元 %d，共 %d PASS / %d FAIL"
          % (npos, nneg, nmulti, ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
