#!/usr/bin/env python3
"""trirv_cc 初始化落位契约（ADR-52；DEF-INIT-ANON-01/02、DEF-INIT-DESIG-01、具名 union U1/U2/U3 回归）。

宿主 gcc 构建 trirv_cc，再用它编译 C 夹具并交给 VM 执行——测的是**生成代码的语义**。

根因（ADR-52 第三节）：脱糖的位置表按「成员一格」排，展开器按「叶子」消费，两者只在「每个槽恰好一个叶子、
成员下标等于槽下标」时重合。匿名成员打破后一条（2026-12-05 起）；多叶子槽（数组成员、聚合体成员）本来就
打破前一条——`struct { char name[8]; int len; } x = { .len = 3 };` 曾编出 len = 0、name[1] = 3。
union 另被当成结构体铺开：补零盖掉指定成员、多余项写进别的成员、链式设计器穿过 union 成员被拒。

规则（宿主口径，clang 与 gcc 逐例一致；期望值 = clang 现跑）：
  U1 union 在一份初始化列表里只进入一个成员；位置项进首成员，设计器选中哪个成员就进哪个。
  U2 union 列表不给别的成员补零。
  U3 链尾落在 union 成员内部时位置项在该成员内部续接；成员耗尽即整个 union 耗尽。
  U4 union 耗尽之后的位置项是多余项，不写入。
  U5 同一 union 内多个设计器按列表顺序，后者覆盖；设计器换到另一个成员时，前一个成员的初始化整个作废
     （同宽成员上与「后写覆盖」同值，宽度不同的成员上才看得出来）。
  U6 匿名 union 整槽耗尽后续接到外层下一成员；匿名 struct 在组内续接。
  S1 非 union：设计器与位置项按叶子光标落位，多叶子槽的空位整槽跳过。
每个形态跑三种存储期：局部自动、全局、复合字面量。

用法：python3 tests/trirv_cc_init_designator.py
      TRV_CC_BIN=<二进制> 指定别的编译器（红自证、按提交二分）。
"""
import os
import subprocess
import sys

import _bootstrap
from _host_oracle import Case, host_status

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

# ---- 类型前置 ----
T = {
    "U": "union U { int a; int b; };\n",
    "V": "union V { char c[8]; int v; };\n",
    "W": "union W { struct { int x; int y; } s; int l; };\n",
    "V2": "union V2 { int v; int w; };\n",
    "Y": "union Y { struct { int lo; int hi; }; long l; };\n",
    "Q": "union Q { int a[2]; int b[2]; };\n",
    "A": "struct A { int t; union { int u; int v; }; int z; };\n",
    "A2": "struct A2 { int t; union { int u; int v; }; struct { int a; int b; }; };\n",
    "B": "struct B { int t; struct { int a; int b; }; int z; };\n",
    "C": "struct C { int t; union { struct { int lo; int hi; }; long l; }; int z; };\n",
    "E": "struct E { int t; struct { union { int u; int v; }; int k; }; int z; };\n",
    "X": "struct X { int a[3]; int z; };\n",
    "S": "struct S { int p; int q; };\n",
    "F": "struct F { int a[2]; struct { int m; int n; } s; int z; };\n",
    "N": "struct N { char name[8]; int len; };\n",
    "N2": "struct N2 { int id; char buf[4]; int ok; };\n",
    "W2": "struct W2 { int t; union V u; };\n",
    "W4": "struct W4 { int t; union V2 u; int z; };\n",
    "W5": "struct W5 { union U u; int z; };\n",
    "W6": "struct W6 { union W u; int z; };\n",
    "W7": "struct W7 { int z; union U u; };\n",
    "G": "struct G { int a[2]; union V u; int z; };\n",
    "B2": "struct B { int t; struct { int a; int b; } s; int z; };\n",   # 同名不同定义：只在本组用
    "VU": "struct VU { int t; union { char c[4]; int v; }; };\n",
    "CU": "struct CU { int t; struct { int p; union { int x; char c[4]; }; }; int z; };\n",
}


def pre(*keys):
    """类型前置：被引用的联合体 / 结构体定义排在使用者之前。"""
    return "".join(T[k] for k in keys)


