#!/usr/bin/env python3
"""受限语法隔离探针：VMT 定长 64 上限的边界复现（**手动运行，不进任何门禁**）。

TRV-RESTRICTED-SYNTAX: VMT>64 boundary | scope: tests/probes/ 手动，仅 VMT 表结构/容量改动时运行，不进任何门禁 | intent: 定长 64→动态扩容的静默错码回归（70 函数×2D-VLA 形参）
  受限原因：多层嵌套 VLA 形参（如 `int a[n][m]`）是受限/不推荐形态，不得扩散到
  常规源码、业务/自举代码或标准测试；此文件只用于「定长表上限 → 动态扩容」这一
  条缺陷边界的隔离复现与回归。
  隔离范围：tests/probes/ 目录；不注册 run_all_tests.py；仅在 VMT 表结构或容量
  改动时手动运行。禁止把本文件的生成器复制进 tests/corpus 或其它套件。

预期：70 个函数各带 `int a[n][n]` 形参（>64 条 VMT 条目）。
  - 定长 64 + 静默 return 的旧编译器：运行 exit=1（静默错码）
  - 动态扩容编译器：exit=0

用法：python3 tests/probes/vmt_boundary.py [--cc <编译器>] [--vm <VM>]
退出码：0 = 新编译器正确（exit=0）；1 = 仍错码/编译失败。
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import _bootstrap  # noqa: E402
from _build_cache import build_host_cc  # noqa: E402

# 手动探针 import 守卫：被任何测试/门禁 import 即失败（防「不注册」检查被动态 import 绕过）。
if __name__ != "__main__":
    sys.exit(2)


def gen(n=70):
    lines = []
    for k in range(n):
        lines.append("int f%d(int n, int a[n][n]){ return a[1][1]; }" % k)
    lines.append("int main(void){ int a[3][3];")
    lines.append("  for(int i=0;i<3;i++) for(int j=0;j<3;j++) a[i][j]=i*10+j;")
    lines.append("  long s=0;")
    for k in range(n):
        lines.append("  s += f%d(3,a);" % k)
    lines.append("  return s != %d; }" % (n * 11))
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=None)
    ap.add_argument("--vm", default=os.path.join(ROOT, "vm", "bin", "trirv_vm"))
    args = ap.parse_args()
    cc = args.cc or build_host_cc()
    d = _bootstrap.project_tmp("vmt_boundary")
    os.makedirs(d, exist_ok=True)
    src = os.path.join(d, "vmt70.c")
    trv = os.path.join(d, "vmt70.trv")
    with open(src, "w") as fp:
        fp.write(gen())
    c = subprocess.run([cc, src, trv], cwd=ROOT, capture_output=True, text=True, timeout=120)
    if c.returncode != 0:
        print("编译失败：%s" % (c.stdout + c.stderr).strip()[-400:])
        return 1
    v = subprocess.run([args.vm, trv], cwd=ROOT, capture_output=True, text=True, timeout=120)
    m = [ln for ln in (v.stdout + v.stderr).splitlines() if "exit=" in ln]
    got = int(m[-1].split("exit=")[-1].split()[0]) & 0xFF if m else None
    print("vmt_boundary exit=%r（期望 0；旧 64 上限编译器为 1）" % got)
    return 0 if got == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
