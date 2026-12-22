/* cpp_sema_find.c —— S2：成员/方法/静态查找（多基 DFS）+ 访问控制 +
 * 抽象类判定 + 默认实参检查（0.1.5）。诊断码与 Python 版恒等。 */
#include "cpp_sema.h"
#include "cpp_mangle.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

extern void sema_error(const char *code, const char *msg);

static ClassInfo *find_ci_of(Sema *S, const char *key) {
    return key ? sema_find_class(S, key) : NULL;
}

/* visible_method_names：本类链全部方法名（隐式 this 判定集） */
int sema_visible_method(Sema *S, const char *cname, const char *name) {
    ClassInfo *ci = find_ci_of(S, cname);
    for (; ci; ) {
        for (Node *m = ci->methods; m; m = m->next)
            if (!strcmp(m->s, name)) return 1;
        ci = ci->base ? find_ci_of(S, ci->base) : NULL;
    }
    return 0;
}

/* find_member_owner：多基 DFS 全量收集；两分支同名=E0 二义（Python 703） */
static void fmo(Sema *S, const char *cname, const char *name,
                char **owner_out, char **seen, int *nseen,
                CType **out, int *nhit) {
    if (!cname) return;
    for (int i = 0; i < *nseen; i++)
        if (!strcmp(seen[i], cname)) return;
    if (*nseen < 64) seen[(*nseen)++] = strdup(cname);
    ClassInfo *ci = find_ci_of(S, cname);
    if (!ci) return;
    for (int i = 0; i < ci->nmems; i++) {
        if (!strcmp(ci->mems[i].name, name)) {
            if (*nhit == 0) { *out = ci->mems[i].ty; *owner_out = ci->key; }
            (*nhit)++;
        }
    }
    for (int b = 0; b < ci->nbases; b++)
        fmo(S, ci->bases[b], name, owner_out, seen, nseen, out, nhit);
}

CType *sema_find_member_owner(Sema *S, const char *cname, const char *name,
                              char **owner_out) {
    char *seen[64]; int ns = 0;
    CType *out = NULL; int nhit = 0;
    char *owner = NULL;
    fmo(S, cname, name, &owner, seen, &ns, &out, &nhit);
    if (nhit > 1)
        sema_error("E0", "成员二义（多基类同名字面——子集拒绝）");
    if (owner_out) *owner_out = owner;
    return out;
}

CType *sema_find_member(Sema *S, const char *cname, const char *name) {
    char *owner = NULL;
    return sema_find_member_owner(S, cname, name, &owner);
}

/* fso：类 cname 及其基子树里的静态成员，按名字查找的语义——本类声明即结果（隐藏基类的同名）；否则各直接基
 * 各自递归查找，结果合并：一处 = 命中，多处 = 二义（中间基类的声明只算它那一处）。返回找到的处数。 */
static int fso(Sema *S, const char *cname, const char *name,
               char **owner_out, CType **ty_out, int depth) {
    ClassInfo *ci;
    int nhit = 0;

    if (!cname || depth > S_MAX_CLASSES) return 0;
    ci = find_ci_of(S, cname);
    if (!ci) return 0;
    for (int i = 0; i < ci->nstatics; i++) {
        if (!strcmp(ci->statics[i].name, name)) {
            *ty_out = ci->statics[i].ty;
            *owner_out = ci->key;
            return 1;
        }
    }
    for (int b = 0; b < ci->nbases; b++) {
        char *bown = NULL;
        CType *bty = NULL;
        int h = fso(S, ci->bases[b], name, &bown, &bty, depth + 1);

        if (h == 0) continue;
        if (nhit == 0) {
            *owner_out = bown;
            *ty_out = bty;
        }
        nhit += h;
    }
    return nhit;
}

/* find_static_owner：本类声明优先（隐藏基类的同名），再到各基子树里找；基类里多处同名 = E0 二义。
 * DEF-MB-STATIC-OWNER-01（2026-12-20 段 38 审计）：此前「沿位 0 链（static 面单链即可）」——非位 0 基里
 * 声明的静态成员，从派生类无限定 / 限定 / 对象访问都被误判成未声明（宿主正常）。单继承下查找序不变。 */
CType *sema_find_static_owner(Sema *S, const char *cname, const char *name,
                              char **owner_out) {
    int nhit;
    CType *ty = NULL;
    char *owner = NULL;

    nhit = fso(S, cname, name, &owner, &ty, 0);
    if (nhit > 1)
        sema_error("E0", "静态成员二义（多基类同名——子集拒绝）");
    if (owner_out) *owner_out = nhit ? owner : NULL;
    return nhit ? ty : NULL;
}

