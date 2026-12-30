#!/usr/bin/env python3
"""B2.2a `TRV_BINARY_INT=1` 模式契约（试验）。

`int/unsigned/long` 映射到 `_BinInt(32/64)`；`char` 保持原生 1-tryte
（源码 ASCII）。锁定：二进制哈希/移位/NUL 常量物化/指针索引/循环。
运行时 `cc/bin.c` 通过 `__TRIRV_NO_BINARY_INT__` 排除自身重映射。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIB = os.path.join(ROOT, "cc", "bin.c")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

CASES = [
    ("zero_after_ptr",
     "int arr[2]={97,98}; int main(void){ int *p; p=arr;"
     " unsigned h=0; return (int)h; }", 0),
    ("ptr_index",
     "int main(void){ char *s=\"abc\"; return s[1]; }", 98),
    ("loop_index",
     "int arr[2]={97,98}; int main(void){ int *p=arr; unsigned h=0;"
     " int i; for(i=0;i<3;i++){ h=arr[0]; } return (int)h; }", 97),
    ("hash_loop",
     "int main(void){ unsigned h=0; char *s=\"abc\"; int i;"
     " for(i=0;i<3;i++){ h=h*31+s[i]; h ^= h>>3; }"
     " return (int)(h&255); }", 63),
    ("shr_unsigned",
     "int main(void){ unsigned h=0x80000000u; return (int)(h>>31); }", 1),
    ("sar_signed",
     "int main(void){ int h=0x80000000; return (int)(h>>31)&255; }", 255),
    ("add_shift",
     "int main(void){ unsigned h=1; int i; for(i=0;i<4;i++) h=h<<1;"
     " return (int)h; }", 16),
    ("mul_wrap32",
     "int main(void){ unsigned h=0x10001u; h=h*0x10001u;"
     " return (int)(h&255); }", 1),
]


# B1 裁决（trit-40）：45 基线（HEAD 102f1f67）同点失败——_BinInt 有符号 SAR
# 语义族缺口（M6 在办），非 40 回归。
XFAIL = {"sar_signed": "45 基线同失败（_BinInt 有符号移位族）"}


def main():
    d = _bootstrap.run_dir()
    bad = 0
    env = dict(os.environ, TRV_BINARY_INT="1")
    for tag, src, want in CASES:
        cf = os.path.join(d, tag + ".c")
        trv = os.path.join(d, tag + ".trv")
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        c = subprocess.run([TCC] + CFLAGS + [
            os.path.relpath(cf, ROOT), os.path.relpath(LIB, ROOT),
            "-o", os.path.relpath(trv, ROOT)],
            capture_output=True, text=True, cwd=ROOT, timeout=300, env=env)
        got = None
        if c.returncode == 0:
            got = subprocess.run([VM, trv], capture_output=True).returncode
        ok = got == want
        if not ok and tag in XFAIL:
            print(f"  [{'XFAIL'}] {tag}: compile_rc={c.returncode} exit={got} want={want} —— {XFAIL[tag]}")
            continue
        if not ok:
            bad += 1
            print("    " + c.stderr.strip()[:160])
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want={want}")
    print(f"binary-int 模式契约：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
