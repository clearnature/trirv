/* hir.c —— Typed-HIR 构造层（M3-06 / F2-a 第一批；契约见 hir.h）。
 *
 * 这一批只落「构造 + 分类」：节点分配器、构造器、转换判据与自检。降级（lower_*）
 * 与机械发射（emit_expr）在下一批接入；当前不改变任何既有产物路径。
 * 自举子集：纯 ISO C、无变长数组、无二元位运算；函数 ≤ 500 行。
 * 独立可编译：只依赖 wide.h / type.h / arena.h / hir.h。 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "wide.h"
#include "arena.h"
#include "type.h"
#include "hir.h"

struct HirCtx {
    TypeCtx *types;
    Arena pool;
    int next_label;
};

struct HirDiag {
    HirDiagSink emit;
    void *sink;
    int n;
};

HirCtx *hir_ctx_new(TypeCtx *types) {
    HirCtx *hc = calloc(1, sizeof *hc);
    if (!hc) return NULL;
    hc->types = types;
    hc->next_label = 1;
    arena_init(&hc->pool, 4096);
    return hc;
}

void hir_ctx_free(HirCtx *hc) {
    if (!hc) return;
    arena_destroy(&hc->pool);
    free(hc);
}

static HirNode *hir_new(HirCtx *hc, int op) {
    HirNode *n;
    if (!hc) return NULL;
    n = arena_alloc_zero(&hc->pool, sizeof *n);
    if (!n) return NULL;
    n->op = op;
    return n;
}

/* ---- 值节点 ---- */
HirNode *hir_const(HirCtx *hc, Type *ty, HirWord w) {
    HirNode *n = hir_new(hc, H_CONST);
    if (n) { n->ty = ty; n->u.w = w; }
    return n;
}

HirNode *hir_sym(HirCtx *hc, const char *name, HirWord addend) {
    HirNode *n = hir_new(hc, H_SYM);
    HirSym *s;
    if (!n) return NULL;
    s = arena_alloc_zero(&hc->pool, sizeof *s);
    if (!s) return NULL;
    s->name = name;
    s->addend = addend;
    n->u.symref = s;
    return n;
}

HirNode *hir_frame(HirCtx *hc, int slot) {
    HirNode *n = hir_new(hc, H_FRAME);
    if (n) n->u.slot = slot;
    return n;
}

HirNode *hir_bin(HirCtx *hc, int op, HirNode *a, HirNode *b) {
    HirNode *n = hir_new(hc, H_BIN);
    if (n) { n->sub = op; n->a = a; n->b = b; n->ty = a ? a->ty : NULL; }
    return n;
}

HirNode *hir_un(HirCtx *hc, int op, HirNode *a) {
    HirNode *n = hir_new(hc, H_UN);
    if (n) { n->sub = op; n->a = a; n->ty = a ? a->ty : NULL; }
    return n;
}

HirNode *hir_fbin(HirCtx *hc, int op, HirNode *a, HirNode *b) {
    HirNode *n = hir_new(hc, H_FBIN);
    if (n) { n->sub = op; n->a = a; n->b = b; n->ty = a ? a->ty : NULL; }
    return n;
}

/* is_float 非零：H_FCMP，否则 H_ICMP；结果类型由调用方在 ty 上给 int（这里不造类型）。 */
HirNode *hir_cmp(HirCtx *hc, int is_float, int op, HirNode *a, HirNode *b) {
    HirNode *n = hir_new(hc, is_float ? H_FCMP : H_ICMP);
    if (n) { n->sub = op; n->a = a; n->b = b; n->ty = NULL; }
    return n;
}

HirNode *hir_conv(HirCtx *hc, int conv, Type *to, HirNode *a) {
    HirNode *n = hir_new(hc, H_CONV);
    if (n) { n->sub = conv; n->ty = to; n->a = a; }
    return n;
}

HirNode *hir_load(HirCtx *hc, Type *obj_ty, unsigned quals, HirNode *addr) {
    HirNode *n = hir_new(hc, H_LOAD);
    if (n) { n->ty = obj_ty; n->quals = quals; n->a = addr; }
    return n;
}

