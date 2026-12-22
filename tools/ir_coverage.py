#!/usr/bin/env python3
"""M4-07 / X0：把 77 条 Golden 正例的降级 C 过一遍 C 前端，统计 AST 节点种类，
回答「按现有 C++ 子集，IR 需要哪些节点、要不要新增」。

方法（不碰仓库源码）：在 tmp/ 的插桩副本里给 nnew 加按 NodeKind 的计数器，
解析结束后把直方图打到 stderr；逐文件编译降级 C，汇总后按 typed-hir 的节点表映射。

用法：python3 tools/ir_coverage.py [--json PATH]
输出：docs/arch/ir-coverage-x0.md 的表格数据（stdout）与可选 JSON。
"""
import glob
import json
import os
import re
import shutil
import subprocess
import sys

import os as _os
sys.path.insert(0, _os.path.join(_os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))), "tests"))
import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_cport, unity_deps

ROOT = _bootstrap._R
GOLDEN = os.path.join(ROOT, "tests", "golden", "routeb-449962d.json")
CC = os.path.join(ROOT, "cc", "cc.c")

# NodeKind 名 → 它在 IR 里的对应（typed-hir.md 的节点表）
IR_MAP = {
    "N_NUM": "H_CONST", "N_STR": "H_SYM", "N_VAR": "H_SYM / H_FRAME",
    "N_ADDR": "H_ADD", "N_INDEX": "H_ADD + H_LOAD", "N_MEMBER": "H_ADD + H_LOAD",
    "N_DEREF": "H_LOAD", "N_BIN": "H_BIN / H_FBIN / H_ADD / H_SUB / H_ICMP",
    "N_UN": "H_UN / H_FUN", "N_CAST": "H_CONV", "N_CALL": "H_CALL",
    "N_VAARG": "H_VAARG", "N_SIZEOF": "H_CONST", "N_COMPOUND": "H_FRAME + H_S_COPY",
    "N_IF": "H_S_IF + H_S_BRANCH", "N_WHILE": "H_S_LOOP", "N_FOR": "H_S_LOOP",
    "N_DOWHILE": "H_S_LOOP", "N_SWITCH": "H_S_SWITCH", "N_CASE": "H_S_CASE",
    "N_DEFAULT": "H_S_DEFAULT", "N_BREAK": "H_S_BREAK", "N_CONT": "H_S_CONTINUE",
    "N_GOTO": "H_S_GOTO", "N_LABEL": "H_S_TAG", "N_RETURN": "H_S_RETURN",
    "N_BLOCK": "H_S_SEQ", "N_DECL": "H_S_STORE / H_S_ALLOCA", "N_EXPR": "H_S_EVAL",
    "N_INITLIST": "（初始化聚合，Lower 期展开）", "N_FUNC": "HirFunction",
    "N_VASTART": "H_S_VASTART", "N_VAEND": "H_S_VAEND",
}


def enum_names(text):
    end = text.index("} NodeKind;")
    start = text.rindex("enum {", 0, end)
    body = text[start + len("enum {"):end]
    names = []
    for part in body.split(","):
        name = re.sub(r"/\*.*?\*/", "", part, flags=re.S).strip()
        name = name.split("=")[0].strip()
        if name:
            names.append(name)
    return names


def instrument(entry, dst):
    text = open(entry, encoding="utf-8").read()
    a = "static Node* nnew(NodeKind k){\n    Node*n=calloc(1,sizeof(Node)); n->k=k;"
    assert text.count(a) == 1
    text = text.replace(a,
        "static long TRV_CNT[256];\n" + a + "\n    TRV_CNT[(int)k]++;")
    b = "        parse_program();\n"
    assert text.count(b) == 1
    text = text.replace(b, b +
        '        if(getenv("TRV_COUNT_NODES")){ int i; fprintf(stderr,"IRCOUNT");'
        ' for(i=0;i<256;i++) if(TRV_CNT[i]) fprintf(stderr," %d:%ld",i,TRV_CNT[i]);'
        ' fprintf(stderr,"\\n"); }\n')
    open(dst, "w", encoding="utf-8").write(text)


def main():
    scratch = _bootstrap.project_tmp("ir_coverage")
    os.makedirs(scratch, exist_ok=True)
    golden = json.load(open(GOLDEN, encoding="utf-8"))["entries"]
    pos = sorted(k for k, v in golden.items() if v.get("kind") == "positive")

    tricpp = build_cport()
    cdir = os.path.join(scratch, "c")
    os.makedirs(cdir, exist_ok=True)
    lowered = {}
    for name in pos:
        src = os.path.join(ROOT, "cpp", "tests", name)
        dst = os.path.join(cdir, name.replace(".cpp", ".c"))
        r = subprocess.run([tricpp, src, dst], cwd=ROOT, capture_output=True, text=True, env=dict(os.environ, TRV_CPP_IR="0"))
        if r.returncode == 0 and os.path.exists(dst):
            lowered[name] = dst
    print("降级 C：%d / %d 条正例" % (len(lowered), len(pos)))

    src_dir = os.path.join(scratch, "src")
    for src, rel in [(p, os.path.relpath(p, ROOT)) for p in unity_deps(CC)]:
        dst = os.path.join(src_dir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
    entry = os.path.join(src_dir, "cc", "cc.c")
    instrument(CC, entry)
    exe = os.path.join(scratch, "cc_count")
    b = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                       + ["-o", exe, entry], cwd=ROOT, capture_output=True, text=True)
    assert b.returncode == 0, b.stderr[-600:]

    names = enum_names(open(CC, encoding="utf-8").read())
    agg = {}
    files = 0
    for name, path in sorted(lowered.items()):
        out = os.path.join(scratch, os.path.basename(path) + ".trvo")
        r = subprocess.run([exe, os.path.relpath(path, ROOT), os.path.relpath(out, ROOT),
                            "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                           text=True, env=dict(os.environ, TRV_COUNT_NODES="1"))
        m = re.search(r"^IRCOUNT(.*)$", r.stderr, re.M)
        if not m:
            continue
        files += 1
        for tok in m.group(1).split():
            k, n = tok.split(":")
            nm = names[int(k)] if int(k) < len(names) else "K%s" % k
            agg[nm] = agg.get(nm, 0) + int(n)

    print("统计输入：%d 个降级 C 文件" % files)
    print("| AST 节点 | 次数 | IR 对应 |")
    print("|---|---|---|")
    for nm, n in sorted(agg.items(), key=lambda t: -t[1]):
        print("| `%s` | %d | %s |" % (nm, n, IR_MAP.get(nm, "**未映射（需查）**")))
    total = sum(agg.values())
    print("合计 %d 个 AST 节点" % total)
    unknown = [nm for nm in agg if nm not in IR_MAP]
    print("未映射节点：" + (", ".join(unknown) if unknown else "无"))
    if "--json" in sys.argv:
        json.dump({"files": files, "counts": agg}, open(sys.argv[sys.argv.index("--json") + 1], "w"),
                  ensure_ascii=False, indent=1)
    return 0 if not unknown else 1


if __name__ == "__main__":
    sys.exit(main())
