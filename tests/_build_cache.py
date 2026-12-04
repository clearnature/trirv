#!/usr/bin/env python3
"""门禁构建缓存：按源码内容哈希复用 tricpp/cport 二进制。

背景（GATE-PERF-AUDIT）：10 个 cport 套件各自 `gcc cpp/c/*.c` 构建
tricpp，串行/并行都重复同一工作。缓存键 = cpp/c 全量 .c/.h 内容 +
gcc 版本 + 额外 flags；命中直接返回路径，未命中加 flock 构建一次。

产物在仓库 tmp/build_cache/（项目规则：不放系统 /tmp）。
"""
import glob
import hashlib
import os
import shutil
import subprocess
import sys

try:
    import fcntl
except ImportError:            # Windows：无 flock；并发构建靠原子 os.replace 兜底
    fcntl = None

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
CCSRC = os.path.join(ROOT, "cc", "trirv_cc.c")
CCDEPS = [CCSRC,
          os.path.join(ROOT, "cc", "trirv_type.c"),
          os.path.join(ROOT, "cc", "trirv_type.h")]
CACHE = os.path.join(ROOT, "tmp", "build_cache")
EXE = ".exe" if os.name == "nt" else ""


def _host_cc():
    """优先 gcc（Linux/macOS 约定），没有则 clang（Windows msys2 常见）。"""
    for c in ("gcc", "clang"):
        if shutil.which(c):
            return c
    return "gcc"


HOSTCC = _host_cc()


def _lock(lf):
    if fcntl is not None:
        fcntl.flock(lf, fcntl.LOCK_EX)


def _toolline(cmd):
    try:
        return subprocess.check_output(cmd, text=True,
                                       stderr=subprocess.DEVNULL,
                                       timeout=30).splitlines()[0]
    except Exception:
        return "?"


def _key(extra):
    h = hashlib.sha256()
    files = sorted(glob.glob(os.path.join(CSRC, "**", "*.c"), recursive=True)
                   + glob.glob(os.path.join(CSRC, "**", "*.h"), recursive=True))
    for f in files:
        h.update(os.path.relpath(f, ROOT).encode())
        with open(f, "rb") as fp:
            h.update(fp.read())
    h.update(HOSTCC.encode())
    h.update(_toolline([HOSTCC, "--version"]).encode())
    h.update("\0".join(extra).encode())
    return h.hexdigest()[:20]


def build_cport(extra=None, timeout=300):
    """返回内容寻址的 cport 二进制路径（不存在则构建）。"""
    extra = list(extra or [])
    key = _key(extra)
    os.makedirs(CACHE, exist_ok=True)
    target = os.path.join(CACHE, "tricpp-" + key) + EXE
    if os.path.exists(target):
        return target
    lock = target + ".lock"
    with open(lock, "w") as lf:
        _lock(lf)
        if os.path.exists(target):
            return target
        srcs = sorted(glob.glob(os.path.join(CSRC, "*.c")))
        base = target[:-len(EXE)] if EXE else target
        tmp = base + f".tmp.{os.getpid()}" + EXE
        cmd = ([HOSTCC, "-std=gnu11", "-O2"] + extra
               + ["-I", CSRC, "-o", tmp] + srcs)
        r = subprocess.run(cmd, capture_output=True, text=True,
                           timeout=timeout)
        if r.returncode != 0:
            try:
                os.remove(tmp)
            except OSError:
                pass
            print(f"tricpp 构建失败: {r.stderr[:300]}")
            sys.exit(1)
        os.replace(tmp, target)
    return target


def build_host_cc(extra=None, timeout=300):
    """返回内容寻址的宿主 gcc trirv_cc 二进制（不存在则构建）。

    trirv_cc 是单文件 20 万行量级，gcc -O2 约 1.4s；十几个 cc 契约套件
    每次各自重建，缓存后全门禁只编一次。
    """
    extra = list(extra or [])
    h = hashlib.sha256()
    for dep in CCDEPS:
        h.update(os.path.relpath(dep, ROOT).encode())
        with open(dep, "rb") as fp:
            h.update(fp.read())
    h.update(HOSTCC.encode())
    h.update(_toolline([HOSTCC, "--version"]).encode())
    h.update("\0".join(extra).encode())
    key = h.hexdigest()[:20]
    os.makedirs(CACHE, exist_ok=True)
    target = os.path.join(CACHE, "trirv_cc-" + key) + EXE
    if os.path.exists(target):
        return target
    lock = target + ".lock"
    with open(lock, "w") as lf:
        _lock(lf)
        if os.path.exists(target):
            return target
        base = target[:-len(EXE)] if EXE else target
        tmp = base + f".tmp.{os.getpid()}" + EXE
        cmd = ([HOSTCC, "-std=gnu11", "-O2"] + extra
               + ["-o", tmp, CCSRC])
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        if r.returncode != 0:
            try:
                os.remove(tmp)
            except OSError:
                pass
            print(f"trirv_cc 构建失败: {r.stderr[:300]}")
            sys.exit(1)
        os.replace(tmp, target)
    return target
