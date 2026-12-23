#!/usr/bin/env python3
"""W2.2-S22 COMPLIT 复合字面量三列红锁（2026-12-23，S22-2）。

口径（S22-0/1 已确认）：9 个目标函数卡 N_COMPOUND / N_ADDR（C99/C11 6.5.2.5 合法形态）；
0 新 HIR 节点、不改 cc/hir.h/cc/hir.c（复用既有 H_FRAME/H_S_STORE sub=2..5 + 2 个私有编码：
私有值包装 H_BIN sub=-9 与直接 char 数组串声明 H_S_STORE sub=6，均登记
docs/arch/hir-private-conventions.md）。S22 后实测回退 39→30（2378/2408 = 98.75%，含 2 个新
助手函数进入全表）。

目标文件 HIRFN 钉（7 文件 9 函数）：
  tests/corpus/c11_c23/08_compound_literal.c:main
  tests/corpus/c11_c23/27_compound_scalar.c:seven/main
  tests/corpus/c11_c23/28_braces_addr.c:main
  tests/corpus/c11_c23/29_struct_subobj_copy.c:main
  tests/corpus/c11_c23/30_char_array_str_init.c:main
  tests/matrix/aggregate_init.c:sh_compound_literal
  tests/matrix/declarator.c:sh_static_param/sh_qualified_array_param

形态矩阵（宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + f HIRFN=1，10 格）：
  scalar_seven / scalar_conv_braces / scalar_addr / scalar_loop / struct_arg /
  struct_addr_designated / array_static_param / string_struct_array /
  nested_struct_copy / ptr_braces_addr。

改前必红：9 目标 + 10 形态 B 段 HIRFN=0；A 段（宿主/模式 0/IR 退出码 + 两轨字节）全绿。
--red 变异自证：准入/降低收回 B 红；包装丢初始化 / 初始化序列不发 A 红。
用法：python3 tests/hir_complit.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]

TARGET_FNS = {
    "tests/corpus/c11_c23/08_compound_literal.c": ["main"],
    "tests/corpus/c11_c23/27_compound_scalar.c": ["seven", "main"],
    "tests/corpus/c11_c23/28_braces_addr.c": ["main"],
    "tests/corpus/c11_c23/29_struct_subobj_copy.c": ["main"],
    "tests/corpus/c11_c23/30_char_array_str_init.c": ["main"],
    "tests/matrix/aggregate_init.c": ["sh_compound_literal"],
    "tests/matrix/declarator.c": ["sh_static_param", "sh_qualified_array_param"],
}

SHAPES = [
    ("scalar_seven",
     "int f(void){ return (int){7}; }\n", 7),
    ("scalar_conv_braces",
     "int f(void){ return ((char){300} == (char)300) ? 5 : 9; }\n", 5),
    ("scalar_addr",
     "int f(void){ int *p=&(int){7}; *p=8; return *p; }\n", 8),
    ("scalar_loop",
     "int f(void){ int t=0; for(int i=0;i<3;i++) t += (int){i}; return t; }\n", 3),
    ("struct_arg",
     "struct P{int x,y;};\nstatic int sum(struct P p){return p.x+p.y;}\n"
     "int f(void){ struct P p=(struct P){3,4}; return sum((struct P){5,6}) + p.x + p.y; }\n", 18),
    ("struct_addr_designated",
     "struct P{int x; int b[3];};\n"
     "int f(void){ struct P *q=&(struct P){.b={1,2,3}}; return q->b[0]+q->b[1]*2+q->b[2]*3; }\n", 14),
    ("array_static_param",
     "static int take(int a[static 3]){return a[1]+a[2];}\n"
     "int f(void){ return take((int[]){9,0,2}); }\n", 2),
    ("string_struct_array",
     "struct S{char m[4]; int n;};\n"
     "int f(void){ struct S *p=(struct S[1]){ { \"AB\", 7 } }; return p->m[0]+p->m[1]+p->n; }\n", 138),
    ("nested_struct_copy",
     "struct P{int x,y;}; struct Q{struct P p; int z;};\n"
     "int f(void){ struct Q q=(struct Q){(struct P){10,11},12}; return q.p.x+q.p.y+q.z; }\n", 33),
    ("ptr_braces_addr",
     "int f(void){ int g=5; int *p=(int*){&g}; *p=6; return g; }\n", 6),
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
            emit("B %s:%s HIRFN=1（S22 目标）" % (path, fn), st.get(fn) == 1,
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
    dict(tag="退回 S22：hir_compound_ok 拒绝复合字面量",
         subs=[("    if(!n||n->k!=N_COMPOUND||!t||type_is_float_t(t)||type_has_complex(t)||type_is_volatile(t)) return 0;\n",
                "    if(!n||n->k!=N_COMPOUND||!t||type_is_float_t(t)||type_has_complex(t)||type_is_volatile(t)||1) return 0;\n")]),
    dict(tag="退回 S22：hr_lower 对 N_COMPOUND 返回空（整函数回退）",
         subs=[("    if(n->k==N_COMPOUND) return hr_compound_lower(n,hc,0);\n",
                "    if(n->k==N_COMPOUND) return NULL;\n")]),
]
MUT_VALUE = [
    dict(tag="复合字面量包装丢失初始化（sub=-9 → sub=-2）",
         subs=[("    w->sub=-9; w->a=base; w->b=seq; w->ty=ty;\n",
                "    w->sub=-2; w->a=base; w->b=seq; w->ty=ty;\n")]),
    dict(tag="复合字面量初始化序列不发射（H_S_EVAL/emit b skip）",
         subs=[("            CG.INIT_TDN_BASE=d0;\n            if(n->b) hr_emit_expr(n->b);\n",
                "            CG.INIT_TDN_BASE=d0;\n            if(0) hr_emit_expr(n->b);\n")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_complit_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_complit_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S22 复合字面量三列红锁（9 目标）", run_all, red))
