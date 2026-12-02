#!/usr/bin/env python3
"""Canonical T6b self-host build driver.

用法：
  python3 tools/selfhost_build.py --compiler tmp/probe/nc_v10.trv \
      --out tmp/probe/stage1o.trv [--steps 1500000000000] [--progress 60]
  python3 tools/selfhost_build.py --compiler A.trv --out B.trv --compare A.trv B.trv
  python3 tools/selfhost_build.py --compiler A.trv --version

冻结协议（ACCEPTANCE_CRITERIA 域 1）：
  - 固定 flags / 源文件顺序 / 运行时库清单；
  - 默认 VM = vm/bin/trirv_vm；长任务可 --vm tmp/probe/trirv_vm_fast；
  - 构建期零源码修改；输出 hash 由 --sha 打印。
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
MANIFEST = os.path.join(ROOT, "tools", "selfhost_manifest.json")

FLAGS = [
    "-nostdlib", "-nostdinc",
    "-D__TRIRV_MEM_BYTES__=1", "-DONE_SOURCE=1",
    "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
    "-Dtrue=1", "-Dfalse=0",
    "-D__TRIRV__=1", "-D__TRIRV_BINARY__=1", "-DTCC_TARGET_TRIRV=1",
    "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc",
    "-I", ".", "-I", "tinycc/include",
]

SOURCES = [
    "tinycc/tcc.c",
    "cc/trirv_bin.c",
    "cc/trirv_guest_math.c",
    "cc/trirv_mem_bytes.c",
    "cpp/c/port/tri_port_rt.c",
    "cc/trirv_musl.c",
    "cc/trirv_libc.c",
    "cpp/c/port_tcc/syscall_shim.c",
]


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def vm_run(vm, prog, guest_args, steps, progress, timeout=None):
    cmd = [vm, "-m", str(steps), prog]
    if guest_args:
        cmd += ["--"] + guest_args
    env = dict(os.environ)
    if progress:
        env["TRV_PROGRESS_SEC"] = str(progress)
    return subprocess.run(cmd, cwd=ROOT, env=env, timeout=timeout)


def build(args, flags, sources):
    compiler = os.path.abspath(args.compiler)
    out = os.path.abspath(args.out)
    if not os.path.exists(compiler):
        sys.exit(f"compiler not found: {compiler}")
    guest = flags + sources + ["-o", out]
    r = vm_run(os.path.abspath(args.vm), compiler, guest,
               args.steps, args.progress)
    if r.returncode != 0 or not os.path.exists(out):
        sys.exit(f"build failed rc={r.returncode} out={args.out}")
    print(f"built {args.out} size={os.path.getsize(out)} sha256={sha256(out)}")
    return 0


def version(args):
    compiler = os.path.abspath(args.compiler)
    if not os.path.exists(compiler):
        sys.exit(f"compiler not found: {compiler}")
    r = vm_run(os.path.abspath(args.vm), compiler, ["--version"],
               args.steps, 0, timeout=120)
    print(f"version rc={r.returncode}")
    return 0 if r.returncode == 0 else 1


def compare(args):
    a, b = os.path.abspath(args.compare[0]), os.path.abspath(args.compare[1])
    ha, hb = sha256(a), sha256(b)
    print(f"A {a}\n  size={os.path.getsize(a)} sha256={ha}")
    print(f"B {b}\n  size={os.path.getsize(b)} sha256={hb}")
    if ha == hb:
        print("FIXED-POINT: byte-identical")
        return 0
    print("DIFF: not byte-identical")
    return 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--compiler")
    ap.add_argument("--out")
    ap.add_argument("--vm", default=None)
    ap.add_argument("--manifest", default=MANIFEST)
    ap.add_argument("--steps", type=int, default=None)
    ap.add_argument("--progress", type=int, default=None)
    ap.add_argument("--version", action="store_true")
    ap.add_argument("--compare", nargs=2, metavar=("A", "B"))
    args = ap.parse_args()
    data = {}
    if args.manifest and os.path.exists(args.manifest):
        with open(args.manifest) as fp:
            data = json.load(fp)
    b = data.get("build", {})
    flags = b.get("flags", FLAGS)
    sources = b.get("sources", SOURCES)
    if getattr(args, "steps", None) is None:
        args.steps = b.get("steps", args.steps)
    if getattr(args, "progress", None) is None:
        args.progress = b.get("progress_sec", args.progress)
    if args.vm is None:
        args.vm = b.get("vm", DEFAULT_VM)
        if not os.path.isabs(args.vm):
            args.vm = os.path.join(ROOT, args.vm)

    if args.compare:
        return compare(args)
    if args.version:
        return version(args)
    if not args.compiler or not args.out:
        ap.error("--compiler and --out are required for build")
    return build(args, flags, sources)


if __name__ == "__main__":
    sys.exit(main())
