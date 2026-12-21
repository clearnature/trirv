#!/usr/bin/env python3
"""W2.2-S6「成员基址是下标元素」（含 S5「&arr[i]」）的三列红锁（用户 2026-12-21 裁决：S5 并进 S6）。

背景：C 前端 IR 路径对 `arr[i].f` 的读写与 `&arr[i]` 一律回退——
  · hir_expr_tree 的点号成员只认基址 N_VAR / 点号链（`else if(n->l->k!=N_VAR) return 0;`，站点 MEMBER#47）；
  · hir_assign_stmt_ok 的成员赋值同形（站点 MEMBER#5）；hir_expr_tree 的 N_ADDR 末尾一条 `return 0;` 拒 `&arr[i]`
    （站点 ADDRINDEX#31，取地址语境）。
  IR 侧缺的：hr_lower 的 N_MEMBER / N_ADDR 没有 N_INDEX 基址分支，hir_lvalue_addr 同；hr_index_addr 只收字元素。
本片：取址语境判据 hir_index_addr_ok（元素字标量或 struct/union）；成员点号基址与成员赋值基址收 N_INDEX；
N_ADDR 收 N_INDEX；降低侧 hr_lower（N_MEMBER 值读 / N_ADDR）与 hir_lvalue_addr（N_MEMBER）接 N_INDEX 基址。

形态矩阵（16 格，单维：`arr[i].f` / `&arr[i]` 的基址与读写位置）：
  局部结构体数组写 / 读 / 变量下标 / 下标表达式 / 全局结构体数组 / 指针基址 / 形参指针 /
  char 成员 / 条件里的成员 / 右值读另一元素 /
  S5：标量数组 &a[i] / 结构体元素 &a[i] / 变量下标 / 全局数组 / 指针基址 q[i] / 经 &a[i] 写回。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）；外加「被测函数确实走 IR 路径」（HIRFN 防真空）
——放宽前 B 段必红，放宽后转绿。

--red（S6 落地后才有意义）：① 准入收回（表达式点号基址 / N_ADDR / 成员赋值基址）→ B 段必红；
② 降低分支返回空 → B 段必红（降低失败必须整函数回退）；③ 成员偏移偏一位（IR 路径算错值）→ A 段必红。
用法：python3 tests/hir_arr_member.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

P = "struct P { int x; int y; };\n"
# (名, 头部额外声明, 被测函数（逗号分隔）, f 的函数体, 手算期望退出码)
SHAPES = [
    ("locwr", P, "f", "struct P a[3]; a[0].x = 5; a[1].y = 7; a[2].x = 11; return a[0].x + a[1].y + a[2].x;", 23),
    ("locrd", P, "f", "struct P a[2]; a[0].x = 13; a[0].y = 4; a[1].x = 6; a[1].y = 9; return a[0].x + a[1].y;", 22),
    ("idxvar", P, "f", "struct P a[4]; int i; for (i = 0; i < 4; i++) a[i].x = i * 3 + 1; return a[2].x + a[3].x;", 17),
    ("idxexpr", P, "f", "struct P a[4]; int i = 1; a[i + 1].y = 40; return a[2].y;", 40),
    ("glob", P + "static struct P gp[3];\n", "f", "gp[1].x = 17; gp[2].y = 3; return gp[1].x + gp[2].y;", 20),
    ("ptrparam1", P + "static int hp(struct P *q){ q[0].x = 21; return q[0].x; }\n", "f,hp",
     "struct P a[2]; return hp(&a[1]);", 21),
    ("ptrparam2", P + "static int hq(struct P *q){ return q[1].y; }\n", "f,hq",
     "struct P a[2]; a[1].y = 33; return hq(&a[0]);", 33),
    ("chfield", "struct Q { char c; int n; };\n", "f", "struct Q q[2]; q[1].c = 65; return q[1].c;", 65),
    ("cond", P, "f", "struct P a[2]; a[1].x = 8; a[1].y = 2; if (a[1].x > 5) return a[1].y + 1; return 0;", 3),
    ("readx", P, "f", "struct P a[3]; a[0].x = 6; a[1].x = a[0].x + 4; return a[1].x;", 10),
    ("s5_arr", "", "f", "int a[4]; a[1] = 9; int *p = &a[1]; return *p;", 9),
    ("s5_struct", P, "f", "struct P a[3]; a[2].x = 12; a[2].y = 5; struct P *q = &a[2]; return q->x + q->y;", 17),
    ("s5_idxvar", "", "f", "int a[5]; int i; for (i = 0; i < 5; i++) a[i] = i + 2; int *p = &a[3]; return *p;", 5),
    ("s5_glob", "static int ga[4];\n", "f", "ga[2] = 44; int *p = &ga[2]; return *p;", 44),
    ("s5_ptr", "", "f", "int a[3]; int *q = a; a[2] = 8; int *p = &q[2]; return *p;", 8),
    ("s5_wb", "", "f", "int a[3]; int *p = &a[1]; *p = 19; return a[1];", 19),
]

# 修复回退成变异体：锚必须恰一次（锚是 S6 落地后的文本）。
MUT_ADMIT = [
    dict(tag="退回 S6：hir_expr_tree 的点号成员基址重新拒收 N_INDEX",
         subs=[("            else if(n->l->k==N_INDEX&&hir_index_addr_ok(n->l)){ /* W2.2-S6：arr[i].f 的基址 */ }\n",
                "")]),
    dict(tag="退回 S5：N_ADDR 重新拒收 &arr[i]",
         subs=[("        return n->e->k==N_INDEX&&hir_index_addr_ok(n->e);   /* W2.2-S5：&arr[i]（元素字标量或聚合体） */\n",
                "        return 0;\n")]),
    dict(tag="成员赋值基址退回 N_INDEX 拒收",
         subs=[("        } else if(as->l->l->k==N_INDEX&&hir_index_addr_ok(as->l->l)){\n"
                "            /* W2.2-S6：arr[i].f = v 的基址 —— 下标元素（结构体）取址判据 */\n"
                "        } else {\n",
                "        } else {\n")]),
]
MUT_LOWER = [
    dict(tag="降低分支返回空（&arr[i] 降不下去）",
         subs=[("        if(n->e->k==N_INDEX){                              /* W2.2-S5：&arr[i] = 下标元素地址 */\n"
                "            return hr_index_addr(n->e,hc);\n",
                "        if(n->e->k==N_INDEX){                              /* W2.2-S5：&arr[i] = 下标元素地址 */\n"
                "            return NULL;\n")]),
    dict(tag="降低分支返回空（arr[i].f 值读的基址给空）",
         subs=[("            /* W2.2-S6：arr[i].f 的基址 = 下标元素地址（H_INDEX），H_MEMBER 取偏移后装载。 */\n"
                "            base=hr_index_addr(n->l,hc);\n",
                "            base=NULL;\n")]),
]
MUT_VALUE = [
    dict(tag="成员偏移偏一位（IR 路径的 arr[i].f 取值错位）",
         subs=[("            m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off;\n"
                "            return hir_load(hc,mt,0,m);\n",
                "            m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off+9;\n"
                "            return hir_load(hc,mt,0,m);\n")]),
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
    print("  · %d 格（arr[i].f 读写 10 + &arr[i] 6）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT + MUT_LOWER, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S6 成员基址是下标元素（含 S5 &arr[i]）三列锁", run_all, red))
