# trirv_cc 自举缺口矩阵（0.1.16 复跑）

> 生成：`python3 tests/selfhost_compile.py`
> 口径：逐文件编译（缺 main 追加 dummy main；LINK=语法通过但跨文件符号未解）

| 文件 | 分类 | 首个错误 |
|---|---|---|
| `cpp_ast.c` | LINK | link error: undefined reference to 'calloc' (in ast_new) |
| `cpp_frontend_core.c` | LINK | link error: undefined reference to 'realloc' (in sb_put) |
| `cpp_ir_emit.c` | LINK | link error: undefined reference to 'fprintf' (in ir_fail_exit) |
| `cpp_ir_expr.c` | LINK | link error: undefined reference to 'ctype_is_ref' (in ir_ptr_like) |
| `cpp_ir_gate.c` | LINK | link error: undefined reference to 'ir_fail' (in ir_gate_fail) |
| `cpp_ir_stmt.c` | LINK | link error: undefined reference to 'ir_expr' (in ir_val) |
| `cpp_lexer.c` | LINK | link error: undefined reference to 'strcmp' (in lex_is_keyword) |
| `cpp_lower_call.c` | LINK | link error: undefined reference to 'l_base_path' (in cls_path) |
| `cpp_lower_ctor.c` | LINK | link error: undefined reference to 'lo_strdup' (in ctor_join_params) |
| `cpp_lower_eh.c` | LINK | link error: undefined reference to 'l_bug' (in l_eh_frame_end) |
| `cpp_lower_eh_stmt.c` | LINK | link error: undefined reference to 'sema_find_class' (in l_eh_new_cleanup) |
| `cpp_lower_emit.c` | OTHER | [cc.c] compiled /Users/zesheng/ai-lab/trirv/tmp/sys_tmp/selfhost_compile_mnhnl54 |
| `cpp_lower_expr.c` | LINK | link error: undefined reference to 'strcmp' (in l_upcast_expr) |
| `cpp_lower_globals.c` | LINK | link error: undefined reference to 'memset' (in emit_globals) |
| `cpp_lower_meta.c` | LINK | link error: undefined reference to 'sema_find_class' (in l_alloc_expr) |
| `cpp_lower_stmt.c` | LINK | link error: undefined reference to 'lo_strdup' (in l_exit_dtors) |
| `cpp_lower_switch.c` | LINK | link error: undefined reference to 'lo_strdup' (in l_switch_stmt) |
| `cpp_lower_tu.c` | LINK | link error: undefined reference to 'lo_strdup' (in join_params) |
| `cpp_lower_vtbl.c` | LINK | link error: undefined reference to 'lo_printf' (in vappend) |
| `cpp_mangle.c` | LINK | link error: undefined reference to 'strncmp' (in name_enc) |
| `cpp_parser.c` | LINK | link error: undefined reference to 'vfprintf' (in diag_emitv) |
| `cpp_parser_class.c` | LINK | link error: undefined reference to 'strcmp' (in p_class_body) |
| `cpp_parser_expr.c` | LINK | link error: undefined reference to 'strcmp' (in p_exprlist_chain) |
| `cpp_parser_method.c` | LINK | link error: undefined reference to 'P_expect' (in p_op_name) |
| `cpp_parser_stmt.c` | LINK | link error: undefined reference to 'parse_err' (in p_parse_block) |
| `cpp_parser_stmt2.c` | LINK | link error: undefined reference to 'P_peek' (in p_op_assign) |
| `cpp_parser_tmpl.c` | LINK | link error: undefined reference to 'P_expect' (in p_templatedef) |
| `cpp_parser_type.c` | LINK | link error: undefined reference to 'strdup' (in p_qual_name) |
| `cpp_selftest.c` | LINK | link error: undefined reference to 'strcmp' (in eq) |
| `cpp_sema_build.c` | LINK | link error: undefined reference to 'vfprintf' (in diag_emitv) |
| `cpp_sema_call.c` | LINK | link error: undefined reference to 'sema_resolve_class' (in sema_check_freecall) |
| `cpp_sema_canon.c` | LINK | link error: undefined reference to 'sema_resolve_class' (in sema_canon_expr) |
| `cpp_sema_check.c` | LINK | link error: undefined reference to 'sema_find_class' (in check_ci_of) |
| `cpp_sema_clcheck.c` | LINK | link error: undefined reference to 'malloc' (in wrap_append) |
| `cpp_sema_clinst.c` | LINK | link error: undefined reference to 'strcmp' (in seen_inst) |
| `cpp_sema_dump.c` | LINK | link error: undefined reference to 'printf' (in head) |
| `cpp_sema_expr.c` | LINK | link error: undefined reference to 'snprintf' (in sema_qualified_static) |
| `cpp_sema_expr2.c` | LINK | link error: undefined reference to 'type_kind' (in is_num) |
| `cpp_sema_find.c` | LINK | link error: undefined reference to 'sema_find_class' (in find_ci_of) |
| `cpp_sema_mat.c` | LINK | link error: undefined reference to 'snprintf' (in h_add) |
| `cpp_sema_op.c` | LINK | link error: undefined reference to 'strcmp' (in sema_guard_access) |
| `cpp_sema_rewrite.c` | LINK | link error: undefined reference to 'ast_new' (in rw_expr) |
| `cpp_sema_special.c` | LINK | link error: undefined reference to 'malloc' (in arg_wrap) |
| `cpp_sema_stmt.c` | LINK | link error: undefined reference to 'ast_count' (in fill_ctor_defaults) |
| `cpp_sema_tmpl2.c` | LINK | link error: undefined reference to 'strcmp' (in ty_flat_parse) |
| `cpp_sema_vec.c` | LINK | link error: undefined reference to 'realloc' (in sema_ptrs_push) |
| `cpp_types.c` | LINK | link error: undefined reference to 'type_ctx_new' (in ctx) |
| `tricpp.c` | LINK | link error: undefined reference to 'fopen' (in read_file) |
| `cc.c` | LINK | link error: undefined reference to 'strcmp' (in lex_is_keyword) |

合计：语法/代码面 48 / RED 1
