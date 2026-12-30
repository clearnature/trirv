#!/usr/bin/env python3
"""B2.2b `TRV_BINARY_CHAR=1` 模式契约（试验）。

`char/unsigned char` 映射到 `_BinChar`（2 tryte，0..255），字符串
字面量按 2-tryte 元素生成；可与 `TRV_BINARY_INT` 组合。
锁定：sizeof、字符串初始化、指针/数组、结构体字段、与 clang 哈希一致。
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
    ("sizeof", "int main(void){ return sizeof(char); }", 2),
    ("str_array", "int main(void){ char s[3]=\"ab\"; return s[1]; }", 98),
    ("str_ptr", "int main(void){ char *s=\"abc\"; return s[2]; }", 99),
    ("str_global", "char s[3]=\"ab\"; int main(void){ return s[0]; }", 97),
    ("value255", "int main(void){ char c=255; return c; }", 255),
    ("array255", "int main(void){ char a[2]; a[0]=255; a[1]=1;"
                 " return a[0]; }", 255),
    ("stride", "int main(void){ char a[3];"
               " return (int)((long)&a[1]-(long)&a[0]); }", 2),
    ("struct", "struct S { char c; int x; };"
               "int main(void){ struct S s; s.c=255; s.x=7;"
               " return s.c+s.x; }", 6),
    ("hash", "int main(void){ unsigned h=0; char *s=\"abc\"; int i;"
             " for(i=0;i<3;i++){ h=h*31+s[i]; h ^= h>>3; }"
             " return (int)(h&255); }", 63),
    ("field_offset", "struct S{char c; int b;};"
                     "int main(void){ struct S s; s.c=255; s.b=7;"
                     " return (int)((long)&s.b-(long)&s); }", 8),  # ADR-01 v2：int 对齐/步长 8（原 9-对齐时代为 9）
    ("read_after_cast", "struct S{char c; int b;};"
                        "int main(void){ struct S s; s.c=255; s.b=7;"
                        " int z=s.c; return (int)(s.b==7 && z==255)?7:1; }", 7),
    ("field_sum", "struct S{char c; int b;};"
                  "int main(void){ struct S s; s.c=255; s.b=7;"
                  " int z=s.c+0; return (int)(z+s.b); }", 6),
]


def main():
    d = _bootstrap.run_dir()
    bad = 0
    env = dict(os.environ, TRV_BINARY_INT="1", TRV_BINARY_CHAR="1")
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
        if not ok:
            bad += 1
            print("    " + c.stderr.strip()[:160])
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want={want}")
    print(f"binary-char 模式契约：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
