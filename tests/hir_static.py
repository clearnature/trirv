#!/usr/bin/env python3
"""W2.2-S20 STATIC 真 static 7 目标三列红锁（2026-12-23，S20-2）。

口径（S20-0/1 已确认）：S20 目标 = 7 个真 static（含 `cc/cc.c:main`；不含 `_Complex` 边界
`sh_bnd_local_static_complex`——W4.1d A1 后已迁 tests/cc_complex.py 显式拒绝并移出矩阵、不含 enum-VLA 6 个 cpp/c 函数）。S20 后预期回退 55→48
（2358/2406 = 98.00%）。

目标文件 HIRFN 钉（7 个）：
  · tests/matrix/aggregate_init.c:sh_static_designated
  · tests/matrix/string_init.c:sh_uchar_member
  · cc/cc.c: regname / tok_desc / lower_function_now / tfparse_selftest / main
  （cc/cc.c 单编约 35s，只测 mode1 的 HIRFN 钉；其余文件两轨 .trvo 逐字节并钉目标。）

形态矩阵（宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + f HIRFN=1）：
  static_struct_designated / static_struct_addr_member / static_array_arg /
  static_array_2d_arg / static_struct_array_read / static_scalar_arg_inc /
  static_scalar_init_expr / file_static_global —— 覆盖局部 static 标量/指针、
  静态聚合体（声明/成员/取址）、静态数组作实参（1D/2D/结构体数组）、静态标量自增、
  静态初始化表达式与文件作用域 static 对照。

改前必红：7 个目标函数 HIRFN=0，B 段必红（形态矩阵 A 段仍应全绿，证锁非误红）。
--red 变异自证：≥4 变异（静态实参/静态自增/static aggregate 准入收回 B 红；值变异 A 红）。
用法：python3 tests/hir_static.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]

TARGET_FNS = {
    "tests/matrix/aggregate_init.c": ["sh_static_designated"],
    "tests/matrix/string_init.c": ["sh_uchar_member"],
    "cc/cc.c": ["regname", "tok_desc", "lower_function_now", "tfparse_selftest", "main"],
}
CC_BIG = "cc/cc.c"

SHAPES = [
    ("static_struct_designated",
     "struct P { int a; int b[3]; };\n"
     "int f(void)\n{\n"
     "    static struct P g = { .b[0] = 3 };\n"
     "    return g.b[0] * 10 + g.a + g.b[1] + g.b[2];\n"
     "}\n", 30),
    ("static_struct_addr_member",
     "struct SU { char n[3]; int x; };\n"
     "int f(void)\n{\n"
     "    static struct SU s = { \"pq\", 1 };\n"
     "    volatile struct SU *q = &s;\n"
     "    return (q->n[0] - 111) + (q->n[1] - 111) * 2 + q->n[2] * 3 + q->x * 4;\n"
     "}\n", 9),
    ("static_array_arg",
     "int take(char *p) { return p[0] + p[1] * 2; }\n"
     "int f(void)\n{\n"
     "    static char buf[8];\n"
     "    buf[0] = 10; buf[1] = 3;\n"
     "    return take(buf);\n"
     "}\n", 16),
    ("static_array_2d_arg",
     "int take2(char (*p)[4]) { return p[0][0] + p[1][1] * 2; }\n"
     "int f(void)\n{\n"
     "    static char m[2][4];\n"
     "    m[0][0] = 5; m[1][1] = 7;\n"
     "    return take2(m);\n"
     "}\n", 19),
    ("static_struct_array_read",
     "struct S { int a; int b; };\n"
     "int f(void)\n{\n"
     "    static const struct S C[2] = { { 1, 2 }, { 3, 4 } };\n"
     "    return C[1].a + C[0].b;\n"
     "}\n", 5),
    ("static_scalar_arg_inc",
     "int use2(int v, int *p) { *p = *p + v; return *p; }\n"
     "int f(void)\n{\n"
     "    static int n;\n"
     "    static char **paths;\n"
     "    n++;\n"
     "    if (paths) return 1;\n"
     "    return use2(n, &n);\n"
     "}\n", 2),
    ("static_scalar_init_expr",
     "int f(void)\n{\n"
     "    static int x = 5 + 3;\n"
     "    return x;\n"
     "}\n", 8),
    ("file_static_global",
     "static int g = 5;\n"
     "int f(void)\n{\n"
     "    return g;\n"
     "}\n", 5),
]


def _file_pin(cc, d, path):
    src = rel(os.path.join(ROOT, path))
    st = None
    blobs = []
    modes = (1,) if path == CC_BIG else (0, 1)
    err = ""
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
    return path, st, same, err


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
    uniq_files = sorted(TARGET_FNS)
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        file_res = list(ex.map(lambda p: _file_pin(cc, d, p), uniq_files))
        shape_res = list(ex.map(lambda s: _shape(cc, d, s), SHAPES))
    by_file = {p: (st, same, err) for p, st, same, err in file_res}
    for path in uniq_files:
        st, same, err = by_file.get(path, ({}, False, "未编译"))
        if path != CC_BIG:
            emit("A %s 两轨 .trvo 逐字节相同" % path, same and not err, err or "两轨字节不同")
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（S20 目标）" % (path, fn), st.get(fn) == 1,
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


# --red 变异自证：三条准入退回（B 段红）+ 一条值变异（A 段红）。
MUT_ADMIT = [
    dict(tag="退回 S20：hir_call_fast_ok 拒绝所有 static 实参",
         subs=[("                if(v->is_static){\n"
                "                    if(!v->g||!v->adt) return 0;\n",
                "                if(v->is_static){\n"
                "                    return 0;\n")]),
    dict(tag="退回 S20：hir_incdec_lv_ok 拒绝 static 变量自增",
         subs=[("            if(v->is_static){\n"
                "                if(!v->g) return 0;\n"
                "                return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR\n"
                "                        ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt)) && !type_is_volatile(v->adt);\n"
                "            }\n",
                "            if(v->is_static) return 0;\n")]),
    dict(tag="退回 S20：hir_decl_stmt_ok 拒绝 static aggregate",
         subs=[("        if(!v||v->is_vla||!v->adt||(v->is_static&&(!v->g||ini))) return 0;\n",
                "        if(!v||v->is_vla||!v->adt||(v->is_static&&(!v->g||ini||struct_of(v->adt)))) return 0;\n")]),
]
MUT_VALUE = [
    dict(tag="静态结构体成员基址偏移置 0（值变异/字节差）",
         subs=[("        m=hir_new(hc,H_MEMBER); if(!m) return NULL;\n"
                "        m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off;\n",
                "        m=hir_new(hc,H_MEMBER); if(!m) return NULL;\n"
                "        m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=0;\n")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_static_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_static_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S20 真 static 三列红锁（7 目标）", run_all, red))
