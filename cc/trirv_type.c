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

    int borrow;            /* payload（params/sdef）借用自原类型：释放时跳过 */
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
        || k == TY_ULLONG || k == TY_ENUM || k == TY_TINT
        || k == TY_TINT2 || k == TY_TBOOL;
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
    if (!t || t->borrow)
        return;
    free(t->params);
    t->params = NULL;
    if (t->sdef) {
        free((char *)t->sdef->tag);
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
    Type *t;
    TypeStruct *sd;
    int i;
    if (!ctx || nfields < 0)
        return NULL;
    t = calloc(1, sizeof(*t));
    sd = calloc(1, sizeof(*sd));
    sd->tag = tag ? strdup(tag) : NULL;
    sd->nfields = nfields;
    sd->complete = complete != 0;
    if (nfields) {
        sd->fields = calloc((size_t)nfields, sizeof(TypeField));
        for (i = 0; i < nfields; i++)
            sd->fields[i] = fields[i];
    }
    t->kind = is_union ? TY_UNION : TY_STRUCT;
    t->sdef = sd;
    layout_struct(t);
    return intern(ctx, t);
}

Type *type_struct_incomplete(TypeCtx *ctx, const char *tag, int is_union)
{
    return type_struct(ctx, tag, is_union, NULL, 0, 0);
}

int type_struct_complete(Type *t, TypeField *fields, int nfields)
{
    TypeStruct *sd;
    int i;
    if (!t || !(t->kind == TY_STRUCT || t->kind == TY_UNION)
        || !t->sdef || nfields < 0)
        return 0;
    sd = t->sdef;
    free(sd->fields);
    sd->fields = NULL;
    sd->nfields = nfields;
    sd->complete = 1;
    if (nfields) {
        sd->fields = calloc((size_t)nfields, sizeof(TypeField));
        for (i = 0; i < nfields; i++)
            sd->fields[i] = fields[i];
    }
    layout_struct(t);
    return 1;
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
    DNode *n;
    int count;
    int cap;
} DList;

static int list_add(DList *l, DNode nd)
{
    if (l->count >= l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        DNode *n = realloc(l->n, (size_t)cap * sizeof(DNode));
        if (!n)
            return 0;
        l->n = n;
        l->cap = cap;
    }
    l->n[l->count++] = nd;
    return 1;
}

static void list_free(DList *l)
{
    int i;
    if (!l)
        return;
    for (i = 0; i < l->count; i++)
        free(l->n[i].params);
    free(l->n);
    l->n = NULL;
    l->count = 0;
    l->cap = 0;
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
    (void)ctx;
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

static int decl_node_parse(TypeCtx *ctx, const DeclToken *tk, int nt, int *pos,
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
    if (!decl_node_parse(ctx, tokens, ntokens, pos, abstract, &l)) {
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

/* ---- 字符串桥接（P1.4b）：现有 trirv_cc 类型串 → ADT ---- */

static const char *skip_ws(const char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\n')
        s++;
    return s;
}

static Type *type_from_string_rec(TypeCtx *ctx, const char *raw,
                                  Type *(*struct_cb)(const char *))
{
    char *s;
    size_t n;
    Type *t;
    const char *p;
    s = strdup(skip_ws(raw));
    if (!s)
        return NULL;
    n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    if (!n) {
        free(s);
        return NULL;
    }

    if (s[n - 1] == '*') {
        s[--n] = 0;
        t = type_from_string_rec(ctx, s, struct_cb);
        free(s);
        return t ? type_ptr(ctx, t, 0) : NULL;
    }
    if (s[n - 1] == ']') {
        char *lb = strchr(s, '[');
        long long dims[16];
        int nd = 0;
        if (!lb) {
            free(s);
            return NULL;
        }
        *lb = 0;
        p = lb + 1;
        while (*p) {
            long long len = -1;
            if (nd >= 16) {
                free(s);
                return NULL;
            }
            if (*p != ']') {
                const char *q = p;
                len = 0;
                while (*q >= '0' && *q <= '9') {
                    len = len * 10 + (*q - '0');
                    if (len > 0x7fffffffLL) {
                        free(s);
                        return NULL;
                    }
                    q++;
                }
                if (q == p) {
                    free(s);
                    return NULL;
                }
                p = q;
            }
            if (*p != ']') {
                free(s);
                return NULL;
            }
            p++;
            dims[nd++] = len;
            if (*p == '[')
                p++;
            else if (*p) {
                free(s);
                return NULL;
            }
        }
        t = type_from_string_rec(ctx, s, struct_cb);
        free(s);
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
        free(s);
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
        free(s);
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
    else t = NULL;
    free(s);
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
    if (!t)
        return NULL;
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
    Type *c;
    if (!ctx || !t || !quals || quals_includes(t->quals, quals))
        return t;
    c = malloc(sizeof(*c));
    if (!c)
        return t;
    *c = *t;                    /* 浅拷贝：base/params/sdef 与原类型共享 */
    c->quals = quals_union(c->quals, quals);
    c->borrow = 1;
    c->next = NULL;
    return intern(ctx, c);      /* type_same 比较 quals：volatile int 与 int 不同型 */
}

int type_is_volatile(Type *t)
{
    return t && quals_has(t->quals, TQ_VOLATILE);
}
