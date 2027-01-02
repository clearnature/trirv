#!/usr/bin/env python3
"""ADR-64：CSR 地址编码改用 4320D 信息轨道域（6 轴 × 720，ECC 拓扑冗余 54）。

数学依据（/data/work/discrete-mathematics，只读形式化证明）：
  - Sovereign.Algebra.Holographic.4320D：4320 = 2×12×36×5，且 729×6−54=4320，
    其中 54=27×2 为规范群 |(C₃)³⋊C₂|；
  - Sovereign.Application.Geometry.ProjectiveOrbit：total-yao-space=729×6=4374，
    shao-yong-identity : 729*6 ∸ 54 ≡ 4320；
  - Sovereign.Synthesis.Combinatorics.BurnsideT6：yao-4320（4320 是独立信息维度，
    不是 Burnside 轨道条数；实际轨道划分为 14 条）；
  - Sovereign.Algebra.Analytic.SpecialValues：fact-6 : 720 ≡ 720（6!）。

ISA 口径（与 isa/isa.py 的 csr_topology / csr_topology_ok 同源）：
  原始域 2×3^7 = 4374 = 6×729（6 结构轴 × T⁶）；
  每轴 0..719 = 6! 个唯一因果序列（主循环 720×6=4320），
  每轴 720..728 = 9 个、共 6×9=54 个 ECC 拓扑冗余（非法地址）；
  轴 0..2 在低区 0..2186，轴 3..5 在高区 2187..4373；有效地址共 4320。
"""
import csv
import itertools
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import asm
import isa
import vm


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CVM = os.environ.get("TRIRV_VM_BIN", os.path.join(ROOT, "vm", "bin", "trirv_vm"))

passed = 0
failed = 0


def check(name, ok, detail=""):
    global passed, failed
    if ok:
        passed += 1
        print("PASS %-46s %s" % (name, detail))
    else:
        failed += 1
        print("FAIL %-46s %s" % (name, detail))


