#!/usr/bin/env python3
"""X1-T0b 双轨锁（RFC-M4-02）：TRV_CPP_IR=0（C 文本路径）与 TRV_CPP_IR=1（Typed-HIR 直出路径）
最终 .trv 逐字节相同 + 双向防真空计数 + 负例 + 变异红。

覆盖：
  C  模块集（27 文件 / 124 函数 / 2195 节点：T0b-1 的 13 个 + T0b-2 的 14 个）+ 合成正例：
     每个程序 mode 0 = tricpp 写 .c → trirv_cc → .trv；
     mode 1 = tricpp 写 .hir（无 .c）→ trirv_cc --hir → .trv；两轨最终 .trv 逐字节相同，且 mode 1 退出码与 Golden 一致。
     楔子 test48_div_zero 另带 T0a 的细粒度锚点。降级 C 里调 __tri_new / __tri_delete 的程序（test15_new、
     test19_dtor、test30_newdel）两条路径都链同一组运行库（用工作树编译器现编）。
  G  准入门禁的裁决器（G-ELIGIBLE）：直出成立的条件是「C 前端对降级 C 走 HIR 路径」——那条路径与 --hir 装载
     共用发射器，两轨相同才有结构保证。生产者（cpp/c/cpp_ir_gate.c）按 C 前端的准入选件预测这个裁决并拒收会回退的
     形状。这里用 C 前端自己的裁决器复核：降级 C 以 TRV_HIR_EXPR=1 TRV_HIR_EXPR_STATS=1 编一遍，
     HIRFN <函数> 1/0 逐函数给出走没走 HIR 路径。门禁接受的程序必须全 1；门禁以「C 前端回退」拒绝的形状必须确有 0。
  P  防真空（G-NOT-VACUOUS）：mode 1 的 tricpp stderr 打 CPPIR fns=<F> nodes=<N>、trirv_cc --hir 打 HIRCONS fns=<F> nodes=<N>；
     <F>/<N> 钉在 C 前端自己的 HIR 读数上（T0b-1 对拍时逐文件核过：两轨的 HIR 同形，不只是「>0」）；mode 0 无 CPPIR；
     mode 1 目录里有 .hir 且没有 .c。
  S  全语料扫描：cpp/tests 的每一份程序过一遍直出路径，只许三种结局——rc=0 且有 .hir（本批范围内）/
     rc=1 且无产物（越界拒绝）/ rc=2 且无产物（前端诊断：负例程序）；信号、rc>=3、失败却留下产物都是
     生产者的崩溃路径。直出成功的每一份（模块集之外也算）都必须两轨逐字节相同，且 C 前端对它的降级 C
     全走 HIR 路径；门禁以「C 前端回退」拒绝的，裁决器必须确认 C 前端确实回退（镜像有误会在这里露出来）。
     「未比」（降级 C 编不出来）必须为 0——链运行库之后没有编不出来的理由。
  N  负例：
     - 入口互斥：默认 trirv_cc 喂 .hir、trirv_cc --hir 喂 .c 都必须非零失败且无 .trv；
     - 生产者越界，三组，同一份源码 mode 0 必须能降级（否则负例是假的），mode 1 必须非零失败且不留下
       .c/.hir（禁止静默回退 C 文本）：
       OUT_OF_SCOPE   T0 之外的形态（异常、类类型成员、拷贝构造的初始化……），生产者自己不降；
       GATE_FALLBACK  C 前端会回退旧路径的形态（值位置的成员复合赋值……——
                      W2.2-S9 起成员/解引用/引用的复合赋值与值位置普通赋值已放行、W2.2-S10 起 9/32 实参调用
                      已放行迁入正例表，门禁 / 生产者 / 装载器同步 64；W2.2-S26 起 bool 的 ++ 由 C 前端
                      放行并迁入正例表）——裁决器必须报出回退函数。
                      这些形态在加门禁之前被生产者接受，其中 9 类两轨字节不同（p++ 还是错编：步长没缩放）；
       GATE_STRICTER  写明的从严项：C 前端不回退，但 --hir 装载器的校验或本批节点集不收——指针比较 /
                      指针作条件 / 指针作逻辑操作数（hir_verify T4/T9/T2）、非 void 函数的空 return、
                      &引用变量 与 &(*p)（BIN sub=-2 的 rwcopy 装载器在 W3.3 已放开；此处仍为 C 前端
                      自身判据面）、负的 case 标签（C 前端自己的 HIR 路径对它是错的）。
     - 消费侧畸形模块文本：截断 / 坏类型 / 坏结构体 / 坏节点引用 / 重复 / 越界 / 孤儿节点 / RETURN 与返回类型不自洽，
       一律拒收且无 .trv。
  M  变异红：在真实模块文本的副本里改常量 / 换比较 / 换实参序 / 换存储形态 / 改语句序 / 改全局初值，
     产物必须不同或编译失败（证明测试不是在比较两份相同输入）。
"""
import glob
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc
from _golden_dual import Golden

import cpp_mode0_golden  # X1-T2-b-1：多基 SYNTH 的源码单源

ROOT = _bootstrap._R
CPP_DIR = os.path.join("cpp", "tests")
WEDGE = os.path.join(CPP_DIR, "test48_div_zero.cpp")
WEDGE_EXIT = 136      # Golden 冻结点 449962d：test48_div_zero.cpp exit 136

# 模块集：(源文件, Golden 退出码, 函数数, HIR 节点数)。Golden 取自 tests/golden/routeb-449962d.json
# （与 tests/cpp_frontend_e2e.py 同源）；函数数 / 节点数 = C 前端自己的 HIR 读数（降级 C → trirv_cc 的节点表），
# 两轨的 CPPIR / HIRCONS 都钉在这上面。
# T0b-1：13 文件（12 + 楔子）/ 61 函数 / 790 节点。
MODULES_T0B1 = [
    ("test01_counter.cpp", 2, 4, 37),
    ("test04_ref.cpp", 99, 4, 29),
    ("test05_refparam.cpp", 25, 4, 42),
    ("test06_const.cpp", 19, 5, 46),
    ("test11_default.cpp", 69, 4, 78),
    ("test13_namespaces.cpp", 44, 7, 76),
    ("test14_externc.cpp", 25, 4, 50),
    ("test20_static.cpp", 9, 4, 75),
    ("test22_nested.cpp", 17, 5, 64),
    ("test50_default_methods.cpp", 69, 5, 97),
    ("test51_operator_more.cpp", 94, 8, 125),
    ("test56_namespace_free.cpp", 26, 6, 63),
]
# T0b-2：14 文件 / 63 函数 / 1405 节点——RAII/dtor/__tmp、new-delete、switch、循环、三目、逻辑、incdec、
# char/bool、强转、复合赋值、非块体。
MODULES_T0B2 = [
    ("test08b_lifetime.cpp", 7, 3, 32),
    ("test10_lifetime.cpp", 56, 4, 117),
    ("test12_freefunc.cpp", 33, 8, 126),
    ("test15_new.cpp", 57, 6, 127),
    ("test19_dtor.cpp", 28, 4, 89),
    ("test30_newdel.cpp", 42, 9, 95),
    ("test31c_dynamic.cpp", 0, 2, 15),
    ("test58_ctor_dtor_log.cpp", 63, 4, 68),
    ("test60_raii_dup.cpp", 33, 4, 63),
    ("test61_block_dtor.cpp", 66, 4, 64),
    ("test69_switch.cpp", 31, 3, 148),
    ("test70_char_literal.cpp", 135, 2, 130),
    ("test71_bool_literal.cpp", 118, 4, 120),
    ("test74_nonblock_body.cpp", 41, 6, 192),
    # 聚合体 ABI 批 C（2026-12-19）迁入：按值类类型族四文件——COPYINIT-from-sret-call
    # （H_S_COPY(H_FRAME, CALL)）、弃值聚合调用（EVAL）、调用结果物化（hoist 通道 2，
    # 含 NK_BIN->call）、按值形参（abase/arg 块）与 ptr 成员接收者（ir_recv LOAD 包裹）。
    # exit/fns/nodes 均为迁移时实测（两轨逐字节相同）。
    ("test17_ctor_expr.cpp", 44, 6, 110),
    ("test18_struct_assign.cpp", 136, 6, 122),
    ("test57_fwd_method.cpp", 5, 5, 38),
    ("test59_class_byvalue.cpp", 77, 5, 52),
    # X1-T1（2026-12-19）迁入：单继承四文件——__base 子对象平铺布局（STRUCT 行基类
    # 成员在前）、基类构造链（SP_BASE → CONV(NONE) 包裹的 (Base*)this_ 上转，镜像
    # C 文本 cast-arg 的慢路径 staging 序）、跨层成员访问（ir_check_owner 单继承链
    # 放行 + 基类尺寸累计偏移）、基类方法的隐式 this 上转（ir_recv 的 NK_THIS 支）。
    # exit/fns/nodes 均为迁移时实测（两轨逐字节相同；test31 链 libc）。
    ("test03_inherit.cpp", 5, 5, 39),
    ("test09_sema.cpp", 70, 7, 68),
    ("test28_access.cpp", 36, 8, 113),   # X1-T2-b-1：112 → 113（继承成员基址包 CONV NONE）
    ("test31_casts.cpp", 177, 6, 142),
    # X1-T1p（2026-12-19）迁入：char/bool 结构体成员（类模板实例化的 char 成员面
    # ——STRUCT 行 tytok=char、align 1 平铺偏移；消费端 load_mem/store_mem 按类型
    # LB/SB 既有）。exit/fns/nodes 为迁移时实测（两轨逐字节相同）。
    ("test41_ctemplate.cpp", 28, 5, 73),
    ("test42_ctemplate2.cpp", 136, 10, 114),
    # X1-test66（2026-12-19）迁入：值位置复合赋值（CADD/CSUB 值节点 sub=-3/-4）——
    # 解引用-调用左值（__cmpd 槽「地址只求一次」通道）、全局左值（cv1 两段式）、
    # 嵌套复合（外层语句面 STORE+BIN 自更新捷径 + 内层值面 CADD 直用本体）、
    # 赋值 RHS 物化（dstof）与指针 ± 整型（语句面走缩放通路）。单次求值后
    # 生产者节点数=旧口径去孤儿（e->a/e->b 各只降一遍）。
    # exit/fns/nodes 为迁移时实测（两轨逐字节相同；VM exit=65 == golden）。
    ("test66_compound_assign.cpp", 65, 4, 144),
    # X1-T2-a（2026-12-19）迁入：单继承虚表/RTTI 四文件——X_v 表结构/X_vt 全零实例/
    # X_ti 串（虚类无 _tiid，序号按全类序推进）、ctor 赋槽（根自身块+本类新槽块
    # 各一遍=降级 C 双写 quirk；派生覆盖根槽=派生链 impl）、虚分派（vptr=直发
    # LOAD `LW t0,0(s6)`、槽=MEMBER+LOAD `ADDI+LW`、H_CALL sub=1 间接）、typeid
    # （静态=X_ti 地址/动态=MEMBER 链带 rwcopy）、dynamic_cast=__dc_N helper
    # （if obj==0 return 0; 逐 ti 指针同一性 return obj; 尾 return 0；常量按
    # ptr 型发出 T4 同型）、ptr==0 字面量（0 常量按指针型发出）。
    # exit/fns/nodes 为迁移时实测（两轨逐字节相同；VM exit=golden）。
    ("test24_virtual.cpp", 59, 6, 143),   # X1-T2-b-1：142 → 143（虚根头访问基址转虚根视图）
    ("test27_purevirtual.cpp", 30, 7, 130),   # X1-T2-b-1：129 → 130
    ("test32_typeid.cpp", 13, 6, 173),   # X1-T2-b-1：170 → 173
    ("test33_dyncast.cpp", 44, 10, 227),   # X1-T2-b-1：225 → 227
]
# X1-T2-b-1（2026-12-20）：非虚多基直出。test43 是语料里唯一的多基文件（降级 C 全函数走 C 前端
# HIR 路径）。Golden 同 tests/cpp_frontend_e2e.py；函数数 / 节点数 = X1 生产者读数。
MODULES_T2B1 = [
    ("test43_multiinherit.cpp", 21, 7, 91),
]
# X1-T2-b-2a（2026-12-20）：带虚多基（非嵌套）直出——附加虚表 X_vt<seq>、thunk、ctor 附加表块、
# __dc_N owner 形、虚调用接收者调到虚根子对象。语料里带附加虚表的三个文件：test44 / test53 入集
# （降级 C 全函数走 C 前端 HIR 路径）；test45_integration 另带 try/catch（EH 轨拒收），不入。
MODULES_T2B2A = [
    ("test44_mivirtual.cpp", 33, 9, 175),
    ("test53_mi_virtual.cpp", 33, 9, 175),
]
# W3.3（2026-12-22）：非异常最后 3 份语料——聚合体整块拷贝（H_S_COPY，含解引用目标 rwcopy）、
# 隐式/用户拷贝构造初始化（NK_COPYINIT）、类类型成员构造/析构（init_plan SP_MEMBER + 成员 dtor）。
MODULES_W3 = [
    ("test23_ops_ptr.cpp", 118, 7, 120),
    ("test29_copy.cpp", 161, 8, 130),
    ("test77_member_init.cpp", 73, 7, 119),
]
MODULES = MODULES_T0B1 + MODULES_T0B2 + MODULES_T2B1 + MODULES_T2B2A + MODULES_W3
LIBC_FILES = {"test15_new", "test19_dtor", "test30_newdel", "test31_casts",
    "test23_ops_ptr", "test24_virtual", "test27_purevirtual", "test32_typeid", "test33_dyncast"}
# 降级 C 调 __tri_new / __tri_delete 的程序：两条路径都链运行库（test31：new Box31/delete）；
# X1-T2-a：虚表四文件同 test31（new/delete 链运行库）。
# 模块集（含楔子 1 函数 / 8 节点）的合计，钉死：少一个文件、少一批节点都会在这里露出来。
# 3065 → 3190 = 旧口径去孤儿（四文件节点 152/132/127/198 → 148/130/120/192，−19）+ test66（+144）。
# 3190 → 3856 = X1-T2-a 虚表四文件（142/129/170/225 = +666；函数 191 + 29 = 220）。
# 3856 → 3955 = X1-T2-b-1：test43（7 函数 / 91 节点）+ 既有模块 +8（继承成员基址 / 虚根头访问的
# CONV NONE：test28 +1、test24 +1、test27 +1、test32 +3、test33 +2）；函数 220 + 7 = 227。
# 3955 → 4305 = X1-T2-b-2a：test44 / test53（各 9 函数 / 175 节点）；函数 227 + 18 = 245。
# 4305 → 4674 = W3.3：test23/test29/test77（7/8/7 函数、120/130/119 节点）；文件 45 + 3 = 48，函数 245 + 22 = 267。
PIN_FILES, PIN_FNS, PIN_NODES = 48, 267, 4674

# 合成正例：模块集没碰到、但属于 T0b 范围的形态，与模块集同一套两轨对拍。期望退出码是手算的。
# 前两条是 T0a 的越界负例（当时必须拒绝），T0b-1 起转正——转正必须有正例盯着，否则「撤负例」就等于删覆盖。
# 其余是 T0b-2 的形态锚点：其中「成员显式自赋值」「箭头成员自增」「this 成员自增」「局部自更新带调用」
# 「大常量」「乘法强度削减边界」「乘法 1024」是准入门禁判据边界上的正例（门禁不得误拒）。


def _dc_src(nsub):
    """A ← M ← S1..Snsub；main 向 M* 下行 dynamic_cast——__dc_N 的可接受集 = M ∪ 派生类 = nsub + 1 条 ti。
    nsub=15 恰好装满定长 16；nsub=16 是第 17 条（见「容量硬报错」负例）。"""
    ls = ["class A { public: virtual int f() { return 1; } };",
          "class M : public A { public: int f() { return 2; } };"]
    for i in range(1, nsub + 1):
        ls.append("class S%d : public M { public: int f() { return %d; } };" % (i, 2 + i))
    ls.append("int main() { A* a = new M(); M* m = dynamic_cast<M*>(a); return m == 0 ? 0 : m->f(); }")
    return "\n".join(ls) + "\n"


