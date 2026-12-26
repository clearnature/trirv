#!/usr/bin/env python3
"""C 前端 IR 路径回归锁的共用小件（tests/hir_ptrarith.py、tests/hir_fallback.py 用）。

两轨编译（TRV_HIR_EXPR=0 旧路径 / =1 IR 路径，带 HIRFN 裁决行）、宿主 clang 列、VM 退出码、
变异体构建与四前置自证。共享模块（下划线前缀）：改它要走全量门禁（ADR-58 的映射判据）。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap  # noqa: F401
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, unity_deps

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
CC_SRC = os.path.join(ROOT, "cc/cc.c")
HOST_FLAGS = [HOSTCC, "-w", "-std=c11", "-D_POSIX_C_SOURCE=200809L"]
RED_DETAIL = 300                      # FAIL 行里细节的截断长度


def rel(p):
    return os.path.relpath(p, ROOT)


def rd(path):
    with open(path, "rb") as fp:
        return fp.read()


def one_line(s, n):
    return " ".join(str(s).split())[:n]


def stats(stderr):
    """TRV_HIR_EXPR_STATS=1 的裁决行 → {函数名: 1 走了 IR / 0 回退}。"""
    return {a: int(b) for a, b in re.findall(r"^HIRFN (\S+) ([01])$", stderr, re.M)}


def env_mode(mode):
    env = {k: v for k, v in os.environ.items() if not k.startswith("TRV_HIR_EXPR")}
    env["TRV_HIR_EXPR"] = str(mode)
    env["TRV_HIR_EXPR_STATS"] = "1"
    return env


def gcompile(cc, args, mode, timeout=600):
    """guest 编译器编译（cwd=仓库根）。mode=0 旧路径 / 1 IR 路径。"""
    return subprocess.run([cc] + args, cwd=ROOT, capture_output=True, text=True,
                          env=env_mode(mode), timeout=timeout)


def hcompile(args, timeout=600):
    """宿主 clang 编译（cwd=仓库根）。"""
    return subprocess.run(HOST_FLAGS + args, cwd=ROOT, capture_output=True, text=True, timeout=timeout)


def vm_exit(trv, timeout=600):
    """VM 运行 → 退出码（VM 在 stderr 末尾报 exit=N）；跑不起来返回 None。"""
    r = subprocess.run([VM, rel(trv)], cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    m = re.search(r"exit=(-?\d+)", r.stderr or "")
    return int(m.group(1)) if m else None


def runtime_objects(cc, d):
    """三个运行库对象（模式 0）：libc / musl / port_rt → ({名字: 相对路径}, "") 或 (None, 诊断)。
    include-driver 在 VM 上实跑编译器内部函数时要链接它们。"""
    out = {}
    for name, src, inc in (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
                           ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])):
        obj = os.path.join(d, "rt_%s.trvo" % name)
        r = gcompile(cc, ["-I", "cpp/c/port"] + inc + [src, rel(obj)], 0)
        if r.returncode != 0:
            return None, name + ": " + one_line(r.stderr, 200)
        out[name] = rel(obj)
    return out, ""


def build_from(src, out, inc):
    """用固定的宿主 gcc 命令把一份 cc.c 编成编译器 → (退出码, 一行诊断)。"""
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + list(HOST_STDCKDINT_INC) + list(inc)
                       + ["-o", out, src], cwd=ROOT, capture_output=True, text=True)
    return r.returncode, one_line(r.stderr, 300)


def make_emit(rows):
    """套件的判据出口：每条判据记一行；quiet 的判据通过时不打印。"""
    def emit(name, ok, detail="", quiet=False):
        rows.append(bool(ok))
        if quiet and ok:
            return
        print("%s %s%s" % ("PASS" if ok else "FAIL", name,
                           (": " + one_line(detail, RED_DETAIL)) if (detail and not ok) else ""))
        sys.stdout.flush()
    return emit


def collector(got):
    """--red 用：只按段（名字首字母）记「本段是否全绿」。"""
    def emit(name, ok, detail="", quiet=False):
        got[name[0]] = got.get(name[0], True) and ok
    return emit


def red_with_mutations(d, emit, run_all, mutations, sections, src=CC_SRC, sub="red"):
    """变异自证的四前置：锚恰一次 / 变异体编译成功 / 产物与原样二进制逐字节不同 / 指定段必红。
    run_all(cc, 目录, emit) 跑整套；sections 是必须被抓红的段（如 "AB"）；
    sub 是本组变异的工作子目录（一套锁里分几组、各组要求抓红的段不同时用）。"""
    dd = os.path.join(d, sub)
    for p in unity_deps(src):
        r = os.path.relpath(p, ROOT).replace(os.sep, "/")
        os.makedirs(os.path.dirname(os.path.join(dd, r)), exist_ok=True)
        shutil.copyfile(p, os.path.join(dd, r))
    mut_src = os.path.join(dd, os.path.relpath(src, ROOT).replace(os.sep, "/"))
    text = rd(mut_src).decode("utf-8")
    inc = ("-I", os.path.join(dd, "cpp/c/port_host"), "-I", os.path.join(dd, "cc"))
    out_ref = os.path.join(dd, "stage0_ref")
    rc, err = build_from(mut_src, out_ref, inc)
    if rc:
        emit("原样源码用同一命令重编", False, err)
        return
    got = {}
    run_all(out_ref, os.path.join(dd, "run_ref"), collector(got))
    emit("原样源码用同一命令重编：全绿（变异的红以此为参照）",
         all(got.get(s, False) for s in sections),
         "红段：%s" % " ".join(s for s in sections if not got.get(s, False)))
    for M in mutations:
        target_rel = M.get("target")
        if target_rel:
            target = os.path.join(dd, target_rel.replace("/", os.sep))
            base_text = rd(target).decode("utf-8")
        else:
            target, base_text = mut_src, text
        miss = ["锚出现 %d 次：%r" % (base_text.count(old), old[:44]) for old, _ in M["subs"] if base_text.count(old) != 1]
        if miss:
            emit(M["tag"], False, "；".join(miss))
            continue
        text_m = base_text
        for old, new in M["subs"]:
            text_m = text_m.replace(old, new)
        with open(target, "w") as fp:
            fp.write(text_m)
        try:
            out_mut = os.path.join(dd, "stage0_" + re.sub(r"\W", "_", M["tag"])[:24])
            rc, err = build_from(mut_src, out_mut, inc)
            if rc:
                emit(M["tag"], False, "变异体编译失败（记未命中）：" + err)
                continue
            if rd(out_mut) == rd(out_ref):
                emit(M["tag"], False, "变异体产物与原样二进制逐字节相同（死代码，未真正生效）")
                continue
            got = {}
            run_all(out_mut, os.path.join(dd, "run_mut"), collector(got))
            reds = [s for s in sections if got.get(s) is False]
            emit(M["tag"], len(reds) == len(sections),
                 ("红 %d 段：%s" % (len(reds), " ".join(reds))) if reds else "指定段全绿——没抓到")
        finally:
            with open(target, "w") as fp:
                fp.write(base_text)
    with open(mut_src, "w") as fp:
        fp.write(text)


def run_suite(label, run_all, red_fn):
    """两套回归锁共用的入口：默认 run_all(编译器, 目录, emit)；--red 走 red_fn(目录, emit)。"""
    d = _bootstrap.run_dir()
    rows = []
    emit = make_emit(rows)
    if "--red" in sys.argv:
        print("== 变异自证（被测源码 %s）==" % CC_SRC)
        red_fn(d, emit)
    else:
        run_all(build_host_cc(), d, emit)
        print("%s：%d PASS / %d FAIL" % (label, sum(rows), len(rows) - sum(rows)))
    print("RESULT PASS %d / FAIL %d" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1
