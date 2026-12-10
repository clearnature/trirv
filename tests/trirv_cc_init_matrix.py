#!/usr/bin/env python3
"""trirv_cc 匿名成员 / union 初始化形态矩阵（DEF-INIT-ANON-01/02 回归；ADR-52；形态矩阵常态化）。

四个小节，程序都交给 trirv_cc 编译、上 VM 运行，退出码 = 读数 + 128 的低 8 位；读数一律经 volatile 指针
（读 union 的非当前成员靠别名，最容易被宿主折叠掉）。

形态矩阵（440 个程序）：五个形态（A–E）× 初始化式 × 成员读数 × 全局 / 局部。期望值分三类：
  宿主对拍     期望 = clang 现跑（合并编译，见 _host_oracle）。
  目标编码别名 形态 C / E 的 union 两个成员宽度不同（int 与 char[4]）：往一个成员写、从另一个成员读，
               读数取决于目标的整数编码（TriRV：char 1 tryte 0..242，int 9 tryte、243 进制位；宿主 x86 小端字节），
               **宿主值不是这类读数的 oracle**。按目标编码算期望（STATE = 该初始化式下 union 的终态，含 U5′ 换成员作废）。
  双方都拒     初始化式本身不合法（宿主也拒）：trirv_cc 必须拒绝，接受即 FAIL。
边界形态：接受的写法落在容量 / 续接 / 深度的边界上，期望 = clang 现跑。
错误形态：宿主与 trirv_cc 都必须拒绝（宿主接受 = 夹具错了，同样报 FAIL）。
能力上限：宿主接受、trirv_cc 硬报错的写法——只要求「报错，不许静默算错」，单列不计入对拍。

用法：python3 tests/trirv_cc_init_matrix.py
      TRV_CC_BIN=<二进制> 指定别的编译器（红自证、按提交二分）。
"""
import os
import subprocess
import sys

import _bootstrap
from _host_oracle import Case, host_status

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

SHAPES = {
    'A': ("struct A { int t; union { int u; int v; }; struct { int a; int b; }; }",
          ['t', 'u', 'v', 'a', 'b']),
    'B': ("struct B { int t; union { struct { int lo; int hi; }; long l; }; }",
          ['t', 'lo', 'hi', 'l']),
    'C': ("struct C { int t; struct { int p; union { int x; char c[4]; }; }; int z; }",
          ['t', 'p', 'x', 'c[0]', 'c[1]', 'c[2]', 'c[3]', 'z']),
    'D': ("union D { struct { int lo; int hi; }; long l; }",
          ['lo', 'hi', 'l']),
    'E': ("struct E { int t; union { char c[4]; int v; }; }",
          ['t', 'c[0]', 'c[1]', 'c[2]', 'c[3]', 'v']),
}
INITS = {
    'A': ['{ 1, 2, 3, 4, 5 }',
          '{ .t = 1, .u = 5, .a = 6, .b = 7 }',
          '{ .b = 2, .v = 3 }',
          '{ .a = 4 }',
          '{ .b = 9 }',
          '{ .v = 3 }',
          '{ .t = 1, { 2 }, { 3, 4 } }',
          '{ .t = 1, .a = 6, 7 }',
          '{ .t = 1, .u = 5, 6 }',
          '{ .t = 1, 2, 3, 4 }',
          '{ .t = 1, { .b = 4 } }',          # 不合法：花括号列表对着匿名 union，.b 不是它的成员（宿主也拒）
          '{ { 1 }, { 2 }, { 3, 4 } }'],
    'B': ['{ 1, { 2, 3 } }',
          '{ 1, 2, 3 }',
          '{ .t = 1, .l = 2 }',
          '{ .t = 1, .lo = 2, .hi = 3 }',
          '{ .hi = 3 }',
          '{ .l = 4 }',
          '{ .t = 1, .lo = 2, 3 }',
          '{ .t = 1, .hi = 3, 4 }',
          '{ .t = 1, 2, 3, 4 }',
          '{ .t = 1, { .hi = 3 } }',
          '{ 1, { .l = 5 } }',
          '{ 1, { 2 } }'],
    'C': ['{ 1, { 2, { 3 } }, 4 }',
          '{ 1, { 2, { 3 } }, 4, 5 }',
          '{ .t = 1, .p = 2, .x = 3, .z = 4 }',
          '{ .z = 4, .c[1] = 5 }',
          '{ .c[0] = 6, .c[3] = 7 }',
          '{ .x = 2, .c[1] = 3 }',
          '{ .p = 2, .z = 5 }',
          '{ .t = 1, .p = 2, 3, 4 }'],
    'D': ['{ { 1, 2 } }',
          '{ 1, 2 }',
          '{ .lo = 1, .hi = 2 }',
          '{ .l = 3 }',
          '{ .hi = 4 }',
          '{ .lo = 1, 5 }'],
    'E': ['{ 1, { 4, 5 } }',
          '{ .t = 1, .v = 2 }',
          '{ .t = 1, .c[0] = 3, .c[2] = 4 }',
          '{ .v = 2, .c[1] = 3 }',
          '{ .c[1] = 3, .v = 4 }'],
}

