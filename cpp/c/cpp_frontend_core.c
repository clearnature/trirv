/* cpp_frontend_core.c —— W5.3/S1.3 B2-a：C++ 前端共享基础设施（从 cpp_lower_* 抽出，无损搬移）。
 * 覆盖 IR 直出 / cpp_selftest / 降级 C 共用的输出基座、路径与子对象助手、
 * RAII 存储/析构表、ctor 重载命名与前导表、类型渲染、class 序、RTTI helper 状态。
 * 本文件不含新的语义：函数体逐字搬移自原 lower 文件；后续 B2-b 退场时保留本核心。 */
#include "cpp_lower.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern Sema *GS;

/* ---- 输出装配（cpp_emit.py：parts 以 "\n\n" 连接）---- */
static char *OUT;
static size_t OUT_N, OUT_CAP;
static void sb_put(const char *s, size_t n) {
    if (OUT_N + n + 1 > OUT_CAP) {
        size_t cap = OUT_CAP ? OUT_CAP : 65536;
        while (cap < OUT_N + n + 1) {
            cap *= 2;
        }
        OUT = realloc(OUT, cap);
        OUT_CAP = cap;
    }
    memcpy(OUT + OUT_N, s, n);
    OUT_N += n;
    OUT[OUT_N] = 0;
}



/* ---- ctor 重载命名表（lower_tu 每 TU 重建）---- */
static Node **CN_CTORS;
static char **CN_NAMES;
static int N_CN, CAP_CN;

static const char *meta_ckey_of(Node *cd) {
    return cd->s2 ? cd->s2 : cd->s;
}

typedef struct {
    Node **v;
    int n, cap;
    char **seen;
    int ns, scap;
} Ord;

static void visit(Sema *S, Node *classes, Node *cd, Ord *o) {
    (void)S;
    const char *k = meta_ckey_of(cd);
    for (int i = 0; i < o->ns; i++) {
        if (!strcmp(o->seen[i], k)) {
            return;
        }
    }
    if (o->ns < o->scap) {
        o->seen[o->ns++] = (char *)k;
    }
    ClassInfo *ci = sema_find_class(S, k);
    if (ci && ci->base) {
        for (Node *d = classes; d; d = d->next) {
            if (d->forward) {
                continue;
            }
            if (!strcmp(meta_ckey_of(d), ci->base)) {
                visit(S, classes, d, o);
                break;
            }
        }
    }
    if (o->n < o->cap) {
        o->v[o->n++] = cd;
    }
}


/* ---- RTTI helper 注册（Python DC_HELPERS 209-217）---- */
static char DC_H[64][64];
static char *DC_T[64][16];
static int DC_NT[64];
static int DC_N, DC_SEQ;
static char *DC_SRC[64]; /* 源类键（dynamic_cast 源静态类） */
static char *DC_TGT[64]; /* 目标类键 */
static char *DC_K[64][16]; /* 逐 ti 的类键 */

void l_cm_reset(void);
void l_dc_reset(void) {
    for (int i = 0; i < DC_N; i++) {
        DC_SRC[i] = NULL;
        DC_TGT[i] = NULL;
    }
    DC_N = 0;
    DC_SEQ = 0;
    l_cm_reset();
}
int l_dc_next_seq(void) { return ++DC_SEQ; }
/* dynamic_cast helper 是否需要 owner 形：ti 类 kc 的源类子对象或目标类子对象
 * 不在完整对象偏移 0（基路径含非零跳）。X1 的 ir_dyncast 据此拒收未镜像的形态。 */
int l_dc_needs_owner(Sema *S, const char *src, const char *tgt, const char *kc) {
    int ps[S_MAX_BASEPATH], pt[S_MAX_BASEPATH];
    int ns = l_base_path(GS, kc, src, ps, S_MAX_BASEPATH);
    int nt = l_base_path(GS, kc, tgt, pt, S_MAX_BASEPATH);
    if (ns < 0 || nt < 0) {
        l_bug("dynamic_cast 的基路径求不出（深度超限或非祖先）");
    }
    return sema_path_shifted(S, kc, ps, ns) || sema_path_shifted(S, kc, pt, nt);
}

