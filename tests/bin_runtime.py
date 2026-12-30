#!/usr/bin/env python3
"""B1.0 二进制值运行时差分：tri-tcc guest vs Python 二进制语义。

`cc/bin.c` 在 45-trit 字上实现 8/16/32/64-bit 二进制
加/减/乘/位运算/移位/比较。本套件生成边界+随机用例，guest 逐结果
输出 9-tryte 字，Python 按 2^n 二进制语义计算期望，逐项比较。
"""
import os
import random
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIB = os.path.join(ROOT, "cc", "bin.c")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

# ADR-01 v2 词域口径（lead 裁决 2026-12-30）：3^40-1 < 2^64，n=64 项的
# 字面量（2^64-1 族）超出 40-trit 单词承载，编译期诚实拒绝——与
# binint_dialect 的 wide64/div_u64/mod_u64 REJECT 同款；n=64 跨字承载重
# 推导已立项（docs/P0-1-binary-c-model.md S2）。差分面收敛 n<=32。
WIDTHS = (8, 16, 32)
OPS = ("add", "sub", "mul", "udiv", "umod", "sdiv", "smod",
       "and", "or", "xor", "not", "shl", "shr", "sar", "eq", "cmpu",
       "cmps")
DECL = """
int write(int, const void *, int);
unsigned long __bin_add(unsigned long, unsigned long, int);
unsigned long __bin_sub(unsigned long, unsigned long, int);
unsigned long __bin_mul(unsigned long, unsigned long, int);
unsigned long __bin_udiv(unsigned long, unsigned long, int);
unsigned long __bin_umod(unsigned long, unsigned long, int);
unsigned long __bin_sdiv(unsigned long, unsigned long, int);
unsigned long __bin_smod(unsigned long, unsigned long, int);
unsigned long __bin_and(unsigned long, unsigned long, int);
unsigned long __bin_or (unsigned long, unsigned long, int);
unsigned long __bin_xor(unsigned long, unsigned long, int);
unsigned long __bin_not(unsigned long, int);
unsigned long __bin_shl(unsigned long, int, int);
unsigned long __bin_shr(unsigned long, int, int);
unsigned long __bin_sar(unsigned long, int, int);
int __bin_eq(unsigned long, unsigned long, int);
int __bin_cmpu(unsigned long, unsigned long, int);
int __bin_cmps(unsigned long, unsigned long, int);
"""


