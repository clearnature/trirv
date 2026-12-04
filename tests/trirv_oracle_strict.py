#!/usr/bin/env python3
"""L1–L5 严格 oracle 回归（0.1.45：4 分片并行）。

把 130 语料（2026-12-05 第二档：正 77 / 反 53；第二档 +9 正 / +2 反）按索引
切成 4 片，每片独立跑 tools/cpp_oracle_strict.py（输出/guest libs 目录分片隔离），
再汇总计数。要求：
  - L1 exit/stdout：75 same / 1 target / 1 UB / 0 diff
  - L2 checksum(4)：70 same / 1 UB / 6 skip / 0 diff
  - L3 generated C：73 same / 2 model / 1 fail / 1 UB / 0 review
  - L4 negative：44 agree / 9 subset / 0 review
  - L5 opt/UB：75 same / 1 UB / 0 opt-diff / 0 ubsan
  - 未分类/差异 = 0

慢套件（full gate 覆盖；fast 跳过）。分片把 strict 从 ~330s 降到
~100s 量级。
"""
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "cpp_oracle_strict.py")
try:
    SHARDS = max(1, int(os.environ.get("TRV_STRICT_SHARDS", "4")))
except ValueError:
    SHARDS = 4


def run_shard(k):
    r = subprocess.run([sys.executable, TOOL, "--shard", f"{k}/{SHARDS}"],
                       capture_output=True, text=True, cwd=ROOT, timeout=900)
    return k, r


def main():
    with ThreadPoolExecutor(max_workers=SHARDS) as ex:
        results = list(ex.map(run_shard, range(SHARDS)))
    bad = []
    for k, r in results:
        if r.returncode != 0:
            bad.append((k, r))
    if bad:
        for k, r in bad:
            print(f"FAIL shard {k} rc={r.returncode}")
            print((r.stdout + r.stderr).strip()[-500:])
        return 1

    sums = {}
    for _k, r in results:
        for line in (r.stdout + r.stderr).splitlines():
            m = re.match(r"\s*(\S[^=]*?)\s+((?:\w+=\d+\s*)+)$", line)
            if not m:
                continue
            tag = m.group(1).strip()
            if not tag.startswith(("L1", "L2", "L3", "L4", "L5")):
                continue
            d = sums.setdefault(tag, {})
            for key, val in re.findall(r"(\w+)=(\d+)", m.group(2)):
                d[key] = d.get(key, 0) + int(val)

    want = {
        "L1 exit/stdout": {"same": 75, "target": 1, "ub": 1},
        "L2 checksum": {"same": 70, "ub": 1, "skip": 6},
        "L3 gen-C": {"same": 73, "model": 2, "fail": 1, "ub": 1},
        "L4 negative": {"agree": 44, "subset": 9},
        "L5 opt/UB": {"same": 75, "ub": 1},
    }
    for tag, wantd in want.items():
        got = sums.get(tag, {})
        print(f"  {tag:14s} " + " ".join(f"{k}={v}" for k, v in got.items()))
        for key, val in wantd.items():
            if got.get(key, 0) != val:
                print(f"FAIL {tag} {key}={got.get(key,0)} 期望 {val}")
                return 1
    print(f"strict oracle L1–L5：PASS（{SHARDS} 分片，0 未分类差异）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
