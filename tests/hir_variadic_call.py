#!/usr/bin/env python3
"""W2.2-S4「变参调用」的三列红锁（Wave 2 第四片，2026-12-21）。

背景：C 前端 IR 路径的调用判据 hir_call_fast_ok 对变参被调方一律拒收（fn_is_variadic → 回退）。旧路径 eval_call 对变参调用
强制慢路径并把参数块基址放进 t6（need_block），被调方 va_start 读它；IR 发射器的慢路径只对间接调用布置 t6。S4 放开判据、
降低时给函数类型带上变参标志、发射器对变参被调方强制慢路径并布置 t6。放宽之前先有锁：两轨逐字节相同只证明「与旧路径同形」，
变参的值要靠实跑——t6 没布置、或实参没进参数块，被调方 va_arg 读到的就是垃圾。

形态矩阵（26 形态，单维：变参调用在调用方函数里的出现位置与实参构成）：常量实参 / 没有可变实参 / 一个可变实参 /
取最后一个 / 取第一个 / 语句位置的 void 变参调用（经全局计数器观测）/ 局部变量实参 / 表达式实参 / 指针实参（字符串）/
取地址实参 / 实参恰好占满寄存器窗口（8 个）/ 定参外层调用里嵌变参调用 / 变参调用里嵌变参调用 / 在算术表达式里 /
在循环里 / 在条件里 / 被调方只有前向原型（定义在调用方之后）/ char、short、unsigned 实参（缺省实参提升）/ 全局变量实参 /
两个不同的变参被调方 / 三层嵌套 / 运行库的 snprintf（自举路径上量最大的变参调用）/ char、short 局部变量作可变实参 /
局部数组名作可变实参（退化成指针）/ 负值的 char、short 局部作可变实参 / char、short 的算术表达式作可变实参。
变参位置没有形参类型：落位类型取实参自身类型经缺省实参提升（char / short / _Bool → int，数组退化成指针）——这是 W2.1 的
切片清单没写到的一层（只去掉变参拒绝的变体实测只翻 14 个函数：可变实参的类型取不到，全在 hir_call_fast_ok 被拒）。
落位类型只进准入判据（hir_scalar_word）与 HIR 调用节点的函数类型，不进发射器：慢路径把每个实参按它自身的求值结果
整字暂存进参数块，char / short → int 的提升已经体现在取值的扩展里（与模式 0 同一条 load）。所以「值对不对」靠下面
promoted / promoted_neg / promoted_exprs / char_local 四格实跑钉，不靠类型。负值格用 signed char：本目标上普通 char 是
无符号的（1 tryte、mod 243，`char c = -5` 读回 238），宿主上普通 char 有符号——两种写法在数值上本来就不同。
S24 起被调的变参函数定义本身也走 IR 路径（hbase 放行变参定义，既有 H_VAARG/H_S_VASTART/H_S_VAEND；定义侧由 tests/hir_variadic_def.py 钉住），这份锁只管「调用方走 IR 路径时
调用变参函数」。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）；外加「被测的调用方确实走 IR 路径」（HIRFN，防真空）——
放宽前这一钉必红，放宽后转绿。用例自检：宿主退出码必须等于手算期望。

  A  三列值：IR 路径 = 模式 0 恒成立；模式 0 = 宿主 = 手算期望；IR 路径 = 宿主。
  B  准入钉：每个格的被测函数 HIRFN = 1。

--red（S4 落地后才有意义）：① 准入收回（重新拒收变参被调方）→ B 段必红；② 发射器对变参被调方不布置参数块基址 t6 →
A 段必红；③ 发射器对变参被调方不强制慢路径 → A 段必红（常量 / 局部变量实参的格子会走快路径、不布置 t6）。
第一稿还给「变参位置不做缺省实参提升」配了变异体，落地后实测抓不到（24 格全绿）——原因见上面「落位类型不进发射器」；
如实从变异集里拿掉，不记成「必红」。补的两格（负值 / 表达式）就是那次排查时补的值层面覆盖。
用法：python3 tests/hir_variadic_call.py [--red]
"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, runtime_objects, stats, vm_exit)

# 被调的变参函数（旧路径编）。va_list / va_start / va_arg / va_end 是编译器内建；<stdarg.h> 在自举包含路径里是空头文件。
HELPERS = ("#include <stdarg.h>\n"
           "static int vsum(int n, ...){ va_list ap; int s = 0, i; va_start(ap, n); for (i = 0; i < n; i++) s += va_arg(ap, int); va_end(ap); return s; }\n"
           "static int vpick(int i, ...){ va_list ap; int r = 0, k; va_start(ap, i); for (k = 0; k <= i; k++) r = va_arg(ap, int); va_end(ap); return r; }\n"
           "static int vfirst(int n, ...){ va_list ap; int r; va_start(ap, n); r = va_arg(ap, int); va_end(ap); (void)n; return r; }\n"
           "static int vlen(int n, ...){ va_list ap; int s = 0, k; char *p; va_start(ap, n); for (k = 0; k < n; k++) { p = va_arg(ap, char *); while (*p) { s++; p++; } } va_end(ap); return s; }\n"
           "static int vptrsum(int n, ...){ va_list ap; int s = 0, k; va_start(ap, n); for (k = 0; k < n; k++) s += *va_arg(ap, int *); va_end(ap); return s; }\n"
           "static int vcount;\n"
           "static void vlog(int n, ...){ va_list ap; int k; va_start(ap, n); for (k = 0; k < n; k++) vcount += va_arg(ap, int); va_end(ap); }\n"
           "static int add(int a, int b){ return a + b; }\n"
           "static int gv = 30;\n"
           "int vlater(int n, ...);\n")
LATER = ("int vlater(int n, ...){ va_list ap; int s = 0, i; va_start(ap, n); for (i = 0; i < n; i++) s += va_arg(ap, int); va_end(ap); return s; }\n")
# (名, 是否链接运行库, 被测函数, f 的函数体, 手算期望退出码)
SHAPES = [
    ("const_args", False, "return vsum(3, 1, 2, 3);", 6),
    ("no_varargs", False, "return vsum(0);", 0),
    ("one", False, "return vsum(1, 40);", 40),
    ("pick_last", False, "return vpick(2, 5, 6, 7);", 7),
    ("first", False, "return vfirst(3, 9, 8, 7);", 9),
    ("stmt_void", False, "vcount = 0; vlog(3, 1, 2, 3); vlog(1, 10); return vcount;", 16),
    ("locals", False, "int a = 4, b = 5; return vsum(2, a, b);", 9),
    ("exprs", False, "int a = 4; return vsum(3, a + 1, a * 2, -a);", 9),
    ("strs", False, 'return vlen(2, "ab", "cdef");', 6),
    ("addrs", False, "int a = 3, b = 4; return vptrsum(2, &a, &b);", 7),
    ("full_window", False, "return vsum(7, 1, 2, 3, 4, 5, 6, 7);", 28),
    ("nested_fixed_outer", False, "return add(vsum(1, 7), vsum(2, 1, 2));", 10),
    ("nested_var_outer", False, "return vsum(2, vsum(1, 5), 3);", 8),
    ("in_expr", False, "return vsum(2, 1, 2) * 10 + vsum(1, 3);", 33),
    ("loop", False, "int i, t = 0; for (i = 0; i < 3; i++) t += vsum(1, i); return t;", 3),
    ("cond", False, "if (vsum(2, 1, 2) == 3) return 1; return 2;", 1),
    ("forward_proto", False, "return vlater(2, 20, 3);", 23),
    ("promoted", False, "return vsum(3, 'a', (short)5, 2u);", 104),
    ("global_arg", False, "return vsum(2, gv, 1);", 31),
    ("two_callees", False, "return vsum(1, 4) + vpick(1, 8, 9);", 13),
    ("three_deep", False, "return vsum(3, vsum(1, 1), vsum(1, 2), vsum(1, 3));", 6),
    ("snprintf", True, 'char buf[32]; int n = snprintf(buf, 32, "%d", 42); return n * 100 + (buf[0] - 48) + (buf[1] == 0);', 204),
    ("char_local", False, "char c = 65; short s = 2; return vsum(2, c, s);", 67),
    ("promoted_neg", False, "signed char c = -5; short s = -300; return vsum(2, c, s) + 400;", 95),
    ("promoted_exprs", False, "char c = 100; short s = 100; return vsum(3, c + c, s + s, c - s) / 4 + 5;", 105),
    ("array_arg", False, 'char buf[8]; buf[0] = 97; buf[1] = 0; return vlen(1, buf) * 10 + vlen(2, "bc", buf);', 13),
]

# 修复回退成变异体：锚必须恰一次（锚是 S4 落地后的文本）。
MUT_ADMIT = [
    dict(tag="退回 S4：hir_call_fast_ok 重新拒收变参被调方",
         subs=[("            if(!is_known_fn(n->s)) return 0;",
                "            if(!is_known_fn(n->s)||fn_is_variadic(n->s)) return 0;")]),
]
MUT_VALUE = [
    dict(tag="发射器对变参被调方不布置参数块基址 t6",
         subs=[("            if(indirect||(name&&fn_is_variadic(name))) addr_add_off(T6,8,arg_stage);",
                "            if(indirect) addr_add_off(T6,8,arg_stage);")]),
    dict(tag="发射器对变参被调方不强制慢路径",
         subs=[("        int fast=(!indirect)&&(sn<0)&&!(name&&fn_is_variadic(name));", "        int fast=(!indirect)&&(sn<0);")]),
]


def program(shape):
    _, libc, body, _ = shape
    head = HELPERS + ("#include <stdio.h>\n" if libc else "")
    return head + "int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n" + LATER


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def cell(cc, d, shape, rts):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, 宿主退出码, 两轨退出码, 三个都跑完, f 走 IR, 明细)。不调 emit。"""
    sname, libc, body, expect = shape
    stem = os.path.join(d, "s_" + sname)
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(program(shape))
    hflags = []                                  # 宿主用系统头（带上自举包含路径会先撞到 cpp/c/port/stdio.h）
    hr = hcompile(hflags + [rel(src), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    gflags = ["-I", "cpp/c/port"]
    if libc:
        for name in ("libc", "musl", "rt"):
            gflags += ["-l", rts[name]]
    exits, fn, built = {}, {}, True
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, gflags + [rel(src), rel(exe)], mode)
        built = built and r.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
    built = built and exits[0] is not None and exits[1] is not None
    return sname, host, exits, built, fn.get("f") == 1, "HIRFN f=%r" % fn.get("f")


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    rts, err = runtime_objects(cc, d)              # snprintf 那一格要链接运行库
    emit("0 三个运行库对象（模式 0）编译成功", rts is not None, err)
    n = {"A": [0, 0], "B": [0, 0]}                # 各段 [PASS, FAIL]
    todo = list(SHAPES)
    # 每格是三个子进程串行；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, pinned, detail), (_, _, _, expect) in \
                zip(pool.map(lambda c: cell(cc, d, c, rts), todo), todo):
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
    print("  · %d 格（变参调用的 %d 种出现位置）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        len(SHAPES), len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "W2.2-S4 变参调用三列锁", run_all, red))
