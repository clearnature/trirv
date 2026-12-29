#!/usr/bin/env python3
"""P5 v2：任意宽度 `_TritInt(N)` 契约（tri-tcc）。

语义：N∈[1,45]，值域 mod 3^N；有符号默认（N-trit 半阈值），
`unsigned _TritInt(N)` 走无符号 mod；存储统一 9 tryte（字段打包待做）。
窄化发生在赋值/初始化/显式 cast；算术先按 int 提升，写回时再窄化。
覆盖：sizeof、5/11/20/45 回绕、负值、unsigned、宽度转换、指针、
结构体字段、数组、全局初值、越界拒绝。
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
    ("sizeof9", "int main(void){ return sizeof(_TritInt(5))*100"
                " + sizeof(_TritInt(20))*10 + sizeof(_TritInt(45)); }", 120),
    ("wrap5", "int main(void){ _TritInt(5) x = 250; return x; }", 7),
    ("wrap11", "int main(void){ _TritInt(11) x = 177152; return x; }", 5),
    ("neg11", "int main(void){ _TritInt(11) x = -1; return x; }", 255),
    ("wrap20", "int main(void){ _TritInt(20) x = 4000000000;"
               " return x; }", 111),
    ("big45", "int main(void){ _TritInt(45) x = 18446744073709551616;"
              " return (int)x; }", "REJECT"),
    ("width1", "int main(void){ _TritInt(1) x = 2; return x; }", 255),
    ("unsigned11", "int main(void){ unsigned _TritInt(11) x = -1;"
                   " return x; }", 250),
    ("conv_11_5", "int main(void){ _TritInt(11) a = 177152;"
                  " _TritInt(5) b = a; return b; }", 5),
    ("promote", "int main(void){ _TritInt(11) a = 177146;"
                " return a + 1; }", 0),
    ("pointer", "int main(void){ _TritInt(11) x = 177152;"
                " _TritInt(11) *p = &x; return *p; }", 5),
    ("struct", "struct S { char c; _TritInt(11) x; };"
               "int main(void){ struct S s; s.x = 177152; return s.x; }", 5),
    ("array", "int main(void){ _TritInt(11) a[2]; a[0]=177152; a[1]=-1;"
              " return a[0]+a[1]; }", 4),
    ("global_init", "_TritInt(11) g = 177152;"
                    "int main(void){ return g; }", 5),
    ("reject0", "int main(void){ _TritInt(0) x = 1; return x; }", "REJECT"),
    ("reject46", "int main(void){ _TritInt(46) x = 1; return x; }", "REJECT"),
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
            got = subprocess.run([VM, trv], capture_output=True).returncode
        ok = (got == want) if want != "REJECT" else (c.returncode != 0)
        if not ok:
            bad += 1
            print("    " + c.stderr.strip()[:160])
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want={want}")
    print(f"_TritInt 契约：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
