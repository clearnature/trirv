/* P1: 规范化类型 ADT 的最小实现。
 * 目标是先固定 rep/layout/兼容规则，再由 trirv_cc 的解析器/代码生成
 * 逐步迁移；本文件不依赖 lexer，可独立单元测试。 */
#include "trirv_type.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Type {
    TypeKind kind;
    unsigned quals;
    unsigned size;
    unsigned align;

    Type *base;            /* ptr / array / complex / bitfield */
    long long array_len;   /* -1 = VLA */
    int is_vla;

    Type *ret;             /* function */
    Type **params;
    int nparams;
    int variadic;

    TypeStruct *sdef;      /* struct/union */

    int bit_width;         /* _BitInt */
    int bit_signed;
    int bf_pos;
    int bf_size;

    Type *clazz;           /* TY_MEMPTR：所属类（M1 ②） */

    Type *next;            /* interning chain */
};

/* 类型上下文（M1 ③：接 Arena）。类型节点与元数据都从持久池 pool 取——自有的 own，或调用方
 * 绑定的池；草稿池 scratch 自有，放声明符解析的中间表与字符串解析的工作副本。Arena 没有
 * 单对象释放：工厂里结构相同的候选用「标记—回退」整段收回，其余分配与上下文（绑定时与池）
 * 同寿。type_to_string 的结果是输出而不是上下文状态，仍由调用方 free。 */
struct TypeCtx {
    Type *head;
    Arena *pool;
    Arena own;
    Arena scratch;
    int owns;
};

/* 毒化类型单例（M1 ②）：静态只读存储，不属于任何 TypeCtx——next 恒 NULL、不进驻留链，
 * type_ctx_free 不碰它。字段按位置全部列出：Type 增删字段时这里必须跟着改（漏项 =
 * -Wmissing-field-initializers，实现标准锁的第 1 列会拦）。 */
static const Type trirv_type_error = {
    TY_ERROR, 0, 0, 1, NULL, 0, 0, NULL, NULL, 0, 0, NULL, 0, 0, 0, 0, NULL, NULL
};
Type *const kTypeError = (Type *)&trirv_type_error;

/* 类元数据（M1 ②）：基类表（类型 + 子对象偏移）、虚表槽名序列（声明序）、非平凡析构标志。
 * 挂在 TypeStruct 上，对外不透明。 */
typedef struct TypeSuper {
    Type *type;
    unsigned offset;
} TypeSuper;

struct TypeClass {
    TypeSuper *supers;
    int nsupers, supers_cap;
    char **vslots;
    int nvslots, vslots_cap;
    int ntrivial_dtor;
};

static int is_int_kind(TypeKind k)
{
    return k == TY_BOOL || k == TY_CHAR || k == TY_SCHAR || k == TY_UCHAR
        || k == TY_SHORT || k == TY_USHORT || k == TY_INT || k == TY_UINT
        || k == TY_LONG || k == TY_ULONG || k == TY_LLONG
        || k == TY_ULLONG || k == TY_ENUM || k == TY_TINT
        || k == TY_TINT2 || k == TY_TBOOL;
}

static int is_float_kind(TypeKind k)
{
    return k == TY_FLOAT || k == TY_DOUBLE || k == TY_LDOUBLE;
}

static int is_record(Type *t)
{
    return t && (t->kind == TY_STRUCT || t->kind == TY_UNION);
}

static unsigned align_up(unsigned x, unsigned a)
{
    return (x + a - 1) / a * a;
}

static int type_same(Type *a, Type *b);

Type *type_error(void) { return kTypeError; }
int type_is_error(Type *t) { return t && t->kind == TY_ERROR; }

TypeCtx *type_ctx_new(Arena *persistent)
{
    TypeCtx *ctx = calloc(1, sizeof(TypeCtx));
    if (!ctx)
        return NULL;
    if (persistent) {
        ctx->pool = persistent;           /* 绑定：类型节点随调用方的池存活，由池的主人销毁 */
    } else {
        arena_init(&ctx->own, 0);         /* 自有：type_ctx_free 时整池销毁 */
        ctx->pool = &ctx->own;
        ctx->owns = 1;
    }
    arena_init(&ctx->scratch, 0);
    return ctx;
}

void type_ctx_free(TypeCtx *ctx)
{
    if (!ctx)
        return;
    if (ctx->owns)
        arena_destroy(&ctx->own);
    arena_destroy(&ctx->scratch);
    free(ctx);
}

static void *talloc(TypeCtx *ctx, size_t n)
{
    return arena_alloc_zero(ctx->pool, n);
}

/* 候选 cand 及其载荷是在标记 m 之后从持久池里取的：与已有类型结构相同 → 回退到 m（候选
 * 整段作废，池不增长），返回已有类型；否则挂上链返回候选。调用方保证 m 之后只给这一个
 * 候选分配过东西。 */
static Type *intern(TypeCtx *ctx, Type *cand, ArenaMark m)
{
    Type *t;
    for (t = ctx->head; t; t = t->next) {
        if (type_same(t, cand)) {
            arena_rewind(ctx->pool, m);
            return t;
        }
    }
    cand->next = ctx->head;
    ctx->head = cand;
    return cand;
}

Type *type_basic(TypeCtx *ctx, TypeKind kind)
{
    ArenaMark m;
    Type *t;
    if (!ctx || !(is_int_kind(kind) || is_float_kind(kind)
                  || kind == TY_VOID))
        return NULL;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = kind;
    if (kind == TY_CHAR || kind == TY_SCHAR || kind == TY_UCHAR
        || kind == TY_BOOL || kind == TY_TBOOL) {
        t->size = 1;
        t->align = 1;
    } else if (kind == TY_TINT2) {
        t->size = 4;
        t->align = 4;
    } else if (kind == TY_VOID) {
        t->size = 1;
        t->align = 1;
    } else {
        t->size = 9;
        t->align = 9;
    }
    return intern(ctx, t, m);
}

Type *type_ptr(TypeCtx *ctx, Type *base, unsigned quals)
{
    ArenaMark m;
    Type *t;
    if (!ctx || !base)
        return NULL;
    if (type_is_error(base))
        return kTypeError;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = TY_PTR;
    t->quals = quals;
    t->base = base;
    t->size = 9;
    t->align = 9;
    return intern(ctx, t, m);
}

