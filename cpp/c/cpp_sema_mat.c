/* cpp_sema_mat.c —— 0.1.6 P1：物化通道（对齐 cpp_sema.py _install_mat
 * 1766-1898 逐行）。结果挂 Node.hoists 链（NK_INIT: s=__tmpN, a=源表达式），
 * lower 的 hoist_pre 四通道按此发射。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct { Node *head, *tail; } HList;

static void h_add(Sema *S, HList *h, Node *e) {
    char nm[32];
    snprintf(nm, sizeof(nm), "__tmp%d", S->tmpn++);
    Node *n = ast_new(NK_INIT, 0);
    n->s = strdup(nm);
    n->a = e;
    n->next = NULL;
    if (h->tail) h->tail->next = n; else h->head = n;
    h->tail = n;
}

static Node *mk_id(const char *name, CType *ty, int lval) {
    Node *r = ast_new(NK_ID, 0);
    r->s = strdup(name);
    r->sty = ty;
    r->ty = ty;
    r->lval = lval;
    return r;
}

static void mat_expr(Sema *S, Node *e, HList *h);

static void mat_expr(Sema *S, Node *e, HList *h) {
    if (!e) return;
    switch (e->k) {
    case NK_NEW: {
        for (Node *a = e->items; a; a = a->next) mat_expr(S, a, h);
        if (!e->sig) break;
        /* 实参 bind=mat → 具名临时 + 值形（ctor 值形参） */
        int i = 0;
        for (Node *a = e->items; a; a = a->next, i++) {
            if (a->bind != BIND_MAT) continue;
            h_add(S, h, a);
            Node *rid = mk_id(h->tail->s, ctype_int(0), 1);
            if (i == 0) e->items = rid;
            else {
                Node *p = e->items;
                for (int j = 0; j < i - 1 && p; j++) p = p->next;
                if (p) p->next = rid;
            }
            rid->next = a->next;
            rid->bind = BIND_VALUE;
            a = rid;
        }
        break;
    }
    case NK_METHODCALL: {
        CType *ot = e->a ? e->a->sty : NULL;
        if (ot && ot->kind == TY_CLASS && !e->a->lval) {
            /* 接收者右值物化（(a+b)+c） */
            h_add(S, h, e->a);
            e->a = mk_id(h->tail->s, ot, 1);
            e->a->next = NULL;
        }
        mat_expr(S, e->a, h);
        for (Node *a = e->items; a; a = a->next) mat_expr(S, a, h);
        if (!e->sig) break;
        int i = 0;
        for (Node *a = e->items; a; a = a->next, i++) {
            if (a->bind != BIND_MAT) continue;
            h_add(S, h, a);
            Node *rid = mk_id(h->tail->s, a->sty, 1);
            if (i == 0) e->items = rid;
            else {
                Node *p = e->items;
                for (int j = 0; j < i - 1 && p; j++) p = p->next;
                if (p) p->next = rid;
            }
            rid->next = a->next;
            {
                CType *pt = NULL;
                Node *pp = e->sig ? e->sig->items : NULL;
                for (int j = 0; j < i && pp; j++) pp = pp->next;
                if (pp) pt = pp->ty;
                rid->bind = (pt && pt->kind == TY_CLASS)
                            ? BIND_VALUE : BIND_ADDR;
            }
            a = rid;
        }
        break;
    }
    case NK_FREECALL:
        for (Node *a = e->items; a; a = a->next) mat_expr(S, a, h);
        if (!e->sig) break;                    /* typeid 等特殊 FreeCall */
        {
            int i = 0;
            for (Node *a = e->items; a; a = a->next, i++) {
                if (a->bind != BIND_MAT) continue;
                h_add(S, h, a);
                Node *rid = mk_id(h->tail->s, a->sty, 1);
                if (i == 0) e->items = rid;
                else {
                    Node *p = e->items;
                    for (int j = 0; j < i - 1 && p; j++) p = p->next;
                    if (p) p->next = rid;
                }
                rid->next = a->next;
                {
                    CType *pt = NULL;
                    Node *pp = e->sig ? e->sig->items : NULL;
                    for (int j = 0; j < i && pp; j++) pp = pp->next;
                    if (pp) pt = pp->ty;
                    rid->bind = (pt && pt->kind == TY_CLASS)
                                ? BIND_VALUE : BIND_ADDR;
                }
                a = rid;
            }
        }
        break;
    case NK_BIN:
        if (e->call) mat_expr(S, e->call, h);
        else { mat_expr(S, e->a, h); mat_expr(S, e->b, h); }
        break;
    case NK_UN:
        mat_expr(S, e->a, h);
        break;
    case NK_ASSIGN:
        mat_expr(S, e->a, h);
        mat_expr(S, e->b, h);
        break;
    case NK_COND:                         /* 2026-12-05 第一档 */
        mat_expr(S, e->a, h);
        mat_expr(S, e->b, h);
        mat_expr(S, e->c, h);
        break;
    case NK_INCDEC:
        mat_expr(S, e->a, h);
        break;
    case NK_MEMBER:
        mat_expr(S, e->a, h);
        break;
    default:
        break;
    }
}