SYNTH = [
    ("全局读写", "int g = 5;\nint main() { g = g + 1; return g; }\n", 6, 1, 10),
    ("指针局部 + 解引用存储", "int main() { int x = 0; int* p = &x; *p = 7; return x; }\n", 7, 1, 14),
    ("for 循环", "int main() { int s = 0; for (int i = 0; i < 3; i = i + 1) s = s + i; return s; }", 3, 1, 25),
    ("while 循环", "int main() { int n = 3; while (n > 0) n = n - 1; return n; }", 0, 1, 16),
    ("switch", "int main() { int a = 2; switch (a) { case 2: return 5; } return 0; }", 5, 1, 13),
    ("break", "int main() { int n = 0; while (1) { n = n + 1; if (n > 2) break; } return n; }", 3, 1, 20),
    ("continue", "int main() { int s = 0; for (int i = 0; i < 5; ++i) { if (i == 2) continue; s += i; } return s; }", 8, 1, 27),
    ("三目", "int main() { int a = 1; return a > 0 ? 7 : 8; }", 7, 1, 11),
    ("逻辑与", "int main() { int a = 1; return a && 0; }", 0, 1, 8),
    ("逻辑或", "int main() { int a = 1; return a || 0; }", 1, 1, 8),
    ("后置 ++", "int main() { int a = 1; a++; return a; }", 2, 1, 9),
    ("前置 --", "int main() { int a = 1; --a; return a; }", 0, 1, 9),
    ("复合赋值", "int main() { int a = 1; a += 2; return a; }", 3, 1, 11),
    # DEF-HIR-BIGADD-01（③，2026-12-18）后从 GATE_FALLBACK 迁入：x ± 越界常量（>1093）——
    # C 前端判据放行（发射器常量池装载 + 就地 ADD/SUB，两轨逐字节相同）、门禁镜像同步撤界。
    ("自更新大常量", "int main() { int x = 3; x += 2000; return x; }", 211, 1, 11),
    # DEF-HIR-STALE-01（④，2026-12-18）后从 GATE_FALLBACK 迁入本组：五条陈旧规则放宽
    # （*= //= %=、右值提前、mul-lit 设计边界、局部点号 ++、char 局部 ++）——C 前端判据
    # 放行、发射器镜像成立（hir_dual 901/0 实证）、门禁镜像同步撤条款；exit/fns/nodes
    # 均为迁移时实测。
    ("复合乘除赋值", "int main() { int x = 3; x *= 2; x /= 3; return x; }", 2, 1, 16),
    ("右值调用提到左值", "int f(int a) { return a + 1; }\nint main() { int x = 3; x = f(x); return x; }", 4, 2, 16),
    ("右值取负提到左值", "int main() { int x = 3; x = -x; return x; }", 253, 1, 11),
    ("字面量乘 1", "int main() { int a = 3; int b = a * 1; return b; }", 3, 1, 12),
    ("字面量乘 1000", "int main() { int a = 3; int b = a * 1000; return b; }", 184, 1, 12),
    ("点号成员自增", "class C { public: int n; };\nint main() { C c; c.n = 1; c.n++; return c.n; }", 2, 2, 21),
    ("char 自增", "int main() { char c = 'A'; c++; return c; }", 66, 1, 9),
    # DEF-HIR-LEAFOK-01（② 后续微批，2026-12-18）后从 GATE_STRICTER 迁入：负 case 标签——
    # DEF-HIR-NEGCASE-01 修复后 C 前端对负常量两轨同形，从严理由消失；exit=1 实证
    # a=-1 命中 case -1（修复前 HIR 轨会落 default 得 2）。
    ("负的 case 标签", "int main() { int a = -1; int r = 0; switch (a) { case -1: r = 1; break; default: r = 2; } return r; }", 1, 1, 26),
    # T0c-2 片 2a（2026-12-18）后从 GATE_FALLBACK 迁入：语句位置指针 ++/--——步长缩放
    # 由消费者 hr_emit_incdec 按对象类型处理（gate 只放行指针 kind）；exit/fns/nodes 实测。
    ("指针的 ++", "int main() { int x = 0; int* p = &x; p++; return 0; }", 0, 1, 13),
    ("指针步长自增", "int g(int* p){ p++; *p = 7; return *p; }\nint main() { int x; return g(&x); }", 7, 2, 16),
        ("减赋值", "int main() { int x = 3; int y = 1; x -= y; return x; }", 2, 1, 15),
    ("char 字面量", "int main() { char c = 'x'; return c; }", 120, 1, 6),
    ("bool 字面量", "int main() { bool b = true; return b; }", 1, 1, 6),
    ("强制转换", "int main() { int a = 65; char c = static_cast<char>(a); return c; }", 65, 1, 11),
    ("new/delete", "class B { public: int x; B(int v) : x(v) {} }; int main() { B* p = new B(5); int v = p->x; delete p; return v; }", 5, 2, 29),
    ("析构函数", "class S { public: int x; ~S() {} }; int main() { S s; s.x = 1; return s.x; }", 1, 3, 27),
    ("空类对象", "class E { public: }; int main() { E e; return 0; }", 0, 2, 10),
    ("成员显式自赋值", "class C { public: int n; void bump() { n = n + 1; } }; int main() { C c; c.n = 5; c.bump(); return c.n; }", 6, 3, 30),
    ("箭头成员自增", "class C { public: int n; }; int main() { C c; C* p = &c; c.n = 1; p->n++; return c.n; }", 2, 2, 25),
    ("this 成员自增", "class C { public: int n; void inc() { ++n; } }; int main() { C c; c.n = 1; c.inc(); c.inc(); return c.n; }", 3, 3, 30),
    ("局部自更新带调用", "int f(int a) { return a + 1; } int main() { int x = 3; int y = 1; x = x + f(y); return x; }", 5, 2, 22),
    ("大常量", "int main() { int a = 3; int b = a + 2000; return b; }", 211, 1, 12),
    ("取反指针", "int main() { int x = 0; int* p = &x; int r = !p; return r; }", 0, 1, 15),
    ("乘法强度削减边界", "int main() { int a = 3; int b = a * 23; return b; }", 69, 1, 12),
    ("乘法 1024", "int main() { int a = 3; int b = (a * 1024) % 255; return b; }", 12, 1, 14),
    # 聚合体 ABI 批 C 改形（2026-12-19）从 GATE_FALLBACK 迁入：NK_COPYINIT 的
    # init-from-sret-call 降为 H_S_COPY(H_FRAME(局部槽), CALL)（镜像 C 前端对
    # `r = call` 的两步形态）；sret 缓冲由消费端 hirl_sret_walk 统一暂存，CALL 的
    # b 字段编码撤销。exit/fns/nodes 为迁移时实测（两轨 52 指令逐字节相同）。
    ("按值返回类类型", "class V { public: int x; };\nV make(int n) { V v; v.x = n; return v; }\n"
                       "int main() { V r = make(5); return r.x; }", 5, 3, 27),
    # 聚合体 ABI 批 C（2026-12-19）从 OUT_OF_SCOPE 迁入：按值类类型形参——按值形参
    # 双路径（abase/arg 块）+ 局部聚合体实参地址语义（ir_gate_args / hir_call_fast_ok
    # 同批放行）。exit/fns/nodes 为迁移时实测（两轨逐字节相同）。
    ("按值类类型形参", "class V { public: int x; };\nint dot(V a, V b) { return a.x * b.x; }\n"
                       "int main() { V p; V q; p.x = 3; q.x = 4; return dot(p, q); }", 12, 3, 38),
    # X1-T1（2026-12-19）从 OUT_OF_SCOPE 迁入：单继承（基类成员偏移 + 基类构造链）。
    # exit/fns/nodes 为迁移时实测（两轨逐字节相同）。
    ("单继承", "class B { public: int x; };\nclass D : public B { public: int y; };\n"
               "int main() { D d; d.y = 2; return d.y; }\n", 2, 3, 22),
    # RFC-M4-03（2026-12-19）：值位置 ++/--（H_INCDEC）——decl-init 前置/后置、
    # 条件位 while 形态。exit/fns/nodes 为迁移时实测。
    ("值位置自增", "int main() { int a = 5; int b = (a++); int c = (++a); return b * 100 + c; }", 251, 1, 20),
    ("值位置自减与条件位", "int main() { int i = 0; int s = 0; int d = 0; while ((i++) < 4) s = s + i; d = (--i); return s * 100 + d + i; }", 240, 1, 36),
    # RFC-M4-03 后从 GATE_FALLBACK 迁入：值位置 ++（原回退登记）
    ("值位置自增赋值", "int main() { int a = 1; int b = a++; return a + b; }", 3, 1, 13),
    ("三目指针臂", "int main() { int x = 1; int y = 2; int* p = 1 ? &x : &y; return *p; }", 1, 1, 18),
    ("char 三目", "int main() { char a = 'x'; char b = 'y'; char c = 1 ? a : b; return c; }", 120, 1, 17),
    ("bool 三目", "int main() { bool a = true; bool b = false; bool c = 1 ? a : b; return c ? 1 : 0; }", 1, 1, 20),
    ("char 逻辑", "int main() { char a = 1; char b = 0; int r = (a && b) + (a || b); return r; }", 1, 1, 24),
    ("全局复合赋值", "int g = 3; int main() { g += 1; g *= 2; return g; }", 8, 1, 15),
    # W2.2-S9（2026-12-21）从 GATE_FALLBACK 迁入：语句位置复合赋值的成员 / 解引用 / 引用左值走 __cmpd
    # 地址一次通道（H_BIN 复合节点 -3/-4/-105..-112 作 H_S_EVAL 子节点；4 例成员/引用复合、2 例解引用/引用、
    # 1 例成员乘赋值）；值位置普通赋值走 H_BIN sub=-7。exit/fns/nodes 为迁移时实测（两轨逐字节相同）。
    ("成员上的复合赋值", "class C { public: int n; void bump() { n += 1; } };\n"
                        "int main() { C c; c.n = 5; c.bump(); return c.n; }", 6, 3, 27),
    ("基址不是变量名的成员复合赋值", "class N { public: N* next; int v; };\n"
     "int main() { N a; N b; a.next = &b; b.v = 5; a.next->v += 1; return a.next->v; }", 6, 2, 39),
    ("指针成员上的复合赋值", "class C { public: int n; };\n"
                            "int main() { C c; C* p = &c; c.n = 1; p->n += 3; return c.n; }", 4, 2, 27),
    ("局部对象成员上的复合赋值", "class C { public: int n; };\n"
                                "int main() { C c; c.n = 1; c.n += 3; return c.n; }", 4, 2, 23),
    ("解引用左值的复合赋值", "void bump(int* p) { *p += 1; }\nint main() { int x = 1; bump(&x); return x; }",
     2, 2, 15),
    ("引用的复合赋值", "void bump(int& r) { r += 2; }\nint main() { int x = 1; bump(x); return x; }", 3, 2, 15),
    ("成员上的乘赋值", "class C { public: int n; void dbl() { n *= 2; } };\n"
                      "int main() { C c; c.n = 5; c.dbl(); return c.n; }", 10, 3, 27),
    ("值位置的赋值", "int main() { int x = 0; int y = 0; x = (y = 3); return x + y; }", 6, 1, 18),
    ("析构循环 break", "class C { public: int v; C(int n) { v = n; } }; int main() { int s = 0; for (int i = 0; i < 4; ++i) { C c(i); if (i == 2) break; s += c.v; } return s; }", 1, 2, 41),
    ("析构 switch 臂", "class C { public: int v; C(int n) { v = n; } }; int main() { int a = 2; int s = 0; switch (a) { case 1: { C c(1); s = c.v; break; } case 2: { C c(5); s = c.v; break; } } return s; }", 5, 2, 52),
    ("循环内 return 带析构", "class C { public: int v; C(int n) { v = n; } }; int find(int t) { for (int i = 0; i < 5; ++i) { C c(i); if (c.v == t) return c.v; } return 0; } int main() { return find(3); }", 3, 3, 39),
    ("嵌套 switch", "int main() { int a = 1; int b = 2; int r = 0; switch (a) { case 1: switch (b) { case 2: r = 12; break; default: r = 10; } break; default: r = 0; } return r; }", 12, 1, 40),
    ("循环内 switch 带 continue", "int main() { int s = 0; for (int i = 0; i < 4; ++i) { switch (i) { case 1: s += 10; break; case 2: continue; default: s += 1; } s += 100; } return s; }", 56, 1, 42),
    ("delete 无析构 + new 重赋值", "class C { public: int v; }; int main() { C* p = new C; p->v = 1; p = new C; p->v = 2; delete p; return 0; }", 0, 2, 44),
    ("for 无步长", "int main() { int n = 0; for (;;) { ++n; if (n == 4) break; } return n; }", 4, 1, 18),
    ("引用返回赋值", "class C { public: int v; int& get() { return v; } }; int main() { C c; c.v = 0; int& r = c.get(); r = 4; return c.v; }", 4, 3, 30),
    ("解引用写", "void set(int* p, int v) { *p = v; } int main() { int x = 1; set(&x, 7); return x; }", 7, 2, 15),
    ("负实参", "int f(int a) { return a + 2; } int main() { return f(-1); }", 1, 2, 9),
    ("bool 形参与返回", "bool f(bool b) { if (b) return true; return false; } int main() { return f(true) ? 1 : 0; }", 1, 2, 14),
    ("成员指针 new", "class C { public: int v; }; class D { public: C* p; D() { p = new C; } }; int main() { D d; d.p->v = 3; delete d.p; return 0; }", 0, 3, 39),
    # X1-T2-a（2026-12-19）：单继承虚表/RTTI 的形态锚点——模块集四文件之外、门禁本批放宽的
    # 各条都要有正例盯着：对象/引用/this 接收者的虚分派（降级 C 一律走 __vtbl 槽间接调用，
    # 与接收者写法无关）、多态对象的数据成员（偏移从 18 起）、带实参的虚函数、
    # 指针与字面量 0 的 ==/!=（0 常量按指针型发出，hir_verify T4 同型）。exit/fns/nodes 为实测。
    ("对象调用的虚分派", "class B { public: virtual int f() { return 1; } };\nint main() { B b; return b.f(); }\n", 1, 3, 37),
    ("引用接收者的虚分派", "class B { public: virtual int f() { return 1; } };\n"
                          "class D : public B { public: int f() { return 2; } };\n"
                          "int g(B& b) { return b.f(); }\nint main() { D d; return g(d); }\n", 2, 6, 67),   # X1-T2-b-1：66 → 67（CONV NONE）
    ("this 上的虚分派（派生覆盖）", "class B { public: B() {} virtual int f() { return 1; } };\n"
                                   "class D : public B { public: D() {} int f() { return 2; } int g() { return f(); } };\n"
                                   "int main() { D d; return d.g(); }\n", 2, 6, 67),   # X1-T2-b-1：66 → 67（CONV NONE）
    ("多态对象的数据成员", "class B { public: int v; virtual int f() { return 1; } };\n"
                          "int main() { B b; b.v = 7; return b.v + b.f(); }\n", 8, 3, 46),
    ("带实参的虚函数", "class B { public: virtual int f(int x) { return x + 1; } };\n"
                      "class D : public B { public: int f(int x) { return x * 2; } };\n"
                      "int main() { D* p = new D(); int r = p->f(5); delete p; return r; }\n", 10, 5, 83),   # X1-T2-b-1：82 → 83（CONV NONE）
    ("空指针比较（p == 0 / p != 0）", "int main() { int x = 0; int* p = &x; int* q = 0; "
                                      "if (p == 0) return 1; if (p != 0) return 3; return q == 0 ? 5 : 6; }\n", 3, 1, 33),
    # DEF-VTBL-OWNSLOT-01（X1-T2-a 核出，模式 0 降级 C 的既有缺陷，两轨同批根修）：语料的虚函数
    # 全声明在链根，派生类自己声明的槽从未被覆盖——
    #   ① 虚调用根搜索：槽不在任何基的虚根表里时无条件落到链根表 `(*(struct B_v **)p)->g`，
    #      根表没有这个槽，降级 C 编不出（UNSUPPORTED: unknown member）→ 改落接收者静态类
    #      自己的表 X_v（含 X 的全部槽）；
    #   ② ctor 赋槽：位 0 基只遍历链根槽表、「本类新槽」又跳过直接基已有的槽 → 中间层声明的
    #      槽被更派生类覆盖时 X_vt 里留空，调用跳 0（VM exit 135）→ 改遍历直接基的整张槽表。
    # exit 为手算期望（修复前 ① 编不出、② = 135）；fns/nodes 为修复后实测（两轨逐字节相同）。
    ("派生类新增的虚槽（经派生指针）", "class B { public: virtual int f() { return 1; } };\n"
                                      "class D : public B { public: int f() { return 2; } virtual int g() { return 5; } };\n"
                                      "int main() { D* p = new D(); int r = p->f() + p->g(); delete p; return r; }\n", 7, 6, 91),   # X1-T2-b-1：90 → 91（CONV NONE）
    ("中间层声明的虚槽被更派生类覆盖", "class A { public: virtual int f() { return 1; } };\n"
                                      "class B : public A { public: virtual int g() { return 2; } };\n"
                                      "class C : public B { public: int f() { return 3; } int g() { return 4; } };\n"
                                      "int main() { B* b = new C(); int r = b->g(); C* c = new C(); r = r + c->g() + c->f(); "
                                      "delete b; delete c; return r; }\n", 11, 8, 148),   # X1-T2-b-1：146 → 148（CONV NONE）
    ("中间层纯虚槽由更派生类实现", "class A { public: virtual int f() { return 1; } };\n"
                                  "class B : public A { public: virtual int g() = 0; };\n"
                                  "class C : public B { public: int g() { return 4; } };\n"
                                  "int main() { C* c = new C(); int r = c->g() + c->f(); A* a = c; r = r + a->f(); "
                                  "delete c; return r; }\n", 6, 6, 127),   # X1-T2-b-1：125 → 127（CONV NONE）
    # DEF-DCAST-MULTI-TI-01（X1-T2-a 核出，模式 0 降级 C 的既有缺陷）：__dc_N 的注册每条 ti 新建一项
    # 同名 helper，目标类只要带派生类（可接受集 = 目标 ∪ 派生类 ≥ 2）就发出多份同名定义，trirv_cc
    # 链接报 duplicate function——向非叶子类的下行 dynamic_cast 整体不可用（语料的转换目标都是叶子类）。
    # 修后一个 helper 多条比对，与直出侧 ir_dc_add 的聚合同形。exit 为手算期望（修复前 mode 0 链接错）。
    ("向带派生类的类下行 dynamic_cast", "class A { public: virtual int f() { return 1; } };\n"
                                        "class B : public A { public: int f() { return 2; } };\n"
                                        "class C : public B { public: int f() { return 3; } };\n"
                                        "int main() { A* a = new C(); B* b = dynamic_cast<B*>(a); int r = 0; if (b != 0) r = b->f(); "
                                        "A* a2 = new A(); B* b2 = dynamic_cast<B*>(a2); if (b2 == 0) r = r + 10; "
                                        "delete a; delete a2; return r; }\n", 13, 9, 196),   # X1-T2-b-1：194 → 196（CONV NONE）
    # dynamic_cast 的站点位置与源形态：helper 段序（自由函数后、main 前；序号按降级序）、
    # 源 = 解引用 / 成员指针 / 对象地址（上行 dc_kind=1 直达 + 下行）。exit 为手算期望；fns/nodes 实测。
    ("自由函数与方法里的 dynamic_cast", "class A { public: virtual int f() { return 1; } };\n"
                                        "class C : public A { public: int f() { return 3; } int t; };\n"
                                        "class D : public A { public: int f() { return 5; } };\n"
                                        "int g(A* a) { C* c = dynamic_cast<C*>(a); return c == 0 ? 0 : c->f(); }\n"
                                        "class U { public: int h(A* a) { D* d = dynamic_cast<D*>(a); return d == 0 ? 7 : d->f(); } };\n"
                                        "int main() { C c; D d; U u; return g(&c) * 10 + g(&d) + u.h(&d); }\n", 35, 12, 185),   # X1-T2-b-1：183 → 185（CONV NONE）
    ("dynamic_cast 的解引用源", "class A { public: virtual int f() { return 1; } };\n"
                                "class B : public A { public: int f() { return 2; } };\n"
                                "int main() { B b; A** ppa = 0; A* pa = &b; ppa = &pa; B* r = dynamic_cast<B*>(*ppa); "
                                "return r == 0 ? 0 : r->f(); }\n", 2, 6, 106),   # X1-T2-b-1：105 → 106（CONV NONE）
    ("dynamic_cast 的成员指针源", "class A { public: virtual int f() { return 1; } };\n"
                                  "class B : public A { public: int f() { return 2; } };\n"
                                  "class H { public: A* pa; };\n"
                                  "int main() { B b; H h; h.pa = &b; B* r = dynamic_cast<B*>(h.pa); return r == 0 ? 0 : r->f(); }\n",
     2, 7, 108),   # X1-T2-b-1：107 → 108（CONV NONE）
    ("对象地址的上下行 dynamic_cast", "class A { public: virtual int f() { return 1; } };\n"
                                      "class B : public A { public: int f() { return 2; } };\n"
                                      "int main() { B b; A* r1 = dynamic_cast<A*>(&b); B* r2 = dynamic_cast<B*>(r1); "
                                      "return (r1 == 0 ? 0 : 1) + (r2 == 0 ? 0 : r2->f() * 10); }\n", 21, 6, 107),   # X1-T2-b-1：106 → 107（CONV NONE）
    # __dc_N 的 ti 链定长 16：可接受集恰好装满（M + 15 个派生类）两轨逐字节相同；
    # 第 17 条起见下方「容量硬报错」负例（此前降级 C 静默丢条）。
    ("dynamic_cast 可接受集恰好装满 16 条", _dc_src(15), 2, 36, 562),   # X1-T2-b-1：546 → 562（CONV NONE）
    # 全局序（X1-T2-a 核出）：降级 C 的 _ti / 字符串池是两段序（全部虚类的 _vt+_ti 先、非虚类的
    # _ti+_tiid 后），非虚类声明在虚类之前时 ≠ 逐类序——语料四个文件里非虚类都在虚类之后，
    # 两种序恰好重合。exit 为手算期望；fns/nodes 实测（两轨逐字节相同）。
    ("全局序：非虚类声明在虚类之前", "class P { public: int v; };\n"
                                    "class A { public: int t; virtual int f() { return 1; } };\n"
                                    "class B : public A { public: int f() { return 2; } };\n"
                                    "int main() { P p; p.v = 3; B b; A* a = &b; int r = p.v + a->f(); "
                                    "if (typeid(*a) == typeid(B)) r = r + 10; return r; }\n", 15, 6, 104),   # X1-T2-b-1：103 → 104（CONV NONE）
    # DEF-X1-AGG-INIT-MCALL-01（X1-T2-a 核出，聚合体 ABI 批 C 埋下的直出静默错编）：
    # `V r = <调用>;` 的 init-from-sret-call 分支手搓 CALL（被调名 + 显式实参）——成员调用丢接收者
    # 实参、虚调用丢虚分派，且不过门禁：`V r = b.make(5)` 直出 exit 0（应为 5）。修后调用一律走
    # ir_call（接收者在前 / 虚分派）。exit 为手算期望；fns/nodes 为修复后实测（两轨逐字节相同）。
    ("按值返回的成员调用初始化对象", "class V { public: int x; };\n"
                                    "class B { public: V make(int n) { V v; v.x = n; return v; } };\n"
                                    "int main() { B b; V r = b.make(5); return r.x; }\n", 5, 4, 36),
    ("按值返回的指针成员调用初始化对象", "class V { public: int x; };\n"
                                        "class B { public: int k; V make(int n) { V v; v.x = n + k; return v; } };\n"
                                        "int main() { B b; b.k = 2; B* p = &b; V r = p->make(5); return r.x; }\n", 7, 4, 49),
    ("按值返回的成员调用作实参", "class V { public: int x; };\n"
                                "class B { public: V make(int n) { V v; v.x = n; return v; } };\n"
                                "int g(V v) { return v.x; }\n"
                                "int main() { B b; return g(b.make(5)); }\n", 5, 5, 40),
    ("按值返回的虚调用初始化对象", "class V { public: int x; };\n"
                                  "class A { public: virtual V make(int n) { V v; v.x = n; return v; } };\n"
                                  "class B : public A { public: V make(int n) { V v; v.x = n * 2; return v; } };\n"
                                  "int main() { B b; A* p = &b; V r = p->make(5); return r.x; }\n", 10, 6, 103),   # X1-T2-b-1：102 → 103（CONV NONE）
    ("按值返回的虚调用的两种消费形态", "class V { public: int x; };\n"
                                      "class A { public: virtual V make(int n) { V v; v.x = n; return v; } };\n"
                                      "class B : public A { public: V make(int n) { V v; v.x = n * 2; return v; } };\n"
                                      "int g(V v) { return v.x; }\n"
                                      "int main() { B b; A* p = &b; V r = p->make(3); return r.x + g(p->make(1)); }\n", 8, 7, 122),   # X1-T2-b-1：121 → 122（CONV NONE）
    # 虚方法 / typeid 的其余站点形态（探针核过，两轨逐字节相同）：写自身成员的虚方法经基指针分派、
    # 构造期内经 this 的虚调用（此时 vptr 已是本类表）、自由函数与方法里的 typeid、typeid(*this)。
    ("经基指针调用写自身成员的虚方法", "class A { public: int v; virtual void set(int n) { v = n; } };\n"
                                      "class B : public A { public: void set(int n) { v = n + 1; } };\n"
                                      "int main() { B b; A* p = &b; p->set(4); return p->v; }\n", 5, 5, 80),   # X1-T2-b-1：78 → 80（CONV NONE）
    ("构造期内经 this 的虚调用", "class A { public: int r; A() { r = f(); } virtual int f() { return 1; } };\n"
                                "class B : public A { public: int f() { return 2; } };\n"
                                "int main() { B b; A* a = &b; return a->r + b.f(); }\n", 3, 5, 80),   # X1-T2-b-1：79 → 80（CONV NONE）
    ("自由函数与方法里的 typeid", "class A { public: virtual int f() { return 1; } };\n"
                                  "class B : public A { public: int f() { return 2; } };\n"
                                  "int g(A* a) { if (typeid(*a) == typeid(B)) return 3; return 0; }\n"
                                  "class U { public: int h(A* a) { return typeid(*a) == typeid(A) ? 4 : 5; } };\n"
                                  "int main() { B b; U u; return g(&b) + u.h(&b); }\n", 8, 8, 98),   # X1-T2-b-1：97 → 98（CONV NONE）
    ("typeid(*this)", "class A { public: virtual int f() { return 1; } int g() { "
                      "if (typeid(*this) == typeid(A)) return 7; return 8; } };\n"
                      "class B : public A { public: int f() { return 2; } };\n"
                      "int main() { B b; A a; return b.g() + a.g(); }\n", 15, 6, 85),   # X1-T2-b-1：84 → 85（CONV NONE）
    # T2-a 后机制②（判据枚举 + 负例，2026-12-20）核出的两个 X1 生产者缺陷的回归锚。
    # DEF-X1-BASE-DTOR-01：此前只发 X_dtor（隐式析构 = 空体），从不调基类析构——
    #   basedtor2 降级 C 轨 12 / 直出轨 2；现镜像 l_emit_dtor 的分离形态
    #   （X_dtor_body 用户体 + X_dtor { X_dtor_body(this_); Base_dtor((struct Base *)this_); }）。
    ("基类析构：派生类无用户析构", "int g = 0;\nclass A { public: ~A() { g = g + 1; } };\n"
     "class B : public A { public: int f() { return 2; } };\n"
     "int main() { int r = 0; { B b; r = b.f(); } return g * 10 + r; }\n", 12, 7, 54),
    ("基类析构：两层都有用户体", "int g = 0;\nclass A { public: ~A() { g = g * 10 + 1; } };\n"
     "class B : public A { public: ~B() { g = g * 10 + 2; } };\n"
     "int main() { int r = 0; { B b; r = 5; } return g * 10 + r; }\n", 215, 6, 59),
    ("基类析构：三层链", "int g = 0;\nclass A { public: ~A() { g = g * 10 + 1; } };\n"
     "class B : public A { public: ~B() { g = g * 10 + 2; } };\n"
     "class C : public B { public: ~C() { g = g * 10 + 3; } };\n"
     "int main() { int r = 0; { C c; r = 4; } return g * 10 + r; }\n", 142, 9, 82),
    ("基类析构：中间层无用户体", "int g = 0;\nclass A { public: ~A() { g = g * 10 + 1; } };\n"
     "class B : public A { public: int pad; };\n"
     "class C : public B { public: ~C() { g = g * 10 + 3; } };\n"
     "int main() { int r = 0; { C c; r = 4; } return g * 10 + r; }\n", 58, 9, 75),
    ("基类析构：delete", "int g = 0;\nclass A { public: ~A() { g = g + 1; } };\n"
     "class B : public A { public: ~B() { g = g + 2; } };\n"
     "int main() { B* p = new B(); delete p; return g; }\n", 3, 6, 52),
    # DEF-X1-EMPTYBASE-LAYOUT-01：空基类（零字段的非多态类）在降级 C `struct B { struct A __base; … }`
    #   里占 9 tryte，X1 此前把它平铺成零字段——派生成员落偏移 0、对象与 new 分配尺寸少 9，
    #   两轨各算各的、exit 都对但字节不同。现 STRUCT 行补 `__base:struct(A):0` 占位、尺寸按 C 口径。
    ("空基类布局：派生类带数据成员", "class A { public: int a() { return 1; } };\n"
     "class B : public A { public: int b; };\n"
     "int main() { B x; x.b = 2; return x.a() + x.b; }\n", 3, 4, 28),
    ("空基类布局：两层皆空", "class A { public: int a() { return 1; } };\n"
     "class B : public A { public: int b() { return 2; } };\n"
     "int main() { B x; return x.a() + x.b(); }\n", 3, 5, 25),
    ("空基类布局：空基类再派生", "class A { public: int a() { return 1; } };\n"
     "class B : public A { public: int b() { return 2; } };\n"
     "class C : public B { public: int c; };\n"
     "int main() { C x; x.c = 3; return x.a() + x.b() + x.c; }\n", 6, 6, 39),
    ("空基类布局：堆对象的分配尺寸", "class A { public: int a() { return 1; } };\n"
     "class B : public A { public: int b; };\n"
     "int main() { B* p = new B(); p->b = 2; int r = p->a() + p->b; delete p; return r; }\n", 3, 4, 43),
    ("空类对象自身尺寸为零", "class E { public: int f() { return 3; } };\n"
     "int main() { E e; E d; int k = 4; return e.f() + d.f() + k; }\n", 10, 3, 31),
    # 值位置复合赋值矩阵（2026-12-20，cc.c 发射器小批 ①）：原从严项「解引用变量指针的值位置
    # 复合赋值（DEF-HIR-CVAL-DEREF-01）」连同同族三处一起根修后迁入——
    #   消费端 cc.c hr_emit_compound_raw 重写为旧路径 eval_store 的决策树镜像（DEF-HIR-CVAL-DEREF-01
    #   变量名解引用就地改 p / DEF-HIR-CVAL-CONST-01 -= 常量双重取负 / DEF-HIR-CVAL-PTR-01 指针对象
    #   不缩放；hir_dual cmpnd 矩阵 39 例钉消费端）；
    #   生产端 DEF-X1-CADD-TY-01：CADD/CSUB 节点 ty 写成了槽的指针类型（契约 = 左值对象类型），
    #   char 解引用按整字装载存储、结果被当指针参与外层算术；对象本身是指针（`*pp += 1`）的护栏撤除。
    # exit 全部手算；fns/nodes 实测。
    ("值位置复合：解引用变量指针", 'int main() { int x = 1; int* p = &x; int r = (*p += 2); return r + x; }\n', 6, 1, 18),
    ("值位置复合：解引用变量指针 -=", 'int main() { int x = 9; int* p = &x; int r = (*p -= 3); return r + x; }\n', 12, 1, 18),
    ("值位置复合：全局 -=", 'int g = 9;\nint main() { int r = (g -= 3); return r + g; }\n', 12, 1, 11),
    ("值位置复合：全局 -= 越界常量", 'int g = 900;\nint main() { int r = (g -= 5000); return r % 97; }\n', 230, 1, 10),
    ("值位置复合：解引用 -= 越界常量", 'int main() { int x = 900; int* p = &x; int r = (*p -= 5000); return r % 97; }\n', 230, 1, 18),
    ("值位置复合：全局 += 越界常量", 'int g = 1;\nint main() { int r = (g += 5000); return g % 100; }\n', 1, 1, 11),
    ("值位置复合：解引用变量 rhs", 'int main() { int x = 1; int y = 5; int* p = &x; int r = (*p += y); return r + x; }\n', 12, 1, 22),
    ("值位置复合：解引用嵌套外层加法", 'int main() { int x = 9; int y = 5; int* p = &x; int r = (*p -= 3) + y; return r; }\n', 11, 1, 22),
    ("值位置复合：形参指针解引用", 'int f(int* r) { int t = (*r -= 3); return t; }\nint main() { int x = 9; return f(&x); }\n', 6, 2, 16),
    ("值位置复合：char 解引用", "int main() { char c = 'A'; char* p = &c; int r = (*p += 2); return r; }\n", 67, 1, 16),
    ("值位置复合：char 解引用 -=", "int main() { char c = 'A'; char* p = &c; int r = (*p -= 3); return r; }\n", 62, 1, 16),
    ("值位置复合：指针左值 += 步长缩放", 'class C { public: int a; int b; };\nint main() { C c; c.a = 1; c.b = 7; int* p = &c.a; int r = *(p += 1); return r; }\n', 7, 2, 32),
    ("值位置复合：指针左值 -= 步长缩放", 'class C { public: int a; int b; };\nint main() { C c; c.a = 1; c.b = 7; int* p = &c.b; int r = *(p -= 1); return r; }\n', 1, 2, 32),
    ("值位置复合：指针左值 += 变量步长", 'class C { public: int a; int b; int c; };\nint main() { C c; c.a = 1; c.b = 2; c.c = 9; int k = 2; int* p = &c.a; int r = *(p += k); return r; }\n', 9, 2, 41),
    ("值位置复合：形参指针左值 -=", 'class C { public: int a; int b; };\nint f(int* p) { p += 1; int r = *(p -= 1); return r; }\nint main() { C c; c.a = 4; c.b = 0; return f(&c.a); }\n', 4, 3, 37),
    ("值位置复合：二级指针 *pp += 1", 'class C { public: int a; int b; };\nint main() { C c; c.a = 1; c.b = 7; int* q = &c.a; int** pp = &q; int r = *(*pp += 1); return r; }\n', 7, 2, 36),
    ("值位置复合：局部常驻 += 变量", 'int main() { int x = 1; int y = 5; int r = (x += y); return r + x; }\n', 12, 1, 18),
    ("值位置复合：局部常驻 -= 变量", 'int main() { int x = 1; int y = 5; int r = (x -= y); return r + x; }\n', 248, 1, 18),
    ("值位置复合：局部常驻 += 越界常量", 'int main() { int x = 1; int r = (x += 5000); return r % 97; }\n', 54, 1, 14),
    ("值位置复合：解引用地址被取（p 落栈）", 'int use(int* q) { return *q; }\nint main() { int x = 1; int* p = &x; int t = use(&p); int r = (*p += 2); return r + x; }\n', 6, 2, 29),
    ("值位置复合：解引用调用结果 -=", 'int x;\nint* getpv() { return &x; }\nint main() { x = 9; int r = (*getpv() -= 3); return r; }\n', 6, 2, 17),
    # sret 返回矩阵（2026-12-20，cc.c 发射器小批 ②）：原从严项「聚合返回的调用直接 return
    # （DEF-HIR-RET-SRET-CALL-01）」根修后迁入——消费者 H_S_RETURN 发射器在 sret 函数里按旧路径
    # 分支序处理（取返回缓冲指针 → 调用 → copy_words(缓冲 ← 被调方缓冲) → a0 = 缓冲；此前直返
    # 被调方暂存缓冲的 a0，本函数从未往调用方的返回缓冲写）。hir_dual sret 矩阵 16 例钉消费端。
    # exit 全部手算；fns/nodes 实测。
    ("聚合返回：直接 return 调用", 'class V { public: int x; };\nclass B { public: V make(int n) { V v; v.x = n; return v; } };\nV h(B& b) { return b.make(5); }\nint main() { B b; V r = h(b); return r.x; }\n', 5, 5, 40),
    ("聚合返回：return 自由函数调用", 'class V { public: int x; int y; };\nV mk(int a, int b) { V v; v.x = a; v.y = b; return v; }\nV f(int k) { return mk(k, k + 1); }\nint main() { V r = f(5); return r.x * 10 + r.y; }\n', 56, 4, 45),
    ("聚合返回：return 零参调用", 'class V { public: int x; int y; };\nV z() { V v; v.x = 9; v.y = 1; return v; }\nV f() { return z(); }\nint main() { V r = f(); return r.x * 10 + r.y; }\n', 91, 4, 40),
    ("聚合返回：实参表达式", 'class V { public: int x; int y; };\nV mk(int a, int b) { V v; v.x = a; v.y = b; return v; }\nV f(int k) { return mk(k * 2, k + 3); }\nint main() { V r = f(5); return r.x * 10 + r.y; }\n', 108, 4, 47),
    ("聚合返回：return 前有语句", 'class V { public: int x; int y; };\nint g = 0;\nV mk(int a, int b) { V v; v.x = a; v.y = b; return v; }\nV f(int k) { g = g + 1; return mk(k, g); }\nint main() { V r = f(5); return r.x * 10 + r.y; }\n', 51, 4, 51),
    ("聚合返回：三层字", 'class W { public: int a; int b; int c; };\nW mk3(int k) { W w; w.a = k; w.b = k + 1; w.c = k + 2; return w; }\nW f(int k) { return mk3(k); }\nint main() { W r = f(4); return r.a * 100 + r.b * 10 + r.c; }\n', 200, 4, 57),
    ("聚合返回：两级转发", 'class V { public: int x; };\nclass B { public: V make(int n) { V v; v.x = n; return v; } };\nV h(B& b) { return b.make(5); }\nV h2(B& b) { return h(b); }\nint main() { B b; V r = h2(b); return r.x; }\n', 5, 6, 44),
    ("聚合返回：静态方法调用", 'class V { public: int x; int y; };\nclass MK { public: static V mk(int a, int b) { V v; v.x = a; v.y = b; return v; } };\nV f(int k) { return MK::mk(k, k + 2); }\nint main() { V r = f(5); return r.x * 10 + r.y; }\n', 57, 5, 46),
    ("聚合返回：嵌套实参里的同类调用", 'class V { public: int x; int y; };\nint first(V v) { return v.x; }\nV mk(int a, int b) { V v; v.x = a; v.y = b; return v; }\nV f(int k) { return mk(first(mk(k, 0)) + 1, k); }\nint main() { V r = f(5); return r.x * 10 + r.y; }\n', 65, 5, 60),
    ("聚合返回：同函数两次调用", 'class V { public: int x; int y; };\nV mk(int a, int b) { V v; v.x = a; v.y = b; return v; }\nV f(int k) { V a = mk(k, 0); return mk(a.x + 1, k); }\nint main() { V r = f(5); return r.x * 10 + r.y; }\n', 65, 4, 56),
    ("聚合返回：return 局部对象", 'class V { public: int x; int y; };\nV f(int k) { V v; v.x = k; v.y = k + 1; return v; }\nint main() { V r = f(5); return r.x * 10 + r.y; }\n', 56, 3, 40),
    # 覆盖矩阵 ❓ 格子探针回填（2026-12-20，T2-b 开工前；docs/arch/cpp-coverage-matrix.md #12/#27/#28/#33）：
    # const 成员函数的虚分派、类声明序（两个虚类 / 非虚类夹在中间 / 另一虚类在基类之前）、同作用域对象的
    # 构造析构序与 return 析构、访问控制——语料全无，探针两轨逐字节恒等后钉入。exit 全部手算；fns/nodes 实测。
    ("#12 const 成员函数的虚分派", 'class A { public: virtual int f() const { return 1; } };\nclass B : public A { public: int f() const { return 2; } };\nint main() { A* a = new B(); return a->f(); }\n', 2, 5, 67),   # X1-T2-b-1：66 → 67（CONV NONE）
    ("#12 const 虚函数与非 const 虚函数并存", 'class A { public: virtual int f() const { return 1; } virtual int g() { return 7; } };\nclass B : public A { public: int f() const { return 2; } };\nint main() { A* a = new B(); return a->f() * 10 + a->g(); }\n', 27, 6, 92),   # X1-T2-b-1：91 → 92（CONV NONE）
    ("#27 两个虚类：后声明的先实例化", 'class Y { public: virtual int f() { return 2; } };\nclass X { public: virtual int f() { return 1; } };\nint main() { X* x = new X(); Y* y = new Y(); return x->f() * 10 + y->f(); }\n', 12, 5, 84),
    ("#27 非虚类夹在虚基类与虚派生类之间", 'class A { public: virtual int f() { return 1; } };\nclass P { public: int n; };\nclass B : public A { public: int f() { return 2; } };\nint main() { P p; p.n = 5; A* a = new B(); return p.n + a->f(); }\n', 7, 6, 84),   # X1-T2-b-1：83 → 84（CONV NONE）
    ("#27 另一虚类声明在基类之前", 'class Z { public: virtual int h() { return 9; } };\nclass A { public: virtual int f() { return 1; } };\nclass B : public A { public: int f() { return 2; } };\nint main() { Z* z = new Z(); A* a = new B(); return z->h() + a->f(); }\n', 11, 7, 108),   # X1-T2-b-1：107 → 108（CONV NONE）
    ("#28 同作用域两个对象的构造 / 析构序", 'int g = 0;\nclass T { public: int k; T(int n) : k(n) { g = g * 10 + n; } ~T() { g = g * 10 + k + 1; } };\nint main() { { T a(1); T b(2); } return g; }\n', 208, 3, 54),
    ("#28 return 时的局部对象析构", 'int g = 0;\nclass T { public: ~T() { g = g * 10 + 3; } };\nint f() { T t; return 5; }\nint main() { int r = f(); return r * 10 + g; }\n', 53, 4, 41),
    ("#33 protected 成员经派生类访问", 'class A { protected: int n; };\nclass B : public A { public: int get() { n = 5; return n; } };\nint main() { B b; return b.get(); }\n', 5, 4, 28),   # X1-T2-b-1：26 → 28（CONV NONE）
    ("#33 私有成员经基类公开接口访问", 'class A { private: int n; public: void set(int v) { n = v; } int get() { return n; } };\nclass B : public A { public: int twice() { set(4); return get() * 2; } };\nint main() { B b; return b.twice(); }\n', 8, 6, 39),
]

