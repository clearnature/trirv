#!/usr/bin/env python3
"""trirv_cc 文件作用域「类型定义 + 声明符」契约（DEF-TOPDECL-01 回归，2026-12-09）。

宿主 gcc 构建 trirv_cc，再用它编译 C 夹具并交给 VM 执行——测的是**生成代码的语义**。

缺陷：parse_program 顶层循环里 enum 与 struct/union 两个特判分支，把以关键字开头的定义一律当成
纯类型声明吃掉，定义后带声明符的写法于是报 "expect ';'"：
    struct S { int a; } s;      union U { int a; } u;      enum E { A, B } e;      enum E e;
带 static 等前缀的同一写法（`static struct S { int a; } s = { 3 };`）走通用声明路径，一直正常。
回溯 6115c66 起各版均如此；diffid 语料、c-testsuite、127 构造清单都没有这个写法，全量门禁从未抓到。
修法：删除两个特判，统一走通用声明路径；纯类型声明由既有的「at(";") && LAST_TYPE_TAGGED」一支收尾。

覆盖：定义后带变量 / 多声明符 / 数组 / 指针 / static 初值；union；enum 三种写法；
以及不许被破坏的邻接形态——返回结构体的函数、typedef 定义体、独立定义与前向声明、重复定义仍拒。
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


CASES = [
    ("def_then_var_init", """
struct S { int a; int b; } s = { 3, 4 };
int main(void){ if(s.a != 3) return 1; if(s.b != 4) return 2; return 0; }
""", 0, False),
    ("def_then_var_plain", """
struct S { int a; } s;
int main(void){ s.a = 6; if(s.a != 6) return 1; return 0; }
""", 0, False),
    ("def_then_var_used_in_function", """
struct T { int a; } g;
int get(void){ return g.a; }
int main(void){ g.a = 7; if(get() != 7) return 1; return 0; }
""", 0, False),
    ("union_def_then_var", """
union U { int a; char c[4]; } u;
int main(void){ u.a = 5; if(u.a != 5) return 1; return 0; }
""", 0, False),
    ("def_then_multi_declarators", """
struct S { int a; } x, y, *p;
int main(void){ x.a = 1; y.a = 2; p = &y; if(x.a + p->a != 3) return 1; return 0; }
""", 0, False),
    ("def_then_array", """
struct S { int a; } arr[3];
int main(void){ int i = 0; while(i < 3){ arr[i].a = i * 2; i++; }
    if(arr[0].a + arr[1].a + arr[2].a != 6) return 1; return 0; }
""", 0, False),
    ("def_then_pointer", """
struct S { int a; } *p;
int main(void){ if(p != 0) return 1; return 0; }
""", 0, False),
    ("def_then_static_init", """
static struct S { int a; } s = { 9 };
int main(void){ if(s.a != 9) return 1; return 0; }
""", 0, False),
    ("enum_def_then_var", """
enum E { A, B, C } e;
int main(void){ e = C; if(e != 2) return 1; return 0; }
""", 0, False),
    ("enum_type_var", """
enum E { A, B };
enum E e;
int main(void){ e = B; if(e != 1) return 1; if(A != 0) return 2; return 0; }
""", 0, False),
    ("enum_anon_then_var", """
enum { A = 5, B } e = B;
int main(void){ if(e != 6) return 1; return 0; }
""", 0, False),
    ("func_returning_struct_after_def", """
struct P { int x; };
struct P mk(int v){ struct P r; r.x = v; return r; }
int main(void){ struct P q = mk(4); if(q.x != 4) return 1; return 0; }
""", 0, False),
    ("typedef_def_body", """
typedef struct { int a; } T;
T t = { 6 };
int main(void){ if(t.a != 6) return 1; return 0; }
""", 0, False),
    ("standalone_and_forward", """
struct A { int a; };
struct B;
int main(void){ struct A x; x.a = 1; return x.a == 1 ? 0 : 1; }
""", 0, False),
    ("redef_rejected", """
struct S { int a; } s;
struct S { int b; } t;
int main(void){ return 0; }
""", 0, True),
    ("unknown_member_rejected", """
struct S { int a; } s;
int main(void){ s.b = 1; return 0; }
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
    print(f"文件作用域定义带声明符契约：{ok} PASS / {len(CASES)-ok} FAIL")
    return 0 if ok == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
