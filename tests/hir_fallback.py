#!/usr/bin/env python3
"""DEF-HIR-DROP-NULLSTMT-01 回归锁（覆盖矩阵 #105）+ DEF-HIR-ADMIT-EARLYRET-01（#106），2026-12-20。

C 前端 IR 路径（TRV_HIR_EXPR=1）的语句 lowering 失败时返回空指针，此前有四处把「空」当成别的
东西：赋值分支把空值塞进存储节点（发射器解引用崩溃）、return 分支把空值当成不带值的 return、
块循环把空子树当空语句跳过、if 的 else 支降不下去与「没有 else」不分——后三种是静默错编：
语句被整条丢掉，函数照常发出，裁决器照报走了 IR（#105）。

触发源是准入判据的漏洞（#106）：hir_call_fast_ok 与 hir_decl_stmt_ok 在循环里提前 return 整体
结论（局部数组实参之后、聚合体声明符之后的项不再检查），hir_agg_copy_rhs_ok 对返回聚合体的
调用不核实参；后续实参是字符串字面量时 hr_lower 没有对应分支，落进二元分支对空节点递归而崩。

失败源的换班（2026-12-21，W2.2-S3）：S3 给 hr_lower 补了 N_STR 分支、hir_expr_tree 放行字符串字面量，
修复时写下的 17 种触发形态（STR_SHAPES，原文保留）此后全部能降、改走 IR——它们从 A 段挪到 B 段对照
（名字加 _str：照常走 IR、与宿主同值、两轨逐字节相同）。A 段要继续锁住「降不下去时整函数回退」，
失败源换成值位置的普通赋值 BAD = (kind2 = "x")：把每个形态里的 "x" 原位换成 BAD，值不变（期望退出码
照旧），准入层照样拒收（hir_expr_tree 对 N_ASSIGN 只收自更新形态），洞开着时 lowering 照样返回空
（hr_lower 对非自更新赋值没有分支）。BAD 不在 W2.2 任何一片的放行面上。
换班二（2026-12-21，W2.2-S9）：S9 放行值位置普通赋值之后 BAD = (kind2 = "x") 也能降、改走 IR（HIRFN 1），
A/C 两段的「准入拒收 + 降不下去」前提失效。失败源再换到仍未放行的数组复合字面量 BAD = (char[]){"x"}
（COMPLIT 类：hir_expr_tree 在 N_BIN 末尾拒、hr_lower 对 N_COMPOUND 无分支返回空；值仍是 "x"）。

契约：
  lowering 失败 <=> 返回空，空一路回传到函数入口，整函数干净回退模式 0（产物与模式 0 逐字节相同）；
  进了发射器的树必须结构完好（发射前结构校验，违规 = 内部错误、不出产物）；
  回退只该发生在准入层——准入放行却降不下去时 STATS 下记 HIRFB <函数名>，这份清单必须为空。

  A  失败必须整函数回退：语句去向（赋值 / 语句位置 / 声明初始化 / return）× 嵌套位置 × 多声明符声明
     × 后续实参是降不下去的表达式（BAD）× 聚合体拷贝右值是坏调用。
     基线（修复前）：两例崩溃、一例 internal error、九例静默返 0；字面量形态在 hr_lower 里崩。
  B  对照：可降级的写法照常走 IR（回退不是一刀切）；含 STR_SHAPES 的 17 种字符串形态（S3 之后）。
  C  准入层一致：上面全部用例 + 四种语句去向 × 八种实参形态，在 IR 路径下编译干净、没有 HIRFB、
     准入结论 = 期望。判据被撤时这些用例靠 lowering 的回退兜底照样与宿主同值（A 段仍绿），
     只有这一段会红。
--red：lowering 四处修复各回退一处 → A 段必红——每个变异连带把准入漏洞重新打开：准入修好之后这些输入在
       准入层就被拒、够不着 lowering，单回退守卫时变异体与判据面全绿（实测 6 / 6 没抓到）；lowering 的回退是
       「准入再放开时」的安全网，红锁必须在这个前提下证明它接得住。准入判据三处修复各回退一处 → C 段必红
       （lowering 的回退兜底让 A 段仍绿，正是要防的假绿）；hir_call_fast_ok 提前 return 与 hr_lower 的两道判空
       同时回退 → 降不下去的形态落到二元分支上，A、C 都红。
"""
import os
import re
import subprocess

import _bootstrap  # noqa: F401
from _hir_probe import collector, gcompile, hcompile, one_line, rd, red_with_mutations, rel, run_suite, stats, vm_exit

