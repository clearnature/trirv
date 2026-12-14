#!/usr/bin/env python3
"""常量上下文审计：case / enum / 数组长度的大整数字面量。

2026-11-30（0.1.37 后审计；0.1.38 case 根修后）实测两列：
  - tri-tcc：case 2^31/2^63/2^64−1 正确；2^64/3^45−1 明确拒绝
    （45-trit literal in integer constant expression）。enum 同界。
    数组长度不稳定拒绝：2^31/2^64−1 拒绝，2^63/2^64/3^45−1 接受。
  - trirv_cc：0.1.37 审计时 case 2^31 编译失败（IMM7 overflow）、
    2^63/2^64−1/2^64 静默不匹配；**0.1.38 已根修**（N_CASE 存 45-trit
    numw + load_imm128 分发），本表现应全部匹配。enum 2^31..3^45−1
    正确。数组长度 2^31/2^63/2^64−1 接受，2^64 报 zero-size，
    3^45−1 异常（数组尺寸溢出仍是开放缺口）。
  - C++ 前端不支持 switch/enum/数组，本表不适用（见 audit_cpp_subset.py）。

报告工具，不入硬门禁。退出码 0 表示探针完成（不表示全部正确）。
"""
import os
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

TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]
TCC_LIBS = ["cpp/c/port/tri_port_rt.c", "cc/libc.c", "cc/musl.c",
            "cpp/c/port_tcc/syscall_shim.c"]
P = 2 ** 64
P45 = 3 ** 45
VALUES = [("2^31", 2 ** 31), ("2^63", 2 ** 63), ("2^64-1", P - 1),
          ("2^64", P), ("3^45-1", P45 - 1)]


def run(cmd, timeout=180):
    return subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT,
                          timeout=timeout)


def build_libs(out):
    libs = []
    for nm, src, extra in (
            ("libc", "cc/libc.c", []),
            ("musl", "cc/musl.c", []),
            ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"])):
        dst = os.path.join(out, nm + ".trvo")
        r = run([CC, src, os.path.relpath(dst, ROOT)] + extra, timeout=120)
        if r.returncode != 0:
            raise SystemExit(f"guest {nm} 构建失败: {r.stderr[:200]}")
        libs += ["-l", os.path.relpath(dst, ROOT)]
    return libs


def vm_exit(path):
    if not os.path.exists(path):
        return "-"
    v = run([VM, os.path.relpath(path, ROOT)])
    if "exit=" not in v.stderr:
        return "?"
    return v.stderr.split("exit=")[-1].split()[0]


def first_error(r):
    lines = (r.stdout + r.stderr).strip().splitlines()
    return lines[0][:90] if lines else ""


def main():
    out = _bootstrap.project_tmp("audit_const_context")
    os.makedirs(out, exist_ok=True)
    libs = build_libs(out)
    for name, val in VALUES:
        forms = {
            "case": f"int main(){{long x={val};switch(x){{case {val}:"
                    f"return 7;}}return 3;}}",
            "enum": f"enum E{{A={val}}};int main(){{return (int)A;}}",
            "array": f"int main(){{char a[{val}];a[0]=1;return a[0];}}",
        }
        for kind, src in forms.items():
            tag = f"{kind}_{name}"
            cf = os.path.join(out, tag + ".c")
            with open(cf, "w") as fp:
                fp.write(src + "\n")
            tcc_trv = os.path.join(out, tag + ".tcc.trv")
            cc_trv = os.path.join(out, tag + ".cc.trv")
            t = run([TCC] + CFLAGS + [os.path.relpath(cf, ROOT)] + TCC_LIBS
                    + ["-o", os.path.relpath(tcc_trv, ROOT)])
            c = run([CC, os.path.relpath(cf, ROOT),
                     os.path.relpath(cc_trv, ROOT)] + libs
                    + ["-I", "cpp/c/port"])
            tnote = "" if t.returncode == 0 else " [" + first_error(t) + "]"
            cnote = "" if c.returncode == 0 else " [" + first_error(c) + "]"
            print(f"{kind:5s} {name:7s} | "
                  f"tcc rc={t.returncode} exit={vm_exit(tcc_trv)}{tnote} | "
                  f"cc rc={c.returncode} exit={vm_exit(cc_trv)}{cnote}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
