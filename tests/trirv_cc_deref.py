#!/usr/bin/env python3
"""0.1.34 结构体解引用值语义契约（trirv_cc 根修）。

背景：`eval(N_DEREF)` 曾对 struct/数组也执行 load_mem，把 `*p` 的
“值=首地址”读成首字段；`struct S b=*p;` 整块拷贝于是从首字段值当地址
源，丢高偏移字段（RAII 同名用例 test60 挖出）。

宿主 gcc 构建 trirv_cc，再编夹具交 VM 执行。覆盖：
  - 大栈帧（pad 2000）下 struct 解引用整块拷贝高偏移字段
  - 简单函数参数 struct 解引用拷贝
  - （指针到数组的 (*p)[i] 语法不在 trirv_cc 声明子集，不做用例）
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    out = os.path.join(_bootstrap.run_dir(), "trirv_cc_deref")
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-o", out, SRC],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        print(f"trirv_cc 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def compile_run(binp, name, src, want):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=60)
    if c.returncode != 0:
        return False, f"compile rc={c.returncode}: {c.stderr.strip()[:100]}"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=60)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:100]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return got == want, f"exit={got} want={want}"


CASES = [
    ("struct_deref_bigframe", """
struct L { void *p0; void *p1; int p2; int p3; int p4; int p5;
           int p6; int p7; void *p8; void *p9; void *p10; void *p11; };
static int fn(struct L *c) {
    char pad[2000];
    struct L b = *c;
    pad[0] = 1;
    return (int)(long)b.p10;
}
int main(void) {
    struct L a;
    a.p0=(void*)1; a.p1=(void*)2; a.p2=3; a.p3=4; a.p4=5; a.p5=6;
    a.p6=7; a.p7=8; a.p8=(void*)9; a.p9=(void*)10; a.p10=(void*)11; a.p11=(void*)12;
    return fn(&a);              /* 11 */
}
""", 11),
    ("struct_deref_copy", """
struct P { int x; int y; int z; };
int take(struct P *p) { struct P q = *p; return q.x*100 + q.y*10 + q.z; }
int main(void) { struct P p; p.x=1; p.y=2; p.z=3; return take(&p); }
""", 123),
]


def main():
    binp = build()
    passed = 0
    for name, src, want in CASES:
        ok, note = compile_run(binp, name, src, want)
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}: {note}")
        passed += 1 if ok else 0
    print(f"trirv_cc deref 契约：{passed}/{len(CASES)}")
    return 0 if passed == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
