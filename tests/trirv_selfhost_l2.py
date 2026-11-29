#!/usr/bin/env python3
"""0.1.19 L2 自译校验：VM 上的 tricpp（trirv_cc 构建）与 Python 原型逐字节对照。

口径：
  - 正例：guest tricpp 产物 == cpp/transpiler.py 产物（逐字节）
  - 反例：guest tricpp 拒绝（exit!=0）且 [类] + 码 与 Python 一致
不依赖宿主 gcc 的 tricpp，只依赖 trirv_cc 构建的 TRV。
"""
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401
from trirv_selfhost_build import build_tricpp

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PY = os.path.join(ROOT, "cpp", "transpiler.py")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def run(cmd, timeout=120):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout,
                          cwd=ROOT)


def cat_code(text):
    m = re.search(r"\[(SemaError|ParseError|LexError)\](?: ([A-Z]\d):)?", text)
    return (m.group(1), m.group(2)) if m else (None, None)


def main():
    out = _bootstrap.project_tmp("selfhost_l2")
    trv, err = build_tricpp(out)
    if err:
        print(f"  FAIL [build] {err}")
        return 1

    tests = sorted(f for f in os.listdir(os.path.join(ROOT, "cpp", "tests"))
                   if f.endswith(".cpp"))
    pos = neg = 0
    bad = []
    for fn in tests:
        src = os.path.join("cpp", "tests", fn)
        pyc = os.path.join(out, "py.c")
        gc = os.path.join(out, "guest.c")
        gc_rel = os.path.relpath(gc, ROOT)   # guest vdisk 只接受沙箱相对路径
        p = run([sys.executable, PY, src, pyc])
        if p.returncode == 0:
            g = run([VM, trv, "--", src, gc_rel])
            if g.returncode != 0:
                bad.append((fn, f"guest reject rc={g.returncode}"))
                continue
            if open(pyc, "rb").read() != open(gc, "rb").read():
                bad.append((fn, "byte diff"))
                continue
            pos += 1
        else:
            pc, pcode = cat_code((p.stdout or "") + (p.stderr or ""))
            g = run([VM, trv, "--", src, gc_rel])
            gc_cat, gc_code = cat_code(g.stdout + g.stderr)
            # 诊断口径：类必须一致；SemaError 比码，Parse/Lex 的 L 行号不逐字对齐
            if g.returncode == 0:
                bad.append((fn, "guest accepted"))
            elif pc != gc_cat or (pc == "SemaError" and pcode != gc_code):
                bad.append((fn, f"class/code py={pc}:{pcode} guest={gc_cat}:{gc_code}"))
            else:
                neg += 1

    for fn, why in bad[:10]:
        print(f"  FAIL [{fn}] {why}")
    print(f"L2 自译契约：{pos} 正例字节恒等 / {neg} 反例类码一致 / "
          f"{len(bad)} FAIL / {len(tests)} 总计")
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
