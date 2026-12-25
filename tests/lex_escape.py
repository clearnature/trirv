#!/usr/bin/env python3
"""DEF-LEX-ESCAPE-01（矩阵 #107）的四列红锁（2026-12-21；同日补自举列）。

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
按字节截断用取模（%256u）不用 &0xff：本征方言里 & 逐 trit 取 min，&0xff 在 guest 上把 "\\x41" 解成 9。

矩阵：字符串 20 格（十六进制 2 位 / 大写 / 后随非十六进制字符 / 一字节上限 / 两个字节 / 求和；八进制 1–3 位 / 后随数字 8；
\\a \\b \\f \\v；一个串里全部十三种转义的字节数与字节和；sizeof；全局数组初始化；比较；以 0x7f 为止的扫描循环）+
字符字面量 13 格（\\x 两位、\\x7e、\\101、\\7、\\a \\b \\f \\v、\\?、\\"、switch 的 case 标签、与字符串里的同值比较、
字符数组初始化）+ 14 个对照格（今天就是对的四对简单转义与 \\\\ \\' \\"、普通字符、未知转义 \\d 取字符本身）。
四列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1 / 自举列（VM 实跑）。

  A  三列值：两轨各编出产物并跑完；模式 0 = 宿主；IR 路径 = 模式 0；模式 0 = 手算期望（宿主 = 手算期望另记）。
  B  自举列：当前 cc/cc.c 被宿主编译器编成 guest 产物（guest 里的编译器），由它在 VM 里编每一格、产物跑完；自举 = 模式 0。

为什么要有 B（2026-12-21 实测）：修复的第一版用 &0xff 截断，三列 240 / 0 全绿、L3 固定点也过——因为 A 的三列里编译器都在宿主上
原生跑，只有被编的小程序在 VM 上；而编译器自己的源码里只有简单转义，L3 的两代也不走截断。真到了 guest 上（自举出来的编译器），
"\\x41" "\\101" "\\x1f" "\\7" 四个全错（同一份测试退出码 27 对 121）。是 tests/selfhost_std_lock.py 的位运算锁（E.位运算 &）
先报出来的。编译器里凡是「宿主对、guest 错」的写法，只有让 guest 里的编译器自己编一遍才看得见。

读数（四列，共 336 条判据）：
  · 修前（cc.c sha16 7cc77d249708e190，#110 修后的 HEAD）：256 PASS / 80 FAIL——A 段 68 条红：34 个形态格里 31 个红（25 个静默错值、
    6 个响亮拒收——字符字面量里的 '\\x41' '\\x7e' '\\101' 与用到它们的 switch 标签、比较、字符数组初始化：`expect ';'`），14 个对照格全绿；
    B 段 12 条红 = 那 6 个响亮拒收的格在 guest 上同样编不出（旧词法层在宿主与 guest 上错得一样，其余格自举 = 模式 0）。
  · 第一版修复（&0xff 截断，sha16 2702dcdecdc5357f）：315 / 21——A 段 240 / 0 全绿，B 段 21 个十六进制 / 八进制格全红（见上）。
  · 修后（%256u 截断）：336 / 0（约 35 秒）；--red 七变异 11 / 0（约 3 分钟）。

--red（修复落地后才有意义；锚是修复落地后的文本）。括号里是 A 段的实测读数，全绿时 A 段是 240 / 0：
①–⑤ 只看 A 段（编译器在宿主上跑，与自举列无关）：① 简单转义表丢掉 \\v → A 段红（232 / 8）；② 八进制按十进制累积 → A 段红（224 / 16）；
③ 十六进制只取一位就停 → A 段红（201 / 39）；④ 字符串字面量分支不走共用助手 → 字符串格红（192 / 48）；
⑤ 字符字面量分支不走共用助手 → 字符格红（204 / 36）。
⑥⑦ 自举列的能红自证：把按字节截断改回 &0xff（十六进制一处 / 八进制一处）——要求 A 段仍全绿（宿主三列看不见这个缺陷）、B 段必红。
用法：python3 tests/lex_escape.py [--red]
"""
import hashlib
import os
import re
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
import _build_cache
from _hir_probe import (CC_SRC, VM, build_from, collector, gcompile, hcompile, rd, red_with_mutations, rel,
                        run_suite, runtime_objects, unity_deps, vm_exit)

