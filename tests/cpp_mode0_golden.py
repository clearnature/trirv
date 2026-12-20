"""模式 0 多基红锁（X1-T2-b-0，2026-12-20）。

背景：模式 0（降级 C 文本路径）把「基子对象调整」建成单个直接基下标 + 不调偏移的 this_ 强转，而不是
基路径。语料的 test43 / 44 / 53 恰好只用能工作的形状，下面这些形态此前全是静默算错或编不出 / 误拒
（docs/arch/x1-t2b-recon.md §四）：
  DEF-MB-UPCAST-PTR-01       经指针值上转到位 i>0 基（初始化 / 赋值 / 实参 / return / static_cast /
                             dynamic_cast 上行 / new 结果 / 调用结果）不调偏移
  DEF-MB-INDIRECT-UPCAST-01  上转到间接基（D : C，C : A, B）不调偏移
  DEF-MB-MEMBER-OFFSET-01    派生类方法里读 / 写位 i>0 基的数据成员，落到首基同偏移处
  DEF-MB-THIS-CALL-01        派生类方法里经隐式 this 调位 i>0 基的方法：sema 误拒（查找只沿位 0 链）
  DEF-MB-PTR-PATH-01         基跳转落在指针型接收者上，发成点号 &(pd.__base1)，trirv_cc 编不出
  DEF-MB-DCAST-OWNER-01      位 i>0 基指针 dynamic_cast 下行，helper 原样返回源指针
  DEF-MB-ABSTRACT-01         位 i>0 基的非纯虚函数未被覆写，派生类被误判成抽象类；表结构发射硬崩
  DEF-MB-DERIVED-VTBL-01     派生自多基类的类不刷新嵌套位 i>0 子对象的虚表（typeid / dynamic_cast /
                             派生类覆写经 VB* 不可达）
  DEF-MB-SLICE-01            类值切片到位 i>0 基子对象：未实现，E0 止血（此前静默算错）
  DEF-MB-ISANCESTOR-01       l_is_ancestor 只沿位 0 链：dynamic_cast<T*> 的可接受集、catch (T&) 的匹配集
                             漏掉经位 i>0 基继承的派生类（合法转换判成失败 / 异常落到后面的臂）
  DEF-LOWER-STORE-SHADOW-01  降级的存储表只登记 RAII 对象：内层同名普通声明 / catch 形参被解析到外层 RAII 存储
                             （T k(5); { int k = 7; return k; } → return __raii_1_k；单继承、无异常，静默算错）
  DEF-EH-CM-DROP-01          catch 匹配 helper 的定长表超限静默丢条（定长表纪律；单继承即有）：匹配集 16 条满了再进
                             第 17 条被丢、该派生类的异常落到后面的臂；单个 try 的类引用臂 32 个满了第 33 个 helper
                             名不登记（降级 C 照写，链接期才报未定义）。两处都改前端硬报错，HARD_ERRORS 钉
  DEF-MB-STATIC-OWNER-01     sema 静态成员查找只沿位 0 链：非位 0 基的静态成员从派生类访问被误拒（单继承即正常的
                             无限定名 / 对象成员两种写法）；改按名字查找语义的全基递归，基类里多处同名 = E0 二义
  DEF-SEMA-QUALSTATIC-METHOD-01 成员函数里用限定名访问静态数据成员 VB::sb 一律 E0（本类自己的、单继承、无继承即有，与基的
                             位置无关）：成员语境那一支走不到限定静态分支；抽成函数两处共用
  DEF-MB-PROTECTED-BASE1-01  sema_guard_access 的 protected 可见性只沿位 0 链：派生类访问非位 0 基的 protected 成员
                             （数据 / 方法）被误拒；改全基遍历，无关类访问 protected / 派生类访问基的 private 仍拒
  DEF-SEMA-BASES-OVF-01      一个类的直接基 > 64：phase_b 的基类键表 bkeys[64] 无上界写入（第 65 个基越界写栈与
                             ClassInfo.bases[]，tricpp 崩溃、无诊断）；改前端硬报错，HARD_ERRORS 钉；恰满 64 正常
  DEF-SEMA-METHODSEEN-OVF-01  方法查找的已访问表 seen[64] 无上界自增：起点可达的类 ≥ 65 且遍历走满时越界写栈（ASan 坐实；
                             普通构建崩溃）；栈与已访问表改动态扩容，访问序不变
  DEF-SEMA-DERIVEDSTACK-01    sema_is_derived_from 的显式栈满时静默丢基：直接基第 60 位起 protected 可见性与 cast 类相关性
                             被误判「无关」；栈与已访问表改动态扩容
  DEF-PARSE-TMPLVARS-OVF-01   解析器的模板类型参数表 tvars[16] / dfls[16]：存入有守卫、计数照加，读者按计数读——第 17 个
                             类型参数起越界读栈、段错误；改入口硬报错，HARD_ERRORS 钉；恰满 16 正常

契约：每一例降级 C 必须被 trirv_cc 接受，且三面同值——
  ① VM exit == 手算期望（行尾注释是算式；入库前经宿主 clang++ 复核，手算错过的地方以宿主为准更正）；
  ② 外部 oracle：原始 C++ 交宿主 clang++ 编译运行 == 手算期望；
  ③ 降级 C 自身是对的 C：交宿主 clang（带 __tri_new / __tri_delete 桩）编译运行 == 手算期望。
外加 X1 去向钉（X1-T2-b-1 起分两集，见 X1_REJECT）：非虚多基、非嵌套与嵌套的带虚多基都已镜像——X1 必须放行；
放行的用例另有两项（T2-b-2b 起，用户 2026-12-20 裁决「不能只靠双轨字节恒等」）：X1′ = X1 的 .hir 用 --hir 编出来在 VM 上
跑、退出码 == 手算；X1″ = X1 的 .trv 与模式 0 的逐字节相同
（两轨逐字节相同由 tests/cpp_ir_dual.py 的 SYNTH 钉）；嵌套虚根（T2-b-2b）与 C 前端 HIR 路径自己回退的
形态——X1 必须仍拒收。止血例必须以指定理由 E0 拒收。

为什么另起一套而不加进 cpp/tests：cpp/tests 是 Python 冻结 oracle 对 tricpp 的差分语料
（tests/cpp_cport_e2e.py），Python oracle 带着同样的多基缺陷；tests/cpp_frontend_e2e.py 的 BEHAVIOR
表跑的也是 Python。这里的用例只测 tricpp 的模式 0。

管线：tricpp（TRV_CPP_IR 未设）→ 宿主构建的 trirv_cc → C VM。TRV_CPP_IR_TRICPP / TRV_CPP_IR_CC 可换
二进制（对基线二进制跑红用）。
"""
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import _bootstrap
from _build_cache import build_cport, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

# 每例 = (名字, 源码, 手算 exit)。行尾注释 = 算式。


def _cm_chain(n):
    """单继承链 T ← K0 ← … ← K{n-1}（全非多态）：catch (T&) 的匹配集 = T ∪ 派生类 = n + 2 条。"""
    s = "class T { public: int c; T(int v) : c(v) {} };\nclass K0 : public T { public: K0() : T(5) {} };\n"
    for i in range(1, n):
        s += "class K%d : public K%d {};\n" % (i, i - 1)
    return s


def _cm_arms(n):
    """单个 try 带 n 个类引用 catch 臂（互不相干的非多态类 C0..C{n-1}），抛最后一个：n - 1。"""
    s = "".join("class C%d { public: int c; C%d(int v) : c(v) {} };\n" % (i, i) for i in range(n))
    arms = " ".join("catch (C%d& a) { return %d; }" % (i, i) for i in range(n))
    return s + "int main() { C%d o(1); try { throw o; } %s catch (...) { return 99; } return 0; }\n" % (n - 1, arms)


def _wide(n, vb, body, main_body="return d.g();", first=""):
    """D 有 n 个直接基：填充类 A0..A{n-2}（成员 a_i，ctor 置 1；first 追加进 A0 的类体）+ VB（vb = VB 的类定义；
    最后一个基，下标 n-1）。body = D 的成员函数 g() 的函数体；main 已声明 `D d;`，main_body 是其后的语句（可用 d）。
    基类键表 bases[64] 的上界是 64——恰满 64 个基必须正常。"""
    fill = "".join("class A%d { public: int a%d; public: A%d() : a%d(1) {}%s };\n" % (i, i, i, i, first if i == 0 else "")
                   for i in range(n - 1))
    bases = ", ".join("public A%d" % i for i in range(n - 1))
    return (fill + vb + "class D : %s, public VB { public: int g() { %s } };\n"
            "int main() { D d; %s }\n" % (bases, body, main_body))


def _tf(n):
    """n 个类型参数的函数模板，按参数位推导；exit = 1 + 2 + … + n = n(n+1)/2。
    解析器的模板类型参数表 tvars[16] 上界是 16——恰满 16 必须正常。"""
    ps = ", ".join("typename T%d" % i for i in range(n))
    args = ", ".join("T%d a%d" % (i, i) for i in range(n))
    body = " + ".join("a%d" % i for i in range(n))
    call = "f(%s)" % ", ".join(str(i + 1) for i in range(n))
    return ("template<%s>\nint f(%s) {\n    return %s;\n}\nint main() {\n    int r;\n    r = %s;\n    return r;\n}\n"
            % (ps, args, body, call))


def _ct(n):
    """n 个类型参数的类模板（成员只用第一个参数）：exit 7。"""
    ps = ", ".join("typename T%d" % i for i in range(n))
    return ("template<%s>\nclass Box {\n    T0 v;\npublic:\n    Box(T0 x) : v(x) {}\n    T0 get() { return v; }\n};\n"
            "int main() {\n    Box<%s> b(7);\n    return b.get();\n}\n" % (ps, ", ".join("int" for i in range(n))))


