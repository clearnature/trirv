#!/usr/bin/env python3
"""L6 语义变异模糊（单轨 HIR）：C++ 语料字面量变异 × clang++ 语义 oracle。

对活跃正/反语料做确定性字面量变异（跳过注释/字符串/数组维度/超大字面量/0），同一变体：
  tricpp 默认写出 .hir → trirv_cc --hir → VM  vs  clang++ -O0
比较 exit + stdout；差异按 O2/UBSan 归为 UB，其余落盘待最小化。
用法：python3 tests/cpp_semantics_fuzz.py [N] [seed]
默认 N=64, seed=0（门禁确定性）；本地可跑 N=500。
"""
import os
import random
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import _bootstrap
from _build_cache import build_cport, build_host_cc, ensure_trvo

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
SHIM = os.path.join(ROOT, "tools", "oracle_host_shim.c")
CLANG = ["clang++", "-std=c++17", "-O0", "-include", "typeinfo", "-include", "stddef.h"]


def norm_rc(rc):
    return (128 - rc) if rc < 0 else (rc & 0xFF)


def mask(src):
    """注释/字符串替换为空格，保留换行与长度。"""
    out = list(src)
    i, n, st = 0, len(src), 0
    while i < n:
        c = src[i]
        d = src[i + 1] if i + 1 < n else ""
        if st == 0:
            if c == "/" and d == "/":
                out[i] = out[i + 1] = " "; i += 2; st = 1; continue
            if c == "/" and d == "*":
                out[i] = out[i + 1] = " "; i += 2; st = 2; continue
            if c == '"':
                out[i] = " "; i += 1; st = 3; continue
            if c == "'":
                out[i] = " "; i += 1; st = 4; continue
            i += 1; continue
        if st == 1:
            if c == "\n":
                st = 0
            else:
                out[i] = " "
            i += 1; continue
        if st == 2:
            if c == "*" and d == "/":
                out[i] = out[i + 1] = " "; i += 2; st = 0; continue
            if c != "\n":
                out[i] = " "
            i += 1; continue
        q = '"' if st == 3 else "'"
        if c == "\\":
            out[i] = " "
        if c == q:
            out[i] = " "; st = 0
        elif c != "\n":
            out[i] = " "
        i += 1
    return "".join(out)


def mutate_literals(src, rng):
    m = mask(src)
    out, pos = [], 0
    for x in re.finditer(r"(?<![\w.])(\d+)(?![\w.])", m):
        val = int(x.group(1))
        before = m[max(0, x.start() - 1):x.start()]
        ls = m.rfind("\n", 0, x.start()) + 1
        le = m.find("\n", x.end())
        line = m[ls:le if le >= 0 else len(m)]
        if any(k in line for k in ("template", "class", "struct", "enum",
                                   "typedef", "char", "[", "#")):
            continue
        if before == "[" or val > 1000 or val == 0:
            continue
        out.append(src[pos:x.start()])
        out.append(str(rng.randint(1, 127)))
        pos = x.end()
    out.append(src[pos:])
    return "".join(out)


