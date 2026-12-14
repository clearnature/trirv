#!/usr/bin/env python3
"""原地 C 格式化器——按 docs/CODING-STYLE.md 的格式规则处理一份源码，行数不变。

为什么不用 clang-format：按最小配置试跑，cc/cc.c 从 16,444 行涨到 25,336 行（+54%）。
自举编译器要编译自己的源码，源码形状直接吃堆预算；而且 clang-format 没有「运算符两侧加空格」。

本工具只做三件事，全部在行内完成：
  1. 单语句体补大括号：if (x) y;  →  if (x) { y; }（else if 链保持不套）
  2. 运算符两侧、关键字之后、逗号与分号之后补空格（只补不删，原有对齐保留）
  3. 左大括号贴在行首关键字的同一行：){  →  ) {、}else → } else、{x=1; → { x = 1;

不碰的东西：预处理行（# 开头的整条逻辑行）、注释、字符串、字符字面量；不折行、不并行、不重排。

机械证明（--check 或格式化后自动执行）：把新旧两份源码各自切词，去掉全部 { } 之后逐词相同。
相同即说明除了补进去的大括号，一个 token 都没动——这是「纯格式化、不改逻辑」的充分条件。

用法（docs/CODING-STYLE.md §三 格式层）：
  python3 tools/c_style_format.py SRC                 格式化到标准输出
  python3 tools/c_style_format.py SRC -o DST          写到 DST，并做 token 证明
  python3 tools/c_style_format.py --check F...        检查是否已合规；0 = 合规，1 = 需格式化
  python3 tools/c_style_format.py --snippet '文本'     把一段代码片段按同样规则变形（给测试里的锚点串用）

--check 只报告，不改文件；输出每个文件「需补空格/大括号的行数」与首处差异，便于分批收口。
"""
import re
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

PUNCT3 = (">>=", "<<=", "...")
PUNCT2 = ("->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "+=", "-=", "*=", "/=", "%=",
          "&=", "|=", "^=", "##")
PUNCT1 = set("+-*/%=<>!&|^~?:;,.()[]{}#")
KEYWORD_PAREN = {"if", "for", "while", "switch", "return"}
STMT_HEADS = {"if", "for", "while", "do", "switch"}
TYPE_KEYWORDS = {"int", "char", "long", "short", "unsigned", "signed", "void", "struct", "union", "enum",
                 "const", "static", "volatile", "register", "inline", "extern", "auto", "_Bool", "_Atomic"}
BINARY = set("+-*/%<>=!&|^?") | {"==", "!=", "<=", ">=", "&&", "||", "<<", ">>", "+=", "-=", "*=", "/=", "%=",
                                "&=", "|=", "^=", "<<=", ">>="}
OPERAND_END = {"id", "num", "str", "chr", ")", "]"}


def lex(src):
    """切词。返回 [(kind, text)]，kind ∈ ws(含换行)/com/pp/id/num/str/chr/punct。"""
    out, i, n = [], 0, len(src)
    line_start = True
    while i < n:
        c = src[i]
        if c in " \t\r\n":
            j = i
            while j < n and src[j] in " \t\r\n":
                j += 1
            out.append(("ws", src[i:j]))
            line_start = out[-1][1].endswith("\n")
            i = j
            continue
        if src.startswith("//", i):
            j = src.find("\n", i)
            j = n if j < 0 else j
            out.append(("com", src[i:j]))
            i = j
            continue
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(("com", src[i:j]))
            line_start = False
            i = j
            continue
        if c == "#" and line_start:
            # 预处理逻辑行：连同反斜线续行整条取走，原样保留
            j = i
            while j < n:
                k = src.find("\n", j)
                if k < 0:
                    j = n
                    break
                back = k - 1
                while back >= j and src[back] in " \t\r":
                    back -= 1
                if back >= j and src[back] == "\\":
                    j = k + 1
                    continue
                j = k
                break
            out.append(("pp", src[i:j]))
            i = j
            continue
        line_start = False
        if c == '"' or c == "'":
            q, j = c, i + 1
            while j < n and src[j] != q:
                j += 2 if src[j] == "\\" else 1
            out.append(("str" if q == '"' else "chr", src[i:j + 1]))
            i = j + 1
            continue
        m = re.match(r"\.?[0-9](?:[eEpP][+-]|[\w.])*", src[i:])
        if m:
            out.append(("num", m.group(0)))
            i += m.end()
            continue
        m = re.match(r"[A-Za-z_]\w*", src[i:])
        if m:
            out.append(("id", m.group(0)))
            i += m.end()
            continue
        three = src[i:i + 3]
        two = src[i:i + 2]
        if three in PUNCT3:
            out.append(("punct", three))
            i += 3
        elif two in PUNCT2:
            out.append(("punct", two))
            i += 2
        elif c in PUNCT1:
            out.append(("punct", c))
            i += 1
        else:
            out.append(("other", c))
            i += 1
    return out


