/* cpp_lower_vtbl.c —— 0.1.6 P5：vtable/TI/ctor vset/thunk
 * （对齐 cpp_lower.py 118-147 / 292-342 / 458-488）。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

static char *vappend(char *acc, char *one) {
    return acc[0] ? lo_printf("%s %s", acc, one) : one;
}

/* ---- 附加虚表的挂点（T2-b-0）----
 * 对象里每个「自带虚根」的多态子对象（位 0 链根之外）各挂一张本类的表
 * struct <根>_v X_vt<seq>。seq：直接基 i>0 的链根 = i（文本沿用 X_vt<i> /
 * X_th<i>_<slot>）；基子树里的嵌套虚根从 nbases 起顺次编号。path = 从 this_
 * 起的基槽位下标序列。
 * DEF-MB-DERIVED-VTBL-01：此前只给直接基挂表——派生自多基类的类（E : D，
 * D : VA, VB）不刷新 D 的位 1 子对象的虚表，经 VB* 的 typeid / dynamic_cast
 * 看到的是中间类 D 的 ti，派生类的覆写也要靠 D 的 thunk 间接到达。（ExtraVt 的定义在
 * cpp_lower.h——X1 直出共用这张挂点表。） */

static int vt_collect(Sema *S, const char *ckey, const char *mainroot,
                      const int *path, int n, int direct, ExtraVt *out,
                      int cnt, int cap, int nbases, int *nested) {
    ClassInfo *ci = sema_find_class(S, ckey);
    if (!ci) return cnt;
    for (int i = 0; i < ci->nbases; i++) {
        int sub[S_MAX_BASEPATH];
        if (n + 1 > S_MAX_BASEPATH) l_bug("附加虚表的基路径超深");
        for (int j = 0; j < n; j++) sub[j] = path[j];
        sub[n] = i;
        const char *r = l_root_of(S, ci->bases[i]);
        ClassInfo *ri = r ? sema_find_class(S, r) : NULL;
        if (ri && ri->nvslots && strcmp(r, mainroot) && direct == (n == 0 && i > 0)) {
            if (cnt >= cap) l_bug("附加虚表超限（基子树里的多态虚根过多）");
            out[cnt].seq = direct ? i : nbases + ++*nested;
            out[cnt].root = r;
            out[cnt].n = n + 1;
            for (int j = 0; j <= n; j++) out[cnt].path[j] = sub[j];
            cnt++;
        }
        if (direct) continue;                /* 直接基一遍即可；嵌套留给第二遍 */
        cnt = vt_collect(S, ci->bases[i], mainroot, sub, n + 1, direct, out,
                         cnt, cap, nbases, nested);
    }
    return cnt;
}

/* 直接基 i>0 的链根在前，嵌套虚根在后（表实例 / ctor 赋槽 / thunk 同序） */
int l_extra_vts(Sema *S, ClassInfo *ci, ExtraVt *out, int cap) {
    const char *mainroot = l_root_of(S, ci->key);
    int nested = 0;
    int cnt = vt_collect(S, ci->key, mainroot, NULL, 0, 1, out, 0, cap,
                         ci->nbases, &nested);
    return vt_collect(S, ci->key, mainroot, NULL, 0, 0, out, cnt, cap,
                      ci->nbases, &nested);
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
        ExtraVt vts[S_MAX_MEMBERS];
        int nvt = l_extra_vts(S, ci, vts, S_MAX_MEMBERS);
        for (int k = 0; k < nvt; k++)
            lo_emit_unit(lo_printf("struct %s_v %s_vt%d;",
                                   l_flat(vts[k].root), cname, vts[k].seq));
        lo_emit_unit(lo_printf("char %s_ti[] = \"%s\";", cname, ci->key));
    }
}

