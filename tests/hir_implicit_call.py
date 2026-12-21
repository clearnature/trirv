#!/usr/bin/env python3
"""W2.2-S14 无原型（隐式声明）调用与未知返回类型缺省 int 三列红锁（C 前端 IR 路径）。

背景（S13 后剩余 265 个回退函数，OTHER 类里 20 个主卡 hir_call_fast_ok#10）：
  · `call_ret_adt(n)` 在无原型/无定义的隐式声明调用或直接 syscall 名上返回 NULL，旧路径
    `eval_call` 对返回类型不做限制（按 int/字处理，sret=0、无 FCVT）；HIR 的 `hir_call_fast_ok#10`
    `if(!rt||...) return 0` 把整类调用拒掉（#11 又要求 `pa` 非空，隐式调用没有形参表）。
  · 非 syscall 的未知被调方在 `hir_call_fast_ok#8` 被 `!is_known_fn` 拒收；旧路径 C89 隐式声明
    落「原型登记名 / 隐式声明」分支直接 JAL 符号（跨单元由链接期解析）。
  · `hr_lower N_CALL` 把 NULL 返回交给 `type_func`，会造出 fty=NULL 的调用节点；须按 int 补齐。

本片（真变体实测目标：既有函数 +22，IR 2,030→2,052 = 89.4%，回退 265→243；新翻转 0 字节差）：
  · 准入：未知返回类型按缺省 int 放行；无形参类型（隐式声明）不再在 `pa==NULL` 拒收，实参形态
    由后面的数值/变量/表达式分支逐条判定；未知被调方不再在 #8 拒收（非 syscall 隐式声明）。
  · 降低：`hr_lower N_CALL` 的 `call_ret_adt` 为空时补 `type_basic(CX.types, TY_INT)`。

形态矩阵 16 格：跨 TU 隐式声明 11 格（常量/局部变量/表达式/char 二元/除法/4 实参/char 实参/
指针实参/9 实参/条件/嵌套调用）+ syscall 无原型 4 格（write 字面量/局部字符数组/语句丢弃/
与隐式调用混算）+ 已知原型对照 1 格；宿主 clang（隐式声明降为警告）/模式 0/IR 三列退出码 +
两轨 .trvo 逐字节相同 + HIRFN 防真空。HEAD 上 97 PASS / 15 FAIL（B 段 1/16）；--red 变异自证必红。
用法：python3 tests/hir_implicit_call.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

HELPER = (
    "int add2(int a, int b)\n{\n    return a + b;\n}\n"
    "int add4(int a, int b, int c, int d)\n{\n    return a + b + c + d;\n}\n"
    "int setv(int *p, int v)\n{\n    *p = v;\n    return v;\n}\n"
    "int add9(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8)\n"
    "{\n    return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8;\n}\n"
    "int istrue(int v)\n{\n    return v != 0;\n}\n"
)

SHAPES = [
    ("imp_const", "int f(void)\n{\n    return add2(3, 4);\n}\n", 7, "f"),
    ("imp_vars", "int f(void)\n{\n    int a = 5;\n    int b = 6;\n    return add2(a, b);\n}\n", 11, "f"),
    ("imp_expr", "int f(void)\n{\n    int x = 2;\n    int y = 3;\n    return add2(x + 1, y * 2) * 3;\n}\n", 27, "f"),
    ("imp_bin_char", "int f(void)\n{\n    char c = 66;\n    return add2(1, 2) + c;\n}\n", 69, "f"),
    ("imp_div", "int f(void)\n{\n    return add2(6, 6) / 2;\n}\n", 6, "f"),
    ("imp_four", "int f(void)\n{\n    return add4(1, 2, 3, 4);\n}\n", 10, "f"),
    ("imp_char_arg", "int f(void)\n{\n    char c = 65;\n    return add2(c, 1);\n}\n", 66, "f"),
    ("imp_ptr_arg", "int f(void)\n{\n    int x = 0;\n    return setv(&x, 9) + x;\n}\n", 18, "f"),
    ("imp_nine", "int f(void)\n{\n    return add9(1, 2, 3, 4, 5, 6, 7, 8, 9);\n}\n", 45, "f"),
    ("imp_cond", "int f(void)\n{\n    if (istrue(1)) return 4;\n    return 9;\n}\n", 4, "f"),
    ("imp_chain", "int f(void)\n{\n    return add2(add2(1, 2), add2(3, 4));\n}\n", 10, "f"),
    ("imp_sys_write", "int f(void)\n{\n    return write(1, \"S14\", 3);\n}\n", 3, "f"),
    ("imp_sys_buf",
     "int f(void)\n{\n    char b[2];\n    b[0] = 'Q';\n    b[1] = 0;\n    return write(1, b, 1);\n}\n", 1, "f"),
    ("imp_sys_stmt", "int f(void)\n{\n    write(1, \"x\", 1);\n    return 6;\n}\n", 6, "f"),
    ("imp_sys_mix", "int f(void)\n{\n    return write(1, \"y\", 1) + add2(2, 3);\n}\n", 6, "f"),
    ("ctl_known",
     "static int local2(int a, int b)\n{\n    return a + b;\n}\n"
     "int f(void)\n{\n    return local2(2, 5);\n}\n", 7, "f"),
]

MUT_ADMIT = [
    dict(tag="退回 S13：未知返回类型（rt=NULL）重新拒收",
         subs=[("      if(rt&&!(hir_scalar_word(rt)||type_kind(rt)==TY_VOID\n"
                "                ||type_kind(rt)==TY_STRUCT||type_kind(rt)==TY_UNION)) return 0; }\n",
                "      if(!rt||!(hir_scalar_word(rt)||type_kind(rt)==TY_VOID\n"
                "                ||type_kind(rt)==TY_STRUCT||type_kind(rt)==TY_UNION)) return 0; }\n")]),
    dict(tag="退回 S13：无形参类型（pa=NULL）重新拒收",
         subs=[("        if(pa&&!(hir_scalar_word(pa)||type_kind(pa)==TY_STRUCT||type_kind(pa)==TY_UNION)) return 0;\n",
                "        if(!pa||!(hir_scalar_word(pa)||type_kind(pa)==TY_STRUCT||type_kind(pa)==TY_UNION)) return 0;\n")]),
    dict(tag="退回 S13：未知非 syscall 被调方在 #8 重新拒收",
         subs=[("        /* W2.2-S14：未知的非 syscall 被调方不再拒收——旧路径把无原型/隐式声明按符号直发 JAL\n"
                "         *（c89 跨单元由链接期解析），HIR 降低同样落到 H_SYM 直调。 */\n",
                "        if(syscall_no(n->s)<0&&!is_known_fn(n->s)&&!hir_via_var_ok(n->s)) return 0;\n")]),
]
MUT_LOWER = [
    dict(tag="降低分支把未知返回类型补成 unsigned（除法变 DIVU，字节差）",
         subs=[("          if(!rt) rt=type_basic(CX.types,TY_INT);   /* W2.2-S14：无原型/隐式声明调用缺省 int */\n",
                "          if(!rt) rt=type_basic(CX.types,TY_UINT);   /* MUT */\n")]),
]


def program(src):
    return src + "int main(void)\n{\n    return f();\n}\n"


def cell(cc, d, shape, hobj):
    tag, src, expect, fns = shape
    stem = os.path.join(d, "s_" + tag)
    csrc, hs = stem + ".c", stem + ".host"
    with open(csrc, "w") as fp:
        fp.write(program(src))
    hsrc = os.path.join(d, "helper_s14.c")
    hr = hcompile(["-Wno-error=implicit-function-declaration", rel(csrc), rel(hsrc), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    exits, fn, built, blobs = {}, {}, True, {}
    for mode in (0, 1):
        obj, exe = "%s_%d.trvo" % (stem, mode), "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(csrc), rel(obj)], mode)
        l = gcompile(cc, [rel(csrc), rel(exe), "-l", rel(hobj)], mode)
        built = built and r.returncode == 0 and l.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if l.returncode == 0 else None
        blobs[mode] = open(obj, "rb").read() if os.path.exists(obj) else None
    built = built and exits[0] is not None and exits[1] is not None
    same = blobs.get(0) is not None and blobs.get(0) == blobs.get(1)
    names = fns.split(",")
    pinned = all(fn.get(n) == 1 for n in names)
    detail = " ".join("HIRFN %s=%r" % (n, fn.get(n)) for n in names)
    return tag, host, exits, built, same, pinned, detail, expect


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    hsrc = os.path.join(d, "helper_s14.c")
    hobj = os.path.join(d, "helper_s14_0.trvo")
    with open(hsrc, "w") as fp:
        fp.write(HELPER)
    r = gcompile(cc, [rel(hsrc), rel(hobj)], 0)
    if r.returncode != 0 or not os.path.exists(hobj):
        emit("A 跨 TU 辅助对象（模式 0）编译成功", False, (r.stderr or "")[:240])
        return
    n = {"A": [0, 0], "B": [0, 0]}

    def jd(name, ok, detail=""):
        emit(name, ok, detail, quiet=True)
        return bool(ok)

    with ThreadPoolExecutor(max_workers=4) as pool:
        for res in pool.map(lambda s: cell(cc, d, s, hobj), SHAPES):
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
                   jd("A %s 两轨 .trvo 逐字节相同" % tag, same, "两轨对象不同")]
            pin = jd("B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["A"][0] += sum(oks); n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pin; n["B"][1] += 1 - pin
    print("  · %d 格（跨 TU 隐式调用 11 + syscall 无原型 4 + 已知原型对照 1）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_implicit_admit")
    red_with_mutations(d, emit, run_all, MUT_LOWER, "A", sub="red_implicit_lower")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S14 隐式调用/未知返回类型三列锁", run_all, red))