def cases(n, rng):
    m = 1 << n
    h = m >> 1
    vals = [0, 1, 2, 3, m - 1, m - 2, h, h - 1, h + 1,
            rng.randrange(m), rng.randrange(m), rng.randrange(m)]
    out = []
    for i, a in enumerate(vals):
        b = vals[(i * 5 + 3) % len(vals)]
        k = (0, 1, n // 2, n - 1, n)[i % 5]
        out.append((a, b, k))
    return out


def expect(op, a, b, k, n):
    m = 1 << n
    h = m >> 1
    if op == "add":
        return (a + b) % m
    if op == "sub":
        return (a - b) % m
    if op == "mul":
        return (a * b) % m
    if op in ("udiv", "umod", "sdiv", "smod"):
        if b % m == 0:
            return 0
        if op == "udiv":
            return (a // b) % m
        if op == "umod":
            return (a % b) % m
        sa = a - m if a >= h else a
        sb = b - m if b >= h else b
        q = abs(sa) // abs(sb)
        if (sa < 0) != (sb < 0):
            q = -q
        r = sa - sb * q
        return (q if op == "sdiv" else r) % m
    if op == "and":
        return a & b
    if op == "or":
        return a | b
    if op == "xor":
        return a ^ b
    if op == "not":
        return (m - 1) - a
    if op == "shl":
        return 0 if k >= n else (a << k) % m
    if op == "shr":
        return 0 if k >= n else a >> k
    if op == "sar":
        sa = a - m if a >= h else a
        q = -1 if (sa < 0 and k >= n) else (0 if k >= n else sa >> k)
        return q % m
    if op == "eq":
        return 1 if (a % m) == (b % m) else 0
    if op == "cmpu":
        return 1 if a < b else 0
    if op == "cmps":
        sa = a - m if a >= h else a
        sb = b - m if b >= h else b
        return 1 if sa < sb else 0
    raise AssertionError(op)


def gen_src(table):
    lines = [DECL, "int main(void){"]
    total = sum(len(v) for v in table.values()) * len(OPS)
    lines.append(f"unsigned char out[{total * 9}]; int pos=0; int i;")
    for n, rows in table.items():
        lines.append(f"{{ unsigned long A[{len(rows)}],B[{len(rows)}];"
                     f" int K[{len(rows)}];")
        lines.append("  " + " ".join(f"A[{i}]={a}UL; B[{i}]={b}UL; K[{i}]={k};"
                                     for i, (a, b, k) in enumerate(rows)))
        lines.append(f"  for(i=0;i<{len(rows)};i++){{")
        lines.append("    unsigned long r[17];")
        lines.append("    r[0]=__bin_add(A[i],B[i],%d);" % n)
        lines.append("    r[1]=__bin_sub(A[i],B[i],%d);" % n)
        lines.append("    r[2]=__bin_mul(A[i],B[i],%d);" % n)
        lines.append("    r[3]=__bin_udiv(A[i],B[i],%d);" % n)
        lines.append("    r[4]=__bin_umod(A[i],B[i],%d);" % n)
        lines.append("    r[5]=__bin_sdiv(A[i],B[i],%d);" % n)
        lines.append("    r[6]=__bin_smod(A[i],B[i],%d);" % n)
        lines.append("    r[7]=__bin_and(A[i],B[i],%d);" % n)
        lines.append("    r[8]=__bin_or (A[i],B[i],%d);" % n)
        lines.append("    r[9]=__bin_xor(A[i],B[i],%d);" % n)
        lines.append("    r[10]=__bin_not(A[i],%d);" % n)
        lines.append("    r[11]=__bin_shl(A[i],K[i],%d);" % n)
        lines.append("    r[12]=__bin_shr(A[i],K[i],%d);" % n)
        lines.append("    r[13]=__bin_sar(A[i],K[i],%d);" % n)
        lines.append("    r[14]=__bin_eq(A[i],B[i],%d);" % n)
        lines.append("    r[15]=__bin_cmpu(A[i],B[i],%d);" % n)
        lines.append("    r[16]=__bin_cmps(A[i],B[i],%d);" % n)
        lines.append("    { int j,k; for(j=0;j<17;j++){"
                     " unsigned long v=r[j];"
                     " for(k=0;k<9;k++){ out[pos++]=v%243; v/=243; } } }")
        lines.append("  } }")
    lines.append("  write(1,out,pos); return 0; }")
    return "\n".join(lines)


def main():
    rng = random.Random(20261201)
    table = {n: cases(n, rng) for n in WIDTHS}
    d = _bootstrap.run_dir()
    src = os.path.join(d, "bin_rt.c")
    trv = os.path.join(d, "bin_rt.trv")
    with open(src, "w") as fp:
        fp.write(gen_src(table))
    cmd = ([TCC] + CFLAGS + [os.path.relpath(src, ROOT),
           os.path.relpath(LIB, ROOT),
           "cpp/c/port_tcc/syscall_shim.c",
           "-o", os.path.relpath(trv, ROOT)])
    c = subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT,
                       timeout=300)
    if c.returncode != 0:
        print("FAIL compile:", c.stderr.strip()[-300:])
        return 1
    v = subprocess.run([VM, trv], capture_output=True, timeout=300)
    if v.returncode != 0:
        print("FAIL vm rc", v.returncode, v.stderr[-200:])
        return 1
    data = v.stdout
    exp = []
    for n in WIDTHS:
        for a, b, k in table[n]:
            for op in OPS:
                exp.append(expect(op, a, b, k, n))
    if len(data) != len(exp) * 9:
        print(f"FAIL length: got {len(data)} want {len(exp)*9}")
        return 1
    bad = 0
    for i, want in enumerate(exp):
        got = sum(data[i * 9 + j] * 243 ** j for j in range(9))
        if got != want:
            bad += 1
            if bad <= 8:
                print(f"FAIL #{i}: got={got} want={want}")
    print(f"B1.0 二进制运行时差分：{len(exp)-bad}/{len(exp)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
