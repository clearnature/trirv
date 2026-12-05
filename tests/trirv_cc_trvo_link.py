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
  E libc 堆耗尽提示：malloc 超限 → "[trirv libc] out of memory"、exit 134；
    负长度（malloc/calloc/realloc）→ "[trirv libc] malloc: negative size"、exit 134，不再静默破坏堆；
    零长度（malloc(0)/realloc(p,0)）语义不变
  F 地址初值：库单元里 const char *g="…" / int *p=&x / 成员与数组里的地址 / 带加数的地址
    （arr+1、"…"+3）在主单元布局不同（40 个垫片全局 + 自带字符串）时仍指向对的地址；
    经 mid 单元转发闭包后再链一次
  G static 函数：不同单元（含主单元）各有一个同名 static 函数能链接且各调各的；
    主单元调用未定义的外部函数时，即使某库里有同名 static 也不得被静默绑上
  H 类型字段与记录长度：含空白的类型名（long long[8] / unsigned long long / 只在库里
    定义的 struct）的 GLOB 尺寸与数据正确、PARAM 类型完整；600 元素初始化数组
    （hex > 1024 字符）的初值不丢
  I static 函数的前向引用：static 函数调用同单元里靠后定义的 static（含相互递归）经
    多单元链接后仍指向本单元的实现；最终编码轮的未定义标签是硬错误（不再静默编成跳转 0），
    一次报全；TRV_UNRESOLVED=ignore-all 是部分链接的显式出口（仍逐个点名并写明后果）
  J static 原型的内部链接传播（M2-2/S2，2026-12-06 修复）：`static int g(void);` 之后的无 static
    定义按 C11 6.2.2p4 是内部链接——不外导，与另一 TU 的同名外部函数并存；`extern` 原型不清除
    已确定的内部链接。J2：同一 TU 内内外链接混用（6.2.2p7 UB）必须报 clang 同文诊断、不留产物。
    （修复前：原型表不记 static，定义被当外部导出，同链报假 duplicate；以 XFAIL 入册过。）

同根背景：TRVO 曾不是可重定位格式——导入单元代码里的字符串引用不按本单元改名（已修），
地址初值把导出时的绝对地址烘焙进 GLOB 数据（F），static 函数被当全局符号导出（G）。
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
const char *u3_null(const char *s) { if (!s) s = "(null)"; return s; }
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


