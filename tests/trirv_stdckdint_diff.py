#!/usr/bin/env python3
"""门禁：<stdckdint.h> 三列差分——ISO C23 7.20 checked integer arithmetic（ckd_add / ckd_sub / ckd_mul）。

被测：cpp/c/port/stdckdint.h——自包含的可移植实现（不依赖 <limits.h>、不依赖 __builtin_*），
同一份源码编进三列：
  · 宿主 clang（-std=c23 严格 + UBSan）——二进制补码模型；
  · trirv_cc（宿主产物编、VM 上跑）——45-trit 平衡三进制模型；
  · tri-tcc（VM 上跑）——同上；经 cpp/c/port_tcc/stdckdint.h 转发到同一份头
    （tinycc/include 自带的 stdckdint.h 走 __tcc_*_overflow，是 64 位二进制模型）。
宿主 clang 经 cpp/c/port_host/stdckdint.h 转发——编译器源码的宿主构建点用的是同一个入口
（_build_cache.HOST_STDCKDINT_INC）。

两个互不依赖的 oracle：
  A 宿主对拍：可移植实现 对 __builtin_*_overflow——10 结果类型 × 10×10 操作数类型 ×
    （边界值 + 随机值）全组合，三种运算。
  B 模型差分：Python 大整数按该列的整数模型算精确结果 E（C23 7.20.1：E 落在 *result 类型值域内
    → 返回 false；否则返回 true 并存「按 *result 位宽回绕」的值）。guest 模型（VM 运行期实测，
    2026-12-06）：char 是 1 tryte = 5 trit（有符号 ±121 / 无符号 0..242），short/int/long/
    long long 都是 45 trit，有符号值域对称（无补码那种多一个的负数），回绕 = mod 3^45。
    10×10 操作数类型对全覆盖 × 10 结果类型 × 3 运算，每格 4 组边界值 + 2 组随机值；
    另含四类命名边界（NAMED）。

C 负例：plain char / _Bool 作结果类型，三列都必须编译期拒绝（C23 7.20.1 把它们排除在外；
  实测三列都是「_Generic 无匹配臂」报错）。枚举结果类型三列都按其兼容整数类型接受
  （标准只建议诊断；clang 自带头同样如此）——登记为实测事实，值按该整数类型正确。

D 变异自检：对头文件做 8 个已知变异（不查回绕 / 不查乘法溢出 / 上界取错 / 回绕不取模 / 负数
  不取幅值 / 减法不改符号 / 有符号回绕值不落负 / 混合符号不比界），每个都必须让 trirv_cc 列的
  哨兵程序变红——差分不是空转。

测试表里的 45-trit 值超过 64 位：tri-tcc 的常量折叠是 64 位二进制模型，静态初始化里放不下，
一律存两段 v = hi·2^32 + lo 运行期拼装。trirv_cc 的 JAL 立即数是 13 trit：同一编译单元里
调用点到被调函数超过 797161 tryte 即报「JAL 超 imm13」——每个程序控制在 60 个叶子以内。"""
import os
import random
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import _bootstrap
from _build_cache import build_host_cc, HOST_STDCKDINT_INC

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
HDR_DIR = os.path.join(ROOT, "cpp", "c", "port")                  # 被测头所在目录（trirv_cc 列直接 -I 它）
TCC_FWD = os.path.join("cpp", "c", "port_tcc")                    # tri-tcc 列的转发头目录（-I 序列里排在 tinycc/include 前）
HOST_INC = HOST_STDCKDINT_INC                                     # 宿主列的转发头目录（各宿主构建点用的同一个）；
# 不能 -I cpp/c/port 或 cpp/c/port_tcc：前者劫持宿主的 <stdio.h> <string.h>，后者是 tri-tcc 专用包装。
CC = build_host_cc()
CLANG = "/usr/bin/clang"
LIBS = (("libc", "cc/trirv_libc.c", []), ("musl", "cc/trirv_musl.c", []),
        ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"]))
PINC = ["-I", "cpp/c/port"]
TCC_LIBS = ["cpp/c/port/tri_port_rt.c", "cc/trirv_libc.c", "cc/trirv_musl.c",
            "cpp/c/port_tcc/syscall_shim.c"]

TYPES = ["signed char", "unsigned char", "short", "unsigned short", "int", "unsigned",
         "long", "unsigned long", "long long", "unsigned long long"]
TNAME = {t: t.replace(" ", "_") for t in TYPES}
U64 = (1 << 64) - 1
S45 = (3 ** 45 - 1) // 2
P45 = 3 ** 45
GUEST = {  # 类型 → (下界, 上界, 模数)
    "signed char": (-121, 121, 243), "unsigned char": (0, 242, 243),
    "short": (-S45, S45, P45), "unsigned short": (0, P45 - 1, P45),
    "int": (-S45, S45, P45), "unsigned": (0, P45 - 1, P45),
    "long": (-S45, S45, P45), "unsigned long": (0, P45 - 1, P45),
    "long long": (-S45, S45, P45), "unsigned long long": (0, P45 - 1, P45),
}
HOST = {  # 宿主 LP64
    "signed char": (-128, 127, 256), "unsigned char": (0, 255, 256),
    "short": (-32768, 32767, 65536), "unsigned short": (0, 65535, 65536),
    "int": (-(1 << 31), (1 << 31) - 1, 1 << 32), "unsigned": (0, (1 << 32) - 1, 1 << 32),
    "long": (-(1 << 63), (1 << 63) - 1, 1 << 64), "unsigned long": (0, U64, 1 << 64),
    "long long": (-(1 << 63), (1 << 63) - 1, 1 << 64), "unsigned long long": (0, U64, 1 << 64),
}
SIGNED = {t: not t.startswith("unsigned") for t in TYPES}
SCALES = [1, 2, 3, 10, 100, 10 ** 3, 10 ** 6, 10 ** 9, 10 ** 12, 10 ** 15, 10 ** 18]
B32 = 1 << 32
LEAVES_PER_PROG = 60
NRANDOM = 2

# 四类命名边界（按各列模型截到值域）：① 正向溢出 / 负向下溢 ② 负数 → 无符号 ③ 越界数乘零 ④ 超宽乘积
NAMED = [
    ("①", 0, "long long", "long long", "long long", S45, 1),
    ("①", 0, "long long", "long long", "long long", -S45, -1),
    ("①", 1, "long long", "long long", "long long", -S45, 1),
    ("①", 0, "long long", "long long", "int", S45 // 3, S45 // 3 * 2 + 2),
    ("①", 1, "long long", "long long", "int", -S45 // 3, S45 // 3 * 2 + 3),
    ("①", 2, "long long", "long long", "int", S45 // 3, 4),
    ("②", 0, "unsigned long long", "long long", "unsigned", -1, 0),
    ("②", 0, "unsigned long long", "long long", "unsigned", -40, 0),
    ("②", 1, "unsigned", "long long", "unsigned", 0, 1),
    ("③", 2, "unsigned long long", "long long", "int", -5, 0),
    ("③", 2, "unsigned", "long long", "long long", S45 + 1, 0),
    ("④", 2, "unsigned long long", "unsigned long long", "unsigned long long", P45 - 1, 3),
    ("④", 2, "unsigned long long", "unsigned long long", "unsigned long long", P45 - 1, P45 - 1),
    ("④", 2, "long long", "unsigned long long", "unsigned long long", P45 - 1, 2),
    ("④", 2, "long long", "long long", "long long", 4611686018427387904, 4611686018427387904),  # 2^62·2^62
    ("④", 2, "int", "long long", "unsigned long long", -S45, P45 - 1),
    ("char", 0, "signed char", "signed char", "signed char", 121, 1),
    ("char", 0, "unsigned char", "signed char", "signed char", -1, 0),
    ("char", 2, "unsigned char", "signed char", "signed char", -11, 11),
    ("char", 2, "signed char", "signed char", "signed char", 11, 11),
]


def run(cmd, cwd=ROOT, timeout=300, **kw):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout, **kw)


def pmap(fn, items):
    """独立子任务并行：套件内并行度由门禁 runner 经 TRV_SUITE_JOBS 协调（_bootstrap.inner_jobs）。"""
    items = list(items)
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        return list(ex.map(fn, items))


def expected(op, R, a, b, model):
    """C23 7.20.1：E 越界 → (1, 回绕值的无符号像)；否则 (0, E 的无符号像)。"""
    E = a + b if op == 0 else (a - b if op == 1 else a * b)
    lo, hi, M = model[R]
    w = E % M
    stored = w if w <= hi else w - M                 # 有符号类型：落回负半边
    return (0 if lo <= E <= hi else 1), stored % model["long long"][2]


def rnd_value(ty, model, rng):
    lo, hi, _M = model[ty]
    v = rng.choice(SCALES) * (1 + rng.random())
    v = int(v)
    if lo < 0 and rng.random() < 0.5:
        v = -v
    return max(lo, min(hi, v))


def add_row(rows, model, op, R, A, B, a, b):
    """操作数必须在各自类型的值域内——越界的值到运行期自己就回绕了，测的就不是头文件。"""
    assert model[A][0] <= a <= model[A][1], ("a 越界", A, a)
    assert model[B][0] <= b <= model[B][1], ("b 越界", B, b)
    eo, ei = expected(op, R, a, b, model)
    rows.append((op, R, A, B, a, b, eo, ei))


def build_rows(model, seed):
    rng = random.Random(seed)
    rows = []
    for R in TYPES:                                   # 行按叶子 (R, A, B) 聚在一起——程序按叶子分片
        for A in TYPES:
            for B in TYPES:
                lo_a, hi_a, _ = model[A]
                lo_b, hi_b, _ = model[B]
                pairs = [(lo_a, lo_b), (hi_a, hi_b), (lo_a, hi_b), (hi_a, lo_b)]
                pairs += [(rnd_value(A, model, rng), rnd_value(B, model, rng)) for _ in range(NRANDOM)]
                for op in range(3):
                    for (a, b) in pairs:
                        add_row(rows, model, op, R, A, B, a, b)
    for cls, op, R, A, B, a, b in NAMED:
        a = max(model[A][0], min(model[A][1], a))
        b = max(model[B][0], min(model[B][1], b))
        add_row(rows, model, op, R, A, B, a, b)
    return rows


def pair(v):
    return "%d, %dULL" % (v >> 32, v & 0xFFFFFFFF)    # v = hi·2^32 + lo


PRE = r'''#include <stdio.h>
#include <stdckdint.h>
struct tc { int op, rt, at, bt;
            long long ahi; unsigned long long alo;                    /* 有符号操作数 a = hi·2^32 + lo */
            long long bhi; unsigned long long blo;
            unsigned long long uahi, ualo, ubhi, ublo;                /* 无符号操作数同理 */
            unsigned long long ehi, elo; int eovf; };                 /* 期望存值的无符号像（同两段） */
static long long total, fails;
static void pv(unsigned long long v)                                 /* 十进制 12 位分组（guest printf 只有 %d %u %o %x %s %c） */
{
    char d[13];
    int i, k;
    if (v >= 1000000000000ULL) { pv(v / 1000000000000ULL); printf(","); v = v % 1000000000000ULL; k = 0; }
    else k = 1;
    for (i = 11; i >= 0; i--) { d[i] = (char)('0' + (int)(v % 10ULL)); v = v / 10ULL; }
    d[12] = 0;
    i = 0;
    while (k && d[i] == '0' && d[i + 1] != 0) i++;
    printf("%s", d + i);
}
static void rep(const struct tc *t, int o, unsigned long long img)
{
    long long a, b;
    unsigned long long eimg;
    a = t->ahi * 4294967296LL + (long long)t->alo;
    b = t->bhi * 4294967296LL + (long long)t->blo;
    eimg = t->ehi * 4294967296ULL + t->elo;
    printf("FAIL op=%d rt=%d at=%d bt=%d ovf=%d want=%d a=", t->op, t->rt, t->at, t->bt, o, t->eovf);
    if (a < 0) { printf("-"); pv(0 - (unsigned long long)a); } else pv((unsigned long long)a);
    printf(" b=");
    if (b < 0) { printf("-"); pv(0 - (unsigned long long)b); } else pv((unsigned long long)b);
    printf(" ua="); pv(t->uahi * 4294967296ULL + t->ualo);
    printf(" ub="); pv(t->ubhi * 4294967296ULL + t->ublo);
    printf(" got="); pv(img);
    printf(" want="); pv(eimg);
    printf("\n");
}
#define LEAF(R, A, B, FA, FB) do { \
    R r; _Bool o; unsigned long long img; \
    r = (R)0; \
    if (t->op == 0) o = ckd_add(&r, (A)FA, (B)FB); \
    else if (t->op == 1) o = ckd_sub(&r, (A)FA, (B)FB); \
    else o = ckd_mul(&r, (A)FA, (B)FB); \
    img = (unsigned long long)r; \
    if ((int)o != t->eovf || img != eimg) { fails++; if (fails <= 6) rep(t, (int)o, img); } \
    total++; \
} while (0)
'''

RUN_HEAD = '''static void %s(const struct tc *t)
{
    long long a, b;
    unsigned long long ua, ub, eimg;
    a = t->ahi * 4294967296LL + (long long)t->alo;
    b = t->bhi * 4294967296LL + (long long)t->blo;
    ua = t->uahi * 4294967296ULL + t->ualo;
    ub = t->ubhi * 4294967296ULL + t->ublo;
    eimg = t->ehi * 4294967296ULL + t->elo;
    switch (t->at) {
'''


def gen_program(rows, tag):
    """一个程序：只生成本批行用得到的叶子（rt → at → bt），稀疏 switch。"""
    need = {}
    for (op, R, A, B, a, b, eo, ei) in rows:
        ri, ai, bi = TYPES.index(R), TYPES.index(A), TYPES.index(B)
        need.setdefault(ri, {}).setdefault(ai, [])
        if bi not in need[ri][ai]:
            need[ri][ai].append(bi)
    src = [PRE]
    for ri in sorted(need):
        src.append(RUN_HEAD % ("run_rt%d" % ri))
        for ai in sorted(need[ri]):
            src.append("    case %d:\n        switch (t->bt) {\n" % ai)
            for bi in need[ri][ai]:
                A, B, R = TYPES[ai], TYPES[bi], TYPES[ri]
                fa = "a" if SIGNED[A] else "ua"
                fb = "b" if SIGNED[B] else "ub"
                src.append("            case %d: LEAF(%s, %s, %s, %s, %s); break;\n" % (bi, R, A, B, fa, fb))
            src.append("        }\n        break;\n")
        src.append("    }\n}\n")
    src.append("static void run(const struct tc *t)\n{\n    switch (t->rt) {\n")
    for ri in sorted(need):
        src.append("    case %d: run_rt%d(t); break;\n" % (ri, ri))
    src.append("    }\n}\n")
    src.append("static const struct tc cases[] = {\n")
    for (op, R, A, B, a, b, eo, ei) in rows:
        sa, sb = SIGNED[A], SIGNED[B]
        f = [str(op), str(TYPES.index(R)), str(TYPES.index(A)), str(TYPES.index(B)),
             pair(a) if sa else "0, 0ULL", pair(b) if sb else "0, 0ULL",
             pair(a) if not sa else "0, 0ULL", pair(b) if not sb else "0, 0ULL",
             pair(ei), str(eo)]
        src.append("    {%s},\n" % ", ".join(f))
    src.append("};\n")
    src.append("#define NCASES (long)(sizeof cases / sizeof cases[0])\n")
    src.append("int main(void){ long i; for (i = 0; i < NCASES; i++) run(&cases[i]);\n")
    src.append('    printf("ckd %s: %%d cases, %%d FAIL\\n", (int)total, (int)fails);\n    return fails == 0 ? 0 : 1; }\n' % tag)
    return "".join(src)


def chunks(rows, n_leaves):
    """按叶子数把行分片：同一叶子的行不拆开。"""
    out, cur, leaves = [], [], set()
    for r in rows:
        k = (r[1], r[3], r[2])
        if k not in leaves and len(leaves) >= n_leaves:
            out.append(cur)
            cur, leaves = [], set()
        leaves.add(k)
        cur.append(r)
    if cur:
        out.append(cur)
    return out


# ------------------------------------------------------------------ A 宿主 oracle
def gen_oracle(model, seed, nrand):
    """可移植 ckd_* 对 __builtin_*_overflow：每种操作数类型一张边界 + 随机值表，双重循环穷举。"""
    rng = random.Random(seed)

    def lit(v, signed):
        if not signed:
            return "%dULL" % v
        if v == -(1 << 63):
            return "(-9223372036854775807LL - 1)"
        return "%dLL" % v

    def samples(ty):
        lo, hi, _M = model[ty]
        vals = {lo, lo + 1, lo + 2, hi - 2, hi - 1, hi}
        if lo < 0:
            vals |= {-1, 0, 1, -(hi // 2), hi // 2, hi // 2 + 1}
        else:
            vals |= {1, 2, 3, hi // 2, hi // 2 + 1}
        for _ in range(nrand):
            vals.add(rnd_value(ty, model, rng))
        return sorted(v for v in vals if lo <= v <= hi)

    out = ["/* 自动生成：tests/trirv_stdckdint_diff.py */", "#include <stdio.h>", '#include <string.h>',
           "#include <stdckdint.h>", "", "static long long total, fails;",
           "#define T3(OP, NAME, R, A, B, a, b) do { \\",
           "    R r1, r2; _Bool o1, o2; \\",
           "    memset(&r1, 0, sizeof r1); memset(&r2, 0, sizeof r2); \\",
           "    o1 = OP(&r1, (A)(a), (B)(b)); \\",
           "    o2 = __builtin_##NAME##_overflow((A)(a), (B)(b), &r2); \\",
           "    total++; \\",
           "    if (o1 != o2 || r1 != r2) { fails++; if (fails <= 12) \\",
           '        printf("FAIL %s R=%s A=%s B=%s a=%lld b=%lld | port ovf=%d val=%lld | builtin ovf=%d val=%lld\\n", \\',
           '               #OP, #R, #A, #B, (long long)(a), (long long)(b), (int)o1, (long long)r1, (int)o2, (long long)r2); } \\',
           "} while (0)", ""]
    for name in TYPES:
        signed = SIGNED[name]
        arr = ("S" if signed else "U") + TNAME[name]
        ctype = "long long" if signed else "unsigned long long"
        out.append("static const %s %s[] = {%s};" % (ctype, arr, ", ".join(lit(v, signed) for v in samples(name))))
        out.append("#define N%s (long)(sizeof %s / sizeof %s[0])" % (arr, arr, arr))
    # 每格一个小函数：整个 oracle 塞进一个函数时 clang -O2 + UBSan 要编一分钟，拆开只要几秒。
    calls = []
    for ri, rn in enumerate(TYPES):
        for ai, an in enumerate(TYPES):
            for bi, bn in enumerate(TYPES):
                A = ("S" if SIGNED[an] else "U") + TNAME[an]
                B = ("S" if SIGNED[bn] else "U") + TNAME[bn]
                fn = "k_%d_%d_%d" % (ri, ai, bi)
                out += ["static void %s(void)" % fn, "{", "    long i, j;",
                        "    for (i = 0; i < N%s; i++) for (j = 0; j < N%s; j++) {" % (A, B)]
                for op in ("ckd_add", "ckd_sub", "ckd_mul"):
                    out.append("        T3(%s, %s, %s, %s, %s, %s[i], %s[j]);" % (op, op[4:], rn, an, bn, A, B))
                out += ["    }", "}"]
                calls.append(fn)
    out += ["", "static void run_all(void)", "{"]
    out += ["    %s();" % fn for fn in calls]
    out += ["}", "", "int main(void)", "{", "    run_all();",
            '    printf("ckd oracle: %lld cases, %lld FAIL\\n", total, fails);',
            "    return fails == 0 ? 0 : 1;", "}", ""]
    return "\n".join(out)


# ------------------------------------------------------------------ D 变异
# 45-trit 上可检出：在 trirv_cc 列的哨兵程序上必须变红。
GUEST_MUTATIONS = [  # (名字, 原文, 变异后)
    ("加法不查无符号回绕", "r.ovf = (r.w < a.mag) || (r.w > L.hi);", "r.ovf = (r.w > L.hi);"),
    ("混合符号不比界", "r.ovf = pos ? (d > L.hi) : (d > L.loneg);", "r.ovf = 0;"),
    ("乘法不查溢出", "else r.ovf = (a.mag > lim / b.mag);", "else r.ovf = 0;"),
    ("有符号上界取错", "L.hi = umax / 2;", "L.hi = umax;"),
    ("回绕不取模", "return w % (L.loneg ? (L.hi + L.loneg + 1) : (L.hi + 1));", "return w;"),
    ("负数不取幅值", "o.mag = o.neg ? (0 - (unsigned long long)v) : (unsigned long long)v;",
     "o.mag = (unsigned long long)v;"),
    ("减法不改符号", "if (b.mag != 0) b.neg = !b.neg;", ";"),
]
# 只在二进制补码宿主上承重的两条逻辑（45-trit 上是等价变异——2026-12-06 变异实证）：
#   · 幅值和回绕：guest 上 2·SMAX = 3^45−1，两个有符号操作数的幅值和永不越出 3^45；
#   · |SMIN| = SMAX + UMAX % 2：guest 的 UMAX 是偶数（值域对称），补码是奇数（多一个负数）。
# 这两条由宿主 oracle 抓。
# 另有一条「有符号回绕值显式落负」（tri_ckd_sval 里 w > hi 的分支）是三列上的等价变异：补码宿主靠
# 最终的 (T) 强转 + 赋值完成回绕，guest 上无符号 → 有符号的越界转换本身就是回绕。它存在是为了不让
# 头文件依赖实现定义的越界转换（C23 6.3.1.3），黑盒差分检不出，不列入变异表。
HOST_MUTATIONS = [
    ("同号负加不查幅值和回绕", "r.ovf = (s < a.mag) || (s > L.loneg);", "r.ovf = (s > L.loneg);"),
    ("|SMIN| 取成 SMAX", "L.loneg = L.hi + umax % 2;", "L.loneg = L.hi;"),
]


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-500:]) if detail else ""))

    marks = [time.time()]

    def lap(what):
        """阶段耗时：这条门禁有十几秒量级的编译批次，慢与挂死要能从输出里分辨。"""
        now = time.time()
        print("  · %s：%.1fs" % (what, now - marks[0]))
        marks[0] = now

    d = _bootstrap.project_tmp("stdckdint")
    os.makedirs(d, exist_ok=True)
    rel = lambda p: os.path.relpath(p, ROOT)  # noqa: E731
    cc = rel(CC)
    hdr = open(os.path.join(HDR_DIR, "stdckdint.h"), encoding="utf-8").read()
    TCC_FLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int", "-Dtrue=1", "-Dfalse=0",
                 "-D__TRIRV__=1", "-I", TCC_FWD, "-I", "cpp/c", "-I", "tinycc/include", "-I", "cc"]
    have_tcc = os.path.exists(TCC)
    if not have_tcc:
        print("SKIP tri-tcc 列：%s 不存在" % rel(TCC))

    def cases_of(out):
        m = re.search(r"ckd \w+: (\d+) cases", out or "")
        return int(m.group(1)) if m else 0

    def vm_exit(trv):
        return run([VM, "-m", "50000000", trv], timeout=300).returncode

    def veredict(r, name):                           # 统一的「VM 上跑出来了什么」
        return {"ok": r.returncode == 0, "cases": cases_of(r.stdout),
                "msg": "%s exit=%d %s" % (name, r.returncode,
                                          " | ".join(l[:150] for l in r.stdout.splitlines() if "FAIL" in l)[:450])}

    # ---------------------------------------------------------------- 构建列：trirv_cc 的三份运行库
    def build_lib(item):
        name, path, extra = item
        return name, run([cc, path, rel(os.path.join(d, "lib_%s.trvo" % name))] + extra)

    libs = []
    for name, r in pmap(build_lib, LIBS):
        check("A 构建 %s.trvo" % name, r.returncode == 0, r.stderr[-200:])
        libs += ["-l", rel(os.path.join(d, "lib_%s.trvo" % name))]

    # ---------------------------------------------------------------- A 宿主 oracle
    # 两个宿主档位：锁的第 1 列（-std=c23 -pedantic，带 UBSan 跑）与产物构建档位（-std=gnu11）。
    osrc = os.path.join(d, "oracle.c")
    with open(osrc, "w") as f:
        f.write(gen_oracle(HOST, 20261206, 10))

    def oracle_run(job):
        """编 + 跑 oracle；job = (名字, inc, std, extra)。返回 (编译是否成功, FAIL 数文本, 失败明细)。"""
        name, inc, std, extra = job
        exe = os.path.join(d, "oracle_" + name)
        # -O0：UBSan 检查不被优化裁掉，而且编得快（-O2 + UBSan 要 18 秒，-O0 只要 5 秒）
        r = run([CLANG, std, "-Wall", "-Wextra", "-Werror", "-O0"] + extra + inc + [osrc, "-o", exe])
        if r.returncode != 0:
            return False, "", r.stderr[-500:]
        r = run([exe], cwd=None, timeout=600)
        m = re.search(r"ckd oracle: (\d+) cases, (\d+) FAIL", r.stdout or "")
        detail = "rc=%d %s" % (r.returncode, " | ".join(l[:160] for l in (r.stdout + r.stderr).splitlines()
                                                        if "FAIL" in l or "runtime error" in l)[:500])
        return True, (m.group(2) if m else "?"), detail

    oa, og = pmap(oracle_run, [
        ("c23", HOST_INC, "-std=c23", ["-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=all"]),
        ("gnu11", HOST_INC, "-std=gnu11", [])])
    check("A 宿主 clang -std=c23 -pedantic -Wall -Wextra -Werror：头文件零诊断、oracle 编译", oa[0], oa[2])
    check("A 宿主 oracle（-std=c23，UBSan）：可移植实现对 __builtin_*_overflow，10 结果类型 × 10×10 操作数类型 × 3 运算",
          oa[0] and oa[1] == "0", oa[2])
    check("A 宿主 oracle（-std=gnu11，产物构建档位）：对 __builtin_*_overflow", og[0] and og[1] == "0", og[2])
    lap("A 宿主 oracle")

    # ---------------------------------------------------------------- B 模型差分
    def clang_col(src):
        exe = src[:-2]
        r = run([CLANG, "-std=c23", "-O1", "-g", "-w", "-fsanitize=undefined", "-fno-sanitize-recover=all"]
                + HOST_INC + [src, "-o", exe])
        if r.returncode != 0:
            return {"ok": False, "msg": "clang 编译失败 " + " | ".join(l[:140] for l in r.stderr.splitlines()
                                                                      if "error" in l)[:400]}
        r = run([exe], cwd=None, timeout=300)
        return {"ok": r.returncode == 0, "cases": cases_of(r.stdout),
                "msg": "clang exit=%d %s" % (r.returncode, " | ".join(l[:150] for l in (r.stdout + r.stderr).splitlines()
                                                                     if "FAIL" in l or "runtime error" in l)[:450])}

    def cc_col(src):
        out = src[:-2] + ".cc.trv"
        r = run([cc, rel(src), rel(out), "-I", rel(HDR_DIR)] + PINC + libs)
        if r.returncode != 0:
            return {"ok": False, "msg": "trirv_cc 编译失败 " + (r.stdout + r.stderr).strip()[-300:]}
        return veredict(run([VM, "-m", "50000000", out], timeout=300), "trirv_cc")

    def tcc_col(src):
        out = src[:-2] + ".tcc.trv"
        r = run([TCC] + TCC_FLAGS + [rel(src)] + TCC_LIBS + ["-o", rel(out)], timeout=600)
        if r.returncode != 0:
            return {"ok": False, "msg": "tri-tcc 编译失败 " + (r.stdout + r.stderr).strip()[-300:]}
        return veredict(run([VM, "-m", "50000000", out], timeout=300), "tri-tcc")

    host_rows = build_rows(HOST, 20261206)
    guest_rows = build_rows(GUEST, 20261206)
    cols = [("宿主 clang + UBSan（二进制补码模型）", "host", host_rows, clang_col),
            ("trirv_cc（45-trit 模型，VM）", "cc", guest_rows, cc_col)]
    if have_tcc:
        cols.append(("tri-tcc（45-trit 模型，VM，经 port_tcc 转发头）", "tcc", guest_rows, tcc_col))
    jobs = []                                        # 三列的程序一起排进同一个池
    for label, ptag, rows, runner in cols:
        for i, part in enumerate(chunks(rows, LEAVES_PER_PROG)):
            src = os.path.join(d, "%s_%d.c" % (ptag, i))
            with open(src, "w") as f:
                f.write(gen_program(part, ptag))
            jobs.append((label, ptag, runner, len(rows), src))
    infos = pmap(lambda j: (j, j[2](j[4])), jobs)
    for label, _ptag, rows, _runner in cols:
        total = len(rows)
        mine = [info for (label2, _ptag, _r, _t, _s), info in infos if label2 == label]
        badp = [x for x in mine if not x["ok"]]
        ran = sum(x["cases"] for x in mine)
        check("B %s：%d 例 / %d 个程序" % (label, total, len(mine)),
              not badp and ran == total,
              "实跑 %d 例；%s" % (ran, " | ".join(x["msg"][:300] for x in badp[:3])))
    lap("B 三列模型差分（%d 个编译任务）" % len(jobs))

    # 命名边界逐类点名（最后一片 = NAMED 的全部行）
    named = chunks(guest_rows, LEAVES_PER_PROG)[-1]
    cls = {}
    for (op, R, A, B, a, b, eo, ei), n in zip(named, NAMED):
        cls.setdefault(n[0], [0, 0])
        cls[n[0]][0] += 1
        cls[n[0]][1] += eo
    for c in sorted(cls):
        print("  · 命名边界 %s：%d 行（其中越界 %d 行）已进表并通过" % (c, cls[c][0], cls[c][1]))

    # ---------------------------------------------------------------- C 负例与枚举
    neg = [("plain char 结果类型", "char r; r = 0; return (int)ckd_add(&r, 1, 2);", True),
           ("_Bool 结果类型", "_Bool r; r = 0; return (int)ckd_add(&r, 1, 2);", True),
           ("枚举结果类型（按兼容整数类型接受，值正确）",
            "enum E { A, B, C } r; r = A; return (int)ckd_add(&r, B, B) * 10 + (r == C);", False)]
    njobs = []
    for k, (title, body, must_reject) in enumerate(neg):
        src = os.path.join(d, "neg_%d.c" % k)
        with open(src, "w") as f:
            f.write("#include <stdckdint.h>\nint main(void){ %s }\n" % body)
        njobs.append((k, "clang", src))
        njobs.append((k, "trirv_cc", src))
        if have_tcc:
            njobs.append((k, "tri-tcc", src))

    def neg_run(job):
        k, colname, src = job
        if colname == "clang":
            out = src[:-2] + ".host"
            r = run([CLANG, "-std=c23", "-pedantic-errors", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function"]
                    + HOST_INC + [src, "-o", out])
        elif colname == "trirv_cc":
            out = src[:-2] + ".cc.trv"
            r = run([cc, rel(src), rel(out), "-I", rel(HDR_DIR)] + PINC + libs)
        else:
            out = src[:-2] + ".tcc.trv"
            r = run([TCC] + TCC_FLAGS + [rel(src)] + TCC_LIBS + ["-o", rel(out)], timeout=600)
        exit_ = None
        if r.returncode == 0:
            exit_ = run([out], cwd=None).returncode if colname == "clang" else vm_exit(out)
        return k, colname, r.returncode != 0, exit_

    nres = pmap(neg_run, njobs)
    for k, (title, body, must_reject) in enumerate(neg):
        res = [(c, rej, e) for kk, c, rej, e in nres if kk == k]
        shown = ", ".join("%s=%s" % (n, "REJECT" if rej else "ACCEPT(exit=%s)" % e) for n, rej, e in res)
        if must_reject:
            check("C %s：三列编译期拒绝" % title, all(x[1] for x in res), shown)
        else:
            check("C %s：三列接受且 exit=1（无溢出、r==C）" % title,
                  all((not x[1]) and x[2] == 1 for x in res), shown)
    lap("C 负例与枚举")

    # ---------------------------------------------------------------- D 变异自检
    # 哨兵 = 命名边界 + 每种结果类型在「刚好不溢 / 刚好溢出」上的行：行少而刀刀见血。
    # 有符号操作数以 long long 下发，值不能超出 long long 的值域（越界的值运行期自己就回绕了）。
    sent = []
    SLL, ULL = "long long", "unsigned long long"
    for R in TYPES:
        lo, hi, M = GUEST[R]
        slo = max(lo, -S45)                             # 有符号操作数能表达的该类型边界
        shi = min(hi, S45)
        for op in range(3):
            for (a, b) in ((shi, 1), (slo, -1), (shi, shi), (slo, 0), (-1, 0), (1, -1), (0, -1),
                           (-S45, -1), (S45, S45)):
                add_row(sent, GUEST, op, R, SLL, SLL, a, b)
            for (a, b) in ((hi, 1), (hi, hi), (0, 1), (1, 2), (hi, 2), (M - 2, 3)):
                add_row(sent, GUEST, op, R, ULL, ULL, a, b)
        for (a, b) in ((-1, 0), (-40, 0), (-5, 0)):     # ② 负有符号 × 非负无符号：加 / 乘
            add_row(sent, GUEST, 0, R, SLL, ULL, a, b)
            add_row(sent, GUEST, 2, R, SLL, ULL, a, b)
    sent += guest_rows[-len(NAMED):]
    ssrc = os.path.join(d, "sentinel.c")
    with open(ssrc, "w") as f:
        f.write(gen_program(sent, "sentinel"))

    def mutant_dir(k, old, new):
        """每个变异体一个只放 stdckdint.h 的目录，两列都用 -I 把它排在最前。"""
        mdir = os.path.dirname(_bootstrap.scratch("mut", str(k), "stdckdint.h"))
        with open(os.path.join(mdir, "stdckdint.h"), "w") as f:
            f.write(hdr.replace(old, new))
        return mdir

    def guest_mut(job):                                # job = (序号, 名字, 原文, 变异后)
        k, name, old, new = job
        mdir = mutant_dir(k, old, new)
        out = os.path.join(d, "mut_%d.trv" % k)
        r = run([cc, rel(ssrc), rel(out), "-I", rel(mdir), "-I", rel(HDR_DIR)] + PINC + libs)
        if r.returncode != 0:
            return True, "（编译期即拒绝）"
        r = run([VM, "-m", "50000000", out], timeout=300)
        fails = len([l for l in r.stdout.splitlines() if l.startswith("FAIL")])
        return r.returncode != 0 and fails > 0, "exit=%d FAIL 行=%d（变异体存活——哨兵行没覆盖到这条逻辑）" % (
            r.returncode, fails)

    def host_mut(job):                                 # job = (序号, 名字, 原文, 变异后)
        k, name, old, new = job
        mdir = mutant_dir(k, old, new)
        good, fails, detail = oracle_run(("mut_%d" % k, ["-I", mdir], "-std=c23", []))
        return good and fails not in ("0", "?"), detail

    allm = [(k, n, o, w) for k, (n, o, w) in enumerate(GUEST_MUTATIONS)] + \
           [(100 + k, n, o, w) for k, (n, o, w) in enumerate(HOST_MUTATIONS)]
    res_base = cc_col(ssrc)                          # 哨兵本体；变异体同批跑
    check("D 哨兵程序（%d 行）在未变异的头上是绿的" % len(sent),
          res_base.get("ok") and res_base.get("cases") == len(sent), res_base.get("msg"))
    gm = pmap(guest_mut, [j for j in allm if j[0] < 100])
    hm = pmap(host_mut, [j for j in allm if j[0] >= 100])
    for (k, name, old, new), (caught, detail) in zip([j for j in allm if j[0] < 100], gm):
        check("D 变异「%s」被 trirv_cc 列抓到" % name, caught and hdr.count(old) == 1,
              detail if hdr.count(old) == 1 else "锚点出现 %d 次" % hdr.count(old))
    for (k, name, old, new), (caught, detail) in zip([j for j in allm if j[0] >= 100], hm):
        check("D 变异「%s」被宿主 oracle 抓到（二进制补码上承重的逻辑）" % name,
              caught and hdr.count(old) == 1, detail if hdr.count(old) == 1 else "锚点出现 %d 次" % hdr.count(old))
    lap("D 变异自检（%d 个变异体）" % len(allm))

    print("<stdckdint.h> 三列差分（宿主对 __builtin_*_overflow + 45-trit 模型：clang / trirv_cc / tri-tcc）：",
          "%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
