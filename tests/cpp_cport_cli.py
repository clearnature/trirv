#!/usr/bin/env python3
"""cpp cport 驱动/IO 契约套件（单轨 HIR）。

覆盖：--version/--help、usage 退出码、缺文件、坏输出路径、空文件、
NUL 输入、input==output、成功路径 stdout 静默、默认写 .hir；
旧 --text / TRV_CPP_IR=0 显式报错退出且不留产物。"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
REMOVED = "--text / TRV_CPP_IR=0 removed; use default HIR path"
OK = []


def build():
    return build_cport()


def check(tag, cond, detail=""):
    OK.append((tag, cond, detail))


def clean_env(**extra):
    e = dict(os.environ)
    e.pop("TRV_CPP_IR", None)
    e.update(extra)
    return e


def run(binp, args, env=None, **kw):
    kw.setdefault("env", clean_env() if env is None else env)
    return subprocess.run([binp] + args, capture_output=True, text=True,
                          timeout=120, errors="replace", **kw)


def main():
    binp = build()
    tmp = _bootstrap.run_dir()
    os.makedirs(tmp, exist_ok=True)
    good = os.path.join(tmp, "good.cpp")
    open(good, "w").write(open(os.path.join(ROOT, "cpp", "tests",
                                           "test01_counter.cpp")).read())
    out = os.path.join(tmp, "out.hir")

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
    check("help", r.returncode == 0 and "usage:" in r.stdout
          and "output.hir" in r.stdout and "--text" not in r.stdout, r.stdout[:120])
    r = run(binp, [os.path.join(tmp, "missing.cpp"), out])
    check("missing_input", r.returncode == 2 and "No such file" in r.stderr,
          r.stderr[:60])
    r = run(binp, [good, os.path.join(tmp, "no", "such", "out.hir")])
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
    check("in_eq_out", r.returncode == 0 and body.startswith("HIR 1\n")
          and "FUNC main " in body, f"rc={r.returncode} bytes={len(body)}")
    if os.path.exists(out):
        os.remove(out)
    r = run(binp, [good, out])
    check("success_silent", r.returncode == 0 and r.stdout == ""
          and os.path.exists(out) and open(out, errors="replace").read().startswith("HIR 1\n"),
          f"stdout={r.stdout[:40]!r}")

    # 显式 TRV_CPP_IR=1 与默认同产物
    out1 = os.path.join(tmp, "out_one.hir")
    if os.path.exists(out1):
        os.remove(out1)
    r1 = run(binp, [good, out1], env=clean_env(TRV_CPP_IR="1"))
    check("explicit_one_hir", r1.returncode == 0 and os.path.exists(out1)
          and os.path.exists(out)
          and open(out1, "rb").read() == open(out, "rb").read(),
          f"rc={r1.returncode}")

    # 旧 flag / 旧环境：必须明确报错、非零、无产物（不静默回落）
    leg_out = os.path.join(tmp, "legacy_env.hir")
    if os.path.exists(leg_out):
        os.remove(leg_out)
    r = run(binp, [good, leg_out], env=clean_env(TRV_CPP_IR="0"))
    check("legacy_env_error", r.returncode != 0 and REMOVED in r.stderr
          and not os.path.exists(leg_out), (r.returncode, r.stderr[-160:]))
    txt_out = os.path.join(tmp, "legacy_text.hir")
    if os.path.exists(txt_out):
        os.remove(txt_out)
    r = run(binp, ["--text", good, txt_out], env=clean_env())
    check("legacy_text_error", r.returncode != 0 and REMOVED in r.stderr
          and not os.path.exists(txt_out), (r.returncode, r.stderr[-160:]))

    fail = 0
    for tag, cond, detail in OK:
        if not cond:
            fail += 1
            print(f"  FAIL [{tag}] {detail}")
    print(f"cpp cport 驱动契约：{len(OK) - fail} PASS / {fail} FAIL")
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
