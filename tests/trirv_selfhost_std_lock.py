#!/usr/bin/env python3
"""实现标准锁定（STD-TRV-SELFHOST-03，docs/ARCH-ROUTE-B-BLUEPRINT.md）。

编译器**用什么语言写**（实现语言标准）与编译器**能编译什么语言**（目标语言标准
STD-TRV-LANG-02）是两件事。目标语言扩到 C23/C++23 的同时，`cc/trirv_cc.c` 自身
必须留在「C99 严格子集 + `_Static_assert`」里「只收不放」——理由：自举链的最弱一环是 trirv_cc 自己；
保留极简 Stage0 种子的可移植性（换宿主/新架构时任意基础 C 编译器即可拉起）；
新特性的边界缺陷不与编译器自举耦合。

**ADR-45（2026-12-05 用户拍板）**：实现基线从纯 C99 修订为 **C99 严格子集 + `_Static_assert`**，
不升格为 C11——其余 C11/C23/GNU 特性继续冻结。依据（探针实测）：trirv_cc 与 tri-tcc 都已正确支持
`_Static_assert`（真断言过、假断言 `static assertion failed`、非常量与未定义标识符拒绝），宿主
`-std=c11` 原生支持；断言用的常量求值本就存在，且编译器源码里的断言会先被宿主编译器独立判一次，
TCB 增量极小，收益是把表长/枚举/偏移/布局不变量锁进每一次自举。第 1 列因此改用 `-std=c11`
（仅借它放行这一个关键字的语法，其余非基线特性由词法锁拦）。被探针排除的候选：`enum E : T`
（trirv_cc 不支持；布局上每个标量成员恒占一槽，堆收益为零；子字打包是独立 ABI 变更）、
`<stdckdint.h>`（guest 无头文件；45-trit 字上尺寸乘法溢出不可达——真正可达的负长度已在 guest
malloc 入口堵住）、`typeof`（C11 严格模式下宿主拒绝，放行须升 C23；纯 C99 宏已把类型与尺寸绑在
同一 token 上）。

trirv_cc 的目标语言扩张后，「自举固定点通过」不再能拦住有人在编译器源码里写
`_Generic`——所以本套件把实现标准**独立于 trirv_cc 的能力**锁成门禁：

  A. 第 1 列·宿主标准：`$HOSTCC -std=c11 -pedantic -pedantic-errors -Wall -Wextra -Werror`
     （`-std=c11` 仅用于放行 `_Static_assert`，ADR-45）
     编译 unity 入口 cc/trirv_cc.c，并把每个模块 .c（trirv_type.c 及后续新增的统一编译器
     模块）再独立编译一次，全部零诊断。非 ISO 的宿主库依赖只允许白名单（现仅 `strdup`，
     POSIX/C23）——在严格模式隐藏它的宿主（glibc）上以隐式声明诊断形式出现，其余一律失败。
  B. 词法锁（与编译器无关）：去注释/字面量后，C11/C23 关键字、C11+ 头文件宏形态、
     GNU 扩展一律不得出现（`__attribute__`/`__typeof__` 连 -pedantic 都不报）。
  C. 禁用语法子集（蓝图 STD-TRV-SELFHOST-03；trirv_cc 自 2026-12-05 起已能编译它们，
     所以更需要显式锁）：指定初始化器、复合字面量、柔性数组成员、匿名 struct/union
     成员、`[[属性]]`。第 1 列升到 `-std=c11` 后宿主也不再拒绝匿名成员——这一类只靠本条锁
     （能红自证在 MUST_FLAG_SYNTAX）。
  E. 位运算锁：编译器源码里不得出现二元 `&` `|` `^`（含 `&=` `|=` `^=`）。本征方言里这三个
     运算逐 trit 取 min / max / XOR，位标志与掩码在 guest 上与宿主语义不同（`1 & 4 == 1`）——
     同一份源码宿主全绿、自举后全错（2026-12-05 实测：导入函数的 static/变参状态用位标志返回，
     guest 上每个导入函数都被当成 static 改名）。状态用独立的 int 或不同的返回值区分。
  F. 断言锁：`_Static_assert` 的条件里出现 sizeof / offsetof 时，除下标 `[0]` 与字面量 `0` 之外
     不得再有数字字面量——`sizeof(int) == 9`、`sizeof(Node) == 378` 只在 guest 成立，宿主列当场断掉；
     `sizeof(void *) >= 2 * sizeof(int)` 反过来只在宿主成立。只许写宿主与 guest 恒成立的关系：
     表长对枚举、大小与偏移的序关系、宽度关系。不含 sizeof / offsetof 的断言不受限。
  D. 自证（红门禁）：对每一类违规注入样本，A/B/C/E/F 的检查器必须报出；对干净样本
     （含合规的 `_Static_assert`）必须零误报。检查器空转即本套件失败。
  G. `_Static_assert` 三列自证：真断言在宿主 `-std=c11`、trirv_cc、tri-tcc 三列都编得过，
     假断言在三列都编不过（红）——放行它的前提是三列行为一致，每次运行都重新证明。

范围 = Stage0 种子要编译的全部源码，自动发现（见 compiler_sources）：`cc/` 顶层的
trirv_*.c/.h + 子系统目录 ctx/ lex/ type/ sema/ hir/ cg/，现为 `cc/trirv_cc.c`（unity 包含
`trirv_arena.c/.h`、`trirv_type.c/.h`）。运行库（`cc/trirv_libc.c` 等）是 guest 侧目标代码，归 LANG-02 与 L3 管，不在此列。
ASan/UBSan 下的全量执行由 `run_all_tests.py --san` 承担。
函数地址作静态初值（蓝图禁用项）需要语义分析，本套件不查——trirv_cc 仍拒绝它，自举即报。

放宽（把某特性纳入实现基线）须走 ADR 修订，不是改本文件的表。在册修订：ADR-45（2026-12-05，
`_Static_assert`）。
"""
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC

