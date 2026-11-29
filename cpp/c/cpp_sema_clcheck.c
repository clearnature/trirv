/* cpp_sema_clcheck.c —— 0.1.6 P8：实例类 ClassInfo 构建 + 方法体
 * 重 check（对齐 cpp_sema.py _fill_class_info 239-279 /
 * _check_class_body 281-320）。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

CType *sema_find_member(Sema *S, const char *cname, const char *name);
void sema_rewrite_this(Sema *S, Node *body, const char *cls_key);

static void wrap_append(Node **head, Node **tail, Node *src) {
    Node *n = malloc(sizeof(Node));
    *n = *src;
    n->next = NULL;
    if (*tail) (*tail)->next = n; else *head = n;
    *tail = n;
}

static void check_body(Sema *S, Node *cd, ClassInfo *ci) {
    Node *saved_cls = S->cur_cls, *saved_m = S->cur_method;
    const char *saved_ns = S->cur_ns;
    S->cur_cls = cd;
    S->cur_ns = NULL;
    for (Node *c = ci->ctors; c; c = c->next)
        if (c->b) sema_rewrite_this(S, c->b, ci->key);
    for (Node *m = ci->methods; m; m = m->next)
        if (m->b) sema_rewrite_this(S, m->b, ci->key);
    if (ci->dtor && ci->dtor->b)
        sema_rewrite_this(S, ci->dtor->b, ci->key);
    Scope *root = sema_scope_new(NULL);
    for (Node *g = S->gdecls; g; g = g->next)
        if (g->k == NK_VARDECL) sema_sc_declare(root, g->s, g->ty);
    for (Node *c = ci->ctors; c; c = c->next) {
        Scope *sc = sema_scope_new(root);
        for (Node *p = c->items; p; p = p->next)
            sema_sc_declare(sc, p->s, p->ty);
        S->cur_method = NULL;
        S->cur_catch = 0;
        for (Node *in = c->c; in; in = in->next) {
            if (!sema_find_member(S, ci->key, in->s))
                sema_error("E0", "构造初始化目标不是成员");
            for (Node *a = in->items; a; a = a->next)
                sema_check_expr(S, a, sc, 0);
        }
        if (c->b) {
            S->fn_dtors = NULL;
            sema_check_stmts(S, c->b, sc, 0);
        }
    }
    for (Node *m = ci->methods; m; m = m->next) {
        Scope *sc = sema_scope_new(root);
        for (Node *p = m->items; p; p = p->next)
            sema_sc_declare(sc, p->s, p->ty);
        S->cur_method = m;
        S->cur_catch = 0;
        S->fn_dtors = NULL;
        if (m->b)
            sema_check_stmts(S, m->b, sc, (m->f1 & F_CONST) ? 1 : 0);
        m->fn_dtors = S->fn_dtors;
    }
    if (ci->dtor) {
        Scope *sc = sema_scope_new(root);
        S->cur_method = NULL;
        S->cur_catch = 0;
        S->fn_dtors = NULL;
        if (ci->dtor->b) sema_check_stmts(S, ci->dtor->b, sc, 0);
    }
    S->cur_cls = saved_cls;
    S->cur_ns = saved_ns;
    S->cur_method = saved_m;
}

void sema_cl_fill_check(Sema *S, Node *clone, const char *inst_name) {
    ClassInfo *ci = calloc(1, sizeof(ClassInfo));
    ci->name = strdup(clone->s);
    ci->key = strdup(inst_name);
    clone->s2 = ci->key;                       /* lower 键（s2 ?: s） */
    Node *mhead = NULL, *mtail = NULL, *chead = NULL, *ctail = NULL;
    Node *dt = NULL;
    for (Node *m = clone->items; m; m = m->next) {
        if (m->k == NK_MEMBERDECL) {
            ci->mems[ci->nmems].name = strdup(m->s);
            ci->mems[ci->nmems].ty = m->ty;
            ci->mems[ci->nmems].acc = m->f1 & 3;
            ci->nmems++;
        } else if (m->k == NK_STATDECL) {
            ci->statics[ci->nstatics].name = strdup(m->s);
            ci->statics[ci->nstatics].ty = m->ty;
            ci->statics[ci->nstatics].acc = m->f1 & 3;
            ci->nstatics++;
        } else if (m->k == NK_METHOD) {
            wrap_append(&mhead, &mtail, m);
            if (m->f2 == 1 && m->s2) {
                if (!strcmp(m->s2, "new")) ci->has_op_new = 1;
                if (!strcmp(m->s2, "delete")) ci->has_op_delete = 1;
            }
        } else if (m->k == NK_CTOR) {
            wrap_append(&chead, &ctail, m);
        } else if (m->k == NK_DTOR) {
            if (!dt) dt = m;
        }
    }
    ci->methods = mhead;
    ci->ctors = chead;
    ci->dtor = dt;
    for (Node *m = ci->methods; m; m = m->next)
        if (m->f1 & F_VIRTUAL) {
            int dup = 0;
            for (int k = 0; k < ci->nvslots; k++)
                if (!strcmp(ci->vslots[k], m->s)) { dup = 1; break; }
            if (!dup && ci->nvslots < S_MAX_MEMBERS)
                ci->vslots[ci->nvslots++] = m->s;
        }
    for (Node *c = ci->ctors; c; c = c->next) sema_check_defaults(S, c);
    for (Node *m = ci->methods; m; m = m->next)
        if (m->f2 != 1) sema_check_defaults(S, m);
    if (S->nclasses < S_MAX_CLASSES) S->classes[S->nclasses++] = ci;
    check_body(S, clone, ci);
}
