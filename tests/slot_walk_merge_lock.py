#!/usr/bin/env python3
"""W2.4-③a/③b：两个独立 slot walker 撤除并并入既有遍历的源码锁。

  - farith_slot_walk 撤除：节点判据搬进 float_slot_node_need，由 collect_fn_consts 唯一 AST 遍调用
    （collect_consts=0 的 VLA 维度分支也扫槽需求）；gen_func 的 fspill 来自 collect_fn_consts 返回。
  - sret_slot_walk 撤除：sret 缓冲编号（N_CALL / N_COMPOUND）并入 untyped_agg_walk 的同一遍，
    遍历顺序与原 walker 一致；签名参数 int *sret_cur，调用点传 &sret_bytes。
"""
import os
import re
import sys

import _bootstrap
import _ccsrc
ROOT = _bootstrap._R
CC = os.path.join(ROOT, "cc", "cc.c")


def strip_comments(t):
    t = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), t, flags=re.S)
    return re.sub(r"//[^\n]*", "", t)


def scan(text):
    bad = []
    t = strip_comments(text)
    if re.search(r"\bfarith_slot_walk\s*\(", t):
        bad.append("farith_slot_walk 仍被定义/调用")
    if re.search(r"\bsret_slot_walk\s*\(", t):
        bad.append("sret_slot_walk 仍被定义/调用")
    if "static int float_slot_node_need(" not in t:
        bad.append("缺 float_slot_node_need 节点槽需求判据")
    if "static int collect_fn_consts(Node*n,int collect_consts)" not in t:
        bad.append("collect_fn_consts 未改成常量+槽需求合遍")
    if "need=float_slot_node_need(n);" not in t:
        bad.append("collect_fn_consts 未调 float_slot_node_need")
    if "int fslot=collect_fn_consts(f->fx->fbody,1);" not in t:
        bad.append("gen_func 未从 collect_fn_consts 取 fslot")
    if "int fspill = fslot ? TRV_FVAL_CAP*9 : 0;" not in t:
        bad.append("gen_func fspill 未由 fslot 决定")
    if "static void untyped_agg_walk(Node *n, Type *fnret, int line, int *sret_cur, int validate)" not in t:
        bad.append("untyped_agg_walk 缺 sret_cur 合并签名")
    if "untyped_agg_walk(f->fx->fbody,f->fx->ret_adt,0,&sret_bytes,1);" not in t:
        bad.append("gen_func 未在一次 untyped_agg_walk 中累计 sret_bytes")
    if "n->cx->sret_off=*sret_cur;" not in t or "N_COMPOUND:" not in t:
        bad.append("untyped_agg_walk 未承接 N_CALL/N_COMPOUND 的 sret 缓冲编号")
    return bad


def main():
    src = _ccsrc.read_unity(CC)
    bad = scan(src)
    ok = not bad
    for b in bad:
        print("FAIL " + b)
    print("SLOT_WALK_MERGE %s" % ("PASS" if ok else "FAIL"))
    if "--red" in sys.argv:
        mut = src.replace("static int float_slot_node_need(Node*n){",
                          "static int farith_slot_walk(Node*n){")
        hit = bool(scan(mut))
        print(("PASS " if hit else "FAIL ") + "红自证：恢复旧 walker 名必被报出")
        ok = ok and hit
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
