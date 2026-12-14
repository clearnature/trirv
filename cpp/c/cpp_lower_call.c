/* cpp_lower_call.c —— 0.1.6 P2：调用/接收者（对齐 cpp_lower.py
 * 912-966 / 969-1126 的非虚路径；虚分派=P5、多基偏移=P9）。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

char *l_this_member(const char *name, const char *owner, LowerCtx *c) {
    if (!owner || !c->cls || !strcmp(owner, c->cls))
        return lo_printf("this_->%s", name);
    return lo_printf("((%sstruct %s *)this_)->%s",
                     c->is_const ? "const " : "", l_flat(owner), name);
}

char *l_this_recv(const char *owner, LowerCtx *c) {
    if (!owner || !c->cls || !strcmp(owner, c->cls))
        return lo_strdup("this_");
    /* 多基位 i>0 子对象取址=P9；P2 单基/同类 */
    return lo_printf("(%sstruct %s *)this_",
                     c->is_const ? "const " : "", l_flat(owner));
}

char *l_recv_expr(Node *o, LowerCtx *c) {
    if (!o) return lo_strdup("this_");
    if (o->k == NK_THIS)
        return l_this_recv(c->recv_owner, c);
    if (o->k == NK_ID) {
        if (o->ref_kind == RK_MEMBER) {
            if (o->sty && ctype_kind(o->sty) == CTY_PTR)
                return l_this_member(o->s, o->owner, c);
            return l_this_recv(o->owner, c);
        }
        const char *st = l_store_find(c, o->s);
        const char *nm = st ? st : o->s;
        CType *ty = c->sc ? sema_sc_find(c->sc, o->s) : NULL;
        if (ty && (ctype_kind(ty) == CTY_REF || ctype_kind(ty) == CTY_PTR))
            return lo_strdup(nm);
        return lo_printf("&%s", nm);
    }
    if (o->k == NK_METHODCALL)
        return l_expr(o, c, o->sty && ctype_kind(o->sty) == CTY_REF);
    if (o->k == NK_MEMBER && o->sty &&
        (ctype_kind(o->sty) == CTY_REF || ctype_kind(o->sty) == CTY_PTR))
        return l_expr(o, c, ctype_kind(o->sty) == CTY_REF);
    return lo_printf("&(%s)", l_expr(o, c, 0));
}

char *l_member_obj(Node *o, LowerCtx *c) {
    if (!o) return lo_strdup("");
    if (o->k == NK_THIS)
        return l_this_recv(NULL, c);
    if (o->k == NK_ID) {
        if (o->ref_kind == RK_MEMBER) {
            if (o->sty && ctype_kind(o->sty) == CTY_PTR)
                return l_this_member(o->s, o->owner, c);
            return l_this_recv(o->owner, c);
        }
        {
            const char *st = l_store_find(c, o->s);
            return lo_strdup(st ? st : o->s);
        }
    }
    int ref = o->sty && (ctype_kind(o->sty) == CTY_REF || ctype_kind(o->sty) == CTY_PTR);
    return l_expr(o, c, ref);
}

int l_form_is_ptr(const char *form, Node *o, LowerCtx *c) {
    (void)form;
    if (!o) return 0;
    if (o->k == NK_THIS) return 1;
    if (o->k == NK_ID) {
        CType *ty = c->sc ? sema_sc_find(c->sc, o->s) : NULL;
        return o->ref_kind == RK_MEMBER ||
               (ty && (ctype_kind(ty) == CTY_REF || ctype_kind(ty) == CTY_PTR)) ||
               (o->sty && ctype_kind(o->sty) == CTY_PTR);
    }
    /* 2026-12-05：引用/指针返回的接收者=指针本体（曾只认 ref） */
    return o->sty && (ctype_kind(o->sty) == CTY_REF || ctype_kind(o->sty) == CTY_PTR);
}

char *l_args(Node *args, LowerCtx *c) {
    char *out = lo_strdup("");
    for (Node *a = args; a; a = a->next) {
        char *part;
        if (a->bind == BIND_ADDR)
            part = lo_printf("&(%s)", l_expr(a, c, 0));
        else if (a->bind == BIND_REF)
            part = l_expr(a, c, 1);
        else
            part = l_expr(a, c, 0);
        out = out[0] ? lo_printf("%s, %s", out, part) : part;
    }
    return out;
}

