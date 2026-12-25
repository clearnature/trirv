#!/usr/bin/env python3
"""N-M4-5 musl 兼容层不污染核心（W3.8）。

核心 = 编译器源码单元 cc/cc.c + cc/type.c + cc/arena.c + cc/hir.c + cc/declit.c
（及对应头文件）；兼容层 = cc/musl.c / cc/libc.c / cpp/c/port/port_rt.c /
libc-musl/musl/*.c。边界图与全部接口点见 docs/arch/m4-musl-boundary.md
（MUSL-IF-1 … MUSL-IF-6），本锁只机检其中可静态判定的部分：

  A 核心源码不 include musl/libc-musl/port_tcc/port 路径；
  B 核心源码（去注释/字符串/字符字面量后）不出现 musl 内部符号名；
  C 共享源码方向单向：只有 libc-musl/musl/strtod.c 反向 include 核心的
    ../../cc/declit.c，核心不反向 include 兼容层；
  D 接口锚点与文档六点齐（文件存在、abi.json 可读、文档含 MUSL-IF-1..6）。

--red：向核心副本注入坏 include / musl 内部符号、删共享方向 include，三类变异
必须先真生效再被对应判据报出；基线未变异必须全绿（非恒红）。
"""
import json
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
CORE_C = ("cc/cc.c", "cc/type.c", "cc/arena.c", "cc/hir.c", "cc/declit.c")
CORE_H = ("cc/type.h", "cc/arena.h", "cc/hir.h", "cc/wide.h")
CORE_FILES = CORE_C + CORE_H

MUSL_INTERNAL = frozenset((
    "bn_from_int", "bn_is_zero", "bn_mul_small", "bn_div_small", "bn_sub_one",
    "bn_mul_big", "bn_cmp", "bn_norm", "bn_base_str", "bn_12_str", "bn_3_str",
    "ct_init", "ec_big_init", "ec_isroom", "ec_mul", "ec_div", "ec_copy",
    "ec_setw", "ec_init_zeros", "ec_core", "ec_peek_decpt", "ec_dbg_zeros",
    "ec_dbg_zp", "sd_big_init", "sd_isspace", "sd_low", "sd_match",
    "tri_secs_to_tm", "tri_tm_to_secs", "tri_d2s_t", "tri_pad2",
    "w_coloring_check", "w_ll_cert", "w_bn_product_check", "w_hash_check",
    "msort_int", "msort_wide", "ecvt", "fcvt", "gcvt", "strsignal", "strlcpy",
    "__triv_errno",
))

BAD_INCLUDE = re.compile(r"(libc-musl|musl/|port_tcc|cpp/c/port)(?:[/\"]|$)")
INC_RE = re.compile(r"^\s*#\s*include\s*([<\"])([^>\"]+)[>\"]", re.M)
SHARED = "libc-musl/musl/strtod.c"
SHARED_INCLUDE = "../../cc/declit.c"
DOC = "docs/arch/m4-musl-boundary.md"
ANCHORS = (
    "cc/cc.c", "cc/type.c", "cc/arena.c", "cc/hir.c", "cc/declit.c",
    "cc/musl.c", "cc/libc.c", "cpp/c/port/port_rt.c", SHARED,
    "cpp/c/port/stdio.h", "abi/abi.json", "tests/abi_lock.py",
    "tests/cc_trvo_link.py", "tests/musl_e2e.py", "tests/float_libc_e2e.py",
)

PASS = FAIL = 0


