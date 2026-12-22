/* cpp_lower_call.c —— 0.1.6 P2：调用/接收者（对齐 cpp_lower.py
 * 912-966 / 969-1126 的非虚路径；虚分派=P5、多基偏移=P9）。
 *
 * T2-b-0：基子对象调整统一建成「基路径」（逐层基槽位下标，见 l_base_path）。
 * 此前只有「单个直接基下标」（recv_base）+「不调偏移的 this_ 强转」两种建模：
 * 位 i>0 基的数据成员 / 间接基 / 指针值上转全部静默算错，指针接收者的跳转还
 * 发成点号（编不出）。路径全零（位 0 链）= 零调整，沿用原文本——既有降级输出
 * 逐字节不变。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

/* 当前类 → 声明类 owner 的基路径；owner 必为祖先（sema 已解析），求不出 =
 * 深度超限 = 硬报错（定长表纪律：不静默退回强转）。 */
static int cls_path(const char *cls, const char *owner, int *path) {
    int n = l_base_path(GS, cls, owner, path, S_MAX_BASEPATH);
    if (n < 0) l_bug("基路径求不出（深度超限或非祖先）");
    return n;
}

char *l_this_member(const char *name, const char *owner, LowerCtx *c) {
    if (!owner || !c->cls || !strcmp(owner, c->cls))
        return lo_printf("this_->%s", name);
    int path[S_MAX_BASEPATH];
    int n = cls_path(c->cls, owner, path);
    /* 位 i>0 基的数据成员：子对象路径（DEF-MB-MEMBER-OFFSET-01）；单箭头形态
     * `(&this_->__base1)->m`（T2-b-0b：此前发 `this_->__base1.m` 混合链，C 前端 HIR 路径回退） */
    if (l_path_shifted_from(GS, c->cls, path, n))
        return l_sub_member("this_", path, n, name);
    return lo_printf("((%sstruct %s *)this_)->%s",
                     c->is_const ? "const " : "", l_flat(owner), name);
}

char *l_this_recv(const char *owner, LowerCtx *c) {
    if (!owner || !c->cls || !strcmp(owner, c->cls))
        return lo_strdup("this_");
    int path[S_MAX_BASEPATH];
    int n = cls_path(c->cls, owner, path);
    /* 位 i>0 基子对象取址（DEF-MB-PTR-PATH-01 的隐式 this 面：此前发
     * &(this_.__base1)，对指针用了点号） */
    if (l_path_shifted_from(GS, c->cls, path, n))
        return l_sub_addr("this_", path, n);
    /* P2 单基 / 位 0 链：零调整 */
    return lo_printf("(%sstruct %s *)this_",
                     c->is_const ? "const " : "", l_flat(owner));
}

/* 表达式的求值结果是指针（类指针 / 类引用——降级里引用即指针）？缺省 / this=是 */
static int obj_is_ptr(Node *o) {
    if (!o || o->k == NK_THIS) return 1;
    return o->sty && (ctype_is_ref(o->sty) || type_kind(o->sty) == TY_PTR);
}

/* 接收者的静态类键（类指针 / 类引用 / 类对象；判不出 = NULL） */
static const char *recv_class(Node *o) {
    CType *t = o ? o->sty : NULL;
    if (!t) return NULL;
    if (ctype_is_ref(t) || type_kind(t) == TY_PTR) t = ctype_pointee(t);
    if (!t || type_kind(t) != TY_STRUCT) return NULL;
    return ctype_name(t);
}

/* 接收者 o（静态类 ocls）调声明类 owner 的成员：路径含非零跳 → 基子对象取址；
 * 否则 NULL（零调整，调用方沿用原接收者文本）。接收者是指针 / 引用时首跳 ->
 * （DEF-MB-PTR-PATH-01：此前对指针接收者发 &(pd.__base1)），对象接收者用 .。 */
static char *recv_hop(Node *o, LowerCtx *c, const char *ocls, const char *owner) {
    if (!ocls || !owner || !strcmp(ocls, owner)) return NULL;
    int path[S_MAX_BASEPATH];
    int n = l_base_path(GS, ocls, owner, path, S_MAX_BASEPATH);
    if (n <= 0 || !l_path_shifted_from(GS, ocls, path, n)) return NULL;
    if (!o || o->k == NK_THIS) return l_this_recv(owner, c);
    int ptr = obj_is_ptr(o);
    if (ptr) return l_sub_addr(l_expr(o, c, ptr), path, n);   /* T2-b-0b：单箭头形态 */
    return l_obj_addr(l_expr(o, c, ptr), path, n);            /* 对象接收者：首跳点号其后箭头 */
}

char *l_recv_expr(Node *o, LowerCtx *c) {
    if (!o) return lo_strdup("this_");
    if (o->k == NK_THIS)
        return l_this_recv(c->recv_owner, c);
    if (o->k == NK_ID) {
        if (o->ref_kind == RK_MEMBER) {
            if (o->sty && type_kind(o->sty) == TY_PTR)
                return l_this_member(o->s, o->owner, c);
            return l_this_recv(o->owner, c);
        }
        const char *st = l_store_find(c, o->s);
        const char *nm = st ? st : o->s;
        CType *ty = c->sc ? sema_sc_find(c->sc, o->s) : NULL;
        if (ty && (ctype_is_ref(ty) || type_kind(ty) == TY_PTR))
            return lo_strdup(nm);
        return lo_printf("&%s", nm);
    }
    if (o->k == NK_METHODCALL)
        return l_expr(o, c, o->sty && ctype_is_ref(o->sty));
    if (o->k == NK_MEMBER && o->sty &&
        (ctype_is_ref(o->sty) || type_kind(o->sty) == TY_PTR))
        return l_expr(o, c, ctype_is_ref(o->sty));
    return lo_printf("&(%s)", l_expr(o, c, 0));
}

