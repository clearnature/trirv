#!/usr/bin/env python3
"""oracle 覆盖审计：当前 cpp_oracle_diff 的观测面到底有多大。

结论先行（2026-11-30 实测，语料 90 = 57 正 + 33 反）：
  - 57 个正例 **没有任何一个产生 stdout**；oracle 的 stdout 比较空转，
    实际观测面 = 每个用例一个 8-bit exit（很多是 0）。
  - 仅 -O0；未跑 -O2、UBSan/ASan、负例 clang 对齐、生成 C 的 clang。
  - 因此 "55 一致 / 0 REAL_DIFF" 只能说明最终 exit 一致，不能说明
    中间状态、内存行为、UB、诊断面一致。

本工具只做覆盖测量，不入硬门禁。用法：
  python3 tools/oracle_coverage.py [--verbose]
"""
import os
import subprocess
import sys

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
OUT = _bootstrap.project_tmp("oracle_coverage")


def run(cmd, timeout=180, env=None):
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace",
                          cwd=ROOT, timeout=timeout, env=env)


def norm_rc(rc):
    return (128 - rc) if rc < 0 else (rc & 0xFF)


def test_files():
    d = os.path.join(ROOT, "cpp", "tests")
    return sorted(f for f in os.listdir(d) if f.endswith(".cpp"))


