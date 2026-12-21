#!/usr/bin/env python3
"""W2.2-S8「数组型成员 / 二维下标」的三列红锁（C 前端 IR 路径）。

背景：值语境里的数组型表达式（元素是数组、数组型成员、指向数组的指针解引用、二维下标）一律回退——
  · hir_expr_tree 的 N_VAR 局部数组退化 / N_DEREF / N_INDEX 元素 / N_INDEX 局部·全局数组基址 / N_MEMBER 成员类型
    都只认字标量（站点 LONG#14/#33/#35/#39/#42/#51，其中 #39/#42 的 EXTRA 未记类型，软放行看不见）；
  · hir_call_fast_ok 的数组实参元素与全局数组实参同形（CALL#14 / 全局分支 #16 的 return 0）；
  · 取址判据 hir_index_addr_ok（S6 助手）与 hr_index_addr 只收字标量/struct/union 元素，不收行数组（&a[i] 2D）。
  IR 侧缺的：hr_lower 的 N_DEREF / N_INDEX / N_MEMBER 对数组型结果仍包 hir_load（元素/成员类型为数组时
  值=首地址，不退化为指针）；hr_index_addr 的行数组缩放；数组成员地址节点 H_MEMBER 在数组类型下不装载。

本片：值语境判据 hir_arr_val_ok（字标量，或元素本身是数组——按旧 eval_r 的退化规则：数组值=首地址，
退化为 ptr(元素) 参与指针算术）；取址判据 hir_index_addr_ok / hr_index_addr 收 TY_ARRAY 元素（二维行地址 /
&a[i]）；降低侧 N_DEREF（→ rwcopy 包装，镜像 addr_of 的 N_DEREF）、N_INDEX（→ H_INDEX 地址 + H_CONV NONE
退化类型 ptr(元素)）、N_MEMBER（→ H_MEMBER 地址 + H_CONV NONE 退化类型）；局部数组初始化（ARRDECL）仍后置。

形态矩阵（20 格，单维：二维数组 / 数组型成员 / 指向数组的指针）：
  局部 2D 读写 / 循环 / 全局 2D / &a[i] 行地址与 (*p)[i] / 指针形参 (*p)[i] / p[i][j] /
  全局 2D 实参 / 局部退化成 ptr-to-row / 成员点号 / 成员箭头 / 成员 2D / 成员数组作实参 /
  ptr-to-row 指针算术 (p+1)[0][0] / 解引用链 *(*(a+1)+2) / 下标行退化指针算术 *(a[1]+2) /
  数组成员退化指针算术 *(s.a+1) / 条件里的 2D 下标 / char 2D / 结构体 2D 数组成员 / 全局退化成 ptr-to-row。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）；外加「被测函数确实走 IR 路径」（HIRFN 防真空）
——放宽前 B 段必红，放宽后转绿。

--red（S8 落地后才有意义）：① 准入收回（N_INDEX 元素 / N_MEMBER 字段 / N_VAR 退化 / 取址元素 / N_DEREF）→ B 段必红；
② 降低分支返回空（hr_index_addr 元素 / hr_lower N_DEREF / hr_lower N_INDEX 行数组）→ B 段必红（降低失败必须整函数回退）；
③ 行退化类型错（ptr(行) 而非 ptr(元素)）→ A 段必红（*(a[1]+2) 按行大小缩放读错地址）。
用法：python3 tests/hir_arr_2d.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

S = "struct S { int n; int a[3]; };\n"
# (名, 头部额外声明, 被测函数（逗号分隔）, f 的函数体, 手算期望退出码)
SHAPES = [
    ("loc_rw", "", "f", "int a[2][3]; a[0][1] = 5; a[1][2] = 7; return a[0][1] + a[1][2];", 12),
    ("loc_loop", "", "f",
     "int a[2][3]; int i; int j; int s = 0; "
     "for (i = 0; i < 2; i++) for (j = 0; j < 3; j++) a[i][j] = i * 3 + j + 1; "
     "for (i = 0; i < 2; i++) for (j = 0; j < 3; j++) s = s + a[i][j]; return s;", 21),
    ("glob_rw", "static int g[2][3];\n", "f", "g[1][2] = 17; return g[1][2];", 17),
    ("addr_row", "", "f",
     "int a[2][3]; a[1][2] = 9; int (*p)[3] = &a[1]; return (*p)[2];", 9),
    ("deref_param", "static int h(int (*p)[3]){ return (*p)[2]; }\n", "f,h",
     "int a[2][3]; a[0][2] = 44; return h(a);", 44),
    ("param_index", "static int h(int (*p)[3]){ return p[1][2]; }\n", "f,h",
     "int a[2][3]; a[1][2] = 21; return h(a);", 21),
    ("glob_arg", "static int g[2][3];\nstatic int h(int (*p)[3]){ return p[0][1]; }\n", "f,h",
     "g[0][1] = 13; return h(g);", 13),
    ("decay_var", "", "f",
     "int a[2][3]; a[1][1] = 33; int (*p)[3] = a; return p[1][1];", 33),
    ("member_dot", S, "f", "struct S s; s.a[2] = 40; return s.a[2];", 40),
    ("member_arrow", S, "f", "struct S s; struct S *q = &s; q->a[1] = 27; return q->a[1];", 27),
    ("member_2d", "struct T { int m[2][3]; };\n", "f", "struct T t; t.m[1][2] = 18; return t.m[1][2];", 18),
    ("member_arg", S + "static int h(int *p){ return p[0] + p[2]; }\n", "f,h",
     "struct S s; s.a[0] = 4; s.a[2] = 6; return h(s.a);", 10),
    ("ptr_arith_row", "", "f",
     "int a[2][3]; a[1][0] = 5; int (*p)[3] = a; return (p + 1)[0][0];", 5),
    ("deref_arith", "", "f", "int a[2][3]; a[1][2] = 17; return *(*(a + 1) + 2);", 17),
    ("row_decay_arith", "", "f", "int a[2][3]; a[1][2] = 23; return *(a[1] + 2);", 23),
    ("member_decay_arith", S, "f", "struct S s; s.a[1] = 31; return *(s.a + 1);", 31),
    ("cond2d", "", "f", "int a[2][3]; a[0][0] = 1; if (a[0][0]) return 7; return 0;", 7),
    ("char2d", "", "f", "char m[2][4]; m[1][2] = 65; return m[1][2];", 65),
    ("struct2d", "struct P { int x; int y; };\n", "f",
     "struct P a[2][2]; a[1][1].x = 3; a[1][1].y = 5; return a[1][1].x + a[1][1].y;", 8),
    ("glob_decay_var", "static int g[2][3];\n", "f",
     "g[1][2] = 19; int (*p)[3] = g; return p[1][2];", 19),
]

# 修复回退成变异体：锚必须恰一次（锚是 S8 落地后的文本）。
MUT_ADMIT = [
    dict(tag="退回 S8：N_INDEX 元素类型重新只认字标量",
         subs=[("        if(!et||!hir_arr_val_ok(et)) return 0;\n",
                "        if(!et||!hir_scalar_word(et)) return 0;\n")]),
    dict(tag="退回 S8：N_MEMBER 成员数组类型重新拒收",
         subs=[("                  return sd->fields[i].type&&hir_arr_val_ok(sd->fields[i].type)\n",
                "                  return sd->fields[i].type&&hir_scalar_word(sd->fields[i].type)\n")]),
    dict(tag="退回 S8：N_VAR 局部数组退化重新只认字元素",
         subs=[("\n                         &&type_base(lv->adt)&&hir_arr_val_ok(type_base(lv->adt));\n",
                "\n                         &&type_base(lv->adt)&&hir_scalar_word(type_base(lv->adt));\n")]),
    dict(tag="退回 S8：取址判据 hir_index_addr_ok 重新拒收行数组元素",
         subs=[("    if(!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION\n"
                "         ||type_kind(et)==TY_ARRAY)) return 0;\n",
                "    if(!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION)) return 0;\n")]),
    dict(tag="退回 S8：N_DEREF 指向数组重新拒收",
         subs=[("        if(!hir_arr_val_ok(ty)) return 0;\n",
                "        if(!hir_scalar_word(ty)) return 0;\n")]),
]
MUT_LOWER = [
    dict(tag="降低分支返回空（hr_index_addr 行数组元素给空）",
         subs=[("    if(!et||!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION\n"
                "              ||type_kind(et)==TY_ARRAY)||!lv->r) return NULL;\n",
                "    if(!et||!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION)||!lv->r) return NULL;\n")]),
    dict(tag="降低分支返回空（解引用指向数组降不下去）",
         subs=[("        if(type_kind(ty)==TY_ARRAY){\n"
                "            /* W2.2-S8：指向数组的指针解引用 = 数组首地址（旧 eval_r 的 addr_of(n)=rwcopy） */\n"
                "            HirNode *m=hir_new(hc,H_BIN);\n"
                "            if(!m) return NULL;\n"
                "            m->sub=-2; m->a=a; m->ty=type_ptr(CX.types,type_base(ty),0);\n"
                "            return m;\n"
                "        }\n",
                "        if(type_kind(ty)==TY_ARRAY){\n"
                "            return NULL;\n"
                "        }\n")]),
    dict(tag="降低分支返回空（N_INDEX 行数组值降不下去）",
         subs=[("        if(type_kind(et)==TY_ARRAY){\n"
                "            /* W2.2-S8：元素是数组 → 值 = 行首地址（旧 eval_r 的 pa）；类型退化为 ptr(元素) */\n"
                "            HirNode *c=hir_conv(hc,H_CONV_NONE,type_ptr(CX.types,type_base(et),0),ix);\n"
                "            return c?c:ix;\n"
                "        }\n",
                "        if(type_kind(et)==TY_ARRAY){\n"
                "            return NULL;\n"
                "        }\n")]),
]
MUT_VALUE = [
    dict(tag="行退化类型错（N_INDEX 数组值用 ptr(行) 而非 ptr(元素)，*(a[1]+2) 按行缩放）",
         subs=[("            HirNode *c=hir_conv(hc,H_CONV_NONE,type_ptr(CX.types,type_base(et),0),ix);\n",
                "            HirNode *c=hir_conv(hc,H_CONV_NONE,type_ptr(CX.types,et,0),ix);\n")]),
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
    print("  · %d 格（二维下标 8 + 数组型成员 6 + 指向数组的指针 6）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT + MUT_LOWER, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S8 数组型成员 / 二维下标 三列锁", run_all, red))
