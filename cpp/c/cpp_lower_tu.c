/* cpp_lower_tu.c —— 0.1.6 P2：TU 装配 + 类/方法/ctor/自由函数/main
 * （对齐 cpp_lower.py 64-219 / 275-374 / 510-556 / 1130-1137）。
 * 虚表=P5、EH 序言=P7、模板实例体=P8（命中即 l_bug，不静默错编）。 */
#include "cpp_lower.h"
#include "cpp_mangle.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const char *tu_ckey_of(Node *cd) { return cd->s2 ? cd->s2 : cd->s; }

static char *join_params(Node *params, int as_ref) {
    char *out = lo_strdup("");
    for (Node *p = params; p; p = p->next) {
        char *one = l_decl_param(p->ty, p->s);
        out = out[0] ? lo_printf("%s, %s", out, one) : one;
        (void)as_ref;
    }
    return out;
}

static void tu_declare_params(Scope *sc, Node *params, int as_ref) {
    for (Node *p = params; p; p = p->next)
        sema_sc_declare(sc, p->s, as_ref ? l_obj_as_ref(p->ty) : p->ty);
}

/* ---- 0.1.20 根修：RAII 存储声明提升 ----
 * cpp 的 dtor 语义是函数级粒度，对象存储必须覆盖整个函数；但 CtorStmt
 * 原先把 struct 声明留在 try/if 块内，块外 dtor 就会引用越界变量。
 * 按源码顺序收集所有 CtorStmt，排序后生成函数前导声明；声明点只留
 * ctor 调用。同名 RAII 对象在函数内重复 = 当前 C 前导无法无歧义表达，
 * 诚实拒绝（0.1.21 做符号绑定级重命名）。 */
static char **HO_V; static char **HO_C; static int NHO, CAPHO;
static int RAII_SEQ;

static void ho_add(Node *n) {
    if (NHO >= CAPHO) {
        CAPHO = CAPHO ? CAPHO * 2 : 8;
        HO_V = realloc(HO_V, sizeof(char *) * (size_t)CAPHO);
        HO_C = realloc(HO_C, sizeof(char *) * (size_t)CAPHO);
    }
    RAII_SEQ++;
    n->mname = lo_printf("__raii_%d_%s", RAII_SEQ, n->s2);
    HO_V[NHO] = n->mname;
    HO_C[NHO] = lo_strdup(n->s);
    NHO++;
}

static void ho_walk(Node *n) {
    for (; n; n = n->next) {
        switch (n->k) {
        case NK_CTORSTMT: ho_add(n); break;
        case NK_BLOCK: ho_walk(n->items); break;
        case NK_IF: ho_walk(n->b); ho_walk(n->c); break;
        case NK_WHILE: ho_walk(n->b); break;
        case NK_FOR: ho_walk(n->a); ho_walk(n->b); ho_walk(n->c); ho_walk(n->d); break;
        case NK_TRY:
            ho_walk(n->a);
            for (Node *arm = n->items; arm; arm = arm->next) ho_walk(arm->a);
            break;
        case NK_SWITCH:                     /* 2026-12-05 第一档 */
            for (Node *arm = n->items; arm; arm = arm->next) ho_walk(arm->items);
            break;
        default: break;
        }
    }
}

int l_ctor_hoisted(const char *var) {
    for (int i = 0; i < NHO; i++) if (!strcmp(HO_V[i], var)) return 1;
    return 0;
}

char *l_ctor_prelude(Node *body) {
    NHO = 0;
    RAII_SEQ = 0;
    ho_walk(body);
    for (int i = 0; i < NHO; i++)
        for (int j = i + 1; j < NHO; j++)
            if (strcmp(HO_V[i], HO_V[j]) > 0) {
                char *tv = HO_V[i]; HO_V[i] = HO_V[j]; HO_V[j] = tv;
                char *tc = HO_C[i]; HO_C[i] = HO_C[j]; HO_C[j] = tc;
            }
    char *out = lo_strdup("");
    for (int i = 0; i < NHO; i++)
        out = lo_printf("%sstruct %s %s; ", out, l_flat(HO_C[i]), HO_V[i]);
    return out;
}

