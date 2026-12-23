#!/usr/bin/env python3
"""W2.2-S23 VOLATILE 三列红锁（2026-12-23，S23-2）。

口径（S23-0/1 已确认）：5 个目标全在 tests/matrix/type_qualifier.c（volatile 标量/结构体/
形参/指针读），C11 6.7.3/6.2.4 合法形态，无设计性回退；0 新 HIR 节点、0 新私有 sub、不改
cc/hir.h/cc/hir.c/发射器（H_LOAD 既有字段，collect_decls 已令 volatile 落栈）。仅三处准入
判据放开 volatile（decl no-init / decl with-init / 局部赋值），预期回退 30→25、IR
2,381/2,406 = 98.96%。改前必红：5 目标 HIRFN=0、9 形态 f HIRFN=0（A 段全绿）。

形态矩阵（宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + f HIRFN=1，9 格）：
  volatile_scalar_rw / volatile_struct_rw / volatile_local_inc / const_volatile_ptr_read /
  volatile_agg_read / volatile_multi_init / volatile_local_compound / volatile_struct_neg /
  volatile_ptr_pointee_write。
--red 变异自证：三处准入退回 B 红 + 落栈局部装载清零值变异 A 红。
用法：python3 tests/hir_volatile.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]

TARGET_FNS = {
    "tests/matrix/type_qualifier.c": [
        "sh_volatile_local", "sh_volatile_struct", "addv",
        "sh_const_volatile_ptr", "sh_volatile_agg_read",
    ],
}

SHAPES = [
    ("volatile_scalar_rw",
     "int f(void){ volatile int v=3; v=v+4; return v; }\n", 7),
    ("volatile_struct_rw",
     "struct S{int a; int b[3];};\n"
     "int f(void){ volatile struct S s; s.a=1; s.b[0]=2; return s.a*10+s.b[0]; }\n", 12),
    ("volatile_local_inc",
     "int f(void){ volatile int a=5; a=a+2; return a; }\n", 7),
    ("const_volatile_ptr_read",
     "int f(void){ volatile int x=1; const volatile int *p=&x; x=*p+6; return x; }\n", 7),
    ("volatile_agg_read",
     "struct S{int a; int b[3];};\n"
     "static int first(volatile struct S *q){ return q->a; }\n"
     "int f(void){ volatile struct S s; s.a=8; s.b[0]=1; return first(&s)+s.b[0]; }\n", 9),
    ("volatile_multi_init",
     "int f(void){ volatile int a=2,b=3; a=a+b; return a*2; }\n", 10),
    ("volatile_local_compound",
     "int f(void){ volatile int a=4; a+=3; return a; }\n", 7),
    ("volatile_struct_neg",
     "struct S{int a; int b[3];};\n"
     "int f(void){ volatile struct S s; s.a=-3; s.b[0]=5; return s.a+s.b[0]; }\n", 2),
    ("volatile_ptr_pointee_write",
     "int f(void){ volatile int x=0; volatile int *p=&x; *p=9; return x; }\n", 9),
]


def _file_pin(cc, d, path):
    src = rel(os.path.join(ROOT, path))
    st = None
    blobs = []
    err = ""
    for mode in (0, 1):
        trv = os.path.join(d, "f_%s_%d.trvo" % (path.replace("/", "_").replace(".", "_"), mode))
        r = gcompile(cc, PINC + [src, rel(trv)], mode)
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
    same = (len(blobs) == 2 and blobs[0] == blobs[1]) if not err else False
    return path, st, same, err


def _shape(cc, d, shape):
    tag, src, expect = shape
    stem = os.path.join(d, "s_" + tag)
    csrc = stem + ".c"
    with open(csrc, "w") as fp:
        fp.write(src + "int main(void)\n{\n    return f();\n}\n")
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
        r = gcompile(cc, [rel(csrc), rel(trv)], mode)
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
    return tag, host, herr, exits, st, same, err, expect


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    uniq_files = sorted(TARGET_FNS)
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        file_res = list(ex.map(lambda p: _file_pin(cc, d, p), uniq_files))
        shape_res = list(ex.map(lambda s: _shape(cc, d, s), SHAPES))
    by_file = {p: (st, same, err) for p, st, same, err in file_res}
    for path in uniq_files:
        st, same, err = by_file.get(path, ({}, False, "未编译"))
        emit("A %s 两轨 .trvo 逐字节相同" % path, same and not err, err or "两轨字节不同")
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（S23 目标）" % (path, fn), st.get(fn) == 1,
                 "实际 HIRFN=%r%s" % (st.get(fn), (" " + err) if err else ""))
    for tag, host, herr, exits, st, same, err, expect in shape_res:
        ok_a = (not err and host == expect and exits == [expect, expect] and same)
        why = err or herr
        if not why:
            why = "host=%r exits=%r expect=%r bytes=%s" % (
                host, exits, expect, "same" if same else "DIFF")
        emit("A %s 宿主/模式0/IR 三列退出码 = 手算 %d 且两轨逐字节相同" % (tag, expect), ok_a, why)
        emit("B %s 被测函数 f HIRFN=1" % tag, st.get("f") == 1,
             "实际 HIRFN=%r%s" % (st.get("f"), (" " + err) if err else ""))


MUT_ADMIT = [
    dict(tag="退回 S23：hir_decl_stmt_ok 拒绝 volatile 无初值声明",
         subs=[("            if(type_is_volatile(v->adt)&&type_kind(v->adt)==TY_ARRAY) return 0;\n",
                "            if(type_is_volatile(v->adt)) return 0;\n")]),
    dict(tag="退回 S23：hir_decl_stmt_ok 拒绝 volatile 带初值标量声明",
         subs=[("        if(type_is_volatile(v->adt)&&!hir_scalar_word(v->adt)) return 0;\n",
                "        if(type_is_volatile(v->adt)) return 0;\n")]),
    dict(tag="退回 S23：hir_assign_stmt_ok 拒绝 volatile 局部/形参赋值",
         subs=[("    if(!hir_scalar_word(v->adt)) return 0;\n"
                "    if(hir_expr_mentions(as->r,as->l->s)&&!hir_self_update_ok(as->r,as->l->s)){\n",
                "    if(!hir_scalar_word(v->adt)||type_is_volatile(v->adt)) return 0;\n"
                "    if(hir_expr_mentions(as->r,as->l->s)&&!hir_self_update_ok(as->r,as->l->s)){\n")]),
]
MUT_VALUE = [
    dict(tag="落栈局部装载清零（H_LOCAL 值变异，A 红灯/错值）",
         subs=[("            int d=tacq(); load_off(d,8,v->off,v->adt); return d;\n",
                "            int d=tacq(); load_off(d,8,v->off,v->adt); emit_ri(\"ADDI\",d,ZERO,0); return d;\n")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_volatile_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_volatile_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S23 VOLATILE 三列红锁（5 目标）", run_all, red))
