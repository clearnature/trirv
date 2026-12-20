/* cpp_lower_stmt.c —— 0.1.6 P2：语句降级（对齐 cpp_lower.py
 * 572-822 子集：VarDecl/CtorStmt/ExprStmt/Return/If/While/For/Block/
 * DeleteStmt + hoist_pre 四通道；CopyInit=P4）。
 * 2026-12-05 EH 两段式重做：l_stmt 在 EH TU 走语句帧（l_eh_hoist_pre +
 * l_eh_stmt，对齐 Python stmt()/eh_stmt），函数级检查点/守卫全部由
 * cpp_lower_eh*.c 发射；本文件的 l_stmt1=非 EH 路径与 EH 回退路径。 */
#include "cpp_lower.h"
#include <stdlib.h>
#include <string.h>

/* RAII 唯一存储名作用域链（对齐 Python __store__）。 */
struct LStore {
    LStore *parent;
    struct { char *name, *store; } *v;
    int n, cap;
};

struct LDtor {
    LDtor *parent;
    Node *head, *tail;      /* 本作用域对象，构造序 */
};

LDtor *l_dtor_child(LDtor *parent) {
    LDtor *d = calloc(1, sizeof(LDtor));
    d->parent = parent;
    return d;
}

/* RAII 条目：s=存储名 s2=类键 mname=构造标志名（NULL=无条件析构）。
 * 带标志=条件析构并清零（守卫区内对象可能因异常而未构造完成）。 */
void l_dtor_add_flag(LowerCtx *c, const char *store, const char *ckey,
                     const char *flag) {
    if (!c->dtors) c->dtors = l_dtor_child(NULL);
    Node *n = ast_new(NK_INIT, 0);
    n->s = lo_strdup(store);
    n->s2 = lo_strdup(ckey);
    n->mname = flag ? lo_strdup(flag) : NULL;
    if (c->dtors->tail) c->dtors->tail->next = n;
    else c->dtors->head = n;
    c->dtors->tail = n;
}

void l_dtor_add(LowerCtx *c, const char *store, const char *ckey) {
    l_dtor_add_flag(c, store, ckey, NULL);
}

static char *dtor_rev(Node *n) {
    if (!n) return lo_strdup("");
    char *rest = dtor_rev(n->next);
    char *cur = n->mname
        ? lo_printf("if (%s) { %s_dtor(&%s); %s = 0; } ", n->mname,
                    l_flat(n->s2), n->s, n->mname)
        : lo_printf("%s_dtor(&%s); ", l_flat(n->s2), n->s);
    return rest[0] ? lo_printf("%s%s", rest, cur) : cur;
}

char *l_scope_dtors(LowerCtx *c) {
    return dtor_rev(c && c->dtors ? c->dtors->head : NULL);
}

/* break/continue 退出作用域的逆序析构（2026-12-05 第一档）：从边界作用域
 * （含）到当前作用域。对齐 cpp_lower.py exit_dtors——层间不加空格（与
 * Python "".join 同口径）。 */
char *l_exit_dtors(LowerCtx *c, LDtor *boundary, const char *what) {
    char *out = lo_strdup("");
    int hit = 0;
    for (LDtor *s = c ? c->dtors : NULL; s; s = s->parent) {
        char *d = dtor_rev(s->head);
        out = lo_printf("%s%s", out, d);
        if (s == boundary) { hit = 1; break; }
    }
    if (!hit) l_bug(what);
    return out;
}

/* 所有活跃作用域按构造序聚合后逆序析构（=最内层逆序、逐层向外）。
 * 对齐 Python live_dtors=_dtor_seq(全部对象)：层间不加空格。 */
char *l_live_dtors(LowerCtx *c) {
    char *out = lo_strdup("");
    for (LDtor *s = c ? c->dtors : NULL; s; s = s->parent)
        out = lo_printf("%s%s", out, dtor_rev(s->head));
    return out;
}

