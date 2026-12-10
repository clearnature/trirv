/* Type ADT 单元测试（P1 的 TDD RED 先于 cc/trirv_type.c 实现；M1 2026-12-05 扩成三列同源白盒）。
 * 单 TU：把被测模块并进来，宿主（gcc/clang 严格 + ASan/UBSan）、trirv_cc guest、tri-tcc guest
 * 编的是同一份源、比对同一份输出。由 tests/trirv_cc_type_unit.py 驱动；
 * tools/type_coverage.py 用同一份语料测 cc/trirv_type.c 的覆盖率（M1 退出闸门）。 */
#include "trirv_arena.h"
#include "trirv_arena.c"
#include "trirv_type.h"
#include "trirv_type.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ADR-45 v2 垫片（与 trirv_arena.h 同文；两个头在前面已经带上，这里只是让本文件自洽）：
 * C23 之前的模式补 bool / true / false / nullptr。全套 #ifndef，命令行 -D 优先。 */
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

static int fails;
static int ck_no;                 /* 检查序号：guest 列没有 __LINE__，按 (标签, 序号) 定位 */
static const char *ck_tag = "base";
static Type *G_NODE;

static Type *node_cb(const char *tag)
{
    if (!strcmp(tag, "struct Node"))
        return G_NODE;
    return NULL;
}

#define CK(cond) do { \
    ck_no++; \
    if (!(cond)) { \
        printf("FAIL [%s] #%d\n", ck_tag, ck_no); \
        fails++; \
    } \
} while (0)


/* ================= M1 白盒补测（2026-12-05）=================
 * 对准 tools/type_coverage.py 报出的未覆盖行：NULL/越界守卫、type_compatible 全矩阵（跨上下文
 * 才有「结构相同、指针不同」的类型）、限定符运算、type_to_string/basic_name 各分支、
 * type_from_string 的数组/_BitInt/错误分支、decl 解析器的限定符/嵌套声明符/错误路径、
 * layout_struct 的 union/位段/空结构、驻留引擎 type_same、type_usual_arith 的秩与复数。
 * 三列同源约束（宿主 / trirv_cc guest / tri-tcc guest）：不用 __LINE__ 与 #参数字符串化
 * （trirv_cc 丢弃后者），输出只用 %d/%s，不对限定符集合做 & | （三值目标上是逐 trit min/max）。 */

static void sec(const char *tag) { ck_tag = tag; }

static int eqs(Type *t, const char *want)
{
    char *s = type_to_string(t);
    int ok = s && !strcmp(s, want);
    free(s);
    return ok;
}

static void t_guards(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT);
    Type *arr3 = type_array(c, i, 3, 0);
    Type *st = type_struct(c, "gs", 0, NULL, 0, 1);
    sec("guards");
    type_ctx_free(NULL);
    CK(type_basic(NULL, TY_INT) == NULL);
    CK(type_basic(c, TY_PTR) == NULL);
    CK(type_basic(c, TY_BITINT) == NULL);                 /* 非基本类型种类 */
    CK(type_size(type_basic(c, TY_VOID)) == 1);
    CK(type_ptr(NULL, i, 0) == NULL && type_ptr(c, NULL, 0) == NULL);
    CK(type_array(NULL, i, 3, 0) == NULL && type_array(c, NULL, 3, 0) == NULL);
    CK(type_func(NULL, i, NULL, 0, 0) == NULL);
    CK(type_func(c, NULL, NULL, 0, 0) == NULL);
    CK(type_func(c, i, NULL, -1, 0) == NULL);
    CK(type_func(c, i, NULL, 1, 0) == NULL);             /* 有形参个数却没有形参数组 */
    CK(type_struct(NULL, "x", 0, NULL, 0, 1) == NULL);
    CK(type_struct(c, "x", 0, NULL, -1, 1) == NULL);
    CK(type_struct_complete(NULL, NULL, NULL, 0) == 0);
    CK(type_struct_complete(c, i, NULL, 0) == 0);
    CK(type_struct_complete(c, st, NULL, -1) == 0);
    CK(type_bitfield(c, NULL, 0, 1) == NULL);
    CK(type_bitfield(c, i, -1, 1) == NULL);
    CK(type_bitfield(c, i, 0, 0) == NULL);
    CK(type_bitint(c, 0, 1) == NULL && type_bitint(c, 4097, 0) == NULL);
    CK(type_complex(c, i) == NULL && type_complex(c, NULL) == NULL);
    CK(type_struct_info(NULL) == NULL && type_struct_info(i) == NULL);
    CK(type_struct_info(st) != NULL && type_struct_info(st)->nfields == 0);
    CK(type_field_offset(NULL, 0) == 0 && type_field_offset(i, 0) == 0 && type_field_offset(st, 0) == 0);
    CK(type_struct_same(NULL, i) == 0 && type_struct_same(i, NULL) == 0 && type_struct_same(i, i) == 0);
    CK(type_param(NULL, 0) == NULL && type_param(i, 0) == NULL);
    CK(type_nparams(arr3) == 0 && type_variadic(arr3) == 0 && type_ret(arr3) == NULL);
    CK(type_nparams(NULL) == 0 && type_variadic(NULL) == 0 && type_ret(NULL) == NULL);
    CK(type_kind(NULL) == TY_VOID && type_size(NULL) == 0 && type_align(NULL) == 1 && type_is_vla(NULL) == 0);
    CK(type_base(NULL) == NULL && type_array_len(NULL) == -1 && type_array_len(i) == -1);
    CK(type_bit_pos(NULL) == 0 && type_bit_size(NULL) == 0 && type_bit_width(NULL) == 0);
    CK(type_is_volatile(NULL) == 0 && type_quals(NULL) == 0);
    CK(type_to_string(NULL) == NULL);
    CK(type_from_string(NULL, "int", NULL) == NULL && type_from_string(c, NULL, NULL) == NULL);
    /* 释放非空上下文：free_type / free_payload，含借载荷的限定类型 */
    CK(type_qualified(c, i, TQ_CONST) != i);
    type_ctx_free(c);
}

static void t_cross(void)
{
    TypeCtx *c1 = type_ctx_new(NULL), *c2 = type_ctx_new(NULL);
    Type *a = type_basic(c1, TY_INT), *b = type_basic(c2, TY_INT);
    Type *ca = type_basic(c2, TY_CHAR);
    Type *p1 = type_ptr(c1, a, 0), *p2 = type_ptr(c2, b, 0), *p3 = type_ptr(c2, ca, 0);
    Type *a1 = type_array(c1, a, 5, 0), *a2 = type_array(c2, b, 5, 0), *a3 = type_array(c2, b, 6, 0);
    Type *v1 = type_array(c1, a, 0, 1), *v2 = type_array(c2, b, 0, 1), *v3 = type_array(c2, b, 0, 0);
    Type *pa[2], *pb[2], *f1, *f2, *f3, *f4, *f5;
    TypeField fld[1], fld2[1];
    Type *s1, *s2;
    Type *b1 = type_bitfield(c1, a, 1, 3), *b2 = type_bitfield(c2, b, 1, 3), *b3 = type_bitfield(c2, b, 1, 4);
    Type *w1 = type_bitint(c1, 9, 1), *w2 = type_bitint(c2, 9, 1), *w3 = type_bitint(c2, 9, 0);
    Type *cf = type_basic(c2, TY_FLOAT);
    Type *x1 = type_complex(c1, type_basic(c1, TY_FLOAT)), *x2 = type_complex(c2, cf);
    Type *x3 = type_complex(c2, type_basic(c2, TY_DOUBLE));
    sec("cross");
    CK(type_compatible(a, b) == 1 && type_compatible(a, ca) == 0 && type_compatible(a, NULL) == 0);
    CK(type_compatible(p1, p2) == 1 && type_compatible(p1, p3) == 0);
    CK(type_compatible(x1, x2) == 1 && type_compatible(x1, x3) == 0);
    CK(type_compatible(a1, a2) == 1 && type_compatible(a1, a3) == 0);
    CK(type_compatible(v1, v2) == 1 && type_compatible(v1, v3) == 0 && type_compatible(v3, v1) == 0);
    pa[0] = a; pa[1] = type_basic(c1, TY_CHAR);
    pb[0] = b; pb[1] = ca;
    f1 = type_func(c1, a, pa, 2, 0);
    f2 = type_func(c2, b, pb, 2, 0);
    f3 = type_func(c2, b, pb, 2, 1);
    f4 = type_func(c2, ca, pb, 2, 0);
    pb[1] = b;
    f5 = type_func(c2, b, pb, 2, 0);
    CK(type_compatible(f1, f2) == 1 && type_compatible(f1, f3) == 0);
    CK(type_compatible(f1, f4) == 0 && type_compatible(f1, f5) == 0);
    memset(fld, 0, sizeof fld);
    memset(fld2, 0, sizeof fld2);
    fld[0].name = "m"; fld[0].type = a;
    fld2[0].name = "m"; fld2[0].type = b;
    s1 = type_struct(c1, "xs", 0, fld, 1, 1);
    s2 = type_struct(c2, "xs", 0, fld2, 1, 1);
    CK(type_compatible(s1, s2) == 0);                     /* 结构体按 sdef 身份比较，不按字段 */
    CK(type_struct_same(s1, s2) == 1);                    /* type_struct_same 只看字段 */
    CK(type_compatible(b1, b2) == 1 && type_compatible(b1, b3) == 0);
    CK(type_compatible(w1, w2) == 1 && type_compatible(w1, w3) == 0);
    type_ctx_free(c1);
    type_ctx_free(c2);
}

