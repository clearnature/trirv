#!/usr/bin/env python3
"""0.1.38 三列能力差异：case/enum 的大字面量常量。

0.1.37 后审计更正：tri-tcc 的 case/enum 常量为 64-bit CValue 槽，
  - ≤2^64−1 正常；
  - >2^64 由 `expr_const64` 对 BIGLIT 明确拒绝
    （`45-trit literal in integer constant expression`）。
trirv_cc 的 case/enum 常量是 45-trit 全精度：
  - 2^64、3^45−1 均可正确匹配/取值（0.1.38 根修 case 分发）。
本套件把「谁拒绝、谁接受、接受后值是多少」钉死，避免再用
「两列都必须拒绝」的旧口径把主路线的正确行为判红。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

CASES = [
    # (tag, source, trirv_cc exit, tri-tcc policy)
    ("case_2_64_m1",
     "int main(){long x=18446744073709551615;"
     "switch(x){case 18446744073709551615:return 7;}return 3;}",
     7, "ACCEPT"),
    ("case_2_64",
     "int main(){long x=18446744073709551616;"
     "switch(x){case 18446744073709551616:return 7;}return 3;}",
     7, "REJECT"),
    ("case_3_45_m1",
     "int main(){long x=2954312706550833698642;"
     "switch(x){case 2954312706550833698642:return 7;}return 3;}",
     7, "REJECT"),
    ("enum_2_64",
     "enum E{A=18446744073709551616};int main(){return (int)A;}",
     0, "REJECT"),
    ("enum_3_45_m1",
     "enum E{A=2954312706550833698642};int main(){return (int)A;}",
     82, "REJECT"),
]


def build_cc(out):
    binp = os.path.join(out, "trirv_cc_case_biglit")
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-o", binp, SRC],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        raise SystemExit(f"trirv_cc 构建失败: {r.stderr[:300]}")
    return binp


def vm_exit(path):
    if not os.path.exists(path):
        return None
    v = subprocess.run([VM, os.path.relpath(path, ROOT)],
                       capture_output=True, text=True, cwd=ROOT, timeout=60)
    if "exit=" not in v.stderr:
        return None
    return int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF


def main():
    out = _bootstrap.project_tmp("tcc_case_biglit")
    os.makedirs(out, exist_ok=True)
    cc = build_cc(out)
    bad = 0
    for tag, src, want_cc, tcc_policy in CASES:
        cf = os.path.join(out, tag + ".c")
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        trv_cc = os.path.join(out, tag + ".cc.trv")
        r = subprocess.run([cc, os.path.relpath(cf, ROOT),
                            os.path.relpath(trv_cc, ROOT)],
                           capture_output=True, text=True, cwd=ROOT,
                           timeout=60)
        got_cc = vm_exit(trv_cc) if r.returncode == 0 else None
        trv_tcc = os.path.join(out, tag + ".tcc.trv")
        t = subprocess.run([TCC] + CFLAGS + [os.path.relpath(cf, ROOT),
                           "-o", os.path.relpath(trv_tcc, ROOT)],
                           capture_output=True, text=True, cwd=ROOT,
                           timeout=120)
        tcc_accepted = t.returncode == 0
        got_tcc = vm_exit(trv_tcc) if tcc_accepted else None
        ok = got_cc == want_cc
        if tcc_policy == "REJECT":
            ok = ok and not tcc_accepted
        else:
            ok = ok and tcc_accepted and got_tcc == want_cc
        detail = f"cc exit={got_cc} want={want_cc}; " \
                 f"tcc {'ACCEPT' if tcc_accepted else 'REJECT'}"
        if not ok:
            bad += 1
            if not tcc_accepted:
                detail += f" ({t.stderr.strip()[:90]})"
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: {detail}")
    print(f"case/enum 大字面量双列差异：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