/* 命中 ti 类 kc 时 helper 的返回值：目标类在动态类型 kc 对象里的子对象地址。
 * kc 的源类子对象、目标类子对象都在完整对象偏移 0（位 0 链）时就是传入的 obj
 * ——文本逐字节沿用；否则经 __owner 回到完整对象再沿基路径走。
 * T2-b-0（DEF-MB-DCAST-OWNER-01）：位 i>0 基指针下行此前原样返回源指针。 */
static const char *dc_result(int i, int k) {
    const char *src = DC_SRC[i], *tgt = DC_TGT[i], *kc = DC_K[i][k];
    if (!l_dc_needs_owner(GS, src, tgt, kc)) {
        return "obj";
    }
    int pt[S_MAX_BASEPATH];
    int nt = l_base_path(GS, kc, tgt, pt, S_MAX_BASEPATH);
    const char *full = lo_printf("((struct %s *)((struct %s *)obj)->__owner)",
        l_flat(kc), l_flat(l_root_of(GS, src)));
    if (nt == 0) {
        return full;
    }
    /* T2-b-2b：目标路径 nt ≥ 2 时用单箭头的子对象指针表达式（镜像 l_sub_ptr；混合链让 C 前端 HIR 路径回退）。
       nt = 1 文本不变。 */
    if (nt >= 2) {
        return l_sub_ptr(full, pt, nt);
    }
    return lo_printf("&(%s)", l_hop_text(full, pt, nt, 1));
}

void l_dc_add(const char *hname, const char *ti_sym, const char *ti_key,
    const char *src_key, const char *tgt_key) {
    /* 同名 helper 聚合（一个 __dc_N、多条 ti 比对）——DEF-DCAST-MULTI-TI-01（X1-T2-a 核出）：
     * 此前每条 ti 新建一项同名 helper，目标类只要带派生类（可接受集 = 目标 ∪ 派生类 ≥2）
     * 就发出多份同名定义，trirv_cc 链接报 duplicate function——向非叶子类的下行
     * dynamic_cast 整体不可用（语料的转换目标都是叶子类，未暴露）。与 l_cm_add 同法。 */
    int idx;
    if (DC_N > 0 && !strcmp(DC_H[DC_N - 1], hname)) {
        idx = DC_N - 1;
    } else {
        if (DC_N >= 64) {
            l_bug("DC helper 超限");
        }
        idx = DC_N++;
        DC_H[idx][0] = 0;
        strncat(DC_H[idx], hname, 63);
        DC_NT[idx] = 0;
    }
    if (ti_sym) {
        /* 定长表纪律：超限硬报错，不静默丢条（丢条 = 该派生类被误判为转换失败） */
        if (DC_NT[idx] >= 16) {
            l_bug("DC helper 的 ti 链超限（目标类及其派生类 ≥16）");
        }
        DC_T[idx][DC_NT[idx]] = lo_strdup(ti_sym);
        DC_K[idx][DC_NT[idx]] = lo_strdup(ti_key);
        DC_NT[idx]++;
    }
    if (!DC_SRC[idx]) {
        DC_SRC[idx] = lo_strdup(src_key);
    }
    if (!DC_TGT[idx]) {
        DC_TGT[idx] = lo_strdup(tgt_key);
    }
}
void l_dc_flush(void) {
    for (int i = 0; i < DC_N; i++) {
        char *ifs = lo_strdup("");
        for (int k = 0; k < DC_NT[i]; k++) {
            ifs = lo_printf("%sif (dyn == (void *)&%s) { return %s; } ",
                ifs, DC_T[i][k], dc_result(i, k));
        }
        lo_emit_unit(lo_printf(
            "void *%s(void *obj, void *dyn) { if (obj == 0) { return 0; } "
            "%sreturn 0; }",
            DC_H[i], ifs));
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
    if (CM_N > 0 && !strcmp(CM_H[CM_N - 1], hname)) {
        idx = CM_N - 1;
    } else {
        if (CM_N >= 64) {
            l_bug("CM helper 超限");
        }
        idx = CM_N++;
        CM_H[idx][0] = 0;
        strncat(CM_H[idx], hname, 63);
        CM_NT[idx] = 0;
    }
    if (tiid_sym) {
        /* 定长表纪律：超限硬报错，不静默丢条（丢条 = 该派生类的异常落到后面的臂）——与 l_dc_add 同法。
         * DEF-EH-CM-DROP-01：此前 `CM_NT[idx] < 16` 才存，匹配集（目标 ∪ 派生类）到 17 条时
         * 第 17 条被静默丢弃，单继承链即可触发（catch (T&) 的 T 有 16 个派生类）。 */
        if (CM_NT[idx] >= 16) {
            l_bug("CM helper 的 ti 链超限（目标类及其派生类 ≥17）");
        }
        CM_T[idx][CM_NT[idx]++] = lo_strdup(tiid_sym);
    }
}
void l_cm_flush(void) {
    for (int i = 0; i < CM_N; i++) {
        char *ifs = lo_strdup("");
        for (int k = 0; k < CM_NT[i]; k++) {
            ifs = lo_printf("%sif (dyn == %s) { return 1; } ",
                ifs, CM_T[i][k]);
        }
        lo_emit_unit(lo_printf("int %s(int dyn) { %sreturn 0; }",
            CM_H[i], ifs));
    }
}
void l_cm_reset(void) { CM_N = 0; }


/* RAII 唯一存储名作用域链定义已上移 cpp_lower.h（共享）。 */

static LDtorEnt *DT_ENT;
static int DT_N, DT_CAP;


static int LRET_SEQ;


/* EH 帧状态（l_eh_reset_tu 供 IR 发射入口复位；lower_eh 经 extern 使用） */
EhSub *L_EH_SUBS;
int L_EH_NSUBS, L_EH_CAPSUBS;
char **L_EH_DECLS;
int L_EH_NDECLS, L_EH_CAPDECLS;
int L_EH_SEQ, L_EH_TRY_SEQ;

void l_eh_reset_tu(void) {
    L_EH_NSUBS = L_EH_NDECLS = L_EH_SEQ = L_EH_TRY_SEQ = 0;
}

char *lo_alloc(size_t n) {
    char *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "lower: OOM\n");
        abort();
    }
    return p;
}

