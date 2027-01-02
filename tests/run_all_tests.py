#!/usr/bin/env python3
"""TriRV 全量测试入口 —— 一条命令跑完，一张表看结果。

    python3 run_all_tests.py             # 全量（含 fuzz / wasm / 46164 项差分）
    python3 run_all_tests.py --fast      # 跳过慢套件，本地改代码时用
    python3 run_all_tests.py --only cc   # 只跑名字含 "cc" 的套件
    python3 run_all_tests.py --list      # 只列套件

判定规则（三票否决，任一命中即 FAIL）：
  1. 退出码非 0
  2. 输出里出现 `[FAIL]` 或行首 `FAIL`
  3. 输出里出现 `Traceback`

为什么不能只看退出码：`difftest.py` 等老脚本逐例打印 PASS/FAIL 但结尾
不 sys.exit，失败时退出码仍是 0 —— 只看退出码会把红的看成绿的。

默认带 `TRV_CC_STRICT=1`：不加这个，C 后端不支持的用例会静默回退 Python，
14 套全绿的假象就是这么来的（README「验证陷阱」）。

已知缺口用 XFAIL 标：`struct 按值传参 / sret` 尚未在 C 后端实现，套件在 STRICT
下必然失败。它出现在表里、但不阻断整体结论 —— 缺口要看得见，而不是被藏起来。
"""
import argparse
import os
import re
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PY = sys.executable or "python3"
SYS_TMP_SWEEP_S = 86400     # tmp/sys_tmp 里超过 24 小时没动过的条目视为弃件（用户 2026-12-21 裁决：自动清理）


def sweep_sys_tmp(base=None, max_age_s=SYS_TMP_SWEEP_S, now=None):
    """删掉 tmp/sys_tmp 里超过 max_age_s 秒的条目（只动这一个目录；不跟随符号链接）；返回 (删除数, 释放字节, 剩余数)。"""
    base = base or os.path.join(ROOT, "tmp", "sys_tmp")
    if not os.path.isdir(base):
        return 0, 0, 0
    now = time.time() if now is None else now
    removed = freed = 0
    for name in os.listdir(base):
        p = os.path.join(base, name)
        try:
            st = os.lstat(p)
            if now - st.st_mtime < max_age_s:
                continue
            if os.path.isdir(p) and not os.path.islink(p):
                size = 0
                for dp, _, fns in os.walk(p):
                    for fn in fns:
                        try:
                            size += os.lstat(os.path.join(dp, fn)).st_size
                        except OSError:
                            pass
                shutil.rmtree(p, ignore_errors=True)
            else:
                size = st.st_size
                os.remove(p)
            removed += 1
            freed += size
        except OSError:
            continue
    return removed, freed, len(os.listdir(base))

from _build_cache import (HOSTCC, sync_cc_bin, vm_content_key, vm_rebuild_needed,
                          stamp_write, VM_FAST_FLAGS)  # noqa: E402（脚本目录 = tests/）

# 这三个套件共享一份 VM 自编译 master（tmp/selfhost_master/<key>，flock 串行）；
# 在 E5 这类单核较慢的机器上 master 冷构建需要 ~20 分钟，不能套用 600s 通用上限。
SUITE_TIMEOUTS = {
    "selfhost_l3.py": 1800,
    "selfhost_heap.py": 1800,
    "w41_streaming_memory.py": 1800,
    "lsan_audit.py": 1800,
}


def _build_binaries():
    """确保 C 编译器与 C VM 是最新的（编译器与 VM 均内容绑定；G1-2/L1a-9 起 VM
    重建判据 = 内容键（源+头+宿主编译器+flags），mtime 完全不参与——双向坑：
    头文件改后不触发/拷来旧产物 mtime 可更新（假绿）与 touch 无谓重编都堵死）。"""
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    vm_src = os.path.join(root, "vm", "c", "vm.c")
    vm_bin = os.path.join(root, "vm", "bin", "trirv_vm")
    notes = []
    # trirv_cc：内容绑定（蓝图 §4.3-1）——规范路径产物必须与当前源码的规范构建逐字节一致。
    # 不再看 mtime：unity 里 #include 的 type.c/.h 改动不触发、拷来的旧产物 mtime
    # 可以更新，都是假绿通道；规范构建失败时 build_host_cc 直接硬失败，同样拒绝用旧产物继续回归。
    act, mode = sync_cc_bin()
    if act == "synced":
        notes.append(f"cc/bin/trirv_cc 已绑定当前源码（{mode}；原产物与规范构建不一致，已替换）")
    vm_hdr = os.path.join(root, "float", "float.h")
    vm_key = vm_content_key(vm_src, vm_hdr)
    if os.path.exists(vm_src) and vm_rebuild_needed(vm_bin, vm_bin + ".stamp", vm_key):
        for c in ("clang", "gcc", "cc"):
            tmpo = f"{vm_bin}.tmp.{os.getpid()}"
            r = subprocess.run([c, "-O2", "-I", root, "-o", tmpo, vm_src, "-lm"],
                               capture_output=True, text=True)
            if r.returncode == 0:
                os.replace(tmpo, vm_bin)          # 原子落位：并发读者不见半成品
                stamp_write(vm_bin + ".stamp", vm_key)
                notes.append(f"重建 trirv_vm（{c}）")
                break
        else:
            print("FATAL: trirv_vm 重建失败——拒绝用旧二进制继续回归")
            sys.exit(1)
    # Mini-Selfhost/c99 runner 优先用 P3 fast VM（tmp/probe 是草稿目录）。
    # 它不在构建依赖里，源更新后必须同样重建，否则会拿旧 VM 跑新 guest
    # 编译器（2026-12-03 实证：旧 fast VM 无 5100/5101 → 假失败）。
    fast_bin = os.path.join(root, "tmp", "probe", "trirv_vm_fast")
    fast_key = vm_content_key(vm_src, vm_hdr, fast=True)
    if os.path.exists(vm_src) and vm_rebuild_needed(fast_bin, fast_bin + ".stamp", fast_key):
        os.makedirs(os.path.dirname(fast_bin), exist_ok=True)
        for c in ("clang", "gcc", "cc"):
            tmpo = f"{fast_bin}.tmp.{os.getpid()}"
            r = subprocess.run([c] + VM_FAST_FLAGS + ["-o", tmpo, vm_src, "-lm"],
                               capture_output=True, text=True)
            if r.returncode == 0:
                os.replace(tmpo, fast_bin)
                stamp_write(fast_bin + ".stamp", fast_key)
                notes.append(f"重建 trirv_vm_fast（{c}）")
                break
        else:
            print("FATAL: trirv_vm_fast 重建失败——拒绝用旧 fast VM 继续回归")
            sys.exit(1)
    return notes


def _build_forced(cc_src, cc_bin, flags):
    """强制重建（不看 mtime）——--san 跑完恢复 O2 用。
    cwd=源码目录：vm/c/vm.c 的 #include "../../float/float.h" 相对 vm/c/，
    引号 include 搜索源目录+cwd，缺 cwd 是历史坑（常规构建因 mtime
    检查从不触发，强制重建首次暴露）。"""
    inc = os.path.dirname(os.path.dirname(cc_src))     # 仓库根（float.h 所在）
    for c in ("clang", "gcc", "cc"):
        r = subprocess.run([c] + flags + ["-I", inc, "-o", cc_bin, cc_src, "-lm"],
                           capture_output=True, text=True)
        if r.returncode == 0:
            return f"重建（{c}）"
    return "重建失败"


