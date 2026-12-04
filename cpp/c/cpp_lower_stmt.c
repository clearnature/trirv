/* cpp_lower_stmt.c —— 0.1.6 P2：语句降级（对齐 cpp_lower.py
 * 572-822 子集：VarDecl/CtorStmt/ExprStmt/Return/If/While/For/Block/
 * DeleteStmt + hoist_pre 四通道；Throw/Try=P7、CopyInit=P4）。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

/* RAII 唯一存储名作用域链（对齐 Python __store__）。 */
struct LStore {
    LStore *parent;
    struct { char *name, *store; } *v;
    int n, cap;
};

struct LDtor {
    LDtor *parent;
    Node *head, *tail;      /* 本作用域对象，构造序 */
};

LDtor *l_dtor_child(LDtor *parent) {
    LDtor *d = calloc(1, sizeof(LDtor));
    d->parent = parent;
    return d;
}

void l_dtor_add(LowerCtx *c, const char *store, const char *ckey) {
    if (!c->dtors) c->dtors = l_dtor_child(NULL);
    Node *n = ast_new(NK_INIT, 0);
    n->s = lo_strdup(store);
    n->s2 = lo_strdup(ckey);
    if (c->dtors->tail) c->dtors->tail->next = n;
    else c->dtors->head = n;
    c->dtors->tail = n;
}

static char *dtor_rev(Node *n) {
    if (!n) return lo_strdup("");
    char *rest = dtor_rev(n->next);
    char *cur = lo_printf("%s_dtor(&%s); ", l_flat(n->s2), n->s);
    return rest[0] ? lo_printf("%s%s", rest, cur) : cur;
}

char *l_scope_dtors(LowerCtx *c) {
    return dtor_rev(c && c->dtors ? c->dtors->head : NULL);
}

/* break/continue 退出作用域的逆序析构（2026-12-05 第一档）：从边界作用域
 * （含）到当前作用域。对齐 cpp_lower.py exit_dtors——层间不加空格（与
 * Python "".join 同口径）。 */
char *l_exit_dtors(LowerCtx *c, LDtor *boundary, const char *what) {
    char *out = lo_strdup("");
    int hit = 0;
    for (LDtor *s = c ? c->dtors : NULL; s; s = s->parent) {
        char *d = dtor_rev(s->head);
        out = lo_printf("%s%s", out, d);
        if (s == boundary) { hit = 1; break; }
    }
    if (!hit) l_bug(what);
    return out;
}

char *l_live_dtors(LowerCtx *c) {
    char *out = lo_strdup("");
    for (LDtor *s = c ? c->dtors : NULL; s; s = s->parent) {
        char *d = dtor_rev(s->head);
        if (d[0]) out = out[0] ? lo_printf("%s %s", out, d) : d;
    }
    return out;
}

/* 单语句子作用域：BlockStmt 自带；有 dtor 才包 C 块（对齐 Python）。
 * brk/cont（2026-12-05）：循环/switch 体——新建一层作用域并登记为
 * break/continue 边界（体为块时，块作用域是它的子层，析构串自然包含）。 */
static char *l_body_scope(Node *s, LowerCtx *c, int is_const, int brk, int cont) {
    if (s->k == NK_BLOCK && !brk && !cont) return l_stmt(s, c, is_const);
    LowerCtx bc = *c;
    bc.store = l_store_child(c->store);
    bc.dtors = l_dtor_child(c->dtors);
    if (brk) bc.break_at = bc.dtors;
    if (cont) bc.cont_at = bc.dtors;
    char *inner = l_stmt(s, &bc, is_const);
    char *dt = l_scope_dtors(&bc);
    /* 2026-12-05 根修（对齐 cpp_lower.py body_scope）：非块体一律包 C 块——
     * 降级文本常是多条 C 语句（析构+跳转 / 临时+析构+return / ctor+EH 检查），
     * 无花括号拼在 if/while/for 后会把跳转变无条件。块体（循环体的
     * NK_BLOCK）沿用旧式：块自带花括号，bc 层恒空。 */
    if (s->k == NK_BLOCK) return dt[0] ? lo_printf("{ %s %s}", inner, dt) : inner;
    return lo_printf("{ %s %s}", inner, dt);
}

LStore *l_store_child(LStore *parent) {
    LStore *s = calloc(1, sizeof(LStore));
    s->parent = parent;
    return s;
}