Type *type_array(TypeCtx *ctx, Type *base, long long len, int vla)
{
    ArenaMark m;
    Type *t;
    if (!ctx || !base)
        return NULL;
    if (type_is_error(base))
        return kTypeError;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = TY_ARRAY;
    t->base = base;
    t->array_len = len;
    t->is_vla = vla != 0;
    t->align = base->align ? base->align : 1;
    if (t->is_vla || len <= 0)
        t->size = 0;
    else
        t->size = (unsigned)((long long)base->size * len);
    return intern(ctx, t, m);
}

Type *type_func(TypeCtx *ctx, Type *ret, Type **params, int nparams,
                int variadic)
{
    ArenaMark m;
    Type *t;
    int i;
    if (!ctx || !ret || nparams < 0)
        return NULL;
    if (nparams > 0 && !params)
        return NULL;
    if (type_is_error(ret))
        return kTypeError;
    for (i = 0; i < nparams; i++)
        if (type_is_error(params[i]))
            return kTypeError;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = TY_FUNC;
    t->ret = ret;
    t->nparams = nparams;
    t->variadic = variadic != 0;
    t->size = 0;
    t->align = 1;
    if (nparams) {
        t->params = talloc(ctx, (size_t)nparams * sizeof(Type *));
        if (!t->params)
            return NULL;
        for (i = 0; i < nparams; i++)
            t->params[i] = params[i];
    }
    return intern(ctx, t, m);
}

static int field_cmp(const TypeField *a, const TypeField *b)
{
    if (a->bit_pos != b->bit_pos || a->bit_size != b->bit_size)
        return 0;
    return type_same(a->type, b->type);
}

static int struct_fields_same(TypeStruct *a, TypeStruct *b)
{
    int i;
    if (!a || !b || a->nfields != b->nfields
        || a->complete != b->complete)
        return 0;
    for (i = 0; i < a->nfields; i++)
        if (!field_cmp(&a->fields[i], &b->fields[i]))
            return 0;
    return 1;
}

static void layout_struct(Type *t)
{
    TypeStruct *sd = t->sdef;
    unsigned off = 0, maxsz = 0, align = 9;
    int i;
    if (!sd || !sd->complete) {
        t->size = 0;
        t->align = 9;
        return;
    }
    for (i = 0; i < sd->nfields; i++) {
        Type *ft = sd->fields[i].type;
        if (ft && ft->align > align)
            align = ft->align;
    }
    for (i = 0; i < sd->nfields; i++) {
        Type *ft = sd->fields[i].type;
        unsigned a, sz;
        if (!ft)
            continue;
        /* TriRV 结构体 ABI：默认成员 9 对齐；__tint2 是 4 对齐档。
           char 的自然 1 对齐不直接用于成员放置。 */
        a = ft->kind == TY_TINT2 ? 4 : 9;
        sz = ft->size ? ft->size : 9;
        if (t->kind == TY_UNION) {
            sd->fields[i].offset = 0;
            if (sz > maxsz)
                maxsz = sz;
        } else if (ft->kind == TY_BITFIELD) {
            sd->fields[i].offset = off;
            sd->fields[i].bit_pos = ft->bf_pos;
            sd->fields[i].bit_size = ft->bf_size;
        } else {
            off = align_up(off, a);
            sd->fields[i].offset = off;
            off += sz;
        }
    }
    if (t->kind == TY_UNION)
        off = maxsz;
    if (sd->nfields && off < 9)
        off = 9;
    t->align = align;
    t->size = align_up(off, align);
}

Type *type_struct(TypeCtx *ctx, const char *tag, int is_union,
                  TypeField *fields, int nfields, int complete)
{
    ArenaMark m;
    Type *t;
    TypeStruct *sd;
    int i;
    if (!ctx || nfields < 0)
        return NULL;
    for (i = 0; i < nfields; i++)
        if (fields[i].type && type_is_error(fields[i].type))
            return kTypeError;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    sd = talloc(ctx, sizeof(*sd));
    if (!sd)
        return NULL;
    sd->tag = tag ? arena_strdup(ctx->pool, tag) : NULL;
    if (tag && !sd->tag)
        return NULL;
    sd->nfields = nfields;
    sd->complete = complete != 0;
    if (nfields) {
        sd->fields = talloc(ctx, (size_t)nfields * sizeof(TypeField));
        if (!sd->fields)
            return NULL;
        for (i = 0; i < nfields; i++)
            sd->fields[i] = fields[i];
    }
    t->kind = is_union ? TY_UNION : TY_STRUCT;
    t->sdef = sd;
    layout_struct(t);
    return intern(ctx, t, m);
}

Type *type_struct_incomplete(TypeCtx *ctx, const char *tag, int is_union)
{
    return type_struct(ctx, tag, is_union, NULL, 0, 0);
}

int type_struct_complete(TypeCtx *ctx, Type *t, TypeField *fields, int nfields)
{
    TypeStruct *sd;
    int i;
    if (!ctx || !t || !(t->kind == TY_STRUCT || t->kind == TY_UNION)
        || !t->sdef || nfields < 0)
        return 0;
    sd = t->sdef;
    sd->fields = NULL;                /* 旧字段表留在池里（补全只发生一次） */
    sd->nfields = nfields;
    sd->complete = 1;
    if (nfields) {
        sd->fields = talloc(ctx, (size_t)nfields * sizeof(TypeField));
        if (!sd->fields)
            return 0;
        for (i = 0; i < nfields; i++)
            sd->fields[i] = fields[i];
    }
    layout_struct(t);
    return 1;
}

/* ---- M1 ②：类 / 基类 / 虚表元数据 ----
 * 只有经 type_class_set 标成类的 struct/union 才有元数据；挂在类型定义（TypeStruct）上，
 * 所以带限定的类型副本共享同一份。不进 type_same / type_compatible / type_struct_same。 */

static TypeClass *class_of(Type *t)
{
    return is_record(t) && t->sdef ? t->sdef->cls : NULL;
}

