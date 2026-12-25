#!/usr/bin/env python3
"""0.1.19 L2 自译校验：VM 上的 tricpp（trirv_cc 构建）对照 Golden 冻结期望。

口径（单轨 HIR，ADR adr-no-exceptions-single-hir.md）：
  - 活跃语料 60 正例：guest tricpp 默认写 .hir，SHA-256 == HIR golden `cpp_corpus_hir_sha.json`
  - 53 反例：guest tricpp 拒绝（exit!=0）且 error 类 / SemaError 码与 Golden 一致
  - 17 条 EH 正例已归档 tests/archive/eh/：guest 逐条断言确定性拒收、无产物
不依赖宿主 gcc 的 tricpp，只依赖 trirv_cc 构建的 TRV。
"""
import json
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
    hir_golden = json.load(open(os.path.join(ROOT, "tests", "golden",
                                             "cpp_corpus_hir_sha.json"), encoding="utf-8"))
    pos = neg = eh = 0
    bad = []
    for fn in tests:
        src = os.path.join("cpp", "tests", fn)
        gc = os.path.join(out, "guest.hir")
        gc_rel = os.path.relpath(gc, ROOT)   # guest vdisk 只接受沙箱相对路径
        if os.path.exists(gc):
            os.remove(gc)
        e = entries.get(fn)
        if e is None:
            bad.append((fn, "Golden 缺条目"))
            continue
        g = run([VM, trv, "--", src, gc_rel])
        if e.get("kind") == "positive":
            if g.returncode != 0 or not os.path.exists(gc):
                bad.append((fn, f"guest reject rc={g.returncode} tail={(g.stdout + g.stderr)[-120:]}"))
                continue
            if sha256_file(gc) != hir_golden.get(fn):
                bad.append((fn, "HIR byte diff"))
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

    eh_dir = os.path.join(ROOT, "tests", "archive", "eh")
    for fn in sorted(f for f in os.listdir(eh_dir) if f.endswith(".cpp")):
        src = os.path.join("tests", "archive", "eh", fn)
        gc = os.path.join(out, "guest_eh.hir")
        gc_rel = os.path.relpath(gc, ROOT)
        if os.path.exists(gc):
            os.remove(gc)
        g = run([VM, trv, "--", src, gc_rel])
        if g.returncode != 0 and not os.path.exists(gc):
            eh += 1
        else:
            bad.append((fn, f"EH archive not rejected rc={g.returncode} out={os.path.exists(gc)}"))

    for fn, why in bad[:10]:
        print(f"  FAIL [{fn}] {why}")
    print(f"L2 自译契约（单轨 HIR）：{pos} 正例 HIR 恒等 / {neg} 反例类码一致 / "
          f"{eh} EH 归档拒收 / {len(bad)} FAIL / {len(tests)} 活跃 + 17 归档")
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
