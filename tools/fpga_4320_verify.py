#!/usr/bin/env python3
"""FPGA/RTL 4320 CSR 地址域验证工具：生成黄金向量 + 检查 DUT 输出。

只实现验证工具，不含 RTL。位宽/映射契约见 docs/fpga/4320-CSR-VERIFICATION.md。

用法：
  # 生成（--smoke 为少量边界/标准/冗余/11 样例；缺省为全量）
  python3 tools/fpga_4320_verify.py gen --mode 15b --smoke --out /tmp/15b_smoke.csv
  python3 tools/fpga_4320_verify.py gen --mode 15b --out /tmp/15b_full.csv
  # 检查 DUT 输出（CSV 至少含 code_hex 或 code_dec + 下列输出列）
  python3 tools/fpga_4320_verify.py check --mode 15b --expected /tmp/15b_full.csv --dut /tmp/15b_dut.csv
  # 工具自检（计数/双射/负控制）
  python3 tools/fpga_4320_verify.py selftest
"""
import argparse
import csv
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
if os.path.join(ROOT, "isa") not in sys.path:
    sys.path.insert(0, os.path.join(ROOT, "isa"))

import isa  # noqa: E402

OUT_COLS = ["phys11", "err_topo54", "valid", "row", "col", "err_unused"]
GEN_COLS = ["code_hex", "code_dec"] + OUT_COLS + ["addr", "axis", "rank", "dense13"]


def trits_of_addr(addr):
    """addr 0..4373 -> (bank, t6,t5,t4,t3,t2,t1,t0)。"""
    ds = []
    for _ in range(8):
        ds.append(addr % 3)
        addr //= 3
    return tuple(reversed(ds))


def hw_row_col(addr):
    bank, t6, t5, t4, t3, t2, t1, t0 = trits_of_addr(addr)
    row = ((bank * 3 + t6) * 3 + t1) * 3 + t0
    col = ((t5 * 3 + t4) * 3 + t3) * 3 + t2
    return row, col


def empty_out():
    return {"phys11": 0, "err_topo54": 0, "valid": 0,
            "row": "", "col": "", "err_unused": 0}


def classify_addr(addr):
    """语义地址 -> 输出（valid/holes/row/col/dense13）。addr 必须在 0..4373。"""
    out = empty_out()
    if addr < 0 or addr >= isa.CSR_RAW_SPACE:
        return out
    axis, rank = divmod(addr, isa.CSR_AXIS_SPAN)
    row, col = hw_row_col(addr)
    if isa.csr_topology_ok(addr):
        out.update(valid=1, row=row, col=col)
    else:
        out.update(err_topo54=1, row=row, col=col)
    return out


def decode15(code):
    """15b 直驱：bit14=bank；bit[2*i+1:2*i]=t_i (i=0..6)，2b/t: 11 非法。"""
    out = empty_out()
    bank = (code >> 14) & 1
    ts = [(code >> (2 * i)) & 3 for i in range(7)]
    if any(t == 3 for t in ts):
        out["phys11"] = 1
        return out
    addr = bank * (3 ** 7) + sum(ts[i] * (3 ** i) for i in range(7))
    out.update(classify_addr(addr))
    if out["valid"]:
        out["dense13"] = divmod(addr, 729)[0] * 720 + addr % 729
    return out


def decode16(code):
    """16b：8×2b/t（t7..t0）；t7 为 bank trit：0/1 有效，2 未用，3 物理非法。"""
    out = empty_out()
    ts = [(code >> (2 * i)) & 3 for i in range(8)]
    if any(t == 3 for t in ts):
        out["phys11"] = 1
        return out
    bank = ts[7]
    if bank not in (0, 1):
        out["err_unused"] = 1
        return out
    addr = bank * (3 ** 7) + sum(ts[i] * (3 ** i) for i in range(7))
    out.update(classify_addr(addr))
    if out["valid"]:
        out["dense13"] = divmod(addr, 729)[0] * 720 + addr % 729
    return out


def decode13(code):
    """13b 压缩：dense = axis*720+rank ∈ [0,4319] 有效；4320..8191 未用。"""
    out = empty_out()
    if code < 0 or code >= isa.CSR_SPACE:
        out["err_unused"] = 1
        return out
    axis, rank = divmod(code, isa.CSR_VALID_PER_AXIS)
    addr = axis * isa.CSR_AXIS_SPAN + rank
    out.update(classify_addr(addr))
    out["dense13"] = code
    return out


def code_to_addr15(code):
    bank = (code >> 14) & 1
    ts = [(code >> (2 * i)) & 3 for i in range(7)]
    if any(t == 3 for t in ts):
        return None
    return bank * (3 ** 7) + sum(ts[i] * (3 ** i) for i in range(7))


