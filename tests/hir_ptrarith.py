#!/usr/bin/env python3
"""DEF-HIR-LOOPIDX-SUM-01 回归锁（覆盖矩阵 #103，2026-12-20）。

根因：hr_emit_ptrarith 在元素大小为 1（char 系指针）时跳过乘法块，而索引寄存器 t 只在乘法块里
赋值，块外一直等于目标临时寄存器 d——`s + i` 发成 `ADD d, base, d`。两轨字节不同，且 IR 路径
算错值；模式 0（旧 eval 路径）一直是对的。

三列：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1 的 VM 退出码；外加两轨 .trvo 逐字节相同、
被测函数确实走 IR 路径（HIRFN，防真空）。

  A  形态矩阵：char 系指针加减「还没进临时寄存器的下标」的各形态——变量 / 全局 / 循环下标、
     加减、复合赋值、自赋值、作实参、存入指针变量、写入、基址或下标在临时寄存器（寄存器重叠）、
     signed / unsigned / const char；对照组：下标先入临时、常量下标、int *（元素 9）、下标表达式、
     ++ / --（另一发射器）。基线 26 / 34 错值。
  B  实害文件：cc/guest_mem.c、cc/musl.c、cc/bchar_libc.c、cc/cc.c、cpp/c/cpp_lexer.c 里
     同根因的 12 处（审核 2026-12-20 逐处实跑确认）。编译器自身的三个静态函数用「驱动整份纳入
     cc/cc.c、main 改名」直调；驱动里的检查与求和都放在旧路径的 main 里。

--red：把修复回退成变异体 → A 段与 B 段必红（四前置见 tests/_hir_probe.py）。
"""
import itertools
import os
import subprocess

import _bootstrap  # noqa: F401
from _build_cache import HOST_STDCKDINT_INC
from _hir_probe import (CC_SRC, ROOT, collector, gcompile, hcompile, one_line, rd, red_with_mutations,
                        rel, run_suite, stats, vm_exit)

HEAD = ("static char buf[8] = \"abcdefg\";\n"
        "static int ibuf[6] = {10, 20, 30, 40, 50, 60};\n"
        "static char *ret(void) { return buf; }\n"
        "static int idx(void) { return 3; }\n"
        "static int glen(char *p) { return *p; }\n")

# (名字, 函数体)。返回值都是字符的 ASCII 码或下标处的整数，落在 0..255 之内。
MATRIX = [
    ("char_ptr_plus_var",          "int i = 3; char *s = buf; return *(s + i);"),
    ("var_plus_char_ptr",          "int i = 3; char *s = buf; return *(i + s);"),
    ("char_ptr_plus_temp_idx",     "int i = 3; char *s = buf; return *(s + (i + 1));"),
    ("char_ptr_plus_const",        "char *s = buf; return *(s + 1);"),
    ("int_ptr_plus_var",           "int j = 2; int *p = ibuf; return *(p + j);"),
    ("char_ptr_minus_var",         "char *s = buf + 5; int i = 3; return *(s - i);"),
    ("loop_index_in_if",           "int i; for (i = 0; i < 4; i++) if (buf[i] == 'c') return *(buf + i);\n    return 0;"),
    ("store_through_sum",          "int i = 3; char *s = buf; *(s + i) = 'X'; return buf[3];"),
    ("sum_as_argument",            "int i = 3; char *s = buf; return glen(s + i);"),
    ("in_function_with_call",      "int i = 3; char *s = buf; int k = glen(s); return *(s + i) + (k == 97 ? 0 : 100);"),
    ("global_index",               "int gi = 3; char *s = buf; return *(s + gi);"),
    ("sum_into_pointer_var",       "int i = 3; char *s = buf; char *q = s + i; return *q;"),
    ("unsigned_char_ptr",          "int i = 3; unsigned char *s = (unsigned char *)buf; return *(s + i);"),
    ("index_is_expression",        "int i = 1; char *s = buf; return *(s + i * 2);"),
    ("compound_minus",             "int i = 3; char *s = buf + 5; s -= i; return *s;"),
    ("compound_plus",              "int i = 3; char *s = buf; s += i; return *s;"),
    ("self_assign_plus",           "int i = 3; char *s = buf; s = s + i; return *s;"),
    ("self_assign_minus",          "int i = 3; char *s = buf + 5; s = s - i; return *s;"),
    ("self_assign_commuted",       "int i = 3; char *s = buf; s = i + s; return *s;"),
    ("pre_post_increment",         "char *s = buf; s++; ++s; return *s;"),
    ("pre_increment_value",        "char *s = buf; return *(++s);"),
    ("post_increment_value",       "char *s = buf; char c = *s++; return c + (*s) * 0;"),
    ("signed_char_ptr",            "int i = 3; signed char *s = (signed char *)buf; return *(s + i);"),
    ("const_char_ptr",             "int i = 3; const char *s = buf; return *(s + i);"),
    ("call_result_plus_var",       "int i = 3; return *(ret() + i);"),
    ("var_plus_call_result",       "int i = 3; return *(i + ret());"),
    ("call_result_minus_var",      "int i = 3; return *(ret() + 5 - i);"),
    ("nested_sum_two_temps",       "int i = 2; char *s = buf; return *((s + 1) + i);"),
    ("temp_base_plus_temp_idx",    "return *(ret() + idx());"),
    ("global_base_plus_temp_idx",  "return *(buf + idx());"),
    ("call_result_plus_const",     "return *(ret() + 2);"),
    ("nested_minus",               "int i = 1; char *s = buf + 5; return *((s - 1) - i);"),
    ("int_ptr_call_result_plus",   "int i = 2; int *p = ibuf; return *(p + 2 + i);"),
    ("negative_index",             "int i = -3; char *s = buf + 5; return *(s + i);"),
]

