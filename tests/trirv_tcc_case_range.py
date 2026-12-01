#!/usr/bin/env python3
"""P2a tri-tcc 45-trit case range / ordering 契约（GNU 扩展）。

tri-tcc 支持 `case a ... b`；trirv_cc 不支持 GNU range，因此本套件只锁
tri-tcc 一侧：
  - 大常量 range（2^64 附近）命中；
  - 负 range `-2 ... -1`、混合 range `-1 ... 1`；
  - 相邻大 case 合并；
  - 重复大 case 编译期拒绝。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

CASES = [
    ("range_big",
     "int main(void){ long x=18446744073709551617;"
     "switch(x){ case 18446744073709551616 ... 18446744073709551618:"
     "return 5; } return 1; }", 5),
    ("range_neg",
     "int main(void){ long x=-1;"
     "switch(x){ case -2 ... -1: return 8; } return 1; }", 8),
    ("range_mixed",
     "int main(void){ long x=0;"
     "switch(x){ case -1 ... 1: return 9; } return 1; }", 9),
    ("merge_big_adjacent",
     "int main(void){ long x=18446744073709551616;"
     "switch(x){ case 18446744073709551616: case 18446744073709551617:"
     "return 6; } return 1; }", 6),
    ("dup_big",
     "int main(void){ long x=1;"
     "switch(x){ case 18446744073709551616: return 1;"
     "case 18446744073709551616: return 2; } return 3; }", "REJECT"),
]


def main():
    d = _bootstrap.run_dir()
    bad = 0
    for tag, src, want in CASES:
        cf = os.path.join(d, tag + ".c")
        trv = os.path.join(d, tag + ".trv")
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        c = subprocess.run([TCC] + CFLAGS + [cf, "-o", trv],
                           capture_output=True, text=True, cwd=ROOT)
        got = None
        if c.returncode == 0:
            v = subprocess.run([VM, trv], capture_output=True, text=True)
            got = v.returncode
        ok = (got == want) if want != "REJECT" else (c.returncode != 0)
        if not ok:
            bad += 1
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want={want}")
        if not ok and c.returncode != 0:
            print("    " + c.stderr.strip()[:160])
    print(f"tri-tcc 45-trit case range：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
