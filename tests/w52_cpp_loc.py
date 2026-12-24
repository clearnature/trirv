#!/usr/bin/env python3
"""W5.2-2b 锁（B2，2026-12-24）：C++ 词法 token 列与 lex_error 行列接口。

锁对象：
  S 源码结构：cpp_lexer.h Tok 增 col（PTok = Tok 同布局）；cpp_lexer.c 维护
    line_start/tcol、6 类 token 写 col、EOF 写 ecol；lex_error(int line,int col,..)
    默认输出保持 `[LexError] L%d:`，TRV_DIAG_COL=1 输出 `L%d:%d:`；
    tricpp selftest-lex 冻结 dump 仍为 kind/value/line（不改快照口径）。
  B 行为（宿主驱动编译 cpp_lexer.c + 驱动）：普通/多行/块注释跨行/长列 token
    行列精确；非法字符在默认与 TRV_DIAG_COL=1 下输出准确。
  R 源码变异（删 newline 的 line_start 复位 / 删 tcol 计算 / 删 diag_col_on）
    必被 source_problems 报出。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
HDR = os.path.join(ROOT, "cpp/c/cpp_lexer.h")
PHDR = os.path.join(ROOT, "cpp/c/cpp_parser.h")
LEX = os.path.join(ROOT, "cpp/c/cpp_lexer.c")
TRICPP = os.path.join(ROOT, "cpp/c/tricpp.c")

DRIVER = r'''#include "cpp_lexer.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    {
        const char *dc = getenv("TRV_DIAG_COL");
        cpp_lex_set_col((dc != NULL && dc[0] == '1' && dc[1] == 0) ? 1 : 0);
    }
    if (argc < 2) return 9;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 8;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) return 7;
    b[n] = 0; fclose(f);
    int nn = 0; Tok *t = cpp_lex(b, (int)n, &nn);
    for (int i = 0; i < nn; i++)
        printf("%s\x1f%s\x1f%d\x1f%d\n", t[i].kind, t[i].val, t[i].line, t[i].col);
    free_tokens(t, nn); free(b); return 0;
}
'''


def source_problems(hdr, phdr, lex, tricpp):
    bad = []
    if "int col;" not in hdr:
        bad.append("cpp_lexer.h Tok 未增 col")
    if "typedef Tok PTok;" not in phdr:
        bad.append("cpp_parser.h 未把 PTok 统一为 Tok 布局")
    if "static int lex_diag_col;" not in lex or "void cpp_lex_set_col(int on)" not in lex:
        bad.append("缺 driver 传入的列开关")
    if 'getenv("TRV_DIAG_COL")' in lex:
        bad.append("词法层仍直接 getenv")
    if 'getenv("TRV_DIAG_COL")' not in tricpp or "cpp_lex_set_col(" not in tricpp:
        bad.append("driver 未读取/传入列开关")
    if '"[LexError] L%d: %s\\n", line, what' not in lex:
        bad.append("默认 lex_error 文本被改")
    if '"[LexError] L%d:%d: %s\\n", line, col, what' not in lex:
        bad.append("列模式 lex_error 文本缺失")
    if "static void lex_error(int line, int col, const char *what)" not in lex:
        bad.append("lex_error 未接 (line,col)")
    if "int tcol = i - line_start + 1;" not in lex:
        bad.append("缺 tcol 每 token 列计算")
    if "if (c == '\\n') { line++; line_start = i + 1; i++; continue; }" not in lex:
        bad.append("换行未复位 line_start")
    if "if (src[j] == '\\n') { line++; line_start = j + 1; }" not in lex:
        bad.append("块注释换行未复位 line_start")
    if lex.count("toks[n].col = tcol;") != 6 or lex.count("toks[n].col = ecol;") != 1:
        bad.append("token col 写入不完整（应 6+tcol / 1+ecol）")
    if 'printf("%s\\x1f%s\\x1f%d\\n", toks[i].kind, toks[i].val, toks[i].line);' not in tricpp:
        bad.append("tricpp selftest-lex dump 改动（冻结快照口径被破）")
    return bad


def compile_driver(d, tag="drv"):
    csrc = os.path.join(d, tag + ".c")
    exe = os.path.join(d, tag)
    with open(csrc, "w", encoding="utf-8") as fp:
        fp.write(DRIVER)
    r = subprocess.run(["clang", "-std=gnu11", "-O2", "-I", os.path.join(ROOT, "cpp/c"),
                        "-I", os.path.join(ROOT, "cc"), "-I", d, csrc,
                        os.path.join(ROOT, "cpp/c/cpp_lexer.c"), "-o", exe],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    return exe, r


def run_tokens(exe, d, tag, src, env_extra=None):
    p = os.path.join(d, tag + ".cpp")
    with open(p, "w", encoding="utf-8") as fp:
        fp.write(src)
    env = dict(os.environ)
    env.pop("TRV_DIAG_COL", None)
    if env_extra:
        env.update(env_extra)
    r = subprocess.run([exe, p], cwd=ROOT, env=env, capture_output=True, text=True, timeout=60)
    toks = [tuple(ln.split("\x1f")) for ln in (r.stdout or "").splitlines() if ln]
    return r.returncode, toks, r.stderr or ""


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS " + tag)
        else:
            bad += 1
            print("FAIL " + tag + (("  " + str(detail)[-400:]) if detail else ""))

    hdr = open(HDR, encoding="utf-8").read()
    phdr = open(PHDR, encoding="utf-8").read()
    lex = open(LEX, encoding="utf-8").read()
    tricpp = open(TRICPP, encoding="utf-8").read()
    sp = source_problems(hdr, phdr, lex, tricpp)
    check("S C++ Tok col + line_start/tcol + lex_error line:col + 冻结 dump 口径不变", not sp, "; ".join(sp))

    d = os.path.dirname(_bootstrap.scratch("w52_cpp_loc", "drv"))
    exe, cr = compile_driver(d)
    check("B 宿主驱动编译（cpp_lexer.c + 驱动）", cr.returncode == 0, cr.stderr[-300:])
    if cr.returncode == 0:
        src = ("int main(void)\n{\n    int x = 1;\n    if (x {\n"
               "        return 0;\n    }\n    return x;\n}\n")
        rc, toks, err = run_tokens(exe, d, "main", src)
        want = [("KW", "int", "1", "1"), ("ID", "main", "1", "5"),
                ("PUNCT", "(", "1", "9"), ("KW", "void", "1", "10"),
                ("PUNCT", ")", "1", "14"), ("PUNCT", "{", "2", "1"),
                ("KW", "int", "3", "5"), ("ID", "x", "3", "9"),
                ("PUNCT", "=", "3", "11"), ("NUM", "1", "3", "13"),
                ("PUNCT", ";", "3", "14"), ("KW", "if", "4", "5"),
                ("PUNCT", "(", "4", "8"), ("ID", "x", "4", "9"),
                ("PUNCT", "{", "4", "11")]
        check("B 普通 token 行列精确（%s）" % ("；".join("%s@%s:%s" % (t[1], t[2], t[3]) for t in want[:5])),
              rc == 0 and toks[:len(want)] == want, "rc=%r got=%r" % (rc, toks[:len(want)]))

        mix = "int a = 1; /* x\n y */ char *p = \"ab\";\nchar c = 'A';\n"
        rc, toks, _ = run_tokens(exe, d, "mix", mix)
        has = lambda x: x in toks
        check("B 块注释跨行/字符串/字符字面量列精确",
              rc == 0 and has(("KW", "char", "2", "7")) and has(("STR", "\"ab\"", "2", "17"))
              and has(("CHAR", "65", "3", "10")) and has(("PUNCT", ";", "3", "13")), toks)

        long_src = " " * 300 + "int x = 1;\n"
        rc, toks, _ = run_tokens(exe, d, "long", long_src)
        check("B >255 列长行不截断（int@1:301, ;@1:310）",
              rc == 0 and ("KW", "int", "1", "301") in toks and ("PUNCT", ";", "1", "310") in toks, toks[:4])

        badsrc = "int main(void)\n{\n    int x = 1 @ 2;\n}\n"
        rc0, _, err0 = run_tokens(exe, d, "bad", badsrc)
        check("B lex_error 默认保持 [LexError] L3（无列）",
              rc0 == 2 and "[LexError] L3: 非法字符" in err0 and "L3:15" not in err0, err0)
        rc1, _, err1 = run_tokens(exe, d, "badcol", badsrc, {"TRV_DIAG_COL": "1"})
        check("B lex_error TRV_DIAG_COL=1 输出 L3:15",
              rc1 == 2 and "[LexError] L3:15: 非法字符" in err1, err1)

    if "--red" in sys.argv:
        m1 = lex.replace("        if (c == '\\n') { line++; line_start = i + 1; i++; continue; }",
                         "        if (c == '\\n') { line++; i++; continue; }", 1)
        p1 = source_problems(hdr, phdr, m1, tricpp)
        check("R 删换行 line_start 复位必被报出", any("换行未复位" in x for x in p1), p1)
        m2 = lex.replace("        int tcol = i - line_start + 1;\n", "        int tcol = 1;\n", 1)
        p2 = source_problems(hdr, phdr, m2, tricpp)
        check("R 删 tcol 列计算必被报出", any("缺 tcol" in x for x in p2), p2)
        m3 = lex.replace("void cpp_lex_set_col(int on) {", "void cpp_lex_set_col_off(int on) {", 1)
        p3 = source_problems(hdr, phdr, m3, tricpp)
        check("R 删 cpp_lex_set_col 开关必被报出", any("列开关" in x for x in p3), p3)

    print("W5.2_CPP_LOC_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
