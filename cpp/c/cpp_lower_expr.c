/* cpp_lower_expr.c —— 0.1.6 P2：表达式降级（对齐 cpp_lower.py expr
 * 826-909 的子集：Num/StrLit/Id/This/Member/Bin/Un/Assign/NamedCast 静态；
 * 虚分派=P5、dynamic_cast/typeid=P6、New=物化断言）。 */
#include "cpp_lower_legacy.h"
#include <stdlib.h>
#include <string.h>

/* 派生→基转换（T2-b-0，DEF-MB-UPCAST-PTR-01 / DEF-MB-INDIRECT-UPCAST-01）：
 * sema 在转换点（初始化 / 赋值 / 实参 / return / 具名强转 / 指针比较 / ctor 实参）
 * 给源节点记了基路径（up_n>0，必含非零跳）——求值源后取基子对象地址。
 * &obj 是对象形（.，沿 operand 走）；类指针 / 类引用是指针形（->）。
 * T2-b-0b：对象左值源（对象名 / *p / 成员）沿自身走对象形；this 的静态类型虽是
 * 对象类型，降级里是指针 this_，仍走指针形。
 * 全零路径（位 0 链）不注记：零调整文本逐字节不变。 */
char *l_upcast_expr(Node *e, LowerCtx *c) {
    if (e->k == NK_UN && e->s && !strcmp(e->s, "&"))
        return l_obj_addr(l_expr_core(e->a, c, 0), e->up_path, e->up_n);
    int obj = e->k != NK_THIS && e->sty && type_kind(e->sty) == TY_STRUCT;

    if (!obj)
        return l_sub_addr(l_expr_core(e, c, 1), e->up_path, e->up_n);
    /* 对象左值（T2-b-0b）：*p 与 &(*p).__base 同 &p->__base——沿操作数走指针形；
     * 其余取址见 l_obj_addr（`&(x.__base)` / `(&(&x.__base)->__base1)` / `(&x.m)->__base`）。 */
    if (e->k == NK_UN && e->s && !strcmp(e->s, "*"))
        return l_sub_addr(l_expr_core(e->a, c, 1), e->up_path, e->up_n);
    return l_obj_addr(l_expr_core(e, c, 0), e->up_path, e->up_n);
}

/* 取地址语境（引用形参实参 / 引用声明 / 引用返回）的表达式：带基路径注记的节点经
 * l_expr 已是基子对象地址形 `&(x.__base…)`，不再包 &（T2-b-0b）。 */
char *l_addr_expr(Node *e, LowerCtx *c) {
    if (e && e->up_n > 0) return l_expr(e, c, 0);
    return lo_printf("&(%s)", l_expr(e, c, 0));
}

char *l_expr(Node *e, LowerCtx *c, int want_ref) {
    if (e && e->up_n > 0) return l_upcast_expr(e, c);
    return l_expr_core(e, c, want_ref);
}

