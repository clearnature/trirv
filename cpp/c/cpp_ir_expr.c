/* cpp_ir_expr.c —— X1 生产者：表达式与调用（M4 领地，RFC-M4-02）。
 *
 * 逐条镜像 cpp_lower_expr.c 的 l_expr 与 cpp_lower_call.c 的 l_call / l_args / l_recv_expr
 * 的决策与求值序，产出 C 前端解析降级 C 之后会得到的同一棵 HIR。左值/右值形态见 cpp_ir.h：
 *   标量局部/形参            LOCAL（值就是它本身；&x = FRAME(槽)，不建 LOCAL——节点惰性创建，
 *                             取值那一刻才建；C 前端对 &x 只出 FRAME）
 *   this_->m / p->m / obj.m  MEMBER(基, 偏移)（值 = LOAD）；&member 就是 MEMBER 本身
 *   全局                     SYM（值 = LOAD）；&global 就是 SYM 本身
 *   *p（含引用变量的值语境） 值 = LOAD(指针值节点)；写 = STORE sub=1
 * 每个出现处各建各的节点（C 前端不做公共子表达式合并）；赋值先降左后降右；调用的被调
 * 符号节点在前、实参自左向右。 */
#include "cpp_ir.h"
#include <string.h>

IrVal ir_expr(IrFn *f, Node *e, int want_ref);
IrVal ir_call(IrFn *f, Node *e, int want_ref);

static IrVal ir_make(int id, int lv, CType *ty) {
    IrVal v;
    v.id = id;
    v.lv = lv;
    v.slot = -1;
    v.ty = ty;
    return v;
}

static int ir_ptr_like(CType *ty) {
    return ty && (ctype_is_ref(ty) || type_kind(ty) == TY_PTR);
}

/* 取这个出现处的节点号：惰性的 LOCAL 到此刻才建节点（IrVal 记下，一个出现处只建一次）。 */
int ir_use(IrFn *f, IrVal *v) {
    if (v->lv == IRV_LOCAL && v->id < 0) {
        v->id = ir_node(f, "LOCAL", "-", ir_type_tok(v->ty), v->slot, 0, -1, -1, -1);
    }
    return v->id;
}

int ir_addr(IrFn *f, IrVal *v) {
    if (v->lv == IRV_LOCAL) {
        return ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(v->ty)),
            v->slot, 0, -1, -1, -1);
    }
    if (v->lv == IRV_ADDR || v->lv == IRV_DEREF) {
        return v->id;
    }
    ir_fail("对右值取地址");
    return -1;
}

int ir_value(IrFn *f, IrVal *v) {
    if (v->lv == IRV_ADDR || v->lv == IRV_DEREF) {
        return ir_node(f, "LOAD", "-", ir_type_tok(v->ty), -1, 0, v->id, -1, -1);
    }
    return ir_use(f, v);
}

/* 成员访问的基址：对象局部取地址形态；指针值节点（引用变量本体、指针成员的值、调用结果）取本体 */
static int ir_base(IrFn *f, IrVal *v) {
    if (v->lv == IRV_LOCAL && !ir_ptr_like(v->ty)) {
        return ir_addr(f, v);
    }
    if (v->lv == IRV_DEREF) {
        return v->id;
    }
    return ir_value(f, v);
}

static IrVal ir_local(IrFn *f, int slot) {
    IrVal v = ir_make(-1, IRV_LOCAL, f->slots[slot].ty);
    v.slot = slot;
    return v;
}

static IrVal ir_global(IrFn *f, const char *name, CType *ty) {
    if (!ty) {
        ir_bug("全局缺类型注记");
    }
    return ir_make(ir_sym(f, name, lo_printf("ptr(%s)", ir_type_tok(ty))), IRV_ADDR, ty);
}

static IrVal ir_this_val(IrFn *f) {
    int slot = ir_find_slot(f, "this_");
    if (slot < 0) {
        ir_bug("this_ 无槽");
    }
    return ir_local(f, slot);
}

static int ir_this(IrFn *f) {
    IrVal v = ir_this_val(f);
    return ir_value(f, &v);
}