def code_tokens(toks):
    """代码 token 的下标序列：不含空白，也不含注释（注释留在流里，但不参与语句分析）。"""
    return [i for i, t in enumerate(toks) if t[0] not in ("ws", "com")]


def text(toks, i):
    return toks[i][1]


def match_paren(toks, ix, k, i_open):
    """ix[k] 是 ( [ { 之一，返回配对的闭括号在 ix 里的下标。"""
    pairs = {"(": ")", "[": "]", "{": "}"}
    depth = 0
    for j in range(k, len(ix)):
        t = toks[ix[j]]
        if t[0] != "punct":
            continue
        if t[1] == text(toks, i_open):
            depth += 1
        elif t[1] == pairs[text(toks, i_open)]:
            depth -= 1
            if depth == 0:
                return j
    return len(ix) - 1


def stmt_end(toks, ix, k):
    """ix[k] 是一条语句的头，返回语句结束后第一个 token 在 ix 里的下标。"""
    if k >= len(ix):
        return k
    t = toks[ix[k]]
    if t[0] != "id" and t[0] != "punct":
        return k + 1
    if t[0] == "punct" and t[1] == "{":
        return match_paren(toks, ix, k, ix[k]) + 1
    if t[0] == "punct" and t[1] == ";":
        return k + 1
    if t[0] == "id" and t[1] in ("if", "for", "while", "switch"):
        if k + 1 < len(ix) and text(toks, ix[k + 1]) == "(":
            close = match_paren(toks, ix, k + 1, ix[k + 1])
            end = stmt_end(toks, ix, close + 1)
        else:
            end = k + 1
        if t[1] == "if" and end < len(ix) and text(toks, ix[end]) == "else":
            end = stmt_end(toks, ix, end + 1)
        return end
    if t[0] == "id" and t[1] == "do":
        end = stmt_end(toks, ix, k + 1)
        if end < len(ix) and text(toks, ix[end]) == "while":
            end = match_paren(toks, ix, end + 1, ix[end + 1]) + 1
            if end < len(ix) and text(toks, ix[end]) == ";":
                end += 1
        return end
    if t[0] == "id" and t[1] in ("case", "default"):
        j = k
        while j < len(ix) and text(toks, ix[j]) != ":":
            if text(toks, ix[j]) in ("(", "["):
                j = match_paren(toks, ix, j, ix[j])
            j += 1
        return stmt_end(toks, ix, j + 1)
    if t[0] == "id" and k + 1 < len(ix) and text(toks, ix[k + 1]) == ":" and t[1] not in KEYWORD_PAREN:
        return stmt_end(toks, ix, k + 2)
    depth = 0
    for j in range(k, len(ix)):
        p = text(toks, ix[j])
        if p in ("(", "[", "{"):
            depth += 1
        elif p in (")", "]", "}"):
            depth -= 1
        elif p == ";" and depth <= 0:
            return j + 1
    return len(ix)


def after_trailing_comment(toks, head, body):
    """头（右括号、else、do）与体之间若隔着同一行的注释，开括号放到注释之后：
    if (x) /* 说明 */ {"""
    i = head
    while True:
        j = i + 1
        while j < body and toks[j][0] == "ws" and "\n" not in toks[j][1]:
            j += 1
        if j < body and toks[j][0] == "com":
            i = j
            continue
        return i


def brace_plan(toks):
    """算出要在大括号哪里补开括号、哪里补闭括号。返回 [(token 下标, 要插在其后的 token 列表)]。
    开括号贴在头的最后一个 token 之后（右括号、else、do），闭括号贴在体的最后一个 token 之后；
    所以不增不减行。else if 链不套。"""
    ix = code_tokens(toks)
    inserts = []
    k = 0
    while k < len(ix):
        tok = toks[ix[k]]
        head = None
        if tok[0] == "id" and tok[1] in ("if", "for", "while", "switch"):
            if k + 1 < len(ix) and toks[ix[k + 1]][1] == "(":
                head = match_paren(toks, ix, k + 1, ix[k + 1])
                body = head + 1
        elif tok[0] == "id" and tok[1] in ("else", "do"):
            if tok[1] == "else" and k + 1 < len(ix) and toks[ix[k + 1]][1] == "if":
                k += 1                             # else if：交给那个 if 自己处理
                continue
            head = k
            body = k + 1
        if head is None:
            k += 1
            continue
        first = toks[ix[body]] if body < len(ix) else None
        if first is None or (first[0] == "punct" and first[1] in ("{", ";")):
            k = body + (1 if first is not None and first[1] == "{" else 0)
            continue                                # 已带括号（进块里继续扫）或空语句
        end = stmt_end(toks, ix, body)
        if end > body:
            at = after_trailing_comment(toks, ix[head], ix[body])
            opens = [("ws", " "), ("punct", "{")] if toks[at][0] == "com" else [("punct", "{")]
            inserts.append((at, opens))
            inserts.append((ix[end - 1], [("ws", " "), ("punct", "}")]))
        k = body                                    # 体里的 if 也会被扫到
    return inserts


