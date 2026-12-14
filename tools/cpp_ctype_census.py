#!/usr/bin/env python3
"""cpp/c 的 CType 站点普查——M4（C++ 前端迁入共享 Type ADT）的进度尺。

为什么要量：M4 的退出闸门是「CType 切换至统一 Type*、降级 C 文本与 Golden 逐字节恒等」。
切换到哪一步了不能凭感觉，要有一把只降不升的尺子。本工具把 cpp/c 里的类型站点分五类数出来：

  A 构造      ctype_int / ctype_char / ctype_bool / ctype_void / ctype_class / ctype_ref / ctype_ptr
  B 投影与比较 type_name / ctype_copy / ctype_equal / ctype_kind_name / ctype_is_ref
  C 种类常量   CTY_VOID / CTY_INT / CTY_CHAR / CTY_BOOL / CTY_CLASS / CTY_REF / CTY_PTR（CTypeKind 的记号；
               W1a 起由 TY_* 改名而来，旧名不再出现）
  D 字段直取   对 CType 指针的 ->kind / ->is_const / ->pointee / ->name
  E 类型标记   源码里出现类型名 CType 的次数（声明、形参、返回值、sizeof）

计数口径：只数代码，不数注释、字符串与字符字面量；只扫 cpp/c 顶层（port/、port_host/、
port_tcc/ 是三列编译的头文件垫片，不算）；A、B 两类不含定义行与原型行。

D 类是启发式：逐个看「->字段」的基表达式是不是 CType——本函数里声明过的 CType 变量，
或 CType 成员链（x->ty->kind 里的 ty，成员名全文件通用）。基表达式不是以标识符结尾的
（f()->kind 一类）不计；同名标识符在同一个函数里既当 CType 指针又当别的结构时会多计，
所以 D 的绝对值有误差（校准：->pointee 与不限变量的全量计数相同，->is_const 29 对 32）。
本工具的用法是同一把尺子前后对比（基线 → 每批之后），不拿它当精确的语义计数。

用法：python3 tools/cpp_ctype_census.py [--by-file] [--json]
"""
import glob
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

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CPP_DIR = os.path.join(ROOT, "cpp", "c")

CTOR = ["ctype_int", "ctype_char", "ctype_bool", "ctype_void", "ctype_class", "ctype_ref", "ctype_ptr"]
PROJ = ["type_name", "ctype_copy", "ctype_equal", "ctype_kind_name", "ctype_is_ref"]
KIND = ["CTY_VOID", "CTY_INT", "CTY_CHAR", "CTY_BOOL", "CTY_CLASS", "CTY_REF", "CTY_PTR"]
FIELD = ["kind", "is_const", "pointee", "name"]
ACCESS = re.compile(r"->\s*(kind|is_const|pointee|name)\b")
BASE = re.compile(r"([A-Za-z_]\w*)\s*$")


def strip_c(text):
    """去掉注释、字符串与字符字面量，保留换行（行号不变）。"""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == "//":
            j = text.find("\n", i)
            j = n if j < 0 else j
            i = j
        elif two == "/*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * text.count("\n", i, j))
            i = j
        elif c == '"' or c == "'":
            q = c
            j = i + 1
            while j < n and text[j] != q:
                j += 2 if text[j] == "\\" else 1
            # 字面量内容抹掉：'{'、'}' 这类字符字面量会干扰后面的括号配对
            out.append('""' if q == '"' else "' '")
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def blank_decl(code, names):
    """把 names 的定义行与原型行抹成空行（这些行不算调用）。返回处理后的代码与抹掉的条数。"""
    hit = 0

    def repl(m):
        nonlocal hit
        hit += 1
        return "\n" * m.group(0).count("\n")

    # 行首是「类型 名字(…){」或「类型 名字(…);」才算定义 / 原型；`return f(x);` 这类语句行不算
    pat = re.compile(r"^[ \t]*(?!(?:return|if|while|for|switch|else|case|do)\b)(?:static\s+|const\s+)?"
                     r"[A-Za-z_]\w*[ \t\*]+(?:const\s+)?(%s)\s*\([^;{}]*\)\s*(?:\{[^{}\n]*\}?|;)[ \t]*$"
                     % "|".join(names), re.M)
    return pat.sub(repl, code), hit


def ctype_names(text):
    """抽出一段源码里所有「CType *名字」的名字：从每个 CType 处向后扫到同一层的 ; 或 )，
    收 * 后面的标识符。一条声明里带多个声明符（CType *a = f(), *b;）也只算这一处 CType；
    形参表里逗号后面跟的是别的类型的形参（Node *rhs）时，本条 CType 声明到逗号为止。
    返回类型是 CType * 的函数会把自己的函数名也交出来；它不会以「名字->」的形态出现，无害。"""
    names = set()
    for m in re.finditer(r"\bCType\b", text):
        i, depth, j = m.end(), 0, m.end()
        while j < len(text):
            ch = text[j]
            if ch == "(":
                depth += 1
            elif ch == ")":
                if depth == 0:
                    break
                depth -= 1
            elif ch == ";" and depth == 0:
                break
            elif ch == "{":
                break
            elif ch == "," and depth == 0:
                k = j + 1
                while k < len(text) and text[k].isspace():
                    k += 1
                if not text[k:].startswith("*"):
                    break
            j += 1
        names.update(re.findall(r"\*\s*([A-Za-z_]\w*)", text[i:j]))
    return names


