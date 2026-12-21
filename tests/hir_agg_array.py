#!/usr/bin/env python3
"""W2.2-S16 聚合体数组元素与聚合体左值赋值三列红锁（C 前端 IR 路径）。

背景（S15 后剩余 220 个回退，OTHER 61 里聚合体数组/赋值两块 23 + 22）：
  · `AGG@hir_call_fast_ok#13`：局部/全局数组实参的基类型检查走 `hir_arr_val_ok(type_base(...))`，
    只收字标量/数组；元素是 struct/union 的数组名退化（`get(a)`，形参 `struct S *`）被拒。
  · `AGG@hir_assign_stmt_ok#22`：下标左值 `lt` 只收 `hir_scalar_word(lt)`，`a[i] = s`（元素 struct/union）
    被拒；`AGG@hir_assign_stmt_ok#2`：成员左值 `mt` 同样只收字标量，`o.in = s` 被拒。
  · 降低侧 `hir_expr_chain_lower` 的聚合体整块拷贝只接 N_VAR / N_DEREF 目标（H_S_COPY），
    N_INDEX / N_MEMBER 聚合体目标没有地址节点；`hir_arr_val_ok` 的数组退化检查也要按「基类型
    可聚合」放宽（只影响数组名退化，元素值语境仍走原标量口径）。

本片（真变体实测 +25 既有函数，IR 2,075 → 2,100 = 91.5%，回退 220 → 195；新翻转 0 字节差）：
  · 准入：数组退化基类型收 struct/union（局部/全局实参、N_VAR 表达式）；N_INDEX/N_MEMBER 左值
    类型收聚合体并走 `hir_agg_copy_rhs_ok`（局部聚合右值 / 返回聚合调用）。
  · 降低：`hir_expr_chain_lower` 聚合体赋值目标补 N_INDEX / N_MEMBER（`hir_lvalue_addr`），沿用
    H_S_COPY / copy_words。
  · 形态矩阵 11 格：聚合体数组实参 4（局部 struct 数组 / 全局 struct 数组 / union 数组 / 数组退化
    赋给指针）、聚合体下标赋值 3（局部 struct 右值 / 聚合调用右值 / 指针下标）、聚合体成员赋值 3
    （dot / arrow / 聚合调用右值）+ 普通标量数组对照 1；宿主 clang / 模式 0 / IR 三列退出码 +
    两轨 .trv 逐字节 + HIRFN 防真空。
用法：python3 tests/hir_agg_array.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

S = "struct S { int a; int b; };\n"
O = "struct O { int z; struct S in; };\n"
GET = ("static int get(struct S *p)\n{\n    return p[0].a * 10 + p[1].b;\n}\n")
GETU = ("static int getu(union U *p)\n{\n    return p[0].i;\n}\n")
MK = ("static struct S mk(int v)\n{\n    struct S s;\n    s.a = v;\n    s.b = v + 1;\n    return s;\n}\n")

SHAPES = [
    ("arr_arg_local",
     S + GET +
     "int f(void)\n{\n    struct S a[2];\n    a[0].a = 1; a[0].b = 2;\n    a[1].a = 3; a[1].b = 4;\n"
     "    return get(a);\n}\n", 14, "f"),
    ("arr_arg_global",
     S + GET + "struct S ga[2];\n"
     "int f(void)\n{\n    ga[0].a = 1; ga[0].b = 2;\n    ga[1].a = 3; ga[1].b = 4;\n"
     "    return get(ga);\n}\n", 14, "f"),
    ("arr_arg_union",
     "union U { int i; char c; };\n" + GETU +
     "int f(void)\n{\n    union U u[2];\n    u[0].i = 9;\n    u[1].i = 7;\n    return getu(u);\n}\n", 9, "f"),
    ("array_decay_ptr",
     S + "int f(void)\n{\n    struct S a[2];\n    a[0].a = 3; a[0].b = 4;\n    struct S *p = a;\n"
     "    return p[0].a * 10 + p[1].a;\n}\n", 30, "f"),
    ("idx_assign_var",
     S + "int f(void)\n{\n    struct S s;\n    struct S a[2];\n    s.a = 5; s.b = 7;\n    a[1] = s;\n"
     "    return a[1].a * 10 + a[1].b;\n}\n", 57, "f"),
    ("idx_assign_call",
     S + MK + "int f(void)\n{\n    struct S a[2];\n    a[0] = mk(4);\n"
     "    return a[0].a * 10 + a[0].b;\n}\n", 45, "f"),
    ("idx_assign_ptr",
     S + "int f(void)\n{\n    struct S s;\n    struct S a[2];\n    struct S *p = a;\n"
     "    s.a = 2; s.b = 3;\n    p[1] = s;\n    return a[1].a * 10 + a[1].b;\n}\n", 23, "f"),
    ("member_assign_dot",
     S + O + "int f(void)\n{\n    struct O o;\n    struct S s;\n    o.z = 1;\n    s.a = 6; s.b = 8;\n"
     "    o.in = s;\n    return o.in.a * 10 + o.in.b;\n}\n", 68, "f"),
    ("member_assign_arrow",
     S + O + "int f(void)\n{\n    struct O o;\n    struct S s;\n    struct O *q = &o;\n    o.z = 2;\n"
     "    s.a = 6; s.b = 8;\n    q->in = s;\n    return q->in.a * 10 + q->in.b;\n}\n", 68, "f"),
    ("member_assign_call",
     S + O + MK + "int f(void)\n{\n    struct O o;\n    o.z = 1;\n    o.in = mk(3);\n"
     "    return o.in.a * 10 + o.in.b;\n}\n", 34, "f"),
    ("ctl_scalar_index",
     "int f(void)\n{\n    int a[2];\n    int i = 1;\n    a[i] = 7;\n    return a[i];\n}\n", 7, "f"),
]

MUT_ADMIT = [
    dict(tag="退回 S15：局部聚合体数组实参基类型重新拒收",
         subs=[("                if(type_kind(v->adt)==TY_ARRAY){\n"
                "                    if(!type_base(v->adt)||!(hir_arr_val_ok(type_base(v->adt))\n"
                "                       ||type_kind(type_base(v->adt))==TY_STRUCT||type_kind(type_base(v->adt))==TY_UNION)) return 0;\n"
                "                    continue;\n"
                "                }\n",
                "                if(type_kind(v->adt)==TY_ARRAY){\n"
                "                    if(!type_base(v->adt)||!hir_arr_val_ok(type_base(v->adt))) return 0;\n"
                "                    continue;\n"
                "                }\n")]),
    dict(tag="退回 S15：全局聚合体数组实参基类型重新拒收",
         subs=[("              if(g&&g->adt&&type_kind(g->adt)==TY_ARRAY\n"
                "                 &&type_base(g->adt)&&(hir_arr_val_ok(type_base(g->adt))\n"
                "                   ||type_kind(type_base(g->adt))==TY_STRUCT||type_kind(type_base(g->adt))==TY_UNION)) continue;\n",
                "              if(g&&g->adt&&type_kind(g->adt)==TY_ARRAY\n"
                "                 &&type_base(g->adt)&&hir_arr_val_ok(type_base(g->adt))) continue;\n")]),
    dict(tag="退回 S15：N_VAR 聚合体数组表达式重新拒收",
         subs=[("              if(lv->adt&&type_kind(lv->adt)==TY_ARRAY)\n"
                "                  return lv->is_static\n"
                "                         ? (lv->g&&type_base(lv->adt)&&(hir_arr_val_ok(type_base(lv->adt))\n"
                "                            ||type_kind(type_base(lv->adt))==TY_STRUCT||type_kind(type_base(lv->adt))==TY_UNION))\n"
                "                         : (lv->spilled&&!lv->is_vla&&type_base(lv->adt)&&(hir_arr_val_ok(type_base(lv->adt))\n"
                "                            ||type_kind(type_base(lv->adt))==TY_STRUCT||type_kind(type_base(lv->adt))==TY_UNION));\n",
                "              if(lv->adt&&type_kind(lv->adt)==TY_ARRAY)\n"
                "                  return lv->is_static\n"
                "                         ? (lv->g&&type_base(lv->adt)&&hir_arr_val_ok(type_base(lv->adt)))\n"
                "                         : (lv->spilled&&!lv->is_vla&&type_base(lv->adt)&&hir_arr_val_ok(type_base(lv->adt)));\n")]),
    dict(tag="退回 S15：聚合体下标赋值重新拒收",
         subs=[("        if(!lt||(!hir_scalar_word(lt)&&!type_is_rec_t(lt))) return 0;\n",
                "        if(!lt||!hir_scalar_word(lt)) return 0;\n")]),
    dict(tag="退回 S15：聚合体成员赋值重新拒收",
         subs=[("        if(!mt||(!hir_scalar_word(mt)&&!type_is_rec_t(mt))) return 0;\n",
                "        if(!mt||!hir_scalar_word(mt)) return 0;\n")]),
]
MUT_VALUE = [
    dict(tag="聚合体整块拷贝只拷一半（copy_words 尺寸减半）",
         subs=[("        copy_words(dst,src,sz);\n",
                "        copy_words(dst,src,sz>9?sz/2:sz);   /* MUT */\n")]),
    dict(tag="N_MEMBER 聚合体赋值目标错取基址（丢成员偏移）",
         subs=[("                } else if(e->l->k==N_INDEX||e->l->k==N_MEMBER){\n"
                "                    dst=hir_lvalue_addr(e->l,hc);\n",
                "                } else if(e->l->k==N_INDEX||e->l->k==N_MEMBER){\n"
                "                    dst=hir_lvalue_addr(e->l->k==N_MEMBER?e->l->l:e->l,hc);   /* MUT */\n")]),
]


def program(src):
    return src + "int main(void)\n{\n    return f();\n}\n"


def cell(cc, d, shape):
    tag, src, expect, fns = shape
    stem = os.path.join(d, "s_" + tag)
    csrc, hs = stem + ".c", stem + ".host"
    with open(csrc, "w") as fp:
        fp.write(program(src))
    hr = hcompile([rel(csrc), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    exits, fn, built, blobs = {}, {}, True, {}
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(csrc), rel(exe)], mode)
        built = built and r.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
        blobs[mode] = open(exe, "rb").read() if os.path.exists(exe) else None
    built = built and exits[0] is not None and exits[1] is not None
    same = blobs.get(0) is not None and blobs.get(0) == blobs.get(1)
    names = fns.split(",")
    pinned = all(fn.get(n) == 1 for n in names)
    detail = " ".join("HIRFN %s=%r" % (n, fn.get(n)) for n in names)
    return tag, host, exits, built, same, pinned, detail, expect


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    n = {"A": [0, 0], "B": [0, 0]}

    def jd(name, ok, detail=""):
        emit(name, ok, detail, quiet=True)
        return bool(ok)

    with ThreadPoolExecutor(max_workers=4) as pool:
        for res in pool.map(lambda s: cell(cc, d, s), SHAPES):
            tag, host, exits, built, same, pinned, detail, expect = res
            oks = [jd("A %s 宿主 clang 编译并运行，退出码 = 手算期望 %d" % (tag, expect), host == expect,
                      "宿主=%r 期望=%r" % (host, expect)),
                   jd("A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                      "模式 0=%r IR=%r" % (exits.get(0), exits.get(1))),
                   jd("A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                      "模式 0=%r 宿主=%r" % (exits.get(0), host)),
                   jd("A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                      "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))),
                   jd("A %s IR 路径 = 宿主" % tag, exits.get(1) == host,
                      "IR=%r 宿主=%r" % (exits.get(1), host)),
                   jd("A %s 两轨 .trv 逐字节相同" % tag, same, "两轨字节不同")]
            pin = jd("B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["A"][0] += sum(oks); n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pin; n["B"][1] += 1 - pin
    print("  · %d 格（聚合体数组实参 4 + 下标赋值 3 + 成员赋值 3 + 普通标量对照 1）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_aggarr_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_aggarr_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S16 聚合体数组元素/左值赋值三列锁", run_all, red))