GUEST_SRC = CC_SRC                     # guest 编译器的源码（--red 的变异体换成 scratch 里的那一份）
STEPS = "60000000000"                  # guest 里的编译器编一格实测约 1.9 亿步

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

# 修复回退成变异体：锚必须恰一次（锚是修复落地后的文本；W5.2-4/B4 起解码规则在
# 共享头 cc/lex_kernel.h，两个调用点仍在 cc/cc.c）。
MUT_VALUE = [
    dict(tag="简单转义表丢掉 \\v（字符 v 本身当成值）",
         target="cc/lex_kernel.h",
         subs=[("        r.val_mod = '\\v';\n        r.val_raw = '\\v';\n",
                "        r.val_mod = 'v';\n        r.val_raw = 'v';\n")]),
    dict(tag="八进制按十进制累积",
         target="cc/lex_kernel.h",
         subs=[("                v = v * LEX_OCTAL_BASE + (*q - '0');",
                "                v = v * LEX_HEX_LETTER_BASE + (*q - '0');")]),
    dict(tag="十六进制只取一位就停",
         target="cc/lex_kernel.h",
         subs=[("            q++;\n            n++;\n        }\n        if (n == 0) {",
                "            q++;\n            n++;\n            break;\n        }\n        if (n == 0) {")]),
    dict(tag="字符串字面量分支不走共用助手（退回旧的只看下一个字符）",
         subs=[("                if(*p=='\\\\'&&p[1]){ c=(char)lex_escape(&p); p++; }",
                "                if(*p=='\\\\'&&p[1]){ p++; c=*p; p++; }")]),
    dict(tag="字符字面量分支不走共用助手（退回旧的只看下一个字符）",
         subs=[("            if(c=='\\\\'&&p[1]) c=(char)lex_escape(&p);",
                "            if(c=='\\\\'&&p[1]){ p++; c=*p; }")]),
]
# 自举列的能红自证：按字节截断改回 &0xff（宿主三列看不见、自举列必红）
MUT_GUEST = [
    dict(tag="十六进制的按字节截断改回 &0xff（本征方言里逐 trit 取 min）",
         target="cc/lex_kernel.h",
         subs=[("            v = (v * LEX_HEX_BASE + d) % LEX_ESCAPE_MOD;",
                "            v = (v * LEX_HEX_BASE + d) & 0xff;")]),
    dict(tag="八进制的按字节截断改回 &0xff（本征方言里逐 trit 取 min）",
         target="cc/lex_kernel.h",
         subs=[("            r.val_mod = v % LEX_ESCAPE_MOD;",
                "            r.val_mod = v & 0xff;")]),
]


def cells():
    """(格名, f 的函数体, 期望)。"""
    for name, body, expect in STR:
        yield "str/" + name, body, expect
    for name, body, expect in CHR:
        yield "chr/" + name, body, expect
    for name, body, expect in CONTROL:
        yield "ctl/" + name, body, expect