static void t_quals(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT);
    Type *qc, *qcv, *qcvr, *qv;
    sec("quals");
    CK(type_qualified(NULL, i, TQ_CONST) == i);
    CK(type_qualified(c, NULL, TQ_CONST) == NULL);
    CK(type_qualified(c, i, 0) == i);
    qc = type_qualified(c, i, TQ_CONST);
    CK(qc != i && type_quals(qc) == TQ_CONST && type_is_volatile(qc) == 0);
    CK(type_qualified(c, qc, TQ_CONST) == qc);             /* 已含该限定 → 原样返回 */
    qcv = type_qualified(c, qc, TQ_VOLATILE);
    CK(type_quals(qcv) == 3 && type_is_volatile(qcv) == 1);   /* const+volatile = 1+2 */
    CK(type_qualified(c, qcv, 3) == qcv);                   /* 已含 const+volatile → 原样返回 */
    qv = type_qualified(c, i, TQ_VOLATILE);
    qcvr = type_qualified(c, qv, 5);                      /* const+restrict = 1+4 */
    CK(type_quals(qcvr) == 7 && type_is_volatile(qcvr) == 1);
    CK(type_qualified(c, qcvr, TQ_VOLATILE) == qcvr);
    CK(type_qualified(c, i, TQ_RESTRICT) != i && type_quals(type_qualified(c, i, TQ_RESTRICT)) == TQ_RESTRICT);
    CK(type_qualified(c, i, TQ_CONST) == qc);              /* 驻留：同样的限定得到同一对象 */
    CK(type_ptr(c, i, TQ_CONST) != type_ptr(c, i, 0));
    CK(type_ptr(c, i, TQ_CONST) == type_ptr(c, i, TQ_CONST));
    CK(type_is_volatile(type_ptr(c, i, TQ_VOLATILE)) == 1 && type_is_volatile(type_ptr(c, i, TQ_CONST)) == 0);
    CK(eqs(qc, "int") && eqs(qcvr, "int"));               /* ToS 不打印限定符（现状如此） */
    type_ctx_free(c);
}

static void t_names(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT);
    sec("names");
    CK(eqs(type_basic(c, TY_VOID), "void"));
    CK(eqs(type_basic(c, TY_BOOL), "_Bool"));
    CK(eqs(type_basic(c, TY_CHAR), "char"));
    CK(eqs(type_basic(c, TY_SCHAR), "schar"));
    CK(eqs(type_basic(c, TY_UCHAR), "uchar"));
    CK(eqs(type_basic(c, TY_SHORT), "short"));
    CK(eqs(type_basic(c, TY_USHORT), "unsigned short"));
    CK(eqs(i, "int"));
    CK(eqs(type_basic(c, TY_UINT), "unsigned"));
    CK(eqs(type_basic(c, TY_LONG), "long"));
    CK(eqs(type_basic(c, TY_ULONG), "unsigned long"));
    CK(eqs(type_basic(c, TY_LLONG), "long long"));
    CK(eqs(type_basic(c, TY_ULLONG), "unsigned long long"));
    CK(eqs(type_basic(c, TY_FLOAT), "float"));
    CK(eqs(type_basic(c, TY_DOUBLE), "double"));
    CK(eqs(type_basic(c, TY_LDOUBLE), "long double"));
    CK(eqs(type_basic(c, TY_TINT), "__tint"));
    CK(eqs(type_basic(c, TY_TINT2), "__tint2"));
    CK(eqs(type_basic(c, TY_TBOOL), "__tbool"));
    CK(eqs(type_basic(c, TY_ENUM), "?"));                 /* basic_name 的 default */
    CK(eqs(type_ptr(c, i, 0), "int*"));
    CK(eqs(type_ptr(c, type_ptr(c, type_basic(c, TY_CHAR), 0), 0), "char**"));
    CK(eqs(type_array(c, i, 3, 0), "int[3]"));
    CK(eqs(type_array(c, type_array(c, i, 2, 0), 3, 0), "int[3][2]"));
    CK(eqs(type_array(c, i, 0, 1), "int[0]"));            /* VLA 的长度原样打印（只有负长度才是 []） */
    CK(eqs(type_array(c, i, -1, 0), "int[]"));            /* 未知长度 */
    CK(eqs(type_struct_incomplete(c, "ns", 0), "struct ns"));
    CK(eqs(type_struct_incomplete(c, "nu", 1), "union nu"));
    CK(eqs(type_struct(c, NULL, 0, NULL, 0, 1), "struct ?"));
    CK(eqs(type_bitint(c, 40, 1), "_BitInt(40)"));
    CK(eqs(type_bitint(c, 4, 0), "unsigned _BitInt(4)"));
    CK(eqs(type_complex(c, type_basic(c, TY_DOUBLE)), "_Complex double"));
    type_ctx_free(c);
}

static void t_from_string(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *t;
    sec("from_string");
    CK(type_kind(type_from_string(c, "  int  ", NULL)) == TY_INT);
    CK(type_from_string(c, "   ", NULL) == NULL);
    CK(type_from_string(c, "", NULL) == NULL);
    CK(type_kind(type_from_string(c, "int *", NULL)) == TY_PTR);
    CK(type_kind(type_from_string(c, "char*[4]", NULL)) == TY_ARRAY);
    CK(type_array_len(type_from_string(c, "int[3]", NULL)) == 3);
    CK(type_array_len(type_base(type_from_string(c, "int[3][2]", NULL))) == 2);
    CK(type_kind(type_from_string(c, "int*[3]", NULL)) == TY_ARRAY);
    CK(type_from_string(c, "int]", NULL) == NULL);        /* 尾 ']' 但无 '[' */
    CK(type_from_string(c, "int[a]", NULL) == NULL);      /* 非数字维度 */
    CK(type_from_string(c, "int[99999999999]", NULL) == NULL);   /* 维度超出 int */
    CK(type_from_string(c, "int[3", NULL) == NULL);
    CK(type_from_string(c, "int[3]x", NULL) == NULL);     /* 维度后多余字符 */
    CK(type_from_string(c, "int[3][", NULL) == NULL);
    CK(type_from_string(c, "int[1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1]", NULL) == NULL);
    CK(type_from_string(c, "int[1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1]", NULL) != NULL);
    t = type_from_string(c, "int[]", NULL);
    CK(t != NULL && type_array_len(t) == -1);
    {   TypeField nf[2];
        Type *node;
        memset(nf, 0, sizeof nf);                     /* 两个无类型成员：放置时跳过 */
        node = type_struct(c, "Node", 0, nf, 2, 1);
        G_NODE = node;
        CK(type_from_string(c, "struct Node", node_cb) == node);       /* 回调给出已定义的类型 */
        CK(type_struct_info(type_from_string(c, "union Node", node_cb))->nfields == 0);   /* 回调不认 → 不完整 */
        CK(type_kind(type_from_string(c, "union Nodex", NULL)) == TY_UNION);
        G_NODE = NULL;
    }
    t = type_from_string(c, "_BitInt(8)", NULL);
    CK(type_kind(t) == TY_BITINT && type_bit_width(t) == 8);
    CK(eqs(type_from_string(c, "unsigned _BitInt(12)", NULL), "unsigned _BitInt(12)"));
    CK(eqs(type_from_string(c, "signed _BitInt(7)", NULL), "_BitInt(7)"));
    CK(type_from_string(c, "_BitInt(0)", NULL) == NULL);
    CK(type_from_string(c, "_BitInt(65)", NULL) == NULL);
    CK(type_from_string(c, "_BitInt()", NULL) == NULL);
    CK(type_from_string(c, "_BitInt(x)", NULL) == NULL);
    CK(type_kind(type_from_string(c, "long double", NULL)) == TY_LDOUBLE);
    CK(type_kind(type_from_string(c, "__tbool", NULL)) == TY_TBOOL);
    CK(type_kind(type_from_string(c, "unsigned int", NULL)) == TY_UINT);
    CK(type_kind(type_from_string(c, "unsigned long long", NULL)) == TY_ULLONG);
    CK(type_from_string(c, "floatx", NULL) == NULL);
    type_ctx_free(c);
}

