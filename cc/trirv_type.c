/* P1: 规范化类型 ADT 的最小实现。
 * 目标是先固定 rep/layout/兼容规则，再由 trirv_cc 的解析器/代码生成
 * 逐步迁移；本文件不依赖 lexer，可独立单元测试。 */
#include "trirv_type.h"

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

    Type *next;            /* interning chain */
};

struct TypeCtx {
    Type *head;
};

static int is_int_kind(TypeKind k)
{
    return k == TY_BOOL || k == TY_CHAR || k == TY_SCHAR || k == TY_UCHAR
        || k == TY_SHORT || k == TY_USHORT || k == TY_INT || k == TY_UINT
        || k == TY_LONG || k == TY_ULONG || k == TY_LLONG
        || k == TY_ULLONG || k == TY_ENUM;
}

static int is_float_kind(TypeKind k)
{
    return k == TY_FLOAT || k == TY_DOUBLE || k == TY_LDOUBLE;
}

static unsigned align_up(unsigned x, unsigned a)
{
    return (x + a - 1) / a * a;
}

static int type_same(Type *a, Type *b);

static void free_payload(Type *t)
{
    if (!t)
        return;
    free(t->params);
    t->params = NULL;
    if (t->sdef) {
        free(t->sdef->fields);
        free(t->sdef);
        t->sdef = NULL;
    }
}

static void free_type(Type *t)
{
    if (!t)
        return;
    free_payload(t);
    free(t);
}

TypeCtx *type_ctx_new(void)
{
    return calloc(1, sizeof(TypeCtx));
}

void type_ctx_free(TypeCtx *ctx)
{
    Type *t;
    if (!ctx)
        return;
    t = ctx->head;
    while (t) {
        Type *n = t->next;
        free_type(t);
        t = n;
    }
    free(ctx);
}

static Type *intern(TypeCtx *ctx, Type *cand)
{
    Type *t;
    if (!ctx)
        return NULL;
    for (t = ctx->head; t; t = t->next) {
        if (type_same(t, cand)) {
            free_payload(cand);
            free(cand);
            return t;
        }
    }
    cand->next = ctx->head;
    ctx->head = cand;
    return cand;
}

Type *type_basic(TypeCtx *ctx, TypeKind kind)
{
    Type *t;
    if (!ctx || !(is_int_kind(kind) || is_float_kind(kind)
                  || kind == TY_VOID))
        return NULL;
    t = calloc(1, sizeof(*t));
    t->kind = kind;
    if (kind == TY_CHAR || kind == TY_SCHAR || kind == TY_UCHAR
        || kind == TY_BOOL) {
        t->size = 1;
        t->align = 1;
    } else if (kind == TY_VOID) {
        t->size = 1;
        t->align = 1;
    } else {
        t->size = 9;
        t->align = 9;
    }
    return intern(ctx, t);
}

Type *type_ptr(TypeCtx *ctx, Type *base, unsigned quals)
{
    Type *t;
    if (!ctx || !base)
        return NULL;
    t = calloc(1, sizeof(*t));
    t->kind = TY_PTR;
    t->quals = quals;
    t->base = base;
    t->size = 9;
    t->align = 9;
    return intern(ctx, t);
}

Type *type_array(TypeCtx *ctx, Type *base, long long len, int vla)
{
    Type *t;
    if (!ctx || !base)
        return NULL;
    t = calloc(1, sizeof(*t));
    t->kind = TY_ARRAY;
    t->base = base;
    t->array_len = len;
    t->is_vla = vla != 0;
    t->align = base->align ? base->align : 1;
    if (t->is_vla || len <= 0)
        t->size = 0;
    else
        t->size = (unsigned)((long long)base->size * len);
    return intern(ctx, t);
}

