#!/usr/bin/env python3
"""BASE-A2 编译器源码 unsafe 面棘轮锁（0 碰 cc.c、0 碰堆）。

口径：docs/arch/unsafe-surface.md；v2 单遍 C 词法扫描器（2026-12-25 SPLIT-CC 阻塞修复）：
  1) 模式类计数（去注释/字符串/字符字面量后）：unbounded_strfmt / fixed_char_buf / raw_ptr_cast
     各自与合计必须严格等于核实后的 v2 基线（零余量；增减都要同批重锚）；
  2) allowlist 块表：从 unsafe-surface.md 的「已登记 unsafe 块」表解析，行数 <= MAX_BLOCKS，
     每行文件存在且锚点符号在文件中出现，ID 不重复。

--red 自证：对三类模式各注入一个假片段、缺锚点检测、词法边界（引号/注释/续行）与 +1 棘轮变红。
"""
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
DOC = os.path.join(ROOT, "docs", "arch", "unsafe-surface.md")
SCAN_CC = ["cc/cc.c", "cc/type.c", "cc/hir.c", "cc/arena.c", "cc/declit.c", "cc/ctx.c",
            "cc/lex/lex_pp.c", "cc/cg/trirv_isa.h", "cc/cg/be_asm.c", "cc/cg/be_tvo.c", "cc/cg/be_obj.c", "cc/cg/be_float.c",
            "cc/cg/be_obj_write.c", "cc/cg/be_shared.h", "cc/cg/be_cg_types.h",
            "cc/cg/be_link_types.h", "cc/cg/be_standalone.h", "cc/cg/be_cg_state.c", "cc/cg/be_cg_record_emit.c", "cc/cg/be_cg_eval.c", "cc/cg/be_cg_hir.c",
            "cc/hir/hir_loader.h", "cc/hir/hir_loader.c", "cc/hir/hir_gen.c", "cc/opt/opt_pass.c", "cc/opt/peephole.c",
            "cc/fe_c/fe_c.c", "cc/driver/be_runtime.c", "cc/driver/cc_driver.c", "cc/main.c"]
SCAN_CPP_GLOB = "cpp/c"

# v2 基线（零余量，实测 35/198/175=408；旧 353=31/182/140 是 legacy_strip_source 误匹配遮蔽前的历史基线，
# 双口径留痕见 docs/tech-debt/base-a2-v2-exposure.md 与 docs/arch/unsafe-surface.md）。
# 2026-12-29：M6 第一刀 a3 新增 emit_amo（be_cg_eval.c）为 typed record 发射原语
# （rec_push 主路径，无文本回退、无新定长缓冲）——基线不变 30/198/175=403。
# 2027-01-02：P1-5c 同批重锚 30/198/175=403 → 32/202/176=410，来源：
#   - 969a1d9（D-03/G-06）：cc/cg/be_obj_write.c `(unsigned char*)malloc` +1 raw_ptr_cast；
#   - 5560d4c（ADR-63 FMA）：cc/cg/trirv_isa.h 2×`sscanf("%31s")` +2 unbounded_strfmt、
#     `char op[32]`×2 + `char ops[5][64]` + `char low[32]` +4 fixed_char_buf；
#   - 7 处均为有界新增；37bc0c9（strtol 修复）不新增模式。见 docs/arch/unsafe-surface.md §2.2。
BASELINE = {
    "unbounded_strfmt": 32,
    "fixed_char_buf": 202,
    "raw_ptr_cast": 176,
}
TOTAL_BASELINE = sum(BASELINE.values())
MAX_BLOCKS = 12
CATS = ("unbounded_strfmt", "fixed_char_buf", "raw_ptr_cast")

PATTERNS = {
    "unbounded_strfmt": re.compile(r"\b(?:strcpy|strcat|sprintf|vsprintf|sscanf|fscanf)\s*\("),
    "fixed_char_buf": re.compile(r"\bchar\s+[A-Za-z_]\w*\s*\[\s*\d+\s*\]"),
    "raw_ptr_cast": re.compile(r"\(\s*(?:const\s+)?[A-Za-z_]\w*(?:\s+[A-Za-z_]\w*)*\s*\*+\s*\)"),
}


