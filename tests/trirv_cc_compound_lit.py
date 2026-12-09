#!/usr/bin/env python3
"""trirv_cc 复合字面量初始化列表契约（DEF-CL-CTX-01 回归，2026-12-09）。

宿主 gcc 构建 trirv_cc，再用它编译 C 夹具并交给 VM 执行——测的是**生成代码的语义**。

缺陷：复合字面量 `(T){…}` 解析时只设置了类型串上下文（SYM.INIT_TY），没设语义上下文
（SYM.INIT_TY_ADT）。列表里的设计器脱糖与数组设计器判定拿到的语义类型是外层遗留的——语句 /
实参位置为空。
  - 基线：靠类型串查布局表兜着，带设计器的复合字面量能编；`(int[3]){ [2] = 7 }` 因数组判定
    只看语义类型而被拒（"array designator used on non-array type"）。
  - M3-3b B2-a 把聚合体查找改成只认 Type* 后，语句 / 实参位置的 `r = (struct Q){ .k = 3 };`
    报 "unknown field"（B2-a 回归，差分语料 / L3 / 8 套定向均未覆盖）。
修法：解析复合字面量的初始化列表期间，语义上下文同步成它的目标类型。

覆盖：设计器（成员 / 链式 / 数组下标）在声明初值、语句、实参三种位置；位置列表；
复合字面量的地址、数组形态、空首维、字符数组；未知成员仍拒。

标量复合字面量的收窄（DEF-CL-NARROW-01，2026-12-10）：`(T){v}` 的值 = v 转换到 T，与 `(T)v` 同一结果。
求值时 `eval_compound` 临时拼一个强转节点去走 `(T)v` 那条路，这个节点此前只带类型串、没带语义类型。
  - 既有缺口（C2-f 起）：强转的 _BitInt 分支按语义类型判，临时节点上取不到 → `(_BitInt(4)){9}` 得 9 不是 −7。
  - M3-3b B4-a 回归：char / _Bool / __tbool / __tint2 的收窄也从类型串改成按语义种类判，同一个取空 →
    `(char){300}` 得 300 不是 57。极简门禁（差分 44 例 + 宽口径 336 例 + 类型矩阵）都没有收窄型复合字面量，
    冷全量里 tests/corpus/c11_c23/27_compound_scalar.c 才照出来。
修法：临时节点带上复合字面量的目标语义类型。
不在内（既有缺口，另行处理）：常量折叠与静态初值里的强转收窄不齐（`enum { E = (char)300 }`、
`_Static_assert((char)300 == 57)`、`static int s = (_Bool)5;`）；文件作用域复合字面量初值
（DEF-GLOB-CL-01）。`int l = (__tbool){300};` 被拒是设计行为（不允许 __tint / __tbool 与 int 隐式混用），不是缺陷。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    from _build_cache import build_host_cc
    return build_host_cc()


def compile_run(binp, name, src, want_exit, want_reject=False):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=180)
    if want_reject:
        if c.returncode == 0:
            return False, "compile accepted (want reject)"
        return True, "rejected"
    if c.returncode != 0:
        return False, f"compile rc={c.returncode}: {c.stderr.strip()[:100]}"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=180)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:80]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return (got == want_exit), f"exit={got} want={want_exit}"


PQ = "struct P { int x; int y; };\nstruct Q { struct P p; int k; };\n"

CASES = [
    ("decl_init_member_designator", PQ + """
int main(void){ struct Q r = (struct Q){ .p = { 1, 2 }, .k = 3 }; return r.p.x + r.p.y + r.k; }
""", 6, False),
    ("decl_init_chained_designator", PQ + """
int main(void){ struct Q r = (struct Q){ .p.y = 2, .k = 3 }; return r.p.x + r.p.y + r.k; }
""", 5, False),
    ("stmt_assign_designator", PQ + """
int main(void){ struct Q r; r = (struct Q){ .p.y = 2, .k = 3 }; return r.p.x + r.p.y + r.k; }
""", 5, False),
    ("argument_designator", PQ + """
int f(struct Q q){ return q.p.x + q.p.y + q.k; }
int main(void){ return f((struct Q){ .p.y = 2, .k = 3 }); }
""", 5, False),
    ("two_literals_stmt", "struct Q { int k; };\n" + """