static void t_decl(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT);
    DeclToken t[40];
    DeclResult r;
    int pos;
    sec("decl");
    memset(t, 0, sizeof t);
    t[0].kind = DT_STAR;                                 /* 基类型经 base 传入，token 流只有声明符 */
    t[1].kind = DT_QUAL; t[1].text = "const";
    t[2].kind = DT_QUAL; t[2].text = "volatile";
    t[3].kind = DT_IDENT; t[3].text = "p";
    t[4].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 4, &pos, 0, &r) == 1);
    CK(r.name != NULL && !strcmp(r.name, "p") && type_kind(r.type) == TY_PTR && type_quals(r.type) == 3);
    t[1].text = "restrict";
    t[2].kind = DT_IDENT; t[2].text = "q";
    t[3].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 3, &pos, 0, &r) == 1 && type_quals(r.type) == TQ_RESTRICT);
    t[1].text = "bogus";
    pos = 0;
    CK(decl_parse(c, i, t, 3, &pos, 0, &r) == 1 && type_quals(r.type) == 0);
    memset(t, 0, sizeof t);
    {   int k;
        for (k = 0; k < 16; k++) t[k].kind = DT_STAR;
        t[16].kind = DT_IDENT; t[16].text = "pp";
        t[17].kind = DT_EOF;
        pos = 0;
        CK(decl_parse(c, i, t, 17, &pos, 0, &r) == 1 && type_kind(r.type) == TY_PTR);
        t[16].kind = DT_STAR;
        t[17].kind = DT_IDENT; t[17].text = "pp";
        t[18].kind = DT_EOF;
        pos = 0;
        CK(decl_parse(c, i, t, 18, &pos, 0, &r) == 0);   /* 17 个指针：超过上限 16 */
    }
    memset(t, 0, sizeof t);                              /* 嵌套：int (*fp)(int, ...) */
    t[0].kind = DT_LPAREN; t[1].kind = DT_STAR;
    t[2].kind = DT_IDENT; t[2].text = "fp"; t[3].kind = DT_RPAREN;
    t[4].kind = DT_LPAREN; t[5].kind = DT_TYPE; t[5].type = i;
    t[6].kind = DT_COMMA; t[7].kind = DT_ELLIPSIS; t[8].kind = DT_RPAREN;
    t[9].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 9, &pos, 0, &r) == 1);
    CK(r.name != NULL && !strcmp(r.name, "fp"));
    CK(type_kind(r.type) == TY_PTR && type_variadic(type_base(r.type)) == 1 && type_nparams(type_base(r.type)) == 1);
    t[2].kind = DT_RPAREN; t[3].kind = DT_LPAREN; t[4].kind = DT_TYPE; t[4].type = i;
    t[5].kind = DT_RPAREN; t[6].kind = DT_EOF;           /* 抽象：int (*)(int) */
    pos = 0;
    CK(decl_parse(c, i, t, 6, &pos, 1, &r) == 1 && r.name == NULL && type_kind(r.type) == TY_PTR);
    pos = 0;
    CK(decl_parse(c, i, t, 6, &pos, 0, &r) == 0);        /* 非抽象却无名 */
    t[0].kind = DT_IDENT; t[0].text = "a"; t[1].kind = DT_LBRACK;
    t[2].kind = DT_NUM; t[2].num = 2; t[3].kind = DT_RBRACK;
    t[4].kind = DT_LBRACK; t[5].kind = DT_NUM; t[5].num = 3;
    t[6].kind = DT_RBRACK; t[7].kind = DT_EOF;           /* int a[2][3] */
    pos = 0;
    CK(decl_parse(c, i, t, 7, &pos, 0, &r) == 1);
    CK(type_array_len(r.type) == 2 && type_array_len(type_base(r.type)) == 3);
    t[2].kind = DT_VLA;
    pos = 0;
    CK(decl_parse(c, i, t, 7, &pos, 0, &r) == 1 && type_is_vla(r.type) == 1);
    t[3].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 3, &pos, 0, &r) == 0);        /* 缺 ']' */
    memset(t, 0, sizeof t);
    t[0].kind = DT_LPAREN; t[1].kind = DT_IDENT; t[1].text = "x"; t[2].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 3, &pos, 0, &r) == 0);        /* 缺 ')' */
    t[2].kind = DT_RPAREN; t[3].kind = DT_LPAREN; t[4].kind = DT_NUM; t[5].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 5, &pos, 0, &r) == 0);        /* 参数表里不是类型 */
    t[4].kind = DT_TYPE; t[4].type = i; t[5].kind = DT_COMMA; t[6].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 6, &pos, 0, &r) == 0);        /* 逗号后缺类型 */
    t[5].kind = DT_IDENT; t[5].text = "nm"; t[6].kind = DT_COMMA;
    t[7].kind = DT_TYPE; t[7].type = i; t[8].kind = DT_RPAREN; t[9].kind = DT_EOF;
    pos = 0;
    CK(decl_parse(c, i, t, 9, &pos, 0, &r) == 1 && type_nparams(r.type) == 2);   /* int (x)(int, int) */
    CK(decl_parse(NULL, i, t, 9, &pos, 0, &r) == 0);
    CK(decl_parse(c, NULL, t, 9, &pos, 0, &r) == 0);
    CK(decl_parse(c, i, NULL, 9, &pos, 0, &r) == 0);
    CK(decl_parse(c, i, t, 9, NULL, 0, &r) == 0);
    CK(decl_parse(c, i, t, 9, &pos, 0, NULL) == 0);
    type_ctx_free(c);
}

static void t_layout(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT), *t2 = type_basic(c, TY_TINT2), *ch = type_basic(c, TY_CHAR);
    TypeField f[3];
    Type *u, *s, *bf, *e, *sb, *z;
    sec("layout");
    memset(f, 0, sizeof f);
    f[0].name = "a"; f[0].type = i;
    f[1].name = "b"; f[1].type = t2;
    f[2].name = "c"; f[2].type = ch;
    s = type_struct(c, "ls", 0, f, 3, 1);
    CK(type_size(s) == 27 && type_align(s) == 9);
    CK(type_field_offset(s, 0) == 0 && type_field_offset(s, 1) == 12 && type_field_offset(s, 2) == 18);
    u = type_struct(c, "lu", 1, f, 3, 1);
    CK(type_size(u) == 9 && type_field_offset(u, 2) == 0 && type_field_offset(u, 1) == 0);
    e = type_struct(c, "le", 0, NULL, 0, 1);
    CK(type_size(e) == 0);                               /* 完整但无成员：尺寸 0（现状） */
    f[0].type = NULL;                                    /* 成员类型缺失：放置时跳过 */
    z = type_struct(c, "lz", 0, f, 1, 1);
    CK(type_size(z) == 9);
    bf = type_bitfield(c, i, 3, 7);
    f[0].type = bf;
    sb = type_struct(c, "lb", 0, f, 1, 1);
    CK(type_field_offset(sb, 0) == 0 && type_struct_info(sb)->fields[0].bit_pos == 3);
    CK(type_struct_info(sb)->fields[0].bit_size == 7);
    CK(type_align(t2) == 4 && type_size(type_bitint(c, 100, 1)) == 18 && type_size(type_bitint(c, 64, 0)) == 9);
    CK(type_bit_pos(bf) == 3 && type_bit_size(bf) == 7 && type_bit_width(bf) == 0);
    CK(type_is_vla(type_array(c, i, 4, 1)) == 1 && type_size(type_array(c, i, 4, 1)) == 0);
    CK(type_align(type_array(c, t2, 2, 0)) == 4);        /* 数组对齐取元素对齐 */
    type_ctx_free(c);
}

static void t_intern(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT), *ch = type_basic(c, TY_CHAR);
    TypeField f[1], g[1];
    Type *s1, *s2, *s3, *fn, *fn2;
    Type *params[2];
    sec("intern");
    memset(f, 0, sizeof f);
    memset(g, 0, sizeof g);
    f[0].name = "x"; f[0].type = i;
    g[0].name = "x"; g[0].type = ch;
    s1 = type_struct(c, "it", 0, f, 1, 1);
    s2 = type_struct(c, "it", 0, f, 1, 1);
    CK(s1 == s2);                                        /* 同标签同字段 → 驻留为同一对象 */
    CK(type_struct_same(s1, type_struct(c, "it2", 0, f, 1, 1)) == 1);
    CK(type_struct_same(s1, type_struct(c, "it3", 0, g, 1, 1)) == 0);
    s3 = type_struct(c, "it4", 0, NULL, 0, 0);
    CK(type_struct_same(s1, s3) == 0);
    params[0] = i; params[1] = ch;
    fn = type_func(c, i, params, 2, 0);
    CK(type_func(c, i, params, 2, 0) == fn);
    fn2 = type_func(c, ch, params, 2, 0);
    CK(fn2 != fn && type_ret(fn2) == ch);
    CK(type_func(c, i, params, 2, 1) != fn);
    params[1] = i;
    CK(type_func(c, i, params, 2, 0) != fn);
    CK(type_func(c, i, params, 1, 0) != fn);
    CK(type_param(fn, 0) == i && type_param(fn, 1) == ch && type_param(fn, 2) == NULL);
    CK(type_bitfield(c, i, 1, 4) == type_bitfield(c, i, 1, 4));
    CK(type_bitfield(c, i, 1, 4) != type_bitfield(c, i, 2, 4));
    CK(type_bitfield(c, i, 1, 4) != type_bitfield(c, ch, 1, 4));
    CK(type_array(c, i, 3, 0) == type_array(c, i, 3, 0));
    CK(type_array(c, i, 3, 0) != type_array(c, i, 3, 1));
    CK(type_array(c, i, 3, 0) != type_array(c, ch, 3, 0));
    CK(type_bitint(c, 7, 1) == type_bitint(c, 7, 1) && type_bitint(c, 7, 1) != type_bitint(c, 7, 0));
    CK(type_complex(c, type_basic(c, TY_FLOAT)) == type_complex(c, type_basic(c, TY_FLOAT)));
    type_ctx_free(c);
}

static void t_arith(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *b = type_basic(c, TY_BOOL), *sc = type_basic(c, TY_SCHAR), *uc = type_basic(c, TY_UCHAR);
    Type *sh = type_basic(c, TY_SHORT), *ush = type_basic(c, TY_USHORT);
    Type *i = type_basic(c, TY_INT), *u = type_basic(c, TY_UINT), *l = type_basic(c, TY_LONG);
    Type *ul = type_basic(c, TY_ULONG), *ll = type_basic(c, TY_LLONG), *ull = type_basic(c, TY_ULLONG);
    Type *fl = type_basic(c, TY_FLOAT), *db = type_basic(c, TY_DOUBLE), *ld = type_basic(c, TY_LDOUBLE);
    Type *cx = type_complex(c, fl);
    Type *p = type_ptr(c, i, 0), *v = type_basic(c, TY_VOID);
    sec("arith");
    CK(type_usual_arith(c, NULL, i) == NULL && type_usual_arith(NULL, i, i) == NULL);
    CK(type_kind(type_usual_arith(c, b, sc)) == TY_SCHAR);
    CK(type_kind(type_usual_arith(c, uc, b)) == TY_UCHAR);
    CK(type_kind(type_usual_arith(c, sh, b)) == TY_SHORT);
    CK(type_kind(type_usual_arith(c, ush, sh)) == TY_USHORT);
    CK(type_kind(type_usual_arith(c, i, l)) == TY_LONG);
    CK(type_kind(type_usual_arith(c, l, i)) == TY_LONG);
    CK(type_kind(type_usual_arith(c, u, i)) == TY_UINT);
    CK(type_kind(type_usual_arith(c, i, u)) == TY_UINT);
    CK(type_kind(type_usual_arith(c, i, i)) == TY_INT);
    CK(type_kind(type_usual_arith(c, ul, l)) == TY_ULONG);
    CK(type_kind(type_usual_arith(c, ll, ull)) == TY_ULLONG);
    CK(type_kind(type_usual_arith(c, fl, b)) == TY_FLOAT);
    CK(type_kind(type_usual_arith(c, fl, db)) == TY_DOUBLE);
    CK(type_kind(type_usual_arith(c, db, ld)) == TY_LDOUBLE);
    CK(type_usual_arith(c, p, i) == NULL);
    CK(type_usual_arith(c, i, v) == NULL);
    CK(type_kind(type_usual_arith(c, cx, db)) == TY_COMPLEX && type_base(type_usual_arith(c, cx, db)) == db);
    type_ctx_free(c);
}

