#!/usr/bin/env python3
"""B3.0 binary-char 字符串/内存库契约。

`TRV_BINARY_CHAR=1` 下 `char=_BinChar`（2 tryte）：
strlen/strcmp/strncmp/strcpy/strncpy/strchr/strrchr/strstr/
memcpy/memmove/memset/memcmp。每个用例成功返回 7。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIB = os.path.join(ROOT, "cc", "trirv_bchar_libc.c")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

DECL = """
int strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, int);
char *strcpy(char *, const char *);
char *strncpy(char *, const char *, int);
char *strchr(const char *, int);
char *strrchr(const char *, int);
char *strstr(const char *, const char *);
void *memcpy(void *, const void *, int);
void *memmove(void *, const void *, int);
void *memset(void *, int, int);
int memcmp(const void *, const void *, int);
int malloc(int n){ return 0; }
"""

CASES = [
    ("strlen", 'char a[8]="abc"; return strlen(a)==3 ? 7 : 1;'),
    ("strcmp_eq", 'char a[8]="abc"; return strcmp(a,"abc")==0 ? 7 : 1;'),
    ("strcmp_lt", 'char a[8]="abc"; return strcmp(a,"abd")<0 ? 7 : 1;'),
    ("strncmp", 'char a[8]="abc"; return strncmp(a,"abd",2)==0 ? 7 : 1;'),
    ("strcpy", 'char a[8]="abc"; char b[8]; strcpy(b,a);'
               ' return strlen(b)==3 && b[1]==98 ? 7 : 1;'),
    ("strncpy", 'char a[8]="abc"; char b[8]; strncpy(b,a,2);'
                ' return b[0]==97 && b[1]==98 && b[2]==0 ? 7 : 1;'),
    ("strchr", 'char a[8]="abc"; return *strchr(a,98)==98 ? 7 : 1;'),
    ("strrchr", 'char a[8]="abcb"; return *strrchr(a,98)==98 ? 7 : 1;'),
    ("strstr", 'char a[8]="abcd"; return strstr(a,"cd")!=0 ? 7 : 1;'),
    ("memcpy", 'char a[8]="abc"; char b[8]; memcpy(b,a,4);'
               ' return b[0]==97 && b[2]==99 ? 7 : 1;'),
    ("memmove", 'char a[8]="abcd"; memmove(a+1,a,4);'
                ' return a[1]==97 && a[4]==100 ? 7 : 1;'),
    ("memset", 'char a[8]; memset(a,65,4);'
               ' return a[0]==65 && a[3]==65 ? 7 : 1;'),
    ("memcmp", 'char a[8]="abc"; char b[8]="abc";'
               ' return memcmp(a,b,4)==0 ? 7 : 1;'),
]


def main():
    d = _bootstrap.run_dir()
    bad = 0
    env = dict(os.environ, TRV_BINARY_CHAR="1")
    for tag, body in CASES:
        cf = os.path.join(d, tag + ".c")
        trv = os.path.join(d, tag + ".trv")
        with open(cf, "w") as fp:
            fp.write(DECL + "int main(void){ " + body + " }\n")
        c = subprocess.run([TCC] + CFLAGS + [
            os.path.relpath(cf, ROOT), os.path.relpath(LIB, ROOT),
            "-o", os.path.relpath(trv, ROOT)],
            capture_output=True, text=True, cwd=ROOT, timeout=300, env=env)
        got = None
        if c.returncode == 0:
            got = subprocess.run([VM, trv], capture_output=True).returncode
        ok = got == 7
        if not ok:
            bad += 1
            print("    " + c.stderr.strip()[:160])
        print(f"  [{'PASS' if ok else 'FAIL'}] {tag}: "
              f"compile_rc={c.returncode} exit={got} want=7")
    print(f"binary-char 字符串库：{len(CASES)-bad}/{len(CASES)}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