char *l_expr_core(Node *e, LowerCtx *c, int want_ref) {
    if (!e) return lo_strdup("");
    EhSub *sub = l_eh_sub_find(c, e);       /* 两段式：调用已求入临时量 */
    if (sub)
        return (want_ref || !sub->is_ref) ? lo_strdup(sub->name)
                                         : lo_printf("(*%s)", sub->name);
    switch (e->k) {
    case NK_NUM:
        return lo_printf("%ld", e->num);
    case NK_STRLIT:
        return lo_strdup(e->s);
    case NK_ID: {
        if (e->ref_kind == RK_STATIC)
            return lo_printf("%s_%s", l_flat(e->owner), e->s);
        if (e->ref_kind == RK_MEMBER)
            return l_this_member(e->s, e->owner, c);
        const char *st = l_store_find(c, e->s);
        if (st) {
            CType *ty = c && c->sc ? sema_sc_find(c->sc, e->s) : NULL;
            if (ty && ctype_is_ref(ty))
                return want_ref ? lo_strdup(st) : lo_printf("(*%s)", st);
            return lo_strdup(st);
        }
        CType *ty = c && c->sc ? sema_sc_find(c->sc, e->s) : NULL;
        if (ty && ctype_is_ref(ty))
            return want_ref ? lo_strdup(e->s) : lo_printf("(*%s)", e->s);
        return lo_strdup(e->s);
    }
    case NK_THIS:
        return l_this_recv(NULL, c);
    case NK_MEMBER: {
        char *form = l_member_obj(e->a, c);
        const char *owner = e->owner;
        int ptr = l_form_is_ptr(form, e->a, c);
        /* 继承成员：对象 → 声明类子对象的槽位路径（2026-12-05） */
        int path[16];
        int np = l_member_base_path(GS, e, path, 16);
        if (np > 0) {
            const char *ocls = NULL;
            if (e->a && e->a->sty) {
                CType *ot = e->a->sty;
                if (ctype_is_ref(ot) || type_kind(ot) == TY_PTR) ot = ctype_pointee(ot);
                if (ot && type_kind(ot) == TY_STRUCT) ocls = ctype_name(ot);
            }
            int shifted = ocls ? l_path_shifted_from(GS, ocls, path, np) : l_path_shifted(path, np);
            if (!strcmp(form, "this_") && !shifted && owner && c->cls) {
                /* this->跨类成员 cast 一致（Python 用 raw owner——逐字对齐）。
                 * DEF-LOWER-THISARROW-01（T2-b-0b）：cast 须整体括起——此前发 `(struct A *)this_`，
                 * 拼上 `->m` 成了 `(struct A *)this_->m`（C 里按 `cast(this_->m)` 解析，派生类没有该
                 * 成员，trirv_cc 报 unknown member；宿主编译器同）。隐式成员那条路径一直是双括号。 */
                form = lo_printf("((%sstruct %s *)this_)",
                                 c->is_const ? "const " : "", owner);
            } else if (ptr) {
                /* 指针接收者：先走到子对象再取址单箭头（trirv_cc 不支持 ->x.y
                 * 混合链作成员基表达式——(&m)->f 单箭头形态）；T2-b-0b：多跳逐层
                 * `(&(&p->__base)->__base1)`（C 前端 HIR 路径同样只认单箭头） */
                form = lo_strdup(l_sub_ptr(form, path, np));
            } else {
                for (int i = 0; i < np; i++)
                    form = lo_printf("%s.%s", form, l_base_hop(path[i]));
            }
        }
        if (e->ref_kind == RK_STATIC)
            return lo_printf("%s_%s", l_flat(e->owner), e->s);
        return lo_printf("%s%s%s", form, ptr ? "->" : ".", e->s);
    }
    case NK_NAMEDCAST:
        if (e->dc_kind) {
            /* 0.0.33 dynamic_cast（Python 852-873） */
            if (!e->ty || !ctype_pointee(e->ty)) l_bug("dynamic_cast 目标类型");
            char *src = l_expr(e->a, c, 0);
            char *cf = l_flat(ctype_name(ctype_pointee(e->ty)));
            if (e->dc_kind == 1)
                return lo_printf("(%s)(%s)", l_type_c(e->ty), src);
            const char *src_cls = (e->a->sty && ctype_pointee(e->a->sty))
                ? ctype_name(ctype_pointee(e->a->sty)) : NULL;
            const char *root = src_cls ? l_root_of(GS, src_cls) : NULL;
            char *ti = lo_strdup(""), *tik = lo_strdup("");
            for (int i = 0; i < GS->nclasses; i++) {
                const char *k = GS->classes[i]->key;
                if (!strcmp(k, ctype_name(ctype_pointee(e->ty))) ||
                    l_is_ancestor(GS, ctype_name(ctype_pointee(e->ty)), k)) {
                    ti = ti[0] ? lo_printf("%s;%s_ti", ti, l_flat(k))
                               : lo_printf("%s_ti", l_flat(k));
                    tik = tik[0] ? lo_printf("%s;%s", tik, k) : lo_strdup(k);
                }
            }
            char *hname = lo_printf("__dc_%d", l_dc_next_seq());
            /* 逐个注册（分隔符拆分）；ti 类键与源 / 目标类键一并登记（T2-b-0：
             * 位 i>0 基指针下行要经 __owner 回完整对象） */
            char *tmp = lo_strdup(ti), *tmpk = lo_strdup(tik);
            char *save = NULL, *savek = NULL;
            const char *ti_cls = ctype_name(ctype_pointee(e->ty));
            for (char *t = strtok_r(tmp, ";", &save),
                  *tk = strtok_r(tmpk, ";", &savek);
                 t && tk;
                 t = strtok_r(NULL, ";", &save), tk = strtok_r(NULL, ";", &savek))
                l_dc_add(hname, t, tk, src_cls, ti_cls);
            char *dyn = lo_printf("((struct %s *)%s)->__vtbl->__ti",
                                  root ? l_flat(root) : "Object", src);
            return lo_printf("((struct %s *)%s(%s, %s))", cf, hname, src, dyn);
        }
        return lo_printf("(%s)(%s)", l_type_c(e->ty),
                         l_expr(e->a, c, 0));
    case NK_NEW:
        l_bug("裸 New 未经物化改写（sema/_mat 通道缺失）");
        break;
    case NK_FREECALL:
        if (e->s && !strcmp(e->s, "typeid")) {
            if (!e->ti_class) l_bug("typeid 缺类注记");
            if (!e->ti_kind)
                return lo_printf("%s_ti", l_flat(e->ti_class));
            char *recv = l_recv_expr(e->items, c);
            const char *root = l_root_of(GS, e->ti_class);
            return lo_printf("((struct %s *)%s)->__vtbl->__ti",
                             root ? l_flat(root) : "Object", recv);
        }
        return l_call(e, c, want_ref);
    case NK_METHODCALL:
        return l_call(e, c, want_ref);
    case NK_ASSIGN:
        if (e->call) return l_expr(e->call, c, want_ref);
        /* 2026-12-05：表达式位加括号（C 法：`f() + k += 1` 左操作数非一元表达式）；
         * 语句位由 NK_EXPRSTMT 去掉。先降左后降右：与 Python 求值序一致（临时量
         * 编号有副作用，不能把两次 l_expr 放进同一次 lo_printf 实参）。 */
        char *la = l_expr(e->a, c, 0);
        char *lb = l_expr(e->b, c, 0);
        if (e->s)                       /* 复合赋值：C 语义左值单次求值 */
            return lo_printf("(%s %s= %s)", la, e->s, lb);
        return lo_printf("(%s = %s)", la, lb);
    case NK_COND:                       /* 2026-12-05：三目透传 */
        return lo_printf("(%s ? %s : %s)", l_expr(e->a, c, 0),
                         l_expr(e->b, c, 0), l_expr(e->c, c, 0));
    case NK_INCDEC:                     /* 2026-12-05：++/-- 透传（f1=后缀） */
        return e->f1 ? lo_printf("(%s%s)", l_expr(e->a, c, 0), e->s)
                     : lo_printf("(%s%s)", e->s, l_expr(e->a, c, 0));
    case NK_BIN:
        if (e->call) return l_expr(e->call, c, want_ref);
        return lo_printf("(%s %s %s)", l_expr(e->a, c, 0), e->s,
                         l_expr(e->b, c, 0));
    case NK_UN:
        if (!strcmp(e->s, "&"))
            return lo_printf("&(%s)", l_expr(e->a, c, 0));   /* 上转见 l_upcast_expr */
        if (!strcmp(e->s, "*"))
            return lo_printf("*(%s)", l_expr(e->a, c, 0));
        return lo_printf("(%s%s)", e->s, l_expr(e->a, c, 0));
    default:
        l_bug("未知表达式节点");
    }
    return NULL;
}
