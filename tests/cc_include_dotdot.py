#!/usr/bin/env python3
"""DEF-INCDOT-01：带 `..` 的 include 路径在自举（VM 沙箱）下必须解析得了——宿主与 guest 同构。

背景（2026-12-13，B4.5-0′ 自举探针实测）：VM 沙箱拒绝带 ".." 的路径（vm/c/vm.c 6.3b，ADR-39/6.1 拍板：
宿主沙箱目录透传，拒绝绝对形态与 ".." 穿越）。宿主构建的 trirv_cc 把「目录/include 名」原样 fopen，`..` 交给
操作系统解析，能成；自举到 VM 之后同一路径被沙箱拒掉——`libc-musl/musl/strtod.c` 的
`#include "../../cc/declit.c"` 在 VM 上报 file not found（134 万步即退），自举编译器因此重建不了自己的 libc。
同一个编译器源码，宿主能编、guest 不能编：这正是只有自举才查得出的宿主/guest 分叉。

修复 = 预处理器在原始路径打不开时，按词法规范化（消掉 "X/.." 与 "./"，开头的 ".." 保留）再试一次。
宿主上原本打得开的路径一字不动（已有产物不变）；沙箱的访问面不变（开头的 ".." 仍被拒）。

四段（宿主 = 宿主 gcc 编的 trirv_cc；guest = 它自编译出的 trirv_cc 在 VM 上跑）：
  1. 合成目录树：a/b/main.c `#include "../../hdr/h.h"`——两边都编过、产物逐字节相同、运行退出码符合；
     `__has_include` 同样两边一致
  2. 真实对象：guest 编 libc-musl/musl/strtod.c（含内核 cc/declit.c），与宿主产物逐字节相同
  3. 开头的 ".." 不被规范化消掉：逃出沙箱根的 include 在 guest 上仍是硬错误、无产物
  4. 结构判据：预处理器有 pp_lexnorm / pp_open_inc，include 的六处打开全部经它
--red：把重试关掉（变异）→ 第 1、2 段必红。四前置同同构锁：锚恰一次 / 编译成功 / 产物逐字节不同 / 判据红。
基线真红：TRV_INCDOT_SRC=<旧 cc.c>（同目录须有它 include 的模块）——旧预处理器没有重试。
"""
import hashlib
import itertools
import os
import re
import shutil
import subprocess
import sys

import _bootstrap  # noqa: F401
import _ccsrc
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, unity_deps

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
SRC = os.environ.get("TRV_INCDOT_SRC") or os.path.join(ROOT, "cc/cc.c")
UNITS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
         ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
LIBC_MUSL = "libc-musl/musl/strtod.c"
STEPS = 40000000000                      # 自举编译器编 730KB 的自身源码是 2e10 量级；这里最大的输入是 17KB
_SEQ = itertools.count()


def run(cmd, timeout=900):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)


