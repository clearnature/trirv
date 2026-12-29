/* cpp_ir_gate.c —— X1 生产者的准入门禁（M4 领地，RFC-M4-02）。
 *
 * 直出成立的条件是「C 前端解析降级 C 之后，这个函数走 HIR 路径」：那条路径与 --hir 装载共用同一个
 * 发射器，两轨逐字节相同才有结构保证。C 前端对不合准入选件的函数落回旧树代码生成——按函数回退、
 * 没有诊断——那里的产物与 HIR 发射只是碰巧相同或不同。所以生产者按同一组判据预测 C 前端的裁决：
 * 预测为「会回退」的形状一律 ir_fail、不写产物。
 *
 * 判据按降级后的 C 形态表述（左值是局部 / 全局 / 成员 / 解引用，字面量是否非负……），镜像对象是
 * cc/cc.c 的一族准入选件：
 *   ir_gate_expr       hir_expr_tree      值语境的表达式树
 *   ir_gate_call       hir_call_fast_ok   调用：直接命名、实参 ≤ 64、字标量签名
 *   ir_gate_assign     hir_assign_stmt_ok + hir_self_update_ok
 *                      赋值语句。复合赋值在 C 里展开成右值 BIN 且左因子与左值是同一节点，
 *                      局部变量上因此走 self-update 判据（收 x ± leaf-ok 字面量与 x ± 不提到 x 的表达式）
 *   ir_gate_incdec     hir_incdec_stmt_ok 语句位置的 ++ / --
 *   ir_gate_decl       hir_decl_stmt_ok   声明语句
 *   if / while / for / switch 的条件与 return 走 hir_tree_ok 里的同一条表达式判据
 * 本文件只做判定、不建节点。比 C 前端更严的地方写在各条拒收理由里。
 * 验收：tests/cpp_ir_dual.py 对每个被接受的程序用 TRV_HIR_EXPR_STATS 复核降级 C 的函数全都走了
 * HIR 路径（HIRFN <名> 1）；门禁拒绝的形状复核 C 前端确实回退（HIRFN <名> 0）。 */
#include "cpp_ir.h"
#include <string.h>

static const char *G_WHY; /* 最近一次拒收的理由（诊断用） */

static int g_no(const char *why) {
    G_WHY = why;
    return 0;
}

const char *ir_gate_why(void) {
    return G_WHY ? G_WHY : "形状不在准入选件内";
}

void ir_gate_fail(void) {
    ir_fail(lo_printf("C 前端对降级 C 回退旧路径——%s", ir_gate_why()));
}

#define G_REQ(ok, why)        \
    do {                      \
        if (!(ok))            \
            return g_no(why); \
    } while (0)

/* 降级 C 里一个名字 / 左值的形态 */
enum { LVK_BAD = 0,
    LVK_LOCAL, /* 局部变量或形参 */
    LVK_GLOBAL, /* 全局变量（含静态数据成员 Cls_m） */
    LVK_DEREF, /* (*r) / (*p)：引用变量的值语境、显式解引用 */
    LVK_MEM_ARROW, /* this_->m、p->m */
    LVK_MEM_DOT }; /* obj.m（基址是局部对象） */

static int g_kind(CType *ty) {
    return ty ? type_kind(ty) : TY_VOID;
}

/* hir_scalar_word 在本面类型上的取值：int、指针、char、bool */
static int g_scalar(CType *ty) {
    int k = g_kind(ty);
    return k == TY_INT || k == TY_PTR || k == TY_CHAR || k == TY_BOOL;
}

/* hir_int_target 在本面类型上的取值 */
static int g_int_target(CType *ty) {
    int k = g_kind(ty);
    return k == TY_INT || k == TY_CHAR || k == TY_BOOL;
}

static int g_aggregate(CType *ty) {
    int k = g_kind(ty);
    return k == TY_STRUCT || k == TY_UNION;
}

/* 提升前的秩（bool / char / int） */
static int g_rank(CType *ty) {
    int k = g_kind(ty);
    return k == TY_BOOL ? 0 : k == TY_CHAR ? 1
                                           : 3;
}

/* mul_chain_cost 的同一算式：乘法强度削减展开后的加法链条数 */
static int g_mul_cost(long long c) {
    long long ac = c < 0 ? -c : c, k = 1;
    int n = 1;

    if (ac > 4096) {
        return 13;
    }
    while (k * 2 <= ac) {
        n++;
        k *= 2;
    }
    if (ac - k > 12) {
        return 13;
    }
    return n + (int)(ac - k);
}

static int g_is_num(Node *e) {
    return e && e->k == NK_NUM && !e->call;
}

static int g_cmp_op(const char *op) {
    return !strcmp(op, "<") || !strcmp(op, "<=") || !strcmp(op, ">") || !strcmp(op, ">=") || !strcmp(op, "==") || !strcmp(op, "!=");
}

/* hir_expr_tree 放行的二元算符：算术五种、比较六种、逻辑两种 */
static int g_bin_op_ok(const char *op) {
    return !strcmp(op, "+") || !strcmp(op, "-") || !strcmp(op, "*") || !strcmp(op, "/") || !strcmp(op, "%") || g_cmp_op(op) || !strcmp(op, "&&") || !strcmp(op, "||");
}

/* NK_ID 的名字本体在降级 C 里的形态（l_member_obj / l_recv_expr 取的存储名）：*pty = 槽 / 对象的
 * 类型（引用变量 = 指针槽），*pstore = 降级文本里的存储名。 */
static int g_name(IrFn *f, Node *e, CType **pty, const char **pstore) {
    LowerCtx *c = &f->lc;
    CType *dty = c->sc ? sema_sc_find_local(c->sc, e->s) : NULL;
    const char *st = l_store_find(c, e->s);
    int slot = -1;

    *pty = NULL;
    *pstore = NULL;
    if (e->ref_kind == RK_STATIC) {
        *pty = e->sty;
        return LVK_GLOBAL;
    }
    if (e->ref_kind == RK_MEMBER) {
        *pty = e->sty;
        return LVK_MEM_ARROW; /* this_->m */
    }
    if (st) {
        slot = ir_find_slot(f, st);
    } else if (dty) {
        slot = ir_find_slot(f, e->s);
    }
    if (slot < 0) {
        if (st || dty) {
            return LVK_BAD; /* 登记了却没有帧槽的存储：生产者同样拒收 */
        }
        *pstore = e->s;
        *pty = e->sty;
        return LVK_GLOBAL;
    }
    *pstore = st ? st : e->s;
    *pty = f->slots[slot].ty;
    return LVK_LOCAL;
}

