/* cpp_sema_op.c —— 0.1.6 P0 拆分：guards/bind 注记/默认实参/算子重载。
 * 原 cpp_sema_expr.c 辅助块直迁（函数行数纪律 ≤300）。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

Node *sema_find_method_owner(Sema *, const char *cname, const char *name,
                             int nargs, char **owner_out);
Node *sema_find_free_func(Sema *, const char *name, int nargs,
                          const char *cur_ns);
CType *sema_set_ty(Node *e, CType *t);
CType *sema_check_expr(Sema *, Node *, Scope *, int);
void sema_guard_access(Sema *, const char *owner, const char *name,
                       int acc, const char *table_kind);

void sema_guard_access(Sema *S, const char *owner, const char *name,
                       int acc, const char *table_kind) {
    (void)table_kind;
    if (acc == ACC_PUBLIC) return;
    const char *cur = S->cur_cls
        ? (S->cur_cls->s2 ? S->cur_cls->s2 : S->cur_cls->s) : NULL;
    int ok = 0;
    if (cur) {
        if (!strcmp(cur, owner)) ok = 1;
        else if (acc == ACC_PROTECTED) {
            const char *c = cur;               /* protected：派生链可见 */
            while (c) {
                ClassInfo *ci = sema_find_class(S, c);
                if (!ci) break;
                if (!strcmp(c, owner) || (ci->name && !strcmp(ci->name, owner)))
                    { ok = 1; break; }
                c = ci->base;
            }
        }
    }
    if (ok) return;
    const char *cn = acc == ACC_PRIVATE ? "私有" : "受保护";
    char buf[256];
    snprintf(buf, sizeof(buf), "访问控制：%s::%s 是%s成员，当前语境不可访问",
             owner, name, cn);
    sema_error("E0", buf);
}

/* 成员/静态成员访问级（owner 类内声明处；缺省 public） */
int sema_member_acc(Sema *S, const char *owner, const char *name) {
    ClassInfo *ci = owner ? sema_find_class(S, owner) : NULL;
    if (!ci) return ACC_PUBLIC;
    for (int i = 0; i < ci->nmems; i++)
        if (!strcmp(ci->mems[i].name, name)) return ci->mems[i].acc;
    return ACC_PUBLIC;
}

int sema_static_acc(Sema *S, const char *owner, const char *name) {
    ClassInfo *ci = owner ? sema_find_class(S, owner) : NULL;
    if (!ci) return ACC_PUBLIC;
    for (int i = 0; i < ci->nstatics; i++)
        if (!strcmp(ci->statics[i].name, name)) return ci->statics[i].acc;
    return ACC_PUBLIC;
}

int sema_is_derived_from(Sema *S, const char *k, const char *base_cls) {
    if (!k || !base_cls) return 0;
    char *stack[64]; int sp = 0;
    stack[sp++] = strdup(k);
    char *seen[64]; int ns = 0;
    while (sp) {
        char *cur = stack[--sp];
        int dup = 0;
        for (int i = 0; i < ns; i++)
            if (!strcmp(seen[i], cur)) { dup = 1; break; }
        if (dup) continue;
        if (ns < 64) seen[ns++] = cur;
        ClassInfo *ci = sema_find_class(S, cur);
        if (!ci) continue;
        if (!strcmp(cur, base_cls) || !strcmp(ci->name, base_cls)) return 1;
        for (int b = 0; b < ci->nbases && b < S_MAX_MEMBERS; b++)
            if (sp < 60) stack[sp++] = ci->bases[b];
    }
    return 0;
}

int sema_base_index(Sema *S, const char *k, const char *base_cls) {
    ClassInfo *ci = sema_find_class(S, k);
    if (!ci) return -1;
    for (int i = 0; i < ci->nbases; i++)
        if (!strcmp(ci->bases[i], base_cls)) return i;
    return -1;
}

/* ---- guards ---- */
void sema_ptr_int_guard(Sema *S, CType *lt, CType *rt, Node *rhs) {
    CType *lb = ctype_kind(lt) == CTY_REF ? ctype_pointee(lt) : lt;
    CType *rb = ctype_kind(rt) == CTY_REF ? ctype_pointee(rt) : rt;
    if (ctype_kind(lb) == CTY_PTR && ctype_kind(rb) == CTY_INT) {
        if (!(rhs->k == NK_NUM && rhs->num == 0))
            sema_error("E0", "整数→指针隐式转换（reinterpret_cast=0.0.31 子集拒绝；零指针字面量 0 除外）");
    }
    if (ctype_kind(lb) == CTY_INT && ctype_kind(rb) == CTY_PTR)
        sema_error("E0", "指针→整数隐式转换（reinterpret_cast=0.0.31 子集拒绝）");
}

void sema_const_obj_guard(Sema *S, Node *lhs) {
    if (lhs->k == NK_ID) {
        if (lhs->sty && ctype_is_const(lhs->sty))
            sema_error("K3", "const 对象不可赋值");
    } else if (lhs->k == NK_MEMBER) {
        if (lhs->a && lhs->a->sty) {
            CType *ot = lhs->a->sty;
            if (ctype_kind(ot) == CTY_CLASS && ctype_is_const(ot))
                sema_error("K3", "const 对象成员不可写");
        }
        if (lhs->ty && ctype_is_const(lhs->ty))
            sema_error("K3", "const 对象成员不可写");
    }
}

