/* cpp_sema_special.c —— 2026-12-05 子对象生命周期契约（sema 侧）。对齐
 * cpp_sema.py _find_ctor/_ctor_usable/_check_ctor_sig/_build_init_plan/
 * _synthesize_special_members/_sub_keys。
 *
 * 规范化初始化清单（Canonical Init Plan）：每个 ctor 一份全展开、已排序的
 * 步骤表，lower 只消费、不重排、不解析 ctor。步骤节点复用 NK_INIT：
 *   f1=kind（0=base 1=member 2=scalar） s=名称 s2=类键（scalar=NULL）
 *   items=实参链（默认实参已补全；浅拷贝包装——不改原初始化列表的 next 链）
 *   num=基类序号 sig=子对象 ctor（解析失败=NULL）
 * 顺序=基类声明序（多继承严格左→右）→ 非静态成员声明序（忽略初始化列表
 * 书写序）；构造体是清单的最后阶段（不在表内）。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

CType *sema_check_expr(Sema *S, Node *e, Scope *sc, int is_const);
void sema_guard_value_class_param(Sema *S, CType *pty, const char *pn);
void sema_note_upcast(Sema *, Node *rhs, CType *lt);
void sema_guard_base_slice(Sema *, CType *pty, Node *a);

static int chain_len(Node *n) {
    int k = 0;
    for (; n; n = n->next) k++;
    return k;
}

static Node *arg_wrap(Node *src) {          /* 浅拷贝包装（独立 next） */
    Node *n = malloc(sizeof(Node));
    *n = *src;
    n->next = NULL;
    return n;
}

static void chain_add(Node **head, Node **tail, Node *n) {
    n->next = NULL;
    if (*tail) (*tail)->next = n; else *head = n;
    *tail = n;
}

static const char *resolve_or(Sema *S, const char *name, const char *ns) {
    const char *k = sema_resolve_class(S, name, ns);
    return k ? k : name;
}

static int is_base_key(ClassInfo *ci, const char *k) {
    for (int b = 0; b < ci->nbases; b++)
        if (!strcmp(ci->bases[b], k)) return 1;
    return 0;
}

static CType *member_type(ClassInfo *ci, const char *mn) {
    for (int i = 0; i < ci->nmems; i++)
        if (!strcmp(ci->mems[i].name, mn)) return ci->mems[i].ty;
    return NULL;
}

/* 初始化器目标是否基类槽位（限定键=基类键） */
static int init_is_base(Sema *S, Node *cd, ClassInfo *ci, Node *in) {
    return is_base_key(ci, resolve_or(S, in->s, cd->ns));
}

static Node *init_for_base(Sema *S, Node *cd, ClassInfo *ci, Node *inits,
                           const char *bkey) {
    for (Node *in = inits; in; in = in->next)
        if (init_is_base(S, cd, ci, in) &&
            !strcmp(resolve_or(S, in->s, cd->ns), bkey)) return in;
    return NULL;
}

static Node *init_for_member(Sema *S, Node *cd, ClassInfo *ci, Node *inits,
                             const char *mn) {
    for (Node *in = inits; in; in = in->next)
        if (!strcmp(in->s, mn) && !init_is_base(S, cd, ci, in)) return in;
    return NULL;
}

/* 按实参数命中非拷贝 ctor（规则同 X(args)：精确数，或形参更多且缺省位全有
 * 默认值）。返回 0=无 1=唯一 2=歧义；*out=命中。 */
static int find_ctor(Sema *S, const char *ckey, int nargs, Node **out) {
    Node *hit = NULL;
    int nh = 0;
    for (Node *c = sema_find_class(S, ckey)->ctors; c; c = c->next) {
        if (sema_is_copy_ctor(c, ckey)) continue;
        int n = chain_len(c->items), k = 0, ok = 1;
        for (Node *p = c->items; p; p = p->next, k++)
            if (k >= nargs && !p->c) { ok = 0; break; }
        if (n == nargs || (n > nargs && ok)) {
            hit = c;
            nh++;
        }
    }
    *out = hit;
    return nh > 1 ? 2 : (nh == 1 ? 1 : 0);
}

