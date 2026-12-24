#!/usr/bin/env python3
"""X1 准入门禁：判据枚举 + 负例（字节恒等契约纪律 · 机制②，2026-12-20）。

cpp/c/cpp_ir_gate.c 的每一条拒收理由都必须在这里登记，且登记成四类之一：
  NEG       有源码能触发：直出以该理由拒收（rc=1、不留产物），并配一条「最小改动就放行」的正例
            （两轨逐字节相同 + VM exit == 手算期望值 + 裁决器全走 HIR）。变异自证：把这一条从门禁
            源码里摘掉重编，负例必须不再以该理由拒收——证明它确实钉在这一条上，摘掉即漏放。
  SHADOW    形状存在，但更早的一道拒收先开口（parser / sema E0 / 生产者自己的越界拒收 / 另一条门禁
            理由）。运行时验证：同一份源码直出以「被谁遮蔽」里写的那条诊断拒收。
  DEAD      条款不可达：被同函数更早的一条排除，或被判据函数的构造排除。如实计数，钉住证据文本；
            证据一变就要重新归类。
  INTERNAL  结构守卫：只有畸形 AST 才会走到（缺操作数 / 缺注解 / 查不到帧槽）。没有源码能触发，
            不假装有——钉住守卫文本。
新增一条门禁理由而不登记 → 红；删掉理由不销登记 → 红。

已知缺陷登记（XFAIL 两类）：
  H1 已知漏放  门禁放行、两轨字节不同、直出与手算期望不符；
  H2 两轨同错  契约纪律归类 (a)「模式 0 自己错」——两轨逐字节相同但都与手算期望不符，双轨对拍失明。
任一条回到「放行且两轨相同且期望值对」= XPASS，必须转成正式正例（tests/cpp_ir_dual.py 的 SYNTH）。

用法：
  python3 tests/cpp_ir_gate_negative.py              全量 + 1 个变异体自证（约 3 s）
  python3 tests/cpp_ir_gate_negative.py --red        全部 NEG 理由逐条变异（每条约 3 s）
  python3 tests/cpp_ir_gate_negative.py --holes-red   注入一条假漏放，必须被 XPASS 抓出
"""
import argparse
import glob
import hashlib
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import _bootstrap
import _build_cache as bc

GATE_SRC = os.path.join(ROOT, "cpp", "c", "cpp_ir_gate.c")
EXPR_SRC = os.path.join(ROOT, "cpp", "c", "cpp_ir_expr.c")
SEMA_SRC = os.path.join(ROOT, "cpp", "c", "cpp_sema_expr2.c")
PREFIX = "C 前端对降级 C 回退旧路径——"
GATE_RE = re.compile(r"回退旧路径——(.*)）；未写任何产物\s*$")

V = "class V { public: int x; };\n"
CN = "class C { public: int n; };\n"

# ---------------------------------------------------------------- 正例池：name → (源码, 手算期望 exit)
# 每条至少被一条负例引用（孤儿正例即红）。期望值全部是手算；VM exit 是 8 位视图。
POS = {
    "addr_local": ("int main() { int x = 5; int* p = &x; return *p; }\n", 5),
    "arrow_member": (CN + "int main() { C c; C* p = &c; c.n = 5; return p->n; }\n", 5),
    "assign_deref": ("int main() { int x = 1; int* p = &x; (*p) = 5; return x; }\n", 5),
    "self_div": ("int main() { int x = 6; x /= 2; return x; }\n", 3),
    "self_add": ("int main() { int x = 1; x += 2; return x; }\n", 3),
    "add_lit": ("int main() { int x = 1; x = x + 7; return x; }\n", 8),
    "agg_ptr": (V + "int main() { V a; a.x = 7; V* p = &a; return p->x; }\n", 7),
    "cond_int": ("int main() { int x = 1; if (x) return 5; return 0; }\n", 5),
    "unary_minus": ("int main() { int x = 3; int y = -(x); return y + 8; }\n", 5),
    "dc_lvalue": ("class A { public: virtual int f() { return 1; } };\n"
                  "class B : public A { public: int f() { return 2; } };\n"
                  "int main() { A* a = new A(); B* r = dynamic_cast<B*>(a); return r == 0 ? 0 : r->f(); }\n", 0),
    "bin_add": ("int main() { return 6 + 3; }\n", 9),
    "ptr_eq": ("int main() { int x = 0; int* p = &x; int* q = &x; return p == q ? 3 : 1; }\n", 3),
    "ptr_eq0": ("int main() { int* p = 0; return p == 0 ? 3 : 1; }\n", 3),
    "ptr_step": ("int main() { int x = 0; int* p = &x; p += 1; p -= 1; return p == &x ? 3 : 1; }\n", 3),
    "logic": ("int main() { return (1 && 0) + (1 || 0); }\n", 1),
    "cval_local": ("int main() { int x = 1; int r = (x += 2); return r + x; }\n", 6),
    "new_arg": ("class D { public: D(int v) { m = v; } int m; };\nint use(int v) { return v; }\n"
                "int main() { return use(new D(4)); }\n", 18),
    "ref_param": ("void inc(int& r) { r = r + 1; }\nint main() { int x = 1; inc(x); return x; }\n", 2),
    "args8_ctor": ("class K { public: K(int a, int b, int c, int d, int e, int g, int h) "
                   "{ s = a + b + c + d + e + g + h; } int s; };\n"
                   "int main() { K k(1, 2, 3, 4, 5, 6, 7); return k.s; }\n", 28),
    "args8_free": ("int f(int a, int b, int c, int d, int e, int g, int h) "
                   "{ return a + b + c + d + e + g + h; }\n"
                   "int main() { return f(1, 2, 3, 4, 5, 6, 7); }\n", 28),
    "recv_chain": ("class C { public: C* self() { return this; } int n() { return 3; } };\n"
                   "int main() { C c; return c.self()->n(); }\n", 3),
    "memberwise": (V + "int main() { V a; V b; a.x = 3; b.x = a.x; return b.x; }\n", 3),
    "global_add": ("int g = 6;\nint main() { g += 1; return g; }\n", 7),
    "incdec_local": ("int main() { int x = 1; x++; return x; }\n", 2),
    "incdec_arrow": (CN + "int main() { C c; c.n = 1; C* p = &c; p->n++; return c.n; }\n", 2),
    "void_ret": ("void f() { return; }\nint main() { f(); return 6; }\n", 6),
}