/* find_method_owner：多基 DFS（声明序先序先得=遮蔽）；同层多参命中=E0
 * DEF-SEMA-METHODSEEN-OVF-01（2026-12-20 #94 修后复探）：栈与已访问表原是 stack[256] / seen[64] 两个定长栈数组——
 * seen 按 seen_n++ 无上界自增，起点可达的类 ≥ 65 个且遍历走满时越界写（ASan：stack-buffer-overflow WRITE；
 * 普通构建崩溃、无诊断）；stack 满时静默丢基（定长表纪律）。两者改 sema_ptrs_push 动态扩容；只存借用的类键
 * （归 ClassInfo 或调用方所有），不再 strdup。访问序与比对口径不变。 */
Node *sema_find_method_owner(Sema *S, const char *cname, const char *name,
                             int nargs, char **owner_out) {
    Node *hit = NULL; char *hit_owner = NULL;
    char **stack = NULL; int nsp = 0, spcap = 0;
    char **seen = NULL; int ns = 0, seencap = 0;

    /* 迭代 DFS：显式栈（类键 + 是否已查） */
    sema_ptrs_push((void ***)&stack, &nsp, &spcap, (void *)cname);
    while (nsp) {
        const char *c = stack[--nsp];
        int dup = 0;
        for (int i = 0; i < ns; i++)
            if (!strcmp(seen[i], c)) { dup = 1; break; }
        if (dup) continue;
        sema_ptrs_push((void ***)&seen, &ns, &seencap, (void *)c);
        ClassInfo *ci = find_ci_of(S, c);
        if (!ci) continue;
        int found_here = 0;
        for (Node *m = ci->methods; m; m = m->next) {
            if (strcmp(m->s, name)) continue;
            found_here = 1;
            int n = ast_count(m->items);
            if (n == nargs) { hit = m; hit_owner = (char *)c; break; }
            /* 默认实参补全形态 */
            int all_dfl = 1;
            int cnt = 0;
            for (Node *pd = m->items; pd; pd = pd->next) {
                if (cnt++ >= nargs && !pd->c) { all_dfl = 0; break; }
            }
            if (n > nargs && all_dfl) { hit = m; hit_owner = (char *)c; break; }
        }
        if (hit) break;
        if (found_here) break;                /* 本类有声明：遮蔽基类 */
        for (int b = 0; b < ci->nbases; b++)
            sema_ptrs_push((void ***)&stack, &nsp, &spcap, ci->bases[b]);
    }
    free(stack);
    free(seen);
    if (owner_out) *owner_out = hit_owner;
    return hit;
}

Node *sema_find_method(Sema *S, const char *cname, const char *name,
                       int nargs) {
    char *o = NULL;
    Node *m = sema_find_method_owner(S, cname, name, nargs, &o);
    return m;
}

/* find_free_func：限定名直查；裸名 → cur_ns::name → 全局。
 * 0.1.6 P0 实体化（对齐 Python build_funcs/find_free_func）：
 * 形参后缀默认实参可补全；同键多候选=E0 歧义。 */
static int nargs_ok(Node *decl, int nargs) {
    int n = ast_count(decl->items);
    if (n == nargs) return 1;
    if (n < nargs) return 0;
    int cnt = 0;
    for (Node *p = decl->items; p; p = p->next, cnt++)
        if (cnt >= nargs && !p->c) return 0;
    return 1;
}

Node *sema_find_free_func(Sema *S, const char *name, int nargs,
                          const char *cur_ns) {
    char key[256];
    const char *tried[2] = { name, NULL };
    if (cur_ns && !strstr(name, "::")) {
        snprintf(key, sizeof(key), "%s::%s", cur_ns, name);
        tried[1] = key;
    }
    for (int t = 0; t < 2; t++) {
        if (!tried[t]) continue;
        Node *hit = NULL; int nhit = 0;
        for (int i = 0; i < S->nfuncs; i++) {
            Node *f = S->funcs[i];
            char fkey[256];
            snprintf(fkey, sizeof(fkey), "%s%s%s", f->ns ? f->ns : "",
                     f->ns ? "::" : "", f->s);
            if (strcmp(fkey, tried[t])) continue;
            if (!nargs_ok(f, nargs)) continue;
            hit = f; nhit++;
        }
        if (nhit > 1)
            sema_error("E0", "自由函数重载歧义");
        if (hit) return hit;                  /* 内层 ns 优先（C++ 查找序） */
    }
    return NULL;
}

