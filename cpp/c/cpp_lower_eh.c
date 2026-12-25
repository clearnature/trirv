/* cpp_lower_eh.c —— 2026-12-05 EH 两段式降级（方案 C 检查点展开的完备化）。
 * 对齐 cpp_lower.py EH 块：_eh_call/_eh_has_call/_eh_has_effect/_eh_guard/
 * eh_ckpt/_eh_take/eh_block/eh_group/_eh_ty/eh_eval/_eh_tmp/_eh_cond/
 * _eh_call_parts/_eh_kids/_eh_expr_stmt_text/_eh_effect_stmt/_eh_delete_text。
 * 模型（见 cpp_lower.py 块首注释）：可抛点只有调用；含调用的语句两段式——
 * 各调用按求值序逐个求入临时量（各带守卫）→ 提交语句（已无调用）在守卫下执行。
 * 语句帧=替换表（调用节点 → 临时量）+ 临时量声明；LowerCtx.sub_lo/decl_lo 是
 * 当前帧起点，l_stmt 压栈弹栈。本文件=帧 + 表达式求值核心；语句降级在
 * cpp_lower_eh_stmt.c。注意：lo_printf 实参里不得调用有编号副作用的函数
 * （C 实参求值序未定义——与 Python 求值序逐字对齐须先落局部变量）。 */
#include "cpp_lower_legacy.h"
#include <stdlib.h>
#include <string.h>

extern EhSub *L_EH_SUBS;
extern int L_EH_NSUBS, L_EH_CAPSUBS;
extern char **L_EH_DECLS;
extern int L_EH_NDECLS, L_EH_CAPDECLS;
extern int L_EH_SEQ, L_EH_TRY_SEQ;

int l_eh_try_site(void) { return ++L_EH_TRY_SEQ; }
int l_eh_seq_next(void) { return ++L_EH_SEQ; }

static void decl_add(char *d);

void l_eh_decl_add(char *d) { decl_add(d); }

void l_eh_frame_begin(LowerCtx *fc) { fc->sub_lo = L_EH_NSUBS; fc->decl_lo = L_EH_NDECLS; }

void l_eh_frame_end(LowerCtx *fc) {
    if (L_EH_NDECLS != fc->decl_lo) l_bug("EH 临时量声明泄漏");
    L_EH_NSUBS = fc->sub_lo;
    L_EH_NDECLS = fc->decl_lo;
}

EhSub *l_eh_sub_find(LowerCtx *c, Node *e) {
    for (int i = L_EH_NSUBS - 1; i >= c->sub_lo; i--)
        if (L_EH_SUBS[i].e == e) return &L_EH_SUBS[i];
    return NULL;
}

static void sub_add(Node *e, char *name, int is_ref) {
    if (L_EH_NSUBS >= L_EH_CAPSUBS) {
        L_EH_CAPSUBS = L_EH_CAPSUBS ? L_EH_CAPSUBS * 2 : 16;
        L_EH_SUBS = realloc(L_EH_SUBS, sizeof(EhSub) * (size_t)L_EH_CAPSUBS);
    }
    L_EH_SUBS[L_EH_NSUBS].e = e;
    L_EH_SUBS[L_EH_NSUBS].name = name;
    L_EH_SUBS[L_EH_NSUBS].is_ref = is_ref;
    L_EH_NSUBS++;
}

static void decl_add(char *d) {
    if (L_EH_NDECLS >= L_EH_CAPDECLS) {
        L_EH_CAPDECLS = L_EH_CAPDECLS ? L_EH_CAPDECLS * 2 : 16;
        L_EH_DECLS = realloc(L_EH_DECLS, sizeof(char *) * (size_t)L_EH_CAPDECLS);
    }
    L_EH_DECLS[L_EH_NDECLS++] = d;
}

/* typeid 伪调用（静态/动态皆是——Python 以 ti_kind is None 判真调用） */
static int is_typeid(Node *e) {
    return e && e->k == NK_FREECALL && e->s && !strcmp(e->s, "typeid");
}

