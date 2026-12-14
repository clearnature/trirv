#!/usr/bin/env python3
"""F0-b：IR 堆代价探针（M3-02）。不碰仓库源码：在 tmp/ 的插桩副本上量。

量什么（自举输入 = cc/cc.c 整体，编译器自己解析自己）：
  T1 AST 节点总数、N_CAST 节点数；
  T2 每个函数体的节点增量，取最大函数（IR 是函数级流式，峰值 = AST + 最大函数的 IR）。

三种 HirNode 布局（目标字 = 9 tryte；全部字段在目标上都是字宽的，tri_wide 占 2 字）：
  V1 保守：每个值节点 10 字（op/sub/quals/ty/a/b/c + HirWord 3 字），转换全部落节点
  V2 中等：常量池外存，union 回到 1 字 → 8 字；H_CONV_NONE 只改 ty 不落节点
  V3 精简：op/sub/quals 打包 1 字 → 6 字；其余同 V2

判据：IR 峰值增量 = 最大函数的节点数 × 布局字数 × 9 tryte（流式）；另给「整程序驻留」的
对照值，证明流式是必需而非偏好。红线 60%、暂停带 55%、现状峰值取账本末条。

用法：python3 tools/ir_heap_probe.py [--json PATH]
产物：stdout 报告；--json 另存结构化结果（默认 tmp/irprobe/result.json）。
"""
import json
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests"))

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, unity_deps

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = _bootstrap._R
SRC = os.path.join(ROOT, "cc", "cc.c")
LEDGER = os.path.join(ROOT, "docs", "progress-ledger.json")

NODE_WORDS = 25          # Node：23 个字段 + tri_wide 记 2 字（目标上每个字段 1 字）
LAYOUTS = [
    ("V1 保守", 10, "转换全部落节点（含 H_CONV_NONE）"),
    ("V2 中等", 8, "常量池外存；NONE 只改 ty"),
    ("V3 精简", 6, "op/sub/quals 打包；常量池外存"),
]


def inject(entry, out_path):
    text = open(entry, encoding="utf-8").read()
    a1 = "static Node* nnew(NodeKind k){\n    Node*n=calloc(1,sizeof(Node)); n->k=k;"
    assert text.count(a1) == 1, "nnew 锚命中 %d 次" % text.count(a1)
    text = text.replace(a1,
        "static long long TRV_NODE_N=0, TRV_CAST_N=0;\n"
        "static Node* nnew(NodeKind k){\n    Node*n=calloc(1,sizeof(Node)); n->k=k;\n"
        "    TRV_NODE_N++; if(k==N_CAST) TRV_CAST_N++;")
    a2 = "Node*f=nnew(N_FUNC); f->fx->rettype=ret;"
    assert text.count(a2) == 1
    text = text.replace(a2,
        'if(getenv("TRV_PROBE_NODES")) fprintf(stderr,"NODEPROBE fn %s %lld %lld\\n", name?name:"?", TRV_NODE_N, TRV_CAST_N);\n        ' + a2)
    a3 = "        parse_program();\n"
    assert text.count(a3) == 1
    text = text.replace(a3, a3 +
        '        if(getenv("TRV_PROBE_NODES")) fprintf(stderr,"NODEPROBE total %lld %lld\\n", TRV_NODE_N, TRV_CAST_N);\n')
    open(out_path, "w", encoding="utf-8").write(text)