HirNode *hir_call(HirCtx *hc, Type *fty, HirNode *callee, HirNode *sret_buf,
                  HirNode **args, int nargs) {
    HirNode *n = hir_new(hc, H_CALL);
    HirCall *c;
    if (!n) return NULL;
    c = arena_alloc_zero(&hc->pool, sizeof *c);
    if (!c) return NULL;
    c->fty = fty;
    c->sret_buf = sret_buf;
    c->nargs = nargs;
    if (nargs > 0 && args) {
        c->args = arena_alloc_zero(&hc->pool, (size_t)nargs * sizeof(HirNode *));
        if (!c->args) return NULL;
        memcpy(c->args, args, (size_t)nargs * sizeof(HirNode *));
    }
    n->a = callee;
    n->ty = fty ? type_ret(fty) : NULL;
    n->u.call = c;
    return n;
}

HirNode *hir_stmt(HirCtx *hc, int op, HirNode *a, HirNode *b, HirNode *c) {
    HirNode *n = hir_new(hc, op);
    if (n) { n->a = a; n->b = b; n->c = c; }
    return n;
}

int hir_slot_new(HirFunction *fn, Type *ty, int kind, int align) {
    HirSlot *ns;
    int n;
    if (!fn) return -1;
    n = fn->nslots;
    ns = realloc(fn->slots, (size_t)(n + 1) * sizeof(HirSlot));
    if (!ns) return -1;
    fn->slots = ns;
    ns[n].ty = ty;
    ns[n].kind = kind;
    ns[n].align = align;
    fn->nslots = n + 1;
    return n;
}

/* ---- 转换判据（契约要求的唯一入口；语义与 conv_narrow_const 同一张表）---- */
static int hir_is_float_kind(TypeKind k) {
    return k == TY_FLOAT || k == TY_DOUBLE || k == TY_LDOUBLE;
}

static int hir_is_int_kind(TypeKind k) {
    switch (k) {
    case TY_BOOL: case TY_TBOOL: case TY_CHAR: case TY_SCHAR: case TY_UCHAR:
    case TY_SHORT: case TY_USHORT: case TY_INT: case TY_UINT: case TY_LONG:
    case TY_ULONG: case TY_LLONG: case TY_ULLONG: case TY_BITINT:
    case TY_TINT: case TY_TINT2: case TY_ENUM:
        return 1;
    default:
        return 0;
    }
}

int hir_conv_classify(Type *from, Type *to, int ctx) {
    TypeKind fk, tk;
    int fs, ts;
    (void)ctx;
    if (!from || !to) return H_CONV_ILLEGAL;
    fk = type_kind(from);
    tk = type_kind(to);
    if (fk == TY_ERROR || tk == TY_ERROR || fk == TY_VOID || tk == TY_VOID) return H_CONV_ILLEGAL;
    if (fk == TY_ARRAY || fk == TY_FUNC || tk == TY_ARRAY || tk == TY_FUNC) return H_CONV_ILLEGAL;
    if (fk == TY_STRUCT || fk == TY_UNION || tk == TY_STRUCT || tk == TY_UNION) return H_CONV_ILLEGAL;
    if (fk == TY_COMPLEX || tk == TY_COMPLEX) return H_CONV_ILLEGAL;
    /* 指针之间：表示相同 */
    if (fk == TY_PTR && tk == TY_PTR) return H_CONV_NONE;
    /* 指针 ↔ 整数：只许显式强转（与 eval_cast 的默认路径一致） */
    if (fk == TY_PTR || tk == TY_PTR)
        return (fk == TY_PTR && tk != TY_PTR && hir_is_int_kind(tk) && ctx == H_CTX_CAST)
            || (tk == TY_PTR && fk != TY_PTR && hir_is_int_kind(fk) && ctx == H_CTX_CAST)
            ? H_CONV_PTRINT : H_CONV_ILLEGAL;
    if (!hir_is_float_kind(fk) && !hir_is_int_kind(fk)) return H_CONV_ILLEGAL;
    if (!hir_is_float_kind(tk) && !hir_is_int_kind(tk)) return H_CONV_ILLEGAL;
    /* 到 _Bool / __tbool：真值转换 */
    if (tk == TY_BOOL || tk == TY_TBOOL) return H_CONV_TRUTH;
    fs = hir_is_float_kind(fk);
    ts = hir_is_float_kind(tk);
    if (fs != ts) return fs ? H_CONV_F2I : H_CONV_I2F;
    if (fk == tk) return H_CONV_NONE;
    {
        unsigned sf = type_size(from), st = type_size(to);
        if (st < sf) return H_CONV_TRUNC;
        if (st > sf) return H_CONV_EXT;
    }
    return H_CONV_NONE;
}

