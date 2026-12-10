#!/usr/bin/env python3
"""LOCK-ITAB-01 + FIX-REGNAME-01（2026-12-10）：ISA 面覆盖锁 + 寄存器面失败即报。

## 为什么要有这条锁（归因，不许再写成「锁错了对象」）

机检此前只锁了**半个维度**：L7 锁的是**反向**——旧东西不许回潮（`O_TPACK` 等退役宏定义数 = 0、
类型串棘轮不许回升），判据是「某标识符不许出现」；缺的是**正向**——新东西必须覆盖，
判据是「指令面必须完整（VM 解码集 ⊆ ITAB ∪ 特判 ∪ 豁免）」。
`O_TPACK` 就是证据：L7 拦得住它「回潮成宏」，拦不住「ISA 面缺覆盖」。

## 判据（与 docs/arch/isa-port-audit.md §2 的豁免表逐条对应）

1. **正向**：`vm/trirv_vm.c` 的 `IDEFS[]` 三元组集 ⊆ `ITAB` 三元组集 ∪ 豁免集；差一条即红。
2. **豁免不得陈旧**：豁免集里每一条都必须真的在 VM 解码表里、且真的不在 ITAB 里
   ——补上之后忘了从豁免表删，也是红（「清单只减不增」，不是「清单可以睡着」）。
3. **反向**：`ITAB` 每个条目都必须在 VM 解码表里（`fmt=5` 的 TC 压缩除外，它走 15-trit 独立格式）。
   死条目 = 「编得出、跑不出」，比「编不出」更严重：产物里是一条 VM 不认识的指令。
4. **寄存器面**：`REGTAB` 必须覆盖 `x0..x31` 全部编号形式（缺 `x1..x4` 时写 `x1` 会一路走到
   `putf overflow`）；非法寄存器名必须 `rc=3`、不留产物、报文点出名字（与未知助记符同族）。

## 测试手法

表比对用正则读**源码本体**（不复制第二份表——锁里那张表会和源码不同步）；
行为用 `-l <lib.trvo>` 注入手写 `LINE`，再从产物里按 `isa.decode` 核对编码。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _trvio
import trirv_isa as isa
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM_SRC = os.path.join(ROOT, "vm", "trirv_vm.c")

# ---- asm_line 特判集（不在 ITAB，由编码入口的 if 分支直接出编码；审计 §0 已计入覆盖）----
# EBREAK `(9,1,0)` 与 FENCE `(10,0,0)`：ITAB 里只有 ECALL / FENCE.I，这两条走特判。
# 锁要求：特判集必须真的在 asm_line 里有对应分支（下面用源码字符串核对），
# 否则就是「以为有特判、其实没有」——那种缺口比缺 ITAB 更难发现。
SPECIAL = {(9, 1, 0), (10, 0, 0)}
SPECIAL_EVIDENCE = {"EBREAK": "strcmp(op,\"EBREAK\")", "FENCE": "strcmp(op,\"FENCE\")"}

# ---- 豁免清单（逐条依据；编号与 docs/arch/isa-port-audit.md §2 表格一致）----
# 结构：(op, funct, funct2, 依据编号)
EXEMPT = []
# U-1：AUIPC——待裁决，不是永久豁免。当前 codegen 走 LUI+ADDI 分段装载，0 处发射。
EXEMPT.append((8, 0, 0, "U-1"))
# P-1：MRET/WFI——特权指令，用户态编译器永不发射；VM 有实现是给裸机/固件路径。
EXEMPT += [(17, 0, 0, "P-1"), (17, 1, 0, "P-1")]
# A-1：A 扩展 9 条——C11 atomic 未实现；`_Atomic` 落地前编译器不发射、语料不含。
EXEMPT += [(18, 0, 0, "A-1"), (18, 0, 1, "A-1")]
EXEMPT += [(18, 1, i, "A-1") for i in range(7)]
# F-1..F-4：F 扩展 13 名 / 23 三元组——**不是「某档未解封」**：TF20 与 TF45 两档都在 IDEFS 里，
# 真正的分界是 trirv_cc 无浮点 codegen（libc 的 double 走 TF45 raw 载体的整数搬运）。
EXEMPT += [(19, i, 0, "F-1") for i in range(5)]     # FADD/FSUB/FMUL/FDIV/FSQRT · TF20
EXEMPT += [(19, i, 1, "F-1") for i in range(5)]     # 同上 · TF45
EXEMPT += [(20, 0, 0, "F-2"), (20, 2, 0, "F-2")]    # FLW/FSW · TF20
EXEMPT += [(20, 1, 0, "F-2"), (20, 3, 0, "F-2")]    # FLW/FSW · TF45
EXEMPT += [(20, 5, 0, "F-4"), (20, 7, 0, "F-4"), (20, 8, 0, "F-4")]   # FCVT 三条（单档）
EXEMPT += [(21, i, 0, "F-3") for i in range(3)]     # FEQ/FLT/FLE · TF20
EXEMPT += [(21, i, 1, "F-3") for i in range(3)]     # 同上 · TF45


# ---- 反向缺口（ITAB 有、VM 无）的处置档案：先判断，再处置 ----
# 规则（2026-12-11 定）：任何「ITAB 有、VM 无」的条目，一律先做四层对照，不许直接删。
#   ① ISA 设计文档 `docs/ternary-isa-design.md`（规范上该不该有）
#   ② Python 汇编器 `isa/trirv_isa.py` INST 表（参考实现的规范清单）
#   ③ tri-tcc 后端 `tinycc/tri-isa.h`（另一条前端认不认）
#   ④ VM 解码表 `vm/trirv_vm.c` IDEFS（能不能执行）
# 判据：任一层认这个名 → 「规范有、实现缺」→ 补实现（VM 缺就补 VM，前端缺就补前端），**不许删**。
#       四层全不认 → ITAB 单方面多出 → 删 ITAB，并在本表登记证据（本表就是审计留档）。
# 结构：(助记符, 原三元组, 结论, 证据)
DEAD_ENTRY_JUDGED = [
    ("SEQ", (11, 3, 0), "spec=none",
     "ISA §5 TT 表 9 条无此名；trirv_isa INST 无；tri-isa.h 无 TRI_SEQ_OP；VM opcode 11 funct 只到 2"),
    ("SNE", (11, 3, 1), "spec=none",
     "同 SEQ；且 ITAB 原注释自称『占位, 用 SUB+SLTIU 代替』，从未有规范依据"),
]


def _block(text, head):
    """取 `head ... };` 之间的正文（含嵌套花括号的初始化列表）。"""
    i = text.index(head)
    j = text.index("\n};", i + len(head))
    return text[i:j]


def parse_vm_table(text=None):
    if text is None:
        text = open(VM_SRC).read()
    body = _block(text, "static const InstDef IDEFS[] = {")
    rows = re.findall(r"\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*'([A-Z])'\s*,\s*OP_\w+\s*\}", body)
    return {(int(a), int(b), int(c)) for a, b, c, _f in rows}


def parse_itab(text=None):
    if text is None:
        text = open(CC_SRC).read()
    body = _block(text, "static const InstDef ITAB[] = {")
    mac = {m.group(1): int(m.group(2)) for m in re.finditer(r"^#define (O_\w+) (\d+)$", text, re.M)}
    rows = re.findall(
        r'\{\s*"([^"]+)"\s*,\s*([A-Za-z_]\w*|\d+)\s*,\s*([A-Za-z_]\w*|\d+)\s*,\s*'
        r'([A-Za-z_]\w*|\d+)\s*,\s*(\d+)\s*\}', body)
    out = []
    for name, op, fu, f2, fmt in rows:
        val = lambda s: int(s) if s.isdigit() else mac[s]
        out.append((name, val(op), val(fu), val(f2), int(fmt)))
    return out


def parse_regtab(text=None):
    if text is None:
        text = open(CC_SRC).read()
    body = _block(text, "static const RegDef REGTAB[] = {")
    return {m.group(1) for m in re.finditer(r'\{"([^"]+)",', body)}, body


def run(cmd, timeout=240, env=None):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout, env=env)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:200]) if not cond else ""))

    vm_set = parse_vm_table()
    itab = parse_itab()
    itab_set = {(op, fu, f2) for _n, op, fu, f2, _f in itab}

    # ---------- A. 正向：VM 解码集 ⊆ ITAB ∪ 豁免 ∪ 特判 ----------
    ex_keys = {(op, fu, f2) for op, fu, f2, _r in EXEMPT}
    missing = vm_set - itab_set - ex_keys - SPECIAL
    check("A VM 解码集 ⊆ ITAB ∪ 豁免 ∪ 特判（vm=%d itab=%d 豁免=%d 特判=%d 缺=%d）"
          % (len(vm_set), len(itab_set), len(ex_keys), len(SPECIAL), len(missing)),
          not missing, sorted(missing))
    cc_text = open(CC_SRC).read()
    lack = [k for k, ev in SPECIAL_EVIDENCE.items() if ev not in cc_text]
    check("A 特判集在 asm_line 里真有分支（缺 %s）" % (lack or "无"), not lack, lack)
    check("A 特判集都在 VM 解码表里", SPECIAL <= vm_set, sorted(SPECIAL - vm_set))
    check("A 特判集不与 ITAB 重复（重复说明 ITAB 已收，特判分支多余）",
          not (SPECIAL & itab_set), sorted(SPECIAL & itab_set))

    # ---------- B. 豁免不得陈旧 ----------
    not_in_vm = ex_keys - vm_set
    check("B 豁免项都在 VM 解码表里（防止按错编码登记豁免）", not not_in_vm, sorted(not_in_vm))
    already = ex_keys & itab_set
    check("B 豁免项都不在 ITAB（补上后必须从豁免表删，清单只减不增）", not already, sorted(already))
    # 每条豁免都要有依据编号，且编号在审计文档里出现
    audit = open(os.path.join(ROOT, "docs", "arch", "isa-port-audit.md")).read()
    ids = {r for _o, _f, _f2, r in EXEMPT}
    miss_doc = [r for r in ids if r not in audit]
    check("B 每条豁免都有审计文档里的依据编号（%s）" % sorted(ids), not miss_doc, miss_doc)
    total = len(EXEMPT)
    check("B 豁免总数为 35 三元组（审计表口径，实测 %d）" % total, total == 35, total)

    # ---------- C. 反向：ITAB 不留死条目 ----------
    dead = {(op, fu, f2) for _n, op, fu, f2, fmt in itab if fmt != 5} - vm_set
    check("C ITAB ⊄ VM 的死条目为 0（fmt=5 的 TC 压缩不在比对范围）", not dead, sorted(dead))
    names = [n for n, *_ in itab]
    dup = {n for n in names if names.count(n) > 1}
    check("C ITAB 助记符名不重复", not dup, sorted(dup))
    check("C SEQ/SNE 已删除（不再有「编得出、跑不出」的占位名）",
          "SEQ" not in names and "SNE" not in names)

    # ---------- F. 反向缺口四层对照：删之前必须先判断「规范上该不该有」----------
    isa_doc = open(os.path.join(ROOT, "docs", "ternary-isa-design.md")).read()
    py_src = open(os.path.join(ROOT, "isa", "trirv_isa.py")).read()
    tcc_src = open(os.path.join(ROOT, "tinycc", "tri-isa.h")).read()

    def layers(name):
        """除 ITAB 外三层里，哪几层认这个助记符。"""
        hit = {}
        if re.search(r"`" + re.escape(name) + r"`", isa_doc):
            hit["isa"] = 1
        if re.search(r'"' + re.escape(name) + r'"', py_src):
            hit["py"] = 1
        if re.search(r"\bTRI_" + name.replace(".", "_") + r"_OP\b", tcc_src):
            hit["tcc"] = 1
        return hit

    print("F 四层对照：" + " · ".join(
        "%s(isa=%d py=%d tcc=%d vm=%d)" % (n, *(1 if k in layers(n) else 0 for k in ("isa", "py", "tcc")),
                                          1 if key in vm_set else 0)
        for n, key, _r, _e in DEAD_ENTRY_JUDGED))
    judged_names = {n for n, _k, _r, _e in DEAD_ENTRY_JUDGED}
    bad_spec = [(n, r) for n, _k, r, _e in DEAD_ENTRY_JUDGED if r != "spec=none"]
    check("F 档案只收录 spec=none（规范层无定义）的条目", not bad_spec, bad_spec)
    wrong = [(n, sorted(layers(n))) for n in judged_names if layers(n)]
    check("F 档案项在 ISA/Python/tri-tcc 三层确实都没有（有则该补实现，不该删）", not wrong, wrong)
    gone = [n for n in judged_names if n in names]
    check("F 档案项确已从 ITAB 删除（登记了却没删 = 自欺）", not gone, gone)
    still = [(n, k) for n, k, _r, _e in DEAD_ENTRY_JUDGED if k in vm_set]
    check("F 档案项的原三元组在 VM 里确实不存在（真死编码）", not still, still)
    unjudged = [(n, (op, fu, f2)) for n, op, fu, f2, fmt in itab
                if fmt != 5 and (op, fu, f2) not in vm_set and n not in judged_names]
    check("F 新死条目必须先做四层对照并登记（不许直接删）", not unjudged, unjudged)

    # ---------- D. 寄存器面：REGTAB 覆盖 x0..x31 ----------
    regs, body = parse_regtab()
    miss_x = ["x%d" % i for i in range(32) if "x%d" % i not in regs]
    check("D REGTAB 覆盖 x0..x31（缺 %s）" % (miss_x or "无"), not miss_x, miss_x)
    abi = ["zero", "ra", "sp", "gp", "tp", "s0", "fp"] + ["a%d" % i for i in range(8)] \
          + ["s%d" % i for i in range(2, 12)] + ["t%d" % i for i in range(7)]
    miss_abi = [a for a in abi if a not in regs]
    check("D REGTAB 覆盖 ABI 别名（缺 %s）" % (miss_abi or "无"), not miss_abi, miss_abi)

    # ---------- E. 行为：x1 可用、非法名硬失败、SEQ 硬失败 ----------
    # TRV_CC_BIN 可指向别的编译器（红自证：用删 SEQ/补 x1 之前的旧编译器跑，E 组必须红）
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    d = _bootstrap.run_dir()
    main_c = os.path.join(d, "lockitab_main.c")
    with open(main_c, "w") as fp:
        fp.write("int tf_x1(void);\nint main(void){ return tf_x1(); }\n")

    lib = os.path.join(d, "lockitab_lib.trvo")
    with open(lib, "w") as fp:
        fp.write("TRVO 1\nFUNC tf_x1 0\nLINE ADDI x1, x0, 5\nLINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
    out = os.path.join(d, "lockitab_x1.trv")
    if os.path.exists(out):
        os.remove(out)
    r = run([cc, main_c, out, "-l", lib])
    check("E ADDI x1, x0, 5 可编（rc=%d）" % r.returncode,
          r.returncode == 0 and os.path.exists(out), (r.stdout + r.stderr)[-200:])
    if os.path.exists(out):
        prog = _trvio.load_bytes(open(out, "rb").read())[0]
        hit = [isa.decode(w) for w in prog]
        got = [(x["inst"], x["rd"], x["imm"]) for x in hit
               if x.get("inst") == "ADDI" and x.get("rd") == 1]
        check("E x1 编成 rd=1（解码得 %s）" % got, any(g[2] == 5 for g in got), got)

    badlib = os.path.join(d, "lockitab_bad.trvo")
    with open(badlib, "w") as fp:
        fp.write("TRVO 1\nFUNC tf_bad 0\nLINE ADD bogus1, x0, x0\n"
                 "LINE ADD x0, bogus2, x0\nLINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
    badout = os.path.join(d, "lockitab_bad.trv")
    if os.path.exists(badout):
        os.remove(badout)
    mb = os.path.join(d, "lockitab_bad.c")
    with open(mb, "w") as fp:
        fp.write("int tf_bad(void);\nint main(void){ return tf_bad(); }\n")
    r = run([cc, mb, badout, "-l", badlib])
    msg = r.stdout + r.stderr
    check("E 非法寄存器名 rc=3（实测 %d）" % r.returncode, r.returncode == 3, msg[-200:])
    check("E 非法寄存器名不留产物", not os.path.exists(badout))
    check("E 非法寄存器名点出名字（bogus1 + bogus2 都报）",
          "bogus1" in msg and "bogus2" in msg, msg[-200:])
    check("E 非法寄存器名不再退化成 putf overflow", "putf overflow" not in msg, msg[-200:])

    seqlib = os.path.join(d, "lockitab_seq.trvo")
    with open(seqlib, "w") as fp:
        fp.write("TRVO 1\nFUNC tf_seq 0\nLINE SEQ x1, x2, x3\n"
                 "LINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
    seqout = os.path.join(d, "lockitab_seq.trv")
    if os.path.exists(seqout):
        os.remove(seqout)
    ms = os.path.join(d, "lockitab_seq.c")
    with open(ms, "w") as fp:
        fp.write("int tf_seq(void);\nint main(void){ return tf_seq(); }\n")
    r = run([cc, ms, seqout, "-l", seqlib])
    check("E 已删的 SEQ 被 find_inst 硬失败接管（rc=%d）" % r.returncode, r.returncode == 3)
    check("E SEQ 硬失败不留产物", not os.path.exists(seqout))

    # ---------- F. 能红自证（`--red`）：把三种违规注入源码文本副本，锁必须各自报出 ----------
    if "--red" in sys.argv:
        base = open(CC_SRC).read()

        def red(tag, mut, probe):
            itab_rows = parse_itab(mut)
            iset = {(op, fu, f2) for _n, op, fu, f2, _f in itab_rows}
            vmset = parse_vm_table()
            hit = probe(iset, vmset, mut)
            check("F 红自证：%s 被报出（%s）" % (tag, hit), bool(hit), hit)

        red("加回 SEQ 死条目",
            base.replace('{"TMIN",O_TLOGIC,0,0,0}', '{"SEQ",O_TLOGIC,3,0,0},{"TMIN",O_TLOGIC,0,0,0}'),
            lambda iset, vmset, t: {(o, f, f2) for _n, o, f, f2, fm in parse_itab(t) if fm != 5} - vmset)
        red("从 ITAB 删 LW（正向缺口）",
            base.replace('{"LB",O_LOAD,0,0,1},{"LH",O_LOAD,1,0,1},{"LW",O_LOAD,2,0,1},',
                         '{"LB",O_LOAD,0,0,1},{"LH",O_LOAD,1,0,1},'),
            lambda iset, vmset, t: vmset - iset - {(o, f, f2) for o, f, f2, _r in EXEMPT} - SPECIAL)
        red("从 REGTAB 删 x1（寄存器面缺口）",
            base.replace('{"x1",1},{"x2",2},{"x3",3},{"x4",4},', '{"x2",2},{"x3",3},{"x4",4},'),
            lambda iset, vmset, t: [r for r in ("x1", "x2", "x3", "x4")
                                    if r not in parse_regtab(t)[0]])

    print("ITAB_LOCK_REGNAME %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
