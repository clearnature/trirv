#!/usr/bin/env python3
"""W5.2-4 / B4 锁（2026-12-24）：C / C++ 共享词法内核 cc/lex_kernel.h。

锁对象：
  S 结构：共享头含关键字表/运算符表/转义解析/字符类与方言常量；cc/cc.c 与
    cpp/c/cpp_lexer.c 均只经适配层调用内核，旧的重复关键字/运算符表已撤除；
    C++ raw-lex 与冻结快照的承载仍留在 cpp_lexer.c。
  B 内核行为：keywording 方言（C typeof / C++ class/nullptr）、标识符高位规则、
    运算符表（C / C++ 均最长前缀：<<= / >>= 先于 << / >>；:: 仅 C++）、
    转义（简单/十六进制/八进制/未知/无十六进制位/字节饱和）。
  R 变异：删除任一侧适配调用 / 改坏共享表必被结构判据报出；把八进制基 8 改成
    10 后内核行为驱动必失败。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import HOSTCC

ROOT = _bootstrap._R
HDR = os.path.join(ROOT, "cc", "lex_kernel.h")
CC = os.path.join(ROOT, "cc", "cc.c")
LEX = os.path.join(ROOT, "cpp", "c", "cpp_lexer.c")

DRIVER = r'''#include "lex_kernel.h"
#include <stdio.h>
#include <string.h>

static int fails;
static void ck(int id, int ok) {
    if (ok == 0) {
        printf("FAIL %d\n", id);
        fails++;
    }
}

int main(void) {
    const char *p;
    LexEscape e;
    ck(1, lex_is_keyword("int", LEX_DIALECT_C) == 1
           && lex_is_keyword("int", LEX_DIALECT_CPP) == 1);
    ck(2, lex_is_keyword("typeof", LEX_DIALECT_C) == 1
           && lex_is_keyword("typeof", LEX_DIALECT_CPP) == 0);
    ck(3, lex_is_keyword("class", LEX_DIALECT_C) == 0
           && lex_is_keyword("class", LEX_DIALECT_CPP) == 1);
    ck(4, lex_is_keyword("nullptr", LEX_DIALECT_C) == 0
           && lex_is_keyword("nullptr", LEX_DIALECT_CPP) == 1);
    {
        int i, badk = 0;
        for (i = 0; LEX_KEYWORDS[i].word != NULL; i++) {
            if (lex_is_keyword(LEX_KEYWORDS[i].word, LEX_DIALECT_C) != LEX_KEYWORDS[i].in_c) badk++;
            if (lex_is_keyword(LEX_KEYWORDS[i].word, LEX_DIALECT_CPP) != LEX_KEYWORDS[i].in_cpp) badk++;
        }
        ck(18, badk == 0
               && lex_is_keyword("not_a_keyword", LEX_DIALECT_C) == 0
               && lex_is_keyword("", LEX_DIALECT_CPP) == 0);
    }
    ck(5, lex_id_start('a', LEX_DIALECT_C) == 1
           && lex_id_start((unsigned char)200, LEX_DIALECT_C) == 0);
    ck(6, lex_id_start((unsigned char)200, LEX_DIALECT_CPP) == 1
           && lex_id_cont('7', LEX_DIALECT_CPP) == 1);
    p = lex_match_punct("<<=x", 4, LEX_DIALECT_C);
    ck(7, p != NULL && strcmp(p, "<<=") == 0);
    p = lex_match_punct("<<=x", 4, LEX_DIALECT_CPP);
    ck(8, p != NULL && strcmp(p, "<<=") == 0);
    p = lex_match_punct(">>=x", 4, LEX_DIALECT_CPP);
    ck(19, p != NULL && strcmp(p, ">>=") == 0);
    p = lex_match_punct(">>=x", 4, LEX_DIALECT_C);
    ck(20, p != NULL && strcmp(p, ">>=") == 0);
    p = lex_match_punct("::x", 3, LEX_DIALECT_C);
    ck(9, p == NULL);
    p = lex_match_punct("::x", 3, LEX_DIALECT_CPP);
    ck(10, p != NULL && strcmp(p, "::") == 0);
    e = lex_parse_escape("n");
    ck(11, e.kind == LEX_ESCAPE_OK && e.val_mod == '\n' && e.consumed == 1);
    e = lex_parse_escape("x41z");
    ck(12, e.kind == LEX_ESCAPE_OK && e.val_mod == 65
            && e.val_raw == 65 && e.consumed == 3);
    e = lex_parse_escape("101");
    ck(13, e.kind == LEX_ESCAPE_OK && e.val_mod == 65
            && e.val_raw == 65 && e.consumed == 3);
    e = lex_parse_escape("x1FF");
    ck(14, e.kind == LEX_ESCAPE_OK && e.val_mod == 255
            && e.val_raw == LEX_ESCAPE_SAT && e.consumed == 4);
    e = lex_parse_escape("q");
    ck(15, e.kind == LEX_ESCAPE_UNKNOWN && e.val_mod == 'q'
            && e.consumed == 1);
    e = lex_parse_escape("x");
    ck(16, e.kind == LEX_ESCAPE_NO_HEX && e.val_mod == 'x'
            && e.consumed == 1);
    e = lex_parse_escape("777");
    ck(17, e.kind == LEX_ESCAPE_OK && e.val_raw == 511
            && e.val_mod == 255 && e.consumed == 3);
    return fails == 0 ? 0 : 1;
}
'''


def source_problems(hdr, cc, lex):
    bad = []
    for needle, why in (
        ("const char *word;", "共享头缺 LexKeyword.word"),
        ("LEX_KEYWORDS[]", "共享头缺关键字表"),
        ("LEX_PUNCT_C[]", "共享头缺 C 运算符表"),
        ("LEX_PUNCT_CPP[]", "共享头缺 C++ 运算符表"),
        ("static LexEscape lex_parse_escape", "共享头缺转义解析"),
        ("static const char *lex_match_punct", "共享头缺运算符匹配"),
        ("static int lex_is_keyword", "共享头缺关键字判定"),
        ("static int lex_id_start", "共享头缺字符类"),
    ):
        if needle not in hdr:
            bad.append(why)
    for needle, why in (
        ("lex_is_keyword(s,LEX_DIALECT_C)", "cc.c 未走共享关键字表"),
        ("lex_parse_escape(*pp + 1)", "cc.c 未走共享转义解析"),
        ("lex_match_punct(p,LEX_PUNCT_UNBOUNDED,LEX_DIALECT_C)", "cc.c 未走共享运算符表"),
        ("lex_id_start((unsigned char)c,LEX_DIALECT_C)", "cc.c 未走共享字符类"),
    ):
        if needle not in cc:
            bad.append(why)
    for needle, why in (
        ("lex_is_keyword(w, LEX_DIALECT_CPP)", "cpp_lexer.c 未走共享关键字表"),
        ("lex_parse_escape(src + j)", "cpp_lexer.c 未走共享转义解析"),
        ("lex_match_punct(src + i, srclen - i, LEX_DIALECT_CPP)", "cpp_lexer.c 未走共享运算符表"),
        ("lex_id_start(c, LEX_DIALECT_CPP)", "cpp_lexer.c 未走共享字符类"),
    ):
        if needle not in lex:
            bad.append(why)
    if "lex_kernel.h" not in cc or "lex_kernel.h" not in lex:
        bad.append("前端未 include 共享内核")
    for banned in ("static const char*kw[]", "static const char *KEYWORDS[]",
                   "static const char *PUNCTS[]", "static const char*ops[]"):
        if banned in cc or banned in lex:
            bad.append("前端仍保留重复词法表：" + banned)
    cpp_tbl = hdr.split("LEX_PUNCT_CPP[]")[1].split("};")[0] if "LEX_PUNCT_CPP[]" in hdr else ""
    if not (cpp_tbl.find('"<<="') >= 0 and cpp_tbl.find('"<<="') < cpp_tbl.find('"<<"')
            and cpp_tbl.find('">>="') >= 0 and cpp_tbl.find('">>="') < cpp_tbl.find('">>"')):
        bad.append("C++ 运算符表不是最长前缀（<<=/>>= 须先于 <</>>）")
    rows = re.findall(r'\{"([^"]+)", ([01]), ([01])\}', hdr)
    if len(rows) != 84:
        bad.append("关键字表条目数 != 84（实测 %d；M6 第三刀 +2 __real__/__imag__）" % len(rows))
    words = [r[0] for r in rows]
    if words != sorted(words, key=lambda w: w.encode("utf-8")):
        bad.append("关键字表未按 strcmp 序排序")
    for needle in ("switch (s[0]) {",
                   "case '_': i = 0; end = 21; break;",
                   "for (; i < end; i++) {",
                   "return lex_keyword_hit(i, dialect);"):
        if needle not in hdr:
            bad.append("关键字查表不是共享首字符 19 桶分派（A2 快赢/回归风险）")
    if "if (avail < 0)" not in hdr or "LEX_PUNCT_UNBOUNDED" not in cc:
        bad.append("C 运算符匹配缺少无界（避免逐 token strlen）路径")
    return bad


def compile_driver(d, tag, inc_dirs):
    drv = os.path.join(d, tag + ".c")
    exe = os.path.join(d, tag)
    with open(drv, "w", encoding="utf-8") as fp:
        fp.write(DRIVER)
    cmd = [HOSTCC, "-std=gnu11", "-O2"]
    for inc in inc_dirs:
        cmd += ["-I", inc]
    cmd += [drv, "-o", exe]
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=120)
    return exe, r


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
    cc = _ccsrc.read_unity(CC)
    lex = open(LEX, encoding="utf-8").read()
    sp = source_problems(hdr, cc, lex)
    check("S 共享内核结构与双侧适配锚完整、旧重复表撤除", not sp, "; ".join(sp))

    d = _bootstrap.scratch("w52_lex_kernel_dir")
    os.makedirs(d, exist_ok=True)
    exe, r = compile_driver(d, "kernel_ok", [os.path.join(ROOT, "cc")])
    run = subprocess.run([exe], capture_output=True, text=True, timeout=60) if r.returncode == 0 else None
    check("B 内核行为驱动编译并全过（关键字/字符类/运算符/转义）",
          r.returncode == 0 and run is not None and run.returncode == 0,
          (r.stderr or "")[-260:] + (" out=%r" % (run.stdout if run else "")))

    if "--red" in sys.argv:
        m1 = cc.replace("return lex_is_keyword(s,LEX_DIALECT_C);", "return 0;", 1)
        p1 = source_problems(hdr, m1, lex)
        check("R 删 cc.c 共享关键字调用必被报出", any("关键字" in x for x in p1), p1)
        m2 = lex.replace("LexEscape e = lex_parse_escape(src + j);",
                         "LexEscape e; e.kind = LEX_ESCAPE_OK; e.val_raw = 0; e.consumed = 0;", 1)
        p2 = source_problems(hdr, cc, m2)
        check("R 删 cpp_lexer.c 共享转义调用必被报出", any("转义" in x for x in p2), p2)
        m3 = hdr.replace("LEX_PUNCT_CPP[]", "LEX_PUNCT_CPPX[]", 1)
        p3 = source_problems(m3, cc, lex)
        check("R 共享头缺运算符表必被报出", any("运算符" in x for x in p3), p3)
        hd = os.path.join(d, "lex_mut")
        os.makedirs(hd, exist_ok=True)
        with open(os.path.join(hd, "lex_kernel.h"), "w", encoding="utf-8") as fp:
            fp.write(hdr.replace("LEX_OCTAL_BASE = 8", "LEX_OCTAL_BASE = 10", 1))
        exe_m, rm = compile_driver(d, "kernel_mut", [hd, os.path.join(ROOT, "cc")])
        run_m = subprocess.run([exe_m], capture_output=True, text=True, timeout=60) if rm.returncode == 0 else None
        check("R 八进制基改 10 内核行为必红",
              rm.returncode == 0 and run_m is not None and run_m.returncode != 0,
              (rm.stderr or "")[-260:])
        m4 = hdr.replace("for (; i < end; i++) {",
                         "for (; i < 0; i++) {", 1)
        p4 = source_problems(m4, cc, lex)
        check("R 关键字查表条件改坏必被报出", any("查表" in x for x in p4), p4)
        print("W5.2_LEX_KERNEL_LOCK %d PASS / %d FAIL" % (ok, bad))
        return 0 if bad == 0 else 1

    print("W5.2_LEX_KERNEL_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
