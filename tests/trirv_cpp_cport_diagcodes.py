#!/usr/bin/env python3
"""cpp cport 诊断码覆盖矩阵（0.1.10）。
六个 SemaError 码 E0/N8/K1/K2/K3/R1 各至少一例：Python 与 C 的
异常类 + 码逐条一致（文案不计）。"""
import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
CODE_RE = re.compile(r"\b(E0|N8|K1|K2|K3|R1)\b")

CASES = {
    "E0": "int main(){ return x; }\n",
    "N8": "void f(int& r) { }\nint main(){ f(42); return 0; }\n",
    "K1": "class A { int x; public: A():x(0){} void c() const { x = 1; } };\n"
          "int main(){ return 0; }\n",
    "K2": "class A { public: void m(){} void c() const { m(); } };\n"
          "int main(){ return 0; }\n",
    "K3": "class A { public: int x; A():x(0){} };\n"
          "int main(){ const A a; a.x = 1; return 0; }\n",
    "R1": "int& f(){ return 42; }\nint main(){ return 0; }\n",
}


def build():
    out = os.path.join(tempfile.gettempdir(), f"tricpp_diag_{os.getpid()}")
    srcs = sorted(glob.glob(os.path.join(CSRC, "*.c")))
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", CSRC, "-o", out] + srcs,
                       capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"tricpp 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def main():
    binp = build()
    tmp = tempfile.mkdtemp(prefix="diag_")
    ok = fail = 0
    for code, src in CASES.items():
        f = os.path.join(tmp, code + ".cpp")
        open(f, "w").write(src)
        p = subprocess.run([sys.executable, os.path.join(ROOT, "cpp", "transpiler.py"),
                            f, os.path.join(tmp, code + ".c")],
                           capture_output=True, text=True, timeout=180)
        c = subprocess.run([binp, "selftest-check", f], capture_output=True,
                           text=True, timeout=180, errors="replace")
        pc = CODE_RE.search(p.stderr) if p.returncode else None
        cc = CODE_RE.search(c.stderr) if c.returncode else None
        good = (p.returncode != 0 and c.returncode != 0 and
                pc and cc and pc.group(1) == code and cc.group(1) == code)
        if good:
            ok += 1
        else:
            fail += 1
            print(f"  FAIL [{code}] py_rc={p.returncode} c_rc={c.returncode} "
                  f"py=[{pc.group(1) if pc else '-'}] "
                  f"c=[{cc.group(1) if cc else '-'}] "
                  f"cmsg={c.stderr.strip()[:60]}")
    print(f"cpp cport 诊断码矩阵：{ok} PASS / {fail} FAIL")
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
