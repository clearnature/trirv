/* cpp_lower_tu.c —— 0.1.6 P2：TU 装配 + 类/方法/ctor/自由函数/main
 * （对齐 cpp_lower.py 64-219 / 275-374 / 510-556 / 1130-1137）。
 * 虚表=P5、EH 序言=P7、模板实例体=P8（命中即 l_bug，不静默错编）。 */
#include "cpp_lower.h"
#include "cpp_mangle.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const char *ckey_of(Node *cd) { return cd->s2 ? cd->s2 : cd->s; }

static char *join_params(Node *params, int as_ref) {
    char *out = lo_strdup("");
    for (Node *p = params; p; p = p->next) {
        char *one = l_decl_param(p->ty, p->s);
        out = out[0] ? lo_printf("%s, %s", out, one) : one;
        (void)as_ref;
    }
    return out;
}

static void declare_params(Scope *sc, Node *params, int as_ref) {
    for (Node *p = params; p; p = p->next)
        sema_sc_declare(sc, p->s, as_ref ? l_obj_as_ref(p->ty) : p->ty);
}

static char *value_args(Node *args, LowerCtx *c) {
    char *out = lo_strdup("");
    for (Node *a = args; a; a = a->next) {
        char *p = l_expr(a, c, 0);
        out = out[0] ? lo_printf("%s, %s", out, p) : p;
    }
    return out;
}

/* ---- class → struct（Python decl_class 64-84）---- */
static char *decl_class(Sema *S, Node *cd) {
    ClassInfo *ci = sema_find_class(S, ckey_of(cd));
    if (!ci) return lo_strdup("");
    char *cname = l_flat(ci->key);
    char *parts = lo_strdup("");
    if (ci->nvslots && !ci->base) {
        parts = lo_printf("struct %s_v *__vtbl;", cname);
        parts = lo_printf("%s void *__owner;", parts);
    }
    for (int i = 0; i < ci->nbases; i++) {
        char *piece = i == 0
            ? lo_printf("struct %s __base;", l_flat(ci->bases[i]))
            : lo_printf("struct %s __base%d;", l_flat(ci->bases[i]), i);
        parts = parts[0] ? lo_printf("%s %s", parts, piece) : piece;
    }
    for (int i = 0; i < ci->nmems; i++) {
        char *piece = lo_printf("%s %s;", l_type_c(ci->mems[i].ty),
                                ci->mems[i].name);
        parts = parts[0] ? lo_printf("%s %s", parts, piece) : piece;
    }
    if (!parts[0]) return lo_printf("struct %s {};", cname);
    return lo_printf("struct %s { %s };", cname, parts);
}

/* ---- 方法（Python lower_methods 521-556）---- */
static void emit_methods(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, ckey_of(cd));
    if (!ci) return;
    char *cname = l_flat(ci->key);
    for (Node *m = ci->methods; m; m = m->next) {
        if (!m->b) continue;
        const char *sp = (m->f2 == 1 && m->s2) ? m->s2 : NULL;
        char *params = lo_strdup("");
        if (sp) {
            params = join_params(m->items, 0);
        } else if (m->f1 & F_STATIC) {
            params = join_params(m->items, 1);
        } else {
            char *this_t = (m->f1 & F_CONST)
                ? lo_printf("const struct %s *this_", cname)
                : lo_printf("struct %s *this_", cname);
            params = this_t;
            char *ps = join_params(m->items, 1);
            if (ps[0]) params = lo_printf("%s, %s", params, ps);
        }
        Scope *sc = sema_scope_new(root);
        declare_params(sc, m->items, sp ? 0 : 1);
        FnState fs = { m->fn_dtors, NULL };
        LowerCtx c;
        memset(&c, 0, sizeof(c));
        c.sc = sc; c.cls = ci->key;
        c.is_const = (m->f1 & F_CONST) ? 1 : 0;
        c.ret_void = (m->ty && m->ty->kind == TY_VOID) ? 1 : 0;
        c.method = m; c.fs = &fs; c.eh_flag = S->eh_flag;
        char *body = l_stmts(l_body_first(m->b), &c, c.is_const);
        char *ret = l_render_ret(m->ty);
        const char *mn = m->mname ? m->mname : m->s;
        char *fname = sp ? lo_printf("%s_%s", cname, sp) : lo_strdup(mn);
        if (!body[0])
            lo_emit_unit(lo_printf("%s %s(%s) { }", ret, fname, params));
        else
            lo_emit_unit(lo_printf("%s %s(%s) { %s }", ret, fname,
                                   params, body));
    }
}

