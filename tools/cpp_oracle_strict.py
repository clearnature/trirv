#!/usr/bin/env python3
"""cpp 严格 oracle：L1 观测面 / L2 检查点校验和 / L3 生成 C / L4 负例 / L5 优化+UB。

替代 cpp_oracle_diff.py 的「只比最终 8-bit exit」口径。分层：
  L1  exit + stdout（stderr 暂不比较；当前语料 stdout 为空，仍保留通道）
  L2  每个函数返回值累加进 4 个滚动校验和（乘数 131/137/149/157），
      main 返回 acc；无函数调用，异常路径不产生探测假差异
  L3  生成的 C 交宿主 clang（可移植 flags），与 VM 比 exit/stdout；
      宿主 ABI/EH 差异按已知清单分类
  L4  负例：前端拒绝 vs clang 拒绝；clang 接受项=子集白名单（NEG_SUBSET 显式入册）
  L5  clang -O0/-O2/-Os 自洽 + UBSan；test48 除零 UB 单独分类

L0（Python/C/tri-tcc 产物恒等）由 tests/selfhost_l2*.py 覆盖，
本工具不重复跑。L6 语义变异模糊见 tests/cpp_semantics_fuzz.py；
L7 跨后端运行时见 tests/cpp_cross_backend.py。

用法：
  python3 tools/cpp_oracle_strict.py [--only PATTERN] [--verbose]
退出码：0 = 无未分类差异；1 = 有 REVIEW/DIFF。
"""
import glob
import hashlib
import json
import os
import re
import subprocess
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import _bootstrap  # noqa: E402
import cpp_oracle_diff as od  # noqa: E402

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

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
    "test70b_char_multichar": "多字符字面量 'ab'（子集限制；C++ 实现为定义整型值）",
    "test70c_char_range": "字符字面量 >242：三值目标 char 值域 0..242（\xff 宿主为 -1）",
}
L2_SKIP = {
    "test08a_n8_ref", "test17_ctor_expr", "test18_struct_assign",
    "test30_newdel", "test59_class_byvalue",
    # 2026-12-05：插桩把每个 return 改写成 `int __pt = (…)`，只适用整型返回值
    "test66_compound_assign",   # 含 int* 返回的函数（指针→整数被前端正确拒绝）
}
# 2026-12-05 第二档：自由函数前向声明 + ctor/dtor 上浮 `return;` + RAII 构造标志
# 初始化落地后，test02/17/18/22/30/57/59 的降级 C 在宿主上可编可跑（7 条从本名单
# 移出，进入 L3 实际对拍——运行值全部与 clang++ 一致）。
GEN_FAIL = {
    "test31_casts",       # 宿主 ABI：降级 C 的 malloc 声明与宿主 <stdlib.h> 冲突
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


def run(cmd, timeout=180, env=None):
    import time
    t0 = time.time()
    r = subprocess.run(cmd, capture_output=True, text=True,
                       errors="replace", cwd=ROOT, timeout=timeout, env=env)
    dt = time.time() - t0
    if os.environ.get("TRV_ORACLE_PROF") and dt >= 0.2:
        print(f"[prof] {dt:6.2f}s rc={r.returncode} {' '.join(cmd)}",
              file=sys.stderr, flush=True)
    return r


# ---------------------------------------------------------------- 观测缓存
# 每个 (生成 C, guest libs, trirv_cc, VM, 头文件, clang 版本, flags) 组合
# 的编译/执行结果是确定的。缓存观测值，热跑跳过重新编译与宿主二进制首次
# 执行（macOS 每次新 Mach-O 首次 exec 有 ~0.4s 签名校验，是 strict 的
# 主要墙钟）。TRV_ORACLE_CACHE=0 可强制冷跑。
CACHE_DIR = _bootstrap.project_tmp("oracle_cache")
_CACHE_ON = os.environ.get("TRV_ORACLE_CACHE", "1") != "0"
_TOOL_DIGEST = None


def _sha_file(h, path):
    with open(path, "rb") as fp:
        while True:
            b = fp.read(1 << 20)
            if not b:
                break
            h.update(b)


def _tool_digest():
    global _TOOL_DIGEST
    if _TOOL_DIGEST is not None:
        return _TOOL_DIGEST
    h = hashlib.sha256()
    for p in (CC, VM, SHIM):
        _sha_file(h, p)
    for pat in ("cpp/c/**/*.h", "cc/**/*.h"):
        for f in sorted(glob.glob(os.path.join(ROOT, pat), recursive=True)):
            h.update(os.path.relpath(f, ROOT).encode())
            _sha_file(h, f)
    try:
        v = subprocess.check_output(["clang", "--version"], text=True,
                                    stderr=subprocess.DEVNULL, timeout=30)
        h.update(v.encode())
    except Exception:
        h.update(b"?")
    _TOOL_DIGEST = h.hexdigest()
    return _TOOL_DIGEST


def _memo(kind, key, fn, ok=None):
    if not _CACHE_ON:
        return fn()
    os.makedirs(CACHE_DIR, exist_ok=True)
    path = os.path.join(CACHE_DIR, f"{kind}-{key}.json")
    try:
        with open(path) as fp:
            return json.load(fp)
    except (OSError, ValueError):
        pass
    val = fn()
    # 只缓存真实观测。子进程在机器高负载下可能瞬时失败（fork/exec EAGAIN 等），
    # 若把 (None, ...) 也写进内容寻址缓存，一次抖动会永久污染后续所有门禁
    # （2026-12-09 实测：full gate 并发运行时 test61/test80 各存过一条 None，
    # 清缓存后逐条手工复现均成功、oracle 全绿）。
    if ok is not None and not ok(val):
        return val
    tmp = path + ".tmp.%d.%d" % (os.getpid(), threading.get_ident())
    with open(tmp, "w") as fp:
        json.dump(val, fp)
    os.replace(tmp, path)
    return val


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
    return run([od.frontend_bin(), os.path.relpath(src_path, ROOT),
                os.path.relpath(c_path, ROOT)], timeout=120,
               env=dict(os.environ, TRV_CPP_IR="0"))


def _guest_run_uncached(c_path, trv_path):
    c = run([CC, os.path.relpath(c_path, ROOT),
             os.path.relpath(trv_path, ROOT)] + od.LIBS
            + ["-I", "cpp/c/port"], timeout=120)
    if c.returncode != 0:
        return None, None, (c.stdout + c.stderr).strip()[-120:]
    v = run([VM, os.path.relpath(trv_path, ROOT)], timeout=120)
    if "exit=" not in v.stderr:
        return None, None, v.stderr.strip()[-120:]
    return int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF, v.stdout, ""


def guest_run(c_path, trv_path):
    h = hashlib.sha256()
    h.update(_tool_digest().encode())
    h.update(b"\0guest")
    _sha_file(h, c_path)
    for lib in od.LIBS:
        if lib.startswith("-"):
            continue
        h.update(b"\0lib")
        _sha_file(h, lib if os.path.isabs(lib) else os.path.join(ROOT, lib))
    key = h.hexdigest()[:32]
    return tuple(_memo("guest", key,
                       lambda: list(_guest_run_uncached(c_path, trv_path)),
                       ok=lambda v: v[0] is not None))


def _clang_run_uncached(src_path, exe_path, extra, timeout):
    cmd = CLANG + extra + [os.path.relpath(src_path, ROOT),
                           os.path.relpath(SHIM, ROOT),
                           "-o", os.path.relpath(exe_path, ROOT)]
    c = run(cmd, timeout=timeout)
    if c.returncode != 0:
        return None, None, c.stderr
    o = run([os.path.relpath(exe_path, ROOT)], timeout=120)
    return norm_rc(o.returncode), o.stdout, o.stderr


def clang_run(src_path, exe_path, extra=None, timeout=180):
    extra = list(extra or [])
    h = hashlib.sha256()
    h.update(_tool_digest().encode())
    h.update(b"\0clang\0")
    h.update("\0".join(CLANG + extra).encode())
    _sha_file(h, src_path)
    key = h.hexdigest()[:32]
    return tuple(_memo("clang", key, lambda: list(
        _clang_run_uncached(src_path, exe_path, extra, timeout)),
        ok=lambda v: v[0] is not None))


def clang_c_run(csrc, exe_path):
    """L3 生成 C：clang 编译 + 宿主执行，观测值同样按内容缓存。"""
    def uncached():
        gc = run(["clang"] + GEN_FLAGS + [os.path.relpath(csrc, ROOT),
                                          os.path.relpath(SHIM, ROOT),
                                          "-o", os.path.relpath(exe_path, ROOT)])
        if gc.returncode != 0:
            return {"compile_rc": gc.returncode, "compile_err": gc.stderr,
                    "run_rc": None, "run_out": ""}
        go = run([os.path.relpath(exe_path, ROOT)], timeout=60)
        return {"compile_rc": 0, "compile_err": "",
                "run_rc": norm_rc(go.returncode), "run_out": go.stdout}

    h = hashlib.sha256()
    h.update(_tool_digest().encode())
    h.update(b"\0genc\0")
    h.update("\0".join(GEN_FLAGS).encode())
    _sha_file(h, csrc)
    key = h.hexdigest()[:32]
    # 生成 C 编译失败是确定性观测（GEN_* 分类要用），可缓存；编译成功但
    # 本机执行失败（run_rc=None，VM/exec 抖动）不可缓存。
    return _memo("genc", key, uncached,
                 ok=lambda v: v["compile_rc"] != 0 or v["run_rc"] is not None)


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
        gr = clang_c_run(csrc, gexe)
        if gr["compile_rc"] != 0:
            if fn in GEN_FAIL:
                l3["fail"] += 1
                if verbose:
                    print(f"  GEN_MODEL_FAIL {fn}")
            else:
                l3["review"] += 1
                bad.append(("GEN_FAIL", fn, gr["compile_err"].splitlines()[:1]))
                print(f"  GEN_FAIL       {fn}: {gr['compile_err'].splitlines()[:1]}")
        else:
            ge = gr["run_rc"]
            if ge == ve and gr["run_out"] == vout:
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
