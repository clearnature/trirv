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
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
from _build_cache import build_cport  # noqa: E402

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)
KWS = ["class", "struct", "public", "private", "protected", "virtual",
       "int", "char", "void", "const", "static", "return", "if", "else",
       "while", "for", "new", "delete", "this", "namespace", "template",
       "typename", "try", "catch", "throw", "extern"]


def build_asan(tmp):
    return build_cport(["-O1", "-fsanitize=address,undefined"])


def inner_jobs(default=4):
    try:
        n = int(os.environ.get("TRV_SUITE_JOBS", ""))
    except ValueError:
        n = default
    return max(1, n)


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

    # 变异体在主线程按固定 seed 生成（确定性），每个变体独立目录/文件名，
    # 4 路并行 tricpp(ASAN) + Python 原型。
    tasks = []
    for i in range(args.n):
        tag = rng.choice(tags)
        tasks.append((i, tag, mutate(base[tag], rng)))

    def one(task):
        i, tag, text = task
        d = os.path.join(tmp, "m%d" % i)
        os.makedirs(d, exist_ok=True)
        cf = os.path.join(d, "m.cpp")
        pyc = os.path.join(d, "m_py.c")
        cc_c = os.path.join(d, "m_c.c")
        open(cf, "w").write(text)
        try:
            p = subprocess.run([sys.executable, os.path.join(ROOT, "cpp", "transpiler.py"),
                                cf, pyc], capture_output=True, text=True, timeout=180)
            c = subprocess.run([binp, cf, cc_c], capture_output=True,
                               text=True, timeout=120)
        except subprocess.TimeoutExpired:
            return ("timeout", tag)
        if ("AddressSanitizer" in c.stderr or
                "runtime error:" in c.stderr) or c.returncode in (134, 139):
            return ("crash", tag, f"rc={c.returncode}")
        pok, cok = p.returncode == 0, c.returncode == 0
        if pok and cok:
            if open(pyc, "rb").read() != open(cc_c, "rb").read():
                return ("byte_diff", tag)
            return ("both_ok", tag)
        if not pok and not cok:
            return ("both_rej", tag)
        return ("mismatch", tag, f"py={pok} c={cok}",
                (p.stderr or c.stderr)[:90])

    with ThreadPoolExecutor(max_workers=inner_jobs(4)) as ex:
        results = list(ex.map(one, tasks))
    stats["n"] = len(results)
    for r in results:
        kind = r[0]
        stats[kind] += 1
        if kind not in ("both_ok", "both_rej"):
            diffs.append(r[1:])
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
