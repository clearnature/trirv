#!/usr/bin/env python3
"""DEF-HIR-DROP-NULLSTMT-01 回归锁（覆盖矩阵 #105，2026-12-20）。

C 前端 IR 路径的语句 lowering（hir_tree_lower / hir_expr_chain_lower）失败时返回空指针，此前有四处
把「空」当成别的东西：赋值分支把空值塞进存储节点（发射器解引用崩溃）、return 分支把空值当成
不带值的 return、块循环把空子树当空语句跳过、if 的 else 支降不下去与「没有 else」不分——
后三种是静默错编：语句被整条丢掉，函数照常发出，裁决器照报走了 IR。触发源是准入判据的漏洞（矩阵 #104：hir_call_fast_ok / hir_decl_stmt_ok 在循环里
提前 return，后续实参 / 声明符漏检），本锁拿它当活红锁。

契约：lowering 失败 ⇔ 返回空；空必须一路回传到函数入口，整函数干净回退模式 0（IR 路径的产物与
模式 0 逐字节相同）；进了发射器的树必须结构完好（发射前结构校验，违规 = 内部错误、不出产物）。

  A  失败必须整函数回退：语句去向（赋值 / 语句位置 / 声明初始化 / return）× 嵌套位置 × 多声明符声明。
     基线：赋值崩（-11）、语句位置 internal error（rc=1）、声明初始化与 return 静默返 0。
  B  对照：可降级的写法照常走 IR（回退不是一刀切）。
--red：四处修复各回退一处必红；结构校验关掉 + 赋值分支不判空 → 空值存储节点进发射器必被抓。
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
           "static char *g3(char *p) { p[0] = 'K'; return p; }\n"
           "static struct P mk(int v) { struct P p; p.x = v; p.y = v + 1; return p; }\n"
           "static struct P *gpp(const char *s) { static struct P s2; s2.x = 7; s2.y = 8; return &s2; }\n"
           "static const char *sv = \"x\";\n")

# (名字, main 之前的额外函数或 None, main 体, 手算期望或 None)。期望 120 = 'x'，56 = 5*10+6，75 = 'K'。
FAILING = [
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
]

CONTROL = [
    ("assign_global_ptr_arg", "char *kind; char kbuf[16]; kind = g(kbuf, sv); return kind[0];", 120),
    ("decl_init_array_only", "char kbuf[16]; char *kind = g3(kbuf); return kind[0];", 75),
    ("call_statement_array_only", "char kbuf[16]; g3(kbuf); return kbuf[0];", 75),
    ("nested_block_int", "int x = 1; { int y = 2; x += y; } return x;", 3),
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
             "见上一条失败明细；崩溃 = 负退出码，internal error = rc=1")
        emit("A %s IR 路径 = 宿主" % tag, exits[1] == host, "IR 路径=%r 宿主=%r" % (exits[1], host))
        emit("A %s 是整函数回退（HIRFN %s 0），不是吞语句" % (tag, fnote), fn.get(fnote) == 0,
             "HIRFN %s=%r" % (fnote, fn.get(fnote)))
        emit("A %s 回退后与模式 0 逐字节相同" % tag, outs[0] is not None and outs[0] == outs[1])
        emit("A %s 回退按函数：同文件的 g 仍走 IR" % tag, fn.get("g") == 1, "HIRFN g=%r" % fn.get("g"))


def section_control(cc, d, emit):
    for tag, body, want in CONTROL:
        host, exits, outs, fn, clean = compile_both(cc, d, tag, source(None, body), emit)
        emit("B %s 手算期望 %d = 宿主" % (tag, want), host == want, "宿主=%r" % host)
        emit("B %s 模式 0 = 宿主" % tag, exits[0] == host, "模式 0=%r" % exits[0])
        emit("B %s IR 路径编译干净" % tag, clean, one_line("", 10))
        emit("B %s IR 路径 = 宿主" % tag, exits[1] == host, "IR 路径=%r" % exits[1])
        emit("B %s 照常走 IR（HIRFN main 1）" % tag, fn.get("main") == 1, "HIRFN main=%r" % fn.get("main"))
        emit("B %s 两轨逐字节相同" % tag, outs[0] is not None and outs[0] == outs[1])


def run_all(cc, d, emit):
    for sub in ("failing", "control"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    section_failing(cc, os.path.join(d, "failing"), emit)
    section_control(cc, os.path.join(d, "control"), emit)


# 三处修复各回退一处必红；结构校验关掉 + 赋值分支不判空 = 空值存储节点进发射器。
MUTATIONS = [
    dict(tag="赋值分支不判空（退回修复前：空值进存储节点）",
         subs=[("if(!val) return NULL;             /* DEF-HIR-DROP-NULLSTMT-01：赋值右值",
                "if(0) return NULL;                /* DEF-HIR-DROP-NULLSTMT-01：赋值右值")]),
    dict(tag="语句位置表达式不判空（退回修复前）",
         subs=[("            if(!v) return NULL;\n            sn=hir_stmt(hc,H_S_EVAL,v,NULL,NULL);",
                "            if(0) return NULL;\n            sn=hir_stmt(hc,H_S_EVAL,v,NULL,NULL);")]),
    dict(tag="return 分支不判空（退回修复前：空值当成不带值的 return）",
         subs=[("if(st->expr){ v=hr_lower(st->expr,hc); if(!v) return NULL; }",
                "if(st->expr){ v=hr_lower(st->expr,hc); if(0) return NULL; }")]),
    dict(tag="块循环把空子树当空语句跳过（退回修复前：静默丢语句）",
         subs=[("if(!n){ CG.CUR_SCOPE=save; return NULL; }",
                "if(0){ CG.CUR_SCOPE=save; return NULL; }")]),
    dict(tag="if 的 else 支降不下去当成没有 else（退回修复前：静默丢一支）",
         subs=[("if(st->els){ el=hir_tree_lower(st->els,hc,depth+1); if(!el) return NULL; }",
                "if(st->els){ el=hir_tree_lower(st->els,hc,depth+1); if(0) return NULL; }")]),
    dict(tag="结构校验关掉且赋值分支不判空（空值存储节点进发射器）",
         subs=[("if(!val) return NULL;             /* DEF-HIR-DROP-NULLSTMT-01：赋值右值",
                "if(0) return NULL;                /* DEF-HIR-DROP-NULLSTMT-01：赋值右值"),
               ("if(hr_tree_struct_bad(tree)){", "if(0){")]),
]

if __name__ == "__main__":
    raise SystemExit(run_suite(
        "HIR lowering 失败回退回归锁", run_all,
        lambda d, emit: red_with_mutations(d, emit, run_all, MUTATIONS, "A")))   # 变异只动失败路径：A 段必红，B 段对照组应保持绿
