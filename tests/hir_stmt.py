#!/usr/bin/env python3
"""W2.2-S21 STMT goto/具名标签三列红锁（2026-12-23，S21-2）。

口径（S21-0/1 已确认）：9 个目标函数全部落 hir_tree_ok#13（最终 return 0），
C11 goto/具名标签合法，复用既有 H_S_GOTO / H_S_TAG，0 新节点/0 新 sub/不改 cc/hir.c。
S21 后预期回退 48→39（2367/2406 = 98.38%）。

目标文件 HIRFN 钉（9 个，7 个唯一源码函数）：
  · tests/corpus/type_whitebox.c:parse_suffixes（cc/type.c 被包含）
  · cc/type.c:parse_suffixes（独立 TU）
  · tests/matrix/asm_layout.c:rl_fc
  · cc/cc.c: parse_suffixes / pp_process / parse_decl / parse_decl_simple_adt /
    struct_def_semi / parse_program
  （cc/cc.c 单编约 35s，只测 mode1 的 HIRFN 钉；其余文件两轨 .trvo 逐字节并钉目标。）

形态矩阵（宿主 clang / 模式 0 / IR 三列退出码 + 两轨 .trv 逐字节 + f HIRFN=1，8 格）：
  goto_forward / goto_loop / label_nested / goto_block / goto_two_sources /
  label_at_end / goto_inside_if / goto_switch。

改前必红：9 个目标函数 HIRFN=0、8 个形态 f HIRFN=0；A 段（宿主/模式0/IR 退出码 + 两轨字节）仍应全绿。
--red 变异自证：准入收回 / 降低返回空（B 红）；跳转漏发 / 跳转重复发（A 红/字节差）。
用法：python3 tests/hir_stmt.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

ROOT = _bootstrap._R
PINC = ["-I", "cpp/c/port", "-I", "cc"]

TARGET_FNS = {
    "tests/corpus/type_whitebox.c": ["parse_suffixes"],
    "cc/type.c": ["parse_suffixes"],
    "tests/matrix/asm_layout.c": ["rl_fc"],
    "cc/cc.c": ["parse_suffixes", "pp_process", "parse_decl", "parse_decl_simple_adt",
                "struct_def_semi", "parse_program"],
}
CC_BIG = "cc/cc.c"

SHAPES = [
    ("goto_forward",
     "int f(void){ int x=1; goto skip; x=2; skip: return x+3; }\n", 4),
    ("goto_loop",
     "int f(void){ int i=0,s=0; again: if(i>=5) goto out; s=s+i; i=i+1; goto again; out: return s; }\n", 10),
    ("label_nested",
     "int f(void){ int i=0,s=0; for(i=0;i<5;i++){ if(i==3) goto done; s=s+i; } done: return s; }\n", 3),
    ("goto_block",
     "int f(void){ int x=1; { if(x) goto out; x=5; } out: return x+9; }\n", 10),
    ("goto_two_sources",
     "static int g;\nint f(void){ int r=0; if(g) goto L; r=1; goto M; L: r=2; M: return r+3; }\n", 4),
    ("label_at_end",
     "int f(void){ int x=1; goto done; done: return x+4; }\n", 5),
    ("goto_inside_if",
     "int f(void){ int x=10; if(x>5) goto big; return 1; big: return x; }\n", 10),
    ("goto_switch",
     "int f(void){ int x=2,s=0; switch(x){ case 2: goto out; default: s=9; out: s=s+4; } return s; }\n", 4),
]


def _file_pin(cc, d, path):
    src = rel(os.path.join(ROOT, path))
    st = None
    blobs = []
    modes = (1,) if path == CC_BIG else (0, 1)
    err = ""
    for mode in modes:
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
    same = (len(blobs) == len(modes) and all(b == blobs[0] for b in blobs)) if not err else False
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
        if path != CC_BIG:
            emit("A %s 两轨 .trvo 逐字节相同" % path, same and not err, err or "两轨字节不同")
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（S21 目标）" % (path, fn), st.get(fn) == 1,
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
    dict(tag="退回 S21：hir_tree_ok 拒绝 N_LABEL/N_GOTO",
         subs=[("    if(st->k==N_BREAK||st->k==N_CONT||st->k==N_LABEL||st->k==N_GOTO) return 1;\n",
                "    if(st->k==N_BREAK||st->k==N_CONT) return 1;\n")]),
    dict(tag="退回 S21：hir_tree_lower 对 N_GOTO 返回空（整函数回退）",
         subs=[("    if(st->k==N_GOTO){\n"
                "        HirNode *g=hir_stmt(hc,H_S_GOTO,NULL,NULL,NULL);\n"
                "        if(g) g->u.sym=arena_strdup(&hc->pool,st->s);\n"
                "        return g;\n"
                "    }\n",
                "    if(st->k==N_GOTO) return NULL;\n")]),
]
MUT_VALUE = [
    dict(tag="跳转漏发（H_S_GOTO 不发 JAL，仅登记）",
         subs=[("        emit_jal(ZERO,n->u.sym); ngtlbl(CG.GOTOG,n->u.sym);\n",
                "        ngtlbl(CG.GOTOG,n->u.sym);\n")]),
    dict(tag="跳转重复发（H_S_GOTO 发两次 JAL，字节差）",
         subs=[("        emit_jal(ZERO,n->u.sym); ngtlbl(CG.GOTOG,n->u.sym);\n",
                "        emit_jal(ZERO,n->u.sym); emit_jal(ZERO,n->u.sym); ngtlbl(CG.GOTOG,n->u.sym);\n")]),
]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_stmt_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_stmt_val")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S21 goto/具名标签三列红锁（9 目标）", run_all, red))
