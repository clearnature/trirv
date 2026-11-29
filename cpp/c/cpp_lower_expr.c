/* cpp_lower_expr.c —— 0.1.6 P2：表达式降级（对齐 cpp_lower.py expr
 * 826-909 的子集：Num/StrLit/Id/This/Member/Bin/Un/Assign/NamedCast 静态；
 * 虚分派=P5、dynamic_cast/typeid=P6、New=物化断言）。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

char *l_expr(Node *e, LowerCtx *c, int want_ref) {
    if (!e) return lo_strdup("");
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
        CType *ty = c && c->sc ? sema_sc_find(c->sc, e->s) : NULL;
        if (ty && ty->kind == TY_REF)
            return want_ref ? lo_strdup(e->s) : lo_printf("(*%s)", e->s);
        return lo_strdup(e->s);
    }
    case NK_THIS:
        return l_this_recv(NULL, c);
    case NK_MEMBER: {
        char *form = l_member_obj(e->a, c);
        const char *owner = e->owner;
        if (!strcmp(form, "this_") && owner && c->cls && strcmp(owner, c->cls)) {
            /* this->跨类成员 cast 一致（Python 用 raw owner——逐字对齐） */
            form = lo_printf("(%sstruct %s *)this_",
                             c->is_const ? "const " : "", owner);
        }
        if (e->ref_kind == RK_STATIC)
            return lo_printf("%s_%s", l_flat(e->owner), e->s);
        int ptr = l_form_is_ptr(form, e->a, c);
        return lo_printf("%s%s%s", form, ptr ? "->" : ".", e->s);
    }
    case NK_NAMEDCAST:
        if (e->dc_kind) l_bug("dynamic_cast（P6）");
        return lo_printf("(%s)(%s)", l_type_c(e->ty),
                         l_expr(e->a, c, 0));
    case NK_NEW:
        l_bug("裸 New 未经物化改写（sema/_mat 通道缺失）");
        break;
    case NK_FREECALL:
        if (e->ti_kind) l_bug("typeid（P6）");
        return l_call(e, c, want_ref);
    case NK_METHODCALL:
        return l_call(e, c, want_ref);
    case NK_ASSIGN:
        if (e->call) return l_expr(e->call, c, want_ref);
        return lo_printf("%s = %s", l_expr(e->a, c, 0),
                         l_expr(e->b, c, 0));
    case NK_BIN:
        if (e->call) return l_expr(e->call, c, want_ref);
        return lo_printf("(%s %s %s)", l_expr(e->a, c, 0), e->s,
                         l_expr(e->b, c, 0));
    case NK_UN:
        if (!strcmp(e->s, "&")) {
            if (e->up_base) l_bug("上转型 __base 偏移（P9）");
            return lo_printf("&(%s)", l_expr(e->a, c, 0));
        }
        if (!strcmp(e->s, "*"))
            return lo_printf("*(%s)", l_expr(e->a, c, 0));
        return lo_printf("(%s%s)", e->s, l_expr(e->a, c, 0));
    default:
        l_bug("未知表达式节点");
    }
    return NULL;
}
