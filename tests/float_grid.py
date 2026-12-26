#!/usr/bin/env python3
"""TF45 全域网格矩阵对拍（T5 / F5，ADR-56 P3）。

与 float_arith_fuzz.py 的区别：后者是 3000 对随机正规数；本套件是
**结构化网格**，覆盖 ROADMAP T5 要求的五类边界：极小/极大指数差、边界舍入、
连续累乘、符号翻转、正规数极小值。全部限正规数域（E∈[1,max_exp)），
不含 E=0 次正规——那是 tf_sqrt j<0 防御支（已按 ADR-56 销项，预言机与实现
同支同构用 double），不在本套件的对拍范围。

C harness 直接 include float.h（不经 TRV 指令层），输出各运算 raw；
Python 端 float.py 的 f_add/f_mul/f_div/f_sqrt/f_cmp 逐一期望值对拍。
期望值是 raw 整数（「禁 double 作期望值来源」成立）；oracle 内部 mant 用
host double 是分离表示设计（文件头第 4 行），不动。

红自证：--red 注入一个「把某条对拍期望值改 1」的变异，须被检出一例 FAIL，
且先验「变异真的生效」（改前改后的期望值不同）。
"""
import os
import subprocess
import sys

import _bootstrap
import float as tf
from _build_cache import HOSTCC

ROOT = _bootstrap._R
OUT = _bootstrap.run_dir()
F = tf.TF45

HARNESS = r'''
#include <stdio.h>
#include "float/float.h"
static __uint128_t P3[45];
static void pr(__uint128_t x) {
    printf("%016llx%016llx", (unsigned long long)(x >> 64),
           (unsigned long long)x);
}
int main(void) {
    char line[256];
    TFFmt f;
    P3[0] = 1;
    for (int i = 1; i < 45; i++) P3[i] = P3[i-1] * 3;
    tf45_init(&f, P3);
    while (fgets(line, sizeof line, stdin)) {
        unsigned long long ah, al, bh, bl;
        if (sscanf(line, "%llx %llx %llx %llx", &ah, &al, &bh, &bl) != 4)
            continue;
        __uint128_t a = ((__uint128_t)ah << 64) | al;
        __uint128_t b = ((__uint128_t)bh << 64) | bl;
        pr(tf_add(&f, a, b, 0, TF45_MAX_EXP, P3)); printf(" ");
        pr(tf_add(&f, a, b, 1, TF45_MAX_EXP, P3)); printf(" ");
        pr(tf_mul(&f, a, b, TF45_MAX_EXP)); printf(" ");
        pr(tf_divf(&f, a, b, TF45_MAX_EXP)); printf(" ");
        pr(tf_sqrt(&f, a, TF45_MAX_EXP)); printf(" ");
        printf("%d %d %d\n",
               tf_cmp(&f,a,b,0,TF45_MAX_EXP), tf_cmp(&f,a,b,1,TF45_MAX_EXP),
               tf_cmp(&f,a,b,2,TF45_MAX_EXP));
    }
    return 0;
}
'''


def mk(sign, E, M):
    """正规数 raw（强制 E∈[1,max_exp)、M∈[P_NORM,P_MANT)）。"""
    assert 1 <= E < F.max_exp, E
    assert F.P_NORM <= M < F.P_MANT, M
    return sign * F.P_SIGN + E * F.P_MANT + M


def norm_raws(Es, Ms, signs=(0,)):
    return [mk(s, e, m) for s in signs for e in Es for m in Ms]