char *lo_strdup(const char *s) {
    if (!s) {
        return NULL;
    }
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

void lo_reset_out(void) {
    OUT = NULL;
    OUT_N = OUT_CAP = 0;
}

void lo_emit_unit(const char *unit) {
    if (!unit) {
        return;
    }
    if (OUT_N) {
        sb_put("\n\n", 2);
    }
    sb_put(unit, strlen(unit));
}

const char *lo_out(void) { return OUT ? OUT : ""; }

char *l_flat(const char *n) {
    const char *in = n ? n : "";
    char *b = lo_alloc(strlen(in) + 1);
    char *o = b;
    for (const char *q = in; *q; q++) {
        if (q[0] == ':' && q[1] == ':') {
            *o++ = '_';
            q++;
        } else {
            *o++ = *q;
        }
    }
    *o = 0;
    return b;
}

char *l_type_c(CType *ty) {
    if (!ty) {
        return lo_strdup("void");
    }
    if (type_kind(ty) == TY_PTR) {
        return lo_printf("%s *", l_type_c(ctype_pointee(ty)));
    }
    char *s;
    if (type_kind(ty) == TY_STRUCT) {
        s = lo_printf("struct %s", l_flat(ctype_name(ty)));
    } else {
        s = lo_strdup(type_kind(ty) == TY_INT ? "int"
                : type_kind(ty) == TY_CHAR    ? "char"
                : type_kind(ty) == TY_BOOL    ? "bool"
                                              : "void");
    }
    return ctype_is_const(ty) ? lo_printf("const %s", s) : s;
}

char *l_render_ret(CType *ty) {
    if (ty && ctype_is_ref(ty)) {
        return lo_printf("%s *", l_type_c(ctype_pointee(ty)));
    }
    return l_type_c(ty);
}

char *l_decl_param(CType *pty, const char *pn) {
    if (pty && ctype_is_ref(pty)) {
        return lo_printf("%s *%s", l_type_c(ctype_pointee(pty)), pn);
    }
    return lo_printf("%s %s", l_type_c(pty), pn);
}

int l_has_call(Node *e) {
    if (!e) {
        return 0;
    }
    switch (e->k) {
    case NK_NAMEDCAST: return l_has_call(e->a);
    case NK_NEW: return e->sig != NULL;
    case NK_METHODCALL:
    case NK_FREECALL: return 1;
    case NK_BIN: return l_has_call(e->a) || l_has_call(e->b);
    case NK_UN: return l_has_call(e->a);
    case NK_ASSIGN: return l_has_call(e->a) || l_has_call(e->b);
    case NK_COND: /* 2026-12-05 第一档 */
        return l_has_call(e->a) || l_has_call(e->b) || l_has_call(e->c);
    case NK_INCDEC: return l_has_call(e->a);
    case NK_MEMBER: return l_has_call(e->a); /* f()->m / g().m：接收者调用（2026-12-05） */
    default: return 0;
    }
}

int l_form_is_ptr(const char *form, Node *o, LowerCtx *c) {
    (void)form;
    if (!o) {
        return 0;
    }
    if (o->k == NK_THIS) {
        return 1;
    }
    if (o->k == NK_ID) {
        CType *ty = c->sc ? sema_sc_find(c->sc, o->s) : NULL;
        return o->ref_kind == RK_MEMBER ||
            (ty && (ctype_is_ref(ty) || type_kind(ty) == TY_PTR)) ||
            (o->sty && type_kind(o->sty) == TY_PTR);
    }
    /* 2026-12-05：引用/指针返回的接收者=指针本体（曾只认 ref） */
    return o->sty && (ctype_is_ref(o->sty) || type_kind(o->sty) == TY_PTR);
}

void l_ctor_names_build(Sema *S, Node *classes) {
    N_CN = 0;
    for (Node *cd = classes; cd; cd = cd->next) {
        ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
        if (!ci) {
            continue;
        }
        char *cname = l_flat(ci->key);
        int first = 1;
        for (Node *c = ci->ctors; c; c = c->next) {
            char *nm;
            if (l_ctor_is_copy(c, ci->key)) {
                nm = lo_printf("%s_ctor_copy", cname);
            } else if (first) {
                nm = lo_printf("%s_ctor", cname);
                first = 0;
            } else {
                nm = lo_printf("%s_ctor%d", cname, ast_count(c->items));
            }
            if (N_CN >= CAP_CN) {
                CAP_CN = CAP_CN ? CAP_CN * 2 : 32;
                CN_CTORS = realloc(CN_CTORS, sizeof(Node *) * (size_t)CAP_CN);
                CN_NAMES = realloc(CN_NAMES, sizeof(char *) * (size_t)CAP_CN);
            }
            CN_CTORS[N_CN] = c;
            CN_NAMES[N_CN] = nm;
            N_CN++;
        }
    }
}

char *l_ctor_fname(const char *key, Node *ctor) {
    for (int i = 0; i < N_CN; i++) {
        if (CN_CTORS[i] == ctor) {
            return CN_NAMES[i];
        }
    }
    return lo_printf("%s_ctor", l_flat(key)); /* ctor 未解析：退回 <T>_ctor */
}

const char *l_base_hop(int i) { return i == 0 ? "__base" : lo_printf("__base%d", i); }

int l_base_path(Sema *S, const char *cls, const char *owner, int *out, int cap) {
    if (!strcmp(cls, owner)) {
        return 0;
    }
    ClassInfo *ci = sema_find_class(S, cls);
    if (!ci) {
        return -1;
    }
    for (int i = 0; i < ci->nbases; i++) {
        int sub[S_MAX_MEMBERS];
        int n = l_base_path(S, ci->bases[i], owner, sub, S_MAX_MEMBERS);
        if (n >= 0) {
            if (n + 1 > cap) {
                return -1;
            }
            out[0] = i;
            for (int k = 0; k < n; k++) {
                out[k + 1] = sub[k];
            }
            return n + 1;
        }
    }
    return -1;
}

int l_path_shifted(const int *path, int n) {
    for (int i = 0; i < n; i++) {
        if (path[i]) {
            return 1;
        }
    }
    return 0;
}

int l_path_shifted_from(Sema *S, const char *from, const int *path, int n) {
    return sema_path_shifted(S, from, path, n);
}

char *l_hop_text(const char *x, const int *path, int n, int is_ptr) {
    char *form = lo_strdup(x);
    for (int i = 0; i < n; i++) {
        form = lo_printf("%s%s%s", form, (i == 0 && is_ptr) ? "->" : ".",
            l_base_hop(path[i]));
    }
    return form;
}

char *l_sub_ptr(const char *x, const int *path, int n) {
    char *form = lo_strdup(x);
    for (int i = 0; i < n; i++) {
        form = lo_printf("(&%s->%s)", form, l_base_hop(path[i]));
    }
    return form;
}

char *l_sub_addr(const char *x, const int *path, int n) {
    if (n == 1) {
        return lo_printf("&(%s->%s)", x, l_base_hop(path[0]));
    }
    return l_sub_ptr(x, path, n);
}

char *l_sub_member(const char *x, const int *path, int n, const char *m) {
    return lo_printf("%s->%s", l_sub_ptr(x, path, n), m);
}

static int l_is_ident(const char *x) {
    if (!(isalpha((unsigned char)x[0]) || x[0] == '_')) {
        return 0;
    }
    for (const char *p = x; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_')) {
            return 0;
        }
    }
    return 1;
}

