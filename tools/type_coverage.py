#!/usr/bin/env python3
"""cc/type.c 覆盖率实测（M1 退出闸门：行 ≥90%、分支 ≥80%）。

用 clang 的源码级插桩（-fprofile-instr-generate -fcoverage-mapping）编单测源（单 TU，语料
自己 #include 被测模块，与三列口径一致）并运行，llvm-profdata 合并、llvm-cov export 取数；数字只认 cc/type.c 这一个文件。

  python3 tools/type_coverage.py              # 汇总 + 未执行函数 + 未覆盖行
  python3 tools/type_coverage.py --quiet      # 只打一行汇总（门禁用）
  python3 tools/type_coverage.py --json out.json

工具链配对：优先同一套 LLVM（Homebrew llvm 的 clang + llvm-cov + llvm-profdata），
否则用 Apple clang 配 xcrun 的 llvm-cov / llvm-profdata——两套版本混用会读不了 profraw。
中间文件放仓库 tmp/（不放系统 /tmp）。不写死任何覆盖率数字。
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import _bootstrap  # noqa: E402

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

MOD = os.path.join("cc", "type.c")
SRC = os.path.join("tests", "corpus", "type_whitebox.c")   # 单 TU：语料自己 #include 被测模块


def toolchain():
    """返回 (clang, llvm_cov, llvm_profdata, 说明)；凑不齐返回 None。"""
    cands = []
    brew = "/opt/homebrew/opt/llvm/bin"
    if os.path.isdir(brew):
        cands.append(brew)
    for d in os.environ.get("PATH", "").split(os.pathsep):
        if d and os.path.isfile(os.path.join(d, "llvm-cov")):
            cands.append(d)
    for d in cands:
        clang = os.path.join(d, "clang")
        cov = os.path.join(d, "llvm-cov")
        prof = os.path.join(d, "llvm-profdata")
        if not os.path.isfile(clang):
            clang = shutil.which("clang") or ""
        if clang and os.path.isfile(cov) and os.path.isfile(prof):
            return clang, cov, prof, d
    try:                                       # Apple clang + CommandLineTools 的 llvm 工具
        def xfind(name):
            r = subprocess.run(["xcrun", "--find", name], capture_output=True, text=True)
            return r.stdout.strip() if r.returncode == 0 else ""
        clang = shutil.which("clang") or ""
        cov, prof = xfind("llvm-cov"), xfind("llvm-profdata")
        if clang and cov and prof:
            return clang, cov, prof, "xcrun"
    except OSError:
        pass
    return None


def run(cmd, env=None, timeout=300):
    e = dict(os.environ)
    e.update(env or {})
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace", env=e, timeout=timeout)


def measure(src=SRC, mod=MOD, extra_srcs=()):
    tc = toolchain()
    if not tc:
        raise SystemExit("找不到成套的 clang + llvm-cov + llvm-profdata（Homebrew llvm 或 xcrun）")
    clang, cov, prof, where = tc
    d = os.path.dirname(_bootstrap.scratch(os.path.join("type_cov", "x")))
    exe = os.path.join(d, "unit")
    profraw = os.path.join(d, "unit.profraw")
    r = run([clang, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-O0", "-g",
             "-fprofile-instr-generate", "-fcoverage-mapping",
             "-I", "cc", src] + list(extra_srcs) + ["-o", exe])
    if r.returncode != 0:
        raise SystemExit("插桩构建失败：\n" + (r.stdout + r.stderr)[-1500:])
    r = run([exe], env={"LLVM_PROFILE_FILE": profraw})
    if r.returncode != 0 or "type unit: PASS" not in (r.stdout + r.stderr):
        raise SystemExit("单测运行失败（rc=%d）：\n%s" % (r.returncode, (r.stdout + r.stderr)[-1500:]))
    profdata = os.path.join(d, "unit.profdata")
    r = run([prof, "merge", "-sparse", profraw, "-o", profdata])
    if r.returncode != 0:
        raise SystemExit("llvm-profdata merge 失败：\n" + (r.stdout + r.stderr)[-800:])
    r = run([cov, "export", "-summary-only", "-instr-profile=" + profdata, exe])   # 逐文件汇总
    if r.returncode != 0:
        raise SystemExit("llvm-cov export 失败：\n" + (r.stdout + r.stderr)[-800:])
    doc = json.loads(r.stdout)
    modabs = os.path.abspath(os.path.join(ROOT, mod))
    files = [f for f in doc["data"][0]["files"] if os.path.abspath(f["filename"]) == modabs]
    if not files:
        files = [f for f in doc["data"][0]["files"] if f["filename"].replace("\\", "/").endswith(mod)]
    if not files:
        raise SystemExit("llvm-cov 输出里没有 %s" % mod)
    summ = files[0]["summary"]
    # 逐函数：llvm-cov report --show-functions 的表格（名 / 区域 3 列 / 行 3 列 / 分支 3 列）
    r = run([cov, "report", "--show-functions", "--instr-profile=" + profdata, exe, modabs])
    funcs = []
    row = re.compile(r"^\s*(\S.*?)\s+(\d+)\s+(\d+)\s+([\d.]+)%\s+(\d+)\s+(\d+)\s+([\d.]+)%\s+(\d+)\s+(\d+)\s+([\d.]+)%\s*$")
    for ln in r.stdout.splitlines():
        m = row.match(ln)
        if m and m.group(1) != "TOTAL":
            lc, lm = int(m.group(5)), int(m.group(6))
            bc, bm = int(m.group(8)), int(m.group(9))
            funcs.append({"name": m.group(1).strip(), "executed": lm < lc or lc == 0,
                          "lines": {"count": lc, "covered": lc - lm, "percent": float(m.group(7))},
                          "branches": {"count": bc, "covered": bc - bm, "percent": float(m.group(10))}})
    # 未覆盖行：llvm-cov show 的文本 "  行号| 次数| 源码"
    r = run([cov, "show", "--format=text", "--show-line-counts-or-regions",
             "--instr-profile=" + profdata, exe, modabs])
    uncovered = []
    for ln in r.stdout.splitlines():
        m = re.match(r"\s*(\d+)\|\s*([0-9\.kMG]*)\|", ln)
        if m and m.group(2) == "0":
            uncovered.append(int(m.group(1)))
    return {"toolchain": where, "lines": summ["lines"], "branches": summ["branches"],
            "functions": summ["functions"], "regions": summ["regions"],
            "func_list": funcs, "uncovered_lines": uncovered, "unit_output": (r.stdout + r.stderr)[-300:]}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--json", default=None)
    ap.add_argument("--src", default=SRC)
    ap.add_argument("--mod", default=MOD)
    a = ap.parse_args()
    res = measure(a.src, a.mod)
    L, B, F = res["lines"], res["branches"], res["functions"]
    if a.json:
        with open(a.json, "w", encoding="utf-8") as fp:
            json.dump(res, fp, ensure_ascii=False, indent=1)
    if a.quiet:
        print("%s：行 %.1f%%（%d/%d） 分支 %.1f%%（%d/%d） 函数 %.1f%%（%d/%d）"
              % (a.mod, L["percent"], L["covered"], L["count"], B["percent"], B["covered"], B["count"],
                 F["percent"], F["covered"], F["count"]))
        return 0
    print("被测：%s（+ %s）  工具链：%s" % (a.mod, a.src, res["toolchain"]))
    print("覆盖率：行 %.1f%%（%d/%d）  分支 %.1f%%（%d/%d）  函数 %.1f%%（%d/%d）  区域 %.1f%%"
          % (L["percent"], L["covered"], L["count"], B["percent"], B["covered"], B["count"],
             F["percent"], F["covered"], F["count"], res["regions"]["percent"]))
    dead = [f["name"] for f in res["func_list"] if f["executed"] and f["lines"]["covered"] == 0]
    print("未执行函数（%d）：%s" % (len(dead), " ".join(dead) if dead else "无"))
    part = sorted((f for f in res["func_list"] if f["lines"]["covered"] > 0 and f["lines"]["covered"] < f["lines"]["count"]),
                  key=lambda f: f["lines"]["percent"])
    print("执行过但有未覆盖行的函数（%d）：" % len(part))
    for f in part:
        print("  %-28s 行 %5.1f%%（%d/%d）  分支 %5.1f%%（%d/%d）"
              % (f["name"], f["lines"]["percent"], f["lines"]["covered"], f["lines"]["count"],
                 f["branches"]["percent"] if f["branches"]["count"] else 100.0,
                 f["branches"]["covered"], f["branches"]["count"]))
    ul = res["uncovered_lines"]
    rng, s = [], None
    for n in ul + [None]:
        if s is None:
            s = p = n
        elif n is not None and n == p + 1:
            p = n
        else:
            rng.append(str(s) if s == p else "%d-%d" % (s, p))
            s = p = n
    print("未覆盖行（%d）：%s" % (len(ul), " ".join(rng)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