PRELUDE = ("typedef struct { char *val; } Tok;\n"
           "struct P { int x, y; };\n"
           "static Tok *id(const char *s) { static Tok t; t.val = (char *)s; return &t; }\n"
           "static char *g(char *dst, const char *src) { int i = 0; while (src[i]) { dst[i] = src[i]; i++; } dst[i] = 0; return dst; }\n"
           "static char *g2(const char *src, char *dst) { return g(dst, src); }\n"
           "static char *g1(const char *src) { return (char *)src; }\n"
           "static char *g3(char *p) { p[0] = 'K'; return p; }\n"
           "static struct P mk(int v) { struct P p; p.x = v; p.y = v + 1; return p; }\n"
           "static struct P mkp(char *dst, const char *src) { struct P p; p.x = 5; p.y = 6; return p; }\n"
           "static struct P *gpp(const char *s) { static struct P s2; s2.x = 7; s2.y = 8; return &s2; }\n"
           "static const char *sv = \"x\";\n"
           "static const char *kind2;\n")

# 2026-12-20 修复时写下的 17 种触发形态（原文保留）：后续实参里带字符串字面量。S3 之后它们全部能降，
# 列入 B 段对照（名字加 _str）；A 段用同一批文本，把每个 "x" 原位换成 BAD（见模块说明「失败源的换班」）。
# (名字, main 之前的额外函数或 None, main 体, 手算期望或 None)。期望 120 = 'x'，56 = 5*10+6。
STR_SHAPES = [
    ("assign", None, "char *kind; char kbuf[16]; kind = g(kbuf, id(\"x\")->val); return kind[0];", 120),
    ("expr_statement", None, "char kbuf[16]; g(kbuf, id(\"x\")->val); return kbuf[0];", 120),
    ("decl_init", None, "char kbuf[16]; char *kind = g(kbuf, id(\"x\")->val); return kind[0];", 120),
    ("return_expr", None, "char kbuf[16]; return g(kbuf, id(\"x\")->val)[0];", 120),
    ("multi_declarator", None, "struct P a = mk(5), *q = gpp(\"x\"); return a.x * 10 + a.y;", 56),
    ("for_body", None,
     "int i, s = 0; for (i = 0; i < 2; i++) { char kbuf[16]; char *kind = g(kbuf, id(\"x\")->val); s += kind[0]; }\n    return s;", 240),
    ("for_init_decl", None,
     "char kbuf[16]; int s = 0;\n    for (char *kind = g(kbuf, id(\"x\")->val); s == 0; s = kind[0]) { }\n    return s;", 120),
    ("while_body", None,
     "char kbuf[16]; int s = 0, n = 0;\n    while (n == 0) { char *kind = g(kbuf, id(\"x\")->val); s = kind[0]; n = 1; }\n    return s;", 120),
    ("if_then", None,
     "char kbuf[16]; int s = 0;\n    if (kbuf != 0) { char *kind = g(kbuf, id(\"x\")->val); s = kind[0]; } else s = 1;\n    return s;", 120),
    ("if_else", None,
     "char kbuf[16]; int s = 0;\n    if (kbuf == 0) s = 1; else { char *kind = g(kbuf, id(\"x\")->val); s = kind[0]; }\n    return s;", 120),
    ("switch_case_body", None,
     "char kbuf[16]; int s = 0;\n    switch (1) { case 1: s = g(kbuf, id(\"x\")->val)[0]; break; default: break; }\n    return s;", 120),
    ("other_function", "static int h(void)\n{\n    char kbuf[16];\n    char *kind = g(kbuf, id(\"x\")->val);\n    return kind[0];\n}\n",
     "return h();", 120),
    # 后续实参是字符串字面量（hr_lower 没有 N_STR 分支，此前对空节点递归崩）
    ("assign_literal_arg", None, "char *kind; char kbuf[16]; kind = g(kbuf, \"x\"); return kind[0];", 120),
    ("expr_statement_literal_arg", None, "char kbuf[16]; g(kbuf, \"x\"); return kbuf[0];", 120),
    ("decl_init_literal_arg", None, "char kbuf[16]; char *kind = g(kbuf, \"x\"); return kind[0];", 120),
    ("return_literal_arg", None, "char kbuf[16]; return g(kbuf, \"x\")[0];", 120),
    # 聚合体整块拷贝的右值是调用：判据只核返回类型，不核实参
    ("aggregate_copy_bad_call", None, "char kbuf[16]; struct P r; r = mkp(kbuf, \"x\"); return r.x * 10 + r.y;", 56),
]
BAD = "(char[]){\"x\"}"
# A 段：失败源 = 数组复合字面量 (char[]){"x"}（准入拒收：COMPLIT 类；洞开着时 hr_lower 对 N_COMPOUND 返回空）。
# 值仍是 "x"（数组退化 = 首地址），期望退出码不变。S3 之后原失败源字符串字面量改走 IR；S9 之后值位置
# 普通赋值 (kind2 = "x") 也改走 IR，失败源随之换到仍未放行的复合字面量。
# other_function 的那条语句在额外函数 h 里（extra），main 体里没有字面量——两处都要换。
FAILING = [(tag, extra.replace("\"x\"", BAD) if extra else None, body.replace("\"x\"", BAD), want)
           for tag, extra, body, want in STR_SHAPES]