/* NK_ID 的值语境（l_expr 的 NK_ID）：引用变量读作 (*r)，类型 = 被引用类型 */
static int g_value(IrFn *f, Node *e, CType **pty, const char **pstore) {
    CType *dty = f->lc.sc ? sema_sc_find_local(f->lc.sc, e->s) : NULL;
    int lk = g_name(f, e, pty, pstore);

    if (lk == LVK_LOCAL && dty && ctype_is_ref(dty)) {
        *pty = ctype_pointee(dty);
        return LVK_DEREF;
    }
    return lk;
}

/* 箭头成员 / 接收者的基址表达式（l_member_obj）：this_、指针变量的存储名、其余按值表达式 */
static int g_base_ok(IrFn *f, Node *o) {
    CType *ty = NULL;
    const char *st = NULL;
    int lk;

    if (!o || o->k == NK_THIS) {
        return 1;
    }
    if (o->k == NK_ID && o->ref_kind != RK_MEMBER && o->ref_kind != RK_STATIC) {
        lk = g_name(f, o, &ty, &st); /* 存储名本体：C 里是 N_VAR，引用变量在这里是指针 */
        return (lk == LVK_LOCAL || lk == LVK_GLOBAL) && g_scalar(ty);
    }
    return ir_gate_expr(f, o);
}

/* NK_MEMBER 的形态是箭头还是点号（l_form_is_ptr：第一个实参不参与判断） */
static int g_member_arrow(IrFn *f, Node *e) {
    return e->a && l_form_is_ptr(NULL, e->a, &f->lc);
}

/* 点号成员的基址须是局部对象的名字（降级文本 form.m，C 里基址是 N_VAR） */
/* T0c-2 片 3 镜像：多级点号链（h.a.id）的取址语境判据——中间层是结构体成员，
 * 最终基须是局部对象；与 C 前端的 hir_dot_chain_ok 同构。 */
static int g_dot_chain_ok(IrFn *f, Node *m) {
    CType *ty = NULL;
    const char *st = NULL;

    if (!m || m->k != NK_MEMBER || g_member_arrow(f, m)) {
        return 0;
    }
    if (m->a && m->a->k == NK_MEMBER) {
        return g_dot_chain_ok(f, m->a);
    }
    return m->a && m->a->k == NK_ID && m->a->ref_kind != RK_STATIC && m->a->ref_kind != RK_MEMBER && g_value(f, m->a, &ty, &st) == LVK_LOCAL;
}

static int g_dot_base_ok(IrFn *f, Node *e) {
    CType *ty = NULL;
    const char *st = NULL;

    if (e->a && e->a->k == NK_MEMBER) {
        return g_dot_chain_ok(f, e->a);
    }
    return e->a && e->a->k == NK_ID && e->a->ref_kind != RK_STATIC && e->a->ref_kind != RK_MEMBER && g_value(f, e->a, &ty, &st) == LVK_LOCAL;
}

/* 左值的降级形态：*pty = 被写对象的类型（降级 C 口径），*pstore = 存储名，
 * *pbase = 解引用的指针表达式 / 成员的基址表达式（其余为 NULL） */
static int g_lvalue(IrFn *f, Node *e, CType **pty, const char **pstore, Node **pbase) {
    int lk;

    *pty = NULL;
    *pstore = NULL;
    *pbase = NULL;
    if (!e) {
        return LVK_BAD;
    }
    if (e->k == NK_ID) {
        lk = g_value(f, e, pty, pstore);
        if (lk == LVK_DEREF) {
            *pbase = e; /* 引用变量作左值：(*r)，指针表达式就是 r */
        }
        return lk;
    }
    if (e->k == NK_MEMBER) {
        *pty = e->sty;
        if (e->ref_kind == RK_STATIC) {
            return LVK_GLOBAL;
        }
        if (g_member_arrow(f, e)) {
            *pbase = e->a;
            return LVK_MEM_ARROW;
        }
        return LVK_MEM_DOT;
    }
    if (e->k == NK_UN && e->s && !strcmp(e->s, "*")) {
        *pty = e->sty;
        *pbase = e->a;
        return LVK_DEREF;
    }
    if ((e->k == NK_FREECALL || e->k == NK_METHODCALL) && e->sty && ctype_is_ref(e->sty)) {
        *pty = ctype_pointee(e->sty); /* f() = v：降级文本 *(f()) = v */
        *pbase = e;
        return LVK_DEREF;
    }
    return LVK_BAD;
}

/* 表达式在降级 C 里是否是指针类型 */
static int g_is_ptr(IrFn *f, Node *e) {
    CType *ty = NULL;
    const char *st = NULL;
    int lk;

    if (!e) {
        return 0;
    }
    if (e->call) {
        return g_is_ptr(f, e->call);
    }
    /* X1-T2-a：typeid/dynamic_cast 的结果都是指针值（降级 C 同型） */
    if (e->k == NK_FREECALL && e->s && !strcmp(e->s, "typeid")) {
        return 1;
    }
    if (e->k == NK_NAMEDCAST && e->dc_kind && e->dc_kind != 1) {
        return e->ty && g_kind(ir_decl_ty(e->ty)) == TY_PTR;
    }
    if (e->k == NK_THIS) {
        return 1;
    }
    if (e->k == NK_ID) {
        lk = g_value(f, e, &ty, &st);
        return lk == LVK_LOCAL && g_kind(ty) == TY_PTR;
    }
    if (e->k == NK_UN && e->s && !strcmp(e->s, "&")) {
        return 1;
    }
    if (e->k == NK_UN && e->s && !strcmp(e->s, "*")) {
        return 0;
    }
    ty = e->sty;
    return ty && !ctype_is_ref(ty) && g_kind(ty) == TY_PTR;
}

/* 表达式在降级 C 里的类型（强转 / 三目的结果判据用；取不到 = NULL） */
static CType *g_etype(IrFn *f, Node *e) {
    CType *ty;

    if (!e) {
        return NULL;
    }
    if (e->call) {
        e = e->call;
    }
    if (e->k == NK_NUM) {
        return ctype_int(0);
    }
    if (e->k == NK_NAMEDCAST) {
        return e->ty;
    }
    ty = e->sty;
    if (!ty) {
        return NULL;
    }
    return ctype_is_ref(ty) ? ctype_pointee(ty) : ty;
}

