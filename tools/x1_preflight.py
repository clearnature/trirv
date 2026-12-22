#!/usr/bin/env python3
"""M4 X1 预检：IR 路径对「Golden 正例降级 C」的覆盖率与双轨恒等。

X1 的目标是 IR 直出与 C 文本路径最终产物逐字节相同。直出还没开工，但可以先量
第一条腿：把 77 条正例的降级 C 交给带双轨开关的 C 前端，统计有多少函数已经走
IR 路径（TRV_HIR_EXPR_STATS），并验证两轨产物逐字节相同。这决定 X1 的剩余工作面。

用法：python3 tools/x1_preflight.py [--json PATH]
"""
import hashlib
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests"))
import _bootstrap  # noqa: F401
from _build_cache import build_cport, build_host_cc

ROOT = _bootstrap._R
GOLDEN = os.path.join(ROOT, "tests", "golden", "routeb-449962d.json")


def main():
    doc = json.load(open(GOLDEN, encoding="utf-8"))
    pos = sorted(k for k, v in doc["entries"].items() if v.get("kind") == "positive")
    scratch = _bootstrap.project_tmp("x1_preflight")
    os.makedirs(scratch, exist_ok=True)
    tricpp = build_cport()
    cc = build_host_cc()
    rows = []
    for name in pos:
        src = os.path.join(ROOT, "cpp", "tests", name)
        low = os.path.join(scratch, name.replace(".cpp", ".c"))
        r = subprocess.run([tricpp, src, low], cwd=ROOT, capture_output=True, text=True, env=dict(os.environ, TRV_CPP_IR="0"))
        if r.returncode != 0:
            continue
        outs = {}
        stats = None
        for mode in (0, 1):
            tf = os.path.join(scratch, "%s_%d.trvo" % (name, mode))
            if os.path.exists(tf):
                os.remove(tf)
            env = dict(os.environ, TRV_HIR_EXPR=str(mode))
            if mode == 1:
                env["TRV_HIR_EXPR_STATS"] = "1"
            r = subprocess.run([cc, os.path.relpath(low, ROOT), os.path.relpath(tf, ROOT),
                                "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                               text=True, env=env)
            if r.returncode != 0 or not os.path.exists(tf):
                outs[mode] = None
                continue
            outs[mode] = hashlib.sha256(open(tf, "rb").read()).hexdigest()
            if mode == 1:
                m = re.search(r"^HIRSTATS ir=(\d+) total=(\d+)$", r.stderr, re.M)
                if m:
                    stats = (int(m.group(1)), int(m.group(2)))
        ir, total = stats if stats else (0, 0)
        rows.append({
            "file": name, "ir": ir, "total": total,
            "equal": outs.get(0) is not None and outs.get(0) == outs.get(1),
        })
    tot_f = sum(r["total"] for r in rows)
    tot_ir = sum(r["ir"] for r in rows)
    full = [r for r in rows if r["total"] and r["ir"] == r["total"]]
    part = [r for r in rows if 0 < r["ir"] < r["total"]]
    none = [r for r in rows if r["ir"] == 0]
    bad = [r for r in rows if not r["equal"]]
    print("X1 预检：%d 个降级 C；函数 %d 个，其中 IR 路径 %d（%.1f%%）" %
          (len(rows), tot_f, tot_ir, 100.0 * tot_ir / tot_f if tot_f else 0.0))
    print("文件覆盖：全函数走 IR %d、部分 %d、全回退 %d；两轨不等 %d" %
          (len(full), len(part), len(none), len(bad)))
    print("部分覆盖样例：" + ", ".join("%s(%d/%d)" % (r["file"], r["ir"], r["total"]) for r in part[:6]))
    if "--json" in sys.argv:
        json.dump({"files": len(rows), "funcs": tot_f, "ir_funcs": tot_ir,
                   "full": [r["file"] for r in full], "partial": part, "rows": rows},
                  open(sys.argv[sys.argv.index("--json") + 1], "w"), ensure_ascii=False, indent=1)
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