int l_eh_is_call(Node *e) {
    if (!e) return 0;
    if (e->k == NK_METHODCALL) return 1;
    if (e->k == NK_FREECALL) return !is_typeid(e);
    return (e->k == NK_BIN || e->k == NK_ASSIGN) && e->call != NULL;
}

int l_eh_has_call(Node *e) {
    return e != NULL && (l_eh_is_call(e) || l_has_call(e));
}

int l_eh_has_effect(Node *e) {
    if (!e) return 0;
    if (e->k == NK_ASSIGN || e->k == NK_INCDEC) return 1;
    if (e->k == NK_METHODCALL || e->k == NK_FREECALL) return !is_typeid(e);
    if (e->k == NK_BIN)
        return e->call != NULL || l_eh_has_effect(e->a) || l_eh_has_effect(e->b);
    if (e->k == NK_UN || e->k == NK_INCDEC) return l_eh_has_effect(e->a);
    if (e->k == NK_COND)
        return l_eh_has_effect(e->a) || l_eh_has_effect(e->b) ||
               l_eh_has_effect(e->c);
    if (e->k == NK_MEMBER || e->k == NK_NAMEDCAST) return l_eh_has_effect(e->a);
    return 0;
}

char *l_eh_guard(const char *body) {
    return lo_printf("if (!__ex_active) { %s }", body);
}

char *l_eh_ckpt(LowerCtx *c) {
    /* 函数级传播检查点（守卫区内为空串） */
    if (c->guard || !c->eh_flag) return lo_strdup("");
    return lo_printf(" if (__ex_active) { %s }", l_eh_ret(c));
}

char *l_eh_tmp(const char *ty_c) {
    L_EH_SEQ++;
    char *n = lo_printf("__eh_t%d", L_EH_SEQ);
    decl_add(lo_printf("%s %s;", ty_c, n));
    return n;
}

char *l_eh_cond(void) {
    L_EH_SEQ++;
    char *n = lo_printf("__eh_c%d", L_EH_SEQ);
    decl_add(lo_printf("int %s;", n));
    return n;
}

/* eh_block：取走本帧临时量声明，与语句拼成 C 块（无声明=语句本体） */
static char *eh_block_take(LowerCtx *c, const char *inner) {
    int nd = L_EH_NDECLS - c->decl_lo;
    if (nd <= 0) {
        L_EH_NDECLS = c->decl_lo;
        return lo_strdup(inner);
    }
    char *out = lo_strdup("{ ");
    for (int i = c->decl_lo; i < L_EH_NDECLS; i++)
        out = lo_printf("%s%s ", out, L_EH_DECLS[i]);
    L_EH_NDECLS = c->decl_lo;
    return lo_printf("%s%s }", out, inner);
}

char *l_eh_block_decls(LowerCtx *c, const char *inner) {
    return eh_block_take(c, inner);
}

/* 取走本帧临时量声明串（调用方自行发射；数组指针在下次加声明前有效） */
char **l_eh_take_decls(LowerCtx *c, int *n_out) {
    *n_out = L_EH_NDECLS - c->decl_lo;
    char **d = L_EH_DECLS ? L_EH_DECLS + c->decl_lo : NULL;
    L_EH_NDECLS = c->decl_lo;
    return d;
}

char *l_eh_group(LowerCtx *c, const char *inner, int ck) {
    char *body = ck ? lo_printf("%s%s", inner, l_eh_ckpt(c)) : lo_strdup(inner);
    char *out = eh_block_take(c, body);
    return out;
}

/* 前置语句串追加（Python " ".join(pre + [x])） */
char *l_eh_cat(const char *pre, const char *x) {
    return pre[0] ? lo_printf("%s %s", pre, x) : lo_strdup(x);
}

static const char *eh_ty(CType *ty) {
    if (!ty) return "int";
    if (type_kind(ty) == TY_PTR) return l_type_c(ty);
    if (type_kind(ty) == TY_STRUCT) return lo_printf("struct %s", l_flat(ctype_name(ty)));
    return type_name(ty);
}

const char *l_eh_ty(CType *ty) { return eh_ty(ty); }