/* 三目结果类型（ir_cond_ty 的只读版：指针臂取指针，否则秩高者胜、同秩取左） */
static CType *g_cond_ty(IrFn *f, Node *e) {
    CType *tb = g_etype(f, e->b), *tc = g_etype(f, e->c);

    if ((tb && g_kind(tb) == TY_PTR) || (tc && g_kind(tc) == TY_PTR)) {
        return g_kind(tb) == TY_PTR ? tb : tc;
    }
    if (!tb || !tc) {
        return NULL;
    }
    return g_rank(tb) < g_rank(tc) ? tc : tb;
}

/* 取地址（hir_expr_tree 的 N_ADDR 分支）：&(x)、&g、&(this_->m)、&(p->m)、&(obj.m)。
 * 比 C 前端严：&引用变量 与 &(*p) 在 C 里是 &*p（HIR 落 BIN sub=-2 的 rwcopy 包装，
 * --hir 装载器不收这种只有一个子节点的 BIN），这里拒收。 */
static int ir_gate_addr_plain(IrFn *f, Node *o) {
    CType *ty = NULL;
    const char *st = NULL;
    int lk;

    if (!o) {
        return g_no("取地址缺操作数");
    }
    if (o->call) {
        return g_no("对调用结果取地址");
    }
    if (o->k == NK_THIS) {
        return 1; /* &(this_) */
    }
    if (o->k == NK_ID) {
        lk = g_value(f, o, &ty, &st);
        G_REQ(lk == LVK_LOCAL || lk == LVK_GLOBAL || lk == LVK_MEM_ARROW || lk == LVK_DEREF, "取地址的不是可寻址对象");
        return 1;
    }
    if (o->k == NK_UN && o->s && !strcmp(o->s, "*")) {
        return ir_gate_expr(f, o->a);
    }
    if (o->k == NK_MEMBER) {
        if (o->ref_kind == RK_STATIC) {
            return 1;
        }
        /* X1-T2-b-1：继承成员路径放行——降级文本 `(&p->__base)->m` / `obj.__base.m` 的基址判据
           与直达成员同（箭头看最终基表达式，点号看局部对象链）。 */
        if (g_member_arrow(f, o)) {
            G_REQ(g_base_ok(f, o->a), "成员基址表达式");
        } else {
            G_REQ(g_dot_base_ok(f, o), "点号成员的基址不是局部对象");
        }
        return 1;
    }
    return g_no("对右值取地址");
}

/* 带基路径注记的节点在取地址语境（X1-T2-b-1，镜像 l_addr_expr）：降级文本已是基子对象地址
 * `&(x.__base…)`（对象源）或 `&(p->__base…)`（指针 / 引用 / this / *p 源——沿源指针走，
 * 不出现 &*p 形态）。对象源按普通取址判据；指针源只看源指针值。 */
int ir_gate_addr(IrFn *f, Node *o) {
    if (o && o->up_n > 0) {
        if (o->k == NK_UN && o->s && !strcmp(o->s, "*")) {
            return ir_gate_expr(f, o->a);
        }
        if (o->k == NK_THIS || (o->sty && g_kind(o->sty) == TY_PTR) ||
            (o->sty && ctype_is_ref(o->sty))) {
            return ir_gate_expr(f, o);
        }
    }
    return ir_gate_addr_plain(f, o);
}

/* hir_expr_mentions：降级文本的右值里是否出现这个存储名（C 前端按名字比，这里同）。
 * C 前端对它不认识的节点保守算「提到」，这里同。 */
static int g_mentions(IrFn *f, Node *e, const char *store) {
    CType *ty = NULL;
    const char *st = NULL;

    if (!e || !store) {
        return 0;
    }
    if (e->call) {
        return g_mentions(f, e->call, store);
    }
    switch (e->k) {
    case NK_NUM:
        return 0;
    case NK_THIS:
        return !strcmp(store, "this_");
    case NK_ID:
        if (e->ref_kind == RK_STATIC) {
            return 0;
        }
        if (e->ref_kind == RK_MEMBER) {
            return !strcmp(store, "this_"); /* this_->m 的基址 */
        }
        g_value(f, e, &ty, &st);
        return st && !strcmp(st, store);
    case NK_MEMBER:
        return e->ref_kind == RK_STATIC ? 0 : g_mentions(f, e->a, store);
    case NK_UN:
    case NK_NAMEDCAST:
        return g_mentions(f, e->a, store);
    case NK_BIN:
    case NK_ASSIGN:
        return g_mentions(f, e->a, store) || g_mentions(f, e->b, store);
    case NK_COND:
        return g_mentions(f, e->c, store); /* C 的 N_IF 不在判据表里，落到 e->els（else 臂）一支 */
    case NK_FREECALL:
    case NK_METHODCALL:
        for (Node *a = e->items; a; a = a->next) {
            if (g_mentions(f, a, store)) {
                return 1;
            }
        }
        return 0;
    default:
        return 1;
    }
}

/* 右值就是 x 这个变量本身（C：rhs->l->k == N_VAR 且同名） */
static int g_is_bare_var(IrFn *f, Node *e, const char *store) {
    CType *ty = NULL;
    const char *st = NULL;

    if (!e || e->call) {
        return 0;
    }
    if (e->k == NK_THIS) {
        return !strcmp(store, "this_");
    }
    return e->k == NK_ID && g_value(f, e, &ty, &st) == LVK_LOCAL && st && !strcmp(st, store);
}

/* hir_self_update_ok：x = x；x = x ± 字面量（leaf-ok 域；DEF-HIR-BIGADD-01 后无 |c|≤1093 界）；
 * x = x ± 不提到 x 的可降级表达式。
 * op 非 NULL = 复合赋值 x op= r（C 里展开成 BIN(左 = 左值同一节点, r)，op 只认 + -）。 */
