#!/usr/bin/env python3
"""W2.2-S12 `(void)` 丢弃强转三列红锁（C 前端 IR 路径）。

背景（S11 后五片半盘点）：CAST 类 50 个回退函数里 39 个主卡 `hir_expr_tree#8` 的 `ck=ILLEGAL`——
源码（cc/cc.c、cpp/c/*.c 等）大量用 `(void)expr;` 丢弃返回值/压未用告警（`(void)0;`、`(void)fsem(...);`、
`(void)parse_type();`…）。legacy `eval_cast` 对目标 `TY_VOID` 走默认分支：`int v=eval(n->e); return v;`
（只求值、不转换）；HIR 的 `hir_expr_tree` 把 `N_CAST` 交给 `hir_conv_classify`，`void` 目标判 ILLEGAL 回退。
本片：`hir_expr_tree` 的 N_CAST 第一个 return 条件并入 `to == TY_VOID`（返回 child 的表达式树判据，保持
return 条数守恒）；`hr_lower N_CAST` 目标 void 直接返回 child 节点（不建 H_CONV，保持 return 条数守恒）。

形态矩阵 15 格：`(void)0` / 局部变量 / 调用（返回 int 与 void）/ 二元 / 赋值 / 解引用 / 下标 / 三目 /
sizeof / 成员 / 嵌套强转 `(void)(char)x` / 指针 / 循环体内 + 无 void 强转对照；宿主 clang / 模式 0 / IR
三列退出码 + 两轨字节相同 + HIRFN 防真空。HEAD 上 91 PASS / 14 FAIL（B 段 1/15）；--red 两变异必红。
用法：python3 tests/hir_void_cast.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

SHAPES = [
    ("void_lit", "int f(void)\n{\n    (void)0;\n    return 3;\n}\n", 3, "f"),
    ("void_local", "int f(void)\n{\n    int x = 5;\n    (void)x;\n    return x;\n}\n", 5, "f"),
    ("void_call",
     "static int g(int v)\n{\n    return v + 1;\n}\n"
     "int f(void)\n{\n    (void)g(4);\n    return 7;\n}\n", 7, "f"),
    ("void_call_void",
     "static void g(int v)\n{\n    (void)v;\n}\n"
     "int f(void)\n{\n    g(1);\n    (void)g(1);\n    return 2;\n}\n", 2, "f,g"),
    ("void_bin", "int f(void)\n{\n    int a = 2, b = 3;\n    (void)(a + b);\n    return a * b;\n}\n", 6, "f"),
    ("void_assign", "int f(void)\n{\n    int x = 0;\n    (void)(x = 9);\n    return x;\n}\n", 9, "f"),
    ("void_deref", "int f(void)\n{\n    int x = 8; int *p = &x;\n    (void)*p;\n    return *p;\n}\n", 8, "f"),
    ("void_index", "int f(void)\n{\n    int a[3]; a[0] = 4;\n    (void)a[0];\n    return a[0];\n}\n", 4, "f"),
    ("void_ternary", "int f(int c)\n{\n    int r;\n    (void)(c ? 1 : 2);\n    r = 5;\n    return r + c;\n}\n", 6, "f"),
    ("void_sizeof", "int f(void)\n{\n    int x = 2;\n    (void)sizeof(x);\n    return x;\n}\n", 2, "f"),
    ("void_member", "struct S { int v; };\nint f(void)\n{\n    struct S s; s.v = 6;\n    (void)s.v;\n    return s.v;\n}\n", 6, "f"),
    ("void_cast_nested", "int f(void)\n{\n    int x = 300;\n    (void)(char)x;\n    return 1;\n}\n", 1, "f"),
    ("void_ptr", "int f(void)\n{\n    int x = 1; int *p = &x;\n    (void)p;\n    return x;\n}\n", 1, "f"),
    ("void_for", "int f(void)\n{\n    int s = 0;\n    for (int i = 0; i < 3; i++) { s += i; (void)s; }\n    return s;\n}\n", 3, "f"),
    ("control_no_void", "int f(void)\n{\n    int x = 3;\n    return x;\n}\n", 3, "f"),
]

MUT_ADMIT = [
    dict(tag="退回 S12：N_CAST 目标 void 不再放行（回退旧条件）",
         subs=[("          if((to&&type_kind(to)==TY_VOID)||(from&&type_kind(from)==TY_ARRAY&&to\n",
                "          if(0||(from&&type_kind(from)==TY_ARRAY&&to\n")]),
]
MUT_LOWER = [
    dict(tag="退回 S12：lowering 目标 void 仍建 H_CONV（分类 ILLEGAL）",
         subs=[("        return (nt&&type_kind(nt)==TY_VOID)?a:hir_conv(hc,kind,nt,a);\n",
                "        return hir_conv(hc,kind,nt,a);\n")]),
]


def program(src, expect):
    return src + "int main(void)\n{\n    return f(%s);\n}\n" % ("1" if "int f(int c)" in src else "")


def cell(cc, d, shape):
    tag, src, expect, fns = shape
    stem = os.path.join(d, "s_" + tag)
    csrc, hs = stem + ".c", stem + ".host"
    with open(csrc, "w") as fp:
        fp.write(program(src, expect))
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
    print("  · %d 格（void 强转 13 形态 + 调用重复 + 对照）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_void_admit")
    red_with_mutations(d, emit, run_all, MUT_LOWER, "B", sub="red_void_lower")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S12 (void) 强转三列锁", run_all, red))
