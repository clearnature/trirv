#!/usr/bin/env python3
"""Guest TF45 大常量回归（nc_v15 修复）。

背景：guest `tri_tf45_raw` 曾用 union/2^64 只保留 64 位，100.5/1e8/1e300
等 raw >= 2^64 的常量被截成 0；宿主路径正确，只有 guest 自举编译器错。
本套件用宿主 tri-tcc 构建 guest seed（manifest 口径），再用该 seed 编译
`tests/corpus/guest_float_consts.c` 并执行，退出 0 为通过。

缓存：
  - seed 按 host tri-tcc/源码/flags 内容哈希缓存；
  - guest 产物再按 seed/源码/VM 内容哈希缓存；
冷启动约 20–30s，热启动 <1s。缓存目录 tmp/build_cache/。
"""
import argparse
import fcntl
import hashlib
import json
import os
import shutil
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
MANIFEST = os.path.join(ROOT, "tools/selfhost_manifest.json")
CACHE = os.path.join(ROOT, "tmp", "build_cache")
SRC = os.path.join(ROOT, "tests/corpus/guest_float_consts.c")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
LIBS = ["cc/trirv_bin.c", "cc/trirv_mem_bytes.c"]


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def lock_for(path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    lf = open(path + ".lock", "w")
    fcntl.flock(lf, fcntl.LOCK_EX)
    return lf


def seed_inputs():
    m = json.load(open(MANIFEST))
    b = m["build"]
    host = os.path.join(ROOT, b["seed_build"]["host_compiler"])
    flags = b["flags"]
    srcs = b["sources"]
    env = b["seed_build"].get("env", {})
    h = hashlib.sha256()
    h.update(sha(host).encode())
    h.update("\0".join(flags).encode())
    for s in srcs:
        h.update(s.encode())
        h.update(sha(os.path.join(ROOT, s)).encode())
    for k in sorted(env):
        h.update(("%s=%s" % (k, env[k])).encode())
    return h.hexdigest()[:20], host, flags, srcs, env


def get_seed(no_cache=False):
    key, host, flags, srcs, env = seed_inputs()
    os.makedirs(CACHE, exist_ok=True)
    seed = os.path.join(CACHE, "guest-seed-" + key + ".trv")
    if os.path.exists(seed) and not no_cache:
        return seed
    lf = lock_for(seed)
    try:
        if os.path.exists(seed) and not no_cache:
            return seed
        out = _bootstrap.scratch("guest_float_seed.trv")
        cmd = [os.path.join(ROOT, "build_selfhost.sh"), "--seed",
               "--out", os.path.relpath(out, ROOT)]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=300)
        if r.returncode != 0 or not os.path.exists(out):
            print("seed build FAIL")
            print((r.stdout + r.stderr)[-1200:])
            sys.exit(1)
        tmp = seed + ".tmp.%d" % os.getpid()
        shutil.copyfile(out, tmp)
        os.replace(tmp, seed)
        return seed
    finally:
        fcntl.flock(lf, fcntl.LOCK_UN)
        lf.close()


def guest_key(seed):
    m = json.load(open(MANIFEST))
    h = hashlib.sha256()
    h.update(sha(seed).encode())
    h.update(sha(SRC).encode())
    h.update(sha(VM).encode())
    h.update("\0".join(m["build"]["flags"]).encode())
    for s in LIBS:
        h.update(sha(os.path.join(ROOT, s)).encode())
    return h.hexdigest()[:20]


def build_guest(seed, no_cache=False):
    key = guest_key(seed)
    os.makedirs(CACHE, exist_ok=True)
    art = os.path.join(CACHE, "guest-float-" + key + ".trv")
    if os.path.exists(art) and not no_cache:
        return art
    lf = lock_for(art)
    try:
        if os.path.exists(art) and not no_cache:
            return art
        m = json.load(open(MANIFEST))
        out = _bootstrap.scratch("guest_float.trv")
        rel_out = os.path.relpath(out, ROOT)
        cmd = ([VM, "-m", "20000000000", seed, "--"]
               + m["build"]["flags"] + ["-o", rel_out,
                                        os.path.relpath(SRC, ROOT)]
               + LIBS)
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=300)
        if r.returncode != 0 or not os.path.exists(out):
            print("guest compile FAIL")
            print((r.stdout + r.stderr)[-1200:])
            sys.exit(1)
        tmp = art + ".tmp.%d" % os.getpid()
        shutil.copyfile(out, tmp)
        os.replace(tmp, art)
        return art
    finally:
        fcntl.flock(lf, fcntl.LOCK_UN)
        lf.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--compiler", help="guest seed; default build/cache from manifest")
    ap.add_argument("--no-cache", action="store_true")
    args = ap.parse_args()
    seed = os.path.abspath(args.compiler) if args.compiler else get_seed(args.no_cache)
    if not os.path.exists(seed):
        sys.exit("compiler not found: " + seed)
    art = build_guest(seed, args.no_cache)
    r = subprocess.run([VM, "-m", "100000000", art], cwd=ROOT,
                       capture_output=True, text=True, timeout=60)
    if r.returncode != 0:
        print("guest float const FAIL: exit=%d" % r.returncode)
        print((r.stdout + r.stderr)[-800:])
        return 1
    print("guest float const PASS: seed=%s sha=%s" % (os.path.basename(seed),
                                                       sha(art)[:16]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
