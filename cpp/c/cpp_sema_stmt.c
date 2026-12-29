/* cpp_sema_stmt.c —— S2c：check 主循环/check_stmt 全分支/check_return/
 * rewrite_implicit_this（0.1.5）。诊断码 E0/N8/K1/K2/R1 与 Python 恒等。 */
#include "cpp_sema.h"
#include "cpp_mangle.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

CType *sema_check_expr(Sema *, Node *, Scope *, int);
void sema_check_stmt(Sema *, Node *, Scope *, int);
void sema_check_args(Sema *, Node *args, Node *meth, Scope *, int is_const);
void sema_note_upcast(Sema *, Node *rhs, CType *lt);
void sema_guard_base_slice(Sema *, CType *pty, Node *a);

/* 重载候选辅助（0.1.6 P0：默认实参以 N_PARAM.c 判定） */
static int trailing_defaults(Node *decl, int nargs) {
    int n = 0;
    for (Node *p = decl->items; p; p = p->next, n++)
        if (n >= nargs && !p->c) return 0;
    return 1;
}

static void ctor_arg_append(Node *call, Node *arg) {
    arg->next = NULL;
    if (!call->items) { call->items = arg; return; }
    Node *t = call->items;
    while (t->next) t = t->next;
    t->next = arg;
}

static void fill_ctor_defaults(Node *call, Node *decl) {
    int nargs = ast_count(call->items), n = 0;
    Node *p = decl->items;
    for (; p && n < nargs; p = p->next, n++) { }
    for (; p; p = p->next) {
        if (!p->c) sema_error("E0", "实参不足且缺省位无默认");
        ctor_arg_append(call, p->c);
    }
}

/* ---- Scope ---- */
static Scope *scope_new(Scope *parent) {
    Scope *sc = calloc(1, sizeof(Scope));
    sc->parent = parent;
    return sc;
}

Scope *sema_scope_new(Scope *parent) { return scope_new(parent); }

CType *sema_sc_find_local(Scope *sc, const char *name) {
    /* 只查非根作用域（根=全局）；用于区分局部遮蔽与全局。 */
    for (Scope *s = sc; s && s->parent; s = s->parent)
        for (int i = 0; i < s->nvars; i++)
            if (!strcmp(s->vars[i].name, name)) return s->vars[i].ty;
    return NULL;
}

CType *sema_sc_find(Scope *sc, const char *name) {
    for (Scope *s = sc; s; s = s->parent)
        for (int i = 0; i < s->nvars; i++)
            if (!strcmp(s->vars[i].name, name)) return s->vars[i].ty;
    return NULL;
}

void sema_sc_declare(Scope *sc, const char *name, CType *ty) {
    if (sc->nvars >= sc->vars_cap) {
        sc->vars_cap = sc->vars_cap ? sc->vars_cap * 2 : 8;
        sc->vars = realloc(sc->vars,
                           sizeof(struct ScopeEnt) * (size_t)sc->vars_cap);
        if (!sc->vars) abort();
    }
    sc->vars[sc->nvars].name = strdup(name);
    sc->vars[sc->nvars].ty = ty;
    sc->nvars++;
}

/* ---- check_return：R1/K1（引用返回面）---- */
static void check_return(Sema *S, Node *meth, Node *expr) {
    if (!meth || !expr) return;
    if (ctype_is_ref(meth->ty)) {
        if (ctype_is_ref(expr->sty)) return;         /* 引用转发 */
        if (!expr->lval)
            sema_error("R1", "引用返回绑非左值——临时量物化=0.0.9 生命周期扩展");
        if (FBIT(meth->f1, F_CONST))
            sema_error("K1", "const 方法引用返回绑自身成员——写通道穿透 const");
    }
    /* VALUE 返回 ← REF 表达式：自动解引用（lower 落 *(…)） */
}