# 用例 = (标签, 源码, 正例名)。第四项可省略：mode 0 对同一份源码的结局类别
#   "lower"（默认）能降级——负例必须是真的形状；"abort" 降级期内部不变式违反（信号退出）。
ARROW_BASE = CN + "int main() { C c; C* p = &c; c.n = 5; %s return %s; }\n"
DOT_DEREF = CN + "int main() { C c; c.n = 5; C* p = &c; %s return %s; }\n"
CV_MEMBER = (CN + "class D : public C { public: int f() { int r = (n += 2); return r; } };\n"
             "int main() { D d; d.n = 1; return d.f() + d.n; }\n")
CV_DOT = CN + "int main() { C c; c.n = 1; int r = (c.n += 2); return r + c.n; }\n"
CV_ARROW = CN + "int main() { C c; c.n = 1; C* p = &c; int r = (p->n += 2); return r + c.n; }\n"
CV_REF = (CN + "int f(C& c) { int r = (c.n += 2); return r; }\n"
          "int main() { C c; c.n = 1; return f(c) + c.n; }\n")
RECV = "class C { public: int n() { return 3; } };\n"

def _many_free(n):
    # 只声明不定义：定义会让生产者先在「形参数超限」失败（IR_MAXPARAMS=32），到不了调用门禁。
    ps = ", ".join("int a%d" % i for i in range(n))
    args = ", ".join(str(i + 1) for i in range(n))
    return 'extern "C" int f(%s);\nint main() { return f(%s); }\n' % (ps, args)


def _many_ctor(n):
    ps = ", ".join("int a%d" % i for i in range(n))
    args = ", ".join(str(i + 1) for i in range(n))
    return ("class K { public: K(%s); };\n"
            "int main() { K k(%s); return 0; }\n" % (ps, args))