/* 构造可用（C++ 法：未删除）。用户声明的 ctor 恒可用；隐式默认 ctor 须其
 * 清单里每个类类型子对象都有可用的 0 参构造（递归，与类的检查顺序无关；
 * seen=访问路径上的类键，环=视为可用）。 */
static int ctor_usable(Sema *S, Node *sig, const char *ckey,
                       const char **seen, int nseen) {
    if (!sig) return 0;
    if (!sig->implicit) return 1;
    if (sig->deleted) return 0;
    for (int i = 0; i < nseen; i++)
        if (!strcmp(seen[i], ckey)) return 1;
    const char *path[S_MAX_CLASSES];
    int np = 0;
    for (int i = 0; i < nseen && np < S_MAX_CLASSES - 1; i++) path[np++] = seen[i];
    path[np++] = ckey;
    for (Node *st = sig->init_plan; st; st = st->next)
        if (st->f1 != SP_SCALAR && !ctor_usable(S, st->sig, st->s2, path, np))
            return 0;
    return 1;
}

void sema_check_ctor_sig(Sema *S, Node *sig, const char *ckey) {
    /* 隐式默认 ctor 的 odr 使用点：已删除 → E0（C++ 法：报错点在使用处） */
    if (!ctor_usable(S, sig, ckey, NULL, 0)) {
        char msg[512];
        snprintf(msg, sizeof(msg), "%s 无默认构造（基类/类类型成员不可默认构造）",
                 ckey);
        sema_error("E0", msg);
    }
}

/* 步骤 ctor 解析 + 默认实参补全。implicit=隐式默认 ctor 的清单（失败不报错，
 * 记 deleted）；explicit=用户写出的初始化器。 */
static Node *plan_bind(Sema *S, Node *cd, ClassInfo *ci, int kind,
                       const char *name, const char *ckey, Node *args, int idx,
                       int explicit, int implicit, int *deleted) {
    ckey = resolve_or(S, ckey, cd->ns);
    int given = chain_len(args);
    Node *sig = NULL;
    int res = sema_find_class(S, ckey)
        ? find_ctor(S, ckey, given, &sig) : 0;
    if (res != 1) {
        if (implicit && !explicit) {
            *deleted = 1;
            sig = NULL;
        } else {
            char msg[512];
            if (res == 2)
                snprintf(msg, sizeof(msg), "%s 构造初始化%s %s：构造歧义 无 %d 参构造",
                         ci->name, kind == SP_BASE ? "基类" : "成员", name, ckey, given);
            else
                snprintf(msg, sizeof(msg), "%s 构造初始化%s %s：无 %d 参构造",
                         ci->name, kind == SP_BASE ? "基类" : "成员", name, ckey, given);
            sema_error("E0", msg);
        }
    }
    /* 实参链：浅拷贝包装 + 默认补全（与 X(args) 同规则） */
    Node *nhead = NULL, *ntail = NULL;
    for (Node *a = args; a; a = a->next)
        chain_add(&nhead, &ntail, arg_wrap(a));
    int k = 0;
    for (Node *p = sig ? sig->items : NULL; p; p = p->next, k++)
        if (k >= given) chain_add(&nhead, &ntail, arg_wrap(p->c));
    k = 0;
    for (Node *a = nhead; a; a = a->next, k++) {
        Node *p = NULL;
        int j = 0;
        for (Node *q = sig ? sig->items : NULL; q; q = q->next, j++)
            if (j == k) { p = q; break; }
        if (p) {
            sema_guard_value_class_param(S, p->ty, p->s);
            sema_note_upcast(S, a, p->ty);        /* T2-b-0：ctor 实参派生→基 */
            sema_guard_base_slice(S, p->ty, a);
        }
    }
    Node *st = ast_new(NK_INIT, cd->line);
    st->f1 = kind;
    st->s = strdup(name);
    st->s2 = kind == SP_SCALAR ? NULL : strdup(ckey);
    st->items = nhead;
    st->num = idx;
    st->sig = sig;
    return st;
}

/* 规范化初始化清单。用户 ctor：子对象 ctor 无命中/歧义 → E0（C++ 法：声明处
 * 报错）；隐式默认 ctor：记 deleted——使用处报错，lower 不发射。 */
