#ifndef TRIRV_TYPE_H
#define TRIRV_TYPE_H

#include <stddef.h>

#include "arena.h"

/* ADR-45 v2 垫片（与 arena.h 同文；本头被单独包含时也成立）：C23 之前的模式补
 * bool / true / false / nullptr，三列编同一份源码。全套 #ifndef，命令行 -D 优先。 */
#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L
#ifndef bool
#define bool _Bool
#endif
#ifndef true
#define true 1
#endif
#ifndef false
#define false 0
#endif
#ifndef nullptr
#define nullptr ((void *)0)
#endif
#endif

/* P1: trirv_cc 的规范化类型 ADT。
 * 这是宿主侧编译器基础设施，不是 guest 运行时类型。 */

typedef enum {
    TY_VOID, TY_BOOL, TY_CHAR, TY_SCHAR, TY_UCHAR,
    TY_SHORT, TY_USHORT, TY_INT, TY_UINT, TY_LONG, TY_ULONG,
    TY_LLONG, TY_ULLONG, TY_FLOAT, TY_DOUBLE, TY_LDOUBLE,
    TY_PTR, TY_ARRAY, TY_FUNC, TY_STRUCT, TY_UNION, TY_ENUM,
    TY_BITINT, TY_COMPLEX, TY_BITFIELD,
    TY_TINT, TY_TINT2, TY_TBOOL,
    /* M1 ②（ADR-44 Step 1）：C++ 语义容量。接在末尾，既有种类的数值不变。 */
    TY_LVAL_REF, TY_RVAL_REF, TY_MEMPTR, TY_ERROR,
    /* M2-3b C1：按名引用的不透明类型（va_list、auto 标记、未知类型名）。同样接在末尾。 */
    TY_OPAQUE
} TypeKind;

enum {
    TQ_CONST = 1u,
    TQ_VOLATILE = 2u,
    TQ_RESTRICT = 4u,
    TQ_ATOMIC = 8u        /* C11 _Atomic（M6 第一刀）：原子限定，访问纪律 ⊇ volatile */
};

typedef struct Type Type;
typedef struct TypeCtx TypeCtx;
typedef struct TypeClass TypeClass;   /* 类/基类/虚表元数据（不透明；只经 type_class_* / type_vslot_* / type_super_* 访问） */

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
    /* 类元数据挂点（M1 ②）：跟在类型定义上，与字段/位域偏移分开存放，不参与
     * type_same / type_compatible / type_struct_same。NULL = 纯结构。 */
    TypeClass *cls;
} TypeStruct;

/* M1 ③：TypeCtx 接 Arena。persistent == NULL 时上下文自有一个持久池，type_ctx_free 整池销毁；
 * 传入调用方的持久池则「绑定」——类型节点与元数据从它里面取，type_ctx_free 只释放上下文
 * 本身，类型节点随池存活、由池的主人销毁。声明符解析与字符串解析的中间数据走上下文自有的
 * 草稿池，每次调用后回退。 */
TypeCtx *type_ctx_new(Arena *persistent);
void type_ctx_free(TypeCtx *ctx);

Type *type_basic(TypeCtx *ctx, TypeKind kind);
Type *type_ptr(TypeCtx *ctx, Type *base, unsigned quals);
unsigned type_quals(Type *t);
/* 顶层限定：驻留为带 quals 的独立类型（payload 向原类型借用，由原类型释放） */
Type *type_qualified(TypeCtx *ctx, Type *t, unsigned quals);
int type_is_volatile(Type *t);
int type_is_atomic(Type *t);
Type *type_array(TypeCtx *ctx, Type *base, long long len, int vla);
Type *type_func(TypeCtx *ctx, Type *ret, Type **params, int nparams,
                int variadic);
Type *type_struct(TypeCtx *ctx, const char *tag, int is_union,
                  TypeField *fields, int nfields, int complete);