/* ---- 语句检查（全分支）---- */
void sema_check_stmt(Sema *S, Node *s, Scope *sc, int is_const) {
    switch (s->k) {
    case NK_VARDECL: {
        if (ctype_is_ref(s->ty)) {
            if (!s->a) sema_error("E0", "引用声明需初始化器");
            sema_check_expr(S, s->a, sc, is_const);
            if (!ctype_is_const(ctype_pointee(s->ty)) && !s->a->lval &&
                !ctype_is_ref(s->a->sty))
                sema_error("N8", "非 const 引用绑临时量——C++ 法：保持拒绝");
        } else if (s->a) {
            CType *it = sema_check_expr(S, s->a, sc, is_const);
            sema_guard_ptr_int(S, s->ty, it, s->a);   /* 审计 F6 */
            sema_note_upcast(S, s->a, s->ty);         /* 0.0.43 声明类型为准 */
        }
        sema_sc_declare(sc, s->s, s->ty);
        break;
    }
    case NK_CTORSTMT: {
        const char *ckey = sema_resolve_class(S, s->s, S->cur_ns);
        if (!ckey) sema_error("E0", "类未定义");
        if (sema_is_abstract(S, ckey))
            sema_error("E0", "抽象类不可实例化（含未覆盖的纯虚函数）");
        s->s = strdup(ckey);
        Node *hit = NULL; int nhit = 0;
        int nargs = ast_count(s->items);
        for (Node *c = sema_find_class(S, ckey)->ctors; c; c = c->next) {
            if (sema_is_copy_ctor(c, ckey)) continue;   /* 拷贝 ctor 不参与 */
            int n = ast_count(c->items);
            if (n == nargs ||
                (n > nargs && trailing_defaults(c, nargs))) {
                hit = c; nhit++;
            }
        }
        if (nhit > 1) sema_error("E0", "构造歧义");
        if (!hit) {
            char msg[512];
            snprintf(msg, sizeof(msg), "%s 无 %d 参构造", ckey, nargs);
            sema_error("E0", msg);
        }
        s->sig = hit;
        sema_check_ctor_sig(S, hit, ckey);         /* 2026-12-05：删除的隐式默认 ctor */
        fill_ctor_defaults(s, hit);                /* 0.1.6 P0：默认补全 */
        Node *pp = hit->items;
        for (Node *a = s->items; a; a = a->next, pp = pp ? pp->next : NULL) {
            sema_check_expr(S, a, sc, is_const);
            if (pp) {
                sema_guard_value_class_param(S, pp->ty, pp->s);
                sema_note_upcast(S, a, pp->ty);        /* T2-b-0 */
                sema_guard_base_slice(S, pp->ty, a);
            }
        }
        sema_sc_declare(sc, s->s2, ctype_class(ckey, 0));
        if (sema_find_class(S, ckey)->dtor)
            sema_fn_dtor_push(S, s->s2, ckey);     /* 0.0.37 RAII 追踪 */
        break;
    }
    case NK_THROW:
        S->eh_flag = 1;
        if (!s->a) {
            if (S->cur_catch == 0)
                sema_error("E0", "bare rethrow 须在 catch 内");
            break;
        }
        sema_check_expr(S, s->a, sc, is_const);
        /* 2026-12-05 类右值抛出（throw E(3) / throw mk()）：物化为临时后抛出
         * （C++ 法：异常对象由操作数拷贝初始化；prvalue 直接物化） */
        if (type_kind(s->a->sty) == TY_STRUCT && !s->a->lval &&
            (s->a->k == NK_FREECALL || s->a->k == NK_METHODCALL))
            s->mat_throw = 1;
        if (type_kind(s->a->sty) == TY_STRUCT && (s->a->lval || s->mat_throw)) {
            s->throw_cls = strdup(ctype_name(s->a->sty));  /* 0.0.38 类对象抛出 */
            const char *tck = sema_resolve_class(S, ctype_name(s->a->sty),
                                                 S->cur_ns);
            if (!tck) tck = ctype_name(s->a->sty);
            int sz = sema_class_size(S, tck);
            if (sz > 64)                             /* 0.1.1 G2：__ex_buf 容量（40-trit：8 槽 × 8 tryte，旧 45 口径 72） */
                sema_error("E0", "throw 对象尺寸超 __ex_buf 容量 64（≤8 int 槽 × 8 tryte）");
        } else if (type_kind(s->a->sty) != TY_INT && type_kind(s->a->sty) != TY_CHAR)
            sema_error("E0", "throw 操作数限 int/char/类左值/类右值调用");
        break;
    case NK_TRY: {
        S->eh_flag = 1;
        sema_check_stmts(S, s->a, scope_new(sc), is_const);
        S->cur_catch++;
        for (Node *arm = s->items; arm; arm = arm->next) {
            Scope *csc = scope_new(sc);
            if (!arm->ty) {                        /* catch(...) */
                sema_check_stmts(S, arm->b, csc, is_const);
                continue;
            }
            if (ctype_is_ref(arm->ty)) {
                if (type_kind(ctype_pointee(arm->ty)) != TY_STRUCT)
                    sema_error("E0", "catch 类型限 int/char/类引用");
                sema_sc_declare(csc, arm->s, arm->ty);
            } else if (type_kind(arm->ty) == TY_INT || type_kind(arm->ty) == TY_CHAR) {
                sema_sc_declare(csc, arm->s, arm->ty);
            } else {
                sema_error("E0", "catch 类型限 int/char/类引用");
            }
            sema_check_stmts(S, arm->b, csc, is_const);
        }
        S->cur_catch--;
        break;
    }
    case NK_COPYINIT: {
        const char *ckey = sema_resolve_class(S, s->s, S->cur_ns);
        if (!ckey) sema_error("E0", "类未定义");
        if (sema_is_abstract(S, ckey)) sema_error("E0", "抽象类不可实例化");
        s->s = strdup(ckey);
        CType *rt = sema_check_expr(S, s->a, sc, is_const);
        CType *bt = ctype_is_ref(rt) ? ctype_pointee(rt) : rt;
        if (type_kind(bt) != TY_STRUCT || strcmp(ctype_name(bt), ckey)) {
            if (type_kind(bt) == TY_INT || type_kind(bt) == TY_CHAR) {
                /* 2026-12-05 根修：曾取首个单参 ctor 并截断 ctor 链（c->next=NULL）
                 * ——拷贝 ctor 误参与转换、后续 ctor 全丢。对齐 Python：非拷贝
                 * 单参 ctor 恰一个。 */
                Node *hits = NULL; int nhit = 0;
                for (Node *c = sema_find_class(S, ckey)->ctors; c; c = c->next)
                    if (!sema_is_copy_ctor(c, ckey) && ast_count(c->items) == 1) {
                        hits = c; nhit++;
                    }
                if (nhit != 1)
                    sema_error("E0", "拷贝初始化无唯一转换构造");
                if (FBIT(hits->f1, F_EXPLICIT))
                    sema_error("E0", "explicit 构造禁止隐式转换");
                s->conv = hits; s->f2 = 0;         /* user_copy=0 */
                s->ty = ctype_class(ckey, 0);
                sema_sc_declare(sc, s->s2, s->ty);
                break;
            }
            sema_error("E0", "拷贝初始化类型不匹配");
        }
        int uc = 0;
        for (Node *c2 = sema_find_class(S, ckey)->ctors; c2; c2 = c2->next)
            if (sema_is_copy_ctor(c2, ckey)) { uc = 1; break; }
        s->f2 = uc;                                /* user_copy（有拷贝 ctor） */
        s->ty = ctype_class(ckey, 0);
        if (sema_find_class(S, ckey)->dtor)
            sema_fn_dtor_push(S, s->s2, ckey);     /* 0.0.37 RAII */
        /* X v = X(args)：prvalue 直接构造（C++17 保证省略，lower 零拷贝通道） */
        if ((s->f2 & 1) && s->a && !s->a->lval &&
            !(s->a->k == NK_FREECALL && s->a->sig && s->a->sig->k == NK_CTOR))
            sema_error("E0", "用户拷贝构造仅支持左值源（右值物化=后续版本）");
        sema_sc_declare(sc, s->s2, s->ty);
        break;
    }
    case NK_DELETESTMT: {
        CType *et = sema_check_expr(S, s->a, sc, is_const);
        if (type_kind(et) != TY_PTR || type_kind(ctype_pointee(et)) != TY_STRUCT)
            sema_error("E0", "delete 操作数须为对象指针");
        s->ty = et;
        ClassInfo *di = sema_find_class(S, ctype_name(ctype_pointee(et)));
        s->s2 = (di && di->dtor) ? di->key : NULL;
        s->f2 = (di && di->has_op_delete) ? 1 : 0;
        break;
    }
    case NK_EXPRSTMT:
        sema_check_expr(S, s->a, sc, is_const);
        break;
    case NK_RETURN:
        if (s->a) sema_check_expr(S, s->a, sc, is_const);
        /* T2-b-0：return 派生指针给基指针返回类型——取基子对象（位 i>0 偏移）；
         * T2-b-0b：基类引用返回类型同样注记（return *this; / return ob;） */
        if (s->a && S->cur_method && S->cur_method->ty &&
            (type_kind(S->cur_method->ty) == TY_PTR || ctype_is_ref(S->cur_method->ty)))
            sema_note_upcast(S, s->a, S->cur_method->ty);
        check_return(S, S->cur_method, s->a);
        break;
    case NK_IF: {
        /* 2026-12-05 根修（对齐 cpp_sema.py）：非块体子句自成作用域——此前
         * `if (c) Box b(…);` 的 b 泄漏到外层，与后续同名声明混型误诊 */
        sema_check_expr(S, s->a, sc, is_const);
        sema_check_stmt(S, s->b, s->b->k == NK_BLOCK ? sc : sema_scope_new(sc), is_const);
        if (s->c)
            sema_check_stmt(S, s->c, s->c->k == NK_BLOCK ? sc : sema_scope_new(sc), is_const);
        break;
    }
    case NK_WHILE:
        sema_check_expr(S, s->a, sc, is_const);
        S->loop_depth++;                  /* 2026-12-05 第一档：break/continue 合法域 */
        sema_check_stmt(S, s->b, s->b->k == NK_BLOCK ? sc : sema_scope_new(sc), is_const);
        S->loop_depth--;
        break;
    case NK_FOR: {
        Scope *fsc = sema_scope_new(sc);  /* for-init 声明不外溢（对齐 Python） */
        if (s->a) sema_check_stmt(S, s->a, fsc, is_const);
        if (s->b) sema_check_expr(S, s->b, fsc, is_const);
        if (s->c) sema_check_expr(S, s->c, fsc, is_const);
        S->loop_depth++;
        sema_check_stmt(S, s->d, s->d->k == NK_BLOCK ? fsc : sema_scope_new(fsc), is_const);
        S->loop_depth--;
        break;
    }
    case NK_SWITCH: sema_check_switch(S, s, sc, is_const); break;
    case NK_BREAK:
        if (S->loop_depth == 0 && S->switch_depth == 0)
            sema_error("E0", "break 不在 switch/循环内");
        break;
    case NK_CONT:
        if (S->loop_depth == 0)
            sema_error("E0", "continue 不在循环内");
        break;
    case NK_BLOCK: {
        Scope *inner = scope_new(sc);
        for (Node *x = s->items; x; x = x->next)
            sema_check_stmt(S, x, inner, is_const);
        break;
    }
    default:
        sema_error("E0", "未知语句");
    }
}

void sema_check_stmts(Sema *S, Node *ss, Scope *sc, int is_const) {
    for (Node *s = ss; s; s = s->next)
        sema_check_stmt(S, s, sc, is_const);
}