def rd(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def sha(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()[:16]


def rel(p):
    return os.path.relpath(p, ROOT)


def one_line(s, n):
    return " ".join((s or "").split())[:n]


class Toolchain:
    """一份 stage0（宿主 gcc 编的 trirv_cc）+ 它编的运行库单元 + 它自编译出的 guest 编译器 self.trv。"""

    def __init__(self, d, cc, src):
        """src = 被测的编译器源码：guest 编译器必须由它自编译（不是工作树的那一份），基线与变异才红得出来。"""
        self.d, self.cc, self.self_trv, self.libs = d, cc, os.path.join(d, "self.trv"), []
        self.ok, self.err = True, ""
        os.makedirs(d, exist_ok=True)
        for name, path, extra in UNITS:
            out = os.path.join(d, "unit_" + name + ".trvo")
            r = run([cc, os.path.join(ROOT, path), out] + extra)
            if r.returncode or not os.path.exists(out):
                self.ok, self.err = False, "运行库单元 %s 构建失败：%s" % (name, one_line(r.stderr, 200))
                return
            self.libs += ["-l", rel(out)]
        r = run([cc, rel(src), self.self_trv] + self.libs + ["-I", "cpp/c/port", "-I", "cc"])
        if r.returncode or not os.path.exists(self.self_trv):
            self.ok, self.err = False, "自编译失败：%s" % one_line(r.stderr, 200)

    def host(self, src, out):
        """宿主编译器编 → (过没过, 诊断)。"""
        if os.path.exists(out):
            os.remove(out)
        r = run([self.cc, rel(src), rel(out)])
        return (r.returncode == 0 and os.path.exists(out)), one_line(r.stderr or r.stdout, 160)

    def guest(self, src, out):
        """guest 编译器（VM 上）编 → (过没过, 诊断, 步数, 停机)。"""
        if os.path.exists(out):
            os.remove(out)
        r = run([VM, "-m", str(STEPS), rel(self.self_trv), "--", rel(src), rel(out)])
        err = (r.stdout or "") + (r.stderr or "")          # guest 编译器的诊断可能走 stdout
        m = re.search(r"步数=(\d+)", err)
        steps, halted = (int(m.group(1)) if m else None), "halted=1" in err
        diag = one_line(err.split("[TriRV C VM]")[0] if "[TriRV C VM]" in err else err, 160)
        return (r.returncode == 0 and halted and os.path.exists(out)), diag, steps, halted

    @staticmethod
    def same(a, b):
        return os.path.exists(a) and os.path.exists(b) and open(a, "rb").read() == open(b, "rb").read()


def section_synthetic(T, d, emit):
    """1 合成目录树 + __has_include。"""
    if not T.ok:
        emit("1 工具链就绪", False, T.err)
        return
    base = os.path.join(d, "tree")
    os.makedirs(os.path.join(base, "hdr"), exist_ok=True)
    os.makedirs(os.path.join(base, "a", "b"), exist_ok=True)
    with open(os.path.join(base, "hdr", "h.h"), "w") as f:
        f.write("#define INCDOT_KEY 37\n")
    src = os.path.join(base, "a", "b", "main.c")
    with open(src, "w") as f:
        f.write('#include "../../hdr/h.h"\n'
                '#if !__has_include(".././../hdr/h.h")\n#error __has_include disagrees with #include\n#endif\n'
                "int main(void){ return INCDOT_KEY; }\n")
    h, dh = T.host(src, os.path.join(d, "syn_host.trv"))
    g, dg, steps, halted = T.guest(src, os.path.join(d, "syn_guest.trv"))
    emit("1 宿主编译器编 `#include \"../../hdr/h.h\"`（`..` 交给操作系统解析）", h, dh)
    emit("1 自举编译器在 VM 上编同一个文件（沙箱拒绝带 .. 的路径，预处理器须词法规范化后重试）",
         g, "步数=%s 停机=%s %s" % (steps, halted, dg))
    emit("1 两份产物逐字节相同", T.same(os.path.join(d, "syn_host.trv"), os.path.join(d, "syn_guest.trv")), "")
    for tag, name in (("宿主编的", "syn_host.trv"), ("guest 编的", "syn_guest.trv")):
        p = os.path.join(d, name)
        rc = run([VM, p]).returncode if os.path.exists(p) else None
        emit("1 %s产物在 VM 上运行，退出码 37（宏来自经 `..` 找到的头文件）" % tag, rc == 37, "rc=%s" % rc)


def section_real(T, d, emit):
    """2 真实对象：自举编译器重建 libc 的 strtod 单元（内含 declit.c）。"""
    if not T.ok:
        emit("2 工具链就绪", False, T.err)
        return
    h, dh = T.host(LIBC_MUSL, os.path.join(d, "strtod_host.trvo"))
    g, dg, steps, halted = T.guest(LIBC_MUSL, os.path.join(d, "strtod_guest.trvo"))
    emit("2 宿主编译器编 %s（`#include \"../../cc/declit.c\"`）" % LIBC_MUSL, h, dh)
    emit("2 自举编译器在 VM 上重建同一个单元——自举工具链能重建自己的 libc", g, "步数=%s 停机=%s %s" % (steps, halted, dg))
    emit("2 两份单元逐字节相同", T.same(os.path.join(d, "strtod_host.trvo"), os.path.join(d, "strtod_guest.trvo")), "")


def section_sandbox(T, d, emit):
    """3 开头的 ".." 不被消掉：逃出沙箱根的 include 仍是硬错误。"""
    if not T.ok:
        emit("3 工具链就绪", False, T.err)
        return
    esc = os.path.join(d, "esc")
    os.makedirs(esc, exist_ok=True)
    src = os.path.join(esc, "top.c")
    with open(src, "w") as f:
        f.write('#include "../../../../../../../../etc/hosts"\nint main(void){ return 0; }\n')
    out = os.path.join(d, "esc.trv")
    g, dg, steps, halted = T.guest(src, out)
    emit("3 逃出沙箱根的 include 在 guest 上仍是硬错误、无产物（词法规范化不消开头的 ..，访问面不变）",
         (not g) and (not os.path.exists(out)) and "file not found" in dg, "编过=%s 产物在=%s %s" % (g, os.path.exists(out), dg))


LEYNORM_CASES = [                        # (输入, 期望输出；None = 不变)
    ("libc-musl/musl/../../cc/declit.c", "cc/declit.c"),
    ("a/b/../../c/d.h", "c/d.h"),
    ("x/y/../z", "x/z"),                          # 抵消后不多出斜线
    ("a/b/c/../../../d", "d"),
    ("a/b/../c/../d", "a/d"),
    ("a/b/../../../c/d.h", "../c/d.h"),          # 连续三个 ..：前两个抵消 a、b，第三个是开头的 ..
    ("cc/./x.h", "cc/x.h"),
    ("cc/./././x.h", "cc/x.h"),
    ("./../x.h", "../x.h"),                      # 点在前、点点在后：不能吃成 x.h
    ("a/../../x", "../x"),
    ("/a/../b", "/b"),
    ("/a/b/../../c", "/c"),
    ("/../x", None),                             # 绝对路径根下的 .. 不动
    ("a/..", "."),
    ("/a/..", "/"),
    ("a/b/..", "a"),
    ("a//b/", "a/b"),
    ("../..", None),
    ("../../x.h", None),
    ("x.h", None),
    ("cc/declit.c", None),
]


def lexnorm_unit(d, src_text, emit):
    """从编译器源码里抽出 pp_lexnorm 的函数本体，编成一个宿主小 harness，逐例直调。"""
    m = re.search(r"static int pp_lexnorm\(char \*dst,int cap,const char \*src\)\{.*?\n\}", src_text, re.S)
    if not m:
        emit("4 pp_lexnorm 函数本体在（供直调）", False, "")
        return
    exe = os.path.join(d, "lexnorm")
    cases = "\n".join('  T("%s");' % t for t, _ in LEYNORM_CASES)      # 用例里没有引号与反斜杠
    want = ["%s -> %s" % (t, w or t) for t, w in LEYNORM_CASES]
    with open(os.path.join(d, "lexnorm.c"), "w") as f:
        f.write("#include <stdio.h>\n#include <string.h>\n" + m.group(0) + "\n"
                "static void T(const char *s){ char o[2048]; pp_lexnorm(o,(int)sizeof o,s); "
                'printf("%s -> %s\\n",s,o); }\n'
                "int main(void){\n" + cases + "\n  return 0; }\n")
    r = run([HOSTCC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-o", exe, os.path.join(d, "lexnorm.c")])
    if r.returncode:
        emit("4 pp_lexnorm 直调 %d 例（词法规范化的规则表）" % len(LEYNORM_CASES), False, one_line(r.stderr, 200))
        return
    got = run([exe]).stdout.strip().split("\n")
    bad = ["%s（得 %s）" % (w.split(" -> ")[0], g) for w, g in zip(want, got) if w != g]
    emit("4 pp_lexnorm 直调 %d 例（词法规范化的规则表：连续 .. / 点在前点点在后 / 绝对路径 / 全部抵消）" % len(LEYNORM_CASES),
         got == want, "；".join(bad[:4]))


def audit(src):
    """4 结构判据：返回 [(名, 过没过, 细节)]。"""
    nc = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    nc = re.sub(r"//[^\n]*", "", nc)
    m = re.search(r"static int pp_include_exists\(const char \*path,int quoted\)\{(.*?)\n\}", nc, re.S)
    n = re.search(r"char full\[2048\]; FILE\*fp=NULL;(.*?)\n        if\(!fp\)\{", nc, re.S)
    ne = m.group(1).count("pp_open_inc(") if m else 0
    ni = n.group(1).count("pp_open_inc(") if n else 0
    return [
        ("4 预处理器有 pp_lexnorm（词法规范化：消 X/.. 与 ./，开头的 .. 保留）",
         bool(re.search(r"static\s+int\s+pp_lexnorm\s*\(", nc)), ""),
        ("4 预处理器有 pp_open_inc（原始路径优先，打不开才用规范化路径重试）",
         bool(re.search(r"static\s+FILE\s*\*\s*pp_open_inc\s*\(", nc)), ""),
        ("4 include 的六处打开全部经 pp_open_inc（__has_include 三处 + #include 三处），不再直接 fopen",
         ne == 3 and ni == 3 and bool(m) and bool(n) and "fopen(full," not in m.group(1) and "fopen(full," not in n.group(1),
         "__has_include %d/3、#include %d/3" % (ne, ni)),
    ]


def build_stage0(src, out, inc=()):
    if not inc:
        inc = ("-I", os.path.join(ROOT, "cc"))
    r = run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + list(inc) + ["-o", out, src])
    return (None, one_line(r.stderr, 200)) if r.returncode else (sha(out), "")


MUTATIONS = [
    dict(tag="关掉规范化重试（退回修复前：`..` 原样 fopen）", secs=("1", "2"),
         subs=[("    if(!fp){                                       /* 原始路径打不开：词法规范化后重试 */",
                "    if(0){                                          /* 原始路径打不开：词法规范化后重试 */")]),
]


def red_selfcheck(d, emit):
    dd = os.path.join(d, "red")
    for p in unity_deps(SRC):
        r = os.path.relpath(p, ROOT).replace(os.sep, "/")
        os.makedirs(os.path.dirname(os.path.join(dd, r)), exist_ok=True)
        shutil.copyfile(p, os.path.join(dd, r))
    mut_src = os.path.join(dd, os.path.relpath(SRC, ROOT).replace(os.sep, "/"))
    text = rd(mut_src)
    inc = ("-I", os.path.join(dd, "cpp/c/port_host"), "-I", os.path.join(dd, "cc"))
    def run_sections(cc, tag):
        """建工具链、跑三段；→ {段: 是否全绿}。"""
        T = Toolchain(os.path.join(d, tag), cc, mut_src)
        got = {}

        def collect(name, ok, detail=""):
            got[name[0]] = got.get(name[0], True) and ok
        section_synthetic(T, d, collect)
        section_real(T, d, collect)
        section_sandbox(T, d, collect)
        return got

    def build(t, tag):
        with open(mut_src, "w") as f:
            f.write(t)
        out = os.path.join(dd, "stage0_%d" % next(_SEQ))
        s, err = build_stage0(mut_src, out, inc)
        return (s, out) if s else (None, err)

    sha_ref, out = build(text, "ref")
    if sha_ref is None:
        emit("原样源码用同一命令重编", False, out)
        return
    got = run_sections(out, "ref")
    emit("原样源码用同一命令重编：三段全绿（变异的红以此为参照）", all(got.get(s, False) for s in "123"),
         "红 %d 条" % sum(1 for s in "123" if not got.get(s, False)))
    for M in MUTATIONS:
        miss = ["锚出现 %d 次：%r" % (text.count(old), old[:44]) for old, _ in M["subs"] if text.count(old) != 1]
        if miss:
            emit(M["tag"], False, "；".join(miss))
            continue
        for old, new in M["subs"]:
            text_m = text.replace(old, new)
        sha_mut, out = build(text_m, "mut")
        if sha_mut is None:
            emit(M["tag"], False, "变异体编译失败（记未命中）：" + out)
            continue
        if sha_mut == sha_ref:
            emit(M["tag"], False, "变异体产物与原样二进制逐字节相同（死代码，未真正生效）")
            continue
        got = run_sections(out, "mut")
        reds = [s for s in M["secs"] if got.get(s) is False]
        emit(M["tag"], bool(reds), ("红 %d 段：%s" % (len(reds), " ".join(reds))) if reds else "指定段全绿——没抓到")


def main():
    d = _bootstrap.run_dir()
    rows = []

    def emit(name, ok, detail=""):
        rows.append(ok)
        tag = "PASS" if ok else "FAIL"
        if "--red" in sys.argv:
            tag = ("通过" if ok else "不通过") if name.startswith("原样") else ("抓到" if ok else "未命中")
        print("%s %s%s" % (tag, name, (": " + " ".join(str(detail).split())[:400]) if (detail and not ok) else ""))
        sys.stdout.flush()

    if "--red" in sys.argv:
        print("== 变异自证（被测源码 %s）==" % SRC)
        red_selfcheck(d, emit)
    else:
        cc = os.path.join(d, "stage0")
        sha0, err = build_stage0(SRC, cc)
        if sha0 is None:
            emit("stage0（宿主 gcc 编 trirv_cc）", False, err)
        T = Toolchain(d, cc, SRC) if sha0 else Toolchain.__new__(Toolchain)
        if not sha0:
            T.ok, T.err = False, err
        section_synthetic(T, d, emit)
        section_real(T, d, emit)
        section_sandbox(T, d, emit)
        unity = _ccsrc.read_unity(SRC)
        for name, ok, detail in audit(unity):
            emit(name, ok, detail)
        lexnorm_unit(d, unity, emit)
        print("include dotdot：%d PASS / %d FAIL（被测源码 %s）" % (sum(rows), len(rows) - sum(rows), SRC))
    print("RESULT PASS %d / FAIL %d" % (sum(rows), len(rows) - sum(rows)))
    return 0 if all(rows) and rows else 1


if __name__ == "__main__":
    sys.exit(main())
