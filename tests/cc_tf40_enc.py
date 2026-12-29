#!/usr/bin/env python3
"""LOCK-TF40-ENC-01（M3.5 解封 B3-3 第一原子批）：浮点字面量 TF40 编码地基。

## 它锁什么

B3-1/B3-2 建了 F 算术/访存发射原语（调用面封闭）。B3-3 要让浮点字面量能
进入生产调用面，第一步是**把 binary64 位模式精确编码成 TF40 40-trit raw**：
`trv_tf40_enc_bits`（cc/cc.c），与 tinycc/tri-gen.c 的
`tri_tf40_bin64_exact` 同构、与 float/float.py 的 `FloatFormat.encode`
逐位对拍。

三个真缺口被销：
1. **十进制精确值 ≠ binary64 近似**：原型实测十进制 1/10 编码 0x…2A1、
   权威（先 strtod→binary64 0x3FB999999999999A）编码 0x…2A2，差 1 ulp。
   故编码函数输入必须是 binary64 **位模式**，不是十进制文本。
2. **自举硬约束**：cc.c 会被 trirv_cc 自身编译（std_lock），源码里
   一旦出现浮点字面量或浮点算术就触发 float_guard、自举即红。故编码全程
   整数（32-bit limb bignum），无 double/frexp/log/pow。
3. **精确舍入**：binary64 = m×2^e2，需大整数做 3^k 缩放 + 半上长除；
   __uint128 装不下 2^86×3^54（1e-10 原型触发哨兵），故移植 TriBn。

## 边界纪律
- 调用面封闭：trv_tf40_enc_bits 只被 tf40_selftest 调用；不动词法层
  float_guard（解拦截属 D4/U1），不进 eval_bin（算术发射属 B3-3b）。
- 期望值由独立 Python oracle（FloatFormat.encode）复算，不照抄 C 表。

## 红自证手法
源码文本变异 → 证明变异真生效 → 重编译 → 跑自检探针必须红。
四变异：位模式改走十进制精确值退化、bignum 半上舍入被破坏、归一化进位
边界退化、固化期望值改错 1。
"""
import os
import re
import shutil
import struct
import subprocess
import sys

import _bootstrap
import _ccsrc
import float as tf
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")
F = tf.TF40

# 与 C 侧 tf40_selftest 期望表逐条对应；期望 raw 由 Python oracle 独立复算。
# (decimal_repr) —— bits 由 struct 得到，raw 由 F.encode 得到。
VALS = [0.0, -0.0, 1.0, -1.0, 1.5, -1.5, 2.5, 0.5, 0.1,
        3.141592653589793, 2.718281828459045, 10.0, 100.0, 1e5,
        1e-5, 123.456, 7.0, 9.0, 27.0, 0.75, 1e10, 1e-10]

BAD = 0
OK = 0


def check(tag, cond, detail=""):
    global BAD, OK
    if cond:
        OK += 1
    else:
        BAD += 1
        print("FAIL %s%s" % (tag, ("  << " + str(detail)[-260:]) if detail else ""))


def func_body(text, signature):
    i = text.find(signature)
    if i < 0:
        return ""
    j = text.find("\nstatic ", i + len(signature))
    return text[i:j if j > 0 else len(text)]


def audit(cc):
    """源码文本断言：不编译。"""
    enc = func_body(cc, "static tri_uw trv_tf40_enc_bits(uint64_t u){")
    check("1 编码函数定义存在", bool(enc))
    if enc:
        check("1 输入是 binary64 位模式（不是浮点值/十进制文本）",
              "uint64_t u" in enc and "u/9223372036854775808ULL" in enc
              and "(u/4503599627370496ULL)%2048" in enc)
        check("1 无浮点算术（自举安全：无 double/frexp/log/pow）",
              not re.search(r'\b(double|frexp|log2?|pow|floor)\s*\(', enc))
        # 移位一定是非法的；二元 & | ^ 由 std_lock 的 lint_bitwise 全源码精确检查（正确放行取地址）。
        body_nc = re.sub(r'/\*.*?\*/', '', enc, flags=re.S)
        check("1 无移位运算（自举 E 锁：<< >> 在 guest 是 ×3^k/÷3^k）",
              "<<<" not in body_nc and "<<" not in body_nc and ">>" not in body_nc)
        check("1 NaN/Inf 三分类", "exp==2047" in enc and "frac?" in enc)
        check("1 ±0 分类", "if(!m) return sign?PS:0" in enc)
        check("1 log3 粗估 + 精确修正", "6309/10000" in enc and
              "trv_bin64_cmp_pow3" in enc)
        check("1 半上舍入（bignum 长除）", "trv_bn_div_round" in enc)
        check("1 归一化进位 M>=PM", "if(M>=PM){ M/=3; e3++; }" in enc)
        check("1 上溢/下溢边界", "TRV_TF_MAXEXP_W" in enc and "if(E<=0)" in enc)
    bn = func_body(cc, "typedef struct { uint32_t w[TRV_BN_LIMBS]; int n; } TriBn;")
    check("2 TriBn 大整数设施存在", bool(bn))
    for fn in ("trv_bn_from_u64", "trv_bn_shl", "trv_bn_mul3n", "trv_bn_div_round",
               "trv_bin64_cmp_pow3"):
        check("2 bignum 原语 %s 存在" % fn, ("static" in cc and fn in cc))
    # 调用面封闭：定义 1 + selftest 里调用 1 = 2；不进词法/语义/eval。
    nenc = cc.count("trv_tf40_enc_bits(")
    check("3 调用面封闭（1 定义 + 1 自检调用）", nenc == 2, "实测 %d" % nenc)
    for fn in ("static int eval_bin(", "static int eval(", "static void lex("):
        body = func_body(cc, fn)
        check("3 %s 未接 TF40 编码（调用面封闭）" % fn,
              "trv_tf40_enc_bits(" not in body)
    check("4 TRV_TF40ENC_SELFTEST 入口在 main", "TRV_TF40ENC_SELFTEST" in cc)
    sb = func_body(cc, "static int tf40_selftest(void){")
    if "0x" not in sb[-200:]:
        # 体切片被体内 \nstatic const struct 截断：延伸到函数尾（return bad）
        i = cc.find("static int tf40_selftest(void){")
        j = cc.find("    return bad;", i)
        sb = cc[i:j if j > 0 else len(cc)]
    check("4 自检存在", bool(sb))
    return sb