int ir_this_member(IrFn *f, const char *owner, const char *mem) {
    CType *mty = ir_member_type(owner, mem);
    if (!mty) {
        ir_bug("成员不在类里");
    }
    return ir_node(f, "MEMBER", "-", lo_printf("ptr(%s)", ir_type_tok(mty)),
        ir_member_offset(owner, mem), 0, ir_this(f), -1, -1);
}

static IrVal ir_member(IrFn *f, int base, const char *owner, const char *name, CType *mty) {
    if (!mty) {
        ir_bug("成员访问缺类型注记");
    }
    return ir_make(ir_node(f, "MEMBER", "-", lo_printf("ptr(%s)", ir_type_tok(mty)),
                       ir_member_offset(owner, name), 0, base, -1, -1),
        IRV_ADDR, mty);
}

/* l_this_member 的同族约束：本批只收本类成员（继承路径是 T0 之外） */
static void ir_check_owner(LowerCtx *c, const char *owner) {
    if (!owner || !c->cls || strcmp(owner, c->cls)) {
        ir_fail("跨类成员访问");
    }
}

static int ir_store(IrFn *f, IrVal *lhs, int rhs) {
    if (lhs->lv == IRV_RVAL) {
        ir_fail("赋值目标不是左值");
    }
    return ir_node(f, "STORE", lhs->lv == IRV_DEREF ? "1" : "-", "-", -1, 0,
        ir_use(f, lhs), rhs, -1);
}

static const char *ir_bin_op(const char *s, const char **kind) {
    *kind = "BIN";
    if (!strcmp(s, "+")) {
        return "ADD";
    }
    if (!strcmp(s, "-")) {
        return "SUB";
    }
    if (!strcmp(s, "*")) {
        return "MUL";
    }
    if (!strcmp(s, "/")) {
        return "DIV";
    }
    if (!strcmp(s, "%")) {
        return "REM";
    }
    *kind = "ICMP";
    if (!strcmp(s, "==")) {
        return "EQ";
    }
    if (!strcmp(s, "!=")) {
        return "NE";
    }
    if (!strcmp(s, "<")) {
        return "LT";
    }
    if (!strcmp(s, "<=")) {
        return "LE";
    }
    if (!strcmp(s, ">")) {
        return "GT";
    }
    if (!strcmp(s, ">=")) {
        return "GE";
    }
    *kind = NULL;
    return NULL;
}

