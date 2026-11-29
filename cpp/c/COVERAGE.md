# cpp C 移植层覆盖率报告（0.1.7 首批）

> 生成：`python3 tools/coverage_cport.py > cpp/c/COVERAGE.md`
> 构建：宿主 `gcc --coverage`（Apple clang，与门禁同构，L8）
> 运行面：selftest-types/units + 74 语料 × lex/parse/build/dump + 46 translate/28 check
>（本次正例 translate 成功 46 个）

| 文件 | 行命中/可执行 | 行覆盖率 | 分支命中/总数 | 分支覆盖率 |
|---|---:|---:|---:|---:|
| `cpp/c/cpp_ast.c` | 54/67 | 80.6% | 28/41 | 68.3% |
| `cpp/c/cpp_lexer.c` | 81/92 | 88.0% | 72/98 | 73.5% |
| `cpp/c/cpp_lower_call.c` | 134/146 | 91.8% | 108/178 | 60.7% |
| `cpp/c/cpp_lower_eh.c` | 86/115 | 74.8% | 46/71 | 64.8% |
| `cpp/c/cpp_lower_emit.c` | 84/88 | 95.5% | 48/63 | 76.2% |
| `cpp/c/cpp_lower_expr.c` | 71/79 | 89.9% | 58/83 | 69.9% |
| `cpp/c/cpp_lower_globals.c` | 32/34 | 94.1% | 11/14 | 78.6% |
| `cpp/c/cpp_lower_meta.c` | 131/150 | 87.3% | 88/138 | 63.8% |
| `cpp/c/cpp_lower_stmt.c` | 143/175 | 81.7% | 110/158 | 69.6% |
| `cpp/c/cpp_lower_tu.c` | 225/229 | 98.3% | 130/152 | 85.5% |
| `cpp/c/cpp_lower_vtbl.c` | 119/122 | 97.5% | 78/106 | 73.6% |
| `cpp/c/cpp_mangle.c` | 67/69 | 97.1% | 32/34 | 94.1% |
| `cpp/c/cpp_parser.c` | 174/194 | 89.7% | 115/162 | 71.0% |
| `cpp/c/cpp_parser_class.c` | 170/182 | 93.4% | 107/136 | 78.7% |
| `cpp/c/cpp_parser_expr.c` | 187/205 | 91.2% | 117/166 | 70.5% |
| `cpp/c/cpp_parser_method.c` | 91/111 | 82.0% | 39/62 | 62.9% |
| `cpp/c/cpp_parser_stmt.c` | 204/260 | 78.5% | 163/230 | 70.9% |
| `cpp/c/cpp_parser_tmpl.c` | 121/128 | 94.5% | 56/78 | 71.8% |
| `cpp/c/cpp_parser_type.c` | 84/89 | 94.4% | 56/66 | 84.8% |
| `cpp/c/cpp_selftest.c` | 86/89 | 96.6% | 11/22 | 50.0% |
| `cpp/c/cpp_sema_build.c` | 158/167 | 94.6% | 117/138 | 84.8% |
| `cpp/c/cpp_sema_call.c` | 128/135 | 94.8% | 106/132 | 80.3% |
| `cpp/c/cpp_sema_canon.c` | 0/70 | 0.0% | 0/63 | 0.0% |
| `cpp/c/cpp_sema_check.c` | 118/119 | 99.2% | 60/74 | 81.1% |
| `cpp/c/cpp_sema_clcheck.c` | 81/101 | 80.2% | 44/78 | 56.4% |
| `cpp/c/cpp_sema_clinst.c` | 168/181 | 92.8% | 112/154 | 72.7% |
| `cpp/c/cpp_sema_dump.c` | 179/190 | 94.2% | 127/143 | 88.8% |
| `cpp/c/cpp_sema_expr.c` | 177/208 | 85.1% | 103/178 | 57.9% |
| `cpp/c/cpp_sema_find.c` | 180/207 | 87.0% | 128/194 | 66.0% |
| `cpp/c/cpp_sema_mat.c` | 141/164 | 86.0% | 99/136 | 72.8% |
| `cpp/c/cpp_sema_op.c` | 159/179 | 88.8% | 111/174 | 63.8% |
| `cpp/c/cpp_sema_rewrite.c` | 46/72 | 63.9% | 36/68 | 52.9% |
| `cpp/c/cpp_sema_stmt.c` | 173/197 | 87.8% | 122/173 | 70.5% |
| `cpp/c/cpp_sema_tmpl2.c` | 72/108 | 66.7% | 50/114 | 43.9% |
| `cpp/c/cpp_sema_vec.c` | 40/40 | 100.0% | 16/24 | 66.7% |
| `cpp/c/cpp_types.c` | 88/104 | 84.6% | 13/28 | 46.4% |
| `cpp/c/tricpp.c` | 91/102 | 89.2% | 40/58 | 69.0% |
| **合计** | **4343/4968** | **87.4%** | **2757/3987** | **69.1%** |

口径说明：
- 行覆盖率=gcov 可执行行命中/可执行行；分支覆盖率=gcov -b branch taken>0 的比例。
- 覆盖来自端到端语料（含错误路径），不是单元测试；lower 辅助函数无独立单测。
- 反例只走 selftest-check（check 全通+错误面），不进入 lower；
  lower 的覆盖全部来自 46 正例。
- 宿主构建依赖 gcc/clang；三进制执行在 trirv_cc→TRV→VM 链路。
