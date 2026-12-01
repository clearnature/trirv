#!/usr/bin/env python3
"""L6 语义变异模糊：C++ 语料字面量变异 × clang 语义 oracle。

对 57 个正例的表达式字面量做确定性变异（跳过注释/字符串/数组维度/
超大字面量/0），同一变体：
  Python 前端 → C → trirv_cc → VM  vs  clang++ -O0
比较 exit + stdout。差异先做 UB 分类（clang -O2 自洽 / UBSan）；
UB 不计 REAL_DIFF，其余落盘待最小化。

用法：python3 tests/trirv_cpp_semantics_fuzz.py [N] [seed]
默认 N=64, seed=0（门禁确定性）；本地可跑 N=500。
"""
import os
import random
import subprocess
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import cpp_oracle_strict as st  # noqa: E402


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 64
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    rng = random.Random(seed)
    out = _bootstrap.project_tmp("cpp_sem_fuzz")
    os.makedirs(out, exist_ok=True)
    st.od.build_libs()
    bases = sorted(f for f in os.listdir(st.TESTDIR) if f.endswith(".cpp"))
    bases = [f for f in bases if f != "test48_div_zero.cpp"]

    # 变异体先在主线程按固定 seed 生成，保证确定性；随后每个变体独立
    # 编译/运行（文件按 tag 隔离），4 路并行只影响墙钟。
    tasks = []
    skip = 0
    for i in range(n):
        base = rng.choice(bases)
        src = open(os.path.join(st.TESTDIR, base)).read()
        mut = st.mutate_literals(src, rng)
        if mut == src:
            skip += 1
            continue
        tasks.append((i, base, mut))

    def one(task):
        i, base, mut = task
        tag = "fz%04d" % i
        cpp = os.path.join(out, tag + ".cpp")
        pyc = os.path.join(out, tag + ".py.c")
        trv = os.path.join(out, tag + ".trv")
        with open(cpp, "w") as fp:
            fp.write(mut)
        p = st.transpile(cpp, pyc)
        if p.returncode != 0:
            return "py"
        try:
            gv, gout, gerr = st.guest_run(pyc, trv)
            if gv is None:
                return "cc"
            cv, cout, cerr = st.clang_run(cpp, os.path.join(out, tag + ".bin"))
        except subprocess.TimeoutExpired:
            return "ub"
        if cv is None:
            with open(os.path.join(out, tag + ".clangfail.cpp"), "w") as fp:
                fp.write(mut)
            return "cc"
        if gv == cv and gout == cout:
            return "same"
        # 差异三分类：O2 自洽 / UBSan / 真差异
        try:
            o2 = st.clang_run(cpp, os.path.join(out, tag + ".o2"), ["-O2"])
            uu = st.clang_run(cpp, os.path.join(out, tag + ".ub"),
                              ["-fsanitize=undefined",
                               "-fno-sanitize-recover=all"])
            if (o2[0] is not None and (o2[0] != cv or o2[1] != cout)) or \
               (uu[0] is not None and "runtime error" in (uu[2] or "")):
                return "ub"
        except subprocess.TimeoutExpired:
            return "ub"
        with open(os.path.join(out, tag + ".diff.cpp"), "w") as fp:
            fp.write(mut)
        print(f"  [FAIL] {tag} base={base} vm=({gv},{gout!r}) "
              f"clang=({cv},{cout!r})")
        return "diff"

    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        res = list(ex.map(one, tasks))
    same = res.count("same")
    py_rej = res.count("py")
    clang_rej = res.count("cc")
    ub = res.count("ub")
    diff = res.count("diff")

    print(f"cpp 语义变异模糊：n={n} seed={seed} 一致 {same} / "
          f"前端拒绝 {py_rej} / clang 拒绝 {clang_rej} / UB {ub} / "
          f"跳过 {skip} / REAL_DIFF {diff}")
    return 1 if diff else 0


if __name__ == "__main__":
    sys.exit(main())
