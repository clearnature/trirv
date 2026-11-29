#!/usr/bin/env python3
"""cpp cport 驱动/IO 契约套件（0.1.9）。
覆盖：--version/--help、usage 退出码、缺文件、坏输出路径、空文件、
NUL 输入、input==output、成功路径 stdout 静默。"""
import glob
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
OK = []


def build():
    out = os.path.join(tempfile.gettempdir(), f"tricpp_cli_{os.getpid()}")
    srcs = sorted(glob.glob(os.path.join(CSRC, "*.c")))
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", CSRC, "-o", out] + srcs,
                       capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"tricpp 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def check(tag, cond, detail=""):
    OK.append((tag, cond, detail))


def run(binp, args, **kw):
    return subprocess.run([binp] + args, capture_output=True, text=True,
                          timeout=120, errors="replace", **kw)


def main():
    binp = build()
    tmp = tempfile.mkdtemp(prefix="cli_")
    good = os.path.join(tmp, "good.cpp")
    open(good, "w").write(open(os.path.join(ROOT, "cpp", "tests",
                                           "test01_counter.cpp")).read())
    out = os.path.join(tmp, "out.c")

    r = run(binp, [])
    check("no_args", r.returncode == 2 and "usage:" in r.stderr, r.stderr[:60])
    r = run(binp, [good])
    check("one_arg", r.returncode == 2 and "usage:" in r.stderr, r.stderr[:60])
    r = run(binp, [good, out, "extra"])
    check("three_args", r.returncode == 2 and "usage:" in r.stderr, r.stderr[:60])
    r = run(binp, ["selftest-nope", good])
    check("unknown_mode", r.returncode == 2 and "usage:" in r.stderr, r.stderr[:60])
    r = run(binp, ["--version"])
    check("version", r.returncode == 0 and r.stdout.startswith("tricpp "),
          r.stdout.strip())
    r = run(binp, ["--help"])
    check("help", r.returncode == 0 and "usage:" in r.stdout, r.stdout[:40])
    r = run(binp, [os.path.join(tmp, "missing.cpp"), out])
    check("missing_input", r.returncode == 2 and "No such file" in r.stderr,
          r.stderr[:60])
    r = run(binp, [good, os.path.join(tmp, "no", "such", "out.c")])
    check("bad_output", r.returncode == 2 and "No such file" in r.stderr,
          r.stderr[:60])
    empty = os.path.join(tmp, "empty.cpp")
    open(empty, "w").write("")
    r = run(binp, [empty, out])
    check("empty_input", r.returncode == 2 and "[ParseError]" in r.stderr,
          r.stderr[:60])
    nul = os.path.join(tmp, "nul.cpp")
    open(nul, "wb").write(b"int main(){return 0;}\x00junk")
    r = run(binp, [nul, out])
    check("nul_input", r.returncode == 2 and "[LexError]" in r.stderr,
          r.stderr[:60])
    same = os.path.join(tmp, "same.cpp")
    open(same, "w").write(open(good).read())
    r = run(binp, [same, same])
    body = open(same, errors="replace").read()
    check("in_eq_out", r.returncode == 0 and "int main(void)" in body,
          f"rc={r.returncode} bytes={len(body)}")
    r = run(binp, [good, out])
    check("success_silent", r.returncode == 0 and r.stdout == "" and
          os.path.exists(out), f"stdout={r.stdout[:40]!r}")

    fail = 0
    for tag, cond, detail in OK:
        if not cond:
            fail += 1
            print(f"  FAIL [{tag}] {detail}")
    print(f"cpp cport 驱动契约：{len(OK) - fail} PASS / {fail} FAIL")
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
