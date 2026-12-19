/* cpp_lower_meta.c —— 0.1.6 P2：类序 DFS/拷贝 ctor 判定。
 * 对齐 cpp_lower.py visit 104-117 / _ctor_is_copy 266-272。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

extern Sema *GS;

static const char *meta_ckey_of(Node *cd) {
    return cd->s2 ? cd->s2 : cd->s;
}

typedef struct { Node **v; int n, cap; char **seen; int ns, scap; } Ord;

static void visit(Sema *S, Node *classes, Node *cd, Ord *o) {
    (void)S;
    const char *k = meta_ckey_of(cd);
    for (int i = 0; i < o->ns; i++)
        if (!strcmp(o->seen[i], k)) return;
    if (o->ns < o->scap) o->seen[o->ns++] = (char *)k;
    ClassInfo *ci = sema_find_class(S, k);
    if (ci && ci->base) {
        for (Node *d = classes; d; d = d->next) {
            if (d->forward) continue;
            if (!strcmp(meta_ckey_of(d), ci->base)) { visit(S, classes, d, o); break; }
        }
    }
    if (o->n < o->cap) o->v[o->n++] = cd;
}

Node **l_class_order(Sema *S, Node *classes, int *n_out) {
    int n = 0;
    for (Node *cd = classes; cd; cd = cd->next)
        if (!cd->forward) n++;
    Ord o;
    o.v = calloc((size_t)(n ? n : 1), sizeof(Node *));
    o.n = 0; o.cap = n;
    o.seen = calloc((size_t)(n ? n : 1), sizeof(char *));
    o.ns = 0; o.scap = n;
    for (Node *cd = classes; cd; cd = cd->next)
        if (!cd->forward) visit(S, classes, cd, &o);
    *n_out = o.n;
    return o.v;
}

int l_ctor_is_copy(Node *ctor, const char *ckey) {
    if (!ctor || ast_count(ctor->items) != 1) return 0;
    CType *pty = ctor->items->ty;
    return pty && ctype_is_ref(pty) && ctype_pointee(pty) &&
           type_kind(ctype_pointee(pty)) == TY_STRUCT &&
           !strcmp(ctype_name(ctype_pointee(pty)), ckey) &&
           ctype_is_const(ctype_pointee(pty));
}

/* new 分配形态（Python _alloc_expr 223-228）：类专属 op new 接管 */
char *l_alloc_expr(const char *cf) {
    ClassInfo *ci = GS ? sema_find_class(GS, cf) : NULL;
    if (ci && ci->has_op_new)
        return lo_printf("%s_new(sizeof(struct %s))", cf, cf);
    return lo_printf("__tri_new(sizeof(struct %s))", cf);
}

/* ---- 虚根/槽族（Python 383-507）---- */
const char *l_root_of(Sema *S, const char *cname) {
    const char *c = cname;
    char *seen[64]; int ns = 0;
    while (c) {
        int dup = 0;
        for (int i = 0; i < ns; i++)
            if (!strcmp(seen[i], c)) return c;
        if (ns < 64) seen[ns++] = (char *)c;
        ClassInfo *ci = sema_find_class(S, c);
        if (!ci || !ci->base) return c;
        c = ci->base;
    }
    return c;
}

int l_is_ancestor(Sema *S, const char *anc, const char *cur) {
    const char *c = cur;
    while (c) {
        if (!strcmp(c, anc)) return 1;
        ClassInfo *ci = sema_find_class(S, c);
        c = ci ? ci->base : NULL;
    }
    return 0;
}

Node *l_slot_decl(Sema *S, Node *cd, ClassInfo *ci, const char *slot) {
    (void)cd;
    for (Node *m = ci->methods; m; m = m->next)
        if (!strcmp(m->s, slot)) return m;
    const char *c = ci->base;
    while (c) {
        ClassInfo *bi = sema_find_class(S, c);
        if (!bi) break;
        for (Node *m = bi->methods; m; m = m->next)
            if (!strcmp(m->s, slot)) return m;
        c = bi->base;
    }
    return NULL;
}

Node *l_slot_impl(Sema *S, Node *cd, ClassInfo *ci, const char *slot) {
    (void)cd;
    for (Node *m = ci->methods; m; m = m->next)
        if (!strcmp(m->s, slot) && m->b) return m;
    const char *c = ci->base;
    while (c) {
        ClassInfo *bi = sema_find_class(S, c);
        if (!bi) break;
        for (Node *m = bi->methods; m; m = m->next)
            if (!strcmp(m->s, slot) && m->b) return m;
        c = bi->base;
    }
    return NULL;
}