# ---- (标题, 前置键, 对象类型, 初始化式, 读数表达式) ----
# 退出码 = 读数 + 1；读数都是小整数。别名读数只取同宽标量成员之间的（跨宽度的别名读数属目标模型差异）。
CASES = [
    # —— U1 / U2 / U4：具名 union ——
    ("union {.b=7} 读 b", ("U",), "union U", "{ .b = 7 }", "q->b"),
    ("union {.b=7} 读 a（同宽别名）", ("U",), "union U", "{ .b = 7 }", "q->a"),
    ("union {1, 2} 读 a（多余项）", ("U",), "union U", "{ 1, 2 }", "q->a"),
    ("union {.a=1, 2} 读 a（多余项）", ("U",), "union U", "{ .a = 1, 2 }", "q->a"),
    ("首成员是聚合体 {1, 2} 读 c[0]", ("V",), "union V", "{ 1, 2 }", "q->c[0]"),
    ("首成员是聚合体 {1, 2} 读 c[1]", ("V",), "union V", "{ 1, 2 }", "q->c[1]"),
    ("{.c={1,2}} 读 c[1]", ("V",), "union V", "{ .c = { 1, 2 } }", "q->c[1]"),
    ("{.c={1,2}} 读 c[2]", ("V",), "union V", "{ .c = { 1, 2 } }", "q->c[2]"),
    ("{.c[1]=2} 读 c[1]", ("V",), "union V", "{ .c[1] = 2 }", "q->c[1]"),
    ("{.v=7} 读 v", ("V",), "union V", "{ .v = 7 }", "q->v"),
    ("{.c={1}, 2} 读 v（多余项不写）", ("V",), "union V", "{ .c = { 1 }, 2 }", "q->v"),
    ("{.c = 1, 2} 读 c[1]（省略后续接）", ("V",), "union V", "{ .c = 1, 2 }", "q->c[1]"),
    ("union W {1, 2} 读 s.y", ("W",), "union W", "{ 1, 2 }", "q->s.y"),
    ("union W {1, 2, 3} 读 l（多余项）", ("W",), "union W", "{ 1, 2, 3 }", "q->l"),
    ("union Y {1, 2} 读 hi（首成员匿名 struct）", ("Y",), "union Y", "{ 1, 2 }", "q->hi"),
    ("union Q {1, 2} 读 a[1]", ("Q",), "union Q", "{ 1, 2 }", "q->a[1]"),
    ("union Q {.b[1]=2} 读 b[1]", ("Q",), "union Q", "{ .b[1] = 2 }", "q->b[1]"),
    # —— U3：链式设计器与续接 ——
    ("union W {.s.x=1, 2} 读 s.y", ("W",), "union W", "{ .s.x = 1, 2 }", "q->s.y"),
    ("union W {.s.x=1, 2} 读 s.x", ("W",), "union W", "{ .s.x = 1, 2 }", "q->s.x"),
    ("union W {.s = 1, 2} 读 s.y", ("W",), "union W", "{ .s = 1, 2 }", "q->s.y"),
    ("union W {.s={1}, 2} 读 s.x", ("W",), "union W", "{ .s = { 1 }, 2 }", "q->s.x"),
    ("union W {.s={1}, 2} 读 s.y", ("W",), "union W", "{ .s = { 1 }, 2 }", "q->s.y"),
    ("union W {.l=5, 6} 读 l", ("W",), "union W", "{ .l = 5, 6 }", "q->l"),
    ("union Y {.lo=1, 2} 读 hi", ("Y",), "union Y", "{ .lo = 1, 2 }", "q->hi"),
    ("union Y {.hi=2, 3} 读 lo（多余项）", ("Y",), "union Y", "{ .hi = 2, 3 }", "q->lo"),
    ("union Y {.hi=2, 3} 读 hi", ("Y",), "union Y", "{ .hi = 2, 3 }", "q->hi"),
    ("union Y {.l=5, 6} 读 hi", ("Y",), "union Y", "{ .l = 5, 6 }", "q->hi"),
    ("union Y {.l=5, 6} 读 l", ("Y",), "union Y", "{ .l = 5, 6 }", "q->l"),
    ("W2 {.u.c[0]=1} 读 u.c[0]", ("V", "W2"), "struct W2", "{ .u.c[0] = 1 }", "q->u.c[0]"),
    ("W2 {.u.c[0]=1, 2} 读 u.c[1]", ("V", "W2"), "struct W2", "{ .u.c[0] = 1, 2 }", "q->u.c[1]"),
    ("W2 {.u.v=5} 读 u.v", ("V", "W2"), "struct W2", "{ .u.v = 5 }", "q->u.v"),
    ("W2 {.u={.v=5}} 读 u.v", ("V", "W2"), "struct W2", "{ .u = { .v = 5 } }", "q->u.v"),
    ("W4 {.t=1,.u.v=5,6} 读 z", ("V2", "W4"), "struct W4", "{ .t = 1, .u.v = 5, 6 }", "q->z"),
    ("W4 {.t=1,.u.v=5,6} 读 u.w（同宽别名）", ("V2", "W4"), "struct W4", "{ .t = 1, .u.v = 5, 6 }", "q->u.w"),
    ("W4 位置 {1,2,3} 读 u.v", ("V2", "W4"), "struct W4", "{ 1, 2, 3 }", "q->u.v"),
    ("W4 位置 {1,2,3} 读 z", ("V2", "W4"), "struct W4", "{ 1, 2, 3 }", "q->z"),
    ("W4 {.u.v=5, 6} 读 z", ("V2", "W4"), "struct W4", "{ .u.v = 5, 6 }", "q->z"),
    ("W4 {.t=1, 2} 读 u.v（位置项进入 union）", ("V2", "W4"), "struct W4", "{ .t = 1, 2 }", "q->u.v"),
    ("W5 {.u={.b=7},.z=1} 读 z", ("U", "W5"), "struct W5", "{ .u = { .b = 7 }, .z = 1 }", "q->z"),
    ("W7 {.z=1, {.b=2, .a=1}} 读 u.a（子列表两次脱糖）", ("U", "W7"), "struct W7", "{ .z = 1, { .b = 2, .a = 1 } }", "q->u.a"),
    ("W7 {.z=1, {.b=2, .a=1}} 读 z", ("U", "W7"), "struct W7", "{ .z = 1, { .b = 2, .a = 1 } }", "q->z"),
    ("W7 {.z=1, {.b=2}} 读 u.a", ("U", "W7"), "struct W7", "{ .z = 1, { .b = 2 } }", "q->u.a"),
    ("W5 {.u={.b=7},.z=1} 读 u.a", ("U", "W5"), "struct W5", "{ .u = { .b = 7 }, .z = 1 }", "q->u.a"),
    ("W6 {.u.s=1, 2} 读 u.s.y", ("W", "W6"), "struct W6", "{ .u.s = 1, 2 }", "q->u.s.y"),
    ("W6 {.u.s=1, 2} 读 z", ("W", "W6"), "struct W6", "{ .u.s = 1, 2 }", "q->z"),
    ("G {.u={1}, 2} 读 z", ("V", "G"), "struct G", "{ .u = { 1 }, 2 }", "q->z"),
    ("G {.u.c[0]=1, 2} 读 u.c[1]", ("V", "G"), "struct G", "{ .u.c[0] = 1, 2 }", "q->u.c[1]"),
    ("G {.u.c[0]=1, 2, 3} 读 z（3 多余）", ("V", "G"), "struct G", "{ .u.c[0] = 1, 2, 3 }", "q->z"),
    # —— U5：同一 union 内多个设计器 ——
    ("union {.a=1, .b=2} 读 a", ("U",), "union U", "{ .a = 1, .b = 2 }", "q->a"),
    ("union {.b=2, .a=1} 读 a", ("U",), "union U", "{ .b = 2, .a = 1 }", "q->a"),
    ("union {.a=1, .a=3} 读 a", ("U",), "union U", "{ .a = 1, .a = 3 }", "q->a"),
    ("union {.b=2, .a=1, .b=4} 读 a", ("U",), "union U", "{ .b = 2, .a = 1, .b = 4 }", "q->a"),
    ("union {1, .b=7} 读 b（位置项之后换成员）", ("U",), "union U", "{ 1, .b = 7 }", "q->b"),
    # —— U5：成员宽度不同时才看得出来——只读被写的那个成员（跨宽度别名读数属目标模型差异，不取宿主值）——
    ("V {.v=2, .c[1]=3} 读 c[0]（换成员作废前一个）", ("V",), "union V", "{ .v = 2, .c[1] = 3 }", "q->c[0]"),
    ("V {.v=2, .c[1]=3} 读 c[1]", ("V",), "union V", "{ .v = 2, .c[1] = 3 }", "q->c[1]"),
    ("V {.c[1]=3, .v=4} 读 v", ("V",), "union V", "{ .c[1] = 3, .v = 4 }", "q->v"),
    ("V {.c[0]=6, .v=2, .c[3]=7} 读 c[0]", ("V",), "union V", "{ .c[0] = 6, .v = 2, .c[3] = 7 }", "q->c[0]"),
    ("V {.c[0]=6, .v=2, .c[3]=7} 读 c[3]", ("V",), "union V", "{ .c[0] = 6, .v = 2, .c[3] = 7 }", "q->c[3]"),
    ("VU {.t=1,.c[0]=3,.c[2]=4} 读 c[0]", ("VU",), "struct VU", "{ .t = 1, .c[0] = 3, .c[2] = 4 }", "q->c[0]"),
    ("VU {.t=1,.c[0]=3,.c[2]=4} 读 c[1]", ("VU",), "struct VU", "{ .t = 1, .c[0] = 3, .c[2] = 4 }", "q->c[1]"),
    ("VU {.v=2, .c[1]=3} 读 c[0]（匿名 union 换成员）", ("VU",), "struct VU", "{ .v = 2, .c[1] = 3 }", "q->c[0]"),
    ("VU {.c[1]=3, .v=4} 读 v", ("VU",), "struct VU", "{ .c[1] = 3, .v = 4 }", "q->v"),
    ("CU {.x=2, .c[1]=3} 读 c[1]（嵌套匿名 union 换成员）", ("CU",), "struct CU", "{ .x = 2, .c[1] = 3 }", "q->c[1]"),
    ("CU {.x=2, .c[1]=3} 读 c[0]", ("CU",), "struct CU", "{ .x = 2, .c[1] = 3 }", "q->c[0]"),
    ("CU {.x = 2, 3, .c[1] = 3} 读 c[0]", ("CU",), "struct CU", "{ .x = 2, 3, .c[1] = 3 }", "q->c[0]"),
    ("CU {.c[0]=6, .c[3]=7} 读 c[0]", ("CU",), "struct CU", "{ .c[0] = 6, .c[3] = 7 }", "q->c[0]"),
    ("CU {.c[0]=6, .c[3]=7} 读 c[3]", ("CU",), "struct CU", "{ .c[0] = 6, .c[3] = 7 }", "q->c[3]"),
    ("CU {.c[0]=6, .c[3]=7} 读 c[1]", ("CU",), "struct CU", "{ .c[0] = 6, .c[3] = 7 }", "q->c[1]"),
    # —— U6：匿名 union / 匿名 struct ——
    ("匿名 union {.t=1,.u=5,6} 读 z", ("A",), "struct A", "{ .t = 1, .u = 5, 6 }", "q->z"),
    ("匿名 union {.t=1,.v=5,6} 读 z", ("A",), "struct A", "{ .t = 1, .v = 5, 6 }", "q->z"),
    ("匿名 union {.t=1,.v=5,6} 读 v", ("A",), "struct A", "{ .t = 1, .v = 5, 6 }", "q->v"),
    ("匿名 union 位置 {1,2,3} 读 u", ("A",), "struct A", "{ 1, 2, 3 }", "q->u"),
    ("匿名 union 位置 {1,2,3} 读 z", ("A",), "struct A", "{ 1, 2, 3 }", "q->z"),
    ("匿名 union {.u=5,6} 读 z", ("A",), "struct A", "{ .u = 5, 6 }", "q->z"),
    ("匿名 union {.u=5,6} 读 t", ("A",), "struct A", "{ .u = 5, 6 }", "q->t"),
    ("匿名 union {.u=5,.t=1} 读 t", ("A",), "struct A", "{ .u = 5, .t = 1 }", "q->t"),
    ("匿名 union {1,2,3,4} 读 z（多余项）", ("A",), "struct A", "{ 1, 2, 3, 4 }", "q->z"),
    ("两个匿名组 {.t=1,.u=5,.a=6,.b=7} 读 a", ("A2",), "struct A2", "{ .t = 1, .u = 5, .a = 6, .b = 7 }", "q->a"),
    ("两个匿名组 {.t=1,.u=5,.a=6,.b=7} 读 b", ("A2",), "struct A2", "{ .t = 1, .u = 5, .a = 6, .b = 7 }", "q->b"),
    ("两个匿名组 {.t=1,.u=5,.a=6,.b=7} 读 u", ("A2",), "struct A2", "{ .t = 1, .u = 5, .a = 6, .b = 7 }", "q->u"),
    ("两个匿名组 {.t=1,.u=5,.a=6,.b=7} 读 t", ("A2",), "struct A2", "{ .t = 1, .u = 5, .a = 6, .b = 7 }", "q->t"),
    ("两个匿名组 {.b=2,.v=3} 读 b", ("A2",), "struct A2", "{ .b = 2, .v = 3 }", "q->b"),
    ("两个匿名组 {.b=2,.v=3} 读 v", ("A2",), "struct A2", "{ .b = 2, .v = 3 }", "q->v"),
    ("两个匿名组 {.b=9} 读 b", ("A2",), "struct A2", "{ .b = 9 }", "q->b"),
    ("两个匿名组 {.v=3} 读 v", ("A2",), "struct A2", "{ .v = 3 }", "q->v"),
    ("两个匿名组 {1,2,3,4} 读 b", ("A2",), "struct A2", "{ 1, 2, 3, 4 }", "q->b"),
    ("两个匿名组 {.a=4} 读 a", ("A2",), "struct A2", "{ .a = 4 }", "q->a"),
    ("匿名 struct {.t=1,.a=6,7} 读 b", ("B",), "struct B", "{ .t = 1, .a = 6, 7 }", "q->b"),
    ("匿名 struct {.t=1,.a=6,7} 读 z", ("B",), "struct B", "{ .t = 1, .a = 6, 7 }", "q->z"),
    ("匿名 struct {.t=1,.b=6,7} 读 z", ("B",), "struct B", "{ .t = 1, .b = 6, 7 }", "q->z"),
    ("匿名 struct {.t=1,.b=6,7} 读 b", ("B",), "struct B", "{ .t = 1, .b = 6, 7 }", "q->b"),
    ("匿名 struct 位置 {1,2,3,4} 读 b", ("B",), "struct B", "{ 1, 2, 3, 4 }", "q->b"),
    ("匿名 struct 位置 {1,2,3,4} 读 z", ("B",), "struct B", "{ 1, 2, 3, 4 }", "q->z"),
    ("匿名 struct {.a=6,7} 读 b", ("B",), "struct B", "{ .a = 6, 7 }", "q->b"),
    ("匿名 struct {.a=6,7} 读 t", ("B",), "struct B", "{ .a = 6, 7 }", "q->t"),
    ("匿名 struct {.b=6,7} 读 z", ("B",), "struct B", "{ .b = 6, 7 }", "q->z"),
    ("匿名 struct {.t=1, {2, 3}} 读 b", ("B",), "struct B", "{ .t = 1, { 2, 3 } }", "q->b"),
    ("匿名 struct {.t=1, {2, 3}} 读 z", ("B",), "struct B", "{ .t = 1, { 2, 3 } }", "q->z"),
    # —— 嵌套：匿名 union 里套匿名 struct ——
    ("嵌套 {1,{2,3}} 读 hi", ("C",), "struct C", "{ 1, { 2, 3 } }", "q->hi"),
    ("嵌套 {1,2,3} 读 hi", ("C",), "struct C", "{ 1, 2, 3 }", "q->hi"),
    ("嵌套 {1,2,3} 读 lo", ("C",), "struct C", "{ 1, 2, 3 }", "q->lo"),
    ("嵌套 {.t=1,.lo=2,.hi=3} 读 hi", ("C",), "struct C", "{ .t = 1, .lo = 2, .hi = 3 }", "q->hi"),
    ("嵌套 {.t=1,.lo=2,.hi=3} 读 lo", ("C",), "struct C", "{ .t = 1, .lo = 2, .hi = 3 }", "q->lo"),
    ("嵌套 {.t=1,.hi=3} 读 lo", ("C",), "struct C", "{ .t = 1, .hi = 3 }", "q->lo"),
    ("嵌套 {.t=1,.hi=3} 读 hi", ("C",), "struct C", "{ .t = 1, .hi = 3 }", "q->hi"),
    ("嵌套 {.t=1,.hi=3,4} 读 z", ("C",), "struct C", "{ .t = 1, .hi = 3, 4 }", "q->z"),
    ("嵌套 {.t=1,.hi=3,4} 读 hi", ("C",), "struct C", "{ .t = 1, .hi = 3, 4 }", "q->hi"),
    ("嵌套 {.t=1,.lo=2,3} 读 hi", ("C",), "struct C", "{ .t = 1, .lo = 2, 3 }", "q->hi"),
    ("嵌套 {.t=1,.lo=2,3} 读 z", ("C",), "struct C", "{ .t = 1, .lo = 2, 3 }", "q->z"),
    ("嵌套 {.t=1,.lo=2,3,4} 读 z", ("C",), "struct C", "{ .t = 1, .lo = 2, 3, 4 }", "q->z"),
    ("嵌套 {.t=1,.l=2} 读 lo", ("C",), "struct C", "{ .t = 1, .l = 2 }", "q->lo"),
    ("嵌套 {.t=1,.l=2} 读 hi", ("C",), "struct C", "{ .t = 1, .l = 2 }", "q->hi"),
    ("嵌套 {.t=1,.l=2} 读 z", ("C",), "struct C", "{ .t = 1, .l = 2 }", "q->z"),
    ("嵌套 位置 {1,2,3,4} 读 z", ("C",), "struct C", "{ 1, 2, 3, 4 }", "q->z"),
    ("嵌套 {.t=1, 2, 3} 读 hi", ("C",), "struct C", "{ .t = 1, 2, 3 }", "q->hi"),
    ("嵌套 {.t=1, 2, 3} 读 z", ("C",), "struct C", "{ .t = 1, 2, 3 }", "q->z"),
    ("嵌套 {.t=1, 2, 3, 4} 读 z", ("C",), "struct C", "{ .t = 1, 2, 3, 4 }", "q->z"),
    ("嵌套 {1,{.hi=3}} 读 hi", ("C",), "struct C", "{ 1, { .hi = 3 } }", "q->hi"),
    ("嵌套 {1,{.l=5}} 读 l", ("C",), "struct C", "{ 1, { .l = 5 } }", "q->l"),
    # —— 匿名 struct 里套匿名 union ——
    ("E {.t=1,.u=5,6} 读 k", ("E",), "struct E", "{ .t = 1, .u = 5, 6 }", "q->k"),
    ("E {.t=1,.k=6,7} 读 z", ("E",), "struct E", "{ .t = 1, .k = 6, 7 }", "q->z"),
    ("E {.k=6,7} 读 k", ("E",), "struct E", "{ .k = 6, 7 }", "q->k"),
    ("E {.k=6,7} 读 z", ("E",), "struct E", "{ .k = 6, 7 }", "q->z"),
    ("E {.t=1,.v=5,.k=6} 读 k", ("E",), "struct E", "{ .t = 1, .v = 5, .k = 6 }", "q->k"),
    ("E {.t=1,.v=5,.k=6} 读 v", ("E",), "struct E", "{ .t = 1, .v = 5, .k = 6 }", "q->v"),
    ("E 位置 {1,2,3,4} 读 k", ("E",), "struct E", "{ 1, 2, 3, 4 }", "q->k"),
    ("E 位置 {1,2,3,4} 读 z", ("E",), "struct E", "{ 1, 2, 3, 4 }", "q->z"),
    # —— S1：多叶子槽（DEF-INIT-DESIG-01）——
    ("N {.len=3} 读 len", ("N",), "struct N", "{ .len = 3 }", "q->len"),
    ("N {.len=3} 读 name[1]", ("N",), "struct N", "{ .len = 3 }", "q->name[1]"),
    ("N {.len=3} 读 name[0]", ("N",), "struct N", "{ .len = 3 }", "q->name[0]"),
    ("N2 {.ok=1} 读 ok", ("N2",), "struct N2", "{ .ok = 1 }", "q->ok"),
    ("N2 {.ok=1} 读 id", ("N2",), "struct N2", "{ .ok = 1 }", "q->id"),
    ("X {.z=4} 读 z", ("X",), "struct X", "{ .z = 4 }", "q->z"),
    ("X {.z=4} 读 a[0]", ("X",), "struct X", "{ .z = 4 }", "q->a[0]"),
    ("X {.z=4} 读 a[1]", ("X",), "struct X", "{ .z = 4 }", "q->a[1]"),
    ("X {.z=4} 读 a[2]", ("X",), "struct X", "{ .z = 4 }", "q->a[2]"),
    ("X {.a[1]=2} 读 a[1]", ("X",), "struct X", "{ .a[1] = 2 }", "q->a[1]"),
    ("X {.a[1]=2} 读 a[0]", ("X",), "struct X", "{ .a[1] = 2 }", "q->a[0]"),
    ("X {.a[1]=2} 读 z", ("X",), "struct X", "{ .a[1] = 2 }", "q->z"),
    ("X {.z=4, 5} 读 z（多余项）", ("X",), "struct X", "{ .z = 4, 5 }", "q->z"),
    ("X {.z=4, 5} 读 a[2]", ("X",), "struct X", "{ .z = 4, 5 }", "q->a[2]"),
    ("X {.a[0]=1,.z=4} 读 z", ("X",), "struct X", "{ .a[0] = 1, .z = 4 }", "q->z"),
    ("X {.a={1},.z=4} 读 z", ("X",), "struct X", "{ .a = { 1 }, .z = 4 }", "q->z"),
    ("X {.z=4,.a={1}} 读 z", ("X",), "struct X", "{ .z = 4, .a = { 1 } }", "q->z"),
    ("X {.z=4,.a[1]=2} 读 a[1]", ("X",), "struct X", "{ .z = 4, .a[1] = 2 }", "q->a[1]"),
    ("X {.z=4,.a[1]=2} 读 z", ("X",), "struct X", "{ .z = 4, .a[1] = 2 }", "q->z"),
    ("X {.z=4,.a[1]=2,7} 读 a[2]", ("X",), "struct X", "{ .z = 4, .a[1] = 2, 7 }", "q->a[2]"),
    ("X {.z=4,.a[1]=2,7} 读 z", ("X",), "struct X", "{ .z = 4, .a[1] = 2, 7 }", "q->z"),
    ("X {.a[2]=3} 读 a[0]", ("X",), "struct X", "{ .a[2] = 3 }", "q->a[0]"),
    ("F {.z=4} 读 z", ("F",), "struct F", "{ .z = 4 }", "q->z"),
    ("F {.z=4} 读 s.m", ("F",), "struct F", "{ .z = 4 }", "q->s.m"),
    ("F {.z=4} 读 a[0]", ("F",), "struct F", "{ .z = 4 }", "q->a[0]"),
    ("F {.s.n=4} 读 s.n", ("F",), "struct F", "{ .s.n = 4 }", "q->s.n"),
    ("F {.s.n=4} 读 s.m", ("F",), "struct F", "{ .s.n = 4 }", "q->s.m"),
    ("F {.s.n=4} 读 z", ("F",), "struct F", "{ .s.n = 4 }", "q->z"),
    ("F {.s.n=4, 5} 读 z", ("F",), "struct F", "{ .s.n = 4, 5 }", "q->z"),
    ("F {.s.m=4, 5} 读 s.n", ("F",), "struct F", "{ .s.m = 4, 5 }", "q->s.n"),
    ("F {.a[1]=3, 4} 读 s.m", ("F",), "struct F", "{ .a[1] = 3, 4 }", "q->s.m"),
    ("F {.a[1]=3, 4, 5, 6} 读 z", ("F",), "struct F", "{ .a[1] = 3, 4, 5, 6 }", "q->z"),
    ("F {.s={1,2}, 3} 读 z", ("F",), "struct F", "{ .s = { 1, 2 }, 3 }", "q->z"),
    ("F {.s = 1, 2, 3} 读 s.n", ("F",), "struct F", "{ .s = 1, 2, 3 }", "q->s.n"),
    ("F {.s = 1, 2, 3} 读 z", ("F",), "struct F", "{ .s = 1, 2, 3 }", "q->z"),
    ("F {.a={1}, 2} 读 s.m", ("F",), "struct F", "{ .a = { 1 }, 2 }", "q->s.m"),
    ("F {.a = 1, 2, 3, 4} 读 s.n", ("F",), "struct F", "{ .a = 1, 2, 3, 4 }", "q->s.n"),
    ("F {.a = 1, 2, 3, 4} 读 z", ("F",), "struct F", "{ .a = 1, 2, 3, 4 }", "q->z"),
    ("B2 {.s = 1, 2, 3} 读 s.b", ("B2",), "struct B", "{ .s = 1, 2, 3 }", "q->s.b"),
    ("B2 {.s = 1, 2, 3} 读 z", ("B2",), "struct B", "{ .s = 1, 2, 3 }", "q->z"),
    ("B2 {.s.b=1, 2} 读 z", ("B2",), "struct B", "{ .s.b = 1, 2 }", "q->z"),
    ("B2 {.s={1,2}, 3} 读 z", ("B2",), "struct B", "{ .s = { 1, 2 }, 3 }", "q->z"),
]

