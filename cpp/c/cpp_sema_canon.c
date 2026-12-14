/* cpp_sema_canon.c —— S2：canon_ty/canon_stmt/canon_expr（0.1.5）。
 * TClass 短名→限定键（ns 内确有此名）；Node 全遍历 switch。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

void sema_canon_expr(Sema *S, Node *e, const char *ns);

/* R1（M4-02）：规范化返回新类型，不原地改字段——换底到驻留 Type* 后原地改名会破坏
 * 驻留唯一性。唯一的递归点是被引方；调用方只有 sema_canon_stmt 一处。 */
CType *sema_canon_ty(Sema *S, CType *ty, const char *ns) {
    if (!ty) return NULL;
    if (ctype_kind(ty) == CTY_REF) {
        CType *p = ctype_pointee(ty);
        CType *cp = sema_canon_ty(S, p, ns);
        return (cp == p) ? ty : ctype_ref(cp);
    }
    if (ctype_kind(ty) == CTY_CLASS && !strstr(ctype_name(ty), "::")) {
        const char *r = sema_resolve_class(S, ctype_name(ty), ns);
        if (r) return ctype_class(r, ctype_is_const(ty));
    }
    return ty;
}

void sema_canon_stmt(Sema *S, Node *s, const char *ns) {
    if (!s) return;
    switch (s->k) {
    case NK_VARDECL:
        s->ty = sema_canon_ty(S, s->ty, ns);
        if (s->a) sema_canon_expr(S, s->a, ns);
        break;
    case NK_CTORSTMT: {
        const char *r = sema_resolve_class(S, s->s, ns);
        if (r) s->s = strdup(r);
        for (Node *a = s->items; a; a = a->next)
            sema_canon_expr(S, a, ns);
        break;
    }
    case NK_COPYINIT: {
        const char *r = sema_resolve_class(S, s->s, ns);
        if (r) s->s = strdup(r);
        sema_canon_expr(S, s->a, ns);
        break;
    }
    case NK_DELETESTMT: sema_canon_expr(S, s->a, ns); break;
    case NK_EXPRSTMT:   sema_canon_expr(S, s->a, ns); break;
    case NK_RETURN:     if (s->a) sema_canon_expr(S, s->a, ns); break;
    case NK_IF:
        sema_canon_expr(S, s->a, ns);
        sema_canon_stmt(S, s->b, ns);
        if (s->c) sema_canon_stmt(S, s->c, ns);
        break;
    case NK_WHILE:
        sema_canon_expr(S, s->a, ns);
        sema_canon_stmt(S, s->b, ns);
        break;
    case NK_FOR:
        if (s->a) sema_canon_stmt(S, s->a, ns);
        if (s->b) sema_canon_expr(S, s->b, ns);
        if (s->c) sema_canon_expr(S, s->c, ns);
        sema_canon_stmt(S, s->d, ns);
        break;
    case NK_BLOCK:
        for (Node *x = s->items; x; x = x->next)
            sema_canon_stmt(S, x, ns);
        break;
    default: break;
    }
}

void sema_canon_expr(Sema *S, Node *e, const char *ns) {
    if (!e) return;
    switch (e->k) {
    case NK_NEW: {
        const char *r = sema_resolve_class(S, e->s, ns);
        if (r) e->s = strdup(r);
        for (Node *a = e->items; a; a = a->next)
            sema_canon_expr(S, a, ns);
        break;
    }
    case NK_METHODCALL:
        sema_canon_expr(S, e->a, ns);
        for (Node *a = e->items; a; a = a->next)
            sema_canon_expr(S, a, ns);
        break;
    case NK_FREECALL: {
        const char *r = sema_resolve_class(S, e->s, ns);
        if (r) e->s = strdup(r);          /* CtorExpr 类名→键（lower flat） */
        for (Node *a = e->items; a; a = a->next)
            sema_canon_expr(S, a, ns);
        break;
    }
    case NK_BIN:
        sema_canon_expr(S, e->a, ns);
        sema_canon_expr(S, e->b, ns);
        break;
    case NK_UN:   sema_canon_expr(S, e->a, ns); break;
    case NK_ASSIGN:
        sema_canon_expr(S, e->a, ns);
        sema_canon_expr(S, e->b, ns);
        break;
    case NK_COND:                         /* 2026-12-05 第一档 */
        sema_canon_expr(S, e->a, ns);
        sema_canon_expr(S, e->b, ns);
        sema_canon_expr(S, e->c, ns);
        break;
    case NK_INCDEC:
        sema_canon_expr(S, e->a, ns);
        break;
    case NK_MEMBER: sema_canon_expr(S, e->a, ns); break;
    default: break;                       /* Num/StrLit/Id/This：叶子 */
    }
}
