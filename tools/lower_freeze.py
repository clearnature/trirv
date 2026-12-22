#!/usr/bin/env python3
"""lower 字节恒等的冻结 oracle（M4-08 / W4 第 1 步）。

原判据是「Python 原型 transpiler.py 的降级 C vs C 移植 tricpp 的降级 C 逐字节相同」。
退役 cpp/src 前先把 oracle 输出冻结：Golden 冻结物里每条正例已存 lowered_sha256，
本工具改为与它比对——transpiler.py 与 cpp/src 不再参与门禁。

用法：python3 tools/lower_freeze.py [tag …]
退出码 0 = 全部命中；1 = 有差异或拒绝面不符。
"""
import hashlib
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests"))
import _bootstrap  # noqa: F401
from _build_cache import build_cport

ROOT = _bootstrap._R
GOLDEN = os.path.join(ROOT, "tests", "golden", "routeb-449962d.json")


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def main():
    doc = json.load(open(GOLDEN, encoding="utf-8"))
    entries = doc["entries"]
    only = set(sys.argv[1:])
    tricpp = build_cport()
    out = _bootstrap.project_tmp("lower_freeze")
    os.makedirs(out, exist_ok=True)
    passed = failed = skipped = 0
    bad = []
    for name in sorted(entries):
        if only and name not in only:
            continue
        e = entries[name]
        src = os.path.join(ROOT, "cpp", "tests", name)
        dst = os.path.join(out, name.replace(".cpp", ".c"))
        if os.path.exists(dst):
            os.remove(dst)
        r = __import__("subprocess").run([tricpp, src, dst], cwd=ROOT,
                                         capture_output=True, text=True,
                                         env=dict(os.environ, TRV_CPP_IR="0"))
        if e.get("kind") != "positive":
            want = e.get("rc", 2)
            if r.returncode != want:
                failed += 1
                bad.append("%s 反例 rc=%r（冻结 rc=%r）" % (name, r.returncode, want))
            else:
                skipped += 1
            continue
        if r.returncode != 0 or not os.path.exists(dst):
            failed += 1
            bad.append("%s 降级失败 rc=%r" % (name, r.returncode))
            continue
        got = sha256(dst)
        if got != e.get("lowered_sha256"):
            failed += 1
            bad.append("%s 降级 C 与冻结件不同 %s != %s" % (name, got[:16], str(e.get("lowered_sha256"))[:16]))
        else:
            passed += 1
    print("lower_freeze: %d PASS / %d FAIL / %d 反例按预期拒绝" % (passed, failed, skipped))
    for b in bad[:10]:
        print("  FAIL", b)
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
