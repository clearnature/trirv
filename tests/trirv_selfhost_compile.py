#!/usr/bin/env python3
"""trirv_cc 自举缺口矩阵（0.1.14，报告模式）。
逐 cpp/c/*.c + cc/trirv_cc.c 用 trirv_cc 编译（缺 main 的文件追加
dummy main 以区分语法面与链接面）；输出 红|绿 + 错误分类基线。
本套件不因红项失败（红是基线）；分类：PP/STATIC/TYPE/ATTR/LINK/OTHER。
"""
import glob
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from _build_cache import HOST_STDCKDINT_INC    # 编译器源码里的 <stdckdint.h>：仓库自带，经 port_host 转发头与 guest 两列同源

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")


def classify(msg):
    m = msg.lower()
    if not msg:
        return "OK"
    if "link error" in m:
        return "LINK"
    if "undeclared identifier" in m or "#" in msg or "macro" in m:
        return "PP"
    if "static" in m:
        return "STATIC"
    if "unsigned" in m or "type" in m:
        return "TYPE"
    if "__attribute__" in msg:
        return "ATTR"
    return "OTHER"


def build_cc(tmp):
    out = os.path.join(tmp, "trirv_cc")
    r = subprocess.run(["gcc", "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-o", out, CC_SRC],
                       capture_output=True, text=True, timeout=300)
    if r.returncode != 0:
        print(f"trirv_cc 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def compile_one(cc, src, tmp):
    text = open(src, errors="replace").read()
    base = os.path.basename(src)
    if base not in ("tricpp.c", "trirv_cc.c"):
        text += "\nint main(void){return 0;}\n"
    cf = os.path.join(tmp, "m.c")
    open(cf, "w").write(text)
    r = subprocess.run([cc, cf, os.path.join(tmp, "m.trv"),
                        "-I", os.path.join(ROOT, "cpp", "c", "port"),
                        "-I", os.path.join(ROOT, "cpp", "c"),
                        # trirv_cc.c 以 #include "trirv_type.c" 内联 Type ADT；
                        # 源码被拷到临时目录后须显式给出其所在目录。
                        "-I", os.path.join(ROOT, "cc")],
                       capture_output=True, text=True, timeout=300)
    msg = (r.stdout + r.stderr).strip().splitlines()
    first = msg[0] if msg else ""
    return r.returncode, classify(first), first[:80]


def main():
    tmp = tempfile.mkdtemp(prefix="selfhost_compile_")
    cc = build_cc(tmp)
    srcs = sorted(glob.glob(os.path.join(ROOT, "cpp", "c", "*.c")))
    srcs.append(os.path.join(ROOT, "cc", "trirv_cc.c"))
    rows = []
    for f in srcs:
        rc, cat, msg = compile_one(cc, f, tmp)
        rows.append((os.path.basename(f), cat, rc, msg))
    syn = sum(1 for r in rows if r[1] in ("OK", "LINK"))
    print(f"selfhost 编译矩阵：语法/代码面 {syn}/{len(rows)} "
          f"（其中纯 LINK {sum(1 for r in rows if r[1]=='LINK')}）；"
          f"RED {len(rows)-syn}")
    for name, cat, rc, msg in rows:
        if cat != "OK":
            print(f"  {name:26s} {cat:6s} {msg}")
    # 基线文档（报告模式）
    out = os.path.join(ROOT, "cpp", "c", "SELFHOST-GAP-MATRIX.md")
    with open(out, "w") as fp:
        fp.write("# trirv_cc 自举缺口矩阵（0.1.16 复跑）\n\n")
        fp.write("> 生成：`python3 tests/trirv_selfhost_compile.py`\n")
        fp.write("> 口径：逐文件编译（缺 main 追加 dummy main；"
                 "LINK=语法通过但跨文件符号未解）\n\n")
        fp.write("| 文件 | 分类 | 首个错误 |\n|---|---|---|\n")
        for name, cat, rc, msg in rows:
            fp.write(f"| `{name}` | {cat} | {msg.replace('|','\\|')} |\n")
        fp.write(f"\n合计：语法/代码面 {syn} / RED {len(rows)-syn}\n")
    print(f"基线写入 {os.path.relpath(out, ROOT)}")
    # 报告模式：不阻断门禁
    sys.exit(0)


if __name__ == "__main__":
    main()
