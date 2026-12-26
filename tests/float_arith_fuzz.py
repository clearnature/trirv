#!/usr/bin/env python3
"""TF45 精确算术 fuzz：C VM tf_add/tf_sub/tf_mul vs Python oracle。

随机合法 raw（含 ±0/Inf/NaN、近指数与宽指数），3000 组；C harness
直接 include float.h，不经过 TRV 指令层，专门锁定整数尾数
精确路径和符号/特殊值。
"""
import os
import random
import subprocess
import sys

import _bootstrap
import float as tf
from _build_cache import HOSTCC

ROOT = _bootstrap._R
OUT = _bootstrap.run_dir()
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
        pr(tf_sqrt(&f, b, TF45_MAX_EXP));
        printf(" %d %d %d %d %d %d\n",
               tf_cmp(&f,a,b,0,TF45_MAX_EXP), tf_cmp(&f,a,b,1,TF45_MAX_EXP),
               tf_cmp(&f,a,b,2,TF45_MAX_EXP), tf_cmp(&f,b,a,0,TF45_MAX_EXP),
               tf_cmp(&f,b,a,1,TF45_MAX_EXP), tf_cmp(&f,b,a,2,TF45_MAX_EXP));
    }
    return 0;
}
'''


def rand_raw(rnd, special=False):
    f = tf.TF45
    if special:
        k = rnd.randrange(6)
        if k == 0:
            return 0
        if k == 1:
            return f.P_SIGN
        if k == 2:
            return f.INF_POS
        if k == 3:
            return f.INF_NEG
        if k == 4:
            return f.NAN
        return f.P_SIGN + f.NAN % f.P_SIGN
    e = rnd.randrange(1, f.max_exp)
    m = rnd.randrange(f.P_NORM, f.P_MANT)
    return (1 if rnd.randrange(2) else 0) * f.P_SIGN + e * f.P_MANT + m


def main():
    d = os.path.join(OUT, "float_arith_fuzz")
    os.makedirs(d, exist_ok=True)
    csrc = os.path.join(d, "harness.c")
    exe = os.path.join(d, "harness")
    open(csrc, "w").write(HARNESS)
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

    rnd = random.Random(20261203)
    pairs = []
    for i in range(3000):
        a = rand_raw(rnd, special=(i % 11 == 0))
        b = rand_raw(rnd, special=(i % 13 == 0))
        if i % 5 and a and b:
            f = tf.TF45
            sa, Ea, Ma = f.parts(a)
            sb, Eb, Mb = f.parts(b)
            if (Ea < f.max_exp and Eb < f.max_exp
                    and not (Ea == 0 and Ma == 0)
                    and not (Eb == 0 and Mb == 0)):
                Eb = Ea + rnd.randrange(-20, 21)
                Eb = max(1, min(f.max_exp - 1, Eb))
                b = sb * f.P_SIGN + Eb * f.P_MANT + Mb
        pairs.append((a, b))
    inp = "".join("%016x %016x %016x %016x\n" %
                  (a >> 64, a & ((1 << 64) - 1), b >> 64, b & ((1 << 64) - 1))
                  for a, b in pairs)
    r = subprocess.run([exe], input=inp, capture_output=True, text=True,
                       timeout=120)
    if r.returncode != 0:
        print("FAIL harness:", r.stderr[-300:])
        return 1
    lines = r.stdout.strip().splitlines()
    f = tf.TF45
    bad = 0
    for idx, ((a, b), line) in enumerate(zip(pairs, lines)):
        got = [int(x, 16) for x in line.split()]
        want = [tf.f_add(a, b, f), tf.f_add(a, b, f, True),
                tf.f_mul(a, b, f), tf.f_div(a, b, f),
                tf.f_sqrt(a, f), tf.f_sqrt(b, f),
                tf.f_cmp(a, b, f, "eq"), tf.f_cmp(a, b, f, "lt"),
                tf.f_cmp(a, b, f, "le"), tf.f_cmp(b, a, f, "eq"),
                tf.f_cmp(b, a, f, "lt"), tf.f_cmp(b, a, f, "le")]
        if got != want:
            bad += 1
            if bad <= 5:
                print(f"FAIL pair {idx}: raw {a} {b} got {got} want {want}")
    print(f"TF45 exact arith fuzz: {len(pairs)} pairs / {bad} bad "
          f"(add/sub/mul/div/sqrt×2/cmp×6)")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