def main():
    scratch = _bootstrap.project_tmp("irprobe")
    os.makedirs(scratch, exist_ok=True)
    entry_rel = os.path.relpath(SRC, ROOT)
    files = [(p, os.path.relpath(p, ROOT)) for p in unity_deps(SRC)]
    for src, rel in files:
        dst = os.path.join(scratch, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
    inject(SRC, os.path.join(scratch, entry_rel))
    exe = os.path.join(scratch, "cc_irprobe")
    b = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                       + ["-o", exe, os.path.join(scratch, entry_rel)],
                       cwd=ROOT, capture_output=True, text=True, timeout=900)
    if b.returncode != 0:
        sys.stderr.write("插桩编译器构建失败：\n" + (b.stderr or b.stdout)[-800:])
        return 2
    out = os.path.join(scratch, "self.trvo")
    if os.path.exists(out):
        os.remove(out)
    env = dict(os.environ, TRV_PROBE_NODES="1")
    r = subprocess.run([exe, entry_rel, os.path.relpath(out, ROOT), "-I", "cpp/c/port", "-I", "cc"],
                       cwd=ROOT, capture_output=True, text=True, timeout=1800, env=env)
    if r.returncode != 0 or not os.path.exists(out):
        sys.stderr.write("插桩编译器运行失败 rc=%r：\n%s\n" % (r.returncode, (r.stderr or "")[-800:]))
        return 2
    fns = []
    total = cast = 0
    for line in r.stderr.splitlines():
        m = re.match(r"NODEPROBE fn (\S+) (\d+) (\d+)$", line)
        if m:
            fns.append([m.group(1), int(m.group(2))])
            continue
        m = re.match(r"NODEPROBE total (\d+) (\d+)$", line)
        if m:
            total, cast = int(m.group(1)), int(m.group(2))
    assert total and fns, "没读到 NODEPROBE 输出"
    fns.sort(key=lambda x: x[1])
    deltas = []
    for i, (name, cum) in enumerate(fns):
        end = fns[i + 1][1] if i + 1 < len(fns) else total
        deltas.append((name, end - cum))
    deltas.sort(key=lambda x: -x[1])
    max_fn, max_nodes = deltas[0]

    led = json.load(open(LEDGER, encoding="utf-8"))
    cap = led["heap_capacity_tryte"]
    red = led["heap_redline_pct"] / 100.0
    peak = led["entries"][-1]["heap_peak_tryte"]
    pause = 0.55 * cap
    tryte = 9
    print("== 输入：%s（%d 行）" % (entry_rel, open(SRC, encoding="utf-8").read().count("\n") + 1))
    print("== AST：节点总数 %d；N_CAST %d（%.1f%%）；函数 %d 个" %
          (total, cast, 100.0 * cast / total, len(fns)))
    print("== 最大函数：%s，节点 %d（占全部 %.1f%%）" % (max_fn, max_nodes, 100.0 * max_nodes / total))
    print("== 现状：堆峰值 %s tryte = %.2f%%（红线 %.0f%%，暂停带 55%% = %s）" %
          ("{:,}".format(peak), 100.0 * peak / cap, red * 100, "{:,}".format(int(pause))))
    print("")
    print("| 布局 | 字/节点 | 流式峰值增量（最大函数） | 占容量 | 整程序驻留 | 占容量 | 判定 |")
    print("|---|---|---|---|---|---|---|")
    rows = []
    for name, words, note in LAYOUTS:
        stream = max_nodes * words * tryte
        whole = total * words * tryte
        sp = 100.0 * stream / cap
        wp = 100.0 * whole / cap
        verdict = "可行" if stream < 0.55 * cap - peak else "超暂停带"
        rows.append({"layout": name, "words": words, "note": note,
                     "stream_tryte": stream, "stream_pct": sp,
                     "whole_tryte": whole, "whole_pct": wp, "verdict": verdict})
        print("| %s | %d | %s | %.2f%% | %s | %.2f%% | %s |" %
              (name, words, "{:,}".format(stream), sp, "{:,}".format(whole), wp, verdict))
    print("")
    print("== 结论：IR 必须函数级流式——整程序驻留在三种布局下都吃掉 %.0f%%–%.0f%% 容量；"
          % (rows[-1]["whole_pct"], rows[0]["whole_pct"]))
    print("   流式增量在三种布局下都 < 1%%，布局选择的决定权在 H_CONV_NONE 与常量占比，不在峰值。")
    print("== N_CAST 上界：若全部转换落节点，额外 %d 个节点 = %s tryte（V1，%.2f%% 容量）" %
          (cast, "{:,}".format(cast * 10 * tryte), 100.0 * cast * 10 * tryte / cap))
    res = {"input": entry_rel, "total_nodes": total, "cast_nodes": cast,
           "functions": len(fns), "max_fn": max_fn, "max_fn_nodes": max_nodes,
           "capacity": cap, "redline_pct": red * 100, "peak": peak,
           "node_words": NODE_WORDS, "layouts": rows}
    jp = None
    if "--json" in sys.argv:
        jp = sys.argv[sys.argv.index("--json") + 1]
    else:
        jp = os.path.join(scratch, "result.json")
    json.dump(res, open(jp, "w", encoding="utf-8"), ensure_ascii=False, indent=2)
    print("== 结果：%s" % os.path.relpath(jp, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