/* ---- ctor（Python lower_ctors 275-358 的非虚/单基面）---- */
static void emit_ctors(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, ckey_of(cd));
    if (!ci) return;
    char *cname = l_flat(ci->key);
    for (Node *ct = ci->ctors; ct; ct = ct->next) {
        if (!ct->b) continue;
        char *params = lo_printf("struct %s *this_", cname);
        char *ps = join_params(ct->items, 1);
        if (ps[0]) params = lo_printf("%s, %s", params, ps);
        Scope *sc = sema_scope_new(root);
        declare_params(sc, ct->items, 1);
        FnState fs = { NULL, NULL };
        LowerCtx c;
        memset(&c, 0, sizeof(c));
        c.sc = sc; c.cls = ci->key; c.fs = &fs; c.eh_flag = S->eh_flag;
        char *body = lo_strdup("");
        int is_copy = l_ctor_is_copy(ct, ci->key);
        for (Node *in = ct->c; in; in = in->next) {
            char *rargs = value_args(in->items, &c);
            int bi = -1;
            for (int i = 0; i < ci->nbases; i++)
                if (!strcmp(ci->bases[i], in->s)) { bi = i; break; }
            char *part;
            if (bi >= 0) {
                char *recv = bi == 0
                    ? lo_printf("(struct %s *)this_", l_flat(ci->bases[bi]))
                    : lo_printf("&this_->__base%d", bi);
                part = lo_printf("%s_ctor(%s, %s);",
                                 l_flat(ci->bases[bi]), recv, rargs);
            } else {
                part = lo_printf("this_->%s = %s;", in->s, rargs);
            }
            body = body[0] ? lo_printf("%s %s", body, part) : part;
        }
        if (ci->nvslots) l_bug("ctor vtable 设定（P5）");
        char *ustmts = l_stmts(l_body_first(ct->b), &c, 0);
        if (ustmts[0]) body = body[0] ? lo_printf("%s %s", body, ustmts)
                                      : ustmts;
        char *cfname = is_copy ? lo_printf("%s_ctor_copy", cname)
                               : lo_printf("%s_ctor", cname);
        if (!body[0])
            lo_emit_unit(lo_printf("void %s(%s) { }", cfname, params));
        else
            lo_emit_unit(lo_printf("void %s(%s) { %s }", cfname, params,
                                   body));
    }
}

static void emit_dtor(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, ckey_of(cd));
    if (!ci || !ci->dtor) return;
    char *cname = l_flat(ci->key);
    Scope *sc = sema_scope_new(root);
    FnState fs = { NULL, NULL };
    LowerCtx c;
    memset(&c, 0, sizeof(c));
    c.sc = sc; c.cls = ci->key; c.fs = &fs; c.eh_flag = S->eh_flag;
    char *body = l_stmts(l_body_first(ci->dtor->b), &c, 0);
    if (!body[0])
        lo_emit_unit(lo_printf("void %s_dtor(struct %s *this_) { }",
                               cname, cname));
    else
        lo_emit_unit(lo_printf("void %s_dtor(struct %s *this_) { %s }",
                               cname, cname, body));
}

/* ---- 自由函数（Python lower_free_func 361-374）---- */
static void emit_free_funcs(Sema *S, Node *funcs, Scope *root) {
    for (Node *f = funcs; f; f = f->next) {
        char *params = join_params(f->items, 1);
        char *ret = l_render_ret(f->ty);
        const char *mn = f->mname ? f->mname : f->s;
        char *sig = lo_printf("%s %s(%s)", ret, mn, params);
        if (!f->b) { lo_emit_unit(lo_printf("%s;", sig)); continue; }
        Scope *sc = sema_scope_new(root);
        declare_params(sc, f->items, 1);
        FnState fs = { f->fn_dtors, NULL };
        LowerCtx c;
        memset(&c, 0, sizeof(c));
        c.sc = sc; c.method = f; c.fs = &fs; c.eh_flag = S->eh_flag;
        c.ret_void = (f->ty && f->ty->kind == TY_VOID) ? 1 : 0;
        char *body = l_stmts(l_body_first(f->b), &c, 0);
        for (Node *n = f->fn_dtors; n; n = n->next) {
            char *dt = lo_printf("%s_dtor(&%s);", l_flat(n->s2), n->s);
            body = body[0] ? lo_printf("%s %s", body, dt) : dt;
        }
        if (!body[0])
            lo_emit_unit(lo_printf("%s { }", sig));
        else
            lo_emit_unit(lo_printf("%s { %s }", sig, body));
    }
}