/* 单语句子作用域：BlockStmt 自带；有 dtor 才包 C 块（对齐 Python）。
 * brk/cont（2026-12-05）：循环/switch 体——新建一层作用域并登记为
 * break/continue 边界（体为块时，块作用域是它的子层，析构串自然包含）。 */
char *l_body_scope(Node *s, LowerCtx *c, int is_const, int brk, int cont) {
    if (s->k == NK_BLOCK && !brk && !cont) return l_stmt(s, c, is_const);
    LowerCtx bc = *c;
    bc.store = l_store_child(c->store);
    bc.dtors = l_dtor_child(c->dtors);
    if (brk) bc.break_at = bc.dtors;
    if (cont) bc.cont_at = bc.dtors;
    char *inner = l_stmt(s, &bc, is_const);
    char *dt = l_scope_dtors(&bc);
    /* 2026-12-05 根修（对齐 cpp_lower.py body_scope）：非块体一律包 C 块——
     * 降级文本常是多条 C 语句（析构+跳转 / 临时+析构+return / ctor+EH 检查），
     * 无花括号拼在 if/while/for 后会把跳转变无条件。块体（循环体的
     * NK_BLOCK）沿用旧式：块自带花括号，bc 层恒空。 */
    if (s->k == NK_BLOCK) return dt[0] ? lo_printf("{ %s %s}", inner, dt) : inner;
    return lo_printf("{ %s %s}", inner, dt);
}

/* X1-T0b-2：析构序列的结构化读取（HIR 生产者用；走法与 l_scope_dtors / l_live_dtors /
 * l_exit_dtors 相同）。mode 取 L_DTOR_SCOPE（只取 c->dtors 一层）、L_DTOR_LIVE（向上取到根）、
 * L_DTOR_EXIT（向上取到 boundary 层，含）。返回条数；*out 指向按析构序排好的条目表
 * （各层内逆构造序、内层先），下一次调用前有效。EXIT 找不到 boundary 时 l_bug。 */
static LDtorEnt *DT_ENT;
static int DT_N, DT_CAP;

int l_dtor_list(LowerCtx *c, int mode, LDtor *boundary, const LDtorEnt **out) {
    int hit = 0;
    DT_N = 0;
    for (LDtor *s = c ? c->dtors : NULL; s; s = s->parent) {
        int m = 0, base, k;
        Node *n;
        for (n = s->head; n; n = n->next) m++;
        if (DT_N + m > DT_CAP) {
            int nc = DT_CAP ? DT_CAP * 2 : 16;
            while (nc < DT_N + m) nc *= 2;
            DT_ENT = realloc(DT_ENT, sizeof(LDtorEnt) * (size_t)nc);
            if (!DT_ENT) l_bug("析构序列表内存");
            DT_CAP = nc;
        }
        base = DT_N;
        k = base + m - 1;                   /* 逆构造序：整层留位后从尾往前填 */
        for (n = s->head; n; n = n->next, k--) {
            DT_ENT[k].store = n->s;
            DT_ENT[k].ckey = n->s2;
            DT_ENT[k].flag = n->mname;
        }
        DT_N += m;
        if (mode == L_DTOR_SCOPE) break;
        if (mode == L_DTOR_EXIT && s == boundary) { hit = 1; break; }
    }
    if (mode == L_DTOR_EXIT && !hit) l_bug("break/continue 无循环/switch 边界");
    *out = DT_ENT;
    return DT_N;
}

LStore *l_store_child(LStore *parent) {
    LStore *s = calloc(1, sizeof(LStore));
    s->parent = parent;
    return s;
}

void l_store_declare(LowerCtx *c, const char *name, const char *store) {
    if (!c->store) c->store = l_store_child(NULL);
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
    for (LStore *s = c ? c->store : NULL; s; s = s->parent)
        for (int i = 0; i < s->n; i++)
            if (!strcmp(s->v[i].name, name)) return s->v[i].store;
    return NULL;
}

