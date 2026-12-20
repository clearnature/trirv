/* cpp_sema_expr.c —— S2c：check_expr 全分支/check_args/guards/
 * resolve_binop（0.1.5）。诊断码与 Python 版恒等。 */
#include "cpp_sema.h"
#include "cpp_mangle.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

Node *sema_find_method_owner(Sema *S, const char *cname, const char *name,
                             int nargs, char **owner_out);
CType *sema_find_member(Sema *S, const char *cname, const char *name);
CType *sema_find_static_owner(Sema *S, const char *cname, const char *name,
                              char **owner_out);
Node *sema_chain_impl(Sema *S, const char *ckey, const char *slot);
Node *sema_instantiate_func(Sema *S, Node *tmpl, CType **concs, int nconcs,
                            const char *fname);
CType *sema_find_member_owner(Sema *S, const char *cname, const char *name,
                              char **owner_out);
CType *sema_find_static_owner(Sema *S, const char *cname, const char *name,
                              char **owner_out);
Node *sema_find_method_owner(Sema *S, const char *cname, const char *name,
                             int nargs, char **owner_out);
int sema_is_abstract(Sema *S, const char *ckey);
Node *sema_find_free_func(Sema *S, const char *name, int nargs,
                          const char *cur_ns);
void sema_guard_ptr_int(Sema *S, CType *lt, CType *rt, Node *rhs);
void sema_check_stmts(Sema *S, Node *ss, Scope *sc, int is_const);


/* 跨文件（0.1.6 P0 拆分）：op.c / call.c */
CType *sema_resolve_binop(Sema *S, Node *e, Scope *sc, int is_const);
CType *sema_check_namedcast(Sema *S, Node *e, Scope *sc, int is_const);
void sema_guard_access(Sema *S, const char *owner, const char *name,
                       int acc, const char *table_kind);
int sema_is_derived_from(Sema *S, const char *k, const char *base_cls);
int sema_base_index(Sema *S, const char *k, const char *base_cls);
int sema_base_path(Sema *S, const char *k, const char *base_cls, int *out, int cap);
void sema_note_ptr_pair(Sema *S, Node *le, CType *lt, Node *re, CType *rt);
void sema_guard_base_slice(Sema *S, CType *pty, Node *a);
void sema_ptr_int_guard(Sema *S, CType *lt, CType *rt, Node *rhs);
void sema_const_obj_guard(Sema *S, Node *lhs);
void sema_note_upcast(Sema *S, Node *rhs, CType *lt);
CType *sema_set_ty(Node *e, CType *t);
void sema_fill_defaults(Node *call, Node *meth);
int sema_trailing_defaults_ok(Node *decl, int nargs);
void sema_check_args(Sema *S, Node *args, Node *meth, Scope *sc, int is_const);
int sema_member_acc(Sema *S, const char *owner, const char *name);
int sema_static_acc(Sema *S, const char *owner, const char *name);
CType *sema_check_freecall(Sema *S, Node *e, Scope *sc, int is_const);

/* `Cls::静态成员` 的限定访问（0.1.6 P0：正确切分 "::"）。查到 = 填注记并返回类型；名字不是这种形态或查不到
 * = NULL（节点不改）。DEF-SEMA-QUALSTATIC-METHOD-01（2026-12-20 段 38 审计）：这段逻辑此前只写在自由函数
 * 语境那一支里，成员语境那一支（S->cur_cls 非空）在「当类名解析」失败处就报未声明——成员函数里
 * `return VB::sb;`（本类自己的、位 0 基的、位 1 基的都一样）一律 E0，宿主正常。抽成函数，两处共用。 */
static CType *sema_qualified_static(Sema *S, Node *e) {
    char q[256];
    char *sep;
    char *owner = NULL;
    const char *member, *ckey, *own;
    CType *mt;

    snprintf(q, sizeof(q), "%s", e->s);
    sep = strstr(q, "::");
    if (!sep) return NULL;
    *sep = 0;
    member = sep + 2;
    ckey = sema_resolve_class(S, q, S->cur_ns);
    mt = ckey ? sema_find_static_owner(S, ckey, member, &owner) : NULL;
    if (!mt) return NULL;
    own = owner ? owner : ckey;
    sema_guard_access(S, own, member, sema_static_acc(S, own, member), "static");
    e->ref_kind = RK_STATIC;
    e->owner = strdup(own);
    e->s = strdup(member);             /* 短名（lower 拼全局名用） */
    e->sty = mt;
    e->lval = 1;
    return mt;
}

