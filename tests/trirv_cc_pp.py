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
STREQ = ("static int streq(const char *a, const char *b){ int i = 0; while (a[i] && a[i] == b[i]) i++;"
         " return a[i] == b[i]; }\n")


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
    # sub/s.h：第 1 行 S（既有用例）；第 2、3 行在头文件里就地取 __FILE__ / __LINE__ 的值（M2-3a B5）。
    # 必须是对象定义：宏体里的 __FILE__ 是到使用处才展开的，取到的是使用它的那个文件的名字。
    open(os.path.join(tmp, "sub", "s.h"), "w").write(
        "#define S 9\nstatic const char HDR_NAME[] = __FILE__;\nstatic const int HDR_LN = __LINE__;\n")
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
        # ---- 字符串化 / 粘接（M2-2，2026-12-06）----
        # C11 6.10.3.2 / 6.10.3.3。期望值 = 宿主 clang -std=c11 实测（7 例均 exit 0），不从 VM 读。
        # 此前 # 与 ## 只是原样抄进输出：`#define S(x) #x` 展开出的 `#q` 到词法层报内部转储或
        # `expect ';' got 'end of file'`，一般 `a##b` 同样编不过。
        ("str_basic",
         "#define S(x) #x\n" + STREQ +
         "int main(void){\n"
         "  if (!streq(S(abc), \"abc\")) return 1;\n"
         "  if (!streq(S(abc) \"d\", \"abcd\")) return 2;\n"
         "  if (!streq(S( a   b ), \"a b\")) return 3;\n"
         "  if (!streq(S(), \"\")) return 4;\n"
         "  return 0; }\n", 0, []),
        ("str_escapes",
         "#define S(x) #x\n" + STREQ +
         "int main(void){\n"
         "  if (!streq(S(\"hi\"), \"\\\"hi\\\"\")) return 1;\n"
         "  if (!streq(S('a'), \"'a'\")) return 2;\n"
         "  if (!streq(S(\"a\\\"b\"), \"\\\"a\\\\\\\"b\\\"\")) return 3;\n"
         "  if (!streq(S('\\''), \"'\\\\''\")) return 4;\n"
         "  return 0; }\n", 0, []),
        ("str_arg_not_expanded_and_multi",
         "#define N 5\n#define S(x) #x\n#define X3(a,b) #a \"/\" #b\n" + STREQ +
         "int main(void){\n"
         "  if (!streq(S(N), \"N\")) return 1;\n"
         "  if (!streq(X3(1,2), \"1/2\")) return 2;\n"
         "  if (!streq(S(a b) S(c d), \"a bc d\")) return 3;\n"
         "  if (!streq(S((a,b)), \"(a,b)\")) return 4;\n"
         "  if (!streq(S(f(x)), \"f(x)\")) return 5;\n"
         "  return 0; }\n", 0, []),
        ("paste_basic",
         "#define CAT(a,b) a##b\n#define CATS(a,b) a ## b\n#define AB 9\n"
         "int main(void){\n"
         "  int ab = 7, x = 5, y = 6;\n"
         "  if (CAT(a,b) != 7) return 1;\n"
         "  if (CATS(a, b) != 7) return 2;\n"
         "  if (CAT(A,B) != 9) return 3;\n"
         "  if (CAT(1,2) != 12) return 4;\n"
         "  if (CAT(x,) != 5) return 5;\n"
         "  if (CAT(,y) != 6) return 6;\n"
         "  return 0; }\n", 0, []),
        ("paste_operators",
         "#define CAT(a,b) a##b\n"
         "int main(void){\n"
         "  if (!(1 CAT(<,=) 2)) return 1;\n"
         "  if (!(3 CAT(=,=) 3)) return 2;\n"
         "  if (!(2 CAT(!,=) 3)) return 3;\n"
         "  if (!(1 CAT(=,=) 1)) return 4;\n"
         "  return 0; }\n", 0, []),
        ("paste_then_rescan_calls",
         "#define CAT(a,b) a##b\n#define F2(x) x\n"
         "int main(void){ int n = CAT(F,2)(11); return n == 11 ? 0 : 1; }\n", 0, []),
        ("str_of_arg_containing_paste_op",
         "#define S(x) #x\n" + STREQ +
         "int main(void){ if (!streq(S(a ## b), \"a ## b\")) return 1; return 0; }\n", 0, []),
        # 6b0655a 入册的 6 条字符串化负例（赋值 / return / 声明初值 / 表达式语句 / 实参 / 表达式里）
        # 按原使用位置改写成合法 C 后翻正；粘接的两条（`a##b` / `a ## b`）已由 paste_basic 覆盖。
        ("str_use_positions",
         "#define S(x) #x\n" + STREQ +
         "static const char *ret_s(void){ return S(q); }\n"
         "static int slen(const char *s){ int n = 0; while (s[n]) n++; return n; }\n"
         "int main(void){\n"
         "  const char *y = 0; int q = 4;\n"
         "  y = S(q); if (!streq(y, \"q\")) return 1;\n"
         "  if (!streq(ret_s(), \"q\")) return 2;\n"
         "  { const char *z = S(abc); if (!streq(z, \"abc\")) return 3; }\n"
         "  if (q) S(abc);\n"
         "  if (slen(S(hello)) != 5) return 4;\n"
         "  if (!streq(S(x), \"x\")) return 5;\n"
         "  return q - 4; }\n", 0, []),
        # 顺带修掉的三处预处理缺口（做粘接测试时照出），期望值同为宿主实测：
        # ① 末尾空实参 `F(x,)` 此前被丢弃（逗号后循环即退），实参数对不上、整个调用不展开；
        # ② 一参宏的 `F()` 此前当成 0 个实参；
        # ③ 再扫描要连同其后源码：替换列表末尾是函数式宏名、实参在后面（对象宏别名同样）。
        ("object_macro_alias_then_call",
         "#define F2(x) x\n#define NAME F2\n"
         "int main(void){ return NAME(11) == 11 ? 0 : 1; }\n", 0, []),
        ("empty_args_middle_and_trailing",
         "#define TWO(a,b) a\n#define COUNT(a,b,c) 3\n#define SECOND(a,b) b\n"
         "int main(void){ int z = 5 TWO(,); int c = COUNT(1,,3); int s = 6 SECOND(7,);\n"
         "   return (z == 5 && c == 3 && s == 6) ? 0 : 1; }\n", 0, []),
        # ---- 注释先于宏处理删除 + 对象宏 ##（2026-12-06，M2-2/S1 边界探针照出）----
        # C11 翻译阶段 3（每个注释换成 一个空格）先于阶段 4（宏展开）。此前注释原样进 #if 表达式、
        # 宏体与实参、留给词法器去删：前两条**静默走错分支**（宿主 5 / 4，trirv_cc 6 / 9）。
        ("comment_in_if_expr",
         "#if 1 /* c */ + 0\nint main(void){ return 5; }\n#else\nint main(void){ return 6; }\n#endif\n", 5, []),
        ("comment_in_if_expr_defined",
         "#define A 1\n#if defined(A) /* set */ && A /* one */\nint main(void){ return 4; }\n#else\n"
         "int main(void){ return 9; }\n#endif\n", 4, []),
        # `#define X 1 // c`：展开出的 `//` 曾吞掉同一行其后的源码（响亮失败）。
        ("define_trailing_line_comment",
         "#define X 1 // c\nint main(void){ int a = X, b = 2; return a + b; }\n", 3, []),
        ("stringize_arg_with_comment",
         "#define S(x) #x\n" + STREQ +
         "int main(void){\n"
         "  if (!streq(S(a /* c */ b), \"a b\")) return 1;\n"
         "  if (!streq(S( a /*c*/ /*d*/ b ), \"a b\")) return 2;\n"
         "  return 0; }\n", 0, []),
        ("paste_comment_between",
         "#define CAT(a,b) a ## /* c */ b\nint main(void){ int ab = 3; return CAT(a,b); }\n", 3, []),
        # 对象宏里的 ## 同样粘接（C11 6.10.3.3）；`#` 在对象宏里是普通记号。
        ("object_macro_paste",
         "#define GLUE a ## b\n#define JOINED 1 ## 2\n"
         "int main(void){ int ab = 7; return GLUE + JOINED - 5; }\n", 14, []),
        ("object_macro_hash_is_plain_token", "#define HASH #\nint main(void){ return 3; }\n", 3, []),
        # 预扫不得动字符串里的注释拼法、带引号的注释、以反斜杠结尾的行注释（续到下一行）。
        ("comment_string_safety",
         "int main(void){ const char *s = \"a//b/*c*/d\"; return s[1] == '/' ? 9 : 1; }\n", 9, []),
        ("comment_with_quotes", "/* it's a \"quote\" */\nint main(void){ return 10; }\n", 10, []),
        ("line_comment_spliced_continuation", "int main(void){ return 9; } // c \\\n still comment\n", 9, []),
        ("multiline_block_comment_between_stmts",
         "int main(void){\n/* a\n   b\n   c */\nint x = 11; return x; }\n", 11, []),
        ("escaped_backslash_then_comment",
         "int main(void){ const char *s = \"a\\\\\"; /* c */ return s[1] == 92 ? 14 : 1; }\n", 14, []),
        # ---- 函数式宏调用跨行（2026-12-06，M2-2/S1b；ADR-46 在册的「宏实参不能跨行」）----
        # C11 6.10.3.1：调用的实参由其后的预处理记号组成，可以跨行。预处理器按逻辑行展开，此前调用不配平
        # 时整个不展开——`F(1,` 换行 `2)` 里的 F 被当成函数指针，到链接期才报 undefined reference。
        ("invoke_args_split_lines",
         "#define F(a,b) (a) + (b)\nint main(void){ return F(1,\n 2); }\n", 3, []),
        ("invoke_stringize_split_lines",
         "#define S(x) #x\n" + STREQ +
         "int main(void){\n  if (!streq(S(a\n b), \"a b\")) return 1;\n  return 0; }\n", 0, []),
        ("invoke_name_and_paren_split_lines",
         "#define SQ(x) ((x)*(x))\nint main(void){ return SQ\n(8); }\n", 64, []),
        ("invoke_many_lines_nested",
         "#define MAX2(a,b) ((a) > (b) ? (a) : (b))\n#define G(x) ((x) + 1)\n"
         "int main(void){\n  int m = MAX2(\n     G(\n       2),\n     G(\n       1));\n  return m;\n}\n", 3, []),
        ("invoke_in_stmt_lines",
         "#define SWAP(a,b) do { int t = a; a = b; b = t; } while (0)\n"
         "int main(void){\n  int x = 1, y = 2;\n  SWAP(x,\n       y);\n  return x * 10 + y;\n}\n", 21, []),
        ("invoke_with_blank_line_inside",
         "#define F(a,b) (a) + (b)\nint main(void){ return F(1,\n\n  2); }\n", 3, []),
        ("invoke_with_block_comment_lines_inside",
         "#define F(a,b) (a) + (b)\nint main(void){ return F(1, /* first\n still comment */ 2); }\n", 3, []),
        ("invoke_continuation_inside",
         "#define F(a,b) (a) + (b)\n#define K \\\n 5\nint main(void){ return F(K,\n K); }\n", 10, []),
        ("invoke_twice_on_joined_lines",
         "#define F(a,b) (a) * 10 + (b)\nint main(void){ return F(F(1,\n 2),\n F(3,\n 4)); }\n", 154, []),
        # 对照：不涉及宏的跨行写法行为不变；实参里夹指令行（合法 C）仍是逐行处理。
        ("ctrl_def_params_split_lines_no_macro",
         "static int add(int a,\n               int b) { return a + b; }\nint main(void) { return add(40, 2); }\n", 42, []),
        ("ctrl_call_split_no_macro",
         "static int add(int a, int b){ return a + b; }\nint main(void){ return add(40,\n  2); }\n", 42, []),
        ("ctrl_directive_inside_parens",
         "int main(void){\n  int a = (1\n#if 1\n           + 2\n#endif\n           );\n  return a;\n}\n", 3, []),
        ("ctrl_string_with_paren",
         "int main(void){ const char *s = \"(\"; return s[0] == '(' ? 5 : 1; }\n", 5, []),
    ]
    ok = 0
    # ---- M2-3a B5：预定义名 __LINE__ / __FILE__（预处理器按当前行号、文件名替换）与 __func__（函数体里
    # 隐含的 static const char __func__[]）。此前三者都是「未声明标识符」。期望值入库时宿主编译器实测。----
    cases += [
        ("predef_line_two_objects", "int a = __LINE__;\nint b = __LINE__;\nint main(void){return b * 10 + a;}\n", 21, []),
        ("predef_line_in_body", "int main(void){\n return __LINE__;\n}\n", 2, []),
        ("predef_line_via_macro", "#define WHERE __LINE__\nint main(void){\n return WHERE;\n}\n", 3, []),
        ("predef_line_macro_arg_next_line", "#define F(x) (x)\nint main(void){ return F(\n__LINE__); }\n", 3, []),
        ("predef_line_directive", "#line 100\nint main(void){ return __LINE__; }\n", 100, []),
        ("predef_line_file_directive",
         '#line 200 "zz.c"\nconst char *f = __FILE__;\nint main(void){ return (__LINE__ == 201) * 4 + (f[0] == 122) + (f[1] == 122); }\n',
         6, []),
        ("predef_line_user_defined_wins", "#define __LINE__ 77\nint main(void){ return __LINE__; }\n", 77, []),
        ("predef_line_in_if", "#if __LINE__ == 1\n#define OK 7\n#else\n#define OK 9\n#endif\nint main(void){ return OK; }\n",
         7, []),
        ("predef_line_as_array_dim", "static int tab[__LINE__];\nint main(void){ return (int)(sizeof tab / sizeof tab[0]) == 1; }\n", 1, []),
        ("predef_line_as_case_label", "int main(void){\n switch(2){ case __LINE__: return 5; } return 0; }\n", 5, []),
        ("predef_line_stringized_verbatim", STREQ + "#define Sx(x) #x\nconst char *s = Sx(__LINE__);\n"
         "int main(void){ return streq(s, \"__LINE__\"); }\n", 1, []),
        ("predef_file_is_this_source",
         "int main(void){ const char *f = __FILE__; int n = 0; while (f[n]) n++;\n"
         "  return (f[n-1] == 99) + (f[n-2] == 46) + (f[n-3] == 109); }\n", 3, []),
        ("predef_file_line_in_header_restored",
         '#include "sub/s.h"\nint a = __LINE__;\n'
         "int main(void){ const char *h = HDR_NAME; int n = 0; while (h[n]) n++;\n"
         "  return (a == 2) + (HDR_LN == 3) + (h[n-1] == 104) + (h[n-2] == 46) + (h[n-3] == 115); }\n", 5, []),
        ("predef_func_name", STREQ + 'static const char *nm(void){ return __func__; }\n'
         'int main(void){ return streq(nm(), "nm") * 2 + streq(__func__, "main"); }\n', 3, []),
        ("predef_func_sizeof", "static int abcdefghij(void){ return (int)sizeof(__func__); }\n"
         "int main(void){ return abcdefghij(); }\n", 11, []),
        ("predef_func_array_size", "int main(void){ char b[sizeof(__func__)]; b[0] = 65; return (int)(sizeof b == 5); }\n", 1, []),
        ("sizeof_string_literal", "int main(void){ return (int)sizeof(\"abc\") + (int)(sizeof(\"a\" \"b\") == 3); }\n", 5, []),
    ]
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
        # 末尾空实参入列之后，`G(x,)` 是两个实参（x 与空）——三参宏不得被展开（clang：too few arguments）
        ("trailing_empty_arity_mismatch_not_expanded",
         "#define G(a,b,c) (a)\nint main(void){ int x = 1; return G(x,); }\n"),
        ("param_list_invalid_char",
         "#define F(X Y) ((X) + (Y))\nint main(void){ return F(1, 2); }\n"),
        ("macro_name_too_long",
         "#define " + "A" * 300 + " 1\nint main(void){ return " + "A" * 300 + "; }\n"),
        # ---- 字符串化 / 粘接的误用：必须响亮失败、不留产物，诊断措辞与 clang 一致（M2-2）----
        # clang 在宏**定义处**报；trirv_cc 在宏**展开处**报——只定义不调用的坏宏不报（见上面两条正例）。
        ("diag_hash_not_param",
         "#define BAD(x) #y\nint main(void){ const char *s = BAD(1); return s[0] == 'y'; }\n",
         "'#' is not followed by a macro parameter"),
        ("diag_paste_at_end",
         "#define BAD(x) x ##\nint main(void){ int a = 1; return BAD(a); }\n",
         "'##' cannot appear at end of macro expansion"),
        ("diag_paste_at_start",
         "#define BAD(x) ## x\nint main(void){ int a = 1; return BAD(a); }\n",
         "'##' cannot appear at start of macro expansion"),
        ("diag_paste_invalid_token",
         "#define CAT(a,b) a##b\nint main(void){ int a = 1; return CAT(a,+); }\n",
         "pasting formed 'a+', an invalid preprocessing token"),
        # 对象宏里的 ## 误用：同样是 clang 原文（此前是 `parse_primary: bad ''` 内部转储）。
        ("diag_obj_paste_at_start",
         "#define BAD ## x\nint main(void){ int x = 1; return BAD; }\n",
         "'##' cannot appear at start of macro expansion"),
        ("diag_obj_paste_at_end",
         "#define BAD x ##\nint main(void){ int x = 1; return BAD; }\n",
         "'##' cannot appear at end of macro expansion"),
        # 跨行调用之后的语法错误：行号是它所在的物理行（第 4 行；上面一条 #define 让其后的行号整体偏 −1，
        # 这是指令行不出输出行的既有行为，单行调用对照里第 3 行的错同样报 L2）。接进来的行要在行尾补回
        # 等量换行，否则跨行调用每多一行、后面的诊断行号就再偏一行。
        ("diag_line_after_multiline_invoke",
         "#define F(a,b) (a) + (b)\nint main(void){ int x = F(1,\n  2);\n return 1 +; }\n",
         "L3: parse_primary"),
        # 已知边界（宿主接受）：调用跨过一条指令行。指令行不能被接进调用——接行在指令行前停住，
        # 调用不配平、不展开，仍是响亮失败。修掉这条的那天请把它翻成正例。
        ("boundary_invoke_across_directive",
         "#define F(a,b) (a) + (b)\nint main(void){ return F(1,\n#if 1\n 2\n#endif\n ); }\n",
         "undefined reference to 'F'"),
    ]
    for name, src, *rest in rejects:
        needle = rest[0] if rest else None      # 可选：诊断里必须出现的原文
        cf = os.path.join(tmp, name + ".c")
        tf = os.path.join(tmp, name + ".trv")
        open(cf, "w").write(src)
        if os.path.exists(tf):
            os.remove(tf)
        try:
            r = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=60)
            good = (r.returncode != 0 and not os.path.exists(tf)
                    and (needle is None or needle in r.stderr))
            msg = f"rc={r.returncode} artifact={os.path.exists(tf)} stderr={r.stderr.strip()[:80]}"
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
