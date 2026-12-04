#!/usr/bin/env python3
"""cpp_lexer —— Layer 1 词法：C++ 超集 token 流（五层架构，对齐 cpp_lexer.c 规划）。

token = (kind, value, line)：kind ∈ ID/NUM/STR/PUNCT/EOF。
超出子集的构造在此不拦（语法层报错），但注释/空白静默剥离。
"""
KEYWORDS = {
    "class", "struct", "public", "private", "protected", "virtual",
    "int", "char", "void", "bool", "const", "unsigned", "static",
    "return", "if", "else", "while", "for", "new", "delete", "this",
    "namespace", "template", "typename", "try", "catch", "throw", "extern",
    "explicit", "static_cast", "dynamic_cast", "reinterpret_cast",
    "const_cast", "throw", "try", "catch",
    "true", "false", "nullptr", "enum", "operator", "friend",
    "switch", "case", "default", "break", "continue",
}

# 多字标点：长前缀优先匹配（&& 必须先于 &，-> 先于 -）
PUNCTS = [
    "...", "::", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=",
    "&&", "||", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
    "<<=", ">>=",
]
SINGLES = set("+-*/%<>=!&|^~?:.,;()[]{}")


class LexError(Exception):
    pass


def lex(src):
    """C++ 源 → token 流。strip 注释与空白；字符串字面量保底。"""
    toks = []
    i, n, line = 0, len(src), 1
    while i < n:
        c = src[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if c in " \t\r":
            i += 1
            continue
        if src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j
            continue
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            if j < 0:
                raise LexError(f"L{line}: 未闭合块注释")
            line += src.count("\n", i, j)
            i = j + 2
            continue
        if c == '"':
            j = i + 1
            while j < n and src[j] != '"':
                if src[j] == "\\":
                    j += 1
                j += 1
            if j >= n:
                raise LexError(f"L{line}: 未闭合字符串")
            toks.append(("STR", src[i:j + 1], line))
            i = j + 1
            continue
        if c == "'":
            # 2026-12-05 第一档：字符字面量 → CHAR token（VAL=十进制码）。
            # 单字符；转义 \n \t \r \\ \' \" \a \b \f \v \? \xHH \ooo；
            # 多字符字面量诚实拒绝；值域 ≤242（char 在两后端均为 0..242 回绕：
            # 实测 242 可表示、243→0、-1→242；2026-12-05 此前误限 ASCII 126）。
            # 源码里的非 ASCII 字符是 UTF-8 多字节——C 侧逐字节读判多字符，此处同口径。
            j = i + 1
            if j >= n:
                raise LexError(f"L{line}: 未闭合字符字面量")
            if src[j] == "\\":
                j += 1
                if j >= n:
                    raise LexError(f"L{line}: 未闭合字符字面量")
                esc = src[j]
                simple = {"n": 10, "t": 9, "r": 13, "\\": 92, "'": 39, '"': 34,
                          "a": 7, "b": 8, "f": 12, "v": 11, "?": 63}
                if esc in simple:
                    val = simple[esc]
                    j += 1
                elif esc in "01234567":
                    k = j
                    while k < n and src[k] in "01234567" and k - j < 3:
                        k += 1
                    val = int(src[j:k], 8)
                    j = k
                elif esc == "x":
                    k = j + 1
                    while k < n and src[k] in "0123456789abcdefABCDEF":
                        k += 1
                    if k == j + 1:
                        raise LexError(f"L{line}: 字符字面量 \\x 无十六进制位")
                    val = int(src[j + 1:k], 16)
                    j = k
                else:
                    raise LexError(f"L{line}: 未知转义 \\{esc}")
            else:
                if ord(src[j]) >= 128:
                    raise LexError(f"L{line}: 字符字面量须为单字符（多字符=子集外）")
                val = ord(src[j])
                j += 1
            if j >= n or src[j] in "\n\r":       # 行尾未闭合≠多字符（2026-12-05 诊断分流）
                raise LexError(f"L{line}: 未闭合字符字面量")
            if src[j] != "'":
                raise LexError(f"L{line}: 字符字面量须为单字符（多字符=子集外）")
            if val > 242:
                raise LexError(f"L{line}: 字符字面量 {val} 超出 char 值域（0..242）——子集外")
            toks.append(("CHAR", str(val), line))
            i = j + 1
            continue
        if c.isdigit():
            j = i
            while j < n and (src[j].isalnum() or src[j] in "._"):
                j += 1
            toks.append(("NUM", src[i:j], line))
            i = j
            continue
        if c.isalpha() or c == "_":
            j = i
            while j < n and (src[j].isalnum() or src[j] == "_"):
                j += 1
            w = src[i:j]
            toks.append(("KW" if w in KEYWORDS else "ID", w, line))
            i = j
            continue
        for p in PUNCTS:
            if src.startswith(p, i):
                toks.append(("PUNCT", p, line))
                i += len(p)
                break
        else:
            if c in SINGLES:
                toks.append(("PUNCT", c, line))
                i += 1
            else:
                raise LexError(f"L{line}: 非法字符 {c!r}")
    toks.append(("EOF", "", line))
    return toks