def addr_to_code15(addr):
    ds = trits_of_addr(addr)
    bank, t6, t5, t4, t3, t2, t1, t0 = ds
    ts = [t0, t1, t2, t3, t4, t5, t6]
    code = bank << 14
    for i, t in enumerate(ts):
        code |= t << (2 * i)
    return code


def addr_to_code16(addr):
    return addr_to_code15(addr)  # 15b 的 bit14..0 恰是 16b 的低 15 bit，t7=bank


def addr_to_code13(addr):
    axis, rank = divmod(addr, 729)
    return axis * 720 + rank


def expected_row(mode, code):
    if mode == "15b":
        return decode15(code)
    if mode == "16b":
        return decode16(code)
    return decode13(code)


def code_range(mode):
    return {"15b": 1 << 15, "16b": 1 << 16, "13b": 1 << 13}[mode]


def smoke_codes(mode):
    """少量代表性编码：边界/标准 CSR/全部 54 空洞/11 物理非法/未用。"""
    addrs = {0, 1, 719, 720, 728, 729, 1448, 1449, 1457, 1458, 2177, 2178,
             2186, 2187, 2906, 2907, 2915, 2916, 3635, 3636, 3644, 3645,
             4364, 4365, 4373, 0x143, 0x300, 0x301, 0xB00, 0xC00, 0xF14,
             0x1000}
    holes = [a for a in range(isa.CSR_RAW_SPACE) if not isa.csr_topology_ok(a)]
    addrs.update(holes)
    if mode == "13b":
        codes = {0, 1, 719, 720, 4319, 4320, 8191}
        codes.update(addr_to_code13(a) for a in addrs)
        return sorted(c for c in codes if 0 <= c < (1 << 13))
    codes = set()
    for a in addrs:
        codes.add(addr_to_code15(a) if mode == "15b" else addr_to_code16(a))
    # 物理 11：对每个 trit 位置注入 11（t0..t6；16b 还含 t7）
    for i in range(8 if mode == "16b" else 7):
        for base in (addr_to_code15(0), addr_to_code15(0x300)):
            codes.add(base | (3 << (2 * i)))
    if mode == "16b":
        # t7=2 未用（低 7 trit 合法）
        codes.add((2 << 14) | addr_to_code15(0x300))
        codes.add((2 << 14) | addr_to_code15(0))
    return sorted(c for c in codes if 0 <= c < code_range(mode))


def cmd_gen(args):
    codes = smoke_codes(args.mode) if args.smoke else range(code_range(args.mode))
    outpath = args.out
    if outpath == "-":
        f = sys.stdout
        close = False
    else:
        os.makedirs(os.path.dirname(os.path.abspath(outpath)), exist_ok=True)
        f = open(outpath, "w", newline="", encoding="utf-8")
        close = True
    try:
        w = csv.DictWriter(f, fieldnames=GEN_COLS, lineterminator="\n")
        w.writeheader()
        n = 0
        for code in codes:
            e = expected_row(args.mode, code)
            row = {"code_hex": "0x%04x" % code, "code_dec": code}
            for k in OUT_COLS:
                row[k] = e.get(k, "")
            row["addr"] = ""
            row["axis"] = ""
            row["rank"] = ""
            if args.mode != "13b":
                addr = code_to_addr15(code) if args.mode == "15b" else (
                    (code_to_addr15(code & 0x7fff)
                     if ((code >> 14) & 3) in (0, 1) else None))
                if addr is not None and e["valid"]:
                    row["addr"] = addr
                    row["axis"], row["rank"] = divmod(addr, 729)
            elif e["valid"]:
                a = divmod(code, 720)[0] * 729 + code % 720
                row["addr"] = a
                row["axis"], row["rank"] = divmod(a, 729)
            row["dense13"] = e.get("dense13", "")
            w.writerow(row)
            n += 1
    finally:
        if close:
            f.close()
    print("generated %d rows (%s%s) -> %s" %
          (n, args.mode, ", smoke" if args.smoke else ", full", outpath))
    return 0


def parse_bool(v):
    s = str(v).strip().lower()
    if s in ("1", "true", "yes", "y"):
        return 1
    if s in ("0", "false", "no", "n", "", "x", "-"):
        return 0
    return int(s)


