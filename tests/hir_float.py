#!/usr/bin/env python3
"""W2.2-S18 FLOAT 双轨锁（28 个目标函数 + 6 个 _Complex 排除钉，2026-12-23）。

RFC-M4-05 受理（条件绑定）后的 S18 红锁：把 C 前端 IR 路径的浮点数据面钉在现行
Typed-HIR 既有节点上（H_CONST 的 TF45 raw / H_FBIN / H_FUN / H_FCMP / H_CONV，0 新节点）。

目标面（实测 B0 2401 函数 / 回退 119 中的 FLOAT 34 − 6 _Complex = 28）：
  · tests/matrix/float.c 12：half / mix_args（double 返回 gate）+ 10 个 MATRIX_SHAPES 函数
  · tests/matrix/bool_conv.c 5：make_half / sh_cast_half / sh_decl_small / sh_param_arg / sh_neg_zero
  · tests/matrix/cmp_expr.c 4：sh_float_generic / sh_float_store / sh_float_arith / sh_logical_int
  · tests/matrix/cond_expr.c 1：sh_double_arms
  · tests/matrix/aggregate_init.c 4 个非 complex 形状：sh_static_float_negative /
    sh_static_int_to_float / sh_static_float_member / sh_static_float_cond
  · tests/corpus/guest_float_consts.c:main、tests/corpus/c11_c23/14_c23_keywords.c:main

判据：
  A 语义 + 字节：每个形态/整文件在模式 0 与 IR 路径各编一次，`.trv` 逐字节相同，
    VM 退出码 = 宿主 clang（外部 oracle）读数；有的形状经矩阵 MATRIX_ONLY 单独跑。
  B 准入防真空：被编译文件里 28 个目标函数的 HIRFN 必须全为 1；6 个 _Complex 分量函数
    （aggregate_init.c 的 sh_static_complex_scalar / sh_static_complex_nested /
    sh_static_complex_array / sh_bnd_static_complex_sibling / sh_bnd_static_complex_union /
    sh_bnd_local_static_complex）必须仍为 0（硬排除，不以 TF45 误编整数载荷）。

改前必红：基线 28 个目标函数全是 HIRFN=0，B 段 28 个准入钉必红（A 段仍应全绿，证锁不是
靠错误期望或旧路径差异造成的假红）。--red：变异体证明锁能抓住回退/错编，见 MUTATIONS。
"""
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _build_cache import build_host_cc
from _hir_probe import gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit

ROOT = _bootstrap._R
MDIR = os.path.join(ROOT, "tests", "matrix")
CDIR = os.path.join(ROOT, "tests", "corpus")

# (矩阵模块, 形状名, 形状函数名) —— 覆盖目标函数；bool_conv 的 make_half 由 bnd_return_half 调用。
MATRIX_SHAPES = [
    ("float.c", "float_add_eq", "sh_add_eq"),
    ("float.c", "float_mul_div", "sh_mul_div"),
    ("float.c", "float_cmp_rel", "sh_cmp_rel"),
    ("float.c", "float_mixed_conv", "sh_mixed_conv"),
    ("float.c", "float_call_return", "sh_call_return"),
    ("float.c", "bnd_dyadic_eq", "sh_dyadic_eq"),
    ("float.c", "bnd_trunc_zero", "sh_trunc_zero"),
    ("float.c", "bnd_mix_call_args", "sh_mix_call_args"),
    ("float.c", "bnd_neg_zero_cmp", "sh_neg_zero_cmp"),
    ("float.c", "bnd_negative_unary", "sh_negative_unary"),
    ("bool_conv.c", "pos_cast_half", "sh_cast_half"),
    ("bool_conv.c", "pos_decl_small", "sh_decl_small"),
    ("bool_conv.c", "pos_param_arg", "sh_param_arg"),
    ("bool_conv.c", "bnd_neg_zero", "sh_neg_zero"),
    ("bool_conv.c", "bnd_return_half", "sh_return_half"),
    ("cmp_expr.c", "pos_float_generic", "sh_float_generic"),
    ("cmp_expr.c", "pos_float_store", "sh_float_store"),
    ("cmp_expr.c", "pos_float_arith", "sh_float_arith"),
    ("cmp_expr.c", "bnd_logical_int", "sh_logical_int"),
    ("cond_expr.c", "pos_double_arms", "sh_double_arms"),
    ("aggregate_init.c", "pos_static_float_negative", "sh_static_float_negative"),
    ("aggregate_init.c", "pos_static_int_to_float", "sh_static_int_to_float"),
    ("aggregate_init.c", "pos_static_float_member", "sh_static_float_member"),
    ("aggregate_init.c", "pos_static_float_cond", "sh_static_float_cond"),
]

