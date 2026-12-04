#!/usr/bin/env python3
"""0.1.20 块作用域契约（20a）。

宿主 gcc 构建 trirv_cc，再用它编译 C 夹具并交给 VM 执行——测的是
**生成代码的作用域语义**，不是宿主二进制的行为。

覆盖：
  - 同名异型遮蔽（char / const char*）——0.1.20 自举挂死的直接根因
  - 同名同型遮蔽（内层赋值不得污染外层）
  - 兄弟块同名、for-init 作用域、形参遮蔽、switch 体作用域
  - 同块重声明 = C 非法，必须拒绝
  - 离开块后引用 = 未声明，必须拒绝
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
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
        return False, f"compile rc={c.returncode}: {c.stderr.strip()[:80]}"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=180)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:80]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return (got == want_exit), f"exit={got} want={want_exit}"


CASES = [
    ("q_shadow", """
int main(void){
    const char *p = "abc";
    { char q = *p; if(q != 'a') return 1; }
    { const char *q = p; while(*q) q++; if(q - p != 3) return 2; }
    return 0;
}
""", 0, False),
    ("same_type_outer", """
int main(void){
    int x = 7;
    { int x = 9; if(x != 9) return 1; }
    if(x != 7) return 2;
    return 0;
}
""", 0, False),
    ("sibling_blocks", """
int main(void){
    { int a = 1; if(a != 1) return 1; }
    { char a = 'A'; if(a != 'A') return 2; }
    { const char *a = "zz"; if(a[1] != 'z') return 3; }
    return 0;
}
""", 0, False),
    ("for_scope", """
int main(void){
    int i = 7;
    for(int i = 0; i < 1; i++){ int i = 5; if(i != 5) return 1; }
    if(i != 7) return 2;
    return 0;
}
""", 0, False),
    ("param_shadow", """
int f(int x){ { int x = 4; if(x != 4) return 1; } return x; }
int main(void){ if(f(3) != 3) return 1; return 0; }
""", 0, False),
    ("switch_scope", """
int f(int k){
    int y = 1;
    switch(k){
    case 0: { int y = 2; if(y != 2) return 3; break; }
    default: break;
    }
    return y;
}
int main(void){ if(f(0) != 1) return 1; return 0; }
""", 0, False),
    ("nested_shadow", """
int main(void){
    int v = 1;
    { int v = 2; { int v = 3; if(v != 3) return 1; } if(v != 2) return 2; }
    if(v != 1) return 3;
    return 0;
}
""", 0, False),
    ("redecl_same_scope", """
int main(void){ int x = 1; char x = 2; return x; }
""", 0, True),
    ("redecl_same_type", """
int main(void){ int x = 1; int x = 2; return x; }
""", 0, True),
    ("use_after_block", """
int main(void){ { int x = 1; } return x; }
""", 0, True),
    # 2026-12-04 根修：外层块里**晚于**内层块声明的同名变量不得抢走内层块的
    # 引用。旧 findloc_at 只按"后声明者优先"：内层指针变量的 -> 报 unknown
    # member；换成指针元素类型不同的版本则静默按外层类型缩放下标（合法 C）。
    ("later_outer_member", """
struct S { int sym; long v; };
int f(int k){
    int r = 0;
    switch(k){
    case 1: { struct S l; l.sym = 1; l.v = 2;
              if(l.sym){ struct S *a = &l; r = a->sym; } } break;
    }
    long a = 7;
    return r + (int)a;
}
int main(void){ if(f(1) != 8) return 1; return 0; }
""", 0, False),
    ("later_outer_types", """
int g[4] = {11,22,33,44};
int f(void){ int r = 0; { int *p = g; r = p[1]; } char *p = 0; return r + (p == 0); }
int main(void){ if(f() != 23) return 1; return 0; }
""", 0, False),
    ("later_outer_value", """
int f(int k){
    int r = 0;
    if(k){ int l = 1; if(l){ int a = 5; r = a; } }
    long a = 7;
    return r * 10 + (int)a;
}
int main(void){ if(f(1) != 57) return 1; return 0; }
""", 0, False),
    ("later_outer_deep", """
int f(int k){ int r = 0; { { int x = 5; r = x; } } int x = 7; return r * 10 + x; }
int main(void){ if(f(1) != 57) return 1; return 0; }
""", 0, False),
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
    print(f"块作用域契约：{ok} PASS / {len(CASES)-ok} FAIL")
    return 0 if ok == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
