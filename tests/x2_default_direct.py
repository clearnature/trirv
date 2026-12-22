#!/usr/bin/env python3
"""W3.7a X2 默认直出红锁：默认（TRV_CPP_IR 未设）走 Typed-HIR 直出；=0 为 C 文本逃生舱。

判据：
A 默认直出：T1 / T1p / T2 语料默认 tricpp 写 .hir（无 CPPIR 以外产物）且 VM exit == Golden；
  trirv_cc --hir 正常消费；与 TRV_CPP_IR=0 降级 C 轨最终 .trv 逐字节相同。
B 逃生舱：TRV_CPP_IR=0 写降级 C（不出现 CPPIR），两轨 VM exit 相同；显式 =1 与默认一致。
C 越界形态：默认对带异常处理 TU 明确拒绝且不留产物；同一源用 TRV_CPP_IR=0 可降级 C。
D 模式键进内容缓存键：compile_env_key 区分 default/1 与 0；ensure_trvo 同输出路径切换模式
  必须重编（命中测试反向：第二次同模式才 hit），不得吃脏缓存。
"""
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401
import _build_cache as bc
from _frozen_frontend import golden_entries

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CPDIR = os.path.join(ROOT, "cpp", "tests")

# (文件, 类别)：T1 继承 / T1p 模板 / T2 虚函数；均不依赖 libc
CASES = [
    ("test03_inherit.cpp", "T1"),
    ("test41_ctemplate.cpp", "T1p"),
    ("test44_mivirtual.cpp", "T2"),
]
EH_CASE = "test35_eh.cpp"


def env_for(mode):
    env = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    if mode is not None:
        env["TRV_CPP_IR"] = mode
    return env


def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          env=env, timeout=timeout, errors="replace")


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
        c0 = os.path.join(d, kind + "_escape.c")
        trv = os.path.join(d, kind + "_default.trv")
        trv0 = os.path.join(d, kind + "_escape.trv")
        for p in (hir, hir1, c0, trv, trv0):
            if os.path.exists(p):
                os.remove(p)

        r = run([tricpp, rel(src), rel(hir)], env=env_for(None))
        text = open(hir, encoding="utf-8", errors="replace").read() if os.path.exists(hir) else ""
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check("%s %s 默认直出写 .hir 且 CPPIR 非空" % (kind, fn),
              r.returncode == 0 and os.path.exists(hir) and text.startswith("HIR 1\n")
              and cp is not None and int(cp.group(1)) > 0 and int(cp.group(2)) > 0,
              (r.returncode, (r.stderr or "")[-180:], text[:60]))
        check("%s %s 默认不落 C 文本（.c 不存在）" % (kind, fn), not os.path.exists(c0))
        if not os.path.exists(hir):
            continue
        r = run([cc, "--hir", rel(hir), rel(trv)])
        check("%s %s 默认 --hir 消费 rc=0 且 HIRCONS" % (kind, fn),
              r.returncode == 0 and os.path.exists(trv)
              and re.search(r"^HIRCONS fns=\d+ nodes=\d+$", r.stderr or "", re.M) is not None,
              (r.returncode, (r.stderr or "")[-180:]))
        e_def = vm_exit(trv)
        check("%s %s 默认直出 VM exit == Golden（%r）" % (kind, fn, golden),
              e_def == golden, e_def)

        r1 = run([tricpp, rel(src), rel(hir1)], env=env_for("1"))
        b_eq = (os.path.exists(hir1) and open(hir1, "rb").read()
                == open(hir, "rb").read())
        check("%s %s 显式 TRV_CPP_IR=1 与默认 .hir 逐字节相同" % (kind, fn),
              r1.returncode == 0 and b_eq, (r1.returncode, (r1.stderr or "")[-120:]))

        r0 = run([tricpp, rel(src), rel(c0)], env=env_for("0"))
        ctext = open(c0, encoding="utf-8", errors="replace").read() if os.path.exists(c0) else ""
        check("%s %s 逃生舱=0 写 C 文本且无 CPPIR" % (kind, fn),
              r0.returncode == 0 and os.path.exists(c0)
              and "CPPIR" not in (r0.stderr or "")
              and not ctext.startswith("HIR 1\n"),
              (r0.returncode, (r0.stderr or "")[-160:]))
        if os.path.exists(c0):
            r = run([cc, "-I", "cpp/c/port", rel(c0), rel(trv0)])
            check("%s %s 逃生舱 C 文本编译 rc=0" % (kind, fn),
                  r.returncode == 0 and os.path.exists(trv0),
                  (r.returncode, (r.stderr or "")[-160:]))
            if os.path.exists(trv) and os.path.exists(trv0):
                same = open(trv, "rb").read() == open(trv0, "rb").read()
                check("%s %s 默认直出与逃生舱 .trv 逐字节相同" % (kind, fn),
                      same, "%d/%d" % (os.path.getsize(trv), os.path.getsize(trv0)))
                check("%s %s 逃生舱 VM exit == Golden" % (kind, fn),
                      vm_exit(trv0) == golden, vm_exit(trv0))

    # C: 越界/例外形态默认明确拒绝，不留产物；=0 逃生舱能降级
    eh_src = os.path.join(CPDIR, EH_CASE)
    eh_out = os.path.join(d, "eh_default.hir")
    eh_c = os.path.join(d, "eh_escape.c")
    for p in (eh_out, eh_c):
        if os.path.exists(p):
            os.remove(p)
    re_def = run([tricpp, rel(eh_src), rel(eh_out)], env=env_for(None))
    check("C 越界 EH 默认明确拒绝且不留产物",
          re_def.returncode != 0 and not os.path.exists(eh_out),
          (re_def.returncode, (re_def.stderr or "")[-160:]))
    re_esc = run([tricpp, rel(eh_src), rel(eh_c)], env=env_for("0"))
    check("C 越界 EH 逃生舱=0 可降级 C",
          re_esc.returncode == 0 and os.path.exists(eh_c),
          (re_esc.returncode, (re_esc.stderr or "")[-160:]))

    # D: 模式键进内容缓存键 + 脏缓存负例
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
    check("D compile_env_key 区分 TRV_CPP_IR 模式（default==1 != 0）",
          bool(k_def and k_0 and k_1 and k_def == k_1 and k_0 != k_def),
          (k_def, k_0, k_1))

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
    check("D ensure_trvo 模式切换不吃脏缓存（默认 rebuilt→hit；=0 必须 rebuilt）",
          (a1, a2, b1) == ("rebuilt", "hit", "rebuilt"), (a1, a2, b1))

    print("W3.7a X2 默认直出锁：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