/* ---- main（Python lower_main 1130-1137）---- */
static void emit_main(Sema *S, Node *tu, Scope *root) {
    Scope *sc = sema_scope_new(root);
    FnState fs = { S->main_dtors, NULL };
    LowerCtx c;
    memset(&c, 0, sizeof(c));
    c.sc = sc; c.terminate = 1; c.fs = &fs; c.eh_flag = S->eh_flag;
    char *body = l_stmts(l_body_first(tu->main_body), &c, 0);
    char *tail = lo_strdup("");
    for (Node *n = S->main_dtors; n; n = n->next)
        tail = lo_printf("%s%s_dtor(&%s); ", tail, l_flat(n->s2), n->s);
    lo_emit_unit(lo_printf("int main(void) { %s%s }", body, tail));
}

static void emit_globals(Node *gdecls, Node *sdefs) {
    LowerCtx c;
    memset(&c, 0, sizeof(c));
    for (Node *g = gdecls; g; g = g->next) {
        if (g->k != NK_VARDECL) continue;
        char *base = lo_strdup(type_name(g->ty));
        if (g->a)
            lo_emit_unit(lo_printf("%s %s = %s;", base, g->s,
                                   l_expr(g->a, &c, 0)));
        else
            lo_emit_unit(lo_printf("%s %s;", base, g->s));
    }
    for (Node *sd = sdefs; sd; sd = sd->next) {
        char *base = lo_strdup(type_name(sd->ty));
        char *nm = lo_printf("%s_%s", l_flat(sd->s2), sd->s);
        if (sd->a)
            lo_emit_unit(lo_printf("%s %s = %s;", base, nm,
                                   l_expr(sd->a, &c, 0)));
        else
            lo_emit_unit(lo_printf("%s %s;", base, nm));
    }
}

int lower_tu_run(Sema *S, Node *tu, const char *out_path) {
    lo_reset_out();
    /* mname 赋值（Python lower_tu 95-101 的兜底面） */
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = sema_find_class(S, ckey_of(cd));
        if (!ci) continue;
        for (Node *m = ci->methods; m; m = m->next) {
            if (m->mname) continue;
            m->mname = (m->f2 == 1 && m->s2) ? lo_strdup(m->s)
                                             : mangle_method(ci->key, m);
        }
    }
    for (Node *f = tu->b; f; f = f->next)
        if (!f->mname) f->mname = mangle_function(f);
    if (S->eh_flag) l_bug("EH 序言（P7）");
    Scope *root = sema_scope_new(NULL);
    for (Node *g = tu->c; g; g = g->next)
        if (g->k == NK_VARDECL) sema_sc_declare(root, g->s, g->ty);
    int n = 0;
    Node **order = l_class_order(S, tu->a, &n);
    for (int i = 0; i < n; i++) {
        ClassInfo *ci = sema_find_class(S, ckey_of(order[i]));
        if (ci && ci->nvslots) l_bug("虚表（P5）");
        lo_emit_unit(decl_class(S, order[i]));
    }
    int tiid = 0;
    for (int i = 0; i < n; i++) {
        tiid++;
        ClassInfo *ci = sema_find_class(S, ckey_of(order[i]));
        if (ci && ci->nvslots) continue;
        char *fk = l_flat(ckey_of(order[i]));
        char *key = lo_strdup(ckey_of(order[i]));
        lo_emit_unit(lo_printf("char %s_ti[] = \"%s\";", fk, key));
        lo_emit_unit(lo_printf("int %s_tiid = %d;", fk, tiid * 11));
    }
    emit_globals(tu->c, tu->d);
    for (Node *cd = tu->a; cd; cd = cd->next)
        if (!cd->forward) emit_methods(S, cd, root);
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        emit_ctors(S, cd, root);
        emit_dtor(S, cd, root);
    }
    emit_free_funcs(S, tu->b, root);
    emit_main(S, tu, root);
    FILE *fp = fopen(out_path, "w");
    if (!fp) { perror(out_path); return 2; }
    fputs(lo_out(), fp);
    fputc('\n', fp);
    fclose(fp);
    return 0;
}