# 嵌套虚根取值敏感例（n2s_*）的前缀：三层派生链，每一层一个数据成员（a=1 … g=6），虚函数读 this 相对的成员。
_N2S = (
    "class VA { public: int a; VA() : a(1) {} virtual int fa() { return a + 100; } };\n"
    "class VB { public: int b; VB() : b(2) {} virtual int fb() { return b + 200; } };\n"
    "class D : public VA, public VB { public: int d; D() : d(3) {} int fa() { return a + 1000; } int fb() { return b + 2000; } };\n"
    "class E : public D { public: int e; E() : e(4) {} int fb() { return d + 3000; } };\n"
    "class F : public E { public: int f; F() : f(5) {} int fb() { return e + 4000; } };\n"
    "class G : public F { public: int g; G() : g(6) {} int fa() { return f + 5000; } };\n"
)


CASES = [
    # ---- P：经指针值上转到位 i>0 基（DEF-MB-UPCAST-PTR-01）----
    ("mb_ptr_upcast",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; D* pd = &obj; B* pb = pd; return pb->b + pd->a; }\n",
     3),                                     # 2 + 1
    ("mb_ptr_upcast_assign",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; B* pb = &obj; D* pd = &obj; pb = pd; return pb->b * 10 + obj.d; }\n",
     23),                                    # 2*10 + 3
    ("mb_arg_upcast",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int use(B* p) { return p->b; }\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; D* pd = &obj; return use(pd) * 10 + obj.d; }\n",
     23),                                    # 2*10 + 3
    ("mb_return_upcast",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "B* getb(D* pd) { return pd; }\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; return getb(&obj)->b; }\n",
     2),
    ("mb_explicit_cast",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; D* pd = &obj; B* pb = static_cast<B*>(pd); return pb->b * 10 + obj.d; }\n",
     23),                                    # 2*10 + 3
    ("mb_dyncast_up",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D obj; D* pd = &obj; VB* pb = dynamic_cast<VB*>(pd); return pb->fb(); }\n",
     20),
    ("mb_upcast_new",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { VB* pb = new D(); return pb->fb(); }\n",
     20),
    ("mb_upcast_call_result",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "D* mk() { return new D(); }\n"
     "int main() { VB* pb = mk(); return pb->fb(); }\n",
     20),
    # ---- I：上转到间接基（DEF-MB-INDIRECT-UPCAST-01）----
    ("mb_indirect_base_addr",
     "class A { public: int a; };\nclass B { public: int b; };\nclass C : public A, public B { public: int c; };\n"
     "class D : public C { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.c = 3; obj.d = 4; B* pb = &obj; return pb->b * 10 + obj.d; }\n",
     24),                                    # 2*10 + 4
    ("mb_indirect_base_member",
     "class A { public: int a; };\nclass B { public: int b; };\nclass C : public A, public B { public: int c; };\n"
     "class D : public C { public: int sum() { return a + b + c; } };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.c = 3; return obj.sum(); }\n",
     6),                                     # 1 + 2 + 3
    ("mb_indirect_ptr_method",
     "class A { public: int a; };\nclass B { public: int b; int gb() { return b; } };\nclass C : public A, public B { public: int c; };\n"
     "class D : public C { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.c = 3; obj.d = 4; return obj.gb() * 10 + obj.d; }\n",
     24),                                    # 2*10 + 4
    ("mb_indirect_this_call",
     "class A { public: int a; };\nclass B { public: int b; int gb() { return b * 10; } };\nclass C : public A, public B { public: int c; };\n"
     "class D : public C { public: int sum() { return gb() + c; } };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.c = 3; return obj.sum(); }\n",
     23),                                    # 2*10 + 3
    ("mb_indirect_ptr_upcast",
     "class A { public: int a; };\nclass B { public: int b; };\nclass C : public A, public B { public: int c; };\n"
     "class D : public C { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.c = 3; obj.d = 4; C* pc = &obj; B* pb = pc; return pb->b * 10 + obj.d; }\n",
     24),                                    # 2*10 + 4
    # ---- M：派生类方法里读 / 写位 i>0 基的数据成员（DEF-MB-MEMBER-OFFSET-01）----
    ("mb_derived_method_uses_bases",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int sum() { return a + b; } };\n"
     "int main() { D obj; obj.a = 4; obj.b = 5; return obj.sum(); }\n",
     9),                                     # 4 + 5
    ("mb_this_member_base1_write",
     "class A { public: int a; };\nclass B { public: int b; };\n"
     "class D : public A, public B { public: int set() { b = 7; a = 1; return a + b; } };\n"
     "int main() { D obj; obj.a = 0; obj.b = 0; int r = obj.set(); return r * 10 + obj.b; }\n",
     87),                                    # (1+7)*10 + 7
    ("mb_this_member_compound",
     "class A { public: int a; };\nclass B { public: int b; };\n"
     "class D : public A, public B { public: int set() { b += 7; return b; } };\n"
     "int main() { D obj; obj.b = 2; int r = obj.set(); return r * 10 + obj.b; }\n",
     99),                                    # (2+7)*10 + 9
    # ---- C：派生类方法里经隐式 this 调位 i>0 基的方法（DEF-MB-THIS-CALL-01 / DEF-MB-PTR-PATH-01）----
    ("mb_this_call_base1",
     "class A { public: int a; int ga() { return a * 10; } };\nclass B { public: int b; int gb() { return b * 100; } };\n"
     "class D : public A, public B { public: int sum() { return ga() + gb(); } };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; return obj.sum(); }\n",
     210),                                   # 10 + 200
    ("mb_this_call_base0",
     "class A { public: int a; int ga() { return a * 10; } };\nclass B { public: int b; int gb() { return b * 100; } };\n"
     "class D : public A, public B { public: int sum() { return ga() + b; } };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; return obj.sum(); }\n",
     12),                                    # 10 + 2
    ("mb_this_call_base1_virtual",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int both() { return fa() + fb(); } };\n"
     "int main() { D obj; return obj.both(); }\n",
     12),                                    # 10 + 2
    # ---- V：虚调用接收者落在位 i>0 子对象 ----
    ("mb_virt_ptr_upcast_call",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D obj; D* pd = &obj; VB* pb = pd; return pb->fb(); }\n",
     20),
    ("mb_virt_this_call",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } int both() { return fa() + fb(); } };\n"
     "int main() { D obj; return obj.both(); }\n",
     30),                                    # 10 + 20
    ("mb_virt_obj_call",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D obj; return obj.fb() + obj.fa(); }\n",
     30),                                    # 20 + 10
    ("mb_virt_base_method_via_this",
     "class A { public: int a; int ga() { return a * 10; } };\nclass B { public: int b; int gb() { return b * 100; } };\n"
     "class D : public A, public B { public: int sum() { return ga() + gb(); } };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; return obj.sum(); }\n",
     210),                                   # 10 + 200
    ("mb_virt_dyncast_pos0",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { VA* pa = new D(); D* pd = dynamic_cast<D*>(pa); return pd == 0 ? 0 : pd->fb(); }\n",
     20),
    ("mb_virt_dyncast_base1",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int d; int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D obj; obj.d = 7; VB* pb = &obj; D* pd = dynamic_cast<D*>(pb); return pd == 0 ? 0 : pd->d; }\n",
     7),
    ("mb_ptr_method",
     "class A { public: int a; int ga() { return a; } };\nclass B { public: int b; int gb() { return b; } };\n"
     "class D : public A, public B { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; D* pd = &obj; return pd->gb() * 10 + pd->d; }\n",
     23),                                    # 2*10 + 3
    ("mb_virt_only_base1_virt",
     "class A { public: int a; };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public A, public VB { public: int fb() { return 20; } };\n"
     "int main() { D obj; VB* pb = &obj; return pb->fb(); }\n",
     20),
    # ---- G：对照（现绿；修后降级 C 须逐字节不变）----
    ("mb_member_via_base",
     "class A { public: int a; int ga() { return a; } };\nclass B { public: int b; int gb() { return b; } };\n"
     "class D : public A, public B { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; return obj.ga() * 100 + obj.gb() * 10 + obj.d; }\n",
     123),                                   # 100 + 20 + 3
    ("mb_ctor_chain",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: int d; D(int v) : A(v), B(v + 1), d(v + 2) {} };\n"
     "int main() { D obj(3); return obj.a * 4 + obj.b * 2 + obj.d; }\n",
     25),                                    # 3*4 + 4*2 + 5
    ("mb_dtor_chain",
     "int g = 0;\nclass A { public: ~A() { g = g * 10 + 1; } };\nclass B { public: ~B() { g = g * 10 + 2; } };\n"
     "class D : public A, public B { public: ~D() { g = g * 10 + 3; } };\n"
     "int main() { { D obj; } return g; }\n",
     65),                                    # g=3 → 32 → 321 → 321 & 0xFF
    ("mb_new_delete",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int main() { D* p = new D(); p->a = 1; p->b = 2; p->d = 3; int r = p->a + p->b + p->d; delete p; return r; }\n",
     6),
    ("mb_three_bases",
     "class A { public: int a; };\nclass B { public: int b; };\nclass C { public: int c; };\n"
     "class D : public A, public B, public C { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.c = 3; obj.d = 4; return obj.a * 100 + obj.b * 30 + obj.c * 6 + obj.d; }\n",
     182),                                   # 100 + 60 + 18 + 4
    ("mb_ptr_member",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; D* pd = &obj; return pd->b + pd->d; }\n",
     5),                                     # 2 + 3
    ("mb_virt_typeid",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { VA* pa = new D(); VB* pb = dynamic_cast<D*>(pa); return (typeid(*pa) == typeid(D)) ? 1 : 0; }\n",
     1),
    # ---- N：边界探针里转绿的形态 + 嵌套虚表（DEF-MB-DERIVED-VTBL-01）----
    ("mb_ctor_arg_upcast_addr",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "class X { public: B* q; X(B* p) : q(p) {} };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; X x(&obj); return x.q->b; }\n",
     2),
    ("mb_ctor_arg_upcast_ptr",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "class X { public: B* q; X(D* p) : q(p) {} };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; D* pd = &obj; X x(pd); return x.q->b; }\n",
     2),
    ("mb_ref_addr_upcast",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int f(D& d) { B* pb = &d; return pb->b; }\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; return f(obj); }\n",
     2),
    ("mb_cmp_upcast",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; B* pb = &obj; D* pd = &obj; return (pd == pb) ? 1 : 0; }\n",
     1),
    ("mb_dcast_nonleaf_from_base1",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int d; int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int fa() { return 30; } };\n"
     "int main() { E e; e.d = 9; VB* pb = &e; D* pd = dynamic_cast<D*>(pb); return pd == 0 ? 0 : pd->d; }\n",
     9),
    ("mb_dcast_desc_from_base1",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int d; int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int e; int fa() { return 30; } };\n"
     "int main() { E e; e.d = 9; e.e = 5; VB* pb = &e; E* pe = dynamic_cast<E*>(pb); return pe == 0 ? 0 : pe->e; }\n",
     5),
    ("mb_virt_ptr_member_recv",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class T { public: D* p; int f() { return p->fb(); } };\n"
     "int main() { D obj; T t; t.p = &obj; return t.f(); }\n",
     20),
    ("mb_virt_call_recv",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "D& get(D& d) { return d; }\n"
     "int main() { D obj; return get(obj).fb(); }\n",
     20),
    ("mb_virt_ref_recv",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int f(D& d) { return d.fb(); }\n"
     "int main() { D obj; return f(obj); }\n",
     20),
    ("mb_dcast_up_indirect",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int e; };\n"
     "int main() { E e; e.e = 1; E* pe = &e; VB* pb = dynamic_cast<VB*>(pe); return pb->fb(); }\n",
     20),
    ("mb_nested_this_call",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int both() { return fa() + fb(); } };\n"
     "int main() { E e; return e.both(); }\n",
     30),                                    # 10 + 20
    ("mb_nested_typeid",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int e; };\n"
     "int main() { E e; VB* pb = &e; return (typeid(*pb) == typeid(E)) ? 1 : 0; }\n",
     1),
    ("mb_nested_override_call",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int fb() { return 40; } };\n"
     "int main() { E e; VB* pb = &e; return pb->fb(); }\n",
     40),

    # ---- T2-b-0b（2026-12-20）：this / 对象左值用作基类指针 / 引用的位置 ----
    # T2-b-0 的注记点只认指针 / 引用源，而 this 的静态类型是对象类型（ctype_class）——sema_note_upcast
    # 对它直接返回。位置矩阵探针（探针先于实现）核出四面，两轨此前字节相同但都算错：
    #   DEF-MB-THIS-ARG-01        takeB(this)：实参原样传完整对象
    #   DEF-MB-THIS-RET-01        B* asB() { return this; }：降级 C 指针类型不兼容，编不出
    #   DEF-MB-MEMBERINIT-ARG-01  成员初始化清单 pb(this)：不调偏移
    #   DEF-MB-REFBIND-01         基类引用绑定派生类对象 / *p / *this、基类引用返回：读成位 0 基的成员
    ("mb_this_arg",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "int takeB(B* p) { return p->b; }\n"
     "class E : public A, public B { public: E() : A(10), B(20) {} int passThis() { return takeB(this); } };\n"
     "int main() { E e; return e.passThis(); }\n",
     20),          # b = 20（此前传完整对象，读到位 0 的 a = 10）
    ("mb_return_this",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class E : public A, public B { public: E() : A(10), B(20) {} B* asB() { return this; } };\n"
     "int main() { E e; return e.asB()->b; }\n",
     20),          # b = 20（此前降级 C `struct B *f(struct E *this_) { return this_; }` 编不出）
    ("mb_member_init_this",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class F : public A, public B { public: B* pb; A* pa; F() : A(1), B(2), pb(this), pa(this) {} };\n"
     "int main() { F f; return f.pb->b * 10 + f.pa->a; }\n",
     21),          # 2 * 10 + 1（此前 pb 指向完整对象：1 * 10 + 1 = 11）
    ("mb_ref_bind_obj",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "int useB(B& r) { return r.b; }\n"
     "int main() { D ob(3); return useB(ob); }\n",
     4),           # b = 3 + 1（此前绑到完整对象，读到 a = 3）
    ("mb_ref_bind_deref",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "int useB(B& r) { return r.b; }\n"
     "int main() { D ob(3); D* pd = &ob; return useB(*pd); }\n",
     4),           # b = 4
    ("mb_ref_bind_this",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "int useB(B& r) { return r.b; }\n"
     "class E : public A, public B { public: E() : A(10), B(20) {} int viaRef() { return useB(*this); } };\n"
     "int main() { E e; return e.viaRef(); }\n",
     20),          # b = 20
    ("mb_ref_return_this",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class E : public A, public B { public: E() : A(10), B(20) {} B& selfB() { return *this; } };\n"
     "int main() { E e; return e.selfB().b; }\n",
     20),          # b = 20
    ("mb_ctor_ref_params",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "class G { public: int s; G(B& b, A& a) : s(b.b * 10 + a.a) {} };\n"
     "int main() { D d(3); G g(d, d); return g.s; }\n",
     43),          # 4 * 10 + 3
    ("mb_new_ctor_this",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class E : public A, public B { public: B* pb; E() : A(7), B(8), pb(this) {} };\n"
     "int main() { E* pe = new E(); int r = pe->pb->b; delete pe; return r; }\n",
     8),           # b = 8

    # ---- X1 镜像期的位置矩阵探针核出的其余形态（模式 0 本来就对；X1 侧的错编 / 拒收见
    # docs/arch/x1-t2b-recon.md §六″）。手算在行尾；宿主两面复核 ----
    ("mb_new_decl_upcast",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "int main() { B* pb = new D(4); int r = pb->b; return r; }\n",
     5),           # 4 + 1
    ("mb_new_paren_member",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "int main() { int r = (new D(4))->b; return r; }\n",
     5),           # 4 + 1
    ("mb_dtor_base1_only",
     "int g = 0;\nclass A { public: int a; };\nclass B { public: ~B() { g = g * 10 + 2; } };\n"
     "class D : public A, public B { public: ~D() { g = g * 10 + 3; } };\n"
     "int main() { { D obj; } return g; }\n",
     32),          # (0 * 10 + 3) * 10 + 2：位 0 基无析构，只有位 1 基
    ("mb_dtor_three",
     "int g = 0;\nclass A { public: ~A() { g = g * 3 + 1; } };\nclass B { public: ~B() { g = g * 3 + 2; } };\n"
     "class C { public: ~C() { g = g * 3 + 3; } };\n"
     "class D : public A, public B, public C { public: ~D() { g = g * 3 + 4; } };\n"
     "int main() { { D obj; } return g; }\n",
     142),         # ((4 * 3 + 3) * 3 + 2) * 3 + 1 = 142：体 → C → B → A 逆序
    ("mb_three_levels",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class C : public A, public B { public: int c; C(int v) : A(v), B(v + 1), c(v + 2) {} };\n"
     "class E { public: int e; E(int v) : e(v) {} };\n"
     "class F : public C, public E { public: int f; F(int v) : C(v), E(v + 3), f(v + 4) {} };\n"
     "int main() { F ob(1); A* pa = &ob; B* pb = &ob; E* pe = &ob;"
     " return pa->a * 1000 + pb->b * 100 + pe->e * 10 + ob.f + ob.c; }\n",
     224),         # 1000 + 200 + 40 + 5 + 3 = 1248，exit 取低 8 位 = 224
    ("mb_cmp_in_if",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "int main() { D ob(3); B* pb = &ob; if (pb == &ob) return pb->b; return 0; }\n",
     4),           # pb == &ob 成立（&ob 上转到 B 子对象）→ b = 4；比较错则 0
    ("mb_ptr_param_addr",
     "class A { public: int a; A(int v) : a(v) {} };\nclass B { public: int b; B(int v) : b(v) {} };\n"
     "class D : public A, public B { public: D(int v) : A(v), B(v + 1) {} };\n"
     "int takeB(B* p) { return p->b; }\n"
     "int main() { D ob(3); return takeB(&ob); }\n",
     4),           # b = 4
    # DEF-LOWER-THISARROW-01：显式 `this->` 访问继承成员——cast 少一层括号，降级成 `(struct C *)this_->p`
    # （C 按 cast(this_->p) 解析，派生类没有该成员，编不出；单继承即有）。位 i>0 基此前已是单箭头形态。
    ("mb_this_arrow_member",
     "class A { public: int a; };\nclass B { public: int b; int gb() { return b * 10; } };\n"
     "class D : public A, public B { public: int d;\n"
     "    int f() { this->b = 5; this->d = 6; return this->b + this->d + this->gb(); } };\n"
     "int main() { D ob; return ob.f(); }\n",
     61),          # 5 + 6 + 50

    # ---- X1-T2-b-2a（2026-12-20）：带虚多基的位置矩阵补充形态（盘点 §六‴ 5 列的「要补」）。
    # 模式 0 本来就对（入库前逐例过宿主 clang++）；X1 镜像前整类以「多基继承」拒收。手算在行尾。 ----
    ("mv_thunk_param",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb(int x) { return x + 2; } };\n"
     "class D : public VA, public VB { public: int fb(int x) { return x * 10; } };\n"
     "int main() { D d; VB* pb = &d; return pb->fb(4); }\n",
     40),          # 4 * 10：thunk 带参（形参原样转发）
    ("mv_thunk_two_params",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb(int x, int y) { return x + y; } };\n"
     "class D : public VA, public VB { public: int fb(int x, int y) { return x * 100 + y; } };\n"
     "int main() { D d; VB* pb = &d; return pb->fb(1, 2); }\n",
     102),         # 1 * 100 + 2
    ("mv_thunk_void",
     "class VA { public: virtual int fa() { return 1; } };\nclass VS { public: int s; virtual void set(int x) { s = x; } };\n"
     "class D : public VA, public VS { public: void set(int x) { s = x * 2; } };\n"
     "int main() { D d; VS* ps = &d; ps->set(21); return d.s; }\n",
     42),          # 21 * 2：void 虚函数的 thunk 体是一条调用语句（没有 return）
    ("mv_no_override",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } };\n"
     "int main() { D d; VB* pb = &d; VA* pa = &d; return pa->fa() * 10 + pb->fb(); }\n",
     102),         # 10 * 10 + 2：派生类不覆写 fb → 附加表直填根的实现，不发 thunk
    ("mv_two_extra",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class VC { public: virtual int fc() { return 3; } };\n"
     "class D : public VA, public VB, public VC { public: int fb() { return 20; } int fc() { return 30; } };\n"
     "int main() { D d; VB* pb = &d; VC* pc = &d; VA* pa = &d; return pb->fb() + pc->fc() + pa->fa(); }\n",
     51),          # 20 + 30 + 1：三基两张附加表（D_vt1 / D_vt2），两个 thunk
    ("mv_typeid_object",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D d; return (typeid(d) == typeid(D)) ? 3 : 1; }\n",
     3),
    ("mv_typeid_deref",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D d; VB* pb = &d; return (typeid(*pb) == typeid(D)) ? 3 : 1; }\n",
     3),           # 经位 1 指针：读附加表的 __ti
    # 不入黄金：dynamic_cast 的空指针源（DEF-DCAST-NULLSRC-01，另案）——降级 C 是
    # `__dc_N(pb, ((struct R *)pb)->__vtbl->__ti)`，实参先对空指针解引用；VM 碰巧读出 3、宿主 C++ 是 3，
    # 但降级 C 在宿主上是未定义行为（第 ③ 面红）。单继承即有；修它要改 helper 的形状（动冻结的 Python oracle）。
    ("mv_dcast_from_derived_to_base1",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D d; VB* pb = dynamic_cast<VB*>(&d); return pb == 0 ? 0 : pb->fb(); }\n",
     20),          # 派生类指针 → 位 1 基指针：不走 helper，只是子对象地址
    ("mv_vroot_base0_nonvirtual",
     "class A { public: int a; };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public A, public VB { public: int fb() { return 20; } };\n"
     "int main() { D obj; VB* pb = &obj; return pb->fb(); }\n",
     20),          # 位 0 基是非虚类：槽全落在位 1 的附加表里——不是虚根（X1 的虚根判据据此收紧）
    # 嵌套派生（E : D，附加表挂点两跳）：模式 0 对；X1 拒收待 T2-b-2b（见 X1_REJECT）
    ("mv_this_call_not_overridden",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int sum() { return fa() + fb(); } };\n"
     "class E : public D { public: int fb() { return 20; } int fa() { return 10; } };\n"
     "int main() { E e; return e.sum(); }\n",
     30),          # 10 + 20：D 声明的 sum() 经 E 的两张表分派（主表 fa / 附加表 fb）
    ("mv_this_call_overridden",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int both() { return fa() + fb(); } };\n"
     "int main() { E e; return e.both(); }\n",
     30),          # 10 + 20
    ("mv_dcast_miss",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int e; E() : e(7) {} };\n"
     "int main() { D d; VA* pa = &d; VB* pb = &d; E* pe; D* pd;\n"
     "    pe = dynamic_cast<E*>(pa); pd = dynamic_cast<D*>(pb); return (pe == 0 ? 3 : 0) + (pd == 0 ? 0 : pd->fb()); }\n",
     23),          # 3 + 20：同一个 helper（目标 D ∪ 派生 E），一次未命中、一次经 owner 形命中
    ("mv_dcast_same_helper_two",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "class E : public D { public: int e; E() : e(7) {} };\n"
     "int main() { E e; VB* pb = &e; D* pd = dynamic_cast<D*>(pb); E* pe = dynamic_cast<E*>(pb);\n"
     "    return (pd == 0 ? 0 : pd->fb()) + (pe == 0 ? 0 : pe->e); }\n",
     27),          # 20 + 7：owner 形的两个分支——目标 D 不在偏移 0（子对象地址）、目标 E 在偏移 0
    # DEF-MB-ISANCESTOR-01：l_is_ancestor 只沿位 0 链——经位 i>0 基继承的类不算「目标的派生类」。
    # dynamic_cast<T*> 的可接受集（目标 ∪ 派生类）与 catch (T&) 的匹配集共用这个谓词，两处都漏：
    # 合法的下行转换被判成失败（0）、该类型的异常落到后面的臂。目标在位 0 链上的既有例子不受影响。
    # 这三例的 X1 去向仍是拒收：两例 dynamic_cast 的对象类带嵌套附加虚表（T2-b-2b），X1 不含异常处理。
    ("mv_dcast_indirect_base",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class C : public VB { public: int c; C(int v) : c(v) {} };\n"
     "class D : public VA, public C { public: D() : C(5) {} };\n"
     "class E : public D { };\n"
     "int main() { E e; VB* pb = &e; C* pc = dynamic_cast<C*>(pb); return pc == 0 ? 0 : pc->c; }\n",
     5),           # E 经 D（位 0）再经 C（位 1）继承 VB：目标 C 的派生类 E 在可接受集里 → 完整对象 → C 子对象 → c
    ("mv_dcast_indirect_three_hops",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class C : public VB { public: int c; C(int v) : c(v) {} };\n"
     "class D : public VA, public C { public: D() : C(5) {} };\n"
     "class E : public D { };\n"
     "class G : public E { };\n"
     "int main() { G g; VB* pb = &g; C* pc = dynamic_cast<C*>(pb); D* pd = dynamic_cast<D*>(pb);\n"
     "    return (pc == 0 ? 0 : pc->c) + (pd == 0 ? 0 : 1); }\n",
     6),           # 5 + 1：G → C 三跳（位 0、位 0、位 1）命中；G → D（位 0 链）本来就命中
    ("mv_catch_base1_ref",
     "class T { public: int c; T(int v) : c(v) {} };\nclass VA { public: int a; };\n"
     "class K : public VA, public T { public: K() : T(5) {} };\n"
     "int main() { K k; try { throw k; } catch (T& t) { return 7; } catch (...) { return 99; } return 0; }\n",
     7),           # T 非多态、在位 1：K 是 T 的派生类 → 首臂命中。臂里不读 t：经引用读成员要调到 T 子对象，
                   # 现在绑的是异常对象起点（读到 VA::a = 0）——DEF-EH-CATCH-OFFSET-01，另案
    ("mv_catch_pos0_ref_control",
     "class T { public: int c; T(int v) : c(v) {} };\nclass K : public T { public: K() : T(6) {} };\n"
     "int main() { K k; try { throw k; } catch (T& t) { return t.c; } catch (...) { return 99; } return 0; }\n",
     6),           # 对照：T 在位 0 链上（修复前就对）
    ("mv_catch_exact_ref_control",
     "class T { public: int c; T(int v) : c(v) {} };\nclass VA { public: int a; };\n"
     "class K : public VA, public T { public: K() : T(5) {} };\n"
     "int main() { K k; try { throw k; } catch (K& r) { return r.c; } catch (...) { return 99; } return 0; }\n",
     5),           # 对照：精确类型命中（修复前就对）
    # DEF-LOWER-STORE-SHADOW-01（单继承、无多基）：降级的「名字 → 存储名」表（store 链）只登记 RAII 对象
    # （`__raii_N_<name>`），普通声明和 catch 形参只登记 sema 作用域。内层声明与外层 RAII 对象同名时，
    # l_store_find 按源码名向外找到外层存储——内层声明不可见，文本指向外层对象：静默算错，或编不出。
    # X1 用同一张表：三种形态两轨字节相同、一起错。修复 = 每个声明在所在层登记 store。
    ("sh_scalar",
     "class T { public: int c; T(int v) : c(v) {} };\n"
     "int main() { T k(5); { int k = 7; return k; } }\n",
     7),
    ("sh_ptr",
     "class T { public: int c; T(int v) : c(v) {} };\nint g = 9;\n"
     "int main() { T k(5); { int* k = &g; return *k; } }\n",
     9),
    ("sh_ref",
     "class T { public: int c; T(int v) : c(v) {} };\nint g = 9;\n"
     "int main() { T k(5); { int& k = g; return k; } }\n",
     9),
    ("sh_for",
     "class T { public: int c; T(int v) : c(v) {} };\n"
     "int main() { T i(5); int s = 0; for (int i = 0; i < 3; i++) { s = s + i; } return s; }\n",
     3),           # 0 + 1 + 2
    ("sh_write_then_read",
     "class T { public: int c; T(int v) : c(v) {} };\n"
     "int main() { T k(5); { int k = 7; k = 9; } return k.c; }\n",
     5),           # 内层写入不碰外层对象
    ("sh_after_block",
     "class T { public: int c; T(int v) : c(v) {} };\nint g = 0;\n"
     "int main() { T k(5); { int k = 7; g = k; } return k.c + g; }\n",
     12),          # 块内 k 是 7；块外 k 又是外层对象（5）
    ("sh_in_method",
     "class T { public: int c; T(int v) : c(v) {} };\n"
     "class U { public: int g() { T k(5); { int k = 7; return k; } } };\n"
     "int main() { U u; return u.g(); }\n",
     7),
    ("sh_catch_ref",
     "class T { public: int c; T(int v) : c(v) {} };\n"
     "int main() { T k(5); try { throw T(9); } catch (T& k) { return k.c; } catch (...) { return 99; } return 0; }\n",
     9),           # catch 形参遮蔽外层 RAII 对象：此前发成 (&__raii_1_k)->c，编不出
    # DEF-EH-CM-DROP-01（定长表纪律）：catch 匹配 helper 的表定长 16 条，超限此前静默丢条——目标 ∪ 派生类到
    # 17 条时第 17 条被丢，抛该派生类的异常落到后面的臂（宿主 5 / VM 99）。单继承即有。这里钉「恰满 16 条」
    # 的正例；超限例在 HARD_ERRORS 里钉硬报错。
    ("mv_catch_chain_exact16",
     _cm_chain(15) +
     "int main() { K14 k; try { throw k; } catch (T& t) { return t.c; } catch (...) { return 99; } return 0; }\n",
     5),           # T ∪ K0..K14 = 16 条：抛 K14 命中首臂
    # 同族第二张定长表：单个 try 的类引用 catch 臂（cm_names[32]）。恰 32 个的正例；33 个的在 HARD_ERRORS。
    ("mv_catch_arms_exact32", _cm_arms(32), 31),
    # DEF-MB-STATIC-OWNER-01（sema 误拒；「只沿位 0 链」同族）：sema_find_static_owner 只走 ci->base，非位 0 基里声明的
    # 静态成员从派生类访问一律 E0（无限定名「未声明标识符」、对象成员「无成员」），宿主都给 7。两种写法各一例；
    # 两个基类各有一个同名静态成员 = 二义，E0（REJECTS）。限定写法 VB::sb 在成员函数里另有独立缺口
    # （DEF-SEMA-QUALSTATIC-METHOD-01：成员语境走不到限定静态分支），不在这组锁里。
    ("mb_static_base1_unqual",
     "class VA { public: static int sa; };\nclass VB { public: static int sb; };\n"
     "class D : public VA, public VB { public: int g() { return sb; } };\n"
     "int VA::sa = 1;\nint VB::sb = 7;\nint main() { D d; return d.g(); }\n",
     7),
    ("mb_static_base1_object",
     "class VA { public: static int sa; };\nclass VB { public: static int sb; };\n"
     "class D : public VA, public VB { };\n"
     "int VA::sa = 1;\nint VB::sb = 7;\nint main() { D d; return d.sb; }\n",
     7),
    # 派生类自己的同名静态成员隐藏基类的（单继承下修复前后都是 9）：锁住「本类声明优先」不被全基 DFS 破坏。
    ("mb_static_hides_base_control",
     "class VB { public: static int sb; };\nclass D : public VB { public: static int sb; };\n"
     "class E : public D { public: int g() { return sb; } };\n"
     "int VB::sb = 7;\nint D::sb = 9;\nint main() { E e; return e.g(); }\n",
     9),
    # 中间基类隐藏了更深的基类（M : VB 都有 s；D : M, N）：M::s 隐藏 VB::s，只算一处，不二义。宿主 9。
    ("mb_static_hidden_by_intermediate",
     "class VB { public: static int s; };\nclass M : public VB { public: static int s; };\nclass N { public: int n; };\n"
     "class D : public M, public N { public: int g() { return s; } };\n"
     "int VB::s = 7;\nint M::s = 9;\nint main() { D d; return d.g(); }\n",
     9),
    # DEF-SEMA-QUALSTATIC-METHOD-01（sema 误拒；单继承 / 无继承即有，与基的位置无关）：成员函数里用限定名访问静态
    # 数据成员 `VB::sb` 一律 E0「未声明标识符」——成员语境那一支在当类名解析失败处就返回，走不到限定静态分支。
    # 本类自己的 / 位 0 基 / 位 1 基各一例；自由函数与限定调用静态方法是修复前就对的对照。
    ("mq_own_method",
     "class VB2 { public: static int s2; int g() { return VB2::s2; } };\nint VB2::s2 = 8;\n"
     "int main() { VB2 b; return b.g(); }\n",
     8),
    ("mq_derived_base0",
     "class VB { public: static int sb; };\nint VB::sb = 7;\n"
     "class D : public VB { public: int g() { return VB::sb; } };\nint main() { D d; return d.g(); }\n",
     7),
    ("mq_derived_base1",
     "class VB { public: static int sb; };\nclass VA { public: static int sa; };\nint VB::sb = 7;\nint VA::sa = 1;\n"
     "class D : public VA, public VB { public: int g() { return VB::sb; } };\nint main() { D d; return d.g(); }\n",
     7),
    ("mq_free_control",
     "class VB { public: static int sb; };\nint VB::sb = 7;\nint main() { return VB::sb; }\n",
     7),
    ("mq_static_method_control",
     "class VB { public: static int gs() { return 7; } };\nclass VA { public: int a; };\n"
     "class D : public VA, public VB { public: int g() { return VB::gs(); } };\nint main() { D d; return d.g(); }\n",
     7),
    # DEF-MB-PROTECTED-BASE1-01（sema 误拒；「只沿位 0 链」同族）：sema_guard_access 的 protected 可见性只走 ci->base，
    # 派生类访问非位 0 基的 protected 成员一律 E0「访问控制：VB::b 是受保护成员」（数据与方法都是），宿主都给 7。
    # 位 0 对照；REJECTS 里钉「无关类访问 protected」「派生类访问基的 private」仍然拒。
    ("mb_protected_base1_data",
     "class VA { public: int a; };\nclass VB { protected: int b; public: VB() : b(7) {} };\n"
     "class D : public VA, public VB { public: int g() { return b; } };\nint main() { D d; return d.g(); }\n",
     7),
    ("mb_protected_base1_method",
     "class VA { public: int a; };\nclass VB { protected: int gb() { return 7; } };\n"
     "class D : public VA, public VB { public: int g() { return gb(); } };\nint main() { D d; return d.g(); }\n",
     7),
    ("mb_protected_base0_control",
     "class VB { protected: int b; public: VB() : b(7) {} };\n"
     "class D : public VB { public: int g() { return b; } };\nint main() { D d; return d.g(); }\n",
     7),
    # DEF-SEMA-BASES-OVF-01（定长表纪律；内存安全）：phase_b 的基类键表 bkeys[64] 此前无上界——65 个直接基越界写、
    # tricpp 直接崩溃无诊断。恰满 64 个基的「恰满」正例（成员在最后一个基上）；超限的进 HARD_ERRORS。
    ("mb_wide_exact64",
     _wide(64, "class VB { public: int b; public: VB() : b(7) {} };\n", "return b;"),
     7),
    # DEF-SEMA-METHODSEEN-OVF-01（定长表纪律；内存安全）：sema_find_method_owner 的已访问表 seen[64] 此前按 seen_n++ 无上界
    # 自增——起点可达的类 65 个（D + 64 个基）且遍历走满时越界写栈（ASan：stack-buffer-overflow WRITE；普通构建崩溃）。
    # 方法放在**第一个**基：显式栈后进先出，它最后被访问，遍历必须走满。
    ("mb_wide_method_first",
     _wide(64, "class VB { public: int b; };\n", "return gb();",
           first=" public: int gb() { return 7; }"),
     7),
    # DEF-SEMA-DERIVEDSTACK-01（定长表纪律：静默丢条）：sema_is_derived_from 的显式栈 stack[64] 满时（sp < 60 守卫）
    # 丢基——基按下标入栈，第 60 位及以后入不了栈，判「不是派生类」。三个读者各一例：protected 可见性、static_cast 与
    # dynamic_cast 的类相关性（cast 两例写在 main 里，以 this 为源的 cast 另有 #99）。VB 在第 60 位（61 个直接基）；
    # 对照 = 同形态 VB 在第 59 位（修复前后都给 7）。
    ("mb_wide_protected60",
     _wide(61, "class VB { protected: int b; public: VB() : b(7) {} };\n", "return b;"),
     7),
    ("mb_wide_protected59_control",
     _wide(60, "class VB { protected: int b; public: VB() : b(7) {} };\n", "return b;"),
     7),
    ("mb_wide_scast60",
     _wide(61, "class VB { public: int b; public: VB() : b(7) {} };\n", "return 0;",
           main_body="VB* q = static_cast<VB*>(&d); return q->b;"),
     7),
    ("mb_wide_scast59_control",
     _wide(60, "class VB { public: int b; public: VB() : b(7) {} };\n", "return 0;",
           main_body="VB* q = static_cast<VB*>(&d); return q->b;"),
     7),
    ("mb_wide_dcast60",
     _wide(61, "class VB { public: virtual int fb() { return 1; } public: int b; public: VB() : b(7) {} };\n",
           "return 0;", main_body="VB* q = dynamic_cast<VB*>(&d); return q == 0 ? 0 : q->b;"),
     7),
    ("mb_wide_dcast59_control",
     _wide(60, "class VB { public: virtual int fb() { return 1; } public: int b; public: VB() : b(7) {} };\n",
           "return 0;", main_body="VB* q = dynamic_cast<VB*>(&d); return q == 0 ? 0 : q->b;"),
     7),
    # DEF-PARSE-TMPLVARS-OVF-01（定长表纪律；内存安全）：解析器 p_templatedef 的模板类型参数表 tvars[16] / dfls[16]
    # 存入有守卫（ntvars < 16）但计数照加，读者按计数读 → 第 17 个类型参数起越界读栈、段错误（ASan：cpp_parser_tmpl.c:131）。
    # 「恰满 16」正例；17 个的进 HARD_ERRORS（函数模板 / 类模板各一）。
    ("tmpl_params_exact16", _tf(16), 136),
    ("tmpl_params_cls_exact16", _ct(16), 7),

    # ---- N：嵌套虚根（X1-T2-b-2b；盘点 docs/arch/x1-t2b-recon.md §六⁵）----
    # 模式 0 的语义这些形态早就是对的（宿主 / VM 相等）；卡住的是两处生成器发的混合链文本（C 前端 HIR 路径回退 →
    # X1 的结构前提不成立）。前四例是盘点里的形态；n2s_* 八例**取值敏感**——被调的虚函数读 this 相对的数据成员，
    # 每一层（VA.a=1 … G.g=6）各不相同：接收者 / thunk / owner 形的目标路径错一跳，数就变。
    # 用户 2026-12-20 裁决：2b 的红锁必须比之前更严——语料里嵌套虚多基 0 个，验收全靠这些用例，
    # 三面（模式 0 / X1 / VM）+ 宿主对拍，不能只靠双轨字节恒等。
    ("n2_vcall_three_hops",
     "class VA { public: virtual int fa() { return 1; } };\n"
     "class VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { };\n"
     "class E : public D { public: int fb() { return 20; } };\n"
     "class F : public E { public: int g() { return fa() * 100 + fb(); } };\n"
     "int main() { F f; return f.g(); }\n",
     120),
    ("n2_thunk_param_nested",
     "class VA { public: virtual int fa() { return 1; } };\n"
     "class VB { public: virtual int fb(int x) { return x + 2; } };\n"
     "class D : public VA, public VB { };\n"
     "class E : public D { public: int fb(int x) { return x * 20; } };\n"
     "int main() { E e; VB* pb = &e; return pb->fb(3); }\n",
     60),
    ("n2_typeid_this_nested",
     "class VA { public: virtual int fa() { return 1; } };\n"
     "class VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { };\n"
     "class E : public D { public: int isE() { return typeid(*this) == typeid(E) ? 3 : 1; } };\n"
     "int main() { E e; return e.isE(); }\n",
     3),
    ("n2_two_nested_tables",
     "class VA { public: virtual int fa() { return 1; } };\n"
     "class VB { public: virtual int fb() { return 2; } };\n"
     "class VC { public: virtual int fc() { return 3; } };\n"
     "class D : public VA, public VB { public: int fb() { return 20; } };\n"
     "class E : public D { public: int fc() { return 30; } };\n"
     "class F : public D, public VC { public: int fc() { return 300; } };\n"
     "int main() { E e; VB* pb = &e; F f; VB* qb = &f; VC* pc = &f; "
     "return pb->fb() + qb->fb() + pc->fc() + (dynamic_cast<D*>(qb) == 0 ? 0 : 1); }\n",
     85),
    # 经 D* 拿到「嵌套」的 VB 子对象（挂点路径 [0,1]）再虚调用：G 的嵌套附加表要写对；F::fb 读 E::e → 4004 % 100 + g(6)
    ("n2s_nested_subobj_vcall",
     _N2S +
     "int main() { G o; D* pd = &o; VB* pb = pd; return pb->fb() % 100 + o.g; }\n",
     10),
    # 位 1 的附加表经 thunk 回完整对象：F::fb 读的是 E 子对象的 e → 4 + f(5)
    ("n2s_thunk_reads_owner_member",
     _N2S +
     "int main() { F o; VB* pb = &o; return pb->fb() % 100 + o.f; }\n",
     9),
    # 成员函数里隐式 this 的虚调用：fa() 在位 0 链上三跳（G::fa 读 F::f）、fb() 在位 1（F::fb 读 E::e）→ 5 + 4 + 6
    ("n2s_this_calls_three_hops",
     _N2S +
     "class H : public G { public: int sum() { return fa() % 100 + fb() % 100 + g; } };\n"
     "int main() { H o; return o.sum(); }\n",
     15),
    # 三个子对象位置（主表 / 位 1 附加表 / 嵌套 [0,1]）的 typeid 都报最派生类 → 1 + 2 + 4
    ("n2s_typeid_three_positions",
     _N2S +
     "int main() { G o; D* pd = &o; VB* pb = pd; VA* pa = &o; VB* qb = &o; return (typeid(*pb) == typeid(G)) + (typeid(*pa) == typeid(G)) * 2 + (typeid(*qb) == typeid(G)) * 4; }\n",
     7),
    # dynamic_cast owner 形：目标 D / E 都在位 0（nt = 1），读目标子对象的成员 → d(3) + e(4) + f(5)
    ("n2s_dcast_owner_member",
     _N2S +
     "int main() { F o; VB* pb = &o; D* pd = dynamic_cast<D*>(pb); E* pe = dynamic_cast<E*>(pb); return (pd == 0 ? 0 : pd->d) + (pe == 0 ? 0 : pe->e) + o.f; }\n",
     12),
    # dynamic_cast owner 形的目标路径两跳（C 在 [0,1]，dc_result n ≥ 2）→ c(7) + d2(8) + e2(9)
    ("n2s_dcast_target_two_hops",
     "class VA { public: virtual int fa() { return 1; } };\n"
     "class VB { public: virtual int fb() { return 2; } };\n"
     "class C : public VB { public: int c; C() : c(7) {} };\n"
     "class D2 : public VA, public C { public: int d2; D2() : d2(8) {} };\n"
     "class E2 : public D2 { public: int e2; E2() : e2(9) {} };\n"
     "int main() { E2 o; VB* pb = &o; C* pc = dynamic_cast<C*>(pb); D2* pd = dynamic_cast<D2*>(pb); return (pc == 0 ? 0 : pc->c) + (pd == 0 ? 0 : pd->d2) + o.e2; }\n",
     24),
    # 两张附加表（嵌套 [0,1] 与位 1 [1]）各有覆写、都读 owner 成员 → 3 + 9 + 3 + 9
    ("n2s_two_tables_member_read",
     _N2S +
     "class VC { public: int c3; VC() : c3(7) {} virtual int fc() { return c3 + 300; } };\n"
     "class E3 : public D, public VC { public: int e3; E3() : e3(9) {} int fb() { return d + 3000; } int fc() { return e3 + 4000; } };\n"
     "int main() { E3 o; VB* pb = &o; VC* pc = &o; D* pd = &o; VB* qb = pd; return pb->fb() % 100 + pc->fc() % 100 + qb->fb() % 100 + o.e3; }\n",
     24),
    # thunk 转发实参 + 读 owner 成员（位 1 与嵌套 [0,1] 各调一次）→ (5×4+3) + (6×4+3) + e(4)
    ("n2s_thunk_param_member",
     "class VA { public: virtual int fa() { return 1; } };\n"
     "class VB { public: virtual int fb(int x) { return x + 2; } };\n"
     "class D : public VA, public VB { public: int d; D() : d(3) {} };\n"
     "class E : public D { public: int e; E() : e(4) {} int fb(int x) { return x * e + d; } };\n"
     "int main() { E o; VB* pb = &o; D* pd = &o; VB* qb = pd; return pb->fb(5) + qb->fb(6) + o.e; }\n",
     54),    # n2x_* 八例 = 新放行面的相邻形态（更深一层 / 别的到达路径），同样取值敏感。
    # 三跳的嵌套表（G 里经 E* 拿 VB 子对象，路径 [0,0,1]）→ F::fb 4004 % 100 + g(6)
    ("n2x_three_hop_table",
     _N2S +
     "int main() { G o; E* pe = &o; VB* pb = pe; return pb->fb() % 100 + o.g; }\n",
     10),
    # new 出来的对象 + 位 1 的虚调用 → 4 + g(6)
    ("n2x_new_object",
     _N2S +
     "int main() { G* o = new G; VB* pb = o; int r = pb->fb() % 100 + o->g; delete o; return r; }\n",
     10),
    # owner 形目标路径三跳（C 在 [0,0,1]）→ c(7) + f2(10)
    ("n2x_dcast_target_three_hops",
     "class VA { public: virtual int fa() { return 1; } };\n"
     "class VB { public: virtual int fb() { return 2; } };\n"
     "class C : public VB { public: int c; C() : c(7) {} };\n"
     "class D2 : public VA, public C { public: int d2; D2() : d2(8) {} };\n"
     "class E2 : public D2 { public: int e2; E2() : e2(9) {} };\n"
     "class F2 : public E2 { public: int f2; F2() : f2(10) {} };\n"
     "int main() { F2 o; VB* pb = &o; C* pc = dynamic_cast<C*>(pb); return (pc == 0 ? 0 : pc->c) + o.f2; }\n",
     17),
    # 双参 thunk + 读 owner 成员（位 1 与嵌套 [0,1] 各一次）→ (2×3×4+3) + (4×5×4+3) + f(5)
    ("n2x_thunk_two_params",
     "class VA { public: int a; VA() : a(1) {} virtual int fa() { return a + 100; } };\n"
     "class VB { public: int b; VB() : b(2) {} virtual int fb(int x, int y) { return x + y + b; } };\n"
     "class D : public VA, public VB { public: int d; D() : d(3) {} };\n"
     "class E : public D { public: int e; E() : e(4) {} int fb(int x, int y) { return x * y * e + d; } };\n"
     "class F : public E { public: int f; F() : f(5) {} };\n"
     "int main() { F o; VB* pb = &o; D* pd = &o; VB* qb = pd; return pb->fb(2, 3) % 100 + qb->fb(4, 5) % 100 + o.f; }\n",
     115),
    # 自由函数形参拿到位 1 指针再虚调用 → 4 + g(6)
    ("n2x_free_fn_param",
     _N2S +
     "int call(VB* p) { return p->fb() % 100; }\n"
     "int main() { G o; return call(&o) + o.g; }\n",
     10),
    # 成员函数里经 D* 拿嵌套子对象调用 + 隐式 this 的虚调用（G::fa 读 F::f）→ 4 + 5
    ("n2x_member_via_nested",
     _N2S +
     "class H : public G { public: int viaD() { D* pd = this; VB* pb = pd; return pb->fb() % 100 + fa() % 100; } };\n"
     "int main() { H o; return o.viaD(); }\n",
     9),
    # 成员函数里的 typeid：嵌套子对象与 *this 都报最派生类 → 1 + 2
    ("n2x_typeid_member_nested",
     _N2S +
     "class H : public G { public: int t() { D* pd = this; VB* pb = pd; return (typeid(*pb) == typeid(H)) + (typeid(*this) == typeid(H)) * 2; } };\n"
     "int main() { H o; return o.t(); }\n",
     3),
    # 两层派生各覆写两个根的槽：位 1 表、位 2 表、嵌套 [0,1] 表、主表都指最派生实现 → 9 + 11 + 9 + 3 + 11
    ("n2x_two_levels_two_roots",
     _N2S +
     "class VC { public: int c3; VC() : c3(7) {} virtual int fc() { return c3 + 300; } };\n"
     "class E3 : public D, public VC { public: int e3; E3() : e3(9) {} };\n"
     "class F3 : public E3 { public: int f3; F3() : f3(11) {} int fb() { return e3 + 3000; } int fc() { return f3 + 4000; } int fa() { return d + 5000; } };\n"
     "int main() { F3 o; VB* pb = &o; VC* pc = &o; D* pd = &o; VB* qb = pd; VA* pa = &o; return pb->fb() % 100 + pc->fc() % 100 + qb->fb() % 100 + pa->fa() % 100 + o.f3; }\n",
     43),

]

