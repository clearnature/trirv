/* cpp_sema_clinst.c —— 0.1.6 P8：类模板惰性实例化
 * （对齐 cpp_sema.py 113-237：_try_class_inst/_instantiate_spec/
 * _tflat/_instantiate_class/_subst_class）。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

extern Sema *GS;
Node *ast_deep_copy(Node *n);

static int seen_inst(Sema *S, const char *n) {
    for (int i = 0; i < S->ncls_insts; i++)
        if (!strcmp(S->cls_insts[i], n)) return 1;
    return 0;
}
static void mark_inst(Sema *S, const char *n) {
    sema_ptrs_push((void ***)&S->cls_insts, &S->ncls_insts,
                   &S->cls_insts_cap, strdup(n));
}

/* "int__char" → ["int","char"]（按精确 "__" 切分） */
static int split2(const char *s, char **out, int cap) {
    int n = 0;
    const char *p = s;
    while (*p) {
        const char *q = strstr(p, "__");
        size_t len = q ? (size_t)(q - p) : strlen(p);
        if (n < cap) {
            char *seg = malloc(len + 1);
            memcpy(seg, p, len);
            seg[len] = 0;
            out[n] = seg;
        }
        n++;
        if (!q) break;
        p = q + 2;
    }
    return n;
}

static CType *tflat(const char *a) {
    if (!strcmp(a, "int") || !strcmp(a, "size_t")) return ctype_int(0);
    if (!strcmp(a, "char")) return ctype_char(0);
    if (!strcmp(a, "bool")) return ctype_bool(0);
    return NULL;                    /* 类实参嵌套=子集边界 */
}

static void flat_name(char *out, size_t cap, const char *in) {
    size_t j = 0;
    for (const char *q = in; *q && j + 1 < cap; q++) {
        if (q[0] == ':' && q[1] == ':') { out[j++] = '_'; q++; }
        else out[j++] = *q;
    }
    out[j] = 0;
}

static void items_append(Node *cls, Node *n) {
    n->next = NULL;
    if (!cls->items) { cls->items = n; return; }
    Node *t = cls->items;
    while (t->next) t = t->next;
    t->next = n;
}

static void decls_append(Sema *S, Node *n) {
    n->next = NULL;
    if (!S->decls_list) { S->decls_list = n; return; }
    Node *t = S->decls_list;
    while (t->next) { if (t == n) return; t = t->next; }
    if (t != n) t->next = n;
}

/* 类模板体替换（Python 213-237） */
static void subst_class(Sema *S, Node *clone, Node *tmpl, CType **concs,
                        int n) {
    Node *tv = tmpl->items;
    for (int i = 0; i < n && tv; i++, tv = tv->next) {
        const char *tvar = tv->s;
        CType *conc = concs[i];
        char seg[256], inst_flat[512];
        flat_name(seg, sizeof(seg), type_name(conc));
        snprintf(inst_flat, sizeof(inst_flat), "%s__%s", tmpl->s, seg);
        for (Node *m = clone->items; m; m = m->next) {
            if (m->k == NK_MEMBERDECL || m->k == NK_STATDECL) {
                if (m->ty && ctype_kind(m->ty) == CTY_CLASS &&
                    !strcmp(ctype_name(m->ty), tvar))
                    m->ty = ctype_copy(conc);
            } else if (m->k == NK_CTOR) {
                for (Node *p = m->items; p; p = p->next)
                    if (p->ty && ctype_kind(p->ty) == CTY_CLASS &&
                        !strcmp(ctype_name(p->ty), tvar))
                        p->ty = ctype_copy(conc);
            }
        }
        for (Node *m = clone->items; m; m = m->next) {
            if (m->k == NK_METHOD)
                sema_subst_decl(S, m, tvar, conc, tmpl->s, inst_flat);
            else if (m->k == NK_DTOR && m->b)
                for (Node *x = m->b; x; x = x->next)
                    sema_subst_stmt(S, x, tvar, conc, tmpl->s, inst_flat);
            else if (m->k == NK_CTOR && m->b)
                for (Node *x = m->b; x; x = x->next)
                    sema_subst_stmt(S, x, tvar, conc, tmpl->s, inst_flat);
        }
    }
}