def build_grid():
    """五类结构化网格，返回 (category, a, b) 列表。"""
    mid = F.bias
    lo, hi = 1, F.max_exp - 1
    m_min, m_max = F.P_NORM, F.P_MANT - 1
    m_mid = F.P_NORM + (F.P_MANT - F.P_NORM) // 2
    cases = []

    # 1. 极小指数差：同阶、尾数跨正规化边界（引舍入进位）
    for e in (mid - 1, mid, mid + 1):
        for m1, m2 in ((m_min, m_min + 1), (m_mid, m_mid + 1),
                       (m_max - 1, m_max)):
            cases.append(("min_exp_gap", mk(0, e, m1), mk(0, e, m2)))

    # 2. 极大指数差：一极小阶、一极大阶（小项远小于 0.5 ulp）
    for emin, emax in ((lo, hi), (lo + 1, hi - 1), (mid - 500, mid + 500)):
        for m in (m_min, m_mid, m_max):
            cases.append(("max_exp_gap", mk(0, emin, m), mk(0, emax, m)))

    # 3. 边界舍入：尾数恰在 P_NORM / P_MANT-1 附近 + 2.5 型中点
    for m in (m_min, m_min + 1, m_max - 1, m_max, m_mid, m_mid + 1):
        cases.append(("rounding_edge", mk(0, mid, m), mk(0, mid, m_min)))

    # 4. 连续累乘：a 自乘链（a,a）、(a²,a) 由 f_mul 结果作为下一轮输入
    seed = mk(0, mid, m_mid)
    x = seed
    for _ in range(6):
        cases.append(("mul_chain", x, seed))
        x = tf.f_mul(x, seed, F)

    # 5. 符号翻转：同幅值正负号交叉（cmp 全序 + add 抵消）
    for e in (mid - 1, mid, mid + 1):
        for m in (m_min, m_mid, m_max):
            cases.append(("sign_flip", mk(0, e, m), mk(1, e, m)))

    return cases


def want_of(a, b):
    return [tf.f_add(a, b, F), tf.f_add(a, b, F, True),
            tf.f_mul(a, b, F), tf.f_div(a, b, F), tf.f_sqrt(a, F),
            1 if tf.f_cmp(a, b, F, "eq") else 0,
            1 if tf.f_cmp(a, b, F, "lt") else 0,
            1 if tf.f_cmp(a, b, F, "le") else 0]


def main():
    red = "--red" in sys.argv
    d = os.path.join(OUT, "float_grid")
    os.makedirs(d, exist_ok=True)
    csrc = os.path.join(d, "harness.c")
    exe = os.path.join(d, "harness")
    with open(csrc, "w") as fh:
        fh.write(HARNESS)
    cc = None
    for c in dict.fromkeys((HOSTCC, "clang", "gcc", "cc")):
        r = subprocess.run([c, "-O2", "-I", ROOT, "-o", exe, csrc, "-lm"],
                           capture_output=True, text=True)
        if r.returncode == 0:
            cc = c
            break
    if cc is None:
        print("FAIL: no host C compiler for harness")
        return 1

    cases = build_grid()
    counts = {}
    for cat, _, _ in cases:
        counts[cat] = counts.get(cat, 0) + 1

    inp = "".join("%016x %016x %016x %016x\n" %
                  (a >> 64, a & ((1 << 64) - 1), b >> 64, b & ((1 << 64) - 1))
                  for _, a, b in cases)
    r = subprocess.run([exe], input=inp, capture_output=True, text=True,
                       timeout=120)
    if r.returncode != 0:
        print("FAIL harness:", r.stderr[-300:])
        return 1
    lines = r.stdout.strip().splitlines()
    assert len(lines) == len(cases), (len(lines), len(cases))

    # 红自证：先验变异真的生效（改前改后期望值不同）
    mutant_idx = len(cases) // 2 if cases else 0
    if red and cases:
        before = want_of(*cases[mutant_idx][1:])
        after = list(before)
        after[0] = (after[0] + 1) % (F.P_SIGN * 2)
        if after == before:
            print("FAIL: --red mutation did not take effect")
            return 1

    bad = 0
    cats_bad = set()
    for idx, ((cat, a, b), line) in enumerate(zip(cases, lines)):
        got = [int(x, 16) for x in line.split()]
        want = want_of(a, b)
        if red and idx == mutant_idx:
            want[0] = (want[0] + 1) % (F.P_SIGN * 2)
        if got != want:
            bad += 1
            cats_bad.add(cat)
            if bad <= 5:
                print(f"FAIL [{cat}] case {idx}: raw {a} {b} got {got} want {want}")

    total = len(cases)
    if red:
        ok = bad == 1
        print(f"TF45 grid --red: {total} cases / {bad} bad "
              f"(expect exactly 1 at mutant {mutant_idx}) "
              f"categories hit: {sorted(cats_bad)}")
        return 0 if ok else 1

    print(f"TF45 grid: {total} cases / {bad} bad "
          f"(add/sub/mul/div/sqrt/cmp; categories: "
          + ", ".join(f"{k}={v}" for k, v in sorted(counts.items())) + ")")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
