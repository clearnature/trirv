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
 * 符号节点在前、实参自左向右。
 * 类型口径是「降级 C 里的类型」：字面量一律 int（降级文本里没有 char/bool 字面量），变量取声明
 * 类型。C 前端 hr_lower 的对应规则：
 *   BIN 的 ty      expr_type_calc 的 type_usual_arith(左, 右)——不先做整数提升（char+char 仍是 char）
 *   ICMP / && / || 结果恒 int
 *   UN 的 ty       取操作数的 ty
 *   三目           BIN sub=-1，ty = 两臂各按整数提升后的常用算术转换（指针臂取指针）
 *   强转           CONV，种类 = hir_conv_classify(源, 目标, H_CTX_CAST)
 *   操作数对齐     hr_align_operands：任一操作数是 char 系/_Bool 时，窄的一侧（常量除外）包 CONV EXT
 *                  到提升后的公共类型（本面恒 int）——R5 的显式转换节点，发射器对它是直通 */
#include "cpp_ir.h"
#include <string.h>

IrVal ir_expr(IrFn *f, Node *e, int want_ref);
IrVal ir_call(IrFn *f, Node *e, int want_ref);
static IrVal ir_dyncast(IrFn *f, Node *e, CType *to);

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

/* 取地址语境（引用形参实参 / 引用声明 / 引用返回）：镜像 l_addr_expr——带基路径注记的
 * 节点经 ir_expr 已是基子对象的指针值（降级 `&(x.__base…)`），取值不再取地址。 */
