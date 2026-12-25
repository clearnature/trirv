#!/usr/bin/env python3
"""G3 T1.1 入口收口锁：默认路径只走 Typed-HIR；mode0 仅为 --text / TRV_CPP_IR=0 legacy。

判据：
  C 结构：tricpp.c 默认分支返回 cpp_ir_emit；legacy 分支经唯一 trirv_cpp_legacy_text_run；
    legacy 判定只认 force_c(--text) 或 TRV_CPP_IR=0；cpp_lower.h 不再声明 12 文件 legacy 函数
    （声明只在 cpp_lower_legacy.h）；cpp_lower_*.c 只含 legacy 头。
  B 行为：默认（TRV_CPP_IR 未设）与显式 TRV_CPP_IR=1 写 .hir、不写 .c、stderr 有 CPPIR 计数；
    TRV_CPP_IR=0 与 --text 显式 legacy 写 .c（保留至 T1.4 删除前）；两组产物/计数自洽。
用法：python3 tests/w53_g3_entry_lock.py
"""
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport

ROOT = _bootstrap._R


def run(cmd, env=None, timeout=120):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-400:]) if detail else ""))

    tricpp_src = os.path.join(ROOT, "cpp", "c", "tricpp.c")
    t = open(tricpp_src, encoding="utf-8").read()
    words = t.replace(" ", "")
    check("C tricpp.c 默认路径只返回 cpp_ir_emit 且不直接调用 lower_tu_run",
          "returncpp_ir_emit(&S,tu,argv[2]);" in words
          and "lower_tu_run(" not in t
          and "returntrirv_cpp_legacy_text_run(&S,tu,argv[2]);" in words
          and "legacy_text=" in words
          and 'getenv("TRV_CPP_IR")' in t and '!strcmp(getenv("TRV_CPP_IR"),"0")' in words
          and "force_c" in words)
    lh = open(os.path.join(ROOT, "cpp", "c", "cpp_lower_legacy.h"), encoding="utf-8").read()
    ch = open(os.path.join(ROOT, "cpp", "c", "cpp_lower.h"), encoding="utf-8").read()
    ch_nc = re.sub(r"/\*.*?\*/", "", ch, flags=re.S)
    legacy_sample = ["l_expr", "l_stmt", "l_call", "l_switch_stmt", "lower_tu_run"]
    check("C cpp_lower.h 已无 12 文件 legacy 原型；cpp_lower_legacy.h 持有它们",
          all(re.search(r"\b%s\s*\(" % f, lh) for f in legacy_sample)
          and all(not re.search(r"\b%s\s*\(" % f, ch_nc) for f in legacy_sample))
    # 12 个 legacy .c 都改用 legacy 头
    import glob
    legs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "cpp_lower_*.c")))
    check("C 12 个 cpp_lower_*.c 全部包含 cpp_lower_legacy.h",
          len(legs) == 12 and all('#include "cpp_lower_legacy.h"' in open(f, encoding="utf-8").read() for f in legs),
          len(legs))

    tricpp = build_cport()
    d = _bootstrap.run_dir()
    src = os.path.join(d, "entry.cpp")
    with open(src, "w", encoding="utf-8") as fp:
        fp.write("int main() { return 0; }\n")
    env0 = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    env1 = dict(env0, TRV_CPP_IR="1")
    envleg = dict(env0, TRV_CPP_IR="0")

    def run_mode(tag, args, env):
        hir = os.path.join(d, tag + ".hir")
        cfile = os.path.join(d, tag + ".c")
        for p in (hir, cfile):
            if os.path.exists(p):
                os.remove(p)
        r = run([tricpp] + args + [src, os.path.join(d, tag + ".out")], env=env)
        return r, os.path.exists(hir), os.path.exists(cfile)

    # 默认输出路径按 argv[2] 后缀；默认模式要求 .hir 扩展
    r_def = run([tricpp, src, os.path.join(d, "default.hir")], env=env0)
    check("B 默认路径 rc=0、写 .hir、不写 .c、stderr 有 CPPIR（不经 mode0）",
          r_def.returncode == 0 and os.path.exists(os.path.join(d, "default.hir"))
          and not os.path.exists(os.path.join(d, "default.c"))
          and re.search(r"^CPPIR fns=1 nodes=", r_def.stderr or "", re.M),
          (r_def.returncode, r_def.stderr[-200:]))
    r_one = run([tricpp, src, os.path.join(d, "one.hir")], env=env1)
    check("B 显式 TRV_CPP_IR=1 同默认：CPPIR、仅 .hir、无 .c",
          r_one.returncode == 0 and os.path.exists(os.path.join(d, "one.hir"))
          and not os.path.exists(os.path.join(d, "one.c"))
          and re.search(r"^CPPIR fns=1 nodes=", r_one.stderr or "", re.M),
          (r_one.returncode, r_one.stderr[-200:]))
    r_leg = run([tricpp, src, os.path.join(d, "leg.c")], env=envleg)
    check("B legacy TRV_CPP_IR=0 仍走 mode0 写 .c（无 CPPIR；T1.4 删除前兼容）",
          r_leg.returncode == 0 and os.path.exists(os.path.join(d, "leg.c"))
          and "CPPIR" not in (r_leg.stderr or ""), (r_leg.returncode, r_leg.stderr[-200:]))
    r_txt = run([tricpp, "--text", src, os.path.join(d, "txt.c")], env=env0)
    check("B legacy --text 显式写 .c（无 CPPIR；T1.4 删除前兼容）",
          r_txt.returncode == 0 and os.path.exists(os.path.join(d, "txt.c"))
          and "CPPIR" not in (r_txt.stderr or ""), (r_txt.returncode, r_txt.stderr[-200:]))
    check("B 默认与 TRV_CPP_IR=1 的 .hir 逐字节相同",
          open(os.path.join(d, "default.hir"), "rb").read() == open(os.path.join(d, "one.hir"), "rb").read())
    print("W53_G3_ENTRY_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