def main():
    verbose = "--verbose" in sys.argv
    os.makedirs(OUT, exist_ok=True)
    od.build_libs()
    pos = neg = 0
    guest_fail = []
    guest_exit0 = 0
    guest_stdout_nonempty = 0
    obs = {}
    clang_fail = target_model = 0
    o0_o2_diff = []
    ubsan_fire = []
    neg_clang_reject = neg_clang_accept = neg_clang_fail = 0
    gen_ok = gen_match = gen_diff = gen_fail = 0
    rows = []

    for fn in test_files():
        src = os.path.join("cpp", "tests", fn)
        csrc = os.path.join(OUT, fn + ".c")
        p = run([od.frontend_bin(), src, os.path.relpath(csrc, ROOT)], env=dict(os.environ, TRV_CPP_IR="0"))
        cl0 = run(["clang++", "-std=c++17", "-O0", "-include", "typeinfo",
                   "-include", "stddef.h", src, "-fsyntax-only"])
        if p.returncode != 0:
            neg += 1
            if cl0.returncode != 0:
                neg_clang_reject += 1
                tag = "NEG/CLANG_REJECT"
            else:
                neg_clang_accept += 1
                tag = "NEG/CLANG_ACCEPT"
            rows.append((tag, fn, ""))
            continue
        pos += 1

        trv = os.path.join(OUT, fn + ".trv")
        c = run([CC, os.path.relpath(csrc, ROOT),
                 os.path.relpath(trv, ROOT)] + od.LIBS + ["-I", "cpp/c/port"])
        if c.returncode != 0:
            guest_fail.append((fn, (c.stdout + c.stderr).strip()[-100:]))
            continue
        v = run([VM, os.path.relpath(trv, ROOT)])
        ve = None
        vout = ""
        if "exit=" in v.stderr:
            ve = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
        else:
            guest_fail.append((fn, v.stderr.strip()[-100:]))
            continue
        vout = v.stdout
        if ve == 0:
            guest_exit0 += 1
        if vout:
            guest_stdout_nonempty += 1
        key = (ve, vout)
        obs[key] = obs.get(key, 0) + 1

        # lowering oracle：生成的 C 交宿主 clang（host 模型差异单独看）
        exeg = os.path.join(OUT, fn + ".gen")
        clg = run(["clang", "-std=c11", "-O0", "-include", "stdlib.h",
                   "-include", "string.h", "-include", "stdio.h",
                   "-include", "stdint.h",
                   os.path.relpath(csrc, ROOT), "-o", os.path.relpath(exeg, ROOT)])
        if clg.returncode == 0:
            og = run([os.path.relpath(exeg, ROOT)])
            ge = norm_rc(og.returncode)
            gen_ok += 1
            if ge == ve and og.stdout == vout:
                gen_match += 1
            else:
                gen_diff += 1
                rows.append(("GEN_C_DIFF", fn,
                             f"vm=({ve},{vout!r}) clangC=({ge},{og.stdout!r})"))
        else:
            gen_fail += 1
            rows.append(("GEN_C_FAIL", fn,
                         clg.stderr.splitlines()[0][:90] if clg.stderr else ""))

        # clang -O0 compile
        exe0 = os.path.join(OUT, fn + ".o0")
        cl0 = run(["clang++", "-std=c++17", "-O0", "-include", "typeinfo",
                   "-include", "stddef.h", src, "-o", os.path.relpath(exe0, ROOT)])
        if cl0.returncode != 0:
            err = (cl0.stderr or "")
            if "cast from pointer to smaller type 'int' loses information" in err:
                target_model += 1
            else:
                clang_fail += 1
            rows.append(("CLANG_FAIL", fn, err.splitlines()[0][:80] if err else ""))
            continue
        o0 = run([os.path.relpath(exe0, ROOT)])
        oe0 = norm_rc(o0.returncode)

        # clang -O2 self-consistency
        exe2 = os.path.join(OUT, fn + ".o2")
        cl2 = run(["clang++", "-std=c++17", "-O2", "-include", "typeinfo",
                   "-include", "stddef.h", src, "-o", os.path.relpath(exe2, ROOT)])
        if cl2.returncode == 0:
            o2 = run([os.path.relpath(exe2, ROOT)])
            oe2 = norm_rc(o2.returncode)
            if (oe0, o0.stdout) != (oe2, o2.stdout):
                o0_o2_diff.append((fn, oe0, oe2))
                rows.append(("O0≠O2", fn, f"{oe0} vs {oe2}"))
        else:
            rows.append(("O2_FAIL", fn, cl2.stderr.splitlines()[0][:80]))

        # UBSan
        exeu = os.path.join(OUT, fn + ".ub")
        clu = run(["clang++", "-std=c++17", "-O0", "-include", "typeinfo",
                   "-include", "stddef.h", "-fsanitize=undefined",
                   "-fno-sanitize-recover=all", src,
                   "-o", os.path.relpath(exeu, ROOT)])
        if clu.returncode == 0:
            ou = run([os.path.relpath(exeu, ROOT)])
            if "runtime error" in (ou.stderr or ""):
                ubsan_fire.append((fn, [ln for ln in ou.stderr.splitlines()
                                        if "runtime error" in ln][:1]))
                rows.append(("UBSAN", fn, ubsan_fire[-1][1][0][:90]
                             if ubsan_fire[-1][1] else ""))
        else:
            rows.append(("UBSAN_BUILD_FAIL", fn,
                         clu.stderr.splitlines()[0][:80]))

    for tag, fn, note in rows:
        if tag.startswith("NEG/") and not verbose:
            continue
        print(f"  {tag:16s} {fn}: {note}")

    print()
    print("=" * 72)
    print(f"语料：{pos + neg}（正 {pos} / 反 {neg}）")
    print(f"guest 可编译：{pos - len(guest_fail)}/{pos}"
          + (f"；失败 {len(guest_fail)}" if guest_fail else ""))
    print(f"guest stdout 非空：{guest_stdout_nonempty}/{pos} "
          f"→ oracle 的 stdout 比较{'空转' if guest_stdout_nonempty == 0 else '有效'}")
    print(f"guest exit==0：{guest_exit0}/{pos}（单个 8-bit 观测的最弱档）")
    print(f"观测向量 (exit,stdout) 去重：{len(obs)} 种 / {pos} 正例")
    print(f"生成 C 交宿主 clang：编译 {gen_ok}/{pos}；"
          f"exit/stdout 一致 {gen_match} / 差异 {gen_diff} / 编译失败 {gen_fail}")
    print(f"clang 编译失败：{clang_fail}；目标模型差异：{target_model}")
    print(f"clang -O0/-O2 自洽：{pos - len(o0_o2_diff) - clang_fail - target_model}"
          f"/{pos}；O0≠O2：{len(o0_o2_diff)}")
    print(f"UBSan 触发：{len(ubsan_fire)}/{pos}")
    print(f"负例 clang 对齐：拒绝 {neg_clang_reject} / 接受 {neg_clang_accept}"
          f" / clang 自身失败 {neg_clang_fail}（共 {neg}）")
    print("=" * 72)
    return 0


if __name__ == "__main__":
    sys.exit(main())
