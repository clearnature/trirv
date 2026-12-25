#!/usr/bin/env python3
"""W5.2 首片锁（2026-12-24）：SourceLoc 行列表示 + 词法列追踪。

锁对象：
  S 源码结构：SourceLoc{line,col} 入 cc/cc.c；Token 仍为 W5.1 的 45-tryte 5 槽
    （不新增字段，列号借 TK_STR.numw / 其余 slen 的死槽，经 tok_srcloc 唯一读取）；
    lex()/lex_more() 维护 LINESTART/LEXCOL（含换行与块注释换行、#line 行标记）；
    tok_push 写入紧凑列槽；tok_context 以 L%d:%d 输出（仅 TRV_CTX=1）。
  B 行为（宿主编译 cc）：TRV_CTX=1 时 expect 错误上下文报出精确 1 起始行列：
    普通 token、TK_STR 分支（numw 槽）、>255 列长行（非 char 截断）、#line 后行号；
    默认不设 TRV_CTX 时诊断文本不变（不出现 tok 上下文/行列）。
--red：三处内存变异（删每 token 列计算 / 删换行 LINESTART 复位 / 删非字符串列槽）
    必须被 source_problems 报出。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CCSRC = os.path.join(ROOT, "cc", "cc.c")


def source_problems(text):
    bad = []
    if "typedef struct { int line; int col; } SourceLoc;" not in text:
        bad.append("缺 SourceLoc{line,col} 定义")
    m = re.search(r"typedef struct \{\s*TokKind kind;.*?\} Token;", text, re.S)
    if not m:
        bad.append("找不到 Token 定义")
    elif re.search(r"\bcol\b", m.group(0)):
        bad.append("Token 增加了 col 字段（破坏 W5.1 45-tryte Token 锁）")
    if text.count("static void tok_srcloc(Token*t, SourceLoc*out){") != 1:
        bad.append("tok_srcloc 定义数 != 1")
    if "LEX.LINESTART=src; LEX.LEXCOL=1;" not in text:
        bad.append("lex() 未初始化 LINESTART/LEXCOL")
    if "\n        LEX.LEXCOL=(int)(p-LEX.LINESTART)+1;\n        Token t={0};" not in text:
        bad.append("lex_more 缺每 token 列计算")
    if "p++; LEX.LINESTART=p;" not in text:
        bad.append("换行未复位 LINESTART")
    if "if(*p=='\\n'){LEX.LEXLINE++; LEX.LINESTART=p+1;}" not in text:
        bad.append("块注释换行未复位 LINESTART")
    if "if(t.kind==TK_STR) t.numw=(tri_wide)LEX.LEXCOL; else t.slen=LEX.LEXCOL;" not in text:
        bad.append("tok_push 未写紧凑列槽（TK_STR/其余两分支）")
    if 'tok[%d]=L%d:%d' not in text:
        bad.append("tok_context 未输出行列")
    # W5.2-2a（B1）：诊断点改走 tok_srcloc()+cur_line()；float_guard/fparse_diag 接 SourceLoc；
    if "cur()->line" in text:
        bad.append("仍有 cur()->line 直读（应走 tok_srcloc/cur_line）")
    if "static int tok_line(Token*t){ SourceLoc l; tok_srcloc(t,&l); return l.line; }" not in text:
        bad.append("缺 tok_line SourceLoc 桥")
    if "static int cur_line(void){ return tok_line(cur()); }" not in text:
        bad.append("缺 cur_line SourceLoc 桥")
    if "static void float_guard(SourceLoc loc," not in text or "static void fparse_diag(SourceLoc loc," not in text:
        bad.append("float_guard/fparse_diag 未接 SourceLoc")
    if "static int diag_col_on(void){" not in text or "static int loc_has_col(SourceLoc loc){" not in text:
        bad.append("缺 SourceLoc 默认/列开关 loc_has_col")
    return bad


SHAPES = [
    ("expect_columns",
     "int main(void)\n"
     "{\n"
     "    int x = 1;\n"
     "    if (x {\n"
     "        return 0;\n"
     "    }\n"
     "    return x;\n"
     "}\n",
     ["tok[2]=L1:9 '('", "tok[6]=L3:5 'int'", "tok[11]=L4:5 'if'",
      "tok[13]=L4:9 'x'", "tok[14]=L4:11 '{'  <- here"]),
    ("string_token",
     "int main(void)\n"
     "{\n"
     "    char *p = \"ab\";\n"
     "    if (p {\n"
     "        return 0;\n"
     "    }\n"
     "    return 0;\n"
     "}\n",
     ["tok[10]=L3:15 'ab'", "tok[15]=L4:11 '{'  <- here"]),
    ("long_column",
     "int main(void)\n"
     "{\n"
     "    int x = 1;\n"
     + " " * 300 + "x = 1;\n"
     "    if (x {\n"
     "        return 0;\n"
     "    }\n"
     "    return x;\n"
     "}\n",
     ["tok[11]=L4:301 'x'", "tok[14]=L4:306 ';'", "tok[18]=L5:11 '{'  <- here"]),
    ("line_directive",
     "#line 400\n"
     "int main(void)\n"
     "{\n"
     "    int x = 1;\n"
     "    if (x {\n"
     "        return 0;\n"
     "    }\n"
     "    return x;\n"
     "}\n",
     ["tok[13]=L403:9 'x'", "tok[14]=L403:11 '{'  <- here"]),
]


def run_shape(cc, d, tag, src, fragments, use_ctx):
    csrc = os.path.join(d, tag + ".c")
    out = os.path.join(d, tag + ".trvo")
    with open(csrc, "w", encoding="utf-8") as fp:
        fp.write(src)
    env = dict(os.environ)
    if use_ctx:
        env["TRV_CTX"] = "1"
    else:
        env.pop("TRV_CTX", None)
    r = subprocess.run([cc, csrc, out], cwd=ROOT, env=env,
                       capture_output=True, text=True, timeout=60)
    return r.returncode, r.stderr or ""


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-400:]) if detail else ""))

    text = _ccsrc.read_unity(CCSRC)
    sp = source_problems(text)
    check("S SourceLoc 行列表示 + Token 45-tryte 紧凑槽 + 词法列追踪", not sp, "; ".join(sp))

    cc = build_host_cc()
    d = os.path.dirname(_bootstrap.scratch("w52_srcloc", "x"))
    for tag, src, frags in SHAPES:
        rc, err = run_shape(cc, d, tag, src, frags, True)
        miss = [f for f in frags if f not in err]
        check("B %s TRV_CTX 行列精确（%s）" % (tag, "；".join(frags)), rc != 0 and not miss,
              "rc=%r miss=%r stderr=%r" % (rc, miss, err[-500:]))

    # 默认（不设 TRV_CTX）诊断不变：只报首行错误，不输出 token 上下文
    rc, err = run_shape(cc, d, "default", SHAPES[0][1], [], False)
    check("B 默认无 TRV_CTX 不输出 tok 上下文（诊断文本不变）",
          rc != 0 and "L4: expect ')'" in err and "tok[" not in err and "=L" not in err, err[-300:])

    # W5.2-2a：SourceLoc 统一诊断入口 + 默认/列开关隔离（float_guard 词法 hex 字面量）
    hexsrc = ("int main(void)\n{\n    double x = 0x1p3;\n    return 0;\n}\n")
    rc0, err0 = run_shape(cc, d, "diagcol_off", hexsrc, [], False)
    check("B W5.2-2a 默认诊断保持 L%d（不加列）",
          rc0 != 0 and "L3: error: floating-point literal '0x1p3'" in err0 and "L3:16:" not in err0, err0[-300:])
    os.environ["TRV_DIAG_COL"] = "1"
    try:
        rc1, err1 = run_shape(cc, d, "diagcol_on", hexsrc, [], False)
    finally:
        os.environ.pop("TRV_DIAG_COL", None)
    check("B W5.2-2a TRV_DIAG_COL=1 输出精确 L3:16",
          rc1 != 0 and "L3:16: error: floating-point literal '0x1p3'" in err1, err1[-300:])

    if "--red" in sys.argv:
        m1 = text.replace("        LEX.LEXCOL=(int)(p-LEX.LINESTART)+1;\n", "", 1)
        check("R 删每 token 列计算必被报出",
              any("列计算" in x for x in source_problems(m1)), source_problems(m1))
        m2 = text.replace("p++; LEX.LINESTART=p;", "p++;", 1)
        check("R 删换行 LINESTART 复位必被报出",
              any("换行未复位" in x for x in source_problems(m2)), source_problems(m2))
        m3 = text.replace("if(t.kind==TK_STR) t.numw=(tri_wide)LEX.LEXCOL; else t.slen=LEX.LEXCOL;",
                          "if(t.kind==TK_STR) t.numw=(tri_wide)LEX.LEXCOL;", 1)
        check("R 删非字符串列槽必被报出",
              any("紧凑列槽" in x for x in source_problems(m3)), source_problems(m3))

    print("W5.2_SRCLOC_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