void sema_build_init_plan(Sema *S, Node *cd, ClassInfo *ci, Node *ctor,
                          Scope *sc) {
    int implicit = ctor->implicit;
    int deleted = 0;
    Node *inits = ctor->c;
    char msg[512];
    for (Node *in = inits; in; in = in->next) {
        int isbase = init_is_base(S, cd, ci, in);
        if (!isbase && !member_type(ci, in->s)) {
            snprintf(msg, sizeof(msg), "构造初始化目标 %s 不是 %s 成员/基类",
                     in->s, ci->name);
            sema_error("E0", msg);
        }
        for (Node *prev = inits; prev != in; prev = prev->next)
            if (!strcmp(prev->s, in->s) &&
                init_is_base(S, cd, ci, prev) == isbase)
                sema_error("E0", "构造初始化目标重复初始化");
        for (Node *a = in->items; a; a = a->next)
            sema_check_expr(S, a, sc, 0);
    }
    Node *phead = NULL, *ptail = NULL;
    for (int b = 0; b < ci->nbases; b++) {
        Node *in = init_for_base(S, cd, ci, inits, ci->bases[b]);
        chain_add(&phead, &ptail,
                  plan_bind(S, cd, ci, SP_BASE, ci->bases[b], ci->bases[b],
                            in ? in->items : NULL, b, in != NULL, implicit,
                            &deleted));
    }
    for (int i = 0; i < ci->nmems; i++) {
        const char *mn = ci->mems[i].name;
        CType *mt = ci->mems[i].ty;
        Node *in = init_for_member(S, cd, ci, inits, mn);
        if (type_kind(mt) == TY_STRUCT) {
            chain_add(&phead, &ptail,
                      plan_bind(S, cd, ci, SP_MEMBER, mn, ctype_name(mt),
                                in ? in->items : NULL, 0, in != NULL, implicit,
                                &deleted));
        } else if (in) {
            if (chain_len(in->items) != 1) {
                snprintf(msg, sizeof(msg),
                         "%s 构造初始化成员 %s：标量成员初始化器限单值",
                         ci->name, mn);
                sema_error("E0", msg);
            }
            Node *st = ast_new(NK_INIT, cd->line);
            st->f1 = SP_SCALAR;
            st->s = strdup(mn);
            st->items = arg_wrap(in->items);
            sema_note_upcast(S, st->items, mt);   /* T2-b-0：指针成员初始化派生→基 */
            st->num = 0;
            chain_add(&phead, &ptail, st);
        }
    }
    ctor->init_plan = phead;
    if (implicit)
        ctor->deleted = deleted;
}

/* 隐式特殊成员合成（2026-12-05 第二档）。无用户声明 ctor（含拷贝）的类补
 * 0 参 CtorDecl（空体：子对象构造由 lower 按清单发射）；无用户声明析构、但
 * 基类/类类型成员需析构的类补空体 DtorDecl。合成节点与用户声明同形
 * （ci->ctors/ci->dtor），命中/原型/降级/RAII 登记各通道无需特判。
 * 析构合成走不动点：类的注册序≠依赖序。 */
void sema_synthesize_special(Sema *S) {
    for (int i = 0; i < S->nclasses; i++) {
        ClassInfo *ci = S->classes[i];
        if (ci->incomplete || ci->ctors) continue;
        Node *c = ast_new(NK_CTOR, ci->def_line);
        c->b = ast_new(NK_BLOCK, ci->def_line);
        c->implicit = 1;
        ci->ctors = c;
    }
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int i = 0; i < S->nclasses; i++) {
            ClassInfo *ci = S->classes[i];
            if (ci->incomplete || ci->dtor) continue;
            int need = 0;
            for (int b = 0; b < ci->nbases && !need; b++) {
                ClassInfo *bi = sema_find_class(S, ci->bases[b]);
                if (bi && bi->dtor) need = 1;
            }
            for (int m = 0; m < ci->nmems && !need; m++) {
                if (type_kind(ci->mems[m].ty) != TY_STRUCT) continue;
                ClassInfo *mi = sema_find_class(S, ctype_name(ci->mems[m].ty));
                if (mi && mi->dtor) need = 1;
            }
            if (need) {
                Node *d = ast_new(NK_DTOR, ci->def_line);
                d->b = ast_new(NK_BLOCK, ci->def_line);
                d->implicit = 1;
                ci->dtor = d;
                changed = 1;
            }
        }
    }
}