int main(void){ struct Q a, b; a = (struct Q){ .k = 1 }; b = (struct Q){ .k = 2 }; return a.k * 10 + b.k; }
""", 12, False),
    ("positional_stmt", PQ + """
int main(void){ struct Q r; r = (struct Q){ { 1, 2 }, 3 }; return r.p.x + r.p.y + r.k; }
""", 6, False),
    ("array_designator_stmt", """
int main(void){ int *a = (int[3]){ [2] = 7, [0] = 1 }; return a[0] + a[1] + a[2]; }
""", 8, False),
    ("anon_member_designator", "struct A { int t; union { int u; int v; }; };\n" + """
int main(void){ struct A r = (struct A){ .u = 4, .t = 5 }; return r.t + r.u; }
""", 9, False),
    ("array_of_struct_literal", "struct P { int x; int y; };\n" + """
int f(struct P *a){ return a[0].x + a[1].y; }
int main(void){ return f((struct P[2]){ { 1, 2 }, { 3, 4 } }); }
""", 5, False),
    ("literal_address", "struct P { int x; int y; };\n" + """
int main(void){ struct P *p = &(struct P){ 7, 8 }; return p->x + p->y; }
""", 15, False),
    ("empty_first_dim", """
int main(void){ int *a = (int[]){ 4, 5, 6 }; return a[0] + a[1] + a[2]; }
""", 15, False),
    ("char_array_literal", """
int main(void){ char *s = (char[4]){ "ab" }; return s[1]; }
""", 98, False),
    ("unknown_field_rejected", PQ + """
int main(void){ struct Q r; r = (struct Q){ .zz = 1 }; return r.k; }
""", 0, True),
    # ---- 标量复合字面量的收窄（DEF-CL-NARROW-01，2026-12-10）：值 = 初始化式转换到 T，与 (T) 强转同一结果 ----
    # 期望值与 45-trit 目标无关的写法优先（与同目标上的 (T) 强转比）；写死的常数都是 VM 实测的目标事实
    # （(char)300 == 57、(_BitInt(4))9 == -7、(_Bool)5 == 1），不是宿主值——宿主的 char 是 8 位。
    # __tbool / __tint2 / _BitInt 是 TriRV 专有或宿主编不过的类型，只能这样取期望。
    ("narrow_char_value", """
int main(void){ return (char){300} == 57 ? 31 : 1; }
""", 31, False),
    ("narrow_bool_value", """
int main(void){ return (_Bool){5} == 1 && (_Bool){0} == 0 ? 32 : 1; }
""", 32, False),
    ("narrow_tbool_vs_cast", """
int main(void){ return (__tbool){300} == (__tbool)300 ? 33 : 1; }
""", 33, False),
    ("narrow_tint2_vs_cast", """
int main(void){ return (__tint2){3486784401LL + 5} == (__tint2)(3486784401LL + 5) ? 34 : 1; }
""", 34, False),
    ("narrow_bitint_value", """
int main(void){ return (_BitInt(4)){9} == -7 ? 35 : 1; }
""", 35, False),
    ("narrow_store", """
int main(void){ int a[2]; a[0] = (char){300}; a[1] = 0; return a[0] == 57 ? 36 : 1; }
""", 36, False),
    ("narrow_nonconst_operand", """
int main(void){ int x = 300; return (char){x} == (char)x ? 37 : 1; }
""", 37, False),
    ("narrow_decl_init", """
int main(void){ int l = (_Bool){5}; return l == 1 ? 38 : 1; }
""", 38, False),
    ("narrow_literal_address", """
int main(void){ int *p = &(char){300}; return *p == 57 ? 39 : 1; }
""", 39, False),
    ("narrow_as_argument", """
static int f(char c){ return c; }
int main(void){ return f((char){300}) == 57 ? 40 : 1; }
""", 40, False),
]


def main():
    binp = build()
    ok = 0
    for name, src, want, reject in CASES:
        good, msg = compile_run(binp, name, src, want, reject)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    print(f"复合字面量初始化列表契约：{ok} PASS / {len(CASES)-ok} FAIL")
    return 0 if ok == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
