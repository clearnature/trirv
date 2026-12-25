#!/usr/bin/env python3
"""X2 默认直出锁（单轨 Typed-HIR；原 W3.7a 逃生舱已退役）。

判据：
A 默认直出：T1 / T1p / T2 语料默认 tricpp 写 .hir（无 .c）且 VM exit == Golden；
  trirv_cc --hir 正常消费；显式 TRV_CPP_IR=1 与默认 .hir 逐字节相同。
B 旧路径退役：TRV_CPP_IR=0 / --text 明确报错退出、无产物（ADR adr-no-exceptions-single-hir.md）。
C 越界形态：默认对带异常处理 TU 明确拒绝且不留产物（带异常处理的 TU），不静默回退。
D 单值缓存键：compile_env_key 不再随 TRV_CPP_IR 变；ensure_trvo 同输出路径复用缓存。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _build_cache as bc
from _frozen_frontend import golden_entries

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CPDIR = os.path.join(ROOT, "cpp", "tests")

CASES = [
    ("test03_inherit.cpp", "T1"),
    ("test41_ctemplate.cpp", "T1p"),
    ("test44_mivirtual.cpp", "T2"),
]
EH_CASE = os.path.join(ROOT, "tests", "archive", "eh", "test35_eh.cpp")
REMOVED = "--text / TRV_CPP_IR=0 removed; use default HIR path"


def clean_env(**extra):
    env = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    env.update(extra)
    return env


def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          env=clean_env() if env is None else env, timeout=timeout, errors="replace")


def rel(p):
    return os.path.relpath(p, ROOT)


def vm_exit(trv):
    if not os.path.exists(trv):
        return None
    r = run([VM, rel(trv)], timeout=120)
    m = re.search(r"exit=(-?\d+)", (r.stderr or "") + (r.stdout or ""))
    return int(m.group(1)) & 0xFF if m else None


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-300:]) if detail else ""))

    tricpp = bc.build_cport()
    cc = bc.build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    entries = golden_entries()

    for fn, kind in CASES:
        src = os.path.join(CPDIR, fn)
        golden = entries[fn].get("exit")
        hir = os.path.join(d, kind + "_default.hir")
        hir1 = os.path.join(d, kind + "_one.hir")
        c_side = os.path.join(d, kind + "_unexpected.c")
        trv = os.path.join(d, kind + "_default.trv")
        for p in (hir, hir1, c_side, trv):
            if os.path.exists(p):
                os.remove(p)

        r = run([tricpp, rel(src), rel(hir)])
        text = open(hir, encoding="utf-8", errors="replace").read() if os.path.exists(hir) else ""
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check("%s %s 默认直出写 .hir 且 CPPIR 非空" % (kind, fn),
              r.returncode == 0 and os.path.exists(hir) and text.startswith("HIR 1\n")
              and cp is not None and int(cp.group(1)) > 0 and int(cp.group(2)) > 0,
              (r.returncode, (r.stderr or "")[-180:], text[:60]))
        check("%s %s 默认不落 C 文本（.c 不存在）" % (kind, fn), not os.path.exists(c_side))
        if not os.path.exists(hir):
            continue
        r = run([cc, "--hir", rel(hir), rel(trv)])
        check("%s %s 默认 --hir 消费 rc=0 且 HIRCONS" % (kind, fn),
              r.returncode == 0 and os.path.exists(trv)
              and re.search(r"^HIRCONS fns=\d+ nodes=\d+$", r.stderr or "", re.M) is not None,
              (r.returncode, (r.stderr or "")[-180:]))
        e_def = vm_exit(trv)
        check("%s %s 默认直出 VM exit == Golden（%r）" % (kind, fn, golden), e_def == golden, e_def)

        r1 = run([tricpp, rel(src), rel(hir1)], env=clean_env(TRV_CPP_IR="1"))
        b_eq = (os.path.exists(hir1) and open(hir1, "rb").read() == open(hir, "rb").read())
        check("%s %s 显式 TRV_CPP_IR=1 与默认 .hir 逐字节相同" % (kind, fn),
              r1.returncode == 0 and b_eq, (r1.returncode, (r1.stderr or "")[-120:]))

    # B: 旧逃生舱 flag / env 明确报错退出
    src0 = os.path.join(CPDIR, CASES[0][0])
    for tag, args, env in (
            ("B legacy env=0", [src0, os.path.join(d, "legacy_env.hir")], clean_env(TRV_CPP_IR="0")),
            ("B legacy --text", ["--text", src0, os.path.join(d, "legacy_text.hir")], clean_env())):
        out = args[-1]
        if os.path.exists(out):
            os.remove(out)
        r = run([tricpp] + args, env=env)
        check(tag + " 明确报错、非零、无产物",
              r.returncode != 0 and REMOVED in (r.stderr or "") and not os.path.exists(out),
              (r.returncode, (r.stderr or "")[-160:]))

    # C: 越界 EH 默认明确拒绝，不留产物
    eh_src = EH_CASE
    eh_out = os.path.join(d, "eh_default.hir")
    if os.path.exists(eh_out):
        os.remove(eh_out)
    re_def = run([tricpp, rel(eh_src), rel(eh_out)])
    check("C 越界 EH 默认明确拒绝且不留产物",
          re_def.returncode != 0 and not os.path.exists(eh_out)
          and "带异常处理的 TU" in (re_def.stderr or ""),
          (re_def.returncode, (re_def.stderr or "")[-160:]))

    # D: 单值缓存键 + ensure_trvo 缓存复用
    saved = os.environ.get("TRV_CPP_IR")

    def key_with(mode):
        if mode is None:
            os.environ.pop("TRV_CPP_IR", None)
        else:
            os.environ["TRV_CPP_IR"] = mode
        return bc.compile_env_key()

    try:
        k_def = key_with(None)
        k_0 = key_with("0")
        k_1 = key_with("1")
    finally:
        if saved is None:
            os.environ.pop("TRV_CPP_IR", None)
        else:
            os.environ["TRV_CPP_IR"] = saved
    check("D compile_env_key 为单值键（不随 TRV_CPP_IR 变）",
          bool(k_def and k_0 and k_1 and k_def == k_0 == k_1), (k_def, k_0, k_1))

    probe_src = os.path.join(d, "cache_probe.c")
    probe_out = os.path.join(d, "cache_probe.trvo")
    open(probe_src, "w", encoding="utf-8").write("int main(void){return 0;}\n")
    for p in (probe_out, probe_out + ".key"):
        if os.path.exists(p):
            os.remove(p)
    try:
        os.environ.pop("TRV_CPP_IR", None)
        a1, _ = bc.ensure_trvo(probe_out, probe_src, cc=cc)
        a2, _ = bc.ensure_trvo(probe_out, probe_src, cc=cc)
        os.environ["TRV_CPP_IR"] = "0"
        b1, _ = bc.ensure_trvo(probe_out, probe_src, cc=cc)
    finally:
        if saved is None:
            os.environ.pop("TRV_CPP_IR", None)
        else:
            os.environ["TRV_CPP_IR"] = saved
    check("D ensure_trvo 单轨键下同输入复用（rebuilt→hit→hit）",
          (a1, a2, b1) == ("rebuilt", "hit", "hit"), (a1, a2, b1))

    print("X2 默认直出锁（单轨 HIR）：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