int ir_addr_arg(IrFn *f, Node *a, IrVal *v) {
    if (a && a->up_n > 0) {
        return ir_value(f, v);
    }
    return ir_addr(f, v);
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

/* this_ 的地址节点（X1-T1：基类构造链的第一实参 = (Base*)this_ 零调整上转） */
int ir_this(IrFn *f) {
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

/* l_this_member 的同族约束：owner 须是当前类的祖先（X1-T1 只沿位 0 链；
 * X1-T2-b-1 起任意基路径——位 0 链零调整，偏移按 owner 系布局；位 i>0 见 ir_subobj）。 */
static void ir_check_owner(LowerCtx *c, const char *owner) {
    int path[S_MAX_BASEPATH];
    if (!owner || !c->cls || !strcmp(owner, c->cls)) {
        return;
    }
    if (l_base_path(GS, c->cls, owner, path, S_MAX_BASEPATH) >= 0) {
        return;
    }
    ir_fail("跨类成员访问");
}

/* MEMBER 的基址节点必须是「指向该类的指针」类型（装载器 hirl_member_ok 按基指针所指结构体的
 * 字段判；X1-T2-b-2a 核出：`VB* pb = dynamic_cast<D*>(pa);` 的调用结果节点类型是 ptr(void)，
 * 裸作基址被装载器拒收）。降级 C 的对应文本带显式强转 `((struct D *)__dc_1(…))->__base1`，
 * C 前端对强转一律落显式 CONV——这里同样补一层 CONV NONE(ptr(struct(cls)))；
 * 类型已相符（LOCAL / FRAME / this_）时原样返回，既有输出不变。 */
static int ir_typed_base(IrFn *f, int base, const char *cls) {
    const char *want = lo_printf("ptr(%s)", ir_type_tok(ctype_class(cls, 0)));

    if (base < 0 || base >= f->n || !strcmp(f->nd[base].ty, want)) {
        return base;
    }
    return ir_node(f, "CONV", "NONE", want, -1, 0, base, -1, -1);
}

/* from 类对象的地址 base → to 类子对象的地址节点（X1-T2-b-1，镜像降级的 recv_hop /
 * l_upcast_expr / l_this_member 基路径）：沿基路径逐跳发 MEMBER（ty = ptr(基类)，
 * slot = 该基子对象偏移），与降级 C 的 `x.__base<i>…` / `p->__base<i>…` 在 C 前端
 * HIR 路径上的 H_MEMBER 链同形。全零路径（位 0 链）零调整，原样返回 base——
 * 既有输出逐字节不变。 */
int ir_subobj(IrFn *f, int base, const char *from, const char *to) {
    int path[S_MAX_BASEPATH];
    if (!from || !to || !strcmp(from, to)) {
        return base;
    }
    int n = l_base_path(GS, from, to, path, S_MAX_BASEPATH);
    if (n < 0) {
        ir_fail("基路径求不出（非祖先或深度超限）");
        return -1;
    }
    if (!sema_path_shifted(GS, from, path, n)) {
        return base;
    }
    const char *cur = from;
    for (int i = 0; i < n; i++) {
        ClassInfo *ci = sema_find_class(GS, cur);
        const char *bkey = ci->bases[path[i]];
        base = ir_member_raw(f, ir_typed_base(f, base, cur), ctype_class(bkey, 0), ir_base_off(ci, path[i])).id;
        cur = bkey;
    }
    return base;
}

/* 同 ir_subobj，但基路径由调用方给（X1-T2-b-2a：附加虚表的挂点路径来自 l_extra_vts，
 * 不再按目标类名搜一遍——同一虚根类经多条路径可达时两法可能取不同的子对象）。
 * 逐跳发 MEMBER，不省略零偏移跳（`(&(&this_->__base)->__base1)` 的内层 `&this_->__base`
 * 在 C 文本里真实存在）。 */
int ir_path_subobj(IrFn *f, int base, const char *from, const int *path, int n) {
    const char *cur = from;

    for (int i = 0; i < n; i++) {
        ClassInfo *ci = sema_find_class(GS, cur);

        if (!ci || path[i] < 0 || path[i] >= ci->nbases) {
            ir_fail("附加虚表的挂点路径越界");
            return -1;
        }
        base = ir_member_raw(f, base, ctype_class(ci->bases[path[i]], 0), ir_base_off(ci, path[i])).id;
        cur = ci->bases[path[i]];
    }
    return base;
}

/* 成员访问的基址（X1-T2-b-1）：from 类对象地址 base → 声明类 to 的子对象地址。
 * 基路径含非零跳：逐跳 MEMBER（同 ir_subobj）；全零路径（位 0 链）零调整，只包一层
 * CONV NONE(ptr(to))——装载器要求 MEMBER 的基指针所指结构体里有该成员（降级 C 的
 * `((struct A *)this_)->a` 在 C 前端同为此形：hr_lower 对强转一律落显式节点）；CONV NONE
 * 发射直通，产物字节与 X1-T1 的裸 MEMBER 相同（当时靠平铺 STRUCT 行让基类成员算本类字段）。 */
int ir_member_base(IrFn *f, int base, const char *from, const char *to) {
    int path[S_MAX_BASEPATH];
    int n;

    if (!from || !to || !strcmp(from, to)) {
        return base;
    }
    n = l_base_path(GS, from, to, path, S_MAX_BASEPATH);
    if (n < 0) {
        ir_fail("基路径求不出（非祖先或深度超限）");
        return -1;
    }
    if (sema_path_shifted(GS, from, path, n)) {
        return ir_subobj(f, base, from, to);
    }
    return ir_node(f, "CONV", "NONE", lo_printf("ptr(%s)", ir_type_tok(ctype_class(to, 0))),
        -1, 0, base, -1, -1);
}

/* 虚根头字段（__vtbl / __owner）访问的基址（X1-T2-b-1）：头字段只声明在虚根类 R 的
 * STRUCT 行里（嵌套后派生类不再平铺继承它），所以基址节点必须是 ptr(R)——降级 C 的
 * `((struct R *)this_)->__vtbl` / `((struct R *)源)->__vtbl` 同形（hr_lower 对强转
 * 一律落显式节点；X1-T2-a 当时靠平铺 STRUCT 行发裸基址，字节与此相同）。
 * cls = 基址节点的静态类；已是虚根则原样返回。 */
int ir_root_base(IrFn *f, int base, const char *cls, const char *root) {
    if (!cls || !root || !strcmp(cls, root)) {
        return base;
    }
    return ir_node(f, "CONV", "NONE", lo_printf("ptr(%s)", ir_type_tok(ctype_class(root, 0))),
        -1, 0, base, -1, -1);
}

/* 表达式的静态类键（类指针 / 类引用 / 类对象；判不出 = NULL）——降级 recv_class 的同族 */
static const char *ir_cls_of(Node *o) {
    CType *t = o ? o->sty : NULL;
    if (!t) {
        return NULL;
    }
    if (ctype_is_ref(t) || type_kind(t) == TY_PTR) {
        t = ctype_pointee(t);
    }
    if (!t || type_kind(t) != TY_STRUCT) {
        return NULL;
    }
    return ctype_name(t);
}

/* ir_recv 给出的接收者节点的静态类（镜像其分支：隐式 this → recv_owner，其余 → 表达式类） */
static const char *ir_recv_cls(LowerCtx *c, Node *o) {
    if (!o || o->k == NK_THIS) {
        return c->recv_owner ? c->recv_owner : c->cls;
    }
    return ir_cls_of(o);
}

/* 上转型注记的目标类键：沿基路径 path（n 跳）从 from 走到头；越界 = NULL */
const char *ir_upcast_to(const char *from, const int *path, int n) {
    const char *to = from;

    for (int hop = 0; hop < n; hop++) {
        ClassInfo *ci = sema_find_class(GS, to);

        if (!ci || path[hop] < 0 || path[hop] >= ci->nbases) {
            return NULL;
        }
        to = ci->bases[path[hop]];
    }
    return to;
}

/* 派生→基指针转换（sema 注记 up_n>0，必含非零跳）：&obj 是对象形（基址 + MEMBER 链，
 * 降级 `&(obj.__base…)`）；类指针 / 类引用是指针形（值 + MEMBER 链，降级 `&(p->__base…)`）。
 * 结果是子对象的指针值（rvalue，ty = ptr(目标类)）。 */
static Node *ir_upcast_src; /* 正在取子对象的源节点：ir_expr 重入时不再进本分支 */

static IrVal ir_upcast(IrFn *f, Node *e) {
    CType *ity = ctype_int(0);
    int is_addr = e->k == NK_UN && e->s && !strcmp(e->s, "&");
    const char *from = ir_cls_of(is_addr ? e->a : e);
    const char *to = from;
    int base;

    if (!from) {
        ir_fail("上转型的源不是类对象 / 类指针");
        return ir_make(-1, IRV_RVAL, ity);
    }
    if (is_addr) {
        IrVal o = ir_expr(f, e->a, 0);
        if (IR_FAILED) {
            return ir_make(-1, IRV_RVAL, ity);
        }
        base = ir_base(f, &o);
    } else {
        IrVal o;
        ir_upcast_src = e;
        o = ir_expr(f, e, 0);
        ir_upcast_src = NULL;
        if (IR_FAILED) {
            return ir_make(-1, IRV_RVAL, ity);
        }
        /* X1-T2-b-1（镜像 l_upcast_expr 的对象左值形，T2-b-0b）：成员对象 / 对象名的
         * IrVal 是地址（IRV_ADDR，对象类型）——直接作基址（ir_base 会对它发 LOAD）；
         * this / *p / 类指针·引用仍取指针值节点。 */
        base = (o.lv == IRV_ADDR && !ir_ptr_like(o.ty)) ? o.id : ir_base(f, &o);
    }
    to = ir_upcast_to(from, e->up_path, e->up_n);
    if (!to) {
        ir_fail("上转型的目标类求不出");
        return ir_make(-1, IRV_RVAL, ity);
    }
    base = ir_subobj(f, base, from, to);
    if (IR_FAILED || base < 0) {
        return ir_make(-1, IRV_RVAL, ity);
    }
    return ir_make(base, IRV_RVAL, ctype_ptr(ctype_class(to, 0)));
}

IrVal ir_member_raw(IrFn *f, int base, CType *mty, int off) {
    if (!mty) {
        ir_bug("合成成员缺类型注记");
    }
    return ir_make(ir_node(f, "MEMBER", "-", lo_printf("ptr(%s)", ir_type_tok(mty)),
                       off, 0, base, -1, -1),
        IRV_ADDR, mty);
}

/* 虚根与槽序（X1-T2-a）：镜像 cpp_lower_call.c virtual_call 的根搜索序——
 * ① 接收者类的各基的虚根（l_root_of(base)）里槽命中即用之（派生接收者用根的表，
 *    与降级 C `(*(struct X_v **)recv)` 的 X=根一致）；①′ 派生类自己新增的槽 =
 *    接收者静态类自己的表（struct X_v 含 X 的全部槽；DEF-VTBL-OWNSLOT-01）；
 * ② 兜底 l_root_of(接收者类)；③ sig_owner 链。
 * 返回 NULL = 槽无归属（降级 C 同样编不出的形态；T2-b 多基不在本批）。 */
const char *ir_vslot_root(Node *e, Node *meth, int *kout) {
    CType *rc = e->a ? e->a->sty : NULL;
    const char *rn = rc ? ((ctype_is_ref(rc) || type_kind(rc) == TY_PTR)
                                  ? ctype_name(ctype_pointee(rc))
                                  : ctype_name(rc))
                        : NULL;
    ClassInfo *rinfo = rn ? sema_find_class(GS, rn) : NULL;
    int b, s;

    *kout = -1;
    if (rinfo) {
        for (b = 0; b < rinfo->nbases && *kout < 0; b++) {
            const char *r = l_root_of(GS, rinfo->bases[b]);
            ClassInfo *ri = r ? sema_find_class(GS, r) : NULL;
            if (!ri) {
                continue;
            }
            for (s = 0; s < ri->nvslots; s++) {
                if (!strcmp(ri->vslots[s], meth->s)) {
                    *kout = s;
                    return ri->key;
                }
            }
        }
        for (s = 0; s < rinfo->nvslots && *kout < 0; s++) {
            if (!strcmp(rinfo->vslots[s], meth->s)) {
                *kout = s;
                return rinfo->key;
            }
        }
    }
    if (rn && *kout < 0) {
        const char *r = l_root_of(GS, rn);
        ClassInfo *ri = r ? sema_find_class(GS, r) : NULL;
        if (ri) {
            for (s = 0; s < ri->nvslots; s++) {
                if (!strcmp(ri->vslots[s], meth->s)) {
                    *kout = s;
                    return ri->key;
                }
            }
        }
    }
    if (e->sig_owner && *kout < 0) {
        const char *r = l_root_of(GS, e->sig_owner);
        ClassInfo *ri = r ? sema_find_class(GS, r) : NULL;
        if (ri) {
            for (s = 0; s < ri->nvslots; s++) {
                if (!strcmp(ri->vslots[s], meth->s)) {
                    *kout = s;
                    return ri->key;
                }
            }
        }
    }
    return NULL;
}

int ir_store(IrFn *f, IrVal *lhs, int rhs) {
    if (lhs->lv == IRV_RVAL) {
        ir_fail("赋值目标不是左值");
    }
    return ir_node(f, "STORE", lhs->lv == IRV_DEREF ? "1" : "-", "-", -1, 0,
        ir_use(f, lhs), rhs, -1);
}

/* W2.2-S9：复合赋值 H_BIN 私有子码（镜像 C 前端 hr_compound_sub；无 '=' 的算符 → 文本 sub） */
static const char *ir_compound_sub(const char *s) {
    if (!strcmp(s, "+")) {
        return "-3";
    }
    if (!strcmp(s, "-")) {
        return "-4";
    }
    if (!strcmp(s, "*")) {
        return "-105";
    }
    if (!strcmp(s, "/")) {
        return "-106";
    }
    if (!strcmp(s, "%")) {
        return "-107";
    }
    if (!strcmp(s, "&")) {
        return "-108";
    }
    if (!strcmp(s, "|")) {
        return "-109";
    }
    if (!strcmp(s, "^")) {
        return "-110";
    }
    if (!strcmp(s, "<<")) {
        return "-111";
    }
    if (!strcmp(s, ">>")) {
        return "-112";
    }
    return NULL;
}

static const char *ir_bin_op(const char *s, const char **kind) {
    *kind = "BIN";
    if (!strcmp(s, "&&")) {
        return "AND"; /* 逻辑与/或借用 H_OP_AND / H_OP_OR（C 前端同），结果恒 int */
    }
    if (!strcmp(s, "||")) {
        return "OR";
    }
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
    if (!strcmp(s, "<<")) {
        return "SHL";
    }
    if (!strcmp(s, ">>")) {
        return "SHR";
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

static int ir_is_narrow(CType *ty) {
    int k = ty ? type_kind(ty) : TY_INT;
    return k == TY_CHAR || k == TY_BOOL;
}

static int ir_is_intkind(CType *ty) {
    int k = ty ? type_kind(ty) : TY_INT;
    return k == TY_CHAR || k == TY_BOOL || k == TY_INT;
}

static int ir_rank(CType *ty) {
    int k = ty ? type_kind(ty) : TY_INT;
    return k == TY_BOOL ? 0 : k == TY_CHAR ? 1
                                           : 3;
}

/* type_usual_arith 的整数分支（秩高者胜，同秩取左）。出现指针 = 指针算术或指针逻辑运算：
 * C 前端不走 HIR 路径（算术）或被 T2 拦下（逻辑），这里拒收。 */
static CType *ir_arith_ty(CType *a, CType *b) {
    int ra, rb;
    if (!ir_is_intkind(a) || !ir_is_intkind(b)) {
        ir_fail("指针参与算术或逻辑运算");
        return ctype_int(0);
    }
    ra = ir_rank(a);
    rb = ir_rank(b);
    return ra > rb ? a : rb > ra ? b
                                 : a;
}

/* cond_arm_type：bool / char 系先提升为 int */
static CType *ir_promote(CType *ty) {
    return ir_is_narrow(ty) ? ctype_int(0) : ty;
}

/* 三目结果类型（expr_type_calc 的 N_IF）：两臂各提升后，指针臂取指针，否则常用算术转换。 */
static CType *ir_cond_ty(CType *a, CType *b) {
    CType *pa = ir_promote(a), *pb = ir_promote(b);
    if (!pa || !pb) {
        ir_fail("三目臂缺类型");
        return ctype_int(0);
    }
    if (type_kind(pa) == TY_PTR || type_kind(pb) == TY_PTR) {
        if (type_kind(pa) == TY_PTR) {
            return pa;
        }
        return pb;
    }
    return ir_arith_ty(pa, pb);
}

/* 操作数对齐（C 前端 hr_align_operands）：任一操作数是 char 系/_Bool 时，公共类型 = 提升后的
 * 常用算术转换（本面恒 int），窄类型一侧包一层 CONV EXT；常量操作数不动（本面没有窄类型常量）。
 * 每个操作数降完立刻包（节点号是后序：CONV 是 BIN 的左/右子树的根，先于另一侧子树）。 */
static int ir_wrap_narrow(IrFn *f, int id, CType *ty) {
    if (!ir_is_narrow(ty) || ir_is_const(f, id)) {
        return id;
    }
    return ir_node(f, "CONV", "EXT", "int", -1, 0, id, -1, -1);
}

/* hir_conv_classify(源, 目标, H_CTX_CAST) 在本面类型上的同一判据；返回种类 token，NULL = 不合法。
 * 准入门禁（cpp_ir_gate.c）对强转形态用同一判据。 */
const char *ir_conv_kind(CType *from, CType *to) {
    int kf = from ? type_kind(from) : TY_INT, kt = to ? type_kind(to) : TY_INT;
    if (kt == TY_BOOL) {
        return "TRUTH";
    }
    /* W2.2-S10.5：C 前端 hr_lower 的 N_CAST 对目标 TY_CHAR 都把 NONE/PTRINT 改落 TRUNC（legacy
     * eval_cast 无条件 mod 243）；X1 镜像同形，否则 C++ 直出与降级 C 的 H_CONV 字形不同。 */
    if (kt == TY_CHAR && (ir_is_intkind(from) || kf == TY_PTR)) {
        return "TRUNC";
    }
    if (kf == TY_PTR && kt == TY_PTR) {
        return "NONE";
    }
    if (kf == TY_PTR || kt == TY_PTR) {
        return (kf == TY_PTR ? ir_is_intkind(to) : ir_is_intkind(from)) ? "PTRINT" : NULL;
    }
    if (!ir_is_intkind(from) || !ir_is_intkind(to)) {
        return NULL;
    }
    if (kf == kt) {
        return "NONE";
    }
    if (ir_type_size(to) < ir_type_size(from)) {
        return "TRUNC";
    }
    if (ir_type_size(to) > ir_type_size(from)) {
        return "EXT";
    }
    return "NONE";
}

IrVal ir_expr(IrFn *f, Node *e, int want_ref) {
    LowerCtx *c = &f->lc;
    CType *ity = ctype_int(0);
    IrVal v, o;
    const char *kind, *op = NULL;
    int a, b, var_lv;

    if (!e) {
        ir_bug("空表达式");
    }
    if (IR_FAILED) {
        return ir_make(-1, IRV_RVAL, ity);
    }
    /* X1-T2-b-1：派生→基指针转换（sema 在转换点给源节点记的基路径：初始化 / 赋值 /
     * 实参 / return / 具名强转 / 指针比较 / ctor 实参）——取基子对象地址。 */
    if (e->up_n > 0 && e != ir_upcast_src) {
        return ir_upcast(f, e);
    }
    switch (e->k) {
    case NK_NUM: /* 降级文本里字面量就是十进制整数：char / bool 字面量在 C 里同为 int 常量 */
        return ir_make(ir_const(f, e->num), IRV_RVAL, ity);
    case NK_ID: {
        const char *st = l_store_find(c, e->s);
        /* 只认非根作用域里的声明：根作用域登的是全局，查到它不代表有帧槽（全局走 SYM） */
        CType *dty = c->sc ? sema_sc_find_local(c->sc, e->s) : NULL;
        int base;
        int slot = -1;

        if (e->ref_kind == RK_STATIC) {
            return ir_global(f, lo_printf("%s_%s", l_flat(e->owner), e->s), e->sty);
        }
        if (e->ref_kind == RK_MEMBER) {
            ir_check_owner(c, e->owner);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ity);
            }
            /* X1-T2-b-1：声明类的子对象基址（位 i>0 基 = MEMBER 链；位 0 链 = CONV NONE） */
            base = ir_member_base(f, ir_this(f), c->cls, e->owner);
            if (IR_FAILED || base < 0) {
                return ir_make(-1, IRV_RVAL, ity);
            }
            return ir_member(f, base, e->owner, e->s, e->sty);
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
        int base;

        if (e->ref_kind == RK_STATIC) {
            return ir_global(f, lo_printf("%s_%s", l_flat(e->owner), e->s), e->sty);
        }
        /* X1-T2-b-1：继承成员路径放行——基址经 ir_subobj 走到声明类子对象 */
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
                base = ir_member(f, ir_member_base(f, ir_this(f), c->cls, o->owner), o->owner,
                    o->s, o->sty)
                           .id;
            } else {
                base = ir_this(f);
            }
        } else {
            IrVal ov = ir_expr(f, o, o->sty && ir_ptr_like(o->sty));
            /* 对象型成员基址（h.a.id）：ov 是成员地址（IRV_ADDR、非指针值），直接作基址；
             * 指针型成员仍取值（LOAD）。此前一律 ir_base → LOAD 结构体，后续 MEMBER 装载器拒收。 */
            base = (ov.lv == IRV_ADDR && !ir_ptr_like(ov.ty)) ? ov.id : ir_base(f, &ov);
        }
        /* X1-T2-b-1：继承成员——对象静态类 → 声明类的子对象基址（位 i>0 = MEMBER 链，
         * 降级 `(&p->__base)->m` / `obj.__base.m` 的同形；位 0 链 = CONV NONE） */
        base = ir_member_base(f, base, ir_cls_of(o), e->owner);
        if (IR_FAILED || base < 0) {
            return ir_make(-1, IRV_RVAL, ity);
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
        var_lv = 0;
        o = ir_expr(f, e->a, 0); /* 左值一次求值——值面 CADD/CSUB、语句面复合、普通 STORE 三分支全复用这一份 IrVal（多求一遍必出孤儿节点） */
        ir_use(f, &o);
        { /* W2.2-S9：降级 C 的左值是普通变量（N_VAR）⇒ 不走 __cmpd 地址一次通道；
             引用变量（IRV_DEREF）、成员 / 解引用 / 静态成员以外的指针左值都按非 var 处理 */
            var_lv = (o.lv == IRV_LOCAL) || (o.lv == IRV_ADDR && ((e->a->k == NK_ID && e->a->ref_kind != RK_MEMBER) || (e->a->k == NK_MEMBER && e->a->ref_kind == RK_STATIC)));
        }
        { /* 赋值的 RHS 恒是值语境（test66 小批：外层语句的 stmt_pos 不得传进 RHS——
               内层复合因此在值语境降级；e->a/e->b 各只求值一次） */
            int sp_old = f->lc.stmt_pos;
            f->lc.stmt_pos = 0;
            v = ir_expr(f, e->b, 0);
            f->lc.stmt_pos = sp_old;
        }
        b = ir_value(f, &v);
        if (IR_FAILED) {
            return ir_make(-1, IRV_RVAL, o.ty);
        }
        if (e->s && !f->lc.stmt_pos && (strcmp(e->s, "+") == 0 || strcmp(e->s, "-") == 0)) {
            /* test66 小批：值位置复合赋值（+/-）→ CADD/CSUB，镜像 M3 hr_lower 的
             * test66 支：a=左值地址节点（hir_lvalue_addr 同面——标量局部=LOCAL、
             * 全局=SYM、解引用=UN 外壳里的操作数地址节点）；b=右操作数值；
             * ty=左值对象类型；u.slot=__cmpd 槽 1 基（判据镜像 collect_decls 的
             * n->l->k!=N_VAR——解引用/成员等非 ID 左值都分配；声明序=源码序）；
             * var 左值 u.slot=0 不使用。
             * 语句位置复合不进此支（下支 STORE+BIN 形态）。值位置的指针对象（`p += 1`、
             * `*pp += 1`）由消费者 hr_emit_compound_raw 的通用路径按 pointee 缩放（cc.c 发射器
             * 小批 ①，DEF-HIR-CVAL-PTR-01；此前 raw 发射不缩放，本处连带拒二级指针）。 */
            CType *cty;
            int a2, slot_id;
            if (o.lv != IRV_LOCAL && o.lv != IRV_ADDR && o.lv != IRV_DEREF) {
                ir_fail("值位置复合赋值的左值不可寻址");
                return ir_make(-1, IRV_RVAL, o.ty);
            }
            a2 = o.lv == IRV_LOCAL ? ir_use(f, &o) : o.id;
            if (!var_lv) {
                /* 非平凡左值：__cmpd 槽（地址暂存，镜像 collect_decls）——
                   槽类型 = ptr(左值对象)；节点 ty = 左值对象类型（镜像 nd->ty）。
                   o.ty 是解引用后的对象类型；对象本身是指针（`*pp += 1`）也放行——
                   此前把「对象类型 == TY_PTR」当成缺注记拒掉，是节点 ty 契约没理清时的护栏
                   （DEF-X1-CADD-TY-01），消费者缩放修好后撤除。 */
                if (!o.ty) {
                    ir_fail("值位置复合赋值的解引用左值缺对象类型注记");
                    return ir_make(-1, IRV_RVAL, o.ty);
                }
                cty = ctype_ptr(o.ty);
                slot_id = ir_new_slot(f, lo_printf("__cmpd_%d", f->n), cty);
                if (slot_id < 0) {
                    return ir_make(-1, IRV_RVAL, o.ty);
                }
            } else {
                slot_id = -1; /* var 左值：u.slot=0 */
                cty = o.ty;
            }
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, o.ty);
            }
            /* DEF-X1-CADD-TY-01（2026-12-20）：节点 ty 与值类型都是左值对象类型（hir.h 契约）——
             * 此前把槽类型 ptr(对象) 写在节点上：`(*p += 2)` 的 CADD 成了 ptr(int)，`(*cp += 2)`
             * （char 对象）按整字装载存储而不走 char 的 LB/SB，`(*p += 2) + y` 把结果当指针算；
             * 消费者改按 ty 判指针算术后直接错编（int 对象被按 9 缩放）。 */
            return ir_make(ir_node(f, strcmp(e->s, "+") == 0 ? "CADD" : "CSUB",
                               strcmp(e->s, "+") == 0 ? "-3" : "-4",
                               ir_type_tok(o.ty), slot_id + 1, 0, a2, b, -1),
                IRV_RVAL, o.ty);
        }
        if (e->s && !f->lc.stmt_pos) {
            ir_fail("该复合赋值运算符"); /* 值位置复合赋值只收 + -（C 前端 hir_compound_val_ok#3 同） */
            return ir_make(-1, IRV_RVAL, o.ty);
        }
        if (e->s) {
            /* W2.2-S9：语句位置复合赋值 × 非平凡左值（成员 / 解引用 / 引用）→ EVAL(BIN 复合节点)，
             * 镜像 C 前端 hr_compound_node + H_S_EVAL：地址恰一次存 __cmpd 槽，两侧经槽。 */
            if (!var_lv) {
                CType *cty;
                const char *csub = ir_compound_sub(e->s);
                int slot_id;
                int a2;
                if (!csub || !o.ty) {
                    ir_fail("该复合赋值运算符");
                    return ir_make(-1, IRV_RVAL, o.ty);
                }
                cty = ctype_ptr(o.ty);
                slot_id = ir_new_slot(f, lo_printf("__cmpd_%d", f->n), cty);
                if (slot_id < 0) {
                    return ir_make(-1, IRV_RVAL, o.ty);
                }
                a2 = o.lv == IRV_LOCAL ? ir_use(f, &o) : o.id;
                return ir_make(
                    ir_node(f, "EVAL", "-", "-", -1, 0,
                        ir_node(f, "BIN", csub, ir_type_tok(o.ty), slot_id + 1, 0, a2, b, -1),
                        -1, -1),
                    IRV_RVAL, o.ty);
            }
            /* 复合赋值（语句位置，普通变量左值）：降级文本是 (la op= lb)，C 前端按 STORE(左值, BIN(op, 左值的值, 右值)) 降低——
             * 左值出现两次（存储目标、运算左操作数），与 desugar 的共享节点同型（n->r->l==n->l）；
             * 一次求值：两处出现共用 o 的节点；RHS 复用上面的 v/b（ir_value 已落值节点） */
            CType *ty;
            op = ir_bin_op(e->s, &kind);
            if (!kind || !strcmp(kind, "ICMP")) {
                ir_fail("该复合赋值运算符");
                return ir_make(-1, IRV_RVAL, o.ty);
            }
            a = ir_wrap_narrow(f, ir_value(f, &o), o.ty);
            b = ir_wrap_narrow(f, b, v.ty);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, o.ty);
            }
            if (o.ty && type_kind(o.ty) == TY_PTR) {
                /* test66 小批（同笔语句面）：指针 ± 整型的复合赋值——hir_bin 的
                 * ptr±int 已由 T0c-2 片 2b 收口（元素大小缩放），节点 ty = 指针形 */
                ty = o.ty;
            } else {
                ty = ir_arith_ty(o.ty, v.ty);
            }
            return ir_make(ir_store(f, &o, ir_node(f, kind, op, ir_type_tok(ty), -1, 0, a, b, -1)),
                IRV_RVAL, o.ty);
        }
        if (!e->s && !f->lc.stmt_pos) {
            /* W2.2-S9：值位置普通赋值 → H_BIN sub=-7（a=左值地址节点，b=右值，ty=左值类型）；
             * C++ 生产者镜像 C 前端 hr_lower 的普通赋值支。 */
            int a2;
            if (!(o.lv == IRV_LOCAL || o.lv == IRV_ADDR || o.lv == IRV_DEREF)) {
                ir_fail("值位置赋值的左值不可寻址");
                return ir_make(-1, IRV_RVAL, o.ty);
            }
            a2 = o.lv == IRV_LOCAL ? ir_use(f, &o) : o.id;
            return ir_make(ir_node(f, "BIN", "-7", ir_type_tok(o.ty), -1, 0, a2, b, -1),
                IRV_RVAL, o.ty);
        }
        return ir_make(ir_store(f, &o, b), IRV_RVAL, o.ty);
    case NK_COND: { /* 三目：BIN sub=-1（a=条件, b=则, c=否），三段各取值节点 */
        IrVal cv, tv, ev;
        CType *ty;
        int c;
        cv = ir_expr(f, e->a, 0);
        a = ir_value(f, &cv);
        tv = ir_expr(f, e->b, 0);
        b = ir_value(f, &tv);
        ev = ir_expr(f, e->c, 0);
        c = ir_value(f, &ev);
        if (IR_FAILED) {
            return ir_make(-1, IRV_RVAL, ity);
        }
        ty = ir_cond_ty(tv.ty, ev.ty);
        return ir_make(ir_node(f, "BIN", "-1", ir_type_tok(ty), -1, 0, a, b, c), IRV_RVAL, ty);
    }
    case NK_NAMEDCAST: { /* 强转：CONV(种类, 目标类型) */
        IrVal av;
        CType *to = e->ty;
        const char *ck;
        int a;
        if (e->dc_kind && e->dc_kind != 1) {
            /* X1-T2-a：dynamic_cast 经 __dc_N helper（镜像降级 C：站点注册
             * ti 链 → 调 `((T *)__dc_N(recv, dyn_ti))`；helper 函数体在
             * 自由函数后、main 前由 ir_dc_flush 统一发射）。 */
            return ir_dyncast(f, e, to ? to : ity);
        }
        av = ir_expr(f, e->a, 0);
        a = ir_value(f, &av);
        if (IR_FAILED || !to) {
            return ir_make(-1, IRV_RVAL, ity);
        }
        ck = ir_conv_kind(av.ty, to);
        if (!ck) {
            ir_fail("该强转的类型对");
            return ir_make(-1, IRV_RVAL, to);
        }
        return ir_make(ir_node(f, "CONV", ck, ir_type_tok(to), -1, 0, a, -1, -1), IRV_RVAL, to);
    }
    case NK_INCDEC: /* RFC-M4-03：值位置 ++/-- → H_INCDEC（a=左值地址、sub=1 前置/2 后置、
                     * u.slot=±1 步长——与语句位置 EVAL 同编码，取址面同 ir_expr_stmt） */
    {
        IrVal lv;
        int lvid;
        lv = ir_expr(f, e->a, 0);
        if (IR_FAILED) {
            return ir_make(-1, IRV_RVAL, ity);
        }
        if (lv.lv == IRV_LOCAL) {
            lvid = ir_use(f, &lv);
        } else if (lv.lv == IRV_ADDR) {
            lvid = lv.id;
        } else {
            ir_fail("++/-- 的左值不是可寻址存储");
            return ir_make(-1, IRV_RVAL, ity);
        }
        return ir_make(ir_node(f, "INCDEC", e->f1 ? "2" : "1",
                           ir_type_tok(lv.ty), e->s && !strcmp(e->s, "--") ? -1 : 1,
                           0, lvid, -1, -1),
            IRV_RVAL, lv.ty);
    }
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
        {
            IrVal av, bv;
            CType *ty = ity;
            int a_is0, b_is0;
            av = ir_expr(f, e->a, 0);
            a = ir_wrap_narrow(f, ir_value(f, &av), av.ty);
            bv = ir_expr(f, e->b, 0);
            b = ir_wrap_narrow(f, ir_value(f, &bv), bv.ty);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ity);
            }
            if (!strcmp(kind, "BIN") && strcmp(op, "AND") && strcmp(op, "OR")) {
                ty = ir_arith_ty(av.ty, bv.ty); /* ICMP 与 && / || 的结果恒 int */
            }
            /* X1-T2-a：ptr ==/!= 0 字面量——0 常量按指针型发出（装载器 T4
             * 两操作数同型；降级 C 的 NULL 比较同形：LW + 常量 0 + SUB/SLTIU）。 */
            a_is0 = ir_is_const(f, a) && f->nd[a].val == 0;
            b_is0 = ir_is_const(f, b) && f->nd[b].val == 0;
            if (!strcmp(kind, "ICMP") && ((av.ty && type_kind(av.ty) == TY_PTR && b_is0) || (bv.ty && type_kind(bv.ty) == TY_PTR && a_is0))) {
                int ptn = a_is0 ? a : b;
                CType *pty = a_is0 ? bv.ty : av.ty;
                f->nd[ptn].ty = lo_printf("ptr(%s)",
                    ir_type_tok(ctype_pointee(pty)));
            }
            return ir_make(ir_node(f, kind, op, ir_type_tok(ty), -1, 0, a, b, -1), IRV_RVAL, ty);
        }
    case NK_UN:
        if (!e->s) {
            ir_bug("一元运算缺算符");
        }
        if (!strcmp(e->s, "&")) {
            o = ir_expr(f, e->a, 0); /* 上转形（up_n>0）在 ir_expr 入口分支 */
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
        return ir_make(ir_node(f, "UN", op, ir_type_tok(v.ty), -1, 0, a, -1, -1), IRV_RVAL, v.ty);
    default:
        ir_fail("该表达式种类");
    }
    return ir_make(-1, IRV_RVAL, ity);
}