ROOT = _bootstrap._R
CC_DIR = os.path.join(ROOT, "cc")

# Stage0 种子编译的实现源码 = 自动发现，新增模块无需改本文件：
#   cc/ 顶层的 trirv_*.c/.h（unity 入口 cc/trirv_cc.c 也在其中）+ 子系统目录下的全部 .c/.h。
# A 编译 unity 入口，并把每个模块 .c 再独立编译一次（unity 包含会掩盖缺失的 #include）；
# B/C 逐文件检查——命中时报出真实文件名与行号（unity 展开后的行号对不上源文件）。
UNITY_SRC = os.path.join("cc", "trirv_cc.c")
KNOWN_SEED_SOURCES = {UNITY_SRC, os.path.join("cc", "trirv_arena.c"), os.path.join("cc", "trirv_arena.h"),
                      os.path.join("cc", "trirv_type.c"), os.path.join("cc", "trirv_type.h")}
# 蓝图 §二 的六个子系统落地目录（ctx/ lex/ type/ sema/ hir/ cg/），出现即纳入
SUBSYSTEM_DIRS = ("ctx", "lex", "type", "sema", "hir", "cg")
# cc/ 下的目标侧代码（guest 运行库/固件/工具）：归 LANG-02 与 L3 管，不是编译器实现
NON_COMPILER_SOURCES = {
    "trirv_bchar_libc.c", "trirv_bin.c", "trirv_binmem.c", "trirv_busybox.c", "trirv_crt.c",
    "trirv_firmware.c", "trirv_guest_math.c", "trirv_guest_mem.c", "trirv_libc.c",
    "trirv_mem_bytes.c", "trirv_musl.c", "trirv_stdio.c",
}


def compiler_sources(cc_dir):
    """发现编译器实现源码，返回相对 cc_dir 的路径（'/' 分隔）。"""
    out = []
    for name in sorted(os.listdir(cc_dir)):
        p = os.path.join(cc_dir, name)
        if os.path.isdir(p):
            if name in SUBSYSTEM_DIRS:
                for dp, dns, fns in os.walk(p):
                    dns.sort()
                    out += [os.path.relpath(os.path.join(dp, fn), cc_dir).replace(os.sep, "/")
                            for fn in sorted(fns) if fn.endswith((".c", ".h"))]
        elif name.startswith("trirv_") and name.endswith((".c", ".h")) and name not in NON_COMPILER_SOURCES:
            out.append(name)
    return out


LINT_SOURCES = [os.path.join("cc", s) for s in compiler_sources(CC_DIR)]
INCLUDE_DIRS = ["cc"] + [os.path.join("cc", d) for d in SUBSYSTEM_DIRS
                         if os.path.isdir(os.path.join(CC_DIR, d))]

# 第 1 列：蓝图原命令（拍板口径另加 -pedantic-errors）+ 允许「隐式声明」降为警告以便套用 POSIX 白名单。
# -std=c11（ADR-45，2026-12-05）：仅用于放行 _Static_assert 的语法；其余 C11 特性仍由 B 词法锁拦。
STRICT_FLAGS = ["-std=c11", "-pedantic", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
                "-Wno-error=implicit-function-declaration"]
# 非 ISO C99 的宿主库依赖白名单（名字, 依据）
POSIX_ALLOWLIST = {
    "strdup": "POSIX.1-2001 / C23 标准化；源码中大量使用，guest 链接单元亦有定义",
}

FORBIDDEN_IDENTS = {
    # C11 关键字与 <std*.h> 宏形态。`_Static_assert` 自 ADR-45（2026-12-05）起在基线内，不在此表；
    # `static_assert` 宏形态仍冻结（要经 <assert.h>，且与 C23 关键字同形）。
    "static_assert": "C11 <assert.h> 宏 / C23 关键字",
    "_Generic": "C11 关键字",
    "_Alignas": "C11 关键字", "alignas": "C11 <stdalign.h> 宏",
    "_Alignof": "C11 关键字", "alignof": "C11 <stdalign.h> 宏",
    "_Thread_local": "C11 关键字", "thread_local": "C11 <threads.h> 宏 / C23 关键字",
    "_Atomic": "C11 关键字", "_Noreturn": "C11 关键字", "noreturn": "C11 <stdnoreturn.h> 宏",
    "char16_t": "C11 <uchar.h>", "char32_t": "C11 <uchar.h>",
    # C23 关键字
    "typeof": "C23 关键字（GNU 扩展同形）", "typeof_unqual": "C23 关键字",
    "constexpr": "C23 关键字", "nullptr": "C23 关键字", "nullptr_t": "C23 <stddef.h>",
    "bool": "C23 关键字", "true": "C23 关键字", "false": "C23 关键字",
    "char8_t": "C23 <uchar.h>", "_BitInt": "C23 关键字",
    # GNU 扩展
    "__attribute__": "GNU 扩展", "__attribute": "GNU 扩展",
    "__asm__": "GNU 扩展", "__asm": "GNU 扩展", "asm": "GNU 扩展",
    "__typeof__": "GNU 扩展", "__typeof": "GNU 扩展", "__extension__": "GNU 扩展",
    "__inline__": "GNU 扩展", "__restrict__": "GNU 扩展", "__restrict": "GNU 扩展",
    "__const": "GNU 扩展", "__volatile__": "GNU 扩展", "__volatile": "GNU 扩展",
    "__signed__": "GNU 扩展", "__signed": "GNU 扩展", "__label__": "GNU 扩展",
    "__auto_type": "GNU 扩展", "__int128": "GNU 扩展",
    "__real__": "GNU 扩展（C99 _Complex 的 GNU 拼写）", "__imag__": "GNU 扩展",
}
FORBIDDEN_PREFIXES = {"__builtin_": "GNU 内建"}