/* ================= M1 ②：类型原语扩充（2026-12-05）=================
 * 引用（左右值 + 折叠）、成员指针、类/基类/虚表元数据挂点、毒化类型单例。参考物 = ADR-44 Step 1
 * 与 cpp/c/cpp_sema.h 的 ClassInfo（vslots 槽名序列、bases 基类表）。
 * 折叠按 M1 规格的四规则：&+&→&、&+&&→&、&&+&→&、&&+&&→&&（两者里有 & 就是 &）。
 * 毒化类型「错误传播而非 NULL」：以它为成分构造派生类型，结果仍是毒化类型本身。 */

static void t_m1_ref(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT), *ch = type_basic(c, TY_CHAR), *v = type_basic(c, TY_VOID);
    Type *ci = type_qualified(c, i, TQ_CONST);
    Type *lr = type_ref(c, i, 0), *rr = type_ref(c, i, 1);
    Type *arr = type_array(c, i, 3, 0), *fn = type_func(c, i, NULL, 0, 0);
    Type *pr = type_ptr(c, i, 0);
    sec("m1ref");
    /* 新枚举接在末尾：既有种类的数值不变 */
    /* trirv_cc 不支持宏调用的实参跨行（把 CK( 当成函数调用 → 链接报错）：CK 一律写在同一行 */
    CK(TY_LVAL_REF == TY_TBOOL + 1 && TY_RVAL_REF == TY_TBOOL + 2);
    CK(TY_MEMPTR == TY_TBOOL + 3 && TY_ERROR == TY_TBOOL + 4);
    CK(type_kind(lr) == TY_LVAL_REF && type_kind(rr) == TY_RVAL_REF && lr != rr);
    CK(type_ref(c, i, 0) == lr && type_ref(c, i, 1) == rr && type_ref(c, ch, 0) != lr);
    CK(type_is_ref(lr) && type_is_ref(rr) && !type_is_ref(i) && !type_is_ref(NULL) && !type_is_ref(pr));
    CK(type_is_rvalue_ref(rr) && !type_is_rvalue_ref(lr) && !type_is_rvalue_ref(NULL));
    CK(type_base(lr) == i && type_base(rr) == i);
    /* 引用自身的存储 = 指针（sizeof(T&) 的语言语义须先经 type_base 取被引用类型） */
    CK(type_size(lr) == type_size(pr) && type_align(lr) == type_align(pr));
    CK(type_size(rr) == type_size(pr) && type_size(type_ref(c, arr, 0)) == type_size(pr));
    /* 被引用类型上的 cv 随 base 携带；引用类型自身不带限定 */
    CK(type_base(type_ref(c, ci, 0)) == ci && type_ref(c, ci, 0) != lr);
    CK(type_quals(lr) == 0 && type_quals(rr) == 0 && !type_is_volatile(type_ref(c, ci, 0)));
    /* 折叠四规则 */
    CK(type_ref(c, lr, 0) == lr);
    CK(type_ref(c, lr, 1) == lr);
    CK(type_ref(c, rr, 0) == lr);
    CK(type_ref(c, rr, 1) == rr);
    CK(type_ref(c, type_ref(c, type_ref(c, rr, 0), 1), 1) == lr);     /* 三层折叠 */
    CK(type_base(type_ref(c, rr, 0)) == i);                            /* 折叠后引用的还是 i */
    /* 可引用的类型：数组 / 函数 / 指针 */
    CK(type_kind(type_base(type_ref(c, arr, 0))) == TY_ARRAY);
    CK(type_base(type_ref(c, fn, 0)) == fn);
    CK(type_kind(type_base(type_ref(c, pr, 1))) == TY_PTR);
    /* 守卫 */
    CK(type_ref(NULL, i, 0) == NULL && type_ref(c, NULL, 0) == NULL);
    CK(type_ref(c, v, 0) == NULL && type_ref(c, v, 1) == NULL);
    /* 等价与兼容：同种引用 + 被引用类型兼容 */
    CK(type_compatible(lr, lr) && type_compatible(rr, rr));
    CK(!type_compatible(lr, rr) && !type_compatible(lr, type_ref(c, ch, 0)));
    CK(!type_compatible(lr, i) && !type_compatible(i, lr) && !type_compatible(rr, i));
    /* 引用不是算术类型 */
    CK(type_usual_arith(c, lr, i) == NULL && type_usual_arith(c, rr, rr) == NULL);
    /* 串桥：只加后缀 */
    CK(eqs(lr, "int&") && eqs(rr, "int&&") && eqs(type_ref(c, arr, 0), "int[3]&"));
    /* 跨上下文：结构相同、指针不同 */
    {
        TypeCtx *c2 = type_ctx_new(NULL);
        Type *i2 = type_basic(c2, TY_INT);
        Type *lr2 = type_ref(c2, i2, 0), *rr2 = type_ref(c2, i2, 1);
        CK(lr2 != lr && type_compatible(lr2, lr) && !type_compatible(rr2, lr2));
        CK(!type_compatible(lr2, type_ref(c, ch, 0)));
        type_ctx_free(c2);
    }
    type_ctx_free(c);
}

static void t_m1_memptr(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT), *ch = type_basic(c, TY_CHAR), *v = type_basic(c, TY_VOID);
    TypeField fld[1];
    Type *s, *t, *fwd, *m, *mf;
    sec("m1mp");
    fld[0].name = "x";
    fld[0].type = i;
    fld[0].bit_pos = 0;
    fld[0].bit_size = 0;
    s = type_struct(c, "S", 0, fld, 1, 1);
    t = type_struct(c, "T", 0, fld, 1, 1);          /* 字段相同、tag 不同 */
    fwd = type_struct_incomplete(c, "Fwd", 0);
    m = type_memptr(c, s, i);
    /* 结构：base = 成员类型，clazz = 所属类 */
    CK(type_kind(m) == TY_MEMPTR);
    CK(type_is_memptr(m) && !type_is_memptr(type_ptr(c, i, 0)) && !type_is_memptr(NULL));
    CK(type_base(m) == i && type_member_class(m) == s);
    CK(type_member_class(type_ptr(c, i, 0)) == NULL && type_member_class(NULL) == NULL);
    /* 存储同指针 */
    CK(type_size(m) == type_size(type_ptr(c, i, 0)) && type_align(m) == type_align(type_ptr(c, i, 0)));
    /* 驻留：类与成员类型都参与同一性 */
    CK(type_memptr(c, s, i) == m);
    CK(type_memptr(c, s, ch) != m && type_memptr(c, t, i) != m);
    CK(type_memptr(c, s, type_basic(c, TY_INT)) == m);      /* 成员类型经驻留是同一个 */
    /* 兼容：类的定义身份或成员类型不同即不同型 */
    CK(type_compatible(m, m) && type_compatible(m, type_memptr(c, s, i)));
    CK(!type_compatible(m, type_memptr(c, t, i)));
    CK(!type_compatible(m, type_memptr(c, s, ch)));
    CK(!type_compatible(m, type_ptr(c, i, 0)) && !type_compatible(type_ptr(c, i, 0), m));
    /* 成员函数 / 数组成员 / 指针成员 / 嵌套成员指针 */
    mf = type_memptr(c, s, type_func(c, i, NULL, 0, 0));
    CK(type_kind(type_base(mf)) == TY_FUNC && mf != m);
    CK(type_kind(type_base(type_memptr(c, s, type_array(c, i, 4, 0)))) == TY_ARRAY);
    CK(type_kind(type_base(type_memptr(c, s, type_ptr(c, i, 0)))) == TY_PTR);
    CK(type_is_memptr(type_base(type_memptr(c, s, m))));
    /* 不完整类上可以构造成员指针（class C; int C::*p;）*/
    CK(type_memptr(c, fwd, i) != NULL && type_member_class(type_memptr(c, fwd, i)) == fwd);
    /* union 也可以作所属类 */
    CK(type_memptr(c, type_struct_incomplete(c, "UU", 1), i) != NULL);
    /* 守卫 */
    CK(type_memptr(NULL, s, i) == NULL && type_memptr(c, NULL, i) == NULL);
    CK(type_memptr(c, s, NULL) == NULL);
    CK(type_memptr(c, i, i) == NULL && type_memptr(c, type_ptr(c, s, 0), i) == NULL);
    CK(type_memptr(c, s, v) == NULL);                        /* 没有 void 成员指针 */
    CK(type_memptr(c, s, type_ref(c, i, 0)) == NULL);        /* 引用不能作成员 */
    /* 串桥 */
    CK(eqs(m, "int S::*"));
    /* 跨上下文：字段层面相等（导入兼容用），但成员指针按类的定义身份判兼容 */
    {
        TypeCtx *c2 = type_ctx_new(NULL);
        TypeField f2[1];
        Type *s2, *m2;
        f2[0] = fld[0];
        f2[0].type = type_basic(c2, TY_INT);
        s2 = type_struct(c2, "S", 0, f2, 1, 1);
        m2 = type_memptr(c2, s2, f2[0].type);
        CK(m2 != m && !type_compatible(m2, m) && type_struct_same(s2, s));
        type_ctx_free(c2);
    }
    type_ctx_free(c);
}

