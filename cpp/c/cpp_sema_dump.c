/* cpp_sema_dump.c —— 0.1.6 P0：sema 注记 TSV 投影（差分验收用）。
 * 与 tests/_sema_dump.py 逐行同格式；Python 侧禁用 _mat_*（P1 前）。
 * 目的：lower 消费的每条注记在两侧恒等（sty/lval/ref_kind/bind/owner/
 * sig/sig_owner/recv_base/up_base/dc_kind/ti/call/RAII 等）。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static char TY_S_BUFS[8][256];
static int TY_S_K = 0;
static const char *ty_s(CType *t) {
    char *b = TY_S_BUFS[TY_S_K = (TY_S_K + 1) % 8];
    if (!t) { snprintf(b, 256, "-"); return b; }
    const char *pre = ctype_is_const(t) ? "k" : "";
    switch (type_kind(t)) {
    case TY_INT: snprintf(b, 256, "%si", pre); break;
    case TY_CHAR: snprintf(b, 256, "%sc", pre); break;
    case TY_BOOL: case TY_TBOOL: snprintf(b, 256, "%sb", pre); break;
    case TY_VOID: snprintf(b, 256, "%sv", pre); break;
    case TY_STRUCT: case TY_UNION:
        snprintf(b, 256, "%sC(%s)", pre, ctype_name(t) ? ctype_name(t) : "?"); break;
    case TY_LVAL_REF: case TY_RVAL_REF: {
        char in[220]; snprintf(in, sizeof(in), "%s", ty_s(ctype_pointee(t)));
        snprintf(b, 256, "%sR(%s)", pre, in); break;
    }
    case TY_PTR: {
        char in[220]; snprintf(in, sizeof(in), "%s", ty_s(ctype_pointee(t)));
        snprintf(b, 256, "%sP(%s)", pre, in); break;
    }
    default: snprintf(b, 256, "%s?", pre); break;
    }
    return b;
}

static char rk_c(int rk) {
    switch (rk) {
    case RK_VAR: return 'v';
    case RK_MEMBER: return 'm';
    case RK_STATIC: return 's';
    case RK_CLASS: return 'c';
    default: return 'n';
    }
}

static char bind_c(int b) {
    switch (b) {
    case BIND_REF: return 'R';
    case BIND_ADDR: return 'A';
    case BIND_DEREF: return 'D';
    case BIND_VALUE: return 'V';
    case BIND_MAT: return 'M';
    default: return 'n';
    }
}

static void dump_expr(Node *e, int d);
static void dump_stmt(Node *s, int d);
static void ind(int d);
static void dump_chain(Node *s, int d) {
    for (; s; s = s->next) dump_stmt(s, d);
}

/* 函数体顶层：parser 产 NK_BLOCK 包装；Python 侧为语句 list → 解包对齐 */
static void dump_body(Node *b, int d) {
    if (b && b->k == NK_BLOCK) dump_chain(b->items, d);
    else dump_chain(b, d);
}

static void head(const char *tag, Node *e, int d) {
    (void)e;
    for (int i = 0; i < d; i++) printf("  ");
    printf("%s", tag);
}
static void ind(int d) { for (int i = 0; i < d; i++) printf("  "); }