int type_class_set(TypeCtx *ctx, Type *t)
{
    if (!ctx || !is_record(t) || !t->sdef)
        return 0;
    if (!t->sdef->cls) {
        t->sdef->cls = talloc(ctx, sizeof(TypeClass));
        if (!t->sdef->cls)
            return 0;
    }
    return 1;
}

int type_is_class(Type *t)
{
    return class_of(t) != NULL;
}

TypeClass *type_class_info(Type *t)
{
    return class_of(t);
}

int type_vslot_find(Type *t, const char *name)
{
    TypeClass *c = class_of(t);
    int i;
    if (!c || !name)
        return -1;
    for (i = 0; i < c->nvslots; i++)
        if (!strcmp(c->vslots[i], name))
            return i;
    return -1;
}

int type_vslot_add(TypeCtx *ctx, Type *t, const char *name)
{
    TypeClass *c = class_of(t);
    if (!ctx || !c || !name || type_vslot_find(t, name) >= 0)
        return -1;
    if (c->nvslots >= c->vslots_cap) {      /* 成倍取新表、拷贝旧表，旧表留在池里 */
        int cap = c->vslots_cap ? c->vslots_cap * 2 : 8;
        char **n = talloc(ctx, (size_t)cap * sizeof(char *));
        if (!n)
            return -1;
        if (c->nvslots)
            memcpy(n, c->vslots, (size_t)c->nvslots * sizeof(char *));
        c->vslots = n;
        c->vslots_cap = cap;
    }
    c->vslots[c->nvslots] = arena_strdup(ctx->pool, name);
    if (!c->vslots[c->nvslots])
        return -1;
    return c->nvslots++;
}

int type_vslot_count(Type *t)
{
    TypeClass *c = class_of(t);
    return c ? c->nvslots : 0;
}

const char *type_vslot_name(Type *t, int index)
{
    TypeClass *c = class_of(t);
    if (!c || index < 0 || index >= c->nvslots)
        return NULL;
    return c->vslots[index];
}

int type_super_add(TypeCtx *ctx, Type *t, Type *base, unsigned offset)
{
    TypeClass *c = class_of(t);
    if (!ctx || !c || !is_record(base) || !base->sdef || type_is_error(base))
        return -1;
    if (c->nsupers >= c->supers_cap) {
        int cap = c->supers_cap ? c->supers_cap * 2 : 4;
        TypeSuper *n = talloc(ctx, (size_t)cap * sizeof(TypeSuper));
        if (!n)
            return -1;
        if (c->nsupers)
            memcpy(n, c->supers, (size_t)c->nsupers * sizeof(TypeSuper));
        c->supers = n;
        c->supers_cap = cap;
    }
    c->supers[c->nsupers].type = base;
    c->supers[c->nsupers].offset = offset;
    return c->nsupers++;
}

int type_super_count(Type *t)
{
    TypeClass *c = class_of(t);
    return c ? c->nsupers : 0;
}

Type *type_super_type(Type *t, int index)
{
    TypeClass *c = class_of(t);
    if (!c || index < 0 || index >= c->nsupers)
        return NULL;
    return c->supers[index].type;
}

unsigned type_super_offset(Type *t, int index)
{
    TypeClass *c = class_of(t);
    if (!c || index < 0 || index >= c->nsupers)
        return 0;
    return c->supers[index].offset;
}

int type_set_ntrivial_dtor(Type *t)
{
    TypeClass *c = class_of(t);
    if (!c)
        return 0;
    c->ntrivial_dtor = 1;
    return 1;
}

int type_has_ntrivial_dtor(Type *t)
{
    TypeClass *c = class_of(t);
    return c ? c->ntrivial_dtor : 0;
}

/* 基类身份按 tag 比（两方都无 tag 视为同一个），偏移逐项比 */
static int super_same(TypeSuper *a, TypeSuper *b)
{
    const char *ta = a->type->sdef->tag, *tb = b->type->sdef->tag;
    if (a->offset != b->offset)
        return 0;
    if (!ta || !tb)
        return ta == tb;
    return !strcmp(ta, tb);
}

int type_class_same(Type *a, Type *b)
{
    TypeClass *ca = class_of(a), *cb = class_of(b);
    int i;
    if (!ca || !cb)
        return 0;
    if (ca->nsupers != cb->nsupers || ca->nvslots != cb->nvslots
        || ca->ntrivial_dtor != cb->ntrivial_dtor)
        return 0;
    for (i = 0; i < ca->nsupers; i++)
        if (!super_same(&ca->supers[i], &cb->supers[i]))
            return 0;
    for (i = 0; i < ca->nvslots; i++)
        if (strcmp(ca->vslots[i], cb->vslots[i]))
            return 0;
    return 1;
}

Type *type_bitfield(TypeCtx *ctx, Type *base, int bit_pos, int bit_size)
{
    ArenaMark m;
    Type *t;
    if (!ctx || !base || bit_pos < 0 || bit_size <= 0)
        return NULL;
    if (type_is_error(base))
        return kTypeError;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = TY_BITFIELD;
    t->base = base;
    t->bf_pos = bit_pos;
    t->bf_size = bit_size;
    t->size = base->size;
    t->align = base->align;
    return intern(ctx, t, m);
}

Type *type_bitint(TypeCtx *ctx, int width, int is_signed)
{
    ArenaMark m;
    Type *t;
    if (!ctx || width < 1 || width > 4096)
        return NULL;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = TY_BITINT;
    t->bit_width = width;
    t->bit_signed = is_signed != 0;
    t->size = width <= 64 ? 9u : 9u * (unsigned)((width + 63) / 64);
    t->align = 9;
    return intern(ctx, t, m);
}

Type *type_complex(TypeCtx *ctx, Type *base)
{
    ArenaMark m;
    Type *t;
    if (!ctx || !base)
        return NULL;
    if (type_is_error(base))
        return kTypeError;
    if (!is_float_kind(base->kind))
        return NULL;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = TY_COMPLEX;
    t->base = base;
    t->size = base->size * 2;
    t->align = base->align;
    return intern(ctx, t, m);
}

