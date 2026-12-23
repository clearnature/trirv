# S22-0 只读盘点：COMPLIT 9（复合字面量）+ 私有编码边界评估（2026-12-23）

状态：**S22-0 只读盘点完成**（不改主树 `cc/cc.c`）；基线 HEAD `f013a53`（S21 收口，`cc/cc.c`
22,254 行 / sha16 `b939a66cbc9d2b8e`；全表 2,406 函数 / IR 2,367 = 98.4% / 回退 39）。

## 一、目标盘点（9 个，全部卡 N_COMPOUND 及其派生形态）

| # | TU : 函数 | 复合字面量形态 | 阻塞点（survey SITE） |
|---:|---|---|---|
| 1 | `tests/corpus/c11_c23/08_compound_literal.c:main` | `struct P p=(struct P){3,4}`；`sum((struct P){5,6})` | `hir_decl_stmt_ok#16`、`hir_expr_tree#63` |
| 2 | `tests/corpus/c11_c23/27_compound_scalar.c:seven` | `return (int){7};` | `hir_expr_tree#63` |
| 3 | `tests/corpus/c11_c23/27_compound_scalar.c:main` | 标量/嵌套/花括号/实参/取址 `&(int){7}`/指针/转换 | `hir_expr_tree#63`×9、`#31`、`hir_decl_stmt_ok#16`、`hir_self_update_ok#5` |
| 4 | `tests/corpus/c11_c23/28_braces_addr.c:main` | `(struct S){&g,2}`、`(int*){&g}` 及初始化列表取址 | `hir_decl_stmt_ok#16`、`hir_expr_tree#63`×3 |
| 5 | `tests/corpus/c11_c23/29_struct_subobj_copy.c:main` | `(struct P){7,8}`/`(struct Q){...}`/`(struct P[2]){...}` | `hir_decl_stmt_ok#16`×3、`hir_expr_tree#63` |
| 6 | `tests/corpus/c11_c23/30_char_array_str_init.c:main` | `(struct S[1]){...}`、`(struct S){"AB",7}` | `hir_decl_stmt_ok#16`、`hir_expr_tree#63` |
| 7 | `tests/matrix/aggregate_init.c:sh_compound_literal` | `&(struct P){.b={1,2,3}}` | `hir_expr_tree#31`（`N_ADDR` 目标） |
| 8 | `tests/matrix/declarator.c:sh_static_param` | `(int[]){9,0,2}` 作实参 | `hir_expr_tree#63` |
| 9 | `tests/matrix/declarator.c:sh_qualified_array_param` | `(int[]){...}` 作实参（两个） | `hir_expr_tree#63` |

- 9/9 是 C99/C11 6.5.2.5 合法复合字面量；其余 30 个回退不含此形态（S22 后预期回退 **39→30**、
  IR **2,376/2,406 = 98.75%**；小扫掠 36→27 左右，S22-3 实测后调阈值）。
- 09–39 中 S23 VOLATILE 5、S24 VARARG 4、S25 INCDEC 1、S26 OTHER 7、S28 enum-VLA 6、S27 gate 0、
  `_Complex` 7；不在 S22 范围。