def _is_char_prefix(text, i):
    """i 指向单引号；若紧邻的前缀是 L/u/U/u8 且前面不是标识符字符，则它是字符字面量而非数字分隔符。"""
    j = i - 1
    while j >= 0 and (text[j].isalnum() or text[j] == "_"):
        j -= 1
    pref = text[j + 1:i]
    return pref in ("L", "u", "U", "u8")


def strip_source(text):
    """单遍 C 词法状态机：行续行 / // / * */ / 字符串 / 字符字面量（含转义）；输出等长空白，行号不变。"""
    out = []
    i = 0
    n = len(text)
    state = "code"
    while i < n:
        c = text[i]
        # C 物理行续行先于注释/字面量拼接；保留换行以维持行号。
        if c == "\\" and i + 1 < n and text[i + 1] == "\n":
            out.append(" ")
            out.append("\n")
            i += 2
            continue
        if c == "\\" and i + 2 < n and text[i + 1] == "\r" and text[i + 2] == "\n":
            out.append(" ")
            out.append("\r")
            out.append("\n")
            i += 3
            continue
        d = text[i + 1] if i + 1 < n else ""
        if state == "code":
            if c == "/" and d == "/":
                state = "line"
                out.append("  ")
                i += 2
                continue
            if c == "/" and d == "*":
                state = "block"
                out.append("  ")
                i += 2
                continue
            if c == '"':
                state = "str"
                out.append(" ")
                i += 1
                continue
            if c == "'":
                if i > 0 and (text[i - 1].isalnum() or text[i - 1] == "_") and not _is_char_prefix(text, i):
                    out.append(c)
                    i += 1
                    continue
                state = "chr"
                out.append(" ")
                i += 1
                continue
            out.append(c)
            i += 1
            continue
        if state == "line":
            if c == "\n":
                state = "code"
                out.append("\n")
            else:
                out.append(" ")
            i += 1
            continue
        if state == "block":
            if c == "*" and d == "/":
                state = "code"
                out.append("  ")
                i += 2
                continue
            out.append("\n" if c == "\n" else " ")
            i += 1
            continue
        # str / chr：转义吞下一个字符（含引号/反斜杠）；无续行跨到物理换行即未闭合字面量，
        # 硬报错而不是带着错误状态吞掉后续代码（含 \\+换行的合法续行已在循环顶部处理）。
        if c == "\\" and i + 1 < n:
            out.append("  ")
            i += 2
            continue
        if (state == "str" and c == '"') or (state == "chr" and c == "'"):
            state = "code"
            out.append(" ")
            i += 1
            continue
        if c == "\n":
            raise ValueError("unterminated %s literal before line %d (raw newline; use continuation)"
                             % ("string" if state == "str" else "character", text.count("\n", 0, i) + 1))
        out.append(" ")
        i += 1
    res = "".join(out)
    if len(res) != len(text) or res.count("\n") != text.count("\n"):
        raise RuntimeError("strip_source span invariant broken: chars %d/%d lines %d/%d"
                           % (len(res), len(text), res.count("\n"), text.count("\n")))
    return res


def baseline_violations(totals, baseline=None, total_base=None):
    """零余量棘轮：分项与合计都必须严格等于基线；增减均报（增减要同批重锚，不许留余量）。"""
    base = BASELINE if baseline is None else baseline
    tb = TOTAL_BASELINE if total_base is None else total_base
    bad = []
    for k in CATS:
        got = totals[k]
        if got > base[k]:
            bad.append("%s 超基线 %d（实测 %d）" % (k, base[k], got))
        elif got < base[k]:
            bad.append("%s 低于基线 %d（实测 %d）：请同批下调基线（零余量）" % (k, base[k], got))
    s = sum(totals.values())
    if s > tb:
        bad.append("合计超基线 %d（实测 %d）" % (tb, s))
    elif s < tb:
        bad.append("合计低于基线 %d（实测 %d）：请同批下调基线" % (tb, s))
    return bad


def scan_text(text):
    code = strip_source(text)
    return {k: len(p.findall(code)) for k, p in PATTERNS.items()}