def split_functions(code):
    """按顶层函数切分：返回 [(签名 + 函数体)]。签名可以跨行；struct / 枚举 / 全局变量不进任何函数。"""
    spans, depth, start, i, n = [], 0, None, 0, len(code)
    while i < n:
        ch = code[i]
        if ch == "{":
            if depth == 0:
                k = i - 1
                while k >= 0 and code[k].isspace():
                    k -= 1
                start = None
                if k >= 0 and code[k] == ")":
                    # 签名起点：往前找括号外的 ; 或 }
                    s, d = k, 0
                    while s >= 0:
                        c = code[s]
                        if c == ")":
                            d += 1
                        elif c == "(":
                            d -= 1
                        elif d == 0 and (c == ";" or c == "}"):
                            break
                        s -= 1
                    start = s + 1
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0 and start is not None:
                spans.append((start, i + 1))
                start = None
        i += 1
    return [code[a:b] for a, b in spans]


def field_accesses(code, fields):
    """D 类：逐个看「->字段」的基表达式是不是 CType——本函数里声明的 CType 变量，或 CType 成员链。
    每处访问只计一次（t->pointee->kind 是两处：pointee 一次、kind 一次）。"""
    detail = dict.fromkeys(FIELD, 0)
    via_var = via_field = 0
    for fn in split_functions(code):
        local = ctype_names(fn)
        for m in ACCESS.finditer(fn):
            base = BASE.search(fn, 0, m.start())
            if not base:
                continue                      # 基表达式不以标识符结尾（f()->kind 一类）：不计
            ident = base.group(1)
            if fn[:base.start()].rstrip().endswith("->"):
                ok = ident in fields
                via_field += ok
            else:
                ok = ident in local
                via_var += ok
            if ok:
                detail[m.group(1)] += 1
    return via_var, via_field, detail


def census_file(path, fields):
    raw = open(path, encoding="utf-8", errors="replace").read()
    code = strip_c(raw)
    calls, _ = blank_decl(code, CTOR + PROJ)   # 抹掉定义 / 原型行后只剩调用；括号不再配对，只用来数 A、B
    c = {"A": {}, "B": {}, "C": {}, "D": {}, "E": 0}
    for n in CTOR:
        c["A"][n] = len(re.findall(r"\b%s\s*\(" % n, calls))
    for n in PROJ:
        c["B"][n] = len(re.findall(r"\b%s\s*\(" % n, calls))
    for n in KIND:
        c["C"][n] = len(re.findall(r"\b%s\b" % n, code))
    v, f, detail = field_accesses(code, fields)
    c["D"] = dict(detail, var=v, field=f)
    c["E"] = len(re.findall(r"\bCType\b", code))
    return c


def main():
    files = sorted(glob.glob(os.path.join(CPP_DIR, "*.c")) + glob.glob(os.path.join(CPP_DIR, "*.h")))
    stripped = [strip_c(open(p, encoding="utf-8", errors="replace").read()) for p in files]
    # 结构字段里的 CType 指针名全目录通用（x->ty->kind 里的 ty），所以先跨文件收一遍
    fields = set()
    for code in stripped:
        rest = code
        for fn in split_functions(code):
            rest = rest.replace(fn, "\n")
        # struct / union 体内的成员名。原型行只会交出函数名（扫到 ) 为止），形参名进不来
        fields |= ctype_names(rest)
    per = {os.path.relpath(p, CPP_DIR): census_file(p, fields) for p in files}
    tot = {"A": {}, "B": {}, "C": {}, "D": dict.fromkeys(FIELD, 0), "E": 0}
    for c in per.values():
        for k in "ABC":
            for n, v in c[k].items():
                tot[k][n] = tot[k].get(n, 0) + v
        for n in FIELD:
            tot["D"][n] += c["D"][n]
        tot["E"] += c["E"]
    sub = {k: sum(tot[k].values()) for k in "ABCD"}
    grand = sum(sub.values()) + tot["E"]

    if "--json" in sys.argv:
        print(json.dumps({"total": tot, "subtotal": sub, "grand": grand, "files": per},
                         ensure_ascii=False, indent=1))
        return 0
    row = lambda title, d: "%-10s %s  小计 %d" % (title, "  ".join("%s %d" % kv for kv in sorted(d.items(), key=lambda kv: -kv[1])), sum(d.values()))
    print(row("A 构造", tot["A"]))
    print(row("B 投影比较", tot["B"]))
    print(row("C 种类常量", tot["C"]))
    print(row("D 字段直取", {("->" + k): v for k, v in tot["D"].items()}))
    print("%-10s %d" % ("E 类型标记", tot["E"]))
    size = lambda c: sum(sum(c[k].values()) for k in "ABC") + sum(c["D"][k] for k in FIELD) + c["E"]
    used = [f for f, c in per.items() if size(c)]
    print("含站点的文件 %d / %d；合计 %d" % (len(used), len(per), grand))
    if "--by-file" in sys.argv:
        for f, c in sorted(per.items(), key=lambda kv: -size(kv[1])):
            n = sum(sum(c[k].values()) for k in "ABC") + sum(c["D"][k] for k in FIELD) + c["E"]
            if n:
                d = sum(c["D"][k] for k in FIELD)
                print("%5d  %-28s A%d B%d C%d D%d E%d" % (n, f, sum(c["A"].values()), sum(c["B"].values()),
                                                         sum(c["C"].values()), d, c["E"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
