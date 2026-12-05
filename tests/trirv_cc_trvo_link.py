#!/usr/bin/env python3
"""TRVO 跨单元链接正确性——库单元的字符串引用（主路线 trirv_cc，分离编译）。

背景（2026-12-05 做自举堆分桶测量时挖出）：`-l xxx.trvo` 导入的库单元里，函数体对字符串
字面量的引用 `&__str_k` 从未被按「本单元」改名——改名只扫当时已在 TVO_OUT 里的行，而
TRVO 文件的 STR 记录排在 FUNC 之前，本单元的代码行永远错过自己的改名，反被**后面**
导入的、恰好有同号 STR 记录的单元改写成错误下标；没人改名的则落到合并 STRSEG 的
前缀上。生产拓扑（main + libc + musl + rt）实测受害：rt 的 strerror / perror / "%s" 的
"(null)" 整体错位一格，libc 的 OOM 提示被改成 rt 的 "(null)"。主单元自己的字符串不受
影响，所以既有测试全部没照到。

测什么（期望值一律按源码里的字面量在 Python 里现算，不从 VM 读）：
  A 多单元、多种链接序：每个库函数打印/返回的都是自己的字符串（含 16 条字符串的单元：
    `&__str_1` 与 `&__str_12` 不得互混）
  B 汇编层：导入函数体里不残留落到导入串区间的未改名 `&__str_k`；`__strimp_j` 的 j
    落在导入串区间
  C 转发闭包：mid 单元 `-l` 了 u3 再导出 .trvo，下游只链 mid——u3 的字符串仍须正确
  D 生产拓扑：libc + musl + rt 的 strerror 全表逐条等于 tri_port_rt.c 的字面量
  E libc 堆耗尽提示：malloc 超限 → "[trirv libc] out of memory"、exit 134
"""
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = _bootstrap._R
VM = os.path.join("vm", "bin", "trirv_vm")
PROD_LIBS = (("libc", "cc/trirv_libc.c", []), ("musl", "cc/trirv_musl.c", []),
             ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"]))

DECL = "int write(int fd, const void *buf, int n);\n"


def line_fn(name):
    """各单元自带的 static 打印助手（不同单元同名 static 是否冲突是另一条缺陷，这里先避开）。"""
    return ('static void %s(const char *s) { int n = 0; while (s[n]) n++; write(2, s, n); '
            'write(2, "\\n", 1); }\n' % name)


LINE_FN = line_fn("line")

U1 = DECL + '''
void u1_print(void) { write(2, "U1-A ", 5); write(2, "U1-B\\n", 5); }
const char *u1_table(void) { return "U1-T"; }
'''
U2 = DECL + '''
const char *u2_msg(void) { return "[u2] out of memory\\n"; }
'''
# 与 cpp/c/port/tri_port_rt.c 同序："(null)" 在最前，其后是 strerror 全表，再是 perror 两串
U3_TABLE = [(0, "Success"), (2, "No such file or directory"), (4, "Interrupted system call"),
            (5, "Input/output error"), (9, "Bad file descriptor"), (11, "Resource temporarily unavailable"),
            (12, "Out of memory"), (13, "Permission denied"), (17, "File exists"),
            (22, "Invalid argument"), (28, "No space left on device")]
U3 = DECL + '''
static const char *u3_null(const char *s) { if (!s) s = "(null)"; return s; }
char *u3_strerror(int e) {
    switch (e) {
''' + "".join('    case %d: return "%s";\n' % (c, t) for c, t in U3_TABLE) + '''    default: return "Unknown error";
    }
}
const char *u3_pfx(void) { return "%s: "; }
const char *u3_err(void) { return "syscall error\\n"; }
'''
U3_LINES = ["(null)"] + [t for _, t in U3_TABLE] + ["Unknown error", "%s: ", "syscall error"]

SRC = {"u1": U1, "u2": U2, "u3": U3}
EXTERN = {"u1": "void u1_print(void); const char *u1_table(void);\n",
          "u2": "const char *u2_msg(void);\n",
          "u3": "char *u3_strerror(int e); const char *u3_null(const char *s);\n"
                "const char *u3_pfx(void); const char *u3_err(void);\n"}
# 单元 → (main 里的调用语句, 期望输出文本)。带 '\n' 的字面量（u2_msg / u3_err）经 line() 再补一个
# 换行 → 空行，期望按源码字面量如实拼出。
U3_CALL = ("line(u3_null(0));\n    " + "".join("line(u3_strerror(%d)); " % c for c, _ in U3_TABLE)
           + "line(u3_strerror(999));\n    line(u3_pfx()); line(u3_err());")
CALLS = {
    "u1": ("u1_print(); line(u1_table());", "U1-A U1-B\nU1-T\n"),
    "u2": ("line(u2_msg());", "[u2] out of memory\n\n"),
    "u3": (U3_CALL, "".join(t + "\n" for t in U3_LINES[:-1]) + "syscall error\n\n"),
}


def run(cmd, timeout=300):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace", timeout=timeout)


def rel(p):
    return os.path.relpath(p, ROOT)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-500:]) if detail else ""))

    from _build_cache import sync_cc_bin
    sync_cc_bin()
    cc = os.path.join("cc", "bin", "trirv_cc")
    d = os.path.dirname(_bootstrap.scratch("trvo_link"))
    trvo = {}
    for name, text in SRC.items():
        with open(os.path.join(d, name + ".c"), "w") as fp:
            fp.write(text)
        trvo[name] = os.path.join(d, name + ".trvo")
        r = run([cc, rel(os.path.join(d, name + ".c")), rel(trvo[name])])
        check("A 导出 %s.trvo" % name, r.returncode == 0, r.stderr[-200:])

    def build(tag, main_src, libs):
        """libs = .trvo 路径列表（按链接序）。返回 (编译结果, 产物, 汇编路径)。"""
        mp, out, asm = (os.path.join(d, "main_%s.%s" % (tag, ext)) for ext in ("c", "trv", "asm"))
        with open(mp, "w") as fp:
            fp.write(main_src)
        r = run([cc, rel(mp), rel(out), rel(asm)] + sum([["-l", rel(p)] for p in libs], []))
        return r, out, asm

    def vm_out(path):
        r = run([VM, rel(path)])
        return r.stdout + "\n".join(ln for ln in r.stderr.splitlines() if not ln.startswith("[TriRV")), r.stderr

    # ---------- A. 多单元、多种链接序 ----------
    for tag, units in (("123", ["u1", "u2", "u3"]), ("312", ["u3", "u1", "u2"]),
                       ("231", ["u2", "u3", "u1"]), ("1", ["u1"]), ("3", ["u3"]), ("12", ["u1", "u2"])):
        body = "".join(CALLS[u][0] + "\n    " for u in units)
        want = "MAIN-0\n" + "".join(CALLS[u][1] for u in units)
        m = (DECL + "".join(EXTERN[u] for u in units) + LINE_FN + "int main(void) {\n    "
             + 'line("MAIN-0");\n    ' + body + "return 0;\n}\n")
        r, out, _ = build(tag, m, [trvo[u] for u in units])
        got = vm_out(out)[0] if r.returncode == 0 else ""
        check("A 链接序 %s：每个库函数拿到自己的字符串" % tag,
              r.returncode == 0 and got == want, (r.stderr[-200:] if r.returncode else "", got, want))

    # ---------- B. 汇编层 ----------
    units = ["u1", "u2", "u3"]
    m = (DECL + "".join(EXTERN[u] for u in units) + LINE_FN
         + "int main(void) {\n    u1_print(); line(u1_table()); line(u2_msg());\n"
         "    line(u3_strerror(0)); line(u3_pfx());\n    return 0;\n}\n")
    r, out, asm = build("asm", m, [trvo[u] for u in units])
    text = open(asm, errors="replace").read() if r.returncode == 0 else ""
    n_imp = 3 + 1 + len(U3_LINES)                 # 导入串总数 = 合并 STRSEG 的前缀长度
    raw_bad, imp_bad, fn = [], [], None
    for ln in text.splitlines():
        m2 = re.match(r"^([A-Za-z_][A-Za-z0-9_]*|_X\d+_\w+):$", ln)
        if m2:
            fn = m2.group(1)
        for kind, idx in re.findall(r"&(__strimp_|__str_)(\d+)", ln):
            if kind == "__str_" and int(idx) < n_imp:
                raw_bad.append((fn, ln.strip()))
            if kind == "__strimp_" and int(idx) >= n_imp:
                imp_bad.append((fn, ln.strip()))
    check("B 导入函数体里没有落到导入串区间的未改名 &__str_k（%d 条）" % len(raw_bad), r.returncode == 0 and not raw_bad,
          raw_bad[:4])
    check("B __strimp_j 的 j 全在导入串区间 [0, %d)" % n_imp, not imp_bad, imp_bad[:4])
    refs = sorted(set(int(i) for i in re.findall(r"&__strimp_(\d+)", text)))
    check("B 导入函数的每条字符串都经 __strimp_ 取到（下标集合 = [0, %d)）" % n_imp,
          refs == list(range(n_imp)), refs)

    # ---------- C. 转发闭包 ----------
    mp, midp = os.path.join(d, "mid.c"), os.path.join(d, "mid.trvo")
    with open(mp, "w") as fp:
        fp.write(DECL + EXTERN["u3"] + line_fn("mid_line") + '''
void mid_report(int e) { mid_line(u3_strerror(e)); }
const char *mid_own(void) { return "MID-OWN"; }
''')
    r = run([cc, rel(mp), rel(midp), "-l", rel(trvo["u3"])])
    check("C mid 单元（自带 1 条串）-l u3 后导出 .trvo", r.returncode == 0, r.stderr[-300:])
    r, out, _ = build("fwd", DECL + "void mid_report(int e); const char *mid_own(void);\n"
                      "char *u3_strerror(int e);\n" + LINE_FN
                      + "int main(void) {\n    mid_report(2); line(mid_own()); line(u3_strerror(12));\n"
                      "    line(u3_strerror(28));\n    return 0;\n}\n", [midp])
    got = vm_out(out)[0] if r.returncode == 0 else ""
    want = "No such file or directory\nMID-OWN\nOut of memory\nNo space left on device\n"
    check("C 下游只链 mid：转发来的 u3 字符串与 mid 自己的字符串都正确",
          r.returncode == 0 and got == want, (r.stderr[-200:], got, want))

    # ---------- D. 生产拓扑 libc + musl + rt ----------
    libs = []
    for name, path, extra in PROD_LIBS:
        lp = os.path.join(d, "prod_%s.trvo" % name)
        r = run([cc, path, rel(lp)] + extra)
        check("D 导出 %s.trvo" % name, r.returncode == 0, r.stderr[-200:])
        libs.append(lp)
    codes = [c for c, _ in U3_TABLE] + [999]
    m = (DECL + "char *strerror(int e); int strlen(const char *s);\nint main(void) {\n    int cs[%d]; int i;\n"
         % len(codes) + "".join("    cs[%d]=%d;\n" % (i, c) for i, c in enumerate(codes))
         + "    for (i = 0; i < %d; i++) { char *s = strerror(cs[i]); write(2, s, strlen(s)); write(2, \"\\n\", 1); }\n"
         % len(codes) + "    return 0;\n}\n")
    r, out, _ = build("prod", m, libs)
    got = vm_out(out)[0] if r.returncode == 0 else ""
    want = "\n".join(dict(U3_TABLE).get(c, "Unknown error") for c in codes) + "\n"
    check("D strerror 全表逐条等于 tri_port_rt.c 的字面量（libc + musl + rt）",
          r.returncode == 0 and got == want, (r.stderr[-200:], got, want))

    # ---------- E. libc 堆耗尽提示 ----------
    r, out, _ = build("oom", "int *malloc(int n);\nint main(void) { int *p = malloc(60000000); "
                      "p[0] = 1; return p[0] - 1; }\n", libs)
    got, err = vm_out(out) if r.returncode == 0 else ("", "")
    m2 = re.search(r"exit=(\d+)", err)
    check("E malloc 超限：stderr 是 \"[trirv libc] out of memory\"，exit 134",
          r.returncode == 0 and got == "[trirv libc] out of memory\n"
          and m2 is not None and int(m2.group(1)) == 134, (r.stderr[-200:], got, err[-200:]))

    print("TRVO 跨单元字符串引用：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