char *l_obj_addr(const char *x, const int *path, int n) {
    if (n <= 0) {
        return lo_strdup(x);
    }
    if (l_is_ident(x)) {
        if (n == 1) {
            return lo_printf("&(%s.%s)", x, l_base_hop(path[0]));
        }
        return l_sub_ptr(lo_printf("(&%s.%s)", x, l_base_hop(path[0])), path + 1, n - 1);
    }
    return l_sub_ptr(lo_printf("(&%s)", x), path, n);
}

int l_member_base_path(Sema *S, Node *e, int *out, int cap) {
    const char *owner = e->owner;
    if (!owner || e->ref_kind == RK_STATIC || !e->a) {
        return 0;
    }
    CType *ot = e->a->sty;
    if (!ot) {
        return 0;
    }
    const char *ocls;
    if (type_kind(ot) == TY_PTR || ctype_is_ref(ot)) {
        ocls = ctype_name(ctype_pointee(ot));
    } else if (type_kind(ot) == TY_STRUCT) {
        ocls = ctype_name(ot);
    } else {
        return 0;
    }
    if (!ocls || !strcmp(owner, ocls)) {
        return 0;
    }
    int n = l_base_path(S, ocls, owner, out, cap);
    return n > 0 ? n : 0;
}

static int anc_dfs(Sema *S, const char *anc, const char *cur, int depth) {
    if (!cur || depth > S_MAX_CLASSES) {
        return 0;
    }
    if (!strcmp(cur, anc)) {
        return 1;
    }
    ClassInfo *ci = sema_find_class(S, cur);
    if (!ci) {
        return 0;
    }
    for (int i = 0; i < ci->nbases; i++) {
        if (anc_dfs(S, anc, ci->bases[i], depth + 1)) {
            return 1;
        }
    }
    return 0;
}