/* ---- 类型关口：T1–T12（W2.4-F4 补齐 T6/T7/T8/T12；T11 帧槽校验在 cc/cc.c 独立实现）。
 * 判据（typed-hir.md §五）：
 *   T1 值节点 ty 非空且不是 TY_ERROR/TY_ARRAY/TY_FUNC（不完整聚合体拒绝）；void 只许是
 *      H_CALL 的结果类型（C 前端把它放在 H_S_EVAL 之下），其余值节点带 void 仍违规；
 *   T2 H_BIN 两操作数同为整数且同 kind（移位右操作数只需是整数；sub<0 是发射器私下标记不查）；
 *   T3 H_FBIN/H_FCMP 两操作数同为浮点；
 *   T4 H_ICMP 两操作数同型（整数或指针），结果类型为 int；
 *   T5 H_CONV 经 hir_conv_classify 判合法；sub==NONE 时分类结果必须是 NONE；
 *   T6 H_LOAD/H_S_STORE 地址为指针（H_S_STORE 的 H_LOCAL 槽左值按对象类型），对象取值类型与宽度合法；
 *   T7 H_CALL 签名已知时实参个数/类型逐项相符，变参额外实参须已做缺省实参提升；
 *   T8 H_CALL 聚合返回的 sret_buf 非空时须为 H_FRAME 且槽类型等于返回类型（装载器在 verify 后填缓冲）；
 *   T9 H_S_IF/H_S_LOOP/H_S_BRANCH 条件为整数标量；H_S_RETURN 与返回类型兼容；
 *   T10 标签定义唯一、引用可解析；
 *   T12 H_CONST 在 ty 值域内（整数 40-trit/char/tint2 边界，浮点为合法 TF40 raw）。 */
typedef struct HvCtx {
    const HirFunction *fn;
    HirDiag *dg;
    int bad;
    int labels[64];
    int nlab;
    int refs[64];
    int nref;
} HvCtx;

static void hv_bad(HvCtx *c, const char *msg) {
    c->bad++;
    if (c->dg) {
        c->dg->n++;
        if (c->dg->emit) c->dg->emit(c->dg->sink, msg);
    }
}

static int hv_val_ty_ok(Type *t) {
    TypeKind k;
    if (!t) return 0;
    k = type_kind(t);
    if (k == TY_ERROR || k == TY_ARRAY || k == TY_FUNC) return 0;
    if (k == TY_VOID) return 0;
    if (k == TY_STRUCT || k == TY_UNION) {
        TypeStruct *sd = type_struct_info(t);
        if (!sd || !sd->complete) return 0;
    }
    return 1;
}

/* T1 的唯一例外：结果类型为 void 的 H_CALL。typed-hir.md §五 的 T1 没有排除 void；
 * T0a 最小实现曾对一切值节点拒绝 void，T0b-1 接上真实模块后才发现 void 函数的调用
 * 全被拦（tests/cpp_ir_dual.py 的「BIN 结果 void」负例仍然必须被拒）。 */
static int hv_void_call_ok(const HirNode *n) {
    return n->op == H_CALL && n->ty && type_kind(n->ty) == TY_VOID;
}

static int hv_int_ty(Type *t) { return t && hir_is_int_kind(type_kind(t)); }

static int hv_ptr_arith_ty(Type *t) {   /* 同 cc.c:13157 hir_ptr_arith：参与算术要缩放的形态 */
    return t && (type_kind(t) == TY_PTR || type_kind(t) == TY_ARRAY);
}

/* T0c-2 片 2b 三分支镜像（cc.c hr_emit_ptrarith）：恰一侧指针/数组的 ±（缩放发）、
 * 指针/数组两侧的 -（元素差发）——装载器路径的 H_BIN 因此放行；其余形态仍走同型整数旧判。 */