static int g_self_update(IrFn *f, Node *rhs, const char *store, const char *op) {
    Node *r;

    if (op) {
        /* DEF-HIR-STALE-01（④）镜像同步：复合算符收 * / %——旧路径目标驱动只对 + - 与
         * 乘法链，其余通用 eval_bin 两列同形；乘法 cost 的选路判据两侧发射器各自同判。 */
        G_REQ(!strcmp(op, "+") || !strcmp(op, "-") || !strcmp(op, "*") || !strcmp(op, "/") || !strcmp(op, "%") ||
                !strcmp(op, "<<") || !strcmp(op, ">>"),
            "局部变量的该复合赋值（只收 += -= *= /= %= <<= >>=）");
        r = rhs;
    } else {
        if (g_is_bare_var(f, rhs, store)) {
            return 1;
        }
        G_REQ(rhs->k == NK_BIN && (!strcmp(rhs->s, "+") || !strcmp(rhs->s, "-")),
            "右值提到左值的赋值（只收 x = x ± …）");
        G_REQ(g_is_bare_var(f, rhs->a, store), "右值提到左值的赋值（只收 x = x ± …）");
        r = rhs->b;
    }
    if (g_is_num(r)) {
        /* DEF-HIR-BIGADD-01（③，2026-12-18）镜像同步：C 前端判据已去 |c|≤1093 界（发射器
         * 对越界常量走常量池装载 + 就地 ADD/SUB，两轨逐字节相同）；镜像只保留 HirWord 文本
         * val 的表示域上界（40-trit 平衡域 ±(3^40−1)/2，trit-40 收口换 2^63−1——guest 字上
         * 旧字面量回绕成负值会拒收一切字面量乘法），负常量仍由 NK_NUM ≥ 0 规则拒。 */
        G_REQ(r->num <= 6078832729528464400LL, "常量超出 40-trit 字平衡表示域（±(3^40−1)/2）");
        return 1;
    }
    G_REQ(!g_mentions(f, r, store), "x ± 的右操作数提到了 x");
    return ir_gate_expr(f, r);
}

/* 一侧是字面量的乘法：只在强度削减成立时进 HIR（hir_expr_tree 的 F3-a 第九片） */
static int g_mul_literal_ok(Node *num) {
    long long c = num->num;

    /* DEF-HIR-STALE-01（④，2026-12-18）镜像同步：撤 0/±1 与 cost≤12 两道设计条件——
     * 乘法链的削减在两侧发射器按同一 cost 判据选路，其余两列都走通用 MUL（hir_dual
     * mul_lit_* 锁与 mul_zero_left/mul_both_literal 锁实证）。带符号 64 位上界与
     * hir_leaf_ok 对齐。 */
    G_REQ(c <= 6078832729528464400LL, "常量超出 40-trit 字平衡表示域（±(3^40−1)/2）");
    return 1;
}

