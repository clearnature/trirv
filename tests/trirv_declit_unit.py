#!/usr/bin/env python3
"""浮点字面量内核 cc/trirv_declit.c 的白盒单元测试（B4.5-0′，DEF-FPARSE-01）。

被测：cc/trirv_declit.c——编译器字面量与 guest strtod 共用的那一份「十进制文本 → TF45 raw」精确内核
（host/guest 同构，docs/hard-gates.md G-FLOAT-PARSE 第 7 条）。探针：
tests/corpus/trirv_declit_whitebox.c（单 TU，自己 #include 被测内核；stdin 命令、stdout 十进制）。

  列 1 gcc 严格档  -std=c23 -pedantic -pedantic-errors -Wall -Wextra -Werror
  列 2 clang       同档 + ASan/UBSan

核对内容（期望值全部由本文件用 Python 大整数独立算出，不看被测实现的内部）：
  1. 大数原语：mul / pow3 / pow10 / sub / mac / 小商除法 div（商 < 2^64 的各种位长与余数形态）。
  2. 窗口模式的乘法链（层 5′）：每一步的 limb 数 / 丢弃的 limb 数 / 相对误差界计数 / 窗口里的值 /
     绝对界都与逐条镜像的规则逐项相等；并核对不变量「真值 ∈ [M, M + abs)×2^(32·sh)」，
     abs = ⌊err×M/2^96⌋ + 1。这条不变量是窗口路径全部正确性的根：它破了，「必升 / 必降」的判定就越界
     （2026-12-13 实证：丢 limb 时误用乘之前的旧误差界，界被低估 11 倍，贴平局字面量算错 1）。
  3. 带误差界的比较 trv_dl_wcmp：按区间语义算出必然的大 / 小 / 相等 / 判定不了，
     含「一侧精确、另一侧不精确、两个下界恰好相等或只差一个绝对界」这类严格性边界。
  4. 字面量入口 trv_declit：窗口路径开 / 关两版的输出逐字节相同，且等于共享判据 tests/_tf45_dec.py；
     值域顶部的大指数字面量必须由窗口路径判定（guest 上精确路径会吃光 VM 的默认步数预算 5000 万）。
  5. strtod 口径的入口（len < 0、不允许数字分隔符）：消费长度 / 是否有数字 / 符号。

验收：两列输出逐字节相同、0 FAIL、ASan/UBSan 零报告。guest 一侧由 tests/trirv_float_libc_e2e.py
的 strtod 列覆盖（同一份内核，另一处 #include）。
"""
import os
import random
import subprocess
import sys

import _bootstrap  # noqa: F401（模块路径引导——统一 sys.path）
import _tf45_dec as D

ROOT = _bootstrap._R
UNIT = "tests/corpus/trirv_declit_whitebox.c"
KERNEL = "cc/trirv_declit.c"
# -Wno-deprecated-declarations：macOS SDK 把 sprintf 标成 deprecated（告警出自系统头的声明，不是自有文件）。
STRICT = ["-std=c23", "-pedantic", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
          "-Wno-deprecated-declarations"]
ASAN = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
B = 2 ** 32
W = 4                      # 窗口 limb 数（cc/trirv_declit.c 的 TRV_DL_WIN）
RELBITS = 96               # 相对误差界的单位 2^−96（TRV_DL_RELBITS）
KIND = {0: "num", 1: "inf", 2: "zero"}
PATH_EXACT, PATH_WIN, PATH_FALLBACK = 0, 1, 2


def run(cmd, timeout=900, stdin=None):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace",
                          timeout=timeout, input=stdin)


def limbs(v):
    out = []
    while v:
        out.append(v % B)
        v //= B
    return out