# X1 去向（X1-T2-b-1）：名字 → 必须仍拒收的原因。不在此表的用例 X1 必须放行。
X1_REJECT = {}
# X1-T2-b-2a：非嵌套的带虚多基已镜像（附加虚表 / thunk / ctor 附加表块 / __dc_N owner 形 / 虚调用
# 接收者调到虚根子对象）。嵌套虚根（附加表挂点两跳，E : D、D : VA, VB）仍拒：模式 0 的附加表接收者
# T2-b-2b 换形态后放行。DEF-MB-ISANCESTOR-01 的两例 dynamic_cast：对象类 E / G 带嵌套附加虚表，且修复后
# helper 的 owner 形多出「完整对象 → 目标子对象」的两跳以上路径（同为 2b 形态）。
# X1-T2-b-2b：嵌套虚根（附加表挂点两跳，E : D、D : VA, VB）已镜像——原先拒收的 12 例（6 个 mb_* 嵌套 + 4 个 mv_* 嵌套 +
# ISANCESTOR 的两例 dynamic_cast）翻为放行：模式 0 的两处混合链生成器（ctor 附加表接收者、__dc_N owner 形的目标路径）
# 换成单箭头形态，C 前端 HIR 路径对降级 C 不再回退。
# 抛对象的例子：X1 不含异常处理——带 try 的 TU 整体拒收（DEF-MB-ISANCESTOR-01 的 catch 面、
# DEF-LOWER-STORE-SHADOW-01 的 catch 形参面、DEF-EH-CM-DROP-01 只钉模式 0）；③ 面不可运行（见下）。
EH_CASES = ("mv_catch_base1_ref", "mv_catch_pos0_ref_control", "mv_catch_exact_ref_control", "sh_catch_ref",
            "mv_catch_chain_exact16", "mv_catch_arms_exact32")
