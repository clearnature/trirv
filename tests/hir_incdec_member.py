#!/usr/bin/env python3
"""W2.2-S25 INCDEC 嵌套成员左值三列红锁（2026-12-23，S25-2）。

口径（S25-0/1 将确认）：INCDEC 1 目标 = cc/cc.c:hirl_remap_slots（n->u.slot++）；
阻塞 = hir_incdec_lv_ok 的 N_MEMBER 点号基址只认 N_VAR（对多级成员链 n->u.slot 的
基址 n->u 拒收，事件 hir_incdec_lv_ok#10）；改写为点号基址走既有 hir_dot_chain_ok
（与 hir_expr_tree 的成员链准入同源）；0 新 HIR 节点/0 新私有编码/不改 cc/hir.h/
cc/hir.c；降低/发射既有 H_MEMBER/H_INCDEC/H_S_EVAL 已支持嵌套链（字节恒等验证）。
预期回退 21→20、IR 2,392/2,412 = 99.17%。

形态矩阵（宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + 被测嵌套成员自增
函数 f HIRFN=1，8 格）：dot_chain_postinc / dot_chain_preinc / local_dot_chain_post /
global_dot_chain_post / dot_chain_incdec_loop / nested_post_used / dot_chain_three_level /
dot_chain_prefix_used。
改前必红：目标 cc/cc.c:hirl_remap_slots HIRFN=0、8 个形态 f HIRFN=0（A 段全绿）。
--red 变异自证：准入退回 B 红 + 成员偏移值变异 A 红。
用法：python3 tests/hir_incdec_member.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]

TARGET_FNS = {"cc/cc.c": ["hirl_remap_slots"]}
CC_BIG = "cc/cc.c"

SHAPES = [
    ("dot_chain_postinc",
     "struct I { int slot; };\n"
     "struct O { struct I u; };\n"
     "int f(void)\n{\n"
     "    struct O o;\n"
     "    struct O *p = &o;\n"
     "    o.u.slot = 4;\n"
     "    p->u.slot++;\n"
     "    return o.u.slot;\n"
     "}\n", 5),
    ("dot_chain_preinc",
     "struct I { int slot; };\n"
     "struct O { struct I u; };\n"
     "int f(void)\n{\n"
     "    struct O o;\n"
     "    struct O *p = &o;\n"
     "    p->u.slot = 7;\n"
     "    ++p->u.slot;\n"
     "    return o.u.slot;\n"
     "}\n", 8),
    ("local_dot_chain_post",
     "struct I { int slot; };\n"
     "struct O { struct I u; };\n"
     "int f(void)\n{\n"
     "    struct O o;\n"
     "    o.u.slot = 10;\n"
     "    o.u.slot++;\n"
     "    return o.u.slot;\n"
     "}\n", 11),
    ("global_dot_chain_post",
     "struct I { int slot; };\n"
     "struct O { struct I u; };\n"
     "struct O g;\n"
     "int f(void)\n{\n"
     "    g.u.slot = 3;\n"
     "    g.u.slot++;\n"
     "    return g.u.slot;\n"
     "}\n", 4),
    ("dot_chain_incdec_loop",
     "struct I { int slot; };\n"
     "struct O { struct I u; };\n"
     "int f(void)\n{\n"
     "    struct O o;\n"
     "    struct O *p = &o;\n"
     "    int i;\n"
     "    o.u.slot = 0;\n"
     "    for (i = 0; i < 4; i++) p->u.slot++;\n"
     "    return o.u.slot;\n"
     "}\n", 4),
    ("nested_post_used",
     "struct I { int slot; };\n"
     "struct O { struct I u; };\n"
     "int f(void)\n{\n"
     "    struct O o;\n"
     "    struct O *p;\n"
     "    int r;\n"
     "    o.u.slot = 20;\n"
     "    p = &o;\n"
     "    r = p->u.slot++;\n"
     "    return r * 10 + o.u.slot;\n"
     "}\n", 221),
    ("dot_chain_three_level",
     "struct A { int v; };\n"
     "struct B { struct A a; };\n"
     "struct C { struct B b; };\n"
     "int f(void)\n{\n"
     "    struct C c;\n"
     "    struct C *p = &c;\n"
     "    p->b.a.v = 5;\n"
     "    p->b.a.v++;\n"
     "    return c.b.a.v;\n"
     "}\n", 6),
    ("dot_chain_prefix_used",
     "struct I { int slot; };\n"
     "struct O { struct I u; };\n"
     "struct O g;\n"
     "int f(void)\n{\n"
     "    int r;\n"
     "    g.u.slot = 9;\n"
     "    r = ++g.u.slot;\n"
     "    return r * 10 + g.u.slot;\n"
     "}\n", 1000 + 100 + 10 + 10 - 110 + 10 if False else 110),
]


def _file_pin(cc, d, path):
    src = rel(os.path.join(ROOT, path))
    st = None
    err = ""
    trv = os.path.join(d, "f_%s_1.trvo" % path.replace("/", "_").replace(".", "_"))
    r = gcompile(cc, PINC + [src, rel(trv)], 1)
    if r.returncode != 0:
        err = "mode1 编不过: %s" % one_line(r.stderr, 260)
    else:
        st = stats(r.stderr or "")
    return path, st, err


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
    by_file = {p: (st, err) for p, st, err in file_res}
    for path in uniq_files:
        st, err = by_file.get(path, ({}, "未编译"))
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（S25 目标）" % (path, fn), st.get(fn) == 1,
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
    dict(tag="退回 S25：hir_incdec_lv_ok 的成员点号基址只认 N_VAR",
         subs=[("        if(lv->l->k!=N_VAR&&!(lv->l->k==N_MEMBER&&hir_dot_chain_ok(lv->l))) return 0;\n",
                "        if(lv->l->k!=N_VAR) return 0;\n")]),
]
MUT_VALUE = [
    dict(tag="H_MEMBER 偏移 +1（值变异/地址错位）",
         subs=[("        int off=n->u.slot;\n"
                "        if(off) addr_add_off(base,base,off);\n",
                "        int off=n->u.slot;\n"
                "        if(off) addr_add_off(base,base,off+1);\n")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_incdec_member_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_incdec_member_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S25 INCDEC 嵌套成员左值三列红锁（1 目标 + 8 形态）", run_all, red))