void l_store_declare(LowerCtx *c, const char *name, const char *store) {
    if (!c->store) c->store = l_store_child(NULL);
    LStore *s = c->store;
    if (s->n >= s->cap) {
        s->cap = s->cap ? s->cap * 2 : 8;
        s->v = realloc(s->v, sizeof(*s->v) * (size_t)s->cap);
    }
    s->v[s->n].name = lo_strdup(name);
    s->v[s->n].store = lo_strdup(store);
    s->n++;
}

const char *l_store_find(LowerCtx *c, const char *name) {
    for (LStore *s = c ? c->store : NULL; s; s = s->parent)
        for (int i = 0; i < s->n; i++)
            if (!strcmp(s->v[i].name, name)) return s->v[i].store;
    return NULL;
}

static int LRET_SEQ;

char *l_stmts(Node *body, LowerCtx *c, int is_const) {
    char *out = lo_strdup("");
    for (Node *s = body; s; s = s->next) {
        char *u = l_stmt(s, c, is_const);
        out = out[0] ? lo_printf("%s %s", out, u) : u;
    }
    return out;
}

static char *stmt_value_args(Node *args, LowerCtx *c) {
    char *out = lo_strdup("");
    for (Node *a = args; a; a = a->next) {
        char *p = l_expr(a, c, 0);
        out = out[0] ? lo_printf("%s, %s", out, p) : p;
    }
    return out;
}

static char *dtor_prefix(LowerCtx *c) { return l_live_dtors(c); }

static char *l_eh_ret(LowerCtx *c) {
    char *dt = dtor_prefix(c);
    if (c->terminate) return lo_printf("%sreturn 134;", dt);
    return lo_printf("%s%s", dt, c->ret_void ? "return;" : "return 0;");
}

static char *hoist_pre(Node *s, LowerCtx *c) {
    if (!s->hoists) return lo_strdup("");
    char *out = lo_strdup("");
    for (Node *h = s->hoists; h; h = h->next) {
        const char *tn = h->s;
        Node *e = h->a;
        char *part = NULL;
        if (e->sty && e->sty->kind == TY_CLASS) {
            if (e->k == NK_FREECALL && e->sig && e->sig->k == NK_CTOR) {
                char *cf = l_flat(e->s);
                char *args = stmt_value_args(e->items, c);
                part = lo_printf("struct %s %s; %s_ctor(&%s, %s);",
                                 cf, tn, cf, tn, args);
            } else {
                char *cf = l_flat(type_name(e->sty));
                char *ce = l_expr(e, c, 0);
                part = lo_printf("struct %s %s; %s = %s;", cf, tn, tn, ce);
            }
        } else if (e->k == NK_NEW) {
            char *cf = l_flat(e->s);
            char *args = stmt_value_args(e->items, c);
            char *alloc = l_alloc_expr(cf);
            char *ctor = e->sig
                ? (args[0] ? lo_printf(" %s_ctor(%s, %s);", cf, tn, args)
                           : lo_printf(" %s_ctor(%s);", cf, tn))
                : lo_strdup("");
            part = lo_printf("struct %s *%s = %s;%s", cf, tn, alloc, ctor);
        } else if (e->sty && e->sty->kind == TY_PTR) {
            char *rf = l_flat(type_name(e->sty->pointee));
            char *ce = l_expr(e, c, 0);
            part = lo_printf("struct %s_v *%s = %s;", rf, tn, ce);
        } else {
            char *ce = l_expr(e, c, 0);
            if (l_has_call(e))
                part = lo_printf("int %s; %s = %s;", tn, tn, ce);
            else
                part = lo_printf("const int %s = %s;", tn, ce);
        }
        out = out[0] ? lo_printf("%s %s", out, part) : part;
    }
    return out[0] ? lo_printf("%s ", out) : out;
}