def scan_files():
    files = list(SCAN_CC)
    cpp_dir = os.path.join(ROOT, SCAN_CPP_GLOB)
    files += [os.path.join(SCAN_CPP_GLOB, n) for n in sorted(os.listdir(cpp_dir))
              if n.endswith(".c")]
    totals = {k: 0 for k in PATTERNS}
    for rel in files:
        p = os.path.join(ROOT, rel)
        if not os.path.isfile(p):
            raise SystemExit("扫描面文件缺失：%s" % rel)
        counts = scan_text(open(p, encoding="utf-8", errors="replace").read())
        for k in totals:
            totals[k] += counts[k]
    return totals, len(files)


def scan_paths():
    cpp_dir = os.path.join(ROOT, SCAN_CPP_GLOB)
    return list(SCAN_CC) + [os.path.join(SCAN_CPP_GLOB, n) for n in sorted(os.listdir(cpp_dir))
                            if n.endswith(".c")]


def inventory_records():
    """迁移对账清单：按 (category, normalized_line, count) 聚合；去除路径/行号后比较。"""
    rec = {}
    for rel in scan_paths():
        text = open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace").read()
        code = strip_source(text)
        lines = text.splitlines()
        for k, p in PATTERNS.items():
            for m in p.finditer(code):
                line = text.count("\n", 0, m.start()) + 1
                norm = " ".join(lines[line - 1].split()) if 0 < line <= len(lines) else ""
                rec[(k, norm)] = rec.get((k, norm), 0) + 1
    return rec


def parse_blocks(doc_text):
    """解析 §三 的登记表：| UB-01 | `file` | `anchor` | status | note |"""
    rows = []
    in_sec = False
    for line in doc_text.splitlines():
        if line.startswith("## 三、"):
            in_sec = True
            continue
        if in_sec and line.startswith("## 四、"):
            break
        if not in_sec:
            continue
        m = re.match(r"^\|\s*(UB-\d+)\s*\|\s*`([^`]+)`\s*\|\s*`([^`]+)`\s*\|", line)
        if m:
            rows.append((m.group(1), m.group(2), m.group(3)))
    return rows


