#!/usr/bin/env python3
"""c-testsuite 外部语料门禁（ADR-48，2026-12-06 起语料入库、缺语料硬失败）。

语料 = gitlink 子模块 third_party/c-testsuite（上游 github.com/c-testsuite/c-testsuite @ 5c72756）。
此前语料放在不入库的 tmp/c-testsuite，缺失时静默 SKIP——干净 clone 上外部符合性测试被自动跳过，
等于没有这道门禁。现在：语料不在 = FAIL，并提示初始化子模块；只有显式设置 TRV_SKIP_EXTERNAL=1
才允许跳过，且打印醒目的 SKIP（给确实离线的环境留出口，不再静默）。

语料在时调用 tools/c99_corpus.py --strict：196 例必过，24 例必须精确命中
tests/c_testsuite_expectations.json 的分类，0 unexpected。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
CORPUS = os.environ.get("TRV_C99_CORPUS") or os.path.join(ROOT, "third_party/c-testsuite")   # 环境变量：自测「缺语料」用
RUNNER = os.path.join(ROOT, "tools/c99_corpus.py")


def main():
    if not os.path.isdir(os.path.join(CORPUS, "tests/single-exec")):
        if os.environ.get("TRV_SKIP_EXTERNAL") == "1":
            print("*** SKIP（TRV_SKIP_EXTERNAL=1 显式要求）：c-testsuite 语料不在，"
                  "外部符合性测试本次没有跑——这不是通过 ***")
            return 0
        print("FAIL: c-testsuite 语料不在 %s" % os.path.relpath(CORPUS, ROOT))
        print("      干净 clone 须先初始化子模块：git submodule update --init third_party/c-testsuite")
        print("      确实离线时可显式 TRV_SKIP_EXTERNAL=1 跳过（会打印醒目的 SKIP）")
        return 1
    r = subprocess.run([sys.executable, RUNNER, "--strict"], cwd=ROOT,
                       capture_output=True, text=True, timeout=600)
    print((r.stdout or "")[-2000:])
    if r.returncode != 0:
        print((r.stderr or "")[-500:])
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
