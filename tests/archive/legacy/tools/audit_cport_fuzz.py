#!/usr/bin/env python3
"""audit_cport_fuzz —— C 移植端变异模糊审计（0.1.7；W3.6 冻结 Golden 版）。
语料 130 文件确定性变异（seed=20261129，默认 n=500）→ 冻结期望（原 Python
原型产物的一次性快照）vs tricpp(ASAN)：
  ① 接受/拒绝一致  ② 双侧接受时产物 SHA-256 与冻结件一致
  ③ ASAN 0 崩溃  ④ 0 挂死（超时）
冻结快照只覆盖默认 --n 500 / --seed 20261129；改 --n/--seed 须重生成快照。
用法：python3 tools/audit_cport_fuzz.py
退出码：0=全绿；1=出现分歧/崩溃/挂死。
"""
import argparse
import glob
import hashlib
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
from _frozen_frontend import sha256_file, snapshot  # noqa: E402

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

    frozen = snapshot().get("audit_cport_fuzz", {})
    tasks = []
    for i in range(args.n):
        tag = rng.choice(tags)
        tasks.append((i, tag, mutate(base[tag], rng)))

    def one(task):
        i, tag, text = task
        d = os.path.join(tmp, "m%d" % i)
        os.makedirs(d, exist_ok=True)
        cf = os.path.join(d, "m.cpp")
        cc_c = os.path.join(d, "m_c.c")
        open(cf, "w").write(text)
        exp = frozen.get(hashlib.sha256(text.encode()).hexdigest())
        if exp is None:
            return ("mismatch", tag, "冻结快照缺条目")
        try:
            c = subprocess.run([binp, cf, cc_c], capture_output=True,
                               text=True, timeout=120, env=dict(os.environ, TRV_CPP_IR="0"))
        except subprocess.TimeoutExpired:
            return ("timeout", tag)
        if ("AddressSanitizer" in c.stderr or
                "runtime error:" in c.stderr) or c.returncode in (134, 139):
            return ("crash", tag, f"rc={c.returncode}")
        pok, cok = bool(exp.get("ok")), c.returncode == 0
        if pok and cok:
            if sha256_file(cc_c) != exp.get("sha256"):
                return ("byte_diff", tag)
            return ("both_ok", tag)
        if not pok and not cok:
            return ("both_rej", tag)
        return ("mismatch", tag, f"golden_ok={pok} c_ok={cok}",
                (c.stderr or "")[:90])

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
