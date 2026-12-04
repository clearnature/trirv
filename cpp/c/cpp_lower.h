/* cpp_lower.h —— 0.1.6 P2 lower 公共接口（对齐 cpp_lower.py 直译）。
 * 字符串一律 arena 分配（lo_*），禁 static 缓冲；输出按 cpp_emit.py
 * 规则以 "\n\n" 拼接（lo_emit_unit）、尾 "\n"。 */
#ifndef CPP_LOWER_H
#define CPP_LOWER_H

#include "cpp_sema.h"
#include <stddef.h>

typedef struct LStore LStore;
typedef struct LDtor LDtor;

typedef struct FnState {
    Node *fn_dtors;         /* 函数级 RAII（sema 落节点链，front=最新） */
    Node *dtors_so_far;     /* 语句走查中已构造对象（front=最新=析构序） */
} FnState;

typedef struct LowerCtx {
    Scope *sc;              /* 名字→CType（sema 作用域复用） */
    const char *cls;        /* __cls__ */
    int is_const;           /* __const__ */
    int ret_void;           /* __ret_void__ */
    int terminate;          /* __terminate__（main） */
    int eh_suppress;        /* catch 体内停用检查点（P7） */
    int tryd;               /* TRYD（P7） */
    int eh_flag;            /* EH 门控（Sema.eh_flag 快照） */
    const char *recv_owner; /* __recv_owner__ */
    Node *method;           /* __method__ */
    FnState *fs;            /* 共享可变段（浅拷贝只复制指针） */
    LStore *store;          /* RAII 源码名→唯一存储名（块作用域链） */
    LDtor *dtors;           /* 本作用域 RAII 对象（构造序，块退出逆序析构） */
    LDtor *break_at;        /* 2026-12-05：最近的循环/switch 边界作用域（含） */
    LDtor *cont_at;         /* 2026-12-05：最近的循环体边界作用域（含） */
} LowerCtx;

/* ---- emit/arena ---- */
char *lo_alloc(size_t n);
char *lo_strdup(const char *s);
char *lo_printf(const char *fmt, ...);
void lo_emit_unit(const char *unit);       /* 累积输出，单位间 "\n\n" */
const char *lo_out(void);
void lo_reset_out(void);
char *l_flat(const char *n);
char *l_type_c(CType *ty);
char *l_render_ret(CType *ty);
char *l_decl_param(CType *pty, const char *pn);
CType *l_obj_as_ref(CType *ty);
int l_has_call(Node *e);
/* 0.1.20 根修：RAII 存储声明提升到函数前导（返回声明串并置 hoist 表）。 */
int l_ctor_hoisted(const char *var);
LStore *l_store_child(LStore *parent);
void l_store_declare(LowerCtx *c, const char *name, const char *store);
const char *l_store_find(LowerCtx *c, const char *name);
LDtor *l_dtor_child(LDtor *parent);
void l_dtor_add(LowerCtx *c, const char *store, const char *ckey);
char *l_scope_dtors(LowerCtx *c);
char *l_live_dtors(LowerCtx *c);
char *l_exit_dtors(LowerCtx *c, LDtor *boundary, const char *what);  /* break/continue */
char *l_switch_stmt(Node *s, LowerCtx *c, int is_const);             /* switch（cpp_lower_switch.c） */
char *l_ctor_prelude(Node *body);
void l_bug(const char *what) __attribute__((noreturn));

/* ---- meta ---- */
Node **l_class_order(Sema *S, Node *classes, int *n_out);
int l_ctor_is_copy(Node *ctor, const char *ckey);
char *l_alloc_expr(const char *cf);
const char *l_root_of(Sema *S, const char *cname);
int l_is_ancestor(Sema *S, const char *anc, const char *cur);
Node *l_slot_decl(Sema *S, Node *cd, ClassInfo *ci, const char *slot);
Node *l_slot_impl(Sema *S, Node *cd, ClassInfo *ci, const char *slot);
Node *l_slot_impl_owner(Sema *S, Node *cd, ClassInfo *ci, const char *slot,
                        const char **owner_out);
/* vtbl/ctor vset/thunk（P5） */
void l_emit_vtbls(Sema *S, Node **order, int n);
char *l_ctor_vset(Sema *S, Node *cd, ClassInfo *ci);
void l_emit_thunks(Sema *S, Node *cd, Scope *root);
/* RTTI 辅助（P6）：__dc_N 注册/序号/后置 flush */
int l_dc_next_seq(void);
void l_dc_add(const char *hname, const char *ti_sym);
void l_dc_flush(void);
void l_dc_reset(void);
void l_cm_add(const char *hname, const char *tiid_sym);
void l_cm_flush(void);
char *l_stmt_eh(Node *s, LowerCtx *c, int is_const);   /* Throw/Try（P7） */

/* ---- expr/call（跨文件互递归） ---- */
char *l_expr(Node *e, LowerCtx *c, int want_ref);
char *l_args(Node *args, LowerCtx *c);
char *l_call(Node *e, LowerCtx *c, int want_ref);
char *l_recv_expr(Node *o, LowerCtx *c);
char *l_this_member(const char *name, const char *owner, LowerCtx *c);
char *l_this_recv(const char *owner, LowerCtx *c);
char *l_member_obj(Node *o, LowerCtx *c);
int l_form_is_ptr(const char *form, Node *o, LowerCtx *c);

/* ---- stmt ---- */
char *l_stmts(Node *body, LowerCtx *c, int is_const);
char *l_stmt(Node *s, LowerCtx *c, int is_const);

/* ---- tu ---- */
int lower_tu_run(Sema *S, Node *tu, const char *out_path);
void l_emit_globals(Sema *S, Node *tu);
void l_emit_eh_prologue(Sema *S);

/* 函数体顶层：parser 产 NK_BLOCK 包装（Python 侧为语句 list） */
Node *l_body_first(Node *b);
int l_ends_return(Node *b);

#endif /* CPP_LOWER_H */
