/* cpp_sema_op.c —— 0.1.6 P0 拆分：guards/bind 注记/默认实参/算子重载。
 * 原 cpp_sema_expr.c 辅助块直迁（函数行数纪律 ≤300）。 */
#include "cpp_sema.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

Node *sema_find_method_owner(Sema *, const char *cname, const char *name,
                             int nargs, char **owner_out);
Node *sema_find_free_func(Sema *, const char *name, int nargs,
                          const char *cur_ns);
CType *sema_set_ty(Node *e, CType *t);
CType *sema_check_expr(Sema *, Node *, Scope *, int);
void sema_guard_access(Sema *, const char *owner, const char *name,
                       int acc, const char *table_kind);
int sema_is_derived_from(Sema *S, const char *k, const char *base_cls);

void sema_guard_access(Sema *S, const char *owner, const char *name,
                       int acc, const char *table_kind) {
    (void)table_kind;
    if (acc == ACC_PUBLIC) return;
    const char *cur = S->cur_cls
        ? (S->cur_cls->s2 ? S->cur_cls->s2 : S->cur_cls->s) : NULL;
    int ok = 0;
    if (cur) {
        if (!strcmp(cur, owner)) ok = 1;
        else if (acc == ACC_PROTECTED) {
            /* protected：派生类可见——经任一基继承都算。DEF-MB-PROTECTED-BASE1-01（2026-12-20 段 38 审计）：
               此前只沿位 0 链（ci->base）找，非位 0 基的 protected 成员（数据与方法）从派生类访问被误拒。
               sema_is_derived_from 是全基遍历，按类键或类名比对——与旧循环的比对口径相同。 */
            ok = sema_is_derived_from(S, cur, owner);
        }
    }
    if (ok) return;
    const char *cn = acc == ACC_PRIVATE ? "私有" : "受保护";
    char buf[256];
    snprintf(buf, sizeof(buf), "访问控制：%s::%s 是%s成员，当前语境不可访问",
             owner, name, cn);
    sema_error("E0", buf);
}

/* 成员/静态成员访问级（owner 类内声明处；缺省 public） */
int sema_member_acc(Sema *S, const char *owner, const char *name) {
    ClassInfo *ci = owner ? sema_find_class(S, owner) : NULL;
    if (!ci) return ACC_PUBLIC;
    for (int i = 0; i < ci->nmems; i++)
        if (!strcmp(ci->mems[i].name, name)) return ci->mems[i].acc;
    return ACC_PUBLIC;
}

int sema_static_acc(Sema *S, const char *owner, const char *name) {
    ClassInfo *ci = owner ? sema_find_class(S, owner) : NULL;
    if (!ci) return ACC_PUBLIC;
    for (int i = 0; i < ci->nstatics; i++)
        if (!strcmp(ci->statics[i].name, name)) return ci->statics[i].acc;
    return ACC_PUBLIC;
}

int sema_is_derived_from(Sema *S, const char *k, const char *base_cls) {
    if (!k || !base_cls) return 0;
    char **stack = NULL; int nsp = 0, spcap = 0;
    char **seen = NULL; int ns = 0, seencap = 0;
    int found = 0;
    /* DEF-SEMA-DERIVEDSTACK-01（2026-12-20 #94 修后复探）：栈原是 stack[64]，入栈带 sp < 60 守卫——基按下标入栈，
       第 60 位及以后入不了栈，判「不是派生类」（protected 可见性 / static_cast / dynamic_cast 的类相关性误拒）。
       定长表纪律：栈与已访问表改 sema_ptrs_push 动态扩容，只存借用的类键；访问序与比对口径不变。 */
    sema_ptrs_push((void ***)&stack, &nsp, &spcap, (void *)k);
    while (nsp) {
        const char *cur = stack[--nsp];
        int dup = 0;
        for (int i = 0; i < ns; i++)
            if (!strcmp(seen[i], cur)) { dup = 1; break; }
        if (dup) continue;
        sema_ptrs_push((void ***)&seen, &ns, &seencap, (void *)cur);
        ClassInfo *ci = sema_find_class(S, cur);
        if (!ci) continue;
        if (!strcmp(cur, base_cls) || !strcmp(ci->name, base_cls)) {
            found = 1;
            break;
        }
        for (int b = 0; b < ci->nbases; b++)
            sema_ptrs_push((void ***)&stack, &nsp, &spcap, ci->bases[b]);
    }
    free(stack);
    free(seen);
    return found;
}

int sema_base_index(Sema *S, const char *k, const char *base_cls) {
    ClassInfo *ci = sema_find_class(S, k);
    if (!ci) return -1;
    for (int i = 0; i < ci->nbases; i++)
        if (!strcmp(ci->bases[i], base_cls)) return i;
    return -1;
}

