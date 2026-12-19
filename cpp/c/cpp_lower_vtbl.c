/* cpp_lower_vtbl.c —— 0.1.6 P5：vtable/TI/ctor vset/thunk
 * （对齐 cpp_lower.py 118-147 / 292-342 / 458-488）。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

static char *vappend(char *acc, char *one) {
    return acc[0] ? lo_printf("%s %s", acc, one) : one;
}

/* vtbl_c（Python 118-147）：表结构/表实例/附加基表/ti 串 */
void l_emit_vtbls(Sema *S, Node **order, int n) {
    for (int i = 0; i < n; i++) {
        Node *cd = order[i];
        ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
        if (!ci || !ci->nvslots) continue;
        char *cname = l_flat(ci->key);
        char *slots = lo_strdup("");
        for (int k = 0; k < ci->nvslots; k++) {
            const char *slot = ci->vslots[k];
            Node *m = l_slot_impl(S, cd, ci, slot);
            if (!m) m = l_slot_decl(S, cd, ci, slot);
            if (!m) l_bug("虚槽无声明");
            char *ps = lo_strdup("void *slf");
            for (Node *p = m->items; p; p = p->next)
                ps = lo_printf("%s, %s", ps, l_decl_param(p->ty, p->s));
            char *decl = lo_printf("%s (*%s)(%s);",
                                   l_render_ret(m->ty), slot, ps);
            slots = slots[0] ? lo_printf("%s %s", slots, decl) : decl;
        }
        lo_emit_unit(lo_printf("struct %s_v { const char *__ti; %s };",
                               cname, slots));
        lo_emit_unit(lo_printf("struct %s_v %s_vt;", cname, cname));
        for (int b = 1; b < ci->nbases; b++) {
            const char *r = l_root_of(S, ci->bases[b]);
            ClassInfo *ri = r ? sema_find_class(S, r) : NULL;
            if (ri && ri->nvslots)
                lo_emit_unit(lo_printf("struct %s_v %s_vt%d;",
                                       l_flat(r), cname, b));
        }
        lo_emit_unit(lo_printf("char %s_ti[] = \"%s\";", cname, ci->key));
    }
}

