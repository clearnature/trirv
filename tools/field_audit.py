#!/usr/bin/env python3
"""核心结构体字段读写审计（孤儿治理 L7 的量具，2026-12-08）。

对 cc/cc.c（unity 含 arena.c/type.c）里指定结构体的每个字段，
统计「声明行之外」的全库引用次数（.field 与 ->field 两种形态，含取址 &x.field）：

  - 引用 0 处 = 死字段（僵尸）：只有声明、从未读写——直接进孤儿清单；
  - 引用 1–2 处 = 低引用嫌疑：人工核对是否只写不读（v1 不自动判读）。

用法：python3 tools/field_audit.py [--json]
口径：源码先剥注释与字符串（与 std_lock 的 strip_c 同思路的简化版），避免文档里的
字段名误报；白盒语料（tests/corpus）不在扫描范围——结构体是编译器内部件。
"""
import json
import os
import re
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # 随工具所在树走（worktree 先探后落）
SRC = [ROOT + "/cc/cc.c", ROOT + "/cc/arena.c",
       ROOT + "/cc/arena.h", ROOT + "/cc/type.c", ROOT + "/cc/type.h",
       ROOT + "/cc/lex/lex_pp.c", ROOT + "/cc/cg/trirv_isa.h",
       ROOT + "/cc/cg/be_asm.c", ROOT + "/cc/cg/be_tvo.c", ROOT + "/cc/cg/be_obj.c", ROOT + "/cc/cg/be_float.c",
       ROOT + "/cc/cg/be_obj_write.c", ROOT + "/cc/driver/be_runtime.c", ROOT + "/cc/driver/cc_driver.c", ROOT + "/cc/cg/be_shared.h",
       ROOT + "/cc/cg/be_cg_types.h", ROOT + "/cc/cg/be_link_types.h",
       ROOT + "/cc/cg/be_cg_state.c", ROOT + "/cc/cg/be_cg_record_emit.c",
       ROOT + "/cc/cg/be_cg_eval.c", ROOT + "/cc/cg/be_cg_hir.c",
       ROOT + "/cc/hir/hir_loader.h", ROOT + "/cc/hir/hir_loader.c",
       ROOT + "/cc/hir/hir_gen.c",
       ROOT + "/cc/opt/opt_pass.c", ROOT + "/cc/opt/peephole.c",
       ROOT + "/cc/fe_c/fe_c.c"]

TARGETS = {          # 结构体名 -> 字段清单（手工从定义抄录；结构体演进时同步）
    "Token": ["kind", "numw", "s", "slen", "straddr", "line"],
    "SymEnt": ["name", "kind", "depth", "ty", "adt", "ladt", "uname", "ukind", "udef", "val"],
    "NodeDeclExt": ["dnames", "dtypes", "dinit", "ndecls", "dtypes_adt", "dvla_dims",
                    "dvla_ndims", "is_static"],
    "NodeFuncExt": ["rettype", "ret_adt", "params", "ptypes", "nparams", "variadic",
                    "ptypes_adt", "fbody", "is_static"],
    "NodeCallExt": ["args", "nargs", "sret_off", "argblk", "fty"],
    "NodeListExt": ["items", "nitems"],
    "Global": ["name", "ty", "adt", "addr", "size", "init", "strinit", "weak",
               "align", "data", "ext_size"],
    "LocVar": ["k", "name", "ty", "adt", "off", "spilled", "is_vmt", "is_vla",
               "vla_ndims", "vla_elem", "scope", "reg", "g", "is_static"],
    "InitStep": ["ty", "off", "item"],
    "Desg": ["item", "is_member", "name", "index", "line", "used"],
}


def strip(text):
    """逐字符状态机剥离注释与字符串/字符字面量**内容**——照抄 std_lock 的已验证 strip_c
    （ naive 正则版会被源码里的 '"' 字符字面量打乱配对、吞掉大段代码，实测 0.1 版踩过）。"""
    out = []
    i, n = 0, len(text)
    st = None                      # None | 'lc' | 'bc' | 'str' | 'chr'
    while i < n:
        c = text[i]
        d = text[i + 1] if i + 1 < n else ""
        if st is None:
            if c == "/" and d == "/":
                st = "lc"; out.append("  "); i += 2; continue
            if c == "/" and d == "*":
                st = "bc"; out.append("  "); i += 2; continue
            if c == '"':
                st = "str"; out.append(c); i += 1; continue
            if c == "'":
                st = "chr"; out.append(c); i += 1; continue
            out.append(c); i += 1; continue
        if st == "lc":
            if c == "\n":
                st = None; out.append(c)
            else:
                out.append("\t" if c == "\t" else " ")
            i += 1; continue
        if st == "bc":
            if c == "*" and d == "/":
                st = None; out.append("  "); i += 2; continue
            out.append("\n" if c == "\n" else " "); i += 1; continue
        if c == "\\" and i + 1 < n:
            out.append("  "); i += 2; continue
        if c == "\n":                # 未闭合字面量：交还给正常扫描（行号不漂移）
            st = None; out.append(c); i += 1; continue
        if (st == "str" and c == '"') or (st == "chr" and c == "'"):
            st = None; out.append(c); i += 1; continue
        out.append(" "); i += 1
    return "".join(out)


def main():
    code = "\n".join(strip(open(p).read()) for p in SRC)
    out = {}
    for st, fields in TARGETS.items():
        rows = []
        for f in fields:
            # 成员访问形态（任意接收者）：同名互蹭（他结构体的同名字段）只会多算、
            # 不会漏——死判（=0）保守安全；声明行（"struct X {" 内的 "type name;"）
            # 无 . / -> 前缀，天然不计数。
            n = len(re.findall(r"(?:\.|->)\s*%s\b" % re.escape(f), code))
            rows.append((f, n))
        out[st] = rows
    if "--json" in sys.argv:
        print(json.dumps({k: dict(v) for k, v in out.items()}, ensure_ascii=False, indent=1))
        return 0
    for st, rows in out.items():
        dead = [f for f, n in rows if n == 0]
        low = [f for f, n in rows if 0 < n <= 2]
        print("%-13s 死字段: %s   低引用(<=2): %s" % (
            st, "、".join(dead) if dead else "无",
            "、".join("%s(%d)" % (f, dict(rows)[f]) for f in low) if low else "无"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
