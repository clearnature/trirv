/* cpp_lower_eh_stmt.c —— 2026-12-05 EH 两段式降级：语句降级。对齐
 * cpp_lower.py EH 块 _new_cleanup/eh_try/eh_stmt/eh_hoist_pre。
 * · 守卫区（try 体/catch 臂体内）：每条有效果的语句入口守卫；异常在飞时其后
 *   语句全部被跳过，控制流"落"到 try 尾的分派。
 * · 函数级（守卫区外）：每条可抛语句之后是传播检查点（析构活跃对象并返回）。
 * · 进入 handler：快照被处理异常并清全局态；bare rethrow = 重新抛出快照。
 * · 守卫区内构造的对象带运行时构造标志（构造调用与置标志分属两个守卫）。 */
#include "cpp_lower_legacy.h"
#include <stdlib.h>
#include <string.h>

static char *eh_try(Node *s, LowerCtx *c, int is_const);

char *l_eh_new_cleanup(const char *cls_key, const char *var) {
    /* new 表达式的构造抛出后回收存储（C++ 法：匹配的 deallocation 函数，
     * 类专属 operator delete 优先）。仅 EH TU 发射。 */
    ClassInfo *ci = sema_find_class(GS, cls_key);
    const char *call = (ci && ci->has_op_delete)
        ? lo_printf("%s_delete(%s);", l_flat(cls_key), var)
        : lo_printf("__tri_delete(%s);", var);
    return lo_printf("if (__ex_active) { %s }", call);
}

char *l_eh_hoist_pre(Node *s, LowerCtx *c) {
    /* EH 模式的物化临时量（sema hoists）：每项=声明 + 守卫下求值；实参里的
     * 调用先入临时量。非 EH 模式仍走 hoist_pre（文本不变）。 */
    if (!s->hoists) return lo_strdup("");
    char *out = lo_strdup("");
    for (Node *h = s->hoists; h; h = h->next) {
        const char *tn = h->s;
        Node *e = h->a;
        CType *ety = e->sty;
        char *part = NULL;
        if (ety && type_kind(ety) == TY_STRUCT) {
            int ctor = e->k == NK_FREECALL && e->sig && e->sig->k == NK_CTOR;
            char *cf = l_flat(ctor ? e->s : type_name(ety));
            char *pre = lo_strdup("");
            char *commit;
            if (ctor) {                       /* 显式构造临时：栈物化+ctor */
                for (Node *a = e->items; a; a = a->next)
                    if (l_eh_has_call(a)) {
                        char *v;
                        pre = l_eh_cat(pre, l_eh_eval(a, c, &v));
                    }
                char *args = l_value_args(e->items, e->sig, c);
                commit = lo_printf("%s(&%s%s);", l_ctor_fname(e->s, e->sig), tn,
                                   args[0] ? lo_printf(", %s", args) : "");
            } else {                          /* 调用结果对象：栈临时+结构体赋值 */
                char *te;
                pre = l_eh_eval(e, c, &te);
                commit = lo_printf("%s = %s;", tn, te);
            }
            part = lo_printf("struct %s %s; %s", cf, tn,
                             l_eh_group(c, l_eh_cat(pre, l_eh_guard(commit)), 1));
        } else if (e->k == NK_NEW) {
            char *cf = l_flat(e->s);
            char *pre = lo_strdup("");
            for (Node *a = e->items; a; a = a->next)
                if (l_eh_has_call(a)) {
                    char *v;
                    pre = l_eh_cat(pre, l_eh_eval(a, c, &v));
                }
            char *args = l_value_args(e->items, e->sig, c);
            char *parts = l_eh_guard(lo_printf("%s = %s;", tn, l_alloc_expr(cf)));
            if (e->sig) {
                char *cc = lo_printf("%s(%s%s);", l_ctor_fname(e->s, e->sig), tn,
                                     args[0] ? lo_printf(", %s", args) : "");
                parts = lo_printf("%s %s %s", parts, l_eh_guard(cc),
                                  l_eh_new_cleanup(e->s, tn));
            }
            part = lo_printf("struct %s *%s; %s", cf, tn,
                             l_eh_group(c, l_eh_cat(pre, parts), 1));
        } else if (ety && type_kind(ety) == TY_PTR) {
            char *rf = l_flat(type_name(ctype_pointee(ety)));   /* vtbl 指针提升 */
            char *te;
            char *pre = l_eh_eval(e, c, &te);
            part = lo_printf("struct %s_v *%s; %s", rf, tn,
                             l_eh_group(c, l_eh_cat(pre, l_eh_guard(
                                 lo_printf("%s = %s;", tn, te))), 1));
        } else if (l_has_call(e)) {
            char *te;
            char *pre = l_eh_eval(e, c, &te);
            part = lo_printf("int %s; %s", tn,
                             l_eh_group(c, l_eh_cat(pre, l_eh_guard(
                                 lo_printf("%s = %s;", tn, te))), 1));
        } else {
            part = lo_printf("const int %s = %s;", tn, l_expr(e, c, 0));
        }
        out = out[0] ? lo_printf("%s %s", out, part) : part;
    }
    return lo_printf("%s ", out);
}

