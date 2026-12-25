#!/usr/bin/env python3
"""W5.2-3 / B3-1 锁（2026-12-24）：cc 侧 SourceMap 旁路表（include/#line/宏跨行）。

锁对象：
  S 源码结构：SrcMapEnt 旁路表（key/file_id/parent/src_line/depth/flags）、SM_ON 开关、
    sm_wanted/sm_file_id(str_intern)/sm_mark/sm_show/sm_free；Token 无新增字段；
    pp_header 记录 include 父帧；#line 后 SM_KEY=nl；普通行 src_start 公式与 SM_KEY 累加。
  B 行为（宿主 cc，TRV_CTX=1 / TRV_DIAG_COL=1）：
    include 内错误 → src=inc.h:3 d=1 m=0 parent=main_inc.c；
    include 后父文件错误 → depth=0 且源行按父文件；#line 400 "zz.c" → zz.c:403 d=0 m=0；
    宏跨行调用内错误 → 起始行 src=main_macro.c:4 d=0 m=1；
    TRV_DIAG_COL=1 的 float_guard → 主文 L50:29 + src=zz.c:50；默认无 src= 输出。
  R 源码变异（删 SM_ON=sm_wanted() / 删 sm_mark 调用 / 删 tok_context sm_show）必被报出。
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
    for needle, why in (
        ("typedef struct { int key; int file_id; int parent; int src_line; int depth; int flags; } SrcMapEnt;", "缺 SrcMapEnt"),
        ("static int SM_ON, SM_KEY, SM_FRAME[65];", "缺 SM_ON/SM_KEY/SM_FRAME"),
        ("SM_ON=sm_wanted();", "pp_file 未设置 SM_ON=sm_wanted()"),
        ("SMF[NSMF].name=str_intern(path,(int)strlen(path));", "文件名未走 str_intern"),
        ("if(SM_ON) SM_FRAME[depth<64?depth:64]=sm_file_id(sf);", "include 父帧记录缺失"),
        ("sm_mark(src_start,depth,extra>0?1:0);", "普通行 sm_mark 调用缺失"),
        ("SM_KEY=(int)nl;", "#line 后 SM_KEY=nl 缺失"),
        ("SM_KEY+=1+extra;", "普通行 SM_KEY 累加缺失"),
        ("sm_show(loc.line);", "tok_context 未调 sm_show"),
        ("if(loc_has_col(loc)) sm_show(loc.line);", "float_guard 未调 sm_show"),
        ("LEX.IPOS,loc.line,loc.col,tok_desc());\n      sm_show(loc.line); }", "tok_context 未调 sm_show"),
        ("LEX.P=NULL; LEX.LEX_DONE=1; free(src);\n        sm_free();", "parse 后未释放 SourceMap"),
    ):
        if needle not in text:
            bad.append(why)
    if "static void sm_grow_map(void)" not in text or "CAPSM*3/2" not in text:
        bad.append("SourceMap 增长策略缺失/不是 1.5×")
    if "static void sm_grow_files(void)" not in text or "CAPSMF*3/2" not in text:
        bad.append("文件表增长策略缺失/不是 1.5×")
    return bad


def compile_case(cc, d, tag, files, main_name, env_extra=None):
    for rel, text in files.items():
        p = os.path.join(d, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as fp:
            fp.write(text)
    src = os.path.join(d, main_name)
    out = os.path.join(d, tag + ".trvo")
    env = dict(os.environ)
    env.pop("TRV_CTX", None)
    env.pop("TRV_DIAG_COL", None)
    if env_extra:
        env.update(env_extra)
    r = subprocess.run([cc, os.path.relpath(src, ROOT), os.path.relpath(out, ROOT)],
                       cwd=ROOT, env=env, capture_output=True, text=True, errors="replace", timeout=60)
    return r.returncode, r.stderr or ""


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

    text = _ccsrc.read_unity(CCSRC)
    sp = source_problems(text)
    check("S SourceMap 旁路表/开关/include 父帧/#line/宏跨行/释放结构锚", not sp, "; ".join(sp))

    cc = build_host_cc()
    d = os.path.dirname(_bootstrap.scratch("w52_sourcemap", "x"))

    # 1. include 内错误：深度 1、父文件、头文件源行
    inc_bad = {"inc.h": "int h1(void) {\n    int x = 1\n}\n",
               "main_inc.c": "#include \"inc.h\"\nint main(void){ return 0; }\n"}
    rc, err = compile_case(cc, d, "inc", inc_bad, "main_inc.c", {"TRV_CTX": "1"})
    check("B include 内错误映射 inc.h:3 d=1 parent=main_inc.c",
          rc != 0 and re.search(r"src=.*inc\.h:3 d=1 m=0 parent=.*main_inc\.c", err) is not None, err[-500:])

    # 2. include 后父文件错误：depth=0、源行按父文件（不是输出行）
    inc_ok = {"inc.h": "int h1(void) { return 7; }\n",
              "main_after.c": "#include \"inc.h\"\nint main(void)\n{\n    int x = 1\n    return x;\n}\n"}
    rc, err = compile_case(cc, d, "after", inc_ok, "main_after.c", {"TRV_CTX": "1"})
    check("B include 返回父文件映射 main_after.c:5 d=0",
          rc != 0 and re.search(r"src=.*main_after\.c:5 d=0 m=0", err) is not None and "parent=" not in err, err[-500:])

    # 3. #line 400 "zz.c"：文件/逻辑行切换
    line_src = {"main_line.c": "#line 400 \"zz.c\"\nint main(void)\n{\n    int x = 1\n    return x;\n}\n"}
    rc, err = compile_case(cc, d, "line", line_src, "main_line.c", {"TRV_CTX": "1"})
    check("B #line 400 zz.c 映射 zz.c:403 d=0 m=0",
          rc != 0 and re.search(r"src=zz\.c:403 d=0 m=0", err) is not None, err[-500:])

    # 4. 宏跨行调用：源位置取调用起始行（不是续行），flags m=1
    macro_src = {"main_macro.c": "#define ADD(a,b) ((a)+(b))\nint main(void)\n{\n    if (ADD(1,\n            2) {\n        return 0;\n    }\n    return 0;\n}\n"}
    rc, err = compile_case(cc, d, "macro", macro_src, "main_macro.c", {"TRV_CTX": "1"})
    check("B 宏跨行原位置 main_macro.c:4 d=0 m=1",
          rc != 0 and re.search(r"src=.*main_macro\.c:4 d=0 m=1", err) is not None, err[-500:])

    # 5. TRV_DIAG_COL=1 可见映射；默认不可见
    hex_src = {"main_hex.c": "#line 50 \"zz.c\"\nint main(void) { double x = 0x1p3; return 0; }\n"}
    rc, err = compile_case(cc, d, "hexcol", hex_src, "main_hex.c", {"TRV_DIAG_COL": "1"})
    check("B TRV_DIAG_COL=1 float_guard 输出 src=zz.c:50",
          rc != 0 and "L50:29: error: floating-point literal '0x1p3'" in err
          and re.search(r"src=zz\.c:50 d=0 m=0", err) is not None, err[-500:])
    rc, err = compile_case(cc, d, "hexdef", hex_src, "main_hex.c", None)
    check("B 默认 SWITCH 关闭：L50: 主文本保留且无 src= 输出",
          rc != 0 and "L50: error: floating-point literal '0x1p3'" in err and "src=" not in err, err[-500:])

    if "--red" in sys.argv:
        m1 = text.replace("    SM_ON=sm_wanted();\n", "", 1)
        p1 = source_problems(m1)
        check("R 删 SM_ON=sm_wanted() 必被报出", any("SM_ON=sm_wanted" in x for x in p1), p1)
        m2 = text.replace("          sm_mark(src_start,depth,extra>0?1:0); }\n", "          }\n", 1)
        p2 = source_problems(m2)
        check("R 删普通行 sm_mark 必被报出", any("sm_mark" in x for x in p2), p2)
        m3 = text.replace("LEX.IPOS,loc.line,loc.col,tok_desc());\n      sm_show(loc.line); }", "LEX.IPOS,loc.line,loc.col,tok_desc());\n      }", 1)
        p3 = source_problems(m3)
        check("R 删 tok_context sm_show 必被报出", any("tok_context" in x for x in p3), p3)

    print("W5.2_SOURCEMAP_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
