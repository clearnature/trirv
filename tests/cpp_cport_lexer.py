#!/usr/bin/env python3
"""cpp C 移植 lexer 契约套件（0.1.3；W3.6 冻结快照版）。
130 语料 + 14 手工探针（PUNCTS 最长前缀/字符串转义/块注释跨行/错误行号）：
C lexer 的 TSV dump SHA-256 命中冻结快照（KIND\\x1fVAL\\x1fLINE；
错误=LEXERROR\\x1fline）；不再 import Python lexer。"""
import glob
import hashlib
import os
import re
import subprocess
import sys
import tempfile

from _build_cache import build_cport
from _frozen_frontend import snapshot

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")


def build_tricpp():
    return build_cport()


PROBES = [
    ("punct-prefix", "int main(void) { int x = 1 <<<= 2; }"),   # << 后回落 < <=
    ("punct-arrow-chain", "struct S { int x; }; int f(struct S* s) { return s->x; } int main(void) { S s2; return 0; }"),
    ("plus-chain", "int main(void) { int a = 1; return a+++1; }"),   # ++ 后 +
    ("shift-assign", "int main(void) { int x = 1; x >>= 1; return x; }"),
    ("colon-vs-ns", "namespace n { int f(void) { return 0; } } int main(void) { return n::f(); }"),
    ("str-escape", 'int main(void) { char* s = "a\\"b\\tc"; return 0; }'),
    ("block-comment-lines", "int main(void) {\n  /* a\n b\n c */\n  return 1;\n}"),
    ("line-comment", "// lead\nint main(void) { return 2; } // tail"),
    ("num-forms", "int main(void) { int x = 0x1F; int y = 1.5; return x; }"),
    ("ident-digits", "int main(void) { int _a1b = 7; return _a1b; }"),
    ("illegal-char-line2", "int main(void) {\n  int x = 1 @ 2;\n  return 0;\n}"),
    ("unclosed-str-line3", "int main(void) {\n  int a = 1;\n  char* s = \"abc;\n  return 0;\n}"),
    ("unclosed-comment", "int main(void) { return 0; } /* oops"),
    ("nul-byte", "int main(void) { int x = 1; } int\x00main(void) { return 0; }"),
]


def main():
    binp = build_tricpp()
    corpus = sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp")))
    cases = [(f"corpus:{os.path.basename(f)}", open(f).read()) for f in corpus]
    cases += PROBES
    frozen = snapshot().get("lexer_sha256", {})
    fails = []
    for (tag, src) in cases:
        # C 侧
        cfile = os.path.join(tempfile.gettempdir(), f"clex_case_{os.getpid()}.cpp")
        open(cfile, "w").write(src)
        r = subprocess.run([binp, "selftest-lex", cfile],
                           capture_output=True, text=True, timeout=180,
                           errors="replace")
        if r.returncode == 2:
            m = re.search(r"L(\d+):", r.stderr)
            c_dump = f"LEXERROR\x1f{m.group(1) if m else 0}"
        else:
            c_dump = r.stdout.rstrip("\n")
        got = hashlib.sha256(c_dump.encode()).hexdigest()
        want = frozen.get(tag)
        if r.returncode not in (0, 2):
            fails.append((tag, f"tricpp exit={r.returncode} {r.stderr[:80]}"))
        elif want is None:
            fails.append((tag, "冻结快照缺条目"))
        elif got != want:
            fails.append((tag, f"dump sha {got[:16]} != 冻结 {want[:16]}"))
    print(f"lexer 差分：{len(cases)} 语料，恒等 {len(cases) - len(fails)}，"
          f"分歧 {len(fails)}")
    for (tag, msg) in fails[:10]:
        print(f"  FAIL [{tag}] {msg}")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