char *l_member_obj(Node *o, LowerCtx *c) {
    if (!o) return lo_strdup("");
    if (o->k == NK_THIS)
        return l_this_recv(NULL, c);
    if (o->k == NK_ID) {
        if (o->ref_kind == RK_MEMBER) {
            if (o->sty && type_kind(o->sty) == TY_PTR)
                return l_this_member(o->s, o->owner, c);
            return l_this_recv(o->owner, c);
        }
        {
            const char *st = l_store_find(c, o->s);
            return lo_strdup(st ? st : o->s);
        }
    }
    int ref = o->sty && (ctype_is_ref(o->sty) || type_kind(o->sty) == TY_PTR);
    return l_expr(o, c, ref);
}

int l_form_is_ptr(const char *form, Node *o, LowerCtx *c) {
    (void)form;
    if (!o) return 0;
    if (o->k == NK_THIS) return 1;
    if (o->k == NK_ID) {
        CType *ty = c->sc ? sema_sc_find(c->sc, o->s) : NULL;
        return o->ref_kind == RK_MEMBER ||
               (ty && (ctype_is_ref(ty) || type_kind(ty) == TY_PTR)) ||
               (o->sty && type_kind(o->sty) == TY_PTR);
    }
    /* 2026-12-05：引用/指针返回的接收者=指针本体（曾只认 ref） */
    return o->sty && (ctype_is_ref(o->sty) || type_kind(o->sty) == TY_PTR);
}

char *l_args(Node *args, LowerCtx *c) {
    char *out = lo_strdup("");
    for (Node *a = args; a; a = a->next) {
        char *part;
        if (a->bind == BIND_ADDR)
            part = l_addr_expr(a, c);
        else if (a->bind == BIND_REF)
            part = l_expr(a, c, 1);
        else
            part = l_expr(a, c, 0);
        out = out[0] ? lo_printf("%s, %s", out, part) : part;
    }
    return out;
}

static char *deref_wrap(char *s, Node *e, int want_ref) {
    if (want_ref || !e->sty || !ctype_is_ref(e->sty)) return s;
    return lo_printf("*(%s)", s);
}

/* 虚分派（Python 969-1053）：根=持有槽名的虚根；接收者子对象调整 */
static char *virtual_call(Node *e, LowerCtx *c, Node *meth, int want_ref) {
    const char *saved = c->recv_owner;
    c->recv_owner = e->sig_owner;
    CType *rc = e->a ? e->a->sty : NULL;
    const char *rn = rc ? ((ctype_is_ref(rc) || type_kind(rc) == TY_PTR)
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
        /* 派生类自己新增的槽（不在任何基的虚根表里）：接收者静态类自己的表 struct X_v
         * 持有 X 的全部槽（继承 + 本类新增），主表 X_vt 挂在位 0 子对象上、零调整。
         * DEF-VTBL-OWNSLOT-01（X1-T2-a 核出）：此前落到下面 l_root_of(接收者类) 的
         * 链根表，根表没有这个槽，降级 C 编不出（UNSUPPORTED: unknown member）——
         * 派生类新增的虚函数不可调用。各基虚根表命中的调用（继承/覆盖槽）根不变。 */
        if (!root)
            for (int k = 0; k < rinfo->nvslots; k++)
                if (!strcmp(rinfo->vslots[k], meth->s)) { root = rn; break; }
    }
    if (!root && rn) root = l_root_of(GS, rn);
    if (!root && e->sig_owner) root = l_root_of(GS, e->sig_owner);
    if (!root && c->cls) root = l_root_of(GS, c->cls);
    char *recv = l_recv_expr(e->a, c);
    /* 接收者调整 = 到虚根类子对象的基路径（T2-b-0：此前只认「直接基的根 = 槽的
     * 根」一跳，间接路径不调整；指针接收者发点号） */
    if (rc && root) {
        char *hop = recv_hop(e->a, c, rn, root);
        if (hop) recv = hop;
    }
    char *args = l_args(e->items, c);
    c->recv_owner = saved;
    char *s = args[0]
        ? lo_printf("(*(struct %s_v **)%s)->%s(%s, %s)",
                    root ? l_flat(root) : "Object", recv, meth->s, recv, args)
        : lo_printf("(*(struct %s_v **)%s)->%s(%s)",
                    root ? l_flat(root) : "Object", recv, meth->s, recv);
    if (want_ref || !e->sty || !ctype_is_ref(e->sty)) return s;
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
    {   /* T2-b-0：接收者到声明类的基路径（含间接基）；零调整沿用原文本 */
        char *hop = recv_hop(e->a, c, recv_class(e->a), e->sig_owner);
        recv = hop ? hop : l_recv_expr(e->a, c);
    }
    char *args = l_args(e->items, c);
    c->recv_owner = saved;
    char *s = args[0]
        ? lo_printf("%s(%s, %s)", meth->mname ? meth->mname : meth->s,
                    recv, args)
        : lo_printf("%s(%s)", meth->mname ? meth->mname : meth->s, recv);
    return deref_wrap(s, e, want_ref);
}
