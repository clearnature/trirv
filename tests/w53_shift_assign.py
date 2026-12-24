#!/usr/bin/env python3
"""W5.3/S1.2：A3 shift-assign quirk 修正锁（最长前缀 + 快照仅 1 条迁移 + 两轨语义）。

锁定：
  S 词法：C++ `>>=`/`<<=` 为单 token（`>> =`/`<< =` 回潮必红）；`<<<=` 仍按 `<<` + `<=`；
    `frontend-frozen.json` 144 条 `lexer_sha256` 的 shift-assign 匹配实测 dump（只迁 1 条）。
  B 语义：`x >>= k` / `x <<= k` 经 C 文本路径与 Typed-HIR 直出路径的 .trv 逐字节相同，
    VM 退出码按三值语义计算（18 >> 2 → 2，<< 1 → 6）；IR 直出普通变量语句位置支持移位复合赋值，
    值位置仍诚实拒绝（非零 + 无产物），不静默错编。
"""
import hashlib
import json
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
FROZEN = os.path.join(ROOT, "tests", "golden", "frontend-frozen.json")


def run(cmd, env=None, cwd=ROOT, timeout=180):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def lex_dump(tricpp, src, path):
    with open(path, "w", encoding="utf-8") as fp:
        fp.write(src)
    r = run([tricpp, "selftest-lex", path])
    if r.returncode == 2:
        m = re.search(r"L(\d+):", r.stderr or "")
        return "LEXERROR\x1f" + (m.group(1) if m else "0"), r
    return (r.stdout or "").rstrip("\n"), r


def toks(dump):
    out = []
    for line in dump.splitlines():
        p = line.split("\x1f")
        if len(p) == 3:
            out.append((p[0], p[1]))
    return out


def vm_exit(trv):
    v = run([VM, trv])
    m = re.search(r"exit=(-?\d+)", v.stderr or "")
    return int(m.group(1)) & 0xFF if m else None


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond else ""))

    tricpp = build_cport()
    cc = build_host_cc()
    d = _bootstrap.shared_dir("w53_shift_assign") if hasattr(_bootstrap, "shared_dir") else _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)

    # S1 lexer: >>= / <<= longest prefix; <<<= unchanged
    src = "int main() { int x = 1; x >>= 1; x <<= 2; return x; }\n"
    dump, r = lex_dump(tricpp, src, os.path.join(d, "sa.cpp"))
    ts = toks(dump)
    check("S lexer C++ >>= 为单 token", r.returncode == 0 and ("PUNCT", ">>=") in ts and ("PUNCT", ">>") not in ts, ts)
    check("S lexer C++ <<= 为单 token", r.returncode == 0 and ("PUNCT", "<<=") in ts, ts)
    dump2, r2 = lex_dump(tricpp, "int main() { int x = 1 <<<= 2; }\n", os.path.join(d, "pf.cpp"))
    ts2 = toks(dump2)
    check("S <<<= 仍为 << + <=（前缀探针不受影响）",
          r2.returncode == 0 and ("PUNCT", "<<") in ts2 and ("PUNCT", "<=") in ts2
          and ("PUNCT", "<<<") not in ts2, ts2)

    # S frozen snapshot: shift-assign hash matches actual dump, total 144
    shift_src = "int main(void) { int x = 1; x >>= 1; return x; }"
    sdump, _ = lex_dump(tricpp, shift_src, os.path.join(d, "shift.cpp"))
    got = hashlib.sha256(sdump.encode()).hexdigest()
    frozen = json.load(open(FROZEN, encoding="utf-8"))
    lx = frozen.get("lexer_sha256", {})
    check("S 冻结快照 144 条，shift-assign 匹配新 dump",
          len(lx) == 144 and lx.get("shift-assign") == got,
          "entries=%d want=%s got=%s" % (len(lx), lx.get("shift-assign"), got))

    # B semantics: mode0 vs mode1 byte identity + target ternary semantics
    sem_src = "int main() { int x = 18; x >>= 2; x <<= 1; return x; }\n"
    sp = os.path.join(d, "sem.cpp")
    open(sp, "w", encoding="utf-8").write(sem_src)
    c0, h1, t0, t1 = (os.path.join(d, n) for n in ("sem0.c", "sem1.hir", "sem0.trv", "sem1.trv"))
    for p in (c0, h1, t0, t1):
        if os.path.exists(p):
            os.remove(p)
    env0 = dict(os.environ, TRV_CPP_IR="0")
    env1 = dict(os.environ)
    env1.pop("TRV_CPP_IR", None)
    r0 = run([tricpp, sp, c0], env=env0)
    r1 = run([tricpp, sp, h1], env=env1)
    check("B mode0 tricpp 写 .c rc=0", r0.returncode == 0 and os.path.exists(c0), (r0.stderr or "")[-200:])
    check("B mode1 tricpp 写 .hir rc=0", r1.returncode == 0 and os.path.exists(h1), (r1.stderr or "")[-200:])
    if os.path.exists(c0):
        rc0 = run([cc, "-I", "cpp/c/port", c0, t0])
        check("B mode0 trirv_cc 编译 rc=0", rc0.returncode == 0 and os.path.exists(t0), (rc0.stderr or "")[-200:])
    if os.path.exists(h1):
        rc1 = run([cc, "--hir", h1, t1])
        check("B mode1 trirv_cc --hir 编译 rc=0", rc1.returncode == 0 and os.path.exists(t1), (rc1.stderr or "")[-200:])
    if os.path.exists(t0) and os.path.exists(t1):
        b0, b1 = open(t0, "rb").read(), open(t1, "rb").read()
        check("B 两轨 .trv 逐字节相同", b0 == b1, "size=%d/%d" % (len(b0), len(b1)))
    e0 = vm_exit(t0) if os.path.exists(t0) else None
    e1 = vm_exit(t1) if os.path.exists(t1) else None
    check("B VM 退出码 = 6（18 >>= 2 → 2；<<= 1 → 6）", e0 == 6 and e1 == 6, "mode0=%r mode1=%r" % (e0, e1))

    # B value-position compound shift: IR direct honest reject (no artifact)
    vp = os.path.join(d, "valpos.cpp")
    open(vp, "w", encoding="utf-8").write("int main() { int x = 18; return (x >>= 1); }\n")
    vh = os.path.join(d, "valpos.hir")
    if os.path.exists(vh):
        os.remove(vh)
    rv = run([tricpp, vp, vh], env=env1)
    check("B 值位置复合移位 IR 直出诚实拒收（非零 + 无 .hir）",
          rv.returncode != 0 and not os.path.exists(vh)
          and "形状不在本批直出范围" in (rv.stderr or ""),
          "rc=%d %s" % (rv.returncode, (rv.stderr or "")[-180:]))

    print("W53_SHIFT_ASSIGN %d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
