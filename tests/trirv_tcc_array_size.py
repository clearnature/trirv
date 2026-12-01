#!/usr/bin/env python3
"""0.1.44 tri-tcc 数组尺寸 + 向上栈 ABI 契约。

背景：tri-tcc 曾接受 2^63/2^64/3^45−1 数组维度（64-bit/int 截断），
且帧向下增长（sp -= d）与 VM/trirv_cc 的向上栈相反：1M 局部数组
直接下溢到 3^45 附近 exit 135。

本套件锁定：
  - 1024 / 1M / 3^14(=4,782,969) 局部数组可编译运行（向上栈，不溢出）；
  - 3^14+1、2^31、2^63、2^64、3^45−1、负维度、多维乘积溢出明确拒绝；
  - 全局 1024 正常，全局 300k 因 256K 数据区拒绝。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]
MAX_OBJ = 4782969  # 3^14

CASES = [
    ("local_1024", """
int main(void) { char a[1024]; a[0] = 1; return a[0]; }
""", 1),
    ("local_1m", """
int main(void) { char a[1000000]; a[999999] = 5; return a[999999]; }
""", 5),
    ("local_3e14", f"""
int main(void) {{ char a[{MAX_OBJ}]; a[{MAX_OBJ - 1}] = 7;
    return a[{MAX_OBJ - 1}]; }}
""", 7),
    ("local_3e14p1", f"""
int main(void) {{ char a[{MAX_OBJ + 1}]; a[0] = 1; return a[0]; }}
""", "REJECT"),
    ("local_2_31", """
int main(void) { char a[2147483648]; a[0] = 1; return a[0]; }
""", "REJECT"),
    ("local_2_63", """
int main(void) { char a[9223372036854775808]; a[0] = 1; return a[0]; }
""", "REJECT"),
    ("local_2_64", """
int main(void) { char a[18446744073709551616]; a[0] = 1; return a[0]; }
""", "REJECT"),
    ("local_3_45_m1", """
int main(void) { char a[2954312706550833698642]; a[0] = 1; return a[0]; }
""", "REJECT"),
    ("local_negative", """
int main(void) { char a[-1]; a[0] = 1; return a[0]; }
""", "REJECT"),
    ("local_product_overflow", f"""
int main(void) {{ char a[{MAX_OBJ}][{MAX_OBJ}]; a[0][0] = 1; return a[0][0]; }}
""", "REJECT"),
    ("global_1024", """
char g[1024];
int main(void) { g[0] = 9; return g[0]; }
""", 9),
    ("global_300k", """
char g[300000];
int main(void) { g[0] = 9; return g[0]; }
""", "REJECT"),
]


def main():
    out = _bootstrap.project_tmp("tcc_array_size")
    os.makedirs(out, exist_ok=True)
    passed = 0
    for name, src, want in CASES:
        cf = os.path.join(out, name + ".c")
        trv = os.path.join(out, name + ".trv")
        with open(cf, "w") as fp:
            fp.write(src)
        c = subprocess.run([TCC] + CFLAGS + [os.path.relpath(cf, ROOT),
                           "-o", os.path.relpath(trv, ROOT)],
                           capture_output=True, text=True, cwd=ROOT, timeout=120)
        if want == "REJECT":
            ok = c.returncode != 0
            print(f"  [{'PASS' if ok else 'FAIL'}] {name}: "
                  f"{'rejected' if ok else 'accepted'}")
            passed += 1 if ok else 0
            continue
        if c.returncode != 0:
            print(f"  [FAIL] {name}: compile {(c.stdout + c.stderr).strip()[-120:]}")
            continue
        v = subprocess.run([VM, os.path.relpath(trv, ROOT)],
                           capture_output=True, text=True, cwd=ROOT, timeout=120)
        got = v.stderr.split("exit=")[-1].split()[0] if "exit=" in v.stderr else "?"
        ok = got == str(want)
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}: exit={got} want={want}")
        passed += 1 if ok else 0
    print(f"tri-tcc 数组尺寸/向上栈契约：{passed}/{len(CASES)}")
    return 0 if passed == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