/* 调用节点的求值序子表达式个数/第 i 个：接收者 → 各实参（算子重载走 .call）。
 * 按序号取（不物化数组——eh_eval 递归会重入）。 */
static Node *call_root(Node *e) {
    if ((e->k == NK_BIN || e->k == NK_ASSIGN) && e->call) return e->call;
    return e;
}

int l_eh_call_count(Node *e) {
    e = call_root(e);
    return ast_count(e->items) + (e->k == NK_METHODCALL ? 1 : 0);
}

Node *l_eh_call_part(Node *e, int i) {
    e = call_root(e);
    if (e->k == NK_METHODCALL) {
        if (i == 0) return e->a;
        i--;
    }
    for (Node *a = e->items; a; a = a->next, i--)
        if (i == 0) return a;
    return NULL;
}

/* 非调用节点的子表达式，按生成 C 文本的求值序（赋值：纯赋值先右后左；
 * 复合赋值先左值地址后右值） */
static int kid_count(Node *e) {
    switch (e->k) {
    case NK_BIN: case NK_ASSIGN: return 2;
    case NK_UN: case NK_INCDEC: case NK_MEMBER: case NK_NAMEDCAST: return 1;
    case NK_COND: return 3;
    case NK_FREECALL: return ast_count(e->items);     /* typeid 伪调用：接收者实参 */
    default: return 0;
    }
}

static Node *kid_at(Node *e, int i) {
    switch (e->k) {
    case NK_BIN: return i == 0 ? e->a : e->b;
    case NK_ASSIGN: {
        int op = e->s != NULL;
        if (i == 0) return op ? e->a : e->b;
        return op ? e->b : e->a;
    }
    case NK_COND: return i == 0 ? e->a : (i == 1 ? e->b : e->c);
    case NK_FREECALL:
        for (Node *a = e->items; a; a = a->next, i--)
            if (i == 0) return a;
        return NULL;
    default: return e->a;
    }
}

/* 两段式求值：返回前置语句串；*val_out=结果文本。所有调用节点（含嵌套）都
 * 求入临时量并登记替换，结果文本不再含调用。 */
