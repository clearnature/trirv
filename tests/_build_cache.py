#!/usr/bin/env python3
"""门禁构建缓存：按源码内容哈希复用 tricpp/cport 二进制。

背景（GATE-PERF-AUDIT）：10 个 cport 套件各自 `gcc cpp/c/*.c` 构建
tricpp，串行/并行都重复同一工作。缓存键 = cpp/c 全量 .c/.h 内容 +
gcc 版本 + 额外 flags；命中直接返回路径，未命中加 flock 构建一次。

产物在仓库 tmp/build_cache/（项目规则：不放系统 /tmp）。
"""
import fcntl
import glob
import hashlib
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
CACHE = os.path.join(ROOT, "tmp", "build_cache")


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
    h.update(_toolline(["gcc", "--version"]).encode())
    h.update("\0".join(extra).encode())
    return h.hexdigest()[:20]


def build_cport(extra=None, timeout=300):
    """返回内容寻址的 cport 二进制路径（不存在则构建）。"""
    extra = list(extra or [])
    key = _key(extra)
    os.makedirs(CACHE, exist_ok=True)
    target = os.path.join(CACHE, "tricpp-" + key)
    if os.path.exists(target):
        return target
    lock = target + ".lock"
    with open(lock, "w") as lf:
        fcntl.flock(lf, fcntl.LOCK_EX)
        if os.path.exists(target):
            return target
        srcs = sorted(glob.glob(os.path.join(CSRC, "*.c")))
        tmp = target + f".tmp.{os.getpid()}"
        cmd = (["gcc", "-std=gnu11", "-O2"] + extra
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