static Node *owner_info(Sema *S, const char *c, ClassInfo *info,
                        const char *slot, const char **owner_out) {
    for (Node *m = info->methods; m; m = m->next)
        if (!strcmp(m->s, slot) && m->b) { *owner_out = c; return m; }
    for (int b = 0; b < info->nbases; b++) {
        ClassInfo *bi = sema_find_class(S, info->bases[b]);
        if (!bi) continue;
        Node *r = owner_info(S, info->bases[b], bi, slot, owner_out);
        if (r) return r;
    }
    return NULL;
}

Node *l_slot_impl_owner(Sema *S, Node *cd, ClassInfo *ci, const char *slot,
                        const char **owner_out) {
    (void)cd;
    return owner_info(S, ci->key, ci, slot, owner_out);
}

/* ---- RTTI helper 注册（Python DC_HELPERS 209-217）---- */
static char DC_H[64][64];
static char *DC_T[64][16];
static int DC_NT[64];
static int DC_N, DC_SEQ;

void l_cm_reset(void);
void l_dc_reset(void) { DC_N = 0; DC_SEQ = 0; l_cm_reset(); }
int l_dc_next_seq(void) { return ++DC_SEQ; }
void l_dc_add(const char *hname, const char *ti_sym) {
    /* 同名 helper 聚合（一个 __dc_N、多条 ti 比对）——DEF-DCAST-MULTI-TI-01（X1-T2-a 核出）：
     * 此前每条 ti 新建一项同名 helper，目标类只要带派生类（可接受集 = 目标 ∪ 派生类 ≥2）
     * 就发出多份同名定义，trirv_cc 链接报 duplicate function——向非叶子类的下行
     * dynamic_cast 整体不可用（语料的转换目标都是叶子类，未暴露）。与 l_cm_add 同法。 */
    int idx;
    if (DC_N > 0 && !strcmp(DC_H[DC_N - 1], hname)) idx = DC_N - 1;
    else {
        if (DC_N >= 64) l_bug("DC helper 超限");
        idx = DC_N++;
        DC_H[idx][0] = 0;
        strncat(DC_H[idx], hname, 63);
        DC_NT[idx] = 0;
    }
    if (ti_sym) {
        /* 定长表纪律：超限硬报错，不静默丢条（丢条 = 该派生类被误判为转换失败） */
        if (DC_NT[idx] >= 16) l_bug("DC helper 的 ti 链超限（目标类及其派生类 ≥16）");
        DC_T[idx][DC_NT[idx]] = lo_strdup(ti_sym);
        DC_NT[idx]++;
    }
}
void l_dc_flush(void) {
    for (int i = 0; i < DC_N; i++) {
        char *ifs = lo_strdup("");
        for (int k = 0; k < DC_NT[i]; k++)
            ifs = lo_printf("%sif (dyn == (void *)&%s) { return obj; } ",
                            ifs, DC_T[i][k]);
        lo_emit_unit(lo_printf(
            "void *%s(void *obj, void *dyn) { if (obj == 0) { return 0; } "
            "%sreturn 0; }", DC_H[i], ifs));
    }
}

/* ---- 类 catch 匹配 helper（Python CM_HELPERS 209-217）---- */
static char CM_H[64][64];
static char *CM_T[64][16];
static int CM_NT[64];
static int CM_N;
void l_cm_add(const char *hname, const char *tiid_sym) {
    /* 同名 helper 聚合（Python cm_needed 一次追加 target∪descendants） */
    int idx;
    if (CM_N > 0 && !strcmp(CM_H[CM_N - 1], hname)) idx = CM_N - 1;
    else {
        if (CM_N >= 64) l_bug("CM helper 超限");
        idx = CM_N++;
        CM_H[idx][0] = 0;
        strncat(CM_H[idx], hname, 63);
        CM_NT[idx] = 0;
    }
    if (tiid_sym && CM_NT[idx] < 16)
        CM_T[idx][CM_NT[idx]++] = lo_strdup(tiid_sym);
}
void l_cm_flush(void) {
    for (int i = 0; i < CM_N; i++) {
        char *ifs = lo_strdup("");
        for (int k = 0; k < CM_NT[i]; k++)
            ifs = lo_printf("%sif (dyn == %s) { return 1; } ",
                            ifs, CM_T[i][k]);
        lo_emit_unit(lo_printf("int %s(int dyn) { %sreturn 0; }",
                               CM_H[i], ifs));
    }
}
void l_cm_reset(void) { CM_N = 0; }

Node *l_body_first(Node *b) {
    return (b && b->k == NK_BLOCK) ? b->items : b;
}

/* 末语句是 return（可递归块）→ 尾 dtor/catch 清理是死代码。 */
int l_ends_return(Node *b) {
    Node *list = l_body_first(b);
    if (!list) return 0;
    Node *last = list;
    while (last->next) last = last->next;
    if (last->k == NK_RETURN) return 1;
    if (last->k == NK_BLOCK) return l_ends_return(last);
    return 0;
}
