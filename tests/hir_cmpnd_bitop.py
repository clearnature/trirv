#!/usr/bin/env python3
"""W2.2-S9「值位置复合赋值/赋值 + 位运算并入」的三列红锁（C 前端 IR 路径）。

背景（W2.2-S9；S7 位运算按用户 2026-12-21 裁决并入 S9）：
  · 位运算 & | ^ << >> 在 hir_expr_tree 的 N_BIN 白名单外（站点 NONBIN#64：`!arith&&!cmp&&!logic`）；
    H_BIN 发射器没有 TAND/TOR/XOR/SLL/SRA/SRL 与 emit_shl_k/emit_shr_k 分支（H_OP_AND/OR 在 C 前端是短路 &&/||）。
  · 语句位置复合赋值左值是成员 / 解引用 / 下标（arr[i].f / p->x / *p / a[i]）在 hir_assign_stmt_ok 三处
    `if(as->r->k==N_BIN&&as->r->l==as->l) return 0;`（站点 COMPOUND#8/#18/#23）回退——旧路径 eval_store 有
    __cmpd 地址一次通道，IR 侧没有对应降低/发射。
  · 值位置普通赋值（`while ((d[i] = s[i]) != 0)`、链式 `a = b = 0`、`(p.x = 5) + p.x`）在 hir_compound_val_ok#2
    （`e->r->k!=N_BIN||e->r->l!=e->l`）回退；旧路径 eval_store 的 N_ASSIGN 目标驱动捷径 + 通用存储都没有值节点。

本片：hir_expr_tree N_BIN 白名单收位运算；H_BIN 表达式私有码 -5(按位与 TAND) / -6(按位或 TOR) + 既有 H_OP_XOR/SHL/SHR，
发射器镜像 eval_bin 的三条本征指令与常量移位（emit_shl_k / emit_shr_k）；hir_assign_stmt_ok 三处复合判据改为
「复合形态须有 __cmpd 槽（!as->strsym 才拒）」并接 HR 降低——hr_compound_node 生成 H_BIN 复合节点
（sub=-3/-4/-105..-112，u.slot=strsym）与旧 eval_store 地址一次通道逐字节对齐；hir_compound_val_ok#2 改为
hir_assign_val_ok（值位置普通赋值准入），降低为 H_BIN sub=-7，发射 hr_emit_assign_val 镜像 eval_store 的
N_ASSIGN 目标驱动捷径（常量 / x=x±c / x=x*c / x=x±y / x=另一常驻 var）与通用路径。局部数组/聚合体初始化仍后置。

形态矩阵（34 格，三个族）：
  位运算 15：& | ^ << 常量 / 变量移位 / 无符号右移 / 负移位截断 / 边界 45 / &= |= ^= <<= >>= 局部语句；
  语句位置复合赋值 8：成员点号 / 箭头 / 下标 *= / 下标 <<= / 解引用 += / 解引用 &= / 数组成员下标 -= / 循环后下标 /=；
  值位置赋值 11：while 下标赋值 / 链式 a=b=7 / 解引用值 + 回读 / 成员值 + 回读 / 条件里的下标赋值 / 局部目标捷径 / 全局赋值值 / 三元两臂赋值 / 指针链赋值 / 调用值 + 回读 / 三元两臂赋值 / 指针链赋值。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）+ HIRFN 防真空；--red 三组变异必红。
用法：python3 tests/hir_cmpnd_bitop.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

SP = "struct P { int x; int y; };\n"
ST = "struct T { int a[3]; };\n"
SG = "static int g;\nstatic int h(void){ g++; return 3; }\n"
# (名, 头部额外声明, 被测函数（逗号分隔）, f 的函数体, 手算期望退出码)
SHAPES = [
    ("bit_and", "", "f", "return 13 & 7;", 4),
    ("bit_or", "", "f", "return 1 | 4;", 4),
    ("bit_xor", "", "f", "return 1 ^ 1;", 2),
    ("bit_xor0", "", "f", "return 6 ^ 3;", 0),
    ("shl_c", "", "f", "return 2 << 2;", 18),
    ("shr_c", "", "f", "return 18 >> 2;", 2),
    ("shr_neg", "", "f", "int t = -7 >> 1; return t + 10;", 8),
    ("sh_var", "", "f", "int k = 2; int x = 2; return x << k;", 18),
    ("shr_uns", "", "f", "unsigned x = 18; int k = 2; return x >> k;", 2),
    ("sh_lim", "", "f", "return (5 << 45) + (5 >> 45) + (5 << 0);", 5),
    ("and_eq", "", "f", "int x = 13; x &= 7; return x;", 4),
    ("or_eq", "", "f", "int x = 1; x |= 4; return x;", 4),
    ("xor_eq", "", "f", "int x = 6; x ^= 3; return x;", 0),
    ("shl_eq", "", "f", "int x = 2; x <<= 2; return x;", 18),
    ("shr_eq", "", "f", "int x = 18; x >>= 2; return x;", 2),
    ("mem_and", SP, "f", "struct P p; p.x = 13; p.x &= 7; return p.x;", 4),
    ("mem_arrow_add", SP, "f", "struct P p; struct P *q = &p; q->y = 10; q->y += 5; return q->y;", 15),
    ("idx_mul", "", "f", "int a[3]; a[1] = 6; a[1] *= 3; return a[1];", 18),
    ("idx_shl", "", "f", "int a[3]; a[2] = 1; a[2] <<= 2; return a[2];", 9),
    ("deref_add", "", "f", "int x = 5; int *p = &x; *p += 4; return x;", 9),
    ("deref_and", "", "f", "int x = 13; int *p = &x; *p &= 7; return x;", 4),
    ("memarr_sub", ST, "f", "struct T s; s.a[1] = 3; s.a[1] -= 1; return s.a[1];", 2),
    ("loop_div", "", "f", "int a[4]; int i; for (i = 0; i < 4; i++) a[i] = i * 4; a[2] /= 2; return a[2];", 4),
    ("val_while", "", "f",
     "int d[4]; int s[4]; int i = 0; s[0] = 3; s[1] = 4; s[2] = 0; "
     "while ((d[i] = s[i]) != 0) i++; return d[0] + d[1] + i;", 9),
    ("val_chain", "", "f", "int a; int b; a = b = 7; return a + b;", 14),
    ("val_deref", "", "f", "int x; int *p = &x; return (*p = 9) + x;", 18),
    ("val_member", SP, "f", "struct P p; int r = (p.x = 5) + p.x; return r;", 10),
    ("val_cond", "", "f", "int a[2]; int c = 0; if ((a[0] = 7)) c = 1; return a[0] + c;", 8),
    ("val_shortcut", "", "f", "int x = 0; int y = (x = 5) + x; return y;", 10),
    ("val_selfadd", "", "f", "int x = 3; return (x = x + 2) + x;", 10),
    ("val_global", SG, "f", "int y = (g = 6) + g; return y;", 12),
    ("val_tern", "", "f", "int x; int r = ((x = 2) > 1) ? (x = 5) : 0; return r + x;", 10),
    ("val_ptrchain", "", "f", "int a[2]; int *p; int *q; p = q = a; a[1] = 6; return p[1];", 6),
    ("val_call", SG, "f,h", "int x; int y = (x = h()) + x; return y + g;", 7),
]

# 三值本征语义与宿主二进制语义不同的格（& | ^ << >> 是 TAND/TOR/XOR/×3^k/÷3^k；宿主 clang 按二进制算，
# 不作宿主对拍列）：期望值 = VM 三值模型手算值，A 段判「模式 0 = 期望、IR = 模式 0、IR = 期望」。
TERNARY_ONLY = {
    "bit_and", "bit_or", "bit_xor", "bit_xor0", "shl_c", "shr_c", "shr_neg", "sh_var", "shr_uns", "sh_lim",
    "and_eq", "or_eq", "xor_eq", "shl_eq", "shr_eq", "mem_and", "idx_shl", "deref_and",
}

# 修复回退成变异体：锚必须恰一次（锚是 S9 落地后的文本）。
MUT_ADMIT = [
    dict(tag="退回 S9：位运算白名单收回",
         subs=[("        if(!arith&&!cmp&&!logic&&!bit) return 0;\n",
                "        if(!arith&&!cmp&&!logic) return 0;\n")]),
    dict(tag="退回 S9：成员复合赋值重新拒收",
         subs=[("        if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;   /* W2.2-S9：复合赋值走 __cmpd 地址一次通道（须有槽） */\n"
                "        if(as->r->k==N_NUM) return hir_leaf_ok(as->r);\n"
                "        if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);\n"
                "        return hir_expr_tree(as->r);\n"
                "    }\n"
                "    if(as->l->k==N_DEREF){\n",
                "        if(as->r->k==N_BIN&&as->r->l==as->l) return 0;\n"
                "        if(as->r->k==N_NUM) return hir_leaf_ok(as->r);\n"
                "        if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);\n"
                "        return hir_expr_tree(as->r);\n"
                "    }\n"
                "    if(as->l->k==N_DEREF){\n")]),
    dict(tag="退回 S9：值位置普通赋值判据收回",
         subs=[("    if(e->r->k!=N_BIN||e->r->l!=e->l) return hir_assign_val_ok(e);   /* W2.2-S9：值位置普通赋值 */\n",
                "    if(e->r->k!=N_BIN||e->r->l!=e->l) return 0;\n")]),
]
MUT_LOWER = [
    dict(tag="降低分支返回空（语句位置复合节点给空）",
         subs=[("                HirNode *cn=hr_compound_node(e,hc);\n"
                "                if(!cn) return NULL;\n",
                "                HirNode *cn=NULL;\n"
                "                if(!cn) return NULL;\n")]),
    dict(tag="降低分支返回空（位运算节点降不下去）",
         subs=[("            HirNode *bnode=hir_bin(hc,sub,a,b);\n"
                "            if(bnode) bnode->ty=expr_type_adt(n);   /* 结果类型按常用算术转换（hir_bin 只填 a->ty，混符号时会错） */\n"
                "            return bnode;\n",
                "            if(!strcmp(n->s,\"&\")||!strcmp(n->s,\"|\")||!strcmp(n->s,\"^\")||!strcmp(n->s,\"<<\")||!strcmp(n->s,\">>\")) return NULL;\n"
                "            { HirNode *bnode=hir_bin(hc,sub,a,b);\n"
                "              if(bnode) bnode->ty=expr_type_adt(n);\n"
                "              return bnode; }\n")]),
]
MUT_VALUE = [
    dict(tag="按位与/或发射互换（TAND ↔ TOR，13&7 算错）",
         subs=[("            emit_rr(n->sub==-5?\"TAND\":n->sub==-6?\"TOR\":\"XOR\",d,a,b);\n",
                "            emit_rr(n->sub==-5?\"TOR\":n->sub==-6?\"TAND\":\"XOR\",d,a,b);\n")]),
    dict(tag="值位置赋值发射漏存（只求值不写回）",
         subs=[("    } else {\n"
                "        int pa=hr_emit_expr(lv);\n"
                "        store_mem(v,pa,0,lvty);\n"
                "    }\n"
                "    CG.TDN=d1;\n"
                "    if(lvty&&type_kind(lvty)==TY_BITINT){\n",
                "    } else {\n"
                "        (void)hr_emit_expr(lv);\n"
                "    }\n"
                "    CG.TDN=d1;\n"
                "    if(lvty&&type_kind(lvty)==TY_BITINT){\n")]),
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
    host = None
    if sname not in TERNARY_ONLY:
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
            if tag in TERNARY_ONLY:
                oks = [judge(emit, "A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                             "模式 0=%r IR=%r" % (exits.get(0), exits.get(1)))]
                oks.append(judge(emit, "A %s 模式 0 = 三值期望 %d" % (tag, expect), exits.get(0) == expect,
                                 "模式 0=%r 期望=%r" % (exits.get(0), expect)))
                oks.append(judge(emit, "A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                                 "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))))
                oks.append(judge(emit, "A %s IR 路径 = 三值期望 %d" % (tag, expect), exits.get(1) == expect,
                                 "IR=%r 期望=%r" % (exits.get(1), expect)))
            else:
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
    print("  · %d 格（位运算 15 + 语句位置复合赋值 8 + 值位置赋值 11）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT + MUT_LOWER, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S9 值位置复合赋值/赋值 + 位运算 三列锁", run_all, red))
