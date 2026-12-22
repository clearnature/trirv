/* cpp_lower_ctor.c —— 2026-12-05 子对象生命周期契约（lower 侧）。对齐
 * cpp_lower.py ctor_protos/lower_ctors/lower_dtor/_ctor_fname/_sub_objs/
 * _init_stair/_init_step_text/_base_path/_base_hop/_member_base_path。
 * · 只消费 sema 的规范化初始化清单（init_plan），不重排、不解析 ctor。
 * · 构造异常展开=__init_stage 进度计数 + 逆序台阶（与零 goto 检查点同构）：
 *   基类 k 抛出→只析构基类 k-1..0；成员 j 的实参/构造抛出→成员 j-1..0 后全部
 *   基类；构造体抛出→全部成员后全部基类（不执行 ~T() 体：完整对象尚未构造
 *   完成）——有非平凡子对象时用户体单独成函数，体内 return 即正常完成。
 * · 析构：用户体之后逆序析构类类型成员与基类（体单独成函数：体内 return
 *   含循环/switch 内——照常回到这里执行子对象析构）。
 * · ctor 重载命名：首个非拷贝 ctor 沿用 <T>_ctor，其余 <T>_ctor<n>。 */
#include "cpp_lower.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char *ctor_ckey_of(Node *cd) { return cd->s2 ? cd->s2 : cd->s; }

static char *ctor_join_params(Node *params) {
    char *out = lo_strdup("");
    for (Node *p = params; p; p = p->next) {
        char *one = l_decl_param(p->ty, p->s);
        out = out[0] ? lo_printf("%s, %s", out, one) : one;
    }
    return out;
}

static void declare_params(Scope *sc, Node *params) {
    for (Node *p = params; p; p = p->next)
        sema_sc_declare(sc, p->s, l_obj_as_ref(p->ty));
}

static int has_dtor(const char *key) {
    ClassInfo *ci = sema_find_class(GS, key);
    return ci && ci->dtor != NULL;
}

/* ---- ctor 重载命名表（lower_tu 每 TU 重建）---- */
static Node **CN_CTORS; static char **CN_NAMES; static int N_CN, CAP_CN;