static int hv_ptr_arith_pair(const HirNode *n) {
    int lp = n->a ? hv_ptr_arith_ty(n->a->ty) : 0;
    int rp = n->b ? hv_ptr_arith_ty(n->b->ty) : 0;
    if ((n->sub == H_OP_ADD || n->sub == H_OP_SUB) && (lp != rp)) return 1;
    if (n->sub == H_OP_SUB && lp && rp) return 1;
    return 0;
}

static int hv_same_int_pair(Type *a, Type *b) {
    return a && b && hir_is_int_kind(type_kind(a))
        && type_kind(a) == type_kind(b);
}

static int hv_same_float_pair(Type *a, Type *b) {
    return a && b && hir_is_float_kind(type_kind(a))
        && hir_is_float_kind(type_kind(b));
}

static int hv_same_any_pair(Type *a, Type *b) {
    return a && b && type_kind(a) == type_kind(b)
        && (hir_is_int_kind(type_kind(a)) || type_kind(a) == TY_PTR);
}

/* F4（W2.4）：T6/T7/T8/T12 判据助手。常量值以 HirWord 的 hi/lo（2^64 拆分）表示；
 * 目标字域：无符号 40-trit = 3^40-1，有符号 ±(3^40-1)/2；char 1 tryte = 243，__tint2 = 3^20。 */