def write_trv1(path, prog):
    buf = bytearray(b"TRV1")
    buf += struct.pack("<III", 1, len(prog), 0)
    for raw in prog:
        buf += struct.pack("<I", raw & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(buf)


def run_py(prog):
    cpu = vm.create_vm("tri_rv40g", prog)
    cpu.run(max_steps=100)
    return cpu


def run_cvm(prog):
    fd, path = tempfile.mkstemp(prefix="csr_4320_", suffix=".trv")
    os.close(fd)
    try:
        write_trv1(path, prog)
        r = subprocess.run([CVM, "--target", "tri_rv40g", path, "/dev/null"],
                           capture_output=True, timeout=20)
        return r.returncode
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass


def build_trap_prog(bad_inst):
    e = isa.encode
    c = isa.CSR
    return [
        e("ADDI", rd=1, rs1=0, imm=24),          # mtvec = slot 6 × 4
        e("CSRRW", rd=0, rs1=1, imm=c["mtvec"]),
        bad_inst,                                 # 槽 2：应陷入
        e("ADDI", rd=10, rs1=0, imm=7),           # 不陷：exit 7
        e("ADDI", rd=17, rs1=0, imm=93),
        e("ECALL"),
        e("ADDI", rd=10, rs1=0, imm=1),           # 槽 6：陷阱 handler exit 1
        e("ADDI", rd=17, rs1=0, imm=93),
        e("ECALL"),
    ]


def test_cc_object_csr():
    """C 编译器 .trvo 对象输入的 CSR 地址同样走 ADR-64 拓扑校验。"""
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = tempfile.mkdtemp(prefix="cc_csr4320_")
    try:
        for tag, line, want_ok in (
                ("valid", "LINE CSRRW x1, x2, 768", True),
                ("bad", "LINE CSRRW x1, x2, 720", False)):
            lib = os.path.join(d, tag + ".trvo")
            main = os.path.join(d, tag + ".c")
            out = os.path.join(d, tag + ".trv")
            open(lib, "w", encoding="utf-8").write(
                "TRVO 1\nFUNC tf 0\n" + line + "\nLINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
            open(main, "w", encoding="utf-8").write(
                "int tf(void);\nint main(void){ return tf(); }\n")
            r = subprocess.run([cc, main, out, "-l", lib],
                               capture_output=True, text=True, timeout=120)
            if want_ok:
                check("C 编译器 .trvo 有效 CSR 地址可编译", r.returncode == 0,
                      (r.stderr or r.stdout)[-200:])
            else:
                check("C 编译器 .trvo ECC 冗余 CSR 地址硬失败（rc=3）",
                      r.returncode == 3 and "ECC 拓扑冗余" in r.stderr,
                      "rc=%d %s" % (r.returncode, (r.stderr or "")[-200:]))
    finally:
        shutil.rmtree(d, ignore_errors=True)


def test_fpga_tool():
    """FPGA 验证工具不能是空壳：selftest、smoke 检查通过、变异 DUT 必红。"""
    tool = os.path.join(ROOT, "tools", "fpga_4320_verify.py")
    r = subprocess.run([sys.executable, tool, "selftest"],
                       capture_output=True, text=True, timeout=120)
    check("FPGA 验证工具 selftest", r.returncode == 0 and
          "FPGA_4320_SELFTEST OK" in r.stdout, (r.stderr or r.stdout)[-200:])
    d = tempfile.mkdtemp(prefix="fpga4320_")
    try:
        vec = os.path.join(d, "smoke15.csv")
        bad = os.path.join(d, "bad15.csv")
        g = subprocess.run([sys.executable, tool, "gen", "--mode", "15b",
                            "--smoke", "--out", vec],
                           capture_output=True, text=True, timeout=120)
        chk = subprocess.run([sys.executable, tool, "check", "--mode", "15b",
                              "--expected", vec, "--dut", vec],
                             capture_output=True, text=True, timeout=120)
        check("FPGA 验证工具 smoke 生成/检查通过",
              g.returncode == 0 and chk.returncode == 0 and
              "FPGA_4320_CHECK OK" in chk.stdout,
              (chk.stderr or chk.stdout)[-200:])
        with open(vec, newline="", encoding="utf-8") as f:
            rows = list(csv.DictReader(f))
        for row in rows:
            if row["valid"] == "1":
                row["row"] = "99"
                break
        with open(bad, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0].keys()), lineterminator="\n")
            w.writeheader()
            w.writerows(rows)
        neg = subprocess.run([sys.executable, tool, "check", "--mode", "15b",
                              "--expected", vec, "--dut", bad],
                             capture_output=True, text=True, timeout=120)
        check("FPGA 验证工具负面控制能红",
              neg.returncode != 0 and "FPGA_4320_CHECK FAIL" in neg.stdout,
              (neg.stderr or neg.stdout)[-200:])
    finally:
        shutil.rmtree(d, ignore_errors=True)