/* l_recv_expr：成员调用的接收者实参 */
/* 显式接收者的基子对象调整（X1-T2-b-1，镜像降级 recv_hop）：接收者静态类 → 目标类 owner
 * 的基路径含非零跳时返回 `&(recv->__base…)` / `&(recv.__base…)` 的地址节点（指针 / 引用
 * 接收者取值节点，对象接收者取基址）；零调整返回 -1，调用方沿用 ir_recv 的原形态。
 * X1-T2-b-2a：目标类由调用方给——普通成员调用 = 声明类（sig_owner），虚调用 = 持有槽的
 * 虚根（多基下两者可以是不同的子对象：D : VA, VB 的 fb，根 VB 在位 1、声明类是 D）。 */
static int ir_recv_hop_to(IrFn *f, Node *e, const char *owner) {
    const char *ocls = ir_cls_of(e->a);
    int path[S_MAX_BASEPATH];
    int n, base;
    IrVal o;

    if (!ocls || !owner || !strcmp(ocls, owner)) {
        return -1;
    }
    n = l_base_path(GS, ocls, owner, path, S_MAX_BASEPATH);
    if (n <= 0 || !sema_path_shifted(GS, ocls, path, n)) {
        return -1;
    }
    o = ir_expr(f, e->a, e->a->sty && ctype_is_ref(e->a->sty));
    if (IR_FAILED) {
        return -1;
    }
    /* 对象左值（成员对象 / 对象名）的 IrVal 是地址（IRV_ADDR，对象类型）——直接作基址；
     * ir_base 只对 IRV_LOCAL 的对象这么做，对 IRV_ADDR 会发 LOAD。 */
    base = (o.lv == IRV_ADDR && !ir_ptr_like(o.ty)) ? o.id : ir_base(f, &o);
    return ir_subobj(f, base, ocls, owner);
}