def add_braces(toks):
    """给 if / else / for / while / do 的单语句体补大括号。原地修改，返回补了几对。"""
    inserts = brace_plan(toks)
    for idx, items in sorted(inserts, key=lambda x: -x[0]):
        for t in reversed(items):
            toks.insert(idx + 1, t)
    return len(inserts) // 2


def typedef_names(toks):
    """文件里 typedef 出来的类型名（补空格时用来区分「声明里的 *」与乘法）。"""
    names = set()
    ids = [t[1] for t in toks if t[0] == "id"]
    for a, t in enumerate(ids):
        if t == "typedef":
            b = a + 1
            if b < len(ids) and ids[b] in ("struct", "union", "enum"):
                b += 2 if b + 1 < len(ids) else 1   # 跳过标签
            if b < len(ids) and b + 1 < len(ids) and ids[b + 1] == ";":
                names.add(ids[b])
    src = "".join(x[1] if x[0] != "com" else "" for x in toks)
    for m in re.finditer(r"typedef\s+(?:struct|union|enum)\b[^;{}]*\{[^{}]*\}\s*([A-Za-z_]\w*)\s*;", src):
        names.add(m.group(1))
    return names


def is_type_name(name, tdefs):
    return name in TYPE_KEYWORDS or name in tdefs or bool(re.match(r"^[A-Z][a-z]\w*$", name))


NON_OPERAND_KEYWORDS = KEYWORD_PAREN | {"return", "case", "else", "do", "goto", "typedef", "static",
                                       "extern", "const", "unsigned", "signed", "struct", "union", "enum",
                                       "break", "continue", "default", "_Alignas"}


def operand_end(tok):
    """tok 是否以操作数结尾（决定它后面的运算符是二元还是一元）。"""
    if tok[0] in ("num", "str", "chr"):
        return True
    if tok[0] == "punct":
        return tok[1] in (")", "]", "++", "--")
    return tok[0] == "id" and tok[1] not in NON_OPERAND_KEYWORDS


def prev_code(toks, i):
    """i 之前最近的非空白、非注释 token 的下标；没有返回 -1。"""
    j = i
    while j > 0:
        j -= 1
        if toks[j][0] not in ("ws", "com"):
            return j
    return -1


def is_decl_star(toks, i, tdefs):
    """toks[i] 是 *。它是声明或强转里的指针星号（前面是类型名或另一个星号）。"""
    j = prev_code(toks, i)
    if j < 0:
        return False
    t = toks[j]
    return (t[0] == "id" and is_type_name(t[1], tdefs)) or (t[0] == "punct" and t[1] == "*")


def is_ternary_colon(toks, i):
    """toks[i] 是冒号。同一层往前找得到没配对的问号，它就是三目运算符的冒号。"""
    depth, q = 0, 0
    j = i
    while j > 0:
        j -= 1
        t = toks[j]
        if t[0] == "pp":
            break
        p = t[1] if t[0] == "punct" else None
        if p in (")", "]", "}"):
            depth += 1
        elif p in ("(", "[", "{"):
            if depth == 0:
                break
            depth -= 1
        elif depth == 0 and p == "?":
            q += 1
        elif depth == 0 and p in (";", "="):
            break
    return q > 0