def guest_compiler(cc, d):
    """guest 里的编译器：宿主产物 cc 把 GUEST_SRC 连同 unity 依赖编成 .trv。
    按（cc 二进制 + 源码依赖）的内容哈希缓存在 tmp/build_cache/，同一棵树上反复跑只编一次（实测约 9 秒）。
    → (guest .trv 的仓库相对路径, [运行库 .trvo 相对路径], "") 或 (None, None, 诊断)。"""
    key = hashlib.sha256(rd(cc) + b"".join(rd(p) for p in unity_deps(GUEST_SRC))).hexdigest()[:16]
    gd = os.path.join(_build_cache.CACHE, "guestcc-" + key)
    trv, libs = os.path.join(gd, "guest_cc.trv"), [os.path.join(gd, "rt_%s.trvo" % n) for n in ("libc", "musl", "rt")]
    if all(os.path.exists(p) for p in [trv] + libs):
        return rel(trv), [rel(p) for p in libs], ""
    tmp = gd + ".%d" % os.getpid()
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    objs, err = runtime_objects(cc, tmp)
    if objs is None:
        shutil.rmtree(tmp, ignore_errors=True)
        return None, None, "运行库单元：" + err
    out = os.path.join(tmp, "guest_cc.trv")
    r = gcompile(cc, [rel(GUEST_SRC), rel(out), "-I", "cpp/c/port", "-I", "cc"] + sum([["-l", objs[n]] for n in ("libc", "musl", "rt")], []), 0)
    if r.returncode or not os.path.exists(out):
        shutil.rmtree(tmp, ignore_errors=True)
        return None, None, "guest 编译器：" + (r.stderr or "").strip().replace("\n", " | ")[:200]
    os.makedirs(gd, exist_ok=True)
    for p in os.listdir(tmp):
        os.replace(os.path.join(tmp, p), os.path.join(gd, p))
    os.rmdir(tmp)
    return rel(trv), [rel(p) for p in libs], ""


def guest_compile(guest, libs, src, exe, timeout=600):
    """guest 里的编译器在 VM 上编一格 → (编成且跑完的退出码, 一行诊断)。路径一律仓库相对、不带 ..（VM 文件沙箱）。"""
    if os.path.exists(os.path.join(_bootstrap._R, exe)):
        os.remove(os.path.join(_bootstrap._R, exe))
    r = subprocess.run([VM, "-m", STEPS, guest, "--", rel(src), rel(exe), "-I", "cpp/c/port"]
                       + sum([["-l", l] for l in libs], []), cwd=_bootstrap._R, capture_output=True, text=True, timeout=timeout)
    if r.returncode or not os.path.exists(os.path.join(_bootstrap._R, exe)):
        return None, "rc=%d %s" % (r.returncode, (r.stderr or "").strip().replace("\n", " | ")[:160])
    return vm_exit(exe), ""


