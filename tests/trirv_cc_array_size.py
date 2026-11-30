#!/usr/bin/env python3
"""0.1.39 trirv_cc 数组尺寸契约。

背景（0.1.37 后审计）：数组维度经 `dim_text` 取 `t->num`（long long）
再存进类型串，`array_count` 用 `atoi`，`ty_bytes` 用 int 乘法：
  - 2^31/2^63 被截断或溢出 → 编译过但只分配极小帧（静默越界）；
  - 2^64 溢出成 0 → 报 "zero-size array"（拒绝但口径错误）；
  - 3^45−1 编译过，运行期才栈溢出 exit 135；
  - `char a[N]`（const 标识符）被静默当成 0 尺寸。
正确语义：维度必须是正整数字面量（子集同 case 常量），且单对象
字节数 <= 3^14（4782969，约 4.8M，给 16MiB 栈留多对象余量）；
多维乘积同界。超限/非字面量/负值在编译期明确拒绝。

覆盖：
  - 1024 / 1M / 3^14 边界接受并正确读写；
  - 3^14+1、2^31、2^63、2^64、3^45−1 明确拒绝；
  - 负值、const 标识符维度、多维乘积溢出明确拒绝；
  - 二维数组正常；
  - 全局 1024 接受、全局 300k 因数据区 256K 上限拒绝。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
MAX_OBJ = 4782969  # 3^14


def build():
    out = os.path.join(_bootstrap.run_dir(), "trirv_cc_array_size")
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-o", out, SRC],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        print(f"trirv_cc 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def compile_run(binp, name, src, want):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True,
                       timeout=120)
    if c.returncode != 0:
        if want == "REJECT":
            return True, f"compile rc={c.returncode}（拒绝）"
        return False, f"compile rc={c.returncode}: {c.stderr.strip()[:120]}"
    if want == "REJECT":
        return False, "编译通过（应拒绝）"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=120)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:100]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return got == want, f"exit={got} want={want}"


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
    ("local_nonliteral", """
const int N = 10;
int main(void) { char a[N]; a[0] = 1; return a[0]; }
""", "REJECT"),
    ("local_2d", """
int main(void) { char a[10][20]; a[9][19] = 7; return a[9][19]; }
""", 7),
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
    ("typedef_array_ok", """
typedef int arr3[3];
int main(void) { arr3 a; a[0] = 2; a[1] = a[0] * 3; return a[1]; }
""", 6),
    ("typedef_array_too_big", f"""
typedef char A[{MAX_OBJ + 1}];
int main(void) {{ A a; a[0] = 1; return a[0]; }}
""", "REJECT"),
    ("typedef_array_nonliteral", """
const int N = 10;
typedef char A[N];
int main(void) { A a; a[0] = 1; return a[0]; }
""", "REJECT"),
]


def main():
    binp = build()
    passed = 0
    for name, src, want in CASES:
        ok, note = compile_run(binp, name, src, want)
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}: {note}")
        passed += 1 if ok else 0
    print(f"trirv_cc 数组尺寸契约：{passed}/{len(CASES)}")
    return 0 if passed == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