static int g_recv(IrFn *f, Node *o);
int ir_gate_expr(IrFn *f, Node *e) {
    CType *ty = NULL, *from = NULL, *to = NULL;
    const char *st = NULL;
    const char *ck;
    const char *op;
    int lk;

    if (!e) {
        return g_no("空表达式");
    }
    if (e->call) {
        return ir_gate_call(f, e->call);
    }
    switch (e->k) {
    case NK_NUM: /* hir_leaf_ok：非负 */
        G_REQ(e->num >= 0, "负的字面量节点");
        return 1;
    case NK_THIS:
        return 1; /* this_：指针形参 */
    case NK_ID:
        lk = g_value(f, e, &ty, &st);
        G_REQ(lk != LVK_BAD, "没有帧槽的局部存储");
        G_REQ(g_scalar(ty), "按值使用的聚合体或非字标量");
        return 1;
    case NK_MEMBER:
        if (e->ref_kind == RK_STATIC) {
            G_REQ(g_scalar(e->sty), "按值使用的聚合体或非字标量");
            return 1;
        }
        G_REQ(g_scalar(e->sty), "成员不是字标量");
        if (g_member_arrow(f, e)) {
            G_REQ(g_base_ok(f, e->a), "成员基址表达式");
        } else {
            G_REQ(g_dot_base_ok(f, e), "点号成员的基址不是局部对象");
        }
        return 1;
    case NK_UN:
        G_REQ(e->s, "一元运算符缺注记");
        if (!strcmp(e->s, "&")) {
            /* X1-T2-b-1：上转 `&(obj.__base…)` 放行——与 `&obj` 同一可寻址面判据 */
            return ir_gate_addr(f, e->a);
        }
        if (!strcmp(e->s, "*")) {
            G_REQ(g_scalar(e->sty), "解引用目标不是字标量");
            return ir_gate_expr(f, e->a);
        }
        if (!strcmp(e->s, "-") || !strcmp(e->s, "!") || !strcmp(e->s, "~")) {
            return ir_gate_expr(f, e->a);
        }
        return g_no("该一元运算符");
    case NK_NAMEDCAST:
        /* X1-T2-a：dynamic_cast（dc_kind=2）经 __dc_N helper 放行——接收者面 =
         * 解引用 / 左值形的源（同 typeid 动态的镜像）；目标须为类指针。 */
        if (e->dc_kind && e->dc_kind != 1) {
            G_REQ(e->ty && e->a && g_kind(ir_decl_ty(e->ty)) == TY_PTR,
                "dynamic_cast 目标不是类指针");
            {
                Node *o = e->a;
                if (o && o->k == NK_UN && o->s && !strcmp(o->s, "*")) {
                    return ir_gate_expr(f, o->a);
                }
                /* 源须是变量 / 成员 / this：降级 C 把源表达式串在 C 文本里写两遍
                 * （`__dc_N(src, ((struct R *)src)->__vtbl->__ti)`），右值源（调用结果等）
                 * 会被二次求值——DEF-DCAST-DOUBLE-EVAL-01，模式 0 待修。这是从严项，
                 * 不是「C 前端回退」（裁决器对这类降级 C 报 HIRFN 全 1）。 */
                if (o && o->k != NK_ID && o->k != NK_MEMBER && o->k != NK_THIS) {
                    return g_no("dynamic_cast 的源不是左值");
                }
                return o ? g_recv(f, o) : g_no("dynamic_cast 缺源");
            }
        }
        G_REQ(e->ty && e->a, "强转缺类型或操作数");
        from = g_etype(f, e->a);
        to = ir_decl_ty(e->ty);
        ck = ir_conv_kind(from, to);
        G_REQ(ck, "该强转的类型对");
        if (g_kind(to) == TY_PTR) {
            if (!strcmp(ck, "NONE")) {
                return ir_gate_expr(f, e->a);
            }
            G_REQ(!strcmp(ck, "PTRINT"), "转到指针的该强转");
            G_REQ(g_int_target(from), "转到指针的强转源不是整型");
            return ir_gate_expr(f, e->a);
        }
        if (!strcmp(ck, "PTRINT")) {
            G_REQ(g_kind(from) == TY_PTR, "PTRINT 强转的源不是指针");
        }
        G_REQ(g_int_target(to), "强转目标不是整型");
        return ir_gate_expr(f, e->a);
    case NK_COND:
        G_REQ(g_scalar(g_cond_ty(f, e)), "三目结果不是字标量");
        return ir_gate_expr(f, e->a) && ir_gate_expr(f, e->b) && ir_gate_expr(f, e->c);
    case NK_BIN:
        G_REQ(e->s && g_bin_op_ok(e->s), "该二元运算符");
        op = e->s;
        if (g_cmp_op(op) || !strcmp(op, "+") || !strcmp(op, "-")) {
            /* 比较：C 前端放行指针操作数，但装载器 T2/T4 要求两侧同型——这里拒收；
             * 加减：T0c-2 片 2b 镜像同步——收「恰一侧指针的 ±」与「ptr-ptr 的 -」
             * （消费者 H_BIN 三分支按元素大小缩放/元素差）；ptr+ptr 与两侧数组仍拒。 */
            if (g_cmp_op(op)) {
                /* test66 小批（同笔）：指针变量的 == 比较——C 前端两轨同形实证
                 * （HIRFN main 1；HIR_ICMP 同型指针 + H_CONST 的 &全局/0 字面量）；
                 * 收「两侧皆指针的 ==/!=」，其余比较仍拒 */
                if (g_is_ptr(f, e->a) && g_is_ptr(f, e->b)) {
                    G_REQ(!strcmp(op, "==") || !strcmp(op, "!="), "该指针比较");
                } else {
                    /* X1-T2-a：ptr ==/!= 0 字面量放行（NULL 比较——0 常量按指针型
                     * 发出，装载器 T4 两操作数同型）。 */
                    int lp = g_is_ptr(f, e->a), rp = g_is_ptr(f, e->b);
                    int z = (e->a->k == NK_NUM && e->a->num == 0) || (e->b->k == NK_NUM && e->b->num == 0);
                    G_REQ((!lp && !rp) /* 两侧皆非指针：原样放行（test66 前的既有面） */
                            || (z && ((lp && !rp) || (rp && !lp)) /* X1-T2-a：ptr ==/!= 0 字面量 */
                                   && (!strcmp(op, "==") || !strcmp(op, "!="))),
                        "指针比较");
                }
            } else {
                int lp = g_is_ptr(f, e->a), rp = g_is_ptr(f, e->b);
                /* 收：恰一侧指针（± 皆可）；ptr-ptr 只收 -；两侧皆非指针原样放行 */
                if (lp && rp) {
                    G_REQ(!strcmp(op, "-"), "指针算术");
                }
            }
        }
        if (!strcmp(op, "&&") || !strcmp(op, "||")) {
            /* 装载器 hir_verify T2：&& / || 是 H_BIN，两操作数须同型整数——指针真值不收 */
            G_REQ(!g_is_ptr(f, e->a) && !g_is_ptr(f, e->b), "指针作逻辑运算的操作数（装载器 T2 要求整数）");
        }
        if (!strcmp(op, "*")) {
            int l = g_is_num(e->a), r = g_is_num(e->b);

            if (l != r) {
                G_REQ(g_mul_literal_ok(l ? e->a : e->b), "字面量乘法不满足强度削减条件");
            }
        }
        return ir_gate_expr(f, e->a) && ir_gate_expr(f, e->b);
    case NK_FREECALL:
    case NK_METHODCALL:
        /* X1-T2-a：typeid 放行（静态类名 → X_ti 地址；动态 → recv 的 vptr→__ti
         * 装载——镜像降级 C `X_ti` / `((struct R *)recv)->__vtbl->__ti`；
         * 比较面 = 指针 ICMP 既有）。 */
        if (e->k == NK_FREECALL && e->s && !strcmp(e->s, "typeid") && e->ti_class) {
            if (!e->ti_kind) {
                return 1; /* 静态：X_ti 全局地址 */
            }
            {
                /* 动态接收者面（镜像 ir_recv 的取址形态）：解引用 *p 的 recv =
                 * 指针本体（ir_recv 尾支 ir_addr(IRV_DEREF) 回操作数值节点），
                 * 其余走 g_recv 的可寻址面。 */
                Node *o = e->items;
                if (o && o->k == NK_UN && o->s && !strcmp(o->s, "*")) {
                    return ir_gate_expr(f, o->a);
                }
                return o ? g_recv(f, o) : g_no("typeid 缺接收者");
            }
        }
        return ir_gate_call(f, e);
    case NK_INCDEC:
        /* RFC-M4-03：值位置 ++/-- 放行（左值面/类型面 = ir_gate_incdec 同一判据，
         * 与 M3 的 hir_incdec_val_ok 同批镜像） */
        return ir_gate_incdec(f, e->a);
    case NK_ASSIGN:
        /* W2.2-S9：值位置普通赋值（`(d[i] = v)` / 链式 `a = b = 0`）——形态面 = hir_assign_val_ok
         * 同批镜像：局部/全局/解引用/成员左值，字标量、非 volatile，右值一般表达式树。 */
        if (!e->s) {
            CType *lty = NULL;
            const char *st = NULL;
            Node *base = NULL;
            int lk;
            G_REQ(e->a && e->b, "值位置的赋值、new 等表达式种类");
            lk = g_lvalue(f, e->a, &lty, &st, &base);
            G_REQ(lk == LVK_LOCAL || lk == LVK_GLOBAL || lk == LVK_DEREF || lk == LVK_MEM_ARROW || lk == LVK_MEM_DOT,
                "值位置的赋值、new 等表达式种类");
            G_REQ(g_scalar(lty), "值位置复合赋值的左值类型不是 int/char/指针");
            G_REQ(!type_is_volatile(lty), "volatile 值位置复合赋值左值");
            if (lk == LVK_DEREF || lk == LVK_MEM_ARROW) {
                G_REQ(!base || ir_gate_expr(f, base),
                    lk == LVK_DEREF ? "解引用的指针表达式" : "成员基址表达式");
            } else if (lk == LVK_MEM_DOT) {
                G_REQ(g_dot_base_ok(f, e->a), "点号成员的基址不是局部对象");
            }
            return ir_gate_expr(f, e->b);
        }
        /* test66 小批：值位置复合赋值放行（cpp 解析器保留复合形态 s="+"/"-"）——
         * 形态面 = hir_compound_val_ok 同批镜像：局部/全局 int·char·指针、解引用；
         * volatile 拒；其余复合算符仍拒。 */
        if (e->s && (!strcmp(e->s, "+") || !strcmp(e->s, "-")) && e->a) {
            CType *lty = NULL;
            const char *st = NULL;
            /* DEF-X1-GATE-CVALMEMBER-01：g_value / g_name 只认 NK_ID——成员左值（obj.m / p->m /
             * ref.m）的成员名查不到帧槽，会被当成全局放行；C 前端对这种降级 C 回退（HIRFN 0），
             * 两轨字节相同只是巧合。 */
            int lk = e->a->k == NK_ID ? g_value(f, e->a, &lty, &st) : LVK_BAD;
            if (lk == LVK_LOCAL || lk == LVK_GLOBAL) {
                G_REQ(g_kind(lty) == TY_INT || g_kind(lty) == TY_CHAR || g_kind(lty) == TY_PTR,
                    "值位置复合赋值的左值类型不是 int/char/指针");
                G_REQ(!type_is_volatile(lty), "volatile 值位置复合赋值左值");
                return ir_gate_expr(f, e->b);
            }
            G_REQ(e->a->k == NK_UN && e->a->s && !strcmp(e->a->s, "*"),
                "值位置复合赋值的左值不是局部/全局/解引用");
            /* 解引用左值一律放行（含指针表达式就是变量名的 `(*p += 2)`）：消费者 hr_emit_compound_raw
             * 按 u.slot（__cmpd 槽）区分变量左值 / 非平凡左值，地址经 rwcopy 落可写临时——
             * DEF-HIR-CVAL-DEREF-01 / CONST-01 / PTR-01 修复（cc.c 发射器小批 ①，hir_dual
             * cmpnd 矩阵 39 例 + 本套件合成正例钉住）；-= 常量不再双重取负、指针对象按 pointee 缩放。 */
            return ir_gate_expr(f, e->a->a) && ir_gate_expr(f, e->b);
        }
        return g_no("值位置的赋值、new 等表达式种类");
    default:
        return g_no("值位置的赋值、new 等表达式种类");
    }
}

