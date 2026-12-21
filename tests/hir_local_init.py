#!/usr/bin/env python3
"""W2.2-S17 本地数组/聚合体初始化三列红锁（C 前端 IR 路径）。

背景（S16 后剩余 195 个回退，AGGINIT 82 / ARRDECL 66 是最大两块，合起来覆盖 128 个函数）：
  `hir_decl_stmt_ok` 对带初值的本地数组（`hir_decl_stmt_ok#9`）与聚合体花括号初始化
  （`hir_decl_stmt_ok#8`）拒收；legacy `gen_stmt N_DECL` 的 N_INITLIST 路径先按 byte 清零整对象
  （逐 byte `store_off(0,...,slot_char_t())`），再由 `init_list_expand`/`gen_init_at` 逐步写叶子；
  char 数组字符串初始化走逐字符 LB/SB + 尾零。HIR 侧此前没有对应降低/发射序列。

本片（既有函数 +92；另新增 4 个助手函数，其中 hr_init_add/hr_init_dummy0 走 IR、hir_init_list_ok/hr_init_build 回退：
函数 2,295 → 2,299，IR 2,100 → 2,194 = 95.4%，回退 195 → 105；新翻转 0 字节差）：
  · 准入：非 volatile 且 spilled 的 N_INITLIST 先经 `hir_init_list_ok`（展开后逐步校验：排除
    浮点/复数、整聚合值仅收局部/调用源）；char 数组 N_STR 放行。
  · 降低：`hir_tree_lower N_DECL` 用 `hr_init_build` 镜像 `gen_init_at`，以既有 H_S_STORE 私有
    sub 编码直落帧偏移（C 前端内部，X1 生产者不产生）：sub=2 标量偏移存、sub=3 整对象零填、
    sub=4 char 数组字符串逐字符拷入、sub=5 聚合体整块拷贝；发射器镜像 legacy TDN/寄存器序。
    私有的 `H_CONST sub=-1`（sizeof 折叠）作乘数时补强度和常量削减（与 legacy eval_bin 同形）。

形态矩阵 14 格：char 数组字符串 / char 数组列表 / int 列表 / 指定器与零填 / 表达式元素 / 结构体
位置列表 / 嵌套结构体 / union / 结构体内 char 数组 / 字符串指针数组 / 二维数组 / 循环累加 /
结构体整体源 / 普通标量对照；宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + HIRFN。
HEAD 上 85 PASS / 13 FAIL（B 段 1/14）→ 落地 98 / 0；--red 两组五变异 7 / 0。
用法：python3 tests/hir_local_init.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

SHAPES = [
    ("str_array", "int f(void)\n{\n    char s[] = \"hi\";\n    return s[1];\n}\n", 105, "f"),
    ("char_list", "int f(void)\n{\n    char s[4] = {65, 66, 0, 0};\n    return s[1];\n}\n", 66, "f"),
    ("int_list", "int f(void)\n{\n    int a[3] = {1, 2, 3};\n    return a[0] * 10 + a[2];\n}\n", 13, "f"),
    ("int_desig", "int f(void)\n{\n    int a[4] = { [2] = 7 };\n    return a[0] * 10 + a[2];\n}\n", 7, "f"),
    ("int_expr",
     "int f(void)\n{\n    int x = 2;\n    int a[2] = { x + 1, x * 3 };\n"
     "    return a[0] * 10 + a[1];\n}\n", 36, "f"),
    ("struct_list",
     "struct S { int a; int b; };\nint f(void)\n{\n    struct S s = { 2, 3 };\n"
     "    return s.a * 10 + s.b;\n}\n", 23, "f"),
    ("struct_nested",
     "struct P { int a; int b[2]; };\nint f(void)\n{\n    struct P p = { 1, { 4, 5 } };\n"
     "    return p.a + p.b[1];\n}\n", 6, "f"),
    ("union_init",
     "union U { int i; char c; };\nint f(void)\n{\n    union U u = { 7 };\n    return u.i;\n}\n", 7, "f"),
    ("char_member",
     "struct T { char m[4]; int n; };\nint f(void)\n{\n    struct T t = { \"AB\", 7 };\n"
     "    return t.m[1] + t.n;\n}\n", 73, "f"),
    ("str_ptr_array",
     "int f(void)\n{\n    const char *w[2] = { \"a\", \"bc\" };\n    return w[1][0];\n}\n", 98, "f"),
    ("array_2d",
     "int f(void)\n{\n    int m[2][2] = { { 1, 2 }, { 3, 4 } };\n"
     "    return m[1][0] * 10 + m[0][1];\n}\n", 32, "f"),
    ("array_loop",
     "int f(void)\n{\n    int a[3] = { 2, 4, 6 };\n    int i, s = 0;\n"
     "    for (i = 0; i < 3; i++) s += a[i];\n    return s;\n}\n", 12, "f"),
    ("struct_whole",
     "struct S { int a; int b; };\nstruct O { struct S in; int z; };\n"
     "int f(void)\n{\n    struct S one = { 5, 6 };\n    struct O o = { one, 7 };\n"
     "    return o.in.a * 10 + o.in.b + o.z;\n}\n", 63, "f"),
    ("ctl_scalar", "int f(void)\n{\n    int x = 5;\n    return x;\n}\n", 5, "f"),
]

MUT_ADMIT = [
    dict(tag="退回 S16：N_INITLIST 准入重新拒收",
         subs=[("        if(ini->k==N_INITLIST&&v->spilled&&hir_init_list_ok(v->adt,ini)) continue;   /* W2.2-S17：本地数组/聚合体初始化（下路 init 引擎） */\n",
                "        if(0&&ini->k==N_INITLIST&&v->spilled&&hir_init_list_ok(v->adt,ini)) continue;\n")]),
    dict(tag="退回 S16：char 数组 N_STR 准入重新拒收",
         subs=[("        if(!hir_scalar_word(v->adt)\n"
                "           &&!(type_kind(v->adt)==TY_ARRAY&&ini->k==N_STR&&is_char_array_t(v->adt))) return 0;\n",
                "        if(!hir_scalar_word(v->adt)) return 0;\n")]),
]
MUT_VALUE = [
    dict(tag="sub=2 标量偏移存丢值（写 0）",
         subs=[("        CG.TDN=tb; r=hr_emit_expr(n->b);\n"
                "        store_off(r,8,n->u.slot,n->ty);\n",
                "        CG.TDN=tb; r=0;   /* MUT */\n"
                "        store_off(r,8,n->u.slot,n->ty);\n")]),
    dict(tag="sub=4 字符串拷贝长度置 0（char 数组保持零填）",
         subs=[("        ncopy=(int)n->quals; if(ncopy>cap) ncopy=cap;\n",
                "        ncopy=0;   /* MUT */\n")]),
    dict(tag="sub=5 聚合体整块拷贝长度置 0",
         subs=[("        copy_words(dst,r,(long long)type_size(n->ty));\n",
                "        copy_words(dst,r,0);   /* MUT */\n")]),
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
    print("  · %d 格（本地数组/聚合体初始化 13 + 普通标量对照 1）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_local_init_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_local_init_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S17 本地数组/聚合体初始化三列锁", run_all, red))