/* ---- M2-3b C1：按名引用的类型（不透明）----
 * 说明符里有三种只认得名字的类型：关键字类型 va_list、C23 auto 的推断标记、被回落支接受的
 * 未知类型名。它们的共同点是没有可拆解的结构——布局按一个字（与指针同宽），名字就是类型串。
 * 名字存放在 sdef->tag（只借这一个槽位，没有字段表）。同名驻留为同一个类型。
 * 字符串解析那条路（type_from_string）不产生它：认不出名字返回 NULL 是既有口径，没有动。 */
Type *type_opaque(TypeCtx *ctx, const char *name)
{
    ArenaMark m;
    Type *t;
    TypeStruct *ts;
    char *copy;
    if (!ctx || !name || !*name)
        return NULL;
    for (t = ctx->head; t; t = t->next)
        if (t->kind == TY_OPAQUE && !strcmp(t->sdef->tag, name))
            return t;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    ts = talloc(ctx, sizeof(*ts));
    copy = arena_strdup(ctx->pool, name);
    if (!t || !ts || !copy) {
        arena_rewind(ctx->pool, m);
        return NULL;
    }
    t->kind = TY_OPAQUE;
    t->sdef = ts;
    t->size = 9;
    t->align = 9;
    ts->tag = copy;
    ts->complete = 1;
    return intern(ctx, t, m);
}

const char *type_opaque_name(Type *t)
{
    return t && t->kind == TY_OPAQUE && t->sdef ? t->sdef->tag : NULL;
}

/* ---- M1 ②：引用 / 成员指针 ---- */

Type *type_ref(TypeCtx *ctx, Type *base, int rvalue)
{
    ArenaMark m;
    Type *t;
    if (!ctx || !base)
        return NULL;
    if (type_is_error(base))
        return kTypeError;
    if (base->kind == TY_VOID)
        return NULL;                              /* 不能引用 void */
    if (base->kind == TY_LVAL_REF || (base->kind == TY_RVAL_REF && !rvalue))
        return type_ref(ctx, base->base, 0);      /* 折叠：有 & 即 & */
    if (base->kind == TY_RVAL_REF)
        return type_ref(ctx, base->base, 1);      /* 折叠：&& + && → && */
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = rvalue ? TY_RVAL_REF : TY_LVAL_REF;
    t->base = base;
    t->size = 9;                                  /* 引用自身的存储 = 指针 */
    t->align = 9;
    return intern(ctx, t, m);
}

int type_is_ref(Type *t)
{
    return t && (t->kind == TY_LVAL_REF || t->kind == TY_RVAL_REF);
}

int type_is_rvalue_ref(Type *t)
{
    return t && t->kind == TY_RVAL_REF;
}

Type *type_memptr(TypeCtx *ctx, Type *clazz, Type *member)
{
    ArenaMark m;
    Type *t;
    if (!ctx || !clazz || !member)
        return NULL;
    if (type_is_error(clazz) || type_is_error(member))
        return kTypeError;
    if (!is_record(clazz) || !clazz->sdef || member->kind == TY_VOID
        || type_is_ref(member))
        return NULL;
    m = arena_mark(ctx->pool);
    t = talloc(ctx, sizeof(*t));
    if (!t)
        return NULL;
    t->kind = TY_MEMPTR;
    t->base = member;
    t->clazz = clazz;
    t->size = 9;
    t->align = 9;
    return intern(ctx, t, m);
}

int type_is_memptr(Type *t)
{
    return t && t->kind == TY_MEMPTR;
}

Type *type_member_class(Type *t)
{
    return type_is_memptr(t) ? t->clazz : NULL;
}

TypeKind type_kind(Type *t) { return t ? t->kind : TY_VOID; }
unsigned type_size(Type *t) { return t ? t->size : 0; }
unsigned type_align(Type *t) { return t ? t->align : 1; }
int type_is_vla(Type *t) { return t && t->is_vla; }
TypeStruct *type_struct_info(Type *t)
{
    if (!t || (t->kind != TY_STRUCT && t->kind != TY_UNION))
        return NULL;
    return t->sdef;
}

Type *type_base(Type *t) { return t ? t->base : NULL; }
long long type_array_len(Type *t)
{
    return t && t->kind == TY_ARRAY ? t->array_len : -1;
}

unsigned type_field_offset(Type *t, int index)
{
    if (!t || !t->sdef || index < 0 || index >= t->sdef->nfields)
        return 0;
    return t->sdef->fields[index].offset;
}

static int type_same(Type *a, Type *b)
{
    int i;
    if (a == b)
        return 1;
    if (!a || !b || a->kind != b->kind || a->quals != b->quals)
        return 0;
    if (a->kind == TY_PTR || a->kind == TY_COMPLEX)
        return type_same(a->base, b->base);
    if (a->kind == TY_ARRAY)
        return a->array_len == b->array_len && a->is_vla == b->is_vla
            && type_same(a->base, b->base);
    if (a->kind == TY_FUNC) {
        if (a->nparams != b->nparams || a->variadic != b->variadic
            || !type_same(a->ret, b->ret))
            return 0;
        for (i = 0; i < a->nparams; i++)
            if (!type_same(a->params[i], b->params[i]))
                return 0;
        return 1;
    }
    if (a->kind == TY_STRUCT || a->kind == TY_UNION)
        return a->sdef == b->sdef
            || (a->sdef && b->sdef && a->sdef->tag && b->sdef->tag
                && !strcmp(a->sdef->tag, b->sdef->tag)
                && struct_fields_same(a->sdef, b->sdef));
    if (a->kind == TY_BITFIELD)
        return a->bf_pos == b->bf_pos && a->bf_size == b->bf_size
            && type_same(a->base, b->base);
    if (a->kind == TY_BITINT)
        return a->bit_width == b->bit_width
            && a->bit_signed == b->bit_signed;
    if (a->kind == TY_LVAL_REF || a->kind == TY_RVAL_REF)
        return type_same(a->base, b->base);
    if (a->kind == TY_MEMPTR)
        return type_same(a->clazz, b->clazz) && type_same(a->base, b->base);
    if (a->kind == TY_OPAQUE)
        return a->sdef && b->sdef && a->sdef->tag && b->sdef->tag
            && !strcmp(a->sdef->tag, b->sdef->tag);
    return 1;
}