static char *tu_value_args(Node *args, LowerCtx *c) {
    char *out = lo_strdup("");
    for (Node *a = args; a; a = a->next) {
        char *p = l_expr(a, c, 0);
        out = out[0] ? lo_printf("%s, %s", out, p) : p;
    }
    return out;
}

/* ---- class → struct（Python decl_class 64-84）---- */
static char *decl_class(Sema *S, Node *cd) {
    ClassInfo *ci = sema_find_class(S, tu_ckey_of(cd));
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
    ClassInfo *ci = sema_find_class(S, tu_ckey_of(cd));
    if (!ci) return;
    char *cname = l_flat(ci->key);
    for (Node *m = ci->methods; m; m = m->next) {
        if (!m->b) continue;
        const char *sp = (m->f2 == 1 && m->s2) ? m->s2 : NULL;
        char *params = lo_strdup("");
        if (sp) {
            params = join_params(m->items, 0);
        } else if (FBIT(m->f1, F_STATIC)) {
            params = join_params(m->items, 1);
        } else {
            char *this_t = (FBIT(m->f1, F_CONST))
                ? lo_printf("const struct %s *this_", cname)
                : lo_printf("struct %s *this_", cname);
            params = this_t;
            char *ps = join_params(m->items, 1);
            if (ps[0]) params = lo_printf("%s, %s", params, ps);
        }
        Scope *sc = sema_scope_new(root);
        tu_declare_params(sc, m->items, sp ? 0 : 1);
        FnState fs = { m->fn_dtors, NULL };
        LowerCtx c;
        memset(&c, 0, sizeof(c));
        c.sc = sc; c.cls = ci->key;
        c.is_const = (FBIT(m->f1, F_CONST)) ? 1 : 0;
        c.ret_void = (m->ty && m->ty->kind == TY_VOID) ? 1 : 0;
        c.method = m; c.fs = &fs; c.eh_flag = S->eh_flag;
        c.dtors = l_dtor_child(NULL);
        char *pre = l_ctor_prelude(l_body_first(m->b));
        char *body = l_stmts(l_body_first(m->b), &c, c.is_const);
        if (!l_ends_return(m->b)) {
            char *mdt = l_scope_dtors(&c);
            if (mdt[0]) body = body[0] ? lo_printf("%s %s", body, mdt) : mdt;
        }
        if (pre[0]) body = lo_printf("%s%s", pre, body);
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
    ClassInfo *ci = sema_find_class(S, tu_ckey_of(cd));
    if (!ci) return;
    char *cname = l_flat(ci->key);
    for (Node *ct = ci->ctors; ct; ct = ct->next) {
        if (!ct->b) continue;
        char *params = lo_printf("struct %s *this_", cname);
        char *ps = join_params(ct->items, 1);
        if (ps[0]) params = lo_printf("%s, %s", params, ps);
        Scope *sc = sema_scope_new(root);
        tu_declare_params(sc, ct->items, 1);
        FnState fs = { NULL, NULL };
        LowerCtx c;
        memset(&c, 0, sizeof(c));
        c.sc = sc; c.cls = ci->key; c.fs = &fs; c.eh_flag = S->eh_flag;
        c.dtors = l_dtor_child(NULL);
        char *body = lo_strdup("");
        int is_copy = l_ctor_is_copy(ct, ci->key);
        for (Node *in = ct->c; in; in = in->next) {
            char *rargs = tu_value_args(in->items, &c);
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
        if (ci->nvslots) {
            char *vset = l_ctor_vset(S, cd, ci);
            if (vset[0]) body = body[0] ? lo_printf("%s %s", body, vset) : vset;
        }
        char *pre = l_ctor_prelude(l_body_first(ct->b));
        char *ustmts = l_stmts(l_body_first(ct->b), &c, 0);
        char *cdt = l_scope_dtors(&c);
        if (cdt[0]) ustmts = ustmts[0] ? lo_printf("%s %s", ustmts, cdt) : cdt;
        if (ustmts[0]) body = body[0] ? lo_printf("%s %s", body, ustmts)
                                      : ustmts;
        if (pre[0]) body = lo_printf("%s%s", pre, body);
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
    ClassInfo *ci = sema_find_class(S, tu_ckey_of(cd));
    if (!ci || !ci->dtor) return;
    char *cname = l_flat(ci->key);
    Scope *sc = sema_scope_new(root);
    FnState fs = { NULL, NULL };
    LowerCtx c;
    memset(&c, 0, sizeof(c));
    c.sc = sc; c.cls = ci->key; c.fs = &fs; c.eh_flag = S->eh_flag;
    c.dtors = l_dtor_child(NULL);
    char *pre = l_ctor_prelude(l_body_first(ci->dtor->b));
    char *body = l_stmts(l_body_first(ci->dtor->b), &c, 0);
    char *ddt = l_scope_dtors(&c);
    if (ddt[0]) body = body[0] ? lo_printf("%s %s", body, ddt) : ddt;
    if (pre[0]) body = lo_printf("%s%s", pre, body);
    if (!body[0])
        lo_emit_unit(lo_printf("void %s_dtor(struct %s *this_) { }",
                               cname, cname));
    else
        lo_emit_unit(lo_printf("void %s_dtor(struct %s *this_) { %s }",
                               cname, cname, body));
}

/* ctor 前向声明（Python ctor_protos；test22 类方法先调后定义 ctor） */
static void emit_ctor_protos(Sema *S, Node *tu) {
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = sema_find_class(S, tu_ckey_of(cd));
        if (!ci) continue;
        char *cname = l_flat(ci->key);
        for (Node *ct = ci->ctors; ct; ct = ct->next) {
            char *params = lo_printf("struct %s *this_", cname);
            char *ps = join_params(ct->items, 1);
            if (ps[0]) params = lo_printf("%s, %s", params, ps);
            char *cfname = l_ctor_is_copy(ct, ci->key)
                ? lo_printf("%s_ctor_copy", cname)
                : lo_printf("%s_ctor", cname);
            lo_emit_unit(lo_printf("void %s(%s);", cfname, params));
        }
    }
}

/* ---- 自由函数（Python lower_free_func 361-374）---- */
static void emit_free_funcs(Sema *S, Scope *root) {
    for (int i = 0; i < S->nfuncs; i++) {
        Node *f = S->funcs[i];
        char *params = join_params(f->items, 1);
        char *ret = l_render_ret(f->ty);
        const char *mn = f->mname ? f->mname : f->s;
        char *sig = lo_printf("%s %s(%s)", ret, mn, params);
        if (!f->b) { lo_emit_unit(lo_printf("%s;", sig)); continue; }
        Scope *sc = sema_scope_new(root);
        tu_declare_params(sc, f->items, 1);
        FnState fs = { f->fn_dtors, NULL };
        LowerCtx c;
        memset(&c, 0, sizeof(c));
        c.sc = sc; c.method = f; c.fs = &fs; c.eh_flag = S->eh_flag;
        c.ret_void = (f->ty && f->ty->kind == TY_VOID) ? 1 : 0;
        c.dtors = l_dtor_child(NULL);
        char *pre = l_ctor_prelude(l_body_first(f->b));
        char *body = l_stmts(l_body_first(f->b), &c, 0);
        if (!l_ends_return(f->b)) {
            char *fdt = l_scope_dtors(&c);
            if (fdt[0]) body = body[0] ? lo_printf("%s %s", body, fdt) : fdt;
        }
        if (pre[0]) body = lo_printf("%s%s", pre, body);
        if (!body[0])
            lo_emit_unit(lo_printf("%s { }", sig));
        else
            lo_emit_unit(lo_printf("%s { %s }", sig, body));
    }
}

/* ---- main（Python lower_main 1130-1137）---- */
static char *build_main(Sema *S, Node *tu, Scope *root) {
    Scope *sc = sema_scope_new(root);
    FnState fs = { S->main_dtors, NULL };
    LowerCtx c;
    memset(&c, 0, sizeof(c));
    c.sc = sc; c.terminate = 1; c.fs = &fs; c.eh_flag = S->eh_flag;
    c.dtors = l_dtor_child(NULL);
    char *pre = l_ctor_prelude(l_body_first(tu->main_body));
    char *body = l_stmts(l_body_first(tu->main_body), &c, 0);
    if (!l_ends_return(tu->main_body)) {
        char *mdt = l_scope_dtors(&c);
        if (mdt[0]) body = body[0] ? lo_printf("%s %s", body, mdt) : mdt;
    }
    if (pre[0]) body = lo_printf("%s%s", pre, body);
    return lo_printf("int main(void) { %s }", body);
}

int lower_tu_run(Sema *S, Node *tu, const char *out_path) {
    lo_reset_out();
    l_dc_reset();
    /* mname 赋值（Python lower_tu 95-101 的兜底面） */
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = sema_find_class(S, tu_ckey_of(cd));
        if (!ci) continue;
        for (Node *m = ci->methods; m; m = m->next) {
            if (m->mname) continue;
            m->mname = (m->f2 == 1 && m->s2) ? lo_strdup(m->s)
                                             : mangle_method(ci->key, m);
        }
    }
    for (int i = 0; i < S->nfuncs; i++)
        if (!S->funcs[i]->mname) S->funcs[i]->mname = mangle_function(S->funcs[i]);
    Scope *root = sema_scope_new(NULL);
    for (Node *g = tu->c; g; g = g->next)
        if (g->k == NK_VARDECL) sema_sc_declare(root, g->s, g->ty);
    int n = 0;
    Node **order = l_class_order(S, tu->a, &n);
    l_emit_vtbls(S, order, n);                 /* vtbl_c 先于 struct（原型序） */
    for (int i = 0; i < n; i++)
        lo_emit_unit(decl_class(S, order[i]));
    int tiid = 0;
    for (int i = 0; i < n; i++) {
        tiid++;
        ClassInfo *ci = sema_find_class(S, tu_ckey_of(order[i]));
        if (ci && ci->nvslots) continue;
        char *fk = l_flat(tu_ckey_of(order[i]));
        char *key = lo_strdup(tu_ckey_of(order[i]));
        lo_emit_unit(lo_printf("char %s_ti[] = \"%s\";", fk, key));
        lo_emit_unit(lo_printf("int %s_tiid = %d;", fk, tiid * 11));
    }
    l_emit_globals(S, tu);
    l_emit_eh_prologue(S);
    lo_emit_unit("void *__tri_new(int sz);");
    lo_emit_unit("void __tri_delete(void *p);");
    emit_ctor_protos(S, tu);
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        emit_methods(S, cd, root);
        l_emit_thunks(S, cd, root);
    }
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        emit_ctors(S, cd, root);
        emit_dtor(S, cd, root);
    }
    emit_free_funcs(S, root);
    char *main_u = build_main(S, tu, root);    /* 先算 main（收集 DC 注册） */
    l_dc_flush();                              /* Python：helper 在 funcs 段、main 前 */
    l_cm_flush();
    lo_emit_unit(main_u);
    FILE *fp = fopen(out_path, "w");
    if (!fp) { perror(out_path); return 2; }
    fputs(lo_out(), fp);
    fputc('\n', fp);
    fclose(fp);
    return 0;
}