# 数组对象的形态：(标题, 前置键, 元素类型, 元素个数, 初始化式, 读数表达式)
ARR = [
    ("S arr[2]={[1]=5, 6} 读 arr[1].p", ("S",), "struct S", 2, "{ [1] = 5, 6 }", "q[1].p"),
    ("S arr[2]={[1]=5, 6} 读 arr[1].q", ("S",), "struct S", 2, "{ [1] = 5, 6 }", "q[1].q"),
    ("S arr[2]={[1]=5, 6} 读 arr[0].p", ("S",), "struct S", 2, "{ [1] = 5, 6 }", "q[0].p"),
    ("S arr[2]={[1].p=5, 6} 读 arr[1].q", ("S",), "struct S", 2, "{ [1].p = 5, 6 }", "q[1].q"),
    ("S arr[2]={[1].q=5, 6} 读 arr[0].p", ("S",), "struct S", 2, "{ [1].q = 5, 6 }", "q[0].p"),
    ("S arr[3]={[1]=5,6,7} 读 arr[2].p", ("S",), "struct S", 3, "{ [1] = 5, 6, 7 }", "q[2].p"),
    ("S arr[3]={[1]=5,6,7,8} 读 arr[2].q", ("S",), "struct S", 3, "{ [1] = 5, 6, 7, 8 }", "q[2].q"),
    ("S arr[2]={[0].q=5, 6} 读 arr[1].p", ("S",), "struct S", 2, "{ [0].q = 5, 6 }", "q[1].p"),
    ("U arr[3]={1,2,3} 读 arr[1].a", ("U",), "union U", 3, "{ 1, 2, 3 }", "q[1].a"),
    ("U arr[2]={{.b=1},{2}} 读 arr[0].b", ("U",), "union U", 2, "{ { .b = 1 }, { 2 } }", "q[0].b"),
    ("U arr[2]={{.b=1},{2}} 读 arr[1].a", ("U",), "union U", 2, "{ { .b = 1 }, { 2 } }", "q[1].a"),
]


