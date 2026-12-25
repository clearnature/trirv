#!/usr/bin/env python3
"""W5.3 SPLIT-2c 过渡门禁：be_asm_obj_view.h 的字段序列必须与真实定义一致。

view 头只服务独立 lint，不能悄悄漂移成第二份状态布局；2c-0 删除 view 前先跑本锁，
删除 view 后本文件随之退役（不再保留双份结构体定义）。--red：临时副本加字段必红。
"""
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
VIEW = os.path.join(ROOT, "cc", "cg", "be_asm_obj_view.h")
PAIRS = (
    ("Global", "cc/cc.c"),
    ("SymState", "cc/cc.c"),
    ("CgState", "cc/cc.c"),
    ("LinkState", "cc/cg/be_asm.c"),
)


def fields(path, name):
    src = open(path, encoding="utf-8").read()
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    src = re.sub(r"//[^\n]*", "", src)
    m = re.search(r"typedef\s+struct(?:\s+\w+)?\s*\{([^{}]*)\}\s*" + re.escape(name) + r"\s*;", src, re.S)
    if not m:
        return None
    out = []
    for decl in m.group(1).split(";"):
        d = " ".join(decl.split())
        if d:
            out.append(d)
    return out


def main():
    bad = []
    for name, rel in PAIRS:
        v = fields(VIEW, name)
        r = fields(os.path.join(ROOT, rel), name)
        if v is None or r is None:
            bad.append("%s: missing view/real definition" % name)
        elif v != r:
            bad.append("%s: view %d fields != real %d fields" % (name, len(v), len(r)))
    if bad:
        for b in bad:
            print("FAIL " + b)
        print("W53_VIEW_DRIFT FAIL")
        return 1
    print("PASS W53_VIEW_DRIFT：Global/SymState/CgState/LinkState 字段序列与真实定义一致")
    if "--red" in sys.argv:
        tmp = os.path.join(ROOT, "tmp", "w53_view_drift_red.h")
        src = open(VIEW, encoding="utf-8").read()
        open(tmp, "w", encoding="utf-8").write(src.replace("int size;", "int size; int extra;", 1))
        got = fields(tmp, "Global")
        os.remove(tmp)
        real = fields(os.path.join(ROOT, "cc/cc.c"), "Global")
        if got == real:
            print("FAIL W53_VIEW_DRIFT_RED：注入字段未改变字段序列")
            return 1
        print("PASS W53_VIEW_DRIFT_RED：注入字段后与真实定义不一致必红")
    return 0


if __name__ == "__main__":
    sys.exit(main())