# ---------------------------------------------------------------- NEG：reason → (备注, [用例])
NEG = {
    "&引用变量（&*p 的 rwcopy 形态，装载器不收）": ("ir_gate_addr", [
        ("引用变量取地址 &r", "int main() { int x = 5; int& r = x; int* p = &r; return *p; }\n", "addr_local")]),
    "&*p（rwcopy 形态，装载器不收）": ("ir_gate_addr；经实参传入时外层报「调用实参」", [
        ("声明初值 &(*p)", "int main() { int y = 5; int* p = &y; int* q = &(*p); return *q; }\n", "addr_local"),
        ("赋值右值 &(*p)", "int main() { int y = 5; int* p = &y; int* q = 0; q = &(*p); return *q; }\n",
         "addr_local")]),
    # W2.2-S9：原触发源 (p = p) 已随值位置普通赋值放行；改用「9 实参调用结果作箭头成员基址」
    # （内层 ir_gate_expr 先拒，外层成员基址条款给最终理由）。
    # W2.2-S10：9 实参本身已放行；保留「外层覆盖成成员基址表达式」的负例——第 9 个实参用门禁仍拒的 6 ^ 3。
    "成员基址表达式": ("ir_gate_addr / ir_gate_expr 的箭头成员基址 / g_assign_form", [
        ("取地址 &(getp(9 实参)->n)",
         "class C { public: int n; };\n"
         "C* getp(int a, int b, int c, int d, int e, int g, int h, int i, int j) { return 0; }\n"
         "int main() { C c; int* q = &(getp(1, 2, 3, 4, 5, 6, 7, 8, 6 ^ 3)->n); return *q; }\n", "arrow_member"),
        ("值读 getp(9 实参)->n",
         "class C { public: int n; };\n"
         "C* getp(int a, int b, int c, int d, int e, int g, int h, int i, int j) { return 0; }\n"
         "int main() { C c; return getp(1, 2, 3, 4, 5, 6, 7, 8, 6 ^ 3)->n; }\n", "arrow_member")]),
    "点号成员的基址不是局部对象": ("ir_gate_addr / ir_gate_expr / g_assign_form 三处", [
        ("值读 (*p).n", DOT_DEREF % ("", "(*p).n"), "arrow_member"),
        ("取地址 &(*p).n", DOT_DEREF % ("int* q = &(*p).n;", "*q"), "arrow_member"),
        ("赋值 (*p).n = 7", DOT_DEREF % ("(*p).n = 7;", "c.n"), "arrow_member")]),
    "局部变量的该复合赋值（只收 += -= *= /= %= <<= >>=）": ("g_self_update 的 op 面", [
        ("x &= 3", "int main() { int x = 6; x &= 3; return x; }\n", "self_div")]),
    "负的字面量节点": ("ir_gate_expr NK_NUM", [
        ("x = x + 0xFFFFFFFFFFFFFFFF", "int main() { int x = 1; x = x + 0xFFFFFFFFFFFFFFFF; return x; }\n",
         "add_lit")]),
    "按值使用的聚合体或非字标量": ("ir_gate_expr NK_ID", [
        ("if (a)", V + "int main() { V a; a.x = 1; if (a) return 1; return 0; }\n", "agg_ptr"),
        ("int n = a", V + "int main() { V a; a.x = 1; int n = a; return n; }\n", "agg_ptr")]),
    "解引用目标不是字标量": ("ir_gate_expr NK_UN *", [
        ("if (*p)", V + "int main() { V v; V* p = &v; if (*p) return 1; return 0; }\n", "agg_ptr")]),
    "该一元运算符": ("ir_gate_expr NK_UN（只收 & * - ! ~）", [
        ("一元 +x", "int main() { int x = 3; return +x; }\n", "unary_minus")]),
    "dynamic_cast 的源不是左值": ("从严项：降级 C 把右值源写两遍（DEF-DCAST-DOUBLE-EVAL-01）", [
        ("右值源（调用结果）", "class A { public: virtual int f() { return 1; } };\n"
         "class B : public A { public: int f() { return 2; } };\n"
         "A* get() { A* a = new B(); return a; }\n"
         "int main() { B* r = dynamic_cast<B*>(get()); return r == 0 ? 0 : r->f(); }\n", "dc_lvalue")]),
    "该二元运算符": ("ir_gate_expr NK_BIN（只收算术五种、比较六种、逻辑两种）", [
        ("6 ^ 3", "int main() { return 6 ^ 3; }\n", "bin_add")]),
    "该指针比较": ("两操作数皆指针，算符不是 == / !=", [
        ("p < q", "int main() { int x = 0; int* p = &x; int* q = &x; if (p < q) return 1; return 0; }\n",
         "ptr_eq")]),
    "指针比较": ("恰一侧指针且不满足「另一侧是 0 字面量的 == / !=」", [
        ("p < 0", "int main() { int x = 0; int* p = &x; if (p < 0) return 1; return 0; }\n", "ptr_eq0"),
        ("p == y（int 变量）", "int main() { int x = 0; int* p = &x; int y = 0; if (p == y) return 1; return 0; }\n",
         "ptr_eq0")]),
    "指针算术": ("两操作数皆指针的 +", [
        ("int d = p + q", "int main() { int x = 0; int* p = &x; int* q = &x; int d = p + q; return d; }\n",
         "ptr_step")]),
    "指针作逻辑运算的操作数（装载器 T2 要求整数）": ("ir_gate_expr NK_BIN && / ||", [
        ("p && q", "int main() { int x = 0; int* p = &x; int* q = 0; return (p && q) + (p || q); }\n",
         "logic")]),
    "值位置复合赋值的左值类型不是 int/char/指针": ("ir_gate_expr NK_ASSIGN 值位置", [
        ("(b += true)", "int main() { bool b = false; int r = (b += true); return r; }\n", "cval_local")]),
    "值位置复合赋值的左值不是局部/全局/解引用": (
        "成员左值四种写法——DEF-X1-GATE-CVALMEMBER-01 回归锚（此前成员名查不到帧槽被当成全局放行）", [
        ("(n += 2) 成员名", CV_MEMBER, "cval_local"),
        ("(c.n += 2) 点号", CV_DOT, "cval_local"),
        ("(p->n += 2) 箭头", CV_ARROW, "cval_local"),
        ("(c.n += 2) 引用形参", CV_REF, "cval_local")]),
    # 「解引用变量指针的值位置复合赋值（DEF-HIR-CVAL-DEREF-01）」已销：cc.c 发射器小批 ①（2026-12-20）
    # 根修后门禁撤条款，形态迁入 tests/cpp_ir_dual.py 的值位置复合赋值矩阵（合成正例 21 条）。
    "值位置的赋值、new 等表达式种类": ("ir_gate_expr NK_ASSIGN（plain 分支的缺边/坏左值）/ default 两处；"
                             "W2.2-S9 后 x = (y = 3) 已放行迁入 cpp_ir_dual 正例表", [
        ("裸 new 语句", "class D { public: int m; };\nint main() { new D(); return 0; }\n", "new_arg",
         "abort")]),
    "调用实参": ("ir_gate_args", [
        ("f(6 ^ 3)", "int f(int v) { return v; }\nint main() { return f(6 ^ 3); }\n", "bin_add")]),
    "取地址实参": ("ir_gate_args 的 BIND_ADDR", [
        ("inc(*p)（引用形参）", "void inc(int& r) { r = r + 1; }\n"
         "int main() { int x = 1; int* p = &x; inc(*p); return x; }\n", "ref_param")]),
    "实参多于 64 个（本批实参表上限）": ("ir_gate_call（函数 + this）/ ir_gate_call_shape（构造）两处；"
        "W2.2-S10 沿 IR_MAXARGS / 装载器把上限从 8 放宽到 64", [
        ("65 实参自由函数", _many_free(65), "args8_free"),
        ("64 实参构造（+ this）", _many_ctor(64), "args8_ctor")]),
    "接收者形态": ("ir_gate_call → g_recv", [
        ("getp()->n()（自由函数结果）", RECV + "C* getp() { C* p = new C(); return p; }\n"
         "int main() { return getp()->n(); }\n", "recv_chain"),
        ("(f ? p : p)->n()", RECV + "int main() { C c; C* p = &c; int f = 1; return (f ? p : p)->n(); }\n",
         "recv_chain"),
        ("((p = p))->n()", RECV + "int main() { C c; C* p = &c; return ((p = p))->n(); }\n", "recv_chain")]),
    # W3.3：聚合体赋值（同型局部右值）已放行；仍拒的是非本批右值（如聚合返回调用）。
    "聚合体赋值（H_S_COPY，本批不收）": ("g_assign_form", [
        ("b = make()（聚合赋值右值调用）",
         V + "V make() { V v; v.x = 3; return v; }\n"
             "int main() { V b; b = make(); return b.x; }\n", "memberwise")]),
    "全局变量的该复合赋值": ("g_assign_form LVK_GLOBAL", [
        ("g &= 3", "int g = 0;\nint main() { g = 6; g &= 3; return g; }\n", "global_add")]),
    # W2.2-S9：原触发源 (p = p) 已放行；改用 9 实参调用结果作解引用赋值基址。
    "解引用的指针表达式": ("g_assign_form LVK_DEREF 的基址", [
        ("*getp(9 实参) = 5",
         "int* getp(int a, int b, int c, int d, int e, int g, int h, int i, int j) { return 0; }\n"
         "int main() { *getp(1, 2, 3, 4, 5, 6, 7, 8, 6 ^ 3) = 5; return 0; }\n", "assign_deref")]),
    "++/-- 的左值是解引用": ("ir_gate_incdec", [
        ("(*p)++", "void bump(int* p) { (*p)++; }\nint main() { int x = 1; bump(&x); return x; }\n",
         "incdec_local")]),
    # W2.2-S26：原 _Bool 局部 ++ 负例已放行迁入 tests/cpp_ir_dual.py 合成正例表；本面
    # 类型条款（g_scalar = int/char/bool/指针）由 C++ sema 的算术型/指针判据遮蔽，归 DEAD。
    # W2.2-S9：原触发源 (p = p) 已放行；改用 9 实参调用结果作箭头成员基址的 ++。
    "++/-- 的成员基址表达式": ("ir_gate_incdec 的箭头基址", [
        ("getp(9 实参)->n++", CN + "C* getp(int a, int b, int c, int d, int e, int g, int h, int i, int j) { return 0; }\n"
         "int main() { C c; c.n = 1; getp(1, 2, 3, 4, 5, 6, 7, 8, 6 ^ 3)->n++; return c.n; }\n",
         "incdec_arrow")]),
    "非 void 函数的空 return": ("ir_gate_return", [
        ("int main() { return; }", "int main() { return; }\n", "void_ret")]),
    # 「聚合返回的调用直接 return」已销：cc.c 发射器小批 ②（2026-12-20）根修 DEF-HIR-RET-SRET-CALL-01
    # 后门禁撤条款，形态迁入 tests/cpp_ir_dual.py 的 sret 返回矩阵（合成正例 11 条）。
    "指针作条件（装载器 T9 要求整数标量）": ("ir_gate_cond", [
        ("if (p)", "int main() { int x = 0; int* p = &x; if (p) return 1; return 0; }\n", "cond_int")]),
    "x ± 的右操作数提到了 x": ("g_self_update 的 op 面", [
        ("x += x * 2", "int main() { int x = 1; x += x * 2; return x; }\n", "self_add")]),
    # W3.3：成员初始化/类类型成员构造已镜像；条件位按值使用聚合体成员仍拒（C 前端同）。
    "成员不是字标量": ("ir_gate_expr NK_MEMBER", [
        ("if (b.a)", "class A { public: int x; };\nclass B { public: A a; };\n"
         "int main() { B b; b.a.x = 2; if (b.a) return 1; return 0; }\n", "agg_ptr")]),
    "带初值的声明不是字标量": ("ir_gate_decl（const 类对象声明走 NK_VARDECL）", [
        ("const V b = a", V + "int main() { V a; a.x = 3; const V b = a; return b.x; }\n", "memberwise")]),
}

