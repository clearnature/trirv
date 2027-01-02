#!/usr/bin/env python3
"""W5.3/S1.6 B2-b：HIR-only oracle 改绑过渡锁（不经过模式 0 / C 文本路径）。

判据：只用 tricpp 默认模式（TRV_CPP_IR 未设，写 .hir）→ trirv_cc --hir（写 .trv），
全部 348 条冻结 golden（tests/golden/cpp_hir_only_sha.json：C 1 + M 47 + S 12 + Y 288；G3 Step 1 独立冻结面，不再随 cpp_ir_dual_sha.json 改动）的
产物 SHA-256 / 退出码 / 输入源 SHA 必须逐条相等；全程不设 TRV_CPP_IR=0、不写 .c。
这是 legacy cfront 退场前把 oracle 从「两轨相同」改绑到「mode1 冻结 golden」的过渡锁定：
即使模式 0 文本路径将来删除，本套件仍能独立校验 C++ 前端 HIR 直出。
"""
import hashlib
import json
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc, build_unified_driver
from _golden_dual import Golden

import cpp_ir_dual as D

ROOT = _bootstrap._R
CPP_DIR = os.path.join("cpp", "tests")
GOLDEN = os.path.join(ROOT, "tests", "golden", "cpp_hir_only_sha.json")


def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def main():
    tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or build_cport()
    cc = os.environ.get("TRV_CPP_IR_CC") or build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    env1 = dict(os.environ)
    env1.pop("TRV_CPP_IR", None)

    def rel(p):
        return os.path.relpath(p, ROOT)

    golden = json.load(open(GOLDEN, encoding="utf-8"))
    synth = {label: text for label, text, _e, _nf, _nn in D.SYNTH}
    keys = set(golden)
    expected = {"C:test48_div_zero"}
    expected |= {"M:" + src[:-4] for src, _e, _nf, _nn in D.MODULES}
    expected |= {name for name in golden if name.startswith("S:")}
    expected |= {"Y:" + label for label in synth}
    missing = sorted(expected - keys)
    extra = sorted(keys - expected)
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        if not cond:
            print("FAIL " + tag + ("  " + str(detail)[:260] if detail else ""))

    uni = build_unified_driver()
    check("S 宿主 tricpp 为 unified 薄别名（tricpp-unified-* 且内容等于 unified 驱动）",
          os.path.basename(tricpp).startswith("tricpp-unified-") and
          open(tricpp, "rb").read() == open(uni, "rb").read(),
          "tricpp=%s uni=%s" % (os.path.basename(tricpp), os.path.basename(uni)))
    rv = run([tricpp, "--version"])
    check("S 薄别名 --version 路由 tricpp 主入口（rc=0）",
          rv.returncode == 0 and "tricpp " in (rv.stdout or ""),
          (rv.stdout or "") + (rv.stderr or ""))
    rn = run([tricpp])
    check("S 薄别名无参路由 tricpp usage（rc=2，stderr 含 usage: tricpp）",
          rn.returncode == 2 and "usage: tricpp" in (rn.stderr or ""),
          (rn.stderr or "")[-120:])
    check("golden 348 条分类齐全（C 1 + M 47 + S 12 + Y 288）",
          len(golden) == 348 and not missing and not extra and
          sum(k.startswith("M:") for k in keys) == 47 and
          sum(k.startswith("S:") for k in keys) == 12 and
          sum(k.startswith("Y:") for k in keys) == 288,
          "total=%d missing=%s extra=%s" % (len(golden), missing[:3], extra[:3]))

    try:
        LIBS = D.build_libs(cc, d)
        libs_ok = True
    except Exception as ex:  # 运行库构建失败 = 无法覆盖需要链库的输入
        LIBS = []
        libs_ok = False
        check("运行库 .trvo 构建（libc / musl / port_rt）", False, ex)

    G = Golden("cpp_hir_only_sha.json")
    seen = {"C": 0, "M": 0, "S": 0, "Y": 0}
    bad = []
    for key in sorted(keys):
        if key == "C:test48_div_zero":
            srcp = D.WEDGE
            srcb = open(srcp, "rb").read()
        elif key.startswith("M:"):
            stem = key[2:]
            srcp = os.path.join(CPP_DIR, stem + ".cpp")
            srcb = open(srcp, "rb").read()
        elif key.startswith("S:"):
            srcp = os.path.join(CPP_DIR, key[2:])
            srcb = open(srcp, "rb").read()
        elif key.startswith("Y:"):
            srctext = synth.get(key[2:])
            if srctext is None:
                bad.append((key, "SYNTH 源码缺失"))
                continue
            srcb = srctext.encode("utf-8")
            srcp = os.path.join(d, "oracle_synth.cpp")
            open(srcp, "w", encoding="utf-8").write(srctext)
        else:
            bad.append((key, "未知 key 分类"))
            continue
        stem = hashlib.sha256(key.encode("utf-8")).hexdigest()[:16]
        hir = os.path.join(d, "oracle_" + stem + ".hir")
        trv = os.path.join(d, "oracle_" + stem + ".trv")
        c_side = os.path.join(d, "oracle_" + stem + ".c")
        for p in (hir, trv, c_side):
            if os.path.exists(p):
                os.remove(p)
        r = run([tricpp, srcp, rel(hir)], env=env1)
        if r.returncode != 0 or not os.path.exists(hir) or os.path.exists(c_side):
            bad.append((key, "生产者 rc=%r hir=%r c=%r %s" %
                        (r.returncode, os.path.exists(hir), os.path.exists(c_side),
                         (r.stderr or "")[-100:])))
            continue
        if not re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M):
            bad.append((key, "生产者缺 CPPIR 计数"))
            continue
        r2 = run([cc, "--hir", rel(hir), rel(trv)], env=env1)
        if (r2.returncode != 0 or not os.path.exists(trv)) and libs_ok:
            if os.path.exists(trv):
                os.remove(trv)
            r2 = run([cc, "--hir", rel(hir), rel(trv)] + LIBS, env=env1)
        if r2.returncode != 0 or not os.path.exists(trv):
            bad.append((key, "消费者 rc=%r %s" % (r2.returncode, (r2.stderr or "")[-100:])))
            continue
        if not re.search(r"^HIRCONS fns=(\d+) nodes=(\d+)$", r2.stderr or "", re.M):
            bad.append((key, "消费者缺 HIRCONS 计数"))
            continue
        outb = open(trv, "rb").read()
        gok, gwhy = G.check(key, srcb, outb, r2.returncode)
        if not gok:
            bad.append((key, gwhy))
        seen[key.split(":", 1)[0]] += 1
        for p in (hir, trv):
            if os.path.exists(p):
                os.remove(p)

    check("HIR-only 全部 348 条：生产者/消费者成功且 golden 匹配", not bad,
          "; ".join("%s: %s" % b for b in bad[:8]) +
          (" ... 共 %d 条" % len(bad) if len(bad) > 8 else ""))
    check("HIR-only 分类计数 C=1 / M=47 / S=12 / Y=288",
          seen == {"C": 1, "M": 47, "S": 12, "Y": 288}, seen)

    def emit(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond and detail else ""))

    G.report(emit)
    G.save()                                   # 只在 TRV_GOLDEN_RECORD=1 时写回（与 hir_general_c 一致）
    print("W53_HIR_ORACLE %d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
