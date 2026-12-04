/* cpp_lower_eh.c —— 0.1.6 P7：异常检查点展开（方案 C）
 * 对齐 cpp_lower.py aug_try_body 241-263 / Throw 682-705 / Try 706-770。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

/* try 体循环条件增补：cond && !__ex_active（不下探嵌套 Try） */
static Node *bin_guard(Node *cond) {
    Node *and_n = ast_new(NK_BIN, 0);
    and_n->s = lo_strdup("&&");
    and_n->a = cond;
    Node *un = ast_new(NK_UN, 0);
    un->s = lo_strdup("!");
    Node *id = ast_new(NK_ID, 0);
    id->s = lo_strdup("__ex_active");
    un->a = id;
    and_n->b = un;
    return and_n;
}

static void aug_stmt(Node *s) {
    if (!s) return;
    switch (s->k) {
    case NK_WHILE:
        s->a = bin_guard(s->a);
        for (Node *x = l_body_first(s->b); x; x = x->next) aug_stmt(x);
        break;
    case NK_FOR:
        if (s->b) s->b = bin_guard(s->b);
        for (Node *x = l_body_first(s->d); x; x = x->next) aug_stmt(x);
        break;
    case NK_IF:
        for (Node *x = l_body_first(s->b); x; x = x->next) aug_stmt(x);
        for (Node *x = l_body_first(s->c); x; x = x->next) aug_stmt(x);
        break;
    case NK_BLOCK:
        for (Node *x = s->items; x; x = x->next) aug_stmt(x);
        break;
    case NK_SWITCH:                       /* 2026-12-05：switch 臂内循环同样增补 */
        for (Node *arm = s->items; arm; arm = arm->next)
            for (Node *x = arm->items; x; x = x->next) aug_stmt(x);
        break;
    default:
        break;
    }
}

static char *throw_stmt(Node *s, LowerCtx *c) {
    if (!s->a) return lo_strdup("__ex_rth = 1;");
    char *ce = l_expr(s->a, c, 0);
    if (s->throw_cls) {
        char *cf = l_flat(s->throw_cls);
        char *call = lo_printf("__throw_obj(&(%s), sizeof(struct %s), %s_tiid);",
                               ce, cf, cf);
        if (c->tryd > 0)
            return c->eh_suppress ? lo_printf("%s __ex_new = 1;", call) : call;
        const char *retz = c->ret_void ? "return;" : "return 0;";
        return lo_printf("%s %s  /* throw 即返——本帧展开起点 */", call, retz);
    }
    int ti = (s->a->sty && s->a->sty->kind == TY_CHAR) ? 2 : 1;
    char *call = lo_printf("__throw(%s, %d);", ce, ti);
    if (c->tryd > 0)
        return c->eh_suppress ? lo_printf("%s __ex_new = 1;", call) : call;
    const char *retz = c->ret_void ? "return;" : "return 0;";
    return lo_printf("%s %s  /* throw 即返——本帧展开起点 */", call, retz);
}