/* 造一个类：tag + 字段 + nslots 个槽（名字 v00、v01…）+ 是否非平凡析构 */
static Type *mkclass(TypeCtx *c, const char *tag, const TypeField *fld, int nf,
                     int nslots, int dtor)
{
    Type *t = type_struct(c, tag, 0, (TypeField *)fld, nf, 1);
    int k;
    if (!type_class_set(c, t))
        return NULL;
    for (k = 0; k < nslots; k++) {
        char nm[8];
        nm[0] = 'v';
        nm[1] = (char)('0' + k / 10);
        nm[2] = (char)('0' + k % 10);
        nm[3] = 0;
        type_vslot_add(c, t, nm);
    }
    if (dtor)
        type_set_ntrivial_dtor(t);
    return t;
}

static void t_m1_class(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT);
    TypeField fld[2];
    Type *s, *b, *d, *u, *cs;
    TypeClass *kc;
    unsigned sz0, al0;
    sec("m1cls");
    fld[0].name = "a";
    fld[0].type = i;
    fld[0].bit_pos = 0;
    fld[0].bit_size = 0;
    fld[1] = fld[0];
    fld[1].name = "b";
    fld[1].type = type_ptr(c, i, 0);
    s = type_struct(c, "S", 0, fld, 2, 1);
    b = type_struct(c, "B", 0, fld, 1, 1);
    d = type_struct(c, "D", 0, fld, 2, 1);           /* 与 S 字段相同、tag 不同、纯结构 */
    /* 初态：纯结构，没有元数据 */
    CK(!type_is_class(s) && type_class_info(s) == NULL && type_vslot_count(s) == 0);
    CK(type_vslot_name(s, 0) == NULL && type_vslot_find(s, "run") == -1);
    CK(type_super_count(s) == 0 && type_super_type(s, 0) == NULL && !type_has_ntrivial_dtor(s));
    /* 没标成类之前不能挂元数据（纯结构永远没有元数据） */
    CK(type_vslot_add(c, s, "x") == -1 && type_super_add(c, s, b, 0) == -1 && !type_set_ntrivial_dtor(s));
    /* 标成类（幂等） */
    CK(type_class_set(c, s) && type_is_class(s) && type_class_set(c, s));
    kc = type_class_info(s);
    CK(kc != NULL && type_class_info(s) == kc && type_class_info(d) == NULL);
    /* 元数据不进布局：挂满元数据后尺寸、对齐、字段偏移都不变 */
    sz0 = type_size(s);
    al0 = type_align(s);
    CK(type_vslot_add(c, s, "v00") == 0);
    CK(type_vslot_add(c, s, "v01") == 1);
    CK(type_vslot_count(s) == 2 && type_vslot_find(s, "v00") == 0 && type_vslot_find(s, "v01") == 1);
    CK(!strcmp(type_vslot_name(s, 0), "v00") && !strcmp(type_vslot_name(s, 1), "v01"));
    CK(type_vslot_name(s, 2) == NULL && type_vslot_name(s, -1) == NULL && type_vslot_name(NULL, 0) == NULL);
    CK(type_vslot_add(c, s, "v01") == -1 && type_vslot_add(c, s, NULL) == -1 && type_vslot_count(s) == 2);
    CK(type_vslot_find(s, "nope") == -1 && type_vslot_find(s, NULL) == -1 && type_vslot_find(NULL, "x") == -1);
    /* 基类表：类型 + 偏移，声明序 */
    CK(type_super_add(c, s, b, 18) == 0);
    CK(type_super_add(c, s, d, 27) == 1);
    CK(type_super_count(s) == 2 && type_super_type(s, 0) == b && type_super_offset(s, 1) == 27);
    CK(type_super_type(s, 2) == NULL && type_super_type(s, -1) == NULL && type_super_offset(s, 2) == 0);
    CK(type_super_add(c, s, NULL, 0) == -1 && type_super_add(c, s, i, 0) == -1 && type_super_count(s) == 2);
    /* 非平凡析构 */
    CK(type_set_ntrivial_dtor(s) && type_has_ntrivial_dtor(s));
    CK(type_size(s) == sz0 && type_align(s) == al0);
    CK(type_field_offset(s, 1) == type_field_offset(s, 0) + type_size(i));
    /* 补全定义不丢元数据 */
    u = type_struct_incomplete(c, "Late", 0);
    CK(type_class_set(c, u) && type_vslot_add(c, u, "f") == 0);
    CK(type_struct_complete(c, u, fld, 2));
    CK(type_is_class(u) && type_vslot_find(u, "f") == 0 && type_size(u) == sz0);
    /* 带 cv 的副本共享同一份元数据：挂点在类型定义上，不在类型节点上 */
    cs = type_qualified(c, s, TQ_CONST);
    CK(cs != s && type_is_class(cs) && type_class_info(cs) == kc);
    CK(type_vslot_find(cs, "v01") == 1 && type_super_count(cs) == 2 && type_has_ntrivial_dtor(cs));
    /* 元数据不参与纯结构等价性：字段相同即相等，D 没有任何元数据 */
    CK(type_struct_same(s, d) && type_struct_same(d, s));
    CK(!type_class_same(s, d) && !type_class_same(d, s) && !type_class_same(NULL, s) && !type_class_same(s, NULL));
    CK(type_class_same(s, s));
    /* 类元数据相等 = 基类序列（按 tag 与偏移）+ 槽名序列 + 析构标志；任一项不同即不等。
     * 同一上下文里 tag + 字段都相同的 struct 会被驻留成同一个类型，所以各变体各用各的 tag。 */
    {
        TypeCtx *c2 = type_ctx_new(NULL);
        Type *i2 = type_basic(c2, TY_INT);
        TypeField g[2];
        Type *b2, *d2, *s2, *s3, *s6;
        g[0] = fld[0];
        g[0].type = i2;
        g[1] = fld[1];
        g[1].type = type_ptr(c2, i2, 0);
        b2 = type_struct(c2, "B", 0, g, 1, 1);
        d2 = type_struct(c2, "D", 0, g, 2, 1);
        /* 另一个上下文里的同名类、同样的元数据 */
        s2 = mkclass(c2, "S", g, 2, 2, 1);
        CK(type_super_add(c2, s2, b2, 18) == 0 && type_super_add(c2, s2, d2, 27) == 1);
        CK(type_class_same(s, s2) && type_class_same(s2, s));
        CK(!type_compatible(s2, s) && type_struct_same(s2, s));      /* 类型层面仍是两套定义 */
        s3 = type_struct(c2, "S3", 0, g, 2, 1);                         /* 只差槽名 */
        CK(type_class_set(c2, s3) && type_set_ntrivial_dtor(s3));
        CK(type_vslot_add(c2, s3, "run") == 0 && type_vslot_add(c2, s3, "get") == 1);
        CK(type_super_add(c2, s3, b2, 18) == 0 && type_super_add(c2, s3, d2, 27) == 1);
        CK(!type_class_same(s, s3));
        s3 = mkclass(c2, "S4", g, 2, 2, 0);                          /* 只差析构标志 */
        CK(type_super_add(c2, s3, b2, 18) == 0 && type_super_add(c2, s3, d2, 27) == 1);
        CK(!type_class_same(s, s3));
        s3 = mkclass(c2, "S5", g, 2, 2, 1);                          /* 只差基类偏移 */
        CK(type_super_add(c2, s3, b2, 18) == 0 && type_super_add(c2, s3, d2, 36) == 1);
        CK(!type_class_same(s, s3));
        s3 = mkclass(c2, "S6", g, 2, 2, 1);                          /* 基类顺序不同 */
        CK(type_super_add(c2, s3, d2, 27) == 0 && type_super_add(c2, s3, b2, 18) == 1);
        CK(!type_class_same(s, s3));
        s3 = mkclass(c2, "S7", g, 2, 2, 1);                          /* 基类个数不同 */
        CK(type_super_add(c2, s3, b2, 18) == 0);
        CK(!type_class_same(s, s3));
        s6 = mkclass(c2, "S8", g, 2, 1, 1);                          /* 槽数不同 */
        CK(type_super_add(c2, s6, b2, 18) == 0 && type_super_add(c2, s6, d2, 27) == 1);
        CK(!type_class_same(s, s6));
        CK(type_class_same(s2, mkclass(c2, "S", g, 2, 0, 0)));        /* 驻留：仍是同一个 s2 */
        type_ctx_free(c2);
    }
    /* union 也可以标成类 */
    u = type_struct_incomplete(c, "UU", 1);
    CK(type_class_set(c, u) && type_is_class(u) && type_vslot_add(c, u, "u") == 0);
    /* 守卫：非结构类型 */
    CK(!type_class_set(c, i) && !type_class_set(c, NULL) && !type_class_set(NULL, s));
    CK(!type_class_set(c, type_ptr(c, i, 0)));
    CK(!type_is_class(i) && !type_is_class(NULL) && type_class_info(i) == NULL && type_class_info(NULL) == NULL);
    CK(type_vslot_add(c, i, "x") == -1 && type_vslot_add(c, NULL, "x") == -1 && type_vslot_count(i) == 0);
    CK(type_vslot_add(NULL, s, "x") == -1);
    CK(type_super_count(i) == 0 && type_super_type(NULL, 0) == NULL && type_super_offset(NULL, 0) == 0);
    /* 基类身份按 tag 比：两方都无 tag 视为同一个；一方有一方没有则不同 */
    {
        TypeField g1[1];
        Type *n1, *n2, *ca, *cb, *cd;
        g1[0] = fld[0];
        n1 = type_struct(c, NULL, 0, fld, 1, 1);            /* 无 tag 的结构 */
        n2 = type_struct(c, NULL, 0, fld, 1, 1);
        ca = type_struct(c, "CA", 0, fld, 1, 1);
        cb = type_struct(c, "CB", 0, fld, 1, 1);
        cd = type_struct(c, "CD", 0, fld, 1, 1);
        CK(type_class_set(c, ca) && type_class_set(c, cb) && type_class_set(c, cd));
        CK(type_super_add(c, ca, n1, 9) == 0 && type_super_add(c, cb, n2, 9) == 0);
        CK(n1 != n2 && type_class_same(ca, cb));            /* 两个无 tag 的基类：按无 tag 视为同一个 */
        CK(type_super_add(c, cd, b, 9) == 0);
        CK(!type_class_same(ca, cd) && !type_class_same(cd, ca));
    }
    CK(!type_has_ntrivial_dtor(i) && !type_has_ntrivial_dtor(NULL));
    type_ctx_free(c);
}

