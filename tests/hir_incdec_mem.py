#!/usr/bin/env python3
"""W2.2-S13 非变量左值 ++/-- 三列红锁（C 前端 IR 路径）。

背景（S12 后盘点 INCDEC 32）：主卡 `hir_incdec_lv_ok` 末条只收局部/全局变量与成员——`(*p)++`、
`(*p)++`、`p[i]++`、`++a[i]`、`(*pp)++`（指针对象缩放）全回退。legacy `eval_store` 的
N_POSTINC/N_PREINC 非变量分支：`ty=expr_type_adt(lv)`（对象类型）、按指针对象缩放步长、`pa=addr_of(lv)`
（N_DEREF→`rwcopy(eval(ptr))`，N_INDEX→下标地址）、`load_mem` / `ADDI` / `store_mem`（前置再做
`bitint_canon_t` / `bool_canon_value`，后置返回旧值）。
本片：`hir_incdec_mem_ok` 助手在 `hir_incdec_lv_ok` 末条判 N_DEREF / N_INDEX 左值（对象 int/char/指针/
`hir_lint_t`、非 volatile；deref 源指针可 expr_tree、index 过 `hir_index_addr_ok`）；降低侧 N_DEREF 左值包
`H_BIN sub=-2` rwcopy（镜像 `addr_of(N_DEREF)`），`H_INCDEC` / `H_S_EVAL` 发射器补 H_INDEX 与 rwcopy 地址分支
（`load_mem` / `ADDI` / `store_mem`，前置 bitint/bool 归一）；`H_S_EVAL` 识别 H_INDEX / H_BIN rwcopy。

13 格形态矩阵：解引用后置/前置语句、值位置后置/前置、`--` 两次、下标后置语句、下标前置/后置值位置、
char 解引用、指针-指针对象缩放 `(*pp)++`、指针下标 char、变量下标 + 普通变量对照；宿主 clang / 模式 0 /
IR 三列退出码 + 两轨 `.trv` 逐字节 + HIRFN；HEAD 79 PASS / 12 FAIL（B 段 1/13）；--red 三组六变异必红。
用法：python3 tests/hir_incdec_mem.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

SHAPES = [
    ("deref_post_stmt", "int f(void)\n{\n    int x = 5; int *p = &x;\n    (*p)++;\n    return x;\n}\n", 6, "f"),
    ("deref_pre_stmt", "int f(void)\n{\n    int x = 5; int *p = &x;\n    ++(*p);\n    return x;\n}\n", 6, "f"),
    ("deref_post_val",
     "int f(void)\n{\n    int x = 5; int *p = &x;\n    int y = (*p)++;\n    return y * 10 + x;\n}\n", 56, "f"),
    ("deref_pre_val",
     "int f(void)\n{\n    int x = 5; int *p = &x;\n    int y = ++(*p);\n    return y * 10 + x;\n}\n", 66, "f"),
    ("deref_dec2",
     "int f(void)\n{\n    int x = 5; int *p = &x;\n    (*p)--;\n    --(*p);\n    return x;\n}\n", 3, "f"),
    ("index_post_stmt",
     "int f(void)\n{\n    int a[3]; int *p = a; a[0] = 5;\n    p[0]++;\n    return a[0];\n}\n", 6, "f"),
    ("index_pre_val",
     "int f(void)\n{\n    int a[3]; a[0] = 5;\n    int y = ++a[0];\n    return y * 10 + a[0];\n}\n", 66, "f"),
    ("index_post_val",
     "int f(void)\n{\n    int a[3]; a[0] = 5;\n    int y = a[0]++;\n    return y * 10 + a[0];\n}\n", 56, "f"),
    ("deref_char",
     "int f(void)\n{\n    char c = 65; char *p = &c;\n    (*p)++;\n    return c;\n}\n", 66, "f"),
    ("ptrptr_post",
     "int f(void)\n{\n    int a[2]; a[0] = 11; a[1] = 22;\n    int *p = a; int **pp = &p;\n    (*pp)++;\n    return *p;\n}\n", 22, "f"),
    ("index_ptr_char",
     "int f(void)\n{\n    char a[3]; char *p = a; a[0] = 65;\n    p[0]++;\n    return a[0];\n}\n", 66, "f"),
    ("index_var",
     "int f(void)\n{\n    int a[3]; int i = 1; a[1] = 7;\n    a[i]++;\n    return a[1];\n}\n", 8, "f"),
    ("control_plain",
     "int f(void)\n{\n    int x = 2;\n    x++;\n    return x;\n}\n", 3, "f"),
]

MUT_ADMIT = [
    dict(tag="退回 S13：末条改回 return 0（不接 N_DEREF/N_INDEX）",
         subs=[("    return hir_incdec_mem_ok(lv);\n}\n\nstatic int hir_incdec_stmt_ok",
                "    return 0;\n}\n\nstatic int hir_incdec_stmt_ok")]),
    dict(tag="退回 S13：语句位置 N_DEREF 地址不包 rwcopy",
         subs=[("            if(e->e->k==N_DEREF){\n                HirNode *w=hir_new(hc,H_BIN);\n                if(!w) return NULL;\n                w->sub=-2; w->a=lv; w->ty=type_ptr(CX.types,expr_type_adt(e->e),0);\n                lv=w;\n            }\n",
                "            if(e->e->k==N_DEREF){\n                lv=NULL;\n            }\n")]),
    dict(tag="退回 S13：值位置 N_DEREF 地址不包 rwcopy",
         subs=[("        if(n->e->k==N_DEREF){\n            HirNode *w=hir_new(hc,H_BIN);\n            if(!w) return NULL;\n            w->sub=-2; w->a=lv; w->ty=type_ptr(CX.types,expr_type_adt(n->e),0);\n            lv=w;\n        }\n",
                "        if(n->e->k==N_DEREF){\n            lv=NULL;\n        }\n")]),
]
MUT_LOWER = [
    dict(tag="退回 S13：H_INDEX/rwcopy 地址分支删除（内部错误）",
         subs=[("    if(lv->op==H_INDEX||(lv->op==H_BIN&&lv->sub==-2)){\n",
                "    if(0&&(lv->op==H_INDEX||(lv->op==H_BIN&&lv->sub==-2))){\n")]),
]
MUT_VALUE = [
    dict(tag="H_S_EVAL 不识别 H_INDEX/rwcopy 地址（退化普通求值，丢副作用）",
         subs=[("                  ||n->a->op==H_INDEX||(n->a->op==H_BIN&&n->a->sub==-2))\n",
                "                  ||0)\n")]),
    dict(tag="指针对象 ++/-- 步长不缩放（d*=es → d=d）",
         subs=[("            d*=es;\n", "            (void)es;\n")]),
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
                   jd("A %s 两轨最终产物逐字节相同" % tag, same, "两轨字节不同")]
            pin = jd("B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["A"][0] += sum(oks); n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pin; n["B"][1] += 1 - pin
    print("  · %d 格（解引用/下标 ++/-- + 指针对象缩放 + 对照）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_incdec_admit")
    red_with_mutations(d, emit, run_all, MUT_LOWER, "B", sub="red_incdec_lower")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_incdec_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S13 非变量左值 ++/-- 三列锁", run_all, red))
