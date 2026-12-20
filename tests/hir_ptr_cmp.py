#!/usr/bin/env python3
"""DEF-HIR-ICMP-PTRGT-01（矩阵 #110）的三列红锁（2026-12-21）。

背景：C 前端 IR 路径的 hr_emit_ptrarith（指针 ± 整数按元素大小缩放；指针差除以元素大小）由 hr_emit_expr 对每个
BIN / ICMP 节点各调一次，它只看 n->sub、不看 n->op。sub 在 BIN 节点上是 HirBinOp，在 ICMP 节点上是 HirCmpOp，两套枚举
同值相撞：H_CMP_GT = 4 = H_OP_SUB、H_CMP_LE = 3 = H_OP_ADD。于是两个指针的 p > q 落进「指针差」分支，发出 SUB + DIV，
得到 (p − q) / sizeof(*p) 而不是 0 / 1：`int a[8]; int *p = a + 5, *q = a + 2; return p > q;` 宿主 / 模式 0 = 1、IR 路径 = 3；
`return q > p;` 0 对 −3（退出码 253）——假比较成了真：`if(q > p && q == q) return 1;` 在 IR 路径上返回 1。

只在「比较结果当值用」时发生：return、算术操作数、赋值 / 数组元素的右值、`!` 的操作数、`&&` / `||` 的操作数、包了一层比较的条件
（`while((p > q) == 1)`——包 `+ 0` / `* 3` 钉不住，只看真值时 3 与 9 都是真、碰巧对）。比较节点本身就是条件（if / while / for / 三目）
时走 hr_brfalse / hr_brtrue 的比较快路径——它们自己读 c->sub 发 SLT + 条件分支——是对的。其余五个比较运算符也对：EQ 0 / NE 1 /
LT 2 是一元 op 的值（BIN 的 sub 不会取到），GE 5 = MUL（第一分支只认 ADD / SUB），两个指针的 LE 两个分支的条件都不满足、
落回通用比较。指针与整数比较在严格 C 里不合法（宿主拒编），钉不到。函数照常发出、裁决器照报走了 IR、没有 HIRFB——静默错编。

可达性：HEAD 的选开路径（TRV_HIR_EXPR=1）上就可达。扫掠面里没有「值位置的指针 >」（条件位置的有——tests/corpus/
libc_whitebox.c 的 `cur + *cur > top`——走的是对的那条路），所以 G-HIR-DUALTRACK 两轨逐字节相同、门禁没有报；W2.2-S5 的
变体（放行 `&arr[i]`）做形态探针时 `&a[5] > &a[2]` 得 5 而翻出来，减到不带 & 的形态后在 HEAD 上复现。`&ga[5] > &ga[2]`
在 HEAD 的准入层就回退（HIRFN 0），归 S5 的锁。

修法：hr_emit_ptrarith 开头加 `if(n->op!=H_BIN) return -1;`——只有 BIN 节点的 sub 是 HirBinOp。到得了这里的节点种类只有
BIN 与 ICMP 两种（hr_emit_expr 的分派），H_ADD / H_SUB 两个节点种类没有任何生产者。

类型变体矩阵：5 种被指向类型（char = 1 tryte，指针差不带除法；int、单字段结构体 = 9 tryte 一个字；双字段结构体 = 18 tryte；
void → 发射器按 9 兜底）× 10 形态 = 49 格（void 指针不做 + 1，循环里推进指针的那一格对它不跑），逐格成程序；另有 int 专属
1 格（与空指针常量比）。期望退出码与类型无关。
34 个对照格（int 型，修之前就对、修之后仍对）：值位置的 <=、<、>=、==、!= 各真 / 假两个方向；条件位置的 if（> 真 / > 假 / <= 假）、
while、for、三目（真 / 假）；整数比较（> / <=）；指针差（p − q、q − p）与指针 − 整数——同一个函数的另两个分支必须原样；
指针的复合赋值与 ++ / --（语句位置 p += n / p -= n / 变量步长，值位置 (p += 2) / (p -= 3) / p++ / p--，*p++ = v，循环里 s += *p++，
char 指针；全局指针左值的值位置复合赋值）——语句位置的不经 hr_emit_ptrarith（走存储语句），值位置的复合赋值经它
（hr_emit_compound_raw 合成的 BIN 节点）；
守卫只认 BIN，它们必须原样按元素缩放。struct 指针的 p += n 在准入层回退（HIRFN 0），钉不到。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）；外加「被测函数确实走 IR 路径」（HIRFN，防真空）——
修之前这些函数就在 IR 路径上（所以才是错编而不是回退），修之后仍在。

读数（cc/cc.c：改前 sha16 e6d20896f676fc32，改后 7cc77d249708e190）：红锁提交时是 68 格——改前 308 PASS / 100 FAIL（约 9 秒；
A 240 / 100，B 68 / 0），红的正好是 50 个值位置格（10 形态 × 5 种类型，void 不跑循环里推进指针的那一格 = 49，加 int 专属 1 格），
每格红在「IR 路径 = 模式 0」与「IR 路径 = 宿主」两条上，修复后 408 / 0。实现笔里补了 16 个对照格（四个比较运算符的假方向、
指针的复合赋值 / ++ / --，含全局指针左值一例）→ 84 格：同一份修前编译器上 404 / 100（A 320 / 100，B 84 / 0——补的 16 格修前就绿），
修复后 504 / 0（约 12 秒，含编译器构建）；--red 五变异 6 / 0（约 97 秒）。

  A  三列值：IR 路径 = 模式 0 恒成立；模式 0 = 宿主 = 手算期望；IR 路径 = 宿主。
  B  准入钉：每个格的被测函数 HIRFN = 1（对照格也钉——钉不住的对照格钉不了发射器）。

--red（修复落地后才有意义；锚是修复落地后的文本；括号里是实测的 A 段读数，84 格全绿时是 420 / 0）：① 守卫删除 → 每个值位置的
> 格复现（315 / 100，与改前同一读数）；② 守卫连带把指针差也排除（`n->op!=H_BIN||lptr&&rptr`）→ p − q 不再除以元素大小，值依赖指针差
的 13 个对照格红（394 / 26；char 指针的差本就不带除法，不受影响）——修法不能把同一个函数的另两个分支一起关掉；
③ 通用比较表里 GT 发成 < → 值位置的 > 格与整数 > 对照格红（318 / 102；条件位置不走这张表，不受影响——两个位置各走各的发射，
锁把两边都钉住）；④ 通用比较表里 EQ 发成 != → 值位置的 == 真假两格与 `(p - 1) == a + 4` 红（414 / 6）；
⑤ 值位置复合赋值的合成读节点丢掉对象类型（`ld.ty` 不再是左值类型 → 指针的 `(p += 2)` / `(p -= 3)` 不再缩放）→ 这两格红（416 / 4；全局左值走另一条分支，不受这个变异影响）。曾试过「裸加减不分加减」（`ins` 对 −4 也取 ADD）——指针对象从不走那条捷径
（捷径面明确排除指针对象），在本锁上抓不到，已从变异集拿掉。
用法：python3 tests/hir_ptr_cmp.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

# 被指向类型：name；pre = 文件前导（数组 a / ga 的元素类型）；decl / gdecl = f 里的指针局部声明（p = 首址 + 5，q = 首址 + 2）；
# pe / qe = 同样两个地址的表达式形式
TYPES = [
    dict(name="char", pre="static char a[8];\nstatic char ga[8];\n",
         decl="char *p = a + 5, *q = a + 2;", gdecl="char *p = ga + 5, *q = ga + 2;", pe="a + 5", qe="a + 2"),
    dict(name="int", pre="static int a[8];\nstatic int ga[8];\nstatic int *gp;\n",
         decl="int *p = a + 5, *q = a + 2;", gdecl="int *p = ga + 5, *q = ga + 2;", pe="a + 5", qe="a + 2"),
    dict(name="s1", pre="struct S1 { int x; };\nstatic struct S1 a[8];\nstatic struct S1 ga[8];\n",
         decl="struct S1 *p = a + 5, *q = a + 2;", gdecl="struct S1 *p = ga + 5, *q = ga + 2;", pe="a + 5", qe="a + 2"),
    dict(name="s2", pre="struct S2 { int x; int y; };\nstatic struct S2 a[8];\nstatic struct S2 ga[8];\n",
         decl="struct S2 *p = a + 5, *q = a + 2;", gdecl="struct S2 *p = ga + 5, *q = ga + 2;", pe="a + 5", qe="a + 2"),
    dict(name="void", pre="static int a[8];\nstatic int ga[8];\n",
         decl="void *p = (void *)(a + 5), *q = (void *)(a + 2);", gdecl="void *p = (void *)(ga + 5), *q = (void *)(ga + 2);",
         pe="(void *)(a + 5)", qe="(void *)(a + 2)"),
]
# (名, f 的函数体, 手算期望退出码, 不适用的类型名)；{DECL} {GDECL} {PE} {QE} = 上表各项
SHAPES = [
    ("ret_true", "{DECL} return p > q;", 1, ()),
    ("ret_false", "{DECL} return q > p;", 0, ()),
    ("arith", "{DECL} return (p > q) + (q > p) * 2;", 1, ()),
    ("assign", "{DECL} int r = p > q; return r * 3;", 3, ()),
    ("not_false", "{DECL} return !(q > p);", 1, ()),
    ("land_false", "{DECL} if(q > p && q == q) return 1; return 0;", 0, ()),
    ("lor_false", "{DECL} if(q > p || p != p) return 1; return 0;", 0, ()),
    ("exprs", "return {PE} > {QE};", 1, ()),
    # 条件包了一层比较：比较节点不再是条件本身，走值的那条路。`+ 0` / `* 3` 这类包装钉不住——只看真值，3 与 9 都是真，碰巧对
    ("cond_value", "{DECL} int n = 0; while((p > q) == 1){{ n++; q = q + 1; }} return n;", 3, ("void",)),
    ("global", "{GDECL} return p > q;", 1, ()),
]
# int 专属形态
SHAPES_INT = [
    ("null_const", "{DECL} return p > (int *)0;", 1),
]
# 对照格（int 型）：修之前就对、修之后仍对
CONTROL = [
    ("le_true", "{DECL} return q <= p;", 1),
    ("le_false", "{DECL} return p <= q;", 0),
    ("lt_true", "{DECL} return q < p;", 1),
    ("ge_true", "{DECL} return p >= q;", 1),
    ("eq", "{DECL} return p == p;", 1),
    ("ne", "{DECL} return p != q;", 1),
    ("lt_false", "{DECL} return p < q;", 0),
    ("ge_false", "{DECL} return q >= p;", 0),
    ("eq_false", "{DECL} return p == q;", 0),
    ("ne_false", "{DECL} return p != p;", 0),
    ("if_true", "{DECL} if(p > q) return 1; return 0;", 1),
    ("if_false", "{DECL} if(q > p) return 1; return 0;", 0),
    ("if_le_false", "{DECL} if(p <= q) return 1; return 0;", 0),
    ("while_true", "{DECL} int n = 0; while(p > q){{ n++; q = q + 1; }} return n;", 3),
    ("for_le", "{DECL} int n = 0; for(; q <= p; q = q + 1) n++; return n;", 4),
    ("ternary_true", "{DECL} return p > q ? 10 : 20;", 10),
    ("ternary_false", "{DECL} return q > p ? 10 : 20;", 20),
    ("int_gt", "int x = 5, y = 2; return x > y;", 1),
    ("int_le", "int x = 5, y = 2; return x <= y;", 0),
    # 同一个函数的另两个分支
    ("diff", "{DECL} return (int)(p - q);", 3),
    ("diff_rev", "{DECL} return (int)(q - p) + 10;", 7),
    ("ptr_arith_eq", "{DECL} return (p - 1) == a + 4;", 1),
    # 同一个函数的另两个分支之外的指针算术出口：语句位置的复合赋值与 ++/-- 走存储语句；值位置的复合赋值走 hr_emit_compound_raw 的
    # 通用路径（合成 BIN 节点，读节点带左值类型，仍经 hr_emit_ptrarith）——守卫只认 BIN，这些必须原样按元素缩放
    ("pa_stmt", "{DECL} p += 2; return (int)(p - a);", 7),
    ("ps_stmt", "{DECL} p -= 3; return (int)(p - a);", 2),
    ("pa_var", "{DECL} int n = 3; p += n; return (int)(p - a);", 8),
    ("pa_val", "{DECL} int d = (int)((p += 2) - a); return d + (p != a + 7) * 10;", 7),
    ("ps_val", "{DECL} int d = (int)((p -= 3) - a); return d + (p != a + 2) * 10;", 2),
    ("pa_val_global", "int *q0 = ga + 5; gp = q0; int d = (int)((gp -= 3) - ga); return d + (gp != ga + 2) * 10;", 2),
    ("incdec_stmt", "{DECL} p++; ++p; return (int)(p - a);", 7),
    ("inc_val", "{DECL} int d = (int)(p++ - a); return d * 10 + (int)(p - a);", 56),
    ("dec_val", "{DECL} int d = (int)(p-- - a); return d * 10 + (int)(p - a);", 54),
    ("deref_inc", "int a[8]; int *p = a; *p++ = 7; return a[0] + (int)(p - a) * 10;", 17),
    ("pa_char", "char s[8]; char *p = s; p += 3; return (int)(p - s);", 3),
    ("cmpd_inc", "int a[8]; int k; for (k = 0; k < 4; k++) a[k] = k + 1; int *p = a; int s = 0;\n"
                 "    for (k = 0; k < 4; k++) s += *p++; return s + (int)(p - a) * 30;", 130),
]

# 修复回退成变异体：锚必须恰一次（锚是修复落地后的文本）。
MUT_VALUE = [
    dict(tag="守卫删除（ICMP 节点的 sub 又被当成 HirBinOp 读）",
         subs=[("    if(n->op!=H_BIN) return -1;\n", "")]),
    dict(tag="守卫连带把指针差也排除（同一个函数的另两个分支不能一起关掉）",
         subs=[("    if(n->op!=H_BIN) return -1;\n", "    if(n->op!=H_BIN||(lptr&&rptr)) return -1;\n")]),
    dict(tag="通用比较表里 GT 发成 <（只有值位置走这张表）",
         subs=[("    case H_CMP_GT: return \">\";", "    case H_CMP_GT: return \"<\";")]),
    dict(tag="通用比较表里 EQ 发成 !=（四个对照运算符的真假两个方向都要钉）",
         subs=[("    case H_CMP_EQ: return \"==\";", "    case H_CMP_EQ: return \"!=\";")]),
    # 局部左值分支的 ld=*lv 会覆盖前面的 ld.ty，变异要落在这一行上才对局部可见
    dict(tag="值位置复合赋值的合成读节点丢掉对象类型（指针的 (p += 2) / (p -= 3) 不再缩放）",
         subs=[("    ld=*lv;                                /* 变量值节点：寄存器常驻直取 / 落栈装载 */",
                "    ld=*lv; ld.ty=slot_int_t();            /* 变量值节点：寄存器常驻直取 / 落栈装载 */")]),
]


def cells():
    """(格名, 程序前导, 函数体, 期望)。"""
    for T in TYPES:
        sub = dict(DECL=T["decl"], GDECL=T["gdecl"], PE=T["pe"], QE=T["qe"])
        for sname, body, expect, skip in SHAPES:
            if T["name"] in skip:
                continue
            yield "%s/%s" % (T["name"], sname), T["pre"], body.format(**sub), expect
    Ti = TYPES[1]
    for sname, body, expect in SHAPES_INT + CONTROL:
        yield "int/%s" % sname, Ti["pre"], body.format(DECL=Ti["decl"]), expect


def cell(cc, d, item):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, 宿主退出码, 两轨退出码, 三个都跑完, f 走 IR, 明细)。不调 emit。"""
    tag, pre, body, expect = item
    stem = os.path.join(d, "c_" + tag.replace("/", "_"))
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(pre + "int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n")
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
    return tag, host, exits, built, fn.get("f") == 1, "HIRFN f=%r" % fn.get("f")


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    n = {"cells": 0, "A": [0, 0], "B": [0, 0]}     # 格数；各段 [PASS, FAIL]
    todo = list(cells())
    # 每格是三个子进程串行；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, pinned, detail), (_, _, _, expect) in zip(pool.map(lambda c: cell(cc, d, c), todo), todo):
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
    nshape = sum(1 for _ in cells()) - len(SHAPES_INT) - len(CONTROL)
    print("  · %d 格（%d 种被指向类型 × 形态 = %d 格 + int 专属 %d + 对照 %d）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        n["cells"], len(TYPES), nshape, len(SHAPES_INT), len(CONTROL), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "DEF-HIR-ICMP-PTRGT-01 指针比较作值三列锁", run_all, red))
