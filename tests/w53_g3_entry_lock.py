#!/usr/bin/env python3
"""G3 T1.4 入口收口永久防回流锁（单轨 Typed-HIR，ADR adr-no-exceptions-single-hir.md）。

判据：
  C 结构：tricpp.c 默认只走 cpp_ir_emit；无 cpp_lower_legacy.h / trirv_cpp_legacy_text_run /
    force_c / lower_tu_run；cp/cpp_lower_*.c 与 cpp_lower_legacy.h 必须不存在；cpp/tools 活跃源
    不得出现 trirv_cpp_legacy_text_run；cpp_lower.h 不再声明 12 文件 legacy 原型。
  B 行为：默认与显式 TRV_CPP_IR=1 写 .hir、不写 .c、CPPIR 计数；旧 TRV_CPP_IR=0 与 --text
    必须明确报错 `--text / TRV_CPP_IR=0 removed; use default HIR path` 且非零、无产物；
    --help 不含 --text。
  R --red：向 tricpp.c 副本塞回一条 legacy 调用，源码锁必须报出（必红自证）。
用法：python3 tests/w53_g3_entry_lock.py [--red]
"""
import glob
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport

ROOT = _bootstrap._R
REMOVED = "--text / TRV_CPP_IR=0 removed; use default HIR path"


def run(cmd, env=None, timeout=120):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def source_problems(text):
    probs = []
    for needle, what in (
            ("trirv_cpp_legacy_text_run", "legacy 符号 trirv_cpp_legacy_text_run"),
            ("cpp_lower_legacy.h", "legacy 头 cpp_lower_legacy.h"),
            ("force_c", "force_c legacy 分支"),
            ("lower_tu_run", "lower_tu_run legacy 入口"),
            ("legacy_text", "legacy_text 回退判定")):
        if needle in text:
            probs.append("tricpp.c 仍含 " + what)
    if "returncpp_ir_emit(&S,tu,argv[2]);" not in text.replace(" ", ""):
        probs.append("tricpp.c 默认分支未返回 cpp_ir_emit")
    if "--text" in text and "removed" not in text:
        probs.append("tricpp.c 仍接受 --text（无明确 removed 报错）")
    legs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "cpp_lower_*.c")))
    if legs:
        probs.append("仍有 cpp_lower_*.c：%s" % ",".join(os.path.basename(x) for x in legs[:4]))
    if os.path.exists(os.path.join(ROOT, "cpp", "c", "cpp_lower_legacy.h")):
        probs.append("仍有 cpp_lower_legacy.h")
    scan = (glob.glob(os.path.join(ROOT, "cpp", "c", "*.[ch]"))
            + glob.glob(os.path.join(ROOT, "tools", "*.[ch]")))
    for f in scan:
        if os.path.isfile(f):
            t = open(f, encoding="utf-8", errors="replace").read()
            if "trirv_cpp_legacy_text_run" in t:
                probs.append("活跃源码仍含 trirv_cpp_legacy_text_run：%s" % os.path.relpath(f, ROOT))
    return probs


def main():
    red = "--red" in sys.argv[1:]
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-400:]) if detail else ""))

    src_path = os.path.join(ROOT, "cpp", "c", "tricpp.c")
    text = open(src_path, encoding="utf-8", errors="replace").read()
    probs = source_problems(text)
    check("C 入口源码单轨约束（默认 cpp_ir_emit、无 legacy 调用/头/回退）", not probs, "; ".join(probs))
    lh = os.path.join(ROOT, "cpp", "c", "cpp_lower_legacy.h")
    check("C 无 cpp_lower_legacy.h", not os.path.exists(lh))
    legs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "cpp_lower_*.c")))
    check("C 无 cpp_lower_*.c（12 文件已删）", not legs, legs)
    ch = open(os.path.join(ROOT, "cpp", "c", "cpp_lower.h"), encoding="utf-8").read()
    ch_nc = re.sub(r"/\*.*?\*/", "", ch, flags=re.S)
    legacy_sample = ["l_expr", "l_stmt", "l_call", "l_switch_stmt", "lower_tu_run"]
    check("C cpp_lower.h 无 12 文件 legacy 原型", all(not re.search(r"\b%s\s*\(" % f, ch_nc) for f in legacy_sample))

    if red:
        mutated = text + "\nint trirv_cpp_legacy_text_run(Sema *S, Node *tu, const char *out_path);\n"
        rp = source_problems(mutated)
        check("R --red：塞回一条 legacy 调用/声明必被源码锁报出", any("trirv_cpp_legacy_text_run" in p for p in rp), rp)
        print("W53_G3_ENTRY_LOCK --red: %d PASS / %d FAIL" % (ok, bad))
        return 0 if bad == 0 else 1

    tricpp = build_cport()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    src = os.path.join(d, "entry.cpp")
    with open(src, "w", encoding="utf-8") as fp:
        fp.write("int main() { return 0; }\n")
    env0 = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    env1 = dict(env0, TRV_CPP_IR="1")
    envleg = dict(env0, TRV_CPP_IR="0")

    r_def = run([tricpp, src, os.path.join(d, "default.hir")], env=env0)
    check("B 默认路径 rc=0、写 .hir、不写 .c、stderr 有 CPPIR",
          r_def.returncode == 0 and os.path.exists(os.path.join(d, "default.hir"))
          and not os.path.exists(os.path.join(d, "default.c"))
          and re.search(r"^CPPIR fns=1 nodes=", r_def.stderr or "", re.M) is not None,
          (r_def.returncode, (r_def.stderr or "")[-200:]))
    r_one = run([tricpp, src, os.path.join(d, "one.hir")], env=env1)
    check("B 显式 TRV_CPP_IR=1 同默认：CPPIR、仅 .hir、无 .c",
          r_one.returncode == 0 and os.path.exists(os.path.join(d, "one.hir"))
          and not os.path.exists(os.path.join(d, "one.c"))
          and re.search(r"^CPPIR fns=1 nodes=", r_one.stderr or "", re.M) is not None,
          (r_one.returncode, (r_one.stderr or "")[-200:]))
    check("B 默认与 TRV_CPP_IR=1 的 .hir 逐字节相同",
          os.path.exists(os.path.join(d, "default.hir")) and os.path.exists(os.path.join(d, "one.hir"))
          and open(os.path.join(d, "default.hir"), "rb").read() == open(os.path.join(d, "one.hir"), "rb").read())
    for tag, args, env in (
            ("B legacy TRV_CPP_IR=0 明确报错、非零、无产物", [src, os.path.join(d, "leg_env.hir")], envleg),
            ("B legacy --text 明确报错、非零、无产物", ["--text", src, os.path.join(d, "leg_txt.hir")], env0)):
        out = args[-1]
        if os.path.exists(out):
            os.remove(out)
        r = run([tricpp] + args, env=env)
        check(tag, r.returncode != 0 and REMOVED in (r.stderr or "")
              and not os.path.exists(out), (r.returncode, (r.stderr or "")[-180:]))
    r_help = run([tricpp, "--help"], env=env0)
    check("B --help 不含 --text 且列出 output.hir",
          r_help.returncode == 0 and "--text" not in (r_help.stdout or "")
          and "output.hir" in (r_help.stdout or ""), (r_help.stdout or "")[:160])

    print("W53_G3_ENTRY_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
