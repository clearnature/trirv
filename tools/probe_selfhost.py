#!/usr/bin/env python3
"""probe_selfhost —— 1.0 自举路线可行性探针（只读，不建产物）。
对 trirv_cc / tri-tcc 各测最小 C 构造，输出能力矩阵；
并列出 tricpp 依赖的 libc 符号在仓内实现面的存在性。"""
import os
import subprocess
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = os.path.join(ROOT, "tmp")            # 仓库 tmp（项目规则：不放系统 /tmp）
os.makedirs(TMP, exist_ok=True)
TRIRV_CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
TRI_TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")

CASES = {
    "define": "#define X 3\nint main(void){return X;}\n",
    "static_fn": "static int f(void){return 1;}\nint main(void){return f();}\n",
    "static_arr": "static char b[8];\nint main(void){return 0;}\n",
    "unsigned_long": "unsigned long x;\nint main(void){return 0;}\n",
    "attribute": "void f(void) __attribute__((noreturn));\nint main(void){return 0;}\n",
    "int128": "__int128 x;\nint main(void){ x = 3; return 0; }\n",
    "varargs_decl": "int f(const char *fmt, ...);\nint main(void){return 0;}\n",
    "fnptr_member": "struct V { int (*f)(void *); };\nint main(void){return 0;}\n",
}


def probe(cc, tri):
    out = {}
    for tag, src in CASES.items():
        f = os.path.join(TMP, f"probe_{tag}.c")
        open(f, "w").write(src)
        dst = os.path.join(TMP, f"p_{tag}.trv")
        cmd = [cc, "-nostdlib", f, "-o", dst] if tri else [cc, f, dst]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        msg = (r.stdout + r.stderr).strip().splitlines()
        out[tag] = (r.returncode, msg[0][:60] if msg else "")
    return out


def per_file_matrix():
    import glob
    rows = []
    srcs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "*.c")))
    srcs.append(os.path.join(ROOT, "cc", "cc.c"))
    for f in srcs:
        dst = os.path.join(TMP, "pf.trv")
        r = subprocess.run([TRIRV_CC, f, dst], capture_output=True,
                           text=True, timeout=120)
        msg = (r.stdout + r.stderr).strip().splitlines()
        rows.append((os.path.basename(f), r.returncode,
                     msg[0][:70] if msg else ""))
    return rows


def main():
    print("== trirv_cc（-c 不可用，走完整编译；失败=方言不支持）==")
    a = probe(TRIRV_CC, False)
    for k, (rc, m) in a.items():
        print(f"  {k:14s} rc={rc} {m}")
    print("== tri-tcc（-nostdlib 编译链接形态）==")
    b = probe(TRI_TCC, True)
    for k, (rc, m) in b.items():
        print(f"  {k:14s} rc={rc} {m}")
    print("== libc 面（仓内实现存在性）==")
    need = ["fopen", "fread", "fseek", "ftell", "fclose", "fprintf", "printf",
            "snprintf", "vsnprintf", "strdup", "strtok_r", "perror", "abort",
            "malloc", "realloc", "calloc", "setjmp", "longjmp"]
    corpus = ""
    for base in ("musl", "cc"):
        for dirpath, _dn, fns in os.walk(os.path.join(ROOT, base)):
            for fn in fns:
                if fn.endswith((".c", ".h", ".s", ".S")):
                    try:
                        corpus += open(os.path.join(dirpath, fn),
                                       errors="replace").read()
                    except OSError:
                        pass
    for s in need:
        print(f"  {s:10s} {'YES' if s in corpus else 'NO '}")
    print("== trirv_cc 逐文件矩阵（cpp/c + cc.c）==")
    for name, rc, msg in per_file_matrix():
        print(f"  {name:28s} rc={rc} {msg}")
    print("== VM 文件 syscall 面 ==")
    vm = open(os.path.join(ROOT, "vm", "c", "vm.c"), errors="replace").read()
    for s in ("SYS_OPENAT", "SYS_READ", "SYS_LSEEK", "SYS_CLOSE", "SYS_FSTAT"):
        print(f"  {s:12s} {'YES' if s in vm else 'NO'}")


if __name__ == "__main__":
    sys.exit(main())
