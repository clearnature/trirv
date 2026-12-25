#!/usr/bin/env python3
"""SPLIT-CC 测试助手：unity 源文本视图与变异落位。

源码扫描测试原先直接读 cc/cc.c；SPLIT-CC 后部分片段在 cc/lex 与 cc/cg 的连续模块里。
read_unity() 按 cc.c 里的引号 include 位置把已迁出的模块原位展开（不展开 standalone 头），
保持与迁前源码相同的物理顺序（注释/代码的出现顺序不变）；write_mutation() 把对展开文本做
的单处替换写回副本树中拥有该片段的真实文件，避免把整份展开文本写进 cc.c 造成重复定义。
"""
import difflib
import os
import re
import shutil

import _bootstrap

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")
# 只展开 SPLIT-CC 从 cc.c 迁出的模块/类型头；standalone 头不在 unity 编译面，不展开。
MODS = (
    "lex/lex_pp.c",
    "fe_c/fe_c.c",
    "cg/trirv_isa.h",
    "cg/be_shared.h",
    "cg/be_cg_types.h",
    "cg/be_cg_state.c",
    "cg/be_cg_record_emit.c",
    "cg/be_cg_eval.c",
    "cg/be_cg_hir.c",
    "hir/hir_loader.h",
    "hir/hir_loader.c",
    "hir/hir_gen.c",
    "opt/opt_pass.c",
    "opt/peephole.c",
    "cg/be_asm.c",
    "cg/be_tvo.c",
    "cg/be_obj.c",
    "cg/be_float.c",
    "cg/be_obj_write.c",
    "driver/be_runtime.c",
    "driver/cc_driver.c",
    "cg/be_link_types.h",
)
EXPAND = set(MODS)
_INC_RE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"\n]+)"')


def _expand(entry=None):
    """返回 [(rel, file_offset, text)] 块列表；拼起来即 unity 源文本视图。"""
    entry = entry or CC_SRC
    base = os.path.dirname(entry)
    chunks = []
    expanded = set()

    def visit(path, rel):
        if path in expanded:
            return
        expanded.add(path)
        with open(path, encoding="utf-8", errors="replace") as fp:
            text = fp.read()
        # 逐行切分，遇到可展开的本地 include 就在该行之后插入被包含文件内容。
        pos = 0
        for m in re.finditer(r"(?m)^[^\n]*\n?", text):
            line = m.group(0)
            if pos < m.start():
                chunks.append((rel, pos, text[pos:m.start()]))
            chunks.append((rel, m.start(), line))
            pos = m.end()
            im = _INC_RE.match(line)
            if im:
                inc = im.group(1)
                # 归一化相对路径：模块文件用 "../opt/..." 或 "be_shared.h" 引项目内文件。
                inc_norm = os.path.normpath(os.path.join(os.path.dirname(rel), inc)).replace(os.sep, "/")
                if inc_norm in EXPAND:
                    q = os.path.normpath(os.path.join(os.path.dirname(path), inc))
                    if os.path.isfile(q):
                        visit(q, os.path.relpath(q, base).replace(os.sep, "/"))
        if pos < len(text):
            chunks.append((rel, pos, text[pos:]))

    visit(entry, "cc.c")
    return chunks


def _parts(entry=None):
    entry = entry or CC_SRC
    base = os.path.dirname(entry)
    out = [("cc.c", entry)]
    for rel in MODS:
        p = os.path.join(base, rel)
        if os.path.isfile(p):
            out.append((rel, p))
    return out


def read_unity(entry=None):
    return "".join(c[2] for c in _expand(entry))


def write_mutation(dstdir, mutated, entry=None, original=None):
    """把 mutated（对 read_unity() 文本做的替换）写回 dstdir 下的拥有文件。

    快路径：单处替换（最常见）用公共前后缀定位，直接落到拥有文件；多处/跨文件替换
    走行级 diff 逐 hunk 落位。每次先按原树重置参与展开的模块文件，保证复用同一副本
    目录的连续变异互不污染。
    """
    chunks = _expand(entry)
    orig = original if original is not None else "".join(c[2] for c in chunks)
    if mutated == orig:
        raise ValueError("mutation 未生效（与原文本相同）")
    spans = []
    at = 0
    for rel, off, text in chunks:
        spans.append((rel, off, text, at, at + len(text)))
        at += len(text)

    def locate(i1, i2):
        for rel, off, text, s, e in spans:
            if s <= i1 and i2 <= e:
                return rel, off, s
        for rel, off, text, s, e in spans:
            if s <= i1 <= e:
                return rel, off, s
        raise ValueError("变异跨文件或越界，无法落位")

    edits = {}
    # 快路径：公共前后缀之间的单块变更
    p = 0
    lim = min(len(orig), len(mutated))
    while p < lim and orig[p] == mutated[p]:
        p += 1
    q = 0
    while q < lim - p and orig[len(orig) - 1 - q] == mutated[len(mutated) - 1 - q]:
        q += 1
    b = len(orig) - q
    frag = mutated[p:len(mutated) - q]
    rel, off, s = locate(p, b)
    if any(c[0] == rel and c[3] <= p and b <= c[4] for c in spans):
        edits.setdefault(rel, []).append((off + (p - s), off + (b - s), frag))
    else:
        # 多处/跨文件：行级 diff
        ol = orig.splitlines(keepends=True)
        ml = mutated.splitlines(keepends=True)
        opos = []
        at = 0
        for ln in ol:
            opos.append(at); at += len(ln)
        sm = difflib.SequenceMatcher(None, ol, ml, autojunk=False)
        for tag, l1, l2, m1, m2 in sm.get_opcodes():
            if tag == "equal":
                continue
            i1 = opos[l1] if l1 < len(opos) else len(orig)
            i2 = opos[l2] if l2 < len(opos) else len(orig)
            rep = "".join(ml[m1:m2])
            rel, off, s = locate(i1, i2)
            edits.setdefault(rel, []).append((off + (i1 - s), off + (i2 - s), rep))
    for rel, path in _parts(entry):
        dst = os.path.join(dstdir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(path, encoding="utf-8", errors="replace") as fp:
            ftext = fp.read()
        for f0, f1, rep in sorted(edits.get(rel, []), reverse=True):
            ftext = ftext[:f0] + rep + ftext[f1:]
        with open(dst, "w", encoding="utf-8") as fp:
            fp.write(ftext)
    return list(edits)


def build_mutated_tree(dstdir, mutated, original=None, entry=None):
    """把原 cc/ 树复制到 dstdir 并写入单处/多处变异；返回可编译的入口路径。"""
    entry = entry or CC_SRC
    shutil.rmtree(dstdir, ignore_errors=True)
    shutil.copytree(os.path.dirname(entry), dstdir)
    write_mutation(dstdir, mutated, entry, original)
    return os.path.join(dstdir, os.path.basename(entry))
