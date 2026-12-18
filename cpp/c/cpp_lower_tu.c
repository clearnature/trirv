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
static char **HO_V; static char **HO_C; static char **HO_F; static int NHO, CAPHO;
static int RAII_SEQ;

int l_raii_seq_next(void) { return ++RAII_SEQ; }

static void ho_add(Node *n, int intry) {
    if (NHO >= CAPHO) {
        CAPHO = CAPHO ? CAPHO * 2 : 8;
        HO_V = realloc(HO_V, sizeof(char *) * (size_t)CAPHO);
        HO_C = realloc(HO_C, sizeof(char *) * (size_t)CAPHO);
        HO_F = realloc(HO_F, sizeof(char *) * (size_t)CAPHO);
    }
    RAII_SEQ++;
    n->mname = lo_printf("__raii_%d_%s", RAII_SEQ, n->s2);
    /* 2026-12-05：守卫区（try 体/catch 臂体内）的对象带运行时构造标志——异常
     * 路径下析构序列按标志跳过未构造完成的对象；函数级用静态序（标志=NULL） */
    n->raii_flag = intry ? lo_printf("__raiiok_%d_%s", RAII_SEQ, n->s2) : NULL;
    HO_V[NHO] = n->mname;
    HO_C[NHO] = lo_strdup(n->s);
    HO_F[NHO] = n->raii_flag;
    NHO++;
}

static void ho_walk(Node *n, int intry) {
    for (; n; n = n->next) {
        switch (n->k) {
        case NK_CTORSTMT: ho_add(n, intry); break;
        case NK_BLOCK: ho_walk(n->items, intry); break;
        case NK_IF: ho_walk(n->b, intry); ho_walk(n->c, intry); break;
        case NK_WHILE: ho_walk(n->b, intry); break;
        case NK_FOR: ho_walk(n->a, intry); ho_walk(n->d, intry); break;
        case NK_TRY:
            /* 2026-12-05 根修：catch 臂语句在 arm->b（曾遍历 arm->a=臂体之外
             * 的槽位——臂内 RAII 存储从未提升，py≠c） */
            ho_walk(l_body_first(n->a), 1);       /* 守卫区：try 体 */
            for (Node *arm = n->items; arm; arm = arm->next)
                ho_walk(l_body_first(arm->b), 1); /* 守卫区：catch 臂体 */
            break;
        case NK_SWITCH:                     /* 2026-12-05 第一档 */
            for (Node *arm = n->items; arm; arm = arm->next) ho_walk(arm->items, intry);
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
    ho_walk(body, 0);
    for (int i = 0; i < NHO; i++)
        for (int j = i + 1; j < NHO; j++)
            if (strcmp(HO_V[i], HO_V[j]) > 0) {
                char *tv = HO_V[i]; HO_V[i] = HO_V[j]; HO_V[j] = tv;
                char *tc = HO_C[i]; HO_C[i] = HO_C[j]; HO_C[j] = tc;
                char *tf = HO_F[i]; HO_F[i] = HO_F[j]; HO_F[j] = tf;
            }
    char *out = lo_strdup("");
    for (int i = 0; i < NHO; i++) {
        out = lo_printf("%sstruct %s %s; ", out, l_flat(HO_C[i]), HO_V[i]);
        /* 标志须初始化（test79 宿主实证）：构造抛出时标志从未被赋值，未初始化
         * 栈内存非 0 → 对半构造对象调用析构。VM 上恰为 0 只是碰巧。 */
        if (HO_F[i]) out = lo_printf("%sint %s = 0; ", out, HO_F[i]);
    }
    return out;
}

/* X1-T0b：HIR 生产者读前导表（l_ctor_prelude 之后有效，已按存储名排序）。返回条数。 */
int l_ctor_prelude_table(const char ***vars, const char ***cls) {
    *vars = (const char **)HO_V;
    *cls = (const char **)HO_C;
    return NHO;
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
        c.ret_void = (m->ty && type_kind(m->ty) == TY_VOID) ? 1 : 0;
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
        c.ret_void = (f->ty && type_kind(f->ty) == TY_VOID) ? 1 : 0;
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
    l_eh_reset_tu();
    l_ctor_names_build(S, tu->a);              /* ctor 重载命名表（_ctor_fname） */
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
    l_emit_ctor_protos(S, tu);
    /* 自由函数前向声明：先调用后定义（2026-12-05 test81 实证——宿主 C 拒绝隐式
     * 声明；trirv_cc 宽松所以此前未暴露）。有函数体的自由函数各发一条原型。 */
    for (int i = 0; i < S->nfuncs; i++) {
        Node *f = S->funcs[i];
        if (!f->b) continue;
        char *params = join_params(f->items, 1);
        const char *mn = f->mname ? f->mname : f->s;
        lo_emit_unit(lo_printf("%s %s(%s);", l_render_ret(f->ty), mn, params));
    }
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        emit_methods(S, cd, root);
        l_emit_thunks(S, cd, root);
    }
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        l_emit_ctors(S, cd, root);
        l_emit_dtor(S, cd, root);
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