static void t_m1_error(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT);
    Type *e = kTypeError;
    TypeField fld[1];
    Type *pa[1];
    sec("m1err");
    /* 单例：静态只读，不属于任何上下文 */
    CK(e != NULL && type_error() == e && kTypeError == type_error() && type_error() == type_error());
    CK(type_is_error(e) && type_kind(e) == TY_ERROR);
    CK(!type_is_error(NULL) && !type_is_error(i) && !type_is_error(type_basic(c, TY_VOID)));
    CK(type_basic(c, TY_ERROR) == NULL);                 /* 只此一个：不经工厂产生 */
    CK(type_size(e) == 0 && type_align(e) == 1);
    CK(type_base(e) == NULL && type_quals(e) == 0 && !type_is_volatile(e) && !type_is_ref(e));
    CK(type_member_class(e) == NULL && type_array_len(e) == -1 && type_nparams(e) == 0);
    /* 传播而非 NULL：以毒化类型为成分构造派生类型，结果仍是毒化类型本身 */
    CK(type_ptr(c, e, 0) == e);
    CK(type_array(c, e, 3, 0) == e && type_array(c, i, 3, 0) != e);
    CK(type_ref(c, e, 0) == e && type_ref(c, e, 1) == e);
    CK(type_complex(c, e) == e);
    CK(type_bitfield(c, e, 0, 1) == e);
    CK(type_func(c, e, NULL, 0, 0) == e);                /* 返回类型毒化 */
    pa[0] = i;
    CK(type_func(c, i, pa, 1, 0) != e && !type_is_error(type_func(c, i, pa, 1, 0)));
    pa[0] = e;
    CK(type_func(c, i, pa, 1, 0) == e);                  /* 形参毒化 */
    fld[0].name = "x";
    fld[0].type = e;
    fld[0].bit_pos = 0;
    fld[0].bit_size = 0;
    CK(type_struct(c, "Bad", 0, fld, 1, 1) == e);        /* 字段毒化 */
    CK(type_memptr(c, e, i) == e);
    CK(type_memptr(c, i, e) == e);                       /* 成员类型毒化：先于「所属方必须是结构」判 */
    CK(type_memptr(c, i, i) == NULL);                    /* 没有毒化成分时照旧拒绝 */
    CK(type_usual_arith(c, e, i) == e && type_usual_arith(c, i, e) == e);
    CK(type_usual_arith(c, i, i) == i);
    CK(type_qualified(c, e, TQ_CONST) == e && type_qualified(NULL, e, TQ_CONST) == e);
    /* 等价：只与自己相等。级联诊断的抑制是 sema 的策略，不放在这里 */
    CK(type_compatible(e, e) && !type_compatible(e, i) && !type_compatible(i, e) && !type_compatible(e, NULL));
    /* 不属于任何上下文：上下文释放后单例照常可用 */
    type_ctx_free(c);
    CK(type_error() == e && type_is_error(e));
    CK(eqs(e, "<error>"));
    c = type_ctx_new(NULL);
    CK(type_ptr(c, e, 0) == e);
    type_ctx_free(c);
    type_ctx_free(NULL);
}

/* ================= M2-3b C1：按名引用的不透明类型（2026-12-07）=================
 * 说明符只认得名字的三类（关键字类型 va_list、C23 auto 的推断标记、被回落支接受的未知类型名）：
 * 此前 type_from_string 认不出名字返回 NULL，这些类型串往返不出来。这里盯住：同名驻留、
 * 布局按一个字、打印名字本身、指针 / 数组 / 函数签名 / 限定副本上包得住、兼容只认同名、
 * 字符串解析那条路不产生它。 */
static void t_c1_opaque(void)
{
    TypeCtx *c = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT);
    Type *va = type_opaque(c, "va_list");
    Type *va2 = type_opaque(c, "va_list");
    Type *au = type_opaque(c, "auto");
    Type *p, *a, *q, *f;
    Type *pa[1];
    sec("c1opaque");
    CK(va != NULL && va2 == va && au != NULL && au != va);
    CK(type_kind(va) == TY_OPAQUE && type_base(va) == NULL && type_array_len(va) == -1);
    CK(type_opaque_name(va) && !strcmp(type_opaque_name(va), "va_list"));
    CK(type_opaque_name(au) && !strcmp(type_opaque_name(au), "auto"));
    CK(type_opaque_name(i) == NULL && type_opaque_name(NULL) == NULL);
    CK(type_opaque(NULL, "x") == NULL && type_opaque(c, NULL) == NULL && type_opaque(c, "") == NULL);
    /* 布局按一个字；不是聚合体、不是引用、不是毒化 */
    CK(type_size(va) == 9 && type_align(va) == 9 && type_quals(va) == 0 && !type_is_volatile(va));
    CK(!type_is_error(va) && !type_is_ref(va) && !type_is_vla(va) && type_struct_info(va) == NULL);
    CK(type_nparams(va) == 0 && type_member_class(va) == NULL && type_ret(va) == NULL);
    /* 打印名字本身；包一层指针 / 数组之后与基本类型同一写法 */
    CK(eqs(va, "va_list") && eqs(au, "auto"));
    p = type_ptr(c, va, 0);
    a = type_array(c, va, 3, 0);
    CK(p != NULL && a != NULL && eqs(p, "va_list*") && eqs(a, "va_list[3]"));
    CK(type_size(p) == 9 && type_size(a) == 27 && type_base(p) == va && type_base(a) == va);
    /* 驻留：同名同类型；异名不同类型 */
    CK(type_ptr(c, type_opaque(c, "va_list"), 0) == p);
    CK(type_ptr(c, au, 0) != p && !type_compatible(type_ptr(c, au, 0), p));
    /* 兼容只认同名 */
    CK(type_compatible(va, va) && type_compatible(va, type_opaque(c, "va_list")));
    CK(!type_compatible(va, au) && !type_compatible(va, i) && !type_compatible(va, NULL));
    /* 限定副本：带 volatile，名字与布局不变 */
    q = type_qualified(c, va, TQ_VOLATILE);
    CK(q != NULL && q != va && type_is_volatile(q) && type_size(q) == 9 && eqs(q, "va_list"));
    CK(type_compatible(q, va));
    /* 作返回类型与形参类型都构造得出 */
    pa[0] = va;
    f = type_func(c, va, pa, 1, 0);
    CK(f != NULL && type_ret(f) == va && type_param(f, 0) == va);
    /* 不参与常用算术转换 */
    CK(type_usual_arith(c, va, i) == NULL && type_usual_arith(c, va, va) == NULL);
    /* 字符串解析那条路不产生它：认不出名字照旧 NULL */
    CK(type_from_string(c, "va_list", node_cb) == NULL);
    CK(type_from_string(c, "auto", node_cb) == NULL);
    /* 跨上下文：同名是另一个类型 */
    type_ctx_free(c);
    c = type_ctx_new(NULL);
    CK(type_opaque(c, "va_list") != NULL && type_opaque(c, "va_list") != va);
    type_ctx_free(c);
}

/* ================= M1 ③：TypeCtx 接 Arena（2026-12-05）=================
 * 绑定模式下经公开的 Arena 字段白盒观察持久池：重复构造不增长、草稿（声明符解析 /
 * 字符串解析的工作副本）不漏进持久池、上下文释放后类型随池存活。宿主 ASan 列同时
 * 盯住泄漏与重复释放。 */