static Node *owner_info(Sema *S, const char *c, ClassInfo *info,
    const char *slot, const char **owner_out) {
    for (Node *m = info->methods; m; m = m->next) {
        if (!strcmp(m->s, slot) && m->b) {
            *owner_out = c;
            return m;
        }
    }
    for (int b = 0; b < info->nbases; b++) {
        ClassInfo *bi = sema_find_class(S, info->bases[b]);
        if (!bi) {
            continue;
        }
        Node *r = owner_info(S, info->bases[b], bi, slot, owner_out);
        if (r) {
            return r;
        }
    }
    return NULL;
}

Node **l_class_order(Sema *S, Node *classes, int *n_out) {
    int n = 0;
    for (Node *cd = classes; cd; cd = cd->next) {
        if (!cd->forward) {
            n++;
        }
    }
    Ord o;
    o.v = calloc((size_t)(n ? n : 1), sizeof(Node *));
    o.n = 0;
    o.cap = n;
    o.seen = calloc((size_t)(n ? n : 1), sizeof(char *));
    o.ns = 0;
    o.scap = n;
    for (Node *cd = classes; cd; cd = cd->next) {
        if (!cd->forward) {
            visit(S, classes, cd, &o);
        }
    }
    *n_out = o.n;
    return o.v;
}

