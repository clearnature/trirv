/* cpp_lower_legacy.h —— G3 T1.1 legacy C-text lowering 声明（mode0 专用）。
 * 默认 HIR 路径不包含本头；T1.4 删除 cpp_lower_*.c 时同步删除本头。 */
#ifndef CPP_LOWER_LEGACY_H
#define CPP_LOWER_LEGACY_H
#include "cpp_lower.h"

CType *l_obj_as_ref(CType *ty);
char *l_scope_dtors(LowerCtx *c);
char *l_live_dtors(LowerCtx *c);
char *l_exit_dtors(LowerCtx *c, LDtor *boundary, const char *what);
char *l_switch_stmt(Node *s, LowerCtx *c, int is_const, const char *cvar);
char *l_alloc_expr(const char *cf);
Node *l_slot_decl(Sema *S, Node *cd, ClassInfo *ci, const char *slot);
Node *l_slot_impl(Sema *S, Node *cd, ClassInfo *ci, const char *slot);
void l_emit_vtbls(Sema *S, Node **order, int n);
char *l_ctor_vset(Sema *S, Node *cd, ClassInfo *ci);
void l_emit_thunks(Sema *S, Node *cd, Scope *root);
int l_eh_is_call(Node *e);
int l_eh_has_call(Node *e);
int l_eh_has_effect(Node *e);
char *l_eh_guard(const char *body);
char *l_eh_cat(const char *pre, const char *x);
const char *l_eh_ty(CType *ty);
char *l_eh_expr_stmt_text(Node *e, const char *te);
void l_eh_decl_add(char *d);
void l_eh_frame_begin(LowerCtx *fc);
void l_eh_frame_end(LowerCtx *fc);
int l_eh_seq_next(void);
int l_eh_try_site(void);
char *l_eh_new_cleanup(const char *cls_key, const char *var);
int l_eh_call_count(Node *e);
Node *l_eh_call_part(Node *e, int i);
char *l_eh_ckpt(LowerCtx *c);
char *l_eh_ret(LowerCtx *c);
char *l_eh_eval(Node *e, LowerCtx *c, char **val_out);
char *l_eh_tmp(const char *ty_c);
char *l_eh_cond(void);
char *l_eh_group(LowerCtx *c, const char *inner, int ck);
char *l_eh_block_decls(LowerCtx *c, const char *inner);
char *l_eh_stmt(Node *s, LowerCtx *c, int is_const);
char **l_eh_take_decls(LowerCtx *c, int *n_out);
char *l_eh_hoist_pre(Node *s, LowerCtx *c);
EhSub *l_eh_sub_find(LowerCtx *c, Node *e);
char *l_eh_delete_text(Node *s, const char *ce);
char *l_eh_effect_stmt(Node *e, LowerCtx *c, char **commit_out);
void l_emit_ctor_protos(Sema *S, Node *tu);
void l_emit_ctors(Sema *S, Node *cd, Scope *root);
void l_emit_dtor(Sema *S, Node *cd, Scope *root);
char *l_upcast_expr(Node *e, LowerCtx *c);
char *l_addr_expr(Node *e, LowerCtx *c);
char *l_expr_core(Node *e, LowerCtx *c, int want_ref);
char *l_expr(Node *e, LowerCtx *c, int want_ref);
char *l_args(Node *args, LowerCtx *c);
char *l_call(Node *e, LowerCtx *c, int want_ref);
char *l_recv_expr(Node *o, LowerCtx *c);
char *l_this_member(const char *name, const char *owner, LowerCtx *c);
char *l_this_recv(const char *owner, LowerCtx *c);
char *l_member_obj(Node *o, LowerCtx *c);
char *l_stmts(Node *body, LowerCtx *c, int is_const);
char *l_stmt(Node *s, LowerCtx *c, int is_const);
char *l_stmt1(Node *s, LowerCtx *c, int is_const);
char *l_body_scope(Node *s, LowerCtx *c, int is_const, int brk, int cont);
char *l_value_args(Node *args, Node *sig, LowerCtx *c);
char *l_ret_stmt(Node *s, LowerCtx *c);
int lower_tu_run(Sema *S, Node *tu, const char *out_path);
void l_emit_globals(Sema *S, Node *tu);
void l_emit_eh_prologue(Sema *S);
int trirv_cpp_legacy_text_run(Sema *S, Node *tu, const char *out_path);

#endif /* CPP_LOWER_LEGACY_H */