for _n in EH_CASES:
    X1_REJECT[_n] = "X1 不含异常处理（带异常处理的 TU）"

# ③ 面（降级 C 交宿主 clang 编译运行）不可运行的例子 → 原因；显式 SKIP，不计 PASS。
HOST_C_SKIP = {
    _n: "抛对象：异常运行库把异常对象地址存在 int 里（__ex_obj / __ex_h1_obj），目标是 45-trit 字装得下指针；"
        "64 位宿主上 (int)指针 截断，解引用 SIGSEGV（退出 245）——降级 C 的目标口径，不是语义缺陷"
    for _n in EH_CASES}
X1_REJECT["mb_virt_call_recv"] = "C 前端 HIR 路径回退（调用结果作虚调用接收者，位 0 同样回退）——X1 门禁镜像一致"
X1_REJECT["mb_this_member_compound"] = "C 前端 HIR 路径回退（成员左值上的复合赋值）——X1 门禁镜像一致"
X1_REJECT["mb_ref_addr_upcast"] = "C 前端 HIR 路径回退（&引用变量 &*p 的 rwcopy 形态）——X1 门禁镜像一致"
# 模板类型参数恰满 16 的函数模板：实例化出的函数有 16 个形参——C 前端 HIR 路径回退（实参多于 8 个，寄存器窗口），
# X1 门禁镜像一致。类模板的同名正例（1 个形参）X1 放行。
X1_REJECT["tmpl_params_exact16"] = "C 前端 HIR 路径回退（实例化函数 16 个形参，多于 8 个——寄存器窗口）——X1 门禁镜像一致"