def check(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
        print("  PASS %s" % name)
    else:
        FAIL += 1
        print("  FAIL %s%s" % (name, ("  << " + str(detail)[:240]) if detail else ""))


def strip_c_literals(src):
    """去注释、字符串、字符字面量；复用 unsafe_block_lock 的单遍 C 词法器。

    旧版正则顺序先删注释/字符串、再删字符字面量，会被字面量内的 `/*`、`//` 或字符字面量
    引号打乱配对（与 unsafe_block_lock 旧 strip_source 同源缺陷，2026-12-25 对账一并修）。"""
    from unsafe_block_lock import strip_source
    return strip_source(src)


def audit_core_map(sources):
    """返回 (violations, include_paths, identifiers)。sources: {relpath: text}。"""
    bad = []
    for path, src in sources.items():
        for _q, inc in INC_RE.findall(src):
            if BAD_INCLUDE.search(inc):
                bad.append("%s: forbidden include %s" % (path, inc))
        code = strip_c_literals(src)
        toks = set(re.findall(r"\b[A-Za-z_]\w*\b", code))
        hits = sorted(toks & MUSL_INTERNAL)
        if hits:
            bad.append("%s: musl internal symbols %s" % (path, ",".join(hits)))
        mt = sorted(t for t in toks if "musl" in t.lower())
        if mt:
            bad.append("%s: musl identifier %s" % (path, ",".join(mt)))
    return bad


def shared_core_includes(text):
    """兼容层文件里的核心 include 列表。"""
    return [inc for _q, inc in INC_RE.findall(text)
            if "cc/" in inc.replace("\\", "/") or inc.startswith("../../cc/")]


def main():
    red = "--red" in sys.argv
    sources = {p: open(os.path.join(ROOT, p), encoding="utf-8", errors="replace").read()
               for p in CORE_FILES}
    shared_text = open(os.path.join(ROOT, SHARED), encoding="utf-8", errors="replace").read()

    if red:
        print("  --red 变异自证：")
        base_bad = audit_core_map(sources)
        check("红 基线核心扫描无违规（非恒红）", not base_bad, base_bad)
        m = dict(sources)
        m["cc/cc.c"] = '#include "libc-musl/musl/strtod.c"\n' + m["cc/cc.c"]
        b = audit_core_map(m)
        check("红 注入 musl include 真生效 / 被报出",
              sources["cc/cc.c"] != m["cc/cc.c"] and any("forbidden include" in x for x in b), b)
        m = dict(sources)
        m["cc/cc.c"] = m["cc/cc.c"] + "\nstatic int probe(void){ return bn_from_int(1); }\n"
        b = audit_core_map(m)
        check("红 注入 musl 内部符号真生效 / 被报出",
              any("musl internal symbols" in x for x in b), b)
        mut = shared_text.replace('#include "../../cc/declit.c"', "")
        check("红 删兼容层→核心共享 include 真生效",
              mut != shared_text)
        check("红 共享 include 判据能报缺失",
              shared_core_includes(mut) != [SHARED_INCLUDE], shared_core_includes(mut))
        print("\nmusl 边界锁 --red：%d PASS / %d FAIL" % (PASS, FAIL))
        return 1 if FAIL else 0

    # A/B 核心无污染 + C 共享单向
    bad = audit_core_map(sources)
    check("A 核心源码不 include musl/port 路径（5 源 + 4 头）", not bad, bad)
    check("B 核心源码无 musl 内部符号名", not bad, bad)
    check("C 兼容层只反向 include 核心 cc/declit.c（strtod.c）",
          shared_core_includes(shared_text) == [SHARED_INCLUDE], shared_core_includes(shared_text))

    # D 接口锚点与文档六点
    missing = [p for p in ANCHORS if not os.path.exists(os.path.join(ROOT, p))]
    check("D1 接口锚点文件齐全（核心/兼容层/ABI/套件）", not missing, missing)
    try:
        abi = json.load(open(os.path.join(ROOT, "abi/abi.json"), encoding="utf-8"))
        abi_ok = abi.get("spec") == "STD-TRV-ABI-01"
    except Exception as ex:                       # noqa: BLE001 —— 数据文件读错按 FAIL 记
        abi_ok = False
        abi = repr(ex)
    check("D2 abi/abi.json 可读且 spec=STD-TRV-ABI-01", abi_ok)
    doc = ""
    dp = os.path.join(ROOT, DOC)
    if os.path.exists(dp):
        doc = open(dp, encoding="utf-8", errors="replace").read()
    check("D3 边界图文档存在", bool(doc))
    want_marks = ["MUSL-IF-%d" % i for i in range(1, 7)]
    lost = [m for m in want_marks if m not in doc]
    check("D4 接口点 MUSL-IF-1..6 全部列入图文档", not lost, lost)
    check("D5 文档登记 N-M4-5 与本锁", "N-M4-5" in doc and "musl_boundary_lock.py" in doc)

    print("\nmusl 边界锁：%d PASS / %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