/* 派生类 k → 基类 base_cls 的基路径（T2-b-0；声明序深度优先，与 lower 的
 * l_base_path 同序）：out[0..n-1] = 逐层基槽位下标（0=__base，i=__base<i>）。
 * 返回 n（k 即 base_cls 为 0）；-1 = 非祖先；-2 = 多条路径（菱形二义）；
 * -3 = 深度超 S_MAX_BASEPATH（定长表纪律：不静默截断）。
 * 此前基子对象调整只建「单个直接基下标」（sema_base_index）：间接基不调偏移。 */
int sema_base_path(Sema *S, const char *k, const char *base_cls, int *out,
                   int cap) {
    if (!k || !base_cls) return -1;
    ClassInfo *ci = sema_find_class(S, k);
    if (!strcmp(k, base_cls) || (ci && ci->name && !strcmp(ci->name, base_cls)))
        return 0;
    if (!ci) return -1;
    int nbest = -1;
    for (int i = 0; i < ci->nbases; i++) {
        int sub[S_MAX_BASEPATH];
        int n = sema_base_path(S, ci->bases[i], base_cls, sub, S_MAX_BASEPATH);
        if (n == -2 || n == -3) return n;
        if (n < 0) continue;
        if (nbest >= 0) return -2;            /* 两条路径到同一基类 */
        if (n + 1 > cap) return -3;
        out[0] = i;
        for (int j = 0; j < n; j++) out[j + 1] = sub[j];
        nbest = n + 1;
    }
    return nbest;
}

/* ---- guards ---- */
void sema_ptr_int_guard(Sema *S, CType *lt, CType *rt, Node *rhs) {
    CType *lb = ctype_is_ref(lt) ? ctype_pointee(lt) : lt;
    CType *rb = ctype_is_ref(rt) ? ctype_pointee(rt) : rt;
    if (type_kind(lb) == TY_PTR && type_kind(rb) == TY_INT) {
        if (!(rhs->k == NK_NUM && rhs->num == 0))
            sema_error("E0", "整数→指针隐式转换（reinterpret_cast=0.0.31 子集拒绝；零指针字面量 0 除外）");
    }
    if (type_kind(lb) == TY_INT && type_kind(rb) == TY_PTR)
        sema_error("E0", "指针→整数隐式转换（reinterpret_cast=0.0.31 子集拒绝）");
}

void sema_const_obj_guard(Sema *S, Node *lhs) {
    if (lhs->k == NK_ID) {
        if (lhs->sty && ctype_is_const(lhs->sty))
            sema_error("K3", "const 对象不可赋值");
    } else if (lhs->k == NK_MEMBER) {
        if (lhs->a && lhs->a->sty) {
            CType *ot = lhs->a->sty;
            if (type_kind(ot) == TY_STRUCT && ctype_is_const(ot))
                sema_error("K3", "const 对象成员不可写");
        }
        if (lhs->ty && ctype_is_const(lhs->ty))
            sema_error("K3", "const 对象成员不可写");
    }
}

/* 基路径求值 + 注记落点（T2-b-0）：from ≠ to 时求路径；二义 / 过深 = E0；
 * 含非零跳 → 节点记 up_path / up_n（up_base = 首跳，旧读者与 dump 兼容）。 */
static int note_path(Sema *S, Node *rhs, const char *from, const char *to,
                     int *path) {
    if (!rhs || !from || !to || !strcmp(from, to)) return 0;
    int n = sema_base_path(S, from, to, path, S_MAX_BASEPATH);
    if (n == -2)
        sema_error("E0", "基类不唯一（菱形继承——上转型二义，子集拒绝）");
    if (n == -3)
        sema_error("E0", "继承路径过深（基路径上限 S_MAX_BASEPATH）");
    if (n <= 0) return 0;
    int shifted = 0;
    for (int i = 0; i < n; i++)
        if (path[i]) shifted = 1;
    return shifted ? n : 0;
}

/* from 类的指针值（rhs）用作 to* 时：路径含非零跳 → 节点记 up_path / up_n
 * （up_base = 首跳，旧读者与 dump 兼容）。 */
static void note_base_path(Sema *S, Node *rhs, const char *from, const char *to) {
    int path[S_MAX_BASEPATH];
    int n = note_path(S, rhs, from, to, path);
    if (n <= 0) return;
    for (int i = 0; i < n; i++) rhs->up_path[i] = path[i];
    rhs->up_n = n;
    rhs->up_base = path[0];
}