char *l_eh_eval(Node *e, LowerCtx *c, char **val_out) {
    char *pre = lo_strdup("");
    if (l_eh_is_call(e)) {
        int np = l_eh_call_count(e);
        for (int i = 0; i < np; i++) {
            Node *k = l_eh_call_part(e, i);
            if (l_eh_has_call(k)) {
                char *v;
                pre = l_eh_cat(pre, l_eh_eval(k, c, &v));
            }
        }
        L_EH_SEQ++;
        char *n = lo_printf("__eh_t%d", L_EH_SEQ);
        char *ctext;
        if (e->sty && ctype_is_ref(e->sty)) {
            /* 引用返回：指针临时（转发本体；值语境=(*t)，引用实参=t） */
            CType *pt = ctype_pointee(e->sty);
            char *decl = (type_kind(pt) == TY_STRUCT)
                ? lo_printf("%s *%s;", eh_ty(pt), n)
                : lo_printf("%s%s *%s;", ctype_is_const(pt) ? "const " : "",
                            type_name(pt), n);
            ctext = l_expr(e, c, 1);            /* 先渲染（子节点替换已生效） */
            sub_add(e, n, 1);                   /* 再登记自身替换 */
            *val_out = lo_printf("(*%s)", n);   /* 值语境=读引用对象 */
            decl_add(decl);
        } else {
            char *decl = lo_printf("%s %s;", eh_ty(e->sty), n);
            ctext = l_expr(e, c, 0);
            sub_add(e, n, 0);
            *val_out = n;
            decl_add(decl);
        }
        return l_eh_cat(pre, l_eh_guard(lo_printf("%s = %s;", n, ctext)));
    }
    if (e->k == NK_BIN && (!strcmp(e->s, "&&") || !strcmp(e->s, "||")) &&
        l_eh_has_call(e->b)) {
        /* 短路：右侧只在左侧未决出结果时求值（抛出后不再求右侧；左侧无调用
         * 而右侧有调用时同样须语句化——否则右侧被提前无条件求值） */
        char *tl;
        char *pl = l_eh_eval(e->a, c, &tl);
        char *n = l_eh_tmp("int");
        sub_add(e, n, 0);                       /* 结果=临时量：父节点按名引用 */
        char *tr;
        char *pr = l_eh_eval(e->b, c, &tr);
        const char *cond = !strcmp(e->s, "&&") ? n : lo_printf("!%s", n);
        char *s1 = l_eh_cat(pl, l_eh_guard(lo_printf("%s = (%s != 0);", n, tl)));
        char *inner = lo_printf("%s%s", pr,
                                l_eh_guard(lo_printf("%s = (%s != 0);", n, tr)));
        char *s2 = l_eh_guard(lo_printf("if (%s) { %s }", cond, inner));
        *val_out = n;
        return l_eh_cat(s1, s2);
    }
    if (e->k == NK_COND && (l_eh_has_call(e->b) || l_eh_has_call(e->c))) {
        /* 三目：各支条件求值（抛出后不落任一支） */
        char *tc;
        char *pc = l_eh_eval(e->a, c, &tc);
        char *n = l_eh_tmp(eh_ty(e->sty));
        sub_add(e, n, 0);
        char *cc = l_eh_cond();
        char *tt;
        char *pt = l_eh_eval(e->b, c, &tt);
        char *te;
        char *pe = l_eh_eval(e->c, c, &te);
        char *pre2 = l_eh_cat(pc, l_eh_guard(lo_printf("%s = (%s != 0);", cc, tc)));
        char *then_s = lo_printf("%s%s", pt, l_eh_guard(lo_printf("%s = %s;", n, tt)));
        char *else_s = lo_printf("%s%s", pe, l_eh_guard(lo_printf("%s = %s;", n, te)));
        char *s2 = l_eh_guard(lo_printf("if (%s) { %s }else { %s }", cc, then_s, else_s));
        *val_out = n;
        return l_eh_cat(pre2, s2);
    }
    int nk = kid_count(e);
    for (int i = 0; i < nk; i++) {
        Node *k = kid_at(e, i);
        if (l_eh_has_call(k)) {
            char *v;
            pre = l_eh_cat(pre, l_eh_eval(k, c, &v));
        }
    }
    *val_out = l_expr(e, c, 0);
    return pre;
}

/* 表达式语句文本（赋值类在语句位去外层括号，同 ExprStmt 既有口径） */
char *l_eh_expr_stmt_text(Node *e, const char *te) {
    size_t n = strlen(te);
    if (e->k == NK_ASSIGN && n >= 2 && te[0] == '(' && te[n - 1] == ')')
        return lo_printf("%.*s;", (int)n - 2, te + 1);
    return lo_printf("%s;", te);
}

/* 单表达式语句的两段式：返回前置语句串；*commit_out=语句文本。根调用内联
 * （最后效果）。 */
char *l_eh_effect_stmt(Node *e, LowerCtx *c, char **commit_out) {
    char *pre = lo_strdup("");
    if (l_eh_is_call(e)) {
        int np = l_eh_call_count(e);
        for (int i = 0; i < np; i++) {
            Node *k = l_eh_call_part(e, i);
            if (l_eh_has_call(k)) {
                char *v;
                pre = l_eh_cat(pre, l_eh_eval(k, c, &v));
            }
        }
        *commit_out = lo_printf("%s;", l_expr(e, c, 0));
        return pre;
    }
    char *te = NULL;
    pre = l_eh_eval(e, c, &te);
    *commit_out = l_eh_expr_stmt_text(e, te);
    return pre;
}

char *l_eh_delete_text(Node *s, const char *ce) {
    char *out = lo_strdup("");
    if (s->s2)
        out = lo_printf("%s_dtor(%s);", l_flat(s->s2), ce);
    char *last = (s->f2 && s->ty && ctype_pointee(s->ty))
        ? lo_printf("%s_delete(%s);", l_flat(ctype_name(ctype_pointee(s->ty))), ce)
        : lo_printf("__tri_delete(%s);", ce);
    return out[0] ? lo_printf("%s %s", out, last) : last;
}
