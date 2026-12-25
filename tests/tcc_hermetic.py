#!/usr/bin/env python3
"""T6a L1′ 产物 hermetic：tri-tcc 从源码构建 tricpp + 全部运行库。

口径：
  - 只用 tri-tcc（host 种子）+ cpp/c/*.c + guest 运行库源码；
  - 不链接任何 trirv_cc 产物（无 .trvo / 无 cc/bin/trirv_cc）；
  - 两次独立构建逐字节一致（确定性）；
  - --version / types / units + 一个 L2 样例 HIR 产物 SHA 命中
    `tests/golden/cpp_corpus_hir_sha.json`（单轨 HIR）。

T6b（guest tri-tcc 自举后重建 tricpp）不在本套件：tri-tcc 自身 C 源码
尚未能在 TriRV 上自编译（见 docs/TCC-BACKEND-PLAN.md T6 分析）。
"""
import json
import os
import sys

import _bootstrap  # noqa: F401

from selfhost_l2_tcc import (CFLAGS, LIBS, ROOT, TCC, VM, run,
                                   tcc_fresh)
from selfhost_l2_tcc import build_tricpp as build_tcc_tricpp
from _frozen_frontend import golden_entries, sha256_file


def build_in(outdir):
    os.makedirs(outdir, exist_ok=True)
    trv, err = build_tcc_tricpp(outdir)
    if err:
        return None, err
    return trv, None


def guest(trv, args, timeout=120):
    return run([VM, os.path.relpath(trv, ROOT), "--"] + args, timeout=timeout)


def main():
    ok, why = tcc_fresh()
    print(f"  · tri-tcc：{why}")
    if not ok:
        print(f"  FAIL [tri-tcc] {why}")
        return 1

    a = _bootstrap.project_tmp("tcc_hermetic/a")
    b = _bootstrap.project_tmp("tcc_hermetic/b")
    ta, ea = build_in(a)
    if ea:
        print(f"  FAIL [build-a] {ea}")
        return 1
    tb, eb = build_in(b)
    if eb:
        print(f"  FAIL [build-b] {eb}")
        return 1
    ba = open(ta, "rb").read()
    bb = open(tb, "rb").read()
    if ba != bb:
        print(f"  FAIL [determinism] {len(ba)} vs {len(bb)}")
        return 1

    for arg, want in (("--version", "tricpp 0.1.9"),
                      ("selftest-types", "types 自检：7 PASS / 0 FAIL"),
                      ("selftest-units", "units: 15 PASS / 0 FAIL")):
        g = guest(ta, [arg])
        if g.returncode != 0 or want not in (g.stdout + g.stderr):
            tail = [ln for ln in (g.stdout + g.stderr).splitlines() if ln.strip()]
            print(f"  FAIL [{arg}] rc={g.returncode} "
                  f"tail={tail[-1][:120] if tail else '(无输出)'}")
            return 1

    # 一个 L2 样例：tri-tcc 构建的 guest tricpp 产物 SHA 命中 Golden
    src = os.path.join("cpp", "tests", "test01_counter.cpp")
    gc = os.path.join(a, "guest.hir")
    want = json.load(open(os.path.join(ROOT, "tests", "golden",
                                       "cpp_corpus_hir_sha.json"), encoding="utf-8")).get("test01_counter.cpp")
    g = guest(ta, [src, os.path.relpath(gc, ROOT)])
    if g.returncode != 0:
        print(f"  FAIL [guest-sample] rc={g.returncode}")
        return 1
    if want is None or sha256_file(gc) != want:
        print("  FAIL [sample] sha != Golden")
        return 1

    print(f"L1′ hermetic H1：两次构建逐字节一致（{len(ba)} B）"
          f" / 无 trirv_cc 产物 / 自检+样例 PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