DRV_STR3 = ("extern char *strchr(const char *s, int c);\n"
            "extern char *strrchr(const char *s, int c);\n"
            "extern char *strstr(const char *h, const char *n);\n"
            "int main(void)\n"
            "{\n"
            "    static char buf[6];\n"
            "    char *p, *q, *r;\n"
            "    int a, b, c;\n"
            "    buf[0] = 'h'; buf[1] = 'e'; buf[2] = 'l'; buf[3] = 'l'; buf[4] = 'o'; buf[5] = 0;\n"
            "    p = strchr(buf, 'l');\n"
            "    a = p ? (int)(p - buf) : 99;\n"
            "    q = strrchr(buf, 'l');\n"
            "    b = q ? (int)(q - buf) : 99;\n"
            "    r = strstr(buf, \"lo\");\n"
            "    c = r ? (int)(r - buf) : 99;\n"
            "    return a * 100 + b + c;\n"
            "}\n")

DRV_STR1 = ("extern char *strchr(const char *s, int c);\n"
            "int main(void)\n"
            "{\n"
            "    static char buf[6];\n"
            "    char *p, *q;\n"
            "    int a, b;\n"
            "    buf[0] = 'h'; buf[1] = 'e'; buf[2] = 'l'; buf[3] = 'l'; buf[4] = 'o'; buf[5] = 0;\n"
            "    p = strchr(buf, 'l');\n"
            "    a = p ? (int)(p - buf) : 99;\n"
            "    q = strchr(buf, 'z');\n"
            "    b = q ? 5 : 1;\n"
            "    return a * 10 + b;\n"
            "}\n")

# 编译器自身的三个静态函数：期望值由宿主 clang 实测钉入（2026-12-20）。不用 << 与 |（本机按 trit 运算）。
DRV_CC = ("#define main cc_unused_main\n"
          "#include \"@CCSRC@\"\n"
          "#undef main\n"
          "\n"
          "#define LEX(S, V) do { int rr = pp_lexnorm(o, (int)sizeof o, S); int h = 0; int k; \\\n"
          "                      for (k = 0; o[k]; k++) h += o[k] * (k + 1); V = (rr ? 1000 : 0) + h; } while (0)\n"
          "int main(void)\n"
          "{\n"
          "    char o[2048];\n"
          "    int a, b, c, d, e, f, g, r, ok = 0;\n"
          "    PMacro *m;\n"
          "    LEX(\"a/b/../c\", a);\n"
          "    LEX(\"x/./y/z\", b);\n"
          "    LEX(\"../a/b\", c);\n"
          "    m = pp_new_macro(\"F\", \"x\"); m->funclike = 1;\n"
          "    d = pp_tail_funclike(\"1 + F \", 6) ? 7 : 90;\n"
          "    e = pp_tail_funclike(\"1 + G\", 5) ? 80 : 11;\n"
          "    SYM.ALGN = malloc(128); memset(SYM.ALGN, 0, 128);\n"
          "    strcpy(SYM.ALGN, \"aaa\"); strcpy(SYM.ALGN + 64, \"bbb\"); SYM.NALGN = 2;\n"
          "    g = typeof_align_ok(\"aaa\") ? 75 : 19;\n"
          "    f = typeof_align_ok(\"bbb\") ? 70 : 13;\n"
          "    r = typeof_align_ok(\"zzz\") ? 17 : 60;\n"
          "    if (a != 1488) ok += 1;\n"
          "    if (b != 2375) ok += 2;\n"
          "    if (c != 1490) ok += 4;\n"
          "    if (d != 7) ok += 8;\n"
          "    if (e != 11) ok += 16;\n"
          "    if (f != 13) ok += 32;\n"
          "    if (g != 19) ok += 64;\n"
          "    if (r != 17) ok += 128;\n"
          "    return ok;\n"
          "}\n")