void l_ctor_names_build(Sema *S, Node *classes) {
    N_CN = 0;
    for (Node *cd = classes; cd; cd = cd->next) {
        ClassInfo *ci = sema_find_class(S, ctor_ckey_of(cd));
        if (!ci) continue;
        char *cname = l_flat(ci->key);
        int first = 1;
        for (Node *c = ci->ctors; c; c = c->next) {
            char *nm;
            if (l_ctor_is_copy(c, ci->key)) nm = lo_printf("%s_ctor_copy", cname);
            else if (first) { nm = lo_printf("%s_ctor", cname); first = 0; }
            else nm = lo_printf("%s_ctor%d", cname, ast_count(c->items));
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
    for (int i = 0; i < N_CN; i++)
        if (CN_CTORS[i] == ctor) return CN_NAMES[i];
    return lo_printf("%s_ctor", l_flat(key));   /* ctor 未解析：退回 <T>_ctor */
}

/* ---- 继承成员访问的子对象路径 ---- */
const char *l_base_hop(int i) { return i == 0 ? "__base" : lo_printf("__base%d", i); }

/* 对象类 cls → 声明类 owner 子对象的基类槽位下标序列（声明序深度优先）。
 * 返回序列长度（0=同类）；owner 非祖先返回 -1。 */
int l_base_path(Sema *S, const char *cls, const char *owner, int *out, int cap) {
    if (!strcmp(cls, owner)) return 0;
    ClassInfo *ci = sema_find_class(S, cls);
    if (!ci) return -1;
    for (int i = 0; i < ci->nbases; i++) {
        int sub[S_MAX_MEMBERS];
        int n = l_base_path(S, ci->bases[i], owner, sub, S_MAX_MEMBERS);
        if (n >= 0) {
            if (n + 1 > cap) return -1;
            out[0] = i;
            for (int k = 0; k < n; k++) out[k + 1] = sub[k];
            return n + 1;
        }
    }
    return -1;
}

/* 基路径含非零跳？（全零 = 位 0 链，零调整：调用方沿用原文本） */
int l_path_shifted(const int *path, int n) {
    for (int i = 0; i < n; i++)
        if (path[i]) return 1;
    return 0;
}

/* 带起点的偏移判定（W3.2 虚根头）：下标全 0 但跨过虚根头时基位 0 偏移 18。 */
int l_path_shifted_from(Sema *S, const char *from, const int *path, int n) {
    return sema_path_shifted(S, from, path, n);
}

/* 基路径 → C 成员访问链（T2-b-0）：x 是指针 / 引用（is_ptr）时首跳 ->，其后
 * 子对象是结构成员一律 .；x 是对象时全用 .。例：path=[0,1] →
 * x.__base.__base1 / x->__base.__base1。 */
char *l_hop_text(const char *x, const int *path, int n, int is_ptr) {
    char *form = lo_strdup(x);
    for (int i = 0; i < n; i++)
        form = lo_printf("%s%s%s", form, (i == 0 && is_ptr) ? "->" : ".",
                         l_base_hop(path[i]));
    return form;
}

/* 指针 x 沿基路径 n 跳后的子对象**指针表达式**（带外层括号，T2-b-0b，单箭头形态）：
 * n=1 → `(&x->h1)`；n=2 → `(&(&x->h1)->h2)`。C 前端 HIR 路径只认每一跳一个 `->`——
 * 混合链 `x->h1.h2`（值位 / 取址位）都回退旧路径（裁决器实测）；X1 直出的结构前提是
 * 降级 C 全部走 HIR 路径，所以指针型子对象路径一律发这个形态。 */
char *l_sub_ptr(const char *x, const int *path, int n) {
    char *form = lo_strdup(x);
    for (int i = 0; i < n; i++)
        form = lo_printf("(&%s->%s)", form, l_base_hop(path[i]));
    return form;
}

/* 指针 x 的基子对象地址：n=1 沿用 `&(x->h1)`（既有文本不变）；n≥2 即子对象指针表达式 */
char *l_sub_addr(const char *x, const int *path, int n) {
    if (n == 1) return lo_printf("&(%s->%s)", x, l_base_hop(path[0]));
    return l_sub_ptr(x, path, n);
}

/* 指针 x 的基子对象的成员访问：`(&x->h1)->m`（与显式指针接收者既有文本相同） */
char *l_sub_member(const char *x, const int *path, int n, const char *m) {
    return lo_printf("%s->%s", l_sub_ptr(x, path, n), m);
}

static int l_is_ident(const char *x) {
    if (!(isalpha((unsigned char)x[0]) || x[0] == '_')) return 0;
    for (const char *p = x; *p; p++)
        if (!(isalnum((unsigned char)*p) || *p == '_')) return 0;
    return 1;
}

/* 对象左值 x（文本）沿基路径 n 跳的子对象**地址**（T2-b-0b）：C 前端 HIR 路径的取址
 * 判据只收 `&变量.成员` 一层点号（更深的点号链取址回退；值位深点号链不限）。
 * n=1 → `&(x.h1)`（既有文本不变）；n≥2 → 首跳点号、其后逐箭头 `(&(&x.h1)->h2)`；
 * x 本身是复合左值（x.m / p->m）→ 先 `(&x)` 再逐箭头。 */
char *l_obj_addr(const char *x, const int *path, int n) {
    if (n <= 0) return lo_strdup(x);
    if (l_is_ident(x)) {
        if (n == 1) return lo_printf("&(%s.%s)", x, l_base_hop(path[0]));
        return l_sub_ptr(lo_printf("(&%s.%s)", x, l_base_hop(path[0])), path + 1, n - 1);
    }
    return l_sub_ptr(lo_printf("(&%s)", x), path, n);
}

/* 对象访问继承成员：声明类 owner ≠ 对象静态类 → 槽位下标序列；直达成员/不可
 * 判定=0。（2026-12-05：此前 d.u / p->u 直发成员名——基类成员不在派生 struct
 * 的直接槽位，trirv_cc 报 unknown member。） */
int l_member_base_path(Sema *S, Node *e, int *out, int cap) {
    const char *owner = e->owner;
    if (!owner || e->ref_kind == RK_STATIC || !e->a) return 0;
    CType *ot = e->a->sty;
    if (!ot) return 0;
    const char *ocls;
    if (type_kind(ot) == TY_PTR || ctype_is_ref(ot)) ocls = ctype_name(ctype_pointee(ot));
    else if (type_kind(ot) == TY_STRUCT) ocls = ctype_name(ot);
    else return 0;
    if (!ocls || !strcmp(owner, ocls)) return 0;
    int n = l_base_path(S, ocls, owner, out, cap);
    return n > 0 ? n : 0;
}

/* ---- 子对象表：基类声明序，其后类类型成员声明序（析构=逆序）---- */
typedef struct { const char *recv; const char *key; } SubObj;

/* 基子对象接收者：非虚根头类的位 0 基在偏移 0；虚根类（W3.2 方案 A）位 0 基在头后，
 * 必须取 &this_->__base；位 i>0 基总在 __base<i>。 */
static const char *base_recv_text(Sema *S, ClassInfo *ci, int i, const char *bkey) {
    if (i == 0) {
        if (sema_vroot_head(S, ci)) return lo_strdup("&this_->__base");
        return lo_printf("(struct %s *)this_", l_flat(bkey));
    }
    return lo_printf("&this_->__base%d", i);
}

static int sub_objs(Sema *S, ClassInfo *ci, SubObj *out, int cap) {
    int n = 0;
    for (int i = 0; i < ci->nbases && n < cap; i++) {
        out[n].recv = base_recv_text(S, ci, i, ci->bases[i]);
        out[n].key = ci->bases[i];
        n++;
    }
    for (int i = 0; i < ci->nmems && n < cap; i++) {
        if (type_kind(ci->mems[i].ty) != TY_STRUCT) continue;
        out[n].recv = lo_printf("&this_->%s", ci->mems[i].name);
        out[n].key = ctype_name(ci->mems[i].ty);
        n++;
    }
    return n;
}

/* 构造异常展开的逆序台阶：__init_stage 记录已构造完成的非平凡子对象数（构造
 * 序编号 1..S）；任一检查点按台阶逆序析构已完成部分后返回。 */
static char *init_stair(const SubObj *staged, int ns) {
    char *out = lo_strdup("");
    for (int i = ns - 1; i >= 0; i--)
        out = lo_printf("%sif (__init_stage >= %d) { %s_dtor(%s); } ", out,
                        i + 1, l_flat(staged[i].key), staged[i].recv);
    return out;
}

/* 一条初始化步骤的降级文本。非 EH=直接执行；EH=实参先求入临时量（可抛调用
 * 各自守卫）→ 守卫下构造/赋值 → 非平凡子对象完成则进度 +1（独立守卫：构造
 * 自身抛出时不计完成）→ 检查点（展开已完成子对象并返回）。 */
static char *init_step_text(const char *fname, const char *recv,
                            const char *scalar, Node *args, Node *sig, LowerCtx *c,
                            int stage, const char *stair) {
    char *rargs = NULL;
    if (!c->eh_flag) {
        rargs = l_value_args(args, sig, c);
        return scalar ? lo_printf("this_->%s = %s;", scalar, rargs)
                      : lo_printf("%s(%s%s);", fname, recv,
                                  rargs[0] ? lo_printf(", %s", rargs) : "");
    }
    char *pre = lo_strdup("");
    for (Node *a = args; a; a = a->next)
        if (l_eh_has_call(a)) {
            char *v;
            pre = l_eh_cat(pre, l_eh_eval(a, c, &v));
        }
    rargs = l_value_args(args, sig, c);
    char *call = scalar ? lo_printf("this_->%s = %s;", scalar, rargs)
                        : lo_printf("%s(%s%s);", fname, recv,
                                    rargs[0] ? lo_printf(", %s", rargs) : "");
    char *parts = l_eh_cat(pre, l_eh_guard(call));
    if (stage > 0)
        parts = l_eh_cat(parts, l_eh_guard("__init_stage = __init_stage + 1;"));
    parts = l_eh_cat(parts, lo_printf("if (__ex_active) { %sreturn; }", stair));
    return parts;
}

static char *join_list(char *out, const char *x) {
    if (!x || !x[0]) return out;
    return out[0] ? lo_printf("%s %s", out, x) : lo_strdup(x);
}

void l_emit_ctor_protos(Sema *S, Node *tu) {
    for (Node *cd = tu->a; cd; cd = cd->next) {
        if (cd->forward) continue;
        ClassInfo *ci = sema_find_class(S, ctor_ckey_of(cd));
        if (!ci) continue;
        char *cname = l_flat(ci->key);
        for (Node *ct = ci->ctors; ct; ct = ct->next) {
            if (ct->deleted) continue;        /* 删除的隐式默认 ctor：不发射（使用处 E0） */
            char *params = lo_printf("struct %s *this_", cname);
            char *ps = ctor_join_params(ct->items);
            if (ps[0]) params = lo_printf("%s, %s", params, ps);
            lo_emit_unit(lo_printf("void %s(%s);", l_ctor_fname(ci->key, ct), params));
        }
    }
}

void l_emit_ctors(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, ctor_ckey_of(cd));
    if (!ci) return;
    char *cname = l_flat(ci->key);
    for (Node *ct = ci->ctors; ct; ct = ct->next) {
        if (!ct->b) continue;                 /* 声明（体=外联定义并入实例） */
        if (ct->deleted) continue;
        char *cfname = l_ctor_fname(ci->key, ct);
        char *params = lo_printf("struct %s *this_", cname);
        char *ps = ctor_join_params(ct->items);
        if (ps[0]) params = lo_printf("%s, %s", params, ps);
        Scope *sc = sema_scope_new(root);
        declare_params(sc, ct->items);
        FnState fs = { NULL, NULL };
        LowerCtx c;
        memset(&c, 0, sizeof(c));
        c.sc = sc; c.cls = ci->key; c.fs = &fs; c.eh_flag = S->eh_flag;
        c.ret_void = 1;               /* ctor=void：上浮检查点 `return;` */
        c.dtors = l_dtor_child(NULL);
        char *vset = ci->nvslots ? l_ctor_vset(S, cd, ci) : lo_strdup("");
        /* 消费 sema 的规范化初始化清单 */
        SubObj staged[S_MAX_MEMBERS];
        int nstaged = 0;
        for (Node *st = ct->init_plan; st; st = st->next)
            if (st->f1 != SP_SCALAR && has_dtor(st->s2) && nstaged < S_MAX_MEMBERS) {
                staged[nstaged].recv = st->f1 == SP_BASE
                    ? base_recv_text(S, ci, (int)st->num, st->s2)
                    : lo_printf("&this_->%s", st->s);
                staged[nstaged].key = st->s2;
                nstaged++;
            }
        char *stair = init_stair(staged, nstaged);
        LowerCtx ec = c;                      /* 子对象实参临时量的语句帧 */
        l_eh_frame_begin(&ec);
        char *sub_txt = lo_strdup("");
        int n_stg = 0;
        for (Node *st = ct->init_plan; st; st = st->next) {
            const char *recv = NULL;
            const char *fname = NULL;
            int stage = 0;
            if (st->f1 != SP_SCALAR) {
                recv = st->f1 == SP_BASE
                    ? base_recv_text(S, ci, (int)st->num, st->s2)
                    : lo_printf("&this_->%s", st->s);
                fname = l_ctor_fname(st->s2, st->sig);
                stage = has_dtor(st->s2) ? ++n_stg : 0;
            }
            char *one = init_step_text(fname, recv, st->f1 == SP_SCALAR ? st->s : NULL,
                                       st->items, st->sig, &ec, stage, stair);
            sub_txt = join_list(sub_txt, one);
        }
        int ntmp = 0;
        char **taken = l_eh_take_decls(&ec, &ntmp);
        char **tmps = malloc(sizeof(char *) * (size_t)(ntmp ? ntmp : 1));
        for (int i = 0; i < ntmp; i++) tmps[i] = taken[i];   /* 帧表后续会增长：先拷出 */
        l_eh_frame_end(&ec);
        char *pre = l_ctor_prelude(l_body_first(ct->b));
        char *ustmts = l_stmts(l_body_first(ct->b), &c, 0);
        char *cdt = l_scope_dtors(&c);
        if (cdt[0]) ustmts = ustmts[0] ? lo_printf("%s %s", ustmts, cdt) : cdt;
        if (S->eh_flag && nstaged > 0) {
            /* 有非平凡子对象：进度计数 + 用户体单独成函数 */
            char *bargs = lo_strdup("this_");
            for (Node *p = ct->items; p; p = p->next)
                bargs = lo_printf("%s, %s", bargs, p->s);
            char *bbody = join_list(join_list(lo_strdup(pre), vset), ustmts);
            char *sig = lo_printf("%s_body(%s)", cfname, params);
            if (bbody[0])
                lo_emit_unit(lo_printf("void %s { %s }", sig, bbody));
            else
                lo_emit_unit(lo_printf("void %s { }", sig));
            char *tail = lo_printf("%s %s_body(%s); if (__ex_active) { %sreturn; }",
                                   sub_txt, cfname, bargs, stair);
            char *body = lo_strdup("int __init_stage = 0;");
            for (int i = 0; i < ntmp; i++) body = join_list(body, tmps[i]);
            body = join_list(body, tail);
            lo_emit_unit(lo_printf("void %s(%s) { %s }", cfname, params, body));
            continue;
        }
        char *body = pre[0] ? lo_strdup(pre) : lo_strdup("");
        for (int i = 0; i < ntmp; i++) body = join_list(body, tmps[i]);
        body = join_list(join_list(join_list(body, sub_txt), vset), ustmts);
        if (!body[0])
            lo_emit_unit(lo_printf("void %s(%s) { }", cfname, params));
        else
            lo_emit_unit(lo_printf("void %s(%s) { %s }", cfname, params, body));
    }
}

void l_emit_dtor(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, ctor_ckey_of(cd));
    if (!ci || !ci->dtor) return;
    char *cname = l_flat(ci->key);
    Scope *sc = sema_scope_new(root);
    FnState fs = { NULL, NULL };
    LowerCtx c;
    memset(&c, 0, sizeof(c));
    c.sc = sc; c.cls = ci->key; c.fs = &fs; c.eh_flag = S->eh_flag;
    c.dtors = l_dtor_child(NULL);
    c.ret_void = 1;
    char *pre = l_ctor_prelude(l_body_first(ci->dtor->b));
    char *body = l_stmts(l_body_first(ci->dtor->b), &c, 0);
    char *ddt = l_scope_dtors(&c);
    if (ddt[0]) body = body[0] ? lo_printf("%s %s", body, ddt) : ddt;
    if (pre[0]) body = lo_printf("%s%s", pre, body);
    /* 用户体之后逆序析构类类型成员与基类；有子对象析构时用户体单独成函数 */
    SubObj subs[S_MAX_MEMBERS];
    int nsubs = sub_objs(S, ci, subs, S_MAX_MEMBERS);
    char *sdts = lo_strdup("");
    for (int i = nsubs - 1; i >= 0; i--)
        if (has_dtor(subs[i].key))
            sdts = lo_printf("%s%s_dtor(%s); ", sdts, l_flat(subs[i].key), subs[i].recv);
    char *head = lo_printf("void %s_dtor(struct %s *this_) ", cname, cname);
    char *bsig = lo_printf("%s_dtor_body(struct %s *this_)", cname, cname);
    char *btxt = body[0] ? lo_printf("void %s { %s }", bsig, body)
                         : lo_printf("void %s { }", bsig);
    if (S->eh_flag) {
        /* 析构在展开期必须无条件运行（[class.dtor]；test78 实证：体内含调用的
         * 析构被入口守卫整体跳过）。包装器=唯一出口：入口暂存在飞状态并清零，
         * 体按"无异常"执行；异常逃逸出析构体 = terminate（clang 实测：有无外层
         * 在飞异常皆然，体内自行捕获不算）；恢复在飞状态后逆序析构子对象。
         * EH TU 内恒用分离形态。 */
        lo_emit_unit(btxt);
        lo_emit_unit(lo_printf("%s{ int __nw = __ex_active; __ex_active = 0; "
                               "%s_dtor_body(this_); "
                               "if (__ex_active) { exit(134); } "
                               "__ex_active = __nw; %s}",
                               head, cname, sdts));
        return;
    }
    if (sdts[0]) {
        lo_emit_unit(btxt);
        lo_emit_unit(lo_printf("%s{ %s_dtor_body(this_); %s}", head, cname, sdts));
        return;
    }
    if (body[0])
        lo_emit_unit(lo_printf("%s{ %s }", head, body));
    else
        lo_emit_unit(lo_printf("%s{ }", head));
}