int type_struct_same(Type *a, Type *b)
{
    if (!a || !b || !a->sdef || !b->sdef)
        return 0;
    return struct_fields_same(a->sdef, b->sdef);
}

int type_bit_pos(Type *t) { return t ? t->bf_pos : 0; }
int type_bit_size(Type *t) { return t ? t->bf_size : 0; }
int type_bit_width(Type *t) { return t ? t->bit_width : 0; }
int type_nparams(Type *t) { return t && t->kind == TY_FUNC ? t->nparams : 0; }
int type_variadic(Type *t) { return t && t->kind == TY_FUNC ? t->variadic : 0; }
Type *type_ret(Type *t) { return t && t->kind == TY_FUNC ? t->ret : NULL; }

Type *type_param(Type *t, int index)
{
    if (!t || t->kind != TY_FUNC || index < 0 || index >= t->nparams)
        return NULL;
    return t->params[index];
}

int type_compatible(Type *a, Type *b)
{
    if (a == b)
        return 1;
    if (!a || !b || a->kind != b->kind)
        return 0;
    if (a->kind == TY_PTR || a->kind == TY_COMPLEX)
        return type_compatible(a->base, b->base);
    if (a->kind == TY_ARRAY)
        return a->array_len == b->array_len && a->is_vla == b->is_vla
            && type_compatible(a->base, b->base);
    if (a->kind == TY_FUNC) {
        int i;
        if (a->nparams != b->nparams || a->variadic != b->variadic
            || !type_compatible(a->ret, b->ret))
            return 0;
        for (i = 0; i < a->nparams; i++)
            if (!type_compatible(a->params[i], b->params[i]))
                return 0;
        return 1;
    }
    if (a->kind == TY_STRUCT || a->kind == TY_UNION)
        return a->sdef == b->sdef;
    if (a->kind == TY_BITFIELD)
        return a->bf_pos == b->bf_pos && a->bf_size == b->bf_size
            && type_compatible(a->base, b->base);
    if (a->kind == TY_BITINT)
        return a->bit_width == b->bit_width
            && a->bit_signed == b->bit_signed;
    if (a->kind == TY_LVAL_REF || a->kind == TY_RVAL_REF)
        return type_compatible(a->base, b->base);
    if (a->kind == TY_MEMPTR)
        return type_compatible(a->clazz, b->clazz) && type_compatible(a->base, b->base);
    if (a->kind == TY_OPAQUE)
        return a->sdef == b->sdef
            || (a->sdef && b->sdef && a->sdef->tag && b->sdef->tag
                && !strcmp(a->sdef->tag, b->sdef->tag));
    return 1;
}

static int int_rank(TypeKind k)
{
    switch (k) {
    case TY_BOOL: return 0;
    case TY_CHAR: case TY_SCHAR: case TY_UCHAR: return 1;
    case TY_SHORT: case TY_USHORT: return 2;
    case TY_INT: case TY_UINT: case TY_ENUM: return 3;
    case TY_LONG: case TY_ULONG: return 4;
    case TY_LLONG: case TY_ULLONG: return 5;
    default: return -1;
    }
}

static int is_unsigned_kind(TypeKind k)
{
    return k == TY_BOOL || k == TY_UCHAR || k == TY_USHORT
        || k == TY_UINT || k == TY_ULONG || k == TY_ULLONG;
}

Type *type_usual_arith(TypeCtx *ctx, Type *a, Type *b)
{
    TypeKind ka, kb, k;
    int ra, rb;
    if (!ctx || !a || !b)
        return NULL;
    if (type_is_error(a) || type_is_error(b))
        return kTypeError;
    ka = a->kind;
    kb = b->kind;
    if (ka == TY_COMPLEX || kb == TY_COMPLEX) {
        Type *base = type_usual_arith(ctx,
            ka == TY_COMPLEX ? a->base : a, kb == TY_COMPLEX ? b->base : b);
        return type_complex(ctx, base);
    }
    if (is_float_kind(ka) || is_float_kind(kb)) {
        if (ka == TY_LDOUBLE || kb == TY_LDOUBLE) k = TY_LDOUBLE;
        else if (ka == TY_DOUBLE || kb == TY_DOUBLE) k = TY_DOUBLE;
        else k = TY_FLOAT;
        return type_basic(ctx, k);
    }
    ra = int_rank(ka);
    rb = int_rank(kb);
    if (ra < 0 || rb < 0)
        return NULL;
    if (ra > rb) k = ka;
    else if (rb > ra) k = kb;
    else k = is_unsigned_kind(ka) || is_unsigned_kind(kb)
             ? (is_unsigned_kind(ka) ? ka : kb) : ka;
    return type_basic(ctx, k);
}

/* ---- P1.4 declarator parser ---- */

typedef enum { DN_NAME, DN_PTR, DN_ARRAY, DN_FUNC } DNodeKind;

typedef struct DNode {
    DNodeKind kind;
    const char *name;
    unsigned quals;
    long long len;
    int vla;
    Type **params;
    int nparams;
    int variadic;
} DNode;

typedef struct {
    DNode *n;
    int count;
    int cap;
} DList;

/* 中间表在草稿池里增长：成倍取新表、拷贝旧表，旧表随 decl_parse 出口的回退一并作废 */
static int list_add(DList *l, DNode nd, Arena *a)
{
    if (l->count >= l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        DNode *n = arena_alloc(a, (size_t)cap * sizeof(DNode));
        if (!n)
            return 0;
        if (l->count)
            memcpy(n, l->n, (size_t)l->count * sizeof(DNode));
        l->n = n;
        l->cap = cap;
    }
    l->n[l->count++] = nd;
    return 1;
}

static unsigned qual_from_text(const char *s)
{
    if (!s)
        return 0;
    if (!strcmp(s, "const"))
        return TQ_CONST;
    if (!strcmp(s, "volatile"))
        return TQ_VOLATILE;
    if (!strcmp(s, "restrict"))
        return TQ_RESTRICT;
    return 0;
}

static int decl_node_parse(TypeCtx *ctx, const DeclToken *tk, int nt, int *pos,
                      int abstract, DList *out);