DRV_LEX = ("#include \"@LEXSRC@\"\n"
           "int main(void)\n"
           "{\n"
           "    char *p = substr_dup(\"hello\", 1, 3);      /* \"el\" */\n"
           "    if (!p) return 1;\n"
           "    return 10 + (p[0] == 'e') + (p[1] == 'l') + (p[2] == 0);\n"
           "}\n")

# (名字, 被测库源或 None=驱动自带整份源码, 驱动, 额外运行库对象, 目标函数, 宿主期望退出码,
#  宿主编译的额外参数, 两轨逐字节比较)
REAL = [
    ("guest_mem strchr family", "cc/guest_mem.c", DRV_STR3, (), ("strchr", "strrchr", "strstr"), 206, [], True),
    ("musl strchr", "cc/musl.c", DRV_STR1, (), ("strchr",), 21, [], True),
    ("bchar_libc strchr family", "cc/bchar_libc.c", DRV_STR3, ("libc",),
     ("strchr", "strrchr", "strstr"), 206, [], True),
    ("cc.c pp_lexnorm / pp_tail_funclike / typeof_align_ok", None, "CC", (),
     ("pp_lexnorm", "pp_tail_funclike", "typeof_align_ok"), 0, ["-std=gnu11", "-O2"], False),
    ("cpp_lexer.c substr_dup", None, "LEX", ("libc", "musl", "rt"), ("substr_dup",), 13, ["-I", "cpp/c"], True),
]

# 修复回退成变异体：锚必须恰一次（修复行带缺陷号注释）。
MUTATIONS = [
    dict(tag="索引寄存器退回目标临时寄存器（退回修复前：元素为 1 时 t=d）",
         subs=[("int t=idx;      /* DEF-HIR-LOOPIDX-SUM-01",
                "int t=d;        /* DEF-HIR-LOOPIDX-SUM-01")]),
]

_SEQ = itertools.count()


def section_matrix(cc, d, emit):
    for tag, body in MATRIX:
        src = os.path.join(d, "m_%s.c" % tag)
        with open(src, "w") as fp:
            fp.write(HEAD + "int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n")
        hs = os.path.join(d, "m_%s.host" % tag)
        hr = hcompile([rel(src), "-o", hs])
        host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
        emit("A %s 宿主 clang 编译并运行" % tag, host is not None, one_line(hr.stderr, 200))
        outs, exits, fn = {}, {}, {}
        for mode in (0, 1):
            obj = os.path.join(d, "m_%s_%d.trvo" % (tag, mode))
            exe = os.path.join(d, "m_%s_%d.trv" % (tag, mode))
            if os.path.exists(obj):
                os.remove(obj)
            r = gcompile(cc, [rel(src), rel(obj)], mode)
            o = gcompile(cc, [rel(src), rel(exe)], mode)
            if mode == 1:
                fn = stats(r.stderr or "")
            emit("A %s 模式 %d 两件产物编译成功" % (tag, mode), r.returncode == 0 and o.returncode == 0,
                 one_line((r.stderr or o.stderr), 200), quiet=True)
            outs[mode] = rd(obj) if os.path.exists(obj) else None
            exits[mode] = vm_exit(exe) if o.returncode == 0 else None
        emit("A %s 模式 0 = 宿主" % tag, exits[0] == host, "模式 0=%r 宿主=%r" % (exits[0], host))
        emit("A %s IR 路径 = 宿主" % tag, exits[1] == host, "IR 路径=%r 宿主=%r" % (exits[1], host))
        emit("A %s 两轨 .trvo 逐字节相同" % tag, outs[0] is not None and outs[0] == outs[1])
        emit("A %s 被测函数 f 确实走 IR 路径" % tag, fn.get("f") == 1, "HIRFN f=%r" % fn.get("f"))


def runtime_objects(cc, d):
    """三个运行库对象（模式 0）：libc / musl / port_rt → ({名字: 相对路径}, "") 或 (None, 诊断)。"""
    out = {}
    for name, src, inc in (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
                           ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])):
        obj = os.path.join(d, "rt_%s.trvo" % name)
        r = gcompile(cc, ["-I", "cpp/c/port"] + inc + [src, rel(obj)], 0)
        if r.returncode != 0:
            return None, name + ": " + one_line(r.stderr, 200)
        out[name] = rel(obj)
    return out, ""


