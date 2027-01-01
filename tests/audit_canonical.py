#!/usr/bin/env python3
"""ADR-40 TRV_AUDIT_CANONICAL：243..255 空洞读审计（TDD 门禁）。

审计 VM 用 -DTRV_AUDIT_CANONICAL 构建；运行期 TRV_AUDIT_CANONICAL=1
开启。默认路径仍逐 tryte 归一化。测试：
  - 243/255 注入，默认归一化 vs audit exit125；
  - word 读路径；
  - 随机 243..255 注入（固定 seed）。
"""
import os
import random
import re
import struct
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
CVM = os.path.join(ROOT, "tmp/probe/trirv_vm_audit_bin")
TMP = os.path.join(ROOT, "tmp", "audit_canonical")


def build_vm():
    os.makedirs(os.path.dirname(CVM), exist_ok=True)
    cmd = ["clang", "-O2", "-I", ROOT, "-DTRV_AUDIT_CANONICAL",
           "-DTRIRV_LOADFAST", "-DTRIRV_NOPRUN", "-DTRIRV_ARITHFAST",
           "-o", CVM, os.path.join(ROOT, "vm/c/vm.c"), "-lm"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print("FAIL audit VM build: " + r.stderr[-300:])
        return False
    nm = subprocess.run(["nm", CVM], capture_output=True, text=True).stdout
    ss = subprocess.run(["strings", CVM], capture_output=True, text=True).stdout
    # Mach-O 的 C 符号带前导下划线（_audit_fail），ELF 不带（audit_fail）。
    if not re.search(r"\b_?audit_fail\b", nm) or "noncanonical" not in ss:
        print("FAIL audit instrumentation missing (nm/strings)")
        return False
    return True


def compile_c(name, text):
    src = os.path.join(TMP, name + ".c")
    trv = os.path.join(TMP, name + ".trv")
    open(src, "w").write(text)
    r = subprocess.run([TCC, "-nostdlib", "-nostdinc", "-D__TRIRV__=1",
                        src, "-o", trv], cwd=ROOT, capture_output=True,
                       text=True, timeout=30)
    if r.returncode != 0:
        raise RuntimeError(r.stderr[-300:])
    return trv


def patch_first_data_byte(path, value):
    d = bytearray(open(path, "rb").read())
    n = struct.unpack_from("<I", d, 8)[0]
    off = 16 + 4 * n
    ns = struct.unpack_from("<I", d, 12)[0]
    for _ in range(ns):
        addr, ln = struct.unpack_from("<II", d, off)
        seg = off + 8
        if addr >= 100 and ln:
            d[seg] = value
            break
        off = seg + ln
    # G1-2 实践（L1a-9）：原子写——并发读不再见截断空洞（ADR-40 macOS 首跑
    # FAIL→串行重试 PASS 的空洞读症状根因）。
    tmp = path + ".tmp.%d" % os.getpid()
    with open(tmp, "wb") as fp:
        fp.write(d)
    os.replace(tmp, path)


def run(path, audit):
    env = dict(os.environ)
    if audit:
        env["TRV_AUDIT_CANONICAL"] = "1"
    else:
        env.pop("TRV_AUDIT_CANONICAL", None)
    r = subprocess.run([CVM, "-m", "1000000", path], cwd=ROOT, env=env,
                       capture_output=True, text=True, timeout=20)
    return r.returncode, r.stderr


def main():
    if not os.path.exists(TCC):
        print("SKIP: host trirv-tcc missing")
        return 0
    if not build_vm():
        return 1
    os.makedirs(TMP, exist_ok=True)
    base = compile_c("byte", "volatile char g=123;\nint main(void){return g;}\n")
    # 243/255 显式 + 198 次随机
    vals = [243, 255] + [rng for rng in (random.Random(20261203).randrange(243, 256) for _ in range(198))]
    bad = 0
    for i, v in enumerate(vals):
        p = os.path.join(TMP, "case%d.trv" % i)
        tmp = p + ".tmp.%d" % os.getpid()
        with open(tmp, "wb") as fp:
            fp.write(open(base, "rb").read())
        os.replace(tmp, p)                    # 原子写：同 G1-2 实践
        patch_first_data_byte(p, v)
        rn, _ = run(p, False)
        ra, err = run(p, True)
        want = v % 243
        if rn != want or ra != 125 or "noncanonical" not in err:
            print("FAIL value=%d normal=%d want=%d audit=%d" % (v, rn, want, ra))
            bad += 1
            if bad > 5:
                break
    # audit 模式下 guest 编译器零触发（有 seed 才跑）
    cc = os.path.join(ROOT, "tmp/probe/nc_v25_exact3.trv")
    if os.path.exists(cc):
        defs = ["-nostdlib", "-nostdinc", "-DNULL=0", "-Dsize_t=unsigned",
                "-Dbool=int", "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
                "-D__TRIRV_BINARY__=1", "-D__TRIRV_MEM_BYTES__=1",
                "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc",
                "-I", ".", "-I", "tinycc/include"]
        libs = ["cc/bin.c", "cc/mem_bytes.c"]
        smout = os.path.join(TMP, "selfhost_audit.trv")
        env = dict(os.environ, TRV_AUDIT_CANONICAL="1")
        r = subprocess.run([CVM, "-m", "20000000000", cc, "--"] + defs +
                           ["-o", os.path.relpath(smout, ROOT),
                            os.path.relpath(os.path.join(ROOT, "tests/corpus/guest_float_consts.c"), ROOT)]
                           + libs, cwd=ROOT, env=env, capture_output=True,
                           text=True, timeout=120)
        if r.returncode != 0 or "[audit]" in (r.stderr or ""):
            print("FAIL audit selfhost: rc=%d audit=%s" %
                  (r.returncode, "[audit]" in (r.stderr or "")))
            bad += 1
        elif os.path.exists(smout):
            rr = subprocess.run([CVM, "-m", "1000000", smout], cwd=ROOT,
                                capture_output=True, timeout=20)
            if rr.returncode != 0:
                print("FAIL audit selfhost product exit=%d" % rr.returncode)
                bad += 1

    # word 读路径：int 全局，首 tryte 改 243
    wsrc = compile_c("word", "volatile int g=123;\nint main(void){return g;}\n")
    patch_first_data_byte(wsrc, 243)
    rn, _ = run(wsrc, False)
    ra, err = run(wsrc, True)
    if ra != 125 or "noncanonical" not in err:
        print("FAIL word audit: normal=%d audit=%d" % (rn, ra))
        bad += 1
    print("audit canonical: %d cases + word / %d bad" % (len(vals), bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
