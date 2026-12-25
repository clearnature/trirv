/* cpp_lower.h —— C++ 前端共享 core 公共接口（单轨 Typed-HIR；ADR adr-no-exceptions-single-hir.md）。
 * 仅供 cpp_frontend_core / cpp_ir_* / sema 共享层使用；C 文本 legacy lowering（12 个
 * cpp_lower_*.c）与 --text / TRV_CPP_IR=0 路径已退役，不再有对应声明。 */
#ifndef CPP_LOWER_H
#define CPP_LOWER_H

#include "cpp_sema.h"
#include <stddef.h>

typedef struct LStore LStore;
typedef struct LDtor LDtor;
struct LStore {
    LStore *parent;
    struct { char *name, *store; } *v;
    int n, cap;
};
struct LDtor {
    LDtor *parent;
    Node *head, *tail;      /* 本作用域对象，构造序 */
};

/* 2026-12-05 EH 两段式：语句帧替换表条目（调用节点 → 临时量名；is_ref=引用
 * 返回的指针临时：值语境读 (*t)，引用实参传 t 本体）。 */
typedef struct EhSub { Node *e; char *name; int is_ref; } EhSub;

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
    /* ---- 2026-12-05 EH 两段式降级（对齐 cpp_lower.py EH 块）---- */
    int guard;              /* 守卫区（try 体/catch 臂体内）：有效果语句入口守卫 */
    int handler;            /* 所在 catch 站点号（bare rethrow 重抛本站快照；0=不在 handler 内） */
    int sub_lo, decl_lo;    /* 当前语句帧在替换表/临时量声明表中的起点（l_stmt 压栈弹栈） */
    int stmt_pos;           /* test66 小批：1 = ir_expr 的 NK_ASSIGN 处于语句位置
                               （ir_expr_stmt 进入）——复合赋值落 STORE 形态；
                               0 = 值位置——复合赋值落 CADD/CSUB 形态 */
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
int l_has_call(Node *e);
/* 0.1.20 根修：RAII 存储声明提升到函数前导（返回声明串并置 hoist 表）。 */
int l_ctor_hoisted(const char *var);
LStore *l_store_child(LStore *parent);
void l_store_declare(LowerCtx *c, const char *name, const char *store);
const char *l_store_find(LowerCtx *c, const char *name);
void l_decl_local(LowerCtx *c, const char *name, CType *ty); /* 局部声明：作用域 + 存储表（存储名 = 源码名） */
LDtor *l_dtor_child(LDtor *parent);
void l_dtor_add(LowerCtx *c, const char *store, const char *ckey);
void l_dtor_add_flag(LowerCtx *c, const char *store, const char *ckey, const char *flag);
int l_raii_seq_next(void);                 /* RAII_SEQ+1（守卫区 CopyInit 构造标志名） */
/* X1-T0b-2：析构序列的结构化读取（见 cpp_lower_stmt.c）。 */
typedef struct { const char *store, *ckey, *flag; } LDtorEnt;
enum { L_DTOR_SCOPE, L_DTOR_LIVE, L_DTOR_EXIT };
int l_dtor_list(LowerCtx *c, int mode, LDtor *boundary, const LDtorEnt **out);
char *l_ctor_prelude(Node *body);
int l_ctor_prelude_table(const char ***vars, const char ***cls);   /* X1-T0b：前导表（l_ctor_prelude 之后，已排序） */
_Noreturn void l_bug(const char *what);

/* ---- meta ---- */
Node **l_class_order(Sema *S, Node *classes, int *n_out);
int l_ctor_is_copy(Node *ctor, const char *ckey);
const char *l_root_of(Sema *S, const char *cname);
int l_is_ancestor(Sema *S, const char *anc, const char *cur);
Node *l_slot_impl_owner(Sema *S, Node *cd, ClassInfo *ci, const char *slot,
                        const char **owner_out);
/* 附加虚表的挂点（T2-b-0；X1-T2-b-2 直出按同一张表镜像）：对象里每个「自带虚根」的
 * 多态子对象（位 0 链根之外）各挂一张本类的表 struct <根>_v X_vt<seq>。seq：直接基
 * i>0 的链根 = i；基子树里的嵌套虚根从 nbases 起顺次编号。path = 从 this_ 起的基槽位
 * 下标序列（n 跳）。l_extra_vts 的顺序 = 表实例 / ctor 赋槽 / thunk 的发射序。 */
typedef struct { int seq; const char *root; int path[S_MAX_BASEPATH]; int n; } ExtraVt;
int l_extra_vts(Sema *S, ClassInfo *ci, ExtraVt *out, int cap);
/* vtbl/ctor vset/thunk（P5） */
/* RTTI 辅助（P6）：__dc_N 注册/序号/后置 flush */
int l_dc_next_seq(void);
void l_dc_add(const char *hname, const char *ti_sym, const char *ti_key,
               const char *src_key, const char *tgt_key);
void l_dc_flush(void);
void l_dc_reset(void);
void l_cm_add(const char *hname, const char *tiid_sym);
void l_cm_flush(void);
/* ---- EH 两段式（cpp_lower_eh.c / cpp_lower_eh_stmt.c，2026-12-05 重做）---- */
int l_ret_seq_next(void);
void l_eh_reset_tu(void);
/* ---- 子对象模型 / ctor 重载命名（cpp_lower_ctor.c，2026-12-05）---- */
char *l_ctor_fname(const char *key, Node *ctor);
void l_ctor_names_build(Sema *S, Node *classes);
int l_base_path(Sema *S, const char *cls, const char *owner, int *out, int cap);
const char *l_base_hop(int i);
int l_path_shifted(const int *path, int n);
int l_path_shifted_from(Sema *S, const char *from, const int *path, int n);
int l_dc_needs_owner(Sema *S, const char *src, const char *tgt, const char *kc);
char *l_hop_text(const char *x, const int *path, int n, int is_ptr);
char *l_sub_ptr(const char *x, const int *path, int n);      /* 指针沿基路径的子对象指针表达式（单箭头） */
char *l_sub_addr(const char *x, const int *path, int n);     /* 指针的基子对象地址 */
char *l_sub_member(const char *x, const int *path, int n, const char *m); /* 指针的基子对象成员访问 */
char *l_obj_addr(const char *x, const int *path, int n);       /* 对象左值的基子对象地址（首跳点号其后箭头） */
int l_member_base_path(Sema *S, Node *e, int *out, int cap);

/* ---- expr/call（跨文件互递归） ---- */
int l_form_is_ptr(const char *form, Node *o, LowerCtx *c);

/* ---- stmt ---- */

/* ---- tu ---- */
int cpp_ir_emit(Sema *S, Node *tu, const char *out_path);

/* 函数体顶层：parser 产 NK_BLOCK 包装（Python 侧为语句 list） */
Node *l_body_first(Node *b);
int l_ends_return(Node *b);

#endif /* CPP_LOWER_H */
