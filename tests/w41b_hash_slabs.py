#!/usr/bin/env python3
"""W4.1b 细块视图结构锁（2026-12-23，用户裁决：Phase2/3 不删 legacy 转 W4.1b）。

锁什么（只读源码 + 静态结构，不跑 VM）：
  1. `ATOM_BLK_SLOTS` / `LBLSEQ_BLK_SLOTS` == 729（3^6）各定义一次；
  2. atom 哈希/名字表与标签序表都走固定块表（helper 与块下标在位：`atom_h_get`/`atom_h_put`、
     `atom_ref_get`/`atom_ref_put`/`atom_name_add`/`atom_name_of`、`atom_hash_clear`、`atom_table_free`、`atom_name_grow`、`lblseq_grow`）；
  3. 清理点：`cg_out_release` 用 `atom_table_free()`；`assemble_all` 定点后 `atom_hash_clear()`；
     main 保留 `free(CG.LBL_SEQ_FN); free(CG.LBL_SEQ_ATOM);` 释放行且其前逐块释放；
  4. `newlbl` 在已 intern 时复用 atom 名指针（不再 `strdup` 双份）。
--red 六条变异：删常量 / 删 helper 索引 / 退 newlbl strdup / 删 atom 清理 / 删标签序释放行 /
  删标签序惰性扩块，每条先验「变异生效」再验「被结构锁报出」。
用法：python3 tests/w41b_hash_slabs.py [--red]
"""
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
CC = os.path.join(ROOT, "cc", "cc.c")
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
LBL_LINE = ("    free(CG.LBL_SEQ_FN); free(CG.LBL_SEQ_ATOM); CG.LBL_SEQ_FN=NULL; "
            "CG.LBL_SEQ_ATOM=NULL; CG.NLBL_SEQ=0; CG.CAPLBL_SEQ=0;\n")
ASSEMBLE_CLEAR = ("    /* 编码轮不再 atom_intern（标签名已建表、文本行只读 atom_name）；归还 atom 哈希槽表。 */\n"
                  "    atom_hash_clear();\n")


