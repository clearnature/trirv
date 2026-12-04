#!/usr/bin/env python3
"""trirv_cc 预处理器套件（0.1.15）。
覆盖：对象宏/嵌套宏/函数宏/#ifdef/#ifndef/#if/#undef/#include（相对/-I/
头保护）/字符串内不展开；编译后 C VM 执行验证语义。"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    from _build_cache import build_host_cc
    return build_host_cc()


def run(binp, src, want, extra=None):
    tmp = binp + "_t"
    os.makedirs(tmp, exist_ok=True)
    cf = os.path.join(tmp, "m.c")
    tf = os.path.join(tmp, "m.trv")
    open(cf, "w").write(src)
    args = [binp, cf, tf] + (extra or [])
    r = subprocess.run(args, capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        return False, f"compile rc={r.returncode}: {r.stderr.strip()[:60]}"
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=180)
    if "exit=" not in v.stderr:
        return False, f"vm: {v.stderr.strip()[:60]}"
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return (got == want), f"exit={got} want={want}"


def main():
    binp = build()
    tmp = binp + "_t"
    os.makedirs(tmp, exist_ok=True)
    open(os.path.join(tmp, "inc.h"), "w").write("#define V 7\n")
    open(os.path.join(tmp, "guard.h"), "w").write(
        "#ifndef GUARD_H\n#define GUARD_H\n#define G 5\n#endif\n")
    os.makedirs(os.path.join(tmp, "sub"), exist_ok=True)
    open(os.path.join(tmp, "sub", "s.h"), "w").write("#define S 9\n")
    cases = [
        ("object_macro", "#define X 42\nint main(void){return X;}\n", 42, []),
        ("nested_macro", "#define A 3\n#define B (A+4)\nint main(void){return B;}\n", 7, []),
        ("func_macro", "#define SQ(x) ((x)*(x))\nint main(void){return SQ(3);}\n", 9, []),
        ("func_nested", "#define ADD(a,b) (a+b)\n#define M(a) ADD(a,1)\n"
                        "int main(void){return M(4);}\n", 5, []),
        ("ifdef_true", "#define A\n#ifdef A\nint main(void){return 1;}\n#else\n"
                       "int main(void){return 2;}\n#endif\n", 1, []),
        ("ifdef_false", "#ifdef A\nint main(void){return 1;}\n#else\n"
                        "int main(void){return 2;}\n#endif\n", 2, []),
        ("ifndef", "#ifndef A\n#define A\n#endif\nint main(void){return 3;}\n", 3, []),
        ("if_expr", "#define K 2\n#if defined(K) && K == 2\nint main(void){return 4;}\n"
                    "#else\nint main(void){return 5;}\n#endif\n", 4, []),
        ("undef", "#define A 8\n#undef A\n#define A 6\nint main(void){return A;}\n", 6, []),
        ("include_rel", '#include "inc.h"\nint main(void){return V;}\n', 7, []),
        ("include_guard", '#include "guard.h"\n#include "guard.h"\n'
                          'int main(void){return G;}\n', 5, []),
        ("include_I", '#include <s.h>\nint main(void){return S;}\n', 9,
         ["-I", os.path.join(tmp, "sub")]),
        ("string_safe", '#define X 1\nint main(void){ char *s = "X"; return X; }\n', 1, []),
    ]
    ok = 0
    for name, src, want, extra in cases:
        good, msg = run(binp, src, want, extra)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    # 缺失头文件硬报错（2026-12-04）：此前 #include <不存在.h> 被静默跳过，
    # 程序照常编译——拼写错误的头名要到链接期"undefined reference"才暴露，
    # 宏/类型缺失则直接静默错码。现在必须非零退出、报 file:line、不留产物。
    # 完整搜索顺序/行号契约见 tests/trirv_cc_include.py，这里只钉语义翻转。
    cf = os.path.join(tmp, "miss.c")
    tf = os.path.join(tmp, "miss.trv")
    open(cf, "w").write("#include <no_such_header.h>\nint main(void){return 0;}\n")
    if os.path.exists(tf):
        os.remove(tf)
    r = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=180)
    good = (r.returncode != 0 and "no_such_header.h" in r.stderr
            and "file not found" in r.stderr and not os.path.exists(tf))
    if good:
        ok += 1
    else:
        print(f"  FAIL [include_missing] rc={r.returncode} stderr={r.stderr.strip()[:80]}")
    print(f"trirv_cc 预处理契约：{ok} PASS / {len(cases)-ok+1} FAIL")
    sys.exit(0 if ok == len(cases) + 1 else 1)


if __name__ == "__main__":
    main()