/* ---- check_expr ---- */
CType *sema_check_expr(Sema *S, Node *e, Scope *sc, int is_const) {
    switch (e->k) {
    case NK_NUM:
        /* 2026-12-05 第一档：f1=1 bool 字面量 / f1=2 char 字面量 → 对应类型 */
        e->sty = e->f1 == 1 ? ctype_bool(0) : e->f1 == 2 ? ctype_char(0)
                            : ctype_int(0);
        e->lval = 0;
        return e->sty;
    case NK_STRLIT:
        e->sty = ctype_int(0); e->lval = 0;
        return e->sty;
    case NK_THIS:
        if (!S->cur_cls) sema_error("E0", "this 在类外");
        if (S->cur_method && (FBIT(S->cur_method->f1, F_STATIC)))
            sema_error("E0", "static 方法无 this");
        e->sty = ctype_class(S->cur_cls->s2 ? S->cur_cls->s2
                                       : S->cur_cls->s, is_const);
        e->lval = 1;
        return e->sty;
    case NK_ID: {
        CType *vt = sema_sc_find(sc, e->s);
        if (vt) {
            if (!sema_sc_find_local(sc, e->s) && e->line) {
                for (Node *g = S->gdecls; g; g = g->next)
                    if (g->k == NK_VARDECL && !strcmp(g->s, e->s) &&
                        g->line > e->line)
                        sema_error("E0", "全局变量先用后声明");
            }
            e->ref_kind = RK_VAR; e->sty = vt; e->lval = 1;
            return vt;
        }
        if (S->cur_cls) {
            char *owner = NULL;
            CType *mt = sema_find_member_owner(S, S->cur_cls->s2
                                               ? S->cur_cls->s2 : S->cur_cls->s, e->s,
                                               &owner);
            char *sowner = NULL;
            CType *shit = sema_find_static_owner(S, S->cur_cls->s2
                                                  ? S->cur_cls->s2 : S->cur_cls->s, e->s,
                                                 &sowner);
            if (mt) {
                if (S->cur_method && (FBIT(S->cur_method->f1, F_STATIC)))
                    sema_error("E0", "静态方法引用非静态成员");
                sema_guard_access(S, owner, e->s,
                                  sema_member_acc(S, owner, e->s), "member");
                e->ref_kind = RK_MEMBER; e->owner = strdup(owner);
                e->sty = mt; e->lval = 1;
                return mt;
            }
            if (shit) {
                e->ref_kind = RK_STATIC;
                e->owner = strdup(sowner ? sowner : (S->cur_cls->s2
                                 ? S->cur_cls->s2 : S->cur_cls->s));
                e->sty = shit; e->lval = 1;
                return shit;
            }
            /* DEF-SEMA-QUALSTATIC-METHOD-01：带 "::" 的名字先按 `Cls::静态成员` 试一次，查不到再当类名
               （嵌套类 Outer::Inner）——与下面自由函数语境的次序一致。 */
            if (strstr(e->s, "::")) {
                CType *qt = sema_qualified_static(S, e);

                if (qt) return qt;
            }
            const char *ckey = sema_resolve_class(S, e->s, S->cur_ns);
            if (!ckey) sema_error("E0", "未声明标识符");
            e->ref_kind = RK_CLASS;
            e->cname = strdup(ckey);
            e->sty = ctype_class(ckey, 0);
            return e->sty;
        }
        if (strstr(e->s, "::")) {
            CType *qt = sema_qualified_static(S, e); /* Cls::static_member 限定访问 */

            if (!qt) sema_error("E0", "未声明标识符");
            return qt;
        }
        const char *ckey2 = sema_resolve_class(S, e->s, S->cur_ns);
        if (!ckey2) sema_error("E0", "未声明标识符");
        e->ref_kind = RK_CLASS;
        e->cname = strdup(ckey2);
        e->sty = ctype_class(ckey2, 0);
        e->lval = 0;
        return e->sty;
    }
    case NK_MEMBER: {
        CType *ot = sema_check_expr(S, e->a, sc, is_const);
        if (ctype_is_ref(ot)) ot = ctype_pointee(ot);
        if (type_kind(ot) == TY_PTR) {
            if (!e->f1) sema_error("E0", "指针成员访问用 ->（C++ 法）");
            ot = ctype_pointee(ot);
        }
        if (type_kind(ot) != TY_STRUCT)
            sema_error("E0", "非对象上取成员");
        { ClassInfo *oci = sema_find_class(S, ctype_name(ot));
          if (oci && oci->def_line && e->line && e->line < oci->def_line)
              sema_error("E0", "不完整类型成员访问"); }
        char *owner = NULL;
        CType *hit = sema_find_member_owner(S, ctype_name(ot), e->s, &owner);
        char *sowner = NULL;
        CType *shit = sema_find_static_owner(S, ctype_name(ot), e->s, &sowner);
        if (!hit && shit) {
            sema_guard_access(S, sowner ? sowner : ctype_name(ot), e->s,
                              sema_static_acc(S, sowner ? sowner : ctype_name(ot), e->s),
                              "static");
            e->ref_kind = RK_STATIC;
            e->owner = strdup(sowner ? sowner : ctype_name(ot));
            e->sty = shit; e->lval = 1;
            return shit;
        }
        if (!hit) sema_error("E0", "无成员");
        sema_guard_access(S, owner ? owner : ctype_name(ot), e->s,
                          sema_member_acc(S, owner ? owner : ctype_name(ot), e->s),
                          "member");
        e->owner = strdup(owner ? owner : ctype_name(ot));   /* lower 跨类 cast 用 */
        /* Python Member 不置 ref_kind（仅 Id 置）——dump 恒等口径 */
        e->sty = hit; e->lval = 1;
        return hit;
    }
    case NK_METHODCALL: {
        CType *ot = sema_check_expr(S, e->a, sc, is_const);
        if (ctype_is_ref(ot)) ot = ctype_pointee(ot);
        if (type_kind(ot) == TY_PTR) ot = ctype_pointee(ot);
        if (type_kind(ot) != TY_STRUCT)
            sema_error("E0", "非对象上调用");
        { ClassInfo *oci = sema_find_class(S, ctype_name(ot));
          if (oci && oci->def_line && e->line && e->line < oci->def_line)
              sema_error("E0", "不完整类型方法调用"); }
        char *mowner = NULL;
        Node *meth = sema_find_method_owner(S, ctype_name(ot), e->s,
                                            ast_count(e->items), &mowner);
        if (!meth) sema_error("E0", "无重载");
        sema_guard_access(S, mowner ? mowner : ctype_name(ot), e->s,
                          meth->f1 % 4, "method");
        e->sig = meth; e->sig_owner = strdup(mowner ? mowner : ctype_name(ot));
        /* 0.1.1a 接收者子对象调整（位>0 非虚） */
        if (strcmp(ctype_name(ot), e->sig_owner) &&
            !(FBIT(meth->f1, F_STATIC)) && !(FBIT(meth->f1, F_VIRTUAL))) {
            int idx = sema_base_index(S, ctype_name(ot), e->sig_owner);
            if (idx > 0) e->recv_base = idx;
        }
        if (FBIT(meth->f1, F_STATIC)) e->f2 = 1;
        if (is_const && !(FBIT(meth->f1, F_CONST)) &&
            e->a->k == NK_THIS)
            sema_error("K2", "const 方法经 this 调非 const 方法");
        if (ctype_is_const(ot) && !(FBIT(meth->f1, F_CONST)) &&
            !(FBIT(meth->f1, F_STATIC)))
            sema_error("K2", "const 对象调用非 const 方法");
        sema_fill_defaults(e, meth);                /* 0.1.6 P0：默认实参补全 */
        sema_check_args(S, e->items, meth, sc, is_const);
        sema_set_ty(e, meth->ty);
        e->lval = 0;
        return e->sty;
    }
    case NK_NEW: {
        const char *ckey = sema_resolve_class(S, e->s, S->cur_ns);
        if (!ckey) sema_error("E0", "类未定义");
        if (sema_is_abstract(S, ckey)) sema_error("E0", "抽象类不可实例化");
        e->s = strdup(ckey);
        Node *hit = NULL; int nhit = 0;
        int nargs = ast_count(e->items);
        for (Node *c = sema_find_class(S, ckey)->ctors; c; c = c->next) {
            if (sema_is_copy_ctor(c, ckey)) continue;
            int n = ast_count(c->items);
            if (n == nargs ||
                (n > nargs && sema_trailing_defaults_ok(c, nargs))) {
                hit = c; nhit++;
            }
        }
        if (nhit > 1) sema_error("E0", "new 构造歧义");
        if (!hit && nargs) {
            char msg[512];
            snprintf(msg, sizeof(msg), "%s 无 %d 参构造", ckey, nargs);
            sema_error("E0", msg);
        }
        if (hit) {
            e->sig = hit;
            sema_check_ctor_sig(S, hit, ckey);      /* 2026-12-05：删除的隐式默认 ctor */
            sema_fill_defaults(e, hit);             /* 0.1.6 P0：默认补全 */
            Node *pp = hit->items;
            for (Node *a = e->items; a; a = a->next, pp = pp ? pp->next : NULL) {
                sema_check_expr(S, a, sc, is_const);
                if (pp) {
                    sema_guard_value_class_param(S, pp->ty, pp->s);
                    sema_note_upcast(S, a, pp->ty);        /* T2-b-0 */
                    sema_guard_base_slice(S, pp->ty, a);
                }
                a->bind = BIND_VALUE;
            }
        }
        sema_set_ty(e, ctype_ptr(ctype_class(ckey, 0)));
        e->lval = 0;
        return e->sty;
    }
    case NK_FREECALL: return sema_check_freecall(S, e, sc, is_const);
    case NK_ASSIGN: {
        if (e->s) return sema_check_assign_op(S, e, sc, is_const);   /* 2026-12-05 第一档 */
        CType *lt = sema_check_expr(S, e->a, sc, is_const);
        CType *rt = sema_check_expr(S, e->b, sc, is_const);
        sema_ptr_int_guard(S, lt, rt, e->b);
        sema_const_obj_guard(S, e->a);
        /* T2-b-0b：sema_note_upcast 起也认引用目标与对象型源；赋值位维持原口径——
           只在左值是指针时注记（引用左值的赋值是经引用写对象，不是重新绑定） */
        if (type_kind(lt) == TY_PTR) sema_note_upcast(S, e->b, lt);
        if (is_const && (e->a->k == NK_MEMBER ||
                         (e->a->k == NK_ID && e->a->ref_kind == RK_MEMBER)))
            sema_error("K1", "const 方法内写成员");
        if (!e->a->lval && !ctype_is_ref(lt))
            sema_error("E0", "赋值目标非左值且非引用");
        if (type_kind(lt) == TY_STRUCT) {
            CType *rb = ctype_is_ref(rt) ? ctype_pointee(rt) : rt;
            if (type_kind(rb) != TY_STRUCT || strcmp(ctype_name(rb), ctype_name(lt)))
                sema_error("E0", "拷贝赋值类型不匹配");
            char *o = NULL;
            Node *meth = sema_find_method_owner(S, ctype_name(lt), "operator=",
                                                1, &o);
            if (meth) {
                /* 0.0.29 用户 operator=：就地构造调用节点（lower 直发） */
                Node *node = ast_new(NK_METHODCALL, e->line);
                node->a = e->a;
                node->s = strdup("operator=");
                e->b->next = NULL;
                node->items = e->b;
                node->nitems = 1;
                sema_check_args(S, node->items, meth, sc, is_const);
                node->sig = meth;
                node->sig_owner = strdup(o);
                sema_set_ty(node, meth->ty);
                node->lval = 0;
                e->call = node;
                sema_set_ty(e, node->sty);
                e->lval = 0;
                return e->sty;
            }
            /* 无用户 operator= → 隐式成员级浅复制（C 结构体赋值直通） */
        }
        sema_set_ty(e, lt);
        e->lval = 0;
        return e->sty;
    }
    case NK_BIN: {
        CType *lt = sema_check_expr(S, e->a, sc, is_const);
        CType *rt = sema_check_expr(S, e->b, sc, is_const);
        if (type_kind(lt) == TY_PTR && type_kind(rt) == TY_PTR)
            sema_note_ptr_pair(S, e->a, lt, e->b, rt);     /* T2-b-0 */
        int lcls = type_kind(lt) == TY_STRUCT;
        int rcls = type_kind(rt) == TY_STRUCT;
        if (lcls || rcls) {
            if (strcmp(e->s, "+") && strcmp(e->s, "==") &&
                strcmp(e->s, "-") && strcmp(e->s, "<") &&
                strcmp(e->s, ">") && strcmp(e->s, "!="))
                sema_error("E0", "操作符对象子集外（限算术）");
            if (!lcls || !rcls)
                sema_error("E0", "运算对象类型不匹配（对象与基本型混算）");
            return sema_resolve_binop(S, e, sc, is_const);
        }
        sema_set_ty(e, ctype_int(0));
        return e->sty;
    }
    case NK_NAMEDCAST: return sema_check_namedcast(S, e, sc, is_const);
    case NK_COND:   return sema_check_cond(S, e, sc, is_const);      /* 2026-12-05 第一档 */
    case NK_INCDEC: return sema_check_incdec(S, e, sc, is_const);
    case NK_UN: {
        CType *ut = sema_check_expr(S, e->a, sc, is_const);
        if (!strcmp(e->s, "&")) {
            if (!e->a->lval) sema_error("E0", "& 操作数须为左值");
            if (ctype_is_ref(ut)) ut = ctype_pointee(ut);   /* &引用=被引对象地址（2026-12-05） */
            e->sty = ctype_ptr(ut); e->lval = 0;
            return e->sty;
        }
        if (!strcmp(e->s, "*")) {
            if (e->a->k == NK_THIS) {
                e->sty = ut; e->lval = 1;          /* *this=本对象左值（2026-12-05） */
                return e->sty;
            }
            if (type_kind(ut) != TY_PTR) sema_error("E0", "* 操作数须为指针");
            e->sty = ctype_pointee(ut); e->lval = 1;
            return e->sty;
        }
        e->sty = ctype_int(0);
        return e->sty;
    }
    default:
        sema_error("E0", "未知表达式");
    }
}