def anchor_exists(rel, anchor):
    p = os.path.join(ROOT, rel)
    if not os.path.isfile(p):
        return False
    return anchor in open(p, encoding="utf-8", errors="replace").read()


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:300]) if detail and not cond else ""))

    totals, nfiles = scan_files()
    for k in CATS:
        check("A v2 模式类 %s == 基线 %d（实测 %d，零余量）" % (k, BASELINE[k], totals[k]),
              totals[k] == BASELINE[k], totals)
    check("A v2 模式类合计 == 基线 %d（实测 %d，零余量）" % (TOTAL_BASELINE, sum(totals.values())),
          sum(totals.values()) == TOTAL_BASELINE, totals)
    # T1.4 删除 12 个 legacy cpp_lower_*.c 后扫描面 = cc 五单元 + 36 个 cpp/c/*.c = 41 文件；
    # SPLIT-CC Spl-1 把 cc/ctx.c 纳入 = 42 文件；SPLIT-1b 把 cc/lex/lex_pp.c 纳入 = 43 文件；
    # SPLIT-2b 把 cc/cg/trirv_isa.h + be_asm.c + be_obj.c + be_obj_write.c 纳入 = 47 文件；
    # SPLIT-2c 2c-0 把 be_shared.h + be_cg_types.h + be_link_types.h + be_standalone.h 纳入 = 51 文件；
    # SPLIT-2c 2c-1 把 be_cg_state.c 纳入 = 52 文件；
    # SPLIT-2c 2c-2 把 be_cg_record_emit.c 纳入 = 53 文件；
    # SPLIT-2c 2c-3 把 be_cg_eval.c 纳入 = 54 文件；
    # SPLIT-4 把 fe_c.c 纳入 = 60 文件；SPLIT-5 5-1 把 hir_gen.c 纳入 = 61 文件；5-2 把 be_tvo.c 纳入 = 62 文件；5-3 把 be_float.c 纳入 = 63 文件；5-4 把 driver 两文件与 main.c 纳入 = 66 文件。
    check("A 扫描面覆盖 cc 二十四单元 + cpp/c/*.c（%d 文件）" % nfiles, nfiles >= 60, nfiles)

    doc = open(DOC, encoding="utf-8").read()
    rows = parse_blocks(doc)
    check("B unsafe-surface.md 可解析登记块表（%d 行 <= %d）" % (len(rows), MAX_BLOCKS),
          0 < len(rows) <= MAX_BLOCKS, rows)
    ids = [r[0] for r in rows]
    check("B 登记 ID 不重复", len(ids) == len(set(ids)), ids)
    for rid, rel, anchor in rows:
        check("B %s 文件存在：%s" % (rid, rel), os.path.isfile(os.path.join(ROOT, rel)), rel)
        check("B %s 锚点存在：%s @ %s" % (rid, rel, anchor), anchor_exists(rel, anchor), anchor)

    if "--red" in sys.argv:
        demo = "int f(void){ char tmp[8]; strcpy(a,b); return (int)(Node*)p; }\n"
        dc = scan_text(demo)
        check("C 红自证：注入 unbounded_strfmt/fixed_char_buf/raw_ptr_cast 三类必被数出",
              all(dc[k] >= 1 for k in PATTERNS), dc)
        check("C 红自证：缺锚点符号必被判不存在", not anchor_exists("cc/cc.c", "__unsafe_block_not_a_symbol__"))
        # 单遍词法边界：引号/转义/注释内含定界符/行续行都不能吞掉其后的真实命中。
        lex_cases = [
            ("双引号字符字面量", "char q='\"'; strcpy(a,b); char buf[8]; (Node*)p;\n"),
            ("单引号字符字面量", "char q='\\''; strcpy(a,b); char buf[8]; (Node*)p;\n"),
            ("反斜杠字符字面量", "char q='\\\\'; strcpy(a,b); char buf[8]; (Node*)p;\n"),
            ("字符串内块注释符", 'char *s="/* x */"; strcpy(a,b); char buf[8]; (Node*)p;\n'),
            ("字符串内行注释符", 'char *s="// x"; strcpy(a,b); char buf[8]; (Node*)p;\n'),
            ("块注释内引号", '/* " \' */ strcpy(a,b); char buf[8]; (Node*)p;\n'),
            ("行注释内引号", '// " \'\nstrcpy(a,b); char buf[8]; (Node*)p;\n'),
            ("续行尾反斜杠后引号", 'char *s="a\\\nb"; strcpy(a,b); char buf[8]; (Node*)p;\n'),
        ]
        for tag, snip in lex_cases:
            got = scan_text(snip)
            check("C 词法边界红自证：%s 之后三类命中仍保留" % tag,
                  all(got[k] >= 1 for k in PATTERNS), got)
        try:
            strip_source('char *s="a\nb";\n')
            cross_bad = False
        except ValueError:
            cross_bad = True
        check("C 未闭合跨行字符串硬报错（无续行）", cross_bad)
        sample = 'char *s="a\\\nb"; /* " */ strcpy(a,b);\n'
        stripped = strip_source(sample)
        check("C strip_source 等长/行数不变量", len(stripped) == len(sample)
              and stripped.count("\n") == sample.count("\n"),
              (len(stripped), len(sample), stripped.count("\n"), sample.count("\n")))
        plus = dict(totals)
        plus["unbounded_strfmt"] += 1
        check("C 零余量棘轮能红：unbounded_strfmt +1 必报", bool(baseline_violations(plus)), plus)
        minus = dict(totals)
        minus["fixed_char_buf"] -= 1
        check("C 零余量棘轮能红：固定基线下调不重锚也必报", bool(baseline_violations(minus)), minus)
        check("C 零余量棘轮能绿：当前实测零违规", not baseline_violations(totals), totals)

    print("UNSAFE_BLOCK_LOCK %d PASS / %d FAIL（模式类 %s，合计 %d/%d）"
          % (ok, bad, totals, sum(totals.values()), TOTAL_BASELINE))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    if "--inventory" in sys.argv:
        for (k, norm), n in sorted(inventory_records().items()):
            print("%s\t%d\t%s" % (k, n, norm))
        sys.exit(0)
    sys.exit(main())