IrVal ir_expr(IrFn *f, Node *e, int want_ref) {
    LowerCtx *c = &f->lc;
    CType *ity = ctype_int(0);
    IrVal v, o;
    const char *kind, *op = NULL;
    int a, b;

    if (!e) {
        ir_bug("空表达式");
    }
    if (IR_FAILED) {
        return ir_make(-1, IRV_RVAL, ity);
    }
    switch (e->k) {
    case NK_NUM:
        if (e->f1 == 1 || e->f1 == 2) {
            ir_fail("bool / char 字面量");
            return ir_make(-1, IRV_RVAL, ity);
        }
        return ir_make(ir_node(f, "CONST", "-", "int", -1, e->num, -1, -1, -1), IRV_RVAL, ity);
    case NK_ID: {
        const char *st = l_store_find(c, e->s);
        /* 只认非根作用域里的声明：根作用域登的是全局，查到它不代表有帧槽（全局走 SYM） */
        CType *dty = c->sc ? sema_sc_find_local(c->sc, e->s) : NULL;
        int slot = -1;

        if (e->ref_kind == RK_STATIC) {
            return ir_global(f, lo_printf("%s_%s", l_flat(e->owner), e->s), e->sty);
        }
        if (e->ref_kind == RK_MEMBER) {
            ir_check_owner(c, e->owner);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ity);
            }
            return ir_member(f, ir_this(f), e->owner, e->s, e->sty);
        }
        if (st) {
            slot = ir_find_slot(f, st);
        } else if (dty) {
            slot = ir_find_slot(f, e->s);
        }
        if (slot < 0) {
            if (st || dty) {
                /* 登记在函数作用域里、却没有对应槽的存储：物化的临时量、块级对象存储一类的降级声明，
                 * 本批没有为它们建槽（有 hoists 的语句在入口已拒） */
                ir_fail("没有帧槽的局部存储（临时量或块级对象）");
                return ir_make(-1, IRV_RVAL, ity);
            }
            return ir_global(f, e->s, e->sty);
        }
        v = ir_local(f, slot);
        if (!dty || !ctype_is_ref(dty)) {
            return v;
        }
        if (want_ref) {
            return v; /* 引用语境：指针本体 */
        }
        return ir_make(ir_use(f, &v), IRV_DEREF, ctype_pointee(dty)); /* 值语境：(*r) */
    }
    case NK_THIS:
        return ir_this_val(f);
    case NK_MEMBER: {
        Node *o = e->a;
        int base, path[16];

        if (e->ref_kind == RK_STATIC) {
            return ir_global(f, lo_printf("%s_%s", l_flat(e->owner), e->s), e->sty);
        }
        if (l_member_base_path(GS, e, path, 16) > 0) {
            ir_fail("继承成员路径");
            return ir_make(-1, IRV_RVAL, ity);
        }
        if (!o) {
            ir_bug("成员访问缺对象");
        }
        if (o->k == NK_THIS) {
            base = ir_this(f);
        } else if (o->k == NK_ID && o->ref_kind == RK_MEMBER) {
            ir_check_owner(c, o->owner);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ity);
            }
            if (o->sty && type_kind(o->sty) == TY_PTR) {
                base = ir_member(f, ir_this(f), o->owner, o->s, o->sty).id;
            } else {
                base = ir_this(f);
            }
        } else {
            IrVal ov = ir_expr(f, o, o->sty && ir_ptr_like(o->sty));
            base = ir_base(f, &ov);
        }
        return ir_member(f, base, e->owner, e->s, e->sty);
    }
    case NK_FREECALL:
    case NK_METHODCALL:
        return ir_call(f, e, want_ref);
    case NK_ASSIGN:
        if (e->call) {
            return ir_expr(f, e->call, want_ref);
        }
        if (e->s) {
            ir_fail("复合赋值");
            return ir_make(-1, IRV_RVAL, ity);
        }
        o = ir_expr(f, e->a, 0); /* 先降左后降右（左值节点先于右边的节点建立） */
        ir_use(f, &o);
        v = ir_expr(f, e->b, 0);
        b = ir_value(f, &v);
        return ir_make(ir_store(f, &o, b), IRV_RVAL, o.ty);
    case NK_BIN:
        if (e->call) {
            return ir_expr(f, e->call, want_ref);
        }
        if (!e->s) {
            ir_bug("二元运算缺算符");
        }
        op = ir_bin_op(e->s, &kind);
        if (!kind) {
            ir_fail("该二元运算符");
            return ir_make(-1, IRV_RVAL, ity);
        }
        v = ir_expr(f, e->a, 0);
        a = ir_value(f, &v);
        v = ir_expr(f, e->b, 0);
        b = ir_value(f, &v);
        return ir_make(ir_node(f, kind, op, "int", -1, 0, a, b, -1), IRV_RVAL, ity);
    case NK_UN:
        if (!e->s) {
            ir_bug("一元运算缺算符");
        }
        if (!strcmp(e->s, "&")) {
            if (e->up_base) {
                ir_fail("上转型取址");
                return ir_make(-1, IRV_RVAL, ity);
            }
            o = ir_expr(f, e->a, 0);
            return ir_make(ir_addr(f, &o), IRV_RVAL, ctype_ptr(o.ty));
        }
        if (!strcmp(e->s, "*")) {
            v = ir_expr(f, e->a, 0);
            return ir_make(ir_value(f, &v), IRV_DEREF, e->sty);
        }
        if (!strcmp(e->s, "-")) {
            op = "NEG";
        } else if (!strcmp(e->s, "!")) {
            op = "LNOT";
        } else if (!strcmp(e->s, "~")) {
            op = "NOT";
        } else {
            ir_fail("该一元运算符");
            return ir_make(-1, IRV_RVAL, ity);
        }
        v = ir_expr(f, e->a, 0);
        a = ir_value(f, &v);
        return ir_make(ir_node(f, "UN", op, "int", -1, 0, a, -1, -1), IRV_RVAL, ity);
    default:
        ir_fail("该表达式种类");
    }
    return ir_make(-1, IRV_RVAL, ity);
}

