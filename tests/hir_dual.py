#!/usr/bin/env python3
"""M3-06b 双轨恒等锁：TRV_HIR_EXPR=0（旧 eval 路径）与 =1（IR 路径）产物逐字节相同。

覆盖：
  C  构造形态：字面量返回函数（int / 无参 / 带参 / 多函数互调）——这些函数真的走 IR 路径；
  R  回归：char/_Bool/聚合体返回等不满足谓词的函数必须回退旧路径，两轨仍相同；
  S  corpus 扫掠：tests/corpus/*.c 两轨编译，接受数与产物字节都必须一致。
"""
import glob
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc
from _golden_dual import Golden

ROOT = _bootstrap._R
CASES = [
    ("single_int", "int f(void){ return 7; }\nint main(void){ return f(); }\n", True),
    ("zero", "int f(void){ return 0; }\nint main(void){ return f(); }\n", True),
    ("multi", "int a(void){ return 1; }\nint b(void){ return 2; }\n"
              "int main(void){ return a()*10 + b(); }\n", True),
    # F2-b 第二片把局部/形参取值纳入后由回退改判为启用
    ("param_ret", "int f(int x){ return x; }\nint main(void){ return f(5); }\n", True),
    # F3-a 第十片 CHAR-BOOL 改判启用（char 返回 mod 243、_Bool 返回归一已镜像）
    ("char_fallback", "char f(void){ return 300; }\nint main(void){ return f(); }\n", True),
    ("bool_fallback", "_Bool f(void){ return 5; }\nint main(void){ return f(); }\n", True),
    ("global_use", "int g;\nint f(void){ return 3; }\nint main(void){ g = f(); return g; }\n", True),
    # M3-06c 算术组：+ - * / % 与嵌套，全字面量（含乘法两侧都是字面量）
    ("arith_add", "int f(void){ return 1+2; }\nint main(void){ return f(); }\n", True),
    ("arith_sub", "int f(void){ return 10-3; }\nint main(void){ return f(); }\n", True),
    ("arith_mul", "int f(void){ return 6*7; }\nint main(void){ return f(); }\n", True),
    ("arith_div", "int f(void){ return 100/7; }\nint main(void){ return f(); }\n", True),
    ("arith_mod", "int f(void){ return 100%7; }\nint main(void){ return f(); }\n", True),
    ("arith_nest", "int f(void){ return 1+2*3; }\nint main(void){ return f(); }\n", True),
    ("arith_deep", "int f(void){ return (10-3)*(2+2); }\nint main(void){ return f(); }\n", True),
    # M3-06c 登记为回退（x*4 旧路径走强度削减）；F3-a 第九片镜像削减后改判启用
    ("arith_mul_var", "int x=3;\nint f(void){ return x*4; }\nint main(void){ return f(); }\n", True),
    # M3-06c 比较与一元组
    ("cmp_lt", "int f(void){ return 1<2; }\nint main(void){ return f(); }\n", True),
    ("cmp_le", "int f(void){ return 2<=2; }\nint main(void){ return f(); }\n", True),
    ("cmp_gt", "int f(void){ return 1>2; }\nint main(void){ return f(); }\n", True),
    ("cmp_ge", "int f(void){ return 2>=2; }\nint main(void){ return f(); }\n", True),
    ("cmp_eq", "int f(void){ return 3==3; }\nint main(void){ return f(); }\n", True),
    ("cmp_ne", "int f(void){ return 3!=3; }\nint main(void){ return f(); }\n", True),
    ("un_neg", "int f(void){ return -5; }\nint main(void){ return f(); }\n", True),
    ("un_lnot", "int f(void){ return !0; }\nint main(void){ return f(); }\n", True),
    ("un_bnot", "int f(void){ return ~0; }\nint main(void){ return f(); }\n", True),
    ("cmp_in_arith", "int f(void){ return (1<2)+(3>4); }\nint main(void){ return f(); }\n", True),
    ("lnot_of_cmp", "int f(void){ return !(1<2); }\nint main(void){ return f(); }\n", True),
    # F3-a 第九片：右侧 4 是一侧字面量、左侧是表达式——旧路径同样走削减，改判启用
    ("mul_literal_one_side", "int f(void){ return (2+3)*4; }\nint main(void){ return f(); }\n", True),
    # M3-06c 转换组
    ("cast_int", "int f(void){ return (int)5; }\nint main(void){ return f(); }\n", True),
    ("cast_long", "int f(void){ return (long)5; }\nint main(void){ return f(); }\n", True),
    ("cast_short", "int f(void){ return (short)5; }\nint main(void){ return f(); }\n", True),
    ("cast_unsigned", "int f(void){ return (unsigned)7; }\nint main(void){ return f(); }\n", True),
    ("cast_char_300", "int f(void){ return (char)300; }\nint main(void){ return f(); }\n", True),
    ("cast_char_small", "int f(void){ return (char)5; }\nint main(void){ return f(); }\n", True),
    ("cast_of_arith", "int f(void){ return (int)(1+2); }\nint main(void){ return f(); }\n", True),
    ("cast_of_cmp", "int f(void){ return (char)(1<2); }\nint main(void){ return f(); }\n", True),
    ("cast_nested", "int f(void){ return (int)(char)300 + 1; }\nint main(void){ return f(); }\n", True),
    ("cast_double_fallback", "int f(void){ return (int)(double)5; }\nint main(void){ return f(); }\n", True),
    # M3-06c 访存组
    ("mem_global_scalar", "int g;\nint f(void){ return g; }\nint main(void){ return f(); }\n", True),
    ("mem_deref_ptr", "int *p;\nint f(void){ return *p; }\nint main(void){ return f(); }\n", True),
    ("mem_array_index", "int a[3];\nint f(void){ return a[1]; }\nint main(void){ return f(); }\n", True),
    ("mem_member_arrow", "struct S { int x; };\nstruct S *ps;\nint f(void){ return ps->x; }\nint main(void){ return f(); }\n", True),
    ("mem_mixed", "int g; int a[3]; struct S { int x; }; struct S *ps;\n"
                  "int f(void){ return g + a[2] + ps->x; }\nint main(void){ return f(); }\n", True),
    # 局部声明的旧回退登记已由 F2-b 第二片改判，等价源文见 decl_local_ret
    # M3-06d / F2-b 第一片：形参赋值 + return 同一变量
    ("assign_ret_param", "int f(int x){ x = 5; return x; }\nint main(void){ return f(1); }\n", True),
    ("assign_ret_zero", "int f(int x){ x = 0; return x; }\nint main(void){ return f(9); }\n", True),
    ("assign_ret_multi_fn", "int a(int x){ x=1; return x; }\nint b(int y){ y=2; return y; }\n"
                            "int main(void){ return a(0)*10 + b(0); }\n", True),
    # F3-a 第十片 CHAR-BOOL 改判启用（char 形参落栈 LB/LBU、赋值 SB）
    ("assign_ret_char", "int f(char c){ c = 5; return c; }\nint main(void){ return f(1); }\n", True),
    # F2-b 第二片：局部声明 + 多语句体（旧 mem_local_fallback 随本片改判为启用）
    ("decl_local_ret", "int f(void){ int x=5; return x; }\nint main(void){ return f(); }\n", True),
    ("decl_two_locals", "int f(void){ int x=1; int y=2; return x+y; }\n"
                        "int main(void){ return f(); }\n", True),
    ("decl_local_expr", "int f(void){ int x=2; return x-1; }\nint main(void){ return f(); }\n", True),
    # F3-a 第九片改判启用（x*3 走削减）
    ("decl_mul_literal", "int f(void){ int x=2; return x*3+1; }\n"
                         "int main(void){ return f(); }\n", True),
    # F3-a 第十片 CHAR-BOOL 改判启用
    ("decl_char", "int f(void){ char d=5; return d; }\nint main(void){ return f(); }\n", True),
    ("decl_nonconst_init_fallback", "int f(int a){ int x=a; return x; }\nint main(void){ return f(1); }\n", True),
    # F2-b 第三片：标量调用（快速实参通道：直接命名函数、实参≤8、形参全 int、返回 int；变参被调方自 W2.2-S4 起放行、走慢路径）
    ("call_ret_only", "int g(void){ return 7; }\nint f(void){ return g(); }\n"
                      "int main(void){ return f(); }\n", True),
    ("call_arg_literal", "int id(int a){ return a; }\nint f(void){ return id(5); }\n"
                         "int main(void){ return f(); }\n", True),
    ("call_arg_local", "int id(int a){ return a; }\nint f(void){ int x=5; return id(x); }\n"
                       "int main(void){ return f(); }\n", True),
    ("call_arg_param", "int id(int a){ return a; }\nint f(int a){ return id(a); }\n"
                       "int main(void){ return f(3); }\n", True),
    ("call_two_args", "int add(int a, int b){ return a+b; }\n"
                      "int f(void){ int x=1; return add(x, 2); }\n"
                      "int main(void){ return f(); }\n", True),
    # W2.2-S4 改判启用（变参调用：被调方只有原型、带变参实参；发射器强制慢路径并布置参数块基址 t6）。
    # 值的验证在 tests/hir_variadic_call.py（24 种出现位置，VM 实跑三列）；这里只钉「走 IR 路径 + 两轨逐字节相同」。
    ("call_variadic", "int v(int a, ...);\nint f(void){ return v(1, 2); }\n"
                      "int main(void){ return f(); }\n", True),
    # W2.2-S10 改判启用：函数指针变量裸名调用（via_var）走间接通道（H_CALL sub=1）
    ("call_fptr_fallback", "int (*p)(void);\nint f(void){ return p(); }\n"
                           "int main(void){ return f(); }\n", True),
    # F3-a 第十片 CHAR-BOOL 改判启用（char 返回走 mod 243，call 不走 A0_DIRECT）
    ("call_char_ret", "char c(void){ return 5; }\nint f(void){ return c(); }\n"
                     "int main(void){ return f(); }\n", True),
    ("call_nested_arg_fallback", "int id(int a){ return a; }\nint f(void){ return id(id(3)); }\n"
                                 "int main(void){ return f(); }\n", True),
    ("call_in_bin_fallback", "int g(void){ return 3; }\nint f(void){ return 1+g(); }\n"
                             "int main(void){ return f(); }\n", True),
    # F3-a 第一片：if 语句树 + 条件分支降级
    ("if_no_else", "int f(int x){ if (x) return 1; return 2; }\n"
                   "int main(void){ return f(1); }\n", True),
    ("if_else", "int f(int x){ if (x) return 1; else return 2; }\n"
                "int main(void){ return f(0); }\n", True),
    ("if_cmp", "int f(int a, int b){ if (a < b) return 1; return 0; }\n"
               "int main(void){ return f(1,2); }\n", True),
    ("if_braced_else", "int f(int a, int b){ if (a >= b) { return 1; } else { return 0; } }\n"
                       "int main(void){ return f(2,1); }\n", True),
    ("if_decl_fallback", "int f(int x){ if (x) { int y = 1; return y; } return 2; }\n"
                         "int main(void){ return f(1); }\n", True),
    ("if_call_cond_fallback", "int g(void){ return 1; }\n"
                              "int f(void){ if (g()) return 1; return 2; }\n"
                              "int main(void){ return f(); }\n", True),
    ("if_else_tail_fallback", "int f(int x){ if (x) return 1; else return 2; return 3; }\n"
                              "int main(void){ return f(1); }\n", True),
    # F3-a 第二片：while / do-while 与 break / continue
    ("while_ret", "int f(int x){ while (x) return 1; return 2; }\n"
                  "int main(void){ return f(0); }\n", True),
    ("while_break", "int f(int x){ while (x) break; return 5; }\n"
                    "int main(void){ return f(0); }\n", True),
    ("while_continue", "int f(int x){ while (x) continue; return 5; }\n"
                       "int main(void){ return f(0); }\n", True),
    ("do_ret", "int f(int x){ do return 1; while (x); return 2; }\n"
               "int main(void){ return f(0); }\n", True),
    ("do_cmp", "int f(int a, int b){ do return 1; while (a < b); return 0; }\n"
               "int main(void){ return f(1,2); }\n", True),
    ("do_break", "int f(int x){ do break; while (x); return 7; }\n"
                 "int main(void){ return f(0); }\n", True),
    ("while_decl_body_fallback", "int f(int x){ while (x) { int y = 1; return y; } return 2; }\n"
                                  "int main(void){ return f(0); }\n", True),
    ("while_call_cond_fallback", "int g(void){ return 1; }\n"
                                  "int f(void){ while (g()) return 1; return 2; }\n"
                                  "int main(void){ return f(); }\n", True),
    ("while_assign_fallback", "int f(int x){ while (x) x = x - 1; return x; }\n"
                               "int main(void){ return f(0); }\n", True),
    ("for_fallback", "int f(int x){ for (; x ; ) return 1; return 2; }\n"
                     "int main(void){ return f(0); }\n", True),
    # F3-a 第三片：通用标量语句树（多语句 / 声明 / 赋值 / 表达式语句 / 嵌套控制）
    ("tree_multi_decl", "int f(int a, int b){ int s = a + b; int t = s + 1; return t; }\n"
                        "int main(void){ return f(1,2); }\n", True),
    ("tree_assign_expr", "int f(int a){ int x; x = a + 1; return x; }\n"
                         "int main(void){ return f(3); }\n", True),
    ("tree_if_assign", "int f(int a){ int x = 0; if (a) x = 1; return x; }\n"
                       "int main(void){ return f(1); }\n", True),
    ("tree_if_else_assign", "int f(int a){ int x = 0; if (a) { x = 1; } else { x = 2; } return x; }\n"
                            "int main(void){ return f(0); }\n", True),
    ("tree_while_assign", "int f(int a){ while (a > 0) a = a - 1; return a; }\n"
                          "int main(void){ return f(3); }\n", True),
    ("tree_self_var", "int f(int a, int b){ int x = a; x = x + b; return x; }\n"
                      "int main(void){ return f(1,2); }\n", True),
    ("tree_assign_call", "int g(void){ return 3; }\nint f(void){ int x; x = g(); return x; }\n"
                         "int main(void){ return f(); }\n", True),
    ("tree_expr_call", "int g(void){ return 3; }\nint f(void){ g(); return 1; }\n"
                       "int main(void){ return f(); }\n", True),
    ("tree_nested", "int f(int a){ int s = 0; while (a > 0) { if (a) s = s + a; a = a - 1; } return s; }\n"
                    "int main(void){ return f(3); }\n", True),
    # DEF-HIR-STALE-01（④）：x = x * 2 随 hir_self_update_ok 收 * 放行（乘法链削减两侧
    # 同判据选路，字节已同），原名 fallback 改登记启用。
    ("tree_mul_self_fallback", "int f(int a){ int x = a; x = x * 2; return x; }\n"
                               "int main(void){ return f(1); }\n", True),
    # DEF-HIR-BIGADD-01（③，2026-12-18）：x = x ± 越界常量（|c| > 1093）的常驻目标。
    # 修复前判据按 |c|≤1093 拒（红=资格断言）；发射器同时缺「越界常量原地加」路径
    # （掉通用存储多一至两次搬运）。修后判据放行任意 leaf-ok 常量、发射器镜像旧路径
    # 的 x=x op y 原地加（常量池装载 + 就地 ADD/SUB），两轨逐字节相同。
    ("selfadd_bigconst", "int f(int x){ x = x + 100000; return x; }\n"
                         "int main(void){ return f(1); }\n", True),
    ("selfsub_bigconst", "int f(int x){ x = x - 100000; return x; }\n"
                         "int main(void){ return f(200000); }\n", True),
    ("selfadd_bigconst_computed", "int f(int x){ x = x + 100000; x = x - 99999; return x; }\n"
                                  "int main(void){ return f(7); }\n", True),
    # DEF-HIR-STALE-01（④）五条陈旧规则放宽的红锁（审计实测声称的依赖已不存在；锁例验证
    # 放行后两轨真的逐字节相同——这是对「陈旧」结论的实证，不只是登记翻转）：
    ("compound_mul", "int f(int x){ x *= 3; return x; }\nint main(void){ return f(4); }\n", True),
    ("compound_div", "int f(int x){ x /= 2; return x; }\nint main(void){ return f(9); }\n", True),
    ("compound_mod", "int f(int x){ x %= 5; return x; }\nint main(void){ return f(17); }\n", True),
    ("assign_call_rhs_self", "int g(int a){ return a + 1; }\nint f(int x){ x = g(x); return x; }\n"
                             "int main(void){ return f(1); }\n", True),
    ("assign_neg_self", "int f(int x){ x = -x; return x; }\nint main(void){ return f(7); }\n", True),
    ("assign_other_first_self", "int f(int x, int y){ x = y + x; return x; }\n"
                                "int main(void){ return f(2,3); }\n", True),
    ("mul_zero_left", "int f(int x){ return 0 * x; }\nint main(void){ return f(5); }\n", True),
    ("mul_both_literal", "int f(void){ return 3 * 4; }\nint main(void){ return f(); }\n", True),
    ("incdec_dot_local", "struct S { int n; };\nint f(void){ struct S s; s.n = 5; s.n++; return s.n; }\n"
                         "int main(void){ return f(); }\n", True),
    ("incdec_dot_local_pre", "struct S { int n; };\nint f(void){ struct S s; s.n = 5; ++s.n; return s.n; }\n"
                             "int main(void){ return f(); }\n", True),
    ("char_incdec_local", "int f(void){ char c = 5; c++; return c; }\nint main(void){ return f(); }\n", True),
    ("char_incdec_wrap", "int f(void){ char c = 120; c++; c++; return c; }\nint main(void){ return f(); }\n", True),
    # T0c-2 片 1（值位置 ++/--，2026-12-18）**实测裁决**：语句级解糖到不了字节恒等——
    # 常驻目标序列数可对齐，但旧路径把旧/新值留在 tacq 寄存器里直接作返回值
    # RFC-M4-03（2026-12-19）落定：H_INCDEC 值节点（HirOp 41 种）——a=左值地址、
    # sub=1 前置/2 后置、u.slot=±1、发射器 = hr_emit_incdec_val（语句位置同一序列
    # + 结果寄存器：post=oldv / pre=r）；条件位随之消解。原登记 False 的四例翻 True。
    ("valpos_postinc_decl", "int f(int a){ int b = (a++); return b*10 + a; }\n"
                            "int main(void){ return f(5); }\n", True),
    ("valpos_preinc_decl", "int f(int a){ int c = (++a); return c*10 + a; }\n"
                           "int main(void){ return f(5); }\n", True),
    ("valpos_postinc_assign", "int f(int a){ int x; x = (a++); return x*10 + a; }\n"
                              "int main(void){ return f(7); }\n", True),
    ("valpos_predec_assign", "int f(int a){ int x; x = (--a); return x*10 + a; }\n"
                             "int main(void){ return f(3); }\n", True),
    # 条件位（RFC §三）：副作用嵌在 cond 的 while 形态
    ("valpos_postinc_cond", "int f(void){ int i = 0; int s = 0; while ((i++) < 4) s = s + i; return s; }\n"
                            "int main(void){ return f(); }\n", True),
    # test66 小批（2026-12-19）：值位置复合赋值（解析器解糖的自引用赋值
    # n->r->l==n->l）→ H_BIN sub=-3/-4 双纪律（raw=就地更新返左值寄存器；
    # value=raw）。四形态：赋值 RHS / 全局左值 / 嵌套复合 / 解引用-调用左值
    # （__cmpd 槽通道：地址一次，读旧值/更新/存回都经槽）。红锁先行：未接时判据拒。
    ("cmpnd_val_assign", "int f(void){ int x = 1; int r; r = (x += 5); return r; }\n"
                         "int main(void){ return f(); }\n", True),
    ("cmpnd_val_global", "int x;\n"
                         "int f(void){ int q; q = (x += 7); return q; }\n"
                         "int main(void){ return f(); }\n", True),
    ("cmpnd_val_nested", "int f(void){ int k = 0; int s = 0; s += (k += 10); return s + k; }\n"
                         "int main(void){ return f(); }\n", True),
    ("cmpnd_val_deref", "int x;\n"
                        "int *getpv(void) { return &x; }\n"
                        "int f(void){ int r; r = (*(getpv()) += 5); return r; }\n"
                        "int main(void){ return f(); }\n", True),
    # 值位置复合赋值矩阵（2026-12-20，cc.c 发射器小批 ①；tmp/ 下三方对拍探针跑绿后钉入）：
    # hr_emit_compound_raw 此前按 cv0–cv3 四形态手写指令序列，红锁核出三处语义错——
    #   DEF-HIR-CVAL-DEREF-01  `(*p += …)`（p 是指针变量）的 a 是 H_LOCAL 值节点，被当成变量
    #     左值就地更新指针 p 本身（判据 = u.slot：变量左值 0，非平凡左值 ≥1）；
    #   DEF-HIR-CVAL-CONST-01  全局 / 解引用左值对 -= 的常量 rhs 先取负再发 SUB（g -= 3 算成 g + 3）；
    #   DEF-HIR-CVAL-PTR-01    指针对象的左值（p += 1、*pp += 1）裸加不缩放（应按 pointee ×9）。
    # 发射器改为旧路径 eval_store 的决策树镜像（捷径面 = 寄存器常驻变量 × 非指针；其余走通用
    # 路径：合成 H_BIN 交给表达式发射器）。判据 = 两轨 .trvo 逐字节相同 + f 是否走 IR 路径；
    # 行尾 exit = 手算期望（旧路径与 IR 路径的 VM 运行在探针里都核过）。
    ("loc_reg_sub", "int f(void){ int x = 9; int r; r = (x -= 3); return r + x; }\n"
                   "int main(void){ return f(); }\n", True),   # exit 12
    ("loc_spill_sub", "int use(int *q){ return *q; }\n"
                     "int f(void){ int x = 9; int t = use(&x); int r; r = (x -= 3); return r + x; }\n"
                     "int main(void){ return f(); }\n", True),   # exit 12
    ("param_sub", "int f(int x){ int r; r = (x -= 3); return r + x; }\n"
                 "int main(void){ return f(9); }\n", True),   # exit 12
    ("glob_sub", "int g = 9;\n"
                "int f(void){ int r; r = (g -= 3); return r + g; }\n"
                "int main(void){ return f(); }\n", True),   # exit 12
    ("glob_sub_big", "int g = 900;\n"
                    "int f(void){ int r; r = (g -= 5000); return r % 97; }\n"
                    "int main(void){ return f(); }\n", True),   # exit 230
    ("glob_sub_neg", "int g = 9;\n"
                    "int f(void){ int r; r = (g -= -3); return r + g; }\n"
                    "int main(void){ return f(); }\n", True),   # exit 24
    ("loc_char_sub", "int f(void){ char c = 65; char *p = &c; int r; r = (*p -= 3); return r; }\n"
                    "int main(void){ return f(); }\n", True),   # exit 62
    ("glob_char_sub", "char gc = 65;\n"
                     "int f(void){ int r; r = (gc -= 3); return r; }\n"
                     "int main(void){ return f(); }\n", False),   # exit 62（回退对照）
    ("deref_loc_sub", "int f(void){ int x = 9; int *p = &x; int r; r = (*p -= 3); return r + x; }\n"
                     "int main(void){ return f(); }\n", True),   # exit 12
    ("deref_loc_sub_big", "int f(void){ int x = 900; int *p = &x; int r; r = (*p -= 5000); return r % 97; }\n"
                         "int main(void){ return f(); }\n", True),   # exit 230
    ("deref_loc_sub_neg", "int f(void){ int x = 9; int *p = &x; int r; r = (*p -= -3); return r + x; }\n"
                         "int main(void){ return f(); }\n", True),   # exit 24
    ("deref_spill_sub", "int use(int *q){ return *q; }\n"
                       "int f(void){ int x = 9; int *p = &x; int t = use(&p); int r; r = (*p -= 3); return r + x; }\n"
                       "int main(void){ return f(); }\n", True),   # exit 12
    ("deref_param_sub", "int f(int *r){ int t; t = (*r -= 3); return t; }\n"
                       "int main(void){ int x = 9; return f(&x); }\n", True),   # exit 6
    ("deref_glob_sub", "int g1 = 40; int *gp;\n"
                      "int f(void){ int r; r = (*gp -= 3); return r + g1; }\n"
                      "int main(void){ int x = 50; gp = &x; return f(); }\n", True),   # exit 87
    ("deref_call_sub", "int x;\n"
                      "int *getpv(void) { return &x; }\n"
                      "int f(void){ int r; x = 9; r = (*getpv() -= 3); return r; }\n"
                      "int main(void){ return f(); }\n", True),   # exit 6
    ("glob_add", "int g = 1;\n"
                "int f(void){ int r; r = (g += 2); return r + g; }\n"
                "int main(void){ return f(); }\n", True),   # exit 6
    ("glob_add_big", "int g = 1;\n"
                    "int f(void){ int r; r = (g += 5000); return g % 100; }\n"
                    "int main(void){ return f(); }\n", True),   # exit 1
    ("glob_ptr_add", "int a[4]; int *gp;\n"
                    "int f(void){ int r; r = (int)(gp += 1); return r - (int)a; }\n"
                    "int main(void){ gp = a; return f(); }\n", True),   # exit 9
    ("glob_ptr_sub", "int a[4]; int *gp;\n"
                    "int f(void){ int r; gp += 2; r = (int)(gp -= 1); return r - (int)a; }\n"
                    "int main(void){ gp = a; return f(); }\n", True),   # exit 9
    ("index_add_const", "int f(void){ int a[4]; a[0] = 0; a[1] = 0; a[2] = 0; a[3] = 0; int r; r = (a[1] += 4); return r + a[1]; }\n"
                       "int main(void){ return f(); }\n", False),   # exit 8（回退对照）
    ("index_sub_var", "int f(int i){ int a[4]; a[0] = 9; a[1] = 9; a[2] = 9; a[3] = 9; int k = 4; int r; r = (a[i] -= k); return r + a[1]; }\n"
                     "int main(void){ return f(1); }\n", False),   # exit 10（回退对照）
    ("member_sub", "struct S { int a; int b; };\n"
                  "int f(void){ struct S s; s.a = 9; s.b = 9; int r; r = (s.b -= 4); return r + s.b; }\n"
                  "int main(void){ return f(); }\n", False),   # exit 10（回退对照）
    ("deref_deref_add", "int f(void){ int x = 1; int *q = &x; int **pp = &q; int r; r = (**pp += 2); return r + x; }\n"
                       "int main(void){ return f(); }\n", True),   # exit 6
    ("deref_rhs_sub", "int f(void){ int x = 9; int y = 4; int *p = &x; int r; r = (*p -= y); return r + x; }\n"
                     "int main(void){ return f(); }\n", True),   # exit 10
    ("deref_glob_rhs_sub", "int g = 9; int y = 4;\n"
                          "int f(void){ int r; r = (g -= y); return r + g; }\n"
                          "int main(void){ return f(); }\n", True),   # exit 10
    ("loc_reg_add_var", "int f(void){ int x = 1; int y = 5; int r; r = (x += y); return r + x; }\n"
                       "int main(void){ return f(); }\n", True),   # exit 12
    ("loc_reg_sub_var", "int f(void){ int x = 1; int y = 5; int r; r = (x -= y); return r + x; }\n"
                       "int main(void){ return f(); }\n", True),   # exit 248
    ("loc_reg_add_big", "int f(void){ int x = 1; int r; r = (x += 5000); return r % 97; }\n"
                       "int main(void){ return f(); }\n", True),   # exit 54
    ("glob_add_nest", "int g = 1;\n"
                     "int f(void){ int h = 10; int r; r = (g += 2) + h; return r; }\n"
                     "int main(void){ return f(); }\n", True),   # exit 13
    ("glob_sub_nest", "int g = 9;\n"
                     "int f(void){ int h = 4; int r; r = (g -= h) + h; return r; }\n"
                     "int main(void){ return f(); }\n", True),   # exit 9
    ("deref_add_nest", "int f(void){ int x = 1; int y = 5; int *p = &x; int r; r = (*p += 2) + y; return r; }\n"
                      "int main(void){ return f(); }\n", True),   # exit 8
    ("deref_sub_nest", "int f(void){ int x = 9; int y = 5; int *p = &x; int r; r = (*p -= 3) + y; return r; }\n"
                      "int main(void){ return f(); }\n", True),   # exit 11
    ("glob_add_as_arg", "int id(int v){ return v; }\n"
                       "int g = 1;\n"
                       "int f(void){ int r; r = id(g += 2); return r + g; }\n"
                       "int main(void){ return f(); }\n", True),   # exit 6
    ("loc_ptr_add", "int f(void){ int a[4]; int *p = a; int r; r = (int)(p += 1); return r - (int)a; }\n"
                   "int main(void){ return f(); }\n", True),   # exit 9
    ("loc_ptr_add_var", "int f(int k){ int a[4]; int *p = a; int r; r = (int)(p += k); return r - (int)a; }\n"
                       "int main(void){ return f(2); }\n", True),   # exit 18
    ("param_ptr_sub", "int f(int *p){ int a[4]; int r; p = a; r = (int)(p -= 1); return (int)a - r; }\n"
                     "int main(void){ return f(0); }\n", True),   # exit 9
    ("glob_ptr_add_var", "int a[4]; int *gp;\n"
                        "int f(int k){ int r; r = (int)(gp += k); return r - (int)a; }\n"
                        "int main(void){ gp = a; return f(3); }\n", True),   # exit 27
    ("deref_ptr_add", "int f(void){ int a[4]; int *q = a; int **pp = &q; int r; r = (int)(*pp += 1); return r - (int)a; }\n"
                     "int main(void){ return f(); }\n", True),   # exit 9
    ("glob_char_ptr_add", "char gc; char *gp;\n"
                         "int f(void){ int r; r = (*gp += 2); return r + gc; }\n"
                         "int main(void){ gc = 60; gp = &gc; return f(); }\n", True),   # exit 124
    # sret 函数的聚合返回矩阵（2026-12-20，cc.c 发射器小批 ②）：DEF-HIR-RET-SRET-CALL-01——
    # `return <按值返回聚合体的调用>;` 此前落进「调用直接 return」分支，直返被调方暂存缓冲（已死帧）
    # 的 a0，本函数从未往调用方给的返回缓冲（__sretptr）拷贝；旧路径 = 取缓冲指针 → 调用 →
    # copy_words(缓冲 ← 被调方缓冲) → a0 = 缓冲。H_S_RETURN 发射器改为镜像旧分支序（sret 聚合返回
    # 先于调用直返），hr_emit_sret_ret 增收 H_CALL 源。判据 = 两轨 .trvo 逐字节相同 + f 走 IR 路径；
    # 行尾 exit = 手算期望（旧路径与 IR 路径的 VM 运行在探针里都核过）。
    ("sret_local", "struct V { int x; int y; };\n"
                  "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                  "struct V f(int k){ struct V v; v.x = k; v.y = k + 1; return v; }\n"
                  "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),   # exit 56
    ("sret_call_chain", "struct V { int x; int y; };\n"
                       "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                       "struct V f(int k){ return mk(k, k + 1); }\n"
                       "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),   # exit 56
    ("sret_call_passthru", "struct V { int x; int y; };\n"
                          "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                          "struct V id(struct V v){ return v; }\n"
                          "struct V f(int k){ struct V v; v.x = k; v.y = k + 1; return id(v); }\n"
                          "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),   # exit 56
    ("sret_call_zero_arg", "struct V { int x; int y; };\n"
                          "struct V z(void){ struct V v; v.x = 9; v.y = 1; return v; }\n"
                          "struct V f(void){ return z(); }\n"
                          "int main(void){ struct V r = f(); return r.x * 10 + r.y; }\n", True),   # exit 91
    ("sret_call_arg_expr", "struct V { int x; int y; };\n"
                          "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                          "struct V f(int k){ return mk(k * 2, k + 3); }\n"
                          "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),   # exit 108
    ("sret_call_recv", "struct V { int x; int y; };\n"
                      "struct B { int n; };\n"
                      "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                      "struct V bmake(struct B *b, int k){ return mk(b->n + k, k); }\n"
                      "struct V f(struct B *b){ return bmake(b, 5); }\n"
                      "int main(void){ struct B b; b.n = 2; struct V r = f(&b); return r.x * 10 + r.y; }\n", True),   # exit 75
    ("sret_call_big", "struct W { int a; int b; int c; };\n"
                     "struct W mk3(int k){ struct W w; w.a = k; w.b = k + 1; w.c = k + 2; return w; }\n"
                     "struct W f(int k){ return mk3(k); }\n"
                     "int main(void){ struct W r = f(4); return r.a * 100 + r.b * 10 + r.c; }\n", True),   # exit 200
    ("sret_call_after_stmt", "struct V { int x; int y; };\n"
                            "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                            "int g = 0;\n"
                            "struct V f(int k){ g = g + 1; return mk(k, g); }\n"
                            "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),   # exit 51
    ("sret_call_nested", "struct V { int x; int y; };\n"
                        "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                        "int first(struct V v){ return v.x; }\n"
                        "struct V f(int k){ return mk(first(mk(k, 0)) + 1, k); }\n"
                        "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),   # exit 65
    ("sret_call_twice", "struct V { int x; int y; };\n"
                       "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                       "struct V f(int k){ struct V a; a = mk(k, 0); return mk(a.x + 1, k); }\n"
                       "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),   # exit 65
    ("sret_global", "struct V { int x; int y; };\n"
                   "struct V g;\n"
                   "struct V f(void){ return g; }\n"
                   "int main(void){ g.x = 7; g.y = 2; struct V r = f(); return r.x * 10 + r.y; }\n", False),   # exit 72（回退对照）
    ("sret_deref", "struct V { int x; int y; };\n"
                  "struct V f(struct V *p){ return *p; }\n"
                  "int main(void){ struct V v; v.x = 7; v.y = 2; struct V r = f(&v); return r.x * 10 + r.y; }\n", False),   # exit 72（回退对照）
    # W2.2-S11 改判启用：聚合体成员值（record field）进 IR——sret 返回的聚合成员走 H_MEMBER
    # 地址（hr_emit_sret_ret 接 H_MEMBER）；两轨逐字节相同。exit 72（7*10+2）
    ("sret_member", "struct V { int x; int y; };\n"
                   "struct O { struct V v; int z; };\n"
                   "struct V f(struct O *o){ return o->v; }\n"
                   "int main(void){ struct O o; o.v.x = 7; o.v.y = 2; o.z = 9; struct V r = f(&o); return r.x * 10 + r.y; }\n", True),
    ("sret_member_dot", "struct V { int x; int y; };\n"
                       "struct O { struct V v; int z; };\n"
                       "struct V f(void){ struct O o; o.v.x = 7; o.v.y = 2; o.z = 9; return o.v; }\n"
                       "int main(void){ struct V r = f(); return r.x * 10 + r.y; }\n", True),
    ("sret_compound", "struct V { int x; int y; };\n"
                     "struct V f(int k){ return (struct V){k, k + 1}; }\n"
                     "int main(void){ struct V r = f(5); return r.x * 10 + r.y; }\n", True),    # exit 56（S22 复合字面量 sret 返回改判启用）
    ("sret_scalar_ret", "struct V { int x; int y; };\n"
                       "struct V mk(int a, int b){ struct V v; v.x = a; v.y = b; return v; }\n"
                       "int f(int k){ struct V v = mk(k, k + 1); return v.x * 10 + v.y; }\n"
                       "int main(void){ return f(5); }\n", True),   # exit 56
    # F3-a 第十片 CHAR-BOOL 改判启用（char 局部声明 + 读 + 运算）
    ("tree_char_decl", "int f(int a){ char c = 1; return c + a; }\n"
                       "int main(void){ return f(1); }\n", True),
    ("tree_switch", "int f(int x){ switch (x) { case 1: return 1; } return 0; }\n"
                    "int main(void){ return f(1); }\n", True),
    ("switch_ret_default", "int f(int x){ switch (x) { case 1: return 1; case 2: return 2; default: return 0; } }\n"
                           "int main(void){ return f(1); }\n", True),
    ("switch_break", "int f(int x){ int y = 0; switch (x) { case 1: y = 1; break; default: y = 9; break; } return y; }\n"
                     "int main(void){ return f(1); }\n", True),
    ("switch_fallthrough", "int f(int x){ int y = 0; switch (x) { case 1: y = 1; default: y = y + 1; } return y; }\n"
                           "int main(void){ return f(1); }\n", True),
    ("switch_grouped_case", "int f(int x){ int y = 0; switch (x) { case 0: case 1: y = 5; break; } return y; }\n"
                            "int main(void){ return f(1); }\n", True),
    # DEF-HIR-NEGCASE-01（2026-12-18 X1-T0b-2 审计，红锁先行）：负 case 标签与折叠负常量
    # （case 2-3、枚举 N=-1）在 IR 路径丢符号位——生产侧 w.lo=(unsigned long long)numw
    # 只写低位、发射侧 (tri_wide)w.lo 零扩展回读，宿主列把 -1 当成 +2^64-1（case 落
    # default，运行结果与旧路径不同）。未修时本组两轨字节必不同。
    ("switch_neg_case", "int f(int x){ switch (x) { case -1: return 1; } return 0; }\n"
                        "int main(void){ return f(-1); }\n", True),
    ("switch_neg_case_default", "int f(int x){ switch (x) { case -1: return 1; default: return 2; } }\n"
                                "int main(void){ return f(5); }\n", True),
    ("switch_neg_case_folded", "int f(int x){ switch (x) { case 2-3: return 1; } return 0; }\n"
                               "int main(void){ return f(-1); }\n", True),
    # DEF-HIR-LEAFOK-01（② 后续微批，2026-12-18）：hir_leaf_ok 的负常量 / >2^63-1 回避闸
    # 放行——② 修复（hr_word_of/hr_wide_of）后发射器对任意 tri_wide 常量两轨同形，
    # 回避闸的 raison d'être 消失。浮点标记（TRV_FLT_MARK）仍拒（TRV-TEMP-FLOAT-GUARD）。
    ("enum_neg_const", "enum { N = -1 };\nint f(void){ return N; }\nint main(void){ return f(); }\n", True),
    ("enum_neg_decl_init", "enum { N = -1 };\nint f(void){ int y = N; return y; }\nint main(void){ return f(); }\n", True),
    ("call_arg_neg_const", "int id(int a){ return a; }\nint f(void){ return id(2-3); }\n"
                           "int main(void){ return f(); }\n", True),
    ("huge_const_ret", "int f(void){ return 10000000000000000000; }\n"
                       "int main(void){ return f(); }\n", True),
    ("switch_lead_stmt_fallback", "int f(int x){ switch (x) { x = x + 1; case 1: return 1; } return 0; }\n"
                                  "int main(void){ return f(1); }\n", False),
    ("for_decl", "int f(int n){ int s = 0; for (int i = 0; i < n; i = i + 1) s = s + i; return s; }\n"
                 "int main(void){ return f(3); }\n", True),
    ("for_expr_init", "int f(int n){ int s = 0; int i; for (i = 0; i < n; i = i + 1) { if (i) s = s + i; } return s; }\n"
                      "int main(void){ return f(3); }\n", True),
    ("for_infinite_break", "int f(int n){ int s = 0; for (;;) { break; } return s; }\n"
                           "int main(void){ return f(1); }\n", True),
    # F3-a-23 FOR-CONT 改判启用（撤 hir_has_own_cont 限制；持续 body 的 cont 标签在 DEF-FOR-ALIGN-01 后已镜像）
    ("for_continue_fallback", "int f(int n){ int s = 0; for (int i = 0; i < n; i = i + 1) { if (i) continue; s = s + 1; } return s; }\n"
                              "int main(void){ return f(2); }\n", True),
    ("for_continue_block", "int f(int n){ int s = 0; for (int i = 0; i < n; i = i + 1) { { if (i == 1) continue; } s = s + i; } return s; }\n"
                           "int main(void){ return f(3); }\n", True),
    ("for_continue_break_mix", "int f(int n){ int s = 0; for (int i = 0; i < n; i = i + 1) { if (i == 1) break; if (i == 2) continue; s = s + i; } return s; }\n"
                               "int main(void){ return f(4); }\n", True),
    ("for_continue_inner_while", "int f(int n){ int s = 0; for (int i = 0; i < n; i = i + 1) { int j = 0; while (j < i) { j = j + 1; if (j == 1) continue; s = s + 1; } if (i == 2) continue; s = s + i; } return s; }\n"
                                 "int main(void){ return f(4); }\n", True),
    ("for_continue_switch", "int f(int n){ int s = 0; for (int i = 0; i < n; i = i + 1) { switch (i) { case 0: continue; default: s = s + i; break; } s = s + 1; } return s; }\n"
                            "int main(void){ return f(4); }\n", True),
    ("for_call_cond_fallback", "int g(void){ return 1; }\n"
                               "int f(void){ for (; g(); ) return 1; return 0; }\n"
                               "int main(void){ return f(); }\n", True),
    # F3-a 第五片：指针标量（TY_PTR 与 int 同宽，按字搬运）。指针算术要按元素大小缩放、
    # 不在本片——回退用例把这条边界钉住（全局指针参与 + 此前会走 IR 并静默少乘元素大小）。
    ("ptr_param_ret", "int *f(int *p){ return p; }\nint main(void){ return 0; }\n", True),
    ("ptr_param_cmp", "int f(int *a, int *b){ return a == b; }\nint main(void){ return 0; }\n", True),
    ("ptr_local_assign_ret", "int *f(int *p){ int *q = p; return q; }\nint main(void){ return 0; }\n", True),
    ("ptr_local_assign_null", "int *f(void){ int *q = 0; return q; }\nint main(void){ return 0; }\n", True),
    ("ptr_arg_call", "int h(int *q){ return q == 0; }\n"
                     "int f(int *p){ return h(p); }\nint main(void){ return 0; }\n", True),
    ("ptr_deref_read", "int f(int *p){ return *p; }\nint main(void){ return 0; }\n", True),
    ("ptr_member_read", "struct S { int x; };\n"
                        "int f(struct S *p){ return p->x; }\nint main(void){ return 0; }\n", True),
    ("ptr_cast_same", "int *f(int *p){ return (int *)p; }\nint main(void){ return 0; }\n", True),
    ("ptr_arith_fallback", "int *f(int *p){ return p + 1; }\nint main(void){ return 0; }\n", True),
    ("ptr_global_arith_fallback", "int *g;\nint *f(void){ return g + 1; }\nint main(void){ return 0; }\n", True),
    # T0c-2 片 2a（语句位置指针 ++/--，2026-12-18）：H_S_EVAL 发射器已镜像 inc_step_add
    # 的 pointee 缩放（F3-a-18），缺判据放行（hir_incdec_stmt_ok 只认 TY_INT）。红锁先行。
    ("ptr_inc_stmt", "int f(int *p){ p++; return 0; }\nint main(void){ return 0; }\n", True),
    ("ptr_inc_stmt_step", "int a[3];\nint f(void){ int *p = a; p++; p++; *p = 7; return *p; }\n"
                          "int main(void){ return f(); }\n", True),
    # T0c-2 片 3（多级点号成员链，2026-12-18 重放）：h.a.id 点号链进值语境/赋值/取址
    # （test77 main 的真阻断面；五处协同点 = 三个判据 + hir_lvalue_addr + hr_lower 的
    # 链基址取址不取值）。红锁先行。
    ("member_chain_value", "struct I { int id; };\nstruct H { struct I a; struct I b; int s; };\n"
                           "int f(void){ struct H h; h.a.id=1; h.b.id=2; h.s=3; "
                           "int r = h.a.id + h.b.id + h.s; return r % 251; }\n"
                           "int main(void){ return f(); }\n", True),
    ("member_chain_callarg", "struct I { int id; };\nstruct H { struct I a; struct I b; int s; };\n"
                             "int acc(int x){ return x; }\n"
                             "int f(void){ struct H h; h.a.id=1; h.b.id=2; h.s=3; "
                             "return acc(h.a.id + h.b.id + h.s) % 251; }\n"
                             "int main(void){ return f(); }\n", True),
    # 聚合体 ABI 批 A（sret 被调侧，2026-12-19）：按值返回聚合体的函数进 HIR 双轨——
    # gen_func_hir 的 sret 序言（a0→__sretptr、abase=1）+ hirl_sret_walk + 按缓冲返回。
    # 红锁先行：未修时判据拒（fn f=0）；修后两轨逐字节相同（含调用侧取回）。
    ("sret_ret_direct", "struct P { int x; int y; };\n"
                        "struct P mk(int a){ struct P p; p.x = a; p.y = a + 1; return p; }\n"
                        "int f(void){ struct P p = mk(5); return p.x * 10 + p.y; }\n"
                        "int main(void){ return f(); }\n", True),
    ("sret_ret_copy", "struct P { int x; int y; };\n"
                      "struct P mk(int a){ struct P p; p.x = a; p.y = a + 1; return p; }\n"
                      "int f(void){ struct P q = mk(3); struct P r = q; return r.x + r.y; }\n"
                      "int main(void){ return f(); }\n", True),
    # 聚合体 ABI 批 C 改形（2026-12-19）：赋形 `r = call`（hir_agg_copy_rhs_ok 放行
    # 聚合返回调用作拷贝右值）→ H_S_COPY(H_FRAME(dst), CALL)；发射序与 legacy 两步
    # （目标地址先入临时、调用自带 CSAVE 暂存、copy_words 进目标）逐字节相同。
    # 红锁先行：未放行时 C 前端判据拒（fn f=0）；修后两轨逐字节相同。
    ("sret_call_assign", "struct P { int x; };\n"
                         "struct P mk(int a){ struct P p; p.x = a; return p; }\n"
                         "int f(void){ struct P r; r = mk(5); return r.x; }\n"
                         "int main(void){ return f(); }\n", True),
    # 聚合体 ABI 批 C（2026-12-19）：按值传参的局部聚合体实参——H_CALL 慢路径对聚合
    # 槽取址进 arg 块（镜像 legacy「struct 实参必须传地址」12105），被调 copy_words
    # 拷进本地副本。红锁先行：未放行时 C 前端判据拒。
    ("agg_byval_param", "struct P { int x; };\n"
                        "int take(struct P p){ return p.x; }\n"
                        "int f(void){ struct P q; q.x = 7; return take(q); }\n"
                        "int main(void){ return f(); }\n", True),
    # 聚合体 ABI 批 C（2026-12-19）：嵌套双暂存 `dot(mk(3), mk(7))`——两次聚合调用
    # 各占独立 sret 暂存（hirl_sret_walk/hir_sret_buf_walk 按 walk 序 SRET_BASE+k*size），
    # 物化 COPY 链 + 按值形参地址语义；两轨逐字节相同（cpp 双缓冲探针 38/38 同）。
    ("agg_nested_two_buf", "struct P { int x; int y; };\n"
                           "struct P mk(int a){ struct P p; p.x = a; p.y = a + 1; return p; }\n"
                           "int dot(struct P a, struct P b){ return a.x * 10 + b.y; }\n"
                           "int f(void){ return dot(mk(3), mk(7)); }\n"
                           "int main(void){ return f(); }\n", True),
    # X1-T1（2026-12-19）两红锁：C 文本形态的基类构造链与 this 上转——cast 实参/
    # cast 接收者走慢路径 staging（CONV NONE 直通），镜像 cpp 直出四文件的降级 C。
    ("inherit_base_ctor_chain", "struct B { int x; };\n"
     "void b_ctor(struct B *t, int v){ t->x = v; }\n"
     "struct D { struct B b; int y; };\n"
     "void d_ctor(struct D *t, int v){ b_ctor((struct B *)t, v); t->y = v + 1; }\n"
     "int f(void){ struct D d; d_ctor(&d, 5); return d.b.x * 10 + d.y; }\n"
     "int main(void){ return f(); }\n", True),
    ("inherit_this_upcast", "struct B { int x; };\n"
     "int b_get(struct B *t){ return t->x; }\n"
     "struct D { struct B b; int y; };\n"
     "int d_peek(struct D *t){ return b_get((struct B *)t) + t->y; }\n"
     "int main(void){ struct D d; d.b.x = 3; d.y = 4; return d_peek(&d); }\n", True),
    # T0c-2 片 2b（bin:ptr-arith，2026-12-18）：指针 ± 整数与指针差进 H_BIN（镜像
    # eval_bin 三分支：ptr±int 缩放右、int+ptr 缩放左、ptr-ptr 除以元素大小；缩放
    # 结果不落基址寄存器的临时规则同源）。红锁先行。
    ("ptr_add_const", "int a[3];\nint f(void){ int *p = a; int *q = p + 2; return q - p; }\n"
                      "int main(void){ return f(); }\n", True),
    ("ptr_sub_const", "int a[3];\nint f(void){ int *p = a + 2; int *q = p - 1; return q - a; }\n"
                      "int main(void){ return f(); }\n", True),
    ("ptr_diff", "int a[3];\nint f(void){ int *p = a; int *q = a + 2; return q - p; }\n"
                 "int main(void){ return f(); }\n", True),
    ("int_add_ptr", "int a[3];\nint f(void){ int *p = 2 + a; return *p; }\n"
                    "int main(void){ return f(); }\n", True),
    # F3-a-22 DEREF-WRITE 改判启用（解引用左值赋值进 IR；复合 `*p += 1` 仍回退，见下方对照）
    ("ptr_deref_write_fallback", "int f(int *p){ *p = 1; return 0; }\nint main(void){ return 0; }\n", True),
    # F3-a 第十二片 CALL-ARG-EXPR 改判启用（&局部 经 H_FRAME 发射）
    ("ptr_addr_local", "int *f(void){ int x = 0; return &x; }\nint main(void){ return 0; }\n", True),
    # F3-a-28 PTRINT-CAST 改判启用（整数 → 指针显式强转走 H_CONV_PTRINT 同宽搬运）
    ("ptr_cast_from_int_fallback", "int *f(int v){ return (int *)v; }\nint main(void){ return 0; }\n", True),
    # F3-a 第十片：char / _Bool 标量进双轨（窄化 mod 243、_Bool 归一 SLTU、类型化 SB/LB/LBU）
    ("char_param_ret", "char f(char c){ return c; }\nint main(void){ return f(1); }\n", True),
    ("char_cmp_if", "char f(char a, char b){ if (a < b) return a; return b; }\n"
                    "int main(void){ return f(1,2); }\n", True),
    ("char_local_assign", "char f(int x){ char c; c = 65; c = x; return c; }\n"
                          "int main(void){ return f(1); }\n", True),
    ("char_self_inc", "char f(char c){ c = c + 1; return c; }\nint main(void){ return f(1); }\n", True),
    ("char_cast", "int f(int x){ return (char)x; }\nint main(void){ return 0; }\n", True),
    ("char_cast_signed_fallback", "int f(int x){ return (signed char)x; }\nint main(void){ return 0; }\n", True),
    ("char_member_store", "struct S { char m; };\n"
                          "int f(struct S *p, int v){ p->m = v; return p->m; }\nint main(void){ return 0; }\n", True),
    ("bool_local_assign", "int f(int x){ _Bool b; b = x; return b; }\nint main(void){ return 0; }\n", True),
    ("bool_local_const", "int f(void){ _Bool b = 1; return b; }\nint main(void){ return 0; }\n", True),
    ("bool_global_assign", "_Bool g;\nint f(int v){ g = v; return 0; }\nint main(void){ return 0; }\n", True),
    ("bool_member_store", "struct S { _Bool m; };\n"
                          "int f(struct S *p, int v){ p->m = v; return 0; }\nint main(void){ return 0; }\n", True),
    ("bool_cast", "int f(int x){ return (_Bool)x; }\nint main(void){ return 0; }\n", True),
    ("bool_param_ret", "_Bool f(_Bool b){ return b; }\nint main(void){ return 0; }\n", True),
    # F3-a 第十三片：syscall 调用进慢路径（ECALL 直发）
    # syscall 需要原型（无原型时 call_ret_adt 为空 → 回退是既有语义）
    ("syscall_exit", "void exit(int code);\nint f(int x){ if (x) exit(134); return 0; }\nint main(void){ return f(0); }\n", True),
    ("syscall_exit_only", "void exit(int code);\nint f(void){ exit(134); return 0; }\nint main(void){ return 0; }\n", True),
    # F3-a 第十二片：一般调用实参（cast / bin / member / 取地址）走慢路径 + &local / &member
    ("call_arg_member", "struct S { int val; };\nint g(int x){ return x; }\n"
                        "int f(struct S *s){ return g(s->val); }\nint main(void){ return 0; }\n", True),
    ("call_arg_bin", "int g(int x){ return x; }\nint f(int a){ return g(a + 1); }\n"
                     "int main(void){ return 0; }\n", True),
    ("call_arg_cast", "struct S { int val; };\nint g(int *p, int x){ return x; }\n"
                      "int f(struct S *s, int v){ return g((int *)s, v); }\nint main(void){ return 0; }\n", True),
    ("call_arg_addr_member", "struct S { int val; };\nvoid g(int *p){ }\n"
                             "void f(struct S *s){ g(&s->val); }\nint main(void){ return 0; }\n", True),
    ("call_arg_addr_local", "void g(int *p){ }\nvoid f(void){ int x; g(&x); }\n"
                            "int main(void){ return 0; }\n", True),
    ("call_arg_addr_global", "int gv;\nvoid g(int *p){ }\nvoid f(void){ g(&gv); }\n"
                             "int main(void){ return 0; }\n", True),
    # F3-a 第十一片：void 返回的调用进快速通道（语句位置与 return 位置）
    ("void_call_stmt", "void g(void){ }\nvoid f(void){ g(); }\nint main(void){ return 0; }\n", True),
    ("void_call_args", "void g(int x){ }\nvoid f(int a){ g(a); g(1); }\nint main(void){ return 0; }\n", True),
    ("void_call_return", "void g(void){ }\nvoid f(void){ return g(); }\nint main(void){ return 0; }\n", True),
    ("void_call_nested_fallback", "int h(void){ return 1; }\nvoid g(void){ }\nvoid f(void){ g(); h(); }\n"
                                 "int main(void){ return 0; }\n", True),
    # 非标量字类型曾回退（short / long long 不在当时那一片）；W2.2-S1 字标量口径放宽后改判启用——
    # short / long 等与其余 9-tryte 整型同为一个字，两轨产物逐字节相同（形态矩阵在 hir_word_scalar）
    ("short_local_fallback", "int f(void){ short s = 1; return s; }\nint main(void){ return 0; }\n", True),
    ("long_local_fallback", "int f(void){ long x = 1; return x; }\nint main(void){ return 0; }\n", True),
    # F3-a 第六片：void 返回函数进双轨（旧路径的无值 return 发 ADDI 10,ZERO,0 + 尾声跳转）
    ("void_fn_return", "void f(void){ return; }\nint main(void){ return 0; }\n", True),
    ("void_fn_empty", "void f(void){ }\nint main(void){ return 0; }\n", True),
    ("void_fn_call_int", "int g(void){ return 1; }\nvoid f(void){ g(); return; }\n"
                         "int main(void){ return 0; }\n", True),
    ("void_fn_ptr_param", "void f(int *p){ return; }\nint main(void){ return 0; }\n", True),
    # F3-a 第十一片 VOID-CALL 改判启用（void 返回的调用进快速通道）
    ("void_fn_call_void", "void g(void){ }\nvoid f(void){ g(); return; }\n"
                          "int main(void){ return 0; }\n", True),
    # F3-a 第七片：成员左值（p->x / g.x）进双轨；局部结构体地址与复合赋值回退
    ("member_arrow_assign", "struct S { int x; };\n"
                            "int f(struct S *p){ p->x = 1; return p->x; }\nint main(void){ return 0; }\n", True),
    ("member_global_assign", "struct S { int x; };\nstruct S g;\n"
                              "int f(void){ g.x = 1; return g.x; }\nint main(void){ return 0; }\n", True),
    # F3-a-32 MEMBER-DOT-LOCAL 改判启用（局部结构体点号成员读/写走 H_FRAME 基址 + H_MEMBER 偏移）
    ("member_dot_local_fallback", "struct S { int x; };\n"
                                  "int f(void){ struct S s; s.x = 1; return s.x; }\nint main(void){ return 0; }\n", True),
    # F3-a 第二十片 SMALL-2：显式自赋值（两次求基址，与旧路径通用路径逐字节同形）改判启用；
    # 复合赋值（共享同一 N_MEMBER 节点，旧路径走地址只求一次的帧槽通道）仍回退。
    ("member_self_assign", "struct S { int x; };\n"
                           "int f(struct S *p){ p->x = p->x + 1; return 0; }\nint main(void){ return 0; }\n", True),
    ("member_self_this", "struct Counter { int val; };\n"
                         "void f(struct Counter *this_){ this_->val = (this_->val + 1); }\n"
                         "int main(void){ return 0; }\n", True),
    # W2.2-S9 改判启用（语句位置复合赋值走 __cmpd 地址一次通道，H_BIN 复合节点 -3/-4）。
    ("member_compound", "struct S { int x; };\n"
                        "int f(struct S *p){ p->x += 1; return 0; }\nint main(void){ return 0; }\n", True),
    # DEF-HIR-ASSIGN-HOLE-01（① 判据洞，2026-12-18 红锁）：成员复合赋值的排除闸此前只对
    # 「基址是变量名」生效——链式成员与调用基址判走 HIR 却字节不同（修复前探针实测：
    # HIRFN f 1 + 两轨 1351/1355、1089/1109）。修复后与 DEREF/INDEX 两支同口径无条件排除。
    # 前两例钉洞面；后两例钉本就安全的两支（点号基址非变量 / 局部点号链）防回归。
    # W2.2-S9：三处排除闸改为「复合形态须有 __cmpd 槽」并接地址一次通道——以上四例全部改判启用；
    # 仍回退的对照是 member_derefbased_compound_fallback（(*q).v 的点号基址是解引用，基址判据未收）。
    ("member_chain_compound",
     "struct N { struct N *next; int v; };\n"
     "struct N n2; struct N n1;\n"
     "int f(struct N *p){ p->next->v += 1; return n1.v; }\n"
     "int main(void){ n1.next = &n2; n2.v = 5; n1.v = 0; return f(&n1) * 10 + n2.v; }\n", True),
    ("member_callbase_compound",
     "struct S { int v; };\nstruct S gs;\n"
     "struct S *getp(void){ return &gs; }\n"
     "int f(void){ getp()->v += 5; return gs.v; }\n"
     "int main(void){ gs.v = 0; return f() * 10 + gs.v; }\n", True),
    ("member_derefbased_compound_fallback",
     "struct S { int v; };\n"
     "int f(struct S *q){ (*q).v += 2; return q->v; }\n"
     "int main(void){ struct S s; s.v = 0; return f(&s) * 10 + s.v; }\n", False),
    ("member_localchain_compound",
     "struct I { int v; };\nstruct O { struct I inner; int w; };\n"
     "int f(void){ struct O o; o.inner.v = 1; o.inner.v += 1; return o.inner.v; }\n"
     "int main(void){ return f(); }\n", True),
    # F3-a 第八片：全局标量/指针左值赋值（store_glob 路径）
    ("global_assign_int", "int g;\nint f(void){ g = 1; return g; }\nint main(void){ return 0; }\n", True),
    ("global_assign_var", "int g;\nint f(int x){ g = x; return g; }\nint main(void){ return 0; }\n", True),
    ("global_assign_ptr", "int *gp;\nint f(int *p){ gp = p; return 0; }\nint main(void){ return 0; }\n", True),
    ("global_assign_call", "int g;\nint h(void){ return 1; }\nint f(void){ g = h(); return g; }\n"
                           "int main(void){ return 0; }\n", True),
    # F3-a 第十片 CHAR-BOOL 改判启用（char 全局左值，store_glob 路径）
    ("global_assign_char", "char gc;\nint f(void){ gc = 1; return 0; }\nint main(void){ return 0; }\n", True),
    # 全局左值旧路径没有目标驱动快路径（只对局部变量生效）——g = g + 1 两边都走通用路径，
    # 实测逐字节相同，按启用登记。
    ("global_assign_self", "int g;\nint f(void){ g = g + 1; return g; }\nint main(void){ return 0; }\n", True),
    # F3-a 第九片：一侧字面量的乘法 —— 旧路径的强度削减（加法链）镜像
    ("mul_lit_var", "int f(int x){ return x * 3; }\nint main(void){ return 0; }\n", True),
    ("mul_lit_commute", "int f(int x){ return 3 * x; }\nint main(void){ return 0; }\n", True),
    ("mul_lit_neg", "int f(int x){ return x * -3; }\nint main(void){ return 0; }\n", True),
    ("mul_lit_big", "int f(int x){ return x * 10; }\nint main(void){ return 0; }\n", True),
    ("mul_lit_zero_fallback", "int f(int x){ return x * 0; }\nint main(void){ return 0; }\n", True),
    # DEF-HIR-STALE-01（④）：0/±1、双字面量、cost>12 的乘法两列都走通用 MUL（H_BIN 发射的
    # cost 条件与旧路径同判据选路），设计性回退撤除（MULLIT 并入 ④）。
    ("mul_lit_one_fallback", "int f(int x){ return x * 1; }\nint main(void){ return 0; }\n", True),
    ("mul_lit_chain_fallback", "int f(int x){ return x * 100; }\nint main(void){ return 0; }\n", True),
    # 两侧都不是字面量（x 与 (1+2) 都是 N_BIN 之外的形态）：旧路径走通用 MUL，两边一致
    ("mul_lit_expr_side", "int f(int x){ return x * (1 + 2); }\nint main(void){ return 0; }\n", True),
    # F3-a 第十四片 GLOBAL-ARRAY：全局数组名在值语境退化为首地址（镜像 addr_of 的 H_SYM）
    ("global_array_decay_ret", "int a[3];\nint *f(void){ return a; }\nint main(void){ return 0; }\n", True),
    ("global_array_decay_assign", "int a[3];\nint *gp;\nint f(void){ gp = a; return 0; }\n"
                                  "int main(void){ return 0; }\n", True),
    ("global_array_decay_local", "int a[3];\nint *f(void){ int *p = a; return p; }\n"
                                 "int main(void){ return 0; }\n", True),
    ("global_array_member_store", "struct S { char *p; };\nstruct S g;\nchar a[2];\n"
                                  "int f(void){ g.p = a; return 0; }\nint main(void){ return 0; }\n", True),
    # 块作用域（G-SCOPE-TIMING）：嵌套块里给全局数组名退化 + 同名局部遮蔽全局数组
    ("global_array_block_decay", "int a[3];\nint *f(int c){ int *p = 0; if (c) { p = a; } return p; }\n"
                                 "int main(void){ return 0; }\n", True),
    ("global_array_shadow_local", "int a[3];\nint f(void){ int a = 5; return a; }\n"
                                  "int main(void){ return 0; }\n", True),
    # F3-a-25 SIZEOF：编译期折叠的 sizeof 表达式进 IR（VLA/VMT 运行期 sizeof 仍回退）
    ("sizeof_type_name", "int f(void){ return sizeof(int); }\n"
                         "int main(void){ return 0; }\n", True),
    ("sizeof_struct", "struct S { int a; int b; };\n"
                      "int f(void){ return sizeof(struct S); }\n"
                      "int main(void){ return 0; }\n", True),
    ("sizeof_expr_var", "int f(void){ int x = 3; return sizeof x + sizeof(short); }\n"
                        "int main(void){ return 0; }\n", True),
    ("sizeof_string", "int f(void){ return sizeof(\"abc\"); }\n"
                      "int main(void){ return 0; }\n", True),
    ("sizeof_call_arg", "int get(int n){ return n; }\n"
                        "int f(void){ return get(sizeof(int)); }\n"
                        "int main(void){ return 0; }\n", True),
    ("sizeof_self_update", "int f(int x){ x = x + sizeof(int); return x; }\n"
                           "int main(void){ return 0; }\n", True),
    ("sizeof_mul_operand", "int f(int x){ return x * sizeof(int); }\n"
                           "int main(void){ return 0; }\n", True),
    # 回退对照：VLA 的运行期 sizeof（步长槽）仍走旧路径
    ("sizeof_vla_fallback", "int f(int n){ int a[n]; return sizeof(a); }\n"
                            "int main(void){ return 0; }\n", False),
    # sizeof(全局数组名) 得整个数组大小，不得误取指针大小——F3-a-25 起进 IR
    ("global_array_sizeof_fallback", "int a[3];\nint f(void){ return sizeof(a); }\n"
                                     "int main(void){ return 0; }\n", True),
    # 回退对照：指针算术与强转仍走旧路径（不扩到指针算术 / PTR-CAST 片）
    ("global_array_arith_fallback", "int a[3];\nint *f(void){ return a + 1; }\n"
                                    "int main(void){ return 0; }\n", True),
    # F3-a-29 ARRAY-DECAY 改判启用（全局数组名强转退化为首地址）
    ("global_array_cast_fallback", "int a[3];\nint *f(void){ return (int *)a; }\n"
                                   "int main(void){ return 0; }\n", True),
    # F3-a 第十五片 GLOBAL-UNKNOWN：函数名作值退化为符号地址（镜像 eval_leaf 的 is_known_fn 分支）
    ("global_unknown_fn_member", "struct V { int (*area)(void *slf); };\nstruct V v;\n"
                                 "int h(void *slf){ return 0; }\n"
                                 "int f(void){ v.area = h; return 0; }\nint main(void){ return 0; }\n", True),
    ("global_unknown_fn_global_ptr", "int h(int x){ return x + 1; }\nint (*gp)(int);\n"
                                     "int f(void){ gp = h; return 0; }\nint main(void){ return 0; }\n", True),
    ("global_unknown_fn_typedef_ret", "typedef int (*F)(int);\nint h(int x){ return x + 1; }\n"
                                      "F f(void){ return h; }\nint main(void){ return 0; }\n", True),
    # 回退对照：函数名参与算术/调用（旧路径对后者也不支持）仍走旧路径
    ("global_unknown_fn_call_ok", "int h(int x){ return x + 1; }\nint f(void){ return h(1); }\n"
                                  "int main(void){ return 0; }\n", True),
    # F3-a 第十六片 SMALL-1：&& / || 短路进双轨（值语境，镜像 eval_bin 的 SLTU+分支序列）
    ("logic_and", "int f(int a, int b){ return a && b; }\nint main(void){ return 0; }\n", True),
    ("logic_or", "int f(int a, int b){ return a || b; }\nint main(void){ return 0; }\n", True),
    ("logic_not_or", "int f(int p, int q){ return (!(p || q)); }\nint main(void){ return 0; }\n", True),
    ("logic_and_bool", "bool f(bool p, bool q){ return (p && q); }\nint main(void){ return 0; }\n", True),
    # 回退对照：操作数是调用（表达式内调用不在本片范围）仍走旧路径
    ("logic_call_fallback", "int h(void){ return 1; }\nint f(void){ return 1 && h(); }\n"
                            "int main(void){ return 0; }\n", True),
    # F3-a 第十七片 CALL-POS：表达式位置的调用（操作数 / 条件 / 初值 / 实参）进双轨
    ("call_operand_add", "int g(void){ return 3; }\nint f(void){ return 2 + g(); }\n"
                         "int main(void){ return 0; }\n", True),
    ("call_operand_cmp", "int g(void){ return 1; }\nint f(void){ return g() == 1; }\n"
                         "int main(void){ return 0; }\n", True),
    ("call_decl_init", "int g(void){ return 7; }\nint f(void){ int x = g(); return x; }\n"
                       "int main(void){ return 0; }\n", True),
    ("call_as_arg", "int h(int x){ return x; }\nint g(void){ return 1; }\n"
                    "int f(void){ return h(g()); }\nint main(void){ return 0; }\n", True),
    ("call_operand_member", "struct S { int x; };\nint g(void){ return 2; }\n"
                            "int f(struct S *p){ return p->x + g(); }\nint main(void){ return 0; }\n", True),
    # F3-a 第十八片 SMALL-3：语句位置的 ++/--（整型局部或成员；值位置与指针 ++ 仍回退）
    ("incdec_preinc_member", "struct S { int n; };\nvoid f(struct S *p){ ++p->n; }\n"
                             "int main(void){ return 0; }\n", True),
    ("incdec_postinc_member", "struct S { int n; };\nvoid f(struct S *p){ p->n--; }\n"
                              "int main(void){ return 0; }\n", True),
    ("incdec_postinc_local", "int f(void){ int x = 5; x++; return x; }\n"
                             "int main(void){ return 0; }\n", True),
    ("incdec_for_step", "int f(void){ int s = 0; for (int i = 0; i < 3; i++) { s = s + i; } return s; }\n"
                        "int main(void){ return 0; }\n", True),
    # RFC-M4-03 后值位置 ++/-- 进 IR（原回退对照登记翻正）
    ("incdec_value_fallback", "int f(void){ int x = 5; int y = x++; return y; }\n"
                              "int main(void){ return 0; }\n", True),
    # F3-a 第十九片 SMALL-4：经指针解引用/成员取到的函数指针间接调用（(*target)(...) 形态）
    ("indirect_member_call", "struct V { int (*area)(void *slf); };\n"
                             "struct S { struct V *vt; };\n"
                             "int h(void *slf){ return 1; }\n"
                             "int f(struct S *s){ return (*(struct V **)s)->area(s); }\n"
                             "int main(void){ return 0; }\n", True),
    ("indirect_ptr_call", "int h(int x){ return x + 1; }\n"
                          "int f(void){ int (*p)(int) = h; return (*p)(3); }\n"
                          "int main(void){ return 0; }\n", True),
    # W2.2-S10 改判启用：裸函数指针变量调用 p()（via_var 形态）走间接通道；目标含调用仍走旧路径
    ("indirect_via_var_fallback", "int (*p)(void);\nint f(void){ return p(); }\n"
                                  "int main(void){ return f(); }\n", True),
    # F3-a 第二十一片 TERNARY：表达式位置的三目 cond ? a : b（值语境，两臂同整型）
    ("ternary_int", "int f(int c){ return c ? 3 : 7; }\nint main(void){ return 0; }\n", True),
    ("ternary_bool_cond", "int f(bool flag){ return flag ? 1 : 0; }\nint main(void){ return 0; }\n", True),
    ("ternary_nested", "int f(int v){ return (v > 0) ? 1 : ((v < 0) ? -1 : 0); }\n"
                       "int main(void){ return 0; }\n", True),
    ("ternary_member_arms", "struct C { int n; };\n"
                            "int f(const struct C *this_, bool hi){ return hi ? (this_->n + 1) : (this_->n - 1); }\n"
                            "int main(void){ return 0; }\n", True),
    # S18 改判启用：整浮转换/浮点字面量进 IR（两轨逐字节对拍已过）；浮点条件的三目仍回退
    ("ternary_double_fallback", "int f(int c){ return c ? (int)(double)1 : 2; }\n"
                                "int main(void){ return 0; }\n", True),
    # W2.2-S26 改判启用（浮点真值条件三目：H_BIN sub=-1 + hr_brfalse/brtrue 镜像 emit_ftruth）
    ("ternary_float_cond_fallback", "int f(int c){ return 0.0 ? 1 : 2; }\n"
                                    "int main(void){ return 0; }\n", True),
    ("ternary_float_arm_cast_fallback", "int f(int c){ return c ? (int)0.0 : 1; }\n"
                                        "int main(void){ return 0; }\n", True),
    ("float_literal_zero_fallback", "int f(void){ return 0.0; }\n"
                                    "int main(void){ return 0; }\n", True),
    # F3-a-21 谓词闭合：全局 double / 成员 double / 指针转整数强转 / 非字标量值回退；
    # 无符号整数运算走 IR（H_BIN/H_ICMP 按操作数符号性发 DIVU/REMU/SLTU，与旧路径同码）
    ("global_double_fallback", "double g;\nint f(void){ return (int)g; }\n"
                               "int main(void){ return 0; }\n", True),
    ("member_double_fallback", "struct S { double d; };\n"
                               "int f(struct S *p){ return (int)p->d; }\n"
                               "int main(void){ return 0; }\n", True),
    # F3-a-28 PTRINT-CAST 改判启用（指针↔整数显式强转走 H_CONV_PTRINT 同宽搬运）
    ("ptr_to_int_cast_fallback", "int *p;\nint f(void){ return (int)p; }\n"
                                 "int main(void){ return 0; }\n", True),
    ("unsigned_div", "int f(void){ return (unsigned)7 / 3; }\n"
                     "int main(void){ return 0; }\n", True),
    ("unsigned_cmp", "int f(int a){ return (unsigned)a < 3; }\n"
                     "int main(void){ return 0; }\n", True),
    ("unsigned_mixed_div", "int f(void){ return (1 + (unsigned)2) / 3; }\n"
                           "int main(void){ return 0; }\n", True),
    # F3-a-22 DEREF-WRITE：解引用左值赋值（显式两次求址走 H_S_STORE 地址分支；
    # 复合赋值共享同一 N_DEREF 节点的帧槽通道仍未镜像 → 回退对照）
    ("deref_write_explicit", "int f(int *r, int v){ (*r) = ((*r) + v); return *r; }\n"
                             "int main(void){ return 0; }\n", True),
    ("deref_write_no_self", "int f(int *p, int v){ *p = v + 3; return 0; }\n"
                            "int main(void){ return 0; }\n", True),
    ("deref_write_global_ptr", "int *gp;\nint f(void){ *gp = 3; return *gp; }\n"
                               "int main(void){ return 0; }\n", True),
    # W2.2-S9 改判启用（解引用左值复合赋值走 __cmpd 地址一次通道）
    ("deref_write_compound", "int f(int *p){ *p += 1; return *p; }\n"
                             "int main(void){ return 0; }\n", True),
    ("deref_write_double_fallback", "int f(double *p){ *p = 1.0; return 0; }\n"
                                    "int main(void){ return 0; }\n", False),
    # F3-a-24 AGG-ADDR：局部聚合体无初值声明 + 对局部聚合体取地址 &s（H_FRAME）
    ("agg_local_addr", "struct S { int a; int b; };\n"
                       "int use(struct S *p){ return p->a + p->b; }\n"
                       "int f(void){ struct S s; return use(&s); }\n"
                       "int main(void){ return 0; }\n", True),
    ("agg_param_addr", "struct P { int x; };\n"
                       "int sum(struct P *p){ return p->x; }\n"
                       "int f(struct P p){ return sum(&p); }\n"
                       "int main(void){ return 0; }\n", True),
    ("agg_local_addr_void", "union U { int i; char c; };\n"
                            "int take(void *p);\n"
                            "int f(void){ union U u; take(&u); return 0; }\n"
                            "int main(void){ return 0; }\n", True),
    # W2.2-S17 改判启用：带初值的聚合体声明进 IR（本地初始化引擎镜像 gen_init_at）
    ("agg_array_decl", "struct S { int a; };\n"
                       "int f(void){ struct S a[2]; return 0; }\n"
                       "int main(void){ return 0; }\n", True),
    ("agg_init_decl", "struct S { int a; };\n"
                      "int f(void){ struct S s = { 0 }; return 0; }\n"
                      "int main(void){ return 0; }\n", True),
    # F3-a-29 ARRAY-DECAY 改判启用（局部数组名作实参退化为首地址）
    ("addr_array_fallback", "int take(void *p);\n"
                            "int f(void){ int a[2]; take(a); return 0; }\n"
                            "int main(void){ return 0; }\n", True),
    # F3-a-26 ADDR-MEMBER-LOCAL：&局部结构体.成员（H_FRAME 基址 + H_MEMBER 偏移）
    ("addr_member_local", "struct B { int x; };\n"
                          "struct S { struct B b; int y; };\n"
                          "int take(struct B *p){ return p->x; }\n"
                          "int f(void){ struct S s; return take(&s.b); }\n"
                          "int main(void){ return 0; }\n", True),
    ("addr_member_local_self", "struct S { int a; int b; };\n"
                               "int take(int *p){ return *p; }\n"
                               "int f(void){ struct S s; return take(&s.b) + take(&s.a); }\n"
                               "int main(void){ return 0; }\n", True),
    # 回退对照：聚合体数组与未落栈变量的成员取址仍不接（数组族）
    ("addr_member_array_fallback", "struct S { int a; };\n"
                                   "int take(int *p);\n"
                                   "int f(void){ struct S a[2]; take(&a[0].a); return 0; }\n"
                                   "int main(void){ return 0; }\n", False),
    # F3-a-27 INDEX：运行期下标（局部数组/全局数组/指针）读值与写值
    ("index_local_runtime", "int f(int i){ int a[3]; a[0] = 7; a[1] = 8; a[2] = 9; return a[i]; }\n"
                            "int main(void){ return 0; }\n", True),
    ("index_local_write", "int f(int i, int v){ int a[4]; a[i] = v; return a[i]; }\n"
                          "int main(void){ return 0; }\n", True),
    ("index_ptr_write", "int f(int *p, int i, int v){ p[i] = v; return p[i]; }\n"
                        "int main(void){ return 0; }\n", True),
    ("index_global_runtime", "int g[3];\nint f(int i){ g[i] = 5; return g[i]; }\n"
                             "int main(void){ return 0; }\n", True),
    ("index_while_copy", "char src[4];\nchar dst[4];\n"
                         "void f(int n){ int i = 0; while (i < n) { dst[i] = src[i]; i = i + 1; } }\n"
                         "int main(void){ return 0; }\n", True),
    # W2.2-S6 改判启用（成员基址是下标元素 arr[i].f：hir_expr_tree 点号基址 / hir_assign_stmt_ok 赋值基址收 N_INDEX）。
    # 形态矩阵与值的验证在 tests/hir_arr_member.py（16 格 × 三列实跑）；这里只钉「走 IR 路径 + 两轨逐字节相同」。
    ("index_agg_elem", "struct S { int a; };\nstruct S arr[2];\n"
                       "int f(int i){ return arr[i].a; }\n"
                       "int main(void){ return 0; }\n", True),
    # W2.2-S9 改判启用（下标左值复合赋值走 __cmpd 地址一次通道）；VLA 基址仍回退
    ("index_compound", "int f(int *p, int i){ p[i] += 1; return p[i]; }\n"
                       "int main(void){ return 0; }\n", True),
    ("index_vla_base_fallback", "int f(int n, int i){ int a[n]; a[i] = 1; return a[i]; }\n"
                               "int main(void){ return 0; }\n", False),
    # F3-a-28 PTRINT-CAST：指针↔整数显式强转（同宽搬运，H_CONV_PTRINT）
    ("ptrint_ptr_to_int", "int f(int *p){ return (int)p; }\n"
                          "int main(void){ return 0; }\n", True),
    ("ptrint_int_to_ptr", "int *f(int v){ return (int *)v; }\n"
                          "int main(void){ return 0; }\n", True),
    ("ptrint_void_ptr", "int f(void *p){ return (int)p; }\n"
                        "int main(void){ return 0; }\n", True),
    ("ptrint_char_ptr", "int f(char *p){ return (int)p; }\n"
                        "int main(void){ return 0; }\n", True),
    ("ptrint_self_global_array", "int g;\nint f(void){ int *d = (int *)&g; return (int)d; }\n"
                                 "int main(void){ return 0; }\n", True),
    # S18 改判启用：整浮强转（H_CONV_F2I/I2F）走 IR；两轨逐字节对拍已过
    ("ptrint_double_fallback", "int f(double d){ return (int)d; }\n"
                               "int main(void){ return 0; }\n", True),
    # F3-a-29 ARRAY-DECAY：局部数组名退化为首地址（实参 / 强转 / 赋值）
    ("array_decay_call", "int sum(int *p){ return p[0]; }\n"
                         "int f(void){ int a[2]; a[0] = 7; return sum(a); }\n"
                         "int main(void){ return 0; }\n", True),
    ("array_decay_char_call", "int slen(char *s){ return (int)s[0]; }\n"
                              "int f(void){ char b[4]; b[0] = 65; return slen(b); }\n"
                              "int main(void){ return 0; }\n", True),
    ("array_decay_cast_ptr", "int f(void){ char b[4]; int *d = (int *)b; return (int)d; }\n"
                             "int main(void){ return 0; }\n", True),
    ("array_decay_cast_int", "int f(void){ char b[4]; return (int)b; }\n"
                             "int main(void){ return 0; }\n", True),
    ("array_decay_global", "char g[4];\nint slen(char *s){ return (int)s[0]; }\n"
                           "int f(void){ g[0] = 66; return slen(g); }\n"
                           "int main(void){ return 0; }\n", True),
    # 回退对照：VLA 数组退化仍回退；W2.2-S15 改判启用静态局部数组退化（hoist 全局 H_SYM）
    ("array_decay_vla_fallback", "int f(int n){ int a[n]; a[0] = 1; return (int)a; }\n"
                                 "int main(void){ return 0; }\n", False),
    ("array_decay_static", "int f(void){ static int a[2]; a[0] = 1; return (int)a; }\n"
                           "int main(void){ return 0; }\n", True),
    # W2.2-S15：静态聚合体局部（struct/union）暂不在片内——仍回退，不得用局部帧槽错编
    ("local_static_struct_fallback",
     "typedef struct { char *val; } Tok;\n"
     "int f(void){ static Tok t; t.val = (char *)\"x\"; return t.val[0]; }\n"
     "int main(void){ return 0; }\n", False),
    # F3-a-30 CALL-ARG-GLOBAL：全局标量/指针作实参（慢路径 load_glob）
    ("call_arg_global_int", "int g;\nint take(int x){ return x; }\n"
                            "int f(void){ g = 5; return take(g); }\n"
                            "int main(void){ return 0; }\n", True),
    ("call_arg_global_ptr", "int *gp;\nint take(int *p){ return (int)p; }\n"
                            "int f(void){ return take(gp); }\n"
                            "int main(void){ return 0; }\n", True),
    ("call_arg_global_mix", "int g;\nint add(int a, int b){ return a + b; }\n"
                            "int f(int x){ return add(x, g); }\n"
                            "int main(void){ return 0; }\n", True),
    # 回退对照：volatile 全局作实参仍回退（load_glob 语义不镜像）
    ("call_arg_global_vol_fallback", "volatile int gv;\nint take(int x){ return x; }\n"
                                     "int f(void){ return take(gv); }\n"
                                     "int main(void){ return 0; }\n", False),
    # F3-a-31 ADDR-DEREF：&*p（对解引用取地址 = 指针值本身）
    ("addr_deref_local", "int f(int *p){ return *(&(*p)); }\n"
                         "int main(void){ return 0; }\n", True),
    ("addr_deref_use", "struct S { int a; };\nstruct S *p;\n"
                       "int f(void){ return (&(*p))->a; }\n"
                       "int main(void){ return 0; }\n", True),
    ("addr_deref_global_ptr", "int *gp;\nint f(void){ return *(&(*gp)); }\n"
                              "int main(void){ return 0; }\n", True),
    # 聚合体指针 &(*p) 同样走 addr_of N_DEREF 的 rwcopy 通道（旧值语义 = p 的值）
    ("addr_deref_agg", "struct S { int a; }; struct S *p;\n"
                       "int f(void){ struct S *q = &(*p); return q->a; }\n"
                       "int main(void){ return 0; }\n", True),
    # F3-a-32 MEMBER-DOT-LOCAL：局部/形参结构体点号成员读（值语境）与写（左值）
    ("member_dot_local_read", "struct S { int a; int b; };\n"
                              "int f(void){ struct S s; s.a = 3; s.b = 4; return s.a + s.b; }\n"
                              "int main(void){ return 0; }\n", True),
    ("member_dot_param_read", "struct P { int x; };\n"
                              "int f(struct P p){ return p.x; }\n"
                              "int main(void){ return 0; }\n", True),
    ("member_dot_local_write", "struct S { int a; int b; };\n"
                               "int f(int v){ struct S s; s.a = v; s.b = 2; return s.a; }\n"
                               "int main(void){ return 0; }\n", True),
    # T0c-2 片 3（2026-12-18）：嵌套点号（o.a.id）随链递归放行（取址语境判据 + 五处协同，
    # 字节已同），原 fallback 登记改启用。
    ("member_dot_nested_fallback", "struct I { int id; };\nstruct O { struct I a; int b; };\n"
                                   "int f(void){ struct O o; o.a.id = 7; o.b = 1; return o.a.id + o.b; }\n"
                                   "int main(void){ return 0; }\n", True),
    # W2.2-S9 改判启用（局部结构体成员复合赋值走 __cmpd 地址一次通道）；双精度成员仍回退
    ("member_dot_compound", "struct S { int a; };\n"
                            "int f(void){ struct S s; s.a = 1; s.a += 2; return s.a; }\n"
                            "int main(void){ return 0; }\n", True),
    ("member_dot_double_fallback", "struct S { double d; };\n"
                                   "int f(void){ struct S s; return (int)s.d; }\n"
                                   "int main(void){ return 0; }\n", True),
    # ABI-1a：显式聚合体（struct/union）拷贝赋值——局部结构体 = 局部结构体、
    # 解引用结构体左值 = 局部结构体（镜像 eval_store 的 type_is_rec_t 整块拷贝）。
    ("agg_assign_local_copy", "struct S { int a; int b; };\n"
                              "int f(void){ struct S p; struct S q; p.a = 1; p.b = 2; q = p; return q.a + q.b; }\n"
                              "int main(void){ return 0; }\n", True),
    ("agg_assign_deref_copy", "struct S { int a; int b; };\n"
                              "int f(struct S *p){ struct S s; s.a = 1; s.b = 2; *p = s; return p->a + p->b; }\n"
                              "int main(void){ return 0; }\n", True),
    # S19 改判启用：右值是解引用聚合体（`q = *p`）走 IR——H_S_COPY 源地址镜像 addr_of(N_DEREF)
    # （rwcopy(指针值)），两轨 .trv 逐字节相同；红锁 tests/hir_agginit.py 覆盖。
    ("agg_assign_deref_rhs_fallback", "struct S { int a; };\nstruct S *p;\n"
                                      "int f(void){ struct S q; q = *p; return q.a; }\n"
                                      "int main(void){ return 0; }\n", True),
]


def compile_artifact(cc, scratch, tag, src, mode):
    cf = os.path.join(scratch, tag + ".c")
    tf = os.path.join(scratch, tag + "_%d.trvo" % mode)
    open(cf, "w").write(src)
    env = dict(os.environ, TRV_HIR_EXPR=str(mode))
    # 两轨都要计数：mode 0 的文件级 ir 必须是 0（证明旧路径真的在跑）。
    # DEF-HIR-SWITCH-01（2026-12-15）：此前 mode 0 也走 IR 路径（开关把 "0" 当真），
    # 于是「两轨逐字节相同」一直是 IR 对 IR——G-NOT-VACUOUS 说的「两侧各走各的路」没被证明。
    env["TRV_HIR_EXPR_STATS"] = "1"
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True, text=True,
                       env=env, timeout=180)
    m = re.search(r"^HIRSTATS ir=(\d+) total=(\d+)$", r.stderr, re.M)
    ir = int(m.group(1)) if m else -1
    fn = {a: int(b) for a, b in re.findall(r"^HIRFN (\S+) (\d+)$", r.stderr, re.M)}
    return r.returncode, tf, ir, fn


def main():
    cc = os.environ.get("TRV_HIRDUAL_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    G = Golden("hir_dual_sha.json")     # W4.1d A 轨：冻结 golden（对象层）oracle 改绑
    rows = []

    def check(tag, ok, detail=""):
        rows.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", tag,
                           (": " + str(detail)[-240:]) if not ok else ""))

    for tag, src, want_ir in CASES:
        ra, fa, ir0, _ = compile_artifact(cc, scratch, tag, src, 0)
        rb, fb, ir, fn = compile_artifact(cc, scratch, tag, src, 1)
        # 防真空：mode 0 必须一个函数都没走 IR 路径（否则「两轨相同」是同一条路自比）
        check("C %s 旧路径确实在跑（mode 0 的 ir=0）" % tag, ir0 == 0, "ir0=%r" % ir0)
        same = (ra == rb == 0 and os.path.exists(fa) and os.path.exists(fb)
                and open(fa, "rb").read() == open(fb, "rb").read())
        check("C %s 两轨产物逐字节相同" % tag, same,
              "rc=%r/%r exists=%r/%r" % (ra, rb, os.path.exists(fa), os.path.exists(fb)))
        m1 = open(fb, "rb").read() if (rb == 0 and os.path.exists(fb)) else None
        gok, gwhy = G.check("C:" + tag, src, m1, rb)
        if not gok:
            check("G C:%s 产物 == 冻结 golden" % tag, False, gwhy)
        # 启用断言按被测函数 f 计（整文件 ir 会被 main/辅助函数的合法调用掩盖）
        if want_ir:
            ok = ir > 0 and (("f" not in fn) or fn["f"] == 1)
        else:
            ok = fn.get("f", -1) == 0
        check("C %s IR 路径%s" % (tag, "已启用" if want_ir else "应回退"),
              ok, "ir=%r fn=%r" % (ir, fn))

    nfiles = ndiff = 0
    for f in sorted(glob.glob(os.path.join(ROOT, "tests", "corpus", "*.c"))):
        rel = os.path.relpath(f, ROOT)
        outs, rcs = [], []
        for mode in (0, 1):
            tf = os.path.join(scratch, "corpus_%d.trvo" % mode)
            if os.path.exists(tf):
                os.remove(tf)
            env = dict(os.environ, TRV_HIR_EXPR=str(mode))
            r = subprocess.run([cc, rel, os.path.relpath(tf, ROOT), "-I", "cpp/c/port",
                                "-I", ".", "-I", "cc"], cwd=ROOT, capture_output=True,
                               text=True, env=env, timeout=180)
            rcs.append(r.returncode)
            outs.append(open(tf, "rb").read() if os.path.exists(tf) else None)
        nfiles += 1
        gok, gwhy = G.check("S:" + rel, open(f, "rb").read(), outs[1] if rcs[1] == 0 else None, rcs[1])
        if not gok:
            check("G S:%s 产物 == 冻结 golden" % rel, False, gwhy)
        if rcs[0] != rcs[1] or (rcs[0] == 0 and outs[0] != outs[1]):
            ndiff += 1
            check("S corpus %s 两轨一致" % os.path.basename(f), False, rcs)
    check("S corpus 扫掠 %d 个输入、两轨 0 差异" % nfiles, ndiff == 0, "%d 差异" % ndiff)

    G.report(check)
    G.save()                          # 只在 TRV_GOLDEN_RECORD=1 时写文件

    # 私有编码唯一权威表约束锁（不计入历史 PASS 行数；见 tests/_hir_private_lock.py）
    from _hir_private_lock import problems as _hir_private_problems
    _hp = _hir_private_problems()
    if _hp:
        print("FAIL 私有编码唯一权威表约束锁：" + "; ".join(_hp))
        return 1

    passed = sum(rows)
    print("hir dual-track lock: RESULT PASS %d / FAIL %d" % (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
