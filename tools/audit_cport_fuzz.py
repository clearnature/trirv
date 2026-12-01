#!/usr/bin/env python3
"""audit_cport_fuzz —— C 移植端变异模糊审计（0.1.7）。
语料 74 文件确定性变异（种子固定）→ Python 原型 vs tricpp(ASAN)：
  ① 接受/拒绝一致  ② 双侧接受时产物逐字节一致
  ③ ASAN 0 崩溃  ④ 0 挂死（超时）
用法：python3 tools/audit_cport_fuzz.py [--n 300]
退出码：0=全绿；1=出现分歧/崩溃/挂死。
"""
import argparse
import glob
import os
import random
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KWS = ["class", "struct", "public", "private", "protected", "virtual",
       "int", "char", "void", "const", "static", "return", "if", "else",
       "while", "for", "new", "delete", "this", "namespace", "template",
       "typename", "try", "catch", "throw", "extern"]


def build_asan(tmp):
    srcs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "*.c")))
    out = os.path.join(tmp, "tricpp_asan")
    r = subprocess.run(["gcc", "-std=gnu11", "-O1", "-fsanitize=address,undefined",
                        "-I", os.path.join(ROOT, "cpp", "c"), "-o", out]
                       + srcs, capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"ASAN 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def mutate(text, rng):
    lines = text.splitlines(True)
    m = rng.randrange(6)
    if m == 0 and len(text) > 1:                  # 截断
        return text[:rng.randrange(1, len(text))]
    if m == 1 and lines:                          # 删行
        i = rng.randrange(len(lines))
        return "".join(lines[:i] + lines[i + 1:])
    if m == 2 and lines:                          # 复制行
        i = rng.randrange(len(lines))
        return "".join(lines + [lines[i]])
    if m == 3:                                    # 改数字
        nums = list(re.finditer(r"\b\d+\b", text))
        if nums:
            x = rng.choice(nums)
            return text[:x.start()] + str(rng.randrange(1000)) + text[x.end():]
    if m == 4:                                    # 换关键字
        ws = list(re.finditer(r"\b(" + "|".join(KWS) + r")\b", text))
        if ws:
            x = rng.choice(ws)
            return text[:x.start()] + rng.choice(KWS) + text[x.end():]
    if len(text) > 20:                            # 删片段
        a = rng.randrange(len(text) - 10)
        b = a + rng.randrange(1, 10)
        return text[:a] + text[b:]
    return text + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, default=500)
    ap.add_argument("--seed", type=int, default=20261129)
    args = ap.parse_args()
    rng = random.Random(args.seed)
    tmp = tempfile.mkdtemp(prefix="fuzz_cport_")
    binp = build_asan(tmp)
    base = {os.path.basename(f)[:-4]: open(f).read()
            for f in sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp")))}
    tags = list(base)
    stats = {"n": 0, "both_ok": 0, "both_rej": 0, "mismatch": 0,
             "crash": 0, "byte_diff": 0, "timeout": 0}
    diffs = []
    for _ in range(args.n):
        tag = rng.choice(tags)
        text = mutate(base[tag], rng)
        stats["n"] += 1
        cf = os.path.join(tmp, "m.cpp")
        open(cf, "w").write(text)
        pyc = os.path.join(tmp, "m_py.c")
        cc_c = os.path.join(tmp, "m_c.c")
        p = subprocess.run([sys.executable, os.path.join(ROOT, "cpp", "transpiler.py"),
                            cf, pyc], capture_output=True, text=True, timeout=180)
        try:
            c = subprocess.run([binp, cf, cc_c], capture_output=True,
                               text=True, timeout=120)
        except subprocess.TimeoutExpired:
            stats["timeout"] += 1
            diffs.append((tag, "timeout"))
            continue
        if ("AddressSanitizer" in c.stderr or
                "runtime error:" in c.stderr) or c.returncode in (134, 139):
            stats["crash"] += 1
            diffs.append((tag, f"crash rc={c.returncode}"))
            continue
        pok, cok = p.returncode == 0, c.returncode == 0
        if pok and cok:
            stats["both_ok"] += 1
            if open(pyc, "rb").read() != open(cc_c, "rb").read():
                stats["byte_diff"] += 1
                diffs.append((tag, "byte_diff"))
        elif not pok and not cok:
            stats["both_rej"] += 1
        else:
            stats["mismatch"] += 1
            diffs.append((tag, f"mismatch py={pok} c={cok}",
                          (p.stderr or c.stderr)[:90]))
    print(f"cport 变异模糊（ASAN）: n={stats['n']} 双接受={stats['both_ok']} "
          f"双拒绝={stats['both_rej']} 分歧={stats['mismatch']} "
          f"崩溃={stats['crash']} 字节差={stats['byte_diff']} "
          f"挂死={stats['timeout']}")
    for d in diffs[:8]:
        print("  DIFF", d)
    bad = (stats["mismatch"] + stats["crash"] + stats["byte_diff"]
           + stats["timeout"])
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
