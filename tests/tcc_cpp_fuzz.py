#!/usr/bin/env python3
"""T5 第二列 C++ 语料变异模糊。

取 T5 新增的 10 个 C++ 用例，随机替换整数字面量，生成变体；
单轨 HIR：同一变体交 host C 前端（build_cport）与 **tri-tcc 构建的 tricpp**
各产一份 .hir，逐字节比较；反例则比较 [类]+码。验证第二列在新语料形态上的稳定性。

用法：python3 tests/tcc_cpp_fuzz.py [N] [seed]
默认 N=40, seed=0（门禁确定性）。
"""
import os
import random
import re
import sys

import _bootstrap  # noqa: F401

from _build_cache import build_cport
from selfhost_l2_tcc import (ROOT, VM, build_tricpp, cat_code, guest,
                                   run, tcc_fresh)

NUM = re.compile(r"(?<![\w.])\d+(?![\w.])")


def mutate(src, rng):
    out = []
    pos = 0
    for m in NUM.finditer(src):
        out.append(src[pos:m.start()])
        out.append(str(rng.randint(0, 200)))
        pos = m.end()
    out.append(src[pos:])
    return "".join(out)


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 40
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    rng = random.Random(seed)
    base_dir = os.path.join(ROOT, "cpp", "tests")
    bases = sorted(f for f in os.listdir(base_dir)
                   if f.startswith(("test5", "test6")) and f.endswith(".cpp"))
    if not bases:
        print("  FAIL [corpus] test5*.cpp 不存在")
        return 1

    ok, why = tcc_fresh()
    print(f"  · tri-tcc：{why}")
    if not ok:
        print(f"  FAIL [tri-tcc] {why}")
        return 1
    outdir = _bootstrap.project_tmp("tcc_cpp_fuzz")
    os.makedirs(outdir, exist_ok=True)
    trv, err = build_tricpp(outdir)
    if err:
        print(f"  FAIL [build] {err}")
        return 1
    ref = build_cport()

    same = rej = bad = 0
    for i in range(n):
        base = rng.choice(bases)
        src = open(os.path.join(base_dir, base)).read()
        src = mutate(src, rng)
        tag = "fz%03d" % i
        cpp = os.path.join(outdir, tag + ".cpp")
        pyc = os.path.join(outdir, tag + ".py.hir")
        gc = os.path.join(outdir, tag + ".tcc.hir")
        for p in (pyc, gc):
            if os.path.exists(p):
                os.remove(p)
        with open(cpp, "w") as fp:
            fp.write(src)

        env = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
        p = run([ref, os.path.relpath(cpp, ROOT), os.path.relpath(pyc, ROOT)],
                timeout=120, env=env)
        g = guest(trv, [os.path.relpath(cpp, ROOT), os.path.relpath(gc, ROOT)])
        good = True
        detail = ""
        if p.returncode == 0:
            if g.returncode != 0:
                good, detail = False, f"guest reject rc={g.returncode}"
            elif open(pyc, "rb").read() != open(gc, "rb").read():
                good, detail = False, "byte diff"
            else:
                same += 1
        else:
            pc, pcode = cat_code((p.stdout or "") + (p.stderr or ""))
            gc_cat, gc_code = cat_code((g.stdout or "") + (g.stderr or ""))
            if g.returncode == 0:
                good, detail = False, "guest accepted"
            elif pc != gc_cat or (pc == "SemaError" and pcode != gc_code):
                good, detail = False, f"py={pc}:{pcode} guest={gc_cat}:{gc_code}"
            else:
                rej += 1
        if not good:
            bad += 1
            with open(os.path.join(outdir, tag + ".bad.cpp"), "w") as fp:
                fp.write(src)
            print(f"  FAIL [{tag}] base={base} {detail}")

    print(f"tcc C++ fuzz：{n} 例（seed={seed}）字节恒等 {same} / "
          f"拒绝一致 {rej} / {bad} FAIL")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