# 既有例外——「只收不放」：每条写明来由，只能减少。新增一条 = 放宽实现基线，须走 ADR 修订。
#   token → 允许出现该 token 的整行（去注释后的行文本，精确相等）；出现在别的任何位置都失败。
#   例外从源码里消失后本套件会要求把它从表里删掉（表不许留死条目）。
TOKEN_EXCEPTIONS = {
    # 宿主侧 45-trit 宽整型：`#ifdef __TRIRV__` 的 #else 分支（guest 侧用原生 long）。
    # 这是实现源码对非 ISO C99 的**唯一现存依赖**：没有 __int128 的严格 C99 宿主
    # （如 MSVC、32 位目标）编不出宿主版 trirv_cc——Stage0 种子可移植性的待办项。
    "__int128": (
        ("cc/trirv_cc.c", "typedef __int128 tri_wide;"),
        ("cc/trirv_cc.c", "typedef unsigned __int128 tri_uw;"),
    ),
}

TYPE_WORDS = {"const", "volatile", "restrict", "unsigned", "signed", "struct", "union", "enum",
              "long", "short", "int", "char", "float", "double", "void", "_Bool"}


# ---------------------------------------------------------------- 词法层
def strip_c(text):
    """去掉注释与字符串/字符字面量的**内容**，保留引号与每个字符的列位置（行号可回溯）。"""
    out = []
    i, n = 0, len(text)
    st = None                      # None | 'lc' | 'bc' | 'str' | 'chr'
    while i < n:
        c = text[i]
        d = text[i + 1] if i + 1 < n else ""
        if st is None:
            if c == "/" and d == "/":
                st = "lc"; out.append("  "); i += 2; continue
            if c == "/" and d == "*":
                st = "bc"; out.append("  "); i += 2; continue
            if c == '"':
                st = "str"; out.append(c); i += 1; continue
            if c == "'":
                st = "chr"; out.append(c); i += 1; continue
            out.append(c); i += 1; continue
        if st == "lc":
            if c == "\n":
                st = None; out.append(c)
            else:
                out.append("\t" if c == "\t" else " ")
            i += 1; continue
        if st == "bc":
            if c == "*" and d == "/":
                st = None; out.append("  "); i += 2; continue
            out.append("\n" if c == "\n" else " "); i += 1; continue
        if c == "\\" and i + 1 < n:
            out.append("  "); i += 2; continue
        if c == "\n":                # 未闭合字面量：交还给正常扫描（行号不漂移）
            st = None; out.append(c); i += 1; continue
        if (st == "str" and c == '"') or (st == "chr" and c == "'"):
            st = None; out.append(c); i += 1; continue
        out.append(" "); i += 1
    return "".join(out)


def blank_directives(stripped):
    """抹掉预处理指令行（含续行）：语法模式检查只看会被编译器解析的代码。"""
    out = []
    cont = False
    for line in stripped.split("\n"):
        is_dir = cont or line.lstrip().startswith("#")
        out.append("" if is_dir else line)
        cont = is_dir and line.rstrip().endswith("\\")
    return "\n".join(out)


def _line_of(text, idx):
    return text.count("\n", 0, idx) + 1


def _line_text(stripped, idx):
    a = stripped.rfind("\n", 0, idx) + 1
    b = stripped.find("\n", idx)
    return stripped[a:(b if b >= 0 else len(stripped))].strip()


def lint_tokens(stripped, src=""):
    """B：C11/C23 关键字、头文件宏形态、GNU 扩展。返回 [(行, 规则, 说明)]。

    TOKEN_EXCEPTIONS 里登记的 (文件, 整行) 精确命中时放行；返回的命中里不含例外。"""
    hits = []
    for m in re.finditer(r"[A-Za-z_]\w*", stripped):
        w = m.group(0)
        if w in TOKEN_EXCEPTIONS:
            if any(f == src and _line_text(stripped, m.start()) == stmt
                   for f, stmt in TOKEN_EXCEPTIONS[w]):
                continue
            hits.append((_line_of(stripped, m.start()), "B.词法",
                         "'%s'：GNU 扩展（例外表只允许 %s）" % (w, " / ".join(
                             "`%s`" % stmt for f, stmt in TOKEN_EXCEPTIONS[w]))))
            continue
        if w in FORBIDDEN_IDENTS:
            hits.append((_line_of(stripped, m.start()), "B.词法", "'%s'：%s" % (w, FORBIDDEN_IDENTS[w])))
        else:
            for pre, why in FORBIDDEN_PREFIXES.items():
                if w.startswith(pre):
                    hits.append((_line_of(stripped, m.start()), "B.词法", "'%s'：%s" % (w, why)))
                    break
    return hits


def exceptions_used(stripped, src):
    """源码里仍然存在的例外行集合 {(token, 行文本)}——用于要求例外表不留死条目。"""
    used = set()
    for tok, entries in TOKEN_EXCEPTIONS.items():
        for f, stmt in entries:
            if f == src:
                for m in re.finditer(r"[A-Za-z_]\w*", stripped):
                    if m.group(0) == tok and _line_text(stripped, m.start()) == stmt:
                        used.add((tok, stmt))
    return used


def _match_back(stripped, close):
    """close 处是 ')'，返回配对 '(' 的下标；不配对返回 -1。"""
    depth = 0
    i = close
    while i >= 0:
        c = stripped[i]
        if c == ")":
            depth += 1
        elif c == "(":
            depth -= 1
            if depth == 0:
                return i
        i -= 1
    return -1


