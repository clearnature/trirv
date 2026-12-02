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
import re
import threading
import time
import os
import shutil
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

# tcc.c ONE_SOURCE 内部按 include 顺序（用于逐文件进度显示）
CORE_WATCH = [
    "tinycc/tcc.c", "tinycc/libtcc.c",
    "tinycc/tccpp.c", "tinycc/tccgen.c", "tinycc/tccdbg.c",
    "tinycc/tccasm.c", "tinycc/tccelf.c", "tinycc/tccrun.c",
    "tinycc/tri-gen.c", "tinycc/tri-link.c", "tinycc/tcctools.c",
]

def watch_list(sources, core=False):
    if not core:
        # 命令行 TU 级进度是可靠的（库按顺序打开/编译）；tcc.c 内部 include
        # 会被预处理器提前打开，按 fd 索引会误报，默认不混入。
        return list(sources)
    out = list(CORE_WATCH)
    for p in sources:
        if p not in out:
            out.append(p)
    return out


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _open_source(pid, sources):
    """Return (index, source) currently open by pid, or None."""
    names = set()
    try:
        if os.path.exists(f"/proc/{pid}/fd"):
            for fd in os.listdir(f"/proc/{pid}/fd"):
                try:
                    names.add(os.path.realpath(os.readlink(f"/proc/{pid}/fd/{fd}")))
                except OSError:
                    pass
        else:
            r = subprocess.run(["lsof", "-p", str(pid), "-F", "n"],
                               capture_output=True, text=True, timeout=10)
            for line in r.stdout.splitlines():
                if line.startswith("n"):
                    names.add(os.path.realpath(line[1:]))
    except (OSError, subprocess.SubprocessError):
        return None
    best = None
    for i, src in enumerate(sources):
        if os.path.realpath(os.path.join(ROOT, src)) in names:
            best = (i, src)
    return best


def _watch(pid, sources, stop, out=sys.stderr, interval=3.0, state=None):
    last_idx = -1
    t0 = time.time()
    while not stop.is_set():
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            print("[build] process gone", file=out, flush=True)
            break
        except PermissionError:
            pass
        cur = _open_source(pid, sources)
        # 单调前进：tcc.c/libtcc.c 会一直保持打开，不能回退显示
        if cur is not None and cur[0] > last_idx:
            i, src = cur
            last_idx = i
            steps = (state or {}).get("steps", 0)
            extra = f" steps={steps}" if steps else ""
            print(f"[build] file {i+1}/{len(sources)} {src} "
                  f"t={time.time()-t0:.1f}s{extra}", file=out, flush=True)
        if stop.wait(interval):
            break


def _pump(stream, state):
    for line in stream:
        sys.stderr.write(line)
        sys.stderr.flush()
        m = re.search(r"\[progress\] steps=(\d+)", line)
        if m:
            state["steps"] = int(m.group(1))


def vm_run(vm, prog, guest_args, steps, progress, timeout=None):
    cmd = [vm, "-m", str(steps), prog]
    if guest_args:
        cmd += ["--"] + guest_args
    env = dict(os.environ)
    if progress:
        env["TRV_PROGRESS_SEC"] = str(progress)
    return subprocess.run(cmd, cwd=ROOT, env=env, timeout=timeout)


def preflight(compiler, vm, flags, sources):
    if not os.path.exists(compiler):
        sys.exit(f"compiler not found: {compiler}")
    if not os.path.exists(vm):
        sys.exit(f"vm not found: {vm}")
    missing = [p for p in sources if not os.path.exists(os.path.join(ROOT, p))]
    if missing:
        sys.exit("missing sources: " + ", ".join(missing))
    # -I 目录也预检，避免长跑最后才报 include 失败
    for i, f in enumerate(flags[:-1]):
        if f == "-I":
            d = flags[i + 1]
            if not os.path.isdir(os.path.join(ROOT, d)):
                sys.exit(f"missing include dir: {d}")


CACHE_ENV_KEYS = (
    "TRV_BINARY_INT", "TRV_BINARY_CHAR", "TRV_NO_HW_DIV",
    "TRV_STACK_POISON", "TRV_HEAP_POISON",
    "TRV_PROFILE", "TRV_PROFILE_SAMPLE", "TRV_PROFILE_OUT",
)