/* 局部声明的名字同时登记 sema 作用域与存储表（存储名 = 源码名）。DEF-LOWER-STORE-SHADOW-01
 * （X1-T2-b-2 实现期核出，单继承即有）：存储表此前只登记 RAII 对象（存储名 __raii_N_<name>），
 * 普通声明与 catch 形参只在作用域里——内层同名声明挡不住 l_store_find 向外找到外层 RAII 存储，
 * 文本指向外层对象（`T k(5); { int k = 7; return k; }` 发成 return __raii_1_k：VM 27 对宿主 7）。
 * X1 的名字查找用同一张表，两轨字节相同、一起错。 */
void l_decl_local(LowerCtx *c, const char *name, CType *ty) {
    sema_sc_declare(c->sc, name, ty);
    l_store_declare(c, name, name);
}

static int LRET_SEQ;

/* 拷贝初始化对象纳入 RAII 析构序列（2026-12-05：曾从不登记——`X b = a;` 退出
 * 作用域不析构）。非 EH 路径；EH 路径在 l_eh_stmt 内带构造标志登记。 */
static void copyinit_reg(Node *s, LowerCtx *c) {
    ClassInfo *ci = sema_find_class(GS, s->s);
    if (ci && ci->dtor) l_dtor_add_flag(c, s->s2, s->s, NULL);
}

char *l_stmts(Node *body, LowerCtx *c, int is_const) {
    char *out = lo_strdup("");
    for (Node *s = body; s; s = s->next) {
        char *u = l_stmt(s, c, is_const);
        out = out[0] ? lo_printf("%s %s", out, u) : u;
    }
    return out;
}

/* 值位实参（ctor / new 调用），按形参类型判（T2-b-0b，DEF-CTOR-REFARG-01）：
 *   引用形参 + 左值对象实参 → 取地址（l_addr_expr：带基路径注记的已是子对象地址）；
 *   引用形参 + 引用本体     → 直传存储名；其余 → 取值。
 * 此前一律取值：引用形参收左值对象时降级成传结构体（`X_ctor(&x, a)`）——不是合法 C，
 * trirv_cc 按「struct 实参传地址」碰巧接受，宿主编译器拒收。 */
char *l_value_args(Node *args, Node *sig, LowerCtx *c) {
    char *out = lo_strdup("");
    Node *pp = sig ? sig->items : NULL;

    for (Node *a = args; a; a = a->next, pp = pp ? pp->next : NULL) {
        int pref = pp && pp->ty && ctype_is_ref(pp->ty);
        int aref = a->sty && ctype_is_ref(a->sty);
        char *p;

        if (pref && !aref) p = l_addr_expr(a, c);
        else if (pref && aref) p = l_expr(a, c, 1);
        else p = l_expr(a, c, 0);
        out = out[0] ? lo_printf("%s, %s", out, p) : p;
    }
    return out;
}

static char *dtor_prefix(LowerCtx *c) { return l_live_dtors(c); }

int l_ret_seq_next(void) { return ++LRET_SEQ; }

/* 函数级上浮返回面：main=terminate 134 / 非 main 按签名；return 前析构活跃对象 */
char *l_eh_ret(LowerCtx *c) {
    char *dt = dtor_prefix(c);
    if (c->terminate) return lo_printf("%sreturn 134;", dt);
    return lo_printf("%s%s", dt, c->ret_void ? "return;" : "return 0;");
}