static unsigned quals_union(unsigned a, unsigned b);

static int parse_suffixes(TypeCtx *ctx, const DeclToken *tk, int nt, int *pos,
                          DList *out)
{
    while (*pos < nt) {
        if (tk[*pos].kind == DT_LBRACK) {
            DNode nd;
            memset(&nd, 0, sizeof nd);
            nd.kind = DN_ARRAY;
            nd.len = -1;
            (*pos)++;
            if (*pos < nt && tk[*pos].kind == DT_NUM) {
                nd.len = tk[*pos].num;
                (*pos)++;
            } else if (*pos < nt && tk[*pos].kind == DT_VLA) {
                nd.vla = 1;
                (*pos)++;
            }
            if (*pos >= nt || tk[*pos].kind != DT_RBRACK)
                return 0;
            (*pos)++;
            if (!list_add(out, nd, &ctx->scratch))
                return 0;
        } else if (tk[*pos].kind == DT_LPAREN) {
            DNode nd;
            int cap = 0;
            memset(&nd, 0, sizeof nd);
            nd.kind = DN_FUNC;
            (*pos)++;
            if (*pos < nt && tk[*pos].kind == DT_RPAREN) {
                (*pos)++;
            } else {
                for (;;) {
                    if (*pos < nt && tk[*pos].kind == DT_ELLIPSIS) {
                        nd.variadic = 1;
                        (*pos)++;
                        break;
                    }
                    if (*pos >= nt || tk[*pos].kind != DT_TYPE)
                        goto bad;
                    if (nd.nparams >= cap) {
                        Type **np;
                        cap = cap ? cap * 2 : 4;
                        np = arena_alloc(&ctx->scratch, (size_t)cap * sizeof(Type *));
                        if (!np)
                            goto bad;
                        if (nd.nparams)
                            memcpy(np, nd.params, (size_t)nd.nparams * sizeof(Type *));
                        nd.params = np;
                    }
                    nd.params[nd.nparams++] = tk[*pos].type;
                    (*pos)++;
                    if (*pos < nt && tk[*pos].kind == DT_IDENT)
                        (*pos)++;   /* 参数名，声明符类型不需要 */
                    if (*pos < nt && tk[*pos].kind == DT_COMMA) {
                        (*pos)++;
                        continue;
                    }
                    break;
                }
                if (*pos >= nt || tk[*pos].kind != DT_RPAREN)
                    goto bad;
                (*pos)++;
            }
            if (!list_add(out, nd, &ctx->scratch))
                goto bad;
            continue;
        bad:
            return 0;                /* 参数表在草稿池里，decl_parse 出口回退 */
        } else {
            break;
        }
    }
    return 1;
}

static int decl_node_parse(TypeCtx *ctx, const DeclToken *tk, int nt, int *pos,
                      int abstract, DList *out)
{
    unsigned ptrq[16];
    int nptr = 0;
    int i;

    while (*pos < nt && tk[*pos].kind == DT_STAR) {
        unsigned q = 0;
        (*pos)++;
        while (*pos < nt && tk[*pos].kind == DT_QUAL) {
            q = quals_union(q, qual_from_text(tk[*pos].text));   /* 不能写 |=：三值目标上是逐 trit
                                             取 min/max，const+volatile 会丢 const（2026-12-05） */
            (*pos)++;
        }
        if (nptr >= 16)
            return 0;
        ptrq[nptr++] = q;
    }

    if (*pos < nt && tk[*pos].kind == DT_LPAREN) {
        DList inner = {0};
        (*pos)++;
        if (!decl_node_parse(ctx, tk, nt, pos, abstract, &inner))
            return 0;
        if (*pos >= nt || tk[*pos].kind != DT_RPAREN) {
            return 0;
        }
        (*pos)++;
        if (!parse_suffixes(ctx, tk, nt, pos, &inner)) {
            return 0;
        }
        *out = inner;
    } else if (*pos < nt && tk[*pos].kind == DT_IDENT) {
        DNode nd;
        memset(&nd, 0, sizeof nd);
        nd.kind = DN_NAME;
        nd.name = tk[*pos].text;
        (*pos)++;
        if (!list_add(out, nd, &ctx->scratch) || !parse_suffixes(ctx, tk, nt, pos, out))
            return 0;
    } else {
        DNode nd;
        if (!abstract)
            return 0;
        memset(&nd, 0, sizeof nd);
        nd.kind = DN_NAME;
        nd.name = NULL;
        if (!list_add(out, nd, &ctx->scratch) || !parse_suffixes(ctx, tk, nt, pos, out))
            return 0;
    }

    for (i = 0; i < nptr; i++) {
        DNode nd;
        memset(&nd, 0, sizeof nd);
        nd.kind = DN_PTR;
        nd.quals = ptrq[i];
        if (!list_add(out, nd, &ctx->scratch))
            return 0;
    }
    return 1;
}

int decl_parse(TypeCtx *ctx, Type *base, const DeclToken *tokens,
               int ntokens, int *pos, int abstract, DeclResult *out)
{
    DList l = {0};
    ArenaMark m;
    Type *t;
    const char *name = NULL;
    int i;
    int ok;
    if (!ctx || !base || !tokens || !pos || !out)
        return 0;
    /* 中间表在草稿池里，本函数出口整段回退；下面构造类型走持久池——两池分开，互不作废 */
    m = arena_mark(&ctx->scratch);
    ok = decl_node_parse(ctx, tokens, ntokens, pos, abstract, &l);
    t = base;
    for (i = l.count - 1; ok && i >= 0; i--) {
        DNode *nd = &l.n[i];
        if (nd->kind == DN_NAME) {
            name = nd->name;
        } else if (nd->kind == DN_PTR) {
            t = type_ptr(ctx, t, nd->quals);
        } else if (nd->kind == DN_ARRAY) {
            t = type_array(ctx, t, nd->len, nd->vla);
        } else if (nd->kind == DN_FUNC) {
            t = type_func(ctx, t, nd->params, nd->nparams, nd->variadic);
        }
        if (!t)
            ok = 0;
    }
    arena_rewind(&ctx->scratch, m);
    if (!ok)
        return 0;
    out->type = t;
    out->name = name;
    return 1;
}