# 形态 C / E 里那个 union 的两个成员：int 成员名、char 数组成员名
UNION = {'C': ('x', 'c'), 'E': ('v', 'c')}
# 每个初始化式下该 union 的终态（按宿主语义，含 U5′：设计器换成员时前一个成员的初始化作废）；None = 没被写，全 0
STATE = {
    ('C', '{ 1, { 2, { 3 } }, 4 }'): ('int', 3),
    ('C', '{ 1, { 2, { 3 } }, 4, 5 }'): ('int', 3),
    ('C', '{ .t = 1, .p = 2, .x = 3, .z = 4 }'): ('int', 3),
    ('C', '{ .z = 4, .c[1] = 5 }'): ('char', [0, 5, 0, 0]),
    ('C', '{ .c[0] = 6, .c[3] = 7 }'): ('char', [6, 0, 0, 7]),
    ('C', '{ .x = 2, .c[1] = 3 }'): ('char', [0, 3, 0, 0]),
    ('C', '{ .p = 2, .z = 5 }'): None,
    ('C', '{ .t = 1, .p = 2, 3, 4 }'): ('int', 3),          # .p 之后的位置项 3 续接到 union（首成员 x）
    ('E', '{ 1, { 4, 5 } }'): ('char', [4, 5, 0, 0]),
    ('E', '{ .t = 1, .v = 2 }'): ('int', 2),
    ('E', '{ .t = 1, .c[0] = 3, .c[2] = 4 }'): ('char', [3, 0, 4, 0]),
    ('E', '{ .v = 2, .c[1] = 3 }'): ('char', [0, 3, 0, 0]),
    ('E', '{ .c[1] = 3, .v = 4 }'): ('int', 4),
}

# ---- 边界形态：(标题, 类型前置, 对象类型, 数组长度或 None, 初始化式, 读数表达式)；期望 = clang 现跑 ----
BOUND = [
    ("数组多余项不写", "", "int", 2, "{ 1, 2, 3 }", "q[0] * 10 + q[1]"),
    ("末元素设计器", "", "int", 3, "{ [2] = 9 }", "q[2] * 10 + q[0]"),
    ("设计器回到前面再向后", "", "int", 4, "{ [2] = 3, [0] = 1, 2 }", "q[0] * 1000 + q[1] * 100 + q[2] * 10 + q[3]"),
    ("多叶子槽填满后续接", "struct F { int a[2]; struct { int m; int n; } s; int z; };\n", "struct F", None,
     "{ 1, 2, 3, 4, 5 }", "q->a[1] * 1000 + q->s.m * 100 + q->s.n * 10 + q->z"),
    ("union 成员内部续接到末", "union V { char c[4]; int v; };\n", "union V", None,
     "{ .c[1] = 3, 4 }", "q->c[1] * 10 + q->c[2]"),
    ("union 耗尽后的多余项", "union U { int a; int b; };\n", "union U", None, "{ 1, 2 }", "q->a"),
]