static int hv_word_abs_le(const HirWord *w, unsigned long long hi, unsigned long long lo) {
    if (!w) return 0;
    if (w->hi < hi) return 1;
    return w->hi == hi && w->lo <= lo;
}
static int hv_word_u40_ok(const HirWord *w) {
    /* D-19c（D-19b 选 A）：3^40-1 在 host 64-bit / guest 63-bit 上常量物化序列不同；
     * 用公共域除法比较：x <= 3^40-1 当且仅当 x/3 < 3^39（3^39 < 2^62）。 */
    return w && !w->neg && w->hi == 0 && w->lo / 3 < 4052555153018976267ULL;
}
static int hv_word_s40_ok(const HirWord *w) {
    return w && hv_word_abs_le(w, 0ULL, 6078832729528464400ULL);
}
static int hv_const_ok(const HirNode *n) {
    Type *t = n->ty;
    const HirWord *w = &n->u.w;
    if (!t || !w) return 0;
    switch (type_kind(t)) {
    case TY_BOOL:
        return !w->neg && w->hi == 0 && w->lo <= 1;
    case TY_CHAR: case TY_UCHAR: case TY_TBOOL:
        return !w->neg && w->hi == 0 && w->lo <= 242;
    case TY_SCHAR:
        return hv_word_abs_le(w, 0, 121);
    case TY_TINT2:
        return hv_word_abs_le(w, 0, 1743392200ULL);
    case TY_TINT:
        return !w->neg && w->hi == 0 && w->lo <= 2;
    case TY_SHORT: case TY_USHORT: case TY_INT: case TY_UINT:
    case TY_LONG: case TY_ULONG: case TY_LLONG: case TY_ULLONG:
    case TY_ENUM:
        return (type_kind(t) == TY_USHORT || type_kind(t) == TY_UINT
                || type_kind(t) == TY_ULONG || type_kind(t) == TY_ULLONG)
            ? hv_word_u40_ok(w) : hv_word_s40_ok(w);
    case TY_FLOAT: case TY_DOUBLE: case TY_LDOUBLE:
        return hv_word_u40_ok(w);   /* 浮点常量存 TF40 raw（非负 40-trit 位型） */
    case TY_PTR:
        return !w->neg && w->hi == 0 && w->lo == 0;   /* HIR 指针常量只允许空指针 0 */
    case TY_BITINT:
        return hv_word_u40_ok(w) || hv_word_s40_ok(w);
    default:
        return 0;
    }
}
static int hv_ptr_to_ty_ok(Type *pt, Type *want) {
    Type *base;
    if (!pt || type_kind(pt) != TY_PTR) return 0;
    base = type_base(pt);
    if (!base || !hv_val_ty_ok(base)) return 0;
    if (!want || !hv_val_ty_ok(want)) return 0;
    /* H_LOAD 读取的是标量/字宽对象；聚合体整体搬运走 H_S_COPY。地址基类型允许
     * 指针 pun/基类首字段视图（X1 的 vptr 访问用 ptr(B) 载 ptr(A_v)），宽度由 ty 决定。 */
    if (type_kind(want) == TY_STRUCT || type_kind(want) == TY_UNION) return 0;
    return type_size(want) > 0;
}
static Type *hv_store_addr_ty(const HirNode *n) {
    if (!n || !n->a || !n->a->ty) return NULL;
    if (n->sub == 1)   /* sub=1：地址是解引用后的指针值（对象=Pointee） */
        return type_kind(n->a->ty) == TY_PTR ? type_base(n->a->ty) : NULL;
    if (n->a->op == H_LOCAL) return n->a->ty;   /* H_LOCAL 槽左值按对象类型记 */
    if (type_kind(n->a->ty) == TY_PTR) return type_base(n->a->ty);
    return NULL;
}
static int hv_store_value_ok(Type *obj, const HirNode *b) {
    TypeKind ok, bk;
    if (!obj || !b || !b->ty || !hv_val_ty_ok(b->ty)) return 0;
    ok = type_kind(obj);
    bk = type_kind(b->ty);
    if (ok == TY_PTR) {
        if (bk == TY_PTR) return 1;   /* 指针同宽；void* 与对象指针隐式互换 */
        /* HIR 生产者不物化 int 0 → 指针的空指针转换；零整数常量放行 */
        return b->op == H_CONST && hir_is_int_kind(bk)
            && !b->u.w.neg && b->u.w.hi == 0 && b->u.w.lo == 0;
    }
    if (bk == TY_PTR)
        return hir_is_int_kind(ok) && type_size(obj) == type_size(b->ty);   /* 逻辑结果/指针字存进整型槽（同宽） */
    if (hir_is_int_kind(ok) && hir_is_int_kind(bk)) return 1;       /* char/short/int 存储按槽宽窄化 */
    if (hir_is_float_kind(ok) && hir_is_float_kind(bk)) return 1;
    return type_compatible(obj, b->ty);
}
static int hv_promoted_ty(Type *t) {
    if (!t) return 0;
    switch (type_kind(t)) {
    case TY_BOOL: case TY_TBOOL: case TY_CHAR: case TY_SCHAR: case TY_UCHAR:
    case TY_SHORT: case TY_USHORT: case TY_ENUM:
        return 0;   /* 变参额外实参须已做缺省实参提升 */
    default:
        return 1;
    }
}
static void hv_call_check(const HirNode *n, HvCtx *c) {
    HirCall *call = n->u.call;
    Type *rt;
    int i, np, va;
    if (!call) {
        hv_bad(c, "T7 H_CALL 缺 call 信息");
        return;
    }
    rt = call->fty ? type_ret(call->fty) : n->ty;
    if (call->fty) {
        if (type_kind(call->fty) != TY_FUNC) {
            hv_bad(c, "T7 H_CALL fty 不是函数类型");
        } else {
            np = type_nparams(call->fty);
            va = type_variadic(call->fty);
            if (call->nargs < 0 || call->nargs < np || (!va && call->nargs != np))
                hv_bad(c, "T7 H_CALL 实参个数与签名不符");
            else {
                for (i = 0; i < call->nargs; i++) {
                    Type *at = (call->args && call->args[i]) ? call->args[i]->ty : NULL;
                    if (i < np) {
                        Type *pt = type_param(call->fty, i);
                        if (!at || !pt || !type_compatible(at, pt))
                            hv_bad(c, "T7 H_CALL 实参类型与形参不符");
                    } else if (!hv_promoted_ty(at)) {
                        hv_bad(c, "T7 H_CALL 变参额外实参未做缺省提升");
                    }
                }
            }
        }
    }
    if (call->sret_buf) {
        int isrec = rt && (type_kind(rt) == TY_STRUCT || type_kind(rt) == TY_UNION);
        HirNode *sb = call->sret_buf;
        if (!isrec) {
            hv_bad(c, "T8 H_CALL 非聚合返回不得带 sret_buf");
        } else if (sb->op != H_FRAME) {
            hv_bad(c, "T8 H_CALL sret_buf 须为 H_FRAME");
        } else if (!c->fn || sb->u.slot < 0 || sb->u.slot >= c->fn->nslots) {
            hv_bad(c, "T8 H_CALL sret_buf 槽号越界");
        } else if (!c->fn->slots[sb->u.slot].ty
                   || !type_compatible(c->fn->slots[sb->u.slot].ty, rt)) {
            hv_bad(c, "T8 H_CALL sret_buf 槽类型与返回类型不符");
        }
    }
}

