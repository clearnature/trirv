/* cpp_sema_expr2.c —— 2026-12-05 第一档：复合赋值 / 三目 / ++-- / switch 的
 * 语义检查。诊断类别与 Python 版恒等（均 E0，K1/K3 经共用 guard）。
 * 对齐 cpp_sema.py check_expr 的 Assign(op)/Cond/IncDec 分支与 check_stmt 的
 * Switch/Break/Continue。独立成文件：cpp_sema_expr.c 已到 300 行约定上限。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* 跨文件局部原型（同 cpp_sema_expr.c/cpp_sema_stmt.c 的文件内声明） */
void sema_const_obj_guard(Sema *S, Node *lhs);
CType *sema_set_ty(Node *e, CType *t);
void sema_check_stmt(Sema *S, Node *s, Scope *sc, int is_const);

static int is_num(CType *t) {
    return t && (ctype_kind(t) == CTY_INT || ctype_kind(t) == CTY_CHAR || ctype_kind(t) == CTY_BOOL);
}

static CType *strip_ref(CType *t) {
    return t && ctype_kind(t) == CTY_REF ? ctype_pointee(t) : t;
}

/* 复合赋值 lhs op= rhs：算术型 ∪ 指针 ± 整型；透传 C（左值单次求值） */
CType *sema_check_assign_op(Sema *S, Node *e, Scope *sc, int is_const) {
    CType *lt = sema_check_expr(S, e->a, sc, is_const);
    CType *rt = sema_check_expr(S, e->b, sc, is_const);
    CType *lb = strip_ref(lt), *rb = strip_ref(rt);
    int ok = (is_num(lb) && is_num(rb)) ||
             (ctype_kind(lb) == CTY_PTR && (!strcmp(e->s, "+") || !strcmp(e->s, "-")) &&
              is_num(rb));
    if (!ok)
        sema_error("E0", "复合赋值类型不匹配（限算术型 / 指针 ± 整型；对象复合赋值=子集外）");
    sema_const_obj_guard(S, e->a);
    if (is_const && (e->a->k == NK_MEMBER ||
                     (e->a->k == NK_ID && e->a->ref_kind == RK_MEMBER)))
        sema_error("K1", "const 方法内写成员");
    if (!e->a->lval && ctype_kind(lt) != CTY_REF)
        sema_error("E0", "赋值目标非左值且非引用");
    sema_set_ty(e, lb);
    e->lval = 0;
    return e->sty;
}

/* 三目：算术型→int（char/bool 提升）/ 同型指针 */
CType *sema_check_cond(Sema *S, Node *e, Scope *sc, int is_const) {
    sema_check_expr(S, e->a, sc, is_const);
    CType *at = sema_check_expr(S, e->b, sc, is_const);
    CType *bt = sema_check_expr(S, e->c, sc, is_const);
    CType *ab = strip_ref(at), *bb = strip_ref(bt);
    if (is_num(ab) && is_num(bb)) {
        sema_set_ty(e, ctype_int(0));
        e->lval = 0;
        return e->sty;
    }
    if (ctype_kind(ab) == CTY_PTR && ctype_kind(bb) == CTY_PTR && ctype_equal(ab, bb)) {
        sema_set_ty(e, ab);
        e->lval = 0;
        return e->sty;
    }
    sema_error("E0", "三目运算类型不匹配（限算术型 / 同型指针）");
}

/* ++/--：左值、算术型或指针；透传 C */
CType *sema_check_incdec(Sema *S, Node *e, Scope *sc, int is_const) {
    CType *ot = sema_check_expr(S, e->a, sc, is_const);
    CType *ob = strip_ref(ot);
    if (!is_num(ob) && ctype_kind(ob) != CTY_PTR)
        sema_error("E0", "++/-- 操作数须为算术型/指针");
    if (!e->a->lval && ctype_kind(ot) != CTY_REF)
        sema_error("E0", "++/-- 操作数须为左值");
    sema_const_obj_guard(S, e->a);
    if (is_const && (e->a->k == NK_MEMBER ||
                     (e->a->k == NK_ID && e->a->ref_kind == RK_MEMBER)))
        sema_error("K1", "const 方法内写成员");
    sema_set_ty(e, ob);
    e->lval = 0;
    return e->sty;
}

/* 整型常量表达式求值（case 标签/默认实参）。ok=0 → 非常量。
 * 2026-12-05 扩充，逐条对齐 cpp_sema.py const_int：一元 + - !；算术 + - * / %
 * （C 截断除法，除零=非常量）；比较与 && ||（结果 0/1）。位运算不折叠
 * （后端逐 trit 语义）。Num 字面量不限幅；折叠的操作数与结果须在
 * ±CONST_FOLD_LIMIT 内——乘法先判幅再乘，long long 无溢出。 */
