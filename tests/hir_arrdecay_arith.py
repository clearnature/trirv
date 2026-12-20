#!/usr/bin/env python3
"""DEF-HIR-ARRDECAY-SCALE-01（矩阵 #109）的三列红锁（2026-12-21）。

背景：C 前端 IR 路径把「局部数组名」退化成的地址节点（H_FRAME）带上 ptr(数组) 类型——类型指向数组对象本身（当时为过 T11 帧槽
校验而这么写）；数组名作值表达式的 C 类型是 ptr(元素)，全局数组名分支（F3-a-14）给的就是 ptr(元素)。它作调用实参、作 `p = arr`
的右值时只是地址，没问题；但凡有消费点按「ty 的被指向类型」取尺寸就错：
  ① 指针 ± 整数（hr_emit_ptrarith 第一分支）按整个数组缩放——`char tmp[8]; tmp + 2` 得到 tmp + 16 而不是 tmp + 2；
  ② 指针差（第二分支，被减数在左）除以整个数组的大小——`char a[8]; char *p = a; p = p + 3; (a - p)` 得 0 而不是 -3；
  ③ 以它为地址的存储（hr_emit_store_stmt 的 sty）取成数组类型——`char a[8]; *a = 55;` 发 SW（字存 9 tryte）而不是 SB，
     值碰巧对，但 a[1..7] 被清零、再多写 1 tryte 越过数组尾。
值位置（`*(a + i)`、`(a + i)[0]`、`i + a`、`a + i + 1`、`p - 1`、`a - p`）、存储位置（`*(a + i) = v`、`*a = v`、经 `a + i`
赋值的指针再写）、作实参全部跟着错；函数照常发出、裁决器照报走了 IR、没有 HIRFB——静默错编。修之前这些形态在 HEAD 上就可达
（IR 路径是选开的）；W2.2-S4 的变体把它在自举路径上翻了出来（cc/cc.c 的 rec_parse_immbase：`char *rr = tmp + i + 1;`
两轨字节不同）。
全局数组名、数组形参不受影响（它们的 HIR 类型本来就是 ptr(元素)）。

修法：退化的局部数组名节点带 ptr(元素)（它的 C 表达式类型；三个消费点随之全对），T11 帧槽校验增补一条放行——
数组槽上的 H_FRAME，被指向类型 = 槽的元素类型（数组名退化 = 首元素地址，与数组对象首址同址）；只此一种，别的仍拒。
不能改成「缩放时被指物是数组就取元素」：真·指向数组的指针（`int (*p)[4]`、2-D 数组退化的行指针）本来就该按整个数组缩放。

类型变体矩阵：11 种元素类型（char 三种 = 1 tryte，short / int / long / unsigned 各系 = 9 tryte 一个字）× 15 形态 = 165 格，
逐格成程序。期望退出码与类型无关（指针差按元素计、读回的值都在 0..127）。另有 7 个对照格（int 型，修之前就对、修之后仍对）：
全局数组名 + 整数；数组形参 + 整数；5 个「真·指向数组的指针」——2-D 全局数组的行指针 / `int (*p)[4]` 局部做 ± 整数与指针差
（两个方向），按整个数组缩放。`&arr + 1`、局部 2-D 数组名、经局部 2-D 数组退化出的行指针今天在准入层就回退（不走上 IR 路径），
锁钉不到，等准入放宽的片再补格。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）；外加「被测函数确实走 IR 路径」（HIRFN，防真空）——
修之前这些函数就在 IR 路径上（所以才是错编而不是回退），修之后仍在。

  A  三列值：IR 路径 = 模式 0 恒成立；模式 0 = 宿主 = 手算期望；IR 路径 = 宿主。
  B  准入钉：每个格的被测函数 HIRFN = 1（对照格也钉——钉不住的对照格钉不了发射器）。

--red（修复落地后才有意义；锚是修复落地后的文本）：① 退化的数组名退回 ptr(数组) → ①②③ 全部复现，A 段必红；
② T11 的放行子句删除 → IR 轨编译失败，A 段必红（修复的两半缺一不可）；③ 指针 ± 整数不按元素大小缩放 → A 段必红
（char 系元素大小为 1 不经乘法块，不受影响）；④ 指针差不除元素大小 → A 段必红（含 5 个行指针对照格）。
用法：python3 tests/hir_arrdecay_arith.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

# (名, C 类型名)
TYPES = [
    ("char", "char"), ("schar", "signed char"), ("uchar", "unsigned char"),
    ("short", "short"), ("ushort", "unsigned short"),
    ("int", "int"), ("uint", "unsigned"), ("long", "long"), ("ulong", "unsigned long"),
    ("llong", "long long"), ("ullong", "unsigned long long"),
]
# (名, f 的函数体, 手算期望退出码)；{T} = 元素类型
SHAPES = [
    ("ptr_diff", "{T} a[8]; int i = 2; {T} *p = a + i; return (int)(p - a);", 2),
    ("deref", "{T} a[8]; a[2] = 71; int i = 2; return *(a + i) * 1;", 71),
    ("index0", "{T} a[8]; a[2] = 72; int i = 2; return (a + i)[0] * 1;", 72),
    ("store", "{T} a[8]; a[0] = 3; {T} *p = a + 1; *p = 7; return a[1] * 10 + a[0];", 73),
    ("arg", "{T} a[8]; a[2] = 70; int i = 2; return rd(a + i);", 70),
    ("plus_const", "{T} a[8]; a[1] = 55; return (a + 1)[0] * 1;", 55),
    ("chain", "{T} a[8]; int i = 2; {T} *p = a + i + 1; return (int)(p - a);", 3),
    ("commuted", "{T} a[8]; int i = 2; {T} *p = i + a; return (int)(p - a);", 2),
    ("minus", "{T} a[8]; int i = 2; {T} *p = a + i + 1; p = p - 1; return (int)(p - a);", 2),
    ("cond", "{T} a[8]; a[2] = 9; int i = 2; if (*(a + i) == 9) return 1; return 2;", 1),
    ("loop", "{T} a[8]; int k; for (k = 0; k < 4; k++) *(a + k) = ({T})(10 + k); return a[0] + a[1] + a[2] + a[3];", 46),
    ("deref_store", "{T} a[8]; a[0] = 3; int i = 2; *(a + i) = 8; return a[2] * 10 + a[0];", 83),
    # ② 指针差：被减数是退化数组名、减数是正确的指针（指针本身不经 a + i 得到）
    ("rev_diff", "{T} a[8]; {T} *p = a; p = p + 3; return (int)(a - p) + 10;", 7),
    # ③ 存储宽度：先给 a[1] 一个非零值，*a = 55 若发成字存就把 a[1] 清掉（字长元素看不出差别，char 三种看得出）
    ("deref_base_store", "{T} a[8]; a[1] = 9; *a = 55; return a[1] * 1;", 9),
    # 对照（修之前就对）：以退化数组名为地址的读
    ("deref_base", "{T} a[8]; a[0] = 56; return *a * 1;", 56),
]
# 对照格（int 型）：修之前就对、修之后仍对。后 5 个是「真·指向数组的指针」——修法若是「被指物是数组就取元素」会全部按元素缩放。
CONTROL = [
    ("global_arr", "ga[2] = 61; ga[1] = 1; return (ga + 2)[0] + (ga + 1)[0];", 62),
    ("param_arr", "pa(a, 2); return a[2] + (int)(pa2(a, 3) - a);", 33),
    ("row_ptr_diff", "return (int)(g2 + 2 - (g2 + 1));", 1),
    ("row_ptr_both", "return (int)((g2 + 2) - g2);", 2),
    ("row_ptr_rev", "return (int)(g2 - (g2 + 1)) + 10;", 9),
    ("row_ptr_local", "int (*p)[4] = g2 + 1; return (int)((p + 1) - p);", 1),
    ("row_ptr_local_rev", "int (*p)[4] = g2; return (int)(g2 - (p + 1)) + 10;", 9),
]

# 修复回退成变异体：锚必须恰一次（锚是修复落地后的文本）。
MUT_VALUE = [
    dict(tag="退化的数组名退回 ptr(数组)（数组名作值表达式的 C 类型应是 ptr(元素)）",
         subs=[("                loc->u.slot=(int)(lv-CG.LOC);\n                loc->ty=type_ptr(CX.types,type_base(lv->adt),0);\n",
                "                loc->u.slot=(int)(lv-CG.LOC);\n                loc->ty=type_ptr(CX.types,lv->adt,0);\n")]),
    dict(tag="T11 不认数组槽上的退化（放行子句删除 → IR 轨编译失败）",
         subs=[("                      ||(type_kind(s->ty)==TY_ARRAY&&bt==type_base(s->ty)))){",
                "                      )){")]),
    # 后两个的锚带上前一行 / 第三行：旧路径 eval_bin 与 H_INDEX 发射里有同形的缩放块，锚必须只落在 hr_emit_ptrarith 里
    dict(tag="指针 ± 整数不按元素大小缩放",
         subs=[("        if(es!=1){\n            load_imm(SCRATCH,es);\n            if(in_tpool(idx)) t=idx;\n",
                "        if(0){\n            load_imm(SCRATCH,es);\n            if(in_tpool(idx)) t=idx;\n")]),
    dict(tag="指针差不除元素大小",
         subs=[("        { Type *et=type_base(lt); int es=et?(int)type_size(et):9; if(es<=0) es=9;\n"
                "          if(es!=1){ load_imm(SCRATCH,es); emit_rr(\"DIV\", d, d, SCRATCH); } }",
                "        { Type *et=type_base(lt); int es=et?(int)type_size(et):9; if(es<=0) es=9;\n"
                "          if(0){ load_imm(SCRATCH,es); emit_rr(\"DIV\", d, d, SCRATCH); } }")]),
]


def cases():
    for tname, T in TYPES:
        for sname, body, expect in SHAPES:
            yield tname, T, sname, body.replace("{T}", T), expect


def program(T, body):
    return ("static int rd({T} *s){{ return s[0] * 1; }}\n"
            "static {T} a[8];\n"
            "static {T} ga[8];\n"
            "static void pa({T} *p, int k){{ p[k] = 30; }}\n"
            "static {T} *pa2({T} *p, int k){{ return p + k; }}\n"
            "static int g2[4][4] = {{{{1, 2, 3, 4}}, {{5, 6, 7, 8}}, {{9, 10, 11, 12}}, {{13, 14, 15, 16}}}};\n").format(T=T) + \
        "int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n"


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def cell(cc, d, case):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, 宿主退出码, 两轨退出码, 三个都跑完, f 走 IR, 明细)。不调 emit。"""
    tname, T, sname, body, expect = case
    stem = os.path.join(d, "c_%s_%s" % (tname, sname))
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(program(T, body))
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
    return "%s/%s" % (tname, sname), host, exits, built, fn.get("f") == 1, "HIRFN f=%r" % fn.get("f")


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    n = {"cells": 0, "A": [0, 0], "B": [0, 0]}     # 格数；各段 [PASS, FAIL]
    todo = [(t, T, s, b.replace("{T}", T), e) for t, T in TYPES for s, b, e in SHAPES] + \
           [("ctl", T, s, b, e) for T in ("int",) for s, b, e in CONTROL]
    # 每格是三个子进程串行；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, pinned, detail), (_, _, sname, _, expect) in \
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
            n["cells"] += 1
            n["A"][0] += sum(oks)
            n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pinned
            n["B"][1] += 1 - pinned
    print("  · %d 格（%d 种元素类型 × %d 形态 + %d 对照）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        n["cells"], len(TYPES), len(SHAPES), len(CONTROL), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "DEF-HIR-ARRDECAY-SCALE-01 数组名指针算术缩放三列锁", run_all, red))