/* 派生→基的子对象路径注记（T2-b-0；原 0.0.43 只认 &obj 直接基位）。
 * lt = 目标类指针 / 目标类引用（降级里同是指针）；rhs = 源表达式。
 * 路径全零（位 0 链）= 零调整，不注记：降级文本与此前逐字节相同。
 * T2-b-0b：源不再限于指针 / 引用——对象左值（this、对象名、*p、成员）用作基类指针 /
 * 引用时同样注记（降级 `&(x.__base…)`）。此前 `this` 的静态类型是对象类型，
 * sema_note_upcast 对它直接返回：`takeB(this)`、`return this;`（基指针返回类型）、
 * 成员初始化清单 `pb(this)` 全部漏注记（DEF-MB-THIS-ARG-01 / THIS-RET-01 /
 * MEMBERINIT-ARG-01）。指针源只对指针目标注记（指针传给引用形参不在此列）。 */
void sema_note_upcast(Sema *S, Node *rhs, CType *lt) {
    if (!rhs || !lt || !rhs->sty) return;
    int lt_ptr = type_kind(lt) == TY_PTR;
    CType *pt = (lt_ptr || ctype_is_ref(lt)) ? ctype_pointee(lt) : NULL;

    if (!pt || type_kind(pt) != TY_STRUCT) return;
    CType *rt = rhs->sty;
    const char *from = NULL;

    if (type_kind(rt) == TY_PTR) {
        if (!lt_ptr) return;
        CType *robj = ctype_pointee(rt);

        if (robj && type_kind(robj) == TY_STRUCT) from = ctype_name(robj);
    } else if (ctype_is_ref(rt)) {
        CType *robj = ctype_pointee(rt);

        if (robj && type_kind(robj) == TY_STRUCT) from = ctype_name(robj);
    } else if (type_kind(rt) == TY_STRUCT) {
        from = ctype_name(rt);
    }
    if (!from) return;
    note_base_path(S, rhs, from, ctype_name(pt));
}

/* 两侧类指针的二 / 关系运算（T2-b-0，DEF-MB-CMPPTR-01）：相关类时派生侧
 * 取基子对象再比——位 i>0 不调整会拿子对象地址与完整对象地址比，恒不等。 */
void sema_note_ptr_pair(Sema *S, Node *le, CType *lt, Node *re, CType *rt) {
    CType *lp = ctype_pointee(lt), *rp = ctype_pointee(rt);
    if (!lp || !rp || type_kind(lp) != TY_STRUCT || type_kind(rp) != TY_STRUCT)
        return;
    const char *ln = ctype_name(lp), *rn = ctype_name(rp);
    if (!ln || !rn || !strcmp(ln, rn)) return;
    int path[S_MAX_BASEPATH];
    if (sema_base_path(S, ln, rn, path, S_MAX_BASEPATH) >= 0)
        note_base_path(S, le, ln, rn);
    else
        note_base_path(S, re, rn, ln);
}

/* 类值 → 基类值的切片拷贝（按值形参 / ctor 实参）：位 i>0 基子对象要连偏移
 * 一起拷，未实现——E0 止血（DEF-MB-SLICE-01；此前静默把派生对象首地址当
 * 基子对象）。位 0 链零调整：C 结构复制的前 sizeof(B) 字节即位 0 基子对象。 */
void sema_guard_base_slice(Sema *S, CType *pty, Node *a) {
    if (!pty || !a || !a->sty) return;
    if (type_kind(pty) != TY_STRUCT) return;
    CType *at = ctype_is_ref(a->sty) ? ctype_pointee(a->sty) : a->sty;
    if (type_kind(at) != TY_STRUCT) return;
    int path[S_MAX_BASEPATH];
    if (note_path(S, a, ctype_name(at), ctype_name(pty), path) > 0)
        sema_error("E0", "类值切片到位 i>0 基子对象（多基偏移）未实现——传指针或引用");
}

/* 表达式类型双写：sty=lower/dump 主用；ty 保留旧读者 */
CType *sema_set_ty(Node *e, CType *t) {
    e->sty = t;
    e->ty = t;
    return t;
}

static int is_this_receiver(Node *x) {
    return x && (x->k == NK_THIS ||
                 (x->k == NK_ID && x->ref_kind == RK_MEMBER));
}

/* 实参链尾插（默认实参补全用；Python e.args.append 对应物） */
static void arg_append(Node *call, Node *arg) {
    arg->next = NULL;
    if (!call->items) { call->items = arg; return; }
    Node *t = call->items;
    while (t->next) t = t->next;
    t->next = arg;
}

/* 形参链第 i 项（0 基） */
static Node *param_at(Node *meth, int i) {
    Node *p = meth->items;
    while (p && i-- > 0) p = p->next;
    return p;
}

/* 默认实参补全：nargs→nparams（后缀规则已由 check_defaults 保证） */
void sema_fill_defaults(Node *call, Node *meth) {
    int nargs = ast_count(call->items), nparams = ast_count(meth->items);
    while (nargs < nparams) {
        Node *p = param_at(meth, nargs);
        if (!p || !p->c) sema_error("E0", "实参不足且缺省位无默认");
        arg_append(call, p->c);
        nargs++;
    }
}

