#!/usr/bin/env python3
"""cpp_frontend_e2e —— C++ 前端 sema 管线契约（五层架构，v0.0.8 起）。

W3.6/单轨 HIR：管线为 tricpp（默认 Typed-HIR 直出）→ trirv_cc --hir → 双 VM；
行为期望来自冻结表/运行期 exit。EH 正例源码按 ADR adr-no-exceptions-single-hir.md
归档到 tests/archive/eh/，活跃断言改为确定性拒收（带异常处理的 TU）。
sema 验收标准（用户拍板）：Type{kind: VALUE|REF, is_const} 驱动全部
引用/const/mangling 决策；_ZNK/RK 喂点逐文件核对（test09 产物即样张）。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _trvio
import vm as vm
from _build_cache import build_cport, build_host_cc, ensure_trvo

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EH_DIR = os.path.join(ROOT, "tests", "archive", "eh")
EH_ARCHIVED = {
    "test35_eh.cpp", "test36_multicatch.cpp", "test36c_terminate.cpp",
    "test37_raii.cpp", "test38_exinherit.cpp", "test45_integration.cpp",
    "test47e_eh_eightint.cpp", "test54_eh_rethrow.cpp",
    "test76_try_loop_ctrl.cpp", "test78_ctor_unwind_base.cpp",
    "test79_ctor_unwind_member.cpp", "test80_ctor_body_throw.cpp",
    "test81_implicit_dtor.cpp", "test82_dtor_call_unwind.cpp",
    "test83_dtor_throw_normal.cpp", "test84_dtor_throw_member.cpp",
    "test85_dtor_throw_unwind.cpp",
}
REMOVED = "--text / TRV_CPP_IR=0 removed; use default HIR path"
LIBC_FILES = {
    "test15_new.cpp", "test19_dtor.cpp", "test23_ops_ptr.cpp",
    "test24_virtual.cpp", "test27_purevirtual.cpp", "test30_newdel.cpp",
    "test31_casts.cpp", "test32_typeid.cpp", "test31c_dynamic.cpp",
    "test33_dyncast.cpp",
}

passed = 0
failed = 0


def check(name, got, want):
    global passed, failed
    if got == want:
        passed += 1
        print(f"PASS {name}: {got!r}")
    else:
        failed += 1
        print(f"FAIL {name}: got={got!r} want={want!r}")


# (文件, 期望 exit)——exit 通道 8 位 POSIX 截断（vm/py/vm.py:515），期望值 <256
BEHAVIOR = [
    ("test01_counter.cpp", 2),
    ("test02_vector.cpp", 11),
    ("test03_inherit.cpp", 5),
    ("test04_ref.cpp", 99),
    ("test05_refparam.cpp", 25),
    ("test06_const.cpp", 19),
    ("test07_overload.cpp", 160),
    ("test09_sema.cpp", 70),
    ("test08b_lifetime.cpp", 7),     # 0.0.9 曾拒绝，0.0.10 物化转正
    ("test10_lifetime.cpp", 56),
    ("test11_default.cpp", 69),
    ("test12_freefunc.cpp", 33),
    ("test13_namespaces.cpp", 44),
    ("test14_externc.cpp", 25),
    ("test15_new.cpp", 57),          # 需链 libc（malloc/free）
    ("test16_operators.cpp", 122),
    ("test17_ctor_expr.cpp", 44),
    ("test18_struct_assign.cpp", 136),
    ("test19_dtor.cpp", 28),         # 需链 libc（new/delete）
    ("test20_static.cpp", 9),
    ("test22_nested.cpp", 17),
    ("test23_ops_ptr.cpp", 118),     # 需链 libc（new/delete）
    ("test24_virtual.cpp", 59),      # 需链 libc（new/delete）——0.0.26 虚函数切片落地
    ("test27_purevirtual.cpp", 30),  # 需链 libc（new/delete）——0.0.27 纯虚/抽象
    ("test28_access.cpp", 36),       # 0.0.28 访问控制合法面
    ("test29_copy.cpp", 161),        # 0.0.29 拷贝构造/赋值
    ("test30_newdel.cpp", 42),       # 需链 libc——0.0.30 类专属分配器+explicit
    ("test31_casts.cpp", 177),       # 需链 libc——0.0.31 命名 cast（Phase A 收官）
    ("test32_typeid.cpp", 13),       # 需链 libc——0.0.32 RTTI typeinfo+typeid
    ("test31c_dynamic.cpp", 0),      # 需链无——0.0.33 落地后转正：dynamic_cast 零对象→0
    ("test33_dyncast.cpp", 44),      # 需链 libc——0.0.33 dynamic_cast
    ("test35_eh.cpp", 89),           # 0.0.35 throw/catch 基础（方案 C 检查点展开）
    ("test36_multicatch.cpp", 146),  # 0.0.36 多 catch/rethrow/catch(...)/函数级上浮
    ("test36c_terminate.cpp", 134),  # 0.0.36 main 未捕获 = terminate 134
    ("test37_raii.cpp", 13),         # 需链 libc——0.1.35 块级 dtor + return 求值序
    ("test38_exinherit.cpp", 11),    # 0.0.38 异常×继承（Phase C 收官）
    ("test39_template.cpp", 81),     # 0.0.39 函数模板按需实例化（Phase D 首任务）
    ("test40_template.cpp", 74),     # 0.0.40 显式模板实参 + 多类型参数
    ("test41_ctemplate.cpp", 28),    # 0.0.41 类模板惰性实例化 + 外联定义
    ("test42_ctemplate2.cpp", 136),  # 0.0.42 多参数/默认参数/全特化（Phase D 收官）
    ("test43_multiinherit.cpp", 21),  # 0.0.43 多继承布局：base 偏移+this 调整
    ("test44_mivirtual.cpp", 33),    # 0.0.44 多继承分派：per-base vtable+thunk
    ("test45_integration.cpp", 173),  # 0.1.0 里程碑：五带混合集成回归
    ("test47e_eh_eightint.cpp", 36),  # 0.1.1 G2 边界：8 int 槽恰满通过
    ("test48_div_zero.cpp", 136),    # 0.1.1b 除零 trap=136（SIGFPE 惯例）
    ("test54_eh_rethrow.cpp", 24),   # 0.1.35 catch 内再抛 __ex_new
    ("test57_fwd_method.cpp", 5),    # 0.1.35 值类形参/指针成员接收者
    ("test58_ctor_dtor_log.cpp", 63),# 0.1.35 return 先求值后析构
    ("test60_raii_dup.cpp", 33),     # 0.1.35 块级 dtor 同名对象
    ("test61_block_dtor.cpp", 66),   # 0.1.35 块级 dtor 顺序
    # ---- 2026-12-05 第一档（表达式层 + switch）；期望值=clang++ oracle 实测 ----
    ("test66_compound_assign.cpp", 65),   # 复合赋值 + 左值单次求值（clang++ oracle 65）
    ("test67_incdec.cpp", 161),           # 前缀/后缀 ++/--
    ("test68_ternary.cpp", 250),          # 三目（算术型 / 同型指针 / 嵌套）
    ("test69_switch.cpp", 31),            # switch：穿透/default 居中/字符标签/折叠标签
    ("test70_char_literal.cpp", 135),     # 字符字面量（转义/八进制/十六进制）
    ("test71_bool_literal.cpp", 118),     # true/false
    ("test72_tmpl_class_kw.cpp", 144),    # template<class T> 别名
    ("test73_loop_ctrl.cpp", 163),        # break/continue × 循环 dtor × switch 内 continue
    ("test74_nonblock_body.cpp", 41),     # 非块体一律包 C 块（根修回归）
    ("test75_switch_raii.cpp", 245),      # switch 臂内块级 RAII + break
    ("test76_try_loop_ctrl.cpp", 203),    # try 块内 continue/break；switch 臂内 try/catch
    # ---- 2026-12-05 第二档（子对象生命周期 + 隐式特殊成员）；期望值=clang++ oracle 实测 ----
    # test82 需链 libc（new/delete）
    ("test77_member_init.cpp", 73),       # 成员初始化列表：类类型成员按声明序构造、逆序析构
    ("test78_ctor_unwind_base.cpp", 133), # 基类 ctor 抛出：已构造基类逆序析构，不执行 ~T() 体
    ("test79_ctor_unwind_member.cpp", 250),  # 成员 ctor 抛出：成员 j-1..0 后基类；体内抛出：全部成员后基类
    ("test80_ctor_body_throw.cpp", 13),   # 构造体内抛出：不执行 ~T() 体
    ("test81_implicit_dtor.cpp", 2),      # 隐式默认构造 + 隐式非平凡析构合成
    ("test82_dtor_call_unwind.cpp", 17),  # 展开路径上体内含调用的析构必须执行（test78 实证缺陷）
    ("test83_dtor_throw_normal.cpp", 134),  # 异常逃逸出析构体 = terminate
    ("test84_dtor_throw_member.cpp", 134),  # 成员析构体逃逸异常 = terminate
    ("test85_dtor_throw_unwind.cpp", 134),  # 展开中析构体再抛 = terminate
    # ---- 2026-12-05 M0 补登记（ADR-44 §七-6：此前 7 条正例无期望值）；期望值=clang++ oracle 实测，
    #      PyVM/CVM 同值；均无需链 libc ----
    ("test50_default_methods.cpp", 69),   # 0.1.33 T5：默认实参（方法重载 + 全默认 ctor）
    ("test51_operator_more.cpp", 94),     # 0.1.33 T5：成员运算符 + - == < >
    ("test52_fn_template_two.cpp", 80),   # 0.1.33 T5：函数模板双类型参数 + 按需实例化
    ("test53_mi_virtual.cpp", 33),        # 0.1.33 T5：多继承虚分派（位 0/位 1 两表）
    ("test55_ctemplate_spec2.cpp", 86),   # 0.1.33 T5：类模板默认参数 + 全特化（方法体覆盖）
    ("test56_namespace_free.cpp", 26),    # 0.1.33 T5：命名空间内自由函数 + 方法与重载
    ("test59_class_byvalue.cpp", 77),     # 0.1.33 T5：类按值传参/返回（sret）
]
# (文件, stderr 必含码)——拒绝性用例
REJECT = [
    ("test08a_n8_ref.cpp", "N8"),
    ("test27b_abstract_new.cpp", "抽象类"),   # 0.0.27：抽象类不可实例化
    ("test28b_private_ext.cpp", "访问控制"),      # 0.0.28：private 外部访问
    ("test28c_protected_ext.cpp", "访问控制"),    # 0.0.28：protected 类外访问
    ("test28d_private_derived.cpp", "访问控制"),  # 0.0.28：基类 private 派生不可见
    ("test29b_mismatch.cpp", "拷贝初始化"),       # 0.0.29：拷贝初始化类型不匹配
    ("test30b_explicit.cpp", "explicit"),         # 0.0.30：explicit 禁隐式转换
    ("test31b_static_int_ptr.cpp", "reinterpret_cast"),  # 0.0.31：int→指针指向 reinterpret
    ("test32b_operand.cpp", "typeid"),            # 0.0.32：typeid 基本型操作数
    ("test33b_unrelated.cpp", "无关类型"),        # 0.0.33：dynamic_cast 无关类型
    ("test36b_rethrow_scope.cpp", "bare rethrow"),    # 0.0.36：bare rethrow 须在 catch 内
    ("test39b_deduct_mismatch.cpp", "实参类型不一致"),  # 0.0.39：模板实参推导不一致 E0
    ("test40b_targ_count.cpp", "显式实参数"),        # 0.0.40：显式实参数≠类型参数数 E0
    ("test41b_ext_concrete.cpp", "外联定义限模板参数形态"),  # 0.0.41：具体实参外联=子集边界
    ("test42b_missing_nondefault.cpp", "实参数"),    # 0.0.42：非默认位缺失 E0
    ("test43b_ambiguous_member.cpp", "二义"),        # 0.0.43：多基类同名字面 E0
    ("test44b_same_slot.cpp", "同名虚槽"),           # 0.0.44：多基同名虚槽 E0
    ("test46a_self_inherit.cpp", "继承自身"),        # 审计 F1：self-inherit E0
    ("test46b_freedfl.cpp", "自由函数默认实参"),     # 审计 F2：raise None 陷阱
    ("test46c_targs_nontmpl.cpp", "非模板函数"),     # 审计 F3：targs 静默忽略
    ("test46d_try_nocatch.cpp", "try 无 catch"),     # 审计 F4：零 catch 误收
    ("test46e_ptr_int.cpp", "隐式转换"),             # 审计 F6：指针/整数互转
    ("test46f_undef_class.cpp", "未定义"),           # 审计 F7：签名未定义类
    ("test47a_const_write.cpp", "K3"),               # 0.1.1 G1：const 写
    ("test47b_eh_nineint.cpp", "容量"),              # 0.1.1 G2：buf 溢出
    ("test47c_lit_range.cpp", "值域"),               # 0.1.1 G3：字面量值域
    ("test47d_deep_blocks.cpp", "嵌套过深"),         # 0.1.1 G4：深度限制
    # ---- 2026-12-05 第一档反例（clang++ 同拒 16 + 子集边界 2）----
    ("test66b_compound_const.cpp", "K3"),                    # const 对象复合赋值
    ("test66c_compound_badtype.cpp", "复合赋值类型不匹配"),   # 指针 /=、指针 += 指针、对象复合赋值
    ("test66d_compound_const_method.cpp", "K1"),             # const 方法内成员 ++/+=
    ("test67b_incdec_rvalue.cpp", "操作数须为左值"),          # ++/-- 非左值 / 类类型
    ("test68b_ternary_types.cpp", "三目运算类型不匹配"),       # 异型指针 / 指针与类 / 算术与类
    ("test69b_switch_nonconst.cpp", "整型常量表达式"),         # case 非常量
    ("test69c_switch_dup.cpp", "switch 重复 case 值"),         # 折叠后重复
    ("test69d_switch_two_default.cpp", "switch 重复 default"),
    ("test69e_switch_decl.cpp", "switch 体内直接声明"),        # 声明须置于块中
    ("test69f_switch_ptr_cond.cpp", "switch 控制表达式须为整型"),
    ("test69g_switch_fold.cpp", "整型常量表达式"),             # 位运算/除零=非常量
    ("test70b_char_multichar.cpp", "字符字面量须为单字符"),    # 子集边界：clang 接受多字符字面量
    ("test70c_char_range.cpp", "超出 char 值域"),              # 子集边界：255 > 242
    ("test70d_char_unterminated.cpp", "未闭合字符字面量"),
    ("test73b_break_outside.cpp", "break 不在 switch/循环内"),
    ("test73c_continue_outside.cpp", "continue 不在循环内"),
    ("test74b_scope_leak.cpp", "未声明标识符"),                # for-init 声明不外溢
    ("test74c_scope_leak_if.cpp", "未声明标识符"),             # 非块体子句声明不外溢
    # ---- 2026-12-05 第二档反例（隐式默认构造的触发条件；clang++ 同拒）----
    ("test86_deleted_default_neg.cpp", "E0"),   # 成员不可默认构造 → 隐式默认 ctor 删除，使用处拒绝
    ("test87_copy_only_neg.cpp", "E0"),         # 只声明拷贝 ctor → 无隐式默认构造
    # ---- 2026-12-05 M0 补登记（ADR-44 §七-6：此前 6 条反例无期望码）；除注明者外 clang++ 同拒 ----
    ("test21_fwd.cpp", "不完整类型"),            # 成员访问不完整类型 B（0.0.21 的指针穿透调用转负）
    ("test35b_rethrow.cpp", "bare rethrow"),    # 子集边界：clang++ 接受（运行期 terminate）
    ("test62_const_method.cpp", "K2"),          # 0.1.37：const 对象调用非 const 方法
    ("test63_unrelated_static_cast.cpp", "无关类"),  # 0.1.37：static_cast 无关类指针
    ("test64_use_before_decl.cpp", "先用后声明"),    # 0.1.37：全局先用后声明
    ("test65_incomplete_member.cpp", "不完整类型"),  # 0.1.37：不完整类型成员调用
]

def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def rel(p):
    return os.path.relpath(p, ROOT)


def vm_exit_py(trv):
    prog, mem, _ = _trvio.load_bytes(open(trv, "rb").read())
    return vm.VM(prog, mem_init=mem).run(max_steps=50000).exit_code


def vm_exit_c(trv, cvm):
    if not os.path.exists(cvm):
        return None
    r = subprocess.run([cvm, rel(trv)], capture_output=True)
    for ln in r.stderr.decode("utf-8", "replace").splitlines():
        if "exit=" in ln:
            return int(ln.split("exit=")[1].split()[0]) & 0xFF
    return None


def main():
    passed = 0
    failed = 0
    tricpp = build_cport()
    cc = build_host_cc()
    cvm = os.path.join(ROOT, "vm", "bin", "trirv_vm")
    out = _bootstrap.project_tmp("cpp_frontend_e2e")
    os.makedirs(out, exist_ok=True)
    env = dict(os.environ)
    env.pop("TRV_CPP_IR", None)

    def check(name, got, want):
        nonlocal passed, failed
        if got == want:
            passed += 1
        else:
            failed += 1
            print(f"FAIL {name}: got={got!r} want={want!r}")

    libc_tvo = os.path.join(out, "trirv_libc.trvo")
    _act, lr = ensure_trvo(libc_tvo, os.path.join(ROOT, "cc", "libc.c"), cc=cc)
    if lr is not None and lr.returncode != 0:
        print(f"FAIL libc trvo 构建失败: {(lr.stderr or '')[:120]}")
        return 1
    libc_link = ["-l", rel(libc_tvo)]

    # 17 EH 归档源码必须确定性拒收（ADR 取代旧运行值断言）
    eh_files = sorted(f for f in os.listdir(EH_DIR) if f.endswith(".cpp"))
    check("EH 归档目录文件数", len(eh_files), 17)
    for fn in eh_files:
        src = os.path.join(EH_DIR, fn)
        hout = os.path.join(out, fn + ".hir")
        if os.path.exists(hout):
            os.remove(hout)
        r = run([tricpp, rel(src), rel(hout)], env=env)
        check(f"EH 归档 {fn} 确定性拒收（带异常处理的 TU、无产物）",
              (r.returncode != 0 and not os.path.exists(hout)
               and "带异常处理的 TU" in (r.stderr or "")), True)

    # 60 条非 EH 正例：默认 HIR -> --hir -> PyVM/CVM exit == 冻结期望
    for fn, want in BEHAVIOR:
        if fn in EH_ARCHIVED:
            continue
        src = os.path.join(ROOT, "cpp", "tests", fn)
        hir = os.path.join(out, fn.replace(".cpp", ".hir"))
        trv = os.path.join(out, fn.replace(".cpp", ".trv"))
        c_side = os.path.join(out, fn.replace(".cpp", ".c"))
        for p in (hir, trv, c_side):
            if os.path.exists(p):
                os.remove(p)
        r = run([tricpp, rel(src), rel(hir)], env=env)
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check(f"{fn} HIR 直出（CPPIR、无 .c）",
              (r.returncode == 0 and os.path.exists(hir) and not os.path.exists(c_side)
               and cp is not None and int(cp.group(1)) > 0 and int(cp.group(2)) > 0), True)
        if not os.path.exists(hir):
            failed += 1
            print(f"FAIL {fn}: 无 .hir")
            continue
        cmd = [cc, "--hir", rel(hir), rel(trv)] + (libc_link if fn in LIBC_FILES else [])
        r = run(cmd)
        check(f"{fn} --hir 消费（HIRCONS）",
              (r.returncode == 0 and os.path.exists(trv)
               and re.search(r"^HIRCONS fns=\d+ nodes=\d+$", r.stderr or "", re.M) is not None), True)
        if not os.path.exists(trv):
            failed += 1
            print(f"FAIL {fn}: 无 .trv")
            continue
        check(f"{fn} PyVM", vm_exit_py(trv), want)
        check(f"{fn} CVM", vm_exit_c(trv, cvm), want)

    # 53 条负例：默认 HIR 明确拒绝（非零、无产物、诊断码含期望片段）
    for fn, code in REJECT:
        src = os.path.join(ROOT, "cpp", "tests", fn)
        hout = os.path.join(out, fn.replace(".cpp", ".hir"))
        if os.path.exists(hout):
            os.remove(hout)
        r = run([tricpp, rel(src), rel(hout)], env=env)
        check(f"{fn} 拒绝退出且无产物", r.returncode != 0 and not os.path.exists(hout), True)
        check(f"{fn} 诊断含 {code}", code in ((r.stdout or "") + (r.stderr or "")), True)

    # gscope 回归锁：HIR 直出 + 双 VM/target exit == 109
    gscope_src = (
        "int g = 100;\n"
        "template<typename T>\n"
        "int shadow(T x) {\n"
        "    int g = 7;\n"
        "    return g + x;\n"
        "}\n"
        "template<typename T>\n"
        "int glob(T x) {\n"
        "    return g + x;\n"
        "}\n"
        "int main() {\n"
        "    return shadow(1) + glob(1);\n"
        "}\n"
    )
    g_cpp = os.path.join(out, "_prec_gscope.cpp")
    g_hir = os.path.join(out, "_prec_gscope.hir")
    g_trv = os.path.join(out, "_prec_gscope.trv")
    open(g_cpp, "w", encoding="utf-8").write(gscope_src)
    for p in (g_hir, g_trv):
        if os.path.exists(p):
            os.remove(p)
    r = run([tricpp, rel(g_cpp), rel(g_hir)], env=env)
    check("gscope HIR 直出", r.returncode == 0 and os.path.exists(g_hir), True)
    if os.path.exists(g_hir):
        r = run([cc, "--hir", rel(g_hir), rel(g_trv)])
        check("gscope --hir 编译", r.returncode == 0 and os.path.exists(g_trv), True)
        if os.path.exists(g_trv):
            check("gscope exit", vm_exit_py(g_trv), 109)

    print(f"\ncpp 前端 HIR sema 管线契约（单轨）：{passed} PASS / {failed} FAIL")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
