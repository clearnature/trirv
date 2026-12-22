#!/usr/bin/env python3
"""cpp 语料 × clang++ 语义 oracle 差分（报告工具，不入硬门禁）。

修正 0.1.36 审核发现的三类口径问题：
  1. 信号退出归一：clang 被子进程信号终止时 returncode<0，
     SIGABRT(-6) 应记 128+6=134（此前 &0xFF 误记 250）；
  2. 标准 C++ 源可移植性：clang 侧 -include typeinfo/stddef.h，
     不再因缺头文件把整个用例静默跳过；
  3. clang 编译失败必须显式列出（CLANG_FAIL），不当作“非差异”。

口径：
  - Python 原型拒绝 → NEG（反例，不进 oracle）；
  - 双方运行：exit 用 8-bit POSIX 口径归一后比较，stdout 逐字节比较；
  - test48_div_zero 的 136 vs clang UB 输出标 INTENTIONAL（项目 0.1.1b
    除零 trap 拍板），不计 REAL_DIFF；
  - 其余任何差异都列入 REAL_DIFF，不静默。

**观测面边界（2026-11-30 量化，勿把 0 REAL_DIFF 当语义等价）**：
  - 当前 90 语料（57 正 + 33 反）中 **0/57 正例产生 stdout**，stdout
    比较空转；实际观测 = 每个用例一个 8-bit exit（57 例去重 43 种
    (exit,stdout) 向量，1 例 exit 0）。
  - 仅 clang++ -O0、仅原 C++ 源；未跑 -O2/UBSan/ASan/负例对齐/
    生成 C 的 clang。
  - 33 个反例完全不进 oracle；其中 26 个 clang 也拒绝、7 个 clang
    接受（子集边界，需白名单分类）。
  - 量化工具：tools/oracle_coverage.py。实测 -O2 自洽 55/57
    （test48 除零 UB）、UBSan 仅 test48、生成 C 交宿主 clang
    34/57 可编译 / 31 一致 / 3 差异。

用法：python3 tools/cpp_oracle_diff.py [--verbose]
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import _bootstrap  # noqa: E402
from _build_cache import build_cport  # noqa: E402

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
OUT = _bootstrap.project_tmp("cpp_oracle")
LIBS = []
_FRONT = None


def frontend_bin():
    """W3.6：C 前端（host build_cport）替代 Python 原型产出降级 C。"""
    global _FRONT
    if _FRONT is None:
        _FRONT = build_cport()
    return _FRONT


def run(cmd, timeout=180, env=None):
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace",
                          cwd=ROOT, timeout=timeout, env=env)


def build_libs():
    global LIBS
    os.makedirs(OUT, exist_ok=True)
    for nm, src, extra in (
            ("libc", "cc/libc.c", []),
            ("musl", "cc/musl.c", []),
            ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])):
        dst = os.path.join(OUT, nm + ".trvo")
        r = run([CC, src, os.path.relpath(dst, ROOT)] + extra, timeout=120)
        if r.returncode != 0:
            raise SystemExit(f"guest {nm} 构建失败: {r.stderr[:200]}")
        LIBS += ["-l", os.path.relpath(dst, ROOT)]


def norm_exit(rc):
    """子进程信号 → POSIX shell 128+sig；正常退出取低 8 位。"""
    return (128 - rc) if rc < 0 else (rc & 0xFF)


def main():
    verbose = "--verbose" in sys.argv
    build_libs()
    tests = sorted(f for f in os.listdir(os.path.join(ROOT, "cpp", "tests"))
                   if f.endswith(".cpp"))
    same = neg = clang_fail = real = intentional = target_model = 0
    rows = []
    for fn in tests:
        src = os.path.join("cpp", "tests", fn)
        csrc = os.path.join(OUT, fn + ".c")
        trv = os.path.join(OUT, fn + ".trv")
        exe = os.path.join(OUT, fn + ".oracle")
        p = run([frontend_bin(), src, os.path.relpath(csrc, ROOT)], env=dict(os.environ, TRV_CPP_IR="0"))
        if p.returncode != 0:
            neg += 1
            continue
        c = run([CC, os.path.relpath(csrc, ROOT), os.path.relpath(trv, ROOT)]
                + LIBS + ["-I", "cpp/c/port"])
        if c.returncode != 0:
            rows.append((fn, "CC_FAIL", (c.stdout + c.stderr).strip()[-120:]))
            real += 1
            continue
        v = run([VM, os.path.relpath(trv, ROOT)])
        if "exit=" not in v.stderr:
            rows.append((fn, "VM_FAIL", v.stderr.strip()[-120:]))
            real += 1
            continue
        ve = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
        vout = v.stdout
        cl = run(["clang++", "-std=c++17", "-O0", "-include", "typeinfo",
                  "-include", "stddef.h", src, "-o", os.path.relpath(exe, ROOT)])
        if cl.returncode != 0:
            err = cl.stderr or ""
            if "cast from pointer to smaller type 'int' loses information" in err:
                target_model += 1
                rows.append((fn, "TARGET_MODEL",
                             "宿主 int 32-bit < 指针；TriRV int=45-trit 可装"))
            else:
                clang_fail += 1
                first = [ln for ln in err.splitlines() if "error:" in ln]
                rows.append((fn, "CLANG_FAIL", first[0][:140] if first else "?"))
            continue
        o = run([os.path.relpath(exe, ROOT)])
        oe = norm_exit(o.returncode)
        if ve == oe and vout == o.stdout:
            same += 1
            if verbose:
                rows.append((fn, "SAME", f"exit={ve}"))
        elif fn == "test48_div_zero.cpp":
            intentional += 1
            rows.append((fn, "INTENTIONAL",
                         f"trap exit={ve} vs clang UB exit={oe}"))
        else:
            real += 1
            rows.append((fn, "REAL_DIFF",
                         f"exit {ve} vs {oe}; stdout {vout!r} vs {o.stdout!r}"))
    for fn, tag, note in rows:
        if tag != "SAME" or verbose:
            print(f"  {tag:12s} {fn}: {note}")
    print(f"\ncpp oracle：{len(tests)} 总 / {same} 一致 / {neg} 反例(跳过) / "
          f"{clang_fail} clang 编译失败 / {target_model} 目标模型差异 / "
          f"{intentional} 有意差异 / {real} REAL_DIFF")
    return 0 if real == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
