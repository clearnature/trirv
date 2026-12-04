#ifndef TRIRV_TYPE_H
#define TRIRV_TYPE_H

#include <stddef.h>

/* P1: trirv_cc 的规范化类型 ADT。
 * 这是宿主侧编译器基础设施，不是 guest 运行时类型。 */

typedef enum {
    TY_VOID, TY_BOOL, TY_CHAR, TY_SCHAR, TY_UCHAR,
    TY_SHORT, TY_USHORT, TY_INT, TY_UINT, TY_LONG, TY_ULONG,
    TY_LLONG, TY_ULLONG, TY_FLOAT, TY_DOUBLE, TY_LDOUBLE,
    TY_PTR, TY_ARRAY, TY_FUNC, TY_STRUCT, TY_UNION, TY_ENUM,
    TY_BITINT, TY_COMPLEX, TY_BITFIELD,
    TY_TINT, TY_TINT2, TY_TBOOL
} TypeKind;

enum {
    TQ_CONST = 1u,
    TQ_VOLATILE = 2u,
    TQ_RESTRICT = 4u
};

typedef struct Type Type;
typedef struct TypeCtx TypeCtx;

typedef struct TypeField {
    const char *name;
    Type *type;
    unsigned offset;
    int bit_pos;
    int bit_size;
} TypeField;

typedef struct TypeStruct {
    const char *tag;
    TypeField *fields;
    int nfields;
    int complete;
} TypeStruct;

TypeCtx *type_ctx_new(void);
void type_ctx_free(TypeCtx *ctx);

Type *type_basic(TypeCtx *ctx, TypeKind kind);
Type *type_ptr(TypeCtx *ctx, Type *base, unsigned quals);
unsigned type_quals(Type *t);
/* 顶层限定：驻留为带 quals 的独立类型（payload 向原类型借用，由原类型释放） */
Type *type_qualified(TypeCtx *ctx, Type *t, unsigned quals);
int type_is_volatile(Type *t);
Type *type_array(TypeCtx *ctx, Type *base, long long len, int vla);
Type *type_func(TypeCtx *ctx, Type *ret, Type **params, int nparams,
                int variadic);
Type *type_struct(TypeCtx *ctx, const char *tag, int is_union,
                  TypeField *fields, int nfields, int complete);
Type *type_bitfield(TypeCtx *ctx, Type *base, int bit_pos, int bit_size);
Type *type_bitint(TypeCtx *ctx, int width, int is_signed);
Type *type_complex(TypeCtx *ctx, Type *base);
Type *type_struct_incomplete(TypeCtx *ctx, const char *tag, int is_union);
int type_struct_complete(Type *t, TypeField *fields, int nfields);
TypeStruct *type_struct_info(Type *t);

/* 字符串桥接：现有 trirv_cc 字符串类型 → ADT；struct 由回调提供。 */
Type *type_from_string(TypeCtx *ctx, const char *s,
                       Type *(*struct_cb)(const char *tag));
char *type_to_string(Type *t);

TypeKind type_kind(Type *t);
unsigned type_size(Type *t);
unsigned type_align(Type *t);
int type_is_vla(Type *t);
Type *type_base(Type *t);
long long type_array_len(Type *t);

unsigned type_field_offset(Type *t, int index);
int type_struct_same(Type *a, Type *b);

int type_bit_pos(Type *t);
int type_bit_size(Type *t);
int type_bit_width(Type *t);

int type_nparams(Type *t);
int type_variadic(Type *t);
Type *type_ret(Type *t);
Type *type_param(Type *t, int index);

int type_compatible(Type *a, Type *b);
Type *type_usual_arith(TypeCtx *ctx, Type *a, Type *b);

/* ---- P1.4 declarator parser（独立于 lexer 的 token 流） ---- */
typedef enum {
    DT_EOF, DT_IDENT, DT_TYPE, DT_STAR, DT_LPAREN, DT_RPAREN,
    DT_LBRACK, DT_RBRACK, DT_COMMA, DT_ELLIPSIS, DT_NUM, DT_VLA,
    DT_QUAL
} DeclTokenKind;

typedef struct DeclToken {
    DeclTokenKind kind;
    const char *text;   /* DT_IDENT / DT_QUAL */
    long long num;      /* DT_NUM */
    Type *type;         /* DT_TYPE */
} DeclToken;

typedef struct DeclResult {
    Type *type;
    const char *name;
} DeclResult;

/* 从 tokens[*pos] 解析一个 declarator（可抽象），base 是类型说明符。
 * 成功返回 1 并推进 *pos；失败返回 0。 */
int decl_parse(TypeCtx *ctx, Type *base, const DeclToken *tokens,
               int ntokens, int *pos, int abstract, DeclResult *out);


#endif
