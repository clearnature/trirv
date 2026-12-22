/* cpp_sema.h —— C 移植语义层（0.1.5 S1：Sema 态/ClassInfo/
 * build_classes 三 Phase/build_funcs）。诊断码与 Python 版恒等（E0/K3...），
 * 文案类别恒等。 */
#ifndef CPP_SEMA_H
#define CPP_SEMA_H

#include "cpp_ast.h"
#include "cpp_types.h"

#define S_MAX_CLASSES 256              /* 其它局部数组沿用；动态容器不受限 */
#define S_MAX_FUNCS 256
#define S_MAX_MEMBERS 64

/* 0.1.8：容量动态化（D1）。mems/statics/vslots/Scope.vars/Sema 五容器
 * 全部堆块增长；增长只发生在 build/check、lower 只读。 */
typedef struct { char *name; CType *ty; int acc; } SemaMem;
typedef struct { char *name; CType *ty; int acc; } SemaStatic;

typedef struct ClassInfo {
    char *key, *name;
    char *base;                            /* 位 0 基类键 */
    char *bases[S_MAX_MEMBERS];            /* 多基键（声明序，v1 上限 64） */
    int nbases;
    SemaMem *mems;
    int nmems, mems_cap;
    SemaStatic *statics;
    int nstatics, statics_cap;
    Node *methods;                         /* 声明序链（NK_METHOD） */
    Node *ctors;                           /* 链（NK_CTOR） */
    Node *dtor;                            /* NK_DTOR | NULL */
    char **vslots;
    int nvslots, vslots_cap;
    int has_op_new, has_op_delete;
    int incomplete;
    int def_line;                          /* 0.1.37：完整定义行 */
} ClassInfo;


typedef struct Scope Scope;
struct ScopeEnt { char *name; CType *ty; };
struct Scope {
    Scope *parent;
    struct ScopeEnt *vars;
    int nvars, vars_cap;
    const char *cls;       /* lower 上下文：当前类键 */
    int is_const;          /* lower 上下文：const 方法 */
};

typedef struct {
    ClassInfo **classes;
    int nclasses, classes_cap;
    Node **funcs;
    int nfuncs, funcs_cap;
    Node *decls_list;
    int ndefls;
    Node **templates;
    int ntemplates, templates_cap;
    Node **class_templates;
    int nclass_templates, class_templates_cap;
    char **cls_insts;
    int ncls_insts, cls_insts_cap;
    Node *cur_cls;
    char *cur_ns;
    Node *cur_method;                      /* 检查上下文（NK_METHOD） */
    int eh_flag, cur_catch;                /* EH 门控/catch 深度（0.0.35/36） */
    Node *fn_dtors;                        /* RAII 对链（NK_INIT） */
    Node *gdecls;                          /* 全局链（NK_VARDECL） */
    struct ScopeEnt gvars[64]; int ngvars;
    struct { char *cls, *nm; CType *ty; } sdefs[64]; int nsdefs;
    Node *main_dtors;                      /* 0.1.6 P0：main 的 RAII 清单 */
    int tmpn;                              /* 0.1.6 P1：__tmpN 计数 */
    int loop_depth, switch_depth;          /* 2026-12-05 第一档：break/continue 合法性 */
    Scope *gscope;                         /* W3.6：全局作用域（模板重 check 用） */
} Sema;