def _match_fwd(stripped, open_idx):
    """open_idx 处是 '{'，返回配对 '}' 的下标；不配对返回 -1。"""
    depth = 0
    for i in range(open_idx, len(stripped)):
        c = stripped[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
    return -1


def _is_type_name(content):
    """括号内是否是一个类型名（复合字面量的形态）。

    单个标识符 → 视为 typedef 名；多个记号 → 只允许类型关键字/限定符、
    struct/union/enum 后的一个标签、`*` 与数组维度（维度内容整体忽略）。形参表
    （`int a`、`char **argv`、含嵌套括号的函数指针）因含参数名而不满足。"""
    toks = re.findall(r"[A-Za-z_]\w*|\S", re.sub(r"\[[^\]]*\]", "[]", content))
    if len(toks) == 1 and re.match(r"[A-Za-z_]\w*$", toks[0]):
        return True
    tag_ok = False
    for t in toks:
        if re.match(r"[A-Za-z_]\w*$", t):
            if t in TYPE_WORDS:
                tag_ok = t in ("struct", "union", "enum")
            elif tag_ok:
                tag_ok = False
            else:
                return False
        elif t in ("*", "[", "]"):
            continue
        else:
            return False
    return True


def lint_syntax(code):
    """C：禁用语法子集。入参须已 strip_c + blank_directives。返回 [(行, 规则, 说明)]。"""
    hits = []

    def add(idx, rule, what):
        hits.append((_line_of(code, idx), rule, what))

    for m in re.finditer(r"[\{,]\s*\.\s*[A-Za-z_]\w*\s*=(?!=)", code):
        add(m.start(), "C.指定初始化器", "字段设计器 `.name =`（C99 允许；实现基线禁用）")
    for m in re.finditer(r"[\{,]\s*\[[^\[\]]*\]\s*=(?!=)", code):
        add(m.start(), "C.指定初始化器", "数组设计器 `[i] =`（C99 允许；实现基线禁用）")
    for m in re.finditer(r"\[\s*\]\s*;", code):
        add(m.start(), "C.柔性数组成员", "`T name[];`（C99 允许；实现基线禁用）")
    for m in re.finditer(r"\[\[", code):
        add(m.start(), "C.属性", "`[[属性]]`（C23）")
    # 匿名 struct/union 成员：无标签定义体后直接 `;`（`typedef struct {…} T;` 不算）
    for m in re.finditer(r"\b(?:struct|union)\s*\{", code):
        if code[max(0, m.start() - 8):m.start()].rstrip().endswith("typedef"):
            continue
        close = _match_fwd(code, m.end() - 1)
        if close >= 0 and code[close + 1:].lstrip().startswith(";"):
            add(m.start(), "C.匿名成员", "匿名 struct/union 成员（C11；实现基线禁用）")
    # 复合字面量 `(类型){…}`：`)` 紧跟 `{`，括号内是类型名，且 `(` 前不是名字
    # （排除 `if (x) {`、函数定义头 `int f(T x){`、带花括号体的函数式宏 `M(x) {`）
    for m in re.finditer(r"\)\s*\{", code):
        close = m.start()
        op = _match_back(code, close)
        if op < 0:
            continue
        content = code[op + 1:close]
        if content.strip() in ("", "void") or ";" in content:
            continue
        before = code[:op].rstrip()
        last = re.search(r"([A-Za-z_]\w*|\S)$", before)
        if not last or re.match(r"[A-Za-z_]\w*$", last.group(1)) or last.group(1) in ("]", ")"):
            continue
        if _is_type_name(content):
            add(op, "C.复合字面量", "`(%s){…}`（C99 允许；实现基线禁用）" % " ".join(content.split()))
    return hits


_CAST_PTR = re.compile(r"^\s*(?:[A-Za-z_]\w*\s+)*[A-Za-z_]\w*\s*\*+\s*(?:(?:const|volatile)\s*)*$")


def _cast_pointer(before):
    """`before` 以 ')' 结尾：这对括号是不是「指针类型强制转换」——`(T *)` / `(struct S *)` /
    `(const char *)` / `(T * const)`。只认以 `*` 收尾的说明符序列；`(a)`、`(int)`、`(a * b)`、
    `(f(x))` 都不算。"""
    depth = 0
    for k in range(len(before) - 1, -1, -1):
        ch = before[k]
        if ch == ")":
            depth += 1
        elif ch == "(":
            depth -= 1
            if depth == 0:
                return _CAST_PTR.match(before[k + 1:-1]) is not None
    return False


def lint_bitwise(code):
    """E：二元位运算。入参须已 strip_c + blank_directives。返回 [(行, 规则, 说明)]。

    `&&` / `||` 是逻辑运算，放行；一元 `&`（取地址）放行——前一记号不是操作数、`return &x` /
    `sizeof &x`、或指针类型强制转换之后 `(T *)&x`（2026-12-05 补：初版把它误报成二元）；
    其余 `&` `|` `^` 与三种复合赋值一律报出。"""
    hits = []
    why = "本征方言里 & | ^ 逐 trit 取 min/max/XOR，位标志与掩码在 guest 上语义不同（1 & 4 == 1）"
    i, n = 0, len(code)
    while i < n:
        c = code[i]
        if c not in "&|^":
            i += 1
            continue
        if code.startswith("&&", i) or code.startswith("||", i):
            i += 2
            continue
        op = code[i:i + 2] if code[i + 1:i + 2] == "=" else c
        if c == "&" and op == "&":
            before = code[:i].rstrip()
            prev = before[-1:]
            word = re.search(r"[A-Za-z_]\w*$", before)
            if prev not in (")", "]") and not re.match(r"[A-Za-z0-9_]", prev or " "):
                i += 1                      # 取地址：前一记号不是操作数
                continue
            if prev == ")" and _cast_pointer(before):
                i += 1                      # 取地址：`(T *)&x`，强制转换之后
                continue
            if word and word.group(0) in ("return", "sizeof", "case", "else", "do"):
                i += 1                      # 取地址：`return &x` / `sizeof &x`
                continue
        hits.append((_line_of(code, i), "E.位运算", "'%s'：%s" % (op, why)))
        i += len(op)
    return hits


def _paren_group(code, i):
    """code[i] 是左括号：返回 (这对括号之间的内容, 右括号下标)。入参已 strip_c。"""
    depth = 0
    for j in range(i, len(code)):
        if code[j] == "(":
            depth += 1
        elif code[j] == ")":
            depth -= 1
            if depth == 0:
                return code[i + 1:j], j
    return code[i + 1:], len(code)


def _first_arg(arg):
    """取实参表的第一个顶层实参（条件）。"""
    depth = 0
    for j, ch in enumerate(arg):
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        elif ch == "," and depth == 0:
            return arg[:j]
    return arg


def lint_assert_numbers(code):
    """F：`_Static_assert` 的条件里不得写死平台绝对数。入参须已 strip_c + blank_directives。
    返回 [(行, 规则, 说明)]。

    条件里出现 sizeof / offsetof 时，除下标 `[0]` 与十进制字面量 `0` 之外不得再有数字字面量：
    `sizeof(int) == 9`、`sizeof(Node) == 378` 只在 guest 成立；`sizeof(void *) >= 2 * sizeof(int)`
    只在宿主成立——自举两列必有一列断掉。要锁数字就先把数字写成枚举（表长对枚举），
    或者改写成序关系。不含 sizeof / offsetof 的断言（枚举上限之类）不受限。"""
    hits = []
    i, n = 0, len(code)
    while i < n:
        m = re.compile(r"\b_Static_assert\s*\(").search(code, i)
        if m is None:
            break
        arg, end = _paren_group(code, m.end() - 1)
        cond = _first_arg(arg)
        if "sizeof" in cond or "offsetof" in cond:
            probe = re.sub(r"\[\s*0\s*\]", "", cond)
            probe = re.sub(r"(?<![\w.])0+(?![\w.])", "", probe)     # 十进制字面量 0（0x.. 后跟 x，不匹配）
            if re.search(r"\d", probe):
                hits.append((_line_of(code, m.start()), "F.断言字面量",
                             "`%s`：含 sizeof/offsetof 的断言里不得出现 [0] 与 0 以外的数字字面量"
                             "（平台绝对数；改成表长对枚举或序关系）" % " ".join(cond.split())[:70]))
        i = end + 1
    return hits


def lint_source(text, src=""):
    """对一份源码做 B+C+E+F。返回 (findings, stripped)。"""
    stripped = strip_c(text)
    return lint_tokens(stripped, src) + lint_syntax(blank_directives(stripped)) \
        + lint_bitwise(blank_directives(stripped)) + lint_assert_numbers(blank_directives(stripped)), stripped


def non_posix_implicit(diag):
    """A 的补充：从编译诊断里找出不在 POSIX 白名单内的隐式声明函数名。"""
    bad = set()
    for m in re.finditer(r"implicit declaration of function '([A-Za-z_]\w*)'", diag):
        if m.group(1) not in POSIX_ALLOWLIST:
            bad.add(m.group(1))
    return bad


# ---------------------------------------------------------------- 第 1 列
def strict_compile(src, extra_inc=()):
    """按蓝图第 1 列命令编译；返回 (ok, 诊断文本, 白名单命中)。"""
    obj = os.path.join(_bootstrap.run_dir(), "std_lock.o")
    cmd = [HOSTCC] + STRICT_FLAGS + ["-c", "-o", obj]
    for d in extra_inc:
        cmd += ["-I", os.path.join(ROOT, d)]
    cmd.append(os.path.join(ROOT, src) if not os.path.isabs(src) else src)
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=300)
    diag = (r.stdout or "") + (r.stderr or "")
    allowed = {m.group(1) for m in re.finditer(r"implicit declaration of function '([A-Za-z_]\w*)'", diag)}
    bad = non_posix_implicit(diag)
    return (r.returncode == 0 and not bad), diag, sorted(allowed & set(POSIX_ALLOWLIST))


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + detail) if detail else ""))

    # ---------- A. 第 1 列·宿主标准 ----------
    check("范围发现含已知种子源（trirv_cc.c / trirv_arena.[ch] / trirv_type.[ch]）：%d 个文件" % len(LINT_SOURCES),
          KNOWN_SEED_SOURCES <= set(LINT_SOURCES), "漏：%s" % sorted(KNOWN_SEED_SOURCES - set(LINT_SOURCES)))
    good, diag, allowed = strict_compile(UNITY_SRC, INCLUDE_DIRS)
    check("A 第 1 列 %s -std=c11 -pedantic -pedantic-errors -Wall -Wextra -Werror：%s" % (HOSTCC, UNITY_SRC),
          good, diag.strip()[-1200:])
    for name in allowed:
        check("A POSIX 白名单依赖 %s（%s）" % (name, POSIX_ALLOWLIST[name]), True)
    # 每个模块 .c 独立编译：unity 包含会掩盖缺失的 #include
    for src in LINT_SOURCES:
        if src.endswith(".c") and src != UNITY_SRC:
            good, diag, _ = strict_compile(src, INCLUDE_DIRS)
            check("A 第 1 列 模块独立编译：%s" % src, good, diag.strip()[-1200:])

    # ---------- B/C. 词法锁 + 禁用语法 ----------
    used_all = set()
    for src in LINT_SOURCES:
        with open(os.path.join(ROOT, src), encoding="utf-8", errors="replace") as fp:
            text = fp.read()
        hits, stripped = lint_source(text, src)
        used_all |= exceptions_used(stripped, src)
        check("B+C+E+F 词法/语法/位运算/断言锁：%s（%d 行）" % (src, stripped.count("\n") + 1), not hits,
              "; ".join("%s:L%d %s %s" % ((src,) + h) for h in hits[:12]))
    declared = {(tok, stmt) for tok, es in TOKEN_EXCEPTIONS.items() for f, stmt in es}
    check("B 例外表无死条目（例外已从源码消除的须删表项）：%d 条在册" % len(declared),
          declared == used_all, "表内有而源码已无：%s" % sorted(declared - used_all))
    check("B 每条例外都确有其行（在册 %d 条）" % len(declared), used_all <= declared,
          "源码命中但表外：%s" % sorted(used_all - declared))

    # ---------- D. 自证：检查器必须能红 ----------
    MUST_FLAG_TOKEN = [
        ("constexpr", "constexpr int k = 3;\nint main(void){ return k; }"),
        ("nullptr", "int main(void){ int *p = nullptr; return p == 0; }"),
        ("bool", "int main(void){ bool b = 1; return b ? 0 : 1; }"),
        ("typeof", "int main(void){ int x = 1; typeof(x) y = x; return y; }"),
        ("__typeof__", "int main(void){ int x = 1; __typeof__(x) y = x; return y; }"),
        ("__attribute__", "__attribute__((unused)) static int g;\nint main(void){ return 0; }"),
        ("__builtin_", "int f(unsigned x){ return __builtin_clz(x); }"),
        ("_Alignas", "_Alignas(16) int g;\nint main(void){ return 0; }"),
        ("_Generic", "int main(void){ return _Generic(1, int: 1, default: 0); }"),
    ]
    for word, src in MUST_FLAG_TOKEN:
        hits, _ = lint_source(src)
        check("D 词法锁能红：'%s'" % word,
              any(word in h[2] and h[1] == "B.词法" for h in hits), "未报出")
    # `_Static_assert` 在基线内（ADR-45）：词法锁不得再报它；`static_assert` 宏形态照旧要报
    for tag, src in (("函数内", 'int main(void){ _Static_assert(1, "x"); return 0; }\n'),
                     ("文件作用域", 'enum { K_COUNT = 3; };\n_Static_assert(K_COUNT > 2, "k");\nint main(void){ return 0; }\n'),
                     ("无消息串", "int main(void){ _Static_assert(1); return 0; }\n")):
        hits, _ = lint_source(src)
        check("D 词法锁不误报 `_Static_assert`（%s）" % tag, not hits, "; ".join("L%d %s %s" % h for h in hits[:3]))
    hits, _ = lint_source('#include <assert.h>\nint main(void){ static_assert(1, "x"); return 0; }\n')
    check("D 词法锁能红：'static_assert' 宏形态仍冻结", any("static_assert" in h[2] for h in hits), "未报出")

    # 规则 F 能红 / 不误报（ADR-45 的源码书写约束：断言只写宿主与 guest 恒成立的关系）
    for src in ('_Static_assert(sizeof(int) == 9, "guest 绝对数");\n',
                '_Static_assert(sizeof(struct Node) == 378, "guest 绝对数");\n',
                '_Static_assert(sizeof(void *) >= 2 * sizeof(int), "只在宿主成立");\n',
                '_Static_assert(offsetof(struct S, b) - offsetof(struct S, a) == 9, "偏移差");\n',
                'int main(void){ _Static_assert(8 == sizeof(void *), "宿主绝对数"); return 0; }\n',
                '_Static_assert(sizeof(int) == 9 /* 注释里的不算，字面量算 */, "x");\n'):
        hits, _ = lint_source(src)
        check("D 断言锁能红：%s" % src.strip()[:58], len(hits) == 1 and hits[0][1] == "F.断言字面量",
              "; ".join("L%d %s %s" % h for h in hits[:3]))
    for src in ('_Static_assert(sizeof tbl / sizeof tbl[0] == K_COUNT, "表长对枚举");\n',
                '_Static_assert(sizeof(struct Sub) <= sizeof(struct Parent), "大小序关系");\n',
                '_Static_assert(offsetof(struct S, b) > offsetof(struct S, a), "偏移序关系");\n',
                '_Static_assert(sizeof(void *) >= sizeof(int), "宽度关系");\n',
                '_Static_assert(sizeof(void *) % ARENA_ALIGN == 0, "0 是允许的字面量");\n',
                '_Static_assert(K_COUNT <= 64, "不含 sizeof 的断言不受限");\n'):
        hits, _ = lint_source(src)
        check("D 断言锁不误报：%s" % src.strip()[:58], not hits, "; ".join("L%d %s %s" % h for h in hits[:3]))
    MUST_FLAG_SYNTAX = [
        ("C.指定初始化器", "struct P { int x, y; };\nint main(void){ struct P p = { .y = 2, .x = 1 }; return p.x; }"),
        ("C.指定初始化器", "int main(void){ int a[4] = { [2] = 7, [0] = 5 }; return a[2]; }"),
        ("C.复合字面量", "int main(void){ int *p = (int[3]){1, 2, 3}; return p[1]; }"),
        ("C.复合字面量", "typedef struct { int a; } T;\nint main(void){ T t = (T){0}; return t.a; }"),
        ("C.复合字面量", "struct P { int x; };\nint main(void){ struct P *p = &(struct P){5}; return p->x; }"),
        ("C.柔性数组成员", "struct F { int n; int a[]; };\nint main(void){ return 0; }"),
        ("C.匿名成员", "struct S { int a; union { int b; char c[4]; }; };\nint main(void){ return 0; }"),
        ("C.属性", "[[nodiscard]] int f(void){ return 1; }\nint main(void){ return f(); }"),
    ]
    for rule, src in MUST_FLAG_SYNTAX:
        hits, _ = lint_source(src)
        check("D 语法锁能红：%s" % rule, any(h[1] == rule for h in hits),
              "未报出（%s）" % "; ".join("%s %s" % (h[1], h[2]) for h in hits[:3]))

    MUST_FLAG_BITWISE = [
        ("&", "int f(int fl){ return (fl & 4) != 0; }"),
        ("&", "int *f(int v[4]){ return v & 0; }"),          # `]`/标识符之后的 & 是二元的

        ("|=", "int g(int fl){ fl |= 2; return fl; }"),
        ("^", "int h(int a, int b){ return a ^ b; }"),
        ("|", "int k(int a){ return a | 1; }"),
        ("&=", "int m(int a){ a &= 3; return a; }"),
        ("^=", "int n_(int a){ a ^= 1; return a; }"),
    ]
    for op, src in MUST_FLAG_BITWISE:
        hits, _ = lint_source(src)
        check("D 位运算锁能红：'%s'" % op, any(h[1] == "E.位运算" and ("'%s'" % op) in h[2] for h in hits),
              "未报出（%s）" % "; ".join("%s %s" % (h[1], h[2]) for h in hits[:3]))
    # 2026-12-05：放行「指针类型强制转换后取地址」之后，`)` 之后的 & 必须仍按二元报——括号里不是转换类型
    for src in ("int f(int a, int b){ return (a) & b; }\n",
                "int f(int a, int b, int c){ return (a * b) & c; }\n",
                "int f(int a){ return (int) a & 1; }\n",
                "int f(int *p){ return (*p) & 3; }\n"):
        hits, _ = lint_source(src)
        check("D 位运算锁能红（`)` 之后仍是二元 &）：%s" % src.strip()[-22:], len(hits) == 1 and hits[0][1] == "E.位运算",
              "未报出（%s）" % "; ".join("%s %s" % (h[1], h[2]) for h in hits[:3]))

    CLEAN = r'''#include <stdio.h>
#include <string.h>
#include <stdlib.h>
/* 注释里的 _Generic / typeof / [[nodiscard]] / (int){0} 不算 */
#define LOCK(l) { (l) = 1; }
#define WITH(x) ((x) + 1)
typedef struct { int a; char *s; } T;
typedef union { int i; char c[4]; } U;
enum { A, B = 2, TAB_N };
_Static_assert(sizeof(void *) >= sizeof(int), "指针不窄于 int");
static const char *names[] = {"typeof", "_Static_assert"};   /* 字符串同理 */
static int tab[TAB_N] = {1, 2, 3};
_Static_assert(sizeof tab / sizeof tab[0] == TAB_N, "表长对枚举");
static int sum(int n, int *v){ int i, s = 0; for (i = 0; i < n; i++) s += v[i]; return s; }
static void g(int a[], int n){ int i; for (i = 0, a[0] = 1; i < n; i++) a[i] = 0; }
static void h(int (*cb)(void), char **argv){ if (cb) { argv[0] = 0; } }
static int inline_fn(int x) { return x; }
static int vf(void) { return 1; }
int main(int argc, char **argv){
    T t; U u; char buf[16]; int m[2][2] = {{1, 2}, {3, 4}}; int n = argc;
    int vla[n > 1 ? n : 1]; long long wide = 1; register int r = 0;
    struct P { int x, y; } p = {1, 2};
    struct { int q; } inner = {7};
    struct S { int tagless_check; };
    t.a = sum(3, tab); t.s = buf; u.i = 0; vla[0] = (int)wide + r; LOCK(t.a);
    t.s = (char *)&t.a;                     /* 强制转换后取地址：一元 & */
    { int *q = &t.a; int (*fp)(void) = &vf; if ((n > 0 && n < 3) || n == 5) { q = &m[1][0]; h(fp, &argv[0]); }
      t.a += *q; r += fp != 0; }
    snprintf(buf, sizeof buf, "%d", WITH(A) + B); buf[0] = 'x'; buf[1] = '\0';
    while (n > 0) { n--; } if (n) { n = 0; } else { n = 1; }
    switch (n) { case 0: break; default: break; }
    g(vla, 1); h(vf, argv); r += inline_fn(n);
    return m[1][0] + p.x + p.y + inner.q + vla[0] + (names[0] != 0);
}
'''
    for src in ("static int g[4];\nint *f(void){ return &g[2]; }\n",
                "int f(int x){ return sizeof &x; }\n",
                "static const int ci = 3;\nint *f(void){ return (int *)&ci; }\n",
                "static const int ci = 3;\nint *f(void){ return (int * const)&ci; }\n",
                "typedef struct { int a; } S;\nvoid *f(S *p){ return (const struct S * volatile)&p; }\n"):
        hits, _ = lint_source(src)
        check("D 位运算锁不误报取地址：%s" % src.strip().splitlines()[-1][:40], not hits,
              "; ".join("L%d %s %s" % h for h in hits[:3]))
    hits, _ = lint_source(CLEAN)
    check("D 干净样本零误报（声明/控制流/typedef 匿名/嵌套初始化/宏/取地址/逻辑与或/合规断言）", not hits,
          "; ".join("L%d %s %s" % h for h in hits[:8]))
    ex_ok = "typedef __int128 tri_wide;\n"
    ex_bad = ("typedef __int128 tri_wide;\n"
              "static tri_wide sh(tri_wide a){ return (__int128)(a >> 1); }\n")
    h1, _ = lint_source(ex_ok, "cc/trirv_cc.c")
    h2, _ = lint_source(ex_bad, "cc/trirv_cc.c")
    check("D 例外表精确到行：登记行放行、同 token 出现在别处即报",
          not h1 and any("__int128" in h[2] for h in h2))
    check("D POSIX 白名单解析：strdup 放行、其它拒绝",
          not non_posix_implicit("x.c:1:1: warning: implicit declaration of function 'strdup'")
          and non_posix_implicit("x.c:1:1: warning: implicit declaration of function 'strtoul'") == {"strtoul"})

    # 范围发现必须能红：新增模块/子系统目录自动纳入；目标侧代码、脚本、非子系统目录不误收
    tmp = _bootstrap.run_dir()
    tmp_cc = os.path.join(tmp, "cc")
    for rel in ("trirv_cc.c", "trirv_type.c", "trirv_type.h", "trirv_arena.c", "trirv_arena.h",
                "trirv_hir.c", "trirv_libc.c", "trirv_guest_math.c", "trirv_cc.py", "notes.md",
                "ctx/trirv_ctx.c", "hir/pass_layout.c", "tools/trirv_tool.c", "cc/__pycache__/x.c"):
        p = os.path.join(tmp_cc, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, "w").close()
    must = {"trirv_arena.c", "trirv_arena.h", "trirv_hir.c", "ctx/trirv_ctx.c", "hir/pass_layout.c"}
    must_not = {"trirv_libc.c", "trirv_guest_math.c", "trirv_cc.py", "notes.md",
                "tools/trirv_tool.c", "cc/__pycache__/x.c"}
    found = set(compiler_sources(tmp_cc))
    check("D 范围发现能红：新增模块与子系统目录自动纳入", must <= found, "漏：%s" % sorted(must - found))
    check("D 范围发现不误收：目标侧运行库/脚本/非子系统目录", not (found & must_not),
          "误收：%s" % sorted(found & must_not))

    # 第 1 列的编译器必须真的拒绝越界写法
    COMPILE_MUST_FAIL = [
        # 匿名成员不在此列：第 1 列升到 -std=c11 后宿主不再拒绝它（C11 合法），只由 C 词法/语法锁拦，
        # 能红自证在 MUST_FLAG_SYNTAX（"C.匿名成员"）。
        ("typeof（C23/GNU）", "int main(void){ int x = 1; typeof(x) y = x; return y; }"),
        ("[[属性]]（C23）", "[[nodiscard]] int f(void){ return 1; }\nint main(void){ return f(); }"),
        ("无原型声明 ()", "static int g(){ return 1; }\nint main(void){ return g(); }"),
        ("GNU 语句表达式", "int main(void){ int x = ({ int t = 1; t + 1; }); return x; }"),
    ]
    for tag, src in COMPILE_MUST_FAIL:
        path = os.path.join(tmp, "must_fail_%d.c" % len(tag))
        with open(path, "w") as fp:
            fp.write(src)
        good, diag, _ = strict_compile(path)
        check("D 第 1 列能红：%s" % tag, not good,
              "越界写法被放行" if good else "")
    path = os.path.join(tmp, "must_pass.c")
    with open(path, "w") as fp:
        fp.write(CLEAN)
    good, diag, _ = strict_compile(path)
    check("D 第 1 列能绿：干净样本（含两条合规 `_Static_assert`，-std=c11）", good, diag.strip()[-400:])

    # ---------- G. `_Static_assert` 三列自证（ADR-45）：真断言三列都过，假断言三列都红 ----------
    SA_TRUE = ('enum { K_COUNT = 3 };\nstatic int tbl[K_COUNT];\n'
               '_Static_assert(sizeof tbl / sizeof tbl[0] == K_COUNT, "tbl 对齐枚举");\n'
               '_Static_assert(sizeof(void *) >= sizeof(int), "指针不窄于 int");\n'
               '_Static_assert(K_COUNT * 2 + 1 == 7, "带算术的常量表达式");\n'
               'int main(void){ tbl[0] = K_COUNT; _Static_assert(1, "恒真"); return tbl[0] - 3; }\n')
    # 假断言同时改两处：命名常量比较、带 + * 的算术（2026-12-05：自举编译器曾在 guest 上对后者除零）
    SA_FALSE = SA_TRUE.replace('_Static_assert(1, "恒真");', '_Static_assert(K_COUNT == 4, "恒假");')
    SA_FALSE = SA_FALSE.replace('_Static_assert(K_COUNT * 2 + 1 == 7, "带算术的常量表达式");',
                                '_Static_assert(K_COUNT * 2 + 1 == 8, "恒假：带算术");')
    sa_t, sa_f = os.path.join(tmp, "sa_true.c"), os.path.join(tmp, "sa_false.c")
    for path, text in ((sa_t, SA_TRUE), (sa_f, SA_FALSE)):
        with open(path, "w") as fp:
            fp.write(text)
    good, diag, _ = strict_compile(sa_t)
    check("G 宿主 -std=c11：真断言编得过", good, diag.strip()[-300:])
    good, diag, _ = strict_compile(sa_f)
    check("G 宿主 -std=c11：假断言编不过（红）", not good and "static assertion" in diag.lower(),
          diag.strip()[-300:])
    from _build_cache import build_host_cc
    cc = os.path.relpath(build_host_cc(), ROOT)
    for tag, path, want_ok in (("真断言编得过", sa_t, True), ("假断言编不过（红）", sa_f, False)):
        out = path[:-2] + ".trv"
        if os.path.exists(out):
            os.remove(out)
        r = subprocess.run([cc, os.path.relpath(path, ROOT), os.path.relpath(out, ROOT)],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        both = r.stdout + r.stderr
        if want_ok:
            check("G trirv_cc：真断言编得过", r.returncode == 0 and os.path.exists(out), both[-300:])
        else:
            check("G trirv_cc：假断言编不过（红）",
                  r.returncode != 0 and "static assertion" in both.lower() and not os.path.exists(out), both[-300:])
    tcc = os.path.join(ROOT, "tinycc", "trirv-tcc")
    if not os.path.exists(tcc):
        print("SKIP G tri-tcc：%s 未构建（不计入 PASS）" % os.path.relpath(tcc, ROOT))
    else:
        tcc_flags = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int", "-Dtrue=1", "-Dfalse=0",
                     "-D__TRIRV__=1", "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]
        for tag, path, want_ok in (("真断言编得过", sa_t, True), ("假断言编不过（红）", sa_f, False)):
            obj = path[:-2] + ".o"
            if os.path.exists(obj):
                os.remove(obj)
            r = subprocess.run([os.path.relpath(tcc, ROOT)] + tcc_flags
                               + ["-c", os.path.relpath(path, ROOT), "-o", os.path.relpath(obj, ROOT)],
                               cwd=ROOT, capture_output=True, text=True, timeout=120)
            both = r.stdout + r.stderr
            if want_ok:
                check("G tri-tcc：真断言编得过", r.returncode == 0 and os.path.exists(obj), both[-300:])
            else:
                check("G tri-tcc：假断言编不过（红）",
                      r.returncode != 0 and "static assertion" in both.lower() and not os.path.exists(obj), both[-300:])

    print("实现标准锁定（STD-TRV-SELFHOST-03）契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