/* try/catch：体与各臂都是守卫区；分派入口快照被处理异常并清全局态 */
static char *eh_try(Node *s, LowerCtx *c, int is_const) {
    int site = l_eh_try_site();
    char *h = lo_printf("__ex_h%d", site);
    LowerCtx tsc = *c;
    tsc.store = l_store_child(c->store);
    tsc.dtors = l_dtor_child(c->dtors);
    tsc.guard = 1;
    Node *tbody = l_body_first(s->a);
    char *body_block;
    if (tbody) {
        char *parts = l_stmts(tbody, &tsc, is_const);
        char *tdt = l_scope_dtors(&tsc);
        body_block = tdt[0] ? lo_printf("{ %s %s }", parts, tdt)
                            : lo_printf("{ %s }", parts);
    } else {
        body_block = lo_strdup("{ }");
    }
    char *snap = lo_printf(
        "%s_obj = __ex_sz > 0 ? (int)%s_buf : __ex_obj; __ex_snap(%s_buf); "
        "%s_ti = __ex_ti; %s_sz = __ex_sz; __ex_active = 0;",
        h, h, h, h, h);
    char *chain = lo_strdup("");
    /* 类引用捕获的 __cm_N：编号在臂体降级前分配，符号登记延后到臂循环之后
     * （对齐 Python cm_needed 统一追加——臂体内嵌套 try 的 helper 先于外层） */
    char *cm_names[32];
    char *cm_syms[32][32];
    int cm_ns[32];
    int ncm = 0;
    for (Node *arm = s->items; arm; arm = arm->next) {
        LowerCtx csc = *c;
        csc.store = l_store_child(c->store);
        csc.dtors = l_dtor_child(c->dtors);
        csc.guard = 1;
        csc.handler = site;                   /* bare rethrow 重抛本站快照 */
        char *arm_s;
        if (!arm->ty) {
            /* catch(...)：无条件匹配（if(1) 化——bare 块不可接 else） */
            char *body_c = l_stmts(l_body_first(arm->b), &csc, is_const);
            char *dt = l_scope_dtors(&csc);
            arm_s = lo_printf("if (1) { %s %s %s }", snap, body_c, dt);
        } else if (ctype_is_ref(arm->ty)) {
            /* 类引用捕获：__cm_N 匹配（target∪descendants）；形参=快照对象 */
            char *cf = l_flat(ctype_name(ctype_pointee(arm->ty)));
            char *hname = lo_printf("__cm_%d", l_dc_next_seq());
            int hidx = ncm;
            /* 定长表纪律（与 l_cm_add 同族）：单个 try 的类引用臂超过 32 个时，此前第 33 个起 helper 名
             * 不登记——降级 C 照写，调用一个永不定义的 __cm_N，到链接期才报未定义符号。改前端硬报错。
             * 采集表 cm_syms 的 32 条上限在其之前就被 l_cm_add 的 16 条硬报错挡住。 */
            if (ncm >= 32) l_bug("单个 try 的类引用 catch 臂超限（≥33）");
            cm_names[ncm] = hname;
            cm_ns[ncm] = 0;
            ncm++;
            if (cm_ns[hidx] < 32)
                cm_syms[hidx][cm_ns[hidx]++] = lo_printf("%s_tiid", cf);
            for (int i = 0; i < GS->nclasses; i++) {
                const char *k = GS->classes[i]->key;
                if (strcmp(k, cf) && l_is_ancestor(GS, cf, k) && cm_ns[hidx] < 32)
                    cm_syms[hidx][cm_ns[hidx]++] = lo_printf("%s_tiid", l_flat(k));
            }
            csc.sc = sema_scope_new(c->sc);
            l_decl_local(&csc, arm->s, arm->ty);
            char *body_c = l_stmts(l_body_first(arm->b), &csc, is_const);
            char *dt = l_scope_dtors(&csc);
            arm_s = lo_printf("if (%s(__ex_ti)) { %s struct %s *%s = (struct %s *)%s_obj; "
                              "%s %s }", hname, snap, cf, arm->s, cf, h, body_c, dt);
        } else {
            int ti = type_kind(arm->ty) == TY_CHAR ? 2 : 1;
            csc.sc = sema_scope_new(c->sc);
            l_decl_local(&csc, arm->s, arm->ty);
            char *body_c = l_stmts(l_body_first(arm->b), &csc, is_const);
            char *dt = l_scope_dtors(&csc);
            arm_s = lo_printf("if (__ex_ti == %d) { %s int %s = %s_obj; %s %s }",
                              ti, snap, arm->s, h, body_c, dt);
        }
        chain = chain[0] ? lo_printf("%s else %s", chain, arm_s) : arm_s;
    }
    for (int i = 0; i < ncm; i++)
        for (int k = 0; k < cm_ns[i]; k++) l_cm_add(cm_names[i], cm_syms[i][k]);
    char *hdecls = lo_printf("int %s_obj; int %s_ti; int %s_sz; char %s_buf[72];",
                             h, h, h, h);
    char *disp = lo_printf("if (__ex_active) { %s }", chain);
    /* try 后：函数级=传播检查点（臂内抛出/重抛/未匹配三合一）；守卫区=交给外层 */
    return lo_printf("{ %s %s%s%s }", hdecls, body_block, disp, l_eh_ckpt(c));
}

