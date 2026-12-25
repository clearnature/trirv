#!/usr/bin/env python3
"""W2.2-S24 VARARG 定义三列红锁（2026-12-23，S24-2）。

口径（S24-0/1 将确认）：4 个变参函数定义目标（cx_errorf / printf / ir_emit_line / lo_printf）
走既有 HIR 节点 H_S_VASTART / H_VAARG / H_S_VAEND（0 新 HIR 节点、0 新私有编码、不改
cc/hir.h/cc/hir.c）；此前函数级闸门 hbase 的 `!f->fx->variadic` 拒绝整函数，且变参内建
va_start/va_arg/va_end 无准入/降低/发射路径。预期回退 25→21、IR 2,385/2,406 = 99.13%。

形态矩阵（宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + 目标变参函数 f HIRFN=1，
10 格）：va_sum_loop / va_types / va_ptr_deref / va_reinit / va_str_len / va_call_arg /
va_expr / va_cond_break / va_return_direct / va_ternary。
改前必红：4 个目标函数 HIRFN=0、10 个变参定义 f HIRFN=0（A 段全绿）。
--red 变异自证：函数级变参闸门退回 B 红 + va_start/va_arg 准入退回 B 红 + va_arg 指针步长
/ va_start 固定参数偏移值变异 A 红。
用法：python3 tests/hir_variadic_def.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]
CPPINC = PINC + ["-I", "cpp/c"]

TARGET_FNS = {
    "cc/cc.c": ["cx_errorf"],
    "cc/stdio.c": ["printf"],
    "cpp/c/cpp_ir_emit.c": ["ir_emit_line"],
    "cpp/c/cpp_frontend_core.c": ["lo_printf"],
}
CC_BIG = "cc/cc.c"
FLAGS = {}
for _p in TARGET_FNS:
    FLAGS[_p] = CPPINC if _p.startswith("cpp/c/") else PINC

# 每个形态：整段程序（含 include/main）、宿主手算退出码、被测变参定义函数名。
SHAPES = [
    ("va_sum_loop",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int s = 0, i;\n"
     "    va_start(ap, n);\n"
     "    for (i = 0; i < n; i++) s += va_arg(ap, int);\n"
     "    va_end(ap);\n"
     "    return s;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(3, 1, 2, 3);\n"
     "}\n", 6, "f"),
    ("va_types",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int a;\n"
     "    unsigned u;\n"
     "    char *s;\n"
     "    va_start(ap, n);\n"
     "    a = va_arg(ap, int);\n"
     "    u = va_arg(ap, unsigned);\n"
     "    s = va_arg(ap, char *);\n"
     "    va_end(ap);\n"
     "    return a + (int)u + s[0];\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(3, 1, 2u, \"A\");\n"
     "}\n", 68, "f"),
    ("va_ptr_deref",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int *p;\n"
     "    va_start(ap, n);\n"
     "    p = va_arg(ap, int *);\n"
     "    va_end(ap);\n"
     "    return *p;\n"
     "}\n"
     "int main(void)\n{\n"
     "    int x = 37;\n"
     "    return f(1, &x);\n"
     "}\n", 37, "f"),
    ("va_reinit",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int a, b;\n"
     "    va_start(ap, n);\n"
     "    a = va_arg(ap, int);\n"
     "    va_end(ap);\n"
     "    va_start(ap, n);\n"
     "    b = va_arg(ap, int);\n"
     "    va_end(ap);\n"
     "    return a * 10 + b;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(2, 4, 9);\n"
     "}\n", 44, "f"),
    ("va_str_len",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int i, s = 0;\n"
     "    char *p;\n"
     "    va_start(ap, n);\n"
     "    for (i = 0; i < n; i++) {\n"
     "        p = va_arg(ap, char *);\n"
     "        while (*p) { s++; p++; }\n"
     "    }\n"
     "    va_end(ap);\n"
     "    return s;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(2, \"ab\", \"cdef\");\n"
     "}\n", 6, "f"),
    ("va_call_arg",
     "#include <stdarg.h>\n"
     "int twice(int x) { return x + x; }\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int r;\n"
     "    va_start(ap, n);\n"
     "    r = twice(va_arg(ap, int));\n"
     "    va_end(ap);\n"
     "    return r;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(1, 7);\n"
     "}\n", 14, "f"),
    ("va_expr",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int r;\n"
     "    va_start(ap, n);\n"
     "    r = va_arg(ap, int) * 2 + 1;\n"
     "    va_end(ap);\n"
     "    return r;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(1, 5);\n"
     "}\n", 11, "f"),
    ("va_cond_break",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int i, v, s = 0;\n"
     "    va_start(ap, n);\n"
     "    for (i = 0; i < n; i++) {\n"
     "        v = va_arg(ap, int);\n"
     "        if (v < 0) break;\n"
     "        s += v;\n"
     "    }\n"
     "    va_end(ap);\n"
     "    return s;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(4, 3, -1, 5, 6);\n"
     "}\n", 3, "f"),
    ("va_return_direct",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int r;\n"
     "    va_start(ap, n);\n"
     "    r = va_arg(ap, int);\n"
     "    va_end(ap);\n"
     "    return r;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(1, 77);\n"
     "}\n", 77, "f"),
    ("va_ternary",
     "#include <stdarg.h>\n"
     "int f(int n, ...)\n{\n"
     "    va_list ap;\n"
     "    int r;\n"
     "    va_start(ap, n);\n"
     "    r = (n > 0) ? va_arg(ap, int) : 0;\n"
     "    va_end(ap);\n"
     "    return r;\n"
     "}\n"
     "int main(void)\n{\n"
     "    return f(1, 23);\n"
     "}\n", 23, "f"),
]


def _file_pin(cc, d, path):
    src = rel(os.path.join(ROOT, path))
    flags = FLAGS.get(path, PINC)
    st = None
    blobs = []
    err = ""
    modes = (1,) if path == CC_BIG else (0, 1)
    for mode in modes:
        trv = os.path.join(d, "f_%s_%d.trvo" % (path.replace("/", "_").replace(".", "_"), mode))
        r = gcompile(cc, flags + [src, rel(trv)], mode)
        if r.returncode != 0:
            err = "mode%d 编不过: %s" % (mode, one_line(r.stderr, 260))
            break
        if mode == 1:
            st = stats(r.stderr or "")
        try:
            with open(trv, "rb") as fp:
                blobs.append(fp.read())
        except OSError as ex:
            err = "读产物失败: %s" % ex
            break
    same = (len(blobs) == len(modes) and all(b == blobs[0] for b in blobs)) if not err else False
    return path, st, same, err, modes


def _shape(cc, d, shape):
    tag, src, expect, pin = shape
    stem = os.path.join(d, "s_" + tag)
    csrc = stem + ".c"
    with open(csrc, "w") as fp:
        fp.write(src)
    hs = stem + ".host"
    hr = hcompile([rel(csrc), "-o", hs])
    host = None
    herr = ""
    if hr.returncode == 0:
        host = subprocess.run([hs], capture_output=True).returncode
    else:
        herr = one_line(hr.stderr, 200)
    trvs, exits, st, err = [], [], {}, ""
    for mode in (0, 1):
        trv = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, ["-I", "cpp/c/port", rel(csrc), rel(trv)], mode)
        if r.returncode != 0:
            err = "mode%d 编不过: %s" % (mode, one_line(r.stderr, 240))
            break
        if mode == 1:
            st = stats(r.stderr or "")
        exits.append(vm_exit(trv))
        try:
            with open(trv, "rb") as fp:
                trvs.append(fp.read())
        except OSError as ex:
            err = "读产物失败: %s" % ex
            break
    same = len(trvs) == 2 and trvs[0] == trvs[1]
    return tag, host, herr, exits, st, same, err, expect, pin


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    uniq_files = sorted(TARGET_FNS)
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        file_res = list(ex.map(lambda p: _file_pin(cc, d, p), uniq_files))
        shape_res = list(ex.map(lambda s: _shape(cc, d, s), SHAPES))
    by_file = {p: (st, same, err, modes) for p, st, same, err, modes in file_res}
    for path in uniq_files:
        st, same, err, modes = by_file.get(path, ({}, False, "未编译", ()))
        if path != CC_BIG:
            emit("A %s 两轨 .trvo 逐字节相同" % path, same and not err, err or "两轨字节不同")
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（S24 目标）" % (path, fn), st.get(fn) == 1,
                 "实际 HIRFN=%r%s" % (st.get(fn), (" " + err) if err else ""))
    for tag, host, herr, exits, st, same, err, expect, pin in shape_res:
        ok_a = (not err and host == expect and exits == [expect, expect] and same)
        why = err or herr
        if not why:
            why = "host=%r exits=%r expect=%r bytes=%s" % (
                host, exits, expect, "same" if same else "DIFF")
        emit("A %s 宿主/模式0/IR 三列退出码 = 手算 %d 且两轨逐字节相同" % (tag, expect), ok_a, why)
        emit("B %s 被测变参定义 %s HIRFN=1" % (tag, pin), st.get(pin) == 1,
             "实际 HIRFN=%r%s" % (st.get(pin), (" " + err) if err else ""))


# --red 变异自证：三条准入退回（B 段红）+ 两条发射值变异（A 段红）。
MUT_ADMIT = [
    dict(tag="退回 S24：hbase 重新拒绝变参函数定义",
         subs=[("      int hbase = !hvmt && !(hx && !strcmp(hx,\"0\"))\n"
                "                  && CG.FUNC_RET_ADT\n",
                "      int hbase = !hvmt && !(hx && !strcmp(hx,\"0\")) && !f->fx->variadic\n"
                "                  && CG.FUNC_RET_ADT\n")]),
    dict(tag="退回 S24：hir_expr_stmt_ok 的 va_start/va_end 语句判据失效",
         subs=[("            if(hir_va_state_ok(e->e&&e->e->k==N_VAR?e->e->s:NULL)) continue;\n",
                "            if(0) continue; /* MUT */\n")]),
    dict(tag="退回 S24：hir_vaarg_ok 拒绝所有 va_arg 表达式",
         subs=[("    return ft&&hir_scalar_word(ft)&&!type_is_float_t(ft)&&hir_va_state_ok(name);\n",
                "    return 0; /* MUT */\n")]),
]
MUT_VALUE = [
    dict(tag="H_VAARG 指针步长 9→18（值变异/错位）",
         subs=[("    emit_ldst(\"LW\", c, 0, pa);\n"
                "    load_mem(v, c, 0, n->ty);\n"
                "    emit_ri(\"ADDI\", c, c, 9);\n",
                "    emit_ldst(\"LW\", c, 0, pa);\n"
                "    load_mem(v, c, 0, n->ty);\n"
                "    emit_ri(\"ADDI\", c, c, 18);\n")]),
    dict(tag="H_VAARG 结果恒置 0（值变异）",
         subs=[("    emit_ri(\"ADDI\", CG.TPOOL[d0], v, 0);\n"
                "    CG.TDN=d0+1;\n"
                "    return CG.TPOOL[d0];\n",
                "    emit_ri(\"ADDI\", CG.TPOOL[d0], ZERO, 0);\n"
                "    CG.TDN=d0+1;\n"
                "    return CG.TPOOL[d0];\n")]),
]

def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_variadic_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_variadic_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S24 VARARG 定义三列红锁（4 目标）", run_all, red))