int l_ctor_is_copy(Node *ctor, const char *ckey) {
    if (!ctor || ast_count(ctor->items) != 1) {
        return 0;
    }
    CType *pty = ctor->items->ty;
    return pty && ctype_is_ref(pty) && ctype_pointee(pty) &&
        type_kind(ctype_pointee(pty)) == TY_STRUCT &&
        !strcmp(ctype_name(ctype_pointee(pty)), ckey) &&
        ctype_is_const(ctype_pointee(pty));
}

const char *l_root_of(Sema *S, const char *cname) {
    return sema_vroot_of(S, cname);
}

int l_is_ancestor(Sema *S, const char *anc, const char *cur) {
    return anc_dfs(S, anc, cur, 0);
}

Node *l_slot_impl_owner(Sema *S, Node *cd, ClassInfo *ci, const char *slot,
    const char **owner_out) {
    (void)cd;
    return owner_info(S, ci->key, ci, slot, owner_out);
}

Node *l_body_first(Node *b) {
    return (b && b->k == NK_BLOCK) ? b->items : b;
}

int l_ends_return(Node *b) {
    Node *list = l_body_first(b);
    if (!list) {
        return 0;
    }
    Node *last = list;
    while (last->next) {
        last = last->next;
    }
    if (last->k == NK_RETURN) {
        return 1;
    }
    if (last->k == NK_BLOCK) {
        return l_ends_return(last);
    }
    return 0;
}

LDtor *l_dtor_child(LDtor *parent) {
    LDtor *d = calloc(1, sizeof(LDtor));
    d->parent = parent;
    return d;
}

void l_dtor_add_flag(LowerCtx *c, const char *store, const char *ckey,
    const char *flag) {
    if (!c->dtors) {
        c->dtors = l_dtor_child(NULL);
    }
    Node *n = ast_new(NK_INIT, 0);
    n->s = lo_strdup(store);
    n->s2 = lo_strdup(ckey);
    n->mname = flag ? lo_strdup(flag) : NULL;
    if (c->dtors->tail) {
        c->dtors->tail->next = n;
    } else {
        c->dtors->head = n;
    }
    c->dtors->tail = n;
}

void l_dtor_add(LowerCtx *c, const char *store, const char *ckey) {
    l_dtor_add_flag(c, store, ckey, NULL);
}

int l_dtor_list(LowerCtx *c, int mode, LDtor *boundary, const LDtorEnt **out) {
    int hit = 0;
    DT_N = 0;
    for (LDtor *s = c ? c->dtors : NULL; s; s = s->parent) {
        int m = 0, base, k;
        Node *n;
        for (n = s->head; n; n = n->next) {
            m++;
        }
        if (DT_N + m > DT_CAP) {
            int nc = DT_CAP ? DT_CAP * 2 : 16;
            while (nc < DT_N + m) {
                nc *= 2;
            }
            DT_ENT = realloc(DT_ENT, sizeof(LDtorEnt) * (size_t)nc);
            if (!DT_ENT) {
                l_bug("析构序列表内存");
            }
            DT_CAP = nc;
        }
        base = DT_N;
        k = base + m - 1; /* 逆构造序：整层留位后从尾往前填 */
        for (n = s->head; n; n = n->next, k--) {
            DT_ENT[k].store = n->s;
            DT_ENT[k].ckey = n->s2;
            DT_ENT[k].flag = n->mname;
        }
        DT_N += m;
        if (mode == L_DTOR_SCOPE) {
            break;
        }
        if (mode == L_DTOR_EXIT && s == boundary) {
            hit = 1;
            break;
        }
    }
    if (mode == L_DTOR_EXIT && !hit) {
        l_bug("break/continue 无循环/switch 边界");
    }
    *out = DT_ENT;
    return DT_N;
}

