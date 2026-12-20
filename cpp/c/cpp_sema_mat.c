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

/* ---- 2026-12-05：new 表达式在一般表达式位的整体物化（对齐 cpp_sema.py
 * _hoist_expr/_hoist_new/_mat_slot）。此前赋值右值/实参/return/delete 操作数
 * 位的 new 落到 lower 断言崩溃。VarDecl 初始化器不走这里（lower 两步直发）。 */
static Node *hoist_expr(Sema *S, HList *h, Node *e) {
    /* 把（已递归处理的）表达式 e 提升为具名临时量，返回替换节点 Id */
    h_add(S, h, e);
    Node *rid = mk_id(h->tail->s, e->sty, 1);
    rid->bind = e->bind ? e->bind : BIND_VALUE;
    /* T2-b-0：替换节点继承源的派生→基转换注记（sema 先于物化打在源节点上；
     * 不继承 = 位 i>0 上转的 new / 调用结果静默回到不调偏移） */
    rid->up_n = e->up_n;
    for (int i = 0; i < S_MAX_BASEPATH; i++) rid->up_path[i] = e->up_path[i];
    rid->up_base = e->up_base;
    return rid;
}

static Node *hoist_new(Sema *S, HList *h, Node *e) {
    mat_expr(S, e, h);
    return hoist_expr(S, h, e);
}

static void mat_slot(Sema *S, Node **slot, HList *h) {
    /* 子表达式位递归：new 表达式在该位整体物化并替换 */
    Node *c = *slot;
    if (!c) return;
    mat_expr(S, c, h);
    if (c->k == NK_NEW) *slot = hoist_expr(S, h, c);
}

/* 实参链递归；new 表达式实参整体物化并替换 */
static void mat_args(Sema *S, Node *e, HList *h) {
    int i = 0;
    for (Node *a = e->items; a; a = a->next, i++) {
        mat_expr(S, a, h);
        if (a->k != NK_NEW) continue;
        Node *rid = hoist_expr(S, h, a);
        if (i == 0) e->items = rid;
        else {
            Node *p = e->items;
            for (int j = 0; j < i - 1 && p; j++) p = p->next;
            if (p) p->next = rid;
        }
        rid->next = a->next;
        a = rid;
    }
}

static void mat_expr(Sema *S, Node *e, HList *h) {
    if (!e) return;
    switch (e->k) {
    case NK_NEW: {
        mat_args(S, e, h);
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
        if (ot && type_kind(ot) == TY_STRUCT && !e->a->lval) {
            /* 接收者右值物化（(a+b)+c） */
            h_add(S, h, e->a);
            e->a = mk_id(h->tail->s, ot, 1);
            e->a->next = NULL;
        }
        mat_expr(S, e->a, h);
        mat_args(S, e, h);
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
                rid->bind = (pt && type_kind(pt) == TY_STRUCT)
                            ? BIND_VALUE : BIND_ADDR;
            }
            a = rid;
        }
        break;
    }
    case NK_FREECALL:
        mat_args(S, e, h);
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
                    rid->bind = (pt && type_kind(pt) == TY_STRUCT)
                                ? BIND_VALUE : BIND_ADDR;
                }
                a = rid;
            }
        }
        break;
    case NK_BIN:
        if (e->call) mat_expr(S, e->call, h);
        else { mat_slot(S, &e->a, h); mat_slot(S, &e->b, h); }
        break;
    case NK_UN:
    case NK_INCDEC:
    case NK_MEMBER:
        mat_slot(S, &e->a, h);
        break;
    case NK_ASSIGN:
        mat_slot(S, &e->a, h);
        mat_slot(S, &e->b, h);
        break;
    case NK_COND:                         /* 2026-12-05 第一档 */
        mat_slot(S, &e->a, h);
        mat_slot(S, &e->b, h);
        mat_slot(S, &e->c, h);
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
    case NK_TRY: {                         /* 2026-12-05：守卫区语句同样物化（曾漏 try/catch 体） */
        mat_stmt(S, s->a);
        for (Node *arm = s->items; arm; arm = arm->next) mat_stmt(S, arm->b);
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
        if (s->ty && ctype_is_ref(s->ty) && s->a &&
            s->a->sty && !ctype_is_ref(s->a->sty) && !s->a->lval) {
            h_add(S, &h, s->a);
            s->a = mk_id(h.tail->s, ctype_int(0), 1);
            s->a->next = NULL;
        }
        attach(s, &h);
        return;
    }
    case NK_DELETESTMT: {                   /* delete new X(...)：new 整体物化 */
        if (s->a && s->a->k == NK_NEW) {
            HList h = {0};
            s->a = hoist_new(S, &h, s->a);
            attach(s, &h);
        }
        return;
    }
    case NK_THROW: {                        /* 2026-12-05 类右值抛出：物化临时后抛出 */
        if (s->mat_throw && s->a) {
            HList h = {0};
            mat_expr(S, s->a, &h);
            s->a = hoist_expr(S, &h, s->a);
            attach(s, &h);
        }
        return;
    }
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
            } else if (ce->k == NK_NEW) {      /* return new X(...)（2026-12-05） */
                mat_expr(S, ce, &h);
                s->a = hoist_expr(S, &h, ce);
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
