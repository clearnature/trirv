#!/usr/bin/env python3
"""case/enum 大字面量：两列能力差异（P2a 更新）。

P2a 后 tri-tcc 的 switch case 常量走 45-trit raw 域（BIGLIT 侧表 +
有/无符号比较 + 相邻合并），与 trirv_cc 一致：
  - ≤2^64−1、2^64、3^45−1 均可正确匹配；
  - 多 case 排序、unsigned、相邻 case 合并通过。
enum 仍为 64-bit `enum_val`，>2^63 的大枚举值继续显式拒绝（P2b 待做）。
本套件钉死「谁接受、接受后值是多少」，避免旧口径把正确行为判红。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC    # 编译器源码里的 <stdckdint.h>：仓库自带，经 port_host 转发头与 guest 两列同源

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "cc.c")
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
     7, "ACCEPT"),
    ("case_3_45_m1",
     "int main(){long x=2954312706550833698642;"
     "switch(x){case 2954312706550833698642:return 7;}return 3;}",
     7, "ACCEPT"),
    ("case_multi_order",
     "int main(){long x=18446744073709551616;"
     "switch(x){case 1:return 1;case 1844672706550833698642:return 2;"
     "case 18446744073709551616:return 6;case 2:return 3;}return 4;}",
     6, "ACCEPT"),
    ("case_unsigned_big",
     "int main(){unsigned long x=2954312706550833698642u;"
     "switch(x){case 2954312706550833698642u:return 4;}return 1;}",
     4, "ACCEPT"),
    ("case_merge_big",
     "int main(){long x=18446744073709551617;"
     "switch(x){case 18446744073709551616:case 18446744073709551617:"
     "return 5;}return 1;}",
     5, "ACCEPT"),
    ("enum_2_64",
     "enum E{A=18446744073709551616};int main(){return (int)A;}",
     0, "ACCEPT"),
    ("enum_3_45_m1",
     "enum E{A=2954312706550833698642};int main(){return (int)A;}",
     255, "ACCEPT"),
    ("enum_implicit_big",
     "enum E{A=18446744073709551615,B};"
     "int main(){return B==18446744073709551616?0:1;}",
     0, "ACCEPT"),
    ("enum_negative_big",
     "enum E{A=-984770902183611232881};int main(){return (int)A;}",
     143, "ACCEPT"),
    ("enum_switch_big",
     "enum E{A=18446744073709551616};"
     "int main(){switch(A){case A:return 5;}return 1;}",
     5, "ACCEPT"),
]


def build_cc(out):
    binp = os.path.join(out, "trirv_cc_case_biglit")
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-I", os.path.join(ROOT, "cc"), "-o", binp, SRC],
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
