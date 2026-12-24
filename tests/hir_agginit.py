#!/usr/bin/env python3
"""W2.2-S19 AGGINIT 三列红锁（36 个 solo 真 AGGINIT，RFC 边界内复用既有 HIR 节点）。

目标面（S19-0/1 只读核对通过，2026-12-23）：
  · 36 个 solo 函数：聚合体拷贝赋值（RHS N_INDEX/N_DEREF）+ 聚合体声明拷贝（N_DEREF/N_INDEX）
    + 声明初始化列表浮点→_Bool + 聚壳三目声明。0 新节点（H_S_COPY / H_S_STORE / H_FRAME /
    H_INDEX / H_BIN -1 / H_CONV 既有形态），不触发 RFC-M4-07。
  · 4 类形态矩阵（宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN=1）：
      A 聚合体拷贝赋值（下标 / 解引用）2 格
      B 聚合体声明拷贝（下标 / 解引用）2 格
      C 初始化列表浮点→_Bool（0.5 / -0.0）2 格
      D 聚合体三目声明（then / else）2 格
  · 目标文件 HIRFN 钉：36 个目标函数（清单见 TARGET_FNS；cc/cc.c 单编译约 35s，故该文件只测
    mode1 的 HIRFN 钉——两轨字节恒等由 G-HIR-DUALTRACK 全表门禁覆盖）。
  · 拒绝钉：90_reject_complex.c（`_Complex` 边界；W4.1d A1 起改为显式拒绝）两轨都必须非零退出、
    诊断含 `UNSUPPORTED: _Complex`、不产出产物——原 HIRFN=0 排除钉随之改写；5 个复合字面量函数
    已由 S22 COMPLIT 锁接管（`tests/hir_complit.py`）；cc/cc.c:main 原为 STATIC 重叠，S20 落地后
    已由 S20 锁接管（不再排除）。

判据：
  A 语义：形态矩阵两轨 .trv 逐字节相同，VM 退出码 = 宿主 clang = 手算期望；非 cc.c 目标文件
    两轨 .trv 逐字节相同。
  B 准入防真空：36 个目标函数 HIRFN=1；`_Complex` 边界文件两轨显式拒绝。

改前必红：基线 36 个目标函数全是 HIRFN=0，B 段必红（形态矩阵 A 段仍应全绿，证锁不是靠错误
期望或旧路径差异造成假红）。--red 变异体证明锁能抓住回退/错编。
用法：python3 tests/hir_agginit.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]
CPPINC = PINC + ["-I", "cpp/c"]

# 36 个 solo 真 AGGINIT 目标（S19-1 逐函数确认无设计性回退）。
# (文件, [目标函数名...]) —— 36 个目标全在 B 段逐名钉 HIRFN=1。
TARGET_FNS = {
    "cc/cc.c": [
        "type_struct", "type_struct_complete", "type_qualified", "pp_undef",
        "vmt_drop_fn", "volp_drop_fn", "rec_block_append_fblocks", "gen_init_list_node",
        "hir_init_list_ok", "hr_emit_compound_raw", "gen_func_hir", "ast_depth_ok",
        "init_encode", "hr_init_build",
    ],
    "cc/type.c": ["type_struct", "type_struct_complete", "type_qualified"],
    "tests/corpus/type_whitebox.c": [
        "type_struct", "type_struct_complete", "type_qualified",
        "t_m1_memptr", "t_m1_class", "t_arena_ctx",
    ],
    "cpp/c/cpp_ast.c": ["ast_deep_copy"],
    "cpp/c/cpp_lower_eh_stmt.c": ["eh_try", "l_eh_stmt"],
    "cpp/c/cpp_lower_stmt.c": ["l_body_scope", "l_stmt", "l_stmt1"],
    "cpp/c/cpp_lower_switch.c": ["l_switch_stmt"],
    "cpp/c/cpp_parser_class.c": ["p_class_body"],
    "cpp/c/cpp_sema_build.c": ["link_wrap"],
    "cpp/c/cpp_sema_clcheck.c": ["wrap_append"],
    "cpp/c/cpp_sema_special.c": ["arg_wrap"],
    "tests/matrix/bool_conv.c": ["sh_member_half"],
    "tests/matrix/cond_expr.c": ["sh_struct_value"],
}

# `_Complex` 边界：W4.1d A1 显式拒绝（两轨都拒、无产物）。
REJECT_FILES = ["tests/corpus/c11_c23/90_reject_complex.c"]

# cc/cc.c 单次 host 编译约 35s：red lock 只测 mode1 的 HIRFN 钉；其余文件两轨都编，逐字节对比。
CC_BIG = "cc/cc.c"

FLAGS = {}
for _p in list(TARGET_FNS):
    FLAGS[_p] = CPPINC if _p.startswith("cpp/c/") else PINC

# 4 类形态矩阵；期望退出码手算，宿主 clang 必须同值。
SHAPES = [
    ("A_assign_index_local",
     "struct S { int a; int b; };\n"
     "int f(void)\n{\n"
     "    struct S a[2];\n"
     "    a[0].a = 1; a[0].b = 2;\n"
     "    a[1] = a[0];\n"
     "    return a[1].a * 10 + a[1].b;\n"
     "}\n", 12),
    ("A_assign_index_global",
     "struct S { int a; int b; };\n"
     "struct S g[2];\n"
     "int f(void)\n{\n"
     "    g[0].a = 4; g[0].b = 5;\n"
     "    g[1] = g[0];\n"
     "    return g[1].a * 10 + g[1].b;\n"
     "}\n", 45),
    ("A_assign_deref",
     "struct S { int a; int b; };\n"
     "int f(void)\n{\n"
     "    struct S x; struct S y;\n"
     "    struct S *px = &x;\n"
     "    struct S *py = &y;\n"
     "    y.a = 3; y.b = 4;\n"
     "    *px = *py;\n"
     "    return x.a * 10 + x.b;\n"
     "}\n", 34),
    ("B_decl_index",
     "struct S { int a; int b; };\n"
     "int f(void)\n{\n"
     "    struct S a[2];\n"
     "    a[0].a = 7; a[0].b = 8;\n"
     "    struct S s = a[0];\n"
     "    return s.a * 10 + s.b;\n"
     "}\n", 78),
    ("B_decl_deref",
     "struct S { int a; int b; };\n"
     "int f(void)\n{\n"
     "    struct S src;\n"
     "    struct S *p = &src;\n"
     "    src.a = 2; src.b = 9;\n"
     "    struct S dst = *p;\n"
     "    return dst.a * 10 + dst.b;\n"
     "}\n", 29),
    ("C_initlist_bool_half",
     "struct S { _Bool b; };\n"
     "int f(void)\n{\n"
     "    struct S s = { 0.5 };\n"
     "    return s.b;\n"
     "}\n", 1),
    ("C_initlist_bool_negzero",
     "struct S { _Bool b; };\n"
     "int f(void)\n{\n"
     "    struct S s = { -0.0 };\n"
     "    return s.b + 10;\n"
     "}\n", 10),
    ("D_ternary_struct_then",
     "struct S { int a; int b; };\n"
     "int f(void)\n{\n"
     "    int c = 1;\n"
     "    struct S x = {1, 2};\n"
     "    struct S y = {3, 4};\n"
     "    struct S z = c ? x : y;\n"
     "    return z.a * 10 + z.b;\n"
     "}\n", 12),
    ("D_ternary_struct_else",
     "struct S { int a; int b; };\n"
     "int f(void)\n{\n"
     "    int c = 0;\n"
     "    struct S x = {1, 2};\n"
     "    struct S y = {3, 4};\n"
     "    struct S z = c ? x : y;\n"
     "    return z.a * 10 + z.b;\n"
     "}\n", 34),
]


def _file_pin(cc, d, path):
    """编译一个目标/排除文件 → (path, path 状态明细, 目标/排除的 stats, 是否两轨字节同, 错误)。"""
    src = rel(os.path.join(ROOT, path))
    flags = FLAGS.get(path, PINC)
    st = None
    blobs = []
    modes = (1,) if path == CC_BIG else (0, 1)
    err = ""
    for mode in modes:
        trv = os.path.join(d, "f_%s_%d.trvo" % (path.replace("/", "_").replace(".", "_"), mode))
        r = gcompile(cc, flags + [src, rel(trv)], mode)
        if r.returncode != 0:
            err = "mode%d 编不过: %s" % (mode, one_line(r.stderr, 260))
            break
        if mode == 1:
            st = stats(r.stderr or "")
        try:
            with open(trv, "rb") as fp:
                blobs.append(fp.read())
        except OSError as ex:
            err = "读产物失败: %s" % ex
            break
    same = (len(blobs) == len(modes) and all(b == blobs[0] for b in blobs)) if not err else False
    return path, st, same, err, modes


def _shape(cc, d, shape):
    tag, src, expect = shape
    stem = os.path.join(d, "s_" + tag)
    csrc = stem + ".c"
    with open(csrc, "w") as fp:
        fp.write(src + "int main(void)\n{\n    return f();\n}\n")
    hs = stem + ".host"
    hr = hcompile([rel(csrc), "-o", hs])
    host = None
    herr = ""
    if hr.returncode == 0:
        host = subprocess.run([hs], capture_output=True).returncode
    else:
        herr = one_line(hr.stderr, 200)
    trvs, exits, st, err = [], [], {}, ""
    for mode in (0, 1):
        trv = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(csrc), rel(trv)], mode)
        if r.returncode != 0:
            err = "mode%d 编不过: %s" % (mode, one_line(r.stderr, 240))
            break
        if mode == 1:
            st = stats(r.stderr or "")
        exits.append(vm_exit(trv))
        try:
            with open(trv, "rb") as fp:
                trvs.append(fp.read())
        except OSError as ex:
            err = "读产物失败: %s" % ex
            break
    same = len(trvs) == 2 and trvs[0] == trvs[1]
    return tag, host, herr, exits, st, same, err, expect


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    files = list(TARGET_FNS)
    uniq_files = sorted(set(files))
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        file_res = list(ex.map(lambda p: _file_pin(cc, d, p), uniq_files))
        shape_res = list(ex.map(lambda s: _shape(cc, d, s), SHAPES))

    by_file = {p: (st, same, err, modes) for p, st, same, err, modes in file_res}
    # A/B 目标钉：小文件两轨逐字节；cc/cc.c 只做 mode1 HIRFN 钉（字节恒等归 hir_general_c）。
    for path in sorted(TARGET_FNS):
        st, same, err, modes = by_file.get(path, ({}, False, "未编译", ()))
        if path != CC_BIG:
            emit("A %s 两轨 .trvo 逐字节相同" % path, same and not err, err or "两轨字节不同")
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（S19 目标）" % (path, fn), st.get(fn) == 1,
                 "实际 HIRFN=%r%s" % (st.get(fn), (" " + err) if err else ""))

    # A1 拒绝钉：`_Complex` 边界两轨显式拒绝、不产物
    for path in REJECT_FILES:
        src = rel(os.path.join(ROOT, path))
        for mode in (0, 1):
            trv = os.path.join(d, "rej_%s_%d.trvo" % (os.path.basename(path).replace(".", "_"), mode))
            if os.path.exists(trv):
                os.remove(trv)
            r = gcompile(cc, PINC + [src, rel(trv)], mode)
            err = (r.stderr or "") + (r.stdout or "")
            ok = r.returncode != 0 and "UNSUPPORTED: _Complex" in err and not os.path.exists(trv)
            emit("B %s A1 _Complex 显式拒绝（mode%d）" % (path, mode), ok,
                 "rc=%d 产物=%s %s" % (r.returncode, os.path.exists(trv), one_line(err, 200)))

    # 4 类形态矩阵：A 两轨值/字节；B 目标函数 f 真走 IR。
    for tag, host, herr, exits, st, same, err, expect in shape_res:
        ok_a = (not err and host == expect and exits == [expect, expect] and same)
        why = err or herr
        if not why:
            why = "host=%r exits=%r expect=%r bytes=%s" % (
                host, exits, expect, "same" if same else "DIFF")
        emit("A %s 宿主/模式0/IR 三列退出码 = 手算 %d 且两轨逐字节相同" % (tag, expect), ok_a, why)
        emit("B %s 被测函数 f HIRFN=1" % tag, st.get("f") == 1,
             "实际 HIRFN=%r%s" % (st.get("f"), (" " + err) if err else ""))


# --red 变异自证：准入退回 B 段红；整块拷贝长度置 0 A 段红。
MUT_ADMIT = [
    dict(tag="退回 S19 准入：hir_agg_copy_rhs_ok 不再收 N_INDEX/N_DEREF 右值",
         subs=[("    if(rhs->k==N_DEREF||rhs->k==N_INDEX){\n"
                "        Type *rt=ast_node_ty(rhs);\n"
                "        if(!rt||!type_is_rec_t(rt)||!type_compatible(dstty,rt)||type_is_volatile(rt)) return 0;\n"
                "        if(rhs->k==N_DEREF) return rhs->e!=NULL&&hir_expr_tree(rhs->e);\n"
                "        return hir_index_addr_ok(rhs);\n"
                "    }\n",
                "    if(rhs->k==N_DEREF||rhs->k==N_INDEX) return 0;\n")]),
]
MUT_VALUE = [
    dict(tag="H_S_COPY 解引用/声明拷贝整块长度置 0（自然错值/字节差）",
         subs=[("        copy_words(dst,src,sz);\n",
                "        copy_words(dst,src,0);\n")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_agginit_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_agginit_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S19 AGGINIT 三列红锁（36 solo）", run_all, red))