static char *try_stmt(Node *s, LowerCtx *c, int is_const) {
    for (Node *x = l_body_first(s->a); x; x = x->next) aug_stmt(x);
    c->tryd++;
    LowerCtx tc = *c;
    tc.store = l_store_child(c->store);
    tc.dtors = l_dtor_child(c->dtors);
    char *parts = lo_strdup("");
    for (Node *x = l_body_first(s->a); x; x = x->next) {
        char *one = NULL;
        if (x->k == NK_VARDECL && x->a && l_has_call(x->a)) {
            /* 声明提升（不守卫）+ 赋值守卫（decl/uses 作用域割裂防御） */
            char *base = lo_strdup(type_name(x->ty));
            const char *cpre = (x->ty && x->ty->is_const) ? "const " : "";
            char *ce = l_expr(x->a, &tc, 0);
            char *decl = lo_printf("%s%s %s;", cpre, base, x->s);
            char *asg = lo_printf("if (!__ex_active) { %s = %s; }", x->s, ce);
            one = lo_printf("%s %s", decl, asg);
        } else if (x->k == NK_VARDECL) {
            one = l_stmt(x, &tc, is_const);    /* 纯声明不守卫 */
        } else {
            one = lo_printf("if (!__ex_active) { %s }",
                            l_stmt(x, &tc, is_const));
        }
        parts = parts[0] ? lo_printf("%s %s", parts, one) : one;
    }
    c->tryd--;
    char *chain = lo_strdup("");
    for (Node *arm = s->items; arm; arm = arm->next) {
        char *arm_s;
        if (!arm->ty) {
            LowerCtx cc = *c;
            cc.store = l_store_child(c->store);
            cc.dtors = l_dtor_child(c->dtors);
            cc.eh_suppress = 1;
            char *body = l_stmts(l_body_first(arm->b), &cc, is_const);
            char *tail = l_ends_return(arm->b) ? lo_strdup("") :
                lo_printf("%s if (!__ex_rth && !__ex_new) "
                          "{ __ex_active = 0; } __ex_rth = 0; __ex_new = 0;",
                          l_scope_dtors(&cc));
            arm_s = lo_printf("if (1) { %s %s }", body, tail);
        } else if (arm->ty->kind == TY_REF) {
            const char *cls = arm->ty->pointee->name;
            char *cf = l_flat(cls);
            char *hname = lo_printf("__cm_%d", l_dc_next_seq());
            char *acc = lo_strdup("");
            for (int i = 0; i < GS->nclasses; i++) {
                const char *k = GS->classes[i]->key;
                if (strcmp(k, cls) && l_is_ancestor(GS, cls, k)) {
                    char *sym = lo_printf("%s_tiid", l_flat(k));
                    acc = acc[0] ? lo_printf("%s;%s", acc, sym) : sym;
                }
            }
            char *base_sym = lo_printf("%s_tiid", cf);
            l_cm_add(hname, base_sym);
            char *tmp = lo_strdup(acc);
            char *save = NULL;
            for (char *t = strtok_r(tmp, ";", &save); t;
                 t = strtok_r(NULL, ";", &save))
                l_cm_add(hname, t);
            LowerCtx cc = *c;
            cc.sc = sema_scope_new(c->sc);
            cc.store = l_store_child(c->store);
            cc.dtors = l_dtor_child(c->dtors);
            cc.eh_suppress = 1;
            sema_sc_declare(cc.sc, arm->s, arm->ty);
            char *body = l_stmts(l_body_first(arm->b), &cc, is_const);
            char *tail = l_ends_return(arm->b) ? lo_strdup("") :
                lo_printf("%s if (!__ex_rth && !__ex_new) { __ex_active = 0; } "
                          "__ex_rth = 0; __ex_new = 0;", l_scope_dtors(&cc));
            arm_s = lo_printf(
                "if (%s(__ex_ti)) { struct %s *%s = (struct %s *)__ex_obj; "
                "%s %s }",
                hname, cf, arm->s, cf, body, tail);
        } else {
            int ti = arm->ty->kind == TY_CHAR ? 2 : 1;
            LowerCtx cc = *c;
            cc.sc = sema_scope_new(c->sc);
            cc.store = l_store_child(c->store);
            cc.dtors = l_dtor_child(c->dtors);
            cc.eh_suppress = 1;
            sema_sc_declare(cc.sc, arm->s, arm->ty);
            char *body = l_stmts(l_body_first(arm->b), &cc, is_const);
            char *tail = l_ends_return(arm->b) ? lo_strdup("") :
                lo_printf("%s if (!__ex_rth && !__ex_new) { __ex_active = 0; } "
                          "__ex_rth = 0; __ex_new = 0;", l_scope_dtors(&cc));
            arm_s = lo_printf(
                "if (__ex_ti == %d) { int %s = __ex_obj; %s %s }",
                ti, arm->s, body, tail);
        }
        chain = chain[0] ? lo_printf("%s else %s", chain, arm_s) : arm_s;
    }
    if (c->terminate && c->tryd == 0)
        chain = lo_printf("%s else { return 134; }", chain);
    /* 0.1.20 根修：try 体生成独立 C 块，块内声明不再平铺到函数级。 */
    char *tdt = l_scope_dtors(&tc);
    if (parts[0])
        return tdt[0]
            ? lo_printf("{ %s %s }if (__ex_active) { %s }", parts, tdt, chain)
            : lo_printf("{ %s }if (__ex_active) { %s }", parts, chain);
    return lo_printf("{ }if (__ex_active) { %s }", chain);
}

char *l_stmt_eh(Node *s, LowerCtx *c, int is_const) {
    if (s->k == NK_THROW) return throw_stmt(s, c);
    return try_stmt(s, c, is_const);
}