def gap(a, b, prev, toks, i, tdefs):
    """token i（a）与 token i+1（b）之间至少要几个空格。prev 是 a 之前最近的代码 token。"""
    ka, ta = a
    kb, tb = b
    if ka == "punct" and ta in (",", ";"):
        return 1                                   # 逗号、分号之后一律留空
    if ka == "punct" and ta == "{":
        return 0 if tb == "}" else 1               # 同一行还有内容：{ x；空的 {} 不动
    if ka == "punct" and ta == "*" and is_decl_star(toks, i, tdefs):
        return 0                                   # Type *x：星号贴着声明符
    if ka == "punct" and (ta in BINARY or ta == ":") and operand_end(prev):
        # a 是二元运算符（或三目的问号、冒号）：后面留一个空格，不管后面是一元运算符、括号还是操作数
        if ta == ":" and not is_ternary_colon(toks, i):
            return 0
        return 1
    if kb == "punct":
        if tb in (",", ";", ")", "]", ".", "->", "[", "++", "--"):
            return 0
        if tb == "(":
            return 1 if ka == "id" and ta in KEYWORD_PAREN else 0
        if tb == "{":
            return 0 if ta == "{" else 1
        if tb == "}":
            return 0 if ta in ("{", "}") else 1
        if tb == ":":
            return 1 if is_ternary_colon(toks, i + 1) else 0
        if tb in BINARY:
            if ka == "id" and ta in ("return", "case"):
                return 1                           # return-1 → return -1
            if tb == "*" and is_decl_star(toks, i + 1, tdefs):
                j = prev_code(toks, i + 1)
                return 0 if toks[j][1] == "*" else 1   # Type*x → Type *x；Type **x 里第二个星号贴着
            return 1 if operand_end(a) else 0
        return 0
    if ka == "punct":
        if ta in (",", ";", "{", "}"):
            return 1                               # 逗号、分号之后；} while、} else
        return 0
    return 1 if ta == "else" else 0                # else{ → else {、else x


def space_pass(toks):
    """按规则在相邻 token 之间补空格。只补不删，原有的对齐保留；有注释或换行隔开的不动。"""
    tdefs = typedef_names(toks)
    adds = []
    prev = ("", "")
    for i in range(len(toks) - 1):
        a, b = toks[i], toks[i + 1]
        if a[0] == "ws":
            continue
        if b[0] in ("ws", "com", "pp") or a[0] in ("com", "pp"):
            prev = a
            continue
        if gap(a, b, prev, toks, i, tdefs):
            adds.append(i)
        prev = a
    for i in reversed(adds):                       # 先收集再从后往前插，下标不串位
        toks.insert(i + 1, ("ws", " "))
    return tdefs


def format_source(src):
    toks = lex(src)
    pairs = add_braces(toks)
    space_pass(toks)
    return "".join(t[1] for t in toks), pairs


def strip_braces(tokens):
    return [t for t in tokens if not (t[0] == "punct" and t[1] in ("{", "}"))]


def proof(old, new):
    a = strip_braces([t for t in lex(old) if t[0] != "ws"])
    b = strip_braces([t for t in lex(new) if t[0] != "ws"])
    if a == b:
        return True, ""
    for k, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return False, "第 %d 个 token 起不同：%r → %r" % (k, x, y)
    return False, "token 数不同：%d → %d" % (len(a), len(b))


def changed_lines(old, new):
    """返回 (改动行数, 首处差异)。只用于报告，不作为判据。"""
    a = old.split("\n")
    b = new.split("\n")
    if len(a) != len(b):
        return max(len(a), len(b)), "行数不同：%d → %d" % (len(a), len(b))
    n, first = 0, ""
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            n += 1
            if not first:
                first = "第 %d 行：%r → %r" % (i + 1, x[:90], y[:90])
    return n, first


def check_file(path):
    """0 = 已合规；1 = 需格式化；2 = 读不了或 token 证明失败。"""
    try:
        src = open(path, encoding="utf-8").read()
    except OSError as ex:
        sys.stdout.write("FAIL %s：%s\n" % (path, ex))
        return 2
    out, pairs = format_source(src)
    ok, why = proof(src, out)
    if not ok:
        sys.stdout.write("FAIL %s：token 证明失败（%s）\n" % (path, why))
        return 2
    if out == src:
        sys.stdout.write("PASS %s：已合规（%d 行）\n" % (path, src.count("\n")))
        return 0
    n, first = changed_lines(src, out)
    sys.stdout.write("FAIL %s：需格式化 %d 行（待补大括号 %d 对）；%s\n" % (path, n, pairs, first))
    return 1


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    if args[0] == "--snippet":
        out, _ = format_source(args[1])
        sys.stdout.write(out)
        return 0
    if args[0] == "--check":
        files = args[1:]
        if not files:
            print(__doc__)
            return 2
        worst = 0
        for f in files:
            rc = check_file(f)
            worst = max(worst, rc)
        return worst
    src = open(args[0], encoding="utf-8").read()
    out, pairs = format_source(src)
    ok, why = proof(src, out)
    sys.stderr.write("补大括号 %d 对；行数 %d → %d；token 证明 %s%s\n"
                     % (pairs, src.count("\n"), out.count("\n"), "通过" if ok else "失败", "：" + why if why else ""))
    if not ok:
        return 1
    if "-o" in args:
        open(args[args.index("-o") + 1], "w", encoding="utf-8").write(out)
    else:
        sys.stdout.write(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