/* EH 模式语句降级；返回 NULL=语句自身不可抛且无需守卫（走普通路径） */
char *l_eh_stmt(Node *s, LowerCtx *c, int is_const) {
    int g = c->guard;
    switch (s->k) {
    case NK_EXPRSTMT: {
        Node *e = s->a;
        if (!l_eh_has_call(e)) {
            if (g && l_eh_has_effect(e)) {
                char *te = l_expr(e, c, 0);
                return l_eh_guard(l_eh_expr_stmt_text(e, te));
            }
            return NULL;
        }
        char *commit;
        char *pre = l_eh_effect_stmt(e, c, &commit);
        return l_eh_group(c, l_eh_cat(pre, l_eh_guard(commit)), 1);
    }
    case NK_VARDECL: {
        Node *init = s->a;
        if (s->ty && ctype_is_ref(s->ty)) {
            CType *pt = ctype_pointee(s->ty);
            const char *cc = ctype_is_const(pt) ? "const " : "";
            char *base = lo_strdup(type_name(pt));
            char *pre = lo_strdup("");
            if (init && l_eh_has_call(init)) {
                char *v;
                pre = l_eh_eval(init, c, &v);
            } else if (!(g && init && l_eh_has_effect(init))) {
                return NULL;
            }
            char *rhs = (init->sty && ctype_is_ref(init->sty))
                ? l_expr(init, c, 1)
                : lo_printf("&(%s)", l_expr(init, c, 0));
            l_decl_local(c, s->s, s->ty);
            char *inner = l_eh_cat(pre, l_eh_guard(lo_printf("%s = %s;", s->s, rhs)));
            return lo_printf("%s%s *%s; %s", cc, base, s->s,
                             l_eh_group(c, inner, 1));
        }
        if (s->ty && type_kind(s->ty) == TY_PTR && init && init->k == NK_NEW) {
            char *cf = l_flat(init->s);
            char *pre = lo_strdup("");
            for (Node *a = init->items; a; a = a->next)
                if (l_eh_has_call(a)) {
                    char *v;
                    pre = l_eh_cat(pre, l_eh_eval(a, c, &v));
                }
            char *args = l_value_args(init->items, init->sig, c);
            const char *tail = args[0] ? lo_printf(", %s", args) : "";
            char *parts = l_eh_guard(lo_printf("%s = %s;", s->s, l_alloc_expr(cf)));
            if (init->sig) {
                char *cc = lo_printf("%s(%s%s);", l_ctor_fname(init->s, init->sig),
                                     s->s, tail);
                parts = lo_printf("%s %s %s", parts, l_eh_guard(cc),
                                  l_eh_new_cleanup(init->s, s->s));
            }
            l_decl_local(c, s->s, s->ty);
            return lo_printf("struct %s *%s; %s", cf, s->s,
                             l_eh_group(c, l_eh_cat(pre, parts), 1));
        }
        if (!init) return NULL;
        if (!l_eh_has_call(init)) {
            if (g && l_eh_has_effect(init)) {
                char *te = l_expr(init, c, 0);
                l_decl_local(c, s->s, s->ty);
                return lo_printf("%s %s; %s", l_eh_ty(s->ty), s->s,
                                 l_eh_guard(lo_printf("%s = %s;", s->s, te)));
            }
            return NULL;
        }
        char *te;
        char *pre = l_eh_eval(init, c, &te);
        l_decl_local(c, s->s, s->ty);
        return lo_printf("%s %s; %s", l_eh_ty(s->ty), s->s,
                         l_eh_group(c, l_eh_cat(pre, l_eh_guard(
                             lo_printf("%s = %s;", s->s, te))), 1));
    }
    case NK_CTORSTMT: {
        char *cf = l_flat(s->s);
        const char *store = s->mname ? s->mname : s->s2;
        l_store_declare(c, s->s2, store);
        char *pre = lo_strdup("");
        for (Node *a = s->items; a; a = a->next)
            if (l_eh_has_call(a)) {
                char *v;
                pre = l_eh_cat(pre, l_eh_eval(a, c, &v));
            }
        char *args = l_value_args(s->items, s->sig, c);
        char *call = lo_printf("%s(&%s%s);", l_ctor_fname(s->s, s->sig), store,
                               args[0] ? lo_printf(", %s", args) : "");
        ClassInfo *info = sema_find_class(GS, s->s);
        int has_dtor = info && info->dtor != NULL;
        const char *flag = s->raii_flag;
        const char *storage = l_ctor_hoisted(store) ? ""
            : lo_printf("struct %s %s; ", cf, store);
        char *parts = pre;
        if (g) {
            /* 守卫区：构造调用与置标志分属两个守卫——构造自身抛出（守卫判定之后
             * 才置 __ex_active）时标志不置位，析构序列据此跳过未构造完成的对象 */
            parts = l_eh_cat(parts, l_eh_guard(call));
            if (flag)
                parts = l_eh_cat(parts, l_eh_guard(lo_printf("%s = 1;", flag)));
            if (has_dtor) l_dtor_add_flag(c, store, s->s, flag);
            return lo_printf("%s%s", storage, l_eh_group(c, parts, 1));
        }
        /* 函数级：实参抛出→析构（不含本对象）返回；构造调用自身抛出→同 */
        char *ck0 = l_eh_ckpt(c);
        char *ck = lo_strdup(ck0[0] == ' ' ? ck0 + 1 : ck0);
        parts = l_eh_cat(l_eh_cat(parts, ck), l_eh_guard(call));
        parts = l_eh_cat(parts, ck);
        if (has_dtor) l_dtor_add_flag(c, store, s->s, NULL);
        return lo_printf("%s%s", storage, l_eh_group(c, parts, 0));
    }
    case NK_COPYINIT: {
        char *cf = l_flat(s->s);
        Node *init = s->a;
        char *pre = lo_strdup("");
        char *commit;
        if (init->k == NK_FREECALL && init->sig && init->sig->k == NK_CTOR) {
            /* 零拷贝 elision：直接构造（C++ 法） */
            for (Node *a = init->items; a; a = a->next)
                if (l_eh_has_call(a)) {
                    char *v;
                    pre = l_eh_cat(pre, l_eh_eval(a, c, &v));
                }
            char *args = l_value_args(init->items, init->sig, c);
            commit = lo_printf("%s(&%s, %s);", l_ctor_fname(s->s, init->sig),
                               s->s2, args);
        } else {
            if (!l_eh_has_call(init) && !g) return NULL;
            char *te;
            pre = l_eh_eval(init, c, &te);
            if (s->conv)
                commit = lo_printf("%s(&%s, %s);", l_ctor_fname(s->s, s->conv),
                                   s->s2, te);
            else if (s->f2 & 1)
                commit = lo_printf("%s_ctor_copy(&%s, &(%s));", cf, s->s2, te);
            else
                commit = lo_printf("%s = %s;", s->s2, te);
        }
        l_decl_local(c, s->s2, s->ty);
        ClassInfo *info = sema_find_class(GS, s->s);
        char *flag = NULL;
        if (info && info->dtor) {
            /* 拷贝初始化对象纳入 RAII 析构序列（曾从不登记）；守卫区内带构造标志 */
            if (g) flag = lo_printf("__raiiok_%d_%s", l_raii_seq_next(), s->s2);
            l_dtor_add_flag(c, s->s2, s->s, flag);
        }
        char *cg = l_eh_guard(commit);
        if (flag) cg = l_eh_cat(cg, l_eh_guard(lo_printf("%s = 1;", flag)));
        return lo_printf("%sstruct %s %s; %s", flag ? lo_printf("int %s; ", flag) : "",
                         cf, s->s2, l_eh_group(c, l_eh_cat(pre, cg), 1));
    }
    case NK_THROW: {
        if (!s->a) {
            if (!c->handler)
                l_bug("bare rethrow 不在 handler 内（sema 应已拒绝）");
            int site = c->handler;
            char *commit = lo_printf(
                "if (__ex_h%d_sz > 0) { __throw_obj((void *)__ex_h%d_obj, "
                "__ex_h%d_sz, __ex_h%d_ti); } else { __throw(__ex_h%d_obj, "
                "__ex_h%d_ti); }", site, site, site, site, site, site);
            return l_eh_group(c, l_eh_guard(commit), 1);
        }
        char *te;
        char *pre = l_eh_eval(s->a, c, &te);
        char *commit;
        if (type_kind(s->a->sty) == TY_STRUCT) {
            char *cf = l_flat(s->throw_cls);
            commit = lo_printf("__throw_obj(&(%s), sizeof(struct %s), %s_tiid);",
                               te, cf, cf);
        } else {
            commit = lo_printf("__throw(%s, %d);", te,
                               type_kind(s->a->sty) == TY_CHAR ? 2 : 1);
        }
        return l_eh_group(c, l_eh_cat(pre, l_eh_guard(commit)), 1);
    }
    case NK_DELETESTMT: {
        if (l_eh_has_call(s->a)) {
            char *te;
            char *pre = l_eh_eval(s->a, c, &te);
            return l_eh_group(c, l_eh_cat(pre, l_eh_guard(l_eh_delete_text(s, te))), 1);
        }
        if (g) return l_eh_guard(l_eh_delete_text(s, l_expr(s->a, c, 0)));
        return NULL;
    }
    case NK_RETURN: {
        Node *e = s->a;
        Node *meth = c->method;
        if (!e)
            return g ? l_eh_guard(lo_printf("%sreturn;", l_live_dtors(c))) : NULL;
        if (!l_eh_has_call(e))
            return g ? l_eh_guard(l_ret_stmt(s, c)) : NULL;
        char *te;
        char *pre = l_eh_eval(e, c, &te);
        char *rexpr;
        const char *rty;
        if (meth && meth->ty && ctype_is_ref(meth->ty)) {
            rexpr = (e->sty && ctype_is_ref(e->sty))
                ? l_expr(e, c, 1) : lo_printf("&(%s)", te);
            rty = l_render_ret(meth->ty);
        } else {
            rexpr = te;
            rty = meth ? l_render_ret(meth->ty) : "int";
        }
        char *tmp = lo_printf("__ret_tmp_%d", l_ret_seq_next());
        l_eh_decl_add(lo_printf("%s %s;", rty, tmp));
        char *s1 = l_eh_guard(lo_printf("%s = %s;", tmp, rexpr));
        char *s2 = l_eh_guard(lo_printf("%sreturn %s;", l_live_dtors(c), tmp));
        return l_eh_group(c, l_eh_cat(l_eh_cat(pre, s1), s2), 1);
    }
    case NK_IF: {
        char *els = lo_strdup("");
        if (s->c)
            els = lo_printf(" else %s", l_body_scope(s->c, c, is_const, 0, 0));
        if (l_eh_has_call(s->a)) {
            char *tc;
            char *pre = l_eh_eval(s->a, c, &tc);
            char *cc = l_eh_cond();
            char *head = l_eh_cat(pre, l_eh_guard(lo_printf("%s = (%s != 0);", cc, tc)));
            char *ckpt = l_eh_ckpt(c);
            char *then = l_body_scope(s->b, c, is_const, 0, 0);
            char *inner = lo_printf("%s%s %s", head, ckpt,
                                    l_eh_guard(lo_printf("if (%s) %s%s", cc, then, els)));
            return l_eh_block_decls(c, inner);
        }
        return NULL;                          /* 条件无调用：分支语句各自守卫 */
    }
    case NK_WHILE: {
        LowerCtx lsc = *c;                    /* 循环体作用域=break/continue 边界 */
        if (l_eh_has_call(s->a)) {
            char *tc;
            char *pre = l_eh_eval(s->a, c, &tc);
            char *cc = l_eh_cond();
            char *head = l_eh_cat(pre, l_eh_guard(lo_printf("%s = (%s != 0);", cc, tc)));
            head = lo_printf("%s%s", head, l_eh_ckpt(c));
            char *body = l_body_scope(s->b, &lsc, is_const, 1, 1);
            char *brk = g ? lo_printf("if (!%s || __ex_active) break;", cc)
                          : lo_printf("if (!%s) break;", cc);
            return l_eh_block_decls(c, lo_printf("while (1) { %s %s %s }", head, brk, body));
        }
        if (g) {
            char *body = l_body_scope(s->b, &lsc, is_const, 1, 1);
            char *ce = l_expr(s->a, &lsc, 0);
            return lo_printf("while ((%s) && !__ex_active) %s", ce, body);
        }
        return NULL;
    }
    case NK_FOR: {
        LowerCtx fsc = *c;                    /* init 作用域：break 边界 */
        fsc.store = l_store_child(c->store);
        fsc.dtors = l_dtor_child(c->dtors);
        fsc.break_at = fsc.dtors;
        Node *init = s->a;
        int init_simple = (!init || (init->k == NK_VARDECL &&
                         (!init->a || (!l_eh_has_call(init->a) && !l_eh_has_effect(init->a))) &&
                         !init->hoists));
        int need = (!init_simple || l_eh_has_call(s->b) || l_eh_has_call(s->c) ||
                    (g && s->c && l_eh_has_effect(s->c)));
        if (!need) {
            if (!g) return NULL;
            char *body = l_body_scope(s->d, &fsc, is_const, 0, 1);
            char *init_c = lo_strdup("");
            if (init) {
                char *it = l_stmt(init, &fsc, is_const);
                size_t n = strlen(it);
                init_c = lo_strdup(it);
                if (n && init_c[n - 1] == ';') init_c[n - 1] = 0;
            }
            char *cond = s->b ? l_expr(s->b, &fsc, 0) : lo_strdup("1");
            char *step = s->c ? l_expr(s->c, &fsc, 0) : lo_strdup("");
            char *fbody = lo_printf("for (%s; (%s && !__ex_active); %s) %s",
                                    init_c, cond, step, body);
            char *dt = l_scope_dtors(&fsc);
            return dt[0] ? lo_printf("{ %s %s}", fbody, dt) : lo_strdup(fbody);
        }
        /* 规范形：step 置于循环顶（首轮跳过）——continue 仍先 step 再判条件 */
        char *init_txt = init ? l_stmt(init, &fsc, is_const) : lo_strdup("");
        char *cond_txt = lo_strdup("");
        if (s->b) {
            if (l_eh_has_call(s->b)) {
                char *tc;
                char *pre = l_eh_eval(s->b, &fsc, &tc);
                char *cc = l_eh_cond();
                char *brk = g ? lo_printf("if (!%s || __ex_active) break;", cc)
                              : lo_printf("if (!%s) break;", cc);
                char *s1 = l_eh_cat(pre, l_eh_guard(lo_printf("%s = (%s != 0);", cc, tc)));
                cond_txt = lo_printf("%s%s %s", s1, l_eh_ckpt(c), brk);
            } else {
                char *ccx = l_expr(s->b, &fsc, 0);
                cond_txt = g ? lo_printf("if (!(%s) || __ex_active) break;", ccx)
                             : lo_printf("if (!(%s)) break;", ccx);
            }
        }
        char *step_txt = lo_strdup("");
        if (s->c) {
            char *st;
            char *pre_s = l_eh_effect_stmt(s->c, &fsc, &st);
            step_txt = lo_printf("%s%s", l_eh_cat(pre_s, l_eh_guard(st)), l_eh_ckpt(c));
        }
        char *go = lo_printf("__eh_go%d", l_eh_seq_next());
        char *body = l_body_scope(s->d, &fsc, is_const, 0, 1);
        char *dt = l_scope_dtors(&fsc);
        char *loop = l_eh_block_decls(c, lo_printf(
            "int %s = 1; while (1) { if (!%s) { %s } %s = 0; %s %s }",
            go, go, step_txt, go, cond_txt, body));
        return lo_printf("{ %s %s %s }", init_txt, loop, dt);
    }
    case NK_SWITCH:
        if (l_eh_has_call(s->a)) {
            char *te;
            char *pre = l_eh_eval(s->a, c, &te);
            char *cc = l_eh_cond();
            char *head = l_eh_cat(pre, l_eh_guard(lo_printf("%s = (%s);", cc, te)));
            char *sw = l_switch_stmt(s, c, is_const, cc);
            char *inner = lo_printf("%s%s %s", head, l_eh_ckpt(c), l_eh_guard(sw));
            return l_eh_block_decls(c, inner);
        }
        if (g) return l_eh_guard(l_switch_stmt(s, c, is_const, NULL));
        return NULL;
    case NK_BREAK:
        return g ? l_eh_guard(lo_printf("%sbreak;", l_exit_dtors(
            c, c->break_at, "break 无循环/switch 边界"))) : NULL;
    case NK_CONT:
        return g ? l_eh_guard(lo_printf("%scontinue;", l_exit_dtors(
            c, c->cont_at, "continue 无循环边界"))) : NULL;
    case NK_TRY:
        return eh_try(s, c, is_const);
    default:
        return NULL;
    }
}
