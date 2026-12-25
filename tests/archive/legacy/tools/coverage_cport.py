#!/usr/bin/env python3
"""coverage_cport —— cpp C 移植层行覆盖率报告（0.1.7）。
构建：gcc --coverage（宿主 gcc=Apple clang，与门禁同构）；
运行面：74 语料（46 正例 translate、28 反例 selftest-check 错误面）；
统计：gcov 行命中（可执行行），输出 Markdown 表。
用法：python3 tools/coverage_cport.py > cpp/c/COVERAGE.md
"""
import glob
import os
import re
import shutil
import subprocess
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COV = os.path.join(ROOT, "tmp", "coverage")


def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT, **kw)


def build():
    shutil.rmtree(COV, ignore_errors=True)
    obj = os.path.join(COV, "obj")
    os.makedirs(obj)
    srcs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "*.c")))
    shared = ["cc/type.c", "cc/arena.c", "cc/hir.c"]
    inc = ["-I", os.path.join(ROOT, "cpp", "c"),
           "-I", os.path.join(ROOT, "cc"),
           "-I", os.path.join(ROOT, "cpp", "c", "port_host")]
    for rel in [os.path.relpath(s, ROOT) for s in srcs] + shared:
        s = os.path.join(ROOT, rel)
        o = os.path.join(obj, os.path.basename(s)[:-2] + ".o")
        r = sh(["gcc", "-std=gnu11", "-O0", "--coverage"] + inc
               + ["-c", s, "-o", o])
        if r.returncode != 0:
            sys.stderr.write(r.stderr[:500])
            sys.exit(1)
    binp = os.path.join(COV, "tricpp")
    r = sh(["gcc", "--coverage", "-o", binp] + glob.glob(os.path.join(obj, "*.o")))
    if r.returncode != 0:
        sys.stderr.write(r.stderr[:500])
        sys.exit(1)
    return binp, srcs


def exercise(binp):
    ok = 0
    sh([binp, "selftest-types"])
    sh([binp, "selftest-units"])
    for f in sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp"))):
        out = os.path.join(COV, "out.c")
        # 自检入口（lexer/parser/build/dump）扩大运行面
        sh([binp, "selftest-lex", f])
        sh([binp, "selftest-parse", f])
        sh([binp, "selftest-build", f])
        sh([binp, "selftest-check-dump", f])
        r = sh([binp, f, out], env=dict(os.environ, TRV_CPP_IR="0"))
        if r.returncode == 0:
            ok += 1
        else:
            sh([binp, "selftest-check", f])
    return ok


def gcov(srcs):
    rows = []
    total_all = run_all = ball = btotal_all = 0
    for s in srcs:
        rel = os.path.relpath(s, ROOT)
        sh(["gcov", "-b", "-o", os.path.join(COV, "obj"), rel])
        gfile = os.path.join(ROOT, os.path.basename(s) + ".gcov")
        run = total = brun = btotal = 0
        if os.path.exists(gfile):
            for line in open(gfile, errors="replace"):
                m = re.match(r"\s*([0-9]+|#####):\s*(\d+):", line)
                if m:
                    total += 1
                    if m.group(1) != "#####":
                        run += 1
                    continue
                b = re.match(r"\s*branch\s+\d+\s+taken\s+(\d+)%", line)
                if b:
                    btotal += 1
                    if int(b.group(1)) > 0:
                        brun += 1
                elif re.match(r"\s*branch\s+\d+\s+never executed", line):
                    btotal += 1
            os.remove(gfile)
        rows.append((rel, run, total, brun, btotal))
        total_all += total
        run_all += run
        ball += brun
        btotal_all += btotal
    return rows, run_all, total_all, ball, btotal_all


def main():
    binp, srcs = build()
    npos = exercise(binp)
    rows, run_all, total_all, ball, btotal_all = gcov(srcs)
    print("# cpp C 移植层覆盖率报告（0.1.7 首批）\n")
    print("> 生成：`python3 tools/coverage_cport.py > cpp/c/COVERAGE.md`")
    print("> 构建：宿主 `gcc --coverage`（Apple clang，与门禁同构，L8）")
    print("> 运行面：selftest-types/units + 74 语料 × lex/parse/build/dump "
          "+ 46 translate/28 check")
    print(f">（本次正例 translate 成功 {npos} 个）\n")
    print("| 文件 | 行命中/可执行 | 行覆盖率 | 分支命中/总数 | 分支覆盖率 |")
    print("|---|---:|---:|---:|---:|")
    for rel, run, total, brun, btotal in rows:
        pct = (100.0 * run / total) if total else 0.0
        bpct = (100.0 * brun / btotal) if btotal else 0.0
        print(f"| `{rel}` | {run}/{total} | {pct:.1f}% | "
              f"{brun}/{btotal} | {bpct:.1f}% |")
    pct = (100.0 * run_all / total_all) if total_all else 0.0
    bpct = (100.0 * ball / btotal_all) if btotal_all else 0.0
    print(f"| **合计** | **{run_all}/{total_all}** | **{pct:.1f}%** | "
          f"**{ball}/{btotal_all}** | **{bpct:.1f}%** |\n")
    print("口径说明：")
    print("- 行覆盖率=gcov 可执行行命中/可执行行；分支覆盖率=gcov -b "
          "branch taken>0 的比例。")
    print("- 覆盖来自端到端语料（含错误路径），不是单元测试；"
          "lower 辅助函数无独立单测。")
    print("- 反例只走 selftest-check（check 全通+错误面），不进入 lower；")
    print("  lower 的覆盖全部来自 46 正例。")
    print("- 宿主构建依赖 gcc/clang；三进制执行在 trirv_cc→TRV→VM 链路。")


if __name__ == "__main__":
    main()
