#!/usr/bin/env python3
"""X1-T0a 双轨锁（RFC-M4-02）：TRV_CPP_IR=0（C 文本路径）与 TRV_CPP_IR=1（Typed-HIR 直出路径）
最终 .trv 逐字节相同 + 双向防真空计数 + 负例 + 变异红。

覆盖：
  C  楔子 test48_div_zero：mode 0 = tricpp 写 .c → trirv_cc → .trv；mode 1 = tricpp 写 .hir
     （无 .c）→ trirv_cc --hir → .trv；两路最终 .trv 逐字节相同，且 mode 1 退出码与 Golden 一致。
  P  防真空（G-NOT-VACUOUS）：mode 1 的 tricpp stderr 打 CPPIR fns=1 nodes=8（真的产出了 HIR）、
     目录里有 .hir 且没有 .c；trirv_cc --hir 打 HIRCONS fns=1 nodes=8 且读到 HIR 1；mode 0 无 CPPIR。
  N  负例：默认 trirv_cc 喂 .hir 必须非零失败且无 .trv；trirv_cc --hir 喂 .c 必须失败；畸形/未知
     op 的 .hir 必须失败；TRV_CPP_IR=1 喂 T0a 范围外的 C++ 必须非零失败且不留下 .c/.hir（禁止静默回退）。
  M  变异红：在 scratch .hir 副本里改一个 BIN 的 op（ADD→不明）必须失败或产物改变（证明测试不是在
     比较两份相同输入）。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc

ROOT = _bootstrap._R
WEDGE = os.path.join("cpp", "tests", "test48_div_zero.cpp")
WEDGE_EXIT = 136      # Golden 冻结点 449962d：test48_div_zero.cpp exit 136


def run(cmd, env=None, cwd=ROOT, timeout=180):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def vm_exit(trv):
    v = run([os.path.join(ROOT, "vm", "bin", "trirv_vm"), os.path.relpath(trv, ROOT)])
    m = re.search(r"exit=(\d+)", v.stderr)
    return int(m.group(1)) & 0xFF if m else None


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond else ""))

    tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or build_cport()
    cc = os.environ.get("TRV_CPP_IR_CC") or build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)

    # ---- 模式 0：C 文本路径 ----
    c_rel = os.path.join(d, "ir0.c")
    trv0 = os.path.join(d, "ir0.trv")
    for p in (c_rel, trv0):
        if os.path.exists(p):
            os.remove(p)
    env0 = dict(os.environ)
    env0.pop("TRV_CPP_IR", None)
    r = run([tricpp, WEDGE, os.path.relpath(c_rel, ROOT)], env=env0)
    check("C mode 0 tricpp 写 C 文本 rc=0 且有 .c", r.returncode == 0 and os.path.exists(c_rel),
          (r.stderr or "")[-200:])
    check("P mode 0 不出现 CPPIR 计数", "CPPIR" not in (r.stderr or ""), (r.stderr or "")[-120:])
    r = run([cc, "-I", "cpp/c/port", os.path.relpath(c_rel, ROOT), os.path.relpath(trv0, ROOT)])
    check("C mode 0 trirv_cc 编译 rc=0 且有 .trv", r.returncode == 0 and os.path.exists(trv0),
          (r.stderr or "")[-200:])
    e0 = vm_exit(trv0) if os.path.exists(trv0) else None
    check("C mode 0 VM exit == Golden（%d）" % WEDGE_EXIT, e0 == WEDGE_EXIT, "got=%r" % e0)

    # ---- 模式 1：IR 直出路径（TRV_CPP_IR=1）----
    hir_rel = os.path.join(d, "ir1.hir")
    c1_rel = os.path.join(d, "ir1.c")
    trv1 = os.path.join(d, "ir1.trv")
    for p in (hir_rel, c1_rel, trv1):
        if os.path.exists(p):
            os.remove(p)
    env1 = dict(os.environ, TRV_CPP_IR="1")
    r = run([tricpp, WEDGE, os.path.relpath(hir_rel, ROOT)], env=env1)
    check("C mode 1 tricpp 写 .hir rc=0 且有 .hir", r.returncode == 0 and os.path.exists(hir_rel),
          (r.stderr or "")[-200:])
    check("P mode 1 tricpp 输出 CPPIR fns=1 nodes=8（真的产出了节点）",
          re.search(r"^CPPIR fns=1 nodes=8$", r.stderr or "", re.M) is not None,
          (r.stderr or "")[-160:])
    check("P mode 1 tricpp 不留下 C 文本（.c 不存在）", not os.path.exists(c1_rel))
    if os.path.exists(hir_rel):
        ht = open(hir_rel, encoding="utf-8", errors="replace").read()
        check("P mode 1 .hir 是 HIR 1 文本且带 FUNC/ROOT/ENDFUNC",
              ht.startswith("HIR 1\n") and "FUNC main " in ht and "\nROOT " in ht
              and "\nENDFUNC\n" in ht, ht[:120])
        r = run([cc, "--hir", os.path.relpath(hir_rel, ROOT), os.path.relpath(trv1, ROOT)])
        check("C mode 1 trirv_cc --hir 编译 rc=0 且有 .trv", r.returncode == 0 and os.path.exists(trv1),
              (r.stderr or "")[-200:])
        check("P mode 1 trirv_cc --hir 输出 HIRCONS fns=1 nodes=8",
              re.search(r"^HIRCONS fns=1 nodes=8$", r.stderr or "", re.M) is not None,
              (r.stderr or "")[-160:])
        if os.path.exists(trv1) and os.path.exists(trv0):
            same = open(trv0, "rb").read() == open(trv1, "rb").read()
            check("C 两轨最终 .trv 逐字节相同（C 文本路径 vs IR 直出）", same,
                  "size=%d/%d" % (os.path.getsize(trv0), os.path.getsize(trv1)))
        e1 = vm_exit(trv1) if os.path.exists(trv1) else None
        check("C mode 1 VM exit == Golden（%d）" % WEDGE_EXIT, e1 == WEDGE_EXIT, "got=%r" % e1)

    # ---- 负例：入口互斥 / 畸形 / 越界 ----
    # 1) 默认 trirv_cc 喂 .hir 必须失败（无 --hir 不当文本解析器或至少拒绝；若把 HIR 1 当 C 编会报错）
    if os.path.exists(hir_rel):
        bad_trv = os.path.join(d, "neg_default_hir.trv")
        if os.path.exists(bad_trv):
            os.remove(bad_trv)
        # 用含 --hir 的消费者参数形式之外的方式：直接把 .hir 当 C 源喂默认模式。.hir 首行 "HIR 1" 是非法 C。
        r = run([cc, "-I", "cpp/c/port", os.path.relpath(hir_rel, ROOT), os.path.relpath(bad_trv, ROOT)])
        check("N 默认模式喂 .hir 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad_trv), "rc=%r" % r.returncode)
    # 2) --hir 喂 .c 必须失败
    bad2 = os.path.join(d, "neg_hir_c.trv")
    if os.path.exists(c_rel) and os.path.exists(bad2):
        os.remove(bad2)
    if os.path.exists(c_rel):
        r = run([cc, "--hir", os.path.relpath(c_rel, ROOT), os.path.relpath(bad2, ROOT)])
        check("N --hir 喂 .c 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad2), "rc=%r" % r.returncode)
    # 3) 畸形 / 未知 op 的 .hir 必须失败
    if os.path.exists(hir_rel):
        badhir = os.path.join(d, "malformed.hir")
        open(badhir, "w").write("HIR 1\nFUNC main int 0 0 0\nNODE 0 FROBNICATE - int -1 0 -1 -1 -1\nENDFUNC\n")
        bad3 = os.path.join(d, "neg_malformed.trv")
        if os.path.exists(bad3):
            os.remove(bad3)
        r = run([cc, "--hir", os.path.relpath(badhir, ROOT), os.path.relpath(bad3, ROOT)])
        check("N 未知 op 的 .hir 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
        # 4) HIR 版本号错
        open(badhir, "w").write("HIR 9\nFUNC main int 0 0 0\nENDFUNC\n")
        r = run([cc, "--hir", os.path.relpath(badhir, ROOT), os.path.relpath(bad3, ROOT)])
        check("N HIR 版本非 1 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
    # 5) 生产者越界形态：TRV_CPP_IR=1 喂 T0a 范围外的 C++ 必须非零失败且不留产物（禁止静默回退 C 文本）
    wide_cpp = os.path.join(d, "wide.cpp")
    open(wide_cpp, "w").write("int g = 0;\nint main() { g = g + 1; return g; }\n")
    wide_out = os.path.join(d, "wide.c")
    wide_out_hir = os.path.join(d, "wide.hir")
    for p in (wide_out, wide_out_hir):
        if os.path.exists(p):
            os.remove(p)
    r = run([tricpp, os.path.relpath(wide_cpp, ROOT), os.path.relpath(wide_out, ROOT)], env=env1)
    check("N TRV_CPP_IR=1 越界形态非零失败且不写 .c/.hir（禁止静默回退）",
          r.returncode != 0 and not os.path.exists(wide_out) and not os.path.exists(wide_out_hir),
          "rc=%r c=%r hir=%r" % (r.returncode, os.path.exists(wide_out), os.path.exists(wide_out_hir)))
    # 注：trirv_cc 的 --hir 失败时若输出路径已存在旧产物不会被删（写产物在末尾，失败提前 return 1）
    # 6) 校验器真实生效（hir_verify）：把 .hir 里 RETURN 的表达式节点换成非 int（非法类型 token 被加载层拒；
    #    用类型违例：FUNC 返回 int，RETURN 之后改不了——改用 LOCAL 槽号越界/子节点越界，加载层拒）。
    if os.path.exists(hir_rel):
        vt = open(hir_rel, encoding="utf-8", errors="replace").read()
        vt_bad = vt.replace("NODE 5 BIN DIV int", "NODE 5 BIN DIV void")
        open(badhir, "w").write(vt_bad)
        bad6 = os.path.join(d, "neg_verify.trv")
        if os.path.exists(bad6):
            os.remove(bad6)
        r = run([cc, "--hir", os.path.relpath(badhir, ROOT), os.path.relpath(bad6, ROOT)])
        check("N 类型违例 .hir（BIN 结果 void）被 hir_verify/加载层拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad6), "rc=%r" % r.returncode)

    # ---- 变异红：改 .hir 的 op 必须失败或产物改变 ----
    if os.path.exists(hir_rel) and os.path.exists(trv1):
        mtxt = open(hir_rel, encoding="utf-8", errors="replace").read().replace("NODE 5 BIN DIV int", "NODE 5 BIN ADD int")
        mhir = os.path.join(d, "mutant.hir")
        mtrv = os.path.join(d, "mutant.trv")
        open(mhir, "w").write(mtxt)
        if os.path.exists(mtrv):
            os.remove(mtrv)
        r = run([cc, "--hir", os.path.relpath(mhir, ROOT), os.path.relpath(mtrv, ROOT)])
        changed = (r.returncode != 0) or (not os.path.exists(mtrv)) or (open(mtrv, "rb").read() != open(trv1, "rb").read())
        check("M 变异红：.hir 的 BIN DIV→ADD 后产物不同或编译失败（测试非自比）", changed,
              "rc=%r exists=%r" % (r.returncode, os.path.exists(mtrv)))

    passed = sum(rows)
    print("cpp_ir_dual lock (X1-T0a RFC-M4-02): RESULT PASS %d / FAIL %d" % (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