# ---------------------------------------------------------------- SHADOW：reason → (被谁遮蔽, mode 0 类别, 备注, [源码])
# 「被谁遮蔽」是直出 stderr 里必须出现的诊断片段；mode 0 类别 = 同一份源码降级路径的结局。
# X1-T2-b-1（2026-12-20）销三条：「继承成员路径」（门禁两处 + cpp_ir_expr.c 的生产者越界拒收）、
# 「上转型取地址」「多基接收者」——非虚多基已镜像，条款撤除、登记同销（放行形态的锁在
# tests/cpp_ir_dual.py 的 SYNTH「多基 *」与 MODULES test43）。
# X1-T2-b-2a（2026-12-20）：生产者侧的「多基继承（本批只收单基位 0）」（cpp_ir_emit.c ir_class）
# 随带虚多基镜像撤除（形态迁入 cpp_ir_dual 的 SYNTH 与 MODULES test44 / test53）。门禁文件
# cpp_ir_gate.c 本批无条款增删——新放行的虚调用 / typeid / dynamic_cast 形态都落在既有判据里，
# 放行而 C 前端回退的形态（嵌套虚根、调用结果作虚调用接收者）仍由生产者边界或既有条款拒收，
# 去向钉在 tests/cpp_mode0_golden.py 的 X1_REJECT。
SHADOW = {
    "对调用结果取地址": ("& 操作数须为左值", "reject", "sema E0（探过的形态：&(a = b)）", [
        V + "int main() { V a; V b; a.x = 1; b.x = 2; int* p = &(a = b); return *p; }\n"]),
    "对右值取地址": ("& 操作数须为左值", "reject", "sema E0", [
        "int main() { int x = 1; int* p = &(x + 1); return 0; }\n"]),
    "dynamic_cast 目标不是类指针": ("dynamic_cast 目标须为类指针", "reject", "sema E0", [
        "class A { public: virtual int f() { return 1; } };\n"
        "int main() { A* a = new A(); int* p = dynamic_cast<int*>(a); return p == 0 ? 0 : 1; }\n"]),
    "该强转的类型对": ("static_cast 子集外", "reject",
                       "sema E0：static_cast 只收 数值↔数值 / 指针↔指针（cpp_sema_call.c），ir_conv_kind 不会返回 NULL",
        ["int main() { int x = 3; int* p = static_cast<int*>(x); return p == 0 ? 0 : 1; }\n"]),
    "三目结果不是字标量": ("三目运算类型不匹配", "reject", "sema E0（限算术型 / 同型指针）", [
        "void g() { return; }\nint main() { int c = 1; int r = c ? g() : 1; return r; }\n"]),
    "字面量乘法不满足强度削减条件": ("负的字面量节点", "lower",
                                    "被另一条门禁理由遮蔽：词法层把 >64 位字面量回绕（DEF-CPP-INT-LIT-01），字面量节点不会 > INT64_MAX",
                                    ["int main() { int x = 3; return x * 0xFFFFFFFFFFFFFFFF; }\n"]),
    "常量超出带符号 64 位表示域（HirWord 文本 val）": ("负的字面量节点", "lower",
                                                      "同上（g_self_update / g_mul_literal_ok 两处）；回绕成负数时由「负的字面量节点」先拒",
                                                      ["int main() { int x = 1; x = x + 36472935749198713803; return x; }\n"]),
    "返回类型不是字标量、聚合体也不是 void": ("返回类型未定义", "reject", "sema E0（浮点类型名未定义）；数组返回类型 parser 不收", [
        "float f() { return 0; }\nint main() { return 0; }\n"]),
    "形参类型不是字标量也不是聚合体": ("形参类型未定义", "reject", "sema E0（浮点形参）；数组形参 parser 不收", [
        "int f(float x) { return 0; }\nint main() { return 0; }\n"]),
    "volatile 聚合体实参": ("期望 ;，得 'V'", "reject", "parser：volatile 局部对象两轨同拒", [
        V + "int f(V v) { return v.x; }\nint main() { volatile V v; return f(v); }\n"]),
    "volatile 值位置复合赋值左值": ("期望 ;，得 'int'", "reject", "parser：volatile 局部两轨同拒", [
        "int main() { volatile int v = 1; int r = (v += 1); return r; }\n"]),
    "++/-- 的左值不是可寻址存储": ("++/-- 操作数须为左值", "reject", "sema E0（三目表达式里的第二条理由字面量）", [
        "int main() { int x = 1; (x + 1)++; return x; }\n"]),
    "无初值声明的类型不是字标量也不是聚合体": ("期望 ;，得 '['", "reject", "parser：数组声明两轨同拒", [
        "int main() { int a[3]; return 0; }\n"]),
    "引用声明的槽不是字标量": ("未声明标识符", "reject", "sema E0：类类型的引用两轨同拒", [
        V + "int main() { V v; v.x = 3; V& r = v; return r.x; }\n"]),
    "赋值目标不是左值": ("赋值目标非左值且非引用", "reject", "sema E0", [
        "int main() { int x = 1; x + 1 = 2; return x; }\n"]),
    "空表达式语句": ("意外（primary）", "reject", "parser：空语句 `;` 两轨同拒；for 的三段皆空不过门禁", [
        "int main() { ; int x = 1; ; return x; }\n"]),
}