static void dump_expr(Node *e, int d) {
    if (!e) { head("E nil\n", NULL, d); return; }
    head("E", e, d);
    /* tri-tcc 第二列上限：单调用 ≤8 实参（其 spike 不支持栈实参）。
     * 拆三段输出；合并后的字节流与单次 printf 完全一致。 */
    printf(" e%d ty=%s lv=%d rk=%c own=%s bd=%c", (int)e->k, ty_s(e->sty),
           e->lval, rk_c(e->ref_kind), e->owner ? e->owner : "-",
           bind_c(e->bind));
    printf(" sg=%s sgo=%s rb=%d ub=%d",
           (e->sig && e->sig->k != NK_CTOR && e->sig->s) ? e->sig->s : "-",
           e->sig_owner ? e->sig_owner : "-", e->recv_base, e->up_base);
    printf(" dc=%d cn=%s ti=%d:%s call=%d", e->dc_kind,
           e->cname ? e->cname : "-",
           (e->k == NK_FREECALL && e->s && !strcmp(e->s, "typeid"))
               ? (e->ti_kind ? 2 : 1) : 0,
           e->ti_class ? e->ti_class : "-", e->call ? 1 : 0);
    printf("\n");
    switch (e->k) {
    case NK_BIN:
        ind(d + 1); printf("BIN %s\n", e->s);
        dump_expr(e->a, d + 1); dump_expr(e->b, d + 1); break;
    case NK_UN:
        ind(d + 1); printf("UN %s\n", e->s);
        dump_expr(e->a, d + 1); break;
    case NK_ASSIGN:
        if (e->s) { ind(d + 1); printf("ASG %s=\n", e->s); }   /* 复合赋值 */
        dump_expr(e->a, d + 1); dump_expr(e->b, d + 1); break;
    case NK_COND:                          /* 2026-12-05 第一档 */
        ind(d + 1); printf("COND\n");
        dump_expr(e->a, d + 1); dump_expr(e->b, d + 1); dump_expr(e->c, d + 1);
        break;
    case NK_INCDEC:
        ind(d + 1); printf("INCDEC %s post=%d\n", e->s, e->f1);
        dump_expr(e->a, d + 1); break;
    case NK_MEMBER:
        ind(d + 1); printf("MEM %s arrow=%d\n", e->s, e->f1);
        dump_expr(e->a, d + 1); break;
    case NK_METHODCALL:
        ind(d + 1); printf("MC %s n=%d\n", e->s, ast_count(e->items));
        dump_expr(e->a, d + 1);
        for (Node *a = e->items; a; a = a->next) dump_expr(a, d + 1);
        break;
    case NK_FREECALL:
        ind(d + 1); printf("FC %s n=%d targs=%d\n", e->s, ast_count(e->items),
               e->ntargs);
        for (Node *a = e->items; a; a = a->next) dump_expr(a, d + 1);
        break;
    case NK_NEW:
        ind(d + 1); printf("NEW %s n=%d\n", e->s, ast_count(e->items));
        for (Node *a = e->items; a; a = a->next) dump_expr(a, d + 1);
        break;
    case NK_NAMEDCAST:
        ind(d + 1); printf("CAST %s to=%s\n", e->s, ty_s(e->ty));
        dump_expr(e->a, d + 1); break;
    case NK_NUM:
        ind(d + 1); printf("NUM %ld\n", e->num); break;
    case NK_STRLIT:
        ind(d + 1); printf("STR %s\n", e->s); break;
    case NK_ID:
        ind(d + 1); printf("ID %s\n", e->s); break;
    case NK_THIS:
        ind(d + 1); printf("THIS\n"); break;
    default:
        printf("  ?? kind=%d\n", (int)e->k); break;
    }
}