def cache_key(compiler, vm, flags, sources, out_guest):
    """Exact-input cache key. Any source/compiler/vm/flag/env change misses."""
    h = hashlib.sha256()
    for tag, path in (("compiler", compiler), ("vm", vm)):
        h.update(tag.encode() + b"\0")
        h.update(sha256(path).encode() + b"\0")
    h.update(json.dumps(flags, separators=(",", ":")).encode() + b"\0")
    for src in sources:
        h.update(src.encode() + b"\0")
        h.update(sha256(os.path.join(ROOT, src)).encode() + b"\0")
    h.update(out_guest.encode() + b"\0")
    for k in CACHE_ENV_KEYS:
        h.update(k.encode() + b"=" + os.environ.get(k, "").encode() + b"\0")
    return h.hexdigest()


def build(args, flags, sources):
    compiler = os.path.abspath(args.compiler)
    out = os.path.abspath(args.out)
    vm = os.path.abspath(args.vm)
    preflight(compiler, vm, flags, sources)
    # guest VM 沙箱拒绝绝对路径与 ".."（vdisk_path）：-o 必须是仓库内相对路径
    out_guest = os.path.relpath(out, ROOT)
    if os.path.isabs(out_guest) or out_guest.startswith(".."):
        sys.exit(f"output must be inside repo (guest sandbox): {args.out}")
    if not os.path.isdir(os.path.dirname(out)):
        sys.exit(f"output dir missing: {os.path.dirname(args.out)}")

    key = cache_key(compiler, vm, flags, sources, out_guest)
    cache_dir = os.path.join(ROOT, "tmp", "selfhost_cache")
    cache_file = os.path.join(cache_dir, key + ".trv")
    if not getattr(args, "no_cache", False) and os.path.exists(cache_file):
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copyfile(cache_file, out)
        print(f"[cache] hit key={key[:16]} -> {out_guest} "
              f"sha256={sha256(out)}", flush=True)
        return 0

    guest = flags + sources + ["-o", out_guest]
    print(f"[build] out={out_guest}", flush=True)
    cmd = [vm, "-m", str(args.steps), compiler, "--"] + guest
    env = dict(os.environ)
    if args.progress:
        env["TRV_PROGRESS_SEC"] = str(args.progress)
    wlist = watch_list(sources, core=False)
    print(f"[build] start {len(sources)} sources -> {out}", flush=True)
    proc = subprocess.Popen(cmd, cwd=ROOT, env=env,
                            stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT,
                            text=True, bufsize=1)
    state = {"steps": 0}
    stop = threading.Event()
    wp = threading.Thread(target=_watch, args=(proc.pid, wlist, stop,
                                              sys.stderr, 3.0, state),
                          daemon=True)
    rp = threading.Thread(target=_pump, args=(proc.stdout, state),
                          daemon=True)
    wp.start(); rp.start()
    rc = proc.wait()
    stop.set()
    rp.join(timeout=2)
    if rc != 0 or not os.path.exists(out):
        sys.exit(f"build failed rc={rc} out={args.out}")
    if not getattr(args, "no_cache", False):
        os.makedirs(cache_dir, exist_ok=True)
        tmp_cache = cache_file + ".tmp"
        shutil.copyfile(out, tmp_cache)
        os.replace(tmp_cache, cache_file)
        print(f"[cache] store key={key[:16]}", flush=True)
    print(f"built {args.out} size={os.path.getsize(out)} sha256={sha256(out)}")
    return 0


def version(args):
    compiler = os.path.abspath(args.compiler)
    if not os.path.exists(compiler):
        sys.exit(f"compiler not found: {compiler}")
    if not os.path.exists(os.path.abspath(args.vm)):
        sys.exit(f"vm not found: {args.vm}")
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
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--watch-pid", type=int)
    ap.add_argument("--watch-core", action="store_true")
    ap.add_argument("--no-cache", action="store_true",
                    help="force a real compile even if exact-input cache exists")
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

    if args.watch_pid:
        wlist = watch_list(sources, core=args.watch_core)
        print(f"[watch] pid={args.watch_pid} watch={len(wlist)}", flush=True)
        stop = threading.Event()
        try:
            _watch(args.watch_pid, wlist, stop, interval=2.0)
        except KeyboardInterrupt:
            pass
        return 0
    if args.check:
        preflight(os.path.abspath(args.compiler or ""),
                  os.path.abspath(args.vm),
                  flags, sources)
        print("preflight: ok")
        return 0
    if args.compare:
        return compare(args)
    if args.version:
        return version(args)
    if not args.compiler or not args.out:
        ap.error("--compiler and --out are required for build")
    return build(args, flags, sources)


if __name__ == "__main__":
    sys.exit(main())