def run(cmd, timeout=300, env=None):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace", timeout=timeout, env=env)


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

    # 负长度（2026-12-05，核对「尺寸算术溢出」一类风险时实测）：尺寸算术出错（负的元素个数/字节数）
    # 传到分配器，旧行为是 need 变负 → 首个空闲块「够大」→ 切分点落在块头之前、再向空闲链插入
    # 一个假块——malloc(-40) 在空闲链非空时无诊断返回并静默破坏堆；空闲链为空时 brk 收缩失败，
    # 报成「out of memory」。45-trit 字上乘法溢出不可达（对象上限 3^14、堆 5e7），咽喉点只有这一个
    # 入口：负长度一律诚实失败，calloc/realloc 的负长度同样汇到此处。malloc(0)/realloc(p,0) 不受影响
    # （期望 12 = malloc(0) 非空 ×10 + realloc(p,0) 返回 0 ×2，改动前实测）。
    NEG_MSG = "[trirv libc] malloc: negative size\n"
    NEG_DECL = ("int *malloc(int n);\nint *calloc(int n, int sz);\nint *realloc(int *p, int n);\n"
                "void free(int *p);\n")

    def expect_abort(tag, src, label):
        r, out, _ = build(tag, src, libs)
        got, err = vm_out(out) if r.returncode == 0 else ("", "")
        m3 = re.search(r"exit=(\d+)", err)
        check(label, r.returncode == 0 and got == NEG_MSG and m3 is not None and int(m3.group(1)) == 134,
              (r.stderr[-200:], got, err[-200:]))

    expect_abort("neg_malloc", NEG_DECL + "int main(void) { int *p = malloc(40); p[0] = 7; free(p); "
                 "p = malloc(-40); p[0] = 1; return 0; }\n",
                 "E malloc 负长度（空闲链非空）：\"[trirv libc] malloc: negative size\"，exit 134，不再静默破坏堆")
    expect_abort("neg_calloc", NEG_DECL + "int main(void) { int *p = calloc(-1, 9); p[0] = 1; return 0; }\n",
                 "E calloc 负长度：同一提示、exit 134")
    expect_abort("neg_realloc", NEG_DECL + "int main(void) { int *p = malloc(18); p[0] = 1; "
                  "p = realloc(p, -1); p[0] = 2; return 0; }\n",
                  "E realloc 负长度：同一提示、exit 134")
    r, out, _ = build("zero", NEG_DECL + "int main(void) { int *p = malloc(0); int *q = malloc(18); "
                      "q[0] = 3; q = realloc(q, 0); return (p != 0) * 10 + (q == 0) * 2; }\n", libs)
    _, err = vm_out(out) if r.returncode == 0 else ("", "")
    m3 = re.search(r"exit=(\d+)", err)
    check("E malloc(0) 非空、realloc(p,0) 释放并返回 0（守卫不影响零长度）",
          r.returncode == 0 and m3 is not None and int(m3.group(1)) == 12, (r.stderr[-200:], err[-200:]))

    # ---------- F. 地址初值（重定位） ----------
    ADR = DECL + '''
int x = 5;
int y = 7;
int arr[4] = {1, 2, 3, 4};
int *p = &x;
int *q = &y;
struct S { int a; const char *s; int *pp; };
struct S s1 = {7, "IN-STRUCT", &y};
const char *g = "LIB-G";
const char *tab[2] = {"T0", "T1"};
int *ptab[2] = {&x, &y};
const char *off = "OFFSET-STRING" + 3;
int *ap = arr + 1;
int get_px(void) { return *p; }
int get_qy(void) { return *q; }
int get_sa(void) { return s1.a; }
const char *get_ss(void) { return s1.s; }
int get_spp(void) { return *s1.pp; }
const char *get_g(void) { return g; }
const char *get_tab(int i) { return tab[i]; }
int get_ptab(int i) { return *ptab[i]; }
const char *get_off(void) { return off; }
int get_ap(void) { return *ap; }
'''
    ADR_EXTERN = ("int get_px(void); int get_qy(void); int get_sa(void); const char *get_ss(void);\n"
                  "int get_spp(void); const char *get_g(void); const char *get_tab(int i);\n"
                  "int get_ptab(int i); const char *get_off(void); int get_ap(void);\n")
    with open(os.path.join(d, "adr.c"), "w") as fp:
        fp.write(ADR)
    adrp = os.path.join(d, "adr.trvo")
    r = run([cc, rel(os.path.join(d, "adr.c")), rel(adrp)])
    check("F 导出 adr.trvo（10 个带地址初值的全局）", r.returncode == 0, r.stderr[-300:])
    pad = "".join("int pad%d[%d];\n" % (i, 50 + i) for i in range(40))        # 把主单元的全局区垫长
    ADR_MAIN = (DECL + ADR_EXTERN + pad + 'const char *own = "OWN-STRING";\n' + LINE_FN + "int main(void) {\n"
                "    pad0[3] = 1;\n"
                '    line(own); line(get_ss()); line(get_g()); line(get_tab(0)); line(get_tab(1)); line(get_off());\n'
                "    { char b[32]; int n = 0; int vs[7]; int i;\n"
                "      vs[0] = get_px(); vs[1] = get_qy(); vs[2] = get_sa(); vs[3] = get_spp();\n"
                "      vs[4] = get_ptab(0); vs[5] = get_ptab(1); vs[6] = get_ap();\n"
                "      for (i = 0; i < 7; i++) { b[n++] = (char)('0' + vs[i]); b[n++] = ' '; }\n"
                '      b[n++] = (char)(\'0\' + pad0[3]); b[n] = 0; line(b); }\n'
                "    return pad0[3] - 1;\n}\n")
    ADR_WANT = ("OWN-STRING\nIN-STRUCT\nLIB-G\nT0\nT1\nSET-STRING\n"
                "5 7 7 7 5 7 2 1\n")
    r, out, _ = build("adr", ADR_MAIN, [adrp])
    got = vm_out(out)[0] if r.returncode == 0 else ""
    check("F 库单元的地址初值在主单元布局不同时仍正确（全局/字符串/成员/数组/加数）",
          r.returncode == 0 and got == ADR_WANT, (r.stderr[-200:] if r.returncode else "", got, ADR_WANT))
    # 转发闭包：mid 单元 -l adr 再导出，下游只链 mid
    mp, midp2 = os.path.join(d, "adrmid.c"), os.path.join(d, "adrmid.trvo")
    with open(mp, "w") as fp:
        fp.write(DECL + ADR_EXTERN + "const char *adrmid_own(void) { return \"MID2-OWN\"; }\n"
                 "int adrmid_y(void) { return get_qy(); }\n")
    r = run([cc, rel(mp), rel(midp2), "-l", rel(adrp)])
    check("F mid 单元 -l adr 后导出 .trvo", r.returncode == 0, r.stderr[-300:])
    m = ADR_MAIN.replace('line(own); line(get_ss());', 'line(adrmid_own()); line(get_ss());').replace(
        "int get_px(void);", "const char *adrmid_own(void); int get_px(void);")
    r, out, _ = build("adrfwd", m, [midp2])
    got = vm_out(out)[0] if r.returncode == 0 else ""
    check("F 经 mid 转发后地址初值仍正确", r.returncode == 0 and got == ADR_WANT.replace("OWN-STRING", "MID2-OWN"),
          (r.stderr[-200:] if r.returncode else "", got))

    # ---------- G. static 函数 ----------
    with open(os.path.join(d, "s1.c"), "w") as fp:
        fp.write("static int helper(int v) { return v + 1; }\n"
                 "int s1_call(int v) { return helper(v) * 10; }\n"
                 "int s1_indirect(int v) { int (*fp)(int) = helper; return fp(v) + 5; }\n")
    with open(os.path.join(d, "s2.c"), "w") as fp:
        fp.write("static int helper(int v) { return v + 2; }\n"
                 "int s2_call(int v) { return helper(v) * 100; }\n")
    with open(os.path.join(d, "sx.c"), "w") as fp:
        fp.write("static int nope(void) { return 42; }\nint sx_call(void) { return nope(); }\n")
    stv = {}
    for name in ("s1", "s2", "sx"):
        stv[name] = os.path.join(d, name + ".trvo")
        r = run([cc, rel(os.path.join(d, name + ".c")), rel(stv[name])])
        check("G 导出 %s.trvo（含 static 函数）" % name, r.returncode == 0, r.stderr[-200:])
    s1txt = open(stv["s1"], errors="replace").read()
    check("G TRVO 文本：static 函数带 static 标记（FUNC helper 1 static）", "FUNC helper 1 static" in s1txt,
          [ln for ln in s1txt.splitlines() if ln.startswith("FUNC")])
    m = (DECL + "int s1_call(int v); int s1_indirect(int v); int s2_call(int v);\n" + LINE_FN
         + "static int helper(int v) { return v + 3; }\n"
         + "int main(void) {\n    char b[16]; int n = 0; int vs[4]; int i;\n"
         "      vs[0] = helper(0); vs[1] = s1_call(0); vs[2] = s2_call(0); vs[3] = s1_indirect(0);\n"
         "      for (i = 0; i < 4; i++) { b[n++] = (char)('0' + vs[i] / 100); b[n++] = (char)('0' + vs[i] / 10 % 10);\n"
         "                             b[n++] = (char)('0' + vs[i] % 10); b[n++] = ' '; }\n"
         "      b[n] = 0; line(b);\n      return 0;\n}\n")
    r, out, asm = build("st", m, [stv["s1"], stv["s2"]])
    got = vm_out(out)[0] if r.returncode == 0 else ""
    check("G 三个单元各有一个同名 static helper：能链接，且各调各的（含库内经函数指针调用）",
          r.returncode == 0 and got == "003 010 200 006 \n", (r.stderr[-200:], got))
    text = open(asm, errors="replace").read() if r.returncode == 0 else ""
    labels = re.findall(r"^(\w+):$", text, re.M)
    check("G 汇编里 helper 标签只有主单元的 1 个原名 + 每个导入单元 1 个带单元前缀的名字",
          labels.count("helper") == 1 and len([x for x in labels if x.endswith("_helper") and x != "helper"]) == 2,
          [x for x in labels if "helper" in x])
    r, out, _ = build("undef", DECL + "int nope(void); int sx_call(void);\n" + LINE_FN
                      + "int main(void) {\n    char b[8]; b[0] = (char)('0' + sx_call() / 10); b[1] = (char)('0' + sx_call() % 10);\n"
                      "    b[2] = ' '; b[3] = (char)('0' + nope()); b[4] = 0; line(b); return 0;\n}\n", [stv["sx"]])
    check("G 主单元调用未定义的外部函数：库里的同名 static 不得被静默绑上（link error + undefined reference）",
          r.returncode != 0 and "undefined reference" in (r.stdout + r.stderr) and "nope" in (r.stdout + r.stderr),
          (r.returncode, (r.stdout + r.stderr)[-300:]))

    # ---------- H. 含空白的类型名 / 超长 GLOB 记录 ----------
    bigvals = [i * 3 + 1 for i in range(300)]                    # 其余 300 个元素为 0
    MW = (DECL + "struct Pt { int x; int y; };\nstatic long long LL[8];\n"
          "static unsigned long long U = 12345;\nstruct Pt P = {3, 4};\nlong long S = 100;\n"
          "int AFTER = 77;\nstatic int BIG[600] = {" + ", ".join(str(v) for v in bigvals) + "};\n"
          "long long addll(long long a, long long b) { return a + b; }\n"
          "int sumpt(struct Pt p) { return p.x + p.y; }\n"
          "long long getll(int i) { return LL[i]; }\n"
          "unsigned long long getu(void) { return U; }\n"
          "int getpx(void) { return P.x; }\n"
          "int getpy(void) { return P.y; }\n"
          "int getafter(void) { return AFTER; }\n"
          "int getbig(int i) { return BIG[i]; }\n"
          "void setll(int i, long long v) { LL[i] = v; }\n")
    with open(os.path.join(d, "mw.c"), "w") as fp:
        fp.write(MW)
    mwp = os.path.join(d, "mw.trvo")
    r = run([cc, rel(os.path.join(d, "mw.c")), rel(mwp)])
    check("H 导出 mw.trvo", r.returncode == 0, r.stderr[-300:])
    gl = [ln.split(" ") for ln in open(mwp, errors="replace").read().splitlines() if ln.startswith("GLOB ")]
    byname = {g[1]: g for g in gl}
    ll, pp = byname.get("LL", []), byname.get("P", [])
    check("H TRVO 文本：GLOB 类型带长度前缀、含空白完整、尺寸随记录走（long long[8]→72，struct Pt→18）",
          len(ll) >= 7 and ll[2] == "12" and " ".join(ll[3:5]) == "long long[8]" and ll[5] == "72"
          and len(pp) >= 6 and pp[2] == "9" and " ".join(pp[3:5]) == "struct Pt" and pp[5] == "18",
          {k: v[2:6] for k, v in byname.items()})
    check("H TRVO 文本：600 元素初始化数组的 hex 完整（600×9×2 = 10800 字符）",
          len(byname.get("BIG", [""])[-1]) == 10800, len(byname.get("BIG", [""])[-1]))

    m = (DECL + "struct Pt { int x; int y; };\n"
         "long long addll(long long a, long long b); int sumpt(struct Pt p); long long getll(int i);\n"
         "unsigned long long getu(void); int getpx(void); int getpy(void); int getafter(void);\n"
         "int getbig(int i); void setll(int i, long long v);\n"
         "struct Pt GP = {3, 4};\n" + LINE_FN + "int main(void) {\n"
         "    char b[64]; int n = 0; int vs[10]; int i;\n"
         "    vs[0] = (int)addll(100, 5);\n    setll(1, 9);\n"
         "    vs[1] = sumpt(GP); vs[2] = (int)getll(1); vs[3] = (int)getu(); vs[4] = getpx(); vs[5] = getpy();\n"
         "    vs[6] = getafter(); vs[7] = getbig(0); vs[8] = getbig(299); vs[9] = getbig(300);\n"
         "    for (i = 0; i < 10; i++) {\n"
         "      int x = vs[i]; char t[12]; int k = 0, j; if (!x) t[k++] = '0';\n"
         "      while (x) { t[k++] = (char)('0' + x % 10); x /= 10; }\n"
         "      for (j = k - 1; j >= 0; j--) b[n++] = t[j]; b[n++] = ' '; }\n"
         "    b[n] = 0; line(b);\n    return 0;\n}\n")
    r, out, _ = build("mw", m, [mwp])
    got = vm_out(out)[0] if r.returncode == 0 else ""
    want = "105 7 9 12345 3 4 77 %d %d 0 \n" % (bigvals[0], bigvals[299])
    check("H 含空白类型的全局/形参 + 600 元素初始化数组：数值全部正确",
          r.returncode == 0 and got == want, (r.stderr[-300:] if r.returncode else "", got, want))

    # ---------- I. static 函数的前向引用 / 未定义标签硬错误 ----------
    # 2026-12-05（做自举堆分桶测量时挖出，37a16c5 引入）：导入端的 static 改名按「已登记的
    # 名字表」逐行匹配，单遍流式导入只认得出向后引用——static 函数调用同单元里靠后定义的
    # static 函数时，LINE 里的名字原样留下，到主单元成了未定义标签；汇编端又把未定义标签
    # 静默编成跳转 0（= 死循环）。实测来自插桩 libc（hs_take → 靠后定义的 hs_app）：
    # 同一份代码单 TU 正常、多单元死循环。期望值按源码手算：fwd(6) = (1+2+3)×2 = 12，
    # 12×100 + 42 + 1001 = 2243，逐位压进缓冲是倒序。
    fwd_lib = (DECL + "static int fwd_b(int n); static int fwd_c(int n);\n"
               "static int fwd_a(int n) { return n <= 0 ? 0 : 1 + fwd_b(n - 1); }\n"
               "static int fwd_b(int n) { return n <= 0 ? 0 : 2 + fwd_c(n - 1); }\n"
               "static int fwd_c(int n) { return n <= 0 ? 0 : 3 + fwd_a(n - 1); }\n"
               "static int tail(int v) { return v * 7; }\n"
               "int lib_fwd(int n) { return fwd_a(n); }\n"
               "int lib_tail(int v) { return tail(v); }\n")
    with open(os.path.join(d, "fw.c"), "w") as fp:
        fp.write(fwd_lib)
    fwp = os.path.join(d, "fw.trvo")
    r = run([cc, rel(os.path.join(d, "fw.c")), rel(fwp)])
    check("I 导出 fw.trvo（static 函数调用靠后定义的 static + 三函数相互递归）", r.returncode == 0, r.stderr[-300:])
    m = (DECL + "int lib_fwd(int n); int lib_tail(int v);\n" + LINE_FN
         + "static int tail(int v) { return v + 1000; }\n"
         + "int main(void) {\n    char b[16]; int n = 0; int x = lib_fwd(6) * 100 + lib_tail(6) + tail(1);\n"
           "    while (x) { b[n++] = (char)('0' + x % 10); x /= 10; }\n    b[n] = 0; line(b); return 0;\n}\n")
    r, out, asm = build("fw2", m, [fwp])
    # 步数帽 3 亿（约 1.5 秒）：改名漏掉的前向引用在修前是死循环，不让它跑满默认步数
    r2 = run([VM, "-m", "300000000", rel(out)]) if r.returncode == 0 else None
    got = (r2.stdout + "\n".join(ln for ln in r2.stderr.splitlines() if not ln.startswith("[TriRV"))) if r2 else ""
    check("I static 前向引用 + 相互递归经多单元链接后结果正确（各调各的 tail）",
          r.returncode == 0 and r2 is not None and r2.returncode == 0 and got == "3422\n",
          (r.stderr[-200:], r2 and r2.returncode, got))
    text = open(asm, errors="replace").read() if r.returncode == 0 else ""
    raw = [ln for ln in text.splitlines() if re.search(r"(?<!\w)fwd_[abc](?!\w)", ln)]
    labels = re.findall(r"^(\w+):$", text, re.M)
    mangled = sorted(x for x in labels if re.match(r"_XF\d+_fwd_[abc]$", x))
    check("I 汇编层：fwd_a/b/c 的定义与全部引用都带单元前缀，无未改名残留（残留 %d 条）" % len(raw),
          r.returncode == 0 and not raw and len(mangled) == 3 and len(set(mangled)) == 3
          and labels.count("tail") == 1 and len([x for x in labels if re.match(r"_XF\d+_tail$", x)]) == 1,
          (raw[:4], [x for x in labels if "fwd_" in x or "tail" in x]))
    # 纵深：最终编码轮里非数字的未定义标签 = 硬错误。把一个合法 TRVO 里的调用目标改成不存在
    # 的名字（目标文件文本可手改），链接必须失败并点名标签——而不是编出一条跳转 0。
    sxt = open(stv["sx"], errors="replace").read()
    badtxt = sxt.replace("JAL ra, nope", "JAL ra, no_such_label", 1)
    badp = os.path.join(d, "bad.trvo")
    with open(badp, "w") as fp:
        fp.write(badtxt)
    r, out, _ = build("badlbl", DECL + "int sx_call(void);\n" + LINE_FN
                      + "int main(void) {\n    char b[4]; b[0] = (char)('0' + sx_call() / 10); b[1] = (char)('0' + sx_call() % 10);\n"
                        "    b[2] = 10; b[3] = 0; line(b); return 0;\n}\n", [badp])
    both = r.stdout + r.stderr
    check("I 构造前提：sx.trvo 的函数体里确有一条 `JAL ra, nope` 可供篡改", badtxt != sxt,
          [ln for ln in sxt.splitlines() if ln.startswith("LINE")][:6])
    check("I 最终编码轮的未定义标签是硬错误（[asm] undefined label + 非零退出），不再静默编成跳转 0",
          r.returncode != 0 and "undefined label" in both and "no_such_label" in both, (r.returncode, both[-300:]))
    # 一次报全（不在第一个未定义标签处就退）+ 部分链接的显式出口。第二个库单元同样篡改：
    # s1_call 体内的 `JAL ra, helper` 改成不存在的名字。
    s1t = open(stv["s1"], errors="replace").read()
    bad2 = s1t.replace("JAL ra, helper", "JAL ra, ghost_helper", 1)
    badp2 = os.path.join(d, "bad2.trvo")
    with open(badp2, "w") as fp:
        fp.write(bad2)
    r, out, _ = build("badlbl2", DECL + "int sx_call(void); int s1_call(int v);\n" + LINE_FN
                      + "int main(void) {\n    char b[8]; b[0] = (char)('0' + sx_call()); b[1] = (char)('0' + s1_call(0));\n"
                        "    b[2] = 0; line(b); return 0;\n}\n", [badp, badp2])
    both = r.stdout + r.stderr
    check("I 两个单元各有一个未定义标签：一次报全、点名两个、非零退出、不出产物",
          bad2 != s1t and r.returncode != 0 and "no_such_label" in both and "ghost_helper" in both
          and not os.path.exists(out), (bad2 != s1t, r.returncode, both[-300:], os.path.exists(out)))
    mp = os.path.join(d, "main_badlbl2.c")
    r2 = run([cc, rel(mp), rel(out)] + ["-l", rel(badp), "-l", rel(badp2)],
             env=dict(os.environ, TRV_UNRESOLVED="ignore-all"))
    both2 = r2.stdout + r2.stderr
    check("I TRV_UNRESOLVED=ignore-all：部分链接显式放行——仍逐个点名，并写明调用点被编成跳转到自身",
          r2.returncode == 0 and os.path.exists(out) and "no_such_label" in both2 and "ghost_helper" in both2
          and "跳转到自身" in both2, (r2.returncode, both2[-400:]))

    # ---------- J. static 原型的内部链接传播（M2-2/S2，2026-12-06 修复）----------
    # C11 6.2.2p4：函数声明不带存储类说明符时，若此前可见的声明是内部链接，它也是内部链接。
    # 修复前原型表不记 static：`static int g(void);` 之后的 `int g(void){…}` 被当外部导出（TRVO 里是
    # `FUNC g 0`），与另一 TU 的同名外部函数同链报假 `duplicate function`（2026-12-05 审计点名，
    # 2026-12-06 以 XFAIL 入册）。
    tu_a = DECL + "static int g(void);\nint g(void) { return 1; }\nint call_g(void) { return g(); }\n"
    tu_as = DECL + "static int g(void) { return 1; }\nint call_g(void) { return g(); }\n"
    tu_ae = DECL + "static int g(void);\nextern int g(void);\nint g(void) { return 3; }\nint call_g(void) { return g(); }\n"
    tu_ok = DECL + "static int g(void);\nint g(void);\nstatic int g(void) { return 4; }\n"
    tu_b = DECL + "int g(void) { return 2; }\n"
    jp = {}
    for name, text in (("ja", tu_a), ("jas", tu_as), ("jae", tu_ae), ("jok", tu_ok), ("jb", tu_b)):
        with open(os.path.join(d, name + ".c"), "w") as fp:
            fp.write(text)
        jp[name] = os.path.join(d, name + ".trvo")
        r = run([cc, rel(os.path.join(d, name + ".c")), rel(jp[name])])
        check("J 导出 %s.trvo" % name, r.returncode == 0, r.stderr[-300:])

    def funcs(p):
        with open(p, errors="replace") as fp:
            return [ln.strip() for ln in fp if ln.startswith("FUNC ")]

    jm = DECL + "int call_g(void);\nint main(void) { return call_g(); }\n"
    r_s, out_s, _ = build("j_static_def", jm, [jp["jas"], jp["jb"]])
    r_s2 = run([VM, "-m", "30000000", rel(out_s)]) if r_s.returncode == 0 else None
    check("J 对照：定义带 static 时 g 不外导（FUNC g … static），与另一 TU 的同名外部函数同链成功、VM exit 1",
          r_s.returncode == 0 and "FUNC g 0 static" in funcs(jp["jas"])
          and r_s2 is not None and r_s2.returncode == 1, (r_s.stderr[-200:], r_s2 and r_s2.returncode))
    r_b, out_b, _ = build("j_static_proto", jm, [jp["ja"], jp["jb"]])
    both = r_b.stdout + r_b.stderr
    r_b2 = run([VM, "-m", "30000000", rel(out_b)]) if r_b.returncode == 0 else None
    check("J static 原型后的无 static 定义继承内部链接：导出带 static、与同名外部函数同链成功、VM exit 1",
          "FUNC g 0 static" in funcs(jp["ja"]) and r_b.returncode == 0
          and r_b2 is not None and r_b2.returncode == 1,
          "导出 %s；链接 rc=%s；%s" % (funcs(jp["ja"]), r_b.returncode, both.strip()[-160:]))
    check("J 合法：static 原型 → 非 static 原型 → static 定义，全程内部链接、不报错",
          "FUNC g 0 static" in funcs(jp["jok"]), funcs(jp["jok"]))
    r_e, out_e, _ = build("j_static_proto_extern", jm, [jp["jae"], jp["jb"]])
    r_e2 = run([VM, "-m", "30000000", rel(out_e)]) if r_e.returncode == 0 else None
    check("J extern 原型不清除已确定的内部链接：调用走本单元的 g（VM exit 3）",
          "FUNC g 0 static" in funcs(jp["jae"]) and r_e.returncode == 0
          and r_e2 is not None and r_e2.returncode == 3, (r_e.stderr[-200:], r_e2 and r_e2.returncode))

    # J2. 同一 TU 内内外链接混用（C11 6.2.2p7 UB）：clang 与 gcc 同文报错，这里同样拒绝、不留产物
    mixed = (
        ("jm1", "static 定义跟在非 static 原型之后", "int g(void);\nstatic int g(void) { return 1; }\n"),
        ("jm2", "static 原型跟在非 static 定义之后", "int g(void) { return 1; }\nstatic int g(void);\n"),
        ("jm3", "static 原型跟在 extern 原型之后", "int g(void);\nextern int g(void);\nstatic int g(void);\n"),
    )
    for name, desc, text in mixed:
        src = os.path.join(d, name + ".c")
        out = os.path.join(d, name + ".trvo")
        with open(src, "w") as fp:
            fp.write(DECL + text)
        if os.path.exists(out):
            os.remove(out)
        r = run([cc, rel(src), rel(out)])
        both = r.stdout + r.stderr
        check("J2 拒绝：%s" % desc, r.returncode != 0 and not os.path.exists(out)
              and "static declaration of 'g' follows non-static declaration" in both,
              (r.returncode, both.strip()[-160:]))
    print("TRVO 跨单元链接：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