# ---- 错误形态：(标题, 完整程序)；宿主与 trirv_cc 都必须拒绝 ----
ERR = [
    ("数组设计器越界", "int a[3] = { [3] = 1 };\nint main(void){ volatile int *q = a; return q[0] + 128; }\n"),
    ("标量初始化式里的成员设计器", "int x = { .a = 1 };\nint main(void){ volatile int *q = &x; return *q + 128; }\n"),
    ("不存在的成员", "struct S { int p; int q; } s = { .r = 1 };\n"
                     "int main(void){ volatile struct S *q = &s; return q->p + 128; }\n"),
    ("非数组上用数组设计器", "struct S { int p; int q; } s = { [0] = 1 };\n"
                            "int main(void){ volatile struct S *q = &s; return q->p + 128; }\n"),
    ("数组设计器不是常量", "int main(void){ int n = 1; int a[2] = { [n] = 1 }; volatile int *q = a; return q[0] + 128; }\n"),
]


def chain(n):
    """n 层嵌套结构体（L0 存值，L1..L(n-1) 各含一个成员 a）+ 一条 n 步的设计器链 `.a…a.v`。"""
    prelude = "struct L0 { int v; };\n" + "".join("struct L%d { struct L%d a; };\n" % (i, i - 1) for i in range(1, n))
    # 读数表达式的末尾是 `.v` 不是 `->v`：q->a 之后 (n - 2) 个 .a 已经落到 L0（不是指针）。
    # 2026-12-10 更正：此前写成 ->v，clang 与 trirv_cc 都拒绝这个程序，「链到上限」两项被 None == None 记成 PASS（空过）。
    return prelude, "struct L%d" % (n - 1), "{ " + ".a" * (n - 1) + ".v = 7 }", "q->a" + ".a" * (n - 2) + ".v"


CHAIN_MAX = 32                               # 设计器链步数上限（trirv_cc: designator chain too deep (>32)）
PATH_MAX = 41                                # 一条设计器路径经过的层数上限（续接帧栈 INIT_FR_MAX 40 + 1）；
                                            # `.v` 穿过 k 层匿名 struct 是 k + 1 层 → 匿名嵌套最多 40 层


def anon(k):
    """k 层匿名 struct 嵌套，最内层 { int v; int w; }：`.v` 一步穿过 k 层匿名层，之后的 `2` 续接到 w。"""
    ty = "struct T { " + "struct { " * k + "int v; int w; " + "};" * k + " };\n"
    return ty, "struct T", "{ .v = 1, 2 }", "q->v * 10 + q->w"


def trytes_of(state):
    """union 所占 4 个 tryte 的内容（TriRV：char 1 tryte；int 的 243 进制位）。"""
    kind, v = state
    if kind == 'char':
        return list(v)
    out = []
    for _ in range(4):
        out.append(v % 243)
        v //= 243
    return out


def target_status(tag, init, m):
    """跨宽度别名读数在 TriRV 上的期望退出码（= 读数 + 128 的低 8 位）；不是别名读数或算不出返回 None。"""
    if tag not in UNION or (tag, init) not in STATE:
        return None
    st = STATE[(tag, init)]
    if st is None:
        return None                                     # 全 0：宿主与目标同值，按普通行对拍
    intm, chm = UNION[tag]
    rd = m.split('[')[0]
    trytes = trytes_of(st)
    if rd == chm:
        if st[0] == 'char':
            return None                                 # 读的就是被写的成员：普通行
        val = trytes[int(m.split('[')[1].rstrip(']'))]
    elif rd == intm:
        if st[0] == 'int':
            return None                                 # 普通行
        val = 0
        for i in range(3, -1, -1):
            val = val * 243 + trytes[i]
    else:
        return None
    return (val + 128) & 0xFF


def vm_program(prelude, gdecl, body, expr):
    """交给 trirv_cc 的完整程序：`return expr + 128;`，退出码 = 读数 + 128。"""
    if gdecl:
        return prelude + gdecl + "\nint main(void){ " + body + " return " + expr + " + 128; }\n"
    return prelude + "int main(void){ " + body + " return " + expr + " + 128; }\n"


class Item:
    """一个程序：kind = 宿主对拍 / 目标编码别名 / 双方都拒 / 能力上限；host = 宿主用例；want = 目标期望退出码。"""
    __slots__ = ("kind", "name", "src", "host", "want")

    def __init__(self, kind, name, src, host=None, want=None):
        self.kind, self.name, self.src, self.host, self.want = kind, name, src, host, want


