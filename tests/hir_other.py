#!/usr/bin/env python3
"""W2.2-S26 OTHER 7 三列红锁（2026-12-23，S26-2）。

口径（S26-0/1 将确认）：OTHER 7 目标（33_bool main / 93_bitint main /
aggregate_init:sh_bnd_static_negative_zero / c23:sh_bitint_small /
declarator:sh_multi_declarators / cc/cc.c:hv_const_ok / cc/hir.c:hv_const_ok）全部
无设计性回退，复用既有 HIR 节点：
  - `_Bool` ++/--：hir_incdec_lv_ok 局部准入收 TY_BOOL；H_LOCAL 前缀补 bitint/bool
    归一（镜像 legacy N_PREINC 末尾 bitint_canon_t/bool_canon_value）；
  - `_BitInt`：hir_scalar_word 收 TY_BITINT（H_LOAD/H_S_STORE/H_CONV 既有 bitint
    规范化）；成员赋值语句补 bitint_canon_t（镜像 legacy eval_store 底部）；
  - 浮点真值三目：hir_expr_tree N_IF 收浮点标量条件 + hr_brfalse/brtrue 镜像
    legacy gen_brfalse/brtrue 的 emit_ftruth 浮点真值分支；
  - 嵌套成员取址：hir_expr_tree N_ADDR 成员分支允许 N_MEMBER 基址（hir_dot_chain_ok）、
    允许 union 基址，像既有地址发射；
  - `&局部数组`：N_ADDR N_VAR 允许数组槽（H_FRAME 指向数组）。
预期回退 21（S25 后 20）→13（enum-VLA 6 + `_Complex` 7）；W4.1d A-2 后 7 = `_Complex`；A1 后 `_Complex` 转显式拒绝，本锁目标与形态不受影响。

形态矩阵（宿主 clang / 模式 0 / IR 退出码 + 两轨 .trv 逐字节 + f HIRFN=1，16 格）：
  bool_post_inc / bool_pre_inc / bool_pre_dec / bool_post_dec / bool_loop_inc /
  bitint_signed_wrap / bitint_unsigned_wrap / bitint_member_assign / bitint_sizeof /
  negzero_false / negzero_true / addr_local_array / multi_decl_mix /
  addr_nested_member / addr_nested_union / addr_ptr_chain。
改前必红：7 目标 HIRFN=0、16 形态 f HIRFN=0（A 段全绿）。
--red 变异自证：各准入/规范化退回 B 红 + 值变异 A 红。
用法：python3 tests/hir_other.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]

TARGET_FNS = {
    "tests/corpus/c11_c23/33_bool.c": ["main"],
    "tests/corpus/c11_c23/93_bitint.c": ["main"],
    "tests/matrix/aggregate_init.c": ["sh_bnd_static_negative_zero"],
    "tests/matrix/c23.c": ["sh_bitint_small"],
    "tests/matrix/declarator.c": ["sh_multi_declarators"],
    "cc/cc.c": ["hv_const_ok"],
    "cc/hir.c": ["hv_const_ok"],
}
CC_BIG = "cc/cc.c"

SHAPES = [
    ("bool_post_inc",
     "int f(void){ _Bool b = 0; int r = b++; return r * 10 + b; }\n", 1),
    ("bool_pre_inc",
     "int f(void){ _Bool b = 0; int r = ++b; return r * 10 + b; }\n", 11),
    ("bool_pre_dec",
     "int f(void){ _Bool b = 0; int r = --b; return r * 10 + b; }\n", 11),
    ("bool_post_dec",
     "int f(void){ _Bool b = 0; int r = b--; return r * 10 + b; }\n", 1),
    ("bool_loop_inc",
     "int f(void){ _Bool b = 0; int i; for (i = 0; i < 3; i++) b++; return b + 2; }\n", 3),
    ("bitint_signed_wrap",
     "int f(void){ _BitInt(4) b = 9; return (int)b + 10; }\n", 3),
    ("bitint_unsigned_wrap",
     "int f(void){ unsigned _BitInt(4) c = 17; return (int)c + 5; }\n", 6),
    ("bitint_member_assign",
     "struct S { _BitInt(5) v; };\n"
     "int f(void){ struct S s; s.v = 9; return (int)s.v + 1; }\n", 10),
    ("bitint_sizeof",
     "int f(void){ return sizeof(_BitInt(5)) > 0; }\n", 1),
    ("negzero_false",
     "static double m = -0.0;\n"
     "int f(void){ volatile double *q = &m; return *q ? 1 : 0; }\n", 0),
    ("negzero_true",
     "static double m = -2.5;\n"
     "int f(void){ volatile double *q = &m; return *q ? 1 : 0; }\n", 1),
    ("addr_local_array",
     "int f(void){ int arr[2] = { 6, 7 }; int (*pa)[2] = &arr; return (*pa)[1]; }\n", 7),
    ("multi_decl_mix",
     "int f(void){ int x = 5, arr[2] = { 6, 7 }, *p = &x, (*pa)[2] = &arr;\n"
     "    return *p + (*pa)[0]; }\n", 11),
    ("addr_nested_member",
     "struct I { int v; };\n"
     "struct O { struct I u; };\n"
     "int f(void){ struct O o; int *p = &o.u.v; o.u.v = 6; return *p; }\n", 6),
    ("addr_nested_union",
     "struct N { union { int slot; int other; } u; };\n"
     "int f(void){ struct N n; int *p = &n.u.slot; n.u.other = 0; n.u.slot = 12;\n"
     "    return *p; }\n", 12),
    ("addr_ptr_chain",
     "struct I { int v; };\n"
     "struct O { struct I u; };\n"
     "int f(void){ struct O o; struct O *q = &o; int *p = &q->u.v; q->u.v = 8;\n"
     "    return *p; }\n", 8),
]


def _file_pin(cc, d, path):
    src = rel(os.path.join(ROOT, path))
    st = None
    blobs = []
    err = ""
    modes = (1,) if path == CC_BIG else (0, 1)
    for mode in modes:
        trv = os.path.join(d, "f_%s_%d.trvo" % (path.replace("/", "_").replace(".", "_"), mode))
        r = gcompile(cc, PINC + [src, rel(trv)], mode)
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
        r = gcompile(cc, ["-I", "cpp/c/port", rel(csrc), rel(trv)], mode)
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
    uniq_files = sorted(TARGET_FNS)
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        file_res = list(ex.map(lambda p: _file_pin(cc, d, p), uniq_files))
        shape_res = list(ex.map(lambda s: _shape(cc, d, s), SHAPES))
    by_file = {p: (st, same, err, modes) for p, st, same, err, modes in file_res}
    for path in uniq_files:
        st, same, err, modes = by_file.get(path, ({}, False, "未编译", ()))
        if path != CC_BIG:
            emit("A %s 两轨 .trvo 逐字节相同" % path, same and not err, err or "两轨字节不同")
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（S26 目标）" % (path, fn), st.get(fn) == 1,
                 "实际 HIRFN=%r%s" % (st.get(fn), (" " + err) if err else ""))
    for tag, host, herr, exits, st, same, err, expect in shape_res:
        ok_a = (not err and host == expect and exits == [expect, expect] and same)
        why = err or herr
        if not why:
            why = "host=%r exits=%r expect=%r bytes=%s" % (
                host, exits, expect, "same" if same else "DIFF")
        emit("A %s 宿主/模式0/IR 三列退出码 = 手算 %d 且两轨逐字节相同" % (tag, expect), ok_a, why)
        emit("B %s 被测函数 f HIRFN=1" % tag, st.get("f") == 1,
             "实际 HIRFN=%r%s" % (st.get("f"), (" " + err) if err else ""))


# --red 变异自证：按类退回准入/规范化（B 段红）+ 值/偏移变异（A 段红）。
MUT_ADMIT = [
    dict(tag="退回 S26：hir_incdec_lv_ok 拒绝 _Bool 局部自增",
         subs=[("                    ||type_kind(v->adt)==TY_PTR||type_kind(v->adt)==TY_BOOL||hir_lint_t(v->adt)) && !type_is_volatile(v->adt);\n",
                "                    ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt)) && !type_is_volatile(v->adt);\n")]),
    dict(tag="退回 S26：hir_scalar_word 拒绝 _BitInt",
         subs=[("    case TY_BOOL: case TY_BITINT:\n",
                "    case TY_BOOL:\n")]),
    dict(tag="退回 S26：hir_expr_tree N_IF 拒绝浮点真值条件",
         subs=[("        if(!n->cond||!n->then||!n->els) return 0;\n        rt=ast_node_ty(n);\n",
                "        if(!n->cond||!n->then||!n->els) return 0;\n"
                "        if(float_truth_ok(NULL,ast_node_ty(n->cond),NULL)) return 0;\n"
                "        rt=ast_node_ty(n);\n")]),
    dict(tag="退回 S26：hir_expr_tree N_ADDR 不允许 N_MEMBER 基址/union",
         subs=[("                if(m->l->k!=N_VAR&&!(m->l->k==N_MEMBER&&hir_dot_chain_ok(m->l))) return 0;\n",
                "                if(m->l->k!=N_VAR) return 0;\n")]),
    dict(tag="退回 S26：hir_expr_tree N_ADDR 拒绝局部数组取址",
         subs=[("            if(v) return ((v->spilled&&!v->is_vla)||(v->is_static&&v->g))&&v->adt!=NULL;\n",
                "            if(v) return ((v->spilled&&!v->is_vla)||(v->is_static&&v->g))&&v->adt!=NULL\n                       &&type_kind(v->adt)!=TY_ARRAY;\n")]),
]
MUT_VALUE = [
    dict(tag="bool 前缀缺 bool_canon_value（值变异/字节差）",
         subs=[("            if(v->adt&&type_kind(v->adt)==TY_BITINT) bitint_canon_t(v->adt,r);\n"
                "            return bool_canon_value(v->adt,r);\n",
                "            if(v->adt&&type_kind(v->adt)==TY_BITINT) bitint_canon_t(v->adt,r);\n"
                "            return r;\n")]),
    dict(tag="浮点真值条件分支方向反转（值变异）",
         subs=[("          int d=emit_ftruth(v, base);\n          emit_branch(\"BEQ\", d, ZERO, lbl);\n",
                "          int d=emit_ftruth(v, base);\n          emit_branch(\"BNE\", d, ZERO, lbl);\n")]),
    dict(tag="N_ADDR 嵌套成员地址偏移 +1（值变异）",
         subs=[("        int base=rwcopy(hr_emit_expr(n->a));\n        int off=n->u.slot;\n        if(off) addr_add_off(base,base,off);\n",
                "        int base=rwcopy(hr_emit_expr(n->a));\n        int off=n->u.slot;\n        if(off) addr_add_off(base,base,off+1);\n")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_other_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_other_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S26 OTHER 三列红锁（7 目标 + 16 形态）", run_all, red))