def abs_bound(err, m):
    """相对界折成绝对界：err = 0 即 0；否则 ⌊err×M/2^96⌋ + 1。"""
    return 0 if err == 0 else (err * m // 2 ** RELBITS) + 1


def in_window(m, sh, err, true):
    """不变量：真值 ∈ [M, M + abs)×2^(32·sh)；err = 0 即恰等于下界。"""
    if err == 0:
        return m * B ** sh == true
    return m * B ** sh <= true < (m + abs_bound(err, m)) * B ** sh


def mirror_win(v0, fs):
    """窗口模式乘法链的逐条镜像：先取顶 W 个 limb（放不下时丢掉的部分折进相对界），之后每次乘法
    若有进位且窗口已满就丢最低 limb、计数加一。返回每步的 (n, sh, err, M, 真值)。"""
    lm = limbs(v0)
    sh, err, out = 0, 0, []
    if len(lm) > W:
        k = len(lm) - W
        err = 1 if any(lm[:k]) else 0
        lm, sh = lm[k:], k
    true = v0
    for f in [None] + list(fs):
        if f is not None:
            true *= f
            carry, nl = 0, []
            for x in lm:
                t = x * f + carry
                nl.append(t % B)
                carry = t // B
            lm = nl
            if carry:
                if len(lm) >= W:
                    lm, sh, err = lm[1:], sh + 1, err + 1
                lm.append(carry % B)
        out.append((len(lm), sh, err, sum(x << (32 * i) for i, x in enumerate(lm)), true))
    return out


def wcmp_expect(ma, sha, era, mb, shb, erb):
    """带误差界的比较的区间语义。X ∈ [A, A + absA)×2^(32·sha)，Y 同理；abs = 0 即取到下界本身。
    X > Y 必然 ⟺ A > B + abs(b)，或相等且 abs(b) > 0（不精确一侧的上界取不到）；X < Y 对称。"""
    aa, ab = abs_bound(era, ma), abs_bound(erb, mb)
    a, b = ma << (32 * sha), mb << (32 * shb)
    c1 = a - ((mb + ab) << (32 * shb))
    c2 = b - ((ma + aa) << (32 * sha))
    if c1 > 0 or (c1 == 0 and ab > 0):
        return 1
    if c2 > 0 or (c2 == 0 and aa > 0):
        return -1
    return 0 if (c1 == 0 and aa == 0 and ab == 0) else 2


def literal_facts(text):
    """源码形态的字面量（可含数字分隔符）→ (raw, kind, consumed)，取自共享判据。"""
    st = D.scan(text, allow_sep=True)
    raw = D.raw_of(st)
    return raw, raw_kind(raw), st["consumed"]


def raw_kind(raw):
    """内核的类别码：0 有限、1 上溢 ±Inf、2 零（合法的零串或下溢冲零，保号）。"""
    if raw in (0, D.PSN):
        return 2
    return 1 if raw in (D.INF_POS, D.INF_NEG) else 0


def strtod_facts(s):
    """strtod 口径的文本 → (raw, kind, consumed, has_digit, neg)。inf / nan 由 libc 入口自己处理，不在这里测。"""
    i = 0
    while i < len(s) and s[i] in " \t\n\v\f\r":
        i += 1
    st = D.scan(s[i:])
    if not st["has_digit"]:
        return 0, 2, 0, 0, (1 if st["neg"] else 0)    # 没有转换：+0，consumed = 0；符号照实报告
    raw, cons, _ = D.oracle_strtod(s)
    return raw, raw_kind(raw), cons, 1, (1 if st["neg"] else 0)


def build_script():
    """返回 [(命令行, 期望输出行列表, 附加核对或 None)]。"""
    rnd = random.Random(20261213)
    cmds = []
    # ---------- 1. 大数原语 ----------
    for _ in range(160):
        bits = rnd.choice([8, 40, 100, 300, 1000, 3000, 9000])
        x = rnd.randrange(2 ** (bits - 1), 2 ** bits)
        for f in (3, 10, 999999937, B - 1):
            cmds.append(("mul %d %d" % (x, f), [str(x * f)], None))
        for k in (1, 7, 19, 20, 21, 60, 400):
            cmds.append(("pow3 %d %d" % (x, k), [str(x * 3 ** k)], None))
            cmds.append(("pow10 %d %d" % (x, k), [str(x * 10 ** k)], None))
        y = rnd.randrange(1, x + 1)
        cmds.append(("sub %d %d" % (x, y), [str(x - y)], None))
        for f, sh in ((1, 0), (7, 3), (2 ** 31, 10), (B - 1, rnd.randint(0, 60))):
            cmds.append(("mac %d %d %d" % (x, f, sh), [str(x * f * B ** sh)], None))
    # 小商除法：v 取各种位长，u = q·v + rem，q < 2^64（含 0、1、2^32−1、2^54、2^64−1 附近）
    for _ in range(400):
        vb = rnd.choice([1, 2, 31, 32, 33, 64, 100, 300, 1000, 3000, 9000])
        v = rnd.randrange(2 ** (vb - 1), 2 ** vb) if vb > 1 else 1
        qb = rnd.choice([1, 20, 32, 33, 50, 54, 63, 64])
        q = rnd.randrange(0, 2 ** qb) if qb < 64 else 2 ** 64 - 1
        rem = rnd.choice([0, 1, v // 2, v - 1, rnd.randrange(0, v)]) if v > 1 else 0
        cmds.append(("div %d %d" % (q * v + rem, v), ["%d %d" % (q, rem)], None))
    # ---------- 2. 窗口模式的乘法链 ----------
    for _ in range(260):
        nd = rnd.choice([1, 3, 8, 12, 20, 30, 38, 39, 40, 50, 120, 400, 1000])
        v0 = rnd.randrange(10 ** (nd - 1), 10 ** nd)
        if rnd.random() < 0.2:
            v0 = 10 ** rnd.randint(60, 900) * rnd.randrange(1, 9)       # 低位全是零：丢的 limb 可以为零
        fs = [rnd.choice([10 ** 9, 3486784401, 3, 10, 10 ** rnd.randint(1, 8), 3 ** rnd.randint(1, 19),
                          5 ** 13, rnd.randrange(1, B)]) for _ in range(rnd.randint(4, 70))]
        steps = mirror_win(v0, fs)
        want = ["%d %d %d %d %d" % (n, sh, err, m, abs_bound(err, m)) for n, sh, err, m, _ in steps]
        inv = all(in_window(m, sh, err, true) for _, sh, err, m, true in steps)
        cmds.append(("win %d %s" % (v0, " ".join(str(f) for f in fs)), want, ("inv", inv, v0)))
    # ---------- 3. 带误差界的比较 ----------
    def m6():
        return rnd.randrange(1, 2 ** (32 * rnd.randint(1, 6)))

    args = []
    for _ in range(2600):
        ma, mb = m6(), m6()
        if rnd.random() < 0.25:
            mb = ma                                    # 下界恰好相等
        args.append((ma, rnd.randint(0, 3), rnd.choice([0, 0, 1, 2, 5, 50, 1500, rnd.randint(1, 6000)]),
                     mb, rnd.randint(0, 3), rnd.choice([0, 0, 1, 2, 5, 50, 1500, rnd.randint(1, 6000)])))
    # 严格性边界：一侧精确、另一侧不精确、下界相等或只差一个绝对界
    for _ in range(400):
        ma = m6(); e = rnd.choice([1, 5, 1500]); d = abs_bound(e, ma)
        args += [(ma, 0, 0, ma, 0, e), (ma, 0, e, ma, 0, 0), (ma + d, 0, 0, ma, 0, e),
                 (ma + d + 1, 0, 0, ma, 0, e), (ma + d - 1, 0, 0, ma, 0, e),
                 (ma, rnd.randint(0, 2), 0, ma, rnd.randint(0, 2), e), (ma, rnd.randint(0, 2), e, ma, rnd.randint(0, 2), 0)]
    for a in args:
        ma, sha, era, mb, shb, erb = a
        cmds.append(("cmp %d %d %d %d %d %d" % a,
                     ["%d %d %d" % (wcmp_expect(ma, sha, era, mb, shb, erb), abs_bound(era, ma), abs_bound(erb, mb))], None))
    # ---------- 4. 字面量入口：窗口开 / 关 ----------
    P33, P34 = D.P33, D.P34
    lits = ["0.5", "1.5", "2.5", "1.0", "0.1", "3.14159", "1e300", "1e-300", "1e14086", "1e14087",
            "1e-14086", "1e-14087", "-0.0", "1'000.5", "16677181699666568.5", "16677181699666568.6",
            "98765432109876543210.0", "0.99999999999999999e0", "1e100", "2e14085", "30e+13422",
            "87126257944e+13611", "5e-14087", "1.5e13400", "1." + "0" * 1500 + "1",
            "16677181699666568.5" + "0" * 1500, "16677181699666568.5" + "0" * 1500 + "1"]
    big = ["1e14086", "1e14085", "9e14085", "1e-14086", "1e-14085", "3e-14086", "30e+13422",
           "87126257944e+13611", "224105343702818e13672", "15e+13045", "1e12000", "1e-12000",
           "12345678901234567890e13000", "12345678901234567890e-13000"]
    # 贴中点：(q + ½)×3^m×10^E ± 10^(E−j)，j 取窗口内可判与窗口外必落回两档
    for _ in range(160):
        q = rnd.randrange(P33, P34); m = rnd.randint(0, 30)
        tie = (2 * q + 1) * 3 ** m
        E = rnd.choice([0, 0, 1, 3, 7, 20, 60, 200, 600])
        j = rnd.choice([1, 2, 5, 10, 17, 18, 20, 30, 36, 37, 38, 39, 40, 45, 60, 120, 300])
        s = max(1 - E, j - E, 0)
        for sg in (1, -1):
            A = tie * 10 ** (E + s) // 2 + sg * 10 ** (E - j + s)
            if len(str(A)) <= 1000:
                lits.append(str(A) + ("e%d" % -s if s else ""))
    for text in lits + big:
        raw, kind, cons = literal_facts(text)
        cmds.append(("nowin 1", ["1"], None))
        cmds.append(("lit " + text, None, ("lit-on", text, raw, kind, cons)))      # 期望在核对时现场拼
        cmds.append(("nowin 0", ["0"], None))
        cmds.append(("lit " + text, ["%d %d 0 %d %d 0 0" % (raw // 2 ** 64, raw % 2 ** 64, kind, cons)], None))
        cmds.append(("nowin 1", ["1"], None))
    # ---------- 5. strtod 口径 ----------
    strs = ["3.14159", "  +1.5e3x", "  -0.0", "-.5", "+.5", ".5", "1.", "1e", "1e+", "abc", "-x", "",
            "  ", "1.5e+3suffix", "0.000", "00012.3400", "1e14086", "1e14087", "1e-14087", "-1e14087",
            "0x10", "1'000.5", "1.5e-3", "98765432109876543210.0", "16677181699666568.5tail"]
    for s in strs:
        raw, kind, cons, has, neg = strtod_facts(s)
        cmds.append(("nowin 0", ["0"], None))                 # 关窗：路径码确定为 0（精确路径）
        cmds.append(("lib " + s, ["%d %d 0 %d %d 0 0 %d %d" % (raw // 2 ** 64, raw % 2 ** 64, kind, cons, has, neg)], None))
        cmds.append(("nowin 1", ["1"], None))
    return cmds, big


def tally(rows, cmds, big):
    """逐条核对（期望值在 Python 里独立算）。→ (各段 [对, 错], 各段前几条错例, 窗口判定数, 落回数, 行数是否吻合)。"""
    pos = 0
    sec = {"prim": [0, 0], "win": [0, 0], "cmp": [0, 0], "lit": [0, 0], "lib": [0, 0], "ctl": [0, 0]}
    bad_ex = dict((k, []) for k in sec)
    win_path = fb = 0
    for cmd, want, extra in cmds:
        op = cmd.split()[0]
        name = {"mul": "prim", "pow3": "prim", "pow10": "prim", "sub": "prim", "mac": "prim", "div": "prim",
                "win": "win", "cmp": "cmp", "lit": "lit", "lib": "lib", "nowin": "ctl"}.get(op, "ctl")
        if extra and extra[0] == "lit-on":
            _, text, raw, kind, cons = extra
            got = rows[pos].split() if pos < len(rows) else []
            good = (len(got) == 7 and got[:3] == [str(raw // 2 ** 64), str(raw % 2 ** 64), "0"]
                    and got[3] == str(kind) and got[4] == str(cons) and got[5] in ("0", "1", "2")
                    and (got[6] == "0" or got[5] == "2"))          # 只有落回才带窗口路径的返回码
            if good:
                p = int(got[5])
                win_path += p == 1
                fb += p == 2
                if text in big and p != 1:          # 值域顶部的大指数：必须由窗口路径判定
                    good = False
            sec[name][0 if good else 1] += 1
            if not good:
                bad_ex[name].append("lit %s…(%d 位)：得 %r 应 raw=%d kind=%d consumed=%d" % (text[:26], len(text), rows[pos] if pos < len(rows) else "<缺行>", raw, kind, cons))
            pos += 1
            continue
        n = len(want)
        got = rows[pos:pos + n]
        pos += n
        good = got == want
        if good and extra and extra[0] == "inv":
            good = extra[1]                         # 窗口不变量由调用方在 Python 侧判
        sec[name][0 if good else 1] += 1
        if not good:
            bad_ex[name].append("%s %s：得 %r 应 %r" % (name, cmd[:48], got[:2], want[:2]))
    return sec, bad_ex, win_path, fb, pos == len(rows)


# ---- --red：内核内部变异自证 ----
# 每条：锚在内核里恰好命中一次 → gcc 严格档编译成功 → 产物与同一命令编出的原样逐字节不同 → 指定段必须红。
# 缺任一环记「未命中」（编译失败不算红）。这几处都是 2026-12-13 开发中真踩过的坑，靠随机字面量抓不到，
# 只有构造出来的严格性边界 / 贴平局 / 窗口镜像能抓。
KMUTATIONS = [
    dict(tag="K1 带误差比较不区分严格性（下界相等、对侧界非零也当成「必然大」）", sec="cmp",
         subs=[("if(c1>0||(c1==0&&mb.n>0)) return 1;", "if(c1>=0) return 1;")]),
    dict(tag="K2 相对界折绝对界不加一（上界变成可以取到）", sec="win",
         subs=[("trv_dl_u64 t=(trv_dl_u64)dst->w[i]+1;", "trv_dl_u64 t=(trv_dl_u64)dst->w[i];")]),
    dict(tag="K3 绝对界的短数守卫去掉（不足 3 limb 时把乘积次高位当商最高位）", sec="cmp",
         subs=[("if(carry&&a->n>=TRV_DL_RELBITS/32){", "if(carry){")]),
    dict(tag="K4 窗口取顶不记被丢掉的非零 limb", sec="win",
         subs=[("for(i=0;i<k;i++) if(s->w[i]){ d->err=1; break; }", "")]),
    dict(tag="K5 窗口丢 limb 不移位（sh 不增，真值的尺度错）", sec="win",
         subs=[("a->n--; a->sh++; a->err++;", "a->n--; a->err++;")]),
    dict(tag="K6 小商除法的余数去规格化算错（高 limb 的低位乘错因子）", sec="prim",
         subs=[("((trv_dl_u64)r->w[i+1]%hi)*lo:0ULL)", "((trv_dl_u64)r->w[i+1]%hi)*(lo+1):0ULL)")]),
]


def red_selfcheck(cmds, big, d):
    import hashlib
    import shutil
    root = os.path.join(d, "red")                  # 与仓库同构的目录：cc/ + tests/corpus/，探针的相对 include 才走得通
    kdst, udst = os.path.join(root, KERNEL), os.path.join(root, UNIT)
    os.makedirs(os.path.dirname(kdst), exist_ok=True)
    os.makedirs(os.path.dirname(udst), exist_ok=True)
    shutil.copyfile(UNIT, udst)
    src = open(KERNEL, encoding="utf-8").read()
    script = "\n".join(c[0] for c in cmds) + "\n"

    def build(text, exe):
        with open(kdst, "w", encoding="utf-8") as f:
            f.write(text)
        if os.path.exists(exe):
            os.remove(exe)
        r = subprocess.run(["gcc"] + STRICT + ["-O2", UNIT, "-o", exe], cwd=root, capture_output=True, text=True)
        if r.returncode or r.stdout or r.stderr:
            return None, (r.stderr or r.stdout).strip()[-300:]
        with open(exe, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest(), ""

    def run(exe):
        v = subprocess.run([exe], cwd=root, capture_output=True, text=True, input=script, timeout=900)
        return [ln for ln in v.stdout.split("\n")][:-1] if v.stdout.endswith("\n") else v.stdout.split("\n")

    sha_ref, err = build(src, os.path.join(root, "probe_ref"))
    if sha_ref is None:
        return [("原样内核用同一命令重编", False, err)]
    sec, bad_ex, _, _, aligned = tally(run(os.path.join(root, "probe_ref")), cmds, big)
    res = [("原样内核用同一命令重编：%d 条命令全对" % sum(sum(v) for v in sec.values()),
            aligned and all(v[1] == 0 for v in sec.values()), " ".join(bad_ex[k][:1][0] for k in bad_ex if bad_ex[k])[:200])]
    for M in KMUTATIONS:
        miss = ["锚出现 %d 次：%r" % (src.count(old), old[:40]) for old, _ in M["subs"] if src.count(old) != 1]
        if miss:
            res.append((M["tag"], False, "；".join(miss)))
            continue
        mut = src
        for old, new in M["subs"]:
            mut = mut.replace(old, new)
        exe = os.path.join(root, "probe_mut")
        sha, err = build(mut, exe)
        if sha is None:
            res.append((M["tag"], False, "变异体编译失败（记未命中）：" + err))
            continue
        if sha == sha_ref:
            res.append((M["tag"], False, "变异体产物与原样二进制逐字节相同（死代码，未真正生效）"))
            continue
        sec, bad_ex, _, _, aligned = tally(run(exe), cmds, big)
        hit = sec[M["sec"]][1] > 0
        res.append((M["tag"], hit, "%s 段错 %d/%d，例 %s" % (M["sec"], sec[M["sec"]][1], sum(sec[M["sec"]]),
                                                           (bad_ex[M["sec"]][:1] or [""])[0][:160])))
    return res


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-600:]) if detail else ""))

    cmds, big = build_script()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    if "--red" in sys.argv:
        print("== 内核变异自证（被测 %s，探针 %s；gcc 严格档）==" % (KERNEL, UNIT))
        res = red_selfcheck(cmds, big, d)
        for name, hit, detail in res:
            tag = ("通过" if hit else "不通过") if name.startswith("原样") else ("抓到" if hit else "未命中")
            print("%-4s %s%s" % (tag, name, (": " + detail) if detail else ""))
        n = sum(1 for _, hit, _ in res if hit)
        print("RESULT PASS %d/%d" % (n, len(res)))
        return 0 if n == len(res) else 1
    n_win_steps = sum(len(c[1]) for c in cmds if c[2] and c[2][0] == "inv")
    out = {}
    for name, cc, extra in (("gcc", "gcc", ["-O2"]), ("clang+ASan/UBSan", "clang", ASAN)):
        exe = os.path.join(d, "declitunit_" + str(len(out)))
        r = run([cc] + STRICT + extra + [UNIT, "-o", exe])
        check("严格 -std=c23 零诊断编译：%s（内核 %s + 探针 %s）" % (name, KERNEL, UNIT),
              r.returncode == 0 and r.stdout == "" and r.stderr == "", r.stdout + r.stderr)
        if r.returncode != 0:
            continue
        v = run([exe], stdin="\n".join(c[0] for c in cmds) + "\n")
        out[name] = v
    if "gcc" not in out:
        print("declit unit: FAIL\nDeclit 内核单元：%d PASS / %d FAIL" % (ok, bad))
        return 1
    ref = out["gcc"].stdout
    for name, v in out.items():
        check("%s 运行：exit 0、stderr 为空（ASan/UBSan 零报告）" % name,
              v.returncode == 0 and v.stderr == "", (v.stderr or v.stdout)[-400:])
        if name != "gcc":
            rl, vl = ref.split("\n"), v.stdout.split("\n")
            first = next((i for i in range(max(len(rl), len(vl)))
                          if (rl[i] if i < len(rl) else "<eof>") != (vl[i] if i < len(vl) else "<eof>")), None)
            check("输出与 gcc 列逐字节相同：%s" % name, first is None,
                  "" if first is None else "第 %d 行：%r vs %r" % (first + 1, rl[first] if first < len(rl) else "", vl[first] if first < len(vl) else ""))
    rows = [ln for ln in ref.split("\n")][:-1] if ref.endswith("\n") else ref.split("\n")

    sec, bad_ex, win_path, fb, aligned = tally(rows, cmds, big)
    check("输出行数 = 期望行数之和（%d）" % (sum(len(c[1]) for c in cmds if c[1] is not None)
                                          + sum(1 for c in cmds if c[2] and c[2][0] == "lit-on")),
          aligned, "实际 %d" % len(rows))
    check("大数原语 %d 条全对" % sum(sec["prim"]), sec["prim"][1] == 0 and sec["prim"][0] > 4000, bad_ex["prim"][:2])
    check("窗口乘法链 %d 条 / %d 步：状态与镜像逐项相等，真值恒在 [M, M+abs)×2^(32·sh) 内" % (sum(sec["win"]), n_win_steps),
          sec["win"][1] == 0 and sec["win"][0] >= 260, bad_ex["win"][:2])
    check("带误差界的比较 %d 条全对（含精确 / 不精确下界相等的严格性边界）" % sum(sec["cmp"]),
          sec["cmp"][1] == 0 and sec["cmp"][0] >= 3000, bad_ex["cmp"][:2])
    check("字面量入口 %d 条：窗口开关两版逐字节相同、等于共享判据；窗口判定 %d、落回 %d；值域顶部大指数全部走窗口路径"
          % (sum(sec["lit"]), win_path, fb), sec["lit"][1] == 0 and sec["lit"][0] >= 400, bad_ex["lit"][:2])
    check("strtod 口径入口 %d 条全对（消费长度 / 有无数字 / 符号）" % sum(sec["lib"]), sec["lib"][1] == 0 and sec["lib"][0] >= 20,
          bad_ex["lib"][:2])
    check("开关命令 %d 条全对" % sum(sec["ctl"]), sec["ctl"][1] == 0, bad_ex["ctl"][:2])
    print("Declit 内核单元：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
