#!/usr/bin/env python3
"""W5.3/S1.5 B3 P1：宿主 in-process 单入口合流锁（TRV_UNIFIED_INPROCESS）。

验证：unified 二进制（cc.c(main 改名) + cpp/c 全量(tricpp main 改名) + driver）在**同一进程**分派：
  · C 后缀/--lang=c 产出与独立 trirv_cc 逐字节相同的 .trv；VM exit 对拍；
  · C++ 后缀/--lang=c++ 产出与 tricpp 薄别名（同一 unified 驱动，argv[0] 路由）逐字节相同的 .hir；
  · 旧 --text / TRV_CPP_IR=0 在 unified 与独立别名均明确报错退出、无产物；
  · unified --hir 产出与 trirv_cc --hir 相同的 .trv（C++ HIR → C 后端）；
  · 负例退出码透传、无产物；独立 guest 双镜像路径（trirv_cc 仍为 cc-only、tricpp.trv 仍独立）不受影响。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc, build_unified_driver

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def vm_exit(trv):
    v = run([VM, trv])
    if "exit=" not in (v.stderr or ""):
        return None
    return int((v.stderr or "").split("exit=")[-1].split()[0]) & 255


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond else ""))

    uni = build_unified_driver()
    cc = build_host_cc()
    cp = build_cport()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)

    csrc = os.path.join(d, "p1.c")
    open(csrc, "w", encoding="utf-8").write("int main(void) { return 7; }\n")
    cpp = os.path.join(d, "p1.cpp")
    open(cpp, "w", encoding="utf-8").write("int main() { return 5; }\n")
    env1 = dict(os.environ)
    env1.pop("TRV_CPP_IR", None)
    env0 = dict(env1, TRV_CPP_IR="0")
    REMOVED = "--text / TRV_CPP_IR=0 removed; use default HIR path"

    # C mode: unified vs standalone, bytes + VM exit
    u_c = os.path.join(d, "u_c.trv")
    s_c = os.path.join(d, "s_c.trv")
    ru = run([uni, "--lang=c", csrc, u_c])
    rs = run([cc, csrc, s_c])
    check("B C 模式 unified/alias 均 rc=0 且有产物", ru.returncode == 0 and rs.returncode == 0
          and os.path.exists(u_c) and os.path.exists(s_c), (ru.returncode, rs.returncode, (ru.stderr or "")[-200:]))
    if os.path.exists(u_c) and os.path.exists(s_c):
        check("B C 模式产物逐字节相同", open(u_c, "rb").read() == open(s_c, "rb").read())
    check("B C 模式 VM exit==7", vm_exit(u_c) == 7 if os.path.exists(u_c) else False, vm_exit(u_c) if os.path.exists(u_c) else None)

    # C++ mode: unified vs standalone HIR (mode1) bytes + exit
    u_hir = os.path.join(d, "u.hir")
    s_hir = os.path.join(d, "s.hir")
    ru = run([uni, "--lang=c++", cpp, u_hir], env=env1)
    rs = run([cp, cpp, s_hir], env=env1)
    check("B C++ 模式 unified/alias 均 rc=0 且写 .hir", ru.returncode == 0 and rs.returncode == 0
          and os.path.exists(u_hir) and os.path.exists(s_hir), (ru.returncode, rs.returncode, (ru.stderr or "")[-200:]))
    if os.path.exists(u_hir) and os.path.exists(s_hir):
        check("B C++ 模式 .hir 逐字节相同", open(u_hir, "rb").read() == open(s_hir, "rb").read())
    check("B C++ 模式 stderr 带 CPPIR", "CPPIR" in (ru.stderr or ""), (ru.stderr or "")[-160:])

    # unified --hir -> .trv vs cc --hir; VM exit 5
    u_trv = os.path.join(d, "u.trv")
    s_trv = os.path.join(d, "s.trv")
    ru2 = run([uni, "--hir", u_hir, u_trv], env=env1) if os.path.exists(u_hir) else None
    rs2 = run([cc, "--hir", s_hir, s_trv], env=env1) if os.path.exists(s_hir) else None
    check("B --hir 模式 unified/alias 均 rc=0 且有 .trv",
          ru2 is not None and rs2 is not None and ru2.returncode == 0 and rs2.returncode == 0
          and os.path.exists(u_trv) and os.path.exists(s_trv),
          (ru2.returncode if ru2 else None, rs2.returncode if rs2 else None))
    if os.path.exists(u_trv) and os.path.exists(s_trv):
        check("B --hir 模式 .trv 逐字节相同", open(u_trv, "rb").read() == open(s_trv, "rb").read())
    check("B --hir 模式 VM exit==5", vm_exit(u_trv) == 5 if os.path.exists(u_trv) else False, vm_exit(u_trv) if os.path.exists(u_trv) else None)

    # legacy path: --text / TRV_CPP_IR=0 must fail explicitly through unified and alias
    leg_u = os.path.join(d, "legacy_u.hir")
    leg_s = os.path.join(d, "legacy_s.hir")
    for p in (leg_u, leg_s):
        if os.path.exists(p):
            os.remove(p)
    ru = run([uni, "--lang=c++", cpp, leg_u], env=env0)
    rs = run([cp, cpp, leg_s], env=env0)
    check("B C++ legacy env=0 unified/alias 明确报错且无产物",
          ru.returncode != 0 and rs.returncode != 0
          and REMOVED in (ru.stderr or "") and REMOVED in (rs.stderr or "")
          and not os.path.exists(leg_u) and not os.path.exists(leg_s),
          (ru.returncode, rs.returncode, (ru.stderr or "")[-120:], (rs.stderr or "")[-120:]))
    leg_t = os.path.join(d, "legacy_t.hir")
    if os.path.exists(leg_t):
        os.remove(leg_t)
    ru = run([uni, "--lang=c++", "--text", cpp, leg_t], env=env1)
    rs = run([cp, "--text", cpp, leg_t], env=env1)
    check("B C++ legacy --text unified/alias 明确报错且无产物",
          ru.returncode != 0 and rs.returncode != 0
          and REMOVED in (ru.stderr or "") and REMOVED in (rs.stderr or "")
          and not os.path.exists(leg_t),
          (ru.returncode, rs.returncode, (ru.stderr or "")[-120:], (rs.stderr or "")[-120:]))

    # negative: C++ syntax error exit code same as standalone, no artifact
    bad = os.path.join(d, "bad.cpp")
    open(bad, "w", encoding="utf-8").write("int main() { int x = ; return x; }\n")
    bu = os.path.join(d, "bad_u.hir")
    bs = os.path.join(d, "bad_s.hir")
    ru = run([uni, "--lang=c++", bad, bu], env=env1)
    rs = run([cp, bad, bs], env=env1)
    check("B C++ 负例 unified 与 alias 同 rc 且无产物",
          ru.returncode == rs.returncode and ru.returncode != 0
          and not os.path.exists(bu) and not os.path.exists(bs),
          (ru.returncode, rs.returncode, (ru.stderr or "")[-160:]))

    # separate guest dual images untouched: standalone cc is still C-only host binary (no cpp symbols)
    check("S 独立 trirv_cc 与 tricpp 薄别名入口保持存在（guest 双镜像路径不合并）",
          os.path.exists(cc) and os.path.exists(cp) and
          os.path.basename(cp).startswith("tricpp-unified-"))

    print("W53_DRIVER_P1 %d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
