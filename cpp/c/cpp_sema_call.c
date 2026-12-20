/* cpp_sema_call.c —— 0.1.6 P0 拆分：FreeCall 全分支（显式构造/模板/
 * typeid/自由函数/限定静态方法）。自 cpp_sema_expr.c 直迁。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

CType *sema_check_expr(Sema *, Node *, Scope *, int);
CType *sema_set_ty(Node *e, CType *t);
void sema_fill_defaults(Node *call, Node *meth);
void sema_check_args(Sema *S, Node *args, Node *meth, Scope *sc, int is_const);
void sema_note_upcast(Sema *, Node *rhs, CType *lt);
Node *sema_instantiate_func(Sema *S, Node *tmpl, CType **concs, int nconcs,
                            const char *fname);
Node *sema_find_free_func(Sema *, const char *name, int nargs,
                          const char *cur_ns);
int sema_is_derived_from(Sema *S, const char *k, const char *base_cls);

CType *sema_check_freecall(Sema *S, Node *e, Scope *sc, int is_const) {

        /* 0.0.17 显式构造表达式：类名(args) */
        const char *ckey = sema_resolve_class(S, e->s, S->cur_ns);
        if (ckey) {
            Node *hit = NULL; int nh = 0;
            int nargs = ast_count(e->items);
            /* 2026-12-05：拷贝 ctor 不参与 E(args) 形态；默认实参与 X(args) 同规则 */
            for (Node *c = sema_find_class(S, ckey)->ctors; c; c = c->next) {
                if (sema_is_copy_ctor(c, ckey)) continue;
                int n = ast_count(c->items), k = 0, ok = 1;
                for (Node *p = c->items; p; p = p->next, k++)
                    if (k >= nargs && !p->c) { ok = 0; break; }
                if (n == nargs || (n > nargs && ok)) { hit = c; nh++; }
            }
            if (nh != 1)
                sema_error("E0", "显式构造：无/多匹配参构造");
            e->sig = hit;
            sema_check_ctor_sig(S, hit, ckey);
            if (ast_count(e->items) < ast_count(hit->items))
                sema_fill_defaults(e, hit);
            Node *pp = hit->items;
            for (Node *a = e->items; a; a = a->next, pp = pp ? pp->next : NULL) {
                sema_check_expr(S, a, sc, is_const);
                if (pp) sema_guard_value_class_param(S, pp->ty, pp->s);
                a->bind = BIND_VALUE;
            }
            sema_set_ty(e, ctype_class(ckey, 0)); e->lval = 0;
            return e->sty;
        }
        if (S->ntemplates && !strcmp(e->s, "")) { }
        /* 0.0.39/40 模板调用 */
        for (int ti = 0; ti < S->ntemplates; ti++) {
            /* 模板名匹配（Node 链遍历） */
        }
        /* 0.0.39/40 模板调用：显式实参/推导 → instantiate（S3） */
        for (int ti2 = 0; ti2 < S->ntemplates; ti2++) {
            Node *tmpl = S->templates[ti2];
            if (strcmp(tmpl->s, e->s)) continue;
            const char *tvn[16]; int ntv = 0;
            for (Node *tv = tmpl->c; tv && ntv < 16; tv = tv->next)
                tvn[ntv++] = tv->s;
            CType *concs[16];
            int nconcs = 0;
            if (e->ntargs >= 0) {
                /* 0.0.40 显式模板实参：数目须与类型参数一致（40b） */
                if (e->ntargs != ntv)
                    sema_error("E0", "模板显式实参数与类型参数数不一致");
                for (int i = 0; i < e->ntargs; i++)
                    concs[i] = e->targs[i];
                nconcs = e->ntargs;
            } else {
                /* 按参数位推导：param i 类型 Tj ← arg i（去 ref）
                 * 同 Tj 多参数须一致（39b）；默认实参不参与推导 */
                if (ast_count(e->items) > ast_count(tmpl->items))
                    sema_error("E0", "模板实参数超形参数");
                for (int j = 0; j < ntv; j++) concs[j] = NULL;
                Node *arg = e->items;
                Node *pp = tmpl->items;
                for (; pp && arg; pp = pp->next, arg = arg->next) {
                    CType *at = sema_check_expr(S, arg, sc, is_const);
                    if (ctype_is_ref(at)) at = ctype_pointee(at);
                    if (!pp->ty || type_kind(pp->ty) != TY_STRUCT) continue;
                    int j = -1;
                    for (int k = 0; k < ntv; k++)
                        if (!strcmp(tvn[k], ctype_name(pp->ty))) { j = k; break; }
                    if (j < 0) continue;
                    if (concs[j] == NULL) concs[j] = at;
                    else if ((concs[j]) != (at))
                        sema_error("E0", "模板实参类型不一致");
                }
                for (int j = 0; j < ntv; j++)
                    if (concs[j] == NULL)
                        sema_error("E0", "模板无法推导全部类型参数（默认实参不参与推导）");
                nconcs = ntv;
            }
            Node *inst = sema_instantiate_func(S, tmpl, concs, nconcs, e->s);
            sema_fill_defaults(e, inst);
            sema_check_args(S, e->items, inst, sc, is_const);
            e->sig = inst; sema_set_ty(e, inst->ty); e->lval = 0;
            return e->sty;
        }
        if (e->ntargs >= 0)                     /* 审计 F3：显式实参非模板 */
            sema_error("E0", "非模板函数（显式模板实参不适用）");
        if (!strcmp(e->s, "typeid")) {
            if (ast_count(e->items) != 1) sema_error("E0", "typeid 恰一操作数");
            Node *arg = e->items;
            CType *at = sema_check_expr(S, arg, sc, is_const);
            CType *ab = ctype_is_ref(at) ? ctype_pointee(at) : at;
            if (arg->ref_kind == RK_CLASS) {
                e->ti_kind = 0; e->ti_class = arg->cname;
            } else if (type_kind(ab) == TY_STRUCT && arg->lval) {
                ClassInfo *ci = sema_find_class(S, ctype_name(ab));
                e->ti_kind = (ci && ci->nvslots) ? 1 : 0;
                e->ti_class = strdup(ctype_name(ab));
            } else {
                sema_error("E0", "typeid 操作数须为对象/类名");
            }
            sema_set_ty(e, ctype_ptr(ctype_char(1)));
            return e->sty;
        }
        Node *f = NULL;
        if (strstr(e->s, "::")) {
            /* Cls::static_method 限定静态方法（0.1.6 P0 补） */
            char q[256];
            snprintf(q, sizeof(q), "%s", e->s);
            char *sep = strstr(q, "::");
            const char *mname = sep + 2;
            *sep = 0;
            const char *ck2 = sema_resolve_class(S, q, S->cur_ns);
            ClassInfo *ci2 = ck2 ? sema_find_class(S, ck2) : NULL;
            if (ci2)
                for (Node *m = ci2->methods; m; m = m->next)
                    if (!strcmp(m->s, mname) && (FBIT(m->f1, F_STATIC)) &&
                        ast_count(m->items) == ast_count(e->items)) {
                        f = m; break;
                    }
        }
        if (!f)
            f = sema_find_free_func(S, e->s, ast_count(e->items), S->cur_ns);
        if (!f) sema_error("E0", "自由函数无匹配参重载");
        sema_fill_defaults(e, f);                   /* 0.1.6 P0：默认补全 */
        sema_check_args(S, e->items, f, sc, is_const);
        e->sig = f; sema_set_ty(e, f->ty); e->lval = 0;
        return e->sty;
    
}