def section_real(cc, d, emit):
    rts, err = runtime_objects(cc, d)
    emit("B 三个运行库对象（模式 0）编译成功", rts is not None, err)
    for tag, lib, drv, extra, fns, want, hflags, bytecmp in REAL:
        if drv == "CC":
            text = DRV_CC.replace("@CCSRC@", CC_SRC)
            ginc = ["-I", rel(d), "-I", "cpp/c/port", "-I", "cc"]
            hinc = list(HOST_STDCKDINT_INC) + ["-I", rel(d), "-I", "cc"]
            libs = ["libc", "musl", "rt"]
        elif drv == "LEX":
            text = DRV_LEX.replace("@LEXSRC@", os.path.join(ROOT, "cpp/c/cpp_lexer.c"))
            ginc = ["-I", rel(d), "-I", "cpp/c", "-I", "cpp/c/port", "-I", "cc"]
            hinc = ["-I", rel(d)]
            libs = list(extra)
        else:
            text = drv
            ginc = ["-I", "cpp/c/port", "-I", "cc"]
            hinc = ["-I", "cpp/c/port", "-I", "cc"]
            libs = list(extra)
        dsrc = os.path.join(d, "drv_%d.c" % next(_SEQ))
        with open(dsrc, "w") as fp:
            fp.write(text)
        hbin = os.path.join(d, "drv_%d.host" % next(_SEQ))
        hr = hcompile(hflags + hinc + [rel(dsrc)] + ([lib] if lib else []) + ["-o", hbin])
        host = subprocess.run([hbin], capture_output=True, text=True).returncode if hr.returncode == 0 else None
        emit("B %s 宿主 clang 运行 = %d" % (tag, want), host == want,
             "宿主=%r %s" % (host, one_line(hr.stderr, 200)))
        link = []
        for name in libs:
            link += ["-l", rts[name]]
        objs, exits, fn = {}, {}, {}
        for mode in (0, 1):
            if lib:
                obj = os.path.join(d, "lib_%d_%d.trvo" % (next(_SEQ), mode))
                exe = os.path.join(d, "lib_%d_%d.trv" % (next(_SEQ), mode))
                r = gcompile(cc, ginc + [lib, rel(obj)], mode)
                if mode == 1:
                    fn = stats(r.stderr or "")
                # 驱动固定用模式 0 编译（只测被测库）
                dr = gcompile(cc, [rel(dsrc), rel(exe), "-l", rel(obj)] + link, 0)
            else:
                # 驱动自带整份源码：要做字节比较才另编对象（cc.c 那份 2 万行，能省一次是一次）
                obj = os.path.join(d, "self_%d_%d.trvo" % (next(_SEQ), mode))
                exe = os.path.join(d, "self_%d_%d.trv" % (next(_SEQ), mode))
                if bytecmp:
                    r = gcompile(cc, ginc + [rel(dsrc), rel(obj)], mode)
                    dr = gcompile(cc, ginc + [rel(dsrc), rel(exe)] + link, mode)
                else:
                    r = dr = gcompile(cc, ginc + [rel(dsrc), rel(exe)] + link, mode)
                if mode == 1:
                    fn = stats(r.stderr or "")
            emit("B %s 模式 %d 编译与链接成功" % (tag, mode), r.returncode == 0 and dr.returncode == 0,
                 one_line((r.stderr or dr.stderr), 240))
            objs[mode] = rd(obj) if os.path.exists(obj) else None
            exits[mode] = vm_exit(exe) if dr.returncode == 0 else None
        emit("B %s 模式 0 = %d" % (tag, want), exits[0] == want, "模式 0=%r" % exits[0])
        miss = [f for f in fns if fn.get(f) != 1]
        emit("B %s 目标函数确实走 IR 路径" % tag, not miss, "未走 IR：%s" % " ".join(miss))
        emit("B %s IR 路径 = %d" % (tag, want), exits[1] == want, "IR 路径=%r" % exits[1])
        if bytecmp:
            emit("B %s 两轨 .trvo 逐字节相同" % tag, objs[0] is not None and objs[0] == objs[1])


def run_all(cc, d, emit):
    for sub in ("matrix", "real"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    section_matrix(cc, os.path.join(d, "matrix"), emit)
    section_real(cc, os.path.join(d, "real"), emit)


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "HIR 指针算术回归锁", run_all,
        lambda d, emit: red_with_mutations(d, emit, run_all, MUTATIONS, "AB")))