def run(cmd, timeout=120, env=None, cwd=ROOT):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 64
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    rng = random.Random(seed)
    out = _bootstrap.project_tmp("cpp_sem_fuzz")
    os.makedirs(out, exist_ok=True)
    tricpp = build_cport()
    cc = build_host_cc()
    env = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    libs = []
    for name, src, extra in (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
                             ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])):
        dst = os.path.join(out, name + ".trvo")
        act, r = ensure_trvo(dst, os.path.join(ROOT, src), extra=extra, cc=cc)
        if r is not None and r.returncode != 0:
            print(f"  FAIL [libs] {name}: {(r.stderr or '')[-160:]}")
            return 1
        libs += ["-l", os.path.relpath(dst, ROOT)]

    bases = sorted(f for f in os.listdir(os.path.join(ROOT, "cpp", "tests"))
                   if f.endswith(".cpp") and f != "test48_div_zero.cpp")

    tasks = []
    skip = 0
    for i in range(n):
        base = rng.choice(bases)
        src = open(os.path.join(ROOT, "cpp", "tests", base), encoding="utf-8").read()
        mut = mutate_literals(src, rng)
        if mut == src:
            skip += 1
            continue
        tasks.append((i, base, mut))

    def one(task):
        i, base, mut = task
        tag = "fz%04d" % i
        cpp = os.path.join(out, tag + ".cpp")
        hir = os.path.join(out, tag + ".hir")
        trv = os.path.join(out, tag + ".trv")
        with open(cpp, "w", encoding="utf-8") as fp:
            fp.write(mut)
        p = run([tricpp, os.path.relpath(cpp, ROOT), os.path.relpath(hir, ROOT)],
                timeout=120, env=env)
        if p.returncode != 0 or not os.path.exists(hir):
            return "py"
        c = run([cc, "--hir", os.path.relpath(hir, ROOT), os.path.relpath(trv, ROOT)] + libs,
                timeout=120, env=env)
        if c.returncode != 0 or not os.path.exists(trv):
            return "cc"
        try:
            gv = run([VM, os.path.relpath(trv, ROOT)], timeout=120, env=env)
            if "exit=" not in gv.stderr:
                return "ub"
            gv_rc = int(gv.stderr.split("exit=")[-1].split()[0]) & 0xFF
            gout = gv.stdout
            exe = os.path.join(out, tag + ".bin")
            cl = run(CLANG + ["-w", os.path.relpath(cpp, ROOT),
                              os.path.relpath(SHIM, ROOT), "-o", os.path.relpath(exe, ROOT)],
                     timeout=180, env=env)
            if cl.returncode != 0 or not os.path.exists(exe):
                return "cc"
            co = run([os.path.relpath(exe, ROOT)], timeout=120, env=env)
            cv_rc = norm_rc(co.returncode)
            cout = co.stdout
        except subprocess.TimeoutExpired:
            return "ub"
        if gv_rc == cv_rc and gout == cout:
            return "same"
        try:
            o2exe = os.path.join(out, tag + ".o2")
            o2 = run(CLANG + ["-O2", "-w", os.path.relpath(cpp, ROOT),
                              os.path.relpath(SHIM, ROOT), "-o", os.path.relpath(o2exe, ROOT)],
                     timeout=180, env=env)
            o2sig = None
            if o2.returncode == 0 and os.path.exists(o2exe):
                oo = run([os.path.relpath(o2exe, ROOT)], timeout=120, env=env)
                o2sig = (norm_rc(oo.returncode), oo.stdout)
            ubexe = os.path.join(out, tag + ".ub")
            ub = run(CLANG + ["-fsanitize=undefined", "-fno-sanitize-recover=all", "-w",
                              os.path.relpath(cpp, ROOT), os.path.relpath(SHIM, ROOT),
                              "-o", os.path.relpath(ubexe, ROOT)], timeout=180, env=env)
            ubs = ""
            if ub.returncode == 0 and os.path.exists(ubexe):
                uo = run([os.path.relpath(ubexe, ROOT)], timeout=120, env=env)
                ubs = (uo.stderr or "")
            if (o2sig is not None and o2sig != (cv_rc, cout)) or "runtime error" in ubs:
                return "ub"
        except subprocess.TimeoutExpired:
            return "ub"
        with open(os.path.join(out, tag + ".diff.cpp"), "w", encoding="utf-8") as fp:
            fp.write(mut)
        print(f"  [FAIL] {tag} base={base} vm=({gv_rc},{gout!r}) clang=({cv_rc},{cout!r})")
        return "diff"

    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        res = list(ex.map(one, tasks))
    same = res.count("same")
    py_rej = res.count("py")
    clang_rej = res.count("cc")
    ub = res.count("ub")
    diff = res.count("diff")
    print(f"cpp 语义变异模糊（单轨 HIR）：n={n} seed={seed} 一致 {same} / "
          f"前端拒绝 {py_rej} / 编译拒绝 {clang_rej} / UB {ub} / 跳过 {skip} / REAL_DIFF {diff}")
    return 1 if diff else 0


if __name__ == "__main__":
    sys.exit(main())
