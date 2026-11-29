#!/usr/bin/env python3
"""trirv_cc 语言面套件（0.1.16）。
覆盖：文件级 static 函数/数组、unsigned long、__attribute__、
多维数组、静态指针数组；编译后 C VM 执行验证语义。"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    out = os.path.join(tempfile.gettempdir(), f"tcc_lang_{os.getpid()}")
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-o", out, SRC],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        print(f"trirv_cc 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def run(binp, src, want):
    tmp = binp + "_t"
    os.makedirs(tmp, exist_ok=True)
    cf = os.path.join(tmp, "m.c")
    tf = os.path.join(tmp, "m.trv")
    open(cf, "w").write(src)
    r = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=60)
    if r.returncode != 0:
        return False, f"compile rc={r.returncode}: {r.stderr.strip()[:70]}"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=60)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:60]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return (got == want), f"exit={got} want={want}"


CASES = [
    ("static_fn", "static int f(void){return 3;}\n"
                  "int main(void){return f();}\n", 3),
    ("static_arr", "static int b[3];\n"
                   "int main(void){b[0]=4;return b[0];}\n", 4),
    ("static_ptr_arr", 'static const char *K[] = {"ab","cd",0};\n'
                       "int main(void){return K[1][1];}\n", 100),
    ("unsigned_long", "unsigned long x;\n"
                      "int main(void){x=5;return x+2;}\n", 7),
    ("unsigned_long_arr", "static unsigned long a[2];\n"
                          "int main(void){a[1]=9;return a[1];}\n", 9),
    ("attribute_proto", "void f(void) __attribute__((noreturn));\n"
                        "int main(void){return 0;}\n", 0),
    ("attribute_def", "static int g(void) __attribute__((unused));\n"
                      "static int g(void){return 6;}\n"
                      "int main(void){return g();}\n", 6),
    ("static_2d", "static char b[2][3];\n"
                  "int main(void){b[1][2]=7;return b[1][2];}\n", 7),
]


def main():
    binp = build()
    ok = 0
    for name, src, want in CASES:
        good, msg = run(binp, src, want)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    print(f"trirv_cc 语言面契约：{ok} PASS / {len(CASES)-ok} FAIL")
    sys.exit(1 if ok != len(CASES) else 0)


if __name__ == "__main__":
    main()