def build():
    """默认取当前源码的规范构建；TRV_CC_BIN 可指定别的二进制（红自证、按提交二分时用）。"""
    from _build_cache import build_host_cc
    return os.environ.get("TRV_CC_BIN") or build_host_cc()


def pieces(st, ty, init, expr, gname):
    """一种存储期的两个部件：(文件作用域声明, main 的块内语句)。VM 程序与宿主并编程序都由它们拼成。"""
    if st == "局部":
        return "", ty + " o = " + init + "; volatile " + ty + " *q = &o;"
    if st == "全局":
        return ty + " " + gname + " = " + init + ";", "volatile " + ty + " *q = &" + gname + ";"
    return "", "volatile " + ty + " *q = &(" + ty + ")" + init + ";"


def vm_program(p, gdecl, body, expr):
    """交给 trirv_cc 的完整程序：`return (expr) + 1;`，退出码 = 读数 + 1。"""
    if gdecl:
        return p + gdecl + "\nint pre[4] = { 5, 6, 7, 8 };\nint main(void){ " + body + " return (" + expr + ") + 1; }\n"
    return p + "int main(void){ " + body + " return (" + expr + ") + 1; }\n"


STATES = ("局部", "全局", "复合字面量")


def programs(title, keys, ty, init, expr):
    """同一形态的三种存储期 → [(态, VM 程序)]。"""
    p = pre(*keys)
    return [(st, vm_program(p, *pieces(st, ty, init, expr, "g"), expr)) for st in STATES]