def main():
    # ---- A. 4320 的数学分解与六轴/6! 映射 ----
    check("6! = 720", len(list(itertools.permutations(range(6)))) == 720)
    check("6 × 6! = 4320（主循环）", 6 * 720 == 4320)
    check("729×6 = 4374 原始域",
          729 * 6 == 4374 == isa.CSR_RAW_SPACE)
    check("4374 − 54 = 4320（ECC 拓扑冗余）",
          4374 - 54 == 4320 == isa.CSR_SPACE)
    check("54 = 6×9 = 27×2", 6 * 9 == 27 * 2 == 54 == isa.CSR_ECC_REDUNDANCY)
    check("4320 = 2×12×3×12×5",
          2 * 12 * 3 * 12 * 5 == 4320)
    check("4320 = 2×12×36×5（4320D 主分解）",
          2 * 12 * 36 * 5 == 4320)

    # ---- A2. 层级分离：原生三进制 / 2b/t 物理层 / VM 软核 ----
    # D3=A：语义层是 7 trit × 2 bank = 4374；8 trit = 2b/t 硬核容器，不是语义地址域。
    # 5 个数不混：65536（16b 全串）/ 6561（3^8 合法三进制串）/ 4374（语义原域）
    # / 4320（语义有效）/ 54（ECC 拓扑冗余）。
    check("语义层：7 trit × 2 bank = 4374 = 4320+54",
          2 * 3 ** 7 == 4374 == 4320 + 54)
    check("15b 直驱（1b bank+7×2b/t）：32768 全串 / 4374 原域 / 4320 有效",
          2 ** 15 == 32768 and 2 * 3 ** 7 == 4374 and 4320 + 54 == 4374 and
          32768 - 4374 == 28394)
    check("15b：态利用率 13.18%，信息效率 log2(4320)/15 ≈ 80.51%",
          abs(4320 / 32768 - 0.1318359375) < 1e-12 and
          abs(math.log2(4320) / 15 - 0.8051210398033888) < 1e-10)
    check("13b 压缩：8192 全串 / 4320 有效 / 3872 未用",
          2 ** 13 == 8192 and 8192 - 4320 == 3872)
    check("13b：态利用率 52.73%，信息效率 log2(4320)/13 ≈ 92.90%",
          abs(4320 / 8192 - 0.52734375) < 1e-12 and
          abs(math.log2(4320) / 13 - 0.9289858151577562) < 1e-10)
    check("路线 B：13b dense 0..4095→bank0（4096 有效）、4096..4319→bank1（224 有效）、4320..8191 非法（3872）",
          4096 + 224 == 4320 and 4320 - 4096 == 224 and 8192 - 4320 == 3872)
    check("路线 B：bank1 512 深度 = 224 有效 + 288 空余；4320..4607 空余 288 + 4608..8191 超界 3584 = 3872",
          512 - 224 == 288 and 4608 - 4320 == 288 and 8192 - 4608 == 3584 and
          288 + 3584 == 3872)
    check("Tang Mega 138K：340 块×18Kb=6120Kb；4320×64bit=276480bit；18 块=331776bit=5.29%",
          340 * 18432 == 6120 * 1024 and 4320 * 64 == 276480 and
          18 * 18432 == 331776 and abs(18 / 340 - 0.052941176470588235) < 1e-12 and
          340 // 2 == 170)
    check("路线 B 块映射：4096+512=4608（含 288 空余）、16+2=18 块；9×512=4608、9×2=18 块；等效 9 块 BRAM36K",
          4096 + 512 == 4608 and 4608 - 4320 == 288 and 2 * 8 + 2 == 18 and 9 * 512 == 4608 and
          9 * 2 == 18 and 18 * 18432 == 9 * 36864)
    check("B-SRAM 9-bit 宽：8×9=72bit（64 数据+8 余量）；base-243 64bit 与 2b/t 80bit 分开",
          8 * 9 == 72 and 72 - 64 == 8 and 4320 * 64 == 276480 and
          4320 * 80 == 345600 and (345600 + 18431) // 18432 == 19)
    # 2b/t 物理层 8 trit=16 bit 容器：65536 个 2-bit 串中 3^8=6561 合法、
    # 58975 含 11；这是位串合法率 10.01%，不是信息效率。
    check("2b/t 16b 容器：65536 全串 / 6561 合法 / 58975 含 11",
          2 ** 16 == 65536 and 3 ** 8 == 6561 and 65536 - 6561 == 58975)
    check("2b/t 位串合法率 ≈ 10.01%（6561 个合法串，非信息效率）",
          abs((3 ** 8) / (2 ** 16) - 0.1001129150390625) < 1e-12)
    check("4320 在 16b 2b/t 中信息效率 ≈ 75.48%，态利用率 6.59%",
          abs(math.log2(4320) / 16 - 0.7548009748) < 1e-9 and
          abs(4320 / 65536 - 0.06591796875) < 1e-12)
    check("8 trit 全值域 6561 在 16b 中信息效率 ≈ 79.25%（8·log2(3)/16）",
          abs(8 * math.log2(3) / 16 - 0.792481250360578) < 1e-12)

    # 硬件 54×80 矩阵：row=(bank,t6,t1,t0)，col=(t5,t4,t3,t2)；col==80 ⟺ 54 冗余。
    def trits8(addr):
        ds = []
        for _ in range(8):
            ds.append(addr % 3)
            addr //= 3
        return list(reversed(ds))          # bank,t6,t5,t4,t3,t2,t1,t0

    pairs = set()
    for a in range(4374):
        d = trits8(a)
        bank, t6, t5, t4, t3, t2, t1, t0 = d
        row = ((bank * 3 + t6) * 3 + t1) * 3 + t0
        col = ((t5 * 3 + t4) * 3 + t3) * 3 + t2
        if isa.csr_topology_ok(a):
            pairs.add((row, col))
    check("54×80：4320 个有效地址 ↔ 4320 个唯一 (row,col)，无死单元",
          len(pairs) == 4320 and all(0 <= r < 54 and 0 <= c < 80 for r, c in pairs))

    def hw_col(addr):
        d = trits8(addr)
        return ((d[2] * 3 + d[3]) * 3 + d[4]) * 3 + d[5]

    check("54×80：col==80 ⟺ addr%729≥720（54 个 ECC 拓扑冗余）",
          all((hw_col(a) == 80) == (not isa.csr_topology_ok(a))
              for a in range(4374)))
    check("54×80 必须线序置换：a%81==80 会撞标准 stval=0x143",
          0x143 % 81 == 80 and isa.csr_topology_ok(0x143))
    # 当前 VM 是软核执行载体：只做 ISA 语义层 4320 校验；不建模 2b/t。
    check("当前 VM 软核不建模 2b/t（仅语义层计数；无 11 陷阱实现）",
          not hasattr(isa, "trit_2b_encode") and
          not hasattr(vm.VM, "_trap_2bt"))

    perms = list(itertools.permutations(range(6)))
    valid = set()
    for axis in range(isa.CSR_AXIS_COUNT):
        for rank in range(isa.CSR_VALID_PER_AXIS):
            addr = axis * isa.CSR_AXIS_SPAN + rank
            if isa.csr_topology(addr) == (axis, rank):
                valid.add(addr)
    holes = {axis * isa.CSR_AXIS_SPAN + rank
             for axis in range(isa.CSR_AXIS_COUNT)
             for rank in range(isa.CSR_VALID_PER_AXIS, isa.CSR_AXIS_SPAN)}
    check("有效地址集合 = 4320", len(valid) == 4320)
    check("ECC 拓扑冗余空洞 = 54", len(holes) == 54)
    check("有效 ∪ 冗余 = 原始 4374、互不相交",
          valid | holes == set(range(4374)) and not (valid & holes))
    check("低/高区各 3 轴 × 720 = 2160",
          sum(a < 2187 for a in valid) == 2160 and
          sum(a >= 2187 for a in valid) == 2160)
    check("每个轴恰 720 个有效、9 个冗余",
          all(sum(a // 729 == ax for a in valid) == 720 and
              sum(a // 729 == ax for a in holes) == 9 for ax in range(6)))
    check("6! 全排列逐个落为轴内 rank 0..719",
          all(isa.csr_topology(axis * 729 + i) == (axis, i)
              for axis in range(6) for i in range(720)) and
          len(perms) == 720)
    check("空洞边界：720..728 + 每 729 步进",
          all((a % 729) >= 720 for a in holes) and
          all(isa.csr_topology(a) is None for a in holes))
    check("轴 0..2 低区 / 轴 3..5 高区",
          all(isa.csr_topology(ax * 729) == (ax, 0) for ax in range(6)) and
          all((ax * 729 < 2187) == (ax < 3) for ax in range(6)))

    std = [0x001, 0x002, 0x003, 0x100, 0x104, 0x105, 0x106,
           0x140, 0x141, 0x142, 0x143, 0x144, 0x180,
           0x300, 0x301, 0x304, 0x305, 0x340, 0x341, 0x342, 0x343, 0x344,
           0xB00, 0xB02, 0xC00, 0xC01, 0xC02,
           0xF11, 0xF12, 0xF13, 0xF14, 0x1000, 0x1001]
    check("标准/已实现 CSR 地址均在有效域",
          all(isa.csr_topology_ok(a) for a in std + list(isa.CSR.values())))
    check("全 54 个 ECC 冗余地址均非法",
          all(not isa.csr_topology_ok(a) for a in holes))
    std_ranges = [(0x001, 0x003), (0x100, 0x18F), (0x200, 0x28F),
                  (0x300, 0x34F), (0x3A0, 0x3EF), (0x600, 0x68F),
                  (0x700, 0x7BF), (0xB00, 0xB1F), (0xB80, 0xB9F),
                  (0xC00, 0xC1F), (0xC80, 0xC9F), (0xF11, 0xF15)]
    check("54 个 ECC 空洞与 12 段标准/常用 CSR 块 0 冲突",
          all(not any(lo <= a <= hi for a in holes) for lo, hi in std_ranges))

    # ---- B. 汇编器：有效地址自动选区，ECC 冗余/越界诚实拒绝 ----
    asm_ok = True
    asm_detail = ""
    for a in [0, 719, 729, 1448, 1458, 2177, 2187, 2906, 2916, 3635,
              3645, 4364, 0x300, 0x305, 0xB00, 0xC00, 0xF14, 0x1000, 0x1001]:
        words, _ = asm.assemble("CSRRW x1, x2, %d" % a)
        d = isa.decode(words[0])
        if a < 2187:
            ok = d["inst"] == "CSRRW" and d["imm"] == a
        else:
            ok = d["inst"] == "CSRRW.H" and d["imm"] == a - 2187
        if not ok:
            asm_ok = False
            asm_detail = "addr=%d -> %s imm=%s" % (a, d["inst"], d.get("imm"))
            break
    check("汇编器有效边界（低区/高区/标准号）编码正确", asm_ok, asm_detail)

    bad_asm = []
    for a in sorted(holes):
        for text in ("CSRRW x1, x2, %d" % a, "CSRRW.H x1, x2, %d" % a):
            try:
                asm.assemble(text)
                bad_asm.append((a, text))
            except ValueError:
                pass
    check("汇编器拒绝全部 54 个 ECC 冗余地址（两种写法）",
          not bad_asm, bad_asm[:2])
    bad_range = []
    for a in (4374, 4375, 5000, 1594322):
        try:
            asm.assemble("CSRRW x1, x2, %d" % a)
            bad_range.append(a)
        except ValueError:
            pass
    check("汇编器拒绝原始域外地址（≥4374）", not bad_range, bad_range)

    # ---- B2. C 编译器 .trvo 对象输入（文本 CSR 行） ----
    test_cc_object_csr()

    # ---- B3. FPGA 验证工具/黄金向量工具自检 ----
    test_fpga_tool()

    # ---- C. 双 VM：有效地址不误陷；ECC 冗余地址触发 CAUSE_ILLEGAL ----
    if not os.path.isfile(CVM):
        check("CVM 二进制存在", False, CVM)
    else:
        # 有效地址：719（低区轴0末）、4364（高区轴5末）、0xF14 高区 mhartid
        good = [
            ("低区 719", isa.encode("CSRRS", rd=10, rs1=0, imm=719)),
            ("低区 0x300", isa.encode("CSRRS", rd=10, rs1=0, imm=0x300)),
            ("高区 4364", isa.encode("CSRRS.H", rd=10, rs1=0, imm=4364 - 2187)),
            ("高区 0xF14", isa.encode("CSRRS.H", rd=10, rs1=0, imm=0xF14 - 2187)),
        ]
        for tag, inst in good:
            prog = build_trap_prog(inst)
            py = run_py(prog)
            ce = run_cvm(prog)
            check("有效地址不误陷 %s（PyVM/CVM）" % tag,
                  (py.exit_code & 0xFF) == 7 and ce == 7,
                  "py=%d c=%d" % (py.exit_code & 0xFF, ce))

        bad = [
            ("低区 720（轴0 rank720）", isa.encode("CSRRS", rd=10, rs1=0, imm=720)),
            ("低区 2186（轴2 rank728）", isa.encode("CSRRS", rd=10, rs1=0, imm=2186)),
            ("高区 2907（轴3 rank720）", isa.encode("CSRRS.H", rd=10, rs1=0, imm=2907 - 2187)),
            ("高区 3636（轴4 rank720）", isa.encode("CSRRS.H", rd=10, rs1=0, imm=3636 - 2187)),
            ("高区 4373（轴5 rank728）", isa.encode("CSRRS.H", rd=10, rs1=0, imm=4373 - 2187)),
        ]
        for tag, inst in bad:
            prog = build_trap_prog(inst)
            py = run_py(prog)
            ce = run_cvm(prog)
            check("ECC 冗余地址陷入 %s（PyVM/CVM）" % tag,
                  (py.exit_code & 0xFF) == 1 and ce == 1 and
                  py.trap_log and py.trap_log[0][0] == isa.CAUSE_ILLEGAL,
                  "py=%d c=%d" % (py.exit_code & 0xFF, ce))

    print("CSR_4320 %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