static char *hoist_pre(Node *s, LowerCtx *c) {
    if (!s->hoists) return lo_strdup("");
    char *out = lo_strdup("");
    for (Node *h = s->hoists; h; h = h->next) {
        const char *tn = h->s;
        Node *e = h->a;
        char *part = NULL;
        if (e->sty && type_kind(e->sty) == TY_STRUCT) {
            if (e->k == NK_FREECALL && e->sig && e->sig->k == NK_CTOR) {
                char *cf = l_flat(e->s);
                char *args = l_value_args(e->items, e->sig, c);
                part = lo_printf("struct %s %s; %s(&%s, %s);", cf, tn,
                                 l_ctor_fname(e->s, e->sig), tn, args);
            } else {
                char *cf = l_flat(type_name(e->sty));
                char *ce = l_expr(e, c, 0);
                part = lo_printf("struct %s %s; %s = %s;", cf, tn, tn, ce);
            }
        } else if (e->k == NK_NEW) {
            char *cf = l_flat(e->s);
            char *args = l_value_args(e->items, e->sig, c);
            char *alloc = l_alloc_expr(cf);
            char *ctor = e->sig
                ? (args[0] ? lo_printf(" %s(%s, %s);", l_ctor_fname(e->s, e->sig), tn, args)
                           : lo_printf(" %s(%s);", l_ctor_fname(e->s, e->sig), tn))
                : lo_strdup("");
            part = lo_printf("struct %s *%s = %s;%s", cf, tn, alloc, ctor);
        } else if (e->sty && type_kind(e->sty) == TY_PTR) {
            char *rf = l_flat(type_name(ctype_pointee(e->sty)));
            char *ce = l_expr(e, c, 0);
            part = lo_printf("struct %s_v *%s = %s;", rf, tn, ce);
        } else {
            char *ce = l_expr(e, c, 0);
            if (l_has_call(e))
                part = lo_printf("int %s; %s = %s;", tn, tn, ce);
            else
                part = lo_printf("const int %s = %s;", tn, ce);
        }
        out = out[0] ? lo_printf("%s %s", out, part) : part;
    }
    return out[0] ? lo_printf("%s ", out) : out;
}