# ---------------------------------------------------------------- DEAD：reason → (守卫片段, 证据文件, 证据片段…, 说明)
IR_CONV_PTR_RULE = 'return (kf == TY_PTR ? ir_is_intkind(to) : ir_is_intkind(from)) ? "PTRINT" : NULL;'
DEAD = {
    "++/-- 的左值类型不是 int/char/指针/bool": (
        'G_REQ(g_scalar(lty), "++/-- 的左值类型不是 int/char/指针/bool");', SEMA_SRC,
        ('return t && (type_kind(t) == TY_INT || type_kind(t) == TY_CHAR || type_kind(t) == TY_BOOL);',
         'if (!is_num(ob) && type_kind(ob) != TY_PTR)',
         'sema_error("E0", "++/-- 操作数须为算术型/指针");'),
        "C++ sema_check_incdec 只放行算术型（int/char/bool）与指针，与 g_scalar 同集合；"
        "S26 放行 _Bool 后该条款不可达（负例 bool 局部的 ++ 已迁入正例表）"),
    "dynamic_cast 缺源": ('return o ? g_recv(f, o) : g_no("dynamic_cast 缺源");', GATE_SRC,
                          ('G_REQ(e->ty && e->a && g_kind(ir_decl_ty(e->ty)) == TY_PTR,',),
                          "同函数前一条已要求 e->a 非空"),
    "转到指针的该强转": ('G_REQ(!strcmp(ck, "PTRINT"), "转到指针的该强转");', EXPR_SRC,
                        (IR_CONV_PTR_RULE, 'if (kf == TY_PTR && kt == TY_PTR) {'),
                        "ir_conv_kind：涉及指针的类型对只出 NONE / PTRINT / NULL（NULL 已先拒）"),
    "转到指针的强转源不是整型": ('G_REQ(g_int_target(from), "转到指针的强转源不是整型");', EXPR_SRC,
                             (IR_CONV_PTR_RULE,),
                             "PTRINT 的定义就是对侧 intkind"),
    "PTRINT 强转的源不是指针": ('G_REQ(g_kind(from) == TY_PTR, "PTRINT 强转的源不是指针");', EXPR_SRC,
                          (IR_CONV_PTR_RULE,),
                          "目标是整型而 kind 是 PTRINT 时，源必是指针"),
    "强转目标不是整型": ('G_REQ(g_int_target(to), "强转目标不是整型");', EXPR_SRC,
                    ('if (!ir_is_intkind(from) || !ir_is_intkind(to)) {',),
                    "走到这里 kind 只能是 NONE / EXT / TRUNC / TRUTH，按构造目标都是 intkind"),
    "右值提到左值的赋值（只收 x = x ± …）": (
        'G_REQ(rhs->k == NK_BIN && (!strcmp(rhs->s, "+") || !strcmp(rhs->s, "-")),', GATE_SRC,
        ('g_mentions(f, rhs, store) && !g_self_update(f, rhs, store, NULL)',
         'return ir_gate_expr(f, rhs);',
         'if (!g_self_update(f, rhs, store, op)) {'),
        "g_self_update 的两个调用点：op == NULL 的那个把失败吞掉、改走一般表达式判据"
        "（DEF-HIR-STALE-01 ④ 镜像同步之后），op != NULL 的那个到不了这条理由；实测 x = x * 2 放行"),
}
# ---------------------------------------------------------------- INTERNAL：reason → (守卫片段, 说明)
# 守卫片段必须在条款所在位置（调用前 200 字符 + 调用本身）出现；守卫一改即红，逼着重新归类。
INTERNAL = {
    "取地址缺操作数": ("if (!o) {", "ir_gate_addr 的空操作数守卫；parser 不会造出缺操作数的 &"),
    "取地址的不是可寻址对象": ("lk == LVK_LOCAL || lk == LVK_GLOBAL || lk == LVK_MEM_ARROW",
                       "NK_ID 只会是 LVK_LOCAL / LVK_GLOBAL / LVK_DEREF / LVK_MEM_ARROW / LVK_BAD；"
                       "LVK_BAD = 登记了却没有帧槽的存储，生产者自己同样拒收"),
    "强转缺类型或操作数": ("G_REQ(e->ty && e->a,", "parser 保证强转节点带类型与操作数"),
    "typeid 缺接收者": ('return o ? g_recv(f, o) : g_no("typeid 缺接收者");',
                    "parser 不会造出没有操作数的 typeid"),
    "空表达式": ("if (!e) {", "ir_gate_expr 的空节点守卫"),
    "没有帧槽的局部存储": ("G_REQ(lk != LVK_BAD,", "同「取地址的不是可寻址对象」的 LVK_BAD"),
    "一元运算符缺注记": ("G_REQ(e->s,", "parser 不会造出没有算符的一元节点"),
    "不是调用": ("e && (e->k == NK_FREECALL || e->k == NK_METHODCALL)", "ir_gate_call 只被调用节点进入"),
    "赋值缺右值": ("G_REQ(rhs,", "两处（ir_gate_assign_member / ir_gate_assign_local）都是空右值守卫"),
    "赋值缺左值或右值": ("G_REQ(lhs && rhs,", "parser 不会造出缺边的赋值"),
}

# ---------------------------------------------------------------- 已知缺陷登记（XFAIL 两类）：(缺陷号, 标签, 源码, 手算期望 exit)
# H1 已知漏放：门禁放行、两轨字节不同。签名 = 直出放行 && 两轨字节不同 &&
#    降级 C 轨 exit == 手算期望 && 直出轨 exit != 期望。
# H2 两轨同错：契约纪律归类 (a)「模式 0 自己错」。签名 = 直出放行 && 两轨逐字节相同 &&
#    两轨 exit 都 != 手算期望——双轨对拍对它完全失明，只有手算期望值（oracle O1）抓得到。
# 任一条修好（两轨相同且 exit == 期望）= XPASS → 红：转成 cpp_ir_dual 的正式正例后从这里删除。
KNOWN_HOLES = [
    # DEF-X1-BASE-DTOR-01（基类析构不被调用）、DEF-X1-EMPTYBASE-LAYOUT-01（空基类占位尺寸）
    # 已于 2026-12-20 修复，回归锚在 tests/cpp_ir_dual.py 的 SYNTH。
]
KNOWN_BOTH_WRONG = [
    ("DEF-CPP-INT-LIT-01", ">64 位字面量被词法层按宿主 long long 回绕（10^20−1 → 7766279631452241919）",
     "int main() { int x = 99999999999999999999; return (x / 1000000000000000000) % 200; }\n", 99),
]
FAKE_HOLE = ("FAKE-HOLE（自证用）", "把一个正确程序登记成漏放——必须被 XPASS 抓出",
             "int main() { return 7; }\n", 7)