Type *type_func(TypeCtx *ctx, Type *ret, Type **params, int nparams,
                int variadic)
{
    Type *t;
    int i;
    if (!ctx || !ret || nparams < 0)
        return NULL;
    t = calloc(1, sizeof(*t));
    t->kind = TY_FUNC;
    t->ret = ret;
    t->nparams = nparams;
    t->variadic = variadic != 0;
    t->size = 0;
    t->align = 1;
    if (nparams) {
        t->params = calloc((size_t)nparams, sizeof(Type *));
        for (i = 0; i < nparams; i++)
            t->params[i] = params[i];
    }
    return intern(ctx, t);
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

Type *type_struct(TypeCtx *ctx, const char *tag, int is_union,
                  TypeField *fields, int nfields, int complete)
{
    Type *t;
    TypeStruct *sd;
    unsigned off = 0, maxsz = 0, align = 9;
    int i;
    if (!ctx || nfields < 0)
        return NULL;
    t = calloc(1, sizeof(*t));
    sd = calloc(1, sizeof(*sd));
    sd->tag = tag;
    sd->nfields = nfields;
    sd->complete = complete;
    if (nfields) {
        sd->fields = calloc((size_t)nfields, sizeof(TypeField));
        for (i = 0; i < nfields; i++) {
            sd->fields[i] = fields[i];
            if (fields[i].type && fields[i].type->align > align)
                align = fields[i].type->align;
        }
    }
    t->kind = is_union ? TY_UNION : TY_STRUCT;
    t->sdef = sd;
    t->align = align;
    if (!complete) {
        t->size = 0;
        return intern(ctx, t);
    }
    for (i = 0; i < nfields; i++) {
        Type *ft = sd->fields[i].type;
        unsigned a, sz;
        if (!ft)
            continue;
        a = ft->align ? ft->align : 1;
        sz = ft->size ? ft->size : 9;
        if (is_union) {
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
    if (is_union)
        off = maxsz;
    if (off < 9)
        off = 9;
    t->size = align_up(off, align);
    return intern(ctx, t);
}

Type *type_bitfield(TypeCtx *ctx, Type *base, int bit_pos, int bit_size)
{
    Type *t;
    if (!ctx || !base || bit_pos < 0 || bit_size <= 0)
        return NULL;
    t = calloc(1, sizeof(*t));
    t->kind = TY_BITFIELD;
    t->base = base;
    t->bf_pos = bit_pos;
    t->bf_size = bit_size;
    t->size = base->size;
    t->align = base->align;
    return intern(ctx, t);
}

Type *type_bitint(TypeCtx *ctx, int width, int is_signed)
{
    Type *t;
    if (!ctx || width < 1 || width > 4096)
        return NULL;
    t = calloc(1, sizeof(*t));
    t->kind = TY_BITINT;
    t->bit_width = width;
    t->bit_signed = is_signed != 0;
    t->size = width <= 64 ? 9u : 9u * (unsigned)((width + 63) / 64);
    t->align = 9;
    return intern(ctx, t);
}

Type *type_complex(TypeCtx *ctx, Type *base)
{
    Type *t;
    if (!ctx || !base || !is_float_kind(base->kind))
        return NULL;
    t = calloc(1, sizeof(*t));
    t->kind = TY_COMPLEX;
    t->base = base;
    t->size = base->size * 2;
    t->align = base->align;
    return intern(ctx, t);
}

TypeKind type_kind(Type *t) { return t ? t->kind : TY_VOID; }
unsigned type_size(Type *t) { return t ? t->size : 0; }
unsigned type_align(Type *t) { return t ? t->align : 1; }
int type_is_vla(Type *t) { return t && t->is_vla; }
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
            || (a->sdef && b->sdef && a->sdef->tag == b->sdef->tag
                && struct_fields_same(a->sdef, b->sdef));
    if (a->kind == TY_BITFIELD)
        return a->bf_pos == b->bf_pos && a->bf_size == b->bf_size
            && type_same(a->base, b->base);
    if (a->kind == TY_BITINT)
        return a->bit_width == b->bit_width
            && a->bit_signed == b->bit_signed;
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
    DNode n[64];
    int count;
} DList;

static int list_add(DList *l, DNode nd)
{
    if (l->count >= 64)
        return 0;
    l->n[l->count++] = nd;
    return 1;
}

static void list_free(DList *l)
{
    int i;
    for (i = 0; i < l->count; i++)
        free(l->n[i].params);
    l->count = 0;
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

static int parse_decl(TypeCtx *ctx, const DeclToken *tk, int nt, int *pos,
                      int abstract, DList *out);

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
            if (!list_add(out, nd))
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
                        cap = cap ? cap * 2 : 4;
                        nd.params = realloc(nd.params,
                                            (size_t)cap * sizeof(Type *));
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
            if (!list_add(out, nd))
                goto bad;
            continue;
        bad:
            free(nd.params);
            return 0;
        } else {
            break;
        }
    }
    return 1;
}

static int parse_decl(TypeCtx *ctx, const DeclToken *tk, int nt, int *pos,
                      int abstract, DList *out)
{
    unsigned ptrq[16];
    int nptr = 0;
    int i;
    (void)ctx;

    while (*pos < nt && tk[*pos].kind == DT_STAR) {
        unsigned q = 0;
        (*pos)++;
        while (*pos < nt && tk[*pos].kind == DT_QUAL) {
            q |= qual_from_text(tk[*pos].text);
            (*pos)++;
        }
        if (nptr >= 16)
            return 0;
        ptrq[nptr++] = q;
    }

    if (*pos < nt && tk[*pos].kind == DT_LPAREN) {
        DList inner = {0};
        (*pos)++;
        if (!parse_decl(ctx, tk, nt, pos, abstract, &inner))
            return 0;
        if (*pos >= nt || tk[*pos].kind != DT_RPAREN) {
            list_free(&inner);
            return 0;
        }
        (*pos)++;
        if (!parse_suffixes(ctx, tk, nt, pos, &inner)) {
            list_free(&inner);
            return 0;
        }
        *out = inner;
    } else if (*pos < nt && tk[*pos].kind == DT_IDENT) {
        DNode nd;
        memset(&nd, 0, sizeof nd);
        nd.kind = DN_NAME;
        nd.name = tk[*pos].text;
        (*pos)++;
        if (!list_add(out, nd) || !parse_suffixes(ctx, tk, nt, pos, out))
            return 0;
    } else {
        DNode nd;
        if (!abstract)
            return 0;
        memset(&nd, 0, sizeof nd);
        nd.kind = DN_NAME;
        nd.name = NULL;
        if (!list_add(out, nd) || !parse_suffixes(ctx, tk, nt, pos, out))
            return 0;
    }

    for (i = 0; i < nptr; i++) {
        DNode nd;
        memset(&nd, 0, sizeof nd);
        nd.kind = DN_PTR;
        nd.quals = ptrq[i];
        if (!list_add(out, nd))
            return 0;
    }
    return 1;
}

int decl_parse(TypeCtx *ctx, Type *base, const DeclToken *tokens,
               int ntokens, int *pos, int abstract, DeclResult *out)
{
    DList l = {0};
    Type *t;
    const char *name = NULL;
    int i;
    if (!ctx || !base || !tokens || !pos || !out)
        return 0;
    if (!parse_decl(ctx, tokens, ntokens, pos, abstract, &l)) {
        list_free(&l);
        return 0;
    }
    t = base;
    for (i = l.count - 1; i >= 0; i--) {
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
        if (!t) {
            list_free(&l);
            return 0;
        }
    }
    out->type = t;
    out->name = name;
    list_free(&l);
    return 1;
}
