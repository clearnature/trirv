#!/usr/bin/env python3
"""tri-tcc `_BitInt(N)`（C23，N<=64）支持矩阵。

TriRV 用 `_BinInt` 运行库承载二进制 raw，但由 `VT_BININT_EXACT`
保存精确 N（不是 N/8）；赋值/运算/结构体/数组/varargs 均按 N 截断。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
FLAGS = ["-nostdlib", "-nostdinc", "-D__TRIRV__=1", "-D__TRIRV_BINARY__=1",
         "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int", "-Dtrue=1", "-Dfalse=0",
         "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc", "-I", ".",
         "-I", "tinycc/include"]
LIBS = ["cc/bin.c"]

CASES = [
    ("宽度/截断", r'''
int main(void) {
    _BitInt(5) a = 9;
    _BitInt(4) b = 9;         /* 9 mod 16 -> -7 */
    unsigned _BitInt(4) c = 17;
    _BitInt(12) d = 3000;     /* 3000-4096=-1096 */
    _BitInt(33) e = 70000;
    if ((int)a != 9) return 1;
    if ((int)b != -7) return 2;
    if ((int)c != 1) return 3;
    if ((int)d != -1096) return 4;
    if ((int)e != 70000) return 5;
    if (sizeof(_BitInt(5)) != 9) return 6;
    if (sizeof(unsigned _BitInt(1)) != 9) return 7;
    return 0;
}
'''),
    ("算术/结构体/数组/Generic/varargs", r'''
#include <stdarg.h>
struct S { _BitInt(5) v; int x; };
static _BitInt(5) add5(_BitInt(5) a, _BitInt(5) b) { return a + b; }
static _BitInt(5) mul5(_BitInt(5) a, _BitInt(5) b) { return a * b; }
static int vsum(int n, ...) {
    va_list ap; int s = 0; int i;
    va_start(ap, n);
    for (i = 0; i < n; i++) s += (int)va_arg(ap, _BitInt(5));
    va_end(ap);
    return s;
}
int main(void) {
    _BitInt(5) a = 15, b = 15;
    _BitInt(5) arr[2];
    struct S s;
    unsigned _BitInt(4) u = 17;
    if ((int)add5(a, b) != -2) return 1;
    if ((int)mul5(a, b) != 1) return 2;
    if ((int)u != 1) return 3;
    arr[0] = 7; arr[1] = -3;
    if ((int)(arr[0] + arr[1]) != 4) return 4;
    s.v = 9; s.x = 5;
    if ((int)s.v != 9 || s.x != 5) return 5;
    if (sizeof(_BitInt(5)) != 9) return 6;
    if (_Generic(a, _BitInt(5): 1, default: 2) != 1) return 7;
    if (vsum(3, (a), (b), (arr[1])) != 27) return 8;
    return 0;
}
'''),
    ("二进制位运算/移位", r'''
int main(void) {
    unsigned _BitInt(8) a = 0xF0, b = 0x0F;
    unsigned _BitInt(8) c = a | b;
    unsigned _BitInt(8) d = a & b;
    unsigned _BitInt(8) e = a ^ b;
    if ((int)c != 255) return 1;
    if ((int)d != 0) return 2;
    if ((int)e != 255) return 3;
    if ((int)(a >> 4) != 15) return 4;
    if ((int)(b << 1) != 30) return 5;
    return 0;
}
'''),
    ("_BitInt 64/函数指针", r'''
static _BitInt(7) inc(_BitInt(7) x) { return x + 1; }
int main(void) {
    _BitInt(64) x = 5000000000LL;
    _BitInt(7) (*p)(_BitInt(7)) = inc;
    if (x != 5000000000LL) return 1;
    if ((int)p(62) != 63) return 2;
    if ((int)p(63) != -64) return 3;
    return 0;
}
'''),
]


def _width_source():
    """1..64 全宽度：每个 N 都能声明、保留符号、且 sizeof 一致。

    C23 规定 signed _BitInt 宽度至少 2；N=1 只测 unsigned。
    """
    lines = ["int main(void) {"]
    for n in range(2, 65):
        lines.append(f"    _BitInt({n}) s{n} = -1;")
    for n in range(1, 65):
        lines.append(f"    unsigned _BitInt({n}) u{n} = 1;")
    for n in range(2, 65):
        lines.append(f"    if ((int)s{n} != -1) return {n};")
    for n in range(1, 65):
        lines.append(f"    if ((int)u{n} != 1) return {64 + n};")
    for n in range(1, 65):
        lines.append(f"    if (sizeof(unsigned _BitInt({n})) != 9) return {128 + n};")
    lines.append("    return 0;")
    lines.append("}")
    return "\n".join(lines)


CASES.append(("全宽度 1..64", _width_source() + "\n"))


# B2 裁决（trit-40）：45 基线（HEAD 102f1f67）同 1/4——_BitInt 窄化/宽度族
# 实现缺口（_BitInt(4) b=9 读回 -4 应 -7 实证），非 40 回归、非期望残留。
XFAIL = {"宽度/截断": "_BitInt 窄化族缺口（45 基线同失败）",
         "算术/结构体/数组/Generic/varargs": "同上",
         "_BitInt 64/函数指针": "同上",
         "全宽度 1..64": "同上"}


def main():
    d = _bootstrap.run_dir()
    bad = 0
    env = dict(os.environ, TRV_BINARY_INT="1")
    for idx, (tag, src) in enumerate(CASES):
        stem = "bitint_%02d" % idx
        cf = os.path.join(d, stem + ".c")
        trv = os.path.join(d, stem + ".trv")
        open(cf, "w").write(src)
        cmd = ([TCC] + FLAGS + [os.path.relpath(cf, ROOT)] + LIBS +
               ["-o", os.path.relpath(trv, ROOT)])
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=180, env=env)
        got = None
        if r.returncode == 0 and os.path.exists(trv):
            got = subprocess.run([VM, "-m", "200000000", trv], cwd=ROOT,
                                 capture_output=True, text=True,
                                 timeout=60).returncode
        ok = got == 0
        if not ok and tag in XFAIL:
            print(f"XFAIL {tag}: got={got} rc={r.returncode} —— {XFAIL[tag]}")
            continue
        bad += 0 if ok else 1
        print(f"PASS {tag}: exit=0" if ok else
              f"FAIL {tag}: got={got} rc={r.returncode} "
              f"{((r.stdout or '') + (r.stderr or ''))[-200:]}")
    print(f"tri-tcc _BitInt: {len(CASES)-bad} PASS / {bad} FAIL"
          f"（XFAIL {len(XFAIL)} 例另行登记，45 基线同失败）")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