def problems(text):
    bad = []
    for nm in ("ATOM_BLK_SLOTS", "LBLSEQ_BLK_SLOTS"):
        if re.findall(r"^#define\s+%s\s+(\d+)\s*$" % nm, text, re.M) != ["729"]:
            bad.append("#define %s 729 不在位/不唯一" % nm)
    for fn in ("atom_h_get", "atom_h_put", "atom_ref_get", "atom_ref_put", "atom_name_add",
               "atom_name_of", "atom_hash_clear", "atom_table_free", "atom_name_grow", "lblseq_grow"):
        if len(re.findall(r"^static\s+[^\n]*\b%s\s*\([^\n;]*\{" % fn, text, re.M)) != 1:
            bad.append("helper %s 不在位/不唯一" % fn)
    for pat, why in (
        ("CG.ATOM_H[k/ATOM_BLK_SLOTS][k%ATOM_BLK_SLOTS]", "atom 哈希块下标"),
        ("CG.ATOM_NAME[id/ATOM_BLK_SLOTS]+(id%ATOM_BLK_SLOTS)*3", "atom 名块下标"),
        ("CG.LBL_SEQ_FN[CG.NLBL_SEQ/LBLSEQ_BLK_SLOTS][CG.NLBL_SEQ%LBLSEQ_BLK_SLOTS]", "标签序函数块下标"),
        ("if(CG.NLBL_SEQ>=CG.CAPLBL_SEQ) lblseq_grow();", "标签序惰性扩块"),
        ("return (char*)atom_name(id);", "newlbl 复用 atom 名"),
        ("    atom_table_free();\n", "cg_out_release atom 清理"),
        ("    for(int b=0;b*LBLSEQ_BLK_SLOTS<CG.CAPLBL_SEQ;b++){ free(CG.LBL_SEQ_FN[b]); free(CG.LBL_SEQ_ATOM[b]); }\n",
         "main 标签序逐块释放"),
    ):
        if pat not in text:
            bad.append(why + " 不在位")
    if ASSEMBLE_CLEAR not in text:
        bad.append("assemble_all 定点后 atom_hash_clear 不在位")
    if LBL_LINE not in text:
        bad.append("main 标签序释放行不在位")
    # W4.1b Day1：atom_hash_clear() 的拼接期语义断言（默认汇编期首次 atom_intern 按 NATOM 重建）
    if "if(!CG.ATOM_CAP) atom_rehash(CG.NATOM?CG.NATOM*4/3+1:6561);" not in text:
        bad.append("atom_intern 清空后未按当前 NATOM 重建（退回固定 6561）")
    if "    atom_hash_clear();\n    rec_concat_blocks();" not in text:
        bad.append("atom_hash_clear 不在 rec_concat_blocks 紧前（拼接峰前释放时序破坏）")
    a=text.find("static void rec_concat_blocks(")
    b=text.find("static void rec_finalize(", a)
    seg=text[a:b] if a>=0 and b>a else ""
    if "atom_intern" in seg or "atom_lookup" in seg or "atom_h_get" in seg:
        bad.append("rec_concat_blocks 拼接期出现 atom 哈希查找（时序假设破坏）")
    return bad


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    text = open(CC, encoding="utf-8").read() + "\n" + "\n".join(open(x, encoding="utf-8").read() for x in CC_MODS if os.path.isfile(x))
    bad = problems(text)
    ok, fail = 0, 0
    if bad:
        fail += 1
        print("FAIL W4.1b 结构锁：" + "; ".join(bad))
    else:
        ok += 1
        print("PASS W4.1b 结构锁：atom 哈希/名字表与标签序表细块视图在位（729 槽块）")
    if "--red" in argv:
        muts = [
            ("删 ATOM_BLK_SLOTS", text.replace("#define ATOM_BLK_SLOTS    729\n", "", 1)),
            ("删 atom 块下标", text.replace("CG.ATOM_H[k/ATOM_BLK_SLOTS][k%ATOM_BLK_SLOTS]", "CG.ATOM_H[k]")),
            ("newlbl 退回 strdup", text.replace("        (void)tag; return (char*)atom_name(id);\n",
                                               "        (void)tag; return strdup(b);\n", 1)),
            ("删 atom_table_free 调用", text.replace("    atom_table_free();\n", "", 1)),
            ("删 main LBL_SEQ 释放行", text.replace(LBL_LINE, "", 1)),
            ("删 lblseq_grow 调用", text.replace("if(CG.NLBL_SEQ>=CG.CAPLBL_SEQ) lblseq_grow();",
                                                  "/* MUT */", 1)),
            ("atom 重建退回固定 6561", text.replace("if(!CG.ATOM_CAP) atom_rehash(CG.NATOM?CG.NATOM*4/3+1:6561);",
                                                  "if(!CG.ATOM_CAP) atom_rehash(6561);", 1)),
            ("拼接期插入 atom 查找", text.replace("static void rec_concat_blocks(void){\n",
                                                  "static void rec_concat_blocks(void){\n    (void)atom_intern(\"x\");\n", 1)),
            ("atom clear 挪到拼接后", text.replace("    atom_hash_clear();\n    rec_concat_blocks();",
                                                  "    rec_concat_blocks();\n    atom_hash_clear();", 1)),
        ]
        for tag, mut in muts:
            caught = (mut != text) and bool(problems(mut))
            if caught:
                ok += 1
                print("PASS R %s → 结构锁必报" % tag)
            else:
                fail += 1
                print("FAIL R %s：变异未生效或结构锁未报" % tag)
    print("W4.1B_HASH_SLABS_LOCK %d PASS / %d FAIL" % (ok, fail))
    return 0 if fail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
