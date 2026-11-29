# cpp C 移植层覆盖率报告（0.1.7 首批）

> 生成：`python3 tools/coverage_cport.py > cpp/c/COVERAGE.md`
> 构建：宿主 `gcc --coverage`（Apple clang，与门禁同构，L8）
> 运行面：74 语料 —— 46 正例 translate + 28 反例 selftest-check
>（本次正例 translate 成功 46 个）

| 文件 | 命中/可执行行 | 行覆盖率 |
|---|---:|---:|
| `cpp/c/cpp_ast.c` | 54/67 | 80.6% |
| `cpp/c/cpp_lexer.c` | 77/92 | 83.7% |
| `cpp/c/cpp_lower_call.c` | 134/146 | 91.8% |
| `cpp/c/cpp_lower_eh.c` | 86/115 | 74.8% |
| `cpp/c/cpp_lower_emit.c` | 84/88 | 95.5% |
| `cpp/c/cpp_lower_expr.c` | 71/79 | 89.9% |
| `cpp/c/cpp_lower_globals.c` | 32/34 | 94.1% |
| `cpp/c/cpp_lower_meta.c` | 131/150 | 87.3% |
| `cpp/c/cpp_lower_stmt.c` | 143/175 | 81.7% |
| `cpp/c/cpp_lower_tu.c` | 225/229 | 98.3% |
| `cpp/c/cpp_lower_vtbl.c` | 119/122 | 97.5% |
| `cpp/c/cpp_mangle.c` | 67/69 | 97.1% |
| `cpp/c/cpp_parser.c` | 174/194 | 89.7% |
| `cpp/c/cpp_parser_class.c` | 170/182 | 93.4% |
| `cpp/c/cpp_parser_expr.c` | 187/205 | 91.2% |
| `cpp/c/cpp_parser_method.c` | 91/111 | 82.0% |
| `cpp/c/cpp_parser_stmt.c` | 204/260 | 78.5% |
| `cpp/c/cpp_parser_tmpl.c` | 121/128 | 94.5% |
| `cpp/c/cpp_parser_type.c` | 84/89 | 94.4% |
| `cpp/c/cpp_sema_build.c` | 158/167 | 94.6% |
| `cpp/c/cpp_sema_call.c` | 128/135 | 94.8% |
| `cpp/c/cpp_sema_canon.c` | 0/70 | 0.0% |
| `cpp/c/cpp_sema_check.c` | 118/119 | 99.2% |
| `cpp/c/cpp_sema_clcheck.c` | 81/101 | 80.2% |
| `cpp/c/cpp_sema_clinst.c` | 168/181 | 92.8% |
| `cpp/c/cpp_sema_dump.c` | 0/190 | 0.0% |
| `cpp/c/cpp_sema_expr.c` | 177/208 | 85.1% |
| `cpp/c/cpp_sema_find.c` | 180/207 | 87.0% |
| `cpp/c/cpp_sema_mat.c` | 141/164 | 86.0% |
| `cpp/c/cpp_sema_op.c` | 159/179 | 88.8% |
| `cpp/c/cpp_sema_rewrite.c` | 46/72 | 63.9% |
| `cpp/c/cpp_sema_stmt.c` | 173/197 | 87.8% |
| `cpp/c/cpp_sema_tmpl2.c` | 72/108 | 66.7% |
| `cpp/c/cpp_sema_vec.c` | 40/40 | 100.0% |
| `cpp/c/cpp_types.c` | 61/104 | 58.7% |
| `cpp/c/tricpp.c` | 36/89 | 40.4% |
| **合计** | **3992/4866** | **82.0%** |

口径说明：
- 行覆盖率=gcov 可执行行命中数/可执行行数；非分支覆盖率。
- 覆盖来自端到端语料（含错误路径），不是单元测试；lower 辅助函数无独立单测。
- 反例只走 selftest-check（check 全通+错误面），不进入 lower；
  lower 的覆盖全部来自 46 正例。
- 宿主构建依赖 gcc/clang；三进制执行在 trirv_cc→TRV→VM 链路。
