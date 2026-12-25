#!/usr/bin/env python3
"""W4.1c-2/3 锁：atom 名块池 + 3-tryte base-243 索引（名字存储从 strdup 指针表改为池+索引）。

锁什么（静态结构，不跑 VM）：
  1. `ATOM_TXT_BLK` 块池常量与 `ATOM_REF_MAX` = 243^3-1 上限常量各恰一次；
  2. 3-tryte 索引 encode/decode helper（`atom_ref_get`/`atom_ref_put`/`atom_name_of`）在位：
     `ATOM_NAME` 改为 `unsigned char **`，每项 3 个 char（base-243），不是 9-tryte 指针；
  3. 块池分配/回收：`atom_name_add` 按 8192 字符块 malloc、`atom_table_free` 逐块释放
     `ATOM_TXT[b]` 并清计数；`atom_intern` 不再 `strdup(s)`；
  4. 索引上限检查在位（offset > ATOM_REF_MAX 硬报错，不静默截断）。
--red 四变异：退回 9-tryte 指针表 / atom_intern 退回 strdup / 删池释放 / 索引基数退回 256，
每条先验变异生效再验结构锁必报。
用法：python3 tests/w41c_atom_names.py [--red]
"""
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
CC = os.path.join(ROOT, "cc", "cc.c")
CC_EXTRA = [os.path.join(ROOT, "cc", "cg", "be_cg_types.h"),
            os.path.join(ROOT, "cc", "cg", "be_cg_state.c"),
            os.path.join(ROOT, "cc", "cg", "be_cg_record_emit.c"),
            os.path.join(ROOT, "cc", "cg", "be_cg_eval.c"),
            os.path.join(ROOT, "cc", "cg", "be_cg_hir.c"),
            os.path.join(ROOT, "cc", "cg", "be_tvo.c"),
            os.path.join(ROOT, "cc", "cg", "be_float.c"),
            os.path.join(ROOT, "cc", "driver", "be_runtime.c"),
            os.path.join(ROOT, "cc", "driver", "cc_driver.c"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.h"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.c"),
           os.path.join(ROOT, "cc", "hir", "hir_gen.c"),
           os.path.join(ROOT, "cc", "opt", "opt_pass.c"),
           os.path.join(ROOT, "cc", "opt", "peephole.c"),
           os.path.join(ROOT, "cc", "fe_c", "fe_c.c")]


def body(text, name):
    m = re.search(r"^static\s+[^\n]*\b%s\s*\([^;]*\)\s*\{" % re.escape(name), text, re.M)
    if not m:
        return ""
    i = text.find("{", m.end() - 1)
    d = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            if j < 0:
                return ""
            i = j + 2
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i + 2)
            i = n if j < 0 else j + 1
            continue
        if c == '"':
            i += 1
            while i < n:
                if text[i] == "\\":
                    i += 2
                    continue
                if text[i] == '"':
                    break
                i += 1
            i += 1
            continue
        if c == "{":
            d += 1
        elif c == "}":
            d -= 1
            if d == 0:
                return text[m.start():i + 1]
        i += 1
    return ""


def problems(text):
    bad = []
    for nm, want in (("ATOM_TXT_BLK", "8192"), ("ATOM_REF_MAX", "14348906")):
        if re.findall(r"^#define\s+%s\s+(\d+)\s*(?:/\*.*)?$" % nm, text, re.M) != [want]:
            bad.append("#define %s %s 不在位/不唯一" % (nm, want))
    if "unsigned char **ATOM_NAME;" not in text:
        bad.append("ATOM_NAME 未改为 unsigned char ** 的 3-tryte 索引块视图")
    rb = body(text, "atom_ref_get")
    rp = body(text, "atom_ref_put")
    of = body(text, "atom_name_of")
    add = body(text, "atom_name_add")
    ai = body(text, "atom_intern")
    tf = body(text, "atom_table_free")
    if "CG.ATOM_NAME[id/ATOM_BLK_SLOTS]+(id%ATOM_BLK_SLOTS)*3" not in rb or "243" not in rb or "59049" not in rb:
        bad.append("atom_ref_get 不是 3-tryte base-243 解码")
    if ("p[0]=(unsigned char)(off%243);" not in rp
            or "p[1]=(unsigned char)((off/243)%243);" not in rp
            or "p[2]=(unsigned char)(off/59049);" not in rp):
        bad.append("atom_ref_put 不是 3-tryte base-243 编码")
    if "CG.ATOM_TXT[off/ATOM_TXT_BLK]+off%ATOM_TXT_BLK" not in of:
        bad.append("atom_name_of 未经块池按线性偏移取名字")
    if "malloc(ATOM_TXT_BLK)" not in add or "CG.ATOM_TXT_N" not in add or "memcpy(" not in add:
        bad.append("atom_name_add 未按 ATOM_TXT_BLK 分块存入名字池")
    if "ATOM_REF_MAX" not in add or "off" not in add:
        bad.append("atom_name_add 缺 3-tryte 偏移上限检查")
    if "strdup(" in ai:
        bad.append("atom_intern 仍逐名 strdup（块池未接入）")
    if "atom_ref_put(CG.NATOM," not in ai or "atom_name_add(" not in ai:
        bad.append("atom_intern 未写 3-tryte 索引到名字池")
    if "for(int b=0;b<CG.ATOM_TXT_N;b++) free(CG.ATOM_TXT[b]);" not in tf:
        bad.append("atom_table_free 未逐块释放 ATOM_TXT 名字池")
    if "free(*atom_name_cell(" in tf:
        bad.append("atom_table_free 仍在逐名 free 旧指针")
    return bad


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    text = "\n".join(open(p, encoding="utf-8").read() for p in [CC] + CC_EXTRA if os.path.isfile(p))
    bad = problems(text)
    ok = fail = 0
    if bad:
        fail += 1
        print("FAIL W4.1c-2/3 结构锁：" + "; ".join(bad))
    else:
        ok += 1
        print("PASS W4.1c-2/3 结构锁：atom 名块池 + 3-tryte base-243 索引在位")
    if "--red" in argv:
        muts = [
            ("退回 9-tryte 指针表", text.replace("unsigned char **ATOM_NAME;", "char ***ATOM_NAME;", 1)),
            ("atom_intern 退回 strdup", text.replace("atom_ref_put(CG.NATOM, atom_name_add(s, (int)strlen(s)));",
                                                     "atom_ref_put(CG.NATOM, atom_name_add(s, (int)strlen(s))); (void)strdup(s);", 1)),
            ("删名字池逐块释放", text.replace("        for(int b=0;b<CG.ATOM_TXT_N;b++) free(CG.ATOM_TXT[b]);\n", "", 1)),
            ("索引基数改 256", text.replace("p[1]=(unsigned char)((off/243)%243);", "p[1]=(unsigned char)((off/256)%256);", 1)),
        ]
        for tag, mut in muts:
            if mut == text:
                fail += 1
                print("FAIL R %s：变异未生效（锚点缺失）" % tag)
                continue
            if problems(mut):
                ok += 1
                print("PASS R %s → 结构锁必报" % tag)
            else:
                fail += 1
                print("FAIL R %s：变异后结构锁未报" % tag)
    print("W4.1C_ATOM_NAMES_LOCK %d PASS / %d FAIL" % (ok, fail))
    return 0 if fail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
