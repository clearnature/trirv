#!/usr/bin/env python3
"""W2.2-S2「条件位的无符号比较」的三列红锁（Wave 2 第二片，2026-12-21）。

背景：C 前端 IR 路径对「条件位置的比较」另有一道判据——hir_cond_tree_ok 与三目条件各有一处
「任一操作数无符号即回退」。它是过期判据：条件发射器 hr_brfalse / hr_brtrue 早已按操作数类型选
SLTU / SLT（镜像旧路径 gen_brfalse / gen_brtrue 的 uns 规则），值位置的比较在 S1 之后也已放行。
S2 删掉这两处拒绝（净 −6 行）。删之前先有锁：W2.1 的 what-if 只证明了扫掠面上与旧路径逐字节相同，
不证明条件位的符号性在扫掠面之外也对——条件位的比较走的是另一条发射路径（SLT/SUB + 直接条件分支），
不是 S1 红锁覆盖的值位置 emit_rel_u。

类型变体矩阵：4 种无符号类型（unsigned / unsigned long / unsigned long long / unsigned short）+ int、long
两个有符号对照，逐形态成程序。无符号格的 a 取负 raw（({T})-20），有符号格的 a 就是 -20——同一段源码，
期望退出码按组不同（S / U），符号性一错就对不上。三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1
（VM 实跑）；外加「被测函数确实走 IR 路径」（HIRFN，防真空）——放宽前这一钉对条件位是裸比较的无符号格必红，
放宽后转绿。用例自检：宿主退出码必须等于手算期望。

  A  三列值：IR 路径 = 模式 0 恒成立；模式 0 = 宿主 = 手算期望；IR 路径 = 宿主。
     形态（条件位的六种关系运算 × 出现位置）：if / if-else / while / for / do-while（brtrue 的唯一入口）/
     值位置三目 / 嵌套三目 / && 与 || 的操作数 / 取反与括号 / 表达式与常量操作数 / 混合符号性 /
     负 raw 的相等与不等 / 循环体内嵌条件 / 无符号倒数 / 三目条件里带表达式 / 裸真值 / for 的步进。
  B  准入钉：每个格的被测函数 HIRFN = 1。

目标模型格：混合符号性（long 对 unsigned）在 ISO C 里是有符号比较，在这个目标上是「任一操作数无符号即
无符号比较」（旧路径与 IR 发射器同式）——unsigned 与 unsigned short 的混合格宿主仲裁不了，宿主列不判，
只判「模式 0 = 手算期望（目标模型）」与「IR = 模式 0」（HOST_BLIND）；unsigned long / unsigned long long
在宿主上也按无符号比较，照常判。其余形态的比较真假不依赖位宽（unsigned 在宿主上是 32 位、unsigned short
在宿主上提升为 int），宿主列照常判。

--red（S2 落地后才有意义）：① hir_cond_tree_ok 的拒绝装回去 → B 段必红；② 三目条件的拒绝装回去 → B 段必红；
③ hr_brfalse 恒按有符号比较 → A 段必红；④ hr_brtrue 恒按有符号比较 → A 段必红。
用法：python3 tests/hir_cond_unsigned.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

# (名, C 类型名, 组)：S 有符号（int / long 对照）；U 无符号
TYPES = [
    ("uint", "unsigned", "U"), ("ulong", "unsigned long", "U"), ("ullong", "unsigned long long", "U"),
    ("ushort", "unsigned short", "U"),
    ("int", "int", "S"), ("long", "long", "S"),
]
# (名, 函数体, 手算期望 {组: 退出码})
SHAPES = [
    ("if6", "{T} a = {A}, b = {B}; int r = 0;\n    if (a < b) r += 1;\n    if (a <= b) r += 2;\n    if (a > b) r += 4;\n"
            "    if (a >= b) r += 8;\n    if (a == b) r += 16;\n    if (a != b) r += 32;\n    return r;", {"S": 35, "U": 44}),
    ("ifelse", "{T} a = {A}, b = {B}; int r;\n    if (a < b) r = 1; else r = 2;\n    if (a > b) r += 10; else r += 20;\n    return r;",
     {"S": 21, "U": 12}),
    ("while", "{T} a = {A}, b = {B}; int r = 0;\n    while (a < b) { r++; a++; }\n    return r + (int)(a == b);",
     {"S": 27, "U": 0}),
    ("for", "{T} a = {A}; int i; int r = 0;\n    for (i = 0; ({T})i < a; i++) { r++; if (r > 40) break; }\n    return r;",
     {"S": 0, "U": 41}),
    ("dowhile", "{T} a = {A}; int r = 0;\n    do { r++; a++; } while (a < ({T})0);\n    return r;", {"S": 20, "U": 1}),
    ("ternary", "{T} a = {A}, b = {B}; int r;\n    r = (a < b) ? 1 : 2;\n    r += (a > b) ? 4 : 8;\n    return r;",
     {"S": 9, "U": 6}),
    ("logandor", "{T} a = {A}, b = {B}; int r = 0;\n    if (a > b && b < ({T})10) r += 1;\n    if (a < b || b == ({T})6) r += 2;\n"
                 "    if (a < b && b == ({T})6) r += 4;\n    return r;", {"S": 6, "U": 3}),
    ("notparen", "{T} a = {A}, b = {B}; int r = 0;\n    if (!(a < b)) r += 1;\n    if (!(a > b)) r += 2;\n    if ((a >= b)) r += 4;\n    return r;",
     {"S": 2, "U": 5}),
    ("operands", "{T} a = {A}, b = {B}; int r = 0;\n    if (a + 1 < b) r += 1;\n    if (a < ({T})0) r += 2;\n    if (({T})0 > a) r += 4;\n"
                  "    if (b * 2 > a) r += 8;\n    return r;", {"S": 15, "U": 0}),
    ("mixed", "{T} b = {B}; long s = -20; int r = 0;\n    if (s < ({T})b) r += 1;\n    if (s > ({T})b) r += 2;\n    return r;",
     {"S": 1, "U": 2}),
    ("eqneg", "{T} a = {A}; int r = 0;\n    if (a == ({T})-20) r += 1;\n    if (a != ({T})-20) r += 2;\n    if (a == ({T})-21) r += 4;\n"
                "    if (a != ({T})-21) r += 8;\n    return r;", {"S": 9, "U": 9}),
    ("loopnest", "{T} a = {A}, b = {B}; int i; int r = 0;\n    for (i = 0; i < 3; i++) { if (a > b) r += 1; else r += 2; }\n"
                 "    i = 0;\n    while (i < 2) { i++; if (a < b) r += 10; }\n    return r;", {"S": 26, "U": 3}),
    ("countdown", "{T} b = {B}; int r = 0;\n    while (b > ({T})0) { r += 2; b--; }\n    return r;", {"S": 12, "U": 12}),
    ("ternest", "{T} a = {A}, b = {B};\n    return (a < b) ? ((a > b) ? 1 : 2) : ((a > b) ? 3 : 4);", {"S": 2, "U": 3}),
    ("truth", "{T} a = {A}, b = {B}; int r = 0;\n    if (a) r += 1;\n    if (b - ({T})6) r += 2;\n    if (!a) r += 4;\n"
              "    while (b) { r++; b--; }\n    return r;", {"S": 7, "U": 7}),
    ("ternexpr", "{T} a = {A}, b = {B};\n    return (a + 1 > b) ? ((b < ({T})0) ? 1 : 2) : 3;", {"S": 3, "U": 2}),
    ("forstep", "{T} b = {B}; int r = 0;\n    for (; b > ({T})0; b--) r += 3;\n    return r;", {"S": 18, "U": 18}),
]
A, B = "({T})-20", "({T})6"
# 宿主列不判的格：混合符号性是目标模型（任一操作数无符号即无符号比较）；unsigned 在宿主上是 32 位、
# unsigned short 在宿主上提升为 int，宿主上这两个比较都是有符号的
HOST_BLIND = {("uint", "mixed"), ("ushort", "mixed")}

# 修复回退成变异体：锚必须恰一次（锚是 S2 落地后的文本）。
MUT_ADMIT = [
    dict(tag="退回 S2：hir_cond_tree_ok 重新拒收条件位的无符号比较",
         subs=[("    if(!c||!hir_expr_tree(c)||float_truth_ok(NULL,ast_node_ty(c),NULL)) return 0;\n    return 1;\n}\n\n/* F3-a-23 FOR-CONT",
                "    if(!c||!hir_expr_tree(c)||float_truth_ok(NULL,ast_node_ty(c),NULL)) return 0;\n"
                "    if(c->k==N_BIN&&hir_cmp_op(c->s)>=0\n"
                "       &&(type_is_uint_t(expr_type_adt(c->l))||type_is_uint_t(expr_type_adt(c->r))))\n"
                "        return 0;\n    return 1;\n}\n\n/* F3-a-23 FOR-CONT")]),
    dict(tag="退回 S2：三目条件重新拒收无符号比较",
         subs=[("        if(!n->cond||!n->then||!n->els) return 0;\n        rt=ast_node_ty(n);",
                "        if(!n->cond||!n->then||!n->els) return 0;\n"
                "        if(n->cond->k==N_BIN&&hir_cmp_op(n->cond->s)>=0\n"
                "           &&(type_is_uint_t(expr_type_adt(n->cond->l))||type_is_uint_t(expr_type_adt(n->cond->r))))\n"
                "            return 0;\n        rt=ast_node_ty(n);")]),
]
MUT_VALUE = [
    dict(tag="hr_brfalse 恒按有符号比较（SLTU 不选）",
         subs=[('?"SLTU":"SLT";\n        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }\n'
                '        switch(c->sub){\n        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;',
                '?"SLT":"SLT";\n        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }\n'
                '        switch(c->sub){\n        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;')]),
    dict(tag="hr_brtrue 恒按有符号比较（SLTU 不选）",
         subs=[('?"SLTU":"SLT";\n        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }\n'
                '        switch(c->sub){\n        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BNE",d,ZERO,lbl); break;',
                '?"SLT":"SLT";\n        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }\n'
                '        switch(c->sub){\n        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BNE",d,ZERO,lbl); break;')]),
]


def cases():
    for tname, T, grp in TYPES:
        for sname, body, expect in SHAPES:
            # 函数体里有花括号，不能用 str.format：按记号替换（{A} / {B} 展开后含 {T}，最后再换 {T}）
            yield tname, T, grp, sname, body.replace("{A}", A).replace("{B}", B).replace("{T}", T), expect[grp]


def program(T, body):
    return "int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n"


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def cell(cc, d, case):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, 宿主退出码, 两轨退出码, 三个都跑完, f 走 IR, 明细)。不调 emit。"""
    tname, T, grp, sname, body, expect = case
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
    todo = list(cases())
    # 每格是三个子进程串行；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, pinned, detail), (_, _, grp, sname, _, expect) in \
                zip(pool.map(lambda c: cell(cc, d, c), todo), todo):
            blind = (tag.split("/")[0], sname) in HOST_BLIND
            oks = []
            if not blind:
                oks.append(judge(emit, "A %s 宿主 clang 编译并运行，退出码 = 手算期望 %d" % (tag, expect),
                                 host == expect, "宿主=%r 期望=%r" % (host, expect)))
            oks.append(judge(emit, "A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                             "模式 0=%r IR=%r" % (exits.get(0), exits.get(1))))
            if blind:
                oks.append(judge(emit, "A %s 模式 0 = 手算期望（目标模型；宿主列不判）" % tag, exits.get(0) == expect,
                                 "模式 0=%r 期望=%r" % (exits.get(0), expect)))
            else:
                oks.append(judge(emit, "A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                                 "模式 0=%r 宿主=%r" % (exits.get(0), host)))
            oks.append(judge(emit, "A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                             "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))))
            if not blind:
                oks.append(judge(emit, "A %s IR 路径 = 宿主" % tag, exits.get(1) == host,
                                 "IR=%r 宿主=%r" % (exits.get(1), host)))
            pinned = judge(emit, "B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["cells"] += 1
            n["A"][0] += sum(oks)
            n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pinned
            n["B"][1] += 1 - pinned
    print("  · %d 格（%d 种类型 × %d 形态）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        n["cells"], len(TYPES), len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "W2.2-S2 条件位无符号比较三列锁", run_all, red))
