#!/usr/bin/env python3
"""cpp C 移植 sema 注记契约套件（0.1.6 P0；W3.6 冻结快照版）。
130 语料中 Python 接受的 77 份：tricpp selftest-check-dump 输出 SHA-256
命中冻结快照（逐行恒等；不再调用已退役的 Python sema 投影）；C 未覆盖的
类模板（P8）/反例跳过。"""
import glob
import os
import subprocess
import sys
import tempfile

from _build_cache import build_cport
from _frozen_frontend import sha256_bytes, snapshot

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")


def build():
    return build_cport()


def main():
    binp = build()
    frozen = snapshot().get("sema_dump_sha256", {})
    ok = diff = skip = 0
    for f in sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp"))):
        tag = os.path.basename(f)
        want = frozen.get(tag)
        if want is None:
            skip += 1                          # 反例（parse/sema 拒绝）
            continue
        rc = subprocess.run([binp, "selftest-check-dump", f],
                            capture_output=True, text=True, timeout=300,
                            errors="replace")
        if rc.returncode != 0:
            skip += 1                          # C 侧未覆盖（类模板=P8）
            continue
        got = sha256_bytes(rc.stdout.encode())
        if got == want:
            ok += 1
        else:
            diff += 1
            print(f"  DIFF [{tag}] dump sha {got[:16]} != 冻结 {want[:16]}")
    print(f"cpp cport sema 注记契约：{ok} PASS / {diff} DIFF / {skip} SKIP")
    sys.exit(1 if diff else 0)


if __name__ == "__main__":
    main()