LStore *l_store_child(LStore *parent) {
    LStore *s = calloc(1, sizeof(LStore));
    s->parent = parent;
    return s;
}

void l_store_declare(LowerCtx *c, const char *name, const char *store) {
    if (!c->store) {
        c->store = l_store_child(NULL);
    }
    LStore *s = c->store;
    if (s->n >= s->cap) {
        s->cap = s->cap ? s->cap * 2 : 8;
        s->v = realloc(s->v, sizeof(*s->v) * (size_t)s->cap);
    }
    s->v[s->n].name = lo_strdup(name);
    s->v[s->n].store = lo_strdup(store);
    s->n++;
}

const char *l_store_find(LowerCtx *c, const char *name) {
    for (LStore *s = c ? c->store : NULL; s; s = s->parent) {
        for (int i = 0; i < s->n; i++) {
            if (!strcmp(s->v[i].name, name)) {
                return s->v[i].store;
            }
        }
    }
    return NULL;
}

void l_decl_local(LowerCtx *c, const char *name, CType *ty) {
    sema_sc_declare(c->sc, name, ty);
    l_store_declare(c, name, name);
}


int l_ret_seq_next(void) { return ++LRET_SEQ; }

/* ---- 0.1.20 根修：RAII 存储声明提升 ----
 * cpp 的 dtor 语义是函数级粒度，对象存储必须覆盖整个函数；但 CtorStmt
 * 原先把 struct 声明留在 try/if 块内，块外 dtor 就会引用越界变量。
 * 按源码顺序收集所有 CtorStmt，排序后生成函数前导声明；声明点只留
 * ctor 调用。同名 RAII 对象在函数内重复 = 当前 C 前导无法无歧义表达，
 * 诚实拒绝（0.1.21 做符号绑定级重命名）。 */
static char **HO_V;
static char **HO_C;
static char **HO_F;
static int NHO, CAPHO;
static int RAII_SEQ;

int l_raii_seq_next(void) { return ++RAII_SEQ; }

static void ho_add(Node *n, int intry) {
    if (NHO >= CAPHO) {
        CAPHO = CAPHO ? CAPHO * 2 : 8;
        HO_V = realloc(HO_V, sizeof(char *) * (size_t)CAPHO);
        HO_C = realloc(HO_C, sizeof(char *) * (size_t)CAPHO);
        HO_F = realloc(HO_F, sizeof(char *) * (size_t)CAPHO);
    }
    RAII_SEQ++;
    n->mname = lo_printf("__raii_%d_%s", RAII_SEQ, n->s2);
    /* 2026-12-05：守卫区（try 体/catch 臂体内）的对象带运行时构造标志——异常
     * 路径下析构序列按标志跳过未构造完成的对象；函数级用静态序（标志=NULL） */
    n->raii_flag = intry ? lo_printf("__raiiok_%d_%s", RAII_SEQ, n->s2) : NULL;
    HO_V[NHO] = n->mname;
    HO_C[NHO] = lo_strdup(n->s);
    HO_F[NHO] = n->raii_flag;
    NHO++;
}

static void ho_walk(Node *n, int intry) {
    for (; n; n = n->next) {
        switch (n->k) {
        case NK_CTORSTMT: ho_add(n, intry); break;
        case NK_BLOCK: ho_walk(n->items, intry); break;
        case NK_IF:
            ho_walk(n->b, intry);
            ho_walk(n->c, intry);
            break;
        case NK_WHILE: ho_walk(n->b, intry); break;
        case NK_FOR:
            ho_walk(n->a, intry);
            ho_walk(n->d, intry);
            break;
        case NK_TRY:
            /* 2026-12-05 根修：catch 臂语句在 arm->b（曾遍历 arm->a=臂体之外
             * 的槽位——臂内 RAII 存储从未提升，py≠c） */
            ho_walk(l_body_first(n->a), 1); /* 守卫区：try 体 */
            for (Node *arm = n->items; arm; arm = arm->next) {
                ho_walk(l_body_first(arm->b), 1); /* 守卫区：catch 臂体 */
            }
            break;
        case NK_SWITCH: /* 2026-12-05 第一档 */
            for (Node *arm = n->items; arm; arm = arm->next) {
                ho_walk(arm->items, intry);
            }
            break;
        default: break;
        }
    }
}