/* l_recv_expr：成员调用的接收者实参 */
static int g_recv(IrFn *f, Node *o) {
    CType *ty = NULL;
    const char *st = NULL;
    int lk;

    if (!o || o->k == NK_THIS) {
        return 1; /* this_ */
    }
    if (o->k == NK_ID) {
        if (o->ref_kind == RK_MEMBER) {
            return 1; /* 指针成员的值 this_->m，否则就是 this_ */
        }
        lk = g_name(f, o, &ty, &st);
        if (lk == LVK_LOCAL && g_kind(ty) == TY_PTR) {
            return 1; /* 引用 / 指针变量本体：降级文本就是存储名 */
        }
        return ir_gate_addr(f, o); /* &obj */
    }
    if (o->k == NK_METHODCALL) {
        return ir_gate_call(f, o);
    }
    if (o->k == NK_FREECALL && o->sty && ctype_is_ref(o->sty)) {
        return ir_gate_call(f, o); /* 引用返回的自由调用作接收者（如 D& get()） */
    }
    if (o->k == NK_MEMBER && o->sty && (ctype_is_ref(o->sty) || g_kind(o->sty) == TY_PTR)) {
        return ir_gate_expr(f, o);
    }
    return ir_gate_addr(f, o); /* &(表达式) */
}

/* l_args：按 sema 的绑定方式——取地址 / 传引用本体 / 传值 */
int ir_gate_args(IrFn *f, Node *items) {
    CType *ty = NULL;
    const char *st = NULL;

    for (Node *a = items; a; a = a->next) {
        if (a->bind == BIND_ADDR) {
            G_REQ(ir_gate_addr(f, a), "取地址实参");
        } else if (a->bind == BIND_REF && a->k == NK_ID && !a->call && g_value(f, a, &ty, &st) == LVK_DEREF) {
            continue; /* 引用变量本体：降级文本就是存储名 */
        } else if (a->k == NK_ID && g_value(f, a, &ty, &st) == LVK_LOCAL && g_aggregate(ty)) {
            /* 聚合体 ABI 批 C：按值传参的局部聚合体实参——地址语义进 arg 块
               （LOCAL 节点由消费端按槽类型分派取址，镜像历史降级路径 eval_call 的
               「struct 实参必须传地址」12105；volatile 聚合体仍拒，本批未放行）。 */
            G_REQ(!type_is_volatile(ty), "volatile 聚合体实参");
        } else {
            G_REQ(ir_gate_expr(f, a), "调用实参");
        }
    }
    return 1;
}

int ir_gate_call(IrFn *f, Node *e) {
    Node *meth = e ? e->sig : NULL;
    CType *rt;
    int n = 0, has_recv;

    G_REQ(e && (e->k == NK_FREECALL || e->k == NK_METHODCALL), "不是调用");
    has_recv = (e->k == NK_METHODCALL && meth && !FBIT(meth->f1, F_STATIC));
    /* X1-T2-a：虚调用放行（单继承位 0）——接收者/实参/返回面照常查（下文各条款）；
     * 分派机制（LOAD vptr → LOAD 槽 → H_CALL sub=1）在 ir_call 实现，与降级 C
     * `(*(struct X_v **)recv)->slot(recv, …)` 逐序镜像。 */
    for (Node *a = e->items; a; a = a->next) {
        n++;
    }
    G_REQ(n + has_recv <= 64, "实参多于 64 个（本批实参表上限）");
    rt = e->sty ? (ctype_is_ref(e->sty) ? ctype_pointee(e->sty) : e->sty) : ctype_void();
    /* 聚合体 ABI 批 C：聚合返回放行（sret——调用方帧内缓冲 + 被调写回 *buf） */
    G_REQ(g_kind(rt) == TY_VOID || g_scalar(rt) || g_aggregate(rt),
        "返回类型不是字标量、聚合体也不是 void");
    if (meth) {
        for (Node *p = meth->items; p; p = p->next) {
            /* 聚合体 ABI 批 C：聚合形参放行（按值传参——实参按地址进 arg 块） */
            G_REQ(g_scalar(ir_decl_ty(p->ty)) || g_aggregate(ir_decl_ty(p->ty)),
                "形参类型不是字标量也不是聚合体");
        }
    }
    if (has_recv) {
        /* X1-T2-b-1：位 i>0 接收者 `&(recv->__base…)` 放行——接收者形态判据不变
           （this / 指针·引用变量本体 / 可寻址对象 / 引用返回的调用 / 指针成员） */
        G_REQ(g_recv(f, e->a), "接收者形态");
    }
    return ir_gate_args(f, e->items);
}