# (名字, main 之前的额外函数或 None, main 体, 手算期望)
CONTROL = [
    ("assign_global_ptr_arg", None, "char *kind; char kbuf[16]; kind = g(kbuf, sv); return kind[0];", 120),
    ("decl_init_array_only", None, "char kbuf[16]; char *kind = g3(kbuf); return kind[0];", 75),
    ("call_statement_array_only", None, "char kbuf[16]; g3(kbuf); return kbuf[0];", 75),
    ("nested_block_int", None, "int x = 1; { int y = 2; x += y; } return x;", 3),
    ("two_declarators_both_fine", None, "struct P a = mk(5), b = a; return a.x * 10 + b.y;", 56),
] + [(tag + "_str", extra, body, want) for tag, extra, body, want in STR_SHAPES]

# C 段的「语句去向 × 实参形态」：期望 = 准入层该给的结论（1 走 IR / 0 拒收回退）。
# 字符串字面量的三种形态在 S3 之前是 0（当时靠它们证明「局部数组实参之后的项还在检查」）；S3 之后它们是 1，
# 这份证明改由 *_assign 三种承担（BAD 在数组实参之后 / 之前 / 独自出现，都必须是 0）。
DESTINATIONS = [
    ("assign", "char *kind; char kbuf[16]; kind = %s; return kind[0];"),
    ("expr_statement", "char kbuf[16]; %s; return kbuf[0];"),
    ("decl_init", "char kbuf[16]; char *kind = %s; return kind[0];"),
    ("return_expr", "char kbuf[16]; return %s[0];"),
]
ARG_SHAPES = [
    ("array_then_literal", "g(kbuf, \"x\")", 1),
    ("literal_then_array", "g2(\"x\", kbuf)", 1),
    ("array_then_global", "g(kbuf, sv)", 1),
    ("literal_only", "g1(\"x\")", 1),
    ("array_only", "g3(kbuf)", 1),
    ("array_then_assign", "g(kbuf, %s)" % BAD, 0),
    ("assign_then_array", "g2(%s, kbuf)" % BAD, 0),
    ("assign_only", "g1(%s)" % BAD, 0),
]

DIAG = re.compile(r"error|internal|warning|警告|错误", re.I)


def source(extra, body):
    return PRELUDE + (extra or "") + "int main(void)\n{\n    " + body + "\n}\n"


