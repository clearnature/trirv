#!/usr/bin/env python3
"""cpp 严格 oracle：L1 观测面 / L2 检查点校验和 / L3 生成 C / L4 负例 / L5 优化+UB。

替代 cpp_oracle_diff.py 的「只比最终 8-bit exit」口径。分层：
  L1  exit + stdout（stderr 暂不比较；当前语料 stdout 为空，仍保留通道）
  L2  每个函数返回值累加进 4 个滚动校验和（乘数 131/137/149/157），
      main 返回 acc；无函数调用，异常路径不产生探测假差异
  L3  生成的 C 交宿主 clang（可移植 flags），与 VM 比 exit/stdout；
      宿主 ABI/EH 差异按已知清单分类
  L4  负例：前端拒绝 vs clang 拒绝；7 个 clang 接受项=子集白名单
  L5  clang -O0/-O2/-Os 自洽 + UBSan；test48 除零 UB 单独分类

L0（Python/C/tri-tcc 产物恒等）由 tests/trirv_selfhost_l2*.py 覆盖，
本工具不重复跑。L6 语义变异模糊见 tests/trirv_cpp_semantics_fuzz.py；
L7 跨后端运行时见 tests/trirv_cpp_cross_backend.py。

用法：
  python3 tools/cpp_oracle_strict.py [--only PATTERN] [--verbose]
退出码：0 = 无未分类差异；1 = 有 REVIEW/DIFF。
"""
import glob
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import _bootstrap  # noqa: E402
import cpp_oracle_diff as od  # noqa: E402

PY = od.PY
CC = od.CC
VM = od.VM
OUT = _bootstrap.project_tmp("oracle_strict")

# 已知分类（新增项必须显式入册，否则 REVIEW 失败）
NEG_SUBSET = {
    "test33b_unrelated": "dynamic_cast 无关类型（子集限制）",
    "test35b_rethrow": "bare rethrow（子集限制）",
    "test36b_rethrow_scope": "catch 外 bare rethrow（子集限制）",
    "test44b_same_slot": "多基同名虚槽（子集限制）",
    "test46b_freedfl": "自由函数默认实参（子集限制）",
    "test47b_eh_nineint": "EH 对象 >72B（资源上限）",
    "test47d_deep_blocks": "块嵌套深度帽（资源上限）",
}
L2_SKIP = {
    "test08a_n8_ref", "test17_ctor_expr", "test18_struct_assign",
    "test30_newdel", "test59_class_byvalue",
}
GEN_FAIL = {
    "test02_vector", "test17_ctor_expr", "test18_struct_assign",
    "test22_nested", "test30_newdel", "test31_casts",
    "test57_fwd_method", "test59_class_byvalue",
}
GEN_DIFF = {
    "test38_exinherit": "宿主 ABI/EH 布局",
    "test47e_eh_eightint": "宿主 ABI/EH 布局",
    "test48_div_zero": "有意除零 trap（UB）",
}
CHECKSUM_MULTS = (131, 137, 149, 157)
CLANG = ["clang++", "-std=c++17", "-O0", "-include", "typeinfo",
         "-include", "stddef.h"]
GEN_FLAGS = ["-std=gnu11", "-O0", "-Dbool=int",
             "-Wno-implicit-function-declaration",
             "-Wno-incompatible-function-pointer-types",
             "-Wno-incompatible-pointer-types",
             "-include", "stdlib.h", "-include", "string.h",
             "-include", "stdio.h"]
TESTDIR = os.path.join(ROOT, "cpp", "tests")
SHIM = os.path.join(ROOT, "tools", "oracle_host_shim.c")


def run(cmd, timeout=180):
    return subprocess.run(cmd, capture_output=True, text=True,
                          errors="replace", cwd=ROOT, timeout=timeout)


def norm_rc(rc):
    return (128 - rc) if rc < 0 else (rc & 0xFF)


def mask(src):
    """注释/字符串替换为空格，保留换行与长度（定位 return/主函数边界）。"""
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