# 硬报错例（定长表纪律）：(名字, 源码, stderr 必含片段)。tricpp 必须非零退出、不留降级 C。
# DEF-EH-CM-DROP-01：catch (T&) 的匹配集 17 条（T ∪ K0..K15），超 helper 定长表 16 条——此前静默丢第 17 条，
# 抛 K15 落到 catch (...)（VM 99，宿主 5）；改与 l_dc_add 同型的硬报错。
HARD_ERRORS = [
    ("cm_chain_17",
     _cm_chain(16) +
     "int main() { K15 k; try { throw k; } catch (T& t) { return t.c; } catch (...) { return 99; } return 0; }\n",
     "CM helper 的 ti 链超限"),
    # 同族：33 个类引用臂——此前第 33 个 helper 名不登记，降级 C 照写，到链接期才报 __cm_N 未定义。
    ("cm_arms_33", _cm_arms(33), "类引用 catch 臂超限"),
    # DEF-SEMA-BASES-OVF-01：一个类的直接基 65 个——此前 phase_b 的 bkeys[64] 越界写，tricpp 崩溃（rc -6 / -11）、无诊断。
    ("bases_65", _wide(65, "class VB { public: int b; };\n", "return 7;"), "基类数超限"),
    # DEF-PARSE-TMPLVARS-OVF-01：模板类型参数 17 个——此前解析器越界读栈、tricpp 段错误（rc -11）、无诊断。
    ("tmpl_params_17_fn", _tf(17), "模板类型参数超限"),
    ("tmpl_params_17_cls", _ct(17), "模板类型参数超限"),
]