/* ctor vset（Python 292-342）：根自身/每基子对象/本类新槽 */
char *l_ctor_vset(Sema *S, Node *cd, ClassInfo *ci) {
    char *cname = l_flat(ci->key);
    char *vset = lo_strdup("");
    if (sema_vroot_head(S, ci)) {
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
    if (ci->nbases) {
        /* 位 0 基链根的主表 X_vt（挂在位 0 子对象上，零调整） */
        const char *r = l_root_of(S, ci->bases[0]);
        ClassInfo *ri = r ? sema_find_class(S, r) : NULL;
        if (ri && ri->nvslots) {
            /* DEF-VTBL-OWNSLOT-01：位 0 基的主表 X_vt 含 X 的全部槽——要赋的不只是链根的槽：
             * 直接基类自己声明的槽（根与 X 之间的中间层）被 X 覆盖时也得写进 X_vt。此前只遍历
             * 链根槽表，「本类新槽」循环又跳过直接基已有的槽，这些槽在 X_vt 里留空（调用跳 0）。 */
            ClassInfo *bi = sema_find_class(S, ci->bases[0]);
            if (bi && bi->nvslots < ri->nvslots) bi = NULL;
            int nsl = bi ? bi->nvslots : ri->nvslots;
            char *recv = lo_printf("((struct %s *)this_)", l_flat(r));
            char *tname = lo_printf("%s_vt", cname);
            vset = vappend(vset, lo_printf("%s->__vtbl = &%s;", recv, tname));
            vset = vappend(vset, lo_printf("%s->__owner = this_;", recv));
            vset = vappend(vset, lo_printf("%s.__ti = %s_ti;", tname, cname));
            for (int k = 0; k < nsl; k++) {
                const char *slot = bi ? bi->vslots[k] : ri->vslots[k];
                const char *owner = NULL;
                Node *m = l_slot_impl_owner(S, cd, ci, slot, &owner);
                if (!m) continue;
                vset = vappend(vset, lo_printf("%s.%s = %s;", tname, slot,
                                               m->mname ? m->mname : m->s));
            }
        }
    }
    {
        /* 附加表（类型 = 挂点虚根的 struct R_v，只含根槽）：实现者是根自身 → 直填，
         * 否则 → thunk 经 __owner 回调主实现 */
        ExtraVt vts[S_MAX_MEMBERS];
        int nvt = l_extra_vts(S, ci, vts, S_MAX_MEMBERS);
        for (int v = 0; v < nvt; v++) {
            const char *r = vts[v].root;
            ClassInfo *ri = sema_find_class(S, r);
            /* T2-b-2b：挂点路径 n ≥ 2 时用单箭头的子对象指针表达式 `(&(&this_->__base)->__base1)`——
               混合链 `&this_->__base.__base1` 让 C 前端 HIR 路径回退（X1 的结构前提不成立）。n = 1 文本不变。 */
            const char *sub = vts[v].n >= 2 ? l_sub_ptr("this_", vts[v].path, vts[v].n)
                                            : lo_printf("&%s", l_hop_text("this_", vts[v].path, vts[v].n, 1));
            char *recv = lo_printf("((struct %s *)%s)", l_flat(r), sub);
            char *tname = lo_printf("%s_vt%d", cname, vts[v].seq);
            vset = vappend(vset, lo_printf("%s->__vtbl = &%s;", recv, tname));
            vset = vappend(vset, lo_printf("%s->__owner = this_;", recv));
            vset = vappend(vset, lo_printf("%s.__ti = %s_ti;", tname, cname));
            for (int k = 0; k < ri->nvslots; k++) {
                const char *slot = ri->vslots[k];
                const char *owner = NULL;
                Node *m = l_slot_impl_owner(S, cd, ci, slot, &owner);
                if (!m) continue;
                if (owner && !strcmp(owner, r))
                    vset = vappend(vset, lo_printf("%s.%s = %s;", tname, slot,
                                                   m->mname ? m->mname : m->s));
                else
                    vset = vappend(vset, lo_printf("%s.%s = %s_th%d_%s;",
                                                   tname, slot, cname, vts[v].seq, slot));
            }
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
    ExtraVt vts[S_MAX_MEMBERS];
    int nvt = l_extra_vts(S, ci, vts, S_MAX_MEMBERS);
    for (int v = 0; v < nvt; v++) {
        const char *r = vts[v].root;
        ClassInfo *ri = sema_find_class(S, r);
        if (!ri || !ri->nvslots) continue;
        int i = vts[v].seq;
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