def main_ranges(m):
    rs = []
    for x in re.finditer(r"\bint\s+main\s*\(", m):
        b = m.find("{", x.end())
        if b < 0:
            continue
        d, e = 0, b
        for j in range(b, len(m)):
            if m[j] == "{":
                d += 1
            elif m[j] == "}":
                d -= 1
                if d == 0:
                    e = j
                    break
        rs.append((b, e))
    return rs


def checksum_src(src, mult):
    """每个 return 的值累加进滚动校验和；main 返回 acc（可观测）。"""
    m = mask(src)
    ranges = main_ranges(m)
    rets = []
    for x in re.finditer(r"\breturn\b", m):
        p = x.end()
        j = m.find(";", p)
        if j < 0:
            continue
        expr = src[p:j].strip()
        if not expr:
            continue
        inmain = any(b <= x.start() <= e for b, e in ranges)
        rets.append((x.start(), j, expr, inmain))
    out = src
    for st, j, expr, inmain in reversed(rets):
        acc = (f"__oracle_acc = (__oracle_acc * {mult} + "
               f"(__pt % 251) + 251) % 251;")
        rv = "__oracle_acc" if inmain else "__pt"
        rep = "{ int __pt = (%s); %s return %s; }" % (expr, acc, rv)
        out = out[:st] + rep + out[j + 1:]
    return "int __oracle_acc = 0;\n" + out


def mutate_literals(src, rng):
    """只改表达式区十进制字面量：跳过注释/字符串/数组维度/超大字面量。"""
    m = mask(src)
    out, pos = [], 0
    for x in re.finditer(r"(?<![\w.])(\d+)(?![\w.])", m):
        val = int(x.group(1))
        before = m[max(0, x.start() - 1):x.start()]
        ls = m.rfind("\n", 0, x.start()) + 1
        le = m.find("\n", x.end())
        line = m[ls:le if le >= 0 else len(m)]
        # 只变异可执行表达式：跳过声明/模板/枚举/字符/数组维度/预处理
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


def transpile(src_path, c_path):
    return run([sys.executable, PY, os.path.relpath(src_path, ROOT),
                os.path.relpath(c_path, ROOT)], timeout=120)


def guest_run(c_path, trv_path):
    c = run([CC, os.path.relpath(c_path, ROOT),
             os.path.relpath(trv_path, ROOT)] + od.LIBS
            + ["-I", "cpp/c/port"], timeout=120)
    if c.returncode != 0:
        return None, None, (c.stdout + c.stderr).strip()[-120:]
    v = run([VM, os.path.relpath(trv_path, ROOT)], timeout=120)
    if "exit=" not in v.stderr:
        return None, None, v.stderr.strip()[-120:]
    return int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF, v.stdout, ""


def clang_run(src_path, exe_path, extra=None, timeout=180):
    cmd = CLANG + (extra or []) + [os.path.relpath(src_path, ROOT),
                                   os.path.relpath(SHIM, ROOT),
                                   "-o", os.path.relpath(exe_path, ROOT)]
    c = run(cmd, timeout=timeout)
    if c.returncode != 0:
        return None, None, c.stderr
    o = run([os.path.relpath(exe_path, ROOT)], timeout=120)
    return norm_rc(o.returncode), o.stdout, o.stderr


def summary_line(tag, counts):
    parts = [f"{k}={v}" for k, v in counts.items() if v]
    return f"  {tag:14s} " + (" ".join(parts) if parts else "none")