/* 生产者自己拼出的调用（构造 / 析构 / new / delete）：被调签名固定是字标量，
 * 只需固定实参个数 nfixed 加上实参链在寄存器窗口内。 */
/* ctor / new 的实参链准入门禁（X1-T2-b-1，镜像 l_value_args 按形参判）：引用形参收左值对象
 * 是取地址语境（降级文本 `&(x)`，带基路径注记的是 `&(x.__base…)`）；引用形参收引用本体直传；
 * 其余同 ir_gate_args。sig 为空 = 无签名可查（沿用值实参判据）。 */
int ir_gate_ctor_args(IrFn *f, Node *items, Node *sig) {
    CType *ty = NULL;
    const char *st = NULL;
    Node *pp = sig ? sig->items : NULL;
    int n = 1;

    for (Node *a = items; a; a = a->next, pp = pp ? pp->next : NULL) {
        int pref = pp && pp->ty && ctype_is_ref(pp->ty);
        int aref = a->sty && ctype_is_ref(a->sty);

        n++;
        if (pref && !aref) {
            G_REQ(ir_gate_addr(f, a), "取地址实参");
        } else if (pref && aref) {
            if (a->k == NK_ID && !a->call && g_value(f, a, &ty, &st) == LVK_DEREF) {
                continue; /* 引用变量本体：降级文本就是存储名 */
            }
            G_REQ(ir_gate_expr(f, a), "调用实参");
        } else if (a->k == NK_ID && g_value(f, a, &ty, &st) == LVK_LOCAL && g_aggregate(ty)) {
            G_REQ(!type_is_volatile(ty), "volatile 聚合体实参");
        } else {
            G_REQ(ir_gate_expr(f, a), "调用实参");
        }
    }
    G_REQ(n <= 64, "实参多于 64 个（本批实参表上限）");
    return 1;
}

int ir_gate_call_shape(IrFn *f, int nfixed, Node *items) {
    (void)nfixed;
    return ir_gate_ctor_args(f, items, NULL);
}

/* W3.3：聚合体赋值右值只收局部聚合体（镜像 hir_agg_copy_rhs_ok 的 N_VAR 支）。 */
static int g_agg_local_rhs(IrFn *f, CType *lty, Node *rhs) {
    CType *rt = NULL;
    const char *rst = NULL;

    if (!rhs || rhs->k != NK_ID || rhs->ref_kind == RK_STATIC || rhs->ref_kind == RK_MEMBER) {
        return 0;
    }
    if (g_value(f, rhs, &rt, &rst) != LVK_LOCAL) {
        return 0;
    }
    return g_aggregate(rt) && !type_is_volatile(rt) && type_compatible(lty, rt);
}

/* hir_assign_stmt_ok。op = NULL 是普通赋值，否则是复合赋值的算符。 */
static int g_assign_form(IrFn *f, int lk, CType *lty, const char *store, Node *base, Node *lhs,
    Node *rhs, const char *op) {
    if (g_aggregate(lty)) {
        G_REQ(!op, "聚合体赋值（H_S_COPY，本批不收）");
        G_REQ(g_agg_local_rhs(f, lty, rhs), "聚合体赋值（H_S_COPY，本批不收）");
        if (lk == LVK_DEREF || lk == LVK_MEM_ARROW) {
            G_REQ(!base || ir_gate_expr(f, base), lk == LVK_DEREF ? "解引用的指针表达式" : "成员基址表达式");
        } else if (lk == LVK_MEM_DOT) {
            G_REQ(g_dot_base_ok(f, lhs), "点号成员的基址不是局部对象");
        } else {
            G_REQ(lk == LVK_LOCAL, "聚合体赋值（H_S_COPY，本批不收）");
        }
        return 1;
    }
    G_REQ(g_scalar(lty), "聚合体赋值（H_S_COPY，本批不收）");
    if (lk == LVK_LOCAL) {
        if (op) {
            if (!g_self_update(f, rhs, store, op)) {
                return 0;
            }
        } else if (g_mentions(f, rhs, store) && !g_self_update(f, rhs, store, NULL)) {
            /* DEF-HIR-STALE-01（④）镜像同步：提到左值但非捷径形态（x = f(x)、x = -x、
             * x = y + x……）——C 前端按一般表达式判据放行（通用存储两列同形），镜像不再一律拒。 */
            return ir_gate_expr(f, rhs);
        }
        return ir_gate_expr(f, rhs);
    }
    if (lk == LVK_GLOBAL) {
        G_REQ(!op || !strcmp(op, "+") || !strcmp(op, "-") || !strcmp(op, "*") || !strcmp(op, "/") || !strcmp(op, "%"), "全局变量的该复合赋值");
        if (op && !strcmp(op, "*") && g_is_num(rhs) && !g_mul_literal_ok(rhs)) {
            return 0;
        }
        return ir_gate_expr(f, rhs);
    }
    /* W2.2-S9：成员 / 解引用左值上的复合赋值（任意复合算符）——C 前端走 __cmpd 地址一次通道
     * （H_BIN 复合节点 -3/-4/-105..-112 作 H_S_EVAL 子节点），门禁镜像放行。 */
    if (lk == LVK_DEREF || lk == LVK_MEM_ARROW) {
        G_REQ(!base || ir_gate_expr(f, base), lk == LVK_DEREF ? "解引用的指针表达式" : "成员基址表达式");
    } else {
        G_REQ(g_dot_base_ok(f, lhs), "点号成员的基址不是局部对象");
    }
    return ir_gate_expr(f, rhs);
}

/* 构造函数初始化清单的 this_->m = 实参：基址是 this_ */
int ir_gate_assign_member(IrFn *f, CType *mty, Node *rhs) {
    G_REQ(rhs, "赋值缺右值");
    return g_assign_form(f, LVK_MEM_ARROW, mty, "this_", NULL, NULL, rhs, NULL);
}

int ir_gate_assign(IrFn *f, Node *lhs, Node *rhs, const char *op) {
    CType *lty = NULL;
    const char *st = NULL;
    Node *base = NULL;
    int lk;

    G_REQ(lhs && rhs, "赋值缺左值或右值");
    lk = g_lvalue(f, lhs, &lty, &st, &base);
    G_REQ(lk != LVK_BAD, "赋值目标不是左值");
    return g_assign_form(f, lk, lty, st, base, lhs, rhs, op);
}