FAKE_BOTH_WRONG = ("FAKE-BOTH-WRONG（自证用）", "把一个正确程序登记成两轨同错——必须被 XPASS 抓出",
                   "int main() { return 9; }\n", 9)

# ---------------------------------------------------------------- 门禁源码枚举
def _calls(src):
    """每个 g_no( / G_REQ( 调用：(起点, 终点, 调用文本)，括号配平、跳过字符串字面量。"""
    for m in re.finditer(r"\b(g_no|G_REQ)\s*\(", src):
        depth, j = 0, m.end() - 1
        while j < len(src):
            c = src[j]
            if c == '"':
                j = src.index('"', j + 1) + 1
                continue
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        yield m.start(), j + 1, src[m.start():j + 1]


def _why_arg(text):
    """调用的 why 实参文本：第一个顶层逗号之后的部分（G_REQ(cond, why)）；g_no(why) 取整个实参。"""
    depth, j = 0, text.index("(")
    while j < len(text):
        c = text[j]
        if c == '"':
            j = text.index('"', j + 1) + 1
            continue
        if c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 1 and c == ")":
                break
            depth -= 1
        elif c == "," and depth == 1 and text.startswith("G_REQ", 0):
            return text[j + 1:]
        j += 1
    return text[text.index("(") + 1:j]


def gate_sites(src):
    """reason → [(行号, 调用前 200 字符 + 调用文本)]。一条理由多处登记就多条。
    理由 = why 实参里的字符串字面量（三目写法的条款两条理由都收）；条件里的 "+"/"==" 不是理由。"""
    out = {}
    for s, e, text in _calls(src):
        for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', _why_arg(text)):
            out.setdefault(lit, []).append((src.count("\n", 0, s) + 1, src[max(0, s - 200):e + 4]))
    return out


def mutated_gate(src, reason):
    """把含这条理由的 g_no / G_REQ 调用全部摘掉：g_no → 1，G_REQ → ((void)0)。返回 (新源码, 摘掉条数)。"""
    out, last, n = [], 0, 0
    for s, e, text in _calls(src):
        if '"%s"' % reason in text:
            out.append(src[last:s])
            out.append("1" if text.startswith("g_no(") else "((void)0)")
            last, n = e, n + 1
    out.append(src[last:])
    return "".join(out), n


# ---------------------------------------------------------------- 工具链与两轨
def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace",
                          timeout=timeout, env=env)


def rm(*ps):
    for p in ps:
        if os.path.exists(p):
            os.remove(p)


class Tools:
    def __init__(self):
        self.tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or bc.build_cport()
        self.cc = os.environ.get("TRV_CPP_IR_CC") or bc.build_host_cc()
        self.d = _bootstrap.run_dir()
        os.makedirs(self.d, exist_ok=True)
        self.vm = os.path.join(ROOT, "vm", "bin", "trirv_vm")
        self.libs = []
        for name, src, extra in (("libc", ["cc/libc.c"], []), ("musl", ["cc/musl.c"], []),
                                 ("rt", ["cpp/c/port/port_rt.c"], ["-I", "cpp/c/port"])):
            out = os.path.join(self.d, "x1lib_" + name + ".trvo")
            if not os.path.exists(out):
                r = run([self.cc] + src + [os.path.relpath(out, ROOT)] + extra)
                if r.returncode != 0 or not os.path.exists(out):
                    raise RuntimeError("运行库 %s 编不出来：%s" % (name, (r.stderr or "")[-200:]))
            self.libs += ["-l", os.path.relpath(out, ROOT)]
        env0 = dict(os.environ)
        env0["TRV_CPP_IR"] = "0"
        self.env0 = env0
        self.env1 = dict(os.environ, TRV_CPP_IR="1")
        self._mut = {}

    def rel(self, p):
        return os.path.relpath(p, ROOT)

    def vm_exit(self, trv):
        v = run([self.vm, self.rel(trv)])
        m = re.search(r"exit=(\d+)", v.stderr)
        return int(m.group(1)) & 0xFF if m else None

    def verdict(self, r, hir):
        """直出的一次运行 → (reason 或 None, 结局)。结局：ADMITTED / GATE / REJ / DIAG。"""
        err = r.stderr or ""
        if r.returncode == 0 and os.path.exists(hir):
            return None, "ADMITTED"
        last = (err.strip().split("\n") or [""])[-1]
        m = GATE_RE.search(last)
        if m:
            return m.group(1), "GATE"
        return last, "REJ" if r.returncode == 1 else "DIAG"

    def lower(self, name, src):
        """mode 0：降级 C → .trv → VM exit。返回 (tricpp rc, stderr, exit)。两轨统一链同一组库。"""
        c0, t0 = os.path.join(self.d, name + "_0.c"), os.path.join(self.d, name + "_0.trv")
        rm(c0, t0)
        r = run([self.tricpp, self.rel(self._src(name, src)), self.rel(c0)], env=self.env0)
        if r.returncode != 0 or not os.path.exists(c0):
            return r.returncode, r.stderr or "", None
        k = run([self.cc, "-I", "cpp/c/port", self.rel(c0), self.rel(t0)] + self.libs)
        e = self.vm_exit(t0) if (k.returncode == 0 and os.path.exists(t0)) else None
        return 0, (r.stderr or "") + (k.stderr or ""), e

    def direct(self, name, src, tricpp=None, suffix=""):
        """mode 1：直出 .hir → --hir → .trv。返回 (tricpp rc, stderr, reason, 结局, .trv 路径或 None)。"""
        hir, t1 = os.path.join(self.d, name + suffix + "_1.hir"), os.path.join(self.d, name + suffix + "_1.trv")
        c1 = os.path.join(self.d, name + suffix + "_1.c")
        rm(hir, t1, c1)
        r = run([(tricpp or self.tricpp), self.rel(self._src(name, src)), self.rel(hir)], env=self.env1)
        reason, kind = self.verdict(r, hir)
        if os.path.exists(c1):
            kind = "WROTE_C"
        if kind == "ADMITTED":
            k = run([self.cc, "--hir", self.rel(hir), self.rel(t1)] + self.libs)
            if k.returncode != 0 or not os.path.exists(t1):
                rm(t1)
                return r.returncode, r.stderr + k.stderr, reason, "CONSUMER_FAIL", None
        else:
            rm(hir)
        return r.returncode, r.stderr or "", reason, kind, (t1 if os.path.exists(t1) else None)

    def _src(self, name, src):
        p = os.path.join(self.d, name + ".cpp")
        if not os.path.exists(p) or open(p, encoding="utf-8").read() != src:
            open(p, "w", encoding="utf-8").write(src)
        return p

    def arbiter(self, name):
        """裁决器：降级 C 以 TRV_HIR_EXPR=1 TRV_HIR_EXPR_STATS=1 编一遍，返回回退函数列表（None = 编不出）。"""
        c0 = os.path.join(self.d, name + "_0.c")
        out = os.path.join(self.d, name + ".arbiter.trv")
        rm(out)
        r = run([self.cc, "-I", "cpp/c/port", self.rel(c0), self.rel(out)] + self.libs,
                env=dict(os.environ, TRV_HIR_EXPR="1", TRV_HIR_EXPR_STATS="1"))
        rm(out)
        flags = re.findall(r"^HIRFN (\S+) ([01])$", r.stderr or "", re.M)
        if r.returncode != 0 or not flags:
            return None
        return [n for n, f in flags if f == "0"]

    def mutant(self, reason):
        """摘掉一条理由的重编 tricpp（内容寻址缓存在本进程草稿目录）。"""
        src = open(GATE_SRC, encoding="utf-8").read()
        text, n = mutated_gate(src, reason)
        key = hashlib.sha256((text + bc.HOSTCC).encode("utf-8")).hexdigest()[:16]
        out = os.path.join(self.d, "tricpp-mut-" + key)
        if out in self._mut:
            return self._mut[out], n
        if not os.path.exists(out):
            os.makedirs(os.path.dirname(out), exist_ok=True)
            msrc = os.path.join(self.d, "mut_%s_cpp_ir_gate.c" % key)
            open(msrc, "w", encoding="utf-8").write(text)
            cs = bc.CSRC
            others = [s for s in sorted(glob.glob(os.path.join(cs, "*.c")))
                      if os.path.basename(s) != "cpp_ir_gate.c"]
            shared = [os.path.join(ROOT, f) for f in bc.SHARED_SRCS if f.endswith(".c")]
            k = subprocess.run([bc.HOSTCC, "-std=gnu11", "-O2", "-I", cs, "-I", os.path.join(ROOT, "cc"),
                                "-o", out, msrc] + others + shared, capture_output=True, text=True, timeout=300)
            if k.returncode != 0:
                raise RuntimeError("变异体编不出（%s）：%s" % (reason, (k.stderr or "")[-300:]))
        self._mut[out] = out
        return out, n


