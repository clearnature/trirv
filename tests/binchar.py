#!/usr/bin/env python3
"""B2.0 `_BinChar` 契约：8-bit byte 容器（2 tryte）。

值域 0..255，sizeof=2；数组/指针/结构体字段按 2-tryte 元素推进；
赋值/cast 做 mod 256；全局/局部初始化均写 2 tryte。
这是 B2 二进制内存模型的第一块，不是完整 byte 寻址。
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
    ("value255", "int main(void){ _BinChar c=255; return c; }", 255),
    ("sizeof", "int main(void){ return sizeof(_BinChar); }", 2),
    ("wrap300", "int main(void){ _BinChar c=300; return c; }", 44),
    ("local", "int main(void){ _BinChar c; c=255; return c; }", 255),
    ("global", "_BinChar g=255; int main(void){ return g; }", 255),
    ("array0", "_BinChar g[3]={1,255,300};"
               "int main(void){ return g[0]; }", 1),
    ("array1", "_BinChar g[3]={1,255,300};"
               "int main(void){ return g[1]; }", 255),
    ("array2", "_BinChar g[3]={1,255,300};"
               "int main(void){ return g[2]; }", 44),
    ("pointer", "int main(void){ _BinChar a[3]; _BinChar *p=a;"
                " a[1]=255; return *(p+1); }", 255),
    ("stride", "int main(void){ _BinChar a[3];"
               " return (int)((long)&a[1] - (long)&a[0]); }", 2),
    ("struct", "struct S { _BinChar c; int x; };"
               "int main(void){ struct S s; s.c=255; return s.c; }", 255),
]


def main():
    d = _bootstrap.run_dir()
    bad = 0
    for tag, src, want in CASES:
        cf = os.path.join(d, tag + ".c")
        trv = os.path.join(d, tag + ".trv")
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        c = subprocess.run([TCC] + CFLAGS + [
            os.path.relpath(cf, ROOT), "-o", os.path.relpath(trv, ROOT)],
            capture_output=True, text=True, cwd=ROOT, timeout=300)
        got = None
        if c.returncode == 0:
            got = subprocess.run([VM, trv], capture_output=True).returncode
        ok = got == want
        if not ok:
            bad += 1
            print("    " + c.stderr.strip()[:160])
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want={want}")
    print(f"_BinChar 契约：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
