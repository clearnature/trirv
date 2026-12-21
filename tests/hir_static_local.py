#!/usr/bin/env python3
"""W2.2-S15 静态局部变量（hoist 全局区存储）三列红锁（C 前端 IR 路径）。

背景（S14 后剩余 243 个回退函数，STATIC 类 42 个主卡 `hir_decl_stmt_ok#2`）：
  旧路径把函数内 `static` 局部在解析后立即 `hoist_static_walk` 提升为唯一 `__static_<fn>_<seq>`
  全局：初值所有权交给 Global（`strings_walk` / `global_init_data` 生成全局数据），函数体内
  声明本身无运行期初值、不解码（`dinit[i]=NULL`）；读写走 `load_glob` / `store_glob`、取址走
  `addr_of` 的 `ADDI symbol`。HIR 路径此前在 `hir_decl_stmt_ok#2` 因 `v->is_static` 拒收、
  `hir_expr_tree` N_VAR / N_INDEX / N_ADDR、`hir_assign_stmt_ok`、`hr_index_addr`、`hr_lower`
  等按局部槽（H_LOCAL/H_FRAME）处理，故整类回退。

本片：
  · 准入：static 声明（hoist 后无 dinit）跳过；static 局部读（标量/数组退化/下标/取址）、
    赋值左值走全局口径放行（rvalue 不得为聚合体）。
  · 降低：`hr_lower N_VAR`：静态标量 → `H_LOAD(H_SYM)`、静态数组 → `H_SYM`（指针到元素）；
    `hr_lower N_ADDR` / `hir_lvalue_addr` / `hr_index_addr`：静态局部地址 → `H_SYM`；
    声明节点因 dinit 为空自然降为空语句链；addr/store 走既有 H_SYM/H_S_STORE 全局通路。
  · 真变体实测 +23 既有函数（回退 243 → 220；cc/*.c +18、tests/matrix +5），新翻转 0 字节差、
    既有白名单 1；静态聚合体局部（struct/union）明确不在本片（回退，`hir_dual` 回归钉）。

形态矩阵 14 格：static 标量（初值/零初值/写入/负初值写入/取址/指针静态 6）+ 静态数组（int/
char/unsigned char/字符串指针表/字符串指针/循环累加/两个声明 7）+ 普通局部对照 1；
宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节相同 + HIRFN 防真空。HEAD 85 PASS / 13 FAIL
（B 段 1/14）；--red 变异自证必红。
用法：python3 tests/hir_static_local.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

SHAPES = [
    ("scalar_init", "int f(void)\n{\n    static int x = 5;\n    return x;\n}\n", 5, "f"),
    ("scalar_zero", "int f(void)\n{\n    static int x;\n    return x;\n}\n", 0, "f"),
    ("scalar_write", "int f(void)\n{\n    static int x = 5;\n    x = x + 2;\n    return x;\n}\n", 7, "f"),
    ("scalar_neg_write", "int f(void)\n{\n    static int x = -3;\n    x = x + 10;\n    return x;\n}\n", 7, "f"),
    ("scalar_addr", "int f(void)\n{\n    static int x = 7;\n    int *p = &x;\n    return *p;\n}\n", 7, "f"),
    ("scalar_ptr", "int f(void)\n{\n    static int *p;\n    int x = 5;\n    p = &x;\n    return *p;\n}\n", 5, "f"),
    ("int_array", "int f(void)\n{\n    static int a[3] = {1, 2, 3};\n    return a[0] + a[2];\n}\n", 4, "f"),
    ("char_array", "int f(void)\n{\n    static char s[] = \"ab\";\n    return s[1];\n}\n", 98, "f"),
    ("uchar_array", "int f(void)\n{\n    static unsigned char u[3] = {1, 2, 3};\n    return u[2];\n}\n", 3, "f"),
    ("str_table",
     "int f(void)\n{\n    static const char *kw[] = {\"a\", \"bc\", \"abc\", 0};\n"
     "    int i = 0;\n    while (kw[i]) i++;\n    return i;\n}\n", 3, "f"),
    ("str_ptr", "int f(void)\n{\n    static const char *s = \"hi\";\n    return s[1];\n}\n", 105, "f"),
    ("array_loop",
     "int f(void)\n{\n    static int a[3] = {2, 4, 6};\n    int i, s = 0;\n"
     "    for (i = 0; i < 3; i++) s += a[i];\n    return s;\n}\n", 12, "f"),
    ("two_decls",
     "int f(void)\n{\n    static int a = 3;\n    static int b = 4;\n    return a * b;\n}\n", 12, "f"),
    ("control_local", "int f(void)\n{\n    int x = 5;\n    return x;\n}\n", 5, "f"),
]

MUT_ADMIT = [
     dict(tag="退回 S14：static 声明重新在 hir_decl_stmt_ok 拒收",
          subs=[("        if(!v||v->is_vla||!v->adt||(v->is_static&&(!v->g||ini||struct_of(v->adt)))) return 0;\n"
                 "        if(v->is_static) continue;   /* W2.2-S15：hoist 后的 static 声明无运行期初值（全局区初始化）；聚合体 static 后置回退 */\n",
                 "        if(!v||v->is_static||v->is_vla||!v->adt) return 0;\n")]),
    dict(tag="退回 S14：N_VAR 静态局部读重新拒收（标量/数组）",
         subs=[("              return lv->is_static\n"
                "                     ? (lv->g&&!struct_of(lv->adt)&&hir_scalar_word(lv->adt)&&!type_is_volatile(lv->adt))\n"
                "                     : (lv->adt&&hir_scalar_word(lv->adt));\n",
                "              return !lv->is_static && lv->adt && hir_scalar_word(lv->adt);\n")]),
    dict(tag="退回 S14：N_INDEX 静态数组基址重新拒收",
         subs=[("                    return ((lv->spilled&&!lv->is_vla&&!lv->is_static)||(lv->is_static&&lv->g))\n"
                "                           &&type_base(lv->adt)&&hir_arr_val_ok(type_base(lv->adt));\n",
                "                    return lv->spilled&&!lv->is_vla&&!lv->is_static\n"
                "                           &&type_base(lv->adt)&&hir_arr_val_ok(type_base(lv->adt));\n")]),
]
MUT_VALUE = [
    dict(tag="静态标量降低返回地址而非值（H_LOAD 丢失）",
         subs=[("                return hir_load(hc,lv->adt,0,loc);\n",
                "                return loc;   /* MUT */\n")]),
    dict(tag="静态数组索引基址用局部名而非 hoist 全局名",
         subs=[("                    base=hir_sym(hc,v->g->name,w);\n",
                "                    base=hir_sym(hc,v->name,w);   /* MUT */\n")]),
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
    print("  · %d 格（static 标量/数组/字符串表 13 + 普通局部对照 1）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_static_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_static_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S15 静态局部变量三列锁", run_all, red))