# ---------------------------------------------------------------- 主流程
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--red", action="store_true", help="全部 NEG 理由逐条变异")
    ap.add_argument("--red-n", type=int, default=1, help="默认变异自证的条数（按源码顺序取前 N 条 NEG）")
    ap.add_argument("--red-reason", default=None, help="只变异理由含该子串的条目（可多次，逗号分隔）")
    ap.add_argument("--holes-red", action="store_true", help="注入一条假漏放，必须被 XPASS 抓出")
    args = ap.parse_args()

    rows, xfail = [], 0

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:300]) if not cond else ""))

    # ---- E 枚举：源码 ↔ 登记表双向不漏 ----
    sites = gate_sites(open(GATE_SRC, encoding="utf-8").read())
    registry = {}
    for kind, table in (("NEG", NEG), ("SHADOW", SHADOW), ("DEAD", DEAD), ("INTERNAL", INTERNAL)):
        for why in table:
            registry[why] = kind
    missing = sorted(set(sites) - set(registry))
    stale = sorted(set(registry) - set(sites))
    check("E 源码里的拒收理由全部登记（%d 条）" % len(sites), not missing, "未登记：%s" % missing)
    check("E 登记的理由都还在源码里（无陈旧登记）", not stale, "源码已无：%s" % stale)
    dup = [w for w in registry if sum(w in t for t in (NEG, SHADOW, DEAD, INTERNAL)) > 1]
    check("E 每条理由只归一类", not dup, dup)
    for why in sorted(registry, key=lambda w: sites.get(w, [(0,)])[0][0]):
        kind = registry[why]
        print("     %-8s %s%s" % (kind, why, ("  ×%d 例" % len(NEG[why][1])) if kind == "NEG" else ""))
    n_by = {k: sum(1 for v in registry.values() if v == k) for k in ("NEG", "SHADOW", "DEAD", "INTERNAL")}
    print("     分类计数：NEG %(NEG)d / SHADOW %(SHADOW)d / DEAD %(DEAD)d / INTERNAL %(INTERNAL)d" % n_by)

    try:
        T = Tools()
    except RuntimeError as ex:
        check("G tricpp / trirv_cc / 运行库就绪", False, ex)
        return finish(rows, xfail)
    check("G tricpp / trirv_cc / 运行库就绪", True)

    used = set(c[2] for _n, cases in NEG.values() for c in cases)
    check("P 正例池没有孤儿（%d 条，每条至少被一条负例引用）" % len(POS), used == set(POS),
          "孤儿：%s 未定义：%s" % (sorted(set(POS) - used), sorted(used - set(POS))))

    # ---- P 正例池 ----
    def two_track(name, src, expect):
        rc0, err0, e0 = T.lower(name, src)
        rc1, err1, reason, kind, t1 = T.direct(name, src)
        t0 = os.path.join(T.d, name + "_0.trv")
        same = (os.path.exists(t0) and t1 is not None
                and open(t0, "rb").read() == open(t1, "rb").read())
        return dict(rc0=rc0, e0=e0, rc1=rc1, e1=(T.vm_exit(t1) if t1 else None), same=same,
                    fb=T.arbiter(name) if kind == "ADMITTED" else None, reason=reason, kind=kind)

    for name, (src, expect) in POS.items():
        r = two_track("pos_" + name, src, expect)
        check("P 正例「%s」：两轨逐字节相同、VM exit == 手算期望（%d）、裁决器全走 HIR" % (name, expect),
              r["same"] and r["e0"] == expect and r["e1"] == expect and r["fb"] == [],
              "mode0 rc=%r exit=%r | mode1 rc=%r exit=%r 结局=%s 理由=%s 回退=%s"
              % (r["rc0"], r["e0"], r["rc1"], r["e1"], r["kind"], r["reason"], r["fb"]))

    # ---- N 负例：每条触发源码必须以**这一条**理由拒收 ----
    for why, (note, cases) in NEG.items():
        for label, src, pos, *rest in cases:
            m0 = rest[0] if rest else "lower"
            tag = "neg_%d" % len(rows)
            rc0, err0, e0 = T.lower(tag, src)
            if m0 == "lower":
                m0_ok = rc0 == 0
            else:                                   # abort：降级期内部不变式违反（信号退出）
                m0_ok = rc0 < 0 and "内部不变式违反" in err0
            rc1, err1, reason, kind, t1 = T.direct(tag, src)
            check("N「%s」— %s：mode 0 %s；直出 rc=1、不留产物、理由恰为该条" % (why, label, m0),
                  m0_ok and kind == "GATE" and rc1 == 1 and reason == why and t1 is None,
                  "mode0 rc=%r | 直出 rc=%r 结局=%s 理由=%r" % (rc0, rc1, kind, reason))

    # ---- S 遮蔽：形状存在，但更早的一道先开口 ----
    for why, (by, m0, note, srcs) in SHADOW.items():
        for i, src in enumerate(srcs):
            tag = "shd_%d" % len(rows)
            rc0, err0, e0 = T.lower(tag, src)
            m0_ok = (rc0 == 0) if m0 == "lower" else (rc0 != 0)
            rc1, err1, reason, kind, t1 = T.direct(tag, src)
            check("S「%s」被「%s」遮蔽（mode 0 %s）" % (why, by, m0),
                  m0_ok and rc1 != 0 and t1 is None and by in err1,
                  "mode0 rc=%r | 直出 rc=%r 结局=%s 末行=%r" % (rc0, rc1, kind, (err1.strip().split("\n") or [""])[-1:]))

    # ---- D 死条款 / I 结构守卫：证据与守卫文本钉住 ----
    expr_src = open(EXPR_SRC, encoding="utf-8").read() if os.path.exists(EXPR_SRC) else ""
    for why, (guard, efile, evids, note) in DEAD.items():
        here = any(guard in window for _ln, window in sites[why])
        efile_src = expr_src if efile == EXPR_SRC else open(efile, encoding="utf-8").read()
        evid_ok = all(e in efile_src for e in evids)
        check("D 死条款「%s」：条款与证据文本仍在（%s）" % (why, note), here and evid_ok,
              "条款片段在=%r 证据片段在=%r" % (here, evid_ok))
    for why, (guard, note) in INTERNAL.items():
        check("I 结构守卫「%s」：守卫文本仍在（%s）" % (why, note), any(guard in w for _ln, w in sites[why]))

    # ---- H 已知缺陷登记（XFAIL）：H1 漏放（两轨字节不同）/ H2 两轨同错 ----
    groups = (
        ("H1", [(d, l, sr, e, False) for d, l, sr, e in
                KNOWN_HOLES + ([FAKE_HOLE] if args.holes_red else [])]),
        ("H2", [(d, l, sr, e, True) for d, l, sr, e in
                KNOWN_BOTH_WRONG + ([FAKE_BOTH_WRONG] if args.holes_red else [])]),
    )
    for grp, entries in groups:
        for defect, label, src, expect, both_wrong in entries:
            name = "hole_%d" % len(rows)
            r = two_track(name, src, expect)
            fixed = r["kind"] == "ADMITTED" and r["same"] and r["e1"] == expect
            if both_wrong:
                open_sig = (r["kind"] == "ADMITTED" and r["same"] and r["e0"] == r["e1"] != expect)
                sig = "直出放行、两轨逐字节相同、exit %d ≠ 手算 %d" % (r["e0"], expect)
                fake = defect.startswith("FAKE-BOTH-WRONG")
            else:
                open_sig = (r["kind"] == "ADMITTED" and r["same"] is False
                            and r["e0"] == expect and r["e1"] != expect)
                sig = "直出放行、两轨字节不同、降级 C 轨 %d（== 手算）/ 直出轨 %d" % (r["e0"], r["e1"])
                fake = defect.startswith("FAKE-HOLE")
            if args.holes_red and fake:
                check("%s 自证：假条目被 XPASS 抓出" % grp, fixed)
                continue
            if open_sig:
                xfail += 1
                print("XFAIL %s %s「%s」：%s" % (grp, defect, label, sig))
            else:
                check("%s %s「%s」状态变了——%s" % (grp, defect, label,
                      "已修好（XPASS）：转成 cpp_ir_dual 正式正例后删除登记" if fixed else
                      "不再是登记时的签名（直出结局=%s 理由=%r e0=%r e1=%r same=%r），更新登记"
                      % (r["kind"], r["reason"], r["e0"], r["e1"], r["same"])), False)

    # ---- R 变异自证：摘掉一条条款，钉在它上面的负例必须不再以该理由拒收 ----
    order = [w for w in NEG if w in sites]
    order.sort(key=lambda w: sites[w][0][0])
    if args.red_reason:
        keys = args.red_reason.split(",")
        picked = [w for w in order if any(k in w for k in keys)]
    else:
        picked = order if args.red else order[:max(0, args.red_n)]
    for why in picked:
        try:
            mut, n = T.mutant(why)
        except RuntimeError as ex:
            check("R 变异「%s」：变异体编得出" % why, False, ex)
            continue
        outcomes = []
        for i, (label, src, pos, *rest) in enumerate(NEG[why][1]):
            rc1, err1, reason, kind, t1 = T.direct("negm_%d" % i, src, tricpp=mut, suffix="_m")
            if kind == "ADMITTED":
                how = "放行（漏放成立）"
            elif rc1 < 0:
                how = "崩溃（信号 %d）" % (-rc1)
            elif reason == why:
                how = "仍以该理由拒"
            else:
                how = "改以「%s」拒" % (reason if reason is not None else kind)
            outcomes.append((label, kind, how))
        pinned = all(not h.startswith("仍以") for _l, _k, h in outcomes)
        leaks = [l for l, k, _h in outcomes if k == "ADMITTED"]
        desc = "；".join("%s → %s" % (l, h) for l, _k, h in outcomes)
        check("R 变异「%s」：摘掉 %d 处条款后，%d 条负例都不再以该理由拒收（%s；其中放行 %d 条）"
              % (why, n, len(outcomes), desc, len(leaks)), pinned and n > 0)

    return finish(rows, xfail)


def finish(rows, xfail):
    passed = sum(rows)
    failed = len(rows) - passed
    print("cpp_ir_gate_negative: RESULT PASS %d / FAIL %d (XFAIL %d)" % (passed, failed, xfail))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