/* ---- 字符串桥接（P1.4b）：现有 trirv_cc 类型串 → ADT ---- */

static const char *skip_ws(const char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\n')
        s++;
    return s;
}

static Type *type_from_string_body(TypeCtx *ctx, const char *raw,
                                  Type *(*struct_cb)(const char *));

/* 每层的工作副本 s 在草稿池里：入口打标记、出口回退（递归层的标记打在本层副本之后，
 * 各退各的）。构造出来的类型走持久池。 */
static Type *type_from_string_rec(TypeCtx *ctx, const char *raw,
                                  Type *(*struct_cb)(const char *))
{
    ArenaMark m = arena_mark(&ctx->scratch);
    Type *t = type_from_string_body(ctx, raw, struct_cb);
    arena_rewind(&ctx->scratch, m);
    return t;
}

static Type *type_from_string_body(TypeCtx *ctx, const char *raw,
                                  Type *(*struct_cb)(const char *))
{
    char *s;
    size_t n;
    Type *t;
    const char *p;
    s = arena_strdup(&ctx->scratch, skip_ws(raw));
    if (!s)
        return NULL;
    n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    if (!n) {
        return NULL;
    }

    if (s[n - 1] == '*') {
        s[--n] = 0;
        t = type_from_string_rec(ctx, s, struct_cb);
        return t ? type_ptr(ctx, t, 0) : NULL;
    }
    if (s[n - 1] == ']') {
        char *lb = strchr(s, '[');
        long long dims[16];
        int nd = 0;
        if (!lb) {
            return NULL;
        }
        *lb = 0;
        p = lb + 1;
        while (*p) {
            long long len = -1;
            if (nd >= 16) {
                return NULL;
            }
            if (*p != ']') {
                const char *q = p;
                len = 0;
                while (*q >= '0' && *q <= '9') {
                    len = len * 10 + (*q - '0');
                    if (len > 0x7fffffffLL) {
                        return NULL;
                    }
                    q++;
                }
                if (q == p) {
                    return NULL;
                }
                p = q;
            }
            if (*p != ']') {
                return NULL;
            }
            p++;
            dims[nd++] = len;
            if (*p == '[')
                p++;
            else if (*p) {
                return NULL;
            }
        }
        t = type_from_string_rec(ctx, s, struct_cb);
        if (!t) return NULL;
        /* 字符串是外层维度在前；ADT 构造要从内层往外层包。 */
        while (nd-- > 0)
            t = type_array(ctx, t, dims[nd], 0);
        return t;
    }

    if (!strncmp(s, "struct ", 7) || !strncmp(s, "union ", 6)) {
        int is_union = s[0] == 'u';
        const char *tag = s + (is_union ? 6 : 7);
        t = struct_cb ? struct_cb(s) : NULL;
        if (!t)
            t = type_struct_incomplete(ctx, tag, is_union);
        return t;
    }

    /* C23 _BitInt(N)（2026-12-05）：与 trirv_cc 的类型串同形（"unsigned " 前缀表无符号） */
    if (!strncmp(s, "_BitInt(", 8) || !strncmp(s, "unsigned _BitInt(", 17)
        || !strncmp(s, "signed _BitInt(", 15)) {
        int uns = !strncmp(s, "unsigned ", 9);
        int sgn = !strncmp(s, "signed ", 7);
        const char *q = s + (uns ? 17 : sgn ? 15 : 8);
        long long w = 0;
        int nd = 0;
        while (*q >= '0' && *q <= '9') {
            w = w * 10 + (*q - '0');
            if (w > 1000000) w = 1000001;
            nd++;
            q++;
        }
        if (nd && q[0] == ')' && q[1] == 0 && w >= 1 && w <= 64)
            t = type_bitint(ctx, (int)w, !uns);
        else
            t = NULL;
        return t;
    }
    if (!strcmp(s, "void")) t = type_basic(ctx, TY_VOID);
    else if (!strcmp(s, "char")) t = type_basic(ctx, TY_CHAR);
    else if (!strcmp(s, "uchar")) t = type_basic(ctx, TY_UCHAR);
    else if (!strcmp(s, "schar")) t = type_basic(ctx, TY_SCHAR);
    else if (!strcmp(s, "int")) t = type_basic(ctx, TY_INT);
    else if (!strcmp(s, "unsigned") || !strcmp(s, "unsigned int"))
        t = type_basic(ctx, TY_UINT);
    else if (!strcmp(s, "short")) t = type_basic(ctx, TY_SHORT);
    else if (!strcmp(s, "unsigned short")) t = type_basic(ctx, TY_USHORT);
    else if (!strcmp(s, "long")) t = type_basic(ctx, TY_LONG);
    else if (!strcmp(s, "unsigned long")) t = type_basic(ctx, TY_ULONG);
    else if (!strcmp(s, "long long")) t = type_basic(ctx, TY_LLONG);
    else if (!strcmp(s, "unsigned long long"))
        t = type_basic(ctx, TY_ULLONG);
    else if (!strcmp(s, "float")) t = type_basic(ctx, TY_FLOAT);
    else if (!strcmp(s, "double")) t = type_basic(ctx, TY_DOUBLE);
    else if (!strcmp(s, "long double")) t = type_basic(ctx, TY_LDOUBLE);
    else if (!strcmp(s, "__tint")) t = type_basic(ctx, TY_TINT);
    else if (!strcmp(s, "__tint2")) t = type_basic(ctx, TY_TINT2);
    else if (!strcmp(s, "__tbool")) t = type_basic(ctx, TY_TBOOL);
    else if (!strcmp(s, "_Bool")) t = type_basic(ctx, TY_BOOL);   /* C99 _Bool / C23 bool（trirv_cc 规范串） */
    else t = NULL;
    return t;
}

Type *type_from_string(TypeCtx *ctx, const char *s,
                       Type *(*struct_cb)(const char *tag))
{
    if (!ctx || !s)
        return NULL;
    return type_from_string_rec(ctx, s, struct_cb);
}