/* ctor vset（Python 292-342）：根自身/每基子对象/本类新槽 */
char *l_ctor_vset(Sema *S, Node *cd, ClassInfo *ci) {
    char *cname = l_flat(ci->key);
    char *vset = lo_strdup("");
    if (!ci->nbases) {
        vset = vappend(vset, lo_printf("((struct %s *)this_)->__vtbl = &%s_vt;",
                                       cname, cname));
        vset = vappend(vset, lo_printf("((struct %s *)this_)->__owner = this_;",
                                       cname));
        vset = vappend(vset, lo_printf("%s_vt.__ti = %s_ti;", cname, cname));
        for (int k = 0; k < ci->nvslots; k++) {
            const char *owner = NULL;
            Node *m = l_slot_impl_owner(S, cd, ci, ci->vslots[k], &owner);
            if (!m) continue;
            vset = vappend(vset, lo_printf("%s_vt.%s = %s;", cname,
                                           ci->vslots[k],
                                           m->mname ? m->mname : m->s));
        }
    }
    for (int i = 0; i < ci->nbases; i++) {
        const char *r = l_root_of(S, ci->bases[i]);
        ClassInfo *ri = r ? sema_find_class(S, r) : NULL;
        if (!ri || !ri->nvslots) continue;
        /* DEF-VTBL-OWNSLOT-01：位 0 基的主表 X_vt 含 X 的全部槽——要赋的不只是链根的槽：
         * 直接基类自己声明的槽（根与 X 之间的中间层）被 X 覆盖时也得写进 X_vt。此前只遍历
         * 链根槽表，「本类新槽」循环又跳过直接基已有的槽，这些槽在 X_vt 里留空（调用跳 0）。
         * 位 i>0 的附加表类型是根的 struct R_v，只含根槽，不变。 */
        ClassInfo *bi = i == 0 ? sema_find_class(S, ci->bases[i]) : NULL;
        if (bi && bi->nvslots < ri->nvslots) bi = NULL;
        int nsl = bi ? bi->nvslots : ri->nvslots;
        char *recv = i == 0
            ? lo_printf("((struct %s *)this_)", l_flat(r))
            : lo_printf("((struct %s *)&this_->__base%d)", l_flat(r), i);
        char *tname = i == 0 ? lo_printf("%s_vt", cname)
                             : lo_printf("%s_vt%d", cname, i);
        vset = vappend(vset, lo_printf("%s->__vtbl = &%s;", recv, tname));
        vset = vappend(vset, lo_printf("%s->__owner = this_;", recv));
        vset = vappend(vset, lo_printf("%s.__ti = %s_ti;", tname, cname));
        for (int k = 0; k < nsl; k++) {
            const char *slot = bi ? bi->vslots[k] : ri->vslots[k];
            const char *owner = NULL;
            Node *m = l_slot_impl_owner(S, cd, ci, slot, &owner);
            if (!m) continue;
            if (i == 0 || (owner && !strcmp(owner, r)))
                vset = vappend(vset, lo_printf("%s.%s = %s;", tname, slot,
                                               m->mname ? m->mname : m->s));
            else
                vset = vappend(vset, lo_printf("%s.%s = %s_th%d_%s;",
                                               tname, slot, cname, i, slot));
        }
    }
    for (int k = 0; k < ci->nvslots; k++) {
        const char *slot = ci->vslots[k];
        int own = 1;
        for (int b = 0; b < ci->nbases; b++) {
            ClassInfo *bi = sema_find_class(S, ci->bases[b]);
            if (!bi) continue;
            for (int j = 0; j < bi->nvslots; j++)
                if (!strcmp(bi->vslots[j], slot)) { own = 0; break; }
        }
        if (!own) continue;
        const char *owner = NULL;
        Node *m = l_slot_impl_owner(S, cd, ci, slot, &owner);
        if (!m) continue;
        vset = vappend(vset, lo_printf("%s_vt.%s = %s;", cname, slot,
                                       m->mname ? m->mname : m->s));
    }
    return vset;
}

/* 位 i>0 虚基子对象 thunk（Python 458-488） */
void l_emit_thunks(Sema *S, Node *cd, Scope *root) {
    (void)root;
    ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
    if (!ci || !ci->nvslots) return;
    char *cname = l_flat(ci->key);
    for (int i = 1; i < ci->nbases; i++) {
        const char *r = l_root_of(S, ci->bases[i]);
        ClassInfo *ri = r ? sema_find_class(S, r) : NULL;
        if (!ri || !ri->nvslots) continue;
        for (int k = 0; k < ri->nvslots; k++) {
            const char *slot = ri->vslots[k];
            const char *owner = NULL;
            Node *m = l_slot_impl_owner(S, cd, ci, slot, &owner);
            if (!m || !owner || !strcmp(owner, r)) continue;
            char *params = lo_printf("struct %s *this_", l_flat(r));
            for (Node *p = m->items; p; p = p->next)
                params = lo_printf("%s, %s", params,
                                   l_decl_param(p->ty, p->s));
            char *args = lo_strdup("this_->__owner");
            for (Node *p = m->items; p; p = p->next)
                args = lo_printf("%s, %s", args, p->s);
            char *ret = l_render_ret(m->ty);
            const char *kw = (m->ty && type_kind(m->ty) == TY_VOID)
                ? "" : "return ";
            /* tri-tcc 第二列上限：单调用 ≤8 实参（拆头/尾再拼接，输出同字节） */
            char *head = lo_printf("%s %s_th%d_%s(%s", ret, cname, i, slot,
                                   params);
            char *tail = lo_printf(") { %s%s(%s); }", kw,
                                   m->mname ? m->mname : m->s, args);
            lo_emit_unit(lo_printf("%s%s", head, tail));
        }
    }
}