char *l_stmt1(Node *s, LowerCtx *c, int is_const) {
    switch (s->k) {
    case NK_VARDECL: {
        l_decl_local(c, s->s, s->ty);   /* Python 先登记再发射；同时登记存储表（l_decl_local） */
        if (s->ty && ctype_is_ref(s->ty)) {
            /* 类类型引用=struct 前缀（type_c）：type_name 丢前缀时 trirv_cc
             * 不识该类型，后续成员访问失败（2026-12-05 s22 探针实证） */
            CType *pt = ctype_pointee(s->ty);
            char *ptc = l_type_c(pt);
            char *rhs;
            if (s->a && s->a->sty && ctype_is_ref(s->a->sty))
                rhs = l_expr(s->a, c, 1);
            else
                rhs = l_addr_expr(s->a, c);
            return lo_printf("%s *%s = %s;", ptc, s->s, rhs);
        }
        char *base;
        const char *cpre = "";
        if (s->ty && type_kind(s->ty) == TY_PTR) {
            base = l_type_c(s->ty);
        } else {
            base = lo_strdup(type_name(s->ty));
            cpre = (s->ty && ctype_is_const(s->ty)) ? "const " : "";
        }
        if (!s->a) return lo_printf("%s%s %s;", cpre, base, s->s);
        if (s->ty && type_kind(s->ty) == TY_PTR && s->a->k == NK_NEW) {
            char *cf = l_flat(s->a->s);
            char *args = l_value_args(s->a->items, s->a->sig, c);
            char *alloc = l_alloc_expr(cf);
            /* T2-b-0：new 的结果直接上转到位 i>0 基——完整类型先落临时 __new_<var>
             * （ctor 调在临时上），再取子对象给声明变量 */
            const char *var = s->a->up_n > 0 ? lo_printf("__new_%s", s->s) : s->s;
            char *ctor = s->a->sig
                ? (args[0] ? lo_printf(" %s(%s, %s);", l_ctor_fname(s->a->s, s->a->sig), var, args)
                           : lo_printf(" %s(%s);", l_ctor_fname(s->a->s, s->a->sig), var))
                : lo_strdup("");
            if (s->a->up_n > 0)
                return lo_printf("struct %s *%s = %s;%s %s %s = %s;", cf, var, alloc,
                                 ctor, l_type_c(s->ty), s->s,
                                 l_sub_addr(var, s->a->up_path, s->a->up_n));
            return lo_printf("struct %s *%s = %s;%s", cf, s->s, alloc, ctor);
        }
        char *val = l_expr(s->a, c, 0);
        if (l_has_call(s->a))
            return lo_printf("%s%s %s; %s = %s;", cpre, base, s->s, s->s, val);
        return lo_printf("%s%s %s = %s;", cpre, base, s->s, val);
    }
    case NK_CTORSTMT: {
        char *cf = l_flat(s->s);
        const char *store = s->mname ? s->mname : s->s2;
        l_store_declare(c, s->s2, store);
        char *args = l_value_args(s->items, s->sig, c);
        char *call = args[0]
            ? lo_printf("%s(&%s, %s);", l_ctor_fname(s->s, s->sig), store, args)
            : lo_printf("%s(&%s);", l_ctor_fname(s->s, s->sig), store);
        ClassInfo *ci = sema_find_class(GS, s->s);
        if (ci && ci->dtor) l_dtor_add(c, store, ci->key);
        if (l_ctor_hoisted(store)) return call;
        return lo_printf("struct %s %s; %s", cf, store, call);
    }
    case NK_EXPRSTMT: {
        char *raw = l_expr(s->a, c, 0);
        char *core = raw;
        /* 语句位：去掉赋值的外层括号（对齐 cpp_lower.py ExprStmt） */
        if (s->a->k == NK_ASSIGN && !s->a->call && raw[0] == '(')
            core = lo_printf("%.*s", (int)strlen(raw) - 2, raw + 1);
        return lo_printf("%s;", core);
    }
    case NK_RETURN: return l_ret_stmt(s, c);
    case NK_IF: {
        char *els = "";
        char *then_u = l_body_scope(s->b, c, is_const, 0, 0);
        char *out = lo_printf("if (%s) %s", l_expr(s->a, c, 0), then_u);
        if (s->c) {
            els = l_body_scope(s->c, c, is_const, 0, 0);
            out = lo_printf("%s else %s", out, els);
        }
        return out;
    }
    case NK_WHILE:
        return lo_printf("while (%s) %s", l_expr(s->a, c, 0),
                         l_body_scope(s->b, c, is_const, 1, 1));   /* 体=break/continue 边界 */
    case NK_FOR: {
        LowerCtx fc = *c;
        fc.store = l_store_child(c->store);
        fc.dtors = l_dtor_child(c->dtors);
        fc.break_at = fc.dtors;          /* init 作用域=break 边界（对齐 Python fsc） */
        char *init = s->a ? l_stmt(s->a, &fc, is_const) : lo_strdup(";");
        char *init_c = lo_strdup(init);
        size_t n = strlen(init_c);
        if (n && init_c[n - 1] == ';') init_c[n - 1] = 0;
        char *cond = s->b ? l_expr(s->b, &fc, 0) : lo_strdup("1");
        char *step = s->c ? l_expr(s->c, &fc, 0) : lo_strdup("");
        char *fbody = lo_printf("for (%s; %s; %s) %s", init_c, cond, step,
                                l_body_scope(s->d, &fc, is_const, 0, 1));   /* 体=continue 边界 */
        char *dt = l_scope_dtors(&fc);
        return dt[0] ? lo_printf("{ %s %s}", fbody, dt) : fbody;
    }
    case NK_BLOCK: {
        LowerCtx bc = *c;
        bc.store = l_store_child(c->store);
        bc.dtors = l_dtor_child(c->dtors);
        char *inner = l_stmts(s->items, &bc, is_const);
        char *dt = l_scope_dtors(&bc);
        return dt[0] ? lo_printf("{ %s %s}", inner, dt)
                     : lo_printf("{ %s }", inner);
    }
    case NK_DELETESTMT: {
        char *ce = l_expr(s->a, c, 0);
        char *out = NULL;
        if (s->s2)
            out = lo_printf("%s_dtor(%s);", l_flat(s->s2), ce);
        char *last;
        if (s->f2 && s->ty && ctype_pointee(s->ty))
            last = lo_printf("%s_delete(%s);", l_flat(ctype_name(ctype_pointee(s->ty))), ce);
        else
            last = lo_printf("__tri_delete(%s);", ce);
        return out ? lo_printf("%s %s", out, last) : last;
    }
    case NK_COPYINIT: {
        char *cf = l_flat(s->s);
        l_decl_local(c, s->s2, s->ty);
        if (s->a && s->a->k == NK_FREECALL && s->a->sig &&
            s->a->sig->k == NK_CTOR) {
            char *args = l_value_args(s->a->items, s->a->sig, c);
            copyinit_reg(s, c);
            return lo_printf("struct %s %s; %s(&%s, %s);", cf, s->s2,
                             l_ctor_fname(s->s, s->a->sig), s->s2, args);
        }
        char *rhs = l_expr(s->a, c, 0);
        copyinit_reg(s, c);
        if (s->conv)
            return lo_printf("struct %s %s; %s(&%s, %s);", cf, s->s2,
                             l_ctor_fname(s->s, s->conv), s->s2, rhs);
        if (s->f2 & 1)
            return lo_printf("struct %s %s; %s_ctor_copy(&%s, &(%s));",
                             cf, s->s2, cf, s->s2, rhs);
        return lo_printf("struct %s %s; %s = %s;", cf, s->s2, s->s2, rhs);
    }
    case NK_THROW:
    case NK_TRY:
        l_bug("throw/try 只出现在 EH TU（l_stmt 经 l_eh_stmt 降级）");
    case NK_SWITCH:
        return l_switch_stmt(s, c, is_const, NULL);
    case NK_BREAK:                       /* 2026-12-05：退出作用域逆序析构后 break */
        return lo_printf("%sbreak;", l_exit_dtors(c, c->break_at, "break 无循环/switch 边界"));
    case NK_CONT:
        return lo_printf("%scontinue;", l_exit_dtors(c, c->cont_at, "continue 无循环边界"));
    default:
        l_bug("未知语句节点");
    }
    return NULL;
}

