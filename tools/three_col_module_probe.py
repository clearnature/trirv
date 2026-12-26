#!/usr/bin/env python3
"""M4-03：W1b-0 三列链接探针（不碰仓库源码；结论回填 M4 可行性 §八）。

用法：python3 tools/three_col_module_probe.py   （在仓库根或任意目录；退出码 0 = 三列全过）

问一个问题：把共享类型层 cc/type.c + cc/arena.c 链进 tricpp，
宿主 / trirv_cc / tri-tcc 三列能不能都编出来、跑过自检？符号冲突、头文件
路径（<stdckdint.h> 三处转发）、guest 方言（无系统头）都在这里暴露。

产物全部落 tmp/m4/ 下。退出码 0 = 三列全过。
"""
import glob
import os
import subprocess
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger", "tests"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
from _build_cache import HOSTCC  # noqa: E402
OUT = os.path.join(ROOT, "tmp", "three_col_module_probe")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
MODS = ["cc/type.c", "cc/arena.c"]


def run(cmd, timeout=600):
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace",
                          cwd=ROOT, timeout=timeout)


def collect(pats):
    out = []
    for p in pats:
        out.extend(sorted(glob.glob(os.path.join(ROOT, p))))
    return out


def selftest(trv, tag, runner=None):
    ok = True
    for args, want in ((["--version"], "tricpp"), (["selftest-types"], "7 PASS / 0 FAIL")):
        r = run(([trv] if runner else [VM, trv, "--"]) + args)
        good = (want in r.stdout) and r.returncode == 0
        print("   %-28s %s" % (tag + " " + " ".join(args), "PASS" if good else "FAIL rc=%d %r" % (r.returncode, r.stdout[-120:])))
        ok = ok and good
    return ok


def host_column():
    exe = os.path.join(OUT, "tricpp_host3")
    srcs = collect(["cpp/c/*.c"]) + [os.path.join(ROOT, m) for m in MODS]
    r = run([HOSTCC, "-std=gnu11", "-O2", "-I", "cpp/c", "-I", "cc", "-I", "cpp/c/port_host",
             "-o", exe] + srcs)
    if r.returncode != 0:
        print("  host: BUILD FAIL\n", (r.stderr or r.stdout)[-1200:])
        return False
    print("  host: build PASS (%d units)" % len(srcs))
    return selftest(exe, "host", runner=True)


def l1_column():
    trv = os.path.join(OUT, "tricpp_l1_3.trv")
    libc = os.path.join(OUT, "m4_libc.trvo")
    musl = os.path.join(OUT, "m4_musl.trvo")
    rt = os.path.join(OUT, "m4_rt.trvo")
    for name, src, dst, inc in (("libc", "cc/libc.c", libc, []),
                                ("musl", "cc/musl.c", musl, []),
                                ("rt", "cpp/c/port/port_rt.c", rt, ["-I", "cpp/c/port"])):
        r = run([CC, src, dst] + inc)
        if r.returncode != 0:
            print("  trirv_cc: %s FAIL %s" % (name, (r.stderr or r.stdout)[-400:]))
            return False
    amalgam = os.path.join(OUT, "allcpp3.c")
    with open(amalgam, "w") as fp:
        for f in sorted(glob.glob(os.path.join(ROOT, "cpp/c/*.c"))):
            fp.write(open(f, errors="replace").read() + "\n")
        for m in MODS:
            fp.write(open(os.path.join(ROOT, m), errors="replace").read() + "\n")
    r = run([CC, amalgam, trv, "-l", libc, "-l", musl, "-l", rt,
             "-I", "cpp/c/port", "-I", "cpp/c", "-I", "cc"])
    if r.returncode != 0 or not os.path.exists(trv):
        print("  trirv_cc: BUILD FAIL rc=%r\n%s" % (r.returncode, (r.stderr or r.stdout)[-1200:]))
        return False
    print("  trirv_cc: build PASS")
    return selftest(trv, "trirv_cc")


def tcc_column():
    trv = os.path.join(OUT, "tricpp_tcc3.trv")
    srcs = collect(["cpp/c/*.c"]) + MODS
    libs = ["cpp/c/port/port_rt.c", "cc/libc.c", "cc/musl.c",
            "cpp/c/port_tcc/syscall_shim.c"]
    flags = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
             "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
             "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "cc", "-I", "tinycc/include"]
    r = run([TCC] + flags + srcs + libs + ["-o", os.path.relpath(trv, ROOT)], timeout=900)
    if r.returncode != 0 or not os.path.exists(trv):
        print("  tri-tcc: BUILD FAIL rc=%r\n%s" % (r.returncode, (r.stdout + r.stderr)[-1200:]))
        return False
    print("  tri-tcc: build PASS")
    return selftest(trv, "tri-tcc")


def main():
    os.makedirs(OUT, exist_ok=True)
    res = {}
    for name, fn in (("host", host_column), ("trirv_cc", l1_column), ("tri-tcc", tcc_column)):
        print("== %s 列" % name)
        try:
            res[name] = fn()
        except Exception as ex:  # 探针：异常也是结论
            print("  %s: EXCEPTION %r" % (name, ex))
            res[name] = False
    print("== 结论：" + "；".join("%s %s" % (k, "PASS" if v else "FAIL") for k, v in res.items()))
    return 0 if all(res.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