static const char *basic_name(TypeKind k)
{
    switch (k) {
    case TY_VOID: return "void";
    case TY_BOOL: return "_Bool";
    case TY_CHAR: return "char";
    case TY_SCHAR: return "schar";
    case TY_UCHAR: return "uchar";
    case TY_SHORT: return "short";
    case TY_USHORT: return "unsigned short";
    case TY_INT: return "int";
    case TY_UINT: return "unsigned";
    case TY_LONG: return "long";
    case TY_ULONG: return "unsigned long";
    case TY_LLONG: return "long long";
    case TY_ULLONG: return "unsigned long long";
    case TY_FLOAT: return "float";
    case TY_DOUBLE: return "double";
    case TY_LDOUBLE: return "long double";
    case TY_TINT: return "__tint";
    case TY_TINT2: return "__tint2";
    case TY_TBOOL: return "__tbool";
    default: return "?";
    }
}

char *type_to_string(Type *t)
{
    char *b, *r;
    const char *ct;
    if (!t)
        return NULL;
    if (t->kind == TY_ERROR)
        return strdup("<error>");
    if (t->kind == TY_LVAL_REF || t->kind == TY_RVAL_REF) {
        b = type_to_string(t->base);
        if (!b) return NULL;
        r = malloc(strlen(b) + 3);
        sprintf(r, "%s%s", b, t->kind == TY_RVAL_REF ? "&&" : "&");
        free(b);
        return r;
    }
    if (t->kind == TY_MEMPTR) {
        ct = t->clazz && t->clazz->sdef && t->clazz->sdef->tag ? t->clazz->sdef->tag : "?";
        b = type_to_string(t->base);
        if (!b) return NULL;
        r = malloc(strlen(b) + strlen(ct) + 5);
        sprintf(r, "%s %s::*", b, ct);
        free(b);
        return r;
    }
    if (t->kind == TY_PTR) {
        b = type_to_string(t->base);
        if (!b) return NULL;
        r = malloc(strlen(b) + 2);
        sprintf(r, "%s*", b);
        free(b);
        return r;
    }
    if (t->kind == TY_ARRAY) {
        char dims[16][32];
        int nd = 0, i;
        Type *cur = t;
        while (cur && cur->kind == TY_ARRAY && nd < 16) {
            if (cur->array_len < 0)
                sprintf(dims[nd], "[]");
            else
                sprintf(dims[nd], "[%lld]", cur->array_len);
            nd++;
            cur = cur->base;
        }
        b = type_to_string(cur);
        if (!b) return NULL;
        {
            size_t len = strlen(b) + 1;
            for (i = 0; i < nd; i++) len += strlen(dims[i]);
            r = malloc(len);
            strcpy(r, b);
            for (i = 0; i < nd; i++) strcat(r, dims[i]);
        }
        free(b);
        return r;
    }
    if (t->kind == TY_STRUCT || t->kind == TY_UNION) {
        const char *tag = t->sdef && t->sdef->tag ? t->sdef->tag : "?";
        r = malloc(strlen(tag) + 16);
        sprintf(r, "%s %s", t->kind == TY_UNION ? "union" : "struct", tag);
        return r;
    }
    if (t->kind == TY_BITINT) {
        r = malloc(48);
        /* unsigned 必须打印出来：否则 unsigned _BitInt(4) 经 typeof/_Generic/canon_type
           往返后丢符号性（2026-12-05） */
        sprintf(r, "%s_BitInt(%d)", t->bit_signed ? "" : "unsigned ", t->bit_width);
        return r;
    }
    if (t->kind == TY_COMPLEX) {
        b = type_to_string(t->base);
        if (!b) return NULL;
        r = malloc(strlen(b) + 12);
        sprintf(r, "_Complex %s", b);
        free(b);
        return r;
    }
    if (t->kind == TY_OPAQUE) {
        const char *on = type_opaque_name(t);
        return strdup(on ? on : "?");
    }
    r = strdup(basic_name(t->kind));
    return r;
}

unsigned type_quals(Type *t)
{
    return t ? t->quals : 0u;
}

/* 限定符集合运算（进制中立，2026-12-04）：TQ_* = 1/2/4，以除法取二进制位。
   不能写 & | ——它们在三值目标上是逐 trit 的 min/max：`1|2` 得 2 而非 3，
   自举 guest 上 const+volatile 会丢 const，与宿主分叉。 */
static int quals_has(unsigned q, unsigned f)
{
    return f != 0 && (q / f) % 2u != 0;
}

static unsigned quals_union(unsigned a, unsigned b)
{
    if (quals_has(b, TQ_CONST) && !quals_has(a, TQ_CONST))
        a += TQ_CONST;
    if (quals_has(b, TQ_VOLATILE) && !quals_has(a, TQ_VOLATILE))
        a += TQ_VOLATILE;
    if (quals_has(b, TQ_RESTRICT) && !quals_has(a, TQ_RESTRICT))
        a += TQ_RESTRICT;
    return a;
}

/* b 的每个标志都在 a 里？ */
static int quals_includes(unsigned a, unsigned b)
{
    if (quals_has(b, TQ_CONST) && !quals_has(a, TQ_CONST))
        return 0;
    if (quals_has(b, TQ_VOLATILE) && !quals_has(a, TQ_VOLATILE))
        return 0;
    if (quals_has(b, TQ_RESTRICT) && !quals_has(a, TQ_RESTRICT))
        return 0;
    return 1;
}

Type *type_qualified(TypeCtx *ctx, Type *t, unsigned quals)
{
    ArenaMark m;
    Type *c;
    if (!ctx || !t || !quals || quals_includes(t->quals, quals))
        return t;
    if (type_is_error(t))
        return t;               /* 毒化类型没有限定形态：永远是那一个单例 */
    m = arena_mark(ctx->pool);
    c = talloc(ctx, sizeof(*c));
    if (!c)
        return t;
    *c = *t;                    /* 浅拷贝：base/params/sdef 与原类型共享 */
    c->quals = quals_union(c->quals, quals);
    c->next = NULL;
    return intern(ctx, c, m);   /* type_same 比较 quals：volatile int 与 int 不同型 */
}

int type_is_volatile(Type *t)
{
    return t && quals_has(t->quals, TQ_VOLATILE);
}