#define CONST_FOLD_LIMIT 1099511627776LL      /* 2^40 */
static long long cf_abs(long long v) { return v < 0 ? -v : v; }   /* 不依赖 libc llabs：guest 自译可用 */
static long long cf_trunc_div(long long a, long long b) {
    long long q = cf_abs(a) / cf_abs(b);
    return (a < 0) != (b < 0) ? -q : q;
}
long long sema_const_int(Node *e, int *ok) {
    *ok = 0;
    if (!e) return 0;
    if (e->k == NK_NUM) {
        *ok = 1;
        return (long long)e->num;
    }
    if (e->k == NK_UN) {
        int oka = 0;
        long long v = sema_const_int(e->a, &oka);
        if (!oka || cf_abs(v) > CONST_FOLD_LIMIT) return 0;
        if (!strcmp(e->s, "-")) { *ok = 1; return -v; }
        if (!strcmp(e->s, "+")) { *ok = 1; return v; }
        if (!strcmp(e->s, "!")) { *ok = 1; return v ? 0 : 1; }
        return 0;
    }
    if (e->k == NK_BIN && e->s) {
        int oka = 0, okb = 0;
        long long a = sema_const_int(e->a, &oka);
        long long b = sema_const_int(e->b, &okb);
        if (!oka || !okb) return 0;
        if (cf_abs(a) > CONST_FOLD_LIMIT || cf_abs(b) > CONST_FOLD_LIMIT) return 0;
        const char *op = e->s;
        long long r = 0;
        if (!strcmp(op, "+")) r = a + b;
        else if (!strcmp(op, "-")) r = a - b;
        else if (!strcmp(op, "*")) {
            if (a != 0 && b != 0 && cf_abs(a) > CONST_FOLD_LIMIT / cf_abs(b)) return 0;
            r = a * b;
        } else if (!strcmp(op, "/") || !strcmp(op, "%")) {
            if (b == 0) return 0;
            r = !strcmp(op, "/") ? cf_trunc_div(a, b) : a - cf_trunc_div(a, b) * b;
        } else if (!strcmp(op, "==")) r = a == b;
        else if (!strcmp(op, "!=")) r = a != b;
        else if (!strcmp(op, "<")) r = a < b;
        else if (!strcmp(op, "<=")) r = a <= b;
        else if (!strcmp(op, ">")) r = a > b;
        else if (!strcmp(op, ">=")) r = a >= b;
        else if (!strcmp(op, "&&")) r = (a && b) ? 1 : 0;
        else if (!strcmp(op, "||")) r = (a || b) ? 1 : 0;
        else return 0;
        if (cf_abs(r) > CONST_FOLD_LIMIT) return 0;
        *ok = 1;
        return r;
    }
    return 0;
}

/* switch：控制表达式整型；case 标签整型常量且不重复；至多一个 default；
 * 体内直接声明拒绝（C++ 法：跨 case 标签跳过带初始化的声明=ill-formed）。
 * 查重=回看前序臂重算常量（O(n²)，n=臂数；无常量表=无 case 数上限，
 * 与 Python 版 set 查重同口径——两实现接受面一致）。 */
void sema_check_switch(Sema *S, Node *s, Scope *sc, int is_const) {
    CType *ct = sema_check_expr(S, s->a, sc, is_const);
    if (!is_num(strip_ref(ct)))
        sema_error("E0", "switch 控制表达式须为整型");
    S->switch_depth++;
    int has_default = 0;
    for (Node *arm = s->items; arm; arm = arm->next) {
        if (!arm->a) {
            if (has_default) sema_error("E0", "switch 重复 default");
            has_default = 1;
        } else {
            CType *lt = sema_check_expr(S, arm->a, sc, is_const);
            int ok = 0;
            long long v = sema_const_int(arm->a, &ok);
            if (!is_num(strip_ref(lt)) || !ok)
                sema_error("E0", "case 标签须为整型常量表达式");
            for (Node *prev = s->items; prev != arm; prev = prev->next) {
                int ok2 = 0;
                long long v2 = sema_const_int(prev->a, &ok2);
                if (ok2 && v2 == v) sema_error("E0", "switch 重复 case 值");
            }
        }
        Scope *inner = sema_scope_new(sc);
        for (Node *x = arm->items; x; x = x->next) {
            if (x->k == NK_VARDECL || x->k == NK_CTORSTMT ||
                x->k == NK_COPYINIT)
                sema_error("E0", "switch 体内直接声明须置于块中（跨 case 标签跳过初始化=ill-formed）");
            sema_check_stmt(S, x, inner, is_const);
        }
    }
    S->switch_depth--;
}