def compile_both(cc, d, tag, src, emit):
    """两轨各编一次：→ (宿主退出码, {模式: VM 退出码}, {模式: .trv 字节}, IR 模式的 HIRFN 表, IR 模式是否干净)。"""
    cf = os.path.join(d, tag + ".c")
    with open(cf, "w") as fp:
        fp.write(src)
    hs = os.path.join(d, tag + ".host")
    hr = hcompile([rel(cf), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    emit("宿主 clang 编译并运行 %s" % tag, host is not None, one_line(hr.stderr, 200), quiet=True)
    outs, exits, fn, clean = {}, {}, {}, False
    for mode in (0, 1):
        exe = os.path.join(d, "%s_%d.trv" % (tag, mode))
        if os.path.exists(exe):
            os.remove(exe)
        r = gcompile(cc, [rel(cf), rel(exe)], mode)
        if mode == 1:
            fn = stats(r.stderr or "")
            clean = r.returncode == 0 and not DIAG.search(r.stderr or "")
        emit("模式 %d 编译成功 %s" % (mode, tag), r.returncode == 0, one_line(r.stderr, 240), quiet=True)
        outs[mode] = rd(exe) if os.path.exists(exe) else None
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
    return host, exits, outs, fn, clean


def section_failing(cc, d, emit):
    for tag, extra, body, want in FAILING:
        host, exits, outs, fn, clean = compile_both(cc, d, tag, source(extra, body), emit)
        fnote = "h" if extra else "main"
        emit("A %s 手算期望 %d = 宿主" % (tag, want), host == want, "宿主=%r" % host)
        emit("A %s 模式 0 = 宿主" % tag, exits[0] == host, "模式 0=%r 宿主=%r" % (exits[0], host))
        emit("A %s IR 路径编译干净（不崩、无诊断）" % tag, clean,
             "崩溃 = 负退出码，internal error = rc=1，见编译明细")
        emit("A %s IR 路径 = 宿主" % tag, exits[1] == host, "IR 路径=%r 宿主=%r" % (exits[1], host))
        emit("A %s 是整函数回退（HIRFN %s 0），不是吞语句" % (tag, fnote), fn.get(fnote) == 0,
             "HIRFN %s=%r" % (fnote, fn.get(fnote)))
        emit("A %s 回退后与模式 0 逐字节相同" % tag, outs[0] is not None and outs[0] == outs[1])
        emit("A %s 回退按函数：同文件的 g 仍走 IR" % tag, fn.get("g") == 1, "HIRFN g=%r" % fn.get("g"))


def section_control(cc, d, emit):
    for tag, extra, body, want in CONTROL:
        fnote = "h" if extra else "main"
        host, exits, outs, fn, clean = compile_both(cc, d, tag, source(extra, body), emit)
        emit("B %s 手算期望 %d = 宿主" % (tag, want), host == want, "宿主=%r" % host)
        emit("B %s 模式 0 = 宿主" % tag, exits[0] == host, "模式 0=%r" % exits[0])
        emit("B %s IR 路径编译干净" % tag, clean)
        emit("B %s IR 路径 = 宿主" % tag, exits[1] == host, "IR 路径=%r" % exits[1])
        emit("B %s 照常走 IR（HIRFN %s 1）" % (tag, fnote), fn.get(fnote) == 1, "HIRFN %s=%r" % (fnote, fn.get(fnote)))
        emit("B %s 两轨逐字节相同" % tag, outs[0] is not None and outs[0] == outs[1])


def admission_ok(cc, d, tag, src, fn_name, want_ir):
    """IR 路径（带 STATS）编一次 → (是否一致, 一行明细)：编译干净、没有 HIRFB、该函数的准入结论 = 期望。"""
    cf = os.path.join(d, tag + ".c")
    with open(cf, "w") as fp:
        fp.write(src)
    obj = os.path.join(d, tag + ".trvo")
    r = gcompile(cc, [rel(cf), rel(obj)], 1)
    err = r.stderr or ""
    fn = stats(err)
    bad = []
    if r.returncode != 0:
        bad.append("rc=%d（负值 = 崩溃）" % r.returncode)
    fb = re.findall(r"^HIRFB (\S+)$", err, re.M)
    if fb:
        bad.append("HIRFB " + " ".join(fb))
    if DIAG.search(err):
        bad.append(one_line(err, 200))
    if fn.get(fn_name) != want_ir:
        bad.append("HIRFN %s=%r 期望 %d" % (fn_name, fn.get(fn_name), want_ir))
    return not bad, "；".join(bad)


def section_admission(cc, d, emit):
    for tag, extra, body, _ in FAILING:
        ok, detail = admission_ok(cc, d, "s_" + tag, source(extra, body), "h" if extra else "main", 0)
        emit("C %s 在准入层拒收（不走 lowering、无 HIRFB、不崩）" % tag, ok, detail)
    for tag, extra, body, _ in CONTROL:
        ok, detail = admission_ok(cc, d, "s_" + tag, source(extra, body), "h" if extra else "main", 1)
        emit("C %s 准入层照常放行、走 IR" % tag, ok, detail)
    for dtag, fmt in DESTINATIONS:
        for atag, call, want_ir in ARG_SHAPES:
            ok, detail = admission_ok(cc, d, "x_%s_%s" % (dtag, atag), source(None, fmt % call), "main", want_ir)
            emit("C 去向 %s × 实参 %s：准入结论 = %d，无 HIRFB" % (dtag, atag, want_ir), ok, detail)


def run_all(cc, d, emit):
    for sub in ("failing", "control", "admission"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    section_failing(cc, os.path.join(d, "failing"), emit)
    section_control(cc, os.path.join(d, "control"), emit)
    section_admission(cc, os.path.join(d, "admission"), emit)


# 准入漏洞（hir_call_fast_ok 的提前 return）。lowering 一组的每个变异都把它一并重新打开：H2 修好准入之后，
# 这些输入在准入层就被拒，单回退一处 lowering 守卫够不着 lowering 失败路径（变异体全绿）；H3 的回退是
# 「准入再放开时」的安全网，红锁必须证明它在那种情况下真的接得住。
CALL_FAST = ("                    if(!type_base(v->adt)||!hir_arr_val_ok(type_base(v->adt))) return 0;\n"
             "                    continue;")
CALL_FAST_OLD = "                    return type_base(v->adt)&&hir_arr_val_ok(type_base(v->adt));"
REOPEN = (CALL_FAST, CALL_FAST_OLD)

# lowering 四处修复各回退一处（连带重开准入漏洞）→ A 段必红。
LOWER_MUT = [
    ("if(!val) return NULL;             /* DEF-HIR-DROP-NULLSTMT-01：赋值右值",
     "if(0) return NULL;                /* DEF-HIR-DROP-NULLSTMT-01：赋值右值"),
]
MUTATIONS = [
    dict(tag="赋值分支不判空（退回修复前：空值进存储节点）", subs=[LOWER_MUT[0], REOPEN]),
    dict(tag="语句位置表达式不判空（退回修复前）",
         subs=[("            if(!v) return NULL;\n            sn=hir_stmt(hc,H_S_EVAL,v,NULL,NULL);",
                "            if(0) return NULL;\n            sn=hir_stmt(hc,H_S_EVAL,v,NULL,NULL);"), REOPEN]),
    dict(tag="return 分支不判空（退回修复前：空值当成不带值的 return）",
         subs=[("if(st->expr){ v=hr_lower(st->expr,hc); if(!v) return NULL; }",
                "if(st->expr){ v=hr_lower(st->expr,hc); if(0) return NULL; }"), REOPEN]),
    dict(tag="块循环把空子树当空语句跳过（退回修复前：静默丢语句）",
         subs=[("if(!n){ CG.CUR_SCOPE=save; return NULL; }",
                "if(0){ CG.CUR_SCOPE=save; return NULL; }"), REOPEN]),
    dict(tag="if 的 else 支降不下去当成没有 else（退回修复前：静默丢一支）",
         subs=[("if(st->els){ el=hir_tree_lower(st->els,hc,depth+1); if(!el) return NULL; }",
                "if(st->els){ el=hir_tree_lower(st->els,hc,depth+1); if(0) return NULL; }"), REOPEN]),
    dict(tag="结构校验关掉且赋值分支不判空（空值存储节点进发射器）",
         subs=[LOWER_MUT[0], ("if(hr_tree_struct_bad(tree)){", "if(0){"), REOPEN]),
]
# 准入判据三处修复各回退一处 → C 段必红（lowering 的回退兜底让 A 段仍绿，正是要防的假绿）。
ADMIT_MUT = [
    dict(tag="hir_call_fast_ok 退回提前 return（局部数组实参后不再检查）", subs=[(CALL_FAST, CALL_FAST_OLD)]),
    dict(tag="hir_decl_stmt_ok 退回提前 return（聚合体声明符后不再检查）",
         subs=[("            if(ini->k==N_CALL){ if(!hir_call_fast_ok(ini)) return 0; }",
                "            if(ini->k==N_CALL) return hir_call_fast_ok(ini);")]),
    dict(tag="hir_agg_copy_rhs_ok 退回不核实参",
         subs=[("&&type_compatible(dstty,rt)&&hir_call_fast_ok(rhs);", "&&type_compatible(dstty,rt);")]),
    dict(tag="hir_call_fast_ok 提前 return + hr_lower 两道判空同时回退（降不下去的形态落到二元分支上）",
         subs=[(CALL_FAST, CALL_FAST_OLD),
               ("    if(!n) return NULL;\n    if(n->k==N_STR){", "    if(0) return NULL;\n    if(n->k==N_STR){"),
               ("    if(n->k!=N_BIN||!n->s) return NULL;", "    if(0) return NULL;")]),
]


def red_all(d, emit):
    red_with_mutations(d, emit, run_all, MUTATIONS, "A", sub="red_lower")
    red_with_mutations(d, emit, run_all, ADMIT_MUT, "C", sub="red_admit")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "HIR lowering 失败回退 + 准入一致回归锁", run_all, red_all))
