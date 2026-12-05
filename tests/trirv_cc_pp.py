#!/usr/bin/env python3
"""trirv_cc 预处理器套件（0.1.15）。
覆盖：对象宏/嵌套宏/函数宏/#ifdef/#ifndef/#if/#undef/#include（相对/-I/
头保护）/字符串内不展开；编译后 C VM 执行验证语义。
2026-12-05：C99 变参宏（`...`/`__VA_ARGS__`、GNU `args...`、`, ## __VA_ARGS__`）
与"静默截断改诚实"（宏名/形参名超长、形参数 >16、宏体/宏表动态化）。
背景：形参表遇非标识符字符（`...` 即是）曾原地死循环——c-testsuite 00083/84/85/97
四例 >300s 不返回（语料门禁跑 tri-tcc，未覆盖本编译器）。"""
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
    try:
        r = subprocess.run(args, capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return False, "compile TIMEOUT>60s（死循环）"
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
        # ---- 2026-12-05 变参宏 ----
        ("va_args_basic",
         "#define CALL(FUN, ...) FUN(__VA_ARGS__)\n"
         "int one(int a){ if(a != 1) return 1; return 0; }\n"
         "int two(int a, int b){ if(a != 1 || b != 2) return 1; return 0; }\n"
         "int main(void){ if (CALL(one, 1)) return 5; if (CALL(two, 1, 2)) return 6; return 0; }\n",
         0, []),
        ("va_args_nested_parens",
         "#define FIRST(x, ...) x\n#define SECOND(x, y, ...) y\n"
         "int main(void){ return FIRST((1 + 2), 9, 9) * 10 + SECOND(1, (2 + 3), 9); }\n",
         35, []),
        ("va_comma_paste_empty_and_nonempty",
         "#include <stdarg.h>\n"
         "int f(int n, ...){ if (n == 0) return 7; va_list ap; int s = 0; va_start(ap, n);\n"
         "  for (int i = 0; i < n; i++) s += va_arg(ap, int); va_end(ap); return s; }\n"
         "#define P(n, ...) f(n, ## __VA_ARGS__)\n"
         "int main(void){ int a = P(0); int b = P(2, 30, 4); return a * 10 + b; }\n",
         104, ["-I", "cpp/c/port"]),
        ("va_gnu_named",
         "#include <stdarg.h>\n"
         "int f(int n, ...){ if (n == 0) return 7; va_list ap; int s = 0; va_start(ap, n);\n"
         "  for (int i = 0; i < n; i++) s += va_arg(ap, int); va_end(ap); return s; }\n"
         "#define eprint(args...) f(args)\n"
         "int main(void){ return eprint(0) * 10 + eprint(1, 5); }\n",
         75, ["-I", "cpp/c/port"]),
        ("va_empty_zero_var",
         "#define ZERO_0() 0\n#define ZERO_VAR(...) 0\n#define ZERO_1_VAR(A, ...) 0\n"
         "int main(void){ if (ZERO_0()) return 1; if (ZERO_VAR()) return 2;\n"
         "  if (ZERO_VAR(1, 2, 3)) return 3; if (ZERO_1_VAR(1)) return 4;\n"
         "  if (ZERO_1_VAR(1, 2, 3)) return 5; return 0; }\n",
         0, []),
        ("va_macro_expanding_arg",
         "#define K 4\n#define SUM3(a, b, ...) ((a) + (b) + (__VA_ARGS__))\n"
         "int main(void){ return SUM3(1, 2, K); }\n",
         7, []),
        # ---- 静默截断改诚实 ----
        ("macro_body_over_4096",
         "#define LONG " + "+".join(["1"] * 2200) + "\nint main(void){ return LONG; }\n",
         2200 & 0xFF, []),
        ("macro_table_over_512",
         "".join("#define M%d %d\n" % (i, i) for i in range(600)) + "\n"
         "int main(void){ return M599 + M0 * 3; }\n",
         (599) & 0xFF, []),
        ("include_guard", '#include "guard.h"\n#include "guard.h"\n'
                          'int main(void){return G;}\n', 5, []),
        ("include_I", '#include <s.h>\nint main(void){return S;}\n', 9,
         ["-I", os.path.join(tmp, "sub")]),
        ("string_safe", '#define X 1\nint main(void){ char *s = "X"; return X; }\n', 1, []),
        # ---- 字符串化 / 粘接（2026-12-06）----
        # trirv_cc 的预处理器只支持 GNU 逗号粘贴惯用法 `, ## __VA_ARGS__`；一般的 `a##b` 粘接与
        # `#参数` 字符串化都没实现。只定义不调用是无害的（下面两条正例是拒绝项的前提：拒绝的确实是
        # 「使用」而不是「定义」）。
        ("stringize_macro_defined_unused", "#define S(x) #x\nint main(void){ return 3; }\n", 3, []),
        ("paste_macro_defined_unused", "#define CAT(a,b) a##b\nint main(void){ return 3; }\n", 3, []),
    ]
    ok = 0
    for name, src, want, extra in cases:
        good, msg = run(binp, src, want, extra)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    # 预处理器诚实面（2026-12-05）：非零退出 + 不留产物；不得死循环
    rejects = [
        ("va_arity_mismatch_not_expanded",
         "#define F(a, b, ...) ((a) + (b))\nint main(void){ return F(1); }\n"),
        ("va_too_many_args_17_not_expanded",
         "#define F(a, ...) (a)\nint main(void){ return F(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18); }\n"),
        ("param_list_invalid_char",
         "#define F(X Y) ((X) + (Y))\nint main(void){ return F(1, 2); }\n"),
        ("macro_name_too_long",
         "#define " + "A" * 300 + " 1\nint main(void){ return " + "A" * 300 + "; }\n"),
        # ---- 字符串化 / 粘接未实现：使用即必须响亮失败、不留产物（2026-12-06）----
        # 实测 9 个形状全部编译失败、没有静默通过的（2026-12-05 曾记「S(x) + 1 静默变成 + 1」，现已
        # 不复现：空展开会留下一个报错 token）。诊断目前是内部 token 转储 / 误导性的
        # `got 'end of file'`，这里只钉「非零退出 + 不留产物」，不钉文本。M2-2 实现字符串化时本节
        # 翻成正例（期望值取宿主实测）。
        ("stringize_in_assignment",
         "#define S(x) #x\nint main(void){ int y = 0; y = S(q) + 1; return y; }\n"),
        ("stringize_in_return", "#define S(x) #x\nint main(void){ return S(q) + 1; }\n"),
        ("stringize_in_decl_init", "#define S(x) #x\nint main(void){ int y = S(q) - 1; return y + 10; }\n"),
        ("stringize_as_stmt",
         "#define S(x) #x\nint main(void){ int q = 4; if (q) S(abc); return q; }\n"),
        ("stringize_as_arg",
         "#define S(x) #x\nint len(const char *s);\nint main(void){ return len(S(hello)); }\n"),
        ("stringize_in_expr", "#define S(x) #x\nint main(void){ int a = 1; return a + S(x); }\n"),
        ("token_paste_func_macro",
         "#define CAT(a,b) a##b\nint main(void){ int ab = 7; return CAT(a,b); }\n"),
        ("token_paste_spaced",
         "#define CAT(a,b) a ## b\nint main(void){ int ab = 7; return CAT(a,b); }\n"),
    ]
    for name, src in rejects:
        cf = os.path.join(tmp, name + ".c")
        tf = os.path.join(tmp, name + ".trv")
        open(cf, "w").write(src)
        if os.path.exists(tf):
            os.remove(tf)
        try:
            r = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=60)
            good = (r.returncode != 0 and not os.path.exists(tf))
            msg = f"rc={r.returncode} artifact={os.path.exists(tf)}"
        except subprocess.TimeoutExpired:
            good, msg = False, "compile TIMEOUT>60s（死循环）"
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    n_rejects = len(rejects)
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
    total = len(cases) + n_rejects + 1
    print(f"trirv_cc 预处理契约：{ok} PASS / {total-ok} FAIL")
    sys.exit(0 if ok == total else 1)


if __name__ == "__main__":
    main()