def arr_pieces(st, ty, n, init, expr, gname):
    """数组形态的两个部件（同 pieces；没有复合字面量态）。"""
    if st == "局部":
        return "", ty + " o[" + str(n) + "] = " + init + "; volatile " + ty + " *q = o;"
    return ty + " " + gname + "[" + str(n) + "] = " + init + ";", "volatile " + ty + " *q = " + gname + ";"


def items():
    """全部用例 → [(名称, VM 程序, 宿主用例)]。全局对象在 VM 程序里叫 g，在宿主并编程序里叫 g<序号>。"""
    out = []
    for title, keys, ty, init, expr in CASES:
        p = pre(*keys)
        for st in STATES:
            gh, bh = pieces(st, ty, init, expr, "g%d" % len(out))
            out.append(("%s｜%s" % (st, title),
                        vm_program(p, *pieces(st, ty, init, expr, "g"), expr),
                        Case(p, gh, bh, expr)))
    for title, keys, ty, n, init, expr in ARR:
        p = pre(*keys)
        for st in ("局部", "全局"):
            gh, bh = arr_pieces(st, ty, n, init, expr, "g%d" % len(out))
            out.append(("%s｜%s" % (st, title),
                        vm_program(p, *arr_pieces(st, ty, n, init, expr, "g"), expr),
                        Case(p, gh, bh, expr)))
    return out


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
    return (int(e.split("exit=")[-1].split()[0]) - 1) & 0xFF, ""


