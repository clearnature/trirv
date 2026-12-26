#!/usr/bin/env python3
"""LOCK-ITAB-01 + FIX-REGNAME-01（2026-12-10）：ISA 面覆盖锁 + 寄存器面失败即报。

## 为什么要有这条锁（归因，不许再写成「锁错了对象」）

机检此前只锁了**半个维度**：L7 锁的是**反向**——旧东西不许回潮（`O_TPACK` 等退役宏定义数 = 0、
类型串棘轮不许回升），判据是「某标识符不许出现」；缺的是**正向**——新东西必须覆盖，
判据是「指令面必须完整（VM 解码集 ⊆ ITAB ∪ 特判 ∪ 豁免）」。
`O_TPACK` 就是证据：L7 拦得住它「回潮成宏」，拦不住「ISA 面缺覆盖」。

## 判据（与 docs/arch/isa-port-audit.md §2 的豁免表逐条对应）

1. **正向**：`vm/vm.c` 的 `IDEFS[]` 三元组集 ⊆ `ITAB` 三元组集 ∪ 豁免集；差一条即红。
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
import shutil
import subprocess
import sys

import _bootstrap
import _trvio
import isa as isa
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
CC_ISA = os.path.join(ROOT, "cc", "cg", "trirv_isa.h")
CC_ASM = os.path.join(ROOT, "cc", "cg", "be_asm.c")
CC_MODS = [os.path.join(ROOT, "cc", "cg", "trirv_isa.h"),
           os.path.join(ROOT, "cc", "cg", "be_asm.c"),
           os.path.join(ROOT, "cc", "cg", "be_tvo.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj.c"),
           os.path.join(ROOT, "cc", "cg", "be_float.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj_write.c"),
           os.path.join(ROOT, "cc", "driver", "be_runtime.c"),
           os.path.join(ROOT, "cc", "driver", "cc_driver.c"),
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
CC_MAIN = os.path.join(ROOT, "cc", "cc.c")
VM_SRC = os.path.join(ROOT, "vm", "vm.c")


def read_cc_all():
    return "\n".join(open(p).read() for p in [CC_MAIN] + CC_MODS if os.path.isfile(p))

# ---- asm_line 特判集（不在 ITAB，由编码入口的 if 分支直接出编码；审计 §0 已计入覆盖）----
# EBREAK `(9,1,0)` 与 FENCE `(10,0,0)`：ITAB 里只有 ECALL / FENCE.I，这两条走特判。
# 锁要求：特判集必须真的在 asm_line 里有对应分支（下面用源码字符串核对），
# 否则就是「以为有特判、其实没有」——那种缺口比缺 ITAB 更难发现。
SPECIAL = {(9, 1, 0), (10, 0, 0)}
SPECIAL_EVIDENCE = {"EBREAK": "strcmp(op,\"EBREAK\")", "FENCE": "strcmp(op,\"FENCE\")"}

# ---- 豁免清单（逐条依据；编号与 docs/arch/isa-port-audit.md §2 表格一致）----
# 结构：(op, funct, funct2, 依据编号)
# **只减不增**：FIX-ISA-PORT-02a（2026-12-11）补完 AUIPC(1) + A 扩展(9) 后，
# U-1 与 A-1 两条依据整条划掉，35 → 25。清掉的条目不许回来（B 组「豁免项都不在 ITAB」反向兜住）。
EXEMPT = []
# P-1：MRET/WFI——特权指令，用户态编译器永不发射；VM 有实现是给裸机/固件路径。
# 这两条是**永久豁免**，不是待补缺口（用户态永远不会有 MRET 的 codegen 需求）。
EXEMPT += [(17, 0, 0, "P-1"), (17, 1, 0, "P-1")]
# F 面已全部补齐（02b 算术/比较 16 + 02c 访存/转换 7），豁免只剩 PRIV 2 条。
# 02c 销账：F-2（FLW/FSW 4）与 F-4（FCVT 3）共 7 条。


# ---- 反向缺口（ITAB 有、VM 无）的处置档案：先判断，再处置 ----
# 规则（2026-12-11 定）：任何「ITAB 有、VM 无」的条目，一律先做四层对照，不许直接删。
#   ① ISA 设计文档 `docs/ternary-isa-design.md`（规范上该不该有）
#   ② Python 汇编器 `isa/isa.py` INST 表（参考实现的规范清单）
#   ③ tri-tcc 后端 `tinycc/tri-isa.h`（另一条前端认不认）
#   ④ VM 解码表 `vm/vm.c` IDEFS（能不能执行）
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
        text = open(CC_ISA).read()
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


def parse_frtab(text=None):
    """F 寄存器表（02b-0）：与 REGTAB 同形的独立表，锁按表核对覆盖而不是按「f+数字」猜。"""
    if text is None:
        text = open(CC_ISA).read()
    body = _block(text, "static const FRegDef FRTAB[] = {")
    return [(m.group(1), int(m.group(2)))
            for m in re.finditer(r'\{"([^"]+)",\s*(\d+)\}', body)]


def parse_regtab(text=None):
    if text is None:
        text = open(CC_ISA).read()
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
    cc_text = read_cc_all()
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
    check("B 豁免总数为 2 三元组（只剩 PRIV 永久豁免；02a 清 10、02b 清 16、02c 清 7，实测 %d）" % total, total == 2, total)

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
    py_src = open(os.path.join(ROOT, "isa", "isa.py")).read()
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

    # ---------- L. 能力闭合（02d）：锁绿 = 能力补齐 ----------
    # A 组只说「VM 的每一条都在 ITAB ∪ 豁免 ∪ 特判里」；豁免非空时这仍可能藏着能力缺口。
    # 这一组把两个口径缝上：差额必须**恰好等于**豁免集，且豁免集只剩永久项。
    gap_cap = vm_set - itab_set - SPECIAL
    check("L 能力闭合：VM 解码集 − ITAB − 特判 恰等于豁免集（差额 %d）" % len(gap_cap),
          gap_cap == ex_keys, sorted(gap_cap))
    check("L 豁免只剩永久项：2 条且都是 PRIV（opcode 17）",
          len(EXEMPT) == 2 and all(o == 17 for o, _f, _f2, _r in EXEMPT), EXEMPT)
    check("L 豁免依据编号只剩 P-1（永久豁免，用户态永不发射）",
          ids == {"P-1"}, sorted(ids))
    hg = open(os.path.join(ROOT, "docs", "hard-gates.md")).read()
    check("L 文档写明「豁免只剩永久项 ⇒ 锁绿 = 能力补齐」",
          "锁绿 = 能力补齐" in hg or "锁绿=能力补齐" in hg)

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

    # ---------- G. FIX-ISA-PORT-02a：AUIPC + A 扩展 9 条——编得出、编码对、字段不换位 ----------
    # 只验「表里有这一行」不够。A 扩展的字段语义是 rs1=地址、rs2=源值、rd=旧值，
    # 与普通 R 型 `op rd, rs1, rs2` **相反**；一旦套用通用路径，编出来的字 VM 认得、
    # 也能解码，但读写的是错地址（比编不出来危险得多）。所以这里不看集合，看**解码回来的字段**。
    ATOMIC_CASES = [  # (助记符, 期望 (op,funct,funct2), rd, rs1=地址, rs2=源值)
        ("LRW",     (18, 0, 0), 1, 2, 0),
        ("SCW",     (18, 0, 1), 3, 5, 4),
        ("AMOADD",  (18, 1, 0), 6, 8, 7),
        ("AMOSWAP", (18, 1, 1), 9, 11, 10),
        ("AMOAND",  (18, 1, 2), 12, 14, 13),
        ("AMOOR",   (18, 1, 3), 15, 17, 16),
        ("AMOXOR",  (18, 1, 4), 18, 20, 19),
        ("AMOMIN",  (18, 1, 5), 21, 23, 22),
        ("AMOMAX",  (18, 1, 6), 24, 26, 25),
    ]

    def probe_isa(cc_bin, tag):
        """编一个含 AUIPC + A 扩展的 TRVO，把产物解码回字段。返回 (dict, msg)。"""
        dg = os.path.join(_bootstrap.run_dir(), "isa_probe_" + tag)
        shutil.rmtree(dg, ignore_errors=True)
        os.makedirs(dg)
        lib = os.path.join(dg, "probe.trvo")
        with open(lib, "w") as fp:
            fp.write("TRVO 1\nFUNC tf_isa 0\nLINE AUIPC x5, 12345\n")
            for nm, _t, rd, rs1, rs2 in ATOMIC_CASES:
                fp.write("LINE %s x%d, (x%d)\n" % (nm, rd, rs1) if nm == "LRW"
                         else "LINE %s x%d, x%d, (x%d)\n" % (nm, rd, rs2, rs1))
            fp.write("LINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
        mc = os.path.join(dg, "probe.c")
        with open(mc, "w") as fp:
            fp.write("int tf_isa(void);\nint main(void){ return tf_isa()==0?0:1; }\n")
        out = os.path.join(dg, "probe.trv")
        r = run([cc_bin, mc, out, "-l", lib])
        msg = (r.stdout + r.stderr)
        got = {}
        if r.returncode == 0 and os.path.exists(out):
            for w in _trvio.load_bytes(open(out, "rb").read())[0]:
                x = isa.decode(w)
                nm = x.get("inst")
                if nm in got:
                    continue
                if nm == "AUIPC":
                    got[nm] = (x["opcode"], x["rd"], x["imm"])
                elif nm in {c[0] for c in ATOMIC_CASES}:
                    got[nm] = (x["opcode"], x["funct"], x["funct2"],
                               x["rd"], x["rs1"], x["rs2"])
        return got, msg, r.returncode

    got, msg, rc = probe_isa(cc, "real")
    check("G 含 AUIPC + A 扩展的输入编译成功（rc=%d）" % rc, rc == 0, msg[-220:])
    check("G 不报 unknown mnemonic（表项真被 find_inst 命中）", "unknown mnemonic" not in msg, msg[-220:])
    check("G AUIPC 编成 (op=8, rd=5, imm=12345)",
          got.get("AUIPC") == (8, 5, 12345), got.get("AUIPC"))
    for nm, trip, rd, rs1, rs2 in ATOMIC_CASES:
        want = (trip[0], trip[1], trip[2], rd, rs1, rs2)
        check("G %s 字段映射 rs1=地址 rs2=源值 rd=旧值（期望 %s）" % (nm, want),
              got.get(nm) == want, got.get(nm))

    # ---------- I. 02b：F 算术与比较 16 条——编码对、操作数类别对 ----------
    # 与 A 扩展同理：只验「表里有」不够。F 的四个坑都在**字段类别**上：
    #   ① 算术三个操作数全是 freg，写成整数名必须拒（否则编出别的寄存器组）
    #   ② FSQRT 只有两个操作数，rs2 必须写 0（多写一个不许静默吞）
    #   ③ 比较的 rd 是**整数**（0/1 结果），fs1/fs2 才是 freg；反过来必须拒
    #   ④ 档位编在 funct2（基名=1/TF45，.S=0/TF20），错了 VM 按错格式解释同一串 trit
    F_CASES = [  # (助记符, (op, funct, funct2), rd, rs1, rs2)
        ("FADD",    (19, 0, 1), 1, 2, 3), ("FSUB",    (19, 1, 1), 4, 5, 6),
        ("FMUL",    (19, 2, 1), 7, 8, 9), ("FDIV",    (19, 3, 1), 10, 11, 12),
        ("FSQRT",   (19, 4, 1), 13, 14, 0),
        ("FADD.S",  (19, 0, 0), 15, 16, 17), ("FSUB.S", (19, 1, 0), 18, 19, 20),
        ("FMUL.S",  (19, 2, 0), 21, 22, 23), ("FDIV.S", (19, 3, 0), 24, 25, 26),
        ("FSQRT.S", (19, 4, 0), 27, 28, 0),
        ("FEQ",     (21, 0, 1), 10, 1, 2), ("FLT",     (21, 1, 1), 11, 3, 4),
        ("FLE",     (21, 2, 1), 12, 5, 6),
        ("FEQ.S",   (21, 0, 0), 13, 7, 8), ("FLT.S",   (21, 1, 0), 14, 9, 10),
        ("FLE.S",   (21, 2, 0), 15, 11, 12),
    ]

    def probe_f(cc_bin, tag):
        dg = os.path.join(_bootstrap.run_dir(), "f_probe_" + tag)
        shutil.rmtree(dg, ignore_errors=True)
        os.makedirs(dg)
        lib = os.path.join(dg, "probe.trvo")
        with open(lib, "w") as fp:
            fp.write("TRVO 1\nFUNC tf_f 0\n")
            for nm, _t, rd, rs1, rs2 in F_CASES:
                if nm.startswith("FSQRT"):
                    fp.write("LINE %s f%d, f%d\n" % (nm, rd, rs1))
                elif nm.startswith("F") and _t[0] == 21:
                    fp.write("LINE %s a%d, f%d, f%d\n" % (nm, rd - 10, rs1, rs2))
                else:
                    fp.write("LINE %s f%d, f%d, f%d\n" % (nm, rd, rs1, rs2))
            fp.write("LINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
        mc = os.path.join(dg, "probe.c")
        with open(mc, "w") as fp:
            fp.write("int tf_f(void);\nint main(void){ return tf_f()==0?0:1; }\n")
        out = os.path.join(dg, "probe.trv")
        r = run([cc_bin, mc, out, "-l", lib])
        msg = r.stdout + r.stderr
        got = {}
        if r.returncode == 0 and os.path.exists(out):
            names = {c[0] for c in F_CASES}
            for w in _trvio.load_bytes(open(out, "rb").read())[0]:
                x = isa.decode(w)
                nm = x.get("inst")
                if nm in names and nm not in got:
                    got[nm] = (x["opcode"], x["funct"], x["funct2"],
                               x["rd"], x["rs1"], x["rs2"])
        return got, msg, r.returncode

    gotf, msgf, rcf = probe_f(cc, "real")
    check("I F 算术/比较样本编译成功（rc=%d）" % rcf, rcf == 0, msgf[-220:])
    check("I 不报 unknown mnemonic（16 个名字都被 find_inst 命中）",
          "unknown mnemonic" not in msgf, msgf[-220:])
    for nm, trip, rd, rs1, rs2 in F_CASES:
        want = (trip[0], trip[1], trip[2], rd, rs1, rs2)
        check("I %s 编码与类别（期望 %s）" % (nm, want), gotf.get(nm) == want, gotf.get(nm))

    # 反例：类别写错必须硬失败（freg 与整数寄存器不许互串）
    badf = os.path.join(_bootstrap.run_dir(), "f_bad.trvo")
    with open(badf, "w") as fp:
        fp.write("TRVO 1\nFUNC tf_fb 0\nLINE FADD x1, f2, f3\n"
                 "LINE FEQ a0, f1, x2\nLINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
    mfb = os.path.join(_bootstrap.run_dir(), "f_bad.c")
    with open(mfb, "w") as fp:
        fp.write("int tf_fb(void);\nint main(void){ return 0; }\n")
    outf = os.path.join(_bootstrap.run_dir(), "f_bad.trv")
    if os.path.exists(outf):
        os.remove(outf)
    rb = run([cc, mfb, outf, "-l", badf])
    mb = rb.stdout + rb.stderr
    check("I F 指令写整数寄存器名 rc=3（实测 %d）" % rb.returncode, rb.returncode == 3, mb[-220:])
    check("I F 指令写整数寄存器名不留产物", not os.path.exists(outf))
    check("I 报文点出 x1 并说明要 f0..f31（走的是 freg_ck 不是 reg_ck）",
          "x1" in mb and "f0..f31" in mb, mb[-220:])

    # ---------- J. 02c：F 访存与转换 7 条——同一个 opcode 20，靠 fmt 与名字分家 ----------
    # 三类混在一个 opcode 里，位置约定全部失效：
    #   FLW 系 fmt1（fd=freg, rs1=整数地址）、FSW 系 fmt2（源=freg, rs1=整数地址）、
    #   FCVT 系 fmt0（FCVT.W/W.T 是 freg→整数，FCVT.F 反过来）。
    # 「位置相同就按同一类」在这里会连错四种，所以逐条按名字定方向、逐条核对字段。
    MEM_CASES = [  # (名字, (op,funct), 必须对上的字段) —— I/S 型里 rd/rs2 是立即数的一部分，不参与比较
        ("FLW",    (20, 1), {"rd": 17, "rs1": 13, "imm": 8}),
        ("FLW.S",  (20, 0), {"rd": 18, "rs1": 14, "imm": -16}),
        ("FSW",    (20, 3), {"rs1": 15, "rs2": 19, "imm": 24}),
        ("FSW.S",  (20, 2), {"rs1": 16, "rs2": 20, "imm": 0}),
        ("FCVT.W",   (20, 5), {"rd": 17, "rs1": 21}),
        ("FCVT.W.T", (20, 8), {"rd": 9, "rs1": 22}),
        ("FCVT.F",   (20, 7), {"rd": 23, "rs1": 18}),
    ]

    def probe_mem(cc_bin, tag):
        dg = os.path.join(_bootstrap.run_dir(), "mem_probe_" + tag)
        shutil.rmtree(dg, ignore_errors=True)
        os.makedirs(dg)
        lib = os.path.join(dg, "probe.trvo")
        lines = ["FLW f17, 8(a3)", "FLW.S f18, -16(a4)", "FSW f19, 24(a5)",
                 "FSW.S f20, 0(a6)", "FCVT.W a7, f21", "FCVT.W.T s1, f22",
                 "FCVT.F f23, s2"]
        with open(lib, "w") as fp:
            fp.write("TRVO 1\nFUNC tf_m 0\n" + "".join("LINE %s\n" % ln for ln in lines)
                     + "LINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
        mc = os.path.join(dg, "probe.c")
        with open(mc, "w") as fp:
            fp.write("int tf_m(void);\nint main(void){ return tf_m()==0?0:1; }\n")
        out = os.path.join(dg, "probe.trv")
        r = run([cc_bin, mc, out, "-l", lib])
        msg = r.stdout + r.stderr
        got = {}
        if r.returncode == 0 and os.path.exists(out):
            names = {c[0] for c in MEM_CASES}
            for w in _trvio.load_bytes(open(out, "rb").read())[0]:
                x = isa.decode(w)
                nm = x.get("inst")
                if nm in names and nm not in got:
                    imm = x.get("imm")
                    if isinstance(imm, int):          # 7-trit 3 补码：> 1093 即负数
                        imm = imm if imm <= 1093 else imm - 2187
                    got[nm] = {"op": x["opcode"], "funct": x["funct"],
                               "rd": x["rd"], "rs1": x["rs1"], "rs2": x["rs2"], "imm": imm}
        return got, msg, r.returncode

    gotm, msgm, rcm = probe_mem(cc, "real")
    check("J F 访存/转换样本编译成功（rc=%d）" % rcm, rcm == 0, msgm[-220:])
    for nm, trip, want in MEM_CASES:
        g = gotm.get(nm) or {}
        okj = (g.get("op") == trip[0] and g.get("funct") == trip[1]
               and all(g.get(k) == v for k, v in want.items()))
        check("J %s 字段与档位（期望 op=%d funct=%d %s）" % (nm, trip[0], trip[1], want),
              okj, g)

    # 反例：四种类别写反都必须硬失败（F 侧不许按位置猜类别）
    badm = os.path.join(_bootstrap.run_dir(), "fmem_bad.trvo")
    with open(badm, "w") as fp:
        fp.write("TRVO 1\nFUNC tf_mb 0\n"
                 "LINE FLW a0, 0(a1)\n"        # fd 写成整数名
                 "LINE FSW a1, 0(a2)\n"        # 源值写成整数名
                 "LINE FCVT.W f1, f2\n"        # 目标写成 freg（应为整数）
                 "LINE FCVT.F a0, a1\n"        # 目标写成整数（应为 freg）
                 "LINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
    mfb = os.path.join(_bootstrap.run_dir(), "fmem_bad.c")
    with open(mfb, "w") as fp:
        fp.write("int tf_mb(void);\nint main(void){ return 0; }\n")
    outb = os.path.join(_bootstrap.run_dir(), "fmem_bad.trv")
    if os.path.exists(outb):
        os.remove(outb)
    rbm = run([cc, mfb, outb, "-l", badm])
    mbm = rbm.stdout + rbm.stderr
    check("J 四类 F 访存/转换的类别写反 rc=3（实测 %d）" % rbm.returncode, rbm.returncode == 3, mbm[-260:])
    check("J 类别写反不留产物", not os.path.exists(outb))
    check("J 报文逐条点名（a0 / a1 / f1 三处都在）",
          all(t in mbm for t in ("a0", "a1", "f1")), mbm[-300:])

    # 整数装载/存储的硬编码名单**不许**收 F 名：收进去就会按整数 rd 编码，编出读写 freg 的字
    whitelist_line = [ln for ln in cc_text.splitlines() if '!strcmp(op,"LW")' in ln]
    check("J 整数装载名单里不出现 F 名（FLW 走自己的分支，不进硬编码名单）",
          bool(whitelist_line) and not any(t in whitelist_line[0] for t in ("FLW", "FSW", "FCVT")),
          whitelist_line[:1])

    # ---------- K. 运行时端到端：这 23 条在 VM 上真跑一遍（不只解码对） ----------
    # 覆盖 TF45 档 + 访存 + 转换 + 比较：FCVT.F 整数→freg、FADD/FSUB/FMUL/FDIV/FSQRT、
    # FSW/FLW 经指针往返、FCVT.W/W.T 回整数、FEQ/FLT/FLE 结果参与求和。
    # **不覆盖**：`.S`（TF20）档的执行——TF45 的 raw 喂给 TF20 算术是格式误读，
    # 会得到无意义结果（可能拖慢/触发 NaN 路径）。TF20 的语义由 VM 自身 fuzz 覆盖，
    # 本组只保证「我们编出的 TF20 编码与 Python 汇编器逐字段一致」（I 组）。
    rtdo = os.path.join(_bootstrap.run_dir(), "f23_rt")
    shutil.rmtree(rtdo, ignore_errors=True)
    os.makedirs(rtdo)
    rtlib = os.path.join(rtdo, "rt.trvo")
    with open(rtlib, "w") as fp:
        fp.write("TRVO 1\nFUNC tf_run 3\n")
        for ln in ("FCVT.F f1, a0", "FCVT.F f2, a1",
                   "FADD f3, f1, f2", "FSUB f4, f3, f2", "FMUL f5, f1, f2",
                   "FDIV f6, f5, f2", "FSQRT f7, f1",
                   "FCVT.W s1, f3", "ADDI s2, x0, 7", "SUB a0, s1, s2",
                   "FEQ s3, f3, f3", "FLT s4, f1, f3", "FLE s5, f3, f2",
                   "ADD s3, s3, s4", "ADD s3, s3, s5", "ADDI s4, x0, 2",
                   "SUB s3, s3, s4", "ADD a0, a0, s3",
                   "FSW f3, 0(a2)", "FLW f8, 0(a2)",
                   "FCVT.W s6, f8", "SUB s6, s6, s2", "ADD a0, a0, s6",
                   "FCVT.W.T s7, f3", "SUB s7, s7, s2", "ADD a0, a0, s7",
                   "JALR zero, 0(ra)"):
            fp.write("LINE %s\n" % ln)
        fp.write("ENDFUNC\nEND\n")
    rtc = os.path.join(rtdo, "rt.c")
    with open(rtc, "w") as fp:
        fp.write("int tf_run(int,int,int*);\n"
                 "int main(void){ int buf[4]; buf[0]=0; return tf_run(3,4,buf); }\n")
    rtout = os.path.join(rtdo, "rt.trv")
    rr = run([cc, rtc, rtout, "-l", rtlib])
    check("K 23 条 F 端到端样本编译成功（rc=%d）" % rr.returncode, rr.returncode == 0,
          (rr.stdout + rr.stderr)[-220:])
    if os.path.exists(rtout):
        v = _trvio.run_vm(rtout, max_steps=400000)
        check("K 在 Python VM 上跑通、main 返回 0（exit=%s）" % getattr(v, "exit_code", "?"),
              getattr(v, "exit_code", None) == 0, "exit=%s" % getattr(v, "exit_code", "?"))
    else:
        check("K 产物存在（编译失败时本项必红）", False, "无产物")

    # ---------- H. F 寄存器面（02b-0）：独立于整数表的 f0..f31 ----------
    # 为什么单独立一组：freg 在 VM 里是**独立的寄存器文件**（`freg[32]`），前端若把它当整数表
    # 的子集或复用 reg_ck 放行，`FADD x1, x2, x3` 会把 1/2/3 当 f 号编出去——VM 读写另一组寄存器，
    # 结果错且毫无提示。这一组锁住「两套表不相交 + freg_ck 只认 FRTAB」。
    frtab = parse_frtab()
    check("H FRTAB 恰 32 行（实测 %d）" % len(frtab), len(frtab) == 32, len(frtab))
    check("H FRTAB 名字 f0..f31 与值一一对应", frtab == [("f%d" % i, i) for i in range(32)], frtab[:4])
    regs_int = parse_regtab()[0]
    overlap = sorted({n for n, _v in frtab} & regs_int)
    check("H FRTAB 与 REGTAB 名字不相交（两套寄存器文件不许合并）", not overlap, overlap)
    body_after = cc_text.split("static int freg_ck")[1][:400] if "static int freg_ck" in cc_text else ""
    check("H freg_ck 只查 FRTAB（find_freg），不回退整数表",
          "static int freg_ck" in cc_text and "find_freg(n)" in body_after
          and "find_reg(n)" not in body_after, body_after[:120])
    check("H freg_ck 的错误报文点明 f0..f31（与整数名区分得开）", "F 指令要 f0..f31" in cc_text)
    check("H F 寄存器面有白盒自检入口（TRV_FREG_SELFTEST）", "TRV_FREG_SELFTEST" in cc_text)
    ef = dict(os.environ); ef["TRV_FREG_SELFTEST"] = "1"
    rf = subprocess.run([cc], env=ef, capture_output=True, text=True)
    fm = rf.stdout + rf.stderr
    check("H TRV_FREG_SELFTEST 40/40 且 rc=0（实测 rc=%d）" % rf.returncode,
          rf.returncode == 0 and "FREG_SELFTEST 40/40" in fm, fm[-200:])

    # ---------- F. 能红自证（`--red`）：把三种违规注入源码文本副本，锁必须各自报出 ----------
    if "--red" in sys.argv:
        base = open(CC_ISA).read()
        asm_base = open(CC_ASM).read()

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

        # 02a 的两条：补上的东西又被删掉，A 组的正向差额必须报出（不能靠「豁免表里还有」兜）
        red("从 ITAB 删 AUIPC（02a 补的又漏回去）",
            base.replace('    {"AUIPC",8,0,0,3},\n', ''),
            lambda iset, vmset, t: vmset - iset - {(o, f, f2) for o, f, f2, _r in EXEMPT} - SPECIAL)
        red("从 ITAB 删 AMOMAX（A 扩展 9 条缺 1）",
            base.replace(',{"AMOMAX",O_ATOMIC,1,6,0}', ''),
            lambda iset, vmset, t: vmset - iset - {(o, f, f2) for o, f, f2, _r in EXEMPT} - SPECIAL)

        # 编码级红自证：**集合对不等于字段对**。这两条变异都仍在 VM 解码集内
        # （A 组不会红），只有 G 组按字段核对才抓得住——这正是「编得出」与「编得对」的差。
        def enc_red(tag, mutated, src="be_asm.c"):
            d4 = os.path.join(_bootstrap.run_dir(), "isa_red_" + re.sub(r"\W+", "_", tag))
            shutil.rmtree(d4, ignore_errors=True)
            shutil.copytree(os.path.join(ROOT, "cc"), d4)
            sp4 = os.path.join(d4, "cg", src)
            with open(sp4, "w") as fp:
                fp.write(mutated)
            b4 = os.path.join(d4, "cc_isa_red")
            rb4 = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I",
                                  os.path.join(ROOT, "cpp", "c", "port_host"), "-I", d4,
                                  "-o", b4, os.path.join(d4, "cc.c")],
                                 capture_output=True, text=True)
            if rb4.returncode != 0:
                check("G 红自证：%s 变异体构建成功" % tag, False, rb4.stderr[-200:])
                return
            g4, m4, rc4 = probe_isa(b4, "red_" + re.sub(r"\W+", "_", tag))
            wrong = [nm for nm, trip, rd, rs1, rs2 in ATOMIC_CASES
                     if g4.get(nm) != (trip[0], trip[1], trip[2], rd, rs1, rs2)]
            au_bad = g4.get("AUIPC") != (8, 5, 12345)
            check("G 红自证：%s 被字段核对抓出（字段错 %s，AUIPC 错 %s，rc=%d）"
                  % (tag, wrong, au_bad, rc4), bool(wrong) or au_bad, (m4 or "")[-220:])

        def f_red(tag, mutated, src="be_asm.c"):
            """编译级红自证：改完还能编过，但字段/类别不对——只有按字段核对才抓得住。"""
            d6 = os.path.join(_bootstrap.run_dir(), "f_red_" + re.sub(r"\W+", "_", tag))
            shutil.rmtree(d6, ignore_errors=True)
            shutil.copytree(os.path.join(ROOT, "cc"), d6)
            sp6 = os.path.join(d6, "cg", src)
            with open(sp6, "w") as fp:
                fp.write(mutated)
            b6 = os.path.join(d6, "cc_f_red")
            rb6 = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I",
                                  os.path.join(ROOT, "cpp", "c", "port_host"), "-I", d6,
                                  "-o", b6, os.path.join(d6, "cc.c")],
                                 capture_output=True, text=True)
            if rb6.returncode != 0:
                check("I 红自证：%s 变异体构建成功" % tag, False, rb6.stderr[-200:])
                return
            g6, m6, rc6 = probe_f(b6, "red_" + re.sub(r"\W+", "_", tag))
            wrong = [nm for nm, trip, rd, rs1, rs2 in F_CASES
                     if g6.get(nm) != (trip[0], trip[1], trip[2], rd, rs1, rs2)]
            check("I 红自证：%s 被抓出（rc=%d，错项 %s）" % (tag, rc6, wrong),
                  rc6 != 0 or bool(wrong), (m6 or "")[-220:])

        red("从 ITAB 删 FLW（02c 补的又漏回去）",
            base.replace('{"FLW",20,1,0,1},', ''),
            lambda iset, vmset, t: vmset - iset - {(o, f, f2) for o, f, f2, _r in EXEMPT} - SPECIAL)
        red("从 ITAB 删 FCVT.W.T（转换 3 条缺 1）",
            base.replace(',{"FCVT.W.T",20,8,0,0}', ''),
            lambda iset, vmset, t: vmset - iset - {(o, f, f2) for o, f, f2, _r in EXEMPT} - SPECIAL)

        def m_red(tag, mutated, src="be_asm.c"):
            d7 = os.path.join(_bootstrap.run_dir(), "m_red_" + re.sub(r"\W+", "_", tag))
            shutil.rmtree(d7, ignore_errors=True)
            shutil.copytree(os.path.join(ROOT, "cc"), d7)
            sp7 = os.path.join(d7, "cg", src)
            with open(sp7, "w") as fp:
                fp.write(mutated)
            b7 = os.path.join(d7, "cc_m_red")
            rb7 = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I",
                                  os.path.join(ROOT, "cpp", "c", "port_host"), "-I", d7,
                                  "-o", b7, os.path.join(d7, "cc.c")],
                                 capture_output=True, text=True)
            if rb7.returncode != 0:
                check("J 红自证：%s 变异体构建成功" % tag, False, rb7.stderr[-200:])
                return
            g7, m7, rc7 = probe_mem(b7, "red_" + re.sub(r"\W+", "_", tag))
            wrong = []
            for nm, trip, want in MEM_CASES:
                g = g7.get(nm) or {}
                if not (g.get("op") == trip[0] and g.get("funct") == trip[1]
                        and all(g.get(k) == v for k, v in want.items())):
                    wrong.append(nm)
            check("J 红自证：%s 被抓出（rc=%d，错项 %s）" % (tag, rc7, wrong),
                  rc7 != 0 or bool(wrong), (m7 or "")[-240:])

        m_red("把 FCVT.F 的方向写反（当 freg→整数处理）",
              asm_base.replace('int f2i = (!strcmp(op,"FCVT.W")||!strcmp(op,"FCVT.W.T"));',
                               'int f2i = 1;'))
        m_red("FLW 的目标寄存器改用 reg_ck（整数名被放行）",
              asm_base.replace(
                  "            int rd=freg_ck(ops[0],op);\n"
                  "            long imm=0; int rs1=asm_imm_reg(ops[1],&imm,op);",
                  "            int rd=reg_ck(ops[0],op);\n"
                  "            long imm=0; int rs1=asm_imm_reg(ops[1],&imm,op);"))

        red("从 ITAB 删 FADD（02b 补的又漏回去）",
            base.replace('{"FADD",19,0,1,0},', ''),
            lambda iset, vmset, t: vmset - iset - {(o, f, f2) for o, f, f2, _r in EXEMPT} - SPECIAL)
        red("从 ITAB 删 FLE.S（比较 6 条缺 1）",
            base.replace(',{"FLE.S",21,2,0,0}', ''),
            lambda iset, vmset, t: vmset - iset - {(o, f, f2) for o, f, f2, _r in EXEMPT} - SPECIAL)
        f_red("把 FMUL 的 funct 写成 4（与 FSQRT 撞码）",
              base.replace('{"FMUL",19,2,1,0}', '{"FMUL",19,4,1,0}'), src="trirv_isa.h")
        f_red("把 op 19 的 freg_ck 全换成 reg_ck（整数名被放行）",
              asm_base.replace(
                  "        int rd=freg_ck(ops[0],op), rs1=freg_ck(ops[1],op);\n"
                  "        int rs2= two? 0 : freg_ck(ops[2],op);",
                  "        int rd=reg_ck(ops[0],op), rs1=reg_ck(ops[1],op);\n"
                  "        int rs2= two? 0 : reg_ck(ops[2],op);"), src="be_asm.c")

        def freg_red(tag, mutated, src="trirv_isa.h"):
            d5 = os.path.join(_bootstrap.run_dir(), "freg_red_" + re.sub(r"\W+", "_", tag))
            shutil.rmtree(d5, ignore_errors=True)
            shutil.copytree(os.path.join(ROOT, "cc"), d5)
            sp5 = os.path.join(d5, "cg", src)
            with open(sp5, "w") as fp:
                fp.write(mutated)
            b5 = os.path.join(d5, "cc_freg_red")
            rb5 = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I",
                                  os.path.join(ROOT, "cpp", "c", "port_host"), "-I", d5,
                                  "-o", b5, os.path.join(d5, "cc.c")],
                                 capture_output=True, text=True)
            if rb5.returncode != 0:
                check("H 红自证：%s 变异体构建成功" % tag, False, rb5.stderr[-200:])
                return
            e5 = dict(os.environ); e5["TRV_FREG_SELFTEST"] = "1"
            r5 = subprocess.run([b5], env=e5, capture_output=True, text=True)
            m5 = r5.stdout + r5.stderr
            check("H 红自证：%s → 自检必红（rc=%d）" % (tag, r5.returncode),
                  r5.returncode != 0 or "FAIL" in m5, m5[-220:])

        freg_red("删掉 FRTAB 的 f31", base.replace('{"f31",31},', ''))
        freg_red("把 FRTAB 的 f5 值改成 6（表值错位）", base.replace('{"f5",5},', '{"f5",6},'))
        freg_red("让 freg_ck 回退到整数表（x1 会被放行）",
                 base.replace("    int r=find_freg(n);", "    int r=find_reg(n);"))

        ENC_TAIL = ("        if(rd<0||rs1<0||(wants==3&&rs2<0)) return 0;\n"
                    "        return encR(d->op,d->f2,rs2,rs1,d->fu,rd);")
        assert ENC_TAIL in asm_base
        enc_red("A 扩展把 rs1/rs2 换位（套通用 R 型路径的典型事故）",
                asm_base.replace(ENC_TAIL, ENC_TAIL.replace("d->f2,rs2,rs1", "d->f2,rs1,rs2")), src="be_asm.c")
        enc_red("AUIPC 表项写成 LUI 的 opcode（把 AUIPC 当 LUI 别名）",
                base.replace('{"AUIPC",8,0,0,3},', '{"AUIPC",O_LUI,0,0,3},'), src="trirv_isa.h")

    print("ITAB_LOCK_REGNAME %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
