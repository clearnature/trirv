#!/usr/bin/env python3
"""W2.2-S1「字标量口径」的三列红锁（Wave 2 第一片，2026-12-21）。

背景：C 前端 IR 路径的准入判据 hir_scalar_word 只认 int / 指针 / char 系 / _Bool，short / unsigned /
long 系与枚举被排除——它们在目标上同为 9 tryte 的一个字、表示与 int 相同，排除它们是判据的口径问题，
不是数据模型（W2.1 盘点：含这一类拒绝点的回退函数 800 个、只卡它的 480 个）。S1 把口径放宽到全部
9-tryte 整型。放宽之前必须先有锁：what-if 只证明了「扫掠面上与旧路径逐字节相同」，不证明 unsigned /
long 系在扫掠面之外也对——符号性（DIVU / REMU / SLTU）是发射器按操作数类型选的，带这些类型的降低
路径此前没被 C 前端行使过。

类型变体矩阵（2026-12-10 裁决的直接适用：类型判据改写必须带类型变体矩阵——语料全绿会放过整类错编）：
8 种 9-tryte 整型 + int 对照，逐形态成程序（实测更正：枚举在本编译器里类型就是 int，放宽前已在 IR 路径上，
所以真正被放宽的是 7 种——short / unsigned short / unsigned / long / unsigned long / long long /
unsigned long long；枚举列留作对照与「枚举负值」目标模型形态）。三列退出码：宿主 clang / TRV_HIR_EXPR=0 / TRV_HIR_EXPR=1
（VM 实跑）；外加「被测函数确实走 IR 路径」（HIRFN，防真空）——放宽前这一钉对 7 种被放宽的类型必红
（IR 路径对它们一律回退），放宽后转绿。用例自检：宿主退出码必须等于手算期望（用例自己写错时先红在这里）。

  A  三列值：IR 路径 = 模式 0 恒成立；模式 0 = 宿主 = 手算期望；IR 路径 = 宿主。
     形态：算术 / 比较 / 负数（有符号型）/ 负 raw 的无符号整字（比较、除法、强转——符号性分叉就在这里）/
     声明 / 全局 / 调用（实参、返回）/ 成员 / 下标元素 / ++-- / 复合赋值（语句与值位置）/ 自赋值 /
     三目（int 条件）/ 循环与 if / 显式强转。
     条件位里的无符号比较不在这里：那是 S2 的片（hir_cond_tree_ok 的拒绝仍在），S2 的锁另加。
  B  准入钉：每个格的被测函数（含调用形态的两个助手）HIRFN = 1。

目标模型格不设：unsigned short 在宿主上提升为 int、unsigned 在宿主上是 32 位，负 raw / 回绕的形态
只对「宿主与目标表示一致」的类型设格——比较与除法的真假不依赖位宽的 unsigned / unsigned long /
unsigned long long，强转回 long 只对 64 位的 unsigned long / unsigned long long。宿主仲裁不了的格子
不下结论。唯一的例外是枚举的负值两格（neg / cast）：clang 把枚举的底层类型取成 unsigned int，
宿主列不判，只判模式 0 = 手算期望与 IR = 模式 0（HOST_BLIND）。

--red（S1 落地后才有意义）：① 退回字标量口径 → B 段必红；② ++/-- 左值名单退回 → B 段必红；
③ 值位置复合赋值左值名单退回 → B 段必红；④ 值位置的除法 / 比较丢无符号性 → A 段必红。
写除法格时踩过的坑：无符号操作数的除法若按有符号做，商是负的小数（如 -3），回到 unsigned 还是巨数，
「a / b > 1000」这类比较照样为真、抓不住——所以判无符号除法用「(long)(a / b) < 0」（商转回有符号后必负）
与「a % b < b」（有符号余数回到 unsigned 后必是巨数）；首版 --red 6/1 就是漏在这里。
用法：python3 tests/hir_word_scalar.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, one_line, red_with_mutations, rel, run_suite, stats, vm_exit)

A, B = 20, 6
# (名, C 类型名, 组)：S 有符号；U 无符号整字且比较 / 除法的真假与宿主一致（unsigned / unsigned long /
# unsigned long long）；L 64 位无符号（强转回 long 与宿主一致）；E 枚举；N 其余无符号（unsigned short：宿主上
# 提升为 int，只出不涉及负 raw / 回绕的格）。两个对照：int（放宽前就在 IR 路径上）与枚举——本编译器把枚举
# 的类型取成 int（parse_type_specifier 的「enum 类型 = int」），枚举格放宽前也已在 IR 路径上，不是被放宽的对象；
# 留着它是为了让矩阵覆盖「枚举负值」这一目标模型形态（宿主上枚举是 unsigned int，见 HOST_BLIND）。
TYPES = [
    ("short", "short", "S"), ("long", "long", "S"), ("llong", "long long", "S"), ("enum", "E", "E"),
    ("uint", "unsigned", "U"), ("ulong", "unsigned long", "UL"), ("ullong", "unsigned long long", "UL"),
    ("ushort", "unsigned short", "N"),
    ("int", "int", "S"),
]
# 宿主列不判的格：clang 把没有负枚举量的枚举类型的底层类型取成 unsigned int（实测 sizeof 4、(E)-20 = 4294967276），
# 宿主仲裁不了枚举的负值——这两格只判「模式 0 = 手算期望（目标模型）」与「IR = 模式 0」。
HOST_BLIND = {("enum", "neg"), ("enum", "cast")}
# (名, 适用组（空 = 全部）, 头部额外声明, 被测函数（逗号分隔）, 函数体, 手算期望退出码)
SHAPES = [
    ("arith", "", "", "f", "{T} a = {A}, b = {B}; return (int)((a + b) * 3 + (a - b) + (a / b) * 7 + (a % b));", 115),
    ("cmp", "", "", "f", "{T} a = {A}, b = {B};\n    return (a < b) + (a <= b) * 2 + (a > b) * 4 + (a >= b) * 8"
                        " + (a == b) * 16 + (a != b) * 32 + ((a + 0) == a) * 64;", 108),
    ("neg", "SE", "", "f", "{T} a = -20, b = 6; return (int)(a / b + a % b + 100) + (a < b) * 50;", 145),
    ("negu", "U", "", "f", "{T} a = ({T})-20, b = 6;\n    return (a > b) + (a < b) * 2 + (a / b < ({T})1000) * 4"
                           " + (b - a < b) * 8 + (a > ({T})-21) * 16 + (({T})-1 > ({T})1) * 32"
                           " + ((long)(a / b) < 0) * 64 + (a % b < b) * 128;", 177),
    ("decl", "", "", "f", "{T} x = {A}; {T} y; {T} z = x + {B}; y = z * 2; return (int)((x + y + z) % 250);", 98),
    ("glob", "", "", "f", "gsv = {A} + {B}; {T} l = gsv * 2; return (int)(l % 250 + (gsv > {B}));", 53),
    ("call", "", "static {T} wid({T} v) {{ return v; }}\nstatic {T} wadd({T} a, {T} b) {{ return a + b; }}",
     "f,wid,wadd", "{T} r = wadd(wid({A}), wid({B})); return (int)r + 3;", 29),
    ("member", "", "struct WS {{ {T} a; {T} b; }};", "f",
     "struct WS s; struct WS *p = &s; s.a = {A}; s.b = {B}; p->a = p->a + p->b;\n    return (int)(s.a * 2 + s.b) % 250;", 58),
    ("index", "", "", "f", "{T} arr[4]; int i;\n    for (i = 0; i < 4; i++) arr[i] = ({T})(i + {A});\n    return (int)(arr[1] + arr[3]) % 250;", 44),
    ("incdec", "", "", "f", "{T} a = {A}; a++; ++a; a--; return (int)a + {B};", 27),
    ("compound", "", "", "f", "{T} a = {A}; a += {B}; a -= 2; a *= 3; a /= 4; a %= 10; return (int)a + 100;", 108),
    ("compoundval", "", "", "f", "{T} a = {A}; int r = (a += {B}); return r + (int)a;", 52),
    ("selfupd", "", "", "f", "{T} a = {A}, b = {B}; a = a + b; a = a * 2; a = a - b; return (int)a % 250;", 46),
    ("ternary", "", "", "f", "{T} a = {A}, b = {B}; int c = 1; return (int)(c ? a : b) + 1;", 21),
    ("condint", "", "", "f", "{T} a = {A}; int i; int r = 0;\n    for (i = 0; i < 3; i++) {{ a += {B}; }}\n    if (i == 3) r = 1;\n    return (int)(a % 200) + r;", 39),
    ("cast", "SLE", "", "f", "int i = -7; {T} a = ({T})i; long l = (long)a; unsigned u = (unsigned)({A} + 1);\n    return (a == ({T})i) + (l == -7) * 2 + (u == 21u) * 4 + ((int)u == 21) * 8;", 15),
    ("castu", "U", "", "f", "int i = -20; {T} a = ({T})i;\n    return (a > ({T})6) + ((long)(a / ({T})6) < 0) * 2 + (({T})(i / 6) < 0) * 4;", 1),
]
HEAD = "typedef enum {{ E0 = 2, E1 = 5 }} E;\nstatic {T} gsv;\n"

# 修复回退成变异体：锚必须恰一次（锚是 S1 落地后的文本）。
MUT_ADMIT = [
    dict(tag="退回 S1：hir_scalar_word 不再收 9-tryte 整型",
         subs=[("    if(hir_lint_t(t)) return 1;\n    switch(type_kind(t)){\n    case TY_INT: case TY_PTR:",
                "    switch(type_kind(t)){\n    case TY_INT: case TY_PTR:")]),
    dict(tag="++/-- 左值名单退回（局部不收 9-tryte 整型）",
         subs=[("||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt)) && !type_is_volatile(v->adt);",
                "||type_kind(v->adt)==TY_PTR) && !type_is_volatile(v->adt);")]),
    dict(tag="值位置复合赋值左值名单退回（局部不收 9-tryte 整型）",
         subs=[("||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt))&&!type_is_volatile(v->adt);",
                "||type_kind(v->adt)==TY_PTR)&&!type_is_volatile(v->adt);")]),
]
MUT_VALUE = [
    dict(tag="值位置的除法丢无符号性（DIVU 不选）",
         subs=[("                if(uns&&!strcmp(ins,\"DIV\")) ins=\"DIVU\";\n                else if(uns&&!strcmp(ins,\"REM\")) ins=\"REMU\";",
                "                if(0&&uns&&!strcmp(ins,\"DIV\")) ins=\"DIVU\";\n                else if(0&&uns&&!strcmp(ins,\"REM\")) ins=\"REMU\";")]),
    dict(tag="值位置的比较丢无符号性（恒按有符号比较）",
         subs=[("int uns=type_is_uint_t(n->a?n->a->ty:NULL)||type_is_uint_t(n->b?n->b->ty:NULL);",
                "int uns=0;")]),
]


def cases():
    for tname, T, grp in TYPES:
        for sname, want, head, fns, body, expect in SHAPES:
            if want and not (set(want) & set(grp)):
                continue
            yield tname, T, sname, head, fns, body, expect


def program(T, head, body):
    text = (HEAD + head + "int f(void)\n{{\n    " + body + "\n}}\nint main(void)\n{{\n    return f();\n}}\n")
    return text.format(T=T, A=A, B=B)


def judge(emit, name, ok, detail=""):
    emit(name, ok, detail, quiet=True)
    return bool(ok)


def cell(cc, d, case):
    """一格：编出宿主 / 模式 0 / IR 三个可执行文件并实跑 → (格名, A 段各判据的值, B 段判据的值)。不调 emit。"""
    tname, T, sname, head, fns, body, expect = case
    stem = os.path.join(d, "w_%s_%s" % (tname, sname))
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(program(T, head, body))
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
    return "%s/%s" % (tname, sname), host, exits, built, all(fn.get(n) == 1 for n in fns.split(",")), \
        " ".join("%s=%r" % (n, fn.get(n)) for n in fns.split(","))


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)                 # --red 的参照 / 变体运行目录由本函数建
    cells = {"n": 0, "A": [0, 0], "B": [0, 0]}       # 格数；各段 [PASS, FAIL]
    # 每格是三个子进程串行（宿主编译运行 + 两次 guest 编译 + 两次 VM）；格与格互不依赖，4 线程并行压住常态门禁的墙钟
    with ThreadPoolExecutor(max_workers=4) as pool:
        for (tag, host, exits, built, pinned, detail), (_, _, sname, _, _, _, expect) in \
                zip(pool.map(lambda c: cell(cc, d, c), cases()), cases()):
            blind = (tag.split("/")[0], sname) in HOST_BLIND
            oks = []
            if not blind:
                oks.append(judge(emit, "A %s 宿主 clang 编译并运行，退出码 = 手算期望 %d" % (tag, expect),
                                 host == expect, "宿主=%r 期望=%r" % (host, expect)))
            oks.append(judge(emit, "A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                             "模式 0=%r IR=%r" % (exits.get(0), exits.get(1))))
            if blind:
                oks.append(judge(emit, "A %s 模式 0 = 手算期望（目标模型；宿主列不判）" % tag, exits.get(0) == expect,
                                 "模式 0=%r 期望=%r" % (exits.get(0), expect)))
            else:
                oks.append(judge(emit, "A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                                 "模式 0=%r 宿主=%r" % (exits.get(0), host)))
            oks.append(judge(emit, "A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                             "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))))
            if not blind:
                oks.append(judge(emit, "A %s IR 路径 = 宿主" % tag, exits.get(1) == host,
                                 "IR=%r 宿主=%r" % (exits.get(1), host)))
            pinned = judge(emit, "B %s 被测函数确实走 IR 路径" % tag, pinned, "HIRFN " + detail)
            cells["n"] += 1
            cells["A"][0] += sum(oks)
            cells["A"][1] += len(oks) - sum(oks)
            cells["B"][0] += pinned
            cells["B"][1] += 1 - pinned
    print("  · %d 格（%d 种类型 × 形态）；A 段 %d PASS / %d FAIL，B 段（准入钉）%d PASS / %d FAIL" % (
        cells["n"], len(TYPES), cells["A"][0], cells["A"][1], cells["B"][0], cells["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "B", sub="red_admit")
    red_with_mutations(d, emit, run_all, MUT_VALUE, "A", sub="red_value")


if __name__ == "__main__":
    raise SystemExit(run_suite(
        "W2.2-S1 字标量口径三列锁", run_all, red))