/* 重载候选：形参 nargs 之后全有默认 */
int sema_trailing_defaults_ok(Node *decl, int nargs) {
    int n = 0;
    for (Node *p = decl->items; p; p = p->next, n++)
        if (n >= nargs && !p->c) return 0;
    return 1;
}

/* ---- check_args：bind 注记（N8 落点；0.1.6 P0 写 Node.bind）---- */
/* 类值形参：用户拷贝构造/析构类暂不支持，拒绝静默 C 结构复制。
 * exact support 需 callee pointer-arg + 局部 copy ctor + 参数 dtor。 */
void sema_guard_value_class_param(Sema *S, CType *pty, const char *pn) {
    if (!pty || type_kind(pty) != TY_STRUCT) return;
    ClassInfo *ci = sema_find_class(S, ctype_name(pty));
    if (!ci) return;
    int user_copy = 0;
    for (Node *c = ci->ctors; c; c = c->next)
        if (sema_is_copy_ctor(c, ci->key)) { user_copy = 1; break; }
    if (user_copy || ci->dtor)
        sema_error("E0", "类值形参含用户拷贝构造/析构：按值语义暂不支持");
}

void sema_check_args(Sema *S, Node *args, Node *meth, Scope *sc,
                     int is_const) {
    Node *pp = meth->items;
    for (Node *a = args; a && pp; a = a->next, pp = pp->next) {
        CType *at = sema_check_expr(S, a, sc, is_const);
        CType *pty = pp->ty;
        if (ctype_is_ref(pty)) {
            if (ctype_is_ref(at)) a->bind = BIND_REF;
            else if (a->lval) a->bind = BIND_ADDR;
            else if (ctype_is_const(ctype_pointee(pty))) a->bind = BIND_MAT;
            else sema_error("N8", "非 const 引用形参绑定临时量——C++ 法：非常量左值引用不延寿，保持拒绝");
            /* T2-b-0b（DEF-MB-REFBIND-01）：基类引用绑定派生类对象 / 派生类引用——
             * 位 i>0 基要传子对象地址，此前原样传完整对象（读成位 0 基的成员） */
            sema_note_upcast(S, a, pty);
        } else if (type_kind(pty) == TY_STRUCT) {
            sema_guard_value_class_param(S, pty, pp->s);
            sema_guard_base_slice(S, pty, a);   /* T2-b-0：位 i>0 基切片=E0 */
            /* C 签名 struct T p 按值：实参传值，不再取址（test59） */
            a->bind = (ctype_is_ref(at) || a->lval) ? BIND_VALUE : BIND_MAT;
        } else {
            if (type_kind(pty) == TY_PTR)
                sema_note_upcast(S, a, pty);    /* T2-b-0：派生→基指针实参 */
            a->bind = (ctype_is_ref(at)) ? BIND_DEREF : BIND_VALUE;
        }
    }
}

/* 0.0.23 算子重载：对象二元运算 → 成员 1 参优先 / 自由 2 参兜底 */
CType *sema_resolve_binop(Sema *S, Node *e, Scope *sc, int is_const) {
    char name[64];
    snprintf(name, sizeof(name), "operator%s", e->s);
    char *o = NULL;
    Node *meth = sema_find_method_owner(S, ctype_name(e->a->sty), name, 1, &o);
    Node *node;
    if (meth) {
        if (is_const && !(FBIT(meth->f1, F_CONST)) && is_this_receiver(e->a))
            sema_error("K2", "const 方法经 this 调非 const 方法");
        node = ast_new(NK_METHODCALL, e->line);
        node->a = e->a;
        node->s = strdup(name);
        e->b->next = NULL;
        node->items = e->b;
        node->nitems = 1;
        sema_check_args(S, node->items, meth, sc, is_const);
        node->sig = meth;
        node->sig_owner = strdup(o);
        sema_set_ty(node, meth->ty);
        node->lval = 0;
    } else {
        Node *f = sema_find_free_func(S, name, 2, S->cur_ns);
        if (!f)
            sema_error("E0", "无 operator 重载（成员 1 参/自由 2 参均未定义）");
        node = ast_new(NK_FREECALL, e->line);
        node->s = strdup(name);
        e->a->next = e->b;
        e->b->next = NULL;
        node->items = e->a;
        node->nitems = 2;
        sema_check_args(S, node->items, f, sc, is_const);
        node->sig = f;
        sema_set_ty(node, f->ty);
        node->lval = 0;
    }
    e->call = node;
    return sema_set_ty(e, node->sty);
}