def main():
    from concurrent.futures import ThreadPoolExecutor
    binp = build()
    env = dict(os.environ)
    env["TRV_CC_STRICT"] = env.get("TRV_CC_STRICT", "1")
    hd = _bootstrap.run_dir()
    everything = items()
    # 宿主：同类型前置的用例并成一个程序，期望值 = clang 现跑。oracle 给的是进程退出码，读数 = 退出码 − 1
    status = host_status([c for _, _, c in everything], hd, _bootstrap.inner_jobs(4))
    want = [None if v is None else v - 1 for v in status]
    # VM：每个程序单独编译、单独跑；套件内并行度由门禁 runner 经 TRV_SUITE_JOBS 协调
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        got = list(ex.map(lambda iv: vm_run(binp, iv[1][1], "id%d" % iv[0], env), enumerate(everything)))
    cnt = {"PASS": 0, "FAIL": 0, "MISS": 0}
    for i, (name, _, _) in enumerate(everything):
        if want[i] is None:
            cnt["MISS"] += 1
            print("  MISS [%s] 宿主编不过——用例本身无效" % name)
        elif got[i][0] == want[i]:
            cnt["PASS"] += 1
        else:
            cnt["FAIL"] += 1
            g, why = got[i]
            print("  FAIL [%s] 宿主 %d / VM %s" % (name, want[i], why if why else str(g)))
    total = sum(cnt.values())
    print("trirv_cc 初始化落位契约：%d PASS / %d FAIL" % (cnt["PASS"], cnt["FAIL"])
          + (" / %d MISS" % cnt["MISS"] if cnt["MISS"] else "")
          + "（%d 项 = 规则形态 %d 个 × 局部 / 全局 / 复合字面量 + 数组形态 %d 个 × 局部 / 全局；期望值 = clang 现跑）"
          % (total, len(CASES), len(ARR)))
    return 0 if cnt["FAIL"] == 0 and cnt["MISS"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