static void mat_stmt(Sema *S, Node *s);

static void mat_body(Sema *S, Node *body) {
    if (!body) return;
    if (body->k == NK_BLOCK) {
        for (Node *x = body->items; x; x = x->next) mat_stmt(S, x);
        return;
    }
    for (Node *x = body; x; x = x->next) mat_stmt(S, x);
}

static void attach(Node *s, HList *h) {
    if (h->head) s->hoists = h->head;
}

static void mat_stmt(Sema *S, Node *s) {
    if (!s) return;
    switch (s->k) {
    case NK_BLOCK:
        for (Node *x = s->items; x; x = x->next) mat_stmt(S, x);
        return;
    case NK_IF: {
        HList h = {0};
        mat_expr(S, s->a, &h);
        attach(s, &h);
        mat_stmt(S, s->b);
        mat_stmt(S, s->c);
        return;
    }
    case NK_WHILE: {
        HList h = {0};
        mat_expr(S, s->a, &h);
        attach(s, &h);
        mat_stmt(S, s->b);
        return;
    }
    case NK_FOR: {
        mat_stmt(S, s->a);
        HList h = {0};
        if (s->b) mat_expr(S, s->b, &h);
        if (s->c) mat_expr(S, s->c, &h);
        attach(s, &h);
        mat_stmt(S, s->d);
        return;
    }
    case NK_SWITCH: {                     /* 2026-12-05 第一档：控制表达式物化 + 臂内递归 */
        HList h = {0};
        mat_expr(S, s->a, &h);
        attach(s, &h);
        for (Node *arm = s->items; arm; arm = arm->next)
            for (Node *x = arm->items; x; x = x->next)
                mat_stmt(S, x);
        return;
    }
    case NK_COPYINIT: {
        HList h = {0};
        mat_expr(S, s->a, &h);
        attach(s, &h);
        return;
    }
    case NK_VARDECL: {
        HList h = {0};
        if (s->a) mat_expr(S, s->a, &h);
        /* 引用局部 + 右值初始化 → 物化，init 换 Id(temp) */
        if (s->ty && s->ty->kind == TY_REF && s->a &&
            s->a->sty && s->a->sty->kind != TY_REF && !s->a->lval) {
            h_add(S, &h, s->a);
            s->a = mk_id(h.tail->s, ctype_int(0), 1);
            s->a->next = NULL;
        }
        attach(s, &h);
        return;
    }
    case NK_DELETESTMT:
        return;
    case NK_EXPRSTMT: {
        HList h = {0};
        mat_expr(S, s->a, &h);
        attach(s, &h);
        return;
    }
    case NK_RETURN: {
        HList h = {0};
        if (s->a) {
            mat_expr(S, s->a, &h);
            Node *ce = s->a;
            if (ce->k == NK_FREECALL && ce->sig && ce->sig->k == NK_CTOR) {
                h_add(S, &h, ce);              /* return Vec(…) 物化后按值返回 */
                s->a = mk_id(h.tail->s, ce->sty, 1);
                s->a->next = NULL;
            }
        }
        attach(s, &h);
        return;
    }
    default:
        return;
    }
}

void sema_mat_run(Sema *S, Node *tu) {
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
        if (!ci) continue;
        for (Node *c = ci->ctors; c; c = c->next) mat_body(S, c->b);
        for (Node *m = ci->methods; m; m = m->next) mat_body(S, m->b);
        if (ci->dtor) mat_body(S, ci->dtor->b);
    }
    for (int i = 0; i < S->nfuncs; i++) mat_body(S, S->funcs[i]->b);
    mat_body(S, tu->main_body);
}
