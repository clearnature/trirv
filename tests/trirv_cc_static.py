#!/usr/bin/env python3
"""0.1.20 函数内 static 契约（20b）。

宿主 gcc 构建 trirv_cc，再用它编译夹具并交给 VM 执行。
语义要求（C 标准）：
  - 对象唯一、跨调用/递归共享；
  - 零初始化或常量初值在 main 前完成；
  - 声明在块内，名字可见性仍受块作用域约束；
  - 同块/兄弟块同名 static 各自独立对象。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    out = os.path.join(_bootstrap.run_dir(), "trirv_cc_static")
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-o", out, SRC],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        print(f"trirv_cc 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def compile_run(binp, name, src, want_exit):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=60)
    if c.returncode != 0:
        return False, f"compile rc={c.returncode}: {c.stderr.strip()[:80]}"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=60)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:80]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return (got == want_exit), f"exit={got} want={want_exit}"


CASES = [
    ("counter", """
int counter(void){ static int n = 0; n = n + 1; return n; }
int main(void){
    if(counter() != 1) return 1;
    if(counter() != 2) return 2;
    return 0;
}
""", 0),
    ("zero_init", """
int peek(void){ static int z; return z; }
int bump(void){ static int z; z = z + 1; return z; }
int main(void){
    if(peek() != 0) return 1;
    if(bump() != 1) return 2;
    if(bump() != 2) return 3;
    return 0;
}
""", 0),
    ("string_ptr", """
const char *msg(void){ static const char *s = "ok"; return s; }
int main(void){ if(msg()[0] != 'o' || msg()[1] != 'k') return 1; return 0; }
""", 0),
    ("array_const", """
int at(int i){ static const int a[3] = {4,5,6}; return a[i]; }
int main(void){ if(at(0) != 4) return 1; if(at(2) != 6) return 2; return 0; }
""", 0),
    ("recursion_shared", """
int f(int d){ static int hits = 0; hits = hits + 1; if(d > 0) f(d - 1); return hits; }
int main(void){ if(f(2) != 3) return 1; return 0; }
""", 0),
    ("sibling_blocks", """
int f(int call){
    { static int x = 1; x = x + 1; if(x != call + 2) return 1; }
    { static int x = 10; x = x + 1; if(x != call + 11) return 2; }
    return 0;
}
int main(void){ if(f(0) != 0) return 1; if(f(1) != 0) return 2; return 0; }
""", 0),
    ("char_buffer_persist", """
int f(void){
    static char b[4];
    b[0] = b[0] + 1;
    return b[0];
}
int main(void){ if(f() != 1) return 1; if(f() != 2) return 2; return 0; }
""", 0),
    ("loop_decl_once", """
int f(void){
    int sum = 0;
    for(int i = 0; i < 3; i++){
        static int n = 7;
        n = n + 1;
        sum = sum + n;
    }
    return sum;   /* 8+9+10 */
}
int main(void){ if(f() != 27) return 1; return 0; }
""", 0),
]


def main():
    binp = build()
    ok = 0
    for name, src, want in CASES:
        good, msg = compile_run(binp, name, src, want)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    print(f"局部 static 契约：{ok} PASS / {len(CASES)-ok} FAIL")
    return 0 if ok == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
