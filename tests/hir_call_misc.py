#!/usr/bin/env python3
"""W2.2-S10「调用杂项」的三列红锁（C 前端 IR 路径）。

背景（W2.2-S10 三个准入拒绝点）：
  · hir_call_fast_ok#9：实参超过 8 个（`if(n->cx->nargs>8) return 0;`）——旧路径的慢路径把实参整块
    写进参数块（ARG_OFF+depth*ARG_SZ），T6=块基址，前 8（sret 时 7）个装进 a 寄存器、其余留在块里，
    被调方序言按 t6+i*9 取回；IR 的 H_CALL 慢路径此前只 load 前 nargs 个（>窗口越界写寄存器）、
    不按 nargs>nreg 置 T6，且 `hir_call_fast_ok` 的 fast 窗口没有 nargs<=nreg 限制。
  · hir_call_fast_ok#7：裸名调用同名局部/全局变量（函数指针变量 `fp(3,4)` / `g(x,y)`）——
    `if(findloc||global_find) return 0;`；旧路径的 via_var 通道：慢路径 + 参数块 + 实参装载后
    求值变量槽值再 JALR（已定义函数名仍优先直调）。
  · hir_call_fast_ok#16.2：函数名作实参（函数指针退化，`apply(add, 2, 3)`）——
    N_VAR 实参只在 findloc/global_find 里查，函数名落到 `return 0`；旧路径 `eval N_VAR` 的
    is_known_fn 分支发 `ADDI r, ZERO, name`（H_SYM 同形）。

本片：hir_call_fast_ok 三处放宽（#7 改判 hir_via_var_ok：#9 上限改 64；#16 增 is_known_fn 实参分支），
hr_lower N_CALL 支持动态实参/形参表（>8 时在 HIR arena 分配，笔影数组 8）、via_var 被调值节点
（H_LOCAL / 静态/全局 LOAD(SYM)）并标 sub=1；H_CALL 发射器补 nreg=8-abase、fast 的 nargs<=nreg、
慢路径 need_block 的 nargs>nreg（含 sn<0）与只装载前 nreg 个参数。

形态矩阵（16 格）：>8 实参 9 格（9 常量 / 9 局部变量 / 9 含嵌套调用 / 12 实参 / 33 实参 /
9 实参+sret / 9 实参含 char / 9 实参含指针 / 函数指针变量 9 实参）；函数指针变量 / 函数名实参 7 格
（局部初始化 / 局部赋值 / 表达式两次调用 / 全局变量 / 形参经 apply / 形参经 apply2 / 函数名作实参
且被调不调它）。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）+ HIRFN 防真空；--red 三组六变异必红。
用法：python3 tests/hir_call_misc.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

ADD = "static int add(int a, int b){ return a + b; }\n"
S9 = ("static int s9(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8)"
      "{ return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8; }\n")
S12 = ("static int s12(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11)"
       "{ return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9 + a10 + a11; }\n")
M33 = ("static int m33(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, "
       "int a10, int a11, int a12, int a13, int a14, int a15, int a16, int a17, int a18, int a19, "
       "int a20, int a21, int a22, int a23, int a24, int a25, int a26, int a27, int a28, int a29, "
       "int a30, int a31, int a32){ return a0 * 100 + a32; }\n")
MK9 = ("struct R { int x; int y; };\n"
       "static struct R mk9(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8)"
       "{ struct R r; r.x = a0 + a8; r.y = a1 + a7; return r; }\n")
MIX9 = ("static int mix9(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int a7, char c)"
        "{ return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + c; }\n")
SETP9 = ("static int setp9(int a0, int a1, int a2, int a3, int a4, int a5, int a6, int *p, int v)"
         "{ *p = v; return a0 + a1 + a2 + a3 + a4 + a5 + a6; }\n")
APPLY = ADD + "static int apply(int (*g)(int, int), int x, int y){ return g(x, y); }\n"
APPLY2 = ADD + "static int apply2(int (*g)(int, int), int x){ return g(x, x); }\n"
TAKEF = ADD + "static int takef(int (*g)(int, int), int x){ return x; }\n"
# (名, 头部额外声明, 被测函数（逗号分隔）, f 的函数体, 手算期望退出码)
SHAPES = [
    ("nine_const", S9, "f", "return s9(1, 2, 3, 4, 5, 6, 7, 8, 9);", 45),
    ("nine_vars", S9, "f", "int x = 7; return s9(1, 2, 3, 4, 5, 6, 7, 8, x);", 43),
    ("nine_call", S9 + "static int idv(int v){ return v; }\n", "f",
     "return s9(1, 2, 3, 4, 5, 6, 7, 8, idv(9));", 45),
    ("twelve", S12, "f", "return s12(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);", 78),
    ("params33", M33, "f",
     "return m33(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, "
     "26, 27, 28, 29, 30, 31, 32, 33);", 133),
    ("sret9", MK9, "f", "struct R r = mk9(1, 2, 3, 4, 5, 6, 7, 8, 9); return r.x + r.y * 2;", 30),
    ("mixed9", MIX9, "f", "return mix9(1, 2, 3, 4, 5, 6, 7, 8, 'A');", 101),
    ("ptrarg9", SETP9, "f", "int x = 0; int r = setp9(1, 2, 3, 4, 5, 6, 7, &x, 9); return r + x * 10;", 118),
    ("fp9", S9, "f",
     "int (*fp)(int, int, int, int, int, int, int, int, int) = s9; return fp(1, 2, 3, 4, 5, 6, 7, 8, 9);", 45),
    ("local_fp", ADD, "f", "int (*fp)(int, int) = add; return fp(3, 4);", 7),
    ("local_fp_assign", ADD, "f", "int (*fp)(int, int); fp = add; return fp(4, 5);", 9),
    ("two_calls", ADD, "f", "int (*fp)(int, int) = add; return fp(1, 2) * 10 + fp(3, 4);", 37),
    ("global_fp", ADD + "static int (*gp)(int, int);\n", "f", "gp = add; return gp(6, 7);", 13),
    ("param_fp", APPLY, "f,apply", "return apply(add, 2, 3);", 5),
    ("param_fp2", APPLY2, "f,apply2", "return apply2(add, 9);", 18),
    ("fnname_only", TAKEF, "f", "return takef(add, 7);", 7),
]

MUT_ADMIT = [
    dict(tag="退回 S10：裸名函数指针变量调用重新拒收",
         subs=[("        if((findloc(n->s)!=NULL||global_find(n->s)!=NULL)&&!hir_via_var_ok(n->s)) return 0;   /* W2.2-S10：函数指针变量裸名调用 */\n",
                "        if(findloc(n->s)!=NULL||global_find(n->s)!=NULL) return 0;\n")]),
    dict(tag="退回 S10：实参上限退回 8",
         subs=[("    if(n->cx->nargs>64) return 0;   /* W2.2-S10：>8 实参经参数块（上限 64；超限回退） */\n",
                "    if(n->cx->nargs>8) return 0;\n")]),
    dict(tag="退回 S10：函数名实参分支删除",
         subs=[("            if(is_known_fn(a->s)) continue;   /* W2.2-S10：函数名作实参（函数指针退化） */\n",
                "")]),
]
MUT_LOWER = [
    dict(tag="降低分支返回空（via_var 被调下降不下去）",
         subs=[("        if(via_var){\n"
                "            /* W2.2-S10：函数指针变量裸名调用——被调对象值节点（局部=H_LOCAL / 全局=LOAD(SYM)），\n",
                "        if(via_var){\n"
                "            return NULL;   /* MUT */\n"
                "            /* W2.2-S10：函数指针变量裸名调用——被调对象值节点（局部=H_LOCAL / 全局=LOAD(SYM)），\n")]),
    dict(tag="降低分支返回空（>8 实参的实参数组降不下去）",
         subs=[("        if(n->cx->nargs>8){\n"
                "            args=arena_alloc_zero(&hc->pool,(size_t)n->cx->nargs*sizeof(HirNode*));\n",
                "        if(n->cx->nargs>8){\n"
                "            return NULL;   /* MUT */\n"
                "            args=arena_alloc_zero(&hc->pool,(size_t)n->cx->nargs*sizeof(HirNode*));\n")]),
]
MUT_VALUE = [
    dict(tag=">8 实参慢路径不设参数块基址 t6（被调方读回垃圾）",
         subs=[("            if((sn<0)&&(indirect||(name&&fn_is_variadic(name))||c->nargs>nreg)) addr_add_off(T6,8,arg_stage);      /* 镜像 eval_call 的 need_block（间接/变参/>窗口） */\n",
                "            if((sn<0)&&(indirect||(name&&fn_is_variadic(name)))) addr_add_off(T6,8,arg_stage);\n")]),
    dict(tag="间接调用目标固定成 a0（via_var 的 JALR 目标错）",
         subs=[("                int tr=hr_emit_expr(n->a);\n",
                "                int tr=10;   /* MUT */\n")]),
]


def program(head, body):
    return head + "int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n"


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def cell(cc, d, shape):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, 宿主退出码, 两轨退出码, 三个都跑完, 被测函数全走 IR, 明细)。不调 emit。"""
    sname, head, fns, body, expect = shape
    stem = os.path.join(d, "s_" + sname)
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(program(head, body))
    hr = hcompile([rel(src), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    exits, fn, built = {}, {}, True
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(src), rel(exe)], mode)
        built = built and r.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
    built = built and exits[0] is not None and exits[1] is not None
    names = fns.split(",")
    return sname, host, exits, built, all(fn.get(n) == 1 for n in names), \
        " ".join("HIRFN %s=%r" % (n, fn.get(n)) for n in names)


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    n = {"A": [0, 0], "B": [0, 0]}                # 各段 [PASS, FAIL]
    todo = list(SHAPES)
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, pinned, detail), (_, _, _, _, expect) in \
                zip(pool.map(lambda c: cell(cc, d, c), todo), todo):
            oks = [judge(emit, "A %s 宿主 clang 编译并运行，退出码 = 手算期望 %d" % (tag, expect), host == expect,
                         "宿主=%r 期望=%r" % (host, expect))]
            oks.append(judge(emit, "A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                             "模式 0=%r IR=%r" % (exits.get(0), exits.get(1))))
            oks.append(judge(emit, "A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                             "模式 0=%r 宿主=%r" % (exits.get(0), host)))
            oks.append(judge(emit, "A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                             "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))))
            oks.append(judge(emit, "A %s IR 路径 = 宿主" % tag, exits.get(1) == host,
                             "IR=%r 宿主=%r" % (exits.get(1), host)))
            pinned = judge(emit, "B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["A"][0] += sum(oks)
            n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pinned
            n["B"][1] += 1 - pinned
    print("  · %d 格（>8 实参 9 + 函数指针变量/函数名实参 7）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT + MUT_LOWER, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S10 调用杂项 三列锁", run_all, red))