/* 两步声明 / 物化临时量的 x = expr：左值是刚声明的局部 */
int ir_gate_assign_local(IrFn *f, const char *store, CType *lty, Node *rhs) {
    G_REQ(rhs, "赋值缺右值");
    return g_assign_form(f, LVK_LOCAL, lty, store, NULL, NULL, rhs, NULL);
}

int ir_gate_incdec(IrFn *f, Node *lhs) {
    CType *lty = NULL;
    const char *st = NULL;
    Node *base = NULL;
    int lk = g_lvalue(f, lhs, &lty, &st, &base);

    /* DEF-HIR-STALE-01（④）镜像同步：点号局部基址放行（C 前端 incdec 判据的 else 支
     * 已收局部结构体，H_FRAME 同形）；char/bool 收入（LB/SB 窄化按槽类型；W2.2-S26
     * 后 hir_incdec_lv_ok 与发射器均收 TY_BOOL，本面 g_scalar 同批放行）。 */
    G_REQ(lk == LVK_LOCAL || lk == LVK_GLOBAL || lk == LVK_MEM_ARROW || lk == LVK_MEM_DOT,
        lk == LVK_DEREF ? "++/-- 的左值是解引用"
                        : "++/-- 的左值不是可寻址存储");
    /* T0c-2 片 2a 镜像同步：指针左值放行——步长缩放由消费者 hr_emit_incdec 按对象
     * 类型处理（NODE 行的 ty 带指针类型即可），门禁只放行 g_scalar（int/char/bool/指针）。
     * C++ 语义层 sema_check_incdec 仅放行算术型与指针，故本条款为结构守卫（DEAD）。 */
    G_REQ(g_scalar(lty), "++/-- 的左值类型不是 int/char/指针/bool");
    if (lk == LVK_MEM_ARROW) {
        G_REQ(!base || ir_gate_expr(f, base), "++/-- 的成员基址表达式"); /* 空基址 = this_ */
    }
    if (lk == LVK_MEM_DOT) {
        G_REQ(!base || ir_gate_expr(f, base), "++/-- 的成员基址表达式"); /* 局部/全局结构体名 */
    }
    return 1;
}

int ir_gate_decl(IrFn *f, CType *dty, Node *init) {
    if (!init) {
        G_REQ(g_scalar(dty) || g_aggregate(dty), "无初值声明的类型不是字标量也不是聚合体");
        return 1;
    }
    G_REQ(g_scalar(dty), "带初值的声明不是字标量");
    return ir_gate_expr(f, init);
}

/* 指针 + new 的声明 struct X *p = __tri_new(sizeof(struct X)); [X_ctor(p, …);]：
 * 分配调用的签名固定（int → void *），只需构造调用的实参过门禁 */
int ir_gate_newdecl(IrFn *f, Node *nw) {
    return ir_gate_ctor_args(f, nw->items, nw->sig);
}

/* 引用声明 T *r = …：右值是引用本体（降级文本就是存储名）或 &(表达式) */
int ir_gate_refdecl(IrFn *f, CType *dty, Node *init) {
    G_REQ(g_scalar(dty), "引用声明的槽不是字标量");
    if (init && init->sty && ctype_is_ref(init->sty)) {
        return ir_gate_expr(f, init);
    }
    return ir_gate_addr(f, init);
}

/* 引用返回的源：引用变量本体降级为指针值（return d; -> return d），不经值语境
 * 聚合体判据；其余沿用值语境判据（引用返回的调用 / 强转等）。 */
int ir_gate_ref_value(IrFn *f, Node *e) {
    CType *ty = NULL;
    const char *st = NULL;
    if (e && e->k == NK_ID && g_value(f, e, &ty, &st) == LVK_DEREF) {
        return 1;
    }
    return ir_gate_expr(f, e);
}

/* return：by_addr = 降级文本是 return &(表达式)（引用返回的非引用操作数） */
int ir_gate_return(IrFn *f, Node *e, int by_addr) {
    if (!e) {
        G_REQ(f->ret_void, "非 void 函数的空 return");
        return 1;
    }
    /* 聚合体 ABI 批 C：return 聚合局部（值语境=首地址，H_LOCAL 聚合槽已带） */
    if (!by_addr && e->k == NK_ID) {
        CType *ty = NULL;
        const char *st = NULL;
        if (g_name(f, e, &ty, &st) && g_aggregate(ty)) {
            return 1;
        }
    }
    /* 聚合返回的调用（`return b.make(5);`）：放行——消费者 H_S_RETURN 发射器在 sret 函数里按旧路径
     * 分支序处理（取返回缓冲指针 → 调用 → copy_words(缓冲 ← 被调方缓冲) → a0 = 缓冲），
     * DEF-HIR-RET-SRET-CALL-01 修复（cc.c 发射器小批 ②，hir_dual sret 矩阵 + 本套件合成正例钉住）。 */
    return by_addr ? ir_gate_addr(f, e) : ir_gate_expr(f, e);
}

/* if / while / for / switch 的条件：hir_cond_tree_ok 的表达式判据，外加装载器 hir_verify T9
 * （条件须为整数标量——指针真值不收）。 */
int ir_gate_cond(IrFn *f, Node *e) {
    if (!ir_gate_expr(f, e)) {
        return 0; /* 理由由内层给出 */
    }
    G_REQ(!g_is_ptr(f, e), "指针作条件（装载器 T9 要求整数标量）");
    return 1;
}

/* hir_expr_stmt_ok：表达式语句（含 for 的步骤） */
int ir_gate_expr_stmt(IrFn *f, Node *e) {
    G_REQ(e, "空表达式语句");
    if (e->k == NK_ASSIGN) {
        if (e->call) {
            return ir_gate_call(f, e->call); /* 类对象的 operator=：调用 */
        }
        return ir_gate_assign(f, e->a, e->b, e->s);
    }
    if (e->k == NK_INCDEC) {
        return ir_gate_incdec(f, e->a);
    }
    return ir_gate_expr(f, e);
}

/* case 标签：C 前端把折叠后的常量直接写进 HirWord 的 lo，负数与装载器的（符号位, 绝对值）不同形 */
int ir_gate_case(IrFn *f, long long cv) {
    (void)f;
    /* DEF-HIR-LEAFOK-01（② 后续微批，2026-12-18）：负 case 标签条款撤——DEF-HIR-NEGCASE-01
     * 修复后 C 前端 HIR 路径对负常量两轨同形（hir_sw_walk 的 case 常量装载经 hr_wide_of），
     * 本条款的「C 前端错编」理由消失；生产者经 ir_const 写带符号十进制、装载器拆符号位。 */
    return 1;
}
