/* P1 Type ADT 主机单元测试（TDD RED 先于 cc/trirv_type.c 实现）。
 * 只依赖 trirv_type.h 的公开 API；由 tests/trirv_cc_type_unit.py
 * 用宿主 cc 编译运行。 */
#include "trirv_type.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
static TypeCtx *G_CTX;
static Type *G_NODE;

static Type *node_cb(const char *tag)
{
    if (!strcmp(tag, "struct Node"))
        return G_NODE;
    return NULL;
}

#define CK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        fails++; \
    } \
} while (0)

int main(void)
{
    TypeCtx *ctx = type_ctx_new();
    G_CTX = ctx;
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
        CK(type_struct_complete(node, nf, 2));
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

    type_ctx_free(ctx);
    if (fails) {
        printf("type unit: %d FAIL\n", fails);
        return 1;
    }
    printf("type unit: PASS\n");
    return 0;
}
