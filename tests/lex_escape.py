#!/usr/bin/env python3
"""DEF-LEX-ESCAPE-01（矩阵 #107）的三列红锁（2026-12-21）。

背景：trirv_cc 的词法层（cc/cc.c）解字面量里的转义序列只认一小部分——字符串字面量只认 \\n \\t \\r \\0，字符字面量多认
\\\\ 与 \\'；别的转义一律取反斜杠后面那个字符本身，不给任何诊断。于是：
  · 字符串里 "\\x41" 是三个字符 x 4 1、"\\101" 是 1 0 1、"\\a" "\\b" "\\f" "\\v" 是 a b f v——值静默错（宿主 65 / 65 / 7 8 12 11）；
    sizeof 也跟着错（sizeof("\\x41\\102") 目标 7、宿主 3）；
  · 字符字面量里 '\\a' '\\v' 同样静默错（97 / 118）；'\\x41' '\\101' 因为多出字符撞上「expect ';'」才是响亮拒收。
词法层在两条编译路径（模式 0 / IR 路径）的上游，所以两条路同错；C++ 前端（cpp/c/cpp_lexer.c）自己的字符字面量处理是完整的，
但字符串是原文透传给 trirv_cc，C++ 程序的字符串转义同样中招。排雷时定性为静默错编（2026-12-21），按「任一静默错编先修」插在 S5 之前。

修法：词法层两个字面量分支共用一个转义解码助手——简单转义 \\a \\b \\f \\n \\r \\t \\v \\\\ \\' \\" \\?，八进制 1–3 位，
\\x 后全部十六进制位；别的字符仍取该字符本身（与宿主「未知转义序列」告警后的取值一致）。值按无符号字节（0..255）交给原有的
落字节路径——目标上 char 是一个 tryte，字符串里 ≥ 243 的原始字节本来就按 mod 243 落，解出的值走同一条路（越界形态不与宿主对拍）。

矩阵：字符串 20 格（十六进制 2 位 / 大写 / 后随非十六进制字符 / 一字节上限 / 两个字节 / 求和；八进制 1–3 位 / 后随数字 8；
\\a \\b \\f \\v；一个串里全部十三种转义的字节数与字节和；sizeof；全局数组初始化；比较；以 0x7f 为止的扫描循环）+
字符字面量 13 格（\\x 两位、\\x7e、\\101、\\7、\\a \\b \\f \\v、\\?、\\"、switch 的 case 标签、与字符串里的同值比较、
字符数组初始化）+ 14 个对照格（今天就是对的四对简单转义与 \\\\ \\' \\"、普通字符、未知转义 \\d 取字符本身）。
三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）。

  A  三列值：两轨各编出产物并跑完；模式 0 = 宿主；IR 路径 = 模式 0；模式 0 = 手算期望（宿主 = 手算期望另记）。

读数：修前（cc.c sha16 7cc77d249708e190，#110 修后的 HEAD）172 PASS / 68 FAIL（约 7 秒）——34 个形态格里 31 个红：25 个静默错值、
6 个响亮拒收（字符字面量里的 '\x41' '\x7e' '\101' 与用到它们的 switch 标签、比较、字符数组初始化：`expect ';'`），
14 个对照格全绿；修后 240 / 0（约 7 秒）；--red 五变异 6 / 0（约 90 秒）。

--red（修复落地后才有意义；锚是修复落地后的文本）：括号里是实测的 A 段读数，全绿时是 240 / 0）：① 简单转义表丢掉 \v → A 段红（232 / 8）；② 八进制按十进制累积 →
A 段红（224 / 16）；③ 十六进制只取一位就停 → A 段红（201 / 39）；④ 字符串字面量分支不走共用助手 → 字符串格红（192 / 48）；
⑤ 字符字面量分支不走共用助手 → 字符格红（204 / 36）。
用法：python3 tests/lex_escape.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, vm_exit)

# 字符串字面量里的转义：(名, f 的函数体, 手算期望退出码)。源文本一律用原始字符串，反斜杠照 C 源写
STR = [
    ("hex_two", r'return "\x41"[0];', 65),
    ("hex_upper", r'return "\x4A"[0];', 74),
    ("hex_then_nonhex", r'const char *s = "\x41z"; return s[0] + (s[1] == 122) * 100;', 165),
    ("hex_one_byte_max", r'return "\x7f"[0];', 127),
    ("hex_two_bytes", r'const char *s = "\x01\x7e"; return s[0] + s[1];', 127),
    ("hex_in_sum", r'const char *s = "\x01\x02\x03"; return s[0] + s[1] + s[2] + s[3];', 6),
    ("oct_three", r'return "\101"[0];', 65),
    ("oct_one", r'return "\7"[0];', 7),
    ("oct_two", r'return "\12"[0];', 10),
    ("oct_three_then_digit", r'const char *s = "\1018"; return s[0] + (s[1] == 56) * 100;', 165),
    ("alert", r'return "\a"[0];', 7),
    ("backspace", r'return "\b"[0];', 8),
    ("formfeed", r'return "\f"[0];', 12),
    ("vtab", r'return "\v"[0];', 11),
    ("all_fourteen_len", r'static const char s[] = "A\n\x42\t\103\r\b\f\v\a\\\"\'\?z"; return (int)sizeof(s) - 1;', 15),
    ("all_fourteen_sum", r'static const char s[] = "A\n\x42\t\103\r\b\f\v\a\\\"\'\?z"; int i, t = 0; for (i = 0; s[i]; i++) t += s[i]; return t % 200;', 18),
    ("sizeof_hex_oct", r'return (int)sizeof("\x41\102");', 3),
    ("sizeof_ctrl", r'return (int)sizeof("\a\b\f\v");', 5),
    ("global_init", r'static char g[] = "\x41\101"; return g[0] + g[1];', 130),
    ("compare", r'const char *s = "\x41"; return (*s == 0x41) + ("A"[0] == s[0]) * 2;', 3),
    ("scan_loop", r'const char *s = "ab\x7fg"; int i; for (i = 0; s[i] != 0x7f; i++) ; return i;', 2),
]
# 字符字面量里的转义
CHR = [
    ("ch_hex", r"return '\x41';", 65),
    ("ch_hex_7e", r"return '\x7e';", 126),
    ("ch_oct", r"return '\101';", 65),
    ("ch_oct_one", r"return '\7';", 7),
    ("ch_alert", r"return '\a';", 7),
    ("ch_backspace", r"return '\b';", 8),
    ("ch_formfeed", r"return '\f';", 12),
    ("ch_vtab", r"return '\v';", 11),
    ("ch_question", r"return '\?';", 63),
    ("ch_dquote", r"return '\"';", 34),
    ("ch_switch", r"int c = '\x42'; switch (c) { case 0x42: return 1; } return 0;", 1),
    ("ch_vs_str", r"""return ('\x41' == "\x41"[0]) + ('\101' == 65) * 2;""", 3),
    ("ch_array", r"static const char t[] = {'\x01', '\102', '\a', '\v'}; return t[0] + t[1] + t[2] + t[3];", 85),
]
# 对照格（今天就是对）：修之前就对、修之后仍对
CONTROL = [
    ("ctl_str_n", r'return "\n"[0];', 10),
    ("ctl_str_t", r'return "\t"[0];', 9),
    ("ctl_str_r", r'return "\r"[0];', 13),
    ("ctl_str_0", r'return "\0"[1];', 0),
    ("ctl_str_backslash", r'return "\\"[0];', 92),
    ("ctl_str_dquote", r'return "\""[0];', 34),
    ("ctl_ch_n", r"return '\n';", 10),
    ("ctl_ch_t", r"return '\t';", 9),
    ("ctl_ch_r", r"return '\r';", 13),
    ("ctl_ch_0", r"return '\0';", 0),
    ("ctl_ch_backslash", r"return '\\';", 92),
    ("ctl_ch_quote", r"return '\'';", 39),
    ("ctl_plain", r'const char *s = "Az09"; return (s[0] + s[1] + s[2] + s[3]) % 250;', 42),
    ("ctl_unknown", r'const char *s = "\d"; return s[0];', 100),
]

# 修复回退成变异体：锚必须恰一次（锚是修复落地后的文本）。
MUT_VALUE = [
    dict(tag="简单转义表丢掉 \\v（字符 v 本身当成值）",
         subs=[("    case 'v': return '\\v';\n", "")]),
    dict(tag="八进制按十进制累积",
         subs=[("            for(k=0;k<3&&*p>='0'&&*p<='7';p++,k++) v=v*8+(*p-'0');",
                "            for(k=0;k<3&&*p>='0'&&*p<='7';p++,k++) v=v*10+(*p-'0');")]),
    dict(tag="十六进制只取一位就停",
         subs=[("            v=(v*16+d)&0xff;\n        }\n",
                "            v=(v*16+d)&0xff;\n            break;\n        }\n")]),
    dict(tag="字符串字面量分支不走共用助手（退回旧的只看下一个字符）",
         subs=[("                if(*p=='\\\\'&&p[1]){ c=(char)lex_escape(&p); p++; }",
                "                if(*p=='\\\\'&&p[1]){ p++; c=*p; p++; }")]),
    dict(tag="字符字面量分支不走共用助手（退回旧的只看下一个字符）",
         subs=[("            if(c=='\\\\'&&p[1]) c=(char)lex_escape(&p);",
                "            if(c=='\\\\'&&p[1]){ p++; c=*p; }")]),
]


def cells():
    """(格名, f 的函数体, 期望)。"""
    for name, body, expect in STR:
        yield "str/" + name, body, expect
    for name, body, expect in CHR:
        yield "chr/" + name, body, expect
    for name, body, expect in CONTROL:
        yield "ctl/" + name, body, expect


def cell(cc, d, item):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, 宿主退出码, 两轨退出码, 三个都跑完, 模式 0 的诊断)。不调 emit。"""
    tag, body, expect = item
    stem = os.path.join(d, "c_" + tag.replace("/", "_"))
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write("int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n")
    hr = hcompile([rel(src), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    exits, diag, built = {}, {}, True
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(src), rel(exe)], mode)
        built = built and r.returncode == 0
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
        if mode == 0:
            diag = (r.stderr or "").strip().replace("\n", " | ")[:160]
    built = built and exits[0] is not None and exits[1] is not None
    return tag, host, exits, built, diag


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    n = {"cells": 0, "A": [0, 0]}                  # 格数；A 段 [PASS, FAIL]
    todo = list(cells())
    # 每格是三个子进程串行；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, diag), (_, _, expect) in zip(pool.map(lambda c: cell(cc, d, c), todo), todo):
            oks = [judge(emit, "A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                         "模式 0=%r IR=%r %s" % (exits.get(0), exits.get(1), diag))]
            oks.append(judge(emit, "A %s 模式 0 = 手算期望 %d" % (tag, expect), exits.get(0) == expect,
                             "模式 0=%r 期望=%r %s" % (exits.get(0), expect, diag)))
            oks.append(judge(emit, "A %s 宿主 clang = 手算期望 %d" % (tag, expect), host == expect,
                             "宿主=%r 期望=%r" % (host, expect)))
            oks.append(judge(emit, "A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                             "模式 0=%r 宿主=%r" % (exits.get(0), host)))
            oks.append(judge(emit, "A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                             "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))))
            n["cells"] += 1
            n["A"][0] += sum(oks)
            n["A"][1] += len(oks) - sum(oks)
    print("  · %d 格（字符串 %d + 字符字面量 %d + 对照 %d）；A 段 %d PASS / %d FAIL" % (
        n["cells"], len(STR), len(CHR), len(CONTROL), n["A"][0], n["A"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "DEF-LEX-ESCAPE-01 字面量转义序列三列锁", run_all, red))