static void hv_walk(const HirNode *n, HvCtx *c, int depth) {
    int op;
    if (!n) return;
    if (depth > 512) {
        hv_bad(c, "T0 节点深度超限");
        return;
    }
    op = n->op;
    if (op < H_STMT_BASE) {
        if (op == H_NONE) hv_bad(c, "T1 值节点 H_NONE");
        else if (!hv_val_ty_ok(n->ty) && !hv_void_call_ok(n)) hv_bad(c, "T1 值节点 ty 缺失或类型非法");
        if (op == H_BIN && n->sub == -2) {
            if (!n->a || n->b || n->c)
                hv_bad(c, "T1 H_BIN sub=-2 须只带 a");
            else if (!n->ty || type_kind(n->ty) != TY_PTR || !n->a->ty
                     || type_kind(n->a->ty) != TY_PTR)
                hv_bad(c, "T1 H_BIN sub=-2 源与结果须为指针");
        } else if (op == H_BIN && n->sub >= 0) {
            if (n->sub == H_OP_SHL || n->sub == H_OP_SHR) {
                if (!n->a || !n->b || !hv_int_ty(n->a->ty) || !hv_int_ty(n->b->ty))
                    hv_bad(c, "T2 移位两操作数须为整数");
        } else if (!n->a || !n->b
                   || (!hv_ptr_arith_pair(n) && !hv_same_int_pair(n->a->ty, n->b->ty))) {
            hv_bad(c, "T2 H_BIN 两操作数须同型整数");
        }
        } else if (op == H_FBIN || op == H_FCMP) {
            if (!n->a || !n->b || !hv_same_float_pair(n->a->ty, n->b->ty))
                hv_bad(c, "T3 浮点二元两操作数须同为浮点");
        } else if (op == H_ICMP) {
            if (!n->a || !n->b || !hv_same_any_pair(n->a->ty, n->b->ty))
                hv_bad(c, "T4 H_ICMP 两操作数须同型（整数或指针）");
            if (!n->ty || type_kind(n->ty) != TY_INT)
                hv_bad(c, "T4 H_ICMP 结果类型须为 int");
        } else if (op == H_CONV) {
            int ck;
            if (n->sub < H_CONV_NONE || n->sub > H_CONV_PTRINT)
                hv_bad(c, "T5 H_CONV 转换种类越界");
            ck = hir_conv_classify(n->a ? n->a->ty : NULL, n->ty, H_CTX_CAST);
            if (ck == H_CONV_ILLEGAL)
                hv_bad(c, "T5 H_CONV 转换对不合法");
            else if (n->sub == H_CONV_NONE && ck != H_CONV_NONE)
                hv_bad(c, "T5 H_CONV sub=NONE 但表示不同");
        } else if (op == H_LOAD) {
            if (!n->a || !hv_ptr_to_ty_ok(n->a->ty, n->ty))
                hv_bad(c, "T6 H_LOAD 地址须为指针且指向类型/宽度合法");
        } else if (op == H_CALL) {
            hv_call_check(n, c);
        } else if (op == H_CONST) {
            if (!hv_const_ok(n)) hv_bad(c, "T12 常量不在 ty 值域内");
        } else if (op == H_INCDEC) {
            /* RFC-M4-03：值位置 ++/--——左值须为可寻址地址形态，前/后置与步长越域即拒 */
            if (!n->a || (n->a->op != H_LOCAL && n->a->op != H_SYM && n->a->op != H_MEMBER))
                hv_bad(c, "T1 H_INCDEC 左值须为可寻址地址形态");
            if (n->sub != 1 && n->sub != 2)
                hv_bad(c, "T1 H_INCDEC sub 越界（1 前置 / 2 后置）");
            if (n->u.slot != 1 && n->u.slot != -1)
                hv_bad(c, "T1 H_INCDEC 步长越界（±1）");
        } else if (op == H_BIN && (n->sub == -3 || n->sub == -4
                                     || (n->sub <= -105 && n->sub >= -112))) {
            /* test66 小批：值位置复合赋值——a/b 必有、ty=左值对象类型、
             * u.slot = __cmpd 槽（1 基；var 左值 = 0）越域即拒 */
            if (!n->a || !n->b)
                hv_bad(c, "T1 值位置复合赋值 a/b 缺失");
            else if (!n->ty)
                hv_bad(c, "T1 值位置复合赋值 ty 缺失");
            else if (n->u.slot < 0)
                hv_bad(c, "T1 值位置复合赋值 __cmpd 槽越界");
        }
        hv_walk(n->a, c, depth + 1);
        hv_walk(n->b, c, depth + 1);
        if (op == H_BIN && n->sub == -1) hv_walk(n->c, c, depth + 1);
        if (op == H_CALL && n->u.call) {
            HirCall *call = n->u.call;
            int i;
            hv_walk(call->sret_buf, c, depth + 1);
            for (i = 0; i < call->nargs; i++)
                hv_walk(call->args[i], c, depth + 1);
        }
        return;
    }
    switch (op) {
    case H_S_IF:
    case H_S_LOOP:
        if (n->a && !hv_int_ty(n->a->ty)) hv_bad(c, "T9 条件须为整数标量");
        break;
    case H_S_BRANCH:
        if (n->a && !hv_int_ty(n->a->ty)) hv_bad(c, "T9 条件须为整数标量");
        if (c->nref < 64) c->refs[c->nref++] = n->u.label;
        else hv_bad(c, "T10 标签引用表溢出");
        break;
    case H_S_SWITCH:
        if (n->a && !hv_int_ty(n->a->ty)) hv_bad(c, "T9 switch 控制表达式须为整数");
        break;
    case H_S_RETURN:
        if (c->fn && c->fn->fty) {
            Type *rt = type_ret(c->fn->fty);
            if (n->a) {
                if (rt && type_kind(rt) == TY_VOID)
                    hv_bad(c, "T9 void 函数不得返回值");
                else if (rt && !type_compatible(n->a->ty, rt))
                    hv_bad(c, "T9 return 表达式类型与返回类型不符");
            }
        }
        break;
    case H_S_STORE: {
        Type *obj = hv_store_addr_ty(n);
        if (!obj || !hv_val_ty_ok(obj) || type_size(obj) == 0)
            hv_bad(c, "T6 H_S_STORE 地址须为指针且对象类型可取值");
        else {
            if (!hv_store_value_ok(obj, n->b))
                hv_bad(c, "T6 H_S_STORE 值类型与地址对象类型不符");
            if (n->ty && !type_compatible(n->ty, obj))
                hv_bad(c, "T6 H_S_STORE ty 与地址对象类型不符");
        }
        break;
    }
    case H_S_LABEL: {
        int i, dup = 0;
        for (i = 0; i < c->nlab; i++)
            if (c->labels[i] == n->u.label) dup = 1;
        if (dup) hv_bad(c, "T10 标签重复定义");
        else if (c->nlab < 64) c->labels[c->nlab++] = n->u.label;
        else hv_bad(c, "T10 标签表溢出");
        break;
    }
    case H_S_JUMP:
        if (c->nref < 64) c->refs[c->nref++] = n->u.label;
        else hv_bad(c, "T10 标签引用表溢出");
        break;
    default:
        break;
    }
    hv_walk(n->a, c, depth + 1);
    hv_walk(n->b, c, depth + 1);
    hv_walk(n->c, c, depth + 1);
}