/* l_recv_expr：成员调用的接收者实参 */
static int ir_recv(IrFn *f, Node *o) {
    LowerCtx *c = &f->lc;
    IrVal v;

    if (!o || o->k == NK_THIS) {
        return ir_this(f);
    }
    if (o->k == NK_ID) {
        if (o->ref_kind == RK_MEMBER) {
            ir_check_owner(c, o->owner);
            if (o->sty && type_kind(o->sty) == TY_PTR) {
                return ir_member(f, ir_this(f), o->owner, o->s, o->sty).id;
            }
            return ir_this(f);
        }
        v = ir_expr(f, o, 0);
        return ir_base(f, &v);
    }
    if (o->k == NK_METHODCALL) {
        return ir_expr(f, o, o->sty && ctype_is_ref(o->sty)).id;
    }
    if (o->k == NK_MEMBER && o->sty && ir_ptr_like(o->sty)) {
        return ir_expr(f, o, ctype_is_ref(o->sty)).id;
    }
    v = ir_expr(f, o, 0);
    return ir_addr(f, &v);
}

/* l_args：按 sema 的绑定方式——取地址 / 传引用本体 / 传值 */
static int ir_args(IrFn *f, Node *args, int *out, int n0) {
    IrVal v;

    for (Node *a = args; a; a = a->next) {
        if (n0 >= IR_MAXARGS) {
            ir_fail("实参数超限");
            return n0;
        }
        if (a->bind == BIND_ADDR) {
            v = ir_expr(f, a, 0);
            out[n0++] = ir_addr(f, &v);
        } else if (a->bind == BIND_REF) {
            v = ir_expr(f, a, 1);
            out[n0++] = ir_use(f, &v);
        } else {
            v = ir_expr(f, a, 0);
            out[n0++] = ir_value(f, &v);
        }
    }
    return n0;
}

IrVal ir_call(IrFn *f, Node *e, int want_ref) {
    LowerCtx *c = &f->lc;
    Node *meth = e->sig;
    int is_mc = (e->k == NK_METHODCALL);
    int args[IR_MAXARGS];
    int nargs = 0, callee;
    const char *saved;
    CType *rt;

    if (!meth) {
        ir_bug("调用缺 sig 注记");
    }
    if (IR_FAILED) {
        return ir_make(-1, IRV_RVAL, ctype_void());
    }
    if (is_mc && FBIT(meth->f1, F_VIRTUAL)) {
        ir_fail("虚调用");
        return ir_make(-1, IRV_RVAL, ctype_void());
    }
    callee = ir_sym(f, meth->mname ? meth->mname : meth->s, "ptr(void)");
    if (is_mc && !FBIT(meth->f1, F_STATIC)) { /* 普通成员：接收者实参在前 */
        if (e->recv_base) {
            ir_fail("多基接收者");
            return ir_make(-1, IRV_RVAL, ctype_void());
        }
        saved = c->recv_owner;
        c->recv_owner = e->sig_owner;
        args[nargs++] = ir_recv(f, e->a);
        nargs = ir_args(f, e->items, args, nargs);
        c->recv_owner = saved;
    } else {
        nargs = ir_args(f, e->items, args, 0);
    }
    rt = e->sty ? e->sty : ctype_void();
    if (type_kind(rt) == TY_STRUCT) {
        ir_fail("按值返回类类型的调用");
        return ir_make(-1, IRV_RVAL, ctype_void());
    }
    callee = ir_call_node(f, ir_type_tok(rt), callee, args, nargs);
    if (ctype_is_ref(rt) && !want_ref) {
        return ir_make(callee, IRV_DEREF, ctype_pointee(rt)); /* deref_wrap：*(调用) */
    }
    return ir_make(callee, IRV_RVAL, rt);
}
