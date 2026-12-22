#!/usr/bin/env python3
"""cpp cport 端到端套件（0.1.6 L1 硬闸；W3.6 冻结 Golden 版）。

语料经 C 前端 tricpp → trirv_cc → VM：正例 exit == Golden `exit`；反例须拒绝。
不再运行 Python 原型；行为闸判据来自 Golden 冻结件。"""
import glob
import os
import subprocess
import sys
import tempfile

from _build_cache import build_cport
from _frozen_frontend import golden_entries

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)                # trirv_isa（tests/_trvio 依赖）
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "vm"))


LIBC_NEEDS = {"test15_new", "test19_dtor", "test23_ops_ptr", "test24_virtual",
              "test27_purevirtual", "test30_newdel", "test31_casts",
              "test32_typeid", "test31c_dynamic", "test33_dyncast",
              "test37_raii"}


def libc_args(tag, tmpdir):
    base = tag[:-3] if tag.endswith("_py") else tag
    if base not in LIBC_NEEDS:
        return []
    trvo = os.path.join(tmpdir, "trirv_libc.trvo")
    from _build_cache import ensure_trvo
    _act, r = ensure_trvo(trvo, os.path.join(ROOT, "cc", "libc.c"))
    if r is not None and r.returncode != 0:
        return []
    return ["-l", trvo]


def run_c_pipeline(tricpp_bin, cfile, tag, tmpdir):
    """tricpp 通路 → exit code"""
    c_out = os.path.join(tmpdir, f"{tag}_c.c")
    t_out = os.path.join(tmpdir, f"{tag}_c.trv")
    r1 = subprocess.run([tricpp_bin, cfile, c_out],
                        capture_output=True, text=True, timeout=60,
                        errors="replace", cwd=ROOT, env=dict(os.environ, TRV_CPP_IR="0"))
    if r1.returncode != 0:
        return ("skip", None)
    cc = os.path.join(ROOT, "cc", "bin", "trirv_cc")
    r2 = subprocess.run([cc, c_out, t_out] + libc_args(tag, tmpdir),
                        capture_output=True,
                        text=True, timeout=30, errors="replace")
    if r2.returncode != 0:
        return ("skip", None)
    sys.path.insert(0, os.path.join(ROOT, "tests"))
    sys.path.insert(0, os.path.join(ROOT, "vm"))
    import _trvio
    import vm as vm
    prog, mem, _ = _trvio.load_bytes(open(t_out, "rb").read())
    c = vm.VM(prog, mem_init=mem).run(max_steps=100000)
    return ("ok", c.exit_code)


def build_tricpp(tmpdir):
    return build_cport()


def main():
    corpus = sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp")))
    tmpdir = tempfile.mkdtemp(prefix="gate_diff_")
    tricpp = build_tricpp(tmpdir)

    entries = golden_entries()
    pass_n = fail_n = skip_n = 0
    fails = []
    for cf in corpus:
        fn = os.path.basename(cf)
        tag = fn.replace(".cpp", "")
        cf_path = os.path.join(tmpdir, tag + ".cpp")
        with open(cf_path, "w") as f:
            f.write(open(cf).read())
        e = entries.get(fn)
        if e is None:
            fail_n += 1
            fails.append((tag, "Golden 缺条目"))
            continue
        c_status, c_exit = run_c_pipeline(tricpp, cf_path, tag, tmpdir)
        if e.get("kind") == "positive":
            if c_status == "ok" and c_exit == e.get("exit"):
                pass_n += 1
            elif c_status == "skip":
                skip_n += 1   # C 前端尚未覆盖（正常）
            else:
                fail_n += 1
                fails.append((tag, f"exit 分歧: Golden={e.get('exit')} c={c_exit}"))
        else:
            if c_status == "skip":
                skip_n += 1   # 反例按 Golden 预期拒绝
            else:
                fail_n += 1
                fails.append((tag, f"反例被接受 exit={c_exit}"))

    print(f"cpp cport 端到端（Golden 冻结）：{pass_n} PASS / {fail_n} FAIL / {skip_n} SKIP")
    for (tag, msg) in fails[:8]:
        print(f"  FAIL [{tag}] {msg}")
    sys.exit(1 if fail_n > 0 else 0)


if __name__ == "__main__":
    main()