def check_expected(sb):
    """把 C 固化期望值与 Python oracle（FloatFormat.encode）独立复算逐位对拍。
    TF40 表格式（ADR-01 v2）：{0x<bits>ULL,<raw>ULL,"name"}——raw 单 64 位无符号直存。"""
    pat = r'\{(0x[0-9a-fA-F]{16})ULL,(0x[0-9a-fA-F]+|[0-9]+)ULL,(0x[0-9a-fA-F]+|[0-9]+)ULL,"[^"]*"\}'
    pairs = re.findall(pat, sb)
    check("5 C 期望表恰好 %d 条" % len(VALS), len(pairs) == len(VALS),
          "实测 %d" % len(pairs))
    got = {}
    for bits, hi, lo in pairs:
        got[int(bits, 16)] = (int(hi, 0) << 64) | int(lo, 0)
    for v in VALS:
        bits = struct.unpack("<Q", struct.pack("<d", v))[0]
        want = F.encode(v)
        check("5 %r 与 Python oracle 逐位一致" % v, got.get(bits) == want,
              "C=%s oracle=%d" % (got.get(bits), want))


def probe(ccbin, envkey, expect, tag):
    e = dict(os.environ)
    e.pop("PYTHONPATH", None)
    e[envkey] = "1"
    r = subprocess.run([ccbin], env=e, capture_output=True, text=True)
    out = r.stdout + r.stderr
    check(tag, r.returncode == 0 and expect in out,
          "rc=%d, %s" % (r.returncode, out[-200:]))


def red_selfcheck(base):
    """四变异：证明真生效 → 重编译 → 探针必红。"""
    variants = [
        # 核心缺陷回退：半上舍入退化成截断（丢掉 remainder×2>=D 的 +1）
        ("半上舍入被破坏（退化成截断）",
         "if(trv_bn_cmp(&tmp,D)>=0) q++;", "if(0) q++;"),
        # 阶码偏置改错：所有正规数 raw 整体偏移 1 个阶码，必然命中每个用例
        ("阶码偏置被改（bias-1）", "E=e3+TRV_TF_BIAS_W;", "E=e3+TRV_TF_BIAS_W-1;"),
        # bignum 乘 3 退化（少乘一次 → 舍入错）
        ("bignum mul3n 少乘一次", "while(n-->0) trv_bn_mul3(a);", "while(--n>0) trv_bn_mul3(a);"),
        # 固化期望值改错 1（1.0 的 lo 末位）
        ("固化期望值改错 1", "0xb12ea707ae5edb77ULL", "0xb12ea707ae5edb78ULL"),
    ]
    work = os.path.join(ROOT, "tmp", "tf40_enc_red")
    for tag, old, new in variants:
        mutated = base.replace(old, new, 1)
        check("红 %s：变异真生效" % tag, mutated != base)
        if mutated == base:
            continue
        entry = _ccsrc.build_mutated_tree(work, mutated, original=base, entry=CC_SRC)
        outbin = os.path.join(work, "cc_red")
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", work, "-I",
                             os.path.join(ROOT, "cpp", "c", "port_host"),
                             "-o", outbin, entry],
                            capture_output=True, text=True)
        if rb.returncode != 0:
            check("红 %s：变异体编译失败亦为红" % tag, True, rb.stderr[-200:])
            continue
        e = dict(os.environ)
        e.pop("PYTHONPATH", None)
        e["TRV_TF40ENC_SELFTEST"] = "1"
        r = subprocess.run([outbin], env=e, capture_output=True, text=True)
        out = r.stdout + r.stderr
        check("红 %s：自检必红" % tag, r.returncode != 0 or "FAIL" in out,
              "rc=%d, %s" % (r.returncode, out[-220:]))
    shutil.rmtree(work, ignore_errors=True)


def main():
    cc = _ccsrc.read_unity(CC_SRC)
    sb = audit(cc)
    check_expected(sb)
    ccbin = build_host_cc()
    probe(ccbin, "TRV_TF40ENC_SELFTEST", "TF40ENC_SELFTEST 22/22",
          "4 白盒自检 22/22 rc=0")
    probe(ccbin, "TRV_FMEM_SELFTEST", "FMEM_SELFTEST 26/26",
          "4 B3-2 F 访存自检 26/26 不回归")
    probe(ccbin, "TRV_FCODE_SELFTEST", "FCODE_SELFTEST 18/18",
          "4 B3-1 F 算术自检 18/18 不回归")
    probe(ccbin, "TRV_FREG_SELFTEST", "FREG_SELFTEST 40/40",
          "4 F 寄存器面 40/40 不回归")
    if "--red" in sys.argv:
        red_selfcheck(base=cc)
    print("TF40_ENC_LOCK %s  %d PASS / %d FAIL" %
          ("OK" if not BAD else "FAIL", OK, BAD))
    raise SystemExit(1 if BAD else 0)


if __name__ == "__main__":
    main()
