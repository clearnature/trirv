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

/* anc 是不是 cur 的基类：本类 → 各基子树深度优先（声明序）。DEF-MB-ISANCESTOR-01（T2-b-2 盘点核出）：
 * 此前只沿位 0 链（ci->base）——经位 i>0 基继承的类不算后代。读者三处同受影响：dynamic_cast<T*> 的
 * 可接受集（目标 ∪ 派生类，l_expr 与 X1 ir_dyncast）把合法的下行转换判成失败，catch (T&) 的匹配集
 * 把该类型的异常交给后面的臂。单继承下遍历序与链序相同。 */
static int anc_dfs(Sema *S, const char *anc, const char *cur, int depth) {
    if (!cur || depth > S_MAX_CLASSES) return 0;
    if (!strcmp(cur, anc)) return 1;
    ClassInfo *ci = sema_find_class(S, cur);
    if (!ci) return 0;
    for (int i = 0; i < ci->nbases; i++)
        if (anc_dfs(S, anc, ci->bases[i], depth + 1)) return 1;
    return 0;
}

int l_is_ancestor(Sema *S, const char *anc, const char *cur) {
    return anc_dfs(S, anc, cur, 0);
}

/* 槽的声明 / 实现：本类 → 各基子树深度优先（声明序）。T2-b-0：此前只沿位 0 链
 * ——位 i>0 基声明、派生类未覆写的虚槽在表结构发射时「虚槽无声明」硬崩
 * （DEF-MB-ABSTRACT-01 的降级面）。单继承下遍历序与链序相同。 */
static Node *slot_dfs(Sema *S, const char *ckey, const char *slot,
                      int need_body, int depth) {
    if (!ckey || depth > S_MAX_CLASSES) return NULL;
    ClassInfo *ci = sema_find_class(S, ckey);
    if (!ci) return NULL;
    for (Node *m = ci->methods; m; m = m->next)
        if (!strcmp(m->s, slot) && (!need_body || m->b)) return m;
    for (int i = 0; i < ci->nbases; i++) {
        Node *m = slot_dfs(S, ci->bases[i], slot, need_body, depth + 1);
        if (m) return m;
    }
    return NULL;
}

Node *l_slot_decl(Sema *S, Node *cd, ClassInfo *ci, const char *slot) {
    (void)cd;
    return slot_dfs(S, ci->key, slot, 0, 0);
}

Node *l_slot_impl(Sema *S, Node *cd, ClassInfo *ci, const char *slot) {
    (void)cd;
    return slot_dfs(S, ci->key, slot, 1, 0);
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
static char *DC_SRC[64];      /* 源类键（dynamic_cast 源静态类） */
static char *DC_TGT[64];      /* 目标类键 */
static char *DC_K[64][16];    /* 逐 ti 的类键 */

void l_cm_reset(void);
void l_dc_reset(void) {
    for (int i = 0; i < DC_N; i++) {
        DC_SRC[i] = NULL;
        DC_TGT[i] = NULL;
    }
    DC_N = 0; DC_SEQ = 0; l_cm_reset();
}
int l_dc_next_seq(void) { return ++DC_SEQ; }
/* dynamic_cast helper 是否需要 owner 形：ti 类 kc 的源类子对象或目标类子对象
 * 不在完整对象偏移 0（基路径含非零跳）。X1 的 ir_dyncast 据此拒收未镜像的形态。 */
int l_dc_needs_owner(Sema *S, const char *src, const char *tgt, const char *kc) {
    int ps[S_MAX_BASEPATH], pt[S_MAX_BASEPATH];
    int ns = l_base_path(GS, kc, src, ps, S_MAX_BASEPATH);
    int nt = l_base_path(GS, kc, tgt, pt, S_MAX_BASEPATH);
    if (ns < 0 || nt < 0) l_bug("dynamic_cast 的基路径求不出（深度超限或非祖先）");
    return l_path_shifted(ps, ns) || l_path_shifted(pt, nt);
}

/* 命中 ti 类 kc 时 helper 的返回值：目标类在动态类型 kc 对象里的子对象地址。
 * kc 的源类子对象、目标类子对象都在完整对象偏移 0（位 0 链）时就是传入的 obj
 * ——文本逐字节沿用；否则经 __owner 回到完整对象再沿基路径走。
 * T2-b-0（DEF-MB-DCAST-OWNER-01）：位 i>0 基指针下行此前原样返回源指针。 */
static const char *dc_result(int i, int k) {
    const char *src = DC_SRC[i], *tgt = DC_TGT[i], *kc = DC_K[i][k];
    if (!l_dc_needs_owner(GS, src, tgt, kc)) return "obj";
    int pt[S_MAX_BASEPATH];
    int nt = l_base_path(GS, kc, tgt, pt, S_MAX_BASEPATH);
    const char *full = lo_printf("((struct %s *)((struct %s *)obj)->__owner)",
                                 l_flat(kc), l_flat(l_root_of(GS, src)));
    if (nt == 0) return full;
    /* T2-b-2b：目标路径 nt ≥ 2 时用单箭头的子对象指针表达式（镜像 l_sub_ptr；混合链让 C 前端 HIR 路径回退）。
       nt = 1 文本不变。 */
    if (nt >= 2) return l_sub_ptr(full, pt, nt);
    return lo_printf("&(%s)", l_hop_text(full, pt, nt, 1));
}

void l_dc_add(const char *hname, const char *ti_sym, const char *ti_key,
              const char *src_key, const char *tgt_key) {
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
        DC_K[idx][DC_NT[idx]] = lo_strdup(ti_key);
        DC_NT[idx]++;
    }
    if (!DC_SRC[idx]) DC_SRC[idx] = lo_strdup(src_key);
    if (!DC_TGT[idx]) DC_TGT[idx] = lo_strdup(tgt_key);
}
void l_dc_flush(void) {
    for (int i = 0; i < DC_N; i++) {
        char *ifs = lo_strdup("");
        for (int k = 0; k < DC_NT[i]; k++)
            ifs = lo_printf("%sif (dyn == (void *)&%s) { return %s; } ",
                            ifs, DC_T[i][k], dc_result(i, k));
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
    if (tiid_sym) {
        /* 定长表纪律：超限硬报错，不静默丢条（丢条 = 该派生类的异常落到后面的臂）——与 l_dc_add 同法。
         * DEF-EH-CM-DROP-01：此前 `CM_NT[idx] < 16` 才存，匹配集（目标 ∪ 派生类）到 17 条时
         * 第 17 条被静默丢弃，单继承链即可触发（catch (T&) 的 T 有 16 个派生类）。 */
        if (CM_NT[idx] >= 16) l_bug("CM helper 的 ti 链超限（目标类及其派生类 ≥17）");
        CM_T[idx][CM_NT[idx]++] = lo_strdup(tiid_sym);
    }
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