static void t_arena_ctx(void)
{
    TypeCtx *c;
    Type *i, *p, *s;
    TypeField fld[2];
    DeclToken tk[5];
    DeclResult r;
    int pos = 0;
    size_t live0, nb0;
    Arena pool;
    sec("m1arena");
    /* ---- 自有模式：NULL = 上下文自有一个持久池 ---- */
    c = type_ctx_new(NULL);
    i = type_basic(c, TY_INT);
    p = type_ptr(c, i, 0);
    s = type_struct_incomplete(c, "S", 0);
    CK(type_ctx_new(NULL) != c);                      /* 各自独立的上下文 */
    type_ctx_free(c);
    /* ---- 绑定模式：节点从调用方的池里取；上下文释放后类型随池存活 ---- */
    arena_init(&pool, 0);
    c = type_ctx_new(&pool);
    CK(c != NULL && pool.chain == NULL && pool.nblocks == 0);   /* 建上下文本身不动持久池 */
    i = type_basic(c, TY_INT);
    p = type_ptr(c, i, 0);
    CK(pool.nblocks >= 1 && arena_check(&pool) == 0);
    /* 重复构造：候选被回退，池不增长 */
    live0 = pool.live;
    nb0 = pool.nblocks;
    CK(type_basic(c, TY_INT) == i);
    CK(type_ptr(c, i, 0) == p);
    CK(type_basic(c, TY_INT) == i && type_ptr(c, type_ptr(c, i, 0), 0) == type_ptr(c, p, 0));
    CK(type_ptr(c, i, 3) != p && type_ptr(c, i, 3) != NULL);   /* 新类型才占池 */
    live0 = pool.live;
    nb0 = pool.nblocks;
    CK(type_basic(c, TY_LONG) != NULL);
    CK(pool.live > live0);
    /* 字符串解析与声明符解析走草稿池：持久池不长 */
    live0 = pool.live;
    nb0 = pool.nblocks;
    CK(type_from_string(c, "int", NULL) == i);
    CK(type_from_string(c, "int*", NULL) == p);
    CK(type_from_string(c, "long", NULL) == type_basic(c, TY_LONG));
    CK(type_from_string(c, "bogus", NULL) == NULL);
    CK(type_from_string(c, "int[", NULL) == NULL);
    CK(pool.live == live0 && pool.nblocks == nb0);
    /* 声明符解析：中间表在草稿池，构造出来的类型在持久池 */
    memset(tk, 0, sizeof tk);
    tk[0].kind = DT_IDENT;
    tk[0].text = "x";
    tk[1].kind = DT_LBRACK;
    tk[2].kind = DT_NUM;
    tk[2].num = 3;
    tk[3].kind = DT_RBRACK;
    pos = 0;
    CK(decl_parse(c, i, tk, 4, &pos, 0, &r));
    CK(type_kind(r.type) == TY_ARRAY && type_array_len(r.type) == 3 && r.name == tk[0].text);
    CK(type_from_string(c, "int[3]", NULL) == r.type);          /* 与字符串桥构造出来的是同一个（驻留） */
    pos = 0;
    CK(!decl_parse(c, i, tk, 3, &pos, 0, &r));                  /* 解析失败 */
    pos = 0;
    CK(!decl_parse(c, NULL, tk, 4, &pos, 0, &r));
    memset(tk, 0, sizeof tk);
    tk[0].kind = DT_IDENT;
    tk[0].text = "f";
    tk[1].kind = DT_LPAREN;
    tk[2].kind = DT_TYPE;
    tk[2].type = i;
    tk[3].kind = DT_COMMA;
    tk[4].kind = DT_TYPE;
    tk[4].type = p;
    pos = 0;
    CK(decl_parse(c, i, tk, 5, &pos, 0, &r) == 0);              /* 缺右括号：失败且不留草稿 */
    pos = 0;
    CK(decl_parse(c, NULL, tk, 5, &pos, 0, &r) == 0);
    CK(pool.live > live0);                                      /* 只有新类型占了池 */
    /* 结构体与类元数据在持久池 */
    fld[0].name = "a";
    fld[0].type = i;
    fld[0].bit_pos = 0;
    fld[0].bit_size = 0;
    fld[1] = fld[0];
    fld[1].name = "b";
    fld[1].type = p;
    s = type_struct_incomplete(c, "S", 0);
    CK(type_class_set(c, s) && type_vslot_add(c, s, "run") == 0);
    CK(type_struct_complete(c, s, fld, 2));
    CK(type_size(s) == 18 && type_vslot_find(s, "run") == 0);
    CK(type_struct_complete(NULL, s, fld, 2) == 0);
    CK(type_struct_complete(c, NULL, fld, 2) == 0);
    CK(type_vslot_add(NULL, s, "x") == -1 && type_super_add(NULL, s, s, 0) == -1);
    CK(!type_class_set(NULL, s));
    /* 限定副本也在持久池 */
    live0 = pool.live;
    CK(type_qualified(c, i, TQ_CONST) != i);
    CK(pool.live > live0);
    live0 = pool.live;
    CK(type_qualified(c, i, TQ_CONST) == type_qualified(c, i, TQ_CONST));   /* 重复：不增长 */
    CK(pool.live == live0);
    CK(arena_check(&pool) == 0);
    type_ctx_free(c);
    CK(type_kind(p) == TY_PTR && type_base(p) == i && type_vslot_find(s, "run") == 0);   /* 随池存活 */
    CK(eqs(p, "int*"));
    type_ctx_free(NULL);
    /* 绑定模式下上下文可先释放、池再销毁；ASan 列不许有泄漏 / 重复释放 */
    arena_destroy(&pool);
}


/* ================= M3-3c 层 1 接入前的保护（用户 2026-12-10 裁决二）=================
 * type_compatible / type_struct_same 在生产路径上没有调用点（覆盖率里是从未执行的函数），接进
 * HIR 校验器层 1 之前各补 3 个正例 + 3 个反例，对准层 1 的用法：
 *   type_compatible  —— 调用点实参类型与签名形参类型比；
 *   type_struct_same —— 两份结构体类型的结构等价比。
 * 同时钉住两条口径（层 1 的设计必须照顾到）：
 *   ① type_compatible 是严格同型判定，不做隐式转换：int 对 unsigned、char 对 int、int 对 long long
 *      都是 0，数组对指针也是 0（不退化）。层 1 比实参之前要先按 C 的实参转换规则归一，否则合法调用全报错。
 *   ② 结构体在 type_compatible 下按 sdef 身份比：字段逐一相同、标签也相同的两个对象（跨上下文）
 *      是 0；type_struct_same 下是 1。 */
static void t_l1_callsig(void)
{
    TypeCtx *c = type_ctx_new(NULL), *c2 = type_ctx_new(NULL);
    Type *i = type_basic(c, TY_INT), *u = type_basic(c, TY_UINT);
    Type *ch = type_basic(c, TY_CHAR), *l = type_basic(c, TY_LLONG);
    Type *pi = type_ptr(c, i, 0);
    TypeField f[2], g[2];
    Type *s, *t, *s2, *u2, *fa, *fb, *fc;
    Type *pa[2];
    sec("l1_callsig");
    memset(f, 0, sizeof f);
    memset(g, 0, sizeof g);
    f[0].name = "a"; f[0].type = i;
    f[1].name = "b"; f[1].type = ch;
    g[0].name = "a"; g[0].type = l;             /* 同名同数量，类型不同 */
    g[1].name = "b"; g[1].type = ch;
    s = type_struct(c, "S", 0, f, 2, 1);
    t = type_struct(c, "T", 0, f, 2, 1);        /* 字段相同、标签不同 */
    pa[0] = i; pa[1] = ch;
    fa = type_func(c, i, pa, 2, 1);
    fb = type_func(c, i, pa, 2, 1);             /* 同签名，分开构造 */
    fc = type_func(c, i, pa, 2, 0);             /* 只差变参 */

    /* type_compatible：正例 3 */
    CK(type_compatible(i, i) == 1);                                     /* 形参 int，实参 int */
    CK(type_compatible(type_ptr(c, s, 0), type_ptr(c, s, 0)) == 1);     /* 形参 struct S *，实参同一个 S 的指针 */
    CK(type_compatible(type_ptr(c, fa, 0), type_ptr(c, fb, 0)) == 1);   /* 形参函数指针，实参同签名的函数指针 */
    /* type_compatible：反例 3 */
    CK(type_compatible(i, s) == 0 && type_compatible(s, i) == 0);       /* int 对 struct S */
    CK(type_compatible(type_ptr(c, s, 0), type_ptr(c, t, 0)) == 0);     /* struct S * 对 struct T *：字段相同也不行 */
    CK(type_compatible(pi, type_ptr(c, ch, 0)) == 0);                   /* int * 对 char * */
    /* 口径 ①：严格同型，不做隐式转换，不退化 */
    CK(type_compatible(i, u) == 0 && type_compatible(ch, i) == 0 && type_compatible(i, l) == 0);
    CK(type_compatible(type_array(c, i, 3, 0), pi) == 0);
    CK(type_compatible(fa, fc) == 0);                                   /* 变参与否是签名的一部分 */
    /* 口径 ②：跨上下文——结构相同、指针不同 */
    s2 = type_struct(c2, "S", 0, f, 2, 1);
    CK(type_compatible(s, s2) == 0 && type_struct_same(s, s2) == 1);

    /* type_struct_same：正例 3 */
    CK(type_struct_same(s, type_struct(c, "S2", 0, f, 2, 1)) == 1);     /* 同字段、不同标签 */
    CK(type_struct_same(s, s2) == 1);                                   /* 跨上下文的同名结构体 */
    u2 = type_struct(c2, "U2", 0, f, 2, 1);
    CK(type_struct_same(s, u2) == 1 && type_struct_same(u2, s) == 1);   /* 对称 */
    /* type_struct_same：反例 3 */
    CK(type_struct_same(s, type_struct(c, "S3", 0, g, 2, 1)) == 0);     /* 同名同数量，字段类型不同 */
    CK(type_struct_same(s, type_struct(c, "S4", 0, f, 1, 1)) == 0);     /* 字段数不同 */
    CK(type_struct_same(s, type_struct_incomplete(c, "S5", 0)) == 0);   /* 完整性不同 */
    type_ctx_free(c2);
    type_ctx_free(c);
}

