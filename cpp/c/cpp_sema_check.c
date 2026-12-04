/* cpp_sema_check.c —— 0.1.6 P0：check 总编排（对齐 cpp_sema.py:928-1022）。
 * build → gscope/sdefs → 每类 rewrite/ctor-inits/bodies(RAII 落节点) →
 * free funcs → main(main_dtors)。mat 物化阶段=P1 接在末尾。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

void sema_check_stmt(Sema *, Node *, Scope *, int);
CType *sema_find_static_owner(Sema *, const char *cname, const char *name,
                              char **owner_out);
CType *sema_find_member(Sema *S, const char *cname, const char *name);

static const char *cls_key(Node *cd) {
    return cd->s2 ? cd->s2 : cd->s;
}

static ClassInfo *check_ci_of(Sema *S, Node *cd) {
    return sema_find_class(S, cls_key(cd));
}

static void check_declare_params(Scope *sc, Node *params) {
    for (Node *p = params; p; p = p->next)
        sema_sc_declare(sc, p->s, p->ty);
}

/* ctor 初始化目标：基类键规范化 / 成员存在性（Python 975-982） */
static void check_ctor_inits(Sema *S, Node *cd, ClassInfo *ci, Node *ctor,
                             Scope *sc) {
    for (Node *in = ctor->c; in; in = in->next) {
        const char *btgt = sema_resolve_class(S, in->s, cd->ns);
        if (!btgt) btgt = in->s;
        int isbase = 0;
        for (int b = 0; b < ci->nbases; b++)
            if (!strcmp(ci->bases[b], btgt)) { isbase = 1; break; }
        if (isbase) {
            in->s = strdup(btgt);              /* 限定键（lower 用） */
            continue;
        }
        if (!sema_find_member(S, cls_key(cd), in->s))
            sema_error("E0", "构造初始化目标不是成员/基类");
        for (Node *a = in->items; a; a = a->next)
            sema_check_expr(S, a, sc, 0);
    }
}

void sema_check_all(Sema *S, Node *tu) {
    Node *classes = tu->a, *funcs = tu->b, *gdecls = tu->c, *sdefs = tu->d;
    S->decls_list = classes;                   /* 实例类就地注入别名 */
    S->loop_depth = 0;                         /* 2026-12-05：break/continue 合法域 */
    S->switch_depth = 0;
    sema_build_classes(S, classes);
    sema_build_funcs(S, funcs);
    /* 模板注册（函数模板=P0 可用；类模板实例化=P8） */
    for (Node *t = tu->items; t; t = t->next) {
        if (t->k == NK_TCLASS) {
            sema_ptrs_push((void ***)&S->class_templates,
                           &S->nclass_templates, &S->class_templates_cap, t);
        } else {
            sema_ptrs_push((void ***)&S->templates, &S->ntemplates,
                           &S->templates_cap, t);
        }
    }
    Scope *root = sema_scope_new(NULL);
    for (Node *g = gdecls; g; g = g->next)
        if (g->k == NK_VARDECL) sema_sc_declare(root, g->s, g->ty);
    S->gdecls = gdecls;
    /* 静态成员定义：类已定义 + 类内确有该静态声明 */
    for (Node *sd = sdefs; sd; sd = sd->next) {
        const char *ck = sema_resolve_class(S, sd->s2, NULL);
        if (!ck) sema_error("E0", "静态成员定义：类未定义");
        ClassInfo *ci = sema_find_class(S, ck);
        int found = 0;
        if (ci)
            for (int i = 0; i < ci->nstatics; i++)
                if (!strcmp(ci->statics[i].name, sd->s)) { found = 1; break; }
        if (!found) sema_error("E0", "无静态成员（需类内声明）");
    }
    /* 每类：rewrite → ctor inits/body → methods（RAII 落节点）→ dtor */
    for (Node *cd = classes; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = check_ci_of(S, cd);
        if (!ci) continue;
        S->cur_cls = cd;
        S->cur_ns = cd->ns;
        for (Node *c = ci->ctors; c; c = c->next)
            if (c->b) sema_rewrite_this(S, c->b, ci->key);
        for (Node *m = ci->methods; m; m = m->next)
            if (m->b) sema_rewrite_this(S, m->b, ci->key);
        if (ci->dtor && ci->dtor->b)
            sema_rewrite_this(S, ci->dtor->b, ci->key);
        for (Node *c = ci->ctors; c; c = c->next) {
            Scope *sc = sema_scope_new(root);
            check_declare_params(sc, c->items);
            S->cur_method = NULL;
            S->cur_catch = 0;
            check_ctor_inits(S, cd, ci, c, sc);
            if (c->b) {
                S->fn_dtors = NULL;
                sema_check_stmts(S, c->b, sc, 0);
                /* 注：ctor 的 RAII 由 lower 运行期 dtors_so_far 追踪，
                 * 不落 fn_dtors（与 Python 版一致——dump 差分口径） */
            }
        }
        for (Node *m = ci->methods; m; m = m->next) {
            Scope *sc = sema_scope_new(root);
            check_declare_params(sc, m->items);
            S->cur_method = m;
            S->cur_catch = 0;
            S->fn_dtors = NULL;
            if (m->b)
                sema_check_stmts(S, m->b, sc, (FBIT(m->f1, F_CONST)) ? 1 : 0);
            m->fn_dtors = S->fn_dtors;
        }
        if (ci->dtor) {
            Scope *sc = sema_scope_new(root);
            S->cur_method = NULL;
            S->cur_catch = 0;
            S->fn_dtors = NULL;
            if (ci->dtor->b) sema_check_stmts(S, ci->dtor->b, sc, 0);
        }
        S->cur_cls = NULL;
        S->cur_ns = NULL;
    }
    /* 自由函数（原型声明无体可查） */
    for (Node *f = funcs; f; f = f->next) {
        if (!f->b) continue;
        S->cur_cls = NULL;
        S->cur_method = f;
        S->cur_ns = NULL;                      /* extern "C" 仅全局（子集） */
        S->cur_catch = 0;
        S->fn_dtors = NULL;
        Scope *sc = sema_scope_new(root);
        check_declare_params(sc, f->items);
        sema_check_stmts(S, f->b, sc, 0);
        f->fn_dtors = S->fn_dtors;
    }
    /* main */
    S->cur_cls = NULL;
    S->cur_method = NULL;
    S->cur_ns = NULL;
    S->cur_catch = 0;
    S->fn_dtors = NULL;
    Scope *msc = sema_scope_new(root);
    if (tu->main_body) sema_check_stmts(S, tu->main_body, msc, 0);
    S->main_dtors = S->fn_dtors;
    S->cur_method = NULL;
    /* P8：实例类就地注入后者可能成为新头（原 decls 为空） */
    tu->a = S->decls_list;
    /* P1 物化阶段（Python check 1006-1022 顺序） */
    S->tmpn = 0;
    sema_mat_run(S, tu);
    (void)sema_find_static_owner;
}
