/* cpp_sema_rewrite.c —— 0.1.6 P0 拆分：隐式 this 改写（原 stmt.c 段）。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

extern Sema *GS;

/* ---- rewrite_implicit_this：裸 name(args) 在方法内= this 调用 ---- */
extern Sema *GS;   /* 全局当前 Sema（单 TU 单线程——rw 家族上下文） */
static int name_in_visible(ClassInfo *ci, const char *name) {
    if (!ci) return 0;
    for (Node *m = ci->methods; m; m = m->next)
        if (!strcmp(m->s, name)) return 1;
    /* T2-b-0（DEF-MB-THIS-CALL-01）：全部基类深度优先——此前只沿位 0 链，
     * 位 i>0 基的方法裸名调用被误判成自由函数（E0 无匹配参重载）。 */
    for (int i = 0; i < ci->nbases; i++)
        if (name_in_visible(sema_find_class(GS, ci->bases[i]), name)) return 1;
    return 0;
}

static void rw_expr(Node *e, ClassInfo *vis_ci);
static void rw_stmt(Node *s, ClassInfo *vis_ci) {
    if (!s) return;
    switch (s->k) {
    case NK_VARDECL: if (s->a) rw_expr(s->a, vis_ci); break;
    case NK_CTORSTMT:
        for (Node *a = s->items; a; a = a->next) rw_expr(a, vis_ci);
        break;
    case NK_EXPRSTMT: rw_expr(s->a, vis_ci); break;
    case NK_RETURN:   if (s->a) rw_expr(s->a, vis_ci); break;
    case NK_ASSIGN:
        if (s->a->k == NK_FREECALL && vis_ci &&
            name_in_visible(vis_ci, s->a->s)) {
            Node *mc = ast_new(NK_METHODCALL, s->line);
            mc->s = strdup(s->a->s); mc->items = s->a->items;
            Node *th = ast_new(NK_THIS, s->line);
            mc->a = th;
            s->a = mc;
        } else rw_expr(s->a, vis_ci);
        rw_expr(s->b, vis_ci);
        break;
    case NK_IF:
        rw_expr(s->a, vis_ci); rw_stmt(s->b, vis_ci);
        if (s->c) rw_stmt(s->c, vis_ci);
        break;
    case NK_WHILE:
        rw_expr(s->a, vis_ci); rw_stmt(s->b, vis_ci);
        break;
    case NK_FOR:
        if (s->a) rw_stmt(s->a, vis_ci);
        if (s->b) rw_expr(s->b, vis_ci);
        if (s->c) rw_expr(s->c, vis_ci);
        rw_stmt(s->d, vis_ci);
        break;
    case NK_SWITCH:                       /* 2026-12-05 第一档 */
        rw_expr(s->a, vis_ci);
        for (Node *arm = s->items; arm; arm = arm->next)
            for (Node *x = arm->items; x; x = x->next)
                rw_stmt(x, vis_ci);
        break;
    case NK_BLOCK:
        for (Node *x = s->items; x; x = x->next) rw_stmt(x, vis_ci);
        break;
    default: break;
    }
}

static void rw_expr(Node *e, ClassInfo *vis_ci) {
    if (!e) return;
    switch (e->k) {
    case NK_BIN:  rw_expr(e->a, vis_ci); rw_expr(e->b, vis_ci); break;
    case NK_UN:   rw_expr(e->a, vis_ci); break;
    case NK_COND:                          /* 2026-12-05 第一档 */
        rw_expr(e->a, vis_ci); rw_expr(e->b, vis_ci); rw_expr(e->c, vis_ci);
        break;
    case NK_INCDEC: rw_expr(e->a, vis_ci); break;
    case NK_ASSIGN:
        if (e->a->k == NK_FREECALL && vis_ci &&
            name_in_visible(vis_ci, e->a->s)) {
            Node *mc = ast_new(NK_METHODCALL, e->line);
            mc->s = strdup(e->a->s); mc->items = e->a->items;
            Node *th = ast_new(NK_THIS, e->line);
            mc->a = th;
            e->a = mc;
        } else rw_expr(e->a, vis_ci);
        rw_expr(e->b, vis_ci);
        break;
    case NK_MEMBER: rw_expr(e->a, vis_ci); break;
    case NK_METHODCALL:
        rw_expr(e->a, vis_ci);
        for (Node *a = e->items; a; a = a->next) rw_expr(a, vis_ci);
        break;
    case NK_FREECALL:
        if (vis_ci && name_in_visible(vis_ci, e->s)) {
            /* 0.1.6 P0：隐式 this 改写（Python _rw_expr 的原地变身） */
            e->k = NK_METHODCALL;
            e->a = ast_new(NK_THIS, e->line);
        }
        for (Node *a = e->items; a; a = a->next) rw_expr(a, vis_ci);
        break;
    case NK_NAMEDCAST: rw_expr(e->a, vis_ci); break;
    default: break;
    }
}

void sema_rewrite_this(Sema *S, Node *body, const char *cls_key) {
    ClassInfo *ci = sema_find_class(S, cls_key);
    if (!ci) return;
    rw_stmt(body, ci);
}

