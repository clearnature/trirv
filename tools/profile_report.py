#!/usr/bin/env python3
"""把 TRV_PROFILE 的 TSV 读成加权报告。

用法：
  python3 tools/profile_report.py tmp/probe/tcc.prof.tsv [--top 20]

权重是粗粒度标定（docs/PERF_REPORT.md，M2）：
  ADD/SUB/ADDI 等轻量整数 ALU  5.6 ns
  MUL / MULH                   63.1 ns
  DIV / REM                    3.7 ns（128-bit 宿主除法快路径）
  LOAD/STORE                   5.0 ns
  BRANCH/JUMP                  5.0 ns
  TERNARY 指令                 20 ns
  FLOAT                        60 ns
  CSR/AMO/其它                 10 ns
这些不是逐 opcode 精确值，只用于“哪一类占大头”的排序；报告同时给出
原始步数份额，避免被权重误导。"""
import argparse
import collections
import re
import sys
from pathlib import Path

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = Path(__file__).resolve().parent.parent
VM_SRC = ROOT / "vm" / "vm.c"


def op_names():
    text = VM_SRC.read_text(encoding="utf-8")
    m = re.search(r"enum\s*\{(.*?)\}\s*Op;", text, re.S)
    if not m:
        return []
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    body = re.sub(r"//[^\n]*", "", body)
    names = []
    for item in body.split(","):
        item = item.strip()
        if not item:
            continue
        name = item.split("=")[0].strip()
        if name:
            names.append(name)
    return names


def weight(name):
    if name.startswith(("OP_ADD", "OP_SUB", "OP_SLT", "OP_XOR", "OP_OR",
                        "OP_AND", "OP_SLL", "OP_SRL", "OP_SRA", "OP_LUI",
                        "OP_AUIPC", "OP_LIT")):
        return 5.6
    if name.startswith(("OP_MUL", "OP_MULH")):
        return 63.1
    if name.startswith(("OP_DIV", "OP_REM")):
        return 3.7
    if name.startswith(("OP_LB", "OP_LH", "OP_LW", "OP_LBU", "OP_LHU",
                        "OP_SB", "OP_SH", "OP_SW", "OP_FLW", "OP_FSW")):
        return 5.0
    if name.startswith(("OP_BEQ", "OP_BNE", "OP_BLT", "OP_BGE", "OP_JAL")):
        return 5.0
    if name.startswith(("OP_T", "OP_TC")):
        return 20.0
    if name.startswith("OP_F"):
        return 60.0
    return 10.0


def category(name):
    if name.startswith(("OP_ADD", "OP_SUB", "OP_SLT", "OP_XOR", "OP_OR",
                        "OP_AND", "OP_SLL", "OP_SRL", "OP_SRA", "OP_LUI",
                        "OP_AUIPC", "OP_LIT")):
        return "integer-alu"
    if name.startswith(("OP_MUL", "OP_DIV", "OP_REM")):
        return "mul-div"
    if name.startswith(("OP_LB", "OP_LH", "OP_LW", "OP_LBU", "OP_LHU",
                        "OP_SB", "OP_SH", "OP_SW", "OP_FLW", "OP_FSW")):
        return "load-store"
    if name.startswith(("OP_BEQ", "OP_BNE", "OP_BLT", "OP_BGE", "OP_JAL")):
        return "branch-jump"
    if name.startswith(("OP_T", "OP_TC")):
        return "ternary"
    if name.startswith("OP_F"):
        return "float"
    return "other"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("tsv")
    ap.add_argument("--top", type=int, default=20)
    args = ap.parse_args()

    names = op_names()
    ops = collections.Counter()
    pcs = collections.Counter()
    scalars = {}
    for line in Path(args.tsv).read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if parts[0] == "op" and len(parts) == 3:
            ops[int(parts[1])] += int(parts[2])
        elif parts[0] == "pc" and len(parts) == 3:
            pcs[int(parts[1])] += int(parts[2])
        elif len(parts) == 2:
            scalars[parts[0]] = int(parts[1])

    total = sum(ops.values())
    if not total:
        sys.exit(f"{args.tsv}: 没有 op 记录")

    rows = []
    for idx, cnt in ops.items():
        name = names[idx] if 0 <= idx < len(names) else f"OP_{idx}"
        w = weight(name)
        rows.append((cnt * w, cnt, idx, name, w))

    print(f"file: {args.tsv}")
    print(f"steps: {scalars.get('steps', '?')}  sampled_ops: {total}  "
          f"sample_mask: {scalars.get('sample_mask', '?')}")
    print(f"pair_sw_lw: {scalars.get('pair_sw_lw', 0)}  "
          f"({scalars.get('pair_sw_lw', 0) / max(1, scalars.get('steps', total)):.3%} of steps)")
    if scalars.get("add_total"):
        print(f"add_fit64: {scalars.get('add_fit64', 0)} "
              f"({scalars.get('add_fit64', 0) / scalars['add_total']:.2%} of add_total)")
    if scalars.get("sub_total"):
        print(f"sub_fit64: {scalars.get('sub_fit64', 0)} "
              f"({scalars.get('sub_fit64', 0) / scalars['sub_total']:.2%} of sub_total)")
        print(f"sub_under: {scalars.get('sub_under', 0)} "
              f"({scalars.get('sub_under', 0) / scalars['sub_total']:.2%} of sub_total)")
    if scalars.get("addi_total"):
        print(f"addi_fit64: {scalars.get('addi_fit64', 0)} "
              f"({scalars.get('addi_fit64', 0) / scalars['addi_total']:.2%} of addi_total)")
    if scalars.get("mul_total"):
        print(f"mul_fit32: {scalars.get('mul_fit32', 0)} "
              f"({scalars.get('mul_fit32', 0) / scalars['mul_total']:.2%} of mul_total)")
    if scalars.get("divu_total"):
        print(f"divu_fit64: {scalars.get('divu_fit64', 0)} "
              f"({scalars.get('divu_fit64', 0) / scalars['divu_total']:.2%} of divu_total)")
    if scalars.get("remu_total"):
        print(f"remu_fit64: {scalars.get('remu_fit64', 0)} "
              f"({scalars.get('remu_fit64', 0) / scalars['remu_total']:.2%} of remu_total)")
    print()

    print("== 按加权时间 top ==")
    print(f"{'op':28s} {'count':>14s} {'count%':>8s} {'weight':>7s} {'time%':>8s}")
    total_w = sum(r[0] for r in rows)
    for wsum, cnt, idx, name, w in sorted(rows, reverse=True)[:args.top]:
        print(f"{name:28s} {cnt:14d} {cnt/total:8.2%} {w:7.1f} {wsum/total_w:8.2%}")

    print()
    print("== 按类别 ==")
    cats = collections.defaultdict(lambda: [0, 0.0])
    for wsum, cnt, idx, name, w in rows:
        c = category(name)
        cats[c][0] += cnt
        cats[c][1] += wsum
    print(f"{'category':16s} {'count':>14s} {'count%':>8s} {'time%':>8s}")
    for c, (cnt, wsum) in sorted(cats.items(), key=lambda kv: -kv[1][1]):
        print(f"{c:16s} {cnt:14d} {cnt/total:8.2%} {wsum/total_w:8.2%}")

    print()
    print("== PC 采样 top（slot 号；TRV1 无符号表，需反汇编/映射） ==")
    for pc, cnt in pcs.most_common(10):
        print(f"pc_slot {pc:8d}  {cnt:12d}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