# ---- 生产者越界的三个组（每条都必须是 mode 0 能降级的合法程序）----

# T0 之外：生产者自己不降这些形态（异常、类类型成员、拷贝构造的初始化……）。
# （继承 / 虚表 / 按值类类型已由 X1-T1 / T2-a / 聚合体 ABI 批 C 迁入模块集与合成正例。）
# X1-T2-b-1（2026-12-20）：非虚多基直出的两轨字节锁。源码单源在 tests/cpp_mode0_golden.py——同一份源码
# 两套锁：那边钉模式 0 三面同值（VM / 宿主 clang++ / 宿主 clang 跑降级 C）与 X1 去向，这边钉两轨
# 逐字节 + 裁决器全走 HIR + 生产者 / 消费者节点数。X1 放行而裁决器报回退 = 门禁漏放（实现期靠
# 位置矩阵探针抓到 20 处：模式 0 发的混合链文本 `this_->__base1.b` / `&(p->__base.__base1)` 不在
# C 前端 HIR 路径上，已统一改成单箭头形态）。
# (名字, 手算 exit, X1 函数数, X1 节点数)；函数 / 节点数为迁移时实测。
MB_SYNTH = [
    ("mb_ptr_upcast", 3, 4, 55),
    ("mb_ptr_upcast_assign", 23, 4, 61),
    ("mb_arg_upcast", 23, 5, 56),
    ("mb_return_upcast", 2, 5, 46),
    ("mb_explicit_cast", 23, 4, 57),
    ("mb_indirect_base_addr", 24, 5, 65),
    ("mb_indirect_base_member", 6, 6, 64),
    ("mb_indirect_ptr_method", 24, 6, 65),
    ("mb_indirect_this_call", 23, 7, 65),
    ("mb_indirect_ptr_upcast", 24, 5, 68),
    ("mb_derived_method_uses_bases", 9, 5, 46),
    ("mb_this_member_base1_write", 87, 5, 71),
    ("mb_this_call_base1", 210, 7, 58),
    ("mb_this_call_base0", 12, 7, 58),
    ("mb_virt_base_method_via_this", 210, 7, 58),
    ("mb_ptr_method", 23, 6, 60),
    ("mb_member_via_base", 123, 6, 62),
    ("mb_ctor_chain", 25, 4, 56),
    ("mb_dtor_chain", 65, 8, 68),
    ("mb_new_delete", 6, 4, 64),
    ("mb_three_bases", 182, 5, 75),
    ("mb_ptr_member", 5, 4, 50),
    ("mb_ctor_arg_upcast_addr", 2, 5, 56),
    ("mb_ctor_arg_upcast_ptr", 2, 5, 60),
    ("mb_cmp_upcast", 1, 4, 54),
    ("mb_this_arg", 20, 6, 41),
    ("mb_return_this", 20, 5, 37),
    ("mb_member_init_this", 21, 4, 53),
    ("mb_ref_bind_obj", 4, 5, 40),
    ("mb_ref_bind_deref", 4, 5, 44),
    ("mb_ref_bind_this", 20, 6, 41),
    ("mb_ref_return_this", 20, 5, 37),
    ("mb_ctor_ref_params", 43, 5, 57),
    ("mb_new_ctor_this", 8, 4, 53),
    ("mb_new_decl_upcast", 5, 4, 47),
    ("mb_new_paren_member", 5, 4, 44),
    ("mb_dtor_base1_only", 32, 7, 54),
    ("mb_dtor_three", 142, 10, 89),
    ("mb_three_levels", 224, 6, 106),
    ("mb_cmp_in_if", 4, 4, 48),
    ("mb_ptr_param_addr", 4, 5, 40),
    ("mb_this_arrow_member", 61, 6, 55),
    # X1-T2-b-2a（2026-12-20）：带虚多基（非嵌套）。黄金里原来整类拒收的虚多基例 + 位置矩阵补充形态
    # （thunk 带参 / void、不覆写直填、两张附加表、typeid 对象形与位 1 指针形、owner 形、位 0 基非虚类）。
    # 嵌套虚根（E : D）仍拒（cpp_mode0_golden.X1_REJECT），T2-b-2b 迁入。
    ("mb_dyncast_up", 20, 9, 132),
    ("mb_upcast_new", 20, 9, 130),
    ("mb_upcast_call_result", 20, 10, 136),
    ("mb_this_call_base1_virtual", 12, 8, 127),
    ("mb_virt_ptr_upcast_call", 20, 9, 131),
    ("mb_virt_this_call", 30, 10, 135),
    ("mb_virt_obj_call", 30, 9, 131),
    ("mb_virt_dyncast_pos0", 20, 10, 159),
    ("mb_virt_dyncast_base1", 7, 10, 164),
    ("mb_virt_only_base1_virt", 20, 7, 84),
    ("mb_virt_typeid", 1, 10, 158),
    ("mb_virt_ptr_member_recv", 20, 11, 146),
    ("mb_virt_ref_recv", 20, 10, 129),
    ("mv_thunk_param", 40, 8, 131),
    ("mv_thunk_two_params", 102, 8, 135),
    ("mv_thunk_void", 42, 8, 140),
    ("mv_no_override", 102, 7, 131),
    ("mv_two_extra", 51, 12, 205),
    ("mv_typeid_object", 3, 9, 128),
    ("mv_typeid_deref", 3, 9, 132),
    ("mv_dcast_from_derived_to_base1", 20, 9, 133),
    ("mv_vroot_base0_nonvirtual", 20, 7, 84),
    # DEF-MB-STATIC-OWNER-01（sema 误拒修复后的正例 + 两个「本类 / 中间基类隐藏」对照）：sema 层改动，两轨同源
    ("mb_static_base1_unqual", 7, 5, 27),
    ("mb_static_base1_object", 7, 4, 23),
    ("mb_static_hides_base_control", 9, 5, 25),
    ("mb_static_hidden_by_intermediate", 9, 6, 32),
]
MB_SRC = {c[0]: c[1] for c in cpp_mode0_golden.CASES}
SYNTH += [("多基 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in MB_SYNTH]

# DEF-LOWER-STORE-SHADOW-01（2026-12-20，X1-T2-b-2 实现期核出；**单继承、无异常**）：降级的「名字 → 存储名」表
# （l_store_find 的 store 链）只登记 RAII 对象（__raii_N_<name>），普通声明与 catch 形参只在 sema 作用域里——
# 内层同名声明挡不住向外找，文本指向外层对象（`T k(5); { int k = 7; return k; }` 发成 return __raii_1_k：
# VM 27 对宿主 7）。X1 的名字查找用同一张表：三种形态两轨字节相同、一起错；另四种被 C 前端对错误文本的回退
# 挡成一致拒。修法 = 每个声明在所在层登记 store（l_decl_local；模式 0 两套语句降级器 + X1），X1 的 for 条件
# 门禁挪到初始化语句之后（同名时外层 RAII 存储曾被当成循环变量的类型）。模式 0 三面在 cpp_mode0_golden；
# 这里钉两轨字节 + 裁决器全走 HIR + 节点数。catch 形参面 X1 不含 EH，只在黄金里。
SH_SYNTH = [
    ("sh_scalar", 7, 2, 18),
    ("sh_ptr", 9, 2, 19),
    ("sh_ref", 9, 2, 19),
    ("sh_for", 3, 2, 34),
    ("sh_write_then_read", 5, 2, 24),
    ("sh_after_block", 12, 2, 27),
    ("sh_in_method", 7, 4, 30),
]
SYNTH += [("遮蔽 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in SH_SYNTH]

# DEF-SEMA-QUALSTATIC-METHOD-01（2026-12-20 段 38 审计；sema 误拒，单继承 / 无继承即有）：成员函数里用限定名访问静态
# 数据成员 `VB::sb` 一律 E0——成员语境那一支走不到限定静态分支。修在 sema（两轨同源）；这里钉两轨字节 + 裁决器全走
# HIR + 节点数。源码单源同上（cpp_mode0_golden）。
MQ_SYNTH = [
    ("mq_own_method", 8, 3, 15),
    ("mq_derived_base0", 7, 4, 20),
    ("mq_derived_base1", 7, 5, 27),
    ("mq_free_control", 7, 2, 4),
    ("mq_static_method_control", 7, 6, 29),
]
SYNTH += [("限定静态成员 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in MQ_SYNTH]

# DEF-MB-PROTECTED-BASE1-01（2026-12-20 段 38 审计；sema 误拒，「只沿位 0 链」同族）：sema_guard_access 的 protected
# 可见性只走 ci->base，派生类访问非位 0 基的 protected 成员（数据 / 方法）一律 E0。修在 sema（两轨同源）；这里钉
# 两轨字节 + 裁决器全走 HIR + 节点数（修复前三例的 X1 面都是拒收，没有产物可比）。源码单源同上（cpp_mode0_golden）。
PT_SYNTH = [
    ("mb_protected_base1_data", 7, 5, 32),
    ("mb_protected_base1_method", 7, 6, 31),
    ("mb_protected_base0_control", 7, 4, 25),
]
SYNTH += [("受保护成员 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in PT_SYNTH]

# DEF-SEMA-BASES-OVF-01（2026-12-20 #94 修后复探；内存安全）：phase_b 的基类键表 bkeys[64] 无上界写入，65 个直接基 tricpp 崩溃
# （无诊断）。改前端硬报错（两轨同源；超限例在 cpp_mode0_golden 的 HARD_ERRORS，拒收没有产物可比）。这里钉「恰满 64 个基」
# 正例的两轨字节 + 裁决器全走 HIR + 节点数——64 个基子对象的结构体镜像与 ctor 链（67 个函数）在两轨上一致。
WB_SYNTH = [
    ("mb_wide_exact64", 7, 67, 655),
    # DEF-SEMA-METHODSEEN-OVF-01：方法在第一个基、64 个基——查找遍历走满（可达 65 个类）；修复前 ASan stack-buffer-overflow WRITE
    ("mb_wide_method_first", 7, 68, 654),
]
SYNTH += [("宽基 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in WB_SYNTH]

# DEF-SEMA-DERIVEDSTACK-01（2026-12-20 #94 修后复探；定长表纪律：静默丢条）：sema_is_derived_from 的显式栈 stack[64] 满时丢基——
# 直接基第 60 位起 protected 可见性 / static_cast / dynamic_cast 的类相关性被误判（两轨同拒，没有产物可比）。改动态扩容
# （sema 层，两轨同源）；这里钉三个正例 + 三个第 59 位对照的两轨字节 + 裁决器全走 HIR + 节点数（基子对象下标 60 的 MEMBER 链）。
WD_SYNTH = [
    ("mb_wide_protected60", 7, 64, 625),
    ("mb_wide_protected59_control", 7, 63, 615),
    ("mb_wide_scast60", 7, 64, 628),
    ("mb_wide_scast59_control", 7, 63, 618),
    ("mb_wide_dcast60", 7, 65, 680),
    ("mb_wide_dcast59_control", 7, 64, 670),
]
SYNTH += [("宽基派生判定 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in WD_SYNTH]

# DEF-PARSE-TMPLVARS-OVF-01（2026-12-20 #94 修后复探；内存安全）：解析器 p_templatedef 的模板类型参数表 tvars[16] 存入有守卫、
# 计数照加，读者按计数读 → 第 17 个类型参数起越界读栈（段错误）。改入口硬报错（超限例在 cpp_mode0_golden 的 HARD_ERRORS）。
# 这里钉「恰满 16」的类模板正例（实例化 1 个形参）两轨字节 + 裁决器全走 HIR + 节点数；同参数个数的函数模板（16 个形参）
# 是 C 前端 HIR 路径回退、X1 一致拒收，只在黄金里。
TP_SYNTH = [
    ("tmpl_params_cls_exact16", 7, 3, 20),
]
SYNTH += [("模板参数恰满 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in TP_SYNTH]

# X1-T2-b-2b（嵌套虚根）：原先拒收的 12 例 + 新增 20 例（盘点 §六⁵ 的四形态、八个取值敏感例 n2s_*、八个相邻形态 n2x_*）。
# 模式 0 的两处混合链生成器（ctor 附加表接收者、__dc_N owner 形的目标路径）换成单箭头子对象指针表达式，降级 C 全函数走
# C 前端 HIR 路径；X1 撤「嵌套附加虚表」「owner 形目标不在偏移 0」两条拒收，ctor 主表块的实现查找改全基 DFS
# （DEF-X1-OWNSLOT-NESTED-01）。这里钉两轨字节 + 裁决器全走 HIR + 节点数；三面与 X1 产物实跑在 cpp_mode0_golden。
N2_SYNTH = [
    ("mb_dcast_desc_from_base1", 5, 13, 231),
    ("mb_dcast_nonleaf_from_base1", 9, 13, 236),
    ("mb_dcast_up_indirect", 20, 11, 196),
    ("mb_nested_override_call", 40, 12, 188),
    ("mb_nested_this_call", 30, 12, 192),
    ("mb_nested_typeid", 1, 11, 191),
    ("mv_dcast_indirect_base", 5, 9, 298),
    ("mv_dcast_indirect_three_hops", 6, 11, 449),
    ("mv_dcast_miss", 23, 13, 277),
    ("mv_dcast_same_helper_two", 27, 13, 276),
    ("mv_this_call_not_overridden", 30, 11, 188),
    ("mv_this_call_overridden", 30, 12, 192),
    ("n2_thunk_param_nested", 60, 9, 184),
    ("n2_two_nested_tables", 85, 18, 385),
    ("n2_typeid_this_nested", 3, 8, 174),
    ("n2_vcall_three_hops", 120, 12, 246),
    ("n2s_dcast_owner_member", 12, 20, 506),
    ("n2s_dcast_target_two_hops", 24, 10, 359),
    ("n2s_nested_subobj_vcall", 10, 18, 386),
    ("n2s_this_calls_three_hops", 15, 21, 456),
    ("n2s_thunk_param_member", 54, 9, 221),
    ("n2s_thunk_reads_owner_member", 9, 18, 384),
    ("n2s_two_tables_member_read", 24, 25, 555),
    ("n2s_typeid_three_positions", 7, 18, 414),
    ("n2x_dcast_target_three_hops", 17, 10, 410),
    ("n2x_free_fn_param", 10, 19, 385),
    ("n2x_member_via_nested", 9, 21, 459),
    ("n2x_new_object", 10, 18, 400),
    ("n2x_three_hop_table", 10, 18, 387),
    ("n2x_thunk_two_params", 115, 11, 316),
    ("n2x_two_levels_two_roots", 43, 28, 669),
    ("n2x_typeid_member_nested", 3, 21, 461),
]
SYNTH += [("嵌套虚根 " + n, MB_SRC[n], e, nf, nn) for n, e, nf, nn in N2_SYNTH]

# X1 布局镜像顺带根修的单继承面（模式 0 本来就对；X1 此前静默错编或被装载器拒收）：
#   嵌套空基尺寸：class E {}; class B : E { int b; }; class C : B { int c; } 的 C 结构体 = 27，
#     X1 的 ir_c_size 只给直接空基 +9（new C 分配 18，写 c 越过堆块）——DEF-X1-NESTED-EMPTY-01
#   char-char 成员：X1 按 1 对齐平铺（second:char:1），装载器按 layout_struct 9 对齐拒收
#     ——DEF-X1-CHARCHAR-LAYOUT-01
#   ctor 引用形参收左值对象：降级成传结构体（DEF-CTOR-REFARG-01，模式 0 顺带根修）
SYNTH += [
    ("new 声明上转实参", "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "int take(B* q) { return q->b; }\nint main() { return take(new D(4)); }\n", 5, 5, 44),
    ("嵌套空基 new 尺寸", "class E {};\nclass B : public E { public: int b; };\nclass C : public B { public: int c; };\n"
     "int main() { C* p = new C(); p->b = 7; p->c = 8; int r = p->b + p->c; delete p; return r; }\n", 15, 4, 51),
    ("char-char 成员", "template<typename T, typename U>\nclass Pair { T first; U second; public:\n"
     "    Pair(T x, U y) : first(x), second(y) {}\n    int sum() { return first + second; }\n};\n"
     "int main() { Pair<char, char> p(3, 4); return p.sum(); }\n", 7, 3, 32),
    ("char-int 成员", "template<typename T, typename U>\nclass Pair { T first; U second; public:\n"
     "    Pair(T x, U y) : first(x), second(y) {}\n    int sum() { return first + second; }\n};\n"
     "int main() { Pair<char, int> p(3, 4); return p.sum(); }\n", 7, 3, 31),
    ("ctor 引用形参收左值", "class A { public: int a; A(int v) : a(v) {} };\n"
     "class X { public: int s; X(A& r) : s(r.a * 2) {} };\n"
     "class Y : public X { public: int t; Y(A& r) : X(r), t(r.a * 3) {} };\n"
     "int main() { A a(3); X x(a); X* p = new X(a); Y y(a); int r = x.s + p->s + y.t; delete p; return r; }\n",
     21, 4, 84),
    ("ctor 引用形参收引用本体", "class A { public: int a; A(int v) : a(v) {} };\n"
     "class X { public: int s; X(A& r) : s(r.a * 2) {} };\n"
     "int make(A& q) { X x(q); return x.s; }\nint main() { A a(5); return make(a); }\n", 10, 4, 36),
    #   显式 this-> 访问继承成员：cast 少一层括号（`(struct A *)this_->a`，编不出；DEF-LOWER-THISARROW-01，
    #   模式 0 顺带根修）。此前 X1 以「继承成员路径」拒、与模式 0 一致；条款撤除后若不修，X1 会放行
    #   模式 0 编不了的程序。
    ("显式 this-> 继承成员", "class A { public: int a; int ga() { return a * 10; } };\n"
     "class B : public A { public: int b; int f() { this->a = 5; return this->a + this->b + this->ga(); } };\n"
     "int main() { B ob; ob.a = 3; ob.b = 4; return ob.f(); }\n", 59, 5, 54),
    ("显式 this-> 继承指针成员", "class C { public: C* p; int g; };\n"
     "class D : public C { public: int f() { C* q = this->p; return q->g; } };\n"
     "int main() { D a; D b; a.p = &b; b.p = &b; b.g = 7; return a.f(); }\n", 7, 4, 53),
]
# DEF-X1-PMEMBER-RECV-01（2026-12-20，X1-T2-b-2a 实现期的补充探针核出；**单继承即有**，HEAD 基线二进制复现）：
#   方法体内用指针成员作调用接收者 `p->m()`——降级 C 是 `m(this_->p)`（成员的**值**），X1 的 ir_recv 对
#   「隐式 this 的指针成员」返回了成员**地址**（MEMBER 节点，少一层 LOAD）。被调方只要碰 this_ 就静默算错：
#   虚调用把指针值当 vptr（exit 0 对 20）；读成员读到别处（7 → 18、18 → 36）。不碰 this_ 时字节不同、exit 碰巧对，
#   所以双轨对拍一直没红。显式对象形 `t.p->m()`（NK_MEMBER 接收者）一直是对的；既有 SYNTH「继承指针成员」只读成员值，
#   没在它上面调用。三例 = 虚调用 / 非虚读成员 / 非虚写成员（void 方法 + 实参）。
SYNTH += [
    ("指针成员作虚调用接收者", "class B { public: virtual int fb() { return 2; } };\nclass D : public B { public: int fb() { return 20; } };\n"
     "class T { public: B* p; int g() { return p->fb(); } };\nint main() { D d; T t; t.p = &d; return t.g(); }\n", 20, 7, 82),
    ("指针成员作非虚接收者（被调读成员）", "class B { public: int x; int gbx() { return x; } };\n"
     "class T { public: B* p; int g() { return p->gbx(); } };\nint main() { B b; b.x = 7; T t; t.p = &b; return t.g(); }\n", 7, 5, 40),
    ("指针成员作非虚接收者（被调写成员）", "class B { public: int y; void sety(int v) { y = v; } int gety() { return y; } };\n"
     "class T { public: B* p; void set(int v) { p->sety(v); } };\nint main() { B b; T t; t.p = &b; t.set(9); return b.y + b.gety(); }\n",
     18, 6, 50),
]

# W2.2-S10（2026-12-21）：实参与形参上限放宽到 64 后的 X1 正例——9 实参（门禁旧 8 窗口迁移）与 32 实参
# （IR_MAXARGS / 装载器 H_CALL 数组 64 后的 32 形参 / 32 实参路径）。exit 手算：1+..+9=45；1+..+32=528≡16 (mod 256)。
# fns/nodes 为实测（两轨逐字节相同）。
SYNTH += [
    ("9 个实参的调用（S10）", "int f(int a, int b, int c, int d, int e, int g, int h, int i, int j) {"
     " return a + b + c + d + e + g + h + i + j; }\n"
     "int main() { return f(1, 2, 3, 4, 5, 6, 7, 8, 9); }\n", 45, 2, 30),
    ("32 个实参的调用（S10）", "int f(%s) { return %s; }\nint main() { return f(%s); }\n" % (
        ", ".join("int a%d" % i for i in range(32)), " + ".join("a%d" % i for i in range(32)),
        ", ".join(str(i + 1) for i in range(32))), 16, 2, 99),
    # W3.2-2/3（2026-12-22）：虚根（T2-b-3，方案 A 前缀头 0/9/18）从 OUT_OF_SCOPE 迁入——
    # 非多态位 0 基 + 派生类新增虚函数：模式 0 与 X1 两轨放行；fns/nodes 实测。
    ("虚根（非多态基类下新增虚函数）", "class A { public: int a; };\n"
                                       "class B : public A { public: virtual int f() { return 2; } };\n"
                                       "int main() { B b; return b.f(); }\n", 2, 4, 44),
    # W3.3（2026-12-22）：聚合体赋值 / 隐式拷贝初始化 / 类类型成员——从 OUT_OF_SCOPE /
    # GATE_STRICTER 迁入（H_S_COPY 与成员构造/析构已镜像；fns/nodes 实测）。
    ("聚合体赋值（H_S_COPY）", "class V { public: int x; };\nint main() { V a; V b; a.x = 3; b = a; return b.x; }\n", 3, 2, 28),
    ("隐式拷贝构造的初始化", "class V { public: int x; };\nint main() { V a; a.x = 3; V b = a; return b.x; }\n", 3, 2, 23),
    ("类类型成员读写", "class A { public: int x; };\nclass B { public: A a; };\n"
                      "int main() { B b; b.a.x = 2; return b.a.x; }\n", 2, 3, 24),
    # W2.2-S26（2026-12-23）：_Bool 自增由 C 前端放行（hir_incdec_lv_ok 收 TY_BOOL；H_LOCAL 前缀
    # bool_canon_value 镜像 legacy），C++ 门禁 g_scalar 同批放行——从 GATE_FALLBACK 迁入；
    # exit/fns/nodes 为迁移时实测（两轨逐字节相同，exit=1）。
    ("bool 局部的 ++", "int main() { bool b = true; b++; return b; }\n", 1, 1, 9),
]

OUT_OF_SCOPE = [
    ("try/catch", "int main() { try { return 1; } catch (...) { return 2; } }"),
]

# C 前端会回退旧路径的形态：没有 oracle，产物可能不同——必须拒，且裁决器必须报出回退函数。
# 2026-12-18 探针实测：前 11 条里带 ★ 的在加门禁之前被生产者接受且两轨字节不同（指针自增还是错编：步长没缩放）；
# 其余几条当时碰巧字节相同，但那只是巧合，没有结构保证。
GATE_FALLBACK = [
    # W2.2-S9 迁出 8 条（成员 / 解引用 / 引用的复合赋值 ×5、成员乘赋值、值位置的赋值、基址不是变量名的
    # 成员复合赋值）：C 前端放行地址一次通道与 H_BIN sub=-7 之后，门禁镜像同批放行、已在正例表实测。
    # DEF-HIR-ASSIGN-HOLE-01（①，2026-12-18）：基址不是变量名的成员复合赋值在 S9 前与门禁一致拒绝；
    # S9 起两边一致放行（已迁入正例表）。
    # W2.2-S26 迁出「bool 局部的 ++」：C 前端放行 + C++ 门禁镜像放行（已迁入 SYNTH 正例表）。
    # W2.2-S10 迁出「9 个实参的调用」：C 前端 hir_call_fast_ok#9 上限 8→64、H_CALL 发射器 nreg/慢路径参数块
    # 镜像（sret 占 a0 窗口 7）、X1 门禁 / IR_MAXARGS / 装载器同步 64 后，9 实参与 32 实参已入正例表。
    # DEF-X1-GATE-CVALMEMBER-01（机制② 判据枚举核出，2026-12-20）：成员左值的值位置复合赋值——门禁此前把
    # NK_MEMBER 交给 g_value，成员名查不到帧槽被当成全局放行，但 C 前端对这种降级 C 回退（HIRFN 0），
    # 两轨字节相同只是巧合。箭头 / 点号 / 引用形参三种接收者写法同一形态。
    ("值位置的成员复合赋值 ★", "class C { public: int n; };\n"
     "int f(C& c) { int r = (c.n += 2); return r; }\n"
     "int main() { C c; c.n = 1; int r = (c.n += 2); C* p = &c; int s = (p->n += 1); "
     "return r + s + f(c) + c.n; }\n"),   # 19（r=3, s=4, f=6, c.n=6）
]

# 写明的从严项：C 前端不回退（或 C 路径自己就编不了），但 --hir 装载器的校验 / 本批节点集不收，所以门禁拒。
# 这一组裁决器必须报「全走 HIR」或编不出——报出回退函数就说明它放错了组。
# 末条是 2026-12-18 审计查到的 C 前端判据洞：hir_assign_stmt_ok 只排除基址是变量名的成员复合赋值，而旧路径
# eval_store 的单次求址通道对任何非变量左值触发——C 前端判它走 HIR（HIRFN 全 1）却与旧路径字节不同。
# M3 把判据修严之后，这一条要挪到 GATE_FALLBACK。
GATE_STRICTER = [
    ("指针比较（hir_verify T4）", "int main() { int x = 0; int* p = &x; int* q = &x; if (p < q) return 1; return 0; }"),   # X1-T2-a 后 ptr==0 已放行；ptr<ptr 仍拒
    ("指针作条件（hir_verify T9）", "int main() { int x = 0; int* p = &x; if (p) return 1; return 0; }"),
    ("指针作逻辑操作数（hir_verify T2）", "int main() { int x = 0; int* p = &x; int* q = 0; return (p && q) + (p || q); }"),
    ("非 void 函数的空 return", "int main() { return; }"),
    ("引用变量取地址（&*p 的 rwcopy 形态）", "int main() { int x = 5; int& r = x; int* p = &r; return *p; }"),
    ("解引用取地址（&*p 的 rwcopy 形态）", "int read(int* q) { return *q; }\n"
                                            "int main() { int y = 5; int* p = &y; return read(&(*p)); }"),
    # X1-T2-a：dynamic_cast 的源是右值（调用结果）——降级 C 把源表达式串写两遍
    # （`__dc_1(get(), ((struct A *)get())->__vtbl->__ti)`，DEF-DCAST-DOUBLE-EVAL-01，模式 0 待修）；
    # C 前端对这份降级 C 不回退（HIRFN 全 1），直出门禁按从严项拒（不镜像二次求值）。
    ("dynamic_cast 的源不是左值（降级 C 二次求值）", "class A { public: virtual int f() { return 1; } };\n"
     "class B : public A { public: int f() { return 2; } };\n"
     "A* get() { A* a = new B(); return a; }\n"
     "int main() { B* r = dynamic_cast<B*>(get()); return r == 0 ? 0 : r->f(); }\n"),
]
# 从严项的拒收理由里的关键词：全语料扫描里以这些理由拒绝的文件，不要求裁决器报回退。
STRICTER_MARKERS = ("聚合体赋值", "指针比较", "指针作条件", "指针作逻辑", "空 return", "rwcopy 形态",
                    "点号成员的基址不是局部对象", "源不是左值")   # 「成员 / 解引用左值上的复合赋值」不算从严项：绝大多数形态 C 前端确实回退


def run(cmd, env=None, cwd=ROOT, timeout=180):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def vm_exit(trv):
    v = run([os.path.join(ROOT, "vm", "bin", "trirv_vm"), os.path.relpath(trv, ROOT)])
    m = re.search(r"exit=(\d+)", v.stderr)
    return int(m.group(1)) & 0xFF if m else None


def find_line(ls, pred, what):
    """锚点必须存在：缺了就抛，不许静默跳过（否则负例/变异会变成空转）。"""
    for i, line in enumerate(ls):
        if pred(line):
            return i
    raise LookupError("锚点缺失：" + what)


def set_tok(line, i, val):
    p = line.split()
    p[i] = str(val)
    return " ".join(p)


def rm(*ps):
    for p in ps:
        if os.path.exists(p):
            os.remove(p)


def build_libs(cc, d):
    """运行库 .trvo：与 tests/selfhost_build.py 的 build_tricpp 同一组编译命令，编译器换成工作树这一份
    （cc/libc.c、cc/musl.c、cpp/c/port/port_rt.c）。返回两条路径统一使用的 -l 参数。"""
    args = []
    for name, src, extra in (("libc", ["cc/libc.c"], []), ("musl", ["cc/musl.c"], []),
                             ("rt", ["cpp/c/port/port_rt.c"], ["-I", "cpp/c/port"])):
        out = os.path.join(d, "x1lib_" + name + ".trvo")
        rm(out)
        r = run([cc] + src + [os.path.relpath(out, ROOT)] + extra)
        if r.returncode != 0 or not os.path.exists(out):
            raise RuntimeError("运行库 %s 用工作树编译器编不出来：%s" % (name, (r.stderr or "")[-200:]))
        args += ["-l", os.path.relpath(out, ROOT)]
    return args


def hirfn(cc, cfile, libs):
    """准入门禁的裁决器：降级 C 以 TRV_HIR_EXPR=1 TRV_HIR_EXPR_STATS=1 编一遍，C 前端按自己的准入选件
    决定每个函数走不走 HIR 路径，并逐函数打 HIRFN <名> 1/0。返回 (全走 HIR, 回退函数列表, 是否编成)。"""
    out = cfile + ".arbiter.trv"
    rm(out)
    r = run([cc, "-I", "cpp/c/port", os.path.relpath(cfile, ROOT), os.path.relpath(out, ROOT)] + libs,
            env=dict(os.environ, TRV_HIR_EXPR="1", TRV_HIR_EXPR_STATS="1"))
    rm(out)
    flags = re.findall(r"^HIRFN (\S+) ([01])$", r.stderr or "", re.M)
    fallback = [n for n, f in flags if f == "0"]
    return (r.returncode == 0 and bool(flags) and not fallback), fallback, r.returncode == 0


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond else ""))

    G = Golden("cpp_ir_dual_sha.json")     # W4.1d A 轨：冻结 golden（对象层）oracle 改绑
    tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or build_cport()
    cc = os.environ.get("TRV_CPP_IR_CC") or build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    env0 = dict(os.environ)
    env0["TRV_CPP_IR"] = "0"
    env1 = dict(os.environ)
    env1.pop("TRV_CPP_IR", None)   # W3.7a：模式 1 走默认直出（TRV_CPP_IR 未设）

    def rel(p):
        return os.path.relpath(p, ROOT)

    try:
        LIBS = build_libs(cc, d)
    except RuntimeError as ex:
        LIBS = []
        check("G 运行库 .trvo 构建（libc / musl / port_rt，工作树编译器）", False, str(ex))
    else:
        check("G 运行库 .trvo 构建（libc / musl / port_rt，工作树编译器）", True)

    def cc_c(cfile, trv, libs):
        return run([cc, "-I", "cpp/c/port", rel(cfile), rel(trv)] + libs)

    def cc_hir(hirfile, trv, libs):
        return run([cc, "--hir", rel(hirfile), rel(trv)] + libs)

    def link_libs_if_needed(cfile, trv0):
        """mode 0 先不链库编；编不出来（降级 C 里调 __tri_new / __tri_delete）再链运行库。
        返回两条路径统一使用的库参数；两条都编不出返回 None。"""
        rm(trv0)
        r = cc_c(cfile, trv0, [])
        if r.returncode == 0 and os.path.exists(trv0):
            return []
        rm(trv0)
        r = cc_c(cfile, trv0, LIBS)
        return LIBS if (r.returncode == 0 and os.path.exists(trv0)) else None

    check("P 模块集合计钉在 %d 文件 / %d 函数 / %d 节点（楔子 1 函数 / 8 节点）" % (PIN_FILES, PIN_FNS, PIN_NODES),
          len(MODULES) + 1 == PIN_FILES and 1 + sum(x[2] for x in MODULES) == PIN_FNS
          and 8 + sum(x[3] for x in MODULES) == PIN_NODES)

    texts = {}      # 文件名（不含扩展名）→ 模块文本行
    trv1_of = {}    # → mode 1 的 .trv

    # ---- 模式 0：C 文本路径（楔子） ----
    w_c0 = os.path.join(d, "ir0.c")
    w_trv0 = os.path.join(d, "ir0.trv")
    rm(w_c0, w_trv0)
    r = run([tricpp, WEDGE, rel(w_c0)], env=env0)
    check("C mode 0 tricpp 写 C 文本 rc=0 且有 .c", r.returncode == 0 and os.path.exists(w_c0),
          (r.stderr or "")[-200:])
    check("P mode 0 不出现 CPPIR 计数", "CPPIR" not in (r.stderr or ""), (r.stderr or "")[-120:])
    r = run([cc, "-I", "cpp/c/port", rel(w_c0), rel(w_trv0)])
    check("C mode 0 trirv_cc 编译 rc=0 且有 .trv", r.returncode == 0 and os.path.exists(w_trv0),
          (r.stderr or "")[-200:])
    e0 = vm_exit(w_trv0) if os.path.exists(w_trv0) else None
    check("C mode 0 VM exit == Golden（%d）" % WEDGE_EXIT, e0 == WEDGE_EXIT, "got=%r" % e0)

    # ---- 模式 1：IR 直出路径（TRV_CPP_IR=1），楔子 ----
    w_hir = os.path.join(d, "ir1.hir")
    w_c1 = os.path.join(d, "ir1.c")
    w_trv1 = os.path.join(d, "ir1.trv")
    rm(w_hir, w_c1, w_trv1)
    r = run([tricpp, WEDGE, rel(w_hir)], env=env1)
    check("C mode 1 tricpp 写 .hir rc=0 且有 .hir", r.returncode == 0 and os.path.exists(w_hir),
          (r.stderr or "")[-200:])
    check("P mode 1 tricpp 输出 CPPIR fns=1 nodes=8（真的产出了节点）",
          re.search(r"^CPPIR fns=1 nodes=8$", r.stderr or "", re.M) is not None,
          (r.stderr or "")[-160:])
    check("P mode 1 tricpp 不留下 C 文本（.c 不存在）", not os.path.exists(w_c1))
    if os.path.exists(w_hir):
        ht = open(w_hir, encoding="utf-8", errors="replace").read()
        check("P mode 1 .hir 是 HIR 1 文本且带 FUNC/ROOT/ENDFUNC",
              ht.startswith("HIR 1\n") and "FUNC main " in ht and "\nROOT " in ht
              and "\nENDFUNC\n" in ht, ht[:120])
        r = run([cc, "--hir", rel(w_hir), rel(w_trv1)])
        check("C mode 1 trirv_cc --hir 编译 rc=0 且有 .trv", r.returncode == 0 and os.path.exists(w_trv1),
              (r.stderr or "")[-200:])
        check("P mode 1 trirv_cc --hir 输出 HIRCONS fns=1 nodes=8",
              re.search(r"^HIRCONS fns=1 nodes=8$", r.stderr or "", re.M) is not None,
              (r.stderr or "")[-160:])
        if os.path.exists(w_trv1) and os.path.exists(w_trv0):
            same = open(w_trv0, "rb").read() == open(w_trv1, "rb").read()
            check("C 两轨最终 .trv 逐字节相同（C 文本路径 vs IR 直出）", same,
                  "size=%d/%d" % (os.path.getsize(w_trv0), os.path.getsize(w_trv1)))
        e1 = vm_exit(w_trv1) if os.path.exists(w_trv1) else None
        check("C mode 1 VM exit == Golden（%d）" % WEDGE_EXIT, e1 == WEDGE_EXIT, "got=%r" % e1)
        gok, gwhy = G.check("C:test48_div_zero", open(WEDGE, "rb").read(),
                            open(w_trv1, "rb").read() if os.path.exists(w_trv1) else None, r.returncode)
        check("G C:test48_div_zero 产物 == 冻结 golden", gok, gwhy)
    if os.path.exists(w_hir) and os.path.exists(w_trv1):
        texts["test48_div_zero"] = open(w_hir, encoding="utf-8", errors="replace").read().split("\n")
        trv1_of["test48_div_zero"] = w_trv1

    # ---- 模块集：其余 12 个文件，两轨逐文件对拍 ----
    for src, golden, nf, nn in MODULES:
        stem = src[:-4]
        tag = "M " + stem
        srcp = os.path.join(CPP_DIR, src)
        c_rel = os.path.join(d, stem + "_0.c")
        trv0 = os.path.join(d, stem + "_0.trv")
        hir_rel = os.path.join(d, stem + "_1.hir")
        c1_rel = os.path.join(d, stem + "_1.c")
        trv1 = os.path.join(d, stem + "_1.trv")
        rm(c_rel, trv0, hir_rel, c1_rel, trv1)
        libs = LIBS if stem in LIBC_FILES else []
        r = run([tricpp, srcp, rel(c_rel)], env=env0)
        ok = r.returncode == 0 and os.path.exists(c_rel) and "CPPIR" not in (r.stderr or "")
        if ok:
            r = cc_c(c_rel, trv0, libs)
            ok = r.returncode == 0 and os.path.exists(trv0)
        e0 = vm_exit(trv0) if ok else None
        check("%s mode 0：降级 C → .trv，VM exit == Golden（%d），无 CPPIR" % (tag, golden),
              ok and e0 == golden, "rc=%r exit=%r %s" % (r.returncode, e0, (r.stderr or "")[-160:]))
        r = run([tricpp, srcp, rel(hir_rel)], env=env1)
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check("%s P mode 1 生产者：rc=0、有 .hir、无 .c、CPPIR fns=%d nodes=%d" % (tag, nf, nn),
              r.returncode == 0 and os.path.exists(hir_rel) and not os.path.exists(c1_rel)
              and cp is not None and (int(cp.group(1)), int(cp.group(2))) == (nf, nn),
              "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
        hc = None
        if os.path.exists(hir_rel):
            r = cc_hir(hir_rel, trv1, libs)
            hc = re.search(r"^HIRCONS fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
            check("%s P mode 1 消费者：rc=0、HIRCONS fns=%d nodes=%d" % (tag, nf, nn),
                  r.returncode == 0 and os.path.exists(trv1) and hc is not None
                  and (int(hc.group(1)), int(hc.group(2))) == (nf, nn),
                  "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
            texts[stem] = open(hir_rel, encoding="utf-8", errors="replace").read().split("\n")
        else:
            check("%s P mode 1 消费者：有 .hir 可读" % tag, False)
        same = (os.path.exists(trv0) and os.path.exists(trv1)
                and open(trv0, "rb").read() == open(trv1, "rb").read())
        check("%s C 两轨最终 .trv 逐字节相同" % tag, same,
              "size=%s/%s" % (os.path.getsize(trv0) if os.path.exists(trv0) else "-",
                              os.path.getsize(trv1) if os.path.exists(trv1) else "-"))
        e1 = vm_exit(trv1) if os.path.exists(trv1) else None
        check("%s C mode 1 VM exit == Golden（%d）" % (tag, golden), e1 == golden, "got=%r" % e1)
        gok, gwhy = G.check("M:" + stem, open(srcp, "rb").read(),
                            open(trv1, "rb").read() if os.path.exists(trv1) else None, r.returncode)
        check("G M:%s 产物 == 冻结 golden" % stem, gok, gwhy)
        all_hir, fb, compiled = hirfn(cc, c_rel, libs)
        check("%s G C 前端对降级 C 全走 HIR 路径（HIRFN 全 1）" % tag, compiled and all_hir, "回退函数=%s" % fb)
        if os.path.exists(trv1):
            trv1_of[stem] = trv1

    # ---- 合成正例：与模块集同一套两轨对拍 ----
    for k, (label, srctext, golden, nf, nn) in enumerate(SYNTH):
        tag = "S " + label
        sp = os.path.join(d, "synth%d.cpp" % k)
        open(sp, "w").write(srctext)
        c_rel = os.path.join(d, "synth%d_0.c" % k)
        trv0 = os.path.join(d, "synth%d_0.trv" % k)
        hir_rel = os.path.join(d, "synth%d_1.hir" % k)
        c1_rel = os.path.join(d, "synth%d_1.c" % k)
        trv1 = os.path.join(d, "synth%d_1.trv" % k)
        rm(c_rel, trv0, hir_rel, c1_rel, trv1)
        rm(c_rel, trv0, hir_rel, c1_rel, trv1)
        r = run([tricpp, rel(sp), rel(c_rel)], env=env0)
        libs = link_libs_if_needed(c_rel, trv0) if (r.returncode == 0 and os.path.exists(c_rel)) else None
        ok = libs is not None
        e0 = vm_exit(trv0) if ok else None
        check("%s mode 0：降级 C → .trv，VM exit == 期望（%d）" % (tag, golden), ok and e0 == golden,
              "rc=%r exit=%r" % (r.returncode, e0))
        r = run([tricpp, rel(sp), rel(hir_rel)], env=env1)
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check("%s P mode 1 生产者：rc=0、有 .hir、无 .c、CPPIR fns=%d nodes=%d" % (tag, nf, nn),
              r.returncode == 0 and os.path.exists(hir_rel) and not os.path.exists(c1_rel)
              and cp is not None and (int(cp.group(1)), int(cp.group(2))) == (nf, nn),
              "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
        hc = None
        if os.path.exists(hir_rel):
            r = cc_hir(hir_rel, trv1, libs)
            hc = re.search(r"^HIRCONS fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
            check("%s P mode 1 消费者：rc=0、HIRCONS fns=%d nodes=%d" % (tag, nf, nn),
                  r.returncode == 0 and os.path.exists(trv1) and hc is not None
                  and (int(hc.group(1)), int(hc.group(2))) == (nf, nn),
                  "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
        else:
            check("%s P mode 1 消费者：有 .hir 可读" % tag, False)
        same = (os.path.exists(trv0) and os.path.exists(trv1)
                and open(trv0, "rb").read() == open(trv1, "rb").read())
        check("%s C 两轨最终 .trv 逐字节相同" % tag, same,
              "size=%s/%s" % (os.path.getsize(trv0) if os.path.exists(trv0) else "-",
                              os.path.getsize(trv1) if os.path.exists(trv1) else "-"))
        e1 = vm_exit(trv1) if os.path.exists(trv1) else None
        check("%s C mode 1 VM exit == 期望（%d）" % (tag, golden), e1 == golden, "got=%r" % e1)
        gok, gwhy = G.check("Y:" + label, srctext,
                            open(trv1, "rb").read() if os.path.exists(trv1) else None, r.returncode)
        check("G Y:%s 产物 == 冻结 golden" % label, gok, gwhy)
        all_hir, fb, compiled = hirfn(cc, c_rel, libs if libs is not None else LIBS)
        check("%s G C 前端对降级 C 全走 HIR 路径（HIRFN 全 1）" % tag, compiled and all_hir, "回退函数=%s" % fb)
        if os.path.exists(hir_rel) and os.path.exists(trv1):
            texts["S:" + label] = open(hir_rel, encoding="utf-8", errors="replace").read().split("\n")
            trv1_of["S:" + label] = trv1

    # ---- 全语料扫描：直出路径不许有崩溃路径；成功的必须两轨逐字节相同且 C 前端全走 HIR；
    #      门禁以「C 前端回退」拒绝的，裁决器必须确认 C 前端确实回退 ----
    pinned = set(x[0] for x in MODULES) | {"test48_div_zero.cpp"}
    sweep = dict(ok=0, rej=0, diag=0, same=0, gate=0, gate_ok=0, strict=0)
    sweep_bad = []
    sw_hir = os.path.join(d, "sweep.hir")
    sw_c = os.path.join(d, "sweep.c")
    sw_t0 = os.path.join(d, "sweep_0.trv")
    sw_t1 = os.path.join(d, "sweep_1.trv")
    for srcp in sorted(glob.glob(os.path.join(CPP_DIR, "*.cpp"))):
        name = os.path.basename(srcp)
        if name in pinned:
            continue                                   # 模块集已逐文件对拍
        rm(sw_hir, sw_c, sw_t0, sw_t1)
        r = run([tricpp, rel(srcp), rel(sw_hir)], env=env1)
        left = os.path.exists(sw_hir)
        err = r.stderr or ""
        last = (err.strip().split("\n") or [""])[-1]
        if r.returncode == 0 and left:
            sweep["ok"] += 1
            run([tricpp, rel(srcp), rel(sw_c)], env=env0)
            libs = link_libs_if_needed(sw_c, sw_t0) if os.path.exists(sw_c) else None
            rc1 = cc_hir(sw_hir, sw_t1, libs if libs is not None else LIBS)
            if libs is None:
                sweep_bad.append((name, "降级 C 编不出来（链了运行库仍然编不出）", ""))
            elif rc1.returncode != 0 or not os.path.exists(sw_t1) or \
                    open(sw_t0, "rb").read() != open(sw_t1, "rb").read():
                sweep_bad.append((name, "两轨产物不同或 --hir 失败", (rc1.stderr or "")[-100:]))
            else:
                sweep["same"] += 1
                gok, gwhy = G.check("S:" + name, open(srcp, "rb").read(),
                                    open(sw_t1, "rb").read() if os.path.exists(sw_t1) else None, rc1.returncode)
                if not gok:
                    sweep_bad.append((name, "golden 不一致", gwhy[:80]))
                all_hir, fb, compiled = hirfn(cc, sw_c, libs)
                if not (compiled and all_hir):
                    sweep_bad.append((name, "C 前端对降级 C 有回退函数，门禁却接受了", "回退=%s" % fb[:4]))
        elif r.returncode == 1 and not left and "未写任何产物" in last:
            sweep["rej"] += 1
            if any(m in err for m in STRICTER_MARKERS):
                sweep["strict"] += 1                   # 从严项：C 前端不回退是预期的
            elif "C 前端对降级 C 回退旧路径——" in err:
                sweep["gate"] += 1
                run([tricpp, rel(srcp), rel(sw_c)], env=env0)
                libs = link_libs_if_needed(sw_c, sw_t0) if os.path.exists(sw_c) else None
                all_hir, fb, compiled = hirfn(cc, sw_c, libs if libs is not None else LIBS)
                if libs is not None and compiled and all_hir:
                    why = re.search(r"回退旧路径——(.*)）", err)
                    sweep_bad.append((name, "门禁以「C 前端回退」拒绝，但 C 前端并不回退（准入选件的镜像有误）",
                                      why.group(1)[:70] if why else ""))
                else:
                    sweep["gate_ok"] += 1
        elif r.returncode == 2 and not left:
            sweep["diag"] += 1
        else:
            sweep_bad.append((name, "rc=%r 产物=%r" % (r.returncode, left), last[:100]))
        rm(sw_hir, sw_c, sw_t0, sw_t1)
    check("S 全语料扫描：无崩溃路径；直出成功的 %d 份两轨逐字节相同且 C 前端全走 HIR；"
          "门禁拒绝 %d，其中 C 前端确实回退 %d / 从严项 %d；越界拒绝 %d；前端诊断 %d"
          % (sweep["ok"], sweep["gate"], sweep["gate_ok"], sweep["strict"], sweep["rej"], sweep["diag"]),
          not sweep_bad and sweep["same"] == sweep["ok"],
          "; ".join("%s：%s %s" % b for b in sweep_bad[:5]))

    # ---- 消费侧：畸形模块文本一律拒收（rc!=0 且无 .trv）；变异的产物必须不同或编译失败 ----
    neg_hir = os.path.join(d, "neg.hir")
    neg_trv = os.path.join(d, "neg.trv")

    def compile_mut(ls, libs=()):
        open(neg_hir, "w").write("\n".join(ls))
        rm(neg_trv)
        r = run([cc, "--hir", rel(neg_hir), rel(neg_trv)] + list(libs))
        return r, os.path.exists(neg_trv)

    def cons_neg(tag, stem, fn):
        orig = texts.get(stem)
        if orig is None:
            check("N " + tag, False, "基模块 %s 没有产出" % stem)
            return
        try:
            ls = fn(list(orig))
        except (LookupError, IndexError, ValueError) as ex:
            check("N " + tag, False, "构造失败：%s" % ex)
            return
        if ls == orig:
            check("N " + tag, False, "改写没有改变文本（负例是空的）")
            return
        r, made = compile_mut(ls)
        check("N " + tag, r.returncode != 0 and not made, "rc=%r trv=%r %s" % (r.returncode, made, (r.stderr or "")[-140:]))

    def mut_red(tag, stem, fn, libs=()):
        orig = texts.get(stem)
        ref = trv1_of.get(stem)
        if orig is None or ref is None:
            check("M " + tag, False, "基模块 %s 没有产出" % stem)
            return
        try:
            ls = fn(list(orig))
        except (LookupError, IndexError, ValueError) as ex:
            check("M " + tag, False, "构造失败：%s" % ex)
            return
        if ls == orig:
            check("M " + tag, False, "变异没有改变文本（比较的是相同输入）")
            return
        r, made = compile_mut(ls, libs)
        changed = (r.returncode != 0) or (not made) or (open(neg_trv, "rb").read() != open(ref, "rb").read())
        check("M " + tag, changed, "rc=%r trv=%r（产物与未变异的相同）" % (r.returncode, made))

    B = "test22_nested"      # 畸形负例的基模块：两个结构体、嵌套类、引用、构造语句、带值/不带值 return 都有

    def n_trunc_tail(ls):
        return ls[:-4]                                   # 丢掉末尾的 ROOT / ENDFUNC / END
    cons_neg("截断：丢尾部 ROOT/ENDFUNC/END", B, n_trunc_tail)

    def n_cut_mid(ls):
        i = find_line(ls, lambda l: l.startswith("FUNC "), "FUNC")
        return ls[:i + 12]
    cons_neg("截断：函数中途断掉", B, n_cut_mid)

    def n_root_oob(ls):
        i = find_line(ls, lambda l: l.startswith("ROOT "), "ROOT")
        ls[i] = set_tok(ls[i], 1, 9999)
        return ls
    cons_neg("坏节点引用：ROOT 指向不存在的节点", B, n_root_oob)

    def n_root_value(ls):
        i = find_line(ls, lambda l: l.startswith("ROOT "), "ROOT")
        ls[i] = set_tok(ls[i], 1, 0)
        return ls
    cons_neg("坏节点引用：ROOT 指向值节点", B, n_root_value)

    def n_missing_root(ls):
        del ls[find_line(ls, lambda l: l.startswith("ROOT "), "ROOT")]
        return ls
    cons_neg("缺 ROOT", B, n_missing_root)

    def n_call_self(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CALL " in l, "CALL")
        p = ls[i].split()
        p[-1] = p[1]                                     # 最后一个实参指向 CALL 自己
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏节点引用：CALL 实参自引用", B, n_call_self)

    def n_call_fwd(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CALL " in l, "CALL")
        p = ls[i].split()
        p[-1] = str(int(p[1]) + 3)                       # 指向后出现的节点
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏节点引用：CALL 实参前向引用", B, n_call_fwd)

    def n_slot_oob(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " LOCAL " in l, "LOCAL")
        ls[i] = set_tok(ls[i], 5, 77)
        return ls
    cons_neg("坏节点引用：LOCAL 槽号越界", B, n_slot_oob)

    def n_orphan(ls):
        # 在最后一个函数的 ROOT 前插一个谁也不引用的 CONST（序号顺延，格式合法）
        i = len(ls) - 1 - next(k for k, l in enumerate(reversed(ls)) if l.startswith("ROOT "))
        f = max(k for k, l in enumerate(ls[:i]) if l.startswith("FUNC "))
        nid = sum(1 for l in ls[f:i] if l.startswith("NODE "))
        ls.insert(i, "NODE %d CONST - int -1 7 -1 -1 -1 -" % nid)
        return ls
    cons_neg("孤儿节点：从 ROOT 不可达的 NODE", B, n_orphan)

    def n_dup_func(ls):
        i = find_line(ls, lambda l: l.startswith("FUNC "), "FUNC")
        j = find_line(ls, lambda l: l == "ENDFUNC", "ENDFUNC")
        ls[j + 1:j + 1] = ls[i:j + 1]
        return ls
    cons_neg("重复：同一 FUNC 出现两次", B, n_dup_func)

    def n_dup_node(ls):
        i = find_line(ls, lambda l: l.startswith("NODE 1 "), "NODE 1")
        ls.insert(i, ls[i])
        return ls
    cons_neg("重复：NODE 序号重复", B, n_dup_node)

    def n_dup_glob(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB "), "GLOB")
        ls.insert(i + 1, ls[i])
        return ls
    cons_neg("重复：GLOB 重名", B, n_dup_glob)

    def n_param_dup(ls):
        i = find_line(ls, lambda l: l.startswith("PARAM 1 "), "PARAM 1")
        j = find_line(ls, lambda l: l.startswith("PARAM 0 "), "PARAM 0")
        ls[i] = set_tok(ls[i], 2, ls[j].split()[2])
        return ls
    cons_neg("重复：形参重名", B, n_param_dup)

    def n_param_oob(ls):
        i = find_line(ls, lambda l: l.startswith("PARAM "), "PARAM")
        ls[i] = set_tok(ls[i], 1, 9)
        return ls
    cons_neg("越界：PARAM 下标超出形参数", B, n_param_oob)

    def slot_int(ls):
        return find_line(ls, lambda l: l.startswith("SLOT ") and " int " in l, "int 槽")

    def n_slot_tok(ls):
        i = slot_int(ls)
        ls[i] = ls[i].replace(" int ", " float ", 1)
        return ls
    cons_neg("坏类型：SLOT 的类型 token 不认识", B, n_slot_tok)

    def n_slot_void(ls):
        i = slot_int(ls)
        ls[i] = ls[i].replace(" int ", " void ", 1)
        return ls
    cons_neg("坏类型：SLOT 类型是 void", B, n_slot_void)

    def n_slot_inc(ls):
        i = slot_int(ls)
        ls[i] = ls[i].replace(" int ", " struct(NoSuch) ", 1)
        return ls
    cons_neg("坏类型：SLOT 类型是未完成的结构体", B, n_slot_inc)

    def n_slot_align(ls):
        i = slot_int(ls)
        ls[i] = set_tok(ls[i], 4, 1)
        return ls
    cons_neg("坏类型：SLOT 对齐低于自然对齐", B, n_slot_align)

    def n_ret_inc(ls):
        i = find_line(ls, lambda l: l.startswith("FUNC ") and " int " in l, "int 返回的 FUNC")
        ls[i] = ls[i].replace(" int ", " struct(NoSuch) ", 1)
        return ls
    cons_neg("坏类型：FUNC 返回类型是未完成的结构体", B, n_ret_inc)

    def n_ret_void_val(ls):
        # 第一个带值 return 所在的函数，返回类型改成 void
        j = find_line(ls, lambda l: l.startswith("NODE ") and " RETURN " in l and l.split()[7] != "-1", "带值 RETURN")
        f = max(k for k, l in enumerate(ls[:j]) if l.startswith("FUNC "))
        ls[f] = set_tok(ls[f], 2, "void")
        return ls
    cons_neg("不自洽：void 函数的 RETURN 带值", B, n_ret_void_val)

    def n_ret_bare(ls):
        j = find_line(ls, lambda l: l.startswith("NODE ") and " RETURN " in l and l.split()[7] != "-1", "带值 RETURN")
        ls[j] = set_tok(ls[j], 7, -1)
        return ls
    cons_neg("不自洽：非 void 函数的 RETURN 不带值", B, n_ret_bare)

    def struct_int(ls):
        return find_line(ls, lambda l: l.startswith("STRUCT ") and ":int:" in l, "含 int 字段的 STRUCT")

    def n_struct_inc(ls):
        i = struct_int(ls)
        ls[i] = ls[i].replace(":int:", ":struct(NoSuch):", 1)
        return ls
    cons_neg("坏结构体：字段类型是未声明的结构体", B, n_struct_inc)

    def n_struct_void(ls):
        i = struct_int(ls)
        ls[i] = ls[i].replace(":int:", ":void:", 1)
        return ls
    cons_neg("坏结构体：字段类型是 void", B, n_struct_void)

    def n_struct_off(ls):
        i = struct_int(ls)
        ls[i] = ls[i].replace(":int:0", ":int:5", 1)
        return ls
    cons_neg("坏结构体：字段偏移与自然布局不符", B, n_struct_off)

    def n_member_oob(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " MEMBER " in l, "MEMBER")
        ls[i] = set_tok(ls[i], 5, 500)
        return ls
    cons_neg("坏结构体：MEMBER 偏移越出结构体", B, n_member_oob)

    def n_glob_long(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB ") and " int " in l, "int GLOB")
        p = ls[i].split()
        p[5] += "ff"
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏全局：GLOB 初值数据长于 size", B, n_glob_long)

    def n_glob_arr(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB ") and "array(" in l, "数组 GLOB")
        ls[i] = set_tok(ls[i], 3, int(ls[i].split()[3]) - 2)
        return ls
    cons_neg("坏全局：数组 GLOB 的 size 小于类型尺寸", B, n_glob_arr)

    def n_str_len(ls):
        i = find_line(ls, lambda l: l.startswith("STR "), "STR")
        ls[i] = set_tok(ls[i], 1, 2)
        return ls
    cons_neg("坏字符串：STR 长度与十六进制不符", B, n_str_len)

    def n_str_hex(ls):
        i = find_line(ls, lambda l: l.startswith("STR "), "STR")
        p = ls[i].split()
        p[2] = "zz" + p[2][2:]
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏字符串：STR 含非十六进制", B, n_str_hex)

    def n_unknown(ls):
        ls.insert(2, "WIDGET 3")
        return ls
    cons_neg("未知行类型", B, n_unknown)

    # ---- 负例：入口互斥 ----
    # 1) 默认 trirv_cc 喂 .hir 必须失败（首行 "HIR 1" 是非法 C）
    if os.path.exists(w_hir):
        bad_trv = os.path.join(d, "neg_default_hir.trv")
        rm(bad_trv)
        r = run([cc, "-I", "cpp/c/port", rel(w_hir), rel(bad_trv)])
        check("N 默认模式喂 .hir 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad_trv), "rc=%r" % r.returncode)
    # 2) --hir 喂 .c 必须失败
    bad2 = os.path.join(d, "neg_hir_c.trv")
    rm(bad2)
    if os.path.exists(w_c0):
        r = run([cc, "--hir", rel(w_c0), rel(bad2)])
        check("N --hir 喂 .c 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad2), "rc=%r" % r.returncode)
    # 3) 楔子上的轻量畸形：未知 op / 版本号错 / BIN 结果 void（T0a 既有锚点）
    if os.path.exists(w_hir):
        badhir = os.path.join(d, "malformed.hir")
        bad3 = os.path.join(d, "neg_malformed.trv")
        open(badhir, "w").write("HIR 1\nFUNC main int 0 0 0\nNODE 0 FROBNICATE - int -1 0 -1 -1 -1\nENDFUNC\n")
        rm(bad3)
        r = run([cc, "--hir", rel(badhir), rel(bad3)])
        check("N 未知 op 的 .hir 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
        open(badhir, "w").write("HIR 9\nFUNC main int 0 0 0\nENDFUNC\n")
        rm(bad3)
        r = run([cc, "--hir", rel(badhir), rel(bad3)])
        check("N HIR 版本非 1 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
        vt = open(w_hir, encoding="utf-8", errors="replace").read()
        if "NODE 5 BIN DIV int" not in vt:
            check("N 类型违例锚点存在（NODE 5 BIN DIV int）", False)
        open(badhir, "w").write(vt.replace("NODE 5 BIN DIV int", "NODE 5 BIN DIV void"))
        rm(bad3)
        r = run([cc, "--hir", rel(badhir), rel(bad3)])
        check("N 类型违例 .hir（BIN 结果 void）被 hir_verify/加载层拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
        mtxt = vt.replace("NODE 5 BIN DIV int", "NODE 5 BIN ADD int")
        if mtxt == vt:
            check("M 楔子变异锚点存在", False)
        else:
            mhir = os.path.join(d, "mutant.hir")
            mtrv = os.path.join(d, "mutant.trv")
            open(mhir, "w").write(mtxt)
            rm(mtrv)
            r = run([cc, "--hir", rel(mhir), rel(mtrv)])
            changed = ((r.returncode != 0) or (not os.path.exists(mtrv))
                       or (open(mtrv, "rb").read() != open(trv1_of["test48_div_zero"], "rb").read()))
            check("M 楔子变异红：.hir 的 BIN DIV→ADD 后产物不同或编译失败（测试非自比）", changed,
                  "rc=%r" % r.returncode)

    # ---- 变异红（模块级）：改真实模块文本，产物必须不同或编译失败 ----
    def m_const(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CONST " in l, "CONST")
        p = ls[i].split()
        p[6] = str(int(p[6]) + 1)
        ls[i] = " ".join(p)
        return ls
    mut_red("常量 +1", "test51_operator_more", m_const)

    def m_call_swap(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CALL " in l and int(l.split()[11]) >= 2, "≥2 实参的 CALL")
        p = ls[i].split()
        p[-2], p[-1] = p[-1], p[-2]                      # 末两个实参互换
        ls[i] = " ".join(p)
        return ls
    mut_red("CALL 末两个实参互换", "test04_ref", m_call_swap)

    def m_icmp(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " ICMP " in l, "ICMP")
        p = ls[i].split()
        p[3] = "NE" if p[3] == "EQ" else "EQ"
        ls[i] = " ".join(p)
        return ls
    mut_red("ICMP 比较取反", "test51_operator_more", m_icmp)

    def m_store_sub(ls):
        # 靶子须是地址操作数为 LOCAL 的那种（指针局部 / 引用形参）：sub=1 才改变发射分支
        # （地址是 CALL/MEMBER 时发射器按节点种类已经走对，改 sub 不改代码——test04 的那条就不是靶子）
        def is_target(l):
            if not (l.startswith("NODE ") and " STORE 1 " in l):
                return False
            a = l.split()[7]
            return any(x.startswith("NODE %s LOCAL " % a) for x in ls)
        i = find_line(ls, is_target, "地址为 LOCAL 的解引用存储")
        ls[i] = ls[i].replace(" STORE 1 ", " STORE - ", 1)
        return ls
    mut_red("解引用存储改成普通存储（STORE sub 1→-，地址是指针局部）", "test05_refparam", m_store_sub)

    def m_seq_swap(ls):
        # 链根 SEQ(前面的链, 最后一条语句)：两端互换 = 最后一条语句挪到最前
        i = len(ls) - 1 - next(k for k, l in enumerate(reversed(ls)) if l.startswith("ROOT "))
        rid = ls[i].split()[1]
        j = find_line(ls, lambda l: l.startswith("NODE %s SEQ " % rid), "作为链根的 SEQ")
        p = ls[j].split()
        if p[7] == "-1" or p[8] == "-1":
            raise LookupError("链根 SEQ 有一端为空")
        p[7], p[8] = p[8], p[7]
        ls[j] = " ".join(p)
        return ls
    mut_red("语句链 SEQ 两端互换（最后一条语句挪到最前）", "test22_nested", m_seq_swap)

    def m_glob(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB ") and "_tiid " in l, "_tiid 的 GLOB")
        p = ls[i].split()
        p[5] = "01" + p[5][2:]
        ls[i] = " ".join(p)
        return ls
    mut_red("全局 _tiid 初值改一个字节", "test22_nested", m_glob)

    # ---- T0b-2 节点形态：装载器畸形负例 ----
    S69, S70, S71, S74, S58, S15 = ("test69_switch", "test70_char_literal", "test71_bool_literal",
                                    "test74_nonblock_body", "test58_ctor_dtor_log", "test15_new")

    def n_eval_sub(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " EVAL 2 " in l, "后置 ++ 的 EVAL sub=2")
        ls[i] = set_tok(ls[i], 3, 3)
        return ls
    cons_neg("坏的 EVAL sub（3 既不是前置也不是后置）", S74, n_eval_sub)

    def n_eval_step0(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " EVAL 2 " in l, "后置 ++ 的 EVAL")
        ls[i] = set_tok(ls[i], 5, 0)
        return ls
    cons_neg("坏的 EVAL 步长（后置 ++ 的 slot=0）", S74, n_eval_step0)

    def n_pre_slot0(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " EVAL 1 " in l, "前置 -- 的 EVAL")
        ls[i] = set_tok(ls[i], 5, 0)
        return ls
    cons_neg("坏的 EVAL 步长（前置 -- 的 slot=0）", "S:前置 --", n_pre_slot0)

    def n_eval_step2(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " EVAL 2 " in l, "后置 ++ 的 EVAL")
        ls[i] = set_tok(ls[i], 5, 2)
        return ls
    cons_neg("坏的 EVAL 步长（slot=2，不是 ±1）", S74, n_eval_step2)

    def n_if_nocond(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " IF " in l, "IF")
        ls[i] = set_tok(ls[i], 7, -1)
        return ls
    cons_neg("IF 没有条件节点", S74, n_if_nocond)

    def n_if_nothen(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " IF " in l, "IF")
        ls[i] = set_tok(ls[i], 8, -1)
        return ls
    cons_neg("IF 没有则分支", S74, n_if_nothen)

    def n_loop_nobody(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " LOOP " in l, "LOOP")
        ls[i] = set_tok(ls[i], 8, -1)
        return ls
    cons_neg("LOOP 没有循环体", S74, n_loop_nobody)

    def n_store_norhs(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " STORE " in l, "STORE")
        ls[i] = set_tok(ls[i], 8, -1)
        return ls
    cons_neg("STORE 没有右值", S69, n_store_norhs)

    def n_store_sub2(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " STORE - " in l, "普通 STORE")
        ls[i] = set_tok(ls[i], 3, 2)
        return ls
    cons_neg("坏的 STORE sub（2，只有 - 与 1 有定义）", S69, n_store_sub2)

    def n_break_child(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " BREAK " in l, "BREAK")
        ls[i] = set_tok(ls[i], 7, 0)
        return ls
    cons_neg("BREAK 带了子节点", S69, n_break_child)

    def n_loop_sub(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " LOOP WHILE " in l, "LOOP WHILE")
        ls[i] = set_tok(ls[i], 3, "FOREVER")
        return ls
    cons_neg("坏的 LOOP sub", S74, n_loop_sub)

    def n_case_nonconst(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CASE " in l, "CASE")
        k = find_line(ls, lambda l: l.startswith("NODE ") and " SWITCH " in l, "SWITCH")
        ls[i] = set_tok(ls[i], 7, ls[k].split()[7])
        return ls
    cons_neg("CASE 的常量位指向非常量节点", S69, n_case_nonconst)

    def n_default_a(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " DEFAULT " in l, "DEFAULT")
        k = find_line(ls, lambda l: l.startswith("NODE ") and " CASE " in l, "CASE")
        ls[i] = set_tok(ls[i], 7, ls[k].split()[7])
        return ls
    cons_neg("DEFAULT 带了常量", S69, n_default_a)

    def n_switch_noarms(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " SWITCH " in l, "SWITCH")
        ls[i] = set_tok(ls[i], 8, -1)
        return ls
    cons_neg("SWITCH 没有臂链", S69, n_switch_noarms)

    def n_conv_none(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CONV EXT " in l, "整数提升的 CONV EXT")
        ls[i] = ls[i].replace(" CONV EXT ", " CONV NONE ", 1)
        return ls
    cons_neg("CONV sub=NONE 但表示不同（hir_verify T5）", S70, n_conv_none)

    # ---- T0b-2 节点形态：变异红（改真实模块文本，产物必须不同或编译失败） ----
    def m_case_const(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CASE " in l, "CASE")
        j = find_line(ls, lambda l: l.startswith("NODE %s CONST " % ls[i].split()[7]), "CASE 的常量节点")
        ls[j] = set_tok(ls[j], 6, int(ls[j].split()[6]) + 1)
        return ls
    mut_red("CASE 常量 +1", S69, m_case_const)

    def m_switch_cond(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " SWITCH " in l, "SWITCH")
        k = find_line(ls, lambda l: l.startswith("NODE ") and " CASE " in l, "CASE")
        ls[i] = set_tok(ls[i], 7, ls[k].split()[7])     # 控制值换成第一个 case 常量（原控制值节点成为孤儿）
        return ls
    mut_red("SWITCH 控制值换成 case 常量", S69, m_switch_cond)

    def m_eval_sub(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " EVAL 2 " in l, "后置 ++ 的 EVAL sub=2")
        ls[i] = set_tok(ls[i], 3, 1)
        return ls
    mut_red("后置 ++ 改前置（EVAL sub 2→1）", S74, m_eval_sub)

    def m_pre_sub(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " EVAL 1 " in l, "前置 -- 的 EVAL sub=1")
        ls[i] = set_tok(ls[i], 3, 2)
        return ls
    mut_red("前置 -- 改后置（EVAL sub 1→2）", "S:前置 --", m_pre_sub)

    def m_eval_step(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " EVAL 2 " in l and l.split()[5] == "1",
                      "后置 ++ 的 EVAL（步长 +1）")
        ls[i] = set_tok(ls[i], 5, -1)
        return ls
    mut_red("++ 改 --（EVAL 步长 +1→-1）", S74, m_eval_step)

    def m_loop_kind(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " LOOP WHILE " in l, "LOOP WHILE")
        ls[i] = set_tok(ls[i], 3, "DO")
        return ls
    mut_red("先判条件的循环改成后判（LOOP sub WHILE→DO）", S74, m_loop_kind)

    def m_dtor_callee(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " SYM " in l and l.split()[10].endswith("_dtor"),
                      "析构调用的 SYM")
        ls[i] = set_tok(ls[i], 10, ls[i].split()[10][:-5] + "_ctor")
        return ls
    mut_red("析构调用的被调符号 _dtor→_ctor", S58, m_dtor_callee)

    def m_alloc_size(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CONST -1 " in l, "sizeof 常量（CONST sub=-1）")
        ls[i] = set_tok(ls[i], 6, int(ls[i].split()[6]) + 9)
        return ls
    mut_red("new 的 sizeof 常量 +9", S15, m_alloc_size, LIBS)

    # ---- 生产者越界：三组。mode 0 能降级（且降级 C 以默认路径编得成），mode 1 非零失败且不写 .c/.hir。
    #      后两组再用裁决器复核分组没放错：C 前端回退的必须报出回退函数，从严项必须全走 HIR（或 C 路径自己编不出）。
    oos_cpp = os.path.join(d, "oos.cpp")
    oos_c = os.path.join(d, "oos.c")
    oos_hir = os.path.join(d, "oos.hir")
    oos_trv = os.path.join(d, "oos.trv")
    for group, table in (("越界形态", OUT_OF_SCOPE), ("门禁（C 前端回退）", GATE_FALLBACK),
                         ("从严项", GATE_STRICTER)):
        for label, srctext in table:
            label = label.replace(" ★", "")
            open(oos_cpp, "w").write(srctext + "\n")
            rm(oos_c, oos_hir, oos_trv)
            r0 = run([tricpp, rel(oos_cpp), rel(oos_c)], env=env0)
            lowers = r0.returncode == 0 and os.path.exists(oos_c) and os.path.getsize(oos_c) > 0
            verdict = None
            if lowers:
                libs = link_libs_if_needed(oos_c, oos_trv)     # 降级 C 得是真编得成的程序
                rm(oos_trv)
                verdict = hirfn(cc, oos_c, libs if libs is not None else LIBS) + (libs is not None,)
            rm(oos_c, oos_hir)
            ra = run([tricpp, rel(oos_cpp), rel(oos_c)], env=env1)     # 输出名给 .c：也不许写
            rb = run([tricpp, rel(oos_cpp), rel(oos_hir)], env=env1)   # 输出名给 .hir：失败就不许留
            rejected = (ra.returncode != 0 and rb.returncode != 0
                        and not os.path.exists(oos_c) and not os.path.exists(oos_hir))
            if group == "门禁（C 前端回退）":
                grouped = verdict is not None and verdict[3] and verdict[2] and not verdict[0]
            elif group == "从严项":
                grouped = verdict is not None and verdict[3] and ((not verdict[2]) or verdict[0])
            else:
                grouped = True
            check("N %s「%s」：mode 0 可降级且编得成，mode 1 非零失败且不写 .c/.hir%s"
                  % (group, label, "，裁决器复核分组" if group != "越界形态" else ""),
                  lowers and rejected and grouped,
                  "lower=%r(rc=%d) ir=%d/%d left=%r 裁决器=%s"
                  % (lowers, r0.returncode, ra.returncode, rb.returncode,
                     os.path.exists(oos_c) or os.path.exists(oos_hir),
                     "降级 C 编不出" if (verdict is not None and not verdict[3]) else
                     ("回退函数=%s" % verdict[1] if verdict is not None else "未测")))

    # ---- 容量硬报错（定长表纪律）：dynamic_cast 可接受集（目标 ∪ 派生类）第 17 条——
    #      此前降级 C 的 __dc_N 注册静默丢掉第 17 条起（该派生类被误判为转换失败，产物照出）；
    #      现在两轨都硬报错：mode 0 = 降级期内部不变式违反（abort，非零，不留 .c），
    #      mode 1 = 越界拒收（rc=1，不留 .hir）。不许静默截断后继续出产物。 ----
    open(oos_cpp, "w").write(_dc_src(16))
    rm(oos_c, oos_hir, oos_trv)
    r0 = run([tricpp, rel(oos_cpp), rel(oos_c)], env=env0)
    m0_hard = r0.returncode != 0 and "ti 链超限" in (r0.stderr or "") and not os.path.exists(oos_c)
    rm(oos_c, oos_hir)
    rb = run([tricpp, rel(oos_cpp), rel(oos_hir)], env=env1)
    m1_hard = rb.returncode == 1 and not os.path.exists(oos_hir) and "可接受集超限" in (rb.stderr or "")
    check("N 容量硬报错：dynamic_cast 可接受集 17 条——mode 0 降级期硬报错不留 .c，mode 1 越界拒收不留 .hir",
          m0_hard and m1_hard,
          "mode0 rc=%r %s | mode1 rc=%r %s" % (r0.returncode, (r0.stderr or "")[-80:],
                                              rb.returncode, (rb.stderr or "")[-80:]))

    G.report(check)
    G.save()                          # 只在 TRV_GOLDEN_RECORD=1 时写文件

    # 私有编码唯一权威表约束锁（不计入历史 PASS 行数；见 tests/_hir_private_lock.py）
    from _hir_private_lock import problems as _hir_private_problems
    _hp = _hir_private_problems()
    if _hp:
        print("FAIL 私有编码唯一权威表约束锁：" + "; ".join(_hp))
        return 1

    passed = sum(rows)
    print("cpp_ir_dual lock (X1-T0b RFC-M4-02): RESULT PASS %d / FAIL %d" % (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