void sema_init(Sema *S);
void sema_build_classes(Sema *S, Node *classes);
void sema_build_funcs(Sema *S, Node *funcs);
const char *sema_resolve_class(Sema *S, const char *name, const char *ns);
ClassInfo *sema_find_class(Sema *S, const char *key);
_Noreturn void sema_error(const char *code, const char *msg);
extern Sema *GS;
void sema_check_all(Sema *S, Node *tu);
void sema_check_stmts(Sema *S, Node *ss, Scope *sc, int is_const);    /* check 主循环（0.1.5 S2） */
extern Sema *GS;                           /* rw 家族全局上下文（单 TU） */
Node *sema_chain_impl(Sema *S, const char *ckey, const char *slot);
void sema_fn_dtor_push(Sema *S, const char *var, const char *ckey);
void sema_guard_ptr_int(Sema *S, CType *lt, CType *rt, Node *rhs);
int sema_is_abstract(Sema *S, const char *ckey);
CType *sema_check_expr(Sema *S, Node *e, Scope *sc, int is_const);
void sema_check_args(Sema *S, Node *args, Node *meth, Scope *sc, int is_const);
CType *sema_sc_find(Scope *sc, const char *name);
CType *sema_sc_find_local(Scope *sc, const char *name);
void sema_sc_declare(Scope *sc, const char *name, CType *ty);
/* 0.1.6 P0：lower 输入面 */
void sema_check_all(Sema *S, Node *tu);                    /* build+check+RAII 编排 */
void sema_check_defaults(Sema *S, Node *decl);             /* 后缀规则/常量表达式 */
Node *sema_find_free_func(Sema *S, const char *name, int nargs,
                          const char *cur_ns);
Node *sema_find_method_owner(Sema *S, const char *cname, const char *name,
                             int nargs, char **owner_out);
void sema_rewrite_this(Sema *S, Node *body, const char *cls_key);
Scope *sema_scope_new(Scope *parent);
int sema_class_size(Sema *S, const char *ckey);            /* tryte 单位（G2） */
const char *sema_vroot_of(Sema *S, const char *ckey);      /* 虚根：位 0 链首个多态类 */
int sema_vroot_head(Sema *S, ClassInfo *ci);               /* 虚根头 18 布局判定 */
int sema_path_shifted(Sema *S, const char *from, const int *path, int n);
int sema_is_copy_ctor(Node *ctor, const char *ckey);       /* 单参 const Own& */
void sema_guard_value_class_param(Sema *S, CType *pty, const char *pn);
/* 0.1.8 动态容器 */
void sema_ptrs_push(void ***arr, int *n, int *cap, void *item);
void sema_mem_push(ClassInfo *ci, const char *name, CType *ty, int acc);
void sema_static_push(ClassInfo *ci, const char *name, CType *ty, int acc);
void sema_vslot_push(ClassInfo *ci, const char *slot);
void sema_mat_run(Sema *S, Node *tu);                      /* P1：物化通道 */
/* 2026-12-05 子对象生命周期契约（cpp_sema_special.c） */
void sema_synthesize_special(Sema *S);                     /* 隐式默认 ctor/非平凡析构 */
void sema_build_init_plan(Sema *S, Node *cd, ClassInfo *ci, Node *ctor, Scope *sc);
void sema_check_ctor_sig(Sema *S, Node *sig, const char *ckey);   /* 使用点：删除的隐式默认 ctor */
/* 规范化初始化清单步骤节点（NK_INIT 复用）：f1=kind s=名称 s2=类键 items=实参 num=基类序号 sig=子对象 ctor */
enum { SP_BASE = 0, SP_MEMBER = 1, SP_SCALAR = 2 };
/* 2026-12-05 第一档（cpp_sema_expr2.c）：复合赋值/三目/++--/switch */
CType *sema_check_assign_op(Sema *S, Node *e, Scope *sc, int is_const);
CType *sema_check_cond(Sema *S, Node *e, Scope *sc, int is_const);
CType *sema_check_incdec(Sema *S, Node *e, Scope *sc, int is_const);
void sema_check_switch(Sema *S, Node *s, Scope *sc, int is_const);
long long sema_const_int(Node *e, int *ok);
/* P8：类模板惰性实例化 */
const char *sema_try_class_inst(Sema *S, const char *name);
void sema_cl_fill_check(Sema *S, Node *clone, const char *inst_name);
void sema_subst_decl(Sema *S, Node *m, const char *tvar, CType *conc,
                     const char *prefix, const char *inst_flat);
void sema_subst_stmt(Sema *S, Node *s, const char *tvar, CType *conc,
                     const char *prefix, const char *inst_flat);

#endif /* CPP_SEMA_H */
