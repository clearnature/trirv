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
不在内（既有缺陷，另行处理）：结构体初始化里嵌复合字面量（DEF-INIT-CL-01）、文件作用域
复合字面量初值（静态初始化只收常量）。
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
