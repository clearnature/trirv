#!/usr/bin/env python3
"""VM 浮点转换/加法回归（自举 tccpp.c:2884 根因）。

已修 bug：
  1) FCVT.W.T 旧实现 tf_dec→double→截断：61.0 → 60.999… → 60，
     零因 tf_dec(mant=1.0) → 1。改为整数精确三进制解码。
  2) tf_add 单侧为零时按 mant=1.0 重编码：4.394+0.0 → 3^exp3 = 3.0，
     导致 guest logl 级数从 sum=0 起步全错、常量编码 e-underflow。

另外新增 TF45 乘法/加法整数精确舍入回归（2.0*8.0 cast、100+0.5）。
测试程序用 host tri-tcc 的 binary-int profile + guest libm 编译，C VM 执行；
退出码即断言编号（7=全过）。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBS = [
    "cc/trirv_bin.c",
    "cc/trirv_guest_math.c",
    "cc/trirv_mem_bytes.c",
    "cpp/c/port_tcc/syscall_shim.c",
]
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1", "-D__TRIRV_BINARY__=1",
          "-D__TRIRV_MEM_BYTES__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c",
          "-I", "tinycc", "-I", ".", "-I", "tinycc/include"]

CASES = [
    ("fcvt_roundtrip",
     "int makef(int i) { long double x = i; return (int)x; }\n"
     "int main(void) {\n"
     "    int i;\n"
     "    for (i = 0; i < 100; i++)\n"
     "        if (makef(i) != i) return i + 1;\n"
     "    for (i = 1; i < 100; i++)\n"
     "        if (makef(0 - i) != (0 - i)) return 100 + i;\n"
     "    if ((long long)61.0L != 61) return 101;\n"
     "    if ((long long)(0.0L - 61.0L) != -61) return 104;\n"
     "    if ((long long)4294967296.0L != 4294967296LL) return 102;\n"
     "    if ((long long)0.0L != 0) return 103;\n"
     "    return 7;\n"
     "}\n", 7),
    ("fadd_zero_log",
     "long double fadd(long double a, long double b) { return a + b; }\n"
     "long double fsub(long double a, long double b) { return a - b; }\n"
     "long double fneg(long double a) { return -a; }\n"
     "long double take(long double a) { return a; }\n"
     "int main(void) {\n"
     "    long double x = take(4.394L);\n"
     "    long double z = take(0.0L);\n"
     "    long double one = take(1.0L);\n"
     "    long double three = take(3.0L);\n"
     "    long double p61 = 1.0L;\n"
     "    int i;\n"
     "    if (fadd(x, z) != x) return 1;\n"
     "    if (fadd(x, one) == x) return 2;\n"
     "    if (fsub(three, z) != three) return 3;\n"
     "    if (fsub(z, three) != fneg(three)) return 4;\n"
     "    if ((long long)(logl(9.0L) / logl(3.0L) + 0.5L) != 2) return 5;\n"
     "    for (i = 0; i < 61; i++) p61 = p61 * 3.0L;\n"
     "    if ((long long)(logl(p61) / logl(3.0L) + 0.5L) != 61) return 6;\n"
     "    return 7;\n"
     "}\n", 7),
    ("neg_compare",
     "long double take(long double a) { return a; }\n"
     "int main(void) {\n"
     "    long double v = take(-1.0986122886681096913952452369225257L);\n"
     "    long double w = take(-1.0L);\n"
     "    long double u = take(-1.2L);\n"
     "    if (!(v < w)) return 1;\n"
     "    if (!(v > u)) return 2;\n"
     "    if (!(v < 0.0L)) return 3;\n"
     "    if (!(0.0L > v)) return 4;\n"
     "    if (!(w > u)) return 5;\n"
     "    if (u > w) return 6;\n"
     "    return 7;\n"
     "}\n", 7),
    ("fmul_exact_cast",
     "double mul(double a, double b) { return a * b; }\n"
     "int main(void) {\n"
     "    volatile double a = 2.0, b = 8.0, c = 2.5, d = 4.0;\n"
     "    double p = mul(a, b);\n"
     "    if ((int)p != 16) return 1;       /* old tf_mul: raw 15.999..., cast 15 */\n"
     "    if ((long long)mul(a, b) != 16) return 2;\n"
     "    if (mul(c, d) != 10.0) return 3;  /* exact 34-trit product */\n"
     "    return 7;\n"
     "}\n", 7),
    ("fadd_exact_100_5",
     "double add(double a, double b) { return a + b; }\n"
     "int main(void) {\n"
     "    volatile double a = 100.0, b = 0.5;\n"
     "    double x = add(a, b);\n"
     "    if (x != 100.5) return 1;         /* old tf_add: 100.5 raw -1 ulp */\n"
     "    if ((int)(x * 2.0) != 201) return 2;\n"
     "    return 7;\n"
     "}\n", 7),
]


def main():
    d = _bootstrap.run_dir()
    bad = 0
    for tag, src, want in CASES:
        cf = os.path.join(d, tag + ".c")
        trv = os.path.join(d, tag + ".trv")
        with open(cf, "w") as fp:
            fp.write(src)
        cmd = ([TCC] + CFLAGS + [os.path.relpath(cf, ROOT)]
               + LIBS + ["-o", os.path.relpath(trv, ROOT)])
        env = dict(os.environ, TRV_BINARY_INT="1")
        c = subprocess.run(cmd, capture_output=True, text=True,
                           cwd=ROOT, timeout=300, env=env)
        got = None
        if c.returncode == 0 and os.path.exists(trv):
            got = subprocess.run([VM, trv], capture_output=True,
                                 cwd=ROOT, timeout=120).returncode
        ok = got == want
        if not ok:
            bad += 1
            err = (c.stdout or "") + (c.stderr or "")
            print("    " + err.strip()[-240:])
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want={want}")
    print(f"VM 浮点转换/加法回归：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
