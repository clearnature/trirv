#!/usr/bin/env python3
"""cpp cport 端到端套件（单轨 Typed-HIR；原 W3.6 模式 0 冻结内联 C 文本退役）。

活跃语料 cpp/tests/*.cpp（60 正 + 53 反 = 113）：
  - 正例 tricpp 默认直出 .hir → trirv_cc --hir → VM，exit == Golden `exit`；
  - 反例 tricpp 默认拒绝且无产物，诊断类/码 == Golden。
17 条 EH 正例源码归档 tests/archive/eh/，逐条断言确定性拒收（带异常处理的 TU、无产物）。
不再有静默 skip 分支；不再运行 Python 原型。
"""
import glob
import os
import subprocess
import sys

import _bootstrap
import _trvio
import vm as vm
from _build_cache import build_cport, build_host_cc, ensure_trvo
from _frozen_frontend import golden_entries

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "vm"))


def rel(p):
    return os.path.relpath(p, ROOT)


def run(cmd, timeout=120):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          timeout=timeout, errors="replace",
                          env={k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"})


def main():
    corpus = sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp")))
    tmpdir = _bootstrap.run_dir()
    os.makedirs(tmpdir, exist_ok=True)
    tricpp = build_cport()
    cc = build_host_cc()
    entries = golden_entries()

    libc_tvo = os.path.join(tmpdir, "trirv_libc.trvo")
    act, lr = ensure_trvo(libc_tvo, os.path.join(ROOT, "cc", "libc.c"), cc=cc)
    if lr is not None and lr.returncode != 0:
        print(f"FAIL [libc] {(lr.stderr or '')[:160]}")
        return 1
    libc_link = ["-l", libc_tvo]

    pass_n = fail_n = rej_n = 0
    fails = []
    for cf in corpus:
        fn = os.path.basename(cf)
        tag = fn[:-4]
        e = entries.get(fn)
        if e is None:
            fail_n += 1
            fails.append((tag, "Golden 缺条目"))
            continue
        hir = os.path.join(tmpdir, tag + ".hir")
        trv = os.path.join(tmpdir, tag + ".trv")
        for p in (hir, trv):
            if os.path.exists(p):
                os.remove(p)
        r1 = run([tricpp, rel(cf), rel(hir)])
        if e.get("kind") == "positive":
            if r1.returncode != 0 or not os.path.exists(hir):
                fail_n += 1
                fails.append((tag, f"tricpp rc={r1.returncode} {(r1.stderr or '')[-120:]}"))
                continue
            r2 = run([cc, "--hir", rel(hir), rel(trv)] + (libc_link if e.get("libc") else []))
            if r2.returncode != 0 or not os.path.exists(trv):
                fail_n += 1
                fails.append((tag, f"trirv_cc --hir rc={r2.returncode} {(r2.stderr or '')[-120:]}"))
                continue
            prog, mem, _ = _trvio.load_bytes(open(trv, "rb").read())
            c = vm.VM(prog, mem_init=mem).run(max_steps=100000)
            if c.exit_code == e.get("exit"):
                pass_n += 1
            else:
                fail_n += 1
                fails.append((tag, f"exit 分歧: Golden={e.get('exit')} got={c.exit_code}"))
        else:
            if r1.returncode != 0 and not os.path.exists(hir):
                diag = (r1.stdout or "") + (r1.stderr or "")
                want_err = e.get("error") or ""
                want_code = e.get("code") or ""
                ok = (not want_err or f"[{want_err}]" in diag) and (not want_code or want_code in diag)
                if ok:
                    rej_n += 1
                else:
                    fail_n += 1
                    fails.append((tag, f"反例诊断类/码不符 want={want_err}:{want_code} diag={diag[-120:]}"))
            else:
                fail_n += 1
                fails.append((tag, f"反例被接受 rc={r1.returncode} hir={os.path.exists(hir)}"))

    # 归档 EH 正例：显式拒收，不再 skip
    eh_files = sorted(glob.glob(os.path.join(ROOT, "tests", "archive", "eh", "*.cpp")))
    eh_n = 0
    for cf in eh_files:
        tag = "eh_" + os.path.basename(cf)[:-4]
        hir = os.path.join(tmpdir, tag + ".hir")
        if os.path.exists(hir):
            os.remove(hir)
        r = run([tricpp, rel(cf), rel(hir)])
        if (r.returncode != 0 and not os.path.exists(hir)
                and "带异常处理的 TU" in (r.stderr or "")):
            eh_n += 1
        else:
            fail_n += 1
            fails.append((tag, f"EH 未按 ADR 拒收 rc={r.returncode} {(r.stderr or '')[-120:]}"))

    if len(corpus) != 113 or len(eh_files) != 17:
        fail_n += 1
        fails.append(("corpus-count", f"active={len(corpus)} expected 113, eh={len(eh_files)} expected 17"))
    print(f"cpp cport 端到端（单轨 HIR）：{pass_n} 正例 PASS / {rej_n} 反例 PASS / "
          f"{eh_n} EH 归档拒收 / {fail_n} FAIL / {len(corpus)} 活跃语料")
    for tag, msg in fails[:10]:
        print(f"  FAIL [{tag}] {msg}")
    return 1 if fail_n else 0


if __name__ == "__main__":
    sys.exit(main())