/* return 语句降级（Python ret_stmt）：C++ 求值序=return 表达式先算入临时，
 * 再析构局部对象。 */
char *l_ret_stmt(Node *s, LowerCtx *c) {
    char *dt = dtor_prefix(c);
    if (!s->a) return lo_printf("%sreturn;", dt);
    char *rexpr;
    const char *rty;
    if (c->method && c->method->ty && ctype_is_ref(c->method->ty)) {
        rexpr = (s->a->sty && ctype_is_ref(s->a->sty))
            ? l_expr(s->a, c, 1) : l_addr_expr(s->a, c);
        rty = l_render_ret(c->method->ty);
    } else {
        rexpr = l_expr(s->a, c, 0);
        rty = c->method ? l_render_ret(c->method->ty) : "int";
    }
    if (!dt[0]) return lo_printf("return %s;", rexpr);
    char *tmp = lo_printf("__ret_tmp_%d", l_ret_seq_next());
    return lo_printf("%s %s = %s; %sreturn %s;", rty, tmp, rexpr, dt, tmp);
}

/* 语句入口：非 EH=hoist_pre + l_stmt1；EH TU=语句帧（替换表/临时量声明压栈
 * 弹栈）+ l_eh_hoist_pre + l_eh_stmt（返回 NULL 回退 l_stmt1）。对齐
 * Python stmt()。 */
char *l_stmt(Node *s, LowerCtx *c, int is_const) {
    /* 存储表/析构表须挂在调用方 ctx 上（EH 路径的语句帧是 ctx 副本——
     * 空 NULL 时在副本上新建会丢失后续语句的可见性） */
    if (!c->store) c->store = l_store_child(NULL);
    if (!c->dtors) c->dtors = l_dtor_child(NULL);
    if (!c->eh_flag) {
        char *pre = hoist_pre(s, c);
        char *body = l_stmt1(s, c, is_const);
        return pre[0] ? lo_printf("%s%s", pre, body) : body;
    }
    LowerCtx fc = *c;
    l_eh_frame_begin(&fc);
    char *pre = l_eh_hoist_pre(s, &fc);
    char *t = l_eh_stmt(s, &fc, is_const);
    if (!t) t = l_stmt1(s, &fc, is_const);
    l_eh_frame_end(&fc);
    return lo_printf("%s%s", pre, t);
}