/* 拷贝 ctor 判定：单参 const Own&（0.0.29，非 const 形态=子集外） */
int sema_is_copy_ctor(Node *ctor, const char *ckey) {
    if (!ctor || ast_count(ctor->items) != 1) return 0;
    CType *pty = ctor->items->ty;
    return pty && ctype_is_ref(pty) && ctype_pointee(pty) &&
           type_kind(ctype_pointee(pty)) == TY_STRUCT &&
           !strcmp(ctype_name(ctype_pointee(pty)), ckey) &&
           ctype_is_const(ctype_pointee(pty));
}

/* 常量表达式（字面量/算术）——默认实参限制 */
static int is_const_expr(Node *e) {
    if (!e) return 0;
    if (e->k == NK_NUM) return 1;
    if (e->k == NK_BIN) return is_const_expr(e->a) && is_const_expr(e->b);
    if (e->k == NK_UN) return is_const_expr(e->a);
    return 0;
}

/* check_defaults：后缀规则 + 常量表达式 + 形参类别限制（0.0.11） */
void sema_check_defaults(Sema *S, Node *decl) {
    (void)S;
    if (!decl) return;
    int seen_default = 0;
    int i = 0;
    for (Node *p = decl->items; p; p = p->next, i++) {
        if (!p->c) {
            if (seen_default)
                sema_error("E0", "形参默认实参后缀规则要求一旦有默认，后续必须全有");
            continue;
        }
        seen_default = 1;
        if (!is_const_expr(p->c))
            sema_error("E0", "默认实参限常量表达式（字面量/算术）");
        if (ctype_is_ref(p->ty) && !ctype_is_const(ctype_pointee(p->ty)))
            sema_error("E0", "非 const 引用形参默认实参=左值需求，子集外拒绝");
        if (type_kind(p->ty) == TY_STRUCT)
            sema_error("E0", "对象形参默认实参（拷贝构造语义）= 后续版本");
    }
}

/* 虚根（W3.2/T2-b-3 方案 A）：位 0 链上从基到派生第一个多态类（nvslots>0）。
 * 多基链保持旧口径（位 0 链底）；本批只承诺单链位 0 基。 */
static const char *vroot_legacy(Sema *S, const char *cname) {
    const char *c = cname;
    char *seen[64]; int ns = 0;
    while (c) {
        int dup = 0;
        for (int i = 0; i < ns; i++)
            if (!strcmp(seen[i], c)) { dup = 1; break; }
        if (dup) return c;
        if (ns < 64) seen[ns++] = (char *)c;
        ClassInfo *ci = sema_find_class(S, c);
        if (!ci || !ci->base) return c;
        c = ci->base;
    }
    return c;
}

const char *sema_vroot_of(Sema *S, const char *cname) {
    {   /* 多基链：保持旧 l_root_of 口径 */
        const char *x = cname;
        char *seen[64]; int ns = 0;
        while (x) {
            int dup = 0;
            for (int i = 0; i < ns; i++)
                if (!strcmp(seen[i], x)) { dup = 1; break; }
            if (dup) break;
            if (ns < 64) seen[ns++] = (char *)x;
            ClassInfo *ci = sema_find_class(S, x);
            if (!ci) break;
            if (ci->nbases > 1) return vroot_legacy(S, cname);
            if (!ci->base) break;
            x = ci->base;
        }
    }
    {
        const char *c = cname;
        const char *root = NULL, *bottom = cname;
        char *seen[64]; int ns = 0;
        while (c) {
            int dup = 0;
            for (int i = 0; i < ns; i++)
                if (!strcmp(seen[i], c)) { dup = 1; break; }
            if (dup) return root ? root : c;
            if (ns < 64) seen[ns++] = (char *)c;
            ClassInfo *ci = sema_find_class(S, c);
            if (!ci) return root ? root : c;
            if (ci->nvslots > 0) root = c;
            bottom = c;
            if (!ci->base) break;
            c = ci->base;
        }
        return root ? root : bottom;
    }
}

int sema_vroot_head(Sema *S, ClassInfo *ci) {
    if (!ci || ci->nvslots <= 0) return 0;
    if (ci->nbases == 0) return 1;
    if (ci->nbases != 1) return 0;
    const char *r = sema_vroot_of(S, ci->key);
    return r && !strcmp(r, ci->key);
}

/* 基路径是否产生非零调整：任一跳下标非 0，或跨过虚根头（基位 0 在头后）。 */
int sema_path_shifted(Sema *S, const char *from, const int *path, int n) {
    const char *cur = from;
    if (!cur || !path || n <= 0) return 0;
    for (int i = 0; i < n; i++) {
        if (path[i] != 0) return 1;
        ClassInfo *ci = sema_find_class(S, cur);
        if (!ci) return 0;
        if (sema_vroot_head(S, ci)) return 1;
        if (path[i] < 0 || path[i] >= ci->nbases) return 0;
        cur = ci->bases[path[i]];
    }
    return 0;
}

