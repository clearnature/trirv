#!/usr/bin/env python3
"""L1–L5 严格 oracle 回归（0.1.40）。

跑 tools/cpp_oracle_strict.py 全语料，要求：
  - L1 exit/stdout：55 same / 1 target / 1 UB / 0 diff
  - L2 checksum(4)：51 same / 1 UB / 5 skip / 0 diff
  - L3 generated C：53 same / 2 model / 1 fail / 1 UB / 0 review
  - L4 negative：26 agree / 7 subset / 0 review
  - L5 opt/UB：55 same / 1 UB / 0 opt-diff / 0 ubsan-unexpected
  - 未分类/差异 = 0

慢套件（约 5 分钟）。full gate 覆盖；fast 门禁跳过。
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "cpp_oracle_strict.py")


def main():
    r = subprocess.run([sys.executable, TOOL], capture_output=True, text=True,
                       cwd=ROOT, timeout=900)
    out = r.stdout + r.stderr
    print(out.strip()[-600:])
    if r.returncode != 0:
        print("FAIL strict oracle：存在未分类差异（见上）")
        return 1
    want = {
        "L1 exit/stdout": {"same": 55, "target": 1, "ub": 1},
        "L2 checksum": {"same": 51, "ub": 1, "skip": 5},
        "L3 gen-C": {"same": 53, "model": 2, "fail": 1, "ub": 1},
        "L4 negative": {"agree": 26, "subset": 7},
        "L5 opt/UB": {"same": 55, "ub": 1},
    }
    for line in out.splitlines():
        m = re.match(r"\s*(\S[^=]*?)\s+((?:\w+=\d+\s*)+)$", line)
        if not m:
            continue
        tag = m.group(1).strip()
        if tag not in want:
            continue
        got = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", m.group(2))}
        for k, v in want[tag].items():
            if got.get(k, 0) != v:
                print(f"FAIL {tag} {k}={got.get(k,0)} 期望 {v}")
                return 1
    print("strict oracle L1–L5：PASS（0 未分类差异）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
