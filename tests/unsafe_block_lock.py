#!/usr/bin/env python3
"""BASE-A2 编译器源码 unsafe 面只减不增锁（0 碰 cc.c、0 碰堆）。

口径：docs/arch/unsafe-surface.md。
  1) 模式类计数（去注释/字符串后）：unbounded_strfmt / fixed_char_buf / raw_ptr_cast 各自及合计不得超过基线；
  2) allowlist 块表：从 unsafe-surface.md 的「已登记 unsafe 块」表解析，行数 <= MAX_BLOCKS，
     每行文件存在且锚点符号在文件中出现，ID 不重复。

--red 自证：对三类模式各注入一个假片段、并验证缺锚点检测能报红。
"""
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
DOC = os.path.join(ROOT, "docs", "arch", "unsafe-surface.md")
SCAN_CC = ["cc/cc.c", "cc/type.c", "cc/hir.c", "cc/arena.c", "cc/declit.c", "cc/ctx.c"]
SCAN_CPP_GLOB = "cpp/c"

BASELINE = {
    "unbounded_strfmt": 31,
    "fixed_char_buf": 182,
    "raw_ptr_cast": 140,
}
TOTAL_BASELINE = sum(BASELINE.values())
MAX_BLOCKS = 12

PATTERNS = {
    "unbounded_strfmt": re.compile(r"\b(?:strcpy|strcat|sprintf|vsprintf|sscanf|fscanf)\s*\("),
    "fixed_char_buf": re.compile(r"\bchar\s+[A-Za-z_]\w*\s*\[\s*\d+\s*\]"),
    "raw_ptr_cast": re.compile(r"\(\s*(?:const\s+)?[A-Za-z_]\w*(?:\s+[A-Za-z_]\w*)*\s*\*+\s*\)"),
}


def strip_source(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    text = re.sub(r'"(?:\\.|[^"\\])*"', '""', text)
    text = re.sub(r"'(?:\\.|[^'\\])*'", "''", text)
    return text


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
    for k in ("unbounded_strfmt", "fixed_char_buf", "raw_ptr_cast"):
        check("A 模式类 %s <= 基线 %d（实测 %d）" % (k, BASELINE[k], totals[k]),
              totals[k] <= BASELINE[k], totals)
    check("A 模式类合计 <= 基线 %d（实测 %d）" % (TOTAL_BASELINE, sum(totals.values())),
          sum(totals.values()) <= TOTAL_BASELINE, totals)
    # T1.4 删除 12 个 legacy cpp_lower_*.c 后扫描面 = cc 五单元 + 36 个 cpp/c/*.c = 41 文件；
    # SPLIT-CC Spl-1 把 cc/ctx.c 纳入 = 42 文件（cc 六单元 + 36 cpp/c）。
    check("A 扫描面覆盖 cc 六单元 + cpp/c/*.c（%d 文件）" % nfiles, nfiles >= 42, nfiles)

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

    print("UNSAFE_BLOCK_LOCK %d PASS / %d FAIL（模式类 %s，合计 %d/%d）"
          % (ok, bad, totals, sum(totals.values()), TOTAL_BASELINE))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