def cell(cc, d, item, guest=None, libs=None):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑；给了 guest 再让 guest 里的编译器编一遍并实跑
    → (格名, 宿主退出码, 两轨退出码, 三个都跑完, 模式 0 的诊断, 自举退出码, 自举编成并跑完, 自举诊断)。不调 emit。"""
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
    gexit, gdiag = None, ""
    if guest is not None:
        gexit, gdiag = guest_compile(guest, libs, src, "%s_g.trv" % stem)
    return tag, host, exits, built, diag, gexit, gdiag


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def run_all(cc, d, emit, selfhost=True):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    n = {"cells": 0, "A": [0, 0], "B": [0, 0]}     # 格数；A 段 / B 段各 [PASS, FAIL]
    guest, libs, gerr = guest_compiler(cc, d) if selfhost else (None, None, "")
    if selfhost and guest is None:
        emit("B guest 编译器编得出来", False, gerr)
    todo = list(cells())
    # 每格是几个子进程串行；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, diag, gexit, gdiag), (_, _, expect) in zip(
                pool.map(lambda c: cell(cc, d, c, guest, libs), todo), todo):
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
            n["A"][0] += sum(oks)
            n["A"][1] += len(oks) - sum(oks)
            n["cells"] += 1
            if not selfhost:
                continue
            oks = [judge(emit, "B %s guest 里的编译器编出可执行产物并在 VM 里跑完" % tag, gexit is not None, gdiag)]
            oks.append(judge(emit, "B %s 自举 = 模式 0" % tag, gexit == exits.get(0) and gexit is not None,
                             "自举=%r 模式 0=%r %s" % (gexit, exits.get(0), gdiag)))
            n["B"][0] += sum(oks)
            n["B"][1] += len(oks) - sum(oks)
    print("  · %d 格（字符串 %d + 字符字面量 %d + 对照 %d）；A 段 %d PASS / %d FAIL" % (
        n["cells"], len(STR), len(CHR), len(CONTROL), n["A"][0], n["A"][1])
          + ("；B 段（自举列）%d PASS / %d FAIL" % tuple(n["B"]) if selfhost else "；自举列未跑"))


def run_all_host(cc, d, emit):
    """①–⑤ 的变异只看 A 段：它们改的都是解码逻辑，编译器在宿主上跑就看得见。"""
    run_all(cc, d, emit, selfhost=False)


def red_guest(d, emit):
    """自举列的能红自证（变异自证的前置逐条自带）：⑥⑦ 把按字节截断改回 &0xff——
    要求原样源码 A、B 全绿；变异体编得出来、产物与原样不同、A 段仍全绿（宿主三列看不见）、B 段必红。"""
    global GUEST_SRC
    dd = os.path.join(d, "red_guest")
    for p in unity_deps(CC_SRC):
        r = os.path.relpath(p, _bootstrap._R).replace(os.sep, "/")
        os.makedirs(os.path.dirname(os.path.join(dd, r)), exist_ok=True)
        shutil.copyfile(p, os.path.join(dd, r))
    mut_src = os.path.join(dd, os.path.relpath(CC_SRC, _bootstrap._R).replace(os.sep, "/"))
    text = rd(mut_src).decode("utf-8")
    hdr_path = os.path.join(dd, "cc", "lex_kernel.h")
    hdr_text = rd(hdr_path).decode("utf-8") if os.path.exists(hdr_path) else ""
    inc = ("-I", os.path.join(dd, "cpp/c/port_host"), "-I", os.path.join(dd, "cc"))
    GUEST_SRC = mut_src
    try:
        out_ref = os.path.join(dd, "stage0_ref")
        rc, err = build_from(mut_src, out_ref, inc)
        if rc:
            emit("⑥⑦ 原样源码用同一命令重编", False, err)
            return
        got = {}
        run_all(out_ref, os.path.join(dd, "run_ref"), collector(got))
        emit("⑥⑦ 原样源码：A 段与自举列全绿（变异的红以此为参照）", got.get("A") is True and got.get("B") is True,
             "A=%r B=%r" % (got.get("A"), got.get("B")))
        for M in MUT_GUEST:
            if M.get("target"):
                target, base = hdr_path, hdr_text
            else:
                target, base = mut_src, text
            miss = [old[:44] for old, _ in M["subs"] if base.count(old) != 1]
            if miss:
                emit(M["tag"], False, "锚不是恰一次：" + "；".join(miss))
                continue
            with open(target, "w") as fp:
                fp.write(base.replace(*M["subs"][0]))
            try:
                out_mut = os.path.join(dd, "stage0_" + re.sub(r"\W", "_", M["tag"])[:24])
                rc, err = build_from(mut_src, out_mut, inc)
                if rc:
                    emit(M["tag"], False, "变异体编译失败（记未命中）：" + err)
                    continue
                if rd(out_mut) == rd(out_ref):
                    emit(M["tag"], False, "变异体产物与原样二进制逐字节相同（死代码，未真正生效）")
                    continue
                got = {}
                run_all(out_mut, os.path.join(dd, "run_mut"), collector(got))
                emit(M["tag"] + "：宿主三列仍全绿", got.get("A") is True, "A=%r" % got.get("A"))
                emit(M["tag"] + "：自举列抓红", got.get("B") is False, "B=%r" % got.get("B"))
            finally:
                with open(target, "w") as fp:
                    fp.write(base)
    finally:
        GUEST_SRC = CC_SRC
        with open(mut_src, "w") as fp:
            fp.write(text)


def red(d, emit):
    red_with_mutations(d, emit, run_all_host, MUT_VALUE, "A", sub="red_value")
    red_guest(d, emit)


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "DEF-LEX-ESCAPE-01 字面量转义序列四列锁（含自举列）", run_all, red))