static void dump_stmt(Node *s, int d) {
    if (!s) return;
    for (Node *hh = s->hoists; hh; hh = hh->next) {
        ind(d);
        printf("H %s k=%d\n", hh->s, hh->a ? (int)hh->a->k : -1);
    }
    head("S", s, d);
    printf(" k=%d ty=%s", (int)s->k, ty_s(s->ty));
    switch (s->k) {
    case NK_VARDECL:
        printf(" name=%s\n", s->s);
        dump_expr(s->a, d + 1); break;
    case NK_CTORSTMT:
        printf(" cls=%s var=%s sg=%s\n", s->s, s->s2,
               s->sig ? "1" : "0");
        for (Node *a = s->items; a; a = a->next) dump_expr(a, d + 1);
        break;
    case NK_COPYINIT:
        printf(" cls=%s var=%s uc=%d conv=%d\n", s->s, s->s2, s->f2,
               s->conv ? 1 : 0);
        dump_expr(s->a, d + 1); break;
    case NK_EXPRSTMT:
        printf("\n"); dump_expr(s->a, d + 1); break;
    case NK_RETURN:
        printf("\n"); dump_expr(s->a, d + 1); break;
    case NK_IF:
        printf("\n");
        dump_expr(s->a, d + 1); dump_stmt(s->b, d + 1);
        dump_stmt(s->c, d + 1);
        break;
    case NK_WHILE:
        printf("\n");
        dump_expr(s->a, d + 1); dump_stmt(s->b, d + 1); break;
    case NK_FOR:
        printf("\n");
        dump_stmt(s->a, d + 1); dump_expr(s->b, d + 1);
        dump_expr(s->c, d + 1); dump_stmt(s->d, d + 1);
        break;
    case NK_BLOCK:
        printf("\n"); dump_chain(s->items, d + 1); break;
    case NK_THROW:
        printf(" thr=%s\n", s->throw_cls ? s->throw_cls : "-");
        if (s->a) dump_expr(s->a, d + 1); break;
    case NK_TRY:
        printf("\n");
        dump_body(s->a, d + 1);
        for (Node *arm = s->items; arm; arm = arm->next) {
            head("ARM", NULL, d + 1);
            printf(" ty=%s var=%s\n", ty_s(arm->ty), arm->s ? arm->s : "-");
            dump_body(arm->b, d + 2);
        }
        break;
    case NK_SWITCH:                        /* 2026-12-05 第一档 */
        printf("\n");
        dump_expr(s->a, d + 1);
        for (Node *arm = s->items; arm; arm = arm->next) {
            head("ARM", NULL, d + 1);
            printf(" lb=%s\n", arm->a ? "case" : "-");
            dump_chain(arm->items, d + 2);
        }
        break;
    case NK_DELETESTMT:
        printf(" dtor=%s opdel=%s\n", s->s2 ? s->s2 : "-",
               s->f2 ? "1" : "-");
        dump_expr(s->a, d + 1); break;
    default:
        printf("\n"); break;
    }
}

static void dump_params(Node *ps) {
    printf("params=");
    if (!ps) printf("-");
    for (Node *p = ps; p; p = p->next)
        printf("%s%s:%s:%d", p == ps ? "" : ";", ty_s(p->ty),
               p->s ? p->s : "-", p->c ? 1 : 0);
}

void sema_dump_all(Sema *S, Node *tu) {
    sema_check_all(S, tu);
    printf("TU classes=%d funcs=%d\n", S->nclasses, S->nfuncs);
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
        if (!ci) continue;
        printf("C key=%s base=%s bases=", ci->key,
               ci->base ? ci->base : "-");
        if (!ci->nbases) printf("-");
        for (int i = 0; i < ci->nbases; i++)
            printf("%s%s", i ? "," : "", ci->bases[i]);
        printf(" vs=");
        if (!ci->nvslots) printf("-");
        for (int i = 0; i < ci->nvslots; i++)
            printf("%s%s", i ? "," : "", ci->vslots[i]);
        printf(" dtor=%d opnew=%d opdel=%d\n", ci->dtor ? 1 : 0,
               ci->has_op_new, ci->has_op_delete);
        for (Node *c = ci->ctors; c; c = c->next) {
            printf("CT cls=%s ", ci->key);
            dump_params(c->items);
            printf(" inits=");
            if (!c->c) printf("-");
            for (Node *in = c->c; in; in = in->next)
                printf("%s%s", in == c->c ? "" : ";", in->s);
            printf(" fn_dtors=%d\n", ast_count(c->fn_dtors));
            dump_body(c->b, 1);
        }
        for (Node *m = ci->methods; m; m = m->next) {
            printf("M cls=%s name=%s f1=%d ret=%s ", ci->key, m->s,
                   m->f1, ty_s(m->ty));
            dump_params(m->items);
            printf(" fn_dtors=%d\n", ast_count(m->fn_dtors));
            dump_body(m->b, 1);
        }
        if (ci->dtor) {
            printf("D cls=%s\n", ci->key);
            dump_body(ci->dtor->b, 1);
        }
    }
    for (int i = 0; i < S->nfuncs; i++) {
        Node *f = S->funcs[i];
        printf("F name=%s ns=%s ret=%s ", f->s, f->ns ? f->ns : "-",
               ty_s(f->ty));
        dump_params(f->items);
        printf(" fn_dtors=%d\n", ast_count(f->fn_dtors));
        dump_body(f->b, 1);
    }
    printf("MAIN dtors=%d\n", ast_count(S->main_dtors));
    dump_body(tu->main_body, 1);
}