# 止血例：(名字, 源码, 必须出现的 E0 理由片段)。位 i>0 基的类值切片要连偏移一起拷，未实现。
REJECTS = [
    ("mb_slice_value_param",
     "class A { public: int a; };\nclass B { public: int b; };\nclass D : public A, public B { public: int d; };\n"
     "int use(B b) { return b.b; }\n"
     "int main() { D obj; obj.a = 1; obj.b = 2; obj.d = 3; return use(obj); }\n",
     "类值切片到位 i>0 基子对象"),
    # X1-T2-b-2a 盘点核出的子集边界（两轨同拒）：交叉 dynamic_cast（源 / 目标是同一个完整对象的两个
    # 不相干基子对象）——sema 只收上 / 下行，按「无关类型」E0。合法 C++（宿主给 10）。
    ("mv_dcast_sideways",
     "class VA { public: virtual int fa() { return 1; } };\nclass VB { public: virtual int fb() { return 2; } };\n"
     "class D : public VA, public VB { public: int fa() { return 10; } int fb() { return 20; } };\n"
     "int main() { D d; VB* pb = &d; VA* pa = dynamic_cast<VA*>(pb); return pa == 0 ? 0 : pa->fa(); }\n",
     "dynamic_cast 无关类型"),
    # DEF-MB-STATIC-OWNER-01 的负例：两个基类各有一个同名静态成员、派生类自己不声明——查找结果二义。
    # 修复前是误拒（「未声明标识符」，理由不对）；修复后必须是二义。宿主 clang++ 也判二义。
    ("mb_static_base_ambiguous",
     "class VB { public: static int s; };\nclass VC { public: static int s; };\n"
     "class D : public VB, public VC { public: int g() { return s; } };\n"
     "int VB::s = 7;\nint VC::s = 8;\nint main() { D d; return d.g(); }\n",
     "静态成员二义"),
    # DEF-MB-PROTECTED-BASE1-01 的负例：可见性只放宽到「经任一基继承」——无关类访问 protected、派生类访问基的 private 仍拒。
    ("mb_protected_unrelated",
     "class VB { protected: int b; public: VB() : b(7) {} };\n"
     "class U { public: int g(VB& v) { return v.b; } };\nint main() { VB v; U u; return u.g(v); }\n",
     "受保护成员"),
    ("mb_private_base1",
     "class VA { public: int a; };\nclass VB { private: int b; public: VB() : b(7) {} };\n"
     "class D : public VA, public VB { public: int g() { return b; } };\nint main() { D d; return d.g(); }\n",
     "私有成员"),
]