static const char *inst_class(Sema *S, Node *tmpl, CType **concs, int n,
                              const char *inst_name) {
    if (seen_inst(S, inst_name)) return inst_name;
    mark_inst(S, inst_name);
    Node *clone = ast_deep_copy(tmpl->a);      /* ClassDecl */
    clone->s = strdup(inst_name);
    clone->s2 = NULL;
    clone->ns = NULL;
    clone->nested_in = NULL;
    clone->forward = 0;
    clone->next = NULL;
    subst_class(S, clone, tmpl, concs, n);
    /* 外联方法并入：同名同参数量 → 体并入声明（C++ 法） */
    for (Node *w = tmpl->b; w; w = w->next) {
        Node *md = ast_deep_copy(w->a);
        Node *tv = tmpl->items;
        for (int i = 0; i < n && tv; i++, tv = tv->next)
            sema_subst_decl(S, md, tv->s, concs[i], tmpl->s, inst_name);
        Node *hit = NULL;
        for (Node *m = clone->items; m; m = m->next)
            if (m->k == NK_METHOD && !strcmp(m->s, md->s) &&
                ast_count(m->items) == ast_count(md->items)) { hit = m; break; }
        if (hit) {
            hit->b = md->b;
            hit->items = md->items;
            hit->f1 = FCLR(hit->f1, F_CONST) + FBIT(md->f1, F_CONST) * F_CONST;
        } else {
            items_append(clone, md);
        }
    }
    /* 外联 ctor 并入（仅形参类型替换——Python 195-207 口径） */
    for (Node *w = tmpl->c; w; w = w->next) {
        Node *c2 = ast_deep_copy(w->a);
        Node *tv = tmpl->items;
        for (int i = 0; i < n && tv; i++, tv = tv->next)
            for (Node *p = c2->items; p; p = p->next)
                if (p->ty && ctype_kind(p->ty) == CTY_CLASS &&
                    !strcmp(ctype_name(p->ty), tv->s))
                    p->ty = ctype_copy(concs[i]);
        Node *hit = NULL;
        for (Node *m = clone->items; m; m = m->next)
            if (m->k == NK_CTOR && ast_count(m->items) == ast_count(c2->items)
                && !m->b) { hit = m; break; }
        if (hit) {
            hit->b = c2->b;
            hit->c = c2->c;
            hit->items = c2->items;
        } else {
            items_append(clone, c2);
        }
    }
    sema_cl_fill_check(S, clone, inst_name);
    decls_append(S, clone);
    return inst_name;
}

static const char *inst_spec(Sema *S, Node *spec_cd, const char *inst_name) {
    if (seen_inst(S, inst_name)) return inst_name;
    mark_inst(S, inst_name);
    Node *clone = ast_deep_copy(spec_cd);
    clone->s = strdup(inst_name);
    clone->s2 = NULL;
    clone->ns = NULL;
    clone->nested_in = NULL;
    clone->forward = 0;
    clone->next = NULL;
    sema_cl_fill_check(S, clone, inst_name);
    decls_append(S, clone);
    return inst_name;
}

const char *sema_try_class_inst(Sema *S, const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < S->nclass_templates; i++) {
        Node *tmpl = S->class_templates[i];
        const char *tkey = tmpl->s;
        size_t tl = strlen(tkey);
        if (strncmp(name, tkey, tl) || strncmp(name + tl, "__", 2)) continue;
        /* 全特化命中：特化体直接用（无替换） */
        for (Node *sp = tmpl->d; sp; sp = sp->next)
            if (!strcmp(sp->s, name)) {
                inst_spec(S, sp->a, name);
                return strdup(name);
            }
        char *parts[16];
        int np = split2(name + tl + 2, parts, 16);
        int ntv = ast_count(tmpl->items);
        if (np > ntv) continue;
        CType *concs[16];
        int ok = 1;
        for (int j = 0; j < np; j++) {
            CType *t = tflat(parts[j]);
            if (!t) { ok = 0; break; }
            concs[j] = t;
        }
        if (!ok) continue;
        if (np < ntv) {
            Node *tv = tmpl->items;
            for (int j = 0; j < np; j++) tv = tv->next;
            for (int j = np; j < ntv; j++, tv = tv->next)
                if (!tv || !tv->ty)
                    sema_error("E0", "模板实参数不足且缺省位无默认");
                else
                    concs[j] = ctype_copy(tv->ty);
        }
        inst_class(S, tmpl, concs, ntv, name);
        return strdup(name);
    }
    return NULL;
}