void hir_diag_init(HirDiag *dg, HirDiagSink emit, void *sink) {
    if (!dg) return;
    dg->emit = emit;
    dg->sink = sink;
    dg->n = 0;
}

int hir_verify(const HirFunction *fn, HirDiag *dg) {
    HvCtx c;
    int i, j;
    if (!fn) {
        if (dg && dg->emit) dg->emit(dg->sink, "hir_verify: 空函数");
        return 1;
    }
    c.fn = fn;
    c.dg = dg;
    c.bad = 0;
    c.nlab = 0;
    c.nref = 0;
    hv_walk(fn->body, &c, 0);
    for (i = 0; i < c.nref; i++) {
        int found = 0;
        for (j = 0; j < c.nlab; j++)
            if (c.labels[j] == c.refs[i]) found = 1;
        if (!found) {
            hv_bad(&c, "T10 标签引用未定义");
            break;
        }
    }
    return c.bad;
}

/* 自检只在 -DTRV_HIR_SELFTEST 的构建里编入（默认构建不带这段源码：堆探针实测省 888,534 tryte，
 * 见 docs/arch/m3-06-heap-account.md；能力由 tests/hir_selftest.py 用带宏的构建验证）。 */
#ifdef TRV_HIR_SELFTEST
/* ---- 自检：构造器与判据的形态检查（TRV_HIR_SELFTEST=1）---- */
static int hpass = 0, hfail = 0;
#define HCHECK(c, t) do { if (c) { hpass++; } else { hfail++; printf("HST_FAIL %s\n", t); } } while (0)

