#!/usr/bin/env python3
"""W2.2-S3「字符串字面量」的三列红锁（Wave 2 第三片，2026-12-21）。

背景：C 前端 IR 路径的降低器 hr_lower 没有 N_STR 分支，表达式判据 hir_expr_tree 对字符串字面量
一律回退（落在「不是二元节点即拒」那条上）。旧路径的叶子（eval 的 N_STR）发的是
`ADDI r, ZERO, __strocc_<o>`——o 是解析期 strings_collect 登记的 occurrence 下标，与走哪条路无关；
IR 侧 H_SYM 的发射器发的是同一条指令，缺的只是降低分支与准入放行。S3 补上这两处。放宽之前先有锁：
两轨逐字节相同只证明「与旧路径同形」，字符串的值要靠实跑——地址错一个 occurrence，读到的就是别的串。

形态矩阵（22 形态，单维：字符串在表达式里的出现位置）：作非变参函数的实参 / 实参且带下标 /
赋给指针局部 / 声明初始化 / 从被调函数返回字面量再取下标 / 字面量直接下标（常量与变量下标）/
解引用 / 三目的两臂 / 嵌套调用 / 求和 / 转义序列 / 空串 / 经指针变量再传 / 同文两处 / __func__ /
多实参调用 / 经一层转调 / 条件里比较长度 / 循环里逐字符 / 强转 / 赋给结构体成员。
变参调用（printf("%d", x)）不在本片：那是 S4 的片，这里不用。

三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1（VM 实跑）；外加「被测函数确实走 IR 路径」
（HIRFN，防真空）——放宽前这一钉必红（f 里只要有字符串字面量就回退），放宽后转绿。
用例自检：宿主退出码必须等于手算期望。
转义格只用 n / t / r / 0、反斜杠与双引号：写锁时实测 trirv_cc 的词法层对字符串 / 字符字面量的转义只认这几种——
`\\a \\b \\f \\v` 被读成字母，`\\xHH` 与 `\\ooo` 读错（字符字面量里直接语法错 `expect ';' got '41'`），
与 IR 路径无关的既有缺口（审核页矩阵 #107，登记待排），所以含这些转义的格子宿主仲裁不了、不设。

  A  三列值：IR 路径 = 模式 0 恒成立；模式 0 = 宿主 = 手算期望；IR 路径 = 宿主。
  B  准入钉：每个格的被测函数（retfn 形态连同返回字面量的那个函数）HIRFN = 1。

--red（S3 落地后才有意义）：① 准入收回 → B 段必红；② 降低分支返回空（降不下去）→ B 段必红
（降低失败必须整函数回退，不得崩、不得丢语句——DEF-HIR-DROP-NULLSTMT-01 / DEF-HIR-ADMIT-EARLYRET-01 的口径）；
③ occurrence 下标错一位（地址指向别的串）→ A 段必红。
用法：python3 tests/hir_str_literal.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, stats, vm_exit)

HELPERS = ("static int slen(const char *s){ int n = 0; while (s[n]) n++; return n; }\n"
           "static int sch(const char *s, int i){ return s[i]; }\n"
           "static int ssum(const char *s){ int t = 0; while (*s) { t += *s; s++; } return t; }\n")
# (名, 头部额外声明, 被测函数（逗号分隔）, f 的函数体, 手算期望退出码)
SHAPES = [
    ("call", "", "f", 'return slen("hello");', 5),
    ("callidx", "", "f", 'return sch("abcdef", 3);', 100),
    ("assign", "", "f", 'const char *p; p = "abc"; return p[1];', 98),
    ("declinit", "", "f", 'const char *p = "hi"; return p[0] + p[1];', 209),
    ("retfn", 'static const char *g(void){ return "xyz"; }\n', "f,g", 'return g()[2];', 122),
    ("litidx", "", "f", 'return "abcdef"[3];', 100),
    ("litidxvar", "", "f", 'int i = 2; return "abcdef"[i];', 99),
    ("deref", "", "f", 'return *"abc";', 97),
    ("ternary", "", "f", 'int c = 0; const char *p; p = c ? "yes" : "no"; return p[1];', 111),
    ("nested", "", "f", 'return slen("a") + slen("bb");', 3),
    ("sum", "", "f", 'return ssum("AB");', 131),
    ("esc", "", "f", 'return slen("a\\tb") * 10 + ("\\n"[0] - 5) + ("\\\\"[0] == 92) + ("\\""[0] == 34) * 2;', 38),
    ("empty", "", "f", 'return slen("") + ""[0];', 0),
    ("ptrarg", "", "f", 'const char *p = "abcd"; return slen(p);', 4),
    ("twice", "", "f", 'return slen("ab") + slen("ab");', 4),
    ("funcname", "", "f", 'return __func__[0];', 102),
    ("argmix", "", "f", 'return sch("hello world", 6);', 119),
    ("chain", "static int slen2(const char *s){ return slen(s); }\n", "f", 'return slen2("abcd");', 4),
    ("condlen", "", "f", 'if (slen("abc") == 3) return 1; return 2;', 1),
    ("loop", "", "f", 'int i; int t = 0; for (i = 0; i < 3; i++) t += sch("abc", i); return t % 250;', 44),
    ("cast", "", "f", 'return slen((const char *)"abc");', 3),
    ("member", "struct S { const char *name; };\n", "f",
     'struct S s; s.name = "hi"; return s.name[1];', 105),
]

# 修复回退成变异体：锚必须恰一次（锚是 S3 落地后的文本）。
MUT_ADMIT = [
    dict(tag="退回 S3：hir_expr_tree 重新拒收字符串字面量",
         subs=[('    if(n->k==N_STR) return n->s!=NULL;',
                '    if(n->k==N_STR) return 0;')]),
    dict(tag="降低分支返回空（字符串降不下去）",
         subs=[("        sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w);",
                "        sym=NULL;")]),
]
MUT_VALUE = [
    dict(tag="occurrence 下标错一位（符号指向别的串）",
         subs=[('snprintf(sb,sizeof(sb),"__strocc_%d",n->strsym);\n        sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w);',
                'snprintf(sb,sizeof(sb),"__strocc_%d",n->strsym+1);\n        sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w);')]),
]


def program(head, body):
    return HELPERS + head + "int f(void)\n{\n    " + body + "\n}\nint main(void)\n{\n    return f();\n}\n"


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def cell(cc, d, shape):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, 宿主退出码, 两轨退出码, 三个都跑完, 被测函数全走 IR, 明细)。不调 emit。"""
    sname, head, fns, body, expect = shape
    stem = os.path.join(d, "s_" + sname)
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(program(head, body))
    hr = hcompile([rel(src), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    exits, fn, built = {}, {}, True
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(src), rel(exe)], mode)
        built = built and r.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
    built = built and exits[0] is not None and exits[1] is not None
    names = fns.split(",")
    return sname, host, exits, built, all(fn.get(n) == 1 for n in names), \
        " ".join("HIRFN %s=%r" % (n, fn.get(n)) for n in names)


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    n = {"A": [0, 0], "B": [0, 0]}                # 各段 [PASS, FAIL]
    todo = list(SHAPES)
    # 每格是三个子进程串行；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, pinned, detail), (_, _, _, _, expect) in \
                zip(pool.map(lambda c: cell(cc, d, c), todo), todo):
            oks = [judge(emit, "A %s 宿主 clang 编译并运行，退出码 = 手算期望 %d" % (tag, expect), host == expect,
                         "宿主=%r 期望=%r" % (host, expect))]
            oks.append(judge(emit, "A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                             "模式 0=%r IR=%r" % (exits.get(0), exits.get(1))))
            oks.append(judge(emit, "A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                             "模式 0=%r 宿主=%r" % (exits.get(0), host)))
            oks.append(judge(emit, "A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                             "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))))
            oks.append(judge(emit, "A %s IR 路径 = 宿主" % tag, exits.get(1) == host,
                             "IR=%r 宿主=%r" % (exits.get(1), host)))
            pinned = judge(emit, "B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["A"][0] += sum(oks)
            n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pinned
            n["B"][1] += 1 - pinned
    print("  · %d 格（字符串在表达式里的 %d 种出现位置）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        len(SHAPES), len(SHAPES), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "W2.2-S3 字符串字面量三列锁", run_all, red))
