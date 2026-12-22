#!/usr/bin/env python3
"""cpp C 移植 parse 契约套件（0.1.4；W3.6 冻结快照版）。
130 语料 parse 结果对照冻结的 Python parse 面（ok / lex-parse 拒绝）：
tricpp selftest-parse 的 rc 必须与冻结期望一致；sema 层错误不涉 parse。"""
import glob
import os
import subprocess
import sys
import tempfile

from _build_cache import build_cport
from _frozen_frontend import snapshot

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")


def build():
    return build_cport()


def main():
    binp = build()
    frozen = snapshot().get("parse_ok", {})
    ok_n = parity_n = fails = 0
    for f in sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp"))):
        tag = os.path.basename(f)
        src = open(f).read()
        cf = os.path.join(tempfile.gettempdir(), f"parse_case_{os.getpid()}.cpp")
        open(cf, "w").write(src)
        want = frozen.get(tag)
        r = subprocess.run([binp, "selftest-parse", cf],
                           capture_output=True, text=True, timeout=180,
                           errors="replace")
        c_ok = r.returncode == 0
        if want is None:
            fails += 1
            print(f"  FAIL [{tag}] 冻结快照缺条目")
        elif want and c_ok:
            ok_n += 1
        elif not want and not c_ok:
            parity_n += 1
        else:
            fails += 1
            print(f"  FAIL [{tag}] want_ok={want} "
                  f"c_exit={r.returncode} {r.stderr.strip()[:70]}")
    total = ok_n + parity_n
    print(f"cpp cport parse 契约：{total} PASS / {fails} FAIL")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