def shape_items():
    out = []
    for tag in sorted(SHAPES):
        body, members = SHAPES[tag]
        decl = body.split(' {')[0]                    # 'struct A' / 'union D'
        prelude = body + ';\n\n'            # 与建矩阵时的程序逐字节相同：类型定义后空一行
        for init in INITS[tag]:
            for m in members:
                for g in (True, False):
                    gname = 'obj%d' % len(out)
                    exp = "q->" + m
                    if g:
                        vgd = "%s obj = %s;" % (decl, init)
                        vbd = "volatile %s *q = &obj;" % decl
                        hgd = "%s %s = %s;" % (decl, gname, init)
                        hbd = "volatile %s *q = &%s;" % (decl, gname)
                    else:
                        vgd = hgd = ""
                        vbd = hbd = "%s obj = %s; volatile %s *q = &obj;" % (decl, init, decl)
                    texp = target_status(tag, init, m)
                    kind = "目标编码别名" if texp is not None else "宿主对拍"
                    out.append(Item(kind, "%s %s 读 %s（%s）" % (tag, init, m, "全局" if g else "局部"),
                                    vm_program(prelude, vgd, vbd, exp), Case(prelude, hgd, hbd, exp), texp))
    return out


def bound_items():
    out = []
    prelude, ty, init, expr = chain(CHAIN_MAX)
    prelude2, ty2, init2, expr2 = anon(PATH_MAX - 1)
    specs = list(BOUND) + [("设计器链到上限（%d 步）" % CHAIN_MAX, prelude, ty, None, init, expr),
                           ("匿名 struct 嵌套到上限（%d 层）" % (PATH_MAX - 1), prelude2, ty2, None, init2, expr2)]
    for title, prelude, ty, n, init, expr in specs:
        dim = "[%d]" % n if n else ""
        for g in (True, False):
            gname = "x%d" % len(out)
            if g:
                vgd = "%s g%s = %s;" % (ty, dim, init)
                hgd = "%s %s%s = %s;" % (ty, gname, dim, init)
                vbd = "volatile %s *q = %sg;" % (ty, "" if n else "&")
                hbd = "volatile %s *q = %s%s;" % (ty, "" if n else "&", gname)
            else:
                vgd = hgd = ""
                vbd = hbd = "%s o%s = %s; volatile %s *q = %so;" % (ty, dim, init, ty, "" if n else "&")
            out.append(Item("边界形态", "%s（%s）" % (title, "全局" if g else "局部"),
                            vm_program(prelude, vgd, vbd, expr), Case(prelude, hgd, hbd, expr)))
    return out


# 能力上限（硬报错，不许静默算错）：(标题, 完整程序, 宿主退出码)。SLOT_MAX 见 init_desugar_h 的上限检查
SLOT_MAX = 65536
LIMIT = [
    ("设计器展开超过 %d 槽" % SLOT_MAX,
     "int a[%d] = { [%d] = 1 };\nint main(void){ volatile int *q = a; return q[%d] * 10 + q[0] + 128; }\n"
     % (SLOT_MAX + 6464, SLOT_MAX + 6463, SLOT_MAX + 6463), 138),
]


def limit_items():
    """能力上限：宿主接受、trirv_cc 硬报错（设计器链步数、设计器展开的槽数）。"""
    prelude, ty, init, _ = chain(CHAIN_MAX + 1)
    out = [Item("能力上限", "设计器链 %d 步（上限 %d）" % (CHAIN_MAX + 1, CHAIN_MAX),
                vm_program(prelude, "%s g = %s;" % (ty, init), "volatile %s *q = &g;" % ty, "q->a.v"))]
    prelude, ty, init, expr = anon(PATH_MAX + 1)
    out.append(Item("能力上限", "匿名 struct 嵌套 %d 层（上限 %d）——曾静默丢续接帧、编出 w = 0" % (PATH_MAX, PATH_MAX - 1),
                    vm_program(prelude, "%s g = %s;" % (ty, init), "volatile %s *q = &g;" % ty, expr)))
    for title, src, _ in LIMIT:
        out.append(Item("能力上限", title, src))
    return out


def build():
    """默认取当前源码的规范构建；TRV_CC_BIN 可指定别的二进制（红自证、按提交二分时用）。"""
    from _build_cache import build_host_cc
    return os.environ.get("TRV_CC_BIN") or build_host_cc()


