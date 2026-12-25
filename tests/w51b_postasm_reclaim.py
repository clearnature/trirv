#!/usr/bin/env python3
"""W5.1b-3 postasm 内存治理锁（2026-12-22）：T1/T2/T3 结构与行为回归。

锁对象（docs/arch/w51b-postasm-design.md）：
   T1 预处理器宏状态在 parse 前释放（PP.PMACROS / 宏体 / -I 串）；
   T2 TVO 导入行逐行转成记录后释放 + FBLOCKS 数组在平移后释放；
   T3 记录 slab 按消费逐片归还（rec_view_drop_step 在编码 for 增量里），
      pg_alloc 增量分配（不再 free 已有 PG 块），编码轮出现新弛豫标记即硬错。
行为：生成的 200 函数源（>REC_SLAB 条记录，跨多片 slab）编译并在 VM 退出 == 200；
      -l 导入 .trvo 后主函数经 TVO 导入体运行 == 5（覆盖 TVO_OUT 释放）。
--red：五处内存变异（删 T1 调用 / 删 TVO 行释放 / 删 FBLOCKS 释放 /
       删 slab 步进drop / pg_alloc 恢复 free 旧块）必须被结构检查报出。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CCSRC = os.path.join(ROOT, "cc", "cc.c")
CC_MODS = [os.path.join(ROOT, "cc", "lex", "lex_pp.c"),
           os.path.join(ROOT, "cc", "cg", "trirv_isa.h"),
           os.path.join(ROOT, "cc", "cg", "be_asm.c"),
           os.path.join(ROOT, "cc", "cg", "be_tvo.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj.c"),
           os.path.join(ROOT, "cc", "cg", "be_float.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj_write.c"),
           os.path.join(ROOT, "cc", "driver", "be_runtime.c"),
           os.path.join(ROOT, "cc", "driver", "cc_driver.c"),
           os.path.join(ROOT, "cc", "cg", "be_shared.h"),
           os.path.join(ROOT, "cc", "cg", "be_cg_types.h"),
           os.path.join(ROOT, "cc", "cg", "be_link_types.h"),
           os.path.join(ROOT, "cc", "cg", "be_cg_state.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_record_emit.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_eval.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_hir.c"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.h"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.c"),
           os.path.join(ROOT, "cc", "hir", "hir_gen.c"),
           os.path.join(ROOT, "cc", "opt", "opt_pass.c"),
           os.path.join(ROOT, "cc", "opt", "peephole.c"),
           os.path.join(ROOT, "cc", "fe_c", "fe_c.c")]
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def fn_body(text, name):
    m = re.search(r"(?m)^static\s+[^\n]*?\b%s\s*\([^;]*?\)\s*\{" % re.escape(name), text)
    if not m:
        return ""
    i = text.find("{", m.end() - 1)
    d = 0
    for j in range(i, len(text)):
        if text[j] == "{":
            d += 1
        elif text[j] == "}":
            d -= 1
            if d == 0:
                return text[i:j + 1]
    return ""


def source_problems(text):
    bad = []
    # T1: pp_free_state defined and called before parse_program (after bufs copy/free)
    body = fn_body(text, "pp_free_state")
    if not body:
        bad.append("缺 pp_free_state 定义")
    else:
        if "free(PP.PMACROS)" not in body:
            bad.append("pp_free_state 未释放 PP.PMACROS")
        if "free(PP.PP_INC[i])" not in body:
            bad.append("pp_free_state 未释放 PP_INC")
    p_call = text.find("        pp_free_state();")
    p_parse = text.find("        parse_program();")
    p_bufs = text.find("        { for(int i=0;i<nf;i++) free(bufs[i]); }")
    if p_call < 0:
        bad.append("main 未调用 pp_free_state")
    elif not (0 <= p_bufs < p_call < p_parse):
        bad.append("pp_free_state 不在 bufs 释放后 / parse_program 之前（%d/%d/%d）" % (p_bufs, p_call, p_parse))
    # T2: TVO array freed after emit, LBL_SEQ/FBLOCKS freed before concat
    p_emit = text.find("    for(int i=0;i<LINK.NTVO;i++) out_emit_line(LINK.TVO_OUT[i]);")
    p_tarr = text.find("    free(LINK.TVO_OUT); LINK.TVO_OUT=NULL; LINK.NTVO=0; LINK.CAPTVO=0;")
    p_concat = text.find("    rec_concat_blocks();")
    if min(p_emit, p_tarr, p_concat) < 0 or not (p_emit < p_tarr < p_concat):
        bad.append("TVO_OUT 数组未在 out_emit_line 后、rec_concat_blocks 前释放")
    p_rel = text.find("    relabel_fns_order(SYM.NFN);")
    p_lbl = text.find("    free(CG.LBL_SEQ_FN); free(CG.LBL_SEQ_ATOM);", p_rel if p_rel >= 0 else 0)
    if min(p_rel, p_lbl, p_concat) < 0 or not (p_rel < p_lbl < p_concat):
        bad.append("LBL_SEQ 数组未在 relabel_fns_order 后、rec_concat_blocks 前释放")
    p_pend = text.find("    free(CG.PEND_UNDEF_NAME); free(CG.PEND_UNDEF_FN);")
    if p_pend < 0 or p_pend > p_concat:
        bad.append("PEND_UNDEF 数组未在链接检查后、rec_concat_blocks 前释放")
    p_app = text.find("    rec_block_append_fblocks(SYM.NFN);")
    p_fb = text.find("    free(CG.FBLOCKS); CG.FBLOCKS=NULL; CG.NFBLOCKS=0;", p_app if p_app >= 0 else 0)
    if min(p_app, p_fb, p_concat) < 0 or not (p_app < p_fb < p_concat):
        bad.append("FBLOCKS 未在 rec_block_append_fblocks 后、rec_concat_blocks 前释放")
    # T3: slab drop path
    drop = fn_body(text, "rec_view_drop")
    if not drop or "free(CG.RECF_SLABS[s])" not in drop or "CG.RECF_SLABS[s]=NULL" not in drop:
        bad.append("rec_view_drop 未归还并清空 slab 指针")
    step = fn_body(text, "rec_view_drop_step")
    if not step or "rec_view_drop(*s)" not in step or "++*n==REC_SLAB" not in step:
        bad.append("rec_view_drop_step 未按 REC_SLAB 边界归还")
    if "for(int i=0;i<CG.NREC;i++, rec_view_drop_step(&drop_s,&drop_n))" not in text:
        bad.append("编码循环增量未挂 rec_view_drop_step")
    pa = fn_body(text, "pg_alloc")
    if not pa:
        bad.append("缺 pg_alloc")
    else:
        if "for(c=PG_N;c<need;c++)" not in pa:
            bad.append("pg_alloc 不是从 PG_N 增量分配")
        if "free(PG_BLK[" in pa:
            bad.append("pg_alloc 仍释放旧 PG 块（增量语义丢失）")
        if "calloc((size_t)PG_SLOTS,sizeof(uint32_t))" not in pa:
            bad.append("pg_alloc 未按 PG_SLOTS calloc")
        if "need>PG_MAXC" not in pa:
            bad.append("pg_alloc 缺 PG_MAXC 上限")
    if "if(progcap_have>0) pg_zero();" not in text:
        bad.append("assemble_all 未保留外层重跑清零分支")
    if "if(idx+64>progcap_have){" not in text or "int got=pg_alloc(idx+64);" not in text:
        bad.append("assemble_all 未按需增量 pg_alloc")
    if "编码轮新增弛豫标记" not in text or "不能重读" not in text:
        bad.append("缺失编码轮新增弛豫标记的硬错守卫")
    return bad


def run(cmd, env=None, timeout=120):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def rel(p):
    return os.path.relpath(p, ROOT)


def vm_exit(trv):
    v = run([VM, rel(trv)], timeout=60)
    m = re.search(r"exit=(\d+)", v.stderr)
    return int(m.group(1)) & 0xFF if m else None


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS " + tag)
        else:
            bad += 1
            print("FAIL " + tag + (("  " + str(detail)[-320:]) if detail else ""))

    text = _ccsrc.read_unity(CCSRC)
    sp = source_problems(text)
    check("S W5.1b-3 结构锚：T1/T2/T3 均在位", not sp, "; ".join(sp))

    cc = build_host_cc()
    d = _bootstrap.scratch("w51b_postasm_reclaim")
    os.makedirs(d, exist_ok=True)

    # 行为 1：>REC_SLAB 记录（200 函数）跨片分析，输出正确
    parts = []
    for i in range(200):
        parts.append("int f%d(void){ int a=%d; int b=2; a=a+b; if(a>0){ a=a-1; } return 1; }" % (i, i))
    parts.append("int main(void){ int s=0; " + " ".join("s=s+f%d();" % i for i in range(200)) + " return s; }")
    src = "\n".join(parts) + "\n"
    sp = os.path.join(d, "many.c")
    with open(sp, "w") as fp:
        fp.write(src)
    trv = os.path.join(d, "many.trv")
    r = run([cc, rel(sp), rel(trv), "-I", "cpp/c/port"])
    check("B 多 slab 记录源（200 函数）编译 rc=0", r.returncode == 0 and os.path.exists(trv),
          "rc=%r %s" % (r.returncode, (r.stderr or "")[-180:]))
    if os.path.exists(trv):
        check("B 多 slab 记录源 VM exit == 200", vm_exit(trv) == 200, "exit=%r" % (vm_exit(trv),))

    # 行为 2：TVO 导入行在转记录后释放不影响 -l 链接
    libc = os.path.join(d, "libadd.c")
    libtrvo = os.path.join(d, "libadd.trvo")
    with open(libc, "w") as fp:
        fp.write("int lib_add(int a,int b){ return a+b; }\n")
    r = run([cc, rel(libc), rel(libtrvo), "-I", "cpp/c/port"])
    check("B 运行库单元 .trvo 编译 rc=0", r.returncode == 0 and os.path.exists(libtrvo),
          "rc=%r %s" % (r.returncode, (r.stderr or "")[-180:]))
    mc = os.path.join(d, "use.c")
    mt = os.path.join(d, "use.trv")
    with open(mc, "w") as fp:
        fp.write("int lib_add(int a,int b);\nint main(void){ return lib_add(2,3); }\n")
    if os.path.exists(libtrvo):
        r = run([cc, rel(mc), rel(mt), "-I", "cpp/c/port", "-l", rel(libtrvo)])
        check("B -l TVO 导入工程编译 rc=0", r.returncode == 0 and os.path.exists(mt),
              "rc=%r %s" % (r.returncode, (r.stderr or "")[-180:]))
        if os.path.exists(mt):
            check("B -l TVO 导入工程 VM exit == 5", vm_exit(mt) == 5, "exit=%r" % (vm_exit(mt),))

    # --red：五处变异必须被 source_problems 报出（不落盘改源码）
    if "--red" in sys.argv:
        m1 = text.replace("        pp_free_state();               /* W5.1b-3 T1：parse 前释放宏状态 */\n", "", 1)
        check("R 删 T1 pp_free_state 调用必报", any("pp_free_state" in x for x in source_problems(m1)))
        m2 = text.replace("    free(LINK.TVO_OUT); LINK.TVO_OUT=NULL; LINK.NTVO=0; LINK.CAPTVO=0;\n", "", 1)
        check("R 删 T2 TVO 数组释放必报", any("TVO_OUT" in x for x in source_problems(m2)))
        m2b = text.replace("    free(CG.LBL_SEQ_FN); free(CG.LBL_SEQ_ATOM); CG.LBL_SEQ_FN=NULL; CG.LBL_SEQ_ATOM=NULL; CG.NLBL_SEQ=0; CG.CAPLBL_SEQ=0;\n", "", 1)
        check("R 删 T2 LBL_SEQ 释放必报", any("LBL_SEQ" in x for x in source_problems(m2b)))
        m3 = text.replace("    free(CG.FBLOCKS); CG.FBLOCKS=NULL; CG.NFBLOCKS=0;   /* W5.1b-3 T2：已平移完，数组不再读 */\n", "", 1)
        check("R 删 T2 FBLOCKS 释放必报", any("FBLOCKS" in x for x in source_problems(m3)))
        m4 = text.replace("for(int i=0;i<CG.NREC;i++, rec_view_drop_step(&drop_s,&drop_n)){",
                          "for(int i=0;i<CG.NREC;i++){", 1)
        check("R 删 T3 slab 步进 drop 必报", any("rec_view_drop_step" in x for x in source_problems(m4)))
        m5 = text.replace("    return PG_N*PG_SLOTS;\n}\nstatic void pg_zero",
                          "    free(PG_BLK[0]);\n    return PG_N*PG_SLOTS;\n}\nstatic void pg_zero", 1)
        check("R 恢复 pg_alloc free 旧块必报", any("pg_alloc" in x for x in source_problems(m5)))

    print("W5.1B_POSTASM_RECLAIM_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
