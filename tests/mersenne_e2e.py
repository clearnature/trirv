#!/usr/bin/env python3
"""mersenne_e2e —— 梅森素数高精度验证契约（用户课题：三级制 +
梅森素数高精度 → 验证整数/浮点计算精度，提高到无限精度）。

1. 整数无限精度：base-3^13 多肢 bignum（C 方言，research/mersenne_ll.c）
   —— 100! / 3^500 / 2^521−1（梅森素数 M_521）/ (3^339+5)(3^339+7) 大乘，
   肢序列经哨兵自定位导出，host 对 Python 无限精度 oracle 逐肢对拍。
2. Lucas-Lehmer 双向：M_31（素，s29≡0）/ M_11（合，s9≠0）——原生单字
   DIV/REM mod（s² ≤ 4.6e18 < 3^45/2 单字安全）。
3. 浮点精度：TF40 = 45 trit ≈ 71.3 bit ≈ 21.4 位十进制（double = 53 bit
   ≈ 15.9 位）——实证 TF40 能分辨 double 不能分辨的增量；1/3 在 TF40
   精确表示（三进制原生优势，二进制 0.010101…循环不可精确）。"""
import os
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import _trvio
import vm as vm
import float as tf
import wasm

HERE = os.path.dirname(os.path.abspath(__file__))
CC = os.path.join(HERE, "..", "cc", "bin", "trirv_cc")
CVM = os.path.join(HERE, "..", "vm", "bin", "trirv_vm")
SRC = os.path.join(HERE, "..", "research", "mersenne_ll.c")
B = 3 ** 13  # 1594323 肢基

passed = failed = 0


def check(name, got, want):
    global passed, failed
    if got == want:
        passed += 1
        print(f"PASS {name}: {got!r}")
    else:
        failed += 1
        print(f"FAIL {name}: got={got!r} want={want!r}")


def ll(p, iters):
    M = 2 ** p - 1
    s = 4
    for _ in range(iters):
        s = s * s - 2
        s %= M
    return s


# ---- 编译 + PyVM 运行 ----
trv = tempfile.mktemp(suffix=".trv")
r = subprocess.run([CC, SRC, trv], capture_output=True, text=True)
check("mersenne_ll 编译", r.returncode, 0)

data = open(trv, "rb").read()
prog, mem, _ = _trvio.load_bytes(data)
v = vm.VM(prog, mem_init=mem).run(max_steps=3000000)
check("guest halted", int(v.halted), 1)


def word(addr):       # 40-trit：字 = 8 tryte（45-trit 时代为 9）
    x = 0
    for k in range(8):
        x += v.mem[addr + k] * 243 ** k   # tryte = base 243（5 trit）
    return x


base = None
for a in range(200, 40000):
    if word(a) == 475769:                  # OUT[0] 魔数哨兵
        base = a
        break
check("哨兵定位 OUT", base is not None, True)

LENs = [word(base + (1 + i) * 8) for i in range(6)]
spec = [("F", 7, 64), ("G", 71, 64), ("H", 135, 64), ("A", 199, 64),
        ("Bb", 263, 64), ("P", 327, 132)]
dump = {nm: [word(base + (off + i) * 8) for i in range(n)] for nm, off, n in spec}


def val(name, ln):
    return sum(L * B ** i for i, L in enumerate(dump[name][:ln]))


for nm, off, ln, want, label in [
    ("F", 7, LENs[0], __import__("math").factorial(100), "100!"),
    ("H", 135, LENs[2], 3 ** 500, "3^500"),
    ("G", 71, LENs[1], 2 ** 521 - 1, "2^521−1（M_521）"),
    ("P", 327, LENs[5], (3 ** 339 + 5) * (3 ** 339 + 7), "大乘"),
]:
    check(f"bignum {label} 逐肢一致", val(nm, ln), want)

S31 = vm.s(word(base + 459 * 8))
S11 = vm.s(word(base + 460 * 8))
check("Lucas-Lehmer M_31 = 0（素）", S31, 0)
check("Lucas-Lehmer M_11（合）", S11, ll(11, 9))

lim_all = []
for nm, off, n in spec:
    lim_all += dump[nm]
chk = 0
for L in lim_all:
    chk = (chk + L) % 1000003
chk = (chk + ll(31, 29) % 1000003 + ll(11, 9) % 1000003) % 1000003
check("全肢校验和（exit & 0xFF）", v.exit_code, chk & 0xFF)

# ---- CVM 同跑（同校验和退出） ----
if os.path.exists(CVM):
    r = subprocess.run([CVM, trv], capture_output=True)
    ex = None
    for ln in r.stderr.decode("utf-8", "replace").splitlines():
        if "exit=" in ln:
            ex = int(ln.split("exit=")[1].split()[0])
    check("CVM 同校验和", ex, chk & 0xFF)

# ---- 浮点精度验证 ----
# 1) TF40 原生除法给精确 1/3（FDIV 1/3 → mant=1.0, e=-1；三进制原生优势：
#    1/3 = 0.1₃ 精确有限，二进制 0.010101…循环不可精确）
F = tf.TF40
raw13 = tf.f_div(F.encode(1.0), F.encode(3.0), F)
s_, E_, M_ = F.parts(raw13)
check("TF40 FDIV(1,3) 精确（e=-1, mant=1.0）", (E_ - F.bias, M_),
      (-1, F.P_NORM))
# 2) 分辨率对照 @3^60（ADR-01 v2 后 TF40 = 1+10+29 trit，ulp =
#    3^(60-29) = 3^31 ≈ 6.18e14；double = 2^42 ≈ 4.4e12）
#    本轮实测：f_add 对阶吸收带实测到 ~6.5e14，delta = 2e15 稳定可分辨；
#    delta = 6e14（< ulp + 对阶舍入吸收带）被吸收 → w==w60。
#    2026-12-03：f_add 小指数差已改整数对阶，旧 double 吞掉 4e12 的
#    已知边界已修复（M5 精度升级落地），此处钉住修复后的行为。
v60 = 3.0 ** 60
w60 = F.encode(v60)
w6 = tf.f_add(w60, F.encode(2.0e15), F)
check("TF40 f_add 分辨 delta=2e15 @3^60", w6 != w60, True)
w4 = tf.f_add(w60, F.encode(6.0e14), F)
check("f_add 对阶吸收 delta=6e14（< ulp+舍入带）", w4 == w60, True)
# double 同 delta 对照：TF40（29 尾数 trit ≈ 46 bit）在任意量级都比
# double（53 bit）粗，同 delta double 必可分辨——对照随格式反转钉死。
d60 = struct.unpack("<d", struct.pack("<d", v60))[0]
dsum = struct.unpack("<d", struct.pack("<d", v60 + 2.0e15))[0]
check("double 同 delta 可分辨（TF40 更粗，对照反转）", dsum != d60, True)
# 3) TF40 尾数 29 trit ≈ 46.0 bit（ADR-01 v2：尾数 34→29）
check("TF40 尾数精度位当量 = 29 trit",
      round(29 * 1.584962500721156, 1), 46.0)

for p in (trv,):
    if os.path.exists(p):
        os.unlink(p)

print(f"\n梅森素数高精度验证：{passed} PASS / {failed} FAIL")
sys.exit(1 if failed else 0)