static char *l_stmt1(Node *s, LowerCtx *c, int is_const) {
    switch (s->k) {
    case NK_VARDECL: {
        sema_sc_declare(c->sc, s->s, s->ty);   /* Python 先登记再发射 */
        if (s->ty && s->ty->kind == TY_REF) {
            CType *pt = s->ty->pointee;
            const char *pre = pt->is_const ? "const " : "";
            char *rhs;
            if (s->a && s->a->sty && s->a->sty->kind == TY_REF)
                rhs = l_expr(s->a, c, 1);
            else
                rhs = lo_printf("&(%s)", l_expr(s->a, c, 0));
            return lo_printf("%s%s *%s = %s;", pre, type_name(pt), s->s, rhs);
        }
        char *base;
        const char *cpre = "";
        if (s->ty && s->ty->kind == TY_PTR) {
            base = l_type_c(s->ty);
        } else {
            base = lo_strdup(type_name(s->ty));
            cpre = (s->ty && s->ty->is_const) ? "const " : "";
        }
        if (!s->a) return lo_printf("%s%s %s;", cpre, base, s->s);
        if (s->ty && s->ty->kind == TY_PTR && s->a->k == NK_NEW) {
            char *cf = l_flat(s->a->s);
            char *args = stmt_value_args(s->a->items, c);
            char *alloc = l_alloc_expr(cf);
            char *ctor = s->a->sig
                ? (args[0] ? lo_printf(" %s_ctor(%s, %s);", cf, s->s, args)
                           : lo_printf(" %s_ctor(%s);", cf, s->s))
                : lo_strdup("");
            return lo_printf("struct %s *%s = %s;%s", cf, s->s, alloc, ctor);
        }
        char *val = l_expr(s->a, c, 0);
        if (l_has_call(s->a)) {
            char *cp = (c->eh_flag && !c->eh_suppress)
                ? lo_printf(" if (__ex_active) { %s }", l_eh_ret(c)) : "";
            return lo_printf("%s%s %s; %s = %s;%s", cpre, base, s->s,
                             s->s, val, cp);
        }
        return lo_printf("%s%s %s = %s;", cpre, base, s->s, val);
    }
    case NK_CTORSTMT: {
        char *cf = l_flat(s->s);
        const char *store = s->mname ? s->mname : s->s2;
        l_store_declare(c, s->s2, store);
        char *args = stmt_value_args(s->items, c);
        char *call = args[0]
            ? lo_printf("%s_ctor(&%s, %s);", cf, store, args)
            : lo_printf("%s_ctor(&%s);", cf, store);
        ClassInfo *ci = sema_find_class(GS, s->s);
        if (ci && ci->dtor) l_dtor_add(c, store, ci->key);
        char *cp = (c->tryd == 0 && c->eh_flag && !c->eh_suppress)
            ? lo_printf(" if (__ex_active) { %s }", l_eh_ret(c)) : "";
        if (l_ctor_hoisted(store))
            return lo_printf("%s%s", call, cp);
        return lo_printf("struct %s %s; %s%s", cf, store, call, cp);
    }
    case NK_EXPRSTMT: {
        char *raw = l_expr(s->a, c, 0);
        char *core = raw;
        /* 语句位：去掉赋值的外层括号（对齐 cpp_lower.py ExprStmt） */
        if (s->a->k == NK_ASSIGN && !s->a->call && raw[0] == '(')
            core = lo_printf("%.*s", (int)strlen(raw) - 2, raw + 1);
        char *ce = lo_printf("%s;", core);
        if (l_has_call(s->a) && c->tryd == 0 && c->eh_flag &&
            !c->eh_suppress)
            ce = lo_printf("%s if (__ex_active) { %s }", ce, l_eh_ret(c));
        return ce;
    }
    case NK_RETURN: {
        char *dt = dtor_prefix(c);
        if (!s->a) return lo_printf("%sreturn;", dt);
        char *rexpr;
        const char *rty;
        if (c->method && c->method->ty && c->method->ty->kind == TY_REF) {
            rexpr = (s->a->sty && s->a->sty->kind == TY_REF)
                ? l_expr(s->a, c, 1) : lo_printf("&(%s)", l_expr(s->a, c, 0));
            rty = l_render_ret(c->method->ty);
        } else {
            rexpr = l_expr(s->a, c, 0);
            rty = c->method ? l_render_ret(c->method->ty) : "int";
        }
        if (!dt[0]) return lo_printf("return %s;", rexpr);
        LRET_SEQ++;
        char *tmp = lo_printf("__ret_tmp_%d", LRET_SEQ);
        return lo_printf("%s %s = %s; %sreturn %s;", rty, tmp, rexpr, dt, tmp);
    }
    case NK_IF: {
        char *els = "";
        char *then_u = l_body_scope(s->b, c, is_const, 0, 0);
        char *out = lo_printf("if (%s) %s", l_expr(s->a, c, 0), then_u);
        if (s->c) {
            els = l_body_scope(s->c, c, is_const, 0, 0);
            out = lo_printf("%s else %s", out, els);
        }
        return out;
    }
    case NK_WHILE:
        return lo_printf("while (%s) %s", l_expr(s->a, c, 0),
                         l_body_scope(s->b, c, is_const, 1, 1));   /* 体=break/continue 边界 */
    case NK_FOR: {
        LowerCtx fc = *c;
        fc.store = l_store_child(c->store);
        fc.dtors = l_dtor_child(c->dtors);
        fc.break_at = fc.dtors;          /* init 作用域=break 边界（对齐 Python fsc） */
        char *init = s->a ? l_stmt(s->a, &fc, is_const) : lo_strdup(";");
        char *init_c = lo_strdup(init);
        size_t n = strlen(init_c);
        if (n && init_c[n - 1] == ';') init_c[n - 1] = 0;
        char *cond = s->b ? l_expr(s->b, &fc, 0) : lo_strdup("1");
        char *step = s->c ? l_expr(s->c, &fc, 0) : lo_strdup("");
        char *fbody = lo_printf("for (%s; %s; %s) %s", init_c, cond, step,
                                l_body_scope(s->d, &fc, is_const, 0, 1));   /* 体=continue 边界 */
        char *dt = l_scope_dtors(&fc);
        return dt[0] ? lo_printf("{ %s %s}", fbody, dt) : fbody;
    }
    case NK_BLOCK: {
        LowerCtx bc = *c;
        bc.store = l_store_child(c->store);
        bc.dtors = l_dtor_child(c->dtors);
        char *inner = l_stmts(s->items, &bc, is_const);
        char *dt = l_scope_dtors(&bc);
        return dt[0] ? lo_printf("{ %s %s}", inner, dt)
                     : lo_printf("{ %s }", inner);
    }
    case NK_DELETESTMT: {
        char *ce = l_expr(s->a, c, 0);
        char *out = NULL;
        if (s->s2)
            out = lo_printf("%s_dtor(%s);", l_flat(s->s2), ce);
        char *last;
        if (s->f2 && s->ty && s->ty->pointee)
            last = lo_printf("%s_delete(%s);", l_flat(s->ty->pointee->name), ce);
        else
            last = lo_printf("__tri_delete(%s);", ce);
        return out ? lo_printf("%s %s", out, last) : last;
    }
    case NK_COPYINIT: {
        char *cf = l_flat(s->s);
        sema_sc_declare(c->sc, s->s2, s->ty);
        if (s->a && s->a->k == NK_FREECALL && s->a->sig &&
            s->a->sig->k == NK_CTOR) {
            char *args = stmt_value_args(s->a->items, c);
            return lo_printf("struct %s %s; %s_ctor(&%s, %s);",
                             cf, s->s2, cf, s->s2, args);
        }
        char *rhs = l_expr(s->a, c, 0);
        if (s->conv)
            return lo_printf("struct %s %s; %s_ctor(&%s, %s);",
                             cf, s->s2, cf, s->s2, rhs);
        if (s->f2)
            return lo_printf("struct %s %s; %s_ctor_copy(&%s, &(%s));",
                             cf, s->s2, cf, s->s2, rhs);
        return lo_printf("struct %s %s; %s = %s;", cf, s->s2, s->s2, rhs);
    }
    case NK_THROW:
    case NK_TRY:
        return l_stmt_eh(s, c, is_const);
    case NK_SWITCH:
        return l_switch_stmt(s, c, is_const);
    case NK_BREAK:                       /* 2026-12-05：退出作用域逆序析构后 break */
        return lo_printf("%sbreak;", l_exit_dtors(c, c->break_at, "break 无循环/switch 边界"));
    case NK_CONT:
        return lo_printf("%scontinue;", l_exit_dtors(c, c->cont_at, "continue 无循环边界"));
    default:
        l_bug("未知语句节点");
    }
    return NULL;
}

char *l_stmt(Node *s, LowerCtx *c, int is_const) {
    char *pre = hoist_pre(s, c);
    char *body = l_stmt1(s, c, is_const);
    return pre[0] ? lo_printf("%s%s", pre, body) : body;
}