def _build_san():
    """ADR-29 门禁：ASan/UBSan 版编译器与 CVM 写到规范路径（套件用绝对路径）。"""
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    flags = ["-std=gnu11", "-O1", "-g", "-fsanitize=address,undefined",
             "-fno-omit-frame-pointer"]
    notes = []
    # trirv_cc：ASan 规范构建经内容绑定落到规范路径（构建失败由 build_host_cc 硬失败）
    sync_cc_bin("asan")
    notes.append("trirv_cc ASan/UBSan 构建✓")
    r = subprocess.run(["clang"] + flags + ["-I", root, "-o",
                                            os.path.join(root, "vm", "bin", "trirv_vm"),
                                            os.path.join(root, "vm", "c", "vm.c"), "-lm"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        # 审计实证：静默退化=门禁假绿——san 版构建失败必须硬失败
        print(f"FATAL: trirv_vm ASan/UBSan 构建失败: {r.stderr[-200:]}")
        sys.exit(1)
    notes.append("trirv_vm ASan/UBSan 构建✓")
    return notes


def _restore_o2():
    """--san 跑完恢复 O2 规范产物（trirv_cc=内容绑定；VM 强制重建——san 版 mtime 更新会骗过常规检查）。"""
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    notes = [f"trirv_cc 恢复 O2：{sync_cc_bin('o2')[0]}（内容绑定）"]
    notes.append("trirv_vm 恢复 O2：" + _build_forced(
        os.path.join(root, "vm", "c", "vm.c"), os.path.join(root, "vm", "bin", "trirv_vm"),
        ['-std=gnu11', '-O2']))
    return notes


# (脚本, 显示名, 是否慢, 已知缺口)
SUITES = [
    ("e2e.py",              "汇编端到端",              False, None),
    ("../debugger/test_dbg.py", "调试器 MVP 18 项",       False, None),
    ("test_isa_completeness.py",  "ISA 完整性 86 项",        False, None),  # 仓库根（目录重组后路径）
    ("vm_target_layout.py", "VM 7 Profile 目录/命名/绑定契约", False, None),
    ("vm_target_matrix.py", "VM 目标矩阵最小闭环（PyVM/CVM 对拍）", False, None),
    ("vm_illegal_d07.py", "VM D-07 非法寄存器/TC子格式陷阱", False, None),
    ("vm_misa.py", "VM D-06 misa 只读扩展发现（双 VM）", False, None),
    ("vm_csr_d05.py", "VM D-05 定时器/计数器 CSR 迁移（双 VM）", False, None),
    ("csr_4320_e2e.py", "ADR-64 CSR 4320D 信息轨道域（6轴×720，ECC 冗余 54）", False, None),
    ("vm_aclint_d05.py", "VM D-05 ACLINT MTIMER MMIO（双 VM）", False, None),
    ("vm_amo_extra.py", "VM A 扩展 AMOMINU/AMOMAXU（双 VM）", False, None),
    ("tc_pack12.py", "D-03/G-06 可选 12-tryte 包校验（含 C 纯 TI/纯 TC/混合纯包）", False, None),
    ("tdd_contract.py",     "契约测试（TDD 89 项）",    False, None),
    ("tritlogic_e2e.py",    "AND/OR/XOR 逐 trit 锁定",  False, None),
    ("atomic_e2e.py",       "C11 _Atomic 全语义差分（M6 第一刀）", False, None),
    ("packed_e2e.py",       "[[packed]]/[[aligned]] 布局属性差分（M6 第二刀）", False, None),
    ("bitview_e2e.py",      "C 位运算/移位 三值本征",  False, None),
    ("cc_py_bitop_e2e.py",  "py 后端位运算差分 15 项",  False, None),
    ("hir_dual.py",         "M3-06b 双轨恒等锁（W4.1d A 轨：TRV_HIR_EXPR=0 逃生舱已撤 → 单轨 IR 唯一路径；产物 == 冻结 golden 386 条 + HIRFN 准入/回退钉）", False, None),
    ("hir_default_gate.py", "W2.3 默认开闸锁（W4.1d A 轨：TRV_HIR_EXPR=0 逃生舱已撤——=0/=1/默认三态同走 IR 且字节相同（ir>0 f HIRFN=1）、`_Complex` 边界（A1）两档显式拒绝不产物、坏输入拒绝一致、compile_env_key 三态同键）", False, None),
    ("hir_ptrarith.py",     "DEF-HIR-LOOPIDX-SUM-01 指针算术回归锁（矩阵 #103：char 系指针加减下标的 34 例形态矩阵 + 五份实害文件的 VM 实跑；宿主 / 模式 0 / IR 路径三列退出码 + 两轨 .trvo 逐字节 + HIRFN 防真空；--red 回退修复必红；基线 26/34 错值）", False, None),
    ("hir_fallback.py",     "DEF-HIR-DROP-NULLSTMT-01 / DEF-HIR-ADMIT-EARLYRET-01 回归锁（矩阵 #105 / #106：C 前端 IR 路径 lowering 失败必须整函数回退模式 0、回退只发生在准入层——17 例失败形态（后续实参是值位置的普通赋值；W2.2-S3 之前靠字符串字面量）+ 22 例对照（含 S3 之后可降的 17 种字符串形态）+ 准入层 71 例（四种语句去向 × 八种实参形态）；VM 对宿主 + HIRFN 回退钉 + 与模式 0 逐字节相同 + HIRFB 归零；发射前结构校验；--red 十变异必红；基线 #105 114 PASS / 42 FAIL、#106 211 PASS / 46 FAIL）", False, None),
    ("hir_float.py",        "W2.2-S18 FLOAT 双轨锁（RFC-M4-05：28 个目标函数 = FLOAT 34 − 6 _Complex；W4.1d A1 后 6 个 _Complex 形态已迁 tests/cc_complex.py 显式拒绝锁并从矩阵移除；28 个 HIRFN=1 准入钉；24 个矩阵形状 + 2 个语料整文件两轨 .trv 逐字节相同且 VM 退出码 = 宿主/目标期望；--red 准入退回 B 红 + H_FBIN FMUL→FADD 值变异 A 红）", False, None),
    ("hir_enum_shadow.py", "DEF-ENUM-SHADOW-01 枚举常量遮蔽三列红锁（W4.1d A 轨：enum 常量是普通标识符、内层同名变量/形参/typedef/constexpr 遮蔽——is_enum_const_visible 过滤 parse_primary/named_const 两处查找；8 形态宿主/模式0/IR 三列退出码 + 两轨逐字节；--red 两变异）", False, None),
    ("hir_enum_vla.py", "W4.1d A-2 enum-VLA 三列红锁（RFC-M4-07 最窄规则：维度恰是一个当前可见的枚举常量 → 定长，C11 6.6p6；6 目标函数 HIRFN=1 + 两文件两轨逐字节 + 11 形态矩阵（7 定长/4 边界）+ D 锚点；--red 两变异）", False, None),
    ("hir_agginit.py",      "W2.2-S19 AGGINIT 三列红锁（36 个 solo 真 AGGINIT 目标 HIRFN=1 + 1 个 A1 拒绝钉 = 90_reject_complex（两轨非零 + UNSUPPORTED: _Complex + 不产物；5 复合字面量已由 S22 锁接管）；4 类形态矩阵 × 9 格（聚合体拷贝赋值 N_INDEX/N_DEREF、声明拷贝 N_DEREF/N_INDEX、初始化列表浮点→_Bool、聚合体三目声明）：宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + f HIRFN=1；目标文件两轨字节钉（cc/cc.c 只测 mode1 HIRFN，字节恒等归 hir_general_c）；改前基线 28 PASS/45 FAIL（36 目标 + 9 形态 B 段必红）；--red 准入退回 B 红 + H_S_COPY 拷贝长度置 0 A 红）", False, None),
    ("hir_static.py",       "W2.2-S20 真 static 三列红锁（7 目标：aggregate_init.c:sh_static_designated、string_init.c:sh_uchar_member、cc/cc.c:regname/tok_desc/lower_function_now/tfparse_selftest/main；形态 8 格覆盖静态结构体/取址/1D+2D 静态数组实参/静态结构体数组/静态标量实参+自增/静态初始化表达式/文件作用域 static；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；cc/cc.c 只测 mode1 HIRFN；改前基线 13 PASS/12 FAIL（7 目标 + 5 形态 B 段必红）；--red 3 准入变异 B 红 + 成员偏移值变异 A 红）", False, None),
    ("hir_stmt.py",         "W2.2-S21 STMT goto/具名标签三列红锁（9 目标：type_whitebox/cc/type parse_suffixes、asm_layout rl_fc、cc/cc parse_suffixes/pp_process/parse_decl/parse_decl_simple_adt/struct_def_semi/parse_program；8 形态 goto_forward/goto_loop/label_nested/goto_block/goto_two_sources/label_at_end/goto_inside_if/goto_switch；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；cc/cc.c 只测 mode1 HIRFN；改前基线 11 PASS/17 FAIL；--red 准入/降低 B 红 + 跳转漏发/重发 A 红）", False, None),
    ("hir_complit.py",      "W2.2-S22 COMPLIT 复合字面量三列红锁（9 目标：6 个 corpus 复合字面量函数 + matrix aggregate_init sh_compound_literal + declarator sh_static_param/sh_qualified_array_param；10 形态标量/转换/取址/循环/结构体/设计器/数组参数/字符串/嵌套/指针；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；改前基线 17 PASS/19 FAIL；--red 准入/降低 B 红 + 初始化丢失/漏发 A 红）", False, None),
    ("hir_volatile.py",     "W2.2-S23 VOLATILE 三列红锁（5 目标全部在 tests/matrix/type_qualifier.c：sh_volatile_local/sh_volatile_struct/addv/sh_const_volatile_ptr/sh_volatile_agg_read；9 形态 volatile 标量/结构体/局部自增/指针读/聚合体/多初始化/复合赋值/负值/指针写；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；改前基线 10 PASS/14 FAIL；--red 3 准入退回 B 红 + 落栈装载清零值变异 A 红）", False, None),
    ("hir_variadic_def.py", "W2.2-S24 VARARG 定义三列红锁（4 目标变参函数定义：cc/cc.c:cx_errorf、cc/stdio.c:printf、cpp/c/cpp_ir_emit.c:ir_emit_line、cpp/c/cpp_frontend_core.c:lo_printf；10 形态变参定义 va_sum_loop/va_types/va_ptr_deref/va_reinit/va_str_len/va_call_arg/va_expr/va_cond_break/va_return_direct/va_ternary；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；改前基线 13 PASS/14 FAIL；--red 3 准入退回 B 红 + 2 值变异 A 红）", False, None),
    ("hir_incdec_member.py", "W2.2-S25 INCDEC 嵌套成员左值三列红锁（1 目标 cc/cc.c:hirl_remap_slots + 8 形态 dot_chain_postinc/dot_chain_preinc/local_dot_chain_post/global_dot_chain_post/dot_chain_incdec_loop/nested_post_used/dot_chain_three_level/dot_chain_prefix_used；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；改前基线 8 PASS/9 FAIL；--red 准入退回 B 红 + H_MEMBER 偏移值变异 A 红）", False, None),
    ("hir_other.py", "W2.2-S26 OTHER 7 三列红锁（7 目标：33_bool main / 93_bitint main / aggregate_init sh_bnd_static_negative_zero / c23 sh_bitint_small / declarator sh_multi_declarators / cc/cc.c hv_const_ok / cc/hir.c hv_const_ok + 16 形态 bool 自增/bitint/负零真值三目/局部数组取址/嵌套成员取址；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；改前基线 23 PASS/22 FAIL；--red 5 准入退回 B 红 + 3 值变异 A 红）", False, None),
    ("hir_general_c.py",    "W1.6「一般 C」双轨常态门禁（编译器自身源码 + 语料：tests/corpus、tests/matrix、cc/*.c、cpp/c/*.c 共 128 份、模式 0 可编 114 份 / 2,270 函数，自举包含路径按对象文件两轨编译——0 崩 / 无模式 0 没有的诊断 / HIRFB 归零 / 两轨 .trvo 逐字节相同；唯一例外走精确到函数的白名单 + VM 值探针（回到相同 = XPASS 即撤条）；IR 路径函数占比棘轮 ≥ 67.1%（W1.6 首测 30.3%，W2.2 每片落地后抬到实测值）；模式 0 不可编的 14 份单列不计入；--red 四注入必红：回退 #103 修复 / 重开 #106 准入漏洞（叠加「字符串字面量降不下去」——W2.2-S3 之后扫掠面上单独重开不再产生 HIRFB） / 关掉 IR 路径 / 假白名单条目）", False, None),
    ("hir_word_scalar.py",  "W2.2-S1 字标量口径三列锁（C 前端 IR 路径的准入判据放宽到 short / unsigned short / unsigned / long / unsigned long / long long / unsigned long long：7 种被放宽的类型 + int、枚举两个对照 × 17 形态 = 135 格，宿主 clang / TRV_HIR_EXPR=0 / =1 三列退出码实跑 + HIRFN 防真空；--red 五变异必红：退回字标量口径 / ++-- 左值名单退回 / 值位置复合赋值左值名单退回 / 除法丢无符号性 / 比较丢无符号性；落地前基线 699 PASS / 107 FAIL）", False, None),
    ("hir_cond_unsigned.py", "W2.2-S2 条件位无符号比较三列锁（C 前端 IR 路径放行条件位置的无符号比较：if / if-else / while / for / do-while / 值位置三目 / 嵌套三目 / && 与 || 的操作数 / 取反与括号 / 表达式与常量操作数 / 混合符号性 / 负 raw 的相等 / 循环体内嵌条件 / 无符号倒数 / 三目条件带表达式 / 裸真值 / for 步进——4 种无符号类型 + int、long 两个对照 = 102 格，宿主 clang / TRV_HIR_EXPR=0 / =1 三列退出码实跑 + HIRFN 防真空；--red 四变异必红：装回 hir_cond_tree_ok 拒绝 / 装回三目拒绝 / hr_brfalse 恒有符号 / hr_brtrue 恒有符号；落地前基线 548 PASS / 60 FAIL）", False, None),
    ("hir_str_literal.py", "W2.2-S3 字符串字面量三列锁（C 前端 IR 路径放行字符串字面量：hr_lower 加 N_STR → H_SYM，符号名 __strocc_<出现下标> 与旧路径叶子同形；字符串在表达式里的 22 种出现位置——非变参函数的实参 / 实参且带下标 / 赋给指针局部 / 声明初始化 / 被调函数返回字面量再取下标 / 字面量直接下标（常量与变量）/ 解引用 / 三目两臂 / 嵌套调用 / 求和 / 转义序列 / 空串 / 经指针变量 / 同文两处 / __func__ / 多实参 / 经一层转调 / 条件里比长度 / 循环逐字符 / 强转 / 赋给结构体成员，宿主 clang / TRV_HIR_EXPR=0 / =1 三列退出码实跑 + HIRFN 防真空；--red 三变异必红：退回放行 / 降低分支返回空 / 出现下标错一位；落地前基线 110 PASS / 22 FAIL）", False, None),
    ("hir_arr_member.py", "W2.2-S6 成员基址是下标元素（含 S5 &arr[i]）三列锁（C 前端 IR 路径放行 arr[i].f 读写与 &arr[i]：取址语境判据 hir_index_addr_ok（元素字标量或 struct/union）+ hir_expr_tree 点号基址 / hir_assign_stmt_ok 成员赋值基址收 N_INDEX（返回序号守恒）；降低侧 hr_index_addr 收聚合体元素、hir_lvalue_addr / hr_lower（N_MEMBER 值读 / N_ADDR）接 N_INDEX 基址；16 格形态矩阵（arr[i].f 读写 10 + &arr[i] 6）× 宿主 clang / 模式 0 / IR 三列退出码实跑 + HIRFN 防真空；真变体实测 +108（IR 1,538 → 1,646，两轨按函数字节相同 1,645 / 不同 1 为既有白名单差、新翻转 0 不同）；落地前基线 80 PASS / 16 FAIL（B 段 0/16）；--red 三组六变异必红：准入收回 ×3 / 降低返回空 ×2 / 成员偏移 +9 ×1）", False, None),
    ("hir_arr_2d.py", "W2.2-S8 数组型成员 / 二维下标三列锁（C 前端 IR 路径放行值语境里的数组型表达式与二维下标：判据 hir_arr_val_ok（字标量，或元素本身是数组）替换 hir_expr_tree 的 N_VAR 局部数组退化 / N_DEREF / N_INDEX 元素 / N_INDEX 局部·全局数组基址 / N_MEMBER 字段类型（站点 #14/#33/#35/#39/#42/#51）与 hir_call_fast_ok 的局部·全局数组实参（#14 / 全局分支）；取址判据 hir_index_addr_ok 与 hr_index_addr 收 TY_ARRAY 元素（&a[i] 行地址 / 二维缩放）；降低侧 N_DEREF（→ rwcopy 包装 = addr_of 的 N_DEREF）、N_INDEX（→ H_INDEX 地址 + H_CONV NONE 退化为 ptr(元素)）、N_MEMBER（→ H_MEMBER 地址 + H_CONV NONE 退化）；20 格形态矩阵（二维下标 8 + 数组型成员 6 + 指向数组的指针 6）× 宿主 clang / 模式 0 / IR 三列退出码实跑 + HIRFN 防真空；真变体实测 +93（IR 1,647 → 1,740，两轨按函数字节相同 1,739 / 不同 1 为既有白名单差、新翻转 0 不同）；落地前基线 100 PASS / 20 FAIL（B 段 0/20）；--red 三组九变异必红：准入收回 ×5 / 降低返回空 ×3 / 行退化类型错 ×1；局部数组初始化（ARRDECL / hir_decl_stmt_ok#9）仍后置）", False, None),
    ("hir_cmpnd_bitop.py", "W2.2-S9 值位置复合赋值/赋值 + 位运算三列锁（C 前端 IR 路径放行位运算与值位置赋值：hir_expr_tree N_BIN 白名单收 & | ^ << >>（站点 NONBIN#64）；H_BIN 表达式私有码 -5(TAND/-6(TOR) + 既有 XOR/SHL/SHR，发射器镜像 eval_bin 的三条本征指令与常量移位 emit_shl_k/emit_shr_k；hir_assign_stmt_ok 三处复合判据改为「复合形态须有 __cmpd 槽」（站点 COMPOUND#8/#18/#23）+ hr_compound_node 生成 H_BIN 复合节点（sub=-3/-4/-105..-112，u.slot=strsym）镜像 eval_store 地址一次通道；hir_compound_val_ok#2 改 hir_assign_val_ok（值位置普通赋值准入）→ H_BIN sub=-7，hr_emit_assign_val 镜像 eval_store 的 N_ASSIGN 目标驱动捷径 + 通用存储；34 格形态矩阵（位运算 15 + 语句位置复合赋值 8 + 值位置赋值 11；18 个三值本征格不对宿主比对只比模式 0/IR/三值期望）× 三列实跑 + HIRFN 防真空；真变体实测 +40（IR 1,741 → 1,781；落地后含新助手 1,788 / 2,290 = 78.1%，两轨按函数字节相同 1,787 / 不同 1 为既有白名单差、新翻转 0 不同）；落地前基线 152 PASS / 34 FAIL（B 段 0/34）；--red 三组九变异必红：准入收回 ×3 / 降低返回空 ×3 / 值变异 ×2；hir_dual 七条复合赋值回退钉改判启用；hir_fallback 失败源换班到数组复合字面量）", False, None),
    ("hir_call_misc.py", 'W2.2-S10 调用杂项三列锁（C 前端 IR 路径放行三类调用形态：hir_call_fast_ok#7 函数指针变量裸名调用改判 hir_via_var_ok（hir_fn_defined 已定义函数名优先，否则局部/全局指针变量作被调对象走间接通道）；#9 实参上限 8→64（>8 实参进参数块，sret 占 a0 后窗口 7）；#16.2 函数名作实参增 is_known_fn 分支（函数指针退化，H_SYM 同形）；hr_lower N_CALL 动态实参/形参表（>8 在 HIR arena 分配，笔影 8）+ via_var 被调值节点（局部 H_LOCAL / 静态·全局 LOAD(H_SYM)）标 sub=1；H_CALL 发射器补 nreg=8-(sret?1:0)、fast 加 nargs<=nreg、慢路径 need_block 加 nargs>nreg（含 sn<0）与只装载前 nreg 个参数；16 格形态矩阵（>8 实参 9 格：9 常量/9 局部变量/9 含嵌套调用/12 实参/33 实参/9 实参+sret/9 实参含 char/9 实参含指针/函数指针变量 9 实参；函数指针变量·函数名实参 7 格：局部初始化/局部赋值/表达式两次调用/全局变量/形参经 apply/形参经 apply2/函数名作实参且被调不调它）× 宿主 clang / 模式 0 / IR 三列退出码实跑 + HIRFN 防真空；真变体实测 +49（IR 1,790 → 1,841；含 2 个新助手自身走 IR，1,841 / 2,294 = 80.3%；翻转 49 + helpers 2 = +51；两轨按函数字节相同 1,840 / 不同 1 为既有白名单差、新翻转 0 不同）；落地前基线 80 PASS / 16 FAIL（B 段 0/16）；--red 三组五变异必红：准入收回 ×3 / 降低返回空 ×2 / 值变异 ×2（need_block 门、间接 JALR 目标））', False, None),
    ("hir_char_cast.py", "W2.2-S10.5 UNKNOWN 卫生 + (char) 窄化三列锁（诊断发现：cpp/c/port/string.h 缺 strdup 原型——cpp/c/port_tcc/string.h 与 port_rt.c 都有；cc/*.c / cpp/c/*.c 里大量调 strdup 的函数被 hir_call_fast_ok#8 的 is_known_fn 拒收（UNKNOWN 108 中 98 个体内有 strdup），补 char *strdup(const char *) 原型后探针实测 +79（IR 1,841 → 1,920 = 83.7%）；新翻转 cpp/c/cpp_lexer.c::cpp_lex 暴露既有 IR 隐藏缺陷：legacy eval_cast 对目标 TY_CHAR 无条件 mod 243，HIR 对 char 系等宽源与指针源分类为 NONE/PTRINT、发射器透传少 REMU 243；修法 cc/cc.c hr_lower N_CAST 对目标 TY_CHAR 的 NONE/PTRINT 改落 H_CONV_TRUNC + X1 cpp_ir_expr.c ir_conv_kind 镜像；15 格：char/unsigned char/signed char/_Bool × return/局部初始化/算术 3 形态 + short/int 对照 + strdup 原型格，宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；HEAD 93 PASS / 13 FAIL（12 格字节差 + strdup B），落地 106 / 0；--red 撤改判行 12 格字节红）", False, None),
    ("hir_member_chain.py", "W2.2-S11 MEMBER 链三列锁（C 前端 IR 路径放行点号成员基址是箭头成员/调用结果、union 基址与聚合体成员值：hir_dot_chain_ok 泛化为箭头成员基址（指针指向 struct/union、hir_expr_tree 基址、字段存在）与返回聚合体的 N_CALL 基址（call_fast_ok）、dot 基址 local/global struct/union 与 N_MEMBER 递归；hir_expr_tree N_MEMBER 点号基址收 N_MEMBER 任意箭头或 N_CALL（经 hir_dot_chain_ok）、基址类型收 TY_STRUCT/TY_UNION、字段值收 hir_arr_val_ok 或 hirl_is_rec；hir_assign_stmt_ok/hir_assign_val_ok 点号成员基址同样放宽；hir_lvalue_addr 成员分支箭头基址收 struct/union、点号链收任意 N_MEMBER 与 local/global struct/union；hr_lower N_MEMBER 点号基址收任意 N_MEMBER 与 N_CALL，聚合体成员值不走 hir_load 而返回 H_MEMBER 地址节点（ty=成员聚合体类型，镜像 legacy eval_r 的 pa））；12 格形态矩阵（arrow_dot_read/write/compound/nested、union_member、union_ptr_arrow、record_member_arg、union_record_member、call_result_member/chain + 2 对照）× 宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN 防真空；真变体实测 +49（IR 1,920 → 1,969 = 85.8%；cc/*.c +36、cpp/c/*.c +9、tests/corpus +4；新翻转 0 字节不同，既有白名单 1）；落地前基线 74 PASS / 10 FAIL（B 段 2/10）；--red 三组四变异必红：准入收回 ×3 / 值变异 ×1（成员偏移 +9））", False, None),
    ("hir_void_cast.py", "W2.2-S12 (void) 丢弃强转三列锁（C 前端 IR 路径放行 `(void)expr` 强转：hir_expr_tree N_CAST 第一个 return 条件并入目标 TY_VOID（返回 child 表达式树判据，return 条数守恒）；hr_lower N_CAST 目标 TY_VOID 直接返回 child 节点不建 H_CONV；15 格形态矩阵（`(void)0`/局部/调用 int 与 void/二元/赋值/解引用/下标/三目/sizeof/成员/嵌套强转/指针/循环体 + 对照），宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；HEAD 91 PASS / 14 FAIL（B 段 1/15）→ 落地 105 / 0；真变体实测 +39（IR 1,969 → 2,008 = 87.5%；cc/*.c +20、cpp/c/*.c +19；新翻转 0 字节不同、既有白名单 1）；--red 两组两变异必红：准入收回 ×1 / 降低建 ILLEGAL H_CONV ×1）", False, None),
    ("hir_incdec_mem.py", "W2.2-S13 非变量左值 ++/-- 三列锁（C 前端 IR 路径放行解引用/下标左值 ++/--：hir_incdec_lv_ok 末条改 hir_incdec_mem_ok（N_DEREF：对象 int/char/ptr/lint_t 非 volatile、源指针 hir_expr_tree；N_INDEX：同类型 + hir_index_addr_ok）；降低侧 N_DEREF 左值包 H_BIN sub=-2 rwcopy（镜像 addr_of(N_DEREF)）；H_INCDEC/H_S_EVAL 发射器补 H_INDEX 与 rwcopy 地址分支（load_mem/ADDI/store_mem，前置 bitint/bool 归一；后置返旧值）；H_S_EVAL 识别 H_INDEX/rwcopy；13 格（解引用后置/前置语句与值位置、-- 两次、下标语句/值位置、char 解引用、指针-指针对象缩放、指针下标 char、变量下标、普通变量对照）× 宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；HEAD 79 PASS / 12 FAIL（B 段 1/13）→ 落地 91 / 0；真变体实测 +21（IR 2,008 → 2,029 = 88.4%；cc/*.c +14、cpp/c/*.c +7；新翻转 0 字节不同、既有白名单 1）；--red 三组六变异必红：准入收回 ×3 / 地址分支 ×1 / H_S_EVAL 退化与指针对象步长 ×2）", False, None),
    ("hir_implicit_call.py", "W2.2-S14 无原型（隐式声明）调用与未知返回类型缺省 int 三列锁（C 前端 IR 路径：call_ret_adt 为空时按 int 放行（hir_call_fast_ok#10 不再因 !rt 拒收；hr_lower N_CALL 的 fty 补 type_basic(TY_INT)）；无形参表（pa=NULL）不再在 #11 拒收，实参形态由后续数值/变量/表达式分支逐条判定；未知非 syscall 被调方不再在 #8 拒收（C89 隐式声明直发符号 JAL）；跨 TU 隐式调用 11 格（常量/局部变量/表达式/char 二元/除法/4 实参/char 实参/指针实参/9 实参/条件/嵌套调用）+ syscall 无原型 4 格（write 字面量/局部字符数组/语句丢弃/与隐式调用混算）+ 已知原型对照 1 格；宿主 clang（-Wno-error=implicit-function-declaration）/ 模式 0 / IR 三列退出码 + 两轨 .trvo 逐字节 + HIRFN；HEAD 97 PASS / 15 FAIL（B 段 1/16），真变体实测 +22（IR 2,030 → 2,052 = 89.4%，回退 265 → 243；cc/*.c +17、tests/corpus +4、cpp/c/*.c +1；新翻转 0 字节不同、既有白名单 1）；--red 两组四变异必红：准入收回 ×3（B）/ 降低缺省类型改 unsigned ×1（A 字节差））", False, None),
    ("hir_static_local.py", "W2.2-S15 静态局部变量（hoist 全局区存储）三列锁（C 前端 IR 路径：static 声明在 hir_decl_stmt_ok 跳过（hoist 后无 dinit、初值归 Global）；hir_expr_tree N_VAR 静态标量/数组退化、N_ADDR/N_INDEX 静态局部、hir_assign_stmt_ok 静态左值走全局口径；hr_lower N_VAR 静态标量 → H_LOAD(H_SYM)、静态数组 → H_SYM（指针到元素），hr_lower N_ADDR / hir_lvalue_addr / hr_index_addr 静态局部地址 → H_SYM；14 格（static 标量 6 + 静态数组/字符串表 7 + 普通局部对照 1），宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；真变体实测 +23（IR 2,052 → 2,075 = 90.4%，回退 243 → 220；cc/*.c +18、tests/matrix +5，corpus/cpp 不变；新翻转 0 字节不同、既有白名单 1；静态聚合体 struct/union 局部暂留回退，hir_dual 加 local_static_struct_fallback 钉）；HEAD 85 PASS / 13 FAIL（B 段 1/14）→ 落地 98 / 0；--red 两组五变异必红：准入收回 ×3（B）/ 降低静态标量返址与数组基址用局部名 ×2（A））", False, None),
    ("hir_agg_array.py", "W2.2-S16 聚合体数组元素与聚合体左值赋值三列锁（C 前端 IR 路径：数组退化基类型收 struct/union（hir_call_fast_ok 局部/全局数组实参、hir_expr_tree N_VAR 局部数组表达式）；hir_assign_stmt_ok 的 N_INDEX/N_MEMBER 左值类型收聚合体并走 hir_agg_copy_rhs_ok；hir_expr_chain_lower 聚合体整块拷贝目标补 N_INDEX/N_MEMBER（hir_lvalue_addr → H_S_COPY）；11 格（聚合体数组实参 4：局部/全局 struct 数组、union 数组、数组退化赋给指针 + 下标赋值 3：局部 struct 右值/聚合调用右值/指针下标 + 成员赋值 3：dot/arrow/聚合调用右值 + 普通标量数组对照 1），宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；真变体实测 +25（IR 2,075 → 2,100 = 91.5%，回退 220 → 195；cc/*.c +10、tests/corpus +8、tests/matrix +1、cpp/c/*.c +6；新翻转 0 字节不同、既有白名单 1）；HEAD 67 PASS / 10 FAIL（B 段 1/11）→ 落地 77 / 0；--red 两组七变异必红：准入收回 ×5（B）/ 拷贝尺寸减半与成员偏移丢失 ×2（A））", False, None),
    ("hir_local_init.py", "W2.2-S17 本地数组/聚合体初始化三列锁（C 前端 IR 路径：hir_decl_stmt_ok 对非 volatile spilled N_INITLIST 经 hir_init_list_ok 准入、char 数组 N_STR 准入；hir_tree_lower N_DECL 用 hr_init_build 镜像 legacy gen_stmt N_DECL / gen_init_at：H_S_STORE 私有 sub=2 标量偏移存 / sub=3 整对象逐 byte 零填 / sub=4 char 数组字符串逐字符拷入 / sub=5 聚合体整块拷贝，发射器同 TDN/寄存器序；H_CONST sub=-1 作乘数补 legacy mul_const_into 削减；14 格 = char 字符串/char 列表/int 列表/指定器零填/表达式元素/结构体位置/嵌套结构体/union/结构体内 char 数组/字符串指针数组/二维数组/循环累加/结构体整体源/普通标量对照；宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN；真变体实测 +92 既有函数（另新增 4 助手：hr_init_add/hr_init_dummy0 走 IR、hir_init_list_ok/hr_init_build 回退）：函数 2,295 → 2,299，IR 2,100 → 2,194 = 95.4%，回退 195 → 105；tests/matrix +41、cc/*.c +34、cpp/c/*.c +10、tests/corpus +7；2,194 个 IR 函数两轨全同、既有白名单 decl_container_init 差也清除；HEAD 85 PASS / 13 FAIL（B 段 1/14）→ 落地 98 / 0；--red 两组五变异必红：准入收回 ×2（B）/ sub2 丢值、sub4 串长置 0、sub5 拷贝长置 0 ×3（A））", False, None),
    ("hir_arrdecay_arith.py", "DEF-HIR-ARRDECAY-SCALE-01 数组名指针算术缩放三列锁（矩阵 #109：C 前端 IR 路径上局部数组名退化成的地址节点带 ptr(元素) 而不是 ptr(数组)——指针 ± 整数的缩放 / 被减数在左的指针差 / 以它为地址的存储宽度三个消费点；11 种元素类型 × 15 形态 + 7 对照 = 172 格，对照含 5 个真·指向数组的指针（2-D 全局数组的行指针、int (*p)[4] 局部）必须仍按整个数组缩放，宿主 clang / TRV_HIR_EXPR=0 / =1 三列退出码实跑 + HIRFN 防真空；--red 四变异必红：退化类型退回 ptr(数组) / T11 放行子句删除 / 指针 ± 整数不缩放 / 指针差不除；落地前基线 740 PASS / 292 FAIL）", False, None),
    ("hir_variadic_call.py", "W2.2-S4 变参调用三列锁（C 前端 IR 路径放行「调用变参函数」：准入去掉变参拒绝；变参位置的落位类型取实参自身类型经缺省实参提升（fn_fixed_nparams + hir_call_arg_adt，准入 / 降低同口径）；发射器对变参被调方强制慢路径并布置参数块基址 t6——t6 不设或实参没进参数块，被调方 va_arg 读到垃圾；变参调用在调用函数里的 26 种出现位置——常量实参 / 不带变参实参 / 一个 / 最后一个 / 第一个 / 语句位置的 void 调用（经全局计数器观察）/ 局部变量 / 表达式 / 指针实参 / 取地址实参 / 占满寄存器窗口（8）/ 嵌在定参外层调用里 / 嵌在变参外层调用里 / 算术表达式里 / 循环里 / 条件里 / 被调方只有前置原型 / char·short·unsigned 实参（缺省实参提升）/ 全局变量实参 / 两个不同的变参被调方 / 三层深 / 运行库的 snprintf / char·short 局部作变参实参 / 局部数组名作变参实参 / 负值 signed char·short 局部作变参实参 / char·short 的算术表达式作变参实参，宿主 clang / TRV_HIR_EXPR=0 / =1 三列退出码实跑 + HIRFN 防真空；--red 三变异必红：装回变参拒绝 / 不布置 t6 / 不强制慢路径（第一稿里的「变参位置不做缺省实参提升」实测抓不到——落位类型不进发射器——已从变异集拿掉）；落地前基线 131 PASS / 26 FAIL）", False, None),
    ("hir_ptr_cmp.py", "DEF-HIR-ICMP-PTRGT-01 指针比较作值三列锁（矩阵 #110：C 前端 IR 路径上两个指针的 `p > q` 作值时被按指针差发射——hr_emit_ptrarith 只看 n->sub 不看 n->op，ICMP 的 H_CMP_GT 与 BIN 的 H_OP_SUB 同值；比较结果当值用的 10 种位置——return 真 / 假、算术操作数、赋值右值、`!` 的操作数、`&&` 的操作数、`||` 的操作数、表达式操作数、包了一层比较的循环条件、全局指针，× 5 种被指向类型（char / int / 单字段结构体 / 双字段结构体 / void）= 49 格 + int 专属 1 格（与空指针常量比）+ 34 对照（值位置 <= < > >= == != 各真假两方向、条件位置 if / while / for / 三目、整数比较、指针差与指针 − 整数、指针的复合赋值 / ++ / -- 含全局左值），宿主 clang / TRV_HIR_EXPR=0 / =1 三列退出码实跑 + HIRFN 防真空；--red 五变异必红：守卫删除 / 守卫连带排除指针差 / 比较表 GT 发成 < / 比较表 EQ 发成 != / 复合赋值合成读节点丢对象类型；落地前基线 404 PASS / 100 FAIL）", False, None),
    ("lex_escape.py",       "DEF-LEX-ESCAPE-01 字面量转义序列四列锁（矩阵 #107：trirv_cc 词法层解字面量里的转义只认 \\n \\t \\r \\0（字符字面量多认 \\\\ \\'），其余一律取反斜杠后那个字符本身、不给诊断——字符串里的 \\xHH / 八进制 / \\a \\b \\f \\v 与字符字面量里的 \\a \\b \\f \\v 静默错值、'\\x41' '\\101' 响亮拒收；词法层在模式 0 / IR 路径的上游所以两条路同错；字符串 21 格（十六进制 / 八进制 / 简单转义 / 全转义串的字节数与字节和 / sizeof / 全局数组初始化 / 比较 / 扫描循环）+ 字符字面量 13 格（\\x、八进制、简单转义、\\?、\\\"、switch 标签、与字符串里的同值、字符数组初始化）+ 对照 14 格（今天就是对的四对简单转义、\\\\ \\' \\\"、普通字符、未知转义取字符本身），宿主 clang / TRV_HIR_EXPR=0 / =1 / 自举列（guest 里的编译器编每一格再跑）四列退出码实跑——自举列专抓「宿主对、guest 错」：修复第一版用 &0xff 截断，三列全绿而 guest 上 \"\\x41\" 解成 9；--red 七变异必红：简单转义表丢 \\v / 八进制按十进制累积 / 十六进制只取一位 / 字符串分支不走共用助手 / 字符分支不走共用助手 / 两处截断改回 &0xff（宿主三列仍全绿、自举列必红）；落地前基线 256 PASS / 80 FAIL，修后 336 / 0）", False, None),
    ("hir_survey_tool.py",  "W2.2 前置：回退阻塞探针 tools/hir_fallback_survey.py 的新鲜度锁（扫掠面 = G-HIR-DUALTRACK 全表去掉 cc/cc.c，共 127 份 / 1,322 函数——工具扫掠面 = 门禁扫掠面、探针判定 = 参考编译器、拒绝点全部登记且锚原文相符、降低族拒绝 0；防真空 ≥ 1,050 函数 / 360 回退 / 35 个不同拒绝点；模式 0 不可编的 14 份单列；不挡路的登记表 NONBLOCKING（hir_self_update_ok#5 / #10）按数据核两个方向、每个回退函数都还有真实卡点、BITOP 一类只剩真位运算 ≤ 8（实测 4；修正前小扫掠面 107）；--relax 按类软放行全片一轮自洽（会翻 ≥ 120，实测 158 / 仍卡 252 / 准入拒绝 410）；探针构建带仓库自带的 stdckdint.h 入口（-H 核对）；--red 九注入必红：删一条登记 / 改一条锚原文 / 塞一条降低族拒绝 / 塞一个裁决不一致文件 / 改扫掠面 / 退回一条不挡路的登记 / 软放行读数塞真实卡点或撤掉放行 / 坏规格被拒 / 去掉入口目录）", False, None),
    ("test_script_paths.py", "测试脚本路径纪律（用户 2026-12-21 补充约束二：脚本不往仓库外写文件——A 运行期钉：import _bootstrap / _build_cache 后 tempfile 与 TMPDIR 都在仓库 tmp/、子进程继承、不带 dir= 的 mkdtemp 落在 sys_tmp；B 静态判据覆盖全部受控 .py（354 个）：建临时文件的 64 个 / 219 处调用全部已钉、无系统临时目录字面量、无 expanduser，例外表与登记针对数据校验；C 写守卫（审计钩子先于动作拦下仓库外的写）下的落位：旧式写法被拦、unity_deps 取变体树自带的转发头 / 没有才退回仓库、主树闭包不变、selfhost_heap / heap_phase_probe / hir_fallback_survey 的落位不逃逸；D pre-push 写日志前先建 tmp；修前 5 / 11；--red 十二注入必红）", False, None),

    ("hir_selftest.py",     "M3-06 构造层自检（带宏构建 17/0；默认构建不含自检）", False, None),
    ("float_e2e.py",        "TF 浮点编解码 144 项",     False, None),
    ("float_isa_e2e.py",    "F 扩展指令双VM差分 39 项",  False, None),
    ("fma_e2e.py", "ADR-63 长指令前缀 + FMA 8 条（4 变体×5 舍入×2 精度，PyVM/CVM 逐位）", False, None),
    ("float_arith_fuzz.py", "TF40 精确算术 fuzz 3000 对", False, None),
    ("float_grid.py",       "TF40 全域网格矩阵 39 例（T5/F5；五类：极小/极大指数差 9+9、边界舍入 6、连续累乘 6、符号翻转 9；add/sub/mul/div/sqrt/cmp 逐 trit 对拍；--red 变异真生效自检）", False, None),
    ("cc_float_type_sep.py", "B1 类型分离锁 16 项（解封批2-A：类型归语义层 TY_FLOAT/DOUBLE/LDOUBLE 与整数互斥、记录字不设浮点位 type_src 0..3、F 指令靠 opcode 19/20/21 + funct、tri-tcc 冻结 ADR-17、宿主列 c23；--red 六变异真生效自检）", False, None),
    ("cc_freg_emit.py",     "B3-1 freg 发射原语锁 22 项（地基：emit_frr 只接 F 算术 op=19/freg 0..31/非法不产记录、6 组边界寄存器号机器码与 isa.encode 逐位一致、18/18 自检、调用面封闭不进 eval_bin、B3-3b 值域包装经 fidx 转调仍封闭；--red 四变异真生效）", False, None),
    ("cc_fmem_move.py",     "B3-2 F 访存搬运锁（emit_flw/emit_fsw 混合编号 freg↔整数地址/非法不产记录、FLW/FSW 四档 8 组机器码与 isa.encode 逐位一致、rec_encode FSW S 型分支、26/26 自检、调用面封闭保 float_guard 载体豁免、B3-3b 搬运包装经 fidx 转调仍封闭；--red 五变异真生效）", False, None),
    ("cc_tf40_enc.py",      "B3-3a 浮点字面量 TF40 编码锁（binary64 位模式→45-trit raw 纯整数 TriBn 精确舍入、与 FloatFormat.encode 22 例逐位一致、自举无浮点运算、调用面封闭不动词法拦截；--red 四变异真生效）", False, None),
    ("cc_fval_domain.py",   "B3-3b freg 值域设施锁（整数0..31/freg虚拟号64..95混合编号判据、8槽分配器满池拒否与复用、算术搬运FCVT/F比较四类包装只接fval混用即拒、14组机器码与isa.encode逐位一致（B4-a 加 FEQ/FLT/FLE 3 组）、55/55自检（+12=C组3×2+6逆例）、调用面封闭不进eval/lex；--red 五变异真生效）", False, None),
    ("cc_float_literal.py", "B3-4/U1-0 浮点常量折叠切断防御锁（eval_bin 强度削减前按 expr_type_adt 判 nm/vr 浮点即切断、判据在 mul_chain_cost 前、整数折叠路径保留、5 白盒自检+整数行为不回归；--red 四变异命中判据）", False, None),
    ("cc_float_parse.py",   "B3-4/U1-1 浮点字面量三进制原生解析锁（十进制文本→TF40 raw 纯整数走位、无 binary64/IEEE754、15组固化期望由共享判据 tests/_tf40_dec.py 复算、S1–S8 复用同构锁、三缺口解封；--red 七变异真生效）", False, None),
    ("declit_unit.py",      "B4.5-0′ 浮点字面量内核白盒单元测试（cc/declit.c：大数原语 / 窗口乘法链不变量 / 带误差比较 / 入口开关两版逐字节相同 / strtod 口径；gcc 严格档 + clang ASan/UBSan 两列）", False, None),
    ("cc_fparse_edge.py",   "B4.5-0′ G-FLOAT-PARSE 同构锁（S1–S8 结构判据 + W 窗口开关对拍 + E1–E26 端到端含三列 + L libc 列抽 1/4 批；--red 十二变异带产物逐字节不同前置；--full 全量 libc 列；--x 三套回归护栏；基线 12/57 真红）", False, None),
    ("cc_include_dotdot.py", "DEF-INCDOT-01 带 .. 的 include 在自举（VM 沙箱）下解析得了 13 项（合成树 + __has_include 两边产物逐字节相同 / 自举编译器在 VM 上重建 libc 的 strtod 单元 / 逃出沙箱根仍是硬错误 / pp_lexnorm 直调 21 例；--red 关掉重试必红；基线 4/13）", True, None),
    ("cc_fstatic_init.py", "B4.5-a DEF-FLOAT-STATIC-INIT-01 静态浮点初值契约锁（A 浮点目标 53 例逐 tryte / B 整数目标←浮点常量 27 例 / C 静态初值=运行期 FCVT=十进制判据 32 例 / D 折叠不了与越界 16 例响亮拒绝 / E 结构判据 10 条；期望值全部由 tests/_tf40_dec.py 现算；--red 七变异各过四前置；基线 4795732 真红 15/138）", False, None),
    ("cc_float_threeway.py", "B3-4/U1-2 浮点字面量三列对拍笔（trirv_cc三进制走位/tri-tcc ADR-17冻结口径/VM三列逐位对拍、二进制精确值+π三列一致、十进制非精确值按ADR-17登记TCC=共享判据+1表示层差异不藏XFAIL、XFAIL/XPASS归零复核；--red 变异真生效）", False, None),
    ("cc_float_arith.py", "B3-4/U2 同类型浮点算术发射笔（eval_bin按expr_type分派FADD/FSUB/FMUL/FDIV、facq取freg虚拟号64..95、FSW/FLW搬运raw↔freg、freg号>=64不进整数TPOOL、比较/真值/整浮转换仍拒属U3/U4、TF40精确raw逐位对拍；--red 变异真生效）", False, None),
    ("safety_rails.py", "ADR-57 防御性编码物理约束门禁（把MISRA C:2025/CERT C/NASA JPL规则焊成机检：R-1禁setjmp/longjmp零容忍、R-2 goto目标标签棘轮≤5、R-3 CERT MEM01-C free后同一语句不得再用指针零容忍、R-4构建告警棘轮≤2；R-6/R-7因纯文本正则假红列为待工具标定不造假门禁；--red 变异真生效）", False, None),
    ("gate_impact.py", "ADR-58 门禁改动面精准映射判据（只认『变更=tests/下单个非共享脚本』→--only 单套件；源码/type.c 因 unity 单 TU 一律回退不细分、共享 _*.py/run_all_tests.py/多脚本/子目录均回退；--red 变异真生效）", False, None),
    ("tier0_lock.py", "Tier 成员表契约锁（TIER0 契约 + TIER0⊆TIER1⊆全集、T1∩排除集=∅、无孤儿；--red 变异未注册/slow/漏注册/重复/T1 丢成员/T1 吞排除集成员）", False, None),
    ("g1_cache_lock.py", "G1 缓存正确性锁（L1a-8/L1a-9）：E 编译输出开关白名单入键+默认归一+退役开关同键；F VM 重建=内容键（同 mtime 改内容必重建、同内容改 mtime 必保留、stamp/产物缺失必重建）；--red 注入旧实现（常量键/mtime 判据）必被抓", False, None),
    ("cc_float_convert.py", "B3-4/U3 混合类型与 FCVT 转换笔（f2i走FCVT.W.T funct8向零截断、i2f走FCVT.F funct7整数位精确、混合 a+0.5 整数侧FCVT.F后FADD、fsem放行转换但比较/真值仍拦属U4、帧槽walker专判据float_conv_slot_seen、freg不进TPOOL；Fraction TF40精确oracle；--red 变异真生效）", False, None),
    ("cc_f2i_contract.py", "B4-0 赋值语句整浮转换契约笔（bug A fsem N_ASSIGN 目标节点 f?n->r:n->l 修正——原 f?n->l:n->r 在 f=0 误报 double->double；bug B eval_store 变量快路径类型不匹配跳过+通用路径与 N_NUM 快路径接 emit_fcvt_raw(i=a f2i / a=i / a='c' i2f)+farith_slot_walk N_ASSIGN 预留搬运槽；验真修正 f2i 本身正确、208 是一元负污染属B4-c；printf stdout 逐值对拍10例含减法构造负值；float_guard 负例9条据实证转出；--red 三变异真生效）", False, None),
    ("cc_fcmp_emit.py", "B4-a F 比较发射笔（emit_fcmp_v 值域包装：op白名单 FEQ/FLT/FLE op21 f2=1、rd整数0..31、fs经trv_fidx；eval_bin 值上下文比较接生产——订正前置方案 <=/>= 交换方向、<和<=不交换 >和>=交换、!= FEQ+SLTIU；fsem 比较放行落整数 return0、walker 预留搬运槽；验真订正 emit_frr 硬编码op19不可复用；printf stdout 26例对抗值对拍含负值减法/异指数1e-10/不对称方向/mixed，oracle 用 float.f_cmp 非double；float_convert/float_guard 比较负例据实证转出、fval_domain 固化表11→14条 selftest43→55；--red 六变异真生效）", False, None),
    ("cc_ftruth.py", "B4-b 浮点真值上下文笔（开工验真：if(a<b) 条件比较此前编译通过但走 gen_brfalse 整数 SLT/SUB 静默错编——if(-3<-2) 得 0 假绿；gen_brfalse/gen_brtrue 浮点 rel 复用 eval(c) 的 emit_fcmp_v 比较 0/1 按极性分支；裸真值 if/while/for/do/!/&&/||/?:/三目由 emit_ftruth 借 freg 装 a 与 +0.0 FEQ 取反得 a!=0.0；float_truth_ok 共用判据放行 fsem/fsem_stmt，switch/下标仍拒属C约束违规永久豁免；语义等价实证 TF40 raw=0唯一对应+0.0故SLTU对非零raw与a!=0.0同值，!/&&/|| 变异靠结构判据转红；printf stdout 27例含假绿负值rel/真值0.0与非0/短路，oracle=float.f_cmp；float_guard 6条真值负例+float_convert 1条据实证转出；--red 五变异真生效）", False, None),
    ("cc_trampo.py", "ARCH-TRAMPO JAL 长跳转跳板批（用户裁决 2026-12-12：imm13 越界是 TRV2 后端架构瓶颈非 B4-c 一家困境，所有固定位宽跳转 ISA 都有 trampoline；veneer-in-place：JAL 越窗在汇编层原位展开 LUI/ADDI t3 + JALR rd 绝对跳，前两词经 sym_emit SYM 段登记复用 write_trv2 既有随流重写、发射层零改动；验真四项：JALR op=6 VM 已实现/AUIPC exec=PC+immraw*3^7 无符号 2187 粒度不可负向故弃用/汇编=多轮定点+ASM_FINAL+ADR-16 弛豫成熟框架/TRVO 文本导出导入端重汇编无需新重定位；TRV2 判据槽距>199290（4×199290≤797161 密度安全），TC ±2460 近调用先行不受影响，无越界零额外代码；far 20 万语句强制越界 800096>797161 编译成功 VM=80002、near 4 万语句窗内语义不变；压缩边界 T6–T8：TRV_MAP 证实 slot=225261（2187×103）对应 packed tryte=698857（余 1204），宿主 oracle=2751246；--red 三变异（两项跳板判据 + M3 省低段槽，变异编译器和产物不同，非压缩控制仍绿））", False, None),
    ("cc_relax_fixpoint.py", "汇编定点契约锁（DEF-RELAX-01）：长分支弛豫的判距坐标与目标槽。旧计数轮边数边判，目标取上一轮标签坐标、位置取本轮计数——前向 &函数 引用首轮按 7 槽预占、次轮回缩，跟在其后的前向分支被整批误标为越窗，已标记的行又只在再次越窗时刷新目标槽，最终编出「反条件短跳 + JAL 陈旧槽」：目标在程序外是 TRV2: JAL 越界（错拒），在程序内是静默错跳。修法 = 两层定点：计数轮只数布局、标签位置逐项稳定后走判定轮（同一份坐标判越窗，本轮新标记不占槽），已标记行目标槽每次刷新，不收敛 / 编码布局与计数布局不一致都是硬错误。程序自校验、退出码恒 28：响亮形态 / 静默形态 / 扫描 / 变体 / 真长分支仍弛豫 / 无误标不变量 / 结构锚；--red 原样重编 + 两项变异（不跑判定轮、未定点就判）", False, None),
    ("cc_fneg.py", "B4-c 一元负 + FEQ 真值升级笔（验真：TF40 raw=s*3^44+rest，精确取负=翻转符号 trit raw±P_SIGN，禁整数 -raw/FSUB(0,a)——后者 +0 变 +0 得不到 -0；-0.0 唯一 raw=P_SIGN=984770902183611232881；emit_fneg_raw 双临时槽——单槽被 load_imm128 多段装载自覆写实证；emit_ftruth 升级 FEQ(a,+0.0)——+0.0 由 FCVT.F(ZERO) 直接产出、FEQ 取反得真值、-0.0 正确为假，恢复 farith_slot_walk 真值/`!`/一元负搬运槽；fsem 双通道放行 N_UN `-` 含复数分量排除；expr_type_calc 的 N_UN `-` 传播操作数浮点类型——恒 int 曾令 (int)(-a) raw 未 f2i；fsem_init 类型判据改 expr_type_adt——fsem 协议值恒 0 曾令 double b=-a 误判 i2f；imm13 由 ARCH-TRAMPO 跳板兜底不再收缩；P1/P2 前置对拍 + S1–S6 结构判据 + E00–E15 端到端 16 例（-3.9/取负链/双重负/负值比较/异指数/-0.0 真值?:/!!/==/if/&&/||）；float_guard 一元负 2 条负例据实证转出；--red 三变异（取负恒等/fsem 双通道摘负/真值退回 SLTU）全红）", False, None),
    ("cc_fcompound.py", "B4-d 复合赋值 += -= *= /= 与 ++/-- 笔（复合赋值=解析层展开 a=a op b；fsem b4d_ok 恰放行四则且排除复数分量，两操作数都须是算术标量 type_is_arith_scalar——只按运算符放行时 p += 1.0 / a += p / s /= 2.0 等 10 个形态从拒绝变成静默算错（锁外 XPASS 扫掠实测），%= 与 ~ 永久拒；eval_store 三条整数捷径受 fast_int_ok 约束——左值或右操作数为浮点标量即让路，HEAD 5da4258 实测 i=i+1.0 做成 4+raw(1.0)；emit_fincdec FADD/FSUB ±1.0 借 freg；float_incdec 公共体——局部寄存器/帧槽/全局与 static/经地址左值四类存储、地址只求一次、后缀取旧值前缀取新值落 TPOOL[基址] 且 TDN=基址+1；fsem 的 ++/-- 结果按浮点计；浮点→_Bool 走 emit_ftruth 非零即真——_Bool 局部变量恒走帧槽，只有赋值通用路径一处；printf stdout 全文对拍 91 例——负值/负字面量/异指数/-0.0 符号/展开一致/副作用只一次/整型左值×浮点右值/指针 += 整数对照，读数避开三元表示的截断边界，+ 永久拒绝 14（含指针·数组·字符串·聚合体·函数指针配浮点的复合赋值）+ 结构 11；旧编译器基线 21 绿 95 红；float_guard 复合赋值与 ++/-- 8 条负例据实证转出、补 3 条永久拒；--red 九变异真红——锚恰一处且变异体两两不同，变异体编译失败记未命中；TRV_CC_BIN / TRV_CC_SRC 可覆盖做红自证）", False, None),
    ("cc_float_narrow_threeway.py", "B3-4/U4-a 窄化整浮转换三列对拍笔（eval_narrow_src五支窄化cast前插f2i向零截断、char/tbool mod243、bool归一、bitint位宽还原、tint2 mod3^20、窄化源→浮点i2f、trirv_cc/tri-tcc/VM三列20例退出码逐值一致、_BitInt按ADR-17登记tcc __bin_from_native缺失豁免不藏XFAIL；--red 两变异真生效）", False, None),
    ("float_vm_cvt.py",     "VM 浮点转换/加法/比较回归 3 项",  False, None),
    ("host_tf40_exact.py",  "host binary64→TF40 精确编码 40 例", False, None),
    ("algebraic_anchors.py", "代数边界 anchors 9+3 项", False, None),
    ("audit_canonical.py",  "ADR-40 空洞读审计 200 例", False, None),
    ("base12_e2e.py",       "十二进制表示层 72 项",     False, None),
    ("difftest.py",         "PyVM vs C VM 差分",       False, None),
    ("csr_diff.py",         "CSR/trap 差分",           False, None),
    ("charsign_e2e.py",     "char 符号性 21 项",        False, None),
    ("cc_e2e.py",           "C 编译器端到端",           False, None),
    ("array_e2e.py",        "数组",                    False, None),
    ("multiarray_e2e.py",   "多维数组",                False, None),
    ("struct_e2e.py",       "结构体",                  False, None),
    ("ptr_e2e.py",          "指针",                    False, None),
    ("malloc_e2e.py",       "malloc/free",            False, None),
    ("libc_realloc_wb.py",  "guest 分配器白盒——realloc 原地扩张/收缩 + 尺寸算术溢出检查（四列 19 项；基线跑红 + 6 个变异体）", False, None),
    ("syscall_e2e.py",      "系统调用",                False, None),
    ("fmt_e2e.py",          "格式化输出",              False, None),
    ("vararg_e2e.py",       "变参",                    False, None),
    ("csr_e2e.py",          "CSR 指令",                False, None),
    ("tools/adiff.py",      "A 扩展原子差分",           False, None),
    ("byvalue_e2e.py",      "按值返回",                False, None),
    ("stackargs_e2e.py",    "栈上传参",                False, None),
    ("crt_e2e.py",          "crt0+musl 启动链 29 项",   False, None),
    ("musl_e2e.py",         "musl libc + busybox 48 项", False, None),
    ("link_e2e.py",         "多文件链接 14 项",         False, None),
    ("octet_e2e.py",        "8-bit 视图层 13 项",       False, None),
    ("trvo_e2e.py",         "TRVO 目标文件端到端 36 项（T9b 浮点接口单元原生编出 TRVO、形参记录 double、整数实参经 FCVT 传 double 形参（B4-e）、编译 rc 入检）", False, None),
    ("musl_real_e2e.py",    "真 musl 源码编译试点 11 项", False, None),
    ("musl_wide_e2e.py",    "musl string 全目录 10 项（含浮点接口单元显式登记 = 源码实测、原生编译）",   False, None),
    ("switch_e2e.py",       "switch 契约 9 项",         False, None),
    ("musl_rewrite_e2e.py",     "musl 位图系重写 7 项",  False, None),
    ("float_libc_e2e.py",   "浮点 libc 五函数（P4；strtod 任意长度正确舍入，共享判据）",    False, None),
    ("undeclared_e2e.py",   "未声明标识符诚实报错 12 项", False, None),
    ("tri_tcc_e2e.py",      "tri-tcc 后端 88 例双 VM",  False, None),
    ("tcc_abi_e2e.py",      "tri-tcc ABI T1/T2/T3/T4 29 项", False, None),
    ("guest_abi_subset.py", "guest ABI 子集 setjmp/变参/qsort/malloc/include 11 项", False, None),
    ("c11_c23.py",          "C11/C23 目标集 39 例（tri-tcc 列）", False, None),
    ("c11_c23_cc.py",       "C11/C23 目标集 40 例（trirv_cc 主线，含 XFAIL 分列）", False, None),
    ("c23_features_diff.py", "C23 精选特性三列差分 clang/trirv_cc/tri-tcc（bool/_Bool、nullptr、typeof、_Generic、_Static_assert、初始化语义；63 例）", False, None),
    ("stdckdint_diff.py",   "<stdckdint.h> 三列差分——宿主对 __builtin_*_overflow + 45-trit 模型 clang/trirv_cc/tri-tcc（三列各 18,020 例 + 负例 + 变异自检）", False, None),
    ("cc_const_eval.py",    "常量表达式折叠——宿主 + guest 两列对运行期 VM（29 式）", False, None),
    ("cc_bin_binding.py", "制品一致性 cc/bin/trirv_cc 与源码内容绑定（蓝图 §4.3-1）", False, None),
    ("arena_unit.py", "Arena 基础库单元——三列编译 + 运行 + 宿主 ASan（66 项；含 ckd_add 尺寸回绕加固 + W4.1d B-3 作废区毒化开关：关/开两种模式各跑一遍、--red 3 红）", False, None),
    ("cc_trvo_link.py", "TRVO 跨单元链接 57 项——字符串引用/地址初值重定位/static 函数与 static 原型内部链接/混用链接拒绝/类型字段/超长记录/未定义标签硬错误/负长度", False, None),
    ("selfhost_std_lock.py", "实现标准锁定 STD-TRV-SELFHOST-03 v2（宿主 -std=c23 严格 + 词法锁（含编译器源码禁移位）+ 禁用语法 + 位运算锁 + 断言锁 + 过渡期浮点锁 + _Generic 限定符锁 + _Static_assert/放行特性三列自证 + <stdckdint.h> 放行自证与依赖闭包词法锁 + 类型串五棘轮 15/0/8/0/15 与语义锚 + 地板机检（ADR-51 8.2）+ 函数行数棘轮：500 行硬上限、存量超线只降不升（现最长 parse_program 477）+ 进度账本贴着源码与棘轮）", False, None),
    ("three_way.py",        "C 三向差分 clang/tri-tcc/nc/selfhost", False, None),
    ("tcc_native.py",       "tri-tcc trirv_native 方言属性 5 项", False, None),
    ("tcc_bitint.py",       "tri-tcc _BitInt(N) 支持 5 项", False, None),
    ("tcc_vla.py",          "tri-tcc VLA 9 项", False, None),
    ("vla_dual.py",         "VLA/VMT 双前端差分 18 项", False, None),
    ("cc_complex.py",       "W4.1d A1 `_Complex` 显式拒绝锁（原 P5 10 项 + aggregate_init 6 形态 = 16 拒绝断言：非零 + UNSUPPORTED: _Complex + 不产物）", False, None),
    ("cc_complex_nested.py", "W4.1d A1 嵌套 `_Complex` 显式拒绝锁（22 形态非零+UNSUPPORTED: _Complex+不产物、tri-tcc 同拒、mx455 40 层匿名 struct 编译<5s 性能回归；--red 两变异全红）", False, None),
    # cc_float_guard.py 已按其自述契约拆除（TRV-TEMP-FLOAT-GUARD 临时门）：TF40 后端已落地并由
    # float_libc_e2e 4966/0、float_arith_fuzz 3000/0、cc_complex 16/0、ISA F 扩展 120/0 接管语义验证；
    # NEG_CX 复数拒绝已被 M6 第三刀 _Complex 真语义取代（互斥）。
    ("cc_vmt_param.py",     "trirv_cc VMT / VLA 运行期步长 36 项（含诚实拒绝负例与作用域栈水位用例）（N 维形参、解引用、指针运算、步长表按函数登记）", False, None),
    ("cc_include.py",       "trirv_cc include 搜索/缺失硬报错 14 项", False, None),
    ("cc_honest_reject.py", "trirv_cc pack/packed/volatile 契约 17 项", False, None),
    ("cc_multi_error.py", "trirv_cc 多错误恢复契约 38 项（M2-2/S4：语法/语义/常量求值/预处理/类型/词法各处一次报全、级联不重复、首条诊断逐字节不变、err_cap=20、出错零产物、指针对象的非常量整数初始化式拒绝、名字位非标识符不崩溃）", False, None),
    ("cc_varargs.py",      "trirv_cc 变参调用/实参个数契约 16 项", False, None),
    ("cc_switch_ctrl.py",  "trirv_cc switch/continue × VLA 标记契约 33 项", False, None),
    ("cc_compound_lvalue.py", "trirv_cc 复合赋值 × 非平凡左值契约 27 项", False, None),
    ("cc_expr_depth_vla.py", "trirv_cc 深表达式×调用 + VLA 维度契约 56 项", False, None),
    ("cc_trv2_sym.py",      "trirv_cc TRV2 符号展开记录 12 项", False, None),
    ("cc_ptr_arith.py",     "trirv_cc 数组退化指针算术 31 项", False, None),
    ("cc_static_init.py",   "trirv_cc 静态初值常量折叠 53 项", False, None),
    ("tcc_elfobj.py",       "tri-tcc ELF ET_REL 对象/链接", False, None),
    ("tcc_abi_fuzz.py",     "tri-tcc ABI 差分模糊 64 例", True, None),
    ("tcc_hermetic.py",     "L1′ 产物 hermetic 双构建",   False, None),
    ("tcc_multi_tu.py",     "tri-tcc TRVOBJ 多 TU 链接 21 项", False, None),
    ("c99_corpus.py",       "c-testsuite 外部语料（third_party 子模块）196+24 分类；缺语料 FAIL", True, None),
    ("guest_float_const.py", "guest TF40 大常量回归",      True, None),
    ("mini_selfhost.py",    "Mini-Selfhost 多TU/浮点 43s",  True, None),
    ("tcc_cpp_fuzz.py",     "tcc C++ 语料变异模糊 40 例", True, None),
    ("tri_musl_e2e.py",     "musl→tri-tcc 多TU 3 组 30 断言", False, None),
    ("difftest_tcc.py",     "双工具链差分 22 组四路一致", False, None),
    ("tri_isa_guard.py",    "T-1.8 ISA 一致性守卫",      False, None),
    ("mem4_e2e.py",         "LW4/SW4 4-tryte 契约 6 项", False, None),
    ("arch_e2e.py",         "musl arch 层 read8/write8 12 项", False, None),
    ("tcc_syscall_e2e.py",  "tri-tcc __tri_syscall 对接面 7 项", False, None),
    ("tlit_e2e.py",         "T-LIT 文字运算双 VM 6 项", False, None),
    ("compact_e2e.py",      "TC 压缩发射契约 42 项",    False, None),
    ("amp_e2e.py",          "AMP mailbox/mrecvw/mipi 22 项",  False, None),
    ("fw_tick_e2e.py",       "固件定时器/ISR 向量 14 项",   False, None),
    ("vdisk_e2e.py",         "虚拟磁盘透传 20 项",        False, None),
    ("stdio_e2e.py",         "stdio 行为契约 24 项",      False, None),
    ("mbwc_e2e.py",          "multibyte+wctype+wcs 22 项", False, None),
    ("ctype_e2e.py",        "ctype M3 查表差分 12 项",   False, None),
    ("mersenne_e2e.py",     "梅森素数高精度验证 16 项",  False, None),
    ("bignum_e2e.py",       "bignum 无限精度库 11 项",    False, None),
    ("gf3_witness_e2e.py",  "GF(3)/C12 见证机检 7 项",   False, None),
    ("witness_e2e.py",      "见证运行时 v1 契约 14 项",  False, None),
    ("witness_bn_e2e.py",   "W3 大乘证书 12 项",         False, None),
    ("solver_e2e.py",       "solver/ 双端求解器 15 项",  False, None),
    ("time_e2e.py",          "time 日历/strftime/时钟 14 项", False, None),
    ("trv2_relax_e2e.py",    "TRV2 长分支弛豫 10 项",     False, None),
    ("wasm_spec_smoke.py",   "wasm spec 冒烟 5 文件",     False, None),
    ("research_p_trit_e2e.py",     "p-trit 三值热力学契约 4 项", False, None),
    ("cc_py_fnptr_e2e.py",  "py fn-ptr 双后端同构 12 项", False, None),
    ("trv2_e2e.py",         "TRV2 打包正式化 50 项",    False, None),
    ("tcjump_e2e.py",       "TC sf5 C-J/C-JAL 12 项",   False, None),
    ("golden_e2e.py",       "手算黄金补缺 26 项",       False, None),
    ("dual_fuzz.py",        "双引擎随机差分 200+40 对",  False, None),
    ("relax_e2e.py",        "长分支弛豫契约 5 项",      False, None),
    ("trv2_equiv.py",       "全语料 TRV1≡TRV2 102 项",  False, None),
    ("compound_e2e.py",     "复合字面量契约 6 项",      False, None),
    ("qsort_rewrite_e2e.py",    "qsort 三进制重写 4 项",    False, None),
    ("strtol_rewrite_e2e.py",   "strtol 三进制重写 4 项",   False, None),
    ("cpp_frontend_e2e.py", "cpp 前端契约（单轨 HIR）：60 非 EH 正例 exit × PyVM/CVM + 53 反例诊断 + 17 EH 归档源码确定性拒收 + gscope 回归", False, None),
    ("cpp_audit.py", "cpp 回审模糊 41 项（C 前端）",  False, None),
    ("cc_audit.py", "cc 双编译器回审 68 项",  False, None),
    ("cpp_cport_types.py", "cpp cport types 7 项",  False, None),
    ("cpp_cport_lexer.py", "cpp cport lexer 差分 88 项",  False, None),
    ("cpp_cport_parse.py", "cpp cport parse 130 项",  False, None),
    ("cpp_cport_sema.py", "cpp cport sema 注记差分 77 项",  False, None),
    ("cpp_cport_reject.py", "cpp cport 诊断类别 130 项",  False, None),
    ("cpp_cport_e2e.py", "cpp cport 端到端（单轨 HIR）：60 正例 exit == Golden + 53 反例类码一致 + 17 EH 归档拒收，零 skip", False, None),
    ("cpp_ir_dual.py", "HIR 直出锁（原 X1-T0b 双轨锁，单轨改造）：48 模块/267 函数/4674 节点 + 288 合成正例节点数/exit + 新放行两形状 + 越界/门禁负例 + 消费侧畸形负例 + 变异红 + 113 活跃全语料扫描（60/53/17 EH）", False, None),
    ("x2_default_direct.py", "X2 默认直出锁（单轨 HIR）：默认/显式=1 .hir 逐字节相同 + --hir 消费 + EH 默认拒收 + 旧 --text/TRV_CPP_IR=0 明确报错 + compile_env_key 单值 + ensure_trvo 缓存复用", False, None),
    ("cpp_mode0_golden.py", "HIR 多基/语义红锁（原模式 0 文件名保留）：130 活跃例（原 134 减 6 EH 归档 + 2 非 EH RAII/隐式析构补例）VM/宿主 clang++ 双面 == 手算 + 8 归档 EH 拒收 + 5 止血 E0 + 3 非 EH 硬报错 + 旧 flag 报错", False, None),
    ("t2b3_vroot.py", "W3.2-1/2/3 T2-b-3 虚根锁（单轨 HIR）：6 虚根例 VM/宿主 clang++ == 手算 + HIR STRUCT 布局断言（0/9/18/27、尺寸 36/45）+ test28/31 HIR 兼容", False, None),
    ("cpp_ir_gate_negative.py", "HIR 准入门禁判据枚举 + 负例（单轨）：cpp_ir_gate.c 全部拒收理由登记 NEG/SHADOW/DEAD/INTERNAL + 正例 HIR exit + 摘条款重编变异自证 + --red/--holes-red；已知 >64 位字面量 XFAIL 保留", False, None),
    ("tools/prod_handwritten_scan.py", "X1 生产者手搓节点扫描（契约纪律机制③：cpp_ir_*.c 里规范助手之外的手搓节点/调用点逐点有镜像审核记录，未审或陈旧即红）", False, None),
    ("cpp_cport_capacity.py", "cpp cport 容量边界 12 项（单轨 HIR：11 组 HIR golden + params_65 归档并显式拒收）", False, None),
    ("cpp_cport_cli.py", "cpp cport 驱动契约 15 项（单轨 .hir + 旧 --text/TRV_CPP_IR=0 明确报错）", False, None),
    ("cpp_cport_units.py", "cpp cport helper 单测 15 项",  False, None),
    ("cpp_cport_diagcodes.py", "cpp cport 诊断码矩阵 6 项",  False, None),
    ("cpp_cport_scale.py", "cpp cport 规模基准 2500 行（单轨 HIR golden，<5s）", False, None),
    ("selfhost_compile.py", "cpp selfhost 缺口矩阵 38 项",  False, None),
    ("selfhost_build.py",   "L1 自举构建 tricpp.trv",      True, None),
    ("selfhost_l2.py", "L2 自译（单轨 HIR）：60 正例 HIR 恒等 + 53 反例类码一致 + 17 EH 归档拒收", True, None),
    ("selfhost_l2_tcc.py", "L1′ tri-tcc 第二列（单轨 HIR）：60 正例 HIR 恒等 + 53 反例一致 + 17 EH 归档拒收 + ABI", True, None),
    ("selfhost_l3.py",      "L3 自编译 + stage2 固定点（S2.1 共享 master 一次 stage1/stage2；stage2 与 stage1 不逐字节一致即 rc=1；hermetic 默认关，TRV_L3_HERMETIC=1 才跑）",   True, None),
    ("selfhost_heap.py",    "自举堆峰值测量（S2.1 共享 master + 宿侧 telemetry；不重复自编译；峰值锁 80%/33% 停线）", True, None),
    ("w41_streaming_memory.py", "W4.1 细块视图行为锁（S2.1 默认 lazy 共享 master；判据 E：lowered→compiled 增长 ≤ 3^13 = 1,594,323 tryte；峰值 ≤ 45.0% 容量；细块常量在位；TRV_W41_EAGER=1 保留 eager 口径；--red 覆盖 telemetry/固定点/阈值）", True, None),
    ("w53_master_lock.py", "W5.3/S2.1 共享自编译 master + 宿侧 telemetry 锁（锚点/eager opt-in/真实 VM telemetry 默认零行为变化/telemetry+固定点+阈值变异自证；--red 不跑 VM）", False, None),
    ("w51_token_stream.py", "W5.1 token 段内存治理锁（默认按需 lex：主机 2 万 token 输入 seg_live_peak ≤4 且 ≤5M tryte、与 TRV_LEX_EAGER 逐字节相同、TOK_SELFTEST 通过；--red 3 例）", False, None),
    ("w52_srcloc.py", "W5.2-1/2a SourceLoc 与诊断入口锁（Token 仍 45 tryte 紧凑列槽、lex 列追踪、TRV_CTX 行列、默认 L%d 与 TRV_DIAG_COL 开关；--red 3 变异）", False, None),
    ("w52_cpp_loc.py", "W5.2-2b C++ 词法列与诊断锁（Tok/PTok 补 col、line_start/tcol、跨行注释/字符串/长列、lex_error 默认 L%d 与 TRV_DIAG_COL=1；--red 3 变异）", False, None),
    ("w52_sourcemap.py", "W5.2-3/B3 SourceMap 锁（include 栈/#line/宏跨行原位置；TRV_DIAG_COL/TRV_CTX 可见；默认无 src=；--red 3 变异）", False, None),
    ("w52_lex_kernel.py", "W5.2-4/B4 共享词法内核锁（cc/lex_kernel.h：关键字/运算符/转义/字符类双侧适配；C++ 冻结顺序；--red 4 变异）", False, None),
    ("w52_diag_kernel.py", "W5.2-5/B5 统一诊断内核锁（cc/diag_kernel.h；C/C++ 共享输出/级联/上限；cpp_lexer getenv 上移 driver；默认文案；--red 4 变异）", False, None),
    ("w53_shift_assign.py", "W5.3/S1.2 shift-assign quirk 修正锁（<<=/>>= 最长前缀 + 144 快照 + 单轨 HIR 语义 18>>=2,<<=1→6 + 值位置诚实拒收）", False, None),
    ("w53_driver_p0.py", "W5.3/S1.4 B3 P0 宿主单入口门面边界锁（trirv_driver.c 语言分派/--hir 优先/后缀/选项值跳过/tricpp 与 trirv-cxx 兼容名/退出码与环境透传；真实 C/C++ 链）", False, None),
    ("w53_driver_p1.py", "W5.3/S1.5 B3 P1 宿主 in-process 单入口合流锁（unified/tricpp/trirv-cxx 别名 C/C++/--hir 产物逐字节；旧 --text/env=0 明确报错无产物；guest 双镜像不合并）", False, None),
    ("w53_hir_oracle.py", "W5.3/S1.6 B2-b oracle 改绑过渡锁（HIR-only：仅 tricpp 默认 .hir → trirv_cc --hir，不经模式 0；348 条冻结 golden 逐条匹配 + 宿主 tricpp 薄别名 unified 路由检查）", False, None),
    ("w53_g3_entry_lock.py", "W5.3/G3-T1.4 永久防回流锁（单轨 HIR）：无 cpp_lower_*.c/无 legacy 头/无 trirv_cpp_legacy_text_run/无回退分支；默认/显式=1 .hir；旧 flag 明确报错；--red 塞回 legacy 调用必红", False, None),
    ("w51b_postasm_reclaim.py", "W5.1b-3 postasm 内存治理锁（T1 PP 早释放 / T2 TVO 行+FBLOCKS 释放 / T3 slab 逐片归还 + pg_alloc 增量；多 slab 记录源与 -l TVO 导入行为；--red 5 变异）", False, None),
    ("w41b_hash_slabs.py", "W4.1b atom 哈希/名字表与标签序表细块视图锁（块长 729；helper/块下标/清理点/newlbl 复用 atom 名在位；拼接期无 atom 查找/重建公式/NATOM 重建；--red 9 变异）", False, None),
    ("w41c_offchk_lh.py", "W4.1c-1 只读安全细块锁：write_trv2 OFF_CHK 32 + 标签哈希负载 0.75（3/4）；--red 3 变异", False, None),
    ("w41c_atom_names.py", "W4.1c-2/3 atom 名块池 + 3-tryte base-243 索引锁（池块/编码/解码/上限/逐块释放；--red 4 变异）", False, None),
    ("w41d_phase_arena.py", "W4.1d Phase Arena 锁（B-3 毒化开关 / B-4 P_WRITE_TEMP / B-5 P_LABEL：结构 + 排除对象未池化 + VM 上毒化开/关编译探针源与自编译 cc.c 产物逐字节相同；--red 3 变异；自编译 2×~150s）", True, None),
    ("cc_pp.py", "trirv_cc 预处理契约 89 项（宏 # 字符串化 / ## 粘接 16 项、注释先于宏处理删除 10 项、空实参与连带再扫描 3 项、宏调用跨行 15 项；M2-3a B5 预定义名 __LINE__ / __FILE__ / __func__ 与 sizeof 字符串字面量 17 项）",  False, None),
    ("cc_scope.py", "trirv_cc 块作用域契约 14 项", False, None),
    ("cc_topdecl.py", "trirv_cc 文件作用域定义带声明符契约 16 项（DEF-TOPDECL-01 回归）", False, None),
    ("cc_compound_lit.py", "trirv_cc 复合字面量初始化列表契约 23 项（DEF-CL-CTX-01 / DEF-CL-NARROW-01 回归）", False, None),
    ("cc_volatile_agg.py", "trirv_cc 带限定符聚合体契约 28 项（DEF-QUAL-AGG-01 回归）", False, None),
    ("cc_type_matrix.py", "trirv_cc 类型变体矩阵——括号初始化 × 类型变体 57 项（语义判定改写的等价性护栏）", False, None),
    ("cc_param_count.py", "trirv_cc 形参个数与 volatile 形参表契约 23 项（DEF-PARAM-01 回归：形参 33 → 200、ASan 扫描；宏形参名表 16 → 17 硬报错）", False, None),
    ("cc_init_designator.py", "trirv_cc 初始化落位契约 529 项（ADR-52：匿名成员、指定初始化器、union 规则 U1–U6 / U5′ / S1；169 个规则形态 × 局部 / 全局 / 复合字面量 + 数组形态 11 个 × 局部 / 全局；DEF-INIT-ANON-01/02、DEF-INIT-DESIG-01 回归）", False, None),
    ("cc_trvo_param.py", "TRVO 形参导入上限解除 + 字符串叶子诊断 26 项（DEF-TRVO-PARAM-01 / DEF-DIAG-STRLEAF-01 回归；32/33/40/100 形参导出+链接+运行、坏记录硬报错、A/B/C 三类诊断）", False, None),
    ("cc_tpack.py", "ITAB 补收 T-PACK 族 16 项（TPACK/TUNPACK 往返、TNEG/TSEXT 符号语义、按 ISA 表解码核对、双 VM 一致；未知助记符硬失败 + TRV_ASM_UNKNOWN 放行）", False, None),
    ("cc_itab_lock.py", "ISA 面覆盖锁 + 寄存器面失败即报 84 项（LOCK-ITAB-01：VM 111 三元组 ⊆ ITAB ∪ 豁免 ∪ 特判、豁免只剩 PRIV 2 条且逐条依据不得陈旧、ITAB 死条目 0、SEQ/SNE 已删；FIX-ISA-PORT-02a/02b-0/02b/02c：AUIPC + A 扩展 11 + F 32 + F 算术比较 16 + F 访存转换 7 的字段级核对、单列 FRTAB 与整数表不相交、23 条 F 在 Python VM 真跑；FIX-REGNAME-01：REGTAB 覆盖 x0..x31、非法名 rc=3 聚合点名；--red 98 项含换位/撞码/方向写反）", False, None),
    ("cc_ownership_lock.py", "所有权登记对账锁 22 项（O-1a / G-MEM-2：OWNERSHIP.md 11 组双向核对——文档多一组或锁多一组都红、每组核分配点 / 释放点 / 释放策略（must·never·debt）/ 使用路径计数 ≥2（只有定义没调用也算缺）、四栏齐全；O-1b / G-MEM-3：hir_* 只读入参集合与登记完全相等且体内无写（含去 const 强转）、校验器族不调 rec_text、static Token* 缓存 0 处、带 Token* 成员的结构体白名单只有段表、头文件 extern 裸指针必须带 const、ASan 兜底设施在；--red 11 例内存变异，每例先验「变异真生效」再验「被报出」）", False, None),
    ("cc_hir_verify_lock.py", "HIR 变更后验证 + 阶段方言锁 31 项（G-M3-5a/b/c：登记表 3 个 mutator 必调 hir_verify_stage、入口唯一、反向扫描必登记、expect 与调用点不许漂移、开关只能加严；行为：calls>0 且 stage_bad=0、unimpl=0、钩子零影响产物、strict 不误伤、peephole +1；A15：五档阶段常量、isfn 位、frame=0 不作违规判据、普通块不跑层 2、S3 校验被拒；--red 40 项含 8 例自然变异红自证）", False, None),
    ("cc_hir_spec_lock.py", "HIR 规格表一致性锁 18 项（A16：REC_SPEC[] 6 行结构自检、ts/阶段用闭区间不用位掩码【编译器源码禁 << 与二元 |】、用例条数由表独立重算与 C 侧枚举对齐【同源不等于同码】、层 1 体内不许留逐 kind 的旧 if 链；--red 四例：ts 区间缩空必红 + 删行/退回固定条数/A 域放宽三类覆盖面缩水靠条数偏离抓）", False, None),
    ("cc_hir_f4_lock.py", "W2.4-F4 HIR 类型关口锁 25 项（T6 H_LOAD/H_S_STORE 地址指针与取值类型/宽度；T7 H_CALL 签名实参个数/类型/变参缺省提升；T8 聚合返回 sret_buf H_FRAME 槽类型（loader 空值放行）；T12 H_CONST 整数值域与 TF40 raw 合法；红锁 25/0 全读数）", False, None),
    ("hir_pass_gate_lock.py", "W2.4 G-M3-1 Pass 自噬校验锁 7 项（rec_concat_blocks 后 pre→空 Pass 链→post 两遍独立校验；无 Pass 字节不变；假 Pass 弄坏记录流必被 post 拒绝且不写产物；--red 删 post 源码锁必报）", False, None),
    ("emitf_text_lock.py", "W2.4-③c emitf 文本发射收口锁 5 项（JALR/LIT 转录 typed record 显式 NA；emitf 调用点与定义归零；rec_from_line 仅异常回退/导入/窥孔白名单）", False, None),
    ("hir_backend_purity_lock.py", "W2.4-①b/①c HIR 发射器纯度锁（hr_emit_*..hr_lower 前区间 0 个 AST Node* / 0 个 expr_type_adt；--red 注入必报）", False, None),
    ("hir_type_annot_lock.py", "W2.4-①b AST 类型预标注锁（HIR 准入/降低族 0 expr_type_adt；ast_annot_stmt 在 hir_tree_ok 前；作用域/块遮蔽/成员/三目 HIR 与旧路径逐字节相同；--red 2 例）", False, None),
    ("slot_walk_merge_lock.py", "W2.4-③a/③b slot walker 合遍锁（farith_slot_walk/sret_slot_walk 函数撤除；float_slot_node_need 并入 collect_fn_consts、sret 缓冲编号并入 untyped_agg_walk；--red 恢复旧名必报）", False, None),
    ("unsafe_block_lock.py", "BASE-A2 v2 编译器源码 unsafe 面零余量棘轮锁（单遍词法扫描；当前基线 unbounded_strfmt 32 / fixed_char_buf 202 / raw_ptr_cast 176 = 410；2027-01-02 同批重锚来源见 unsafe-surface.md §2.2；旧 35/198/175=408 为 v2 扫描器首测基线；unsafe-surface.md 登记块 12 行锚点存在；--red 含引号/注释/续行与 +1 变红）", False, None),
    ("hir_ast_boundary_lock.py", "W2.4-①c RFC-M4-04 边界锁（准入/降低 30 函数/42 次 + 6 原型逐条理由注释、HirlRec/装载器 0 AST Node*；--red 三变异必红）", False, None),
    ("cc_hir_l3.py", "HIR 层 3 冲突访问报告器锁 21 项（O-1c / G-MEM-4：**永不 REJECT**——返回值在封块点被显式 (void) 丢弃、扫描体内无 HIR_REJECT/HIR_PARTIAL；只查 store→store / store→load 同 base 同静态偏移同宽度、跨宽度只计数；动态基址（base 非 s0/sp）与 TEMP 记录跳过、调用/屏障/原子/陷阱/结构记录打断配对；白盒矩阵 12 例含 `*p = *p + 1` 必须不报；端到端验证开关默认关、开/关产物逐字节一致；--red 6 例变异体含宽度表错位与「返回值并入 bad 用 bad_hir 别名」）", False, None),
    ("cc_decl_mix.py", "声明符混用锁 39 项（--red 47；DEF-DECL-MIX-01 / I-14 / G-PARSE-1，按 PARTIAL：合法 C 不再明拒）——形态矩阵 10 例（结构体/指针/数组、函数在中/在后、函数定义、带形参名、块作用域、三函数）全部编译成功且 Python VM 实跑返回值正确；对象声明符先提交、返回类型取声明符自己的 type_ret(fty)、提交后重建容器；块作用域混写不打印诊断只计数 declmix；--red 4 例变异体全是旧编译器真实行为（关识别 / 丢声明 / 不重建容器 / 不接回函数定义），每例先验「变异真生效」", False, None),
    ("cc_gcl.py", "文件作用域复合字面量锁（DEF-GLOB-CL-01 / I-15 / G-PARSE-2，真落地非 PARTIAL）：七个形态（标量/结构体/取址/嵌套/设计器）+ c-testsuite 00149/00150 Python VM 实跑 main 返回值 + 反面形态（非常量成员继续明拒）+ 跨单元 .trvo 导出导入重定位 + 报告字段 gcl 计数；--red 多例变异体每例先验「变异真生效」；标准口径 c23 不用 c11", False, None),
    ("cc_init_2dstr.py", "二维字符串初始化定性锁（DEF-INIT-2DSTR-01 销项 / I-12 / ADR-52）：实测 `char s[2][4]=\"abcd\"` 与 `{\"abcd\"}` 逐字节相同（只初始化第一行、余行全 0），与宿主严格档认可写法一致；超长按行容量 4 诚实报 too long；--red 2 例（行容量改整块数组 / 整块诊断拿掉）每例先验变异生效；记录『变异生效 ≠ 变异命中判据』第三例", False, None),
    ("cc_alnd.py", "ALND 对齐侧表扩容锁（DEF-ALND-01 / G-1 / G-M3-3 / ADR-55）：8/256/257/300/513 个 `_Alignas(18)` 局部 static 逐个 VM 实跑地址对齐（旧实现第 257 个起静默丢对齐）+ `TRV_TABLE_DEBUG` 的 `ALND peak` 与容量翻倍序列 + 降对齐仍诚实拒绝；静态判据（堆指针/CAPALND/ALND_PEAK/无 NALND<256/清尾保留）；--red 3 例变异体每例先验「变异真生效」", False, None),
    ("cc_init_matrix.py", "trirv_cc 初始化形态矩阵 632 项（形态矩阵常态化：五个匿名成员 / union 形态 440 = 宿主对拍 370 + 目标编码别名 60 + 双方都拒 10；边界 16；花括号省略 168 = 56 个形态 × 全局 / 局部 / static，C11 6.7.9「下一个子对象」，DEF-INIT-STR-01/02 回归；错误形态 5；能力上限 3）", False, None),
    ("cc_zero_contract.py", "trirv_cc 清零契约 19 项（ADR-52 第二节；不变量 I-1 的机检：局部脏栈 14 项含对照 1、全局 / 静态 5 项）", False, None),
    ("cc_matrix.py", "trirv_cc 模块形态矩阵 167 项（按模块：aggregate_init 44 / string_init 9 / declarator 15 / type_qualifier 11 / boundary 5 / asm_layout 7 / cond_expr 6 / cmp_expr 6 / bool_conv 6 / c23 12 / float 10 / abi_callconv 10 = 141 个形状 + 错误形态 9、能力上限 4 各核标签与拒绝；期望值 = clang 现跑；c23 模块宿主 -std=c23）", False, None),
    ("musl_boundary_lock.py", "N-M4-5 musl 兼容层不污染核心锁（W3.8：核心 9 文件无 musl/port include、无 musl 内部符号、共享 cc/declit.c 单向、接口锚点与 MUSL-IF-1..6 文档六点齐；--red 5 自证）", False, None),
    ("debug_info_boundary_lock.py", "N-M4-7 调试信息与优化 Pass 交互锁（W3.8：TRV1/TRV2 无尾部调试段；TRV_DUMP_ASM/LOC 不改产物字节且确有 stderr 增量；debugger/dbg.py 直接执行真实产物 exit=7；--red 4 自证）", False, None),
    ("cc_type_unit.py", "Type ADT 单元三列同源——宿主严格 + ASan / trirv_cc / tri-tcc（495 项）", False, None),
    ("type_coverage.py", "trirv_type 覆盖率门禁——行 ≥90% / 分支 ≥80% 实测（M1 退出闸门）", False, None),
    ("cc_type_fuzz.py", "trirv_cc Type ADT 布局模糊 80 结构", False, None),
    ("cc_type_decl.py", "trirv_cc typedef/声明 ADT 6 项", False, None),
    ("cc_type_ast.py", "trirv_cc AST/全局/局部 Type* 一致性", False, None),
    ("cc_deref.py", "trirv_cc struct 解引用拷贝 2 项", False, None),
    ("cc_fnptr_agg_ret.py", "trirv_cc 经函数指针按值返回聚合体——M2-3a B2 根治（原正例 13 / 止血负例转正 19 / 残留三处等 5 / 强转 4 / 无签名负例 6；运行期对拍宿主）", False, None),
    ("cpp_vcall_agg_ret.py", "C++ 前端 × trirv_cc：虚函数经基类指针按值返回类对象——M2-3a B2 根治（7 例，运行期对拍 clang++）", False, None),
    ("cc_c_constructs.py", "trirv_cc 常用 C 构造覆盖面 127 例（基线冻结、只进不退；M2-3a 真缺口 12）", False, None),
    ("cc_declarator.py", "trirv_cc 声明符文法（M2-3a B1）：函数指针带签名、括号声明符、函数类型别名、[static N] / 多维数组布局串外维在前、数组别名带运行期维度的形参、结构体类型登记（typedef 在定义之前），运行期对拍宿主（正例 94 / 负例 4 / 跨单元 1）", False, None),
    ("cc_constexpr_layer.py", "trirv_cc 常量表达式层（M2-3a B3）：逗号表达式、常量表达式里的三目、case 常量表达式、复合字面量空第一维，运行期对拍宿主（正例 65 / 负例 4 / 已登记差异 1）", False, None),
    ("cc_fn_addr_static.py", "trirv_cc 函数地址作静态初值（M2-3a B4）：函数指针 / 数组 / 结构体成员的静态初值，汇编后按标签回填；单元内与跨单元同一条重定位，运行期对拍宿主（正例 20 / 负例 1 / 已登记差异 1 / 跨单元 3）", False, None),
    ("cc_static_addr_table.py", "trirv_cc 静态初始化表里的地址值：裸数组名、指向数组的指针表、结构体成员、指定初始化器；局部的指向数组的指针数组初始化式，运行期对拍宿主（正例 29 / 负例 1 / 跨单元 1）", False, None),
    ("cc_shape_oracle.py", "trirv_cc 边界形状预言机（M2-3b 收官批）：栈帧三态 × 传参四类 × 控制流三态宿主对拍 + 45-trit 位运算黄金例（不拖 fast lane，归里程碑全量；宿主对拍 9 + 黄金 6）", True, None),
    ("cpp_semantics_fuzz.py", "L6 C++ 语义变异模糊 64 例（单轨 HIR：tricpp .hir → --hir → VM vs clang++）", False, None),
    ("cc_case_const.py", "trirv_cc case 大整数常量 12 项", False, None),
    ("cc_int_lit.py", "trirv_cc 整数字面量范围锁（DEF-INT-LIT-01）：45 trit 字域上界（3^45-1）、3^44 与 12^19 在内、3^45 与 12^20 越界；宿主容器只到 3^80；Python 任意精度判据", False, None),
    ("cc_cond_type.py", "trirv_cc 条件表达式结果类型锁（DEF-COND-TYPE-01）：双浮点/混合/long long/unsigned/指针/char 提升的 _Generic 关联、算术上下文逐 tryte、int 与结构体回归", False, None),
    ("cc_cmp_type.py", "trirv_cc 比较/逻辑结果类型锁（DEF-FCMP-TYPE-01）：_Generic 关联 int、整型存储、算术上下文、逻辑链、转 double 与 long long 比较；if/整数/char 回归", False, None),
    ("cc_f2bool.py", "trirv_cc 浮点转 _Bool 锁（DEF-F2BOOL-CAST-01）：强转/声明/数组/成员/实参/返回按非零即真，±0.0 与 1e-10 边界；赋值与复合赋值回归", False, None),
    ("cc_compound_agg.py", "trirv_cc 聚合体复合赋值拒绝锁（DEF-COMPOUND-AGG-01）：struct/union/解引用 × 算术与位运算复合赋值必须拒绝且零产物；标量/成员/指针/结构体普通赋值/浮点复合回归", False, None),
    ("cc_b4e_contract.py", "trirv_cc 浮点契约锁（B4-e）：一元负浮点性、混合 &&/||、返回值/实参/三目混合臂的标量整浮转换与宿主逐值对拍；保留项拒绝与 C 约束/实现边界分类；--red 6 变异", False, None),
    ("cc_big_const_mul.py", "trirv_cc 大常量乘法契约（D1/D2 回归）：3^20/3^30/负常量/混合 × 宿主对拍 + 记录上限可控报错（TRV_REC_MAX）", False, None),
    ("cc_array_size.py", "trirv_cc 数组尺寸上限 17 项", False, None),
    ("tcc_case_biglit.py", "case/enum 大字面量双列差异 5 项", False, None),
    ("tcc_deadcode.py", "tri-tcc 死代码/补丁契约 5 项", False, None),
    ("tcc_array_size.py", "tri-tcc 数组尺寸/向上栈 12 项", False, None),
    ("tcc_targetinfo.py", "tri-tcc TargetInfo 中立契约 25 项", False, None),
    ("tcc_case_range.py", "tri-tcc 45-trit case range 5 项", False, None),
    ("tcc_writer.py", "tri-tcc TRV/ELF writer 契约 20 项", False, None),
    ("tcc_tritint.py", "tri-tcc _TritInt(N) 契约 16 项", False, None),
    # XFAIL（2027-01-02 预授权）：T6b guest tri-tcc 自举长期阻塞（当前阻塞点：
    # guest BinInt 预处理常量比较 #if 199901 >= 201112）；退出条件 = tcc_selfhost_probe
    # 通过 + 全量自举固定点；责任人 = TCC 第二列/guest binary-C 线（docs/TCC-BACKEND-PLAN.md §T6b）。
    ("tcc_selfhost_probe.py", "tri-tcc T6b 自举探针", True,
     "T6b 长期阻塞（guest BinInt 预处理常量比较）；退出条件：probe 通过 + 全量自举固定点；责任人：TCC 第二列/guest binary-C 线"),
    ("bin_runtime.py", "B1.0 二进制运行时差分 612 项（n≤32 词域口径）", False, None),
    ("binint_dialect.py", "B1.1 _BinInt 编译器降级 15 项", False, None),
    ("binchar.py", "B2.0 _BinChar 8-bit 容器 11 项", False, None),
    ("binmem.py", "B2.1 二进制缓冲/小端原语 32 项", False, None),
    ("binary_int_mode.py", "B2.2a binary-int 模式契约 8 项", False, None),
    ("binary_char_mode.py", "B2.2b binary-char 模式契约 9 项", False, None),
    ("bchar_libc.py", "B3.0 binary-char 字符串库 13 项", False, None),
    ("cpp_byvalue_guard.py", "类值形参语义守卫 5 项", False, None),
    ("cc_static.py", "trirv_cc 局部 static 契约 8 项", False, None),
    ("cc_binout.py", "trirv_cc octet 输出契约 4 项", False, None),
    ("cc_binread.py", "guest 二进制读 read8/fread8", False, None),
    ("cc_deep.py", "trirv_cc 深度/栈安全契约 12 项（fast：chain-1500 只 host 编译，guest 恒等移 slow）", False, None),
    ("cc_deep_heavy.py", "cc_deep 重子例（slow/full：chain-1500 guest stage1 字节恒等）", True, None),
    ("cc_host_matrix.py", "M4-1a host/guest 字节恒等矩阵 15 项（sizeof/边界/char/移位/常量折叠/TF40/布局/重定位/控制流/负例诊断；--red 8 变异）", False, None),
    ("trit_algebra.py", "三值代数对齐契约 27 项", False, None),
    ("mdiff.py",            "M 扩展差分 700 项",        True,  None),
    ("wasm_e2e.py",         "Wasm 三路差分 112 例(含 P3 浮点 19)", True, None),
    ("tritref_test.py",     "tryte 参考实现 46164 项",  True,  None),
    ("fuzz.py",             "随机指令 fuzz 1500",       True,  None),
    ("fuzz_mem.py",         "随机访存 fuzz 1000",       True,  None),
    ("fuzz_csr.py",         "随机 CSR fuzz 800",        True,  None),
    ("lsan_audit.py",       "Linux LSan 泄漏台账审计（已知台账放行、新泄漏翻红；--red 变异自证）", True, None),
]

# M4-1b Tier 0 成员表（2026-12-25 预审，宿主可判定的静态/契约锁；不调用 guest VM）。
# 入表纪律：每项必须在 SUITES 注册且 slow=False；目标墙钟 ≤30s；Tier 1/2 尚未建表。
TIER0_SCRIPTS = (
    "gate_impact.py",
    "cc_hir_spec_lock.py",
    "cc_hir_verify_lock.py",
    "cc_hir_f4_lock.py",
    "hir_backend_purity_lock.py",
    "slot_walk_merge_lock.py",
    "unsafe_block_lock.py",
    "hir_ast_boundary_lock.py",
    "musl_boundary_lock.py",
    "cc_ownership_lock.py",
    "test_script_paths.py",
    "w53_g3_entry_lock.py",
    "emitf_text_lock.py",
    "hir_pass_gate_lock.py",
)


def tier0_problems(tier0=None, suites=None):
    """Tier 0 成员表契约：已注册、slow=False、脚本存在、--tier 0 选择覆盖且不重复。"""
    tier0 = TIER0_SCRIPTS if tier0 is None else tier0
    suites = SUITES if suites is None else suites
    probs = []
    seen = set()
    by_script = {}
    for script, name, slow, gap in suites:
        if name is None:
            continue
        by_script.setdefault(script, []).append((name, slow, gap))
    for s in tier0:
        if s in seen:
            probs.append("重复成员 %s" % s)
        seen.add(s)
        rows = by_script.get(s)
        if not rows:
            probs.append("未注册成员 %s" % s)
            continue
        if len(rows) > 1:
            probs.append("成员重复注册 %s" % s)
        if rows[0][1]:
            probs.append("slow 成员 %s" % s)
        if not os.path.isfile(os.path.join(os.path.dirname(os.path.abspath(__file__)), s)):
            probs.append("脚本不存在 %s" % s)
    selected = {script for script, name, slow, gap in suites
                if name is not None and script in seen}
    for s in sorted(seen - selected):
        probs.append("--tier 0 未选中成员 %s" % s)
    return probs


_tier0_probs = tier0_problems(TIER0_SCRIPTS, SUITES)
if _tier0_probs:
    raise RuntimeError("TIER0_SCRIPTS 契约失败: %s" % "; ".join(_tier0_probs))


# ---------------------------------------------------------------------------
# L1a-4/L1a-5（2026-12-27）：三层门禁 Tier 1 / Tier 2。
#   Tier 2 = 全集（与 TRV_GATE_FULL=1 sh tools/ci_local.sh 同一清单、同一 EXCLUSIVE
#            串行尾——单真源，不复制第二份枚举）；
#   Tier 1 = 全集 − TIER1_EXCLUDED（排除集显式列出，每项带理由；其余全入）。
# 结构约束（tests/tier0_lock.py 机检）：TIER0 ⊆ TIER1 ⊆ 全集；TIER1 ∩ 排除集 = ∅；
# 排除集 ∪ TIER1 = 全集（无孤儿）。hir_general_c/hir_survey_tool 保留在 Tier 1——
# 它们的冷/热耗时波动（21.55s 热 ↔ ~330s 冷）正是 Tier 1「2–5 分钟」带宽的来源。
TIER1_EXCLUDED = (
    ("selfhost_l3.py", "VM 自编译长跑（冷缓存 ~20min；共享 master 依赖）"),
    ("selfhost_heap.py", "共享 master 依赖（warm 读数 0.3s 有欺骗性，冷缓存暴涨）"),
    ("w41_streaming_memory.py", "EXCLUSIVE 串行尾 + 共享 master 依赖"),
    ("w41d_phase_arena.py", "EXCLUSIVE 串行尾（毒化开/关自编译 2×~150s）"),
    ("lsan_audit.py", "ASan/UBSan 编译器构建 + 47 次编译（41s）；留给 Tier 2/全量"),
    ("cc_deep.py", "重差分长尾（fast 17.8s / 慢变体见 cc_deep_heavy）"),
    ("cc_deep_heavy.py", "slow/full 专用（505.95s：chain-1500 guest 自编译）"),
    ("tools/adiff.py", "A 扩展原子差分长尾（77.33s）"),
    ("mdiff.py", "M 扩展差分长尾（75.20s）"),
)
_TIER1_EXCL = {s for s, _why in TIER1_EXCLUDED}
_REG = {s for s, n, slow, gap in SUITES if n is not None}
_seen_t1 = set()
TIER1_SCRIPTS = tuple(s for s, n, slow, gap in SUITES
                      if n is not None and s not in _TIER1_EXCL
                      and not (s in _seen_t1 or _seen_t1.add(s)))


def tier_problems(tier0=None, tier1=None, excl=None, suites=None):
    """三层门禁契约（L1a-2/L1a-4/L1a-5）：Tier 0 成员表 + TIER0 ⊆ TIER1 ⊆ 全集 +
    TIER1 ∩ 排除集 = ∅ + 排除集 ∪ TIER1 = 全集（无孤儿）。供 import 期校验与
    tests/tier0_lock.py（--red 变异）共用。"""
    tier0 = TIER0_SCRIPTS if tier0 is None else tier0
    tier1 = TIER1_SCRIPTS if tier1 is None else tier1
    excl = set(_TIER1_EXCL if excl is None else excl)
    suites = SUITES if suites is None else suites
    probs = list(tier0_problems(tier0, suites))
    reg = {s for s, n, slow, gap in suites if n is not None}
    t0, t1 = set(tier0), set(tier1)
    if not t0 <= t1:
        probs.append("TIER0 ⊄ TIER1: %s" % sorted(t0 - t1))
    if t1 & excl:
        probs.append("TIER1 与排除集相交: %s" % sorted(t1 & excl))
    if excl - reg:
        probs.append("排除集含未注册套件: %s" % sorted(excl - reg))
    if t1 | excl != reg:
        probs.append("TIER1 ∪ 排除集 ≠ 全集（孤儿: %s）" % sorted(reg - t1 - excl))
    return probs


_tier_probs = tier_problems()
if _tier_probs:
    raise RuntimeError("Tier 成员表契约失败: %s" % "; ".join(_tier_probs))

FAIL_PAT = re.compile(r"(\[FAIL\]|^\s*FAIL\b|Traceback)"
                      r"|AddressSanitizer|UndefinedBehaviorSanitizer|LeakSanitizer"
                      r"|runtime error:", re.M)   # 末三段=sanitizer 门禁（--san）
NUM_PAT = re.compile(r"(\d+)\s*/\s*(\d+)")


SUMMARY_PATS = [
    (re.compile(r"总计\s*(\d+)\s*PASS\s*/\s*(\d+)\s*FAIL"),
     lambda a, b: f"{a} PASS / {b} FAIL"),                       # wasm
    (re.compile(r"差分校验：\s*(\d+)\s*项，失败\s*(\d+)"),
     lambda a, b: f"{a} 项 / {b} 失败"),                          # tritref
    (re.compile(r"(\d+)\s*passed[,，]\s*(\d+)\s*failed"),
     lambda a, b: f"{a} passed / {b} failed"),                   # isa 完整性
    (re.compile(r"(\d+)\s*/\s*(\d+)\s*通过"),
     lambda a, b: f"{a}/{b}"),                                   # 多数 e2e
    (re.compile(r"通过\s*(\d+).*失败\s*(\d+)"),
     lambda a, b: f"{a} 通过 / {b} 失败"),
]


def summarize(out):
    """抽一句摘要：优先套具体格式，其次 N/M，最后一行。"""
    for pat, fmt in SUMMARY_PATS:
        hits = pat.findall(out)
        if hits:
            return fmt(*hits[-1])
    for line in reversed(out.strip().splitlines()):
        m = NUM_PAT.search(line)
        if m and re.search(r"通过|passed|PASS|PASSED|一致", line):
            return f"{m.group(1)}/{m.group(2)}"
    for line in reversed(out.strip().splitlines()):
        if line.strip():
            return line.strip()[:46]
    return "(无输出)"


def run_one(script, name, known_gap, strict, timeout, fuzz_seed="0"):
    path = os.path.join(HERE, script)
    if not os.path.exists(path) and os.path.exists(os.path.join(ROOT, script)):
        path = os.path.join(ROOT, script)   # 兼容仓库根脚本（test_isa_completeness.py 等）
    if not os.path.exists(path):
        return "MISS", 0.0, "脚本不存在"
    env = dict(os.environ)
    if strict:
        env["TRV_CC_STRICT"] = "1"
    else:
        env["TRV_CC_STRICT"] = "0"   # --no-strict 是显式回退开关；默认 strict
    # fuzz 套件种子透传（ADR-29）：脚本读 argv[1]=seed；默认 0 可复现
    cmd = [PY, path]
    if fuzz_seed and script in ("fuzz.py", "fuzz_mem.py", "fuzz_csr.py"):
        cmd.append(str(fuzz_seed))
    timeout = max(timeout, SUITE_TIMEOUTS.get(script, 0))
    t0 = time.time()
    popen_kw = {"cwd": os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                "stdout": subprocess.PIPE, "stderr": subprocess.PIPE,
                "text": True, "env": env}
    if os.name != "nt":
        # 超时不能只杀 Python 套件：自编译类套件会留下 VM 子进程继续跑并占住 master 锁。
        popen_kw["start_new_session"] = True
    proc = subprocess.Popen(cmd, **popen_kw)
    try:
        out_s, err_s = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        if os.name != "nt":
            try:
                os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
            except ProcessLookupError:
                pass
        else:
            proc.kill()
        try:
            out_s, err_s = proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            out_s, err_s = "", ""
        return "TIMEOUT", time.time() - t0, f">{timeout}s"
    dt = time.time() - t0
    out = (out_s or "") + (err_s or "")
    bad = proc.returncode != 0 or bool(FAIL_PAT.search(out))
    if bad:
        return ("XFAIL" if known_gap else "FAIL"), dt, summarize(out)
    return ("XPASS" if known_gap else "PASS"), dt, summarize(out)


def _check_tcc_fresh():
    """S2/B1 教训#6 保险：trirv-tcc 二进制不得旧于任何源切片/头文件——
    git checkout 还原源后忘记 make 会导致整轮假崩盘/假绿（已踩 3 次）。
    过期即自动重链（而非仅告警），杜绝人肉 rm。"""
    import os, subprocess, glob
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    tcc = os.path.join(root, "tinycc", "trirv-tcc")
    if not os.path.exists(tcc):
        return
    srcs = glob.glob(os.path.join(root, "tinycc", "*.c")) + glob.glob(os.path.join(root, "tinycc", "*.h"))
    if any(os.path.getmtime(s) > os.path.getmtime(tcc) for s in srcs):
        subprocess.run(["make", "-C", os.path.join(root, "tinycc"), "trirv-tcc", "-j4"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    _check_tcc_fresh()
    ap = argparse.ArgumentParser()
    ap.add_argument("--fast", action="store_true", help="跳过慢套件")
    ap.add_argument("--only", default=None, help="只跑名字/脚本名含该子串的套件")
    ap.add_argument("--tier", type=int, choices=(0, 1, 2), default=None,
                    help="按层跑：0=宿主静态/契约锁（≤30s）；1=全集−长尾排除集（2–5min，冷缓存口径）；"
                         "2=全量（等价 TRV_GATE_FULL=1 ci_local.sh，含 EXCLUSIVE 串行尾）")
    ap.add_argument("--list", action="store_true", help="只列套件")
    ap.add_argument("--no-strict", action="store_true", help="不设 TRV_CC_STRICT")
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--san", action="store_true",
                    help="ASan/UBSan 构建编译器与 CVM 后跑全量（ADR-29 门禁），跑完恢复 O2")
    ap.add_argument("--jobs", type=int, default=1,
                    help="并行套件数（默认 1；门禁 hook 用 4）")
    ap.add_argument("--fuzz-seed", default="0",
                    help="fuzz 套件种子：数字、random（CSPRNG 展开并追加到 "
                         "tmp/fuzz-seeds.log 供精确回放，ADR-29）")
    args = ap.parse_args()
    sw = sweep_sys_tmp()
    if sw[0] and not args.list:
        print(f"  · tmp/sys_tmp 自动清理：删 {sw[0]} 个超 24h 弃件、释放 {sw[1]} 字节（余 {sw[2]} 个）")
    if args.fuzz_seed == "random":
        import secrets
        args.fuzz_seed = str(secrets.randbelow(1000000))
        os.makedirs(os.path.join(ROOT, "tmp"), exist_ok=True)
        head = subprocess.run(["git", "rev-parse", "--short", "HEAD"],
                              capture_output=True, text=True,
                              cwd=ROOT).stdout.strip()
        with open(os.path.join(ROOT, "tmp", "fuzz-seeds.log"), "a") as sf:
            sf.write(f"{time.strftime('%Y-%m-%dT%H:%M:%S')} "
                     f"seed={args.fuzz_seed} head={head or '?'}\n")
        print(f"  · fuzz 种子（CSPRNG，已存档 tmp/fuzz-seeds.log）：{args.fuzz_seed} @ {head or '?'}")

    # 去重（占位项 name=None 直接丢）
    seen, suites = set(), []
    for script, name, slow, gap in SUITES:
        if name is None or script in seen:
            continue
        seen.add(script)
        suites.append((script, name, slow, gap))
    if args.fast:
        suites = [s for s in suites if not s[2]]
    if args.only:
        k = args.only.lower()
        suites = [s for s in suites if k in s[0].lower() or k in s[1].lower()]
    if args.tier == 0:
        suites = [s for s in suites if s[0] in TIER0_SCRIPTS]
    elif args.tier == 1:
        suites = [s for s in suites if s[0] in set(TIER1_SCRIPTS)]
    elif args.tier == 2:
        print("  · --tier 2 = 全集（与 ci_local.sh 全量同一清单与 EXCLUSIVE 串行尾；单真源）")
    if args.list:
        for script, name, slow, gap in suites:
            print(f"{'慢' if slow else '  '}  {script:26s} {name}"
                  + (f"   [已知缺口: {gap}]" if gap else ""))
        return 0

    print("TriRV 全量测试")
    print(f"  · HOSTCC={HOSTCC}   JOBS={max(1, args.jobs)}")
    for note in _build_binaries():
        print(f"  · {note}")
    if args.san:
        for note in _build_san():
            print(f"  · [san] {note}")
    print(f"  · TRV_CC_STRICT={'0' if args.no_strict else '1'}"
          + ("   SAN=1" if args.san else "") + f"   套件={len(suites)}")
    print()

    rows = []
    t_all = time.time()
    jobs = max(1, args.jobs)
    # 重套件先发：并行 worker 数有限，长尾由最早启动的套件决定。
    # 稳定排序，重套件之间与轻套件之间保持注册顺序。
    HEAVY = {"float_libc_e2e.py", "cpp_semantics_fuzz.py",
             "adiff.py", "cpp_cport_scale.py",
             "cc_deep_heavy.py", "cc_deep.py", "dual_fuzz.py"}
    # 独占套件：VM 自编译类（W4.1 细块视图锁）在 --jobs > 1 时不能与其他套件抢 CPU。
    # 2026-12-24 隔离全量 @ddb1548 的 W4.1 首跑 TIMEOUT 即并发压测所致（串行重试 PASS）。
    # 这些套件在并行批全部结束后再逐个串行跑；列表按需增补，不改变套件注册顺序。
    EXCLUSIVE = {"w41_streaming_memory.py", "w41d_phase_arena.py"}
    suites.sort(key=lambda s: 0 if os.path.basename(s[0]) in HEAVY else 1)
    # 内外层并行协调：套件内部并行度 × 外层 jobs 不超过逻辑核数。
    # 串行门禁时允许单个套件内部 4 路，避免浪费空闲核。
    _cpus = os.cpu_count() or 4
    os.environ["TRV_SUITE_JOBS"] = str(4 if jobs <= 4 else max(1, _cpus // jobs))
    if jobs == 1 or args.san:
        for script, name, slow, gap in suites:
            status, dt, summary = run_one(script, name, gap, not args.no_strict,
                                          args.timeout, fuzz_seed=args.fuzz_seed)
            rows.append((script, name, status, dt, summary))
            print(f"  {status:7s} {name:26s} {dt:6.2f}s  {summary}")
            sys.stdout.flush()
    else:
        from concurrent.futures import ThreadPoolExecutor, as_completed
        done = {}
        def work(item):
            script, name, slow, gap = item
            return item, run_one(script, name, gap, not args.no_strict,
                                 args.timeout, fuzz_seed=args.fuzz_seed)
        par = [s for s in suites if os.path.basename(s[0]) not in EXCLUSIVE]
        exc = [s for s in suites if os.path.basename(s[0]) in EXCLUSIVE]
        with ThreadPoolExecutor(max_workers=jobs) as ex:
            futs = [ex.submit(work, s) for s in par]
            for fut in as_completed(futs):
                (script, name, slow, gap), (status, dt, summary) = fut.result()
                done[script] = (status, dt, summary)
                print(f"  {status:7s} {name:26s} {dt:6.2f}s  {summary}")
                sys.stdout.flush()
        # 独占串行段：此时并行 worker 已全部收工，VM 自编译类套件独占机器。
        for script, name, slow, gap in exc:
            print(f"  EXCL    {name:26s} （独占串行）")
            sys.stdout.flush()
            status, dt, summary = run_one(script, name, gap, not args.no_strict,
                                          args.timeout, fuzz_seed=args.fuzz_seed)
            done[script] = (status, dt, summary)
            print(f"  {status:7s} {name:26s} {dt:6.2f}s  {summary}")
            sys.stdout.flush()
        rows = [(script, name, done[script][0], done[script][1], done[script][2])
                for script, name, slow, gap in suites]

    # 负载抖动鲁棒性：超时套件串行重试一次（真挂死会连续两次超时仍 FAIL）
    retry_idx = [i for i, r in enumerate(rows)
                 if r[2] == "TIMEOUT" or
                 (r[2] == "FAIL" and "TimeoutExpired" in (r[4] or ""))]
    for i in retry_idx:
        script, name, status, dt, summary = rows[i]
        print(f"  RETRY   {name:26s} （{status}，串行重试一次）")
        sys.stdout.flush()
        st, dt2, su = run_one(script, name, next(
            g for s, _n, _sl, g in SUITES if s == script),
            not args.no_strict, args.timeout, fuzz_seed=args.fuzz_seed)
        rows[i] = (script, name, st, dt2, su)
        print(f"  {st:7s} {name:26s} {dt2:6.2f}s  {su}")
        sys.stdout.flush()

    if args.san:
        for note in _restore_o2():
            print(f"  · [san] {note}")
    total = time.time() - t_all
    n = {k: sum(1 for r in rows if r[2] == k)
         for k in ("PASS", "FAIL", "XFAIL", "XPASS", "TIMEOUT", "MISS")}
    print("\n" + "=" * 72)
    print(f"合计 {len(rows)} 套，用时 {total:.1f}s："
          f"PASS {n['PASS']}，FAIL {n['FAIL']}，XFAIL {n['XFAIL']}，"
          f"XPASS {n['XPASS']}，TIMEOUT {n['TIMEOUT']}，MISS {n['MISS']}")
    if n["XFAIL"]:
        print("已知缺口（不阻断）：")
        for script, name, status, _dt, _s in rows:
            if status == "XFAIL":
                gap = next(g for s, _n, _sl, g in SUITES if s == script and g)
                print(f"  - {name}：{gap}")
    if n["FAIL"] or n["TIMEOUT"] or n["MISS"]:
        print("失败：")
        for script, name, status, _dt, s in rows:
            if status in ("FAIL", "TIMEOUT", "MISS"):
                print(f"  - {name}（{script}）：{s}")
        return 1
    print("全部通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
