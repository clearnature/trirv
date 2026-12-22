#!/usr/bin/env python3
"""0.1.19 L2 自译校验：VM 上的 tricpp（trirv_cc 构建）对照 Golden 冻结期望。

口径（W3.6：Python 原型不再参与门禁）：
  - 正例：guest tricpp 产物 SHA-256 == Golden `lowered_sha256`
  - 反例：guest tricpp 拒绝（exit!=0）且 error 类 / SemaError 码与 Golden 一致
不依赖宿主 gcc 的 tricpp，只依赖 trirv_cc 构建的 TRV。
"""
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401
from _frozen_frontend import golden_entries, sha256_file
from selfhost_build import build_tricpp

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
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
    entries = golden_entries()
    pos = neg = 0
    bad = []
    for fn in tests:
        src = os.path.join("cpp", "tests", fn)
        gc = os.path.join(out, "guest.c")
        gc_rel = os.path.relpath(gc, ROOT)   # guest vdisk 只接受沙箱相对路径
        if os.path.exists(gc):
            os.remove(gc)
        e = entries.get(fn)
        if e is None:
            bad.append((fn, "Golden 缺条目"))
            continue
        g = run([VM, trv, "--", "--text", src, gc_rel])
        if e.get("kind") == "positive":
            if g.returncode != 0 or not os.path.exists(gc):
                bad.append((fn, f"guest reject rc={g.returncode}"))
                continue
            if sha256_file(gc) != e.get("lowered_sha256"):
                bad.append((fn, "byte diff"))
                continue
            pos += 1
        else:
            want_cls, want_code = e.get("error"), e.get("code")
            gc_cat, gc_code = cat_code(g.stdout + g.stderr)
            if g.returncode == 0:
                bad.append((fn, "guest accepted"))
            elif gc_cat != want_cls or (want_cls == "SemaError" and gc_code != want_code):
                bad.append((fn, f"class/code golden={want_cls}:{want_code} guest={gc_cat}:{gc_code}"))
            else:
                neg += 1

    for fn, why in bad[:10]:
        print(f"  FAIL [{fn}] {why}")
    print(f"L2 自译契约：{pos} 正例字节恒等 / {neg} 反例类码一致 / "
          f"{len(bad)} FAIL / {len(tests)} 总计")
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
