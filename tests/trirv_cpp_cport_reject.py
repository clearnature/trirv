#!/usr/bin/env python3
"""cpp C 移植诊断类别差分套件（0.1.7）。
74 语料：正例双接受；反例接受/拒绝一致 + 异常类一致 +
SemaError 码（E0/N8/K1/K2/K3/R1）逐字一致。文案内容不比对（规范）。
"""
import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
CODE_RE = re.compile(r"\b(E0|N8|K1|K2|K3|R1)\b")


def build():
    out = os.path.join(tempfile.gettempdir(), f"tricpp_rej_{os.getpid()}")
    srcs = sorted(glob.glob(os.path.join(CSRC, "*.c")))
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", CSRC, "-o", out] + srcs,
                       capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"tricpp 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def py_diag(f):
    r = subprocess.run([sys.executable, os.path.join(ROOT, "cpp", "transpiler.py"),
                        f, os.path.join(tempfile.gettempdir(), f"rej_py_{os.getpid()}.c")],
                       capture_output=True, text=True, timeout=300)
    if r.returncode == 0:
        return ("OK", None)
    m = re.search(r"\[(SemaError|ParseError|LexError|TypeError_)\]", r.stderr)
    cls = m.group(1) if m else "OTHER"
    code = CODE_RE.search(r.stderr) if cls == "SemaError" else None
    return ("REJ", (cls, code.group(1) if code else None))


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
    ok = fail = 0
    for f in sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp"))):
        tag = os.path.basename(f)
        ps, pd = py_diag(f)
        cs, cd = c_diag(binp, f)
        good = ps == cs and (ps == "OK" or pd == cd)
        if good:
            ok += 1
        else:
            fail += 1
            print(f"  FAIL [{tag}] py={ps}{pd} c={cs}{cd}")
    print(f"cpp cport 诊断类别契约：{ok} PASS / {fail} FAIL")
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