# 降级 C 在宿主上运行所需的分配器桩（降级 C 里只有 __tri_new / __tri_delete 两个外部符号）
HOST_STUB = "#include <stdlib.h>\n" \
           "void *__tri_new(int sz) { return calloc(1, (size_t)sz); }\n" \
           "void __tri_delete(void *p) { free(p); }\n"


def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def vm_exit(trv):
    v = run([VM, os.path.relpath(trv, ROOT)])
    m = re.search(r"exit=(\d+)", v.stderr)
    return int(m.group(1)) & 0xFF if m else None


def rm(*ps):
    for p in ps:
        if os.path.exists(p):
            os.remove(p)


def which(*names):
    from shutil import which as _w
    for n in names:
        p = _w(n)
        if p:
            return p
    return None


def host_run(exe, *args):
    """宿主编译 + 运行；返回 (exit & 0xFF | None, 诊断)。"""
    exe = exe
    r = run(list(args[:-1]) + ["-o", os.path.relpath(exe, ROOT), os.path.relpath(args[-1], ROOT)])
    if r.returncode != 0:
        return None, r.stderr.strip()[-200:]
    return subprocess.run([exe], cwd=ROOT, capture_output=True, timeout=60).returncode & 0xFF, ""


def build_libs(cc, d):
    """运行库 .trvo（cc/libc.c、cc/musl.c、cpp/c/port/port_rt.c），与 tests/cpp_ir_dual.py 同一组命令。"""
    args = []
    for name, src, extra in (("libc", ["cc/libc.c"], []), ("musl", ["cc/musl.c"], []),
                             ("rt", ["cpp/c/port/port_rt.c"], ["-I", "cpp/c/port"])):
        out = os.path.join(d, "m0lib_" + name + ".trvo")
        rm(out)
        r = run([cc] + src + [os.path.relpath(out, ROOT)] + extra)
        if r.returncode != 0 or not os.path.exists(out):
            raise RuntimeError("运行库 %s 用工作树编译器编不出来：%s" % (name, (r.stderr or "")[-200:]))
        args += ["-l", os.path.relpath(out, ROOT)]
    return args


