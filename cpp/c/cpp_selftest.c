/* cpp_selftest.c —— 0.1.10：helper 单元自检（mangle/class_size/类型渲染）。
 * 断言失败计数返回；tricpp selftest-units 入口。 */
#include "cpp_sema.h"
#include "cpp_mangle.h"
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static int PASS, FAIL;

static void eq(const char *what, const char *got, const char *want) {
    if (got && want && !strcmp(got, want)) { PASS++; return; }
    FAIL++;
    printf("  FAIL %s: got=[%s] want=[%s]\n", what,
           got ? got : "(null)", want ? want : "(null)");
}

static Node *mkparam(CType *ty) {
    Node *p = ast_new(NK_PARAM, 0);
    p->ty = ty;
    p->s = strdup("p");
    return p;
}

static Node *mkfunc(const char *name, const char *ns) {
    Node *f = ast_new(NK_FUNCDECL, 0);
    f->s = strdup(name);
    if (ns) f->ns = (char *)ns;
    return f;
}

static void chain(Node *f, Node *p) {
    if (!f->items) { f->items = p; return; }
    Node *t = f->items;
    while (t->next) t = t->next;
    t->next = p;
}

static void test_mangle(void) {
    Node *f = mkfunc("add", NULL);
    chain(f, mkparam(ctype_int(0)));
    chain(f, mkparam(ctype_int(0)));
    char *m = mangle_function(f);
    eq("mangle add(int,int)", m, "_Z3addii");

    Node *g = mkfunc("area", "geo");
    chain(g, mkparam(ctype_int(0)));
    chain(g, mkparam(ctype_int(0)));
    eq("mangle ns geo::area", mangle_function(g), "_ZN3geo4areaEii");

    Node *h = mkfunc("f", NULL);
    chain(h, mkparam(ctype_ref(ctype_int(1))));
    eq("mangle const ref", mangle_function(h), "_Z1fRKi");

    Node *k = mkfunc("f", NULL);
    chain(k, mkparam(ctype_ptr(ctype_int(0))));
    eq("mangle ptr", mangle_function(k), "_Z1fPi");

    Node *b = mkfunc("f", NULL);
    chain(b, mkparam(ctype_class("Box", 0)));
    eq("mangle class param", mangle_function(b), "_Z1f3Box");

    Node *meth = ast_new(NK_METHOD, 0);
    meth->s = strdup("operator+");
    meth->f1 = F_CONST;
    chain(meth, mkparam(ctype_ref(ctype_class("Vec", 1))));
    eq("mangle const operator+", mangle_method("Vec", meth),
       "_ZNK3VecplERK3Vec");

    Node *c = mkfunc("c_fn", NULL);
    c->f1 = 1;                                 /* c_link */
    eq("mangle extern C", mangle_function(c), "c_fn");
}

static void add_class(Sema *S, ClassInfo *ci) {
    sema_ptrs_push((void ***)&S->classes, &S->nclasses, &S->classes_cap, ci);
}

static void test_size(void) {
    Sema S;
    memset(&S, 0, sizeof(S));
    ClassInfo *a = calloc(1, sizeof(ClassInfo));
    a->key = strdup("A"); a->name = strdup("A");
    sema_mem_push(a, "x", ctype_int(0), 0);
    sema_mem_push(a, "y", ctype_int(0), 0);
    add_class(&S, a);
    if (sema_class_size(&S, "A") == 18) PASS++; else { FAIL++; puts("  FAIL size A"); }

    ClassInfo *v = calloc(1, sizeof(ClassInfo));
    v->key = strdup("V"); v->name = strdup("V");
    sema_vslot_push(v, "f");
    sema_mem_push(v, "x", ctype_int(0), 0);
    add_class(&S, v);
    if (sema_class_size(&S, "V") == 27) PASS++; else { FAIL++; puts("  FAIL size V"); }

    ClassInfo *w = calloc(1, sizeof(ClassInfo));
    w->key = strdup("W"); w->name = strdup("W");
    sema_mem_push(w, "a", ctype_class("A", 0), 0);
    sema_mem_push(w, "p", ctype_ptr(ctype_int(0)), 0);
    add_class(&S, w);
    if (sema_class_size(&S, "W") == 27) PASS++; else { FAIL++; puts("  FAIL size W"); }
}

static void test_render(void) {
    eq("flat ::", l_flat("geo::Box"), "geo_Box");
    eq("type ptr struct", l_type_c(ctype_ptr(ctype_class("Box", 0))),
       "struct Box *");
    eq("type const int", l_type_c(ctype_int(1)), "const int");
    eq("render ref ret", l_render_ret(ctype_ref(ctype_int(0))), "int *");
    eq("decl param ref", l_decl_param(ctype_ref(ctype_int(0)), "r"), "int *r");
}

int cpp_selftest_units(void) {
    PASS = FAIL = 0;
    ctype_selftest();
    test_mangle();
    test_size();
    test_render();
    printf("units: %d PASS / %d FAIL\n", PASS, FAIL);
    return FAIL ? 1 : 0;
}
