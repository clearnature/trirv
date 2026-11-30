#!/usr/bin/env python3
"""0.1.41 tri-tcc 死代码/补丁记账契约（CODE_OFF 不变量）。

根因（2026-12-01）：上游 greloca 有
  if (nocode_wanted && s == cur_text_section) return;
守卫；tri-gen 自建 tri_add_patch/tri_add_patch_idx 绕过了它。
`return 5; side();` 中 side 调用被 o() 抑制，但补丁仍以 ind-4 登记，
槽位正好是 return 跳转槽，链接器把 return 改写成 call side（exit 2）。

本套件直接锁后端，不依赖前端已消除死代码：
  - return 后死调用 / 死全局写 / 死全局取址；
  - goto 跨死代码到标签（CODE_ON 后活代码必须正常）；
  - 活调用回归。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

CASES = [
    ("dead_call", """
int g = 0;
void side(void) { g = g + 1; }
int f(void) { return 5; side(); }
int main(void) { return f() + g; }
""", 5),
    ("dead_global_write", """
int g = 0;
int h = 0;
void side(void) { h = 7; }
int f(void) { return 5; side(); }
int main(void) { return f() + g + h; }
""", 5),
    ("dead_global_addr", """
int h = 0;
int f(void) { int *p; return 5; p = &h; *p = 9; }
int main(void) { return f() + h; }
""", 5),
    ("dead_then_label", """
int g = 0;
void side(void) { g = g + 1; }
int f(void) { goto L; side(); L: return 5; }
int main(void) { return f() + g; }
""", 5),
    ("live_call", """
int g = 0;
void side(void) { g = g + 1; }
int f(void) { side(); return 4; }
int main(void) { return f() + g; }
""", 5),
]


def main():
    out = _bootstrap.project_tmp("tcc_deadcode")
    os.makedirs(out, exist_ok=True)
    passed = 0
    for name, src, want in CASES:
        cf = os.path.join(out, name + ".c")
        trv = os.path.join(out, name + ".trv")
        with open(cf, "w") as fp:
            fp.write(src)
        c = subprocess.run([TCC] + CFLAGS + [os.path.relpath(cf, ROOT),
                           "-o", os.path.relpath(trv, ROOT)],
                           capture_output=True, text=True, cwd=ROOT, timeout=120)
        if c.returncode != 0:
            print(f"  [FAIL] {name}: compile {(c.stdout + c.stderr).strip()[-120:]}")
            continue
        v = subprocess.run([VM, os.path.relpath(trv, ROOT)],
                           capture_output=True, text=True, cwd=ROOT, timeout=60)
        got = v.stderr.split("exit=")[-1].split()[0] if "exit=" in v.stderr else "?"
        ok = got == str(want)
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}: exit={got} want={want}")
        passed += 1 if ok else 0
    print(f"tri-tcc 死代码/补丁契约：{passed}/{len(CASES)}")
    return 0 if passed == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