def main():
    tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or build_cport()
    cc = os.environ.get("TRV_CPP_IR_CC") or build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    env0 = dict(os.environ)
    env0.pop("TRV_CPP_IR", None)
    env1 = dict(os.environ, TRV_CPP_IR="1")
    cxx = which("clang++", "c++")
    chost = which("clang", "gcc")
    stub = os.path.join(d, "host_stub.c")
    with open(stub, "w") as fp:
        fp.write(HOST_STUB)
    libs = build_libs(cc, d)
    rows = []
    x1_admitted = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:300]) if not cond else ""))

    def one(case):
        name, src, want = case
        sp = os.path.join(d, name + ".cpp")
        c0 = os.path.join(d, name + ".c")
        t0 = os.path.join(d, name + ".trv")
        h1 = os.path.join(d, name + ".hir")
        t1 = os.path.join(d, name + ".x1.trv")
        rm(c0, t0, h1, t1)
        with open(sp, "w") as fp:
            fp.write(src)
        r0 = run([tricpp, os.path.relpath(sp, ROOT), os.path.relpath(c0, ROOT)], env=env0)
        k = run([cc, "-I", "cpp/c/port", os.path.relpath(c0, ROOT), os.path.relpath(t0, ROOT)] + libs) \
            if r0.returncode == 0 else r0
        e_vm = vm_exit(t0) if (k.returncode == 0 and os.path.exists(t0)) else None
        diag = ((r0.stderr or "") + (k.stderr or "")).strip()[-200:]
        e_hpp = e_lc = None
        dh = ""
        if cxx:
            r = run([cxx, "-std=c++17", "-w", "-include", "typeinfo", "-o",
                     os.path.relpath(os.path.join(d, name + ".hostpp"), ROOT), os.path.relpath(sp, ROOT)])
            e_hpp = subprocess.run([os.path.join(d, name + ".hostpp")], cwd=ROOT, capture_output=True,
                                   timeout=60).returncode & 0xFF if r.returncode == 0 else None
            if r.returncode != 0:
                dh = r.stderr.strip()[-200:]
        if chost and r0.returncode == 0 and name not in HOST_C_SKIP:
            # 降级 C 依赖「位 0 基零调整」的不兼容结构指针（struct C * pc = &(d)）和
            # int (*f)(void *slf) 槽型——新版 clang 把这两类升级成默认 error。③ 判的是语义
            # （跑出来的 exit），不是诊断洁净度：这两类降回警告（-w 其余照旧）。
            r = run([chost, "-w", "-std=c11", "-Wno-error=incompatible-pointer-types",
                     "-Wno-error=incompatible-function-pointer-types",
                     os.path.relpath(stub, ROOT), "-o",
                     os.path.relpath(os.path.join(d, name + ".hostc"), ROOT), os.path.relpath(c0, ROOT)])
            e_lc = subprocess.run([os.path.join(d, name + ".hostc")], cwd=ROOT, capture_output=True,
                                  timeout=60).returncode & 0xFF if r.returncode == 0 else None
            if r.returncode != 0:
                dh = r.stderr.strip()[-300:]
        r1 = run([tricpp, os.path.relpath(sp, ROOT), os.path.relpath(h1, ROOT)], env=env1)
        x1_rejected = r1.returncode != 0 and not os.path.exists(h1)
        x1_diag = (r1.stderr or "").strip()[-120:]
        # X1 放行的用例：产物 .hir 用 --hir 编出来、在 VM 上跑（退出码 == 手算才算 X1 这一面对），并与模式 0 的
        # .trv 逐字节比对。此前 X1 面只验放行，字节恒等靠 cpp_ir_dual 的 SYNTH（只钉了部分用例）——T2-b-2b 起
        # （用户 2026-12-20 裁决「2b 的红锁必须比之前更严：三面 + 宿主对拍，不能只靠双轨字节恒等」）对所有放行例生效。
        e_x1 = None
        x1_same = None
        if not x1_rejected:
            k1 = run([cc, "--hir", os.path.relpath(h1, ROOT), os.path.relpath(t1, ROOT)] + libs)
            if k1.returncode != 0:
                x1_diag = (x1_diag + " | cc: " + (k1.stderr or "").strip()[-160:])[-300:]
            elif os.path.exists(t1) and os.path.exists(t0):
                with open(t0, "rb") as fa, open(t1, "rb") as fb:
                    x1_same = fa.read() == fb.read()
            e_x1 = vm_exit(t1) if (k1.returncode == 0 and os.path.exists(t1)) else None
        return name, want, e_vm, e_hpp, e_lc, x1_rejected, x1_diag, dh or diag, e_x1, x1_same

    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs()) as ex:
        results = list(ex.map(one, CASES))

    x1_admitted = []
    for name, want, e_vm, e_hpp, e_lc, x1_ok, x1_diag, diag, e_x1, x1_same in results:
        tri = "vm=%s 宿主C++=%s 宿主降级C=%s" % (e_vm, e_hpp, e_lc)
        check("① %s：VM exit == 手算 %d" % (name, want), e_vm == want, tri + "  " + diag)
        if cxx:
            check("② %s：宿主 clang++ == 手算" % name, e_hpp == want, tri + "  " + diag)
        else:
            print("SKIP ② %s：宿主无 C++ 编译器" % name)
        if name in HOST_C_SKIP:
            print("SKIP ③ %s：%s" % (name, HOST_C_SKIP[name]))
        elif chost:
            check("③ %s：降级 C 在宿主 clang == 手算" % name, e_lc == want, tri + "  " + diag)
        else:
            print("SKIP ③ %s：宿主无 C 编译器" % name)
        # X1 去向钉（X1-T2-b-1 / 2a）：非虚多基与非嵌套带虚多基已镜像——必须放行（字节恒等由
        # cpp_ir_dual SYNTH 钉）；嵌套虚根与 C 前端自己回退的形态——必须仍拒收。
        if name in X1_REJECT:
            check("X1 %s：仍拒收（%s）" % (name, X1_REJECT[name]), x1_ok, x1_diag)
        else:
            check("X1 %s：放行（非虚 / 带虚多基，含嵌套虚根）" % name, not x1_ok, x1_diag)
            if not x1_ok:
                x1_admitted.append(name)
                check("X1′ %s：X1 产物在 VM 上 == 手算 %d" % (name, want), e_x1 == want,
                      tri + "  x1vm=%s  %s" % (e_x1, x1_diag))
                check("X1″ %s：X1 的 .trv 与模式 0 逐字节相同" % name, x1_same is True,
                      tri + "  x1vm=%s same=%s" % (e_x1, x1_same))
    check("X1 拒收集里的名字都在用例集里（%d 例拒收 / %d 例放行）" % (len(X1_REJECT), len(x1_admitted)),
          set(X1_REJECT) <= {c[0] for c in CASES}, sorted(set(X1_REJECT) - {c[0] for c in CASES}))

    for name, src, needle in REJECTS:
        sp = os.path.join(d, name + ".cpp")
        c0 = os.path.join(d, name + ".c")
        rm(c0)
        with open(sp, "w") as fp:
            fp.write(src)
        r = run([tricpp, os.path.relpath(sp, ROOT), os.path.relpath(c0, ROOT)], env=env0)
        check("止血 %s：E0「%s」拒收且不留降级 C" % (name, needle),
              r.returncode != 0 and needle in (r.stderr or "") and not os.path.exists(c0),
              (r.stderr or "").strip()[-200:])

    for name, src, needle in HARD_ERRORS:
        sp = os.path.join(d, name + ".cpp")
        c0 = os.path.join(d, name + ".c")
        rm(c0)
        with open(sp, "w") as fp:
            fp.write(src)
        r = run([tricpp, os.path.relpath(sp, ROOT), os.path.relpath(c0, ROOT)], env=env0)
        check("硬报错 %s：「%s」且不留降级 C" % (name, needle),
              r.returncode != 0 and needle in (r.stderr or "") and not os.path.exists(c0),
              (r.stderr or "").strip()[-200:])

    n_case = len(CASES)
    print("模式 0 多基红锁（X1-T2-b-0 / 0b / 2a + DEF-MB-ISANCESTOR-01 + DEF-LOWER-STORE-SHADOW-01 + DEF-EH-CM-DROP-01 + DEF-MB-STATIC-OWNER-01 + DEF-SEMA-QUALSTATIC-METHOD-01 + DEF-MB-PROTECTED-BASE1-01 + DEF-SEMA-BASES-OVF-01 + DEF-SEMA-METHODSEEN-OVF-01 + DEF-SEMA-DERIVEDSTACK-01 + DEF-PARSE-TMPLVARS-OVF-01 + X1-T2-b-2b 嵌套虚根）：%d 例，共 %d PASS / %d FAIL" % (n_case, sum(rows), len(rows) - sum(rows)))
    return 0 if all(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