static int ir_recv_hop(IrFn *f, Node *e) {
    return ir_recv_hop_to(f, e, e->sig_owner);
}

static int ir_recv(IrFn *f, Node *o) {
    LowerCtx *c = &f->lc;
    IrVal v;
    int base;
    int path[S_MAX_BASEPATH];

    if (!o || o->k == NK_THIS) {
        /* X1-T1：基类方法的隐式接收者 = (Base*)this_ 零调上转——C 文本 l_this_recv 对
           recv_owner≠本类发显式 cast；CONV NONE 直通不产生指令，消费端慢路径 staging
           序与之同（裸 LOCAL 走 fast 直 ADDI，与 legacy 差一序——test09 红锁实证）。
           X1-T2-b-1：声明类在位 i>0 基 = `&this_->__base<i>`（MEMBER，无 CONV）。 */
        if (c->recv_owner && c->cls && strcmp(c->recv_owner, c->cls)) {
            int n = l_base_path(GS, c->cls, c->recv_owner, path, S_MAX_BASEPATH);
            if (n > 0 && sema_path_shifted(GS, c->cls, path, n)) {
                return ir_subobj(f, ir_this(f), c->cls, c->recv_owner);
            }
            return ir_node(f, "CONV", "NONE",
                lo_printf("ptr(%s)", ir_type_tok(ctype_class(c->recv_owner, 0))), -1, 0,
                ir_this(f), -1, -1);
        }
        return ir_this(f);
    }
    if (o->k == NK_ID) {
        if (o->ref_kind == RK_MEMBER) {
            ir_check_owner(c, o->owner);
            if (o->sty && type_kind(o->sty) == TY_PTR) {
                IrVal mv;

                base = ir_member_base(f, ir_this(f), c->cls, o->owner);
                if (IR_FAILED || base < 0) {
                    return -1;
                }
                /* 指针成员的接收者 = 成员的**值**（降级 `m(this_->p)`：LOAD(MEMBER)），不是成员地址。
                   DEF-X1-PMEMBER-RECV-01：此前返回 ir_member(...).id（IRV_ADDR 的地址节点），被调方拿到
                   的是 `&this_->p`——虚调用把指针值当 vptr（exit 0 对 20）、读成员读到别处；被调方不碰
                   this_ 时字节不同而 exit 碰巧对。显式对象形 `t.p->m()` 走下面的 NK_MEMBER 分支，一直是对的。 */
                mv = ir_member(f, base, o->owner, o->s, o->sty);
                return ir_value(f, &mv);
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
        /* 指针/引用成员的接收者 = 成员值（LOAD 包裹）——C 文本传成员本体
           （l_recv 的 l_expr(o, want_ref=…) 对两类都发存储名，C 语义按值装载；
           ir_member 恒回 IRV_ADDR，裸 .id 会把地址当 this_ 传——test57 红锁实证）。 */
        IrVal v = ir_expr(f, o, 0);
        return ir_value(f, &v);
    }
    v = ir_expr(f, o, 0);
    return ir_addr(f, &v);
}

static IrVal ir_dyncast(IrFn *f, Node *e, CType *to) {
    const char *cf;
    const char *src_cls, *root;
    char *hname;
    int recv, dyn, cnode, hv, k;
    IrVal rv, mv, sv;
    int i;
    CType *vtty;

    if (!to || !ctype_pointee(to)) {
        ir_fail("dynamic_cast 目标类型");
        return ir_make(-1, IRV_RVAL, to ? to : ctype_void());
    }
    cf = l_flat(ctype_name(ctype_pointee(to)));
    src_cls = (e->a->sty && ctype_pointee(e->a->sty))
        ? ctype_name(ctype_pointee(e->a->sty))
        : NULL;
    root = src_cls ? l_root_of(GS, src_cls) : NULL;
    hname = lo_printf("__dc_%d", ir_dc_next_seq());
    {
        const char *tis[16];
        const char *kcs[16]; /* 逐 ti 的类键：owner 形按「动态类 → 目标类」的基路径定（dc_result） */
        int nt = 0;
        for (i = 0; i < GS->nclasses; i++) {
            const char *k2 = GS->classes[i]->key;
            if (!strcmp(k2, ctype_name(ctype_pointee(to))) ||
                l_is_ancestor(GS, ctype_name(ctype_pointee(to)), k2)) {
                /* 定长表纪律：可接受集（目标 ∪ 派生类）超限硬拒收，不静默丢条
                 * （丢条 = 该派生类被误判为转换失败；降级 C 同处是 l_bug 硬报错） */
                if (nt >= 16) {
                    ir_fail("dynamic_cast 可接受集超限（目标类及其派生类 ≥16）");
                    return ir_make(-1, IRV_RVAL, to);
                }
                kcs[nt] = k2;
                tis[nt++] = lo_printf("%s_ti", l_flat(k2));
            }
        }
        /* X1-T2-b-2a：位 i>0 基指针下行经 __owner 回完整对象（降级 C 的 l_dc_flush owner 形）——
         * 是否需要、命中后返回什么由 ir_dc_flush 按逐 ti 类键镜像 */
        ir_dc_add(hname, tis, kcs, nt, src_cls, ctype_name(ctype_pointee(to)));
    }
    /* 源表达式只降一遍（镜像 l_expr(e->a) 的一次求值；C 文本里同一串出现两次）：
     * 第一实参 = 源指针值；dyn = ((struct R *)源)->__vtbl->__ti。 */
    rv = ir_expr(f, e->a, 0);
    recv = ir_value(f, &rv);
    if (IR_FAILED || !root) {
        return ir_make(-1, IRV_RVAL, to);
    }
    vtty = ctype_ptr(ctype_class(lo_printf("%s_v", root), 0));
    recv = ir_root_base(f, recv, src_cls, root);
    mv = ir_member_raw(f, recv, vtty, 0);
    dyn = ir_value(f, &mv);
    if (IR_FAILED) {
        return ir_make(-1, IRV_RVAL, to);
    }
    sv = ir_member_raw(f, dyn, ctype_ptr(ctype_char(0)), 0);
    k = ir_value(f, &sv);
    if (IR_FAILED) {
        return ir_make(-1, IRV_RVAL, to);
    }
    hv = ir_sym(f, hname, "ptr(void)");
    {
        int a2[2];
        a2[0] = recv;
        a2[1] = k;
        cnode = ir_call_node(f, "ptr(void)", hv, a2, 2);
    }
    if (IR_FAILED) {
        return ir_make(-1, IRV_RVAL, to);
    }
    return ir_make(cnode, IRV_RVAL, to);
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
            out[n0++] = ir_addr_arg(f, a, &v);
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
    int nargs = 0, callee, slot;
    const char *saved;
    CType *rt;

    if (e->k == NK_FREECALL && e->s && !strcmp(e->s, "typeid") && e->ti_class) {
        /* X1-T2-a：typeid——静态类名 → X_ti 全局地址（SYM 本体）；动态 →
         * recv 的 vptr→__ti 装载（镜像降级 C `X_ti` /
         * `((struct R *)recv)->__vtbl->__ti`，比较面 = 指针 ICMP）。
         * 动态的 vptr 走 MEMBER 形态（带 rwcopy）：降级 C 的基是 cast
         * 表达式，legacy 对表达式基先物化再 LW——虚调用才用直取形态。 */
        if (!e->ti_kind) {
            int tsym = ir_sym(f, lo_printf("%s_ti", l_flat(e->ti_class)),
                "ptr(char)");
            return ir_make(tsym, IRV_RVAL, ctype_ptr(ctype_char(0)));
        }
        if (!e->items) {
            ir_fail("typeid 缺接收者");
            return ir_make(-1, IRV_RVAL, ctype_void());
        }
        {
            const char *root = l_root_of(GS, e->ti_class);
            IrVal mv, sv;
            int recv, vptr, tisym;
            if (!root) {
                ir_fail("typeid 缺虚根");
                return ir_make(-1, IRV_RVAL, ctype_void());
            }
            recv = ir_recv(f, e->items);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ctype_void());
            }
            recv = ir_root_base(f, recv, ir_recv_cls(c, e->items), root);
            mv = ir_member_raw(f, recv,
                ctype_ptr(ctype_class(lo_printf("%s_v", root), 0)), 0);
            vptr = ir_value(f, &mv);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ctype_void());
            }
            sv = ir_member_raw(f, vptr, ctype_ptr(ctype_char(0)), 0);
            tisym = ir_value(f, &sv);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ctype_void());
            }
            return ir_make(tisym, IRV_RVAL, ctype_ptr(ctype_char(0)));
        }
    }
    if (!meth) {
        ir_bug("调用缺 sig 注记");
    }
    if (IR_FAILED) {
        return ir_make(-1, IRV_RVAL, ctype_void());
    }
    if (is_mc && FBIT(meth->f1, F_VIRTUAL)) {
        /* X1-T2-a：虚分派（单继承位 0）——vptr = *recv（直发 LOAD 不经
         * MEMBER：消费端 load_mem 直取常驻寄存器 `LW t0, 0(s6)`，与降级 C
         * `*(struct X_v **)recv` 同形；MEMBER 路径的 rwcopy 会多一条 ADDI）；
         * 槽走 MEMBER+LOAD（偏移进地址加算，与降级 C 的 ADDI+LW 同形）；
         * 然后 H_CALL sub=1 间接调用，接收者实参在前。
         * X1-T2-b-2a：接收者调整到**虚根**子对象（镜像 virtual_call 的 recv_hop(…, rn, root)）；
         * 降级文本里接收者写了两遍（vptr 基址 + 实参），子对象路径非平凡时各发一份节点。 */
        const char *root;
        int k, cnode, vbase;
        CType *rt;

        root = ir_vslot_root(e, meth, &k);
        if (!root || k < 0) {
            ir_fail("虚调用缺虚根或槽注记");
            return ir_make(-1, IRV_RVAL, ctype_void());
        }
        saved = c->recv_owner;
        c->recv_owner = e->sig_owner;
        { /* X1-T2-b-1：接收者到虚根的基路径（含间接基）；零调整沿用 ir_recv 原形态 */
            int hop = ir_recv_hop_to(f, e, root);

            args[nargs++] = hop >= 0 ? hop : ir_recv(f, e->a);
            /* 第二份（vptr 基址）：同一路径再发一遍节点——位 0 零调整的接收者是 LOCAL / FRAME，
             * 两处共用一个节点与降级 C 同字节；MEMBER 链共用会少一次地址加算。 */
            vbase = hop >= 0 ? ir_recv_hop_to(f, e, root) : args[0];
        }
        nargs = ir_args(f, e->items, args, nargs);
        c->recv_owner = saved;
        if (IR_FAILED) {
            return ir_make(-1, IRV_RVAL, ctype_void());
        }
        {
            IrVal vv, sv;
            int vptr;
            vv = ir_make(vbase, IRV_DEREF,
                ctype_ptr(ctype_class(lo_printf("%s_v", root), 0)));
            vptr = ir_value(f, &vv);
            if (IR_FAILED) {
                return ir_make(-1, IRV_RVAL, ctype_void());
            }
            sv = ir_member_raw(f, vptr, ctype_ptr(ctype_void()), 9 * (k + 1));
            slot = ir_value(f, &sv);
        }
        if (IR_FAILED) {
            return ir_make(-1, IRV_RVAL, ctype_void());
        }
        rt = e->sty ? e->sty : ctype_void();
        cnode = ir_call_node_ind(f, ir_type_tok(rt), slot, args, nargs);
        if (ctype_is_ref(rt) && !want_ref) {
            return ir_make(cnode, IRV_DEREF, ctype_pointee(rt));
        }
        return ir_make(cnode, IRV_RVAL, rt);
    }
    callee = ir_sym(f, meth->mname ? meth->mname : meth->s, "ptr(void)");
    if (is_mc && !FBIT(meth->f1, F_STATIC)) { /* 普通成员：接收者实参在前 */
        saved = c->recv_owner;
        c->recv_owner = e->sig_owner;
        { /* X1-T2-b-1：接收者到声明类的基路径（含间接基）；零调整沿用 ir_recv 原形态 */
            int hop = ir_recv_hop(f, e);
            args[nargs++] = hop >= 0 ? hop : ir_recv(f, e->a);
        }
        nargs = ir_args(f, e->items, args, nargs);
        c->recv_owner = saved;
    } else {
        nargs = ir_args(f, e->items, args, 0);
    }
    rt = e->sty ? e->sty : ctype_void();
    /* 聚合体 ABI 批 C 改形：聚合返回的调用放行（CALL 节点带聚合返回类型）——
       暂存缓冲由消费端 hirl_sret_walk 统一配槽；值的消费形态只有弃值（EVAL）
       与整块拷贝（COPY/COPYINIT），成员读取等形状由 hoist 先物化成临时量。 */
    callee = ir_call_node(f, ir_type_tok(rt), callee, args, nargs);
    if (ctype_is_ref(rt) && !want_ref) {
        return ir_make(callee, IRV_DEREF, ctype_pointee(rt)); /* deref_wrap：*(调用) */
    }
    return ir_make(callee, IRV_RVAL, rt);
}