int hir_selftest(void) {
    TypeCtx *ty = type_ctx_new(NULL);
    HirCtx *hc = hir_ctx_new(ty);
    Type *it, *db, *bo, *pt, *ch;
    HirNode *one, *x, *sum, *cnv, *ld, *st, *cmp, *sym;
    HirWord w;
    HCHECK(ty != NULL && hc != NULL, "ctx");
    if (!ty || !hc) return 1;
    it = type_basic(ty, TY_INT);
    ch = type_basic(ty, TY_CHAR);
    db = type_basic(ty, TY_DOUBLE);
    bo = type_basic(ty, TY_BOOL);
    pt = type_ptr(ty, it, 0);
    memset(&w, 0, sizeof w);
    w.lo = 1;
    one = hir_const(hc, it, w);
    x = hir_frame(hc, 0);
    x->ty = it;
    sum = hir_bin(hc, H_OP_ADD, x, one);
    cnv = hir_conv(hc, H_CONV_I2F, db, sum);
    ld = hir_load(hc, it, 0, x);
    st = hir_stmt(hc, H_S_STORE, x, sum, NULL);
    cmp = hir_cmp(hc, 0, H_CMP_EQ, x, one);
    sym = hir_sym(hc, "g", w);
    HCHECK(one && one->op == H_CONST && one->u.w.lo == 1, "const");
    HCHECK(sum && sum->op == H_BIN && sum->a == x && sum->b == one && sum->ty == it, "bin");
    HCHECK(cnv && cnv->op == H_CONV && cnv->sub == H_CONV_I2F && cnv->ty == db, "conv-node");
    HCHECK(ld && ld->op == H_LOAD && ld->ty == it && ld->a == x, "load");
    HCHECK(st && st->op == H_S_STORE && st->a == x && st->b == sum, "stmt");
    HCHECK(cmp && cmp->op == H_ICMP && cmp->sub == H_CMP_EQ, "cmp");
    HCHECK(sym && sym->op == H_SYM && sym->u.symref && !strcmp(sym->u.symref->name, "g"), "sym");

    HCHECK(hir_conv_classify(it, it, H_CTX_CAST) == H_CONV_NONE, "c-none");
    HCHECK(hir_conv_classify(it, db, H_CTX_CAST) == H_CONV_I2F, "c-i2f");
    HCHECK(hir_conv_classify(db, it, H_CTX_CAST) == H_CONV_F2I, "c-f2i");
    HCHECK(hir_conv_classify(db, bo, H_CTX_COND) == H_CONV_TRUTH, "c-truth");
    HCHECK(hir_conv_classify(it, ch, H_CTX_CAST) == H_CONV_TRUNC, "c-trunc");
    HCHECK(hir_conv_classify(ch, it, H_CTX_CAST) == H_CONV_EXT, "c-ext");
    HCHECK(hir_conv_classify(it, pt, H_CTX_CAST) == H_CONV_PTRINT, "c-ptrint");
    HCHECK(hir_conv_classify(it, pt, H_CTX_INIT) == H_CONV_ILLEGAL, "c-ptr-illegal");
    HCHECK(hir_conv_classify(pt, it, H_CTX_CAST) == H_CONV_PTRINT, "c-ptrint2");

    hir_ctx_free(hc);
    type_ctx_free(ty);
    printf("hir 自检：%d PASS / %d FAIL\n", hpass, hfail);
    return hfail ? 1 : 0;
}

#endif /* TRV_HIR_SELFTEST */
