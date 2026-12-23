#!/usr/bin/env python3
"""HIR 私有编码唯一权威表约束锁（供 hir_dual.py / cpp_ir_dual.py 共用，不新增 PASS 行）。"""
import os

import _bootstrap

ROOT = _bootstrap._R
DOC = os.path.join(ROOT, "docs", "arch", "hir-private-conventions.md")
HIRH = os.path.join(ROOT, "cc", "hir.h")


def problems():
    bad = []
    doc = open(DOC, encoding="utf-8").read()
    hirh = open(HIRH, encoding="utf-8").read()
    if hirh.count("私有编码唯一权威表：docs/arch/hir-private-conventions.md") != 1:
        bad.append("cc/hir.h 缺少单行指向 docs/arch/hir-private-conventions.md（应恰 1 处）")
    for col in ("生产者", "消费者", "语义 / 边界", "断言/锁"):
        if col not in doc:
            bad.append("唯一权威表缺列：%s" % col)
    for tok in ("H_S_COPY", "u.slot=1", "H_BIN", "sub=-1", "sub=-2", "sub=-9", "H_S_STORE", "sub=6"):
        if tok not in doc:
            bad.append("冻结私有编码值缺失：%s" % tok)
    return bad
