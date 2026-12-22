#!/usr/bin/env python3
"""cpp C 移植诊断类别契约套件（0.1.7；W3.6 Golden 冻结版）。
130 语料：正例接受；反例拒绝 + 异常类一致 + SemaError 码逐字一致
（Golden `error`/`code`；文案内容不比对，不再调用 Python 原型）。"""
import glob
import os
import re
import subprocess
import sys
import tempfile

from _build_cache import build_cport
from _frozen_frontend import golden_entries

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
CODE_RE = re.compile(r"\b(E0|N8|K1|K2|K3|R1)\b")


def build():
    return build_cport()


def expected_diag(e):
    if e.get("kind") == "positive":
        return ("OK", None)
    cls = e.get("error") or "OTHER"
    code = e.get("code") if cls == "SemaError" else None
    return ("REJ", (cls, code))


def c_diag(binp, f):
    r = subprocess.run([binp, "selftest-check", f], capture_output=True,
                       text=True, timeout=300, errors="replace")
    if r.returncode == 0:
        return ("OK", None)
    line = (r.stderr.splitlines() or [""])[0]
    if line.startswith("[SemaError]"):
        code = CODE_RE.search(line)
        return ("REJ", ("SemaError", code.group(1) if code else None))
    if line.startswith("[ParseError]"):
        return ("REJ", ("ParseError", None))
    if line.startswith("[LexError]"):
        return ("REJ", ("LexError", None))
    return ("REJ", ("OTHER", None))


def main():
    binp = build()
    entries = golden_entries()
    ok = fail = 0
    for f in sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp"))):
        tag = os.path.basename(f)
        e = entries.get(tag)
        if e is None:
            fail += 1
            print(f"  FAIL [{tag}] Golden 缺条目")
            continue
        exp = expected_diag(e)
        cd = c_diag(binp, f)
        if cd == exp:
            ok += 1
        else:
            fail += 1
            print(f"  FAIL [{tag}] golden={exp} c={cd}")
    print(f"cpp cport 诊断类别契约：{ok} PASS / {fail} FAIL")
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
