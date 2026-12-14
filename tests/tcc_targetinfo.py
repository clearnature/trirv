#!/usr/bin/env python3
"""P1 进制中立目标描述契约：TargetInfo + 预定义宏。

锁定：
  - tri-tcc -print-target-info 的 18 个字段与 TriRV ABI 一致；
  - __trirv_* 预定义宏与描述符同源（编译期 #if 可用）；
  - 描述符驱动的 sizeof/字宽在 guest 运行期一致（ptr/int=9, char=1）。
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

WANT = {
    "radix": 3,
    "word_trits": 45,
    "unit_trits": 5,
    "units_per_word": 9,
    "addr_unit_trits": 5,
    "char_trits": 5,
    "char_bits_view": 8,
    "ptr_size": 9,
    "short_size": 9,
    "int_size": 9,
    "long_size": 9,
    "llong_size": 9,
    "long_double_size": 9,
    "long_double_align": 9,
    "max_align": 9,
    "char_is_unsigned": 1,
    "stack_grows_up": 1,
    "stack_base": 262144,
}

PROBE = r"""
int main(void) {
#if __trirv_radix != 3
#error bad radix
#endif
#if __trirv_word_trits != 45 || __trirv_unit_trits != 5
#error bad word/unit
#endif
#if __trirv_units_per_word != 9 || __trirv_addr_unit_trits != 5
#error bad units
#endif
#if __trirv_char_trits != 5
#error bad char
#endif
    if (sizeof(void *) != 9) return 1;
    if (sizeof(int) != 9) return 2;
    if (sizeof(long) != 9 || sizeof(long long) != 9) return 3;
    if (sizeof(short) != 9) return 4;
    if (sizeof(char) != 1) return 5;
    return 0;
}
"""


def check(name, got, want):
    ok = got == want
    print(("PASS " if ok else "FAIL ") + f"{name}: {got!r}"
          + ("" if ok else f" want={want!r}"))
    return ok


def main():
    ok = True
    r = subprocess.run([TCC, "-print-target-info"], capture_output=True,
                       text=True, cwd=ROOT)
    fields = {}
    for line in r.stdout.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            try:
                fields[k] = int(v)
            except ValueError:
                fields[k] = v
    ok &= check("print-target-info rc", r.returncode, 0)
    for k, v in WANT.items():
        ok &= check("target." + k, fields.get(k), v)

    r = subprocess.run([TCC, "-E", "-dM", "-"], input="", capture_output=True,
                       text=True, cwd=ROOT)
    defs = {}
    for line in r.stdout.splitlines():
        p = line.split()
        if len(p) == 3 and p[0] == "#define" and p[1].startswith("__trirv_"):
            defs[p[1]] = p[2]
    for k, v in (("__trirv_radix", "3"), ("__trirv_word_trits", "45"),
                 ("__trirv_unit_trits", "5"),
                 ("__trirv_units_per_word", "9"),
                 ("__trirv_addr_unit_trits", "5"),
                 ("__trirv_char_trits", "5")):
        ok &= check("macro " + k, defs.get(k), v)

    d = _bootstrap.run_dir()
    src = os.path.join(d, "target_info_probe.c")
    trv = os.path.join(d, "target_info_probe.trv")
    with open(src, "w") as fp:
        fp.write(PROBE)
    c = subprocess.run([TCC] + CFLAGS + [src, "-o", trv], capture_output=True,
                       text=True, cwd=ROOT)
    ok &= check("probe compile rc", c.returncode, 0)
    if c.returncode == 0:
        v = subprocess.run([VM, trv], capture_output=True, text=True)
        ok &= check("probe guest exit", v.returncode, 0)
    else:
        print(c.stderr[-400:])

    print(f"target-info 契约：{'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