void sema_note_upcast(Sema *S, Node *rhs, CType *lt) {
    if (rhs->k != NK_UN || strcmp(rhs->s, "&")) return;
    if (ctype_kind(lt) != CTY_PTR || ctype_kind(ctype_pointee(lt)) != CTY_CLASS) return;
    CType *ot = rhs->a ? rhs->a->sty : NULL;
    if (!ot || ctype_kind(ot) != CTY_CLASS) return;
    const char *ck = ctype_name(ot);
    if (!sema_is_derived_from(S, ck, ctype_name(ctype_pointee(lt)))) return;
    int idx = sema_base_index(S, ck, ctype_name(ctype_pointee(lt)));
    if (idx > 0) rhs->up_base = idx;         /* 专用字段（0.1.6 P0 停用 f2） */
}

/* 表达式类型双写：sty=lower/dump 主用；ty 保留旧读者 */
CType *sema_set_ty(Node *e, CType *t) {
    e->sty = t;
    e->ty = t;
    return t;
}

static int is_this_receiver(Node *x) {
    return x && (x->k == NK_THIS ||
                 (x->k == NK_ID && x->ref_kind == RK_MEMBER));
}

/* 实参链尾插（默认实参补全用；Python e.args.append 对应物） */
static void arg_append(Node *call, Node *arg) {
    arg->next = NULL;
    if (!call->items) { call->items = arg; return; }
    Node *t = call->items;
    while (t->next) t = t->next;
    t->next = arg;
}

/* 形参链第 i 项（0 基） */
static Node *param_at(Node *meth, int i) {
    Node *p = meth->items;
    while (p && i-- > 0) p = p->next;
    return p;
}

/* 默认实参补全：nargs→nparams（后缀规则已由 check_defaults 保证） */
void sema_fill_defaults(Node *call, Node *meth) {
    int nargs = ast_count(call->items), nparams = ast_count(meth->items);
    while (nargs < nparams) {
        Node *p = param_at(meth, nargs);
        if (!p || !p->c) sema_error("E0", "实参不足且缺省位无默认");
        arg_append(call, p->c);
        nargs++;
    }
}

/* 重载候选：形参 nargs 之后全有默认 */
int sema_trailing_defaults_ok(Node *decl, int nargs) {
    int n = 0;
    for (Node *p = decl->items; p; p = p->next, n++)
        if (n >= nargs && !p->c) return 0;
    return 1;
}

/* ---- check_args：bind 注记（N8 落点；0.1.6 P0 写 Node.bind）---- */
/* 类值形参：用户拷贝构造/析构类暂不支持，拒绝静默 C 结构复制。
 * exact support 需 callee pointer-arg + 局部 copy ctor + 参数 dtor。 */
void sema_guard_value_class_param(Sema *S, CType *pty, const char *pn) {
    if (!pty || ctype_kind(pty) != CTY_CLASS) return;
    ClassInfo *ci = sema_find_class(S, ctype_name(pty));
    if (!ci) return;
    int user_copy = 0;
    for (Node *c = ci->ctors; c; c = c->next)
        if (sema_is_copy_ctor(c, ci->key)) { user_copy = 1; break; }
    if (user_copy || ci->dtor)
        sema_error("E0", "类值形参含用户拷贝构造/析构：按值语义暂不支持");
}

void sema_check_args(Sema *S, Node *args, Node *meth, Scope *sc,
                     int is_const) {
    Node *pp = meth->items;
    for (Node *a = args; a && pp; a = a->next, pp = pp->next) {
        CType *at = sema_check_expr(S, a, sc, is_const);
        CType *pty = pp->ty;
        if (ctype_kind(pty) == CTY_REF) {
            if (ctype_kind(at) == CTY_REF) a->bind = BIND_REF;
            else if (a->lval) a->bind = BIND_ADDR;
            else if (ctype_is_const(ctype_pointee(pty))) a->bind = BIND_MAT;
            else sema_error("N8", "非 const 引用形参绑定临时量——C++ 法：非常量左值引用不延寿，保持拒绝");
        } else if (ctype_kind(pty) == CTY_CLASS) {
            sema_guard_value_class_param(S, pty, pp->s);
            /* C 签名 struct T p 按值：实参传值，不再取址（test59） */
            a->bind = (ctype_kind(at) == CTY_REF || a->lval) ? BIND_VALUE : BIND_MAT;
        } else {
            a->bind = (ctype_kind(at) == CTY_REF) ? BIND_DEREF : BIND_VALUE;
        }
    }
}

/* 0.0.23 算子重载：对象二元运算 → 成员 1 参优先 / 自由 2 参兜底 */
CType *sema_resolve_binop(Sema *S, Node *e, Scope *sc, int is_const) {
    char name[64];
    snprintf(name, sizeof(name), "operator%s", e->s);
    char *o = NULL;
    Node *meth = sema_find_method_owner(S, ctype_name(e->a->sty), name, 1, &o);
    Node *node;
    if (meth) {
        if (is_const && !(FBIT(meth->f1, F_CONST)) && is_this_receiver(e->a))
            sema_error("K2", "const 方法经 this 调非 const 方法");
        node = ast_new(NK_METHODCALL, e->line);
        node->a = e->a;
        node->s = strdup(name);
        e->b->next = NULL;
        node->items = e->b;
        node->nitems = 1;
        sema_check_args(S, node->items, meth, sc, is_const);
        node->sig = meth;
        node->sig_owner = strdup(o);
        sema_set_ty(node, meth->ty);
        node->lval = 0;
    } else {
        Node *f = sema_find_free_func(S, name, 2, S->cur_ns);
        if (!f)
            sema_error("E0", "无 operator 重载（成员 1 参/自由 2 参均未定义）");
        node = ast_new(NK_FREECALL, e->line);
        node->s = strdup(name);
        e->a->next = e->b;
        e->b->next = NULL;
        node->items = e->a;
        node->nitems = 2;
        sema_check_args(S, node->items, f, sc, is_const);
        node->sig = f;
        sema_set_ty(node, f->ty);
        node->lval = 0;
    }
    e->call = node;
    return sema_set_ty(e, node->sty);
}