/* 类尺寸（tryte）：每成员一槽 9；嵌套类/基子对象递归；虚根头 +18。
 * 与 trirv_cc sizeof 逐项对齐（0.1.1 G2）——throw 容量检查用。 */
static int class_size_r(Sema *S, const char *ckey, char **seen, int nseen) {
    for (int i = 0; i < nseen; i++)
        if (!strcmp(seen[i], ckey)) return 0;
    if (nseen < 64) seen[nseen++] = (char *)ckey;
    ClassInfo *ci = sema_find_class(S, ckey);
    if (!ci) return 0;
    int sz = 0;
    if (sema_vroot_head(S, ci)) sz += 18;
    for (int b = 0; b < ci->nbases; b++)
        sz += class_size_r(S, ci->bases[b], seen, nseen);
    for (int m = 0; m < ci->nmems; m++) {
        CType *mt = ci->mems[m].ty;
        if (type_kind(mt) == TY_STRUCT) sz += class_size_r(S, ctype_name(mt), seen, nseen);
        else sz += 9;
    }
    return sz;
}

int sema_class_size(Sema *S, const char *ckey) {
    char *seen[64]; int ns = 0;
    return class_size_r(S, ckey, seen, ns);
}

/* 链上查找槽 impl——body NULL（纯虚）不算 impl */
Node *sema_chain_impl(Sema *S, const char *ckey, const char *slot) {
    const char *c = ckey;
    while (c) {
        ClassInfo *ci = find_ci_of(S, c);
        if (!ci) return NULL;
        for (Node *m = ci->methods; m; m = m->next)
            if (!strcmp(m->s, slot) && m->b) return m;
        c = ci->base;
    }
    return NULL;
}


/* check_defaults 实体见上（0.1.6 P0 替换占位桩）。 */

/* fn_dtors RAII 对链（NK_INIT: s=var, s2=ckey） */
void sema_fn_dtor_push(Sema *S, const char *var, const char *ckey) {
    Node *n = ast_new(NK_INIT, 0);
    n->s = strdup(var); n->s2 = strdup(ckey);
    n->next = S->fn_dtors; S->fn_dtors = n;
}

/* 审计 F6：指针↔整数隐式转换双向拒绝（零指针字面量 0 豁免） */
void sema_guard_ptr_int(Sema *S, CType *lt, CType *rt, Node *rhs) {
    (void)S;
    extern Node *cpp_ast_num(long long v, int line);
    CType *lb = ctype_is_ref(lt) ? ctype_pointee(lt) : lt;
    CType *rb = ctype_is_ref(rt) ? ctype_pointee(rt) : rt;
    if (type_kind(lb) == TY_PTR && type_kind(rb) == TY_INT) {
        if (!(rhs->k == NK_NUM && rhs->num == 0))
            sema_error("E0", "整数→指针隐式转换（reinterpret_cast=0.0.31 子集拒绝；零指针字面量 0 除外）");
    }
    if (type_kind(lb) == TY_INT && type_kind(rb) == TY_PTR)
        sema_error("E0", "指针→整数隐式转换（reinterpret_cast=0.0.31 子集拒绝）");
}

/* 槽的实现者：本类 → 各基子树深度优先（声明序）。T2-b-0（DEF-MB-ABSTRACT-01）：
 * 此前用 sema_chain_impl 只沿位 0 链——位 i>0 基的非纯虚函数未被派生类覆写时，
 * 派生类被误判成抽象类（C++：继承到的实现即可实例化）。 */
static Node *impl_dfs(Sema *S, const char *ckey, const char *slot, int depth) {
    if (!ckey || depth > S_MAX_CLASSES) return NULL;
    ClassInfo *ci = sema_find_class(S, ckey);
    if (!ci) return NULL;
    for (Node *m = ci->methods; m; m = m->next)
        if (!strcmp(m->s, slot) && m->b) return m;
    for (int i = 0; i < ci->nbases; i++) {
        Node *m = impl_dfs(S, ci->bases[i], slot, depth + 1);
        if (m) return m;
    }
    return NULL;
}

int sema_is_abstract(Sema *S, const char *ckey) {
    ClassInfo *ci = sema_find_class(S, ckey);
    if (!ci) return 0;
    for (int i = 0; i < ci->nvslots; i++)
        if (!impl_dfs(S, ckey, ci->vslots[i], 0)) return 1;
    return 0;
}
