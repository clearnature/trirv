/* cpp_lower_emit.c —— 0.1.6 P2：arena/类型渲染/输出装配基座。
 * 对齐 cpp_lower.py 27-62 / 559-568 + cpp_emit.py 装配规则。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

char *lo_alloc(size_t n) {
    char *p = malloc(n ? n : 1);
    if (!p) { fprintf(stderr, "lower: OOM\n"); abort(); }
    return p;
}

char *lo_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = lo_alloc(n);
    memcpy(p, s, n);
    return p;
}

char *lo_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *p = lo_alloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(p, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return p;
}

void l_bug(const char *what) {
    fprintf(stderr, "lower: 内部不变式违反：%s\n", what);
    abort();
}

/* ---- 输出装配（cpp_emit.py：parts 以 "\n\n" 连接）---- */
static char *OUT;
static size_t OUT_N, OUT_CAP;

void lo_reset_out(void) {
    OUT = NULL;
    OUT_N = OUT_CAP = 0;
}

static void sb_put(const char *s, size_t n) {
    if (OUT_N + n + 1 > OUT_CAP) {
        size_t cap = OUT_CAP ? OUT_CAP : 65536;
        while (cap < OUT_N + n + 1) cap *= 2;
        OUT = realloc(OUT, cap);
        OUT_CAP = cap;
    }
    memcpy(OUT + OUT_N, s, n);
    OUT_N += n;
    OUT[OUT_N] = 0;
}

void lo_emit_unit(const char *unit) {
    if (!unit) return;
    if (OUT_N) sb_put("\n\n", 2);
    sb_put(unit, strlen(unit));
}

const char *lo_out(void) { return OUT ? OUT : ""; }

/* ---- 名字/类型渲染 ---- */
char *l_flat(const char *n) {
    const char *in = n ? n : "";
    char *b = lo_alloc(strlen(in) + 1);
    char *o = b;
    for (const char *q = in; *q; q++) {
        if (q[0] == ':' && q[1] == ':') { *o++ = '_'; q++; }
        else *o++ = *q;
    }
    *o = 0;
    return b;
}

char *l_type_c(CType *ty) {
    if (!ty) return lo_strdup("void");
    if (ctype_kind(ty) == CTY_PTR)
        return lo_printf("%s *", l_type_c(ctype_pointee(ty)));
    char *s;
    if (ctype_kind(ty) == CTY_CLASS)
        s = lo_printf("struct %s", l_flat(ctype_name(ty)));
    else
        s = lo_strdup(ctype_kind(ty) == CTY_INT ? "int"
                      : ctype_kind(ty) == CTY_CHAR ? "char"
                      : ctype_kind(ty) == CTY_BOOL ? "bool" : "void");
    return ctype_is_const(ty) ? lo_printf("const %s", s) : s;
}

char *l_render_ret(CType *ty) {
    if (ty && ctype_kind(ty) == CTY_REF)
        return lo_printf("%s *", l_type_c(ctype_pointee(ty)));
    return l_type_c(ty);
}

char *l_decl_param(CType *pty, const char *pn) {
    if (pty && ctype_kind(pty) == CTY_REF)
        return lo_printf("%s *%s", l_type_c(ctype_pointee(pty)), pn);
    return lo_printf("%s %s", l_type_c(pty), pn);
}

CType *l_obj_as_ref(CType *ty) {
    /* 按值类形参保持值语义；引用形参本身是 CTY_REF（对齐 Python 0.1.35）。 */
    return ty;
}

/* 对齐 cpp_lower.py has_call：物化两步发射判定 */
int l_has_call(Node *e) {
    if (!e) return 0;
    switch (e->k) {
    case NK_NAMEDCAST: return l_has_call(e->a);
    case NK_NEW: return e->sig != NULL;
    case NK_METHODCALL:
    case NK_FREECALL: return 1;
    case NK_BIN: return l_has_call(e->a) || l_has_call(e->b);
    case NK_UN: return l_has_call(e->a);
    case NK_ASSIGN: return l_has_call(e->a) || l_has_call(e->b);
    case NK_COND:                          /* 2026-12-05 第一档 */
        return l_has_call(e->a) || l_has_call(e->b) || l_has_call(e->c);
    case NK_INCDEC: return l_has_call(e->a);
    case NK_MEMBER: return l_has_call(e->a);   /* f()->m / g().m：接收者调用（2026-12-05） */
    default: return 0;
    }
}
