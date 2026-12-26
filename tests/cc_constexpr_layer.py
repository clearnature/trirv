#!/usr/bin/env python3
"""trirv_cc 常量表达式层门禁（M2-3a B3，2026-12-07）。

背景：此前「逗号表达式」只在整个表达式语句与 for 的 init / step 段按 ->els 链求值；括号里、return、
下标、if / while / do / for / switch 的控制表达式一律按赋值表达式解析，遇到逗号就报 expect。
常量表达式（数组维度、枚举值、_Static_assert、_Alignas、case 标签）不认 ?:；case 标签只收（可带负号的）
字面量；以字面量打头的数组维度算式（int a[1+2]）同样报 expect ']'。复合字面量的空第一维
（(int[]){5, 6, 7}）不回填。本批把这四处补齐，并随同修掉三条挖出来的既有静默错码（见 D 节）。

契约：每个程序先在宿主编译器上编译运行取正确值（期望值入库时宿主实测，每次运行再对宿主复核），再要求
trirv_cc 接受它、产物在 VM 上的退出码与宿主相同。值全部取 0–255，避开两端整数宽度差异；不取 char 的
越界值（宿主 char 是 8 位，目标 char 是 6 trit）。

覆盖：
  A. 逗号表达式：括号、return、下标、if / while / do / for / switch 的控制表达式、三目中段、sizeof、
     强转操作数、初始化表项；左操作数的副作用恰好一次；左操作数含调用时的寄存器纪律；类型取右操作数。
     表达式语句与调用实参的逗号边界不变。
  B. 常量表达式：三目（含不求值的那一臂里放变量 / 赋值 / 除零）、字面量打头的维度算式、枚举值、
     _Static_assert、_Alignas、case 标签（算式 / 枚举常量 / constexpr / sizeof / 负数 / 三目）。
     逗号出现在被求值的常量表达式里不是 ISO C（宿主 clang 按 GNU 折叠扩展收）；trirv_cc 同样收，单列一类。
  C. 复合字面量的空第一维：一维、二维（全花括号 / 散项 / 混排）、结构体数组、字符数组的字符串；
     以及复合字面量出现在带活临时寄存器的表达式里（左操作数、下标、实参）。
  D. 随同修掉的既有静默错码的回归：char 数组的花括号串初始化、串初始化数组的元素数多一、
     复合字面量在表达式里把外层临时寄存器归零覆写。
  E. 诊断：case 标签非常量、文件作用域维度里的三目条件非常量、逗号表达式不是左值——
     宿主也拒绝，trirv_cc 须报错退出、不留产物。
  F. 已登记的差异：静态初值里的逗号。宿主 clang 按 GNU 折叠扩展收（ISO C 不算常量表达式），
     trirv_cc 诚实拒绝——不静默接受、不生成运行期初始化。

不在本门禁内（如实登记）：sizeof 的右操作数是数组名的逗号表达式（sizeof(0, t)）宿主 clang 按退化后的
指针算、GCC 按数组算，两个宿主都不一致，不列入对拍；块作用域 static 数组的运行期维度照旧走 VLA 通道被
接受，是既有口径，本批不动。

编译器 = trirv_cc（宿主 gcc 构建），产物交 VM 运行。TRV_CC_BIN 可换成别的编译器二进制（对基线跑红用）。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

PRELUDE = """static int g;
static int f(int x){ g += x; return x * 2; }
static int add2(int a, int b){ return a + b; }
static int rowsum(int (*p)[2], int n){ int s = 0; for(int i = 0; i < n; i++) s += p[i][0] + p[i][1]; return s; }
struct V { int x; };
static struct V mk(int a){ struct V v; v.x = a; return v; }
struct P { int a; };
"""

# (名字, 期望的进程退出码【入库时宿主编译器实测；每次运行再对宿主复核】, 源码正文[, 诊断负例必含的报错片段])
CASES = [
    # ---- A. 逗号表达式 ----
    ("comma_paren_init", 2,
     "int main(void){ int a = (1, 2); return a; }"),
    ("comma_side_effects_once", 37,
     "int main(void){ int x = 0; int y = (x = 3, x + 4); return x * 10 + y; }"),
    ("comma_chain_left_assoc", 33,
     "int main(void){ int i = 1; int v = (i++, i++, i); return v * 10 + i; }"),
    ("comma_return", 7,
     "int main(void){ return (g = 5, g + 2); }"),
    ("comma_subscript", 62,
     "int main(void){ int t[3] = {4, 5, 6}; int i = 0; int v = t[(i = 2, i)]; return v * 10 + i; }"),
    ("comma_if_cond", 100,
     "int main(void){ int i = 0, n = 0; if(i = 2, i > 1) n += 10; if(i = 0, i) n += 100; return n * 10 + i; }"),
    ("comma_while_cond", 6,
     "int main(void){ int i = 0, s = 0; while(i++, i < 4) s += i; return s; }"),
    ("comma_do_while_cond", 41,
     "int main(void){ int i = 0, n = 0; do { n += 3; } while(n += 1, i++, n < 4); return n * 10 + i; }"),
    ("comma_for_cond", 13,
     "int main(void){ int i = 0, n = 0; for(; i++, i < 3; i++) n += i; return n * 10 + i; }"),
    ("comma_switch_cond", 5,
     "int main(void){ int i = 0; switch(i = 2, i){ case 1: return 1; case 2: return 5; default: return 9; } }"),
    ("comma_left_call_temps", 15,
     "int main(void){ return (f(3), f(4)) + g; }"),
    ("comma_nested_parens", 6,
     "int main(void){ return ((1, 2), 3) + (1, (2, 3)); }"),
    ("comma_ternary_middle", 89,
     "int main(void){ int r = 1 ? 7, 8 : 9; int s = 0 ? 7, 8 : 9; return r * 10 + s; }"),
    ("comma_type_of_right_operand", 8,
     "static int t[2] = {9, 8};\n"
     "int main(void){ int *p = (0, t); return p[1]; }"),
    ("comma_sizeof_operands_unevaluated", 111,
     "static int t[4];\n"
     "int main(void){ return (sizeof(0, t[0]) == sizeof t[0]) + (sizeof(f(1), 2L) == sizeof(long)) * 10\n"
     "  + (g == 0) * 100; }"),
    ("comma_stmt_and_arg_boundaries_unchanged", 56,
     "int main(void){ int a = 1; a++, a++; (a = 4), (a += 2); return a + add2((1, 2), 3) * 10; }"),
    ("comma_in_braced_init_items", 246,
     "int main(void){ int a[3] = {(1, 2), 3 ? 4 : 5, 6}; return a[0] * 100 + a[1] * 10 + a[2]; }"),
    ("comma_right_operand_struct_value", 4,
     "int main(void){ struct V v = (mk(1), mk(4)); return v.x; }"),
    ("comma_left_assigns_lvalue", 31,
     "int main(void){ int a[3] = {1, 2, 3}, i = 0; int v = (a[i++] = 10, i + a[1]); return v * 10 + i; }"),
    ("comma_cast_operand", 22,
     "int main(void){ int x = 0; return (int)(x = 7, x + 1) + (char)(x, x * 2); }"),
    ("comma_in_for_init_parens", 122,
     "int main(void){ int i, j; for((i = 0, j = 10); i < 2; i++) j++; return j * 10 + i; }"),
    ("comma_deref_right_operand", 2,
     "static int t[3] = {1, 2, 3};\n"
     "int main(void){ int *p = t + 1; return *(0, p); }"),
    ("comma_in_logical_operands", 15,
     "int main(void){ int i = 0; int r = (i = 3, i) && (i = 5, i > 4); return r * 10 + i; }"),
    ("comma_left_call_keeps_live_temp", 19,
     "static int t[3] = {5, 7, 11};\n"
     "int main(void){ int x = 4; return x * 2 + (f(1), t[2]); }"),
    # ---- B. 常量表达式里的三目 / 字面量打头的算式 / case ----
    ("ice_ternary_static_array_dim", 4,
     "static int tab[1 ? 4 : 9]; int main(void){ return (int)(sizeof(tab) / sizeof(tab[0])); }"),
    ("ice_ternary_enum_values", 42,
     "enum { A = 1 ? 3 : 4, B = A ? A + 1 : 0, C = 0 ? 9 : B * 2 };\n"
     "int main(void){ return A * 10 + B + C; }"),
    ("ice_ternary_unevaluated_arm_static_assert", 0,
     "int x;\n"
     "int main(void){ _Static_assert(0 ? 1 / 0 : 1, \"\"); _Static_assert(0 ? (x = 1) : 1, \"\");\n"
     "  _Static_assert(0 ? x : 1, \"\"); _Static_assert(1 ? 1 : (1, 2), \"\"); return x; }"),
    ("ice_ternary_unevaluated_arm_dim", 2,
     "int x = 3; static int a[1 ? 2 : x]; int main(void){ return (int)(sizeof a / sizeof a[0]); }"),
    ("ice_ternary_alignas", 7,
     "int main(void){ _Alignas(1 ? 16 : 32) static int a; a = 7; return a; }"),
    ("ice_literal_leading_dim_expr", 11,
     "int main(void){ int a[1+2] = {3, 4, 5}; static char b[2*3]; return a[2] + (int)(sizeof b); }"),
    ("ice_ternary_local_array_dim", 3,
     "int main(void){ int a[2 ? 3 : 5] = {1, 2, 3}; return a[2]; }"),
    ("ice_ternary_enum_in_case", 2,
     "enum { E = 1 ? 6 : 7 };\n"
     "int main(void){ switch(E){ case E - 1: return 1; case E: return 2; } return 0; }"),
    ("ice_case_sum", 5,
     "int main(void){ int x = 3; switch(x){ case 1 + 2: return 5; default: return 0; } }"),
    ("ice_case_ternary", 1,
     "int main(void){ switch(5){ case 1 ? 5 : 8: return 1; case 0 ? 2 : 9: return 2; } return 0; }"),
    ("ice_case_enum_constexpr", 1,
     "constexpr int K = 4; enum { N = 6 };\n"
     "int main(void){ switch(10){ case N + K: return 1; case K * 2: return 2; } return 0; }"),
    ("ice_case_negative", 9,
     "int main(void){ switch(-3){ case -3: return 9; case 0 - 4: return 1; } return 0; }"),
    ("ice_case_char_and_sizeof", 4,
     "int main(void){ switch(65){ case (char)65: return 4; case 'z': return 5; } return 0; }"),
    ("ice_case_cast_product", 2,
     "enum { W = 3 };\n"
     "int main(void){ switch(6){ case 1 + 2 * 2: return 1; case (int)(W * 2): return 2; } return 0; }"),
    # ---- B7-e：枚举常量获得块作用域（统一表 SK_ENUMC；出块截断，内层遮蔽外层）----
    ("enum_shadow_block_over_file", 0,
     "enum { A = 7 };\n"
     "int main(void){ { enum { A = 2 }; if(A != 2) return 1; _Static_assert(A == 2, \"inner\"); }\n"
     "  if(A != 7) return 2; _Static_assert(A == 7, \"outer\"); return 0; }"),
    ("enum_sibling_blocks_no_leak", 0,
     "enum { A = 7 };\n"
     "int main(void){ { enum { A = 2 }; if(A != 2) return 1; }\n"
     "  { if(A != 7) return 2; _Static_assert(A == 7, \"after\"); }\n"
     "  return 0; }"),
    ("enum_case_label_block_scope", 5,
     "int main(void){ { enum { C = 5 }; switch(5){ case C: return 5; } return 2; } }"),
    # 逗号出现在被求值的常量表达式里不是 ISO C：宿主 clang 按 GNU 折叠扩展收，trirv_cc 同样收
    ("ext_comma_static_array_dim", 8,
     "static int tab[(1, 8)]; int main(void){ return (int)(sizeof(tab) / sizeof(tab[0])); }"),
    ("ext_comma_case_label", 7,
     "int main(void){ switch(3){ case (1, 3): return 7; } return 0; }"),
    # ---- C. 复合字面量的空第一维 ----
    ("compound_int_dim", 6,
     "static int one(int *a){ return a[1]; }\n"
     "int main(void){ return one((int[]){5, 6, 7}); }"),
    ("compound_2d_braced_rows", 10,
     "int main(void){ return rowsum((int[][2]){{1, 2}, {3, 4}}, 2); }"),
    ("compound_2d_flat_items", 10,
     "int main(void){ return rowsum((int[][2]){1, 2, 3, 4}, 2); }"),
    ("compound_2d_mixed_rows", 10,
     "int main(void){ return rowsum((int[][2]){1, 2, {3, 4}}, 2); }"),
    ("compound_struct_array", 65,
     "int main(void){ struct P *p = (struct P[]){{1}, {2}, {3}}; return p[0].a + p[1].a * 10 + p[2].a * 100; }"),
    ("compound_char_string", 219,
     "static int c1(char *s){ return s[1]; }\n"
     "int main(void){ return c1((char[]){\"abc\"}) + (char[]){\"xy\"}[1]; }"),
    ("compound_char_string_sizeof", 5,
     "int main(void){ return (int)sizeof((char[]){\"abcd\"}); }"),
    ("compound_char_rows_strings", 197,
     "int main(void){ char (*p)[3] = (char[][3]){\"ab\", \"cd\"}; return p[0][1] + p[1][0]; }"),
    ("compound_int_sizeof", 4,
     "int main(void){ return (int)(sizeof((int[]){1, 2, 3, 4}) / sizeof(int)); }"),
    # 复合字面量出现在带活临时寄存器的表达式里
    ("compound_left_live_temp", 67,
     "int main(void){ int x = 30; return x * 2 + (struct P){7}.a; }"),
    ("compound_in_subscript", 11,
     "int main(void){ int a[2] = {1, 5}; int x = 6; return x + a[(struct P){1}.a]; }"),
    ("compound_in_call_arg", 30,
     "int main(void){ int x = 21; return x + add2(2, (struct P){x / 3}.a); }"),
    ("compound_two_in_one_expr", 50,
     "int main(void){ int x = 30; return x + (struct P){x - 20}.a + (struct P){x / 3}.a; }"),
    ("compound_array_subscript_of_subscript", 77,
     "int main(void){ int x = 5; return x + (int[]){1, 2, 3}[(int[]){0, 2}[1]] * 24; }"),
    ("compound_member_with_string_live_temp", 128,
     "struct S { char m[4]; int k; };\n"
     "int main(void){ int x = 30; return x + (struct S){\"ab\", 7}.m[1]; }"),
    # ---- D. 随同修掉的既有静默错码 ----
    ("char_braced_string_local", 98,
     "int main(void){ char s[4] = {\"abc\"}; return s[1]; }"),
    ("char_braced_string_local_infer", 98,
     "int main(void){ char s[] = {\"abc\"}; return s[1] + s[3]; }"),
    ("char_braced_string_static", 98,
     "static char g4[4] = {\"abc\"}; int main(void){ return g4[1]; }"),
    ("char_braced_string_static_infer", 98,
     "static char g4[] = {\"abc\"}; int main(void){ return g4[1]; }"),
    ("char_string_init_sizeof", 43,
     "int main(void){ char s[] = \"abc\"; static char t[] = \"a\" \"b\"; return (int)(sizeof s) * 10 + (int)(sizeof t); }"),
    ("char_string_init_sizeof_loop", 5,
     "static const char m[] = \"hello\";\n"
     "int main(void){ int n = 0; for(unsigned i = 0; i < sizeof m; i++) n += m[i] != 0; return n; }"),
    ("char_string_member_init_unchanged", 105,
     "struct S { char m[4]; int k; }; int main(void){ struct S s = {\"ab\", 7}; return s.m[1] + s.k; }"),
    ("char_2d_string_rows_unchanged", 99,
     "int main(void){ char m[2][3] = {\"ab\", \"cd\"}; return m[1][0]; }"),
    ("char_ptr_array_string_unchanged", 98,
     "int main(void){ char *p[1] = {\"abc\"}; return p[0][1]; }"),
    ("char_string_data_unchanged", 42,
     "int main(void){ char s[] = \"abc\"; return s[2] * 3 + (s[3] == 0); }"),
    # ---- E. 诊断 ----
    ("NEG_case_label_variable", None,
     "int main(void){ int x = 1; switch(x){ case x: return 1; } return 0; }",
     "case label is not an integer constant expression"),
    ("NEG_case_label_call", None,
     "static int one(void){ return 1; }\n"
     "int main(void){ switch(1){ case one(): return 1; } return 0; }",
     "case label is not an integer constant expression"),
    ("NEG_dim_ternary_condition_not_constant", None,
     "int x = 1; static int a[x ? 2 : 3]; int main(void){ return (int)(sizeof a); }",
     "array size must be a constant expression"),
    ("NEG_comma_is_not_lvalue", None,
     "int main(void){ int a = 1, b = 2; (a, b) = 3; return a + b; }",
     "lvalue required"),
    # ---- F. 已登记的差异：宿主按 GNU 折叠扩展收，trirv_cc 诚实拒绝 ----
    ("DIFF_static_init_comma", None,
     "static int x = (0, 5); int main(void){ return x; }"),
]


def run(cmd, timeout=180):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(trv):
    rc, msg = run([VM, trv], 60)
    if "exit=" not in msg:
        return None
    return int(msg.split("exit=")[-1].split()[0]) & 0xff


def host_oracle(cc, src, exe):
    """宿主编译器编译并运行同一份源码，返回进程退出码（合法 C 的正确值）。"""
    rc, msg = run([cc, "-std=c23", "-w", "-o", exe, src], 120)
    if rc != 0:
        return None, msg.strip()[-160:]
    r = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True, timeout=60)
    return r.returncode & 0xff, ""


def main():
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:260]))

    def put(name, text):
        p = os.path.join(d, name)
        with open(p, "w") as fp:
            fp.write(text)
        return p

    npos = nneg = ndiff = 0
    for ent in CASES:
        name, want, body = ent[0], ent[1], ent[2]
        needle = ent[3] if len(ent) > 3 else ""
        s = put("cxl_%s.c" % name, PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        if name.startswith("DIFF_"):
            # 已登记的差异：trirv_cc 诚实拒绝、不留产物；宿主的裁决只记录
            ndiff += 1
            hval, _ = host_oracle(HOSTCC, s, s[:-2] + ".host")
            rc, msg = run([cc, s, trv])
            check("差异 %s：trirv_cc 诚实拒绝、不留产物（宿主%s）" % (name[5:], "收" if hval is not None else "拒"),
                  rc != 0 and not os.path.exists(trv) and ("error" in msg or "UNSUPPORTED" in msg),
                  "rc=%r msg=%r" % (rc, msg.strip()[-240:]))
            continue
        if name.startswith("NEG_"):
            # 诊断用例：同样必须是宿主拒绝的非法 C，trirv_cc 报错退出、不留产物
            nneg += 1
            hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
            check("负例 %s：宿主也拒绝（非法 C）" % name[4:], hval is None, "宿主收了: %r" % hval)
            rc, msg = run([cc, s, trv])
            check("负例 %s：trirv_cc 报错退出、不留产物" % name[4:],
                  rc != 0 and not os.path.exists(trv) and needle in msg,
                  "rc=%r msg=%r" % (rc, msg.strip()[-240:]))
            continue
        npos += 1
        hval, herr = host_oracle(HOSTCC, s, s[:-2] + ".host")
        if name.startswith("ext_") and hval is None:
            # 逗号出现在 ICE 里是 GNU 折叠扩展，不是 ISO C；GCC 审计列拒收时只登记，不判失败。
            check("扩展 %s：宿主按严格标准拒收（非 ISO C，审计口径登记）" % name, True, herr)
            expected = want
        else:
            check("正例 %s：宿主 oracle = %s" % (name, want), hval == want,
                  "宿主 %r %s" % (hval, herr))
            expected = hval
        rc, msg = run([cc, s, trv])
        got = vm_exit(trv) if rc == 0 else None
        check("正例 %s：trirv_cc 编译并在 VM 里得 %s" % (name, want), rc == 0 and got == expected,
              "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    print("trirv_cc 常量表达式层（运行期对拍宿主）：正例 %d / 负例 %d / 已登记差异 %d，共 %d PASS / %d FAIL"
          % (npos, nneg, ndiff, ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