def main():
    verbose = "--verbose" in sys.argv
    only = None
    if "--only" in sys.argv:
        only = sys.argv[sys.argv.index("--only") + 1]
    shard = None
    if "--shard" in sys.argv:
        k, n = sys.argv[sys.argv.index("--shard") + 1].split("/")
        shard = (int(k), int(n))
    global OUT
    if shard:
        # 分片：输出与 guest libs 目录隔离，避免并行写冲突
        OUT = _bootstrap.project_tmp(f"oracle_strict_s{shard[0]}")
        od.OUT = _bootstrap.project_tmp(f"cpp_oracle_s{shard[0]}")
        od.LIBS = []
    os.makedirs(OUT, exist_ok=True)
    od.build_libs()
    files = sorted(os.path.basename(f)[:-4]
                   for f in glob.glob(os.path.join(TESTDIR, "*.cpp")))
    if only:
        files = [f for f in files if re.search(only, f)]
    if shard:
        files = [f for i, f in enumerate(files) if i % shard[1] == shard[0]]
    l1 = {"same": 0, "target": 0, "ub": 0, "diff": 0, "clang_fail": 0}
    l2 = {"same": 0, "ub": 0, "skip": 0, "diff": 0, "review": 0}
    l3 = {"same": 0, "model": 0, "fail": 0, "ub": 0, "diff": 0, "review": 0}
    l4 = {"agree": 0, "subset": 0, "review": 0}
    l5 = {"same": 0, "ub": 0, "opt_diff": 0, "ubsan": 0, "review": 0}
    pos = neg = 0
    bad = []

    for fn in files:
        src = os.path.join(TESTDIR, fn + ".cpp")
        csrc = os.path.join(OUT, fn + ".py.c")

        # ---- L4 negative parity ----
        p = transpile(src, csrc)
        if p.returncode != 0:
            neg += 1
            cl = run(CLANG + [os.path.relpath(src, ROOT), "-fsyntax-only"])
            if cl.returncode != 0:
                l4["agree"] += 1
                if verbose:
                    print(f"  NEG_AGREE      {fn}")
            elif fn in NEG_SUBSET:
                l4["subset"] += 1
                if verbose:
                    print(f"  NEG_SUBSET     {fn}: {NEG_SUBSET[fn]}")
            else:
                l4["review"] += 1
                bad.append(("NEG_REVIEW", fn, "clang 接受但前端拒绝"))
                print(f"  NEG_REVIEW     {fn}: clang 接受但前端拒绝")
            continue
        pos += 1

        # ---- L1 exit/stdout ----
        trv = os.path.join(OUT, fn + ".trv")
        ve, vout, err = guest_run(csrc, trv)
        if ve is None:
            l1["diff"] += 1
            bad.append(("GUEST_FAIL", fn, err))
            print(f"  GUEST_FAIL     {fn}: {err}")
            continue
        target_model = False
        oe, oout, oerr = clang_run(src, os.path.join(OUT, fn + ".o0"))
        if oe is None:
            if "cast from pointer to smaller type 'int' loses information" in (oerr or ""):
                l1["target"] += 1
                target_model = True
                if verbose:
                    print(f"  TARGET_MODEL   {fn}")
            else:
                l1["clang_fail"] += 1
                bad.append(("CLANG_FAIL", fn, (oerr or "").splitlines()[:1]))
                print(f"  CLANG_FAIL     {fn}: {(oerr or '').splitlines()[:1]}")
                continue
        elif fn == "test48_div_zero":
            l1["ub"] += 1
        elif ve == oe and vout == oout:
            l1["same"] += 1
        else:
            l1["diff"] += 1
            bad.append(("L1_DIFF", fn, f"vm=({ve},{vout!r}) clang=({oe},{oout!r})"))
            print(f"  L1_DIFF        {fn}: vm={ve} clang={oe}")

        # ---- L2 rolling checksum ----
        if fn == "test48_div_zero":
            l2["ub"] += 1
        else:
            vmvals, clvals, l2err = [], [], ""
            def one_variant(mult):
                ins = checksum_src(open(src).read(), mult)
                icpp = os.path.join(OUT, f"{fn}.cs{mult}.cpp")
                ic = os.path.join(OUT, f"{fn}.cs{mult}.c")
                itrv = os.path.join(OUT, f"{fn}.cs{mult}.trv")
                with open(icpp, "w") as fp:
                    fp.write(ins)
                p2 = transpile(icpp, ic)
                if p2.returncode != 0:
                    return ("py", None, None)
                gv, _, _ = guest_run(ic, itrv)
                if gv is None:
                    return ("cc", None, None)
                cv, _, _ = clang_run(icpp, os.path.join(OUT, f"{fn}.cs{mult}"))
                if cv is None:
                    return ("clang", None, None)
                return (None, gv, cv)
            with ThreadPoolExecutor(max_workers=1 if shard else len(CHECKSUM_MULTS)) as ex:
                rs = list(ex.map(one_variant, CHECKSUM_MULTS))
            for err, gv, cv in rs:
                if err:
                    l2err = err
                    break
                vmvals.append(gv)
                clvals.append(cv)
            if l2err:
                if fn in L2_SKIP or target_model:
                    l2["skip"] += 1
                    if verbose:
                        print(f"  L2_SKIP        {fn}: {l2err}")
                else:
                    l2["review"] += 1
                    bad.append(("L2_REVIEW", fn, l2err))
                    print(f"  L2_REVIEW      {fn}: instrumentation {l2err}")
            elif vmvals != clvals:
                l2["diff"] += 1
                bad.append(("L2_DIFF", fn, f"vm={vmvals} clang={clvals}"))
                print(f"  L2_DIFF        {fn}: vm={vmvals} clang={clvals}")
            else:
                l2["same"] += 1
                if verbose:
                    print(f"  L2_SAME        {fn}: {vmvals}")

        # ---- L3 generated C on host clang ----
        gexe = os.path.join(OUT, fn + ".gen")
        gc = run(["clang"] + GEN_FLAGS + [os.path.relpath(csrc, ROOT),
                                          os.path.relpath(SHIM, ROOT),
                                          "-o", os.path.relpath(gexe, ROOT)])
        if gc.returncode != 0:
            if fn in GEN_FAIL:
                l3["fail"] += 1
                if verbose:
                    print(f"  GEN_MODEL_FAIL {fn}")
            else:
                l3["review"] += 1
                bad.append(("GEN_FAIL", fn, gc.stderr.splitlines()[:1]))
                print(f"  GEN_FAIL       {fn}: {gc.stderr.splitlines()[:1]}")
        else:
            go = run([os.path.relpath(gexe, ROOT)], timeout=60)
            ge = norm_rc(go.returncode)
            if ge == ve and go.stdout == vout:
                l3["same"] += 1
            elif fn in GEN_DIFF:
                if fn == "test48_div_zero":
                    l3["ub"] += 1
                else:
                    l3["model"] += 1
                if verbose:
                    print(f"  GEN_KNOWN_DIFF {fn}: {GEN_DIFF[fn]}")
            else:
                l3["diff"] += 1
                bad.append(("GEN_DIFF", fn, f"vm={ve} clangC={ge}"))
                print(f"  GEN_DIFF       {fn}: vm={ve} clangC={ge}")

        # ---- L5 optimization/UB ----
        if oe is None:
            continue
        if fn == "test48_div_zero":
            l5["ub"] += 1
            continue
        consistent = True
        for mode, extra in (("o2", ["-O2"]), ("os", ["-Os"])):
            me, mout, merr = clang_run(src, os.path.join(OUT, fn + "." + mode), extra)
            if me is None:
                l5["review"] += 1
                bad.append(("OPT_BUILD_FAIL", fn, (merr or "").splitlines()[:1]))
                print(f"  OPT_BUILD_FAIL {fn}:{mode}")
                consistent = False
                break
            if me != oe or mout != oout:
                l5["opt_diff"] += 1
                bad.append(("OPT_DIFF", fn, f"O0={oe} {mode}={me}"))
                print(f"  OPT_DIFF       {fn}: O0={oe} {mode}={me}")
                consistent = False
                break
        if consistent:
            l5["same"] += 1
        ue, uout, uerr = clang_run(
            src, os.path.join(OUT, fn + ".ub"),
            ["-fsanitize=undefined", "-fno-sanitize-recover=all"])
        if ue is not None and "runtime error" in (uerr or ""):
            l5["ubsan"] += 1
            bad.append(("UBSAN", fn, [ln for ln in uerr.splitlines()
                                      if "runtime error" in ln][:1]))
            print(f"  UBSAN          {fn}")

    print()
    print("=" * 72)
    print(f"strict oracle：{pos + neg}（正 {pos} / 反 {neg}）")
    print(summary_line("L1 exit/stdout", l1))
    print(summary_line("L2 checksum", l2))
    print(summary_line("L3 gen-C", l3))
    print(summary_line("L4 negative", l4))
    print(summary_line("L5 opt/UB", l5))
    print(f"未分类/差异：{len(bad)}")
    print("=" * 72)
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
