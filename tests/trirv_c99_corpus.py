#!/usr/bin/env python3
"""c-testsuite 外部语料门禁（语料存在时）。

corpus 默认 tmp/c-testsuite（不入库）；缺失时 SKIP，不阻断新 clone。
存在时调用 tools/c99_corpus.py --strict：195 例必过，25 例必须
精确命中 tests/c_testsuite_expectations.json 的分类。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
CORPUS = os.path.join(ROOT, "tmp/c-testsuite")
RUNNER = os.path.join(ROOT, "tools/c99_corpus.py")


def main():
    if not os.path.isdir(os.path.join(CORPUS, "tests/single-exec")):
        print("SKIP: c-testsuite corpus not present (tmp/c-testsuite)")
        return 0
    r = subprocess.run([sys.executable, RUNNER, "--strict"], cwd=ROOT,
                       capture_output=True, text=True, timeout=600)
    print((r.stdout or "")[-2000:])
    if r.returncode != 0:
        print((r.stderr or "")[-500:])
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