def vm_run(binp, src, name, env):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    if os.path.exists(tf):
        os.remove(tf)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, errors="replace", timeout=300, env=env)
    if c.returncode:
        return None, "编译被拒 rc=%d: %s" % (c.returncode, (c.stderr or "").strip()[-100:])
    v = subprocess.run([VM, tf], capture_output=True, text=True, errors="replace", timeout=300)
    e = v.stderr or ""
    if "exit=" not in e:
        return None, "VM 异常: " + e.strip()[-80:]
    return int(e.split("exit=")[-1].split()[0]) & 0xFF, ""


def syntax_ok(src, cf):
    with open(cf, "w", encoding="utf-8") as f:
        f.write(src)
    # 不喂 -w：clang 把「数组设计器用在非数组上」「下标不是常量表达式」列为默认按错误报，-w 会把它们吞掉
    return subprocess.run(["clang", "-std=c11", "-O0", "-fsyntax-only", cf],
                          capture_output=True, timeout=120).returncode == 0


def main():
    from concurrent.futures import ThreadPoolExecutor
    binp = build()
    env = dict(os.environ)
    env["TRV_CC_STRICT"] = env.get("TRV_CC_STRICT", "1")
    hd = _bootstrap.run_dir()
    items = shape_items() + bound_items()
    status = host_status([it.host for it in items], hd, _bootstrap.inner_jobs(4), base=128)
    # 形态矩阵里宿主拒的 = 不合法的初始化式（双方都拒）；oracle 给的是退出码，读数 = 退出码 − 128
    for it, st in zip(items, status):
        if st is None and it.kind == "宿主对拍":
            it.kind = "双方都拒"
        elif st is not None and it.want is None:     # 目标编码别名行的期望已经定了，不拿宿主值覆盖
            it.want = st
    items += limit_items()
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        got = list(ex.map(lambda iv: vm_run(binp, iv[1].src, "mx%d" % iv[0], env), enumerate(items)))
    ok = {k: 0 for k in ("宿主对拍", "目标编码别名", "边界形态", "双方都拒", "能力上限", "错误形态")}
    bad = 0
    for it, (g, why) in zip(items, got):
        if it.kind == "边界形态" and it.want is None:
            # 边界形态必须被双方接受。宿主拒了 = 夹具本身不合法；两边都拒时 g 与 want 都是 None，
            # 落到下面会是 None == None 的空过——在这里拦下（2026-12-10：32 步设计器链两项曾这样空过）。
            bad += 1
            print("  FAIL [边界形态｜%s] 夹具错误：宿主拒绝了这个边界形态，两边都拒不算过（VM 侧 %s）"
                  % (it.name, why if why else g))
            continue
        if it.kind in ("双方都拒", "能力上限"):
            if g is None:
                ok[it.kind] += 1
            else:
                bad += 1
                print("  FAIL [%s｜%s] trirv_cc 接受了（退出码 %s），应拒绝" % (it.kind, it.name, g))
            continue
        if g == it.want:
            ok[it.kind] += 1
        else:
            bad += 1
            print("  FAIL [%s｜%s] 期望 %s / VM %s" % (it.kind, it.name, it.want, why if why else str(g)))
    for title, src in ERR:
        if syntax_ok(src, os.path.join(hd, "err_%s.c" % abs(hash(title)))):      # 宿主不拒 = 夹具本身错了
            bad += 1
            print("  FAIL [错误形态｜%s] 夹具错误：宿主接受" % title)
            continue
        g, _ = vm_run(binp, src, "me%d" % abs(hash(title)), env)
        if g is None:
            ok["错误形态"] += 1
        else:
            bad += 1
            print("  FAIL [错误形态｜%s] trirv_cc 接受了非法程序（退出码 %s），应拒绝" % (title, g))
    total = sum(ok.values())
    print("trirv_cc 初始化形态矩阵：%d PASS / %d FAIL（形态矩阵 %d 项 = 宿主对拍 %d + 目标编码别名 %d + 双方都拒 %d；"
          "边界 %d；错误形态 %d；能力上限 %d）"
          % (total, bad, ok["宿主对拍"] + ok["目标编码别名"] + ok["双方都拒"], ok["宿主对拍"], ok["目标编码别名"],
             ok["双方都拒"], ok["边界形态"], ok["错误形态"], ok["能力上限"]))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