# 文件 → 目标函数（B 段逐名钉 HIRFN=1）。28 个。
TARGET_FNS = {
    "tests/matrix/float.c": [
        "half", "mix_args", "sh_add_eq", "sh_mul_div", "sh_cmp_rel", "sh_mixed_conv",
        "sh_call_return", "sh_dyadic_eq", "sh_trunc_zero", "sh_mix_call_args",
        "sh_neg_zero_cmp", "sh_negative_unary",
    ],
    "tests/matrix/bool_conv.c": [
        "make_half", "sh_cast_half", "sh_decl_small", "sh_param_arg", "sh_neg_zero",
    ],
    "tests/matrix/cmp_expr.c": [
        "sh_float_generic", "sh_float_store", "sh_float_arith", "sh_logical_int",
    ],
    "tests/matrix/cond_expr.c": ["sh_double_arms"],
    "tests/matrix/aggregate_init.c": [
        "sh_static_float_negative", "sh_static_int_to_float",
        "sh_static_float_member", "sh_static_float_cond",
    ],
    "tests/corpus/guest_float_consts.c": ["main"],
    "tests/corpus/c11_c23/14_c23_keywords.c": ["main"],
}

# 6 个 _Complex 分量函数：S18 硬排除，HIRFN 必须保持 0。
COMPLEX_FNS = [
    "sh_static_complex_scalar", "sh_static_complex_nested", "sh_static_complex_array",
    "sh_bnd_static_complex_sibling", "sh_bnd_static_complex_union", "sh_bnd_local_static_complex",
]

CORPUS_FILES = [
    ("tests/corpus/guest_float_consts.c", "c11", 0, True),
    # 14_c23_keywords 的 `sizeof(x) != 9` 是目标模型（double 9 tryte）；宿主 clang sizeof=8
    # 返回 2，属宿主/目标差异，不拿宿主退出码当该文件期望值；目标期望 0（手算/既有语料口径）。
    ("tests/corpus/c11_c23/14_c23_keywords.c", "c23", 0, False),
]

SHAPE_RE = re.compile(r"\bX\((\w+),\s*(\w+)\)")


def _host_table(path, std, out):
    r = subprocess.run(["clang", "-std=" + std, "-O0", "-w", "-o", out, path],
                       cwd=ROOT, capture_output=True, text=True)
    if r.returncode:
        return None, one_line(r.stderr, 200)
    p = subprocess.run([out], capture_output=True, text=True)
    tab = {}
    for ln in (p.stdout or "").splitlines():
        q = ln.split()
        if len(q) == 2 and q[1].lstrip("-").isdigit():
            tab[q[0]] = int(q[1]) & 0xFF
    return tab, ""


def _host_exit(src, std, out):
    r = subprocess.run(["clang", "-std=" + std, "-O0", "-w", "-o", out, src],
                       cwd=ROOT, capture_output=True, text=True)
    if r.returncode:
        return None, one_line(r.stderr, 200)
    return subprocess.run([out], capture_output=True).returncode, ""


