# trirv_cc 自举缺口矩阵（0.1.14 基线）

> 生成：`python3 tests/trirv_selfhost_compile.py`
> 口径：逐文件编译（缺 main 追加 dummy main；LINK=语法通过但跨文件符号未解）

| 文件 | 分类 | 首个错误 |
|---|---|---|
| `cpp_ast.c` | OTHER | expect ')' got 'v' |
| `cpp_lexer.c` | OTHER | expect ';' got 'char' |
| `cpp_lower_call.c` | OTHER | expect ';' got '*' |
| `cpp_lower_eh.c` | OTHER | expect ';' got '*' |
| `cpp_lower_emit.c` | OTHER | expect ';' got 'n' |
| `cpp_lower_expr.c` | TYPE | UNSUPPORTED: unknown member 'k' (base type='Node', arrow=1) |
| `cpp_lower_globals.c` | OTHER | expect ';' got 'emit_globals' |
| `cpp_lower_meta.c` | OTHER | expect ';' got 'char' |
| `cpp_lower_stmt.c` | OTHER | expect ';' got '*' |
| `cpp_lower_tu.c` | OTHER | expect ';' got 'char' |
| `cpp_lower_vtbl.c` | OTHER | expect ';' got '*' |
| `cpp_mangle.c` | OTHER | expect ';' got 'struct' |
| `cpp_parser.c` | OTHER | expect ';' got 'ctm_buf' |
| `cpp_parser_class.c` | OTHER | expect ';' got '*' |
| `cpp_parser_expr.c` | OTHER | expect ';' got 'char' |
| `cpp_parser_method.c` | PP | UNSUPPORTED: undeclared identifier 'PTok' |
| `cpp_parser_stmt.c` | OTHER | expect ';' got '*' |
| `cpp_parser_tmpl.c` | PP | UNSUPPORTED: undeclared identifier 'CType' |
| `cpp_parser_type.c` | TYPE | UNSUPPORTED: unknown member 'kind' (base type='int', arrow=1) |
| `cpp_selftest.c` | OTHER | expect ';' got 'PASS' |
| `cpp_sema_build.c` | OTHER | expect ';' got '*' |
| `cpp_sema_call.c` | TYPE | UNSUPPORTED: unknown member 's' (base type='Node', arrow=1) |
| `cpp_sema_canon.c` | TYPE | UNSUPPORTED: unknown member 'kind' (base type='CType', arrow=1) |
| `cpp_sema_check.c` | OTHER | expect ';' got 'char' |
| `cpp_sema_clcheck.c` | OTHER | expect ';' got 'wrap_append' |
| `cpp_sema_clinst.c` | OTHER | expect ';' got 'seen_inst' |
| `cpp_sema_dump.c` | OTHER | expect ';' got 'char' |
| `cpp_sema_expr.c` | TYPE | UNSUPPORTED: unknown member 'k' (base type='Node', arrow=1) |
| `cpp_sema_find.c` | OTHER | expect ';' got '*' |
| `cpp_sema_mat.c` | OTHER | expect ';' got 'h_add' |
| `cpp_sema_op.c` | OTHER | expect ';' got 'is_this_receiver' |
| `cpp_sema_rewrite.c` | OTHER | expect ';' got 'name_in_visible' |
| `cpp_sema_stmt.c` | OTHER | expect ';' got 'trailing_defaults' |
| `cpp_sema_tmpl2.c` | OTHER | expect ';' got '*' |
| `cpp_sema_vec.c` | OTHER | expect ')' got 'ci' |
| `cpp_types.c` | OTHER | expect ';' got '*' |
| `tricpp.c` | OTHER | expect ';' got '*' |
| `trirv_cc.c` | OTHER | expect ';' got 'CURASM' |

合计：OK 0 / RED 38