def read_csv(path):
    with open(path, newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def code_key(row):
    if "code_hex" in row and row["code_hex"].strip():
        return int(row["code_hex"], 0)
    if "code_dec" in row and row["code_dec"].strip():
        return int(row["code_dec"], 0)
    raise ValueError("CSV 行缺少 code_hex/code_dec")


def cmd_check(args):
    exp_rows = read_csv(args.expected)
    dut_rows = read_csv(args.dut)
    exp = {}
    for r in exp_rows:
        exp[code_key(r)] = r
    dut = {}
    for r in dut_rows:
        k = code_key(r)
        if k in dut:
            print("FAIL duplicate DUT code 0x%x" % k)
            return 1
        dut[k] = r
    missing = sorted(set(exp) - set(dut))
    extra = sorted(set(dut) - set(exp))
    bad = []
    for k in sorted(exp):
        if k not in dut:
            continue
        e, d = exp[k], dut[k]
        for col in OUT_COLS:
            if col not in d or d[col] is None or str(d[col]).strip() == "":
                # 错误态下 row/col 允许空（检查器只在 valid=1 时要求 row/col 精确）
                if col in ("row", "col") and parse_bool(e.get("valid", 0)) == 0:
                    continue
                bad.append((k, col, "missing_col"))
                continue
            ev = parse_bool(e[col]) if col != "row" and col != "col" else str(e[col]).strip()
            dv = parse_bool(d[col]) if col != "row" and col != "col" else str(d[col]).strip()
            if col in ("row", "col") and parse_bool(e.get("valid", 0)) == 0:
                continue
            if str(ev) != str(dv):
                bad.append((k, col, "expected=%r got=%r" % (ev, dv)))
    ok = not missing and not extra and not bad
    print("check mode=%s expected=%d dut=%d missing=%d extra=%d mismatches=%d" %
          (args.mode, len(exp), len(dut), len(missing), len(extra), len(bad)))
    if missing:
        print("  missing sample:", ["0x%x" % x for x in missing[:8]])
    if extra:
        print("  extra sample:", ["0x%x" % x for x in extra[:8]])
    for b in bad[:20]:
        print("  mismatch code=0x%x col=%s %s" % b)
    print("FPGA_4320_CHECK %s" % ("OK" if ok else "FAIL"))
    return 0 if ok else 1


def cmd_selftest(args):
    # 15b 全量
    n = 0
    valid = holes = phys = unused = 0
    pairs = set()
    for c in range(1 << 15):
        e = decode15(c)
        n += 1
        if e["phys11"]:
            phys += 1
        else:
            if e["valid"]:
                valid += 1
                pairs.add((int(e["row"]), int(e["col"])))
            elif e["err_topo54"]:
                holes += 1
            if e["err_unused"]:
                unused += 1
    assert n == 32768, n
    assert (valid, holes, phys, unused) == (4320, 54, 28394, 0), (valid, holes, phys, unused)
    assert len(pairs) == 4320
    # 16b 全量
    v16 = h16 = p16 = u16 = 0
    for c in range(1 << 16):
        e = decode16(c)
        if e["phys11"]:
            p16 += 1
        elif e["valid"]:
            v16 += 1
        elif e["err_topo54"]:
            h16 += 1
        if e["err_unused"]:
            u16 += 1
    assert (v16, h16, p16, u16) == (4320, 54, 58975, 2187), (v16, h16, p16, u16)
    # 13b 全量
    v13 = u13 = 0
    for c in range(1 << 13):
        e = decode13(c)
        if e["valid"]:
            v13 += 1
        if e["err_unused"]:
            u13 += 1
    assert (v13, u13) == (4320, 3872), (v13, u13)
    # 15b 语义等价：每个有效语义地址的 15b 编码回解一致
    for a in range(4374):
        c = addr_to_code15(a)
        e = decode15(c)
        assert e["valid"] == int(isa.csr_topology_ok(a))
        if e["valid"]:
            assert (int(e["row"]), int(e["col"])) == hw_row_col(a)
            assert addr_to_code13(a) == divmod(a, 729)[0] * 720 + a % 729
    # 负控制：a%81==80 规则会撞标准 stval=0x143，而正确规则下 0x143 有效
    assert 0x143 % 81 == 80 and isa.csr_topology_ok(0x143)
    print("FPGA_4320_SELFTEST OK: 15b valid=%d holes=%d phys11=%d; "
          "16b valid=%d holes=%d phys11=%d unused=%d; "
          "13b valid=%d unused=%d" %
          (valid, holes, phys, v16, h16, p16, u16, v13, u13))
    return 0


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("gen")
    g.add_argument("--mode", choices=["15b", "16b", "13b"], required=True)
    g.add_argument("--out", required=True)
    g.add_argument("--smoke", action="store_true")
    g.set_defaults(fn=cmd_gen)
    c = sub.add_parser("check")
    c.add_argument("--mode", choices=["15b", "16b", "13b"], required=True)
    c.add_argument("--expected", required=True)
    c.add_argument("--dut", required=True)
    c.set_defaults(fn=cmd_check)
    s = sub.add_parser("selftest")
    s.set_defaults(fn=cmd_selftest)
    args = ap.parse_args()
    return args.fn(args)


if __name__ == "__main__":
    sys.exit(main())