static char *deref_wrap(char *s, Node *e, int want_ref) {
    if (want_ref || !e->sty || ctype_kind(e->sty) != CTY_REF) return s;
    return lo_printf("*(%s)", s);
}

/* 虚分派（Python 969-1053）：根=持有槽名的虚根；接收者子对象调整 */
static char *virtual_call(Node *e, LowerCtx *c, Node *meth, int want_ref) {
    const char *saved = c->recv_owner;
    c->recv_owner = e->sig_owner;
    CType *rc = e->a ? e->a->sty : NULL;
    const char *rn = rc ? ((ctype_kind(rc) == CTY_REF || ctype_kind(rc) == CTY_PTR)
                           ? ctype_name(ctype_pointee(rc)) : ctype_name(rc)) : NULL;
    const char *root = NULL;
    ClassInfo *rinfo = rn ? sema_find_class(GS, rn) : NULL;
    if (rinfo) {
        for (int b = 0; b < rinfo->nbases; b++) {
            const char *r = l_root_of(GS, rinfo->bases[b]);
            ClassInfo *ri = r ? sema_find_class(GS, r) : NULL;
            if (!ri) continue;
            int hit = 0;
            for (int k = 0; k < ri->nvslots; k++)
                if (!strcmp(ri->vslots[k], meth->s)) { hit = 1; break; }
            if (hit) { root = r; break; }
        }
    }
    if (!root && rn) root = l_root_of(GS, rn);
    if (!root && e->sig_owner) root = l_root_of(GS, e->sig_owner);
    if (!root && c->cls) root = l_root_of(GS, c->cls);
    char *recv = l_recv_expr(e->a, c);
    if (rc && root) {
        const char *rroot = rn ? l_root_of(GS, rn) : NULL;
        if (rroot && strcmp(rroot, root)) {
            ClassInfo *info = rn ? sema_find_class(GS, rn) : NULL;
            int idx = -1;
            if (info)
                for (int i = 0; i < info->nbases; i++)
                    if (!strcmp(l_root_of(GS, info->bases[i]), root)) {
                        idx = i; break;
                    }
            if (idx > 0)
                recv = lo_printf("&(%s.__base%d)", l_expr(e->a, c, 0), idx);
        }
    }
    char *args = l_args(e->items, c);
    c->recv_owner = saved;
    char *s = args[0]
        ? lo_printf("(*(struct %s_v **)%s)->%s(%s, %s)",
                    root ? l_flat(root) : "Object", recv, meth->s, recv, args)
        : lo_printf("(*(struct %s_v **)%s)->%s(%s)",
                    root ? l_flat(root) : "Object", recv, meth->s, recv);
    if (want_ref || !e->sty || ctype_kind(e->sty) != CTY_REF) return s;
    return lo_printf("*(%s)", s);
}

char *l_call(Node *e, LowerCtx *c, int want_ref) {
    Node *meth = e->sig;
    int is_mc = e->k == NK_METHODCALL;
    if (!meth) l_bug("调用缺 sig 注记");
    if ((FBIT(meth->f1, F_VIRTUAL)) && is_mc)
        return virtual_call(e, c, meth, want_ref);
    if (FBIT(meth->f1, F_STATIC)) {
        char *args = l_args(e->items, c);
        char *s = lo_printf("%s(%s)", meth->mname ? meth->mname : meth->s,
                            args);
        return deref_wrap(s, e, want_ref);
    }
    if (!is_mc) {                              /* 自由函数 */
        char *args = l_args(e->items, c);
        char *s = lo_printf("%s(%s)", meth->mname ? meth->mname : meth->s,
                            args);
        return deref_wrap(s, e, want_ref);
    }
    /* 普通成员：recv + args（Python 969-1104 非虚路径） */
    const char *saved = c->recv_owner;
    c->recv_owner = e->sig_owner;
    char *recv;
    if (e->recv_base)
        recv = lo_printf("&(%s.__base%d)", l_expr(e->a, c, 0), e->recv_base);
    else
        recv = l_recv_expr(e->a, c);
    char *args = l_args(e->items, c);
    c->recv_owner = saved;
    char *s = args[0]
        ? lo_printf("%s(%s, %s)", meth->mname ? meth->mname : meth->s,
                    recv, args)
        : lo_printf("%s(%s)", meth->mname ? meth->mname : meth->s, recv);
    return deref_wrap(s, e, want_ref);
}