def _one_shape(cc, mod, shape, fn, expect, d):
    src = os.path.join(d, "s_%s_%s.c" % (mod.replace(".", "_"), fn))
    with open(src, "w") as fp:
        fp.write("#define MATRIX_ONLY %s\n" % fn)
        with open(os.path.join(MDIR, mod), encoding="utf-8") as mf:
            fp.write(mf.read())
    trvs = []
    exits = []
    st = {}
    for mode in (0, 1):
        trv = os.path.join(d, "s_%s_%s_%d.trv" % (mod.replace(".", "_"), fn, mode))
        r = gcompile(cc, [rel(src), rel(trv)], mode)
        if r.returncode != 0:
            return shape, fn, None, None, None, "mode%d 编不过: %s" % (mode, one_line(r.stderr, 220))
        with open(trv, "rb") as f:
            trvs.append(f.read())
        exits.append(vm_exit(trv))
        if mode == 1:
            st = stats(r.stderr)
    return fn, shape, trvs, exits, st, ""


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    # 宿主每个矩阵模组一次（整模块宿主输出表 = 形状期望值的外部 oracle）
    tables, errs = {}, {}
    for mod in sorted({m for m, _, _ in MATRIX_SHAPES}):
        exe = os.path.join(d, "host_" + mod.replace(".", "_"))
        tables[mod], errs[mod] = _host_table(os.path.join(MDIR, mod), "c11", exe)
    jobs = [(mod, shape, fn, tables.get(mod, {}).get(shape)) for mod, shape, fn in MATRIX_SHAPES]
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        results = list(ex.map(lambda j: _one_shape(cc, j[0], j[1], j[2], j[3], d), jobs))
    seen_stats = {}
    for (mod, shape, fn, expect), (rfn, rshape, trvs, exits, st, why) in zip(jobs, results):
        tag = "%s/%s(%s)" % (mod, rshape, rfn)
        ok = (why == "" and trvs is not None and expect is not None
              and trvs[0] == trvs[1] and exits[0] == expect and exits[1] == expect)
        emit("A %s 两轨产物逐字节相同且 VM 退出码 = 宿主 %r" % (tag, expect), ok,
             why or "m0=%r m1=%r expect=%r bytes=%s" % (
                 exits[0] if exits else None, exits[1] if exits else None, expect,
                 "same" if trvs and trvs[0] == trvs[1] else "DIFF"))
        if st:
            seen_stats.setdefault("tests/matrix/" + mod, st)

    corpus_stats = {}
    for relsrc, std, want, host_oracle in CORPUS_FILES:
        src = os.path.join(ROOT, relsrc)
        if host_oracle:
            hexe = os.path.join(d, "hostc_" + os.path.basename(src))
            hexit, herr = _host_exit(src, std, hexe)
            expect = hexit
        else:
            herr, expect = "", want
        trvs, exits, st = [], [], {}
        for mode in (0, 1):
            trv = os.path.join(d, "c_%s_%d.trv" % (os.path.basename(src), mode))
            r = gcompile(cc, [rel(src), rel(trv)], mode)
            if r.returncode != 0:
                emit("A %s 两轨可编且退出码 = 期望 %r" % (relsrc, expect), False,
                     "mode%d 编不过: %s" % (mode, one_line(r.stderr, 220)))
                trvs = None
                break
            with open(trv, "rb") as f:
                trvs.append(f.read())
            exits.append(vm_exit(trv))
            if mode == 1:
                st = stats(r.stderr)
        if trvs is not None:
            corpus_stats[relsrc] = st
            emit("A %s 两轨产物逐字节相同且 VM 退出码 = 期望 %r" % (relsrc, expect),
                 trvs[0] == trvs[1] and exits[0] == expect and exits[1] == expect,
                 (herr or "") + " m0=%r m1=%r expect=%r bytes=%s" % (
                     exits[0], exits[1], expect, "same" if trvs[0] == trvs[1] else "DIFF"))

    for path, fns in TARGET_FNS.items():
        st = corpus_stats.get(path) or seen_stats.get(path)
        if st is None:
            emit("B %s 目标函数走 IR 路径（无 HIRFN 读数）" % path, False, "没有可用的 mode1 HIRFN 记录")
            continue
        for fn in fns:
            emit("B %s:%s HIRFN=1（28 目标之一）" % (path, fn), st.get(fn) == 1,
                 "实际 HIRFN=%r" % st.get(fn))
    ast = seen_stats.get("tests/matrix/aggregate_init.c") or {}
    for fn in COMPLEX_FNS:
        emit("B %s:%s _Complex 排除（HIRFN=0）" % ("tests/matrix/aggregate_init.c", fn),
             ast.get(fn) == 0, "实际 HIRFN=%r" % ast.get(fn))


# 变异自证：准入退回 → B 段必红；二进制发射错算 → A 段必红。
MUT_ADMIT = [
    dict(tag="退回 S18 准入：hir_leaf_ok 不再收浮点字面量",
         subs=[("    if(n->s&&!strcmp(n->s,TRV_FLT_MARK))\n"
                "        return ast_node_ty(n)&&type_is_float_t(ast_node_ty(n))&&!type_is_complex_t(ast_node_ty(n));",
                "    if(n->s&&!strcmp(n->s,TRV_FLT_MARK))\n"
                "        return 0;")]),
]
MUT_EMIT = [
    dict(tag="H_FBIN 的 H_OP_MUL 错发 FADD（自然错值/字节差）",
         subs=[("    { const char *fop = n->sub==H_OP_ADD?\"FADD\":n->sub==H_OP_SUB?\"FSUB\":\n"
                "                        n->sub==H_OP_MUL?\"FMUL\":n->sub==H_OP_DIV?\"FDIV\":NULL;",
                "    { const char *fop = n->sub==H_OP_ADD?\"FADD\":n->sub==H_OP_SUB?\"FSUB\":\n"
                "                        n->sub==H_OP_MUL?\"FADD\":n->sub==H_OP_DIV?\"FDIV\":NULL;")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_EMIT, "A", sub="red_emit")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S18 FLOAT 双轨锁（28 目标 + 6 复杂排除）", run_all, red))