/* W1b-2：CTY_* 退役后，kind 等价按 TypeKind 族判定（前端只产生这些族）。 */
static int same_type_view(CType *a, CType *b) {
    TypeKind x = type_kind(a), y = type_kind(b);
    if (x == y) return 1;
    if ((x == TY_BOOL || x == TY_TBOOL) && (y == TY_BOOL || y == TY_TBOOL)) return 1;
    if ((x == TY_STRUCT || x == TY_UNION) && (y == TY_STRUCT || y == TY_UNION)) return 1;
    if ((x == TY_LVAL_REF || x == TY_RVAL_REF) && (y == TY_LVAL_REF || y == TY_RVAL_REF)) return 1;
    return 0;
}

CType *sema_check_namedcast(Sema *S, Node *e, Scope *sc, int is_const) {

        CType *ut = sema_check_expr(S, e->a, sc, is_const);
        CType *tt = e->ty;                     /* parse 层目标类型 */
        CType *ub = ctype_is_ref(ut) ? ctype_pointee(ut) : ut;
        if (!strcmp(e->s, "dynamic_cast")) {
            if (type_kind(tt) != TY_PTR || type_kind(ctype_pointee(tt)) != TY_STRUCT)
                sema_error("E0", "dynamic_cast 目标须为类指针");
            if (type_kind(ub) != TY_PTR || type_kind(ctype_pointee(ub)) != TY_STRUCT)
                sema_error("E0", "dynamic_cast 源须为类指针");
            const char *tgt_cls = ctype_name(ctype_pointee(tt));
            const char *src_cls = ctype_name(ctype_pointee(ub));
            if (!strcmp(tgt_cls, src_cls) ||
                sema_is_derived_from(S, src_cls, tgt_cls))
                e->dc_kind = 1;                /* 上行/同类：恒真直达 */
            else if (sema_is_derived_from(S, tgt_cls, src_cls))
                e->dc_kind = 2;                /* 下行：运行期 ti 检查 */
            else
                sema_error("E0", "dynamic_cast 无关类型");
            /* 上行 / 同类：源取目标基子对象（T2-b-0；下行源类型不动） */
            if (e->dc_kind == 1) sema_note_upcast(S, e->a, tt);
            return sema_set_ty(e, tt);
        }
        int num = (type_kind(ub) == TY_INT || type_kind(ub) == TY_CHAR ||
                   type_kind(ub) == TY_BOOL);
        int tnum = (type_kind(tt) == TY_INT || type_kind(tt) == TY_CHAR ||
                    type_kind(tt) == TY_BOOL);
        if (!strcmp(e->s, "static_cast")) {
            if (!((num && tnum) || (type_kind(ub) == TY_PTR && type_kind(tt) == TY_PTR)))
                sema_error("E0", "static_cast 子集外（ptr↔num 用 reinterpret_cast）");
            if (type_kind(ub) == TY_PTR && type_kind(tt) == TY_PTR &&
                ctype_pointee(ub) && ctype_pointee(tt) &&
                type_kind(ctype_pointee(ub)) == TY_STRUCT && type_kind(ctype_pointee(tt)) == TY_STRUCT) {
                const char *sc = ctype_name(ctype_pointee(ub)), *tc = ctype_name(ctype_pointee(tt));
                if (strcmp(sc, tc) &&
                    !sema_is_derived_from(S, tc, sc) &&
                    !sema_is_derived_from(S, sc, tc))
                    sema_error("E0", "static_cast 无关类");
                sema_note_upcast(S, e->a, tt);     /* T2-b-0：派生→基 */
            }
        } else if (!strcmp(e->s, "reinterpret_cast")) {
            if (num && tnum)
                sema_error("E0", "数值↔数值用 static_cast（reinterpret 限 ptr 面）");
        } else if (!strcmp(e->s, "const_cast")) {
            if (!same_type_view(tt, ub) ||
                (type_kind(tt) == TY_PTR && !same_type_view(ctype_pointee(tt), ctype_pointee(ub))))
                sema_error("E0", "const_cast 仅限 const 性变更");
        }
        return sema_set_ty(e, tt);
    
}