int main(void)
{
    TypeCtx *ctx = type_ctx_new(NULL);
    CK(ctx != NULL);

    Type *ch = type_basic(ctx, TY_CHAR);
    Type *i = type_basic(ctx, TY_INT);
    Type *u = type_basic(ctx, TY_UINT);
    Type *ll = type_basic(ctx, TY_LLONG);
    Type *f = type_basic(ctx, TY_FLOAT);
    Type *d = type_basic(ctx, TY_DOUBLE);

    CK(type_size(ch) == 1 && type_align(ch) == 1);
    CK(type_size(i) == 9 && type_align(i) == 9);
    CK(type_size(u) == 9 && type_size(ll) == 9);
    CK(type_size(f) == 9 && type_size(d) == 9);

    Type *pi = type_ptr(ctx, i, 0);
    CK(type_kind(pi) == TY_PTR);
    CK(type_size(pi) == 9 && type_align(pi) == 9);
    CK(type_base(pi) == i);
    CK(pi == type_ptr(ctx, i, 0));
    CK(pi != type_ptr(ctx, i, TQ_CONST));

    Type *a = type_array(ctx, i, 3, 0);
    CK(type_kind(a) == TY_ARRAY);
    CK(type_size(a) == 27 && type_align(a) == 9);
    CK(type_array_len(a) == 3 && !type_is_vla(a));
    CK(type_base(a) == i);

    Type *va = type_array(ctx, i, -1, 1);
    CK(type_is_vla(va));
    CK(type_size(va) == 0);

    TypeField fs[2];
    fs[0].name = "c";
    fs[0].type = ch;
    fs[0].bit_pos = 0;
    fs[0].bit_size = 0;
    fs[1].name = "x";
    fs[1].type = i;
    fs[1].bit_pos = 0;
    fs[1].bit_size = 0;
    Type *st = type_struct(ctx, "S", 0, fs, 2, 1);
    CK(type_kind(st) == TY_STRUCT);
    CK(type_size(st) == 18 && type_align(st) == 9);
    CK(type_field_offset(st, 0) == 0);
    CK(type_field_offset(st, 1) == 9);
    CK(type_struct_same(st, type_struct(ctx, "S2", 0, fs, 2, 1)));

    Type *un = type_struct(ctx, "U", 1, fs, 2, 1);
    CK(type_kind(un) == TY_UNION);
    CK(type_size(un) == 9 && type_align(un) == 9);

    Type *bf = type_bitfield(ctx, u, 3, 5);
    CK(type_kind(bf) == TY_BITFIELD);
    CK(type_bit_pos(bf) == 3 && type_bit_size(bf) == 5);
    CK(type_size(bf) == 9 && type_align(bf) == 9);

    Type *b64 = type_bitint(ctx, 64, 0);
    Type *b65 = type_bitint(ctx, 65, 0);
    Type *b512 = type_bitint(ctx, 512, 0);
    Type *b4096 = type_bitint(ctx, 4096, 0);
    CK(type_kind(b64) == TY_BITINT && type_bit_width(b64) == 64);
    CK(type_size(b64) == 9);
    CK(type_size(b65) == 18);
    CK(type_size(b512) == 72);
    CK(type_size(b4096) == 576);
    CK(type_align(b512) == 9);
    CK(b512 != type_bitint(ctx, 512, 1));

    Type *cx = type_complex(ctx, d);
    CK(type_kind(cx) == TY_COMPLEX);
    CK(type_base(cx) == d);
    CK(type_size(cx) == 18 && type_align(cx) == 9);

    Type *params[2] = { i, ch };
    Type *fn = type_func(ctx, i, params, 2, 1);
    CK(type_kind(fn) == TY_FUNC);
    CK(type_nparams(fn) == 2 && type_variadic(fn));
    CK(type_ret(fn) == i && type_param(fn, 1) == ch);

    CK(type_compatible(i, i));
    CK(!type_compatible(i, u));
    CK(type_compatible(pi, type_ptr(ctx, i, 0)));
    CK(type_compatible(a, type_array(ctx, i, 3, 0)));
    CK(type_compatible(b64, type_bitint(ctx, 64, 0)));

    CK(type_usual_arith(ctx, ch, i) == i);
    CK(type_usual_arith(ctx, u, i) == u);
    CK(type_usual_arith(ctx, f, i) == f);
    CK(type_usual_arith(ctx, d, f) == d);


    {
        DeclToken t[] = {
            {DT_STAR, 0, 0, 0}, {DT_IDENT, "a", 0, 0},
            {DT_LBRACK, 0, 0, 0}, {DT_NUM, 0, 3, 0},
            {DT_RBRACK, 0, 0, 0}
        };
        DeclResult r;
        int pos = 0;
        CK(decl_parse(ctx, i, t, 5, &pos, 0, &r));
        CK(type_kind(r.type) == TY_ARRAY);
        CK(type_size(r.type) == 27);
        CK(type_kind(type_base(r.type)) == TY_PTR);
        CK(!strcmp(r.name, "a"));
    }
    {
        DeclToken t[] = {
            {DT_LPAREN, 0, 0, 0}, {DT_STAR, 0, 0, 0},
            {DT_IDENT, "a", 0, 0}, {DT_RPAREN, 0, 0, 0},
            {DT_LBRACK, 0, 0, 0}, {DT_NUM, 0, 3, 0},
            {DT_RBRACK, 0, 0, 0}
        };
        DeclResult r;
        int pos = 0;
        CK(decl_parse(ctx, i, t, 7, &pos, 0, &r));
        CK(type_kind(r.type) == TY_PTR);
        CK(type_kind(type_base(r.type)) == TY_ARRAY);
        CK(type_size(type_base(r.type)) == 27);
    }
    {
        DeclToken t[] = {
            {DT_LPAREN, 0, 0, 0}, {DT_STAR, 0, 0, 0},
            {DT_IDENT, "f", 0, 0}, {DT_RPAREN, 0, 0, 0},
            {DT_LPAREN, 0, 0, 0}, {DT_TYPE, 0, 0, i},
            {DT_COMMA, 0, 0, 0}, {DT_TYPE, 0, 0, ch},
            {DT_RPAREN, 0, 0, 0}
        };
        DeclResult r;
        int pos = 0;
        CK(decl_parse(ctx, i, t, 9, &pos, 0, &r));
        CK(type_kind(r.type) == TY_PTR);
        CK(type_kind(type_base(r.type)) == TY_FUNC);
        CK(type_ret(type_base(r.type)) == i);
        CK(type_nparams(type_base(r.type)) == 2);
        CK(type_param(type_base(r.type), 1) == ch);
    }
    {
        DeclToken t[] = {
            {DT_IDENT, "f", 0, 0}, {DT_LPAREN, 0, 0, 0},
            {DT_TYPE, 0, 0, i}, {DT_COMMA, 0, 0, 0},
            {DT_ELLIPSIS, 0, 0, 0}, {DT_RPAREN, 0, 0, 0}
        };
        DeclResult r;
        int pos = 0;
        CK(decl_parse(ctx, i, t, 6, &pos, 0, &r));
        CK(type_kind(r.type) == TY_FUNC);
        CK(type_variadic(r.type));
        CK(type_nparams(r.type) == 1);
    }
    {
        DeclToken t[] = {
            {DT_LPAREN, 0, 0, 0}, {DT_STAR, 0, 0, 0},
            {DT_RPAREN, 0, 0, 0}, {DT_LBRACK, 0, 0, 0},
            {DT_NUM, 0, 3, 0}, {DT_RBRACK, 0, 0, 0}
        };
        DeclResult r;
        int pos = 0;
        CK(decl_parse(ctx, i, t, 6, &pos, 1, &r));
        CK(r.name == NULL);
        CK(type_kind(r.type) == TY_PTR);
        CK(type_kind(type_base(r.type)) == TY_ARRAY);
    }
    {
        DeclToken t[] = {
            {DT_IDENT, "a", 0, 0}, {DT_LBRACK, 0, 0, 0},
            {DT_VLA, 0, 0, 0}, {DT_RBRACK, 0, 0, 0}
        };
        DeclResult r;
        int pos = 0;
        CK(decl_parse(ctx, i, t, 4, &pos, 0, &r));
        CK(type_kind(r.type) == TY_ARRAY);
        CK(type_is_vla(r.type));
        CK(type_size(r.type) == 0);
    }


    {
        Type *node = type_struct_incomplete(ctx, "Node", 0);
        G_NODE = node;
        TypeField nf[2];
        nf[0].name = "next";
        nf[0].type = type_ptr(ctx, node, 0);
        nf[0].bit_pos = 0;
        nf[0].bit_size = 0;
        nf[1].name = "v";
        nf[1].type = i;
        nf[1].bit_pos = 0;
        nf[1].bit_size = 0;
        CK(type_struct_complete(ctx, node, nf, 2));
        CK(type_size(node) == 18);
        CK(type_from_string(ctx, "struct Node", node_cb) == node);
        CK(type_size(type_from_string(ctx, "int*[3]", node_cb)) == 27);
        CK(type_size(type_from_string(ctx, "int[3]*", node_cb)) == 9);
        CK(type_size(type_from_string(ctx, "unsigned", node_cb)) == 9);
        CK(type_size(type_from_string(ctx, "__tint2", node_cb)) == 4);
        CK(type_size(type_from_string(ctx, "__tbool", node_cb)) == 1);
        {
            char *s1 = type_to_string(type_from_string(ctx, "int*[3]", node_cb));
            CK(s1 && !strcmp(s1, "int*[3]"));
            free(s1);
        }
    }

    /* ---- M1 白盒补测 ---- */
    t_guards();
    t_cross();
    t_quals();
    t_names();
    t_from_string();
    t_decl();
    t_layout();
    t_intern();
    t_arith();
    /* ---- M1 ② 类型原语扩充 ---- */
    t_m1_ref();
    t_m1_memptr();
    t_m1_class();
    t_m1_error();
    t_arena_ctx();                 /* M1 ③ */
    t_c1_opaque();                 /* M2-3b C1 */
    t_l1_callsig();               /* M3-3c 层 1 接入前的保护（裁决二） */
    printf("checks: %d\n", ck_no);
    type_ctx_free(ctx);
    if (fails) {
        printf("type unit: %d FAIL\n", fails);
        return 1;
    }
    printf("type unit: PASS\n");
    return 0;
}