Type *type_bitfield(TypeCtx *ctx, Type *base, int bit_pos, int bit_size);
Type *type_bitint(TypeCtx *ctx, int width, int is_signed);
/* ---- M2-3b C1：按名引用的不透明类型 ----
 * 只知道名字的类型：关键字类型 va_list、C23 auto 的推断标记、被说明符回落支接受的未知类型名。
 * 布局按一个字（与指针同宽）；同名驻留为同一个类型；type_to_string 打印名字本身。
 * type_from_string 不产生它（认不出名字照旧返回 NULL）。 */
Type *type_opaque(TypeCtx *ctx, const char *name);
const char *type_opaque_name(Type *t);           /* 不是不透明类型 → NULL */
Type *type_struct_incomplete(TypeCtx *ctx, const char *tag, int is_union);
int type_struct_complete(TypeCtx *ctx, Type *t, TypeField *fields, int nfields);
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

/* ---- M1 ②：引用（ADR-44 Step 1） ----
 * 引用折叠（M1 规格的四规则）：&+& → &、&+&& → &、&&+& → &、&&+&& → &&（有 & 即 &）。
 * 引用类型的 size/align 是引用自身的存储（= 指针）；sizeof(T&) 的语言语义须先经
 * type_base 取被引用类型。cv 限定随被引用类型携带，引用类型自身 quals 恒 0。
 * 不能引用 void（NULL）；base 是毒化类型时返回毒化类型。 */
Type *type_ref(TypeCtx *ctx, Type *base, int rvalue);
int type_is_ref(Type *t);
int type_is_rvalue_ref(Type *t);

/* ---- M1 ②：成员指针 T Cls::* ----
 * base = 成员类型（type_base），clazz = 所属类（type_member_class）。size/align 同指针。
 * 所属方须是 struct/union（不完整亦可）；成员类型不能是 void 或引用。 */
Type *type_memptr(TypeCtx *ctx, Type *clazz, Type *member);
int type_is_memptr(Type *t);
Type *type_member_class(Type *t);

/* ---- M1 ②：类 / 基类 / 虚表元数据 ----
 * 只有先经 type_class_set 标成类的 struct/union 才能挂元数据（纯结构永远没有）。
 * 带限定的类型副本（type_qualified）与原类型共享同一份元数据（挂点在类型定义上）。 */
int type_class_set(TypeCtx *ctx, Type *t);        /* 幂等；非 struct/union 返回 0 */
int type_is_class(Type *t);
TypeClass *type_class_info(Type *t);              /* 纯结构 → NULL */
int type_vslot_add(TypeCtx *ctx, Type *t, const char *name);   /* 返回槽位下标；重名 / 非类 / 失败 → -1 */
int type_vslot_find(Type *t, const char *name);   /* 槽位下标或 -1 */
int type_vslot_count(Type *t);
const char *type_vslot_name(Type *t, int index);  /* 越界 → NULL */
int type_super_add(TypeCtx *ctx, Type *t, Type *base, unsigned offset);   /* 基类表末尾追加；返回下标或 -1 */
int type_super_count(Type *t);
Type *type_super_type(Type *t, int index);        /* 越界 → NULL */
unsigned type_super_offset(Type *t, int index);   /* 越界 → 0 */
int type_set_ntrivial_dtor(Type *t);              /* 1 成功；非类 → 0 */
int type_has_ntrivial_dtor(Type *t);
int type_class_same(Type *a, Type *b);            /* 类元数据相等：基类序列（tag + 偏移）、槽名序列、
                                                  * 析构标志；任一方不是类 → 0。与 type_same /
                                                  * type_compatible 分开——那两个不看类元数据 */

/* ---- M1 ②：毒化类型 ----
 * 静态只读单例，不属于任何 TypeCtx（type_ctx_free 不碰它）。语义检查出错时把它挂到
 * 表达式/声明上继续编译，一次收集多条诊断。以它为成分构造派生类型（type_ptr /
 * type_array / type_func / type_ref / type_memptr / type_struct 的字段 …）得到的仍是它，
 * 不是 NULL——错误沿类型树传播，调用方在消费点用 type_is_error 判断。 */
extern Type *const kTypeError;
Type *type_error(void);                           /* 恒等于 kTypeError */
int type_is_error(Type *t);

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