int l_ctor_hoisted(const char *var) {
    for (int i = 0; i < NHO; i++) {
        if (!strcmp(HO_V[i], var)) {
            return 1;
        }
    }
    return 0;
}

char *l_ctor_prelude(Node *body) {
    NHO = 0;
    RAII_SEQ = 0;
    ho_walk(body, 0);
    for (int i = 0; i < NHO; i++) {
        for (int j = i + 1; j < NHO; j++) {
            if (strcmp(HO_V[i], HO_V[j]) > 0) {
                char *tv = HO_V[i];
                HO_V[i] = HO_V[j];
                HO_V[j] = tv;
                char *tc = HO_C[i];
                HO_C[i] = HO_C[j];
                HO_C[j] = tc;
                char *tf = HO_F[i];
                HO_F[i] = HO_F[j];
                HO_F[j] = tf;
            }
        }
    }
    char *out = lo_strdup("");
    for (int i = 0; i < NHO; i++) {
        out = lo_printf("%sstruct %s %s; ", out, l_flat(HO_C[i]), HO_V[i]);
        /* 标志须初始化（test79 宿主实证）：构造抛出时标志从未被赋值，未初始化
         * 栈内存非 0 → 对半构造对象调用析构。VM 上恰为 0 只是碰巧。 */
        if (HO_F[i]) {
            out = lo_printf("%sint %s = 0; ", out, HO_F[i]);
        }
    }
    return out;
}

/* X1-T0b：HIR 生产者读前导表（l_ctor_prelude 之后有效，已按存储名排序）。返回条数。 */
int l_ctor_prelude_table(const char ***vars, const char ***cls) {
    *vars = (const char **)HO_V;
    *cls = (const char **)HO_C;
    return NHO;
}

/* ---- class → struct（Python decl_class 64-84）---- */

static int vt_collect(Sema *S, const char *ckey, const char *mainroot,
    const int *path, int n, int direct, ExtraVt *out,
    int cnt, int cap, int nbases, int *nested) {
    ClassInfo *ci = sema_find_class(S, ckey);
    if (!ci) {
        return cnt;
    }
    for (int i = 0; i < ci->nbases; i++) {
        int sub[S_MAX_BASEPATH];
        if (n + 1 > S_MAX_BASEPATH) {
            l_bug("附加虚表的基路径超深");
        }
        for (int j = 0; j < n; j++) {
            sub[j] = path[j];
        }
        sub[n] = i;
        const char *r = l_root_of(S, ci->bases[i]);
        ClassInfo *ri = r ? sema_find_class(S, r) : NULL;
        if (ri && ri->nvslots && strcmp(r, mainroot) && direct == (n == 0 && i > 0)) {
            if (cnt >= cap) {
                l_bug("附加虚表超限（基子树里的多态虚根过多）");
            }
            out[cnt].seq = direct ? i : nbases + ++*nested;
            out[cnt].root = r;
            out[cnt].n = n + 1;
            for (int j = 0; j <= n; j++) {
                out[cnt].path[j] = sub[j];
            }
            cnt++;
        }
        if (direct) {
            continue; /* 直接基一遍即可；嵌套留给第二遍 */
        }
        cnt = vt_collect(S, ci->bases[i], mainroot, sub, n + 1, direct, out,
            cnt, cap, nbases, nested);
    }
    return cnt;
}


int l_extra_vts(Sema *S, ClassInfo *ci, ExtraVt *out, int cap) {
    const char *mainroot = l_root_of(S, ci->key);
    int nested = 0;
    int cnt = vt_collect(S, ci->key, mainroot, NULL, 0, 1, out, 0, cap,
        ci->nbases, &nested);
    return vt_collect(S, ci->key, mainroot, NULL, 0, 0, out, cnt, cap,
        ci->nbases, &nested);
}
