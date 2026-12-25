/* cpp_ir_stmt.c —— X1 生产者：函数帧与语句（M4 领地，RFC-M4-02）。
 *
 * 上下文搭法镜像 emit_methods / l_emit_ctors / l_emit_dtor / emit_free_funcs / build_main
 * （cpp_lower_tu.c、cpp_lower_ctor.c），语句形态镜像 l_stmt / l_stmt1 / l_body_scope /
 * l_ret_stmt / hoist_pre（cpp_lower_stmt.c）与 l_switch_stmt（cpp_lower_switch.c）——也就是
 * C 前端解析降级 C 之后得到的 HIR：
 *   声明无初值   → 空 SEQ（声明在 C 路径里是空语句）
 *   声明带初值   → STORE(a=LOCAL, b=初值, c=同一个 LOCAL)；初值含调用时拆两步（空 SEQ + 赋值）；
 *                  指针 + new → 单条带标记的 STORE，其后是构造调用语句
 *   构造语句     → EVAL(CALL(ctor, FRAME(槽), 实参…))，存储已由前导提升；类有析构则登记到本作用域
 *   表达式语句   → 赋值：STORE 即语句；++/--：EVAL(sub=1 前置 / 2 后置, slot=±1)；其余：EVAL(值)
 *   delete       → EVAL(CALL(X_dtor, p))、EVAL(CALL(T_delete | __tri_delete, p))，各取一次 p 的值
 *   return       → RETURN(值 | 空)；引用返回取地址形态；有活跃析构时
 *                  int __ret_tmp_N = 值; 析构…; return __ret_tmp_N;
 *   if           → IF(条件, 则链, 否链)
 *   while        → LOOP WHILE(条件, 体)
 *   for          → [初始化语句] LOOP WHILE(条件 | 常量 1, 体, 步骤语句 | 空 SEQ)
 *   switch       → SWITCH(控制值, SEQ(CASE(常量, 臂链) …, DEFAULT(臂链)…))
 *   break/continue → 到边界作用域（含）的逆序析构后 BREAK / CONT
 *   作用域退出   → 本作用域对象逆构造序析构；函数体作用域的析构只在函数不以 return 收尾时发
 * 语句链左深：SEQ(prev, cur)，首条语句就是链根；空链 = SEQ(NULL, NULL)。
 * 作用域：块 / 单语句体 / for 的初始化作用域 / switch 臂 各下一层（存储名链、析构链、名字作用域、
 * 槽可见帧），与 l_stmt1 的 LowerCtx 副本同构；循环体与 switch 臂登记 break/continue 边界。
 * 帧槽顺序 = 形参 → 提升的 RAII 存储（按存储名排序）→ 普通局部（声明出现序），与降级 C
 * 的声明序一致。 */
#include "cpp_ir.h"
#include <stdlib.h>
#include <string.h>

static int ir_stmt(IrFn *f, int root, Node *s, int is_const);
static int ir_stmt1(IrFn *f, int root, Node *s, int is_const);
static int ir_body_scope(IrFn *f, Node *s, int is_const, int brk, int cont);
static void ir_emit_dtors(IrFn *f, int *root, int mode, LDtor *boundary);

/* 表达式的值节点（值语境；引用变量读 (*r)、成员/全局读 LOAD） */
static int ir_val(IrFn *f, Node *e) {
    IrVal v = ir_expr(f, e, 0);
    return ir_value(f, &v);
}

/* ctor / new 的值位实参（镜像 l_value_args，X1-T2-b-1）：引用形参收左值对象 → 取地址
 * （ir_addr_arg）；引用形参收引用本体 → 指针值；其余取值。pp = 对应形参（可空）。 */
int ir_value_arg(IrFn *f, Node *a, Node *pp) {
    IrVal v;
    int pref = pp && pp->ty && ctype_is_ref(pp->ty);
    int aref = a->sty && ctype_is_ref(a->sty);

    if (pref && !aref) {
        v = ir_expr(f, a, 0);
        return ir_addr_arg(f, a, &v);
    }
    if (pref && aref) {
        v = ir_expr(f, a, 1);
        return ir_value(f, &v);
    }
    return ir_val(f, a);
}

static int ir_empty_seq(IrFn *f) {
    return ir_node(f, "SEQ", "-", "-", -1, 0, -1, -1, -1);
}

static void ir_reserve(IrFn *f) {
    if (f->n < f->cap) {
        return;
    }
    f->cap = f->cap ? f->cap * 2 : 64;
    f->nd = realloc(f->nd, sizeof(IrNode) * (size_t)f->cap);
    if (!f->nd) {
        ir_bug("HIR 节点表内存");
    }
}

int ir_node(IrFn *f, const char *op, const char *sub, const char *ty, int slot,
    long long val, int a, int b, int c) {
    IrNode *n;
    int id;

    ir_reserve(f);
    id = f->n++;
    n = &f->nd[id];
    memset(n, 0, sizeof *n);
    n->op = op;
    n->sub = sub ? sub : "-";
    n->ty = ty ? ty : "-";
    n->name = "-";
    n->slot = slot;
    n->val = val;
    n->a = a;
    n->b = b;
    n->c = c;
    n->nargs = -1;
    return id;
}

int ir_const(IrFn *f, long long v) {
    return ir_node(f, "CONST", "-", "int", -1, v, -1, -1, -1);
}

int ir_is_const(IrFn *f, int id) {
    return id >= 0 && id < f->n && !strcmp(f->nd[id].op, "CONST");
}

int ir_sym(IrFn *f, const char *name, const char *ty) {
    int id = ir_node(f, "SYM", "-", ty, -1, 0, -1, -1, -1);
    f->nd[id].name = name;
    return id;
}

/* 直接调用节点。聚合体 ABI 批 C 改形：不再有 sret_buf 变体（b 字段恒 -1）——
   sret 缓冲是消费端帧内产物（hirl_sret_walk 统一暂存），生产者不指定。 */
int ir_call_node(IrFn *f, const char *retty, int callee, const int *args, int nargs) {
    int id = ir_node(f, "CALL", "-", retty, -1, 0, callee, -1, -1);
    IrNode *n = &f->nd[id];
    n->nargs = nargs;
    for (int i = 0; i < nargs; i++) {
        n->args[i] = args[i];
    }
    return id;
}

/* X1-T2-a：间接调用节点（sub=1）——callee 是值节点（虚槽 LOAD 的 fn 地址）。 */
int ir_call_node_ind(IrFn *f, const char *retty, int callee, const int *args, int nargs) {
    int id = ir_node(f, "CALL", "1", retty, -1, 0, callee, -1, -1);
    IrNode *n = &f->nd[id];
    n->nargs = nargs;
    for (int i = 0; i < nargs; i++) {
        n->args[i] = args[i];
    }
    return id;
}

int ir_chain(IrFn *f, int prev, int cur) {
    if (cur < 0) {
        return prev;
    }
    if (prev < 0) {
        return cur;
    }
    return ir_node(f, "SEQ", "-", "-", -1, 0, prev, cur, -1);
}

CType *ir_decl_ty(CType *ty) {
    return (ty && ctype_is_ref(ty)) ? ctype_ptr(ctype_pointee(ty)) : ty;
}

/* ---- 作用域帧与槽 ---- */

static int ir_frame_live(IrFn *f, int fr) {
    for (int x = f->fr_cur; x >= 0; x = f->fr_parent[x]) {
        if (x == fr) {
            return 1;
        }
    }
    return 0;
}

void ir_fn_open(IrFn *f, Scope *root, const char *name, CType *ret) {
    int k = ret ? type_kind(ret) : TY_VOID;

    memset(f, 0, sizeof *f);
    f->name = name;
    f->ret = ret;
    f->ret_void = k == TY_VOID;
    /* 聚合体 ABI 批 C：按值返回的类类型放行（sret——调用方缓冲 + 被调写回 *buf） */
    f->lc.sc = sema_scope_new(root);
    f->lc.eh_flag = GS->eh_flag;
    f->lc.store = l_store_child(NULL);
    f->lc.dtors = l_dtor_child(NULL);
    f->fr_parent[0] = -1;
    f->nfr = 1;
    f->fr_cur = 0;
}

void ir_fn_param(IrFn *f, const char *name, CType *ty) {
    CType *dty = ir_decl_ty(ty);
    int k = dty ? type_kind(dty) : TY_INT;

    if (f->nparams >= IR_MAXPARAMS || !name) {
        ir_fail("形参数超限或无名形参");
        return;
    }
    /* 聚合体 ABI 批 C：按值传递的类类型形参放行（sret 同批——HIR 发射 + 聚合实参
       地址化 + 被调 copy_words 进本地副本） */
    sema_sc_declare(f->lc.sc, name, ty);
    f->pnames[f->nparams++] = name;
    ir_new_slot(f, name, dty);
}

int ir_new_slot(IrFn *f, const char *name, CType *ty) {
    if (f->nslots >= IR_MAXSLOTS) {
        ir_fail("帧槽数超限");
        return -1;
    }
    f->slots[f->nslots].ty = ty;
    f->slots[f->nslots].name = name;
    f->slots[f->nslots].frame = f->fr_cur;
    return f->nslots++;
}

int ir_find_slot(IrFn *f, const char *name) {
    for (int i = f->nslots - 1; i >= 0; i--) {
        if (!strcmp(f->slots[i].name, name) && ir_frame_live(f, f->slots[i].frame)) {
            return i;
        }
    }
    return -1;
}

/* 作用域各下一层：存储名链、析构链、名字作用域、槽可见帧；brk / cont 时本层登记为跳转边界。 */
typedef struct {
    LStore *store;
    LDtor *dtors, *brk, *cont;
    Scope *sc;
    int frame;
} IrScopeSave;

static int ir_scope_push(IrFn *f, IrScopeSave *sv, int brk, int cont) {
    sv->store = f->lc.store;
    sv->dtors = f->lc.dtors;
    sv->brk = f->lc.break_at;
    sv->cont = f->lc.cont_at;
    sv->sc = f->lc.sc;
    sv->frame = f->fr_cur;
    if (f->nfr >= IR_MAXFRAMES) {
        ir_fail("作用域嵌套超限");
        return 0;
    }
    f->fr_parent[f->nfr] = f->fr_cur;
    f->fr_cur = f->nfr++;
    f->lc.store = l_store_child(sv->store);
    f->lc.dtors = l_dtor_child(sv->dtors);
    f->lc.sc = sema_scope_new(sv->sc);
    if (brk) {
        f->lc.break_at = f->lc.dtors;
    }
    if (cont) {
        f->lc.cont_at = f->lc.dtors;
    }
    return 1;
}

static void ir_scope_pop(IrFn *f, IrScopeSave *sv) {
    f->lc.store = sv->store;
    f->lc.dtors = sv->dtors;
    f->lc.break_at = sv->brk;
    f->lc.cont_at = sv->cont;
    f->lc.sc = sv->sc;
    f->fr_cur = sv->frame;
}

static void ir_fn_close(IrFn *f) {
    ir_emit_line("FUNC %s %s %d 0 0", f->name, ir_type_tok(f->ret), f->nparams);
    for (int i = 0; i < f->nparams; i++) {
        ir_emit_line("PARAM %d %s", i, f->pnames[i]);
    }
    for (int i = 0; i < f->nslots; i++) {
        ir_emit_line("SLOT %d %s %s %d %s", i, i < f->nparams ? "param" : "local",
            ir_type_tok(f->slots[i].ty), ir_type_align(f->slots[i].ty),
            f->slots[i].name);
    }
    for (int i = 0; i < f->n; i++) {
        IrNode *n = &f->nd[i];
        if (n->nargs < 0) {
            ir_emit_line("NODE %d %s %s %s %d %lld %d %d %d %s", i, n->op, n->sub, n->ty,
                n->slot, n->val, n->a, n->b, n->c, n->name);
            continue;
        }
        char *sx = lo_strdup("");
        for (int k = 0; k < n->nargs; k++) {
            sx = lo_printf("%s %d", sx, n->args[k]);
        }
        ir_emit_line("NODE %d %s %s %s %d %lld %d %d %d %s %d%s", i, n->op, n->sub, n->ty,
            n->slot, n->val, n->a, n->b, n->c, n->name, n->nargs, sx);
    }
    ir_emit_line("ROOT %d", f->root);
    ir_emit_line("ENDFUNC");
    IR_FNS++;
    IR_NODES += f->n;
    free(f->nd);
    f->nd = NULL;
    f->n = f->cap = 0;
}

/* ---- 析构 ---- */

/* X_dtor(&存储)：存储必须在某个可见帧里有槽（前导提升的 RAII 存储或本作用域的声明）。 */
static int ir_dtor_call(IrFn *f, const char *store, const char *ckey) {
    int slot = ir_find_slot(f, store), callee, frame;

    if (slot < 0) {
        ir_fail("析构的对象没有帧槽");
        return -1;
    }
    callee = ir_sym(f, lo_printf("%s_dtor", l_flat(ckey)), "ptr(void)");
    frame = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(f->slots[slot].ty)),
        slot, 0, -1, -1, -1);
    return ir_node(f, "EVAL", "-", "-", -1, 0,
        ir_call_node(f, "void", callee, &frame, 1), -1, -1);
}

static void ir_emit_dtors(IrFn *f, int *root, int mode, LDtor *boundary) {
    const LDtorEnt *ent;
    int n = l_dtor_list(&f->lc, mode, boundary, &ent);

    for (int i = 0; i < n && !IR_FAILED; i++) {
        if (ent[i].flag) {
            ir_fail("带构造标志的析构（异常路径）");
            return;
        }
        *root = ir_chain(f, *root, ir_dtor_call(f, ent[i].store, ent[i].ckey));
    }
}

/* ---- new ---- */

/* 分配调用 __tri_new(sizeof(struct X))：sizeof 是折叠常量（CONST sub=-1），调用结果是 void *。 */
int ir_alloc_call(IrFn *f, const char *ckey) {
    ClassInfo *ci = ckey ? sema_find_class(GS, ckey) : NULL;
    int callee, sz;

    if (!ci) {
        ir_bug("new 的类未登记");
    }
    callee = ir_sym(f, ci->has_op_new ? lo_printf("%s_new", l_flat(ci->key)) : "__tri_new",
        "ptr(void)"); /* l_alloc_expr：类专属 operator new 接管，否则 __tri_new */
    sz = ir_node(f, "CONST", "-1", "int", -1, ir_type_size(ctype_class(ci->key, 0)), -1, -1, -1);
    return ir_call_node(f, "ptr(void)", callee, &sz, 1);
}

/* new 之后的构造调用 X_ctor(p, 实参…)：被调符号节点在前，self 是 p 的值（槽 slot 的 LOCAL） */
static int ir_ctor_after_new(IrFn *f, Node *nw, int slot) {
    int args[IR_MAXARGS];
    int nargs = 0, callee;

    callee = ir_sym(f, l_ctor_fname(nw->s, nw->sig), "ptr(void)");
    args[nargs++] = ir_node(f, "LOCAL", "-", ir_type_tok(f->slots[slot].ty), slot, 0, -1, -1, -1);
    for (Node *a = nw->items, *pp = nw->sig ? nw->sig->items : NULL; a;
        a = a->next, pp = pp ? pp->next : NULL) {
        if (nargs >= IR_MAXARGS) {
            ir_fail("构造实参数超限");
            return -1;
        }
        args[nargs++] = ir_value_arg(f, a, pp);
    }
    return ir_node(f, "EVAL", "-", "-", -1, 0,
        ir_call_node(f, "void", callee, args, nargs), -1, -1);
}

/* ---- 物化临时量（hoist_pre，非 EH）---- */

/* hoist_pre 的一种物化，展开成 1–2 条 C 语句，逐条接到 root；临时量登记在当前名字作用域。
 * 返回接好之后的新链根。 */
static int ir_hoist_one(IrFn *f, int root, Node *h) {
    const char *tn = h->s;
    Node *e = h->a;
    ClassInfo *ci;
    CType *ty;
    int slot, lhs, cal, dst;

    if (!e || !tn) {
        ir_bug("物化清单缺名或缺表达式");
    }
    if (e->sty && type_kind(e->sty) == TY_STRUCT) {
        /* struct X tn; X_ctor(&tn, 实参…); —— 带参构造的类类型临时量 */
        int callee, frame;
        int args[IR_MAXARGS];
        int nargs = 0;

        if (!(e->k == NK_FREECALL && e->sig && e->sig->k == NK_CTOR)) {
            /* 调用结果对象（hoist_pre 通道 2，C 文本赋值形 `struct X tn; tn = call;`）：
               H_S_COPY(H_FRAME(tn), CALL)——聚合体 ABI 批 C 改形，sret 暂存由消费端
               hirl_sret_walk 统一配槽（与 NK_COPYINIT 的 init-from-sret-call 同形）。
               重载算子的 `a + b` 物化节点是 NK_BIN（带 ->call 注记）——降到其算子调用。 */
            Node *ce = (e->k == NK_FREECALL || e->k == NK_METHODCALL)
                ? e
                : ((e->k == NK_BIN && e->call) ? e->call : NULL);
            if (!ce) {
                ir_fail("按值物化的类类型临时量"); /* struct X tn; tn = expr; 是聚合体拷贝 */
                return root;
            }
            ty = e->sty;
            if (!ir_gate_call(f, ce)) {
                ir_gate_fail();
                return root;
            }
            sema_sc_declare(f->lc.sc, tn, ty);
            slot = ir_new_slot(f, tn, ty);
            if (slot < 0) {
                return root;
            }
            root = ir_chain(f, root, ir_empty_seq(f));
            cal = ir_expr(f, ce, 0).id;
            if (IR_FAILED) {
                return root;
            }
            dst = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(ty)),
                slot, 0, -1, -1, -1);
            return ir_chain(f, root, ir_node(f, "COPY", "-", "-", -1, 0, dst, cal, -1));
        }
        ci = sema_find_class(GS, e->s);
        if (!ci) {
            ir_bug("物化的类未登记");
        }
        if (!ir_gate_ctor_args(f, e->items, e->sig)) {
            ir_gate_fail();
            return root;
        }
        ty = ctype_class(ci->key, 0);
        sema_sc_declare(f->lc.sc, tn, ty);
        slot = ir_new_slot(f, tn, ty);
        if (slot < 0) {
            return root;
        }
        root = ir_chain(f, root, ir_empty_seq(f));
        callee = ir_sym(f, l_ctor_fname(e->s, e->sig), "ptr(void)");
        frame = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(ty)), slot, 0, -1, -1, -1);
        args[nargs++] = frame;
        for (Node *a = e->items, *pp = e->sig ? e->sig->items : NULL; a;
            a = a->next, pp = pp ? pp->next : NULL) {
            if (nargs >= IR_MAXARGS) {
                ir_fail("构造实参数超限");
                return root;
            }
            args[nargs++] = ir_value_arg(f, a, pp);
        }
        return ir_chain(f, root, ir_node(f, "EVAL", "-", "-", -1, 0, ir_call_node(f, "void", callee, args, nargs), -1, -1));
    }
    if (e->k == NK_NEW) {
        /* struct X *tn = __tri_new(sizeof(struct X)); [X_ctor(tn, 实参…);] */
        ci = sema_find_class(GS, e->s);
        if (!ci) {
            ir_bug("new 的类未登记");
        }
        ty = ctype_ptr(ctype_class(ci->key, 0));
        if (!ir_gate_newdecl(f, e)) {
            ir_gate_fail();
            return root;
        }
        sema_sc_declare(f->lc.sc, tn, ty);
        slot = ir_new_slot(f, tn, ty);
        if (slot < 0) {
            return root;
        }
        lhs = ir_node(f, "LOCAL", "-", ir_type_tok(ty), slot, 0, -1, -1, -1);
        root = ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, ir_alloc_call(f, e->s), lhs));
        if (e->sig) {
            root = ir_chain(f, root, ir_ctor_after_new(f, e, slot));
        }
        return root;
    }
    if (e->sty && type_kind(e->sty) == TY_PTR) {
        ir_fail("指针类型的临时量（引用变量物化）");
        return root;
    }
    /* 标量：int tn; tn = expr;（含调用）/ const int tn = expr; */
    if (!(l_has_call(e) ? ir_gate_assign_local(f, tn, ctype_int(0), e)
                        : ir_gate_decl(f, ctype_int(0), e))) {
        ir_gate_fail();
        return root;
    }
    ty = ctype_int(0);
    sema_sc_declare(f->lc.sc, tn, ty);
    slot = ir_new_slot(f, tn, ty);
    if (slot < 0) {
        return root;
    }
    if (l_has_call(e)) {
        root = ir_chain(f, root, ir_empty_seq(f));
    }
    lhs = ir_node(f, "LOCAL", "-", ir_type_tok(ty), slot, 0, -1, -1, -1);
    return ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, ir_val(f, e), l_has_call(e) ? -1 : lhs));
}

/* l_stmt 的物化前导（非 EH）：hoist_pre 的各份物化在语句之前，逐条接链。 */
static int ir_hoists(IrFn *f, int root, Node *s) {
    for (Node *h = s->hoists; h && !IR_FAILED; h = h->next) {
        root = ir_hoist_one(f, root, h);
    }
    return root;
}

/* ---- 前导与语句 ---- */

/* 前导：RAII 存储提升（l_ctor_prelude 负责命名与排序；声明串丢弃，声明在 C 路径里是空语句）。 */
static int ir_prelude(IrFn *f, Node *body) {
    const char **vars, **cls;
    int n, root = -1;

    l_ctor_prelude(body);
    n = l_ctor_prelude_table(&vars, &cls);
    for (int i = 0; i < n && !IR_FAILED; i++) {
        ClassInfo *ci = sema_find_class(GS, cls[i]);
        if (!ci) {
            ir_bug("提升对象的类未登记");
        }
        ir_new_slot(f, vars[i], ctype_class(ci->key, 0));
        root = ir_chain(f, root, ir_empty_seq(f));
    }
    return root;
}

int ir_stmts(IrFn *f, int root, Node *body, int is_const) {
    for (Node *s = body; s && !IR_FAILED; s = s->next) { /* 逐条并入：链节点的建立序 = 语句序 */
        root = ir_stmt(f, root, s, is_const);
    }
    return root;
}

/* l_stmt1 NK_BLOCK：子作用域里逐条语句，退出时逆序析构本层对象；没有任何语句 = 空链。 */
static int ir_block(IrFn *f, Node *s, int is_const) {
    IrScopeSave sv;
    int root;

    if (!ir_scope_push(f, &sv, 0, 0)) {
        return -1;
    }
    root = ir_stmts(f, -1, s->items, is_const);
    ir_emit_dtors(f, &root, L_DTOR_SCOPE, NULL);
    ir_scope_pop(f, &sv);
    if (IR_FAILED) {
        return -1;
    }
    return root < 0 ? ir_empty_seq(f) : root;
}

/* l_body_scope：块体且不是循环/switch 体 → 就是块语句；否则下一层作用域（brk/cont 登记边界），
 * 语句之后拼本层析构——降级文本对这种体一律包 C 花括号，所以析构与语句同链。 */
static int ir_body_scope(IrFn *f, Node *s, int is_const, int brk, int cont) {
    IrScopeSave sv;
    int root;

    if (s->k == NK_BLOCK && !brk && !cont) {
        return ir_stmt(f, -1, s, is_const);
    }
    if (!ir_scope_push(f, &sv, brk, cont)) {
        return -1;
    }
    root = ir_stmt(f, -1, s, is_const);
    ir_emit_dtors(f, &root, L_DTOR_SCOPE, NULL);
    ir_scope_pop(f, &sv);
    if (IR_FAILED) {
        return -1;
    }
    return root < 0 ? ir_empty_seq(f) : root;
}

/* W3.3 聚合体整块拷贝：镜像 C 前端 hir_expr_chain_lower 的 type_is_rec_t 分支。
 * 目标为局部/成员时取地址节点；解引用目标包 H_BIN sub=-2（rwcopy）——与 C 前端同形。 */
static int ir_agg_copy_dst(IrFn *f, Node *lhs) {
    if (lhs->k == NK_UN && lhs->s && !strcmp(lhs->s, "*")) {
        IrVal lv = ir_expr(f, lhs, 0);
        if (IR_FAILED) {
            return -1;
        }
        return ir_node(f, "BIN", "-2", lo_printf("ptr(%s)", ir_type_tok(lhs->sty)),
            -1, 0, lv.id, -1, -1);
    }
    {
        IrVal lv = ir_expr(f, lhs, 0);
        if (IR_FAILED) {
            return -1;
        }
        return ir_addr(f, &lv);
    }
}

static int ir_agg_copy_src(IrFn *f, Node *rhs) {
    IrVal rv = ir_expr(f, rhs, 0);
    if (IR_FAILED) {
        return -1;
    }
    return ir_addr(f, &rv);
}

/* 表达式按语句位置降低（C 前端 hir_expr_chain_lower 对单个表达式的分支）。 */
int ir_expr_stmt(IrFn *f, Node *e) {
    IrVal v;
    int lvid, post;
    LowerCtx *c = &f->lc;

    if (IR_FAILED || !e) {
        return -1;
    }
    if (!ir_gate_expr_stmt(f, e)) { /* 先过准入门禁，再建节点 */
        ir_gate_fail();
        return -1;
    }
    if (e->k == NK_ASSIGN && !e->call && e->a && e->a->sty &&
        (type_kind(e->a->sty) == TY_STRUCT || type_kind(e->a->sty) == TY_UNION)) {
        int dst = ir_agg_copy_dst(f, e->a);
        int src = ir_agg_copy_src(f, e->b);
        if (IR_FAILED || dst < 0 || src < 0) {
            return -1;
        }
        return ir_node(f, "COPY", "-", "-", -1, 0, dst, src, -1);
    }
    if (e->k == NK_ASSIGN && !e->call) {
        c->stmt_pos = 1; /* 赋值语句：STORE 即语句（复合赋值落 STORE 形态） */
        v = ir_expr(f, e, 0);
        c->stmt_pos = 0;
        return v.id;
    }
    if (e->k == NK_INCDEC) {
        v = ir_expr(f, e->a, 0); /* 左值出现处：标量局部 = LOCAL，成员/全局 = 地址节点 */
        if (IR_FAILED) {
            return -1;
        }
        if (v.lv == IRV_LOCAL) {
            lvid = ir_use(f, &v);
        } else if (v.lv == IRV_ADDR) {
            lvid = v.id;
        } else {
            ir_fail("++/-- 的左值不是可寻址存储");
            return -1;
        }
        post = e->f1 ? 2 : 1;
        return ir_node(f, "EVAL", post == 2 ? "2" : "1", "-", e->s && !strcmp(e->s, "--") ? -1 : 1,
            0, lvid, -1, -1);
    }
    v = ir_expr(f, e, 0);
    return ir_node(f, "EVAL", "-", "-", -1, 0, ir_value(f, &v), -1, -1);
}

/* l_stmt1：一条语句可能展开成多条 C 语句（两步声明、new + 构造、delete 的两条调用、带析构的
 * return……），逐条接到 root；返回接好之后的新链根。 */
static int ir_stmt1(IrFn *f, int root, Node *s, int is_const) {
    LowerCtx *c = &f->lc;

    if (IR_FAILED) {
        return root;
    }
    switch (s->k) {
    case NK_VARDECL: {
        CType *dty;
        int slot, lhs, val;
        int nslot = -1; /* X1-T2-b-1：new 结果上转的完整类型临时量 __new_<var> 的槽 */
        IrVal rhs;
        /* X1-T2-b-1（镜像 l_stmt1 NK_VARDECL）：new 的结果直接上转到含非零跳的基——完整类型先落
         * 临时 `struct D *__new_<var> = __tri_new(…); D_ctor(__new_<var>, …);`，
         * 再 `struct B *<var> = &(__new_<var>->__base…)`。临时量在降级 C 里先声明，
         * 帧槽也必须先于 <var> 建（C 前端按声明序配槽）。 */
        int up = s->a && s->a->k == NK_NEW && s->a->up_n > 0 && s->ty && type_kind(s->ty) == TY_PTR;

        if (up) {
            CType *nty = ctype_ptr(ctype_class(s->a->s, 0));

            sema_sc_declare(c->sc, lo_printf("__new_%s", s->s), nty);
            nslot = ir_new_slot(f, lo_printf("__new_%s", s->s), nty);
            if (nslot < 0) {
                return root;
            }
        }
        l_decl_local(c, s->s, s->ty); /* 与 l_stmt1 同：先登记再发射（作用域 + 存储表） */
        dty = ir_decl_ty(s->ty);
        slot = ir_new_slot(f, s->s, dty);
        if (slot < 0) {
            return root;
        }
        if (!s->a) {
            return ir_chain(f, root, ir_empty_seq(f));
        }
        /* 准入门禁：按这条声明在降级 C 里的形态逐种判 */
        {
            int gok;

            if (s->ty && ctype_is_ref(s->ty)) {
                gok = ir_gate_refdecl(f, dty, s->a);
            } else if (s->ty && type_kind(s->ty) == TY_PTR && s->a->k == NK_NEW) {
                gok = ir_gate_newdecl(f, s->a);
            } else if (l_has_call(s->a)) {
                gok = ir_gate_assign_local(f, s->s, dty, s->a);
            } else {
                gok = ir_gate_decl(f, dty, s->a);
            }
            if (!gok) {
                ir_gate_fail();
                return root;
            }
        }
        if (s->ty && ctype_is_ref(s->ty)) {
            lhs = ir_node(f, "LOCAL", "-", ir_type_tok(dty), slot, 0, -1, -1, -1);
            if (s->a->sty && ctype_is_ref(s->a->sty)) {
                rhs = ir_expr(f, s->a, 1);
            } else {
                IrVal av = ir_expr(f, s->a, 0);
                rhs.id = ir_addr_arg(f, s->a, &av);
            }
            return ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, rhs.id, lhs));
        }
        if (s->ty && type_kind(s->ty) == TY_PTR && s->a->k == NK_NEW) {
            /* struct X *p = __tri_new(sizeof(struct X)); X_ctor(p, 实参…); */
            lhs = ir_node(f, "LOCAL", "-", ir_type_tok(dty), slot, 0, -1, -1, -1);
            if (up) {
                /* X1-T2-b-1：struct D *__new_p = __tri_new(…); D_ctor(__new_p, …);
                 * struct B *p = &(__new_p->__base…); */
                int nlocal = ir_node(f, "LOCAL", "-",
                    ir_type_tok(f->slots[nslot].ty), nslot, 0, -1, -1, -1);

                root = ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, nlocal, ir_alloc_call(f, s->a->s), nlocal));
                if (s->a->sig) {
                    root = ir_chain(f, root, ir_ctor_after_new(f, s->a, nslot));
                }
                val = ir_subobj(f, nlocal, s->a->s, ir_upcast_to(s->a->s, s->a->up_path, s->a->up_n));
                if (IR_FAILED || val < 0) {
                    return root;
                }
                return ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, val, lhs));
            }
            root = ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, ir_alloc_call(f, s->a->s), lhs));
            if (s->a->sig) {
                root = ir_chain(f, root, ir_ctor_after_new(f, s->a, slot));
            }
            return root;
        }
        if (l_has_call(s->a)) { /* 两步：T x; x = expr;（两条语句） */
            root = ir_chain(f, root, ir_empty_seq(f));
            lhs = ir_node(f, "LOCAL", "-", ir_type_tok(dty), slot, 0, -1, -1, -1);
            val = ir_val(f, s->a);
            return ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, val, -1));
        }
        lhs = ir_node(f, "LOCAL", "-", ir_type_tok(dty), slot, 0, -1, -1, -1);
        val = ir_val(f, s->a);
        return ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, val, lhs));
    }
    case NK_CTORSTMT: {
        ClassInfo *ci = sema_find_class(GS, s->s);
        const char *store = s->mname ? s->mname : s->s2;
        int args[IR_MAXARGS];
        int nargs = 0, slot, callee;

        l_store_declare(c, s->s2, store);
        if (ci && ci->dtor) {
            l_dtor_add(c, store, ci->key); /* 登记在本作用域：退出时逆序析构 */
        }
        if (!ir_gate_ctor_args(f, s->items, s->sig)) {
            ir_gate_fail();
            return root;
        }
        slot = ir_find_slot(f, store);
        if (slot < 0) {
            ir_fail("未提升的构造语句");
            return root;
        }
        callee = ir_sym(f, l_ctor_fname(s->s, s->sig), "ptr(void)");
        args[nargs++] = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(f->slots[slot].ty)),
            slot, 0, -1, -1, -1);
        for (Node *a = s->items, *pp = s->sig ? s->sig->items : NULL; a;
            a = a->next, pp = pp ? pp->next : NULL) {
            if (nargs >= IR_MAXARGS) {
                ir_fail("构造实参数超限");
                return root;
            }
            args[nargs++] = ir_value_arg(f, a, pp);
        }
        return ir_chain(f, root, ir_node(f, "EVAL", "-", "-", -1, 0, ir_call_node(f, "void", callee, args, nargs), -1, -1));
    }
    case NK_EXPRSTMT:
        return ir_chain(f, root, ir_expr_stmt(f, s->a));
    case NK_RETURN: {
        const LDtorEnt *ent;
        CType *rty;
        int x = -1, nd, slot = -1, lhs = -1, gok;
        IrVal v;

        /* return &(表达式)：准入门禁在建 __ret_tmp 的槽之前 */
        if (c->method && c->method->ty && ctype_is_ref(c->method->ty)) {
            gok = !s->a || (s->a->sty && ctype_is_ref(s->a->sty) ? ir_gate_ref_value(f, s->a) : ir_gate_addr(f, s->a));
        } else {
            gok = ir_gate_return(f, s->a, 0);
        }
        if (!gok) {
            ir_gate_fail();
            return root;
        }
        nd = l_dtor_list(c, L_DTOR_LIVE, NULL, &ent);
        if (nd > 0) {
            /* l_ret_stmt：返回值先存进 __ret_tmp_N，析构活跃对象后再返回它。
             * 声明的 LOCAL 先于右值节点（同声明初始化）；序号在表达式求值期间不会被别处取走 */
            rty = c->method ? c->method->ty : ctype_int(0);
            slot = ir_new_slot(f, lo_printf("__ret_tmp_%d", l_ret_seq_next()), ir_decl_ty(rty));
            if (slot < 0) {
                return root;
            }
            lhs = ir_node(f, "LOCAL", "-", ir_type_tok(f->slots[slot].ty), slot, 0, -1, -1, -1);
        }
        if (!s->a) {
            x = -1;
        } else if (c->method && c->method->ty && ctype_is_ref(c->method->ty)) {
            int isref = s->a->sty && ctype_is_ref(s->a->sty);
            v = ir_expr(f, s->a, isref ? 1 : 0);
            /* 引用 = 指针值；其余 = 取地址（带基路径注记的节点已是子对象地址，镜像 l_addr_expr） */
            x = isref ? ir_value(f, &v) : ir_addr_arg(f, s->a, &v);
        } else {
            x = ir_val(f, s->a);
        }
        if (IR_FAILED) {
            return root;
        }
        if (nd == 0) {
            return ir_chain(f, root, ir_node(f, "RETURN", "-", "-", -1, 0, x, -1, -1));
        }
        root = ir_chain(f, root, ir_node(f, "STORE", "-", "-", -1, 0, lhs, x, lhs));
        ir_emit_dtors(f, &root, L_DTOR_LIVE, NULL);
        x = ir_node(f, "LOCAL", "-", ir_type_tok(f->slots[slot].ty), slot, 0, -1, -1, -1);
        return ir_chain(f, root, ir_node(f, "RETURN", "-", "-", -1, 0, x, -1, -1));
    }
    case NK_IF: {
        int cond, then, els;

        if (!ir_gate_cond(f, s->a)) { /* 条件：准入门禁 */
            ir_gate_fail();
            return root;
        }
        cond = ir_val(f, s->a); /* 条件节点先于分支节点 */
        then = ir_body_scope(f, s->b, is_const, 0, 0);
        els = s->c ? ir_body_scope(f, s->c, is_const, 0, 0) : -1;
        if (IR_FAILED) {
            return root;
        }
        if (then < 0) {
            then = ir_empty_seq(f);
        }
        if (s->c && els < 0) {
            els = ir_empty_seq(f);
        }
        return ir_chain(f, root, ir_node(f, "IF", "-", "-", -1, 0, cond, then, els));
    }
    case NK_WHILE: {
        int cond, body;

        if (!ir_gate_cond(f, s->a)) {
            ir_gate_fail();
            return root;
        }
        cond = ir_val(f, s->a);
        body = ir_body_scope(f, s->b, is_const, 1, 1); /* 体 = break/continue 边界 */
        if (IR_FAILED) {
            return root;
        }
        if (body < 0) {
            body = ir_empty_seq(f);
        }
        return ir_chain(f, root, ir_node(f, "LOOP", "WHILE", "-", -1, 0, cond, body, -1));
    }
    case NK_FOR: {
        IrScopeSave sv;
        int init = -1, cond, body, step, lp;

        /* fc：初始化作用域 = break 边界；初始化是一条语句（声明或表达式语句），排在循环之前 */
        if (!ir_scope_push(f, &sv, 1, 0)) {
            return root;
        }
        if (s->a) {
            if (s->a->hoists) { /* 物化前导会让 for 的括号里出现多条语句，降级文本无法表达 */
                ir_fail("for 初始化语句的物化临时量");
            } else {
                init = ir_stmt1(f, -1, s->a, is_const);
            }
        }
        /* 条件的门禁排在初始化语句之后（与 l_stmt1 NK_FOR 的求值序同：初始化 → 条件 → 步骤 → 体）：
           初始化可以带声明（for (int i = 0; i < n; i++)），条件里的名字要在初始化作用域里解析。
           DEF-LOWER-STORE-SHADOW-01：此前先判条件，存储表补全后，同名的外层 RAII 存储被当成 i */
        if (s->b && !ir_gate_cond(f, s->b)) { /* 没有条件时降级文本写 1，恒可降级 */
            ir_gate_fail();
            return root;
        }
        cond = s->b ? ir_val(f, s->b) : ir_const(f, 1); /* 没有条件：降级文本写 1 */
        body = ir_body_scope(f, s->d, is_const, 0, 1); /* 体 = continue 边界 */
        step = s->c ? ir_expr_stmt(f, s->c) : -1; /* 没有步骤：空链占位（for 形态仍成立） */
        if (IR_FAILED) {
            return root;
        }
        if (step < 0) {
            step = ir_empty_seq(f);
        }
        lp = ir_node(f, "LOOP", "WHILE", "-", -1, 0, cond, body, step);
        root = ir_chain(f, root, ir_chain(f, init, lp)); /* init ? SEQ(init, LOOP) : LOOP */
        ir_emit_dtors(f, &root, L_DTOR_SCOPE, NULL); /* 初始化作用域里的对象在循环之后析构 */
        ir_scope_pop(f, &sv);
        return root;
    }
    case NK_BLOCK:
        return ir_chain(f, root, ir_block(f, s, is_const));
    case NK_DELETESTMT: {
        /* X_dtor(p); T_delete(p);（或 __tri_delete(p);）——两条语句，各取一次 p 的值；
         * 被调符号节点先于实参（C 前端 hr_lower 的 N_CALL） */
        int callee, pv;
        const char *last;
        IrVal v;

        if (IR_FAILED) {
            return root;
        }
        if (!ir_gate_expr(f, s->a)) { /* 两条调用的实参都是 p 的值 */
            ir_gate_fail();
            return root;
        }
        if (s->s2) {
            callee = ir_sym(f, lo_printf("%s_dtor", l_flat(s->s2)), "ptr(void)");
            v = ir_expr(f, s->a, 0);
            pv = ir_value(f, &v);
            root = ir_chain(f, root, ir_node(f, "EVAL", "-", "-", -1, 0, ir_call_node(f, "void", callee, &pv, 1), -1, -1));
        }
        if (s->f2 && s->ty && ctype_pointee(s->ty)) {
            last = lo_printf("%s_delete", l_flat(ctype_name(ctype_pointee(s->ty))));
        } else {
            last = "__tri_delete";
        }
        callee = ir_sym(f, last, "ptr(void)");
        v = ir_expr(f, s->a, 0);
        pv = ir_value(f, &v);
        return ir_chain(f, root, ir_node(f, "EVAL", "-", "-", -1, 0, ir_call_node(f, "void", callee, &pv, 1), -1, -1));
    }
    case NK_COPYINIT: {
        /* l_stmt1 NK_COPYINIT（存储不提升，按源码名声明在本作用域）：
         *   直接初始化 / 转换构造：struct X name; X_ctor(&name, 实参…);
         *   拷贝构造（X_ctor_copy）与结构体赋值属按值类类型族（X1 回退族，T0c 收口），拒收 */
        ClassInfo *ci = sema_find_class(GS, s->s);
        Node *sig = NULL;
        int slot, callee, args[IR_MAXARGS];
        int nargs = 0;

        l_decl_local(c, s->s2, s->ty);
        if (!ci || !s->s2) {
            ir_bug("拷贝初始化的类未登记");
        }
        if (s->a && s->a->k == NK_FREECALL && s->a->sig && s->a->sig->k == NK_CTOR) {
            sig = s->a->sig;
        } else if (s->conv) {
            sig = s->conv;
        } else if (s->a && (s->a->k == NK_FREECALL || s->a->k == NK_METHODCALL)) {
            /* 聚合体 ABI 批 C 改形（2026-12-19 字节恒等裁决）：init-from-sret-call
               （`Vec s = add(p,q)`）→ H_S_COPY(H_FRAME(局部槽), CALL)——镜像 C 前端
               对 `r = call` 的两步形态（目标地址先入临时、调用自带 CSAVE 暂存、
               copy_words 进目标）；sret 缓冲由消费端统一暂存（hirl_sret_walk），
               生产者不再写 CALL 的 b 字段。 */
            CType *irt = s->ty;
            int slot2 = ir_new_slot(f, s->s2, irt);
            int dst_id, cal_id;

            if (slot2 < 0) {
                return root;
            }
            /* 准入门禁：调用形状（接收者 / 实参 / 返回面）与语句位 `r = call` 同一判据。
               DEF-X1-AGG-INIT-MCALL-01（X1-T2-a 核出，批 C 埋下）：此前这里手搓 CALL
               （被调名 + 显式实参）——成员调用丢接收者实参、虚调用丢虚分派，且不过门禁，
               `V r = obj.make(5)` 静默错编（exit 0）。调用一律走 ir_call 这个唯一入口
               （接收者在前 / 虚分派 / 聚合返回类型都在那里）。 */
            if (!ir_gate_call(f, s->a)) {
                ir_gate_fail();
                return root;
            }
            root = ir_chain(f, root, ir_empty_seq(f));
            if (ci && ci->dtor) {
                l_dtor_add(c, s->s2, ci->key);
            }
            /* 拷贝目标 = H_FRAME(局部槽)（地址语义，H_S_COPY 的 dst） */
            dst_id = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(f->slots[slot2].ty)),
                slot2, 0, -1, -1, -1);
            cal_id = ir_expr(f, s->a, 0).id;
            if (IR_FAILED || cal_id < 0) {
                return root;
            }
            root = ir_chain(f, root, ir_node(f, "COPY", "-", "-", -1, 0, dst_id, cal_id, -1));
            return root;
        } else if (s->f2 & 1) {
            /* W3.3 用户拷贝构造：struct X t2; X_ctor_copy(&t2, &(rhs)); */
            Node *copyc = NULL;
            int slot2, src_id;

            for (Node *c2 = ci->ctors; c2; c2 = c2->next) {
                if (sema_is_copy_ctor(c2, ci->key)) {
                    copyc = c2;
                    break;
                }
            }
            if (!copyc || !s->a) {
                ir_fail("拷贝构造或结构体赋值的初始化");
                return root;
            }
            slot2 = ir_new_slot(f, s->s2, ctype_class(ci->key, 0));
            if (slot2 < 0) {
                return root;
            }
            root = ir_chain(f, root, ir_empty_seq(f));
            if (ci->dtor) {
                l_dtor_add(c, s->s2, ci->key);
            }
            callee = ir_sym(f, l_ctor_fname(ci->key, copyc), "ptr(void)");
            args[nargs++] = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(f->slots[slot2].ty)),
                slot2, 0, -1, -1, -1);
            src_id = ir_agg_copy_src(f, s->a);
            if (IR_FAILED || src_id < 0) {
                return root;
            }
            args[nargs++] = src_id;
            return ir_chain(f, root, ir_node(f, "EVAL", "-", "-", -1, 0, ir_call_node(f, "void", callee, args, nargs), -1, -1));
        } else {
            /* W3.3 隐式拷贝：struct X q; q = rhs;（H_S_COPY 整块） */
            int slot2, dst_id, src_id;

            if (!s->a) {
                ir_fail("拷贝构造或结构体赋值的初始化");
                return root;
            }
            slot2 = ir_new_slot(f, s->s2, s->ty);
            if (slot2 < 0) {
                return root;
            }
            root = ir_chain(f, root, ir_empty_seq(f));
            if (ci->dtor) {
                l_dtor_add(c, s->s2, ci->key);
            }
            dst_id = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(f->slots[slot2].ty)),
                slot2, 0, -1, -1, -1);
            src_id = ir_agg_copy_src(f, s->a);
            if (IR_FAILED || src_id < 0) {
                return root;
            }
            return ir_chain(f, root, ir_node(f, "COPY", "-", "-", -1, 0, dst_id, src_id, -1));
        }
        /* 准入门禁：转换构造的实参是源值，直接初始化是构造的实参链 */
        if (sig == s->conv ? !ir_gate_call_shape(f, 1, NULL) || !ir_gate_expr(f, s->a)
                           : !ir_gate_ctor_args(f, s->a->items, sig)) {
            ir_gate_fail();
            return root;
        }
        slot = ir_new_slot(f, s->s2, ctype_class(ci->key, 0));
        if (slot < 0) {
            return root;
        }
        root = ir_chain(f, root, ir_empty_seq(f));
        if (ci->dtor) {
            l_dtor_add(c, s->s2, ci->key); /* copyinit_reg：类有析构则纳入本作用域的析构序列 */
        }
        callee = ir_sym(f, l_ctor_fname(s->s, sig), "ptr(void)");
        args[nargs++] = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(f->slots[slot].ty)),
            slot, 0, -1, -1, -1);
        if (sig == s->conv) {
            args[nargs++] = ir_val(f, s->a);
        } else {
            for (Node *a = s->a->items, *pp = sig ? sig->items : NULL; a;
                a = a->next, pp = pp ? pp->next : NULL) {
                if (nargs >= IR_MAXARGS) {
                    ir_fail("构造实参数超限");
                    return root;
                }
                args[nargs++] = ir_value_arg(f, a, pp);
            }
        }
        return ir_chain(f, root, ir_node(f, "EVAL", "-", "-", -1, 0, ir_call_node(f, "void", callee, args, nargs), -1, -1));
    }
    case NK_SWITCH: {
        /* 控制值先于各臂；每臂 = 标签常量、臂体（子作用域，break 边界，尾部析构）、CASE/DEFAULT；
         * 臂段左深成链 */
        int cond, segs = -1;

        if (!ir_gate_cond(f, s->a)) { /* 控制值：准入门禁 */
            ir_gate_fail();
            return root;
        }
        cond = ir_val(f, s->a);
        for (Node *arm = s->items; arm && !IR_FAILED; arm = arm->next) {
            IrScopeSave sv;
            int k = -1, inner, seg;

            if (arm->a) {
                int cok = 0;
                long long cv = sema_const_int(arm->a, &cok);
                if (!cok) {
                    ir_fail("非常量的 case 标签");
                    return root;
                }
                if (!ir_gate_case(f, cv)) {
                    ir_gate_fail();
                    return root;
                }
                k = ir_const(f, cv);
            }
            if (!ir_scope_push(f, &sv, 1, 0)) {
                return root;
            }
            inner = ir_stmts(f, -1, arm->items, is_const);
            ir_emit_dtors(f, &inner, L_DTOR_SCOPE, NULL);
            ir_scope_pop(f, &sv);
            if (IR_FAILED) {
                return root;
            }
            if (inner < 0) {
                inner = ir_empty_seq(f);
            }
            seg = arm->a ? ir_node(f, "CASE", "-", "-", -1, 0, k, inner, -1)
                         : ir_node(f, "DEFAULT", "-", "-", -1, 0, -1, inner, -1);
            segs = segs < 0 ? seg : ir_node(f, "SEQ", "-", "-", -1, 0, segs, seg, -1);
        }
        return ir_chain(f, root, ir_node(f, "SWITCH", "-", "-", -1, 0, cond, segs, -1));
    }
    case NK_BREAK:
    case NK_CONT: {
        LDtor *boundary = s->k == NK_BREAK ? f->lc.break_at : f->lc.cont_at;

        if (!boundary) {
            ir_fail(s->k == NK_BREAK ? "循环或 switch 之外的 break" : "循环之外的 continue");
            return root;
        }
        ir_emit_dtors(f, &root, L_DTOR_EXIT, boundary); /* 到边界作用域（含）的逆序析构在前 */
        return ir_chain(f, root,
            ir_node(f, s->k == NK_BREAK ? "BREAK" : "CONT", "-", "-", -1, 0, -1, -1, -1));
    }
    default:
        ir_fail("该语句种类");
    }
    return root;
}

/* l_stmt（非 EH）：物化临时量在前，语句在后，都逐条接到 root。 */
static int ir_stmt(IrFn *f, int root, Node *s, int is_const) {
    root = ir_hoists(f, root, s);
    if (IR_FAILED) {
        return root;
    }
    return ir_stmt1(f, root, s, is_const);
}

/* 越界后的函数帧：节点表直接丢弃（节点不会写出，计数不累加）。 */
static void ir_fn_abort(IrFn *f) {
    free(f->nd);
    f->nd = NULL;
    f->n = f->cap = 0;
}

/* 函数收尾：前导 + 函数体 + 函数体作用域的析构（函数不以 return 收尾时）；返回后写出文本。 */
/* ir_fn_finish 拆两步：ir_fn_build 建树（置了失败标志即 ir_fn_abort 并回 0），ir_fn_close 写文本。
 * X1-T2-a：main 要在两步之间插 ir_dc_flush——__dc_N helper 的 FUNC 行排在 main 文本之前。 */
static int ir_fn_build(IrFn *f, Node *body, int is_const, Node *bnode) {
    int root;

    if (IR_FAILED) {
        ir_fn_abort(f);
        return 0;
    }
    root = ir_prelude(f, body);
    root = ir_stmts(f, root, body, is_const);
    if (!l_ends_return(bnode)) {
        ir_emit_dtors(f, &root, L_DTOR_SCOPE, NULL);
    }
    if (IR_FAILED) {
        ir_fn_abort(f);
        return 0;
    }
    f->root = root < 0 ? ir_empty_seq(f) : root;
    return 1;
}

static void ir_fn_finish(IrFn *f, Node *body, int is_const, Node *bnode) {
    if (ir_fn_build(f, body, is_const, bnode)) {
        ir_fn_close(f);
    }
}

void ir_emit_methods(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
    if (!ci) {
        return;
    }
    if (IR_FAILED) {
        return;
    }
    for (Node *m = ci->methods; m && !IR_FAILED; m = m->next) {
        IrFn f;
        FnState fs;
        int is_const;

        if (!m->b) {
            continue;
        }
        /* X1-T2-a：虚方法本体照常降（它同时是虚槽的实现——降级 C 里
         * `_ZN5Shape4areaEv` 就是 X_vt.area 的赋值对象，本名 CALL 即槽值）。 */
        is_const = FBIT(m->f1, F_CONST) ? 1 : 0;
        if (m->f2 == 1 && m->s2) {
            /* emit_methods 的 sp 分支：特殊成员（类内定义的 operator new / delete 等）按
             * <Cls>_<s2> 命名、不带 this_ */
            ir_fn_open(&f, root, lo_printf("%s_%s", l_flat(ci->key), m->s2), m->ty);
        } else {
            ir_fn_open(&f, root, m->mname ? m->mname : m->s, m->ty);
            if (!FBIT(m->f1, F_STATIC)) {
                ir_fn_param(&f, "this_", ctype_ptr(ctype_class(ci->key, is_const)));
            }
        }
        for (Node *p = m->items; p; p = p->next) {
            ir_fn_param(&f, p->s, p->ty);
        }
        f.lc.cls = ci->key;
        f.lc.is_const = is_const;
        f.lc.method = m;
        fs.fn_dtors = m->fn_dtors;
        fs.dtors_so_far = NULL;
        f.lc.fs = &fs;
        ir_fn_finish(&f, l_body_first(m->b), is_const, m->b);
    }
}

/* X1-T2-b-2a：附加虚表的 thunk（镜像 l_emit_thunks：逐类方法之后、ctor 之前；l_extra_vts 序）。
 * 降级 C（只对「实现者不是挂点根自身」的槽发——根自身直填进附加表，见 ir_ctor_vset）：
 *   R X_th<seq>_<slot>(struct R *this_, 形参…) { return impl(this_->__owner, 形参…); }
 * 体 = 一个 CALL：首实参 LOAD(this_->__owner)（ptr(void)，C 文本无显式强转），其余 = 形参本体。 */
void ir_emit_thunks(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);

    if (!ci || !ci->nvslots || IR_FAILED) {
        return;
    }
    {
        const char *cname = l_flat(ci->key);
        ExtraVt vts[S_MAX_MEMBERS];
        int nvt = l_extra_vts(S, ci, vts, S_MAX_MEMBERS);

        for (int v = 0; v < nvt && !IR_FAILED; v++) {
            const char *r = vts[v].root;
            ClassInfo *ri = sema_find_class(S, r);

            if (!ri || !ri->nvslots) {
                continue;
            }
            for (int k = 0; k < ri->nvslots && !IR_FAILED; k++) {
                const char *slot = ri->vslots[k];
                const char *owner = NULL;
                Node *m = l_slot_impl_owner(S, cd, ci, slot, &owner);
                IrFn f;
                FnState fs;
                int args[IR_MAXARGS];
                int nargs = 0, rt, callee;

                if (!m || !owner || !strcmp(owner, r)) {
                    continue;
                }
                ir_fn_open(&f, root, lo_printf("%s_th%d_%s", cname, vts[v].seq, slot), m->ty);
                ir_fn_param(&f, "this_", ctype_ptr(ctype_class(r, 0)));
                for (Node *p = m->items; p; p = p->next) {
                    ir_fn_param(&f, p->s, p->ty);
                }
                f.lc.cls = NULL;
                f.lc.fs = &fs;
                fs.fn_dtors = NULL;
                fs.dtors_so_far = NULL;
                rt = ir_prelude(&f, NULL);
                {
                    IrVal own = ir_member_raw(&f, ir_this(&f), ctype_ptr(ctype_void()), 9);

                    args[nargs++] = ir_value(&f, &own);
                }
                for (Node *p = m->items; p && !IR_FAILED; p = p->next) {
                    int ps = ir_find_slot(&f, p->s);

                    if (type_kind(ir_decl_ty(p->ty)) == TY_STRUCT) {
                        ir_fail("虚函数的聚合体形参（thunk 转发）");
                        break;
                    }
                    if (nargs >= IR_MAXARGS) {
                        ir_fail("thunk 实参数超限");
                        break;
                    }
                    if (ps < 0) {
                        ir_bug("thunk 形参无槽");
                    }
                    args[nargs++] = ir_node(&f, "LOCAL", "-", ir_type_tok(ir_decl_ty(p->ty)), ps, 0, -1, -1, -1);
                }
                if (IR_FAILED) {
                    ir_fn_abort(&f);
                    return;
                }
                callee = ir_sym(&f, m->mname ? m->mname : m->s, "ptr(void)");
                {
                    int call = ir_call_node(&f, ir_type_tok(m->ty ? m->ty : ctype_void()), callee, args, nargs);

                    /* 有返回值：`return impl(…)`；void：降级 C 没有 return，体就是一条调用语句 */
                    rt = ir_chain(&f, rt, ir_node(&f, f.ret_void ? "EVAL" : "RETURN", "-", "-", -1, 0, call, -1, -1));
                }
                f.root = rt;
                ir_fn_close(&f);
            }
        }
    }
}

/* l_emit_dtor（非 EH；类类型成员带析构在这里之前已拒）：位 0 基类带析构时用户体单独成函数，
 * 与降级 C 同形：
 *   void X_dtor_body(struct X *this_) { 前导 用户体 本层析构 }
 *   void X_dtor(struct X *this_) { X_dtor_body(this_); Base_dtor((struct Base *)this_); }
 * 基类无析构时照旧只发 X_dtor。DEF-X1-BASE-DTOR-01（2026-12-20 机制② 核出）：此前只发
 * X_dtor（隐式析构 = 空体），从不调基类析构——basedtor2 降级 C 轨 12 / 直出轨 2。 */
static void ir_emit_dtor_fn(Sema *S, Node *cd, Scope *root, ClassInfo *ci) {
    IrFn f;
    FnState fs;
    int rt;
    Node *body;
    int split;

    (void)cd;
    /* X1-T2-b-1：多基——任一基类带析构即拆分（镜像 l_emit_dtor 的 sub_objs / has_dtor：
     * 逆序析构各带析构的基子对象）。位 0 基实参 = (struct A *)this_，位 i>0 = &this_->__base<i>。 */
    split = 0;
    for (int i = 0; i < ci->nbases; i++) {
        ClassInfo *bki = sema_find_class(S, ci->bases[i]);

        if (bki && bki->dtor != NULL) {
            split = 1;
        }
    }
    for (int i = 0; i < ci->nmems; i++) {
        CType *mt = ci->mems[i].ty;
        ClassInfo *mc = (mt && type_kind(mt) == TY_STRUCT)
            ? sema_find_class(GS, ctype_name(mt))
            : NULL;
        if (mc && mc->dtor) {
            split = 1;
        }
    }
    if (!ci->dtor || !ci->dtor->b) {
        ir_bug("析构函数缺函数体");
    }
    body = l_body_first(ci->dtor->b);
    ir_fn_open(&f, root, lo_printf("%s%s", l_flat(ci->key), split ? "_dtor_body" : "_dtor"), ctype_void());
    ir_fn_param(&f, "this_", ctype_ptr(ctype_class(ci->key, 0)));
    f.lc.cls = ci->key;
    f.ret_void = 1;
    fs.fn_dtors = NULL;
    fs.dtors_so_far = NULL;
    f.lc.fs = &fs;
    rt = ir_prelude(&f, body);
    rt = ir_stmts(&f, rt, body, 0);
    ir_emit_dtors(&f, &rt, L_DTOR_SCOPE, NULL); /* 析构函数的用户体之后恒发本层析构 */
    if (IR_FAILED) {
        ir_fn_abort(&f);
        return;
    }
    f.root = rt < 0 ? ir_empty_seq(&f) : rt;
    ir_fn_close(&f);
    if (!split) {
        return;
    }
    /* X_dtor：{ X_dtor_body(this_); Base_dtor((struct Base *)this_); }
     * 用户体之后逆序析构各带析构的基子对象（镜像 l_emit_dtor 的 sdts 拼接序）：
     * 位 i>0 基传子对象地址 `&this_->__base<i>`（MEMBER，无 CONV）；位 0 基传 cast 形
     * `Base_dtor((struct Base *)this_)`——实参的 CONV NONE 包裹同构造链（裸 LOCAL 会走
     * fast 直 ADDI，与 legacy 的 cast-arg 慢路径 staging 差一序）。
     * X1-T2-b-1：从「位 0 一个基」泛化到多基。 */
    ir_fn_open(&f, root, lo_printf("%s_dtor", l_flat(ci->key)), ctype_void());
    ir_fn_param(&f, "this_", ctype_ptr(ctype_class(ci->key, 0)));
    f.lc.cls = ci->key;
    f.ret_void = 1;
    fs.fn_dtors = NULL;
    fs.dtors_so_far = NULL;
    f.lc.fs = &fs;
    {
        int args[1], callee;

        args[0] = ir_this(&f);
        callee = ir_sym(&f, lo_printf("%s_dtor_body", l_flat(ci->key)), "ptr(void)");
        rt = ir_node(&f, "EVAL", "-", "-", -1, 0, ir_call_node(&f, "void", callee, args, 1), -1, -1);
    }
    /* W3.3：类类型成员带析构——逆声明序（mirror l_emit_dtor 的 sub_objs 逆序） */
    for (int i = ci->nmems - 1; i >= 0; i--) {
        CType *mt = ci->mems[i].ty;
        ClassInfo *mc = (mt && type_kind(mt) == TY_STRUCT)
            ? sema_find_class(GS, ctype_name(mt))
            : NULL;
        IrVal mv;
        int args[1], callee, mthis;

        if (!mc || !mc->dtor) {
            continue;
        }
        mv = ir_member_raw(&f, ir_this(&f), ctype_class(mc->key, 0),
            ir_member_offset(ci->key, ci->mems[i].name));
        mthis = mv.id;
        if (IR_FAILED || mthis < 0) {
            ir_fn_abort(&f);
            return;
        }
        args[0] = mthis;
        callee = ir_sym(&f, lo_printf("%s_dtor", l_flat(mc->key)), "ptr(void)");
        rt = ir_chain(&f, rt, ir_node(&f, "EVAL", "-", "-", -1, 0, ir_call_node(&f, "void", callee, args, 1), -1, -1));
    }
    for (int i = ci->nbases - 1; i >= 0; i--) {
        ClassInfo *bki = sema_find_class(S, ci->bases[i]);
        int args[1], callee, bthis;

        if (!bki || !bki->dtor) {
            continue;
        }
        bthis = ir_member_base(&f, ir_this(&f), ci->key, bki->key);
        if (IR_FAILED || bthis < 0) {
            ir_fn_abort(&f);
            return;
        }
        args[0] = bthis;
        callee = ir_sym(&f, lo_printf("%s_dtor", l_flat(bki->key)), "ptr(void)");
        rt = ir_chain(&f, rt, ir_node(&f, "EVAL", "-", "-", -1, 0, ir_call_node(&f, "void", callee, args, 1), -1, -1));
    }
    if (IR_FAILED) {
        ir_fn_abort(&f);
        return;
    }
    f.root = rt;
    ir_fn_close(&f);
}

/* X1-T2-a：ctor 虚表赋槽（镜像 cpp_lower_vtbl.c l_ctor_vset 的单继承位 0 路径，
 * 在初始化清单之后、用户体之前——与降级 C 的 body 拼接序一致）。
 * 降级 C 序：
 *   无基类根：this_->__vtbl=&X_vt → this_->__owner=this_ → X_vt.__ti=X_ti →
 *             各槽=impl（「根自身块」+「本类新槽块」各一遍 = 降级 C 双写 quirk）；
 *   有基类（位 0 零调整）：((R*)this_)->__vtbl=&X_vt → __owner=this_ →
 *             X_vt.__ti=X_ti → 位 0 基整张槽表=派生链 impl（根槽 + 中间层
 *             声明的槽；DEF-VTBL-OWNSLOT-01）→ 本类新槽=impl。 */
static int ir_xvt_store(IrFn *f, int rt, int thisn, ClassInfo *ci, ExtraVt *vt, CType *mty, int off, int val);
int ir_ctor_vset(IrFn *f, Sema *S, Node *cd, ClassInfo *ci, int rt) {
    const char *cname = l_flat(ci->key);
    CType *vpfty; /* __vtbl 成员类型 = ptr(X_v 伪结构) */
    CType *ownty; /* __owner 成员类型 = ptr(void) */
    CType *timty; /* __ti 成员类型 = ptr(char) */
    CType *slotmty; /* 虚槽成员类型 = ptr(void)：与 X_v STRUCT 行的槽字段同型（hirl_member_ok 比对） */
    int thisn;

    (void)cd;
    vpfty = ctype_ptr(ctype_class(lo_printf("%s_v", cname), 0));
    ownty = ctype_ptr(ctype_void());
    timty = ctype_ptr(ctype_char(0));
    slotmty = ctype_ptr(ctype_void());
    thisn = ir_this(f);
    if (sema_vroot_head(S, ci)) {
        IrVal mv;
        Node *impl;
        int k;

        /* 根自身块 */
        mv = ir_member_raw(f, thisn, vpfty, 0);
        rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname))));
        mv = ir_member_raw(f, thisn, ownty, 9);
        rt = ir_chain(f, rt, ir_store(f, &mv, thisn));
        mv = ir_member_raw(f, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname)), timty, 0);
        rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, lo_printf("%s_ti", cname), "ptr(char)")));
        for (k = 0; k < ci->nvslots; k++) {
            impl = sema_chain_impl(S, ci->key, ci->vslots[k]);
            if (!impl) {
                continue;
            }
            mv = ir_member_raw(f, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname)), slotmty, 9 * (k + 1));
            rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, impl->mname ? impl->mname : impl->s, "ptr(void)")));
        }
        /* 本类新槽块（无基类时与上面同一批槽 = 降级 C 的双写，逐序保留） */
        for (k = 0; k < ci->nvslots; k++) {
            impl = sema_chain_impl(S, ci->key, ci->vslots[k]);
            if (!impl) {
                continue;
            }
            mv = ir_member_raw(f, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname)), slotmty, 9 * (k + 1));
            rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, impl->mname ? impl->mname : impl->s, "ptr(void)")));
        }
        return rt;
    }
    if (ci->nbases > 0) {
        /* X1-T2-b-2a：从「单基位 0」泛化到多基——位 0 基链根的主表块（下）→ 附加表块 →
         * 本类新槽；带虚多基的附加虚表 / thunk / 槽赋值同批镜像。 */
        const char *r = l_root_of(S, ci->bases[0]);
        ClassInfo *ri = r ? sema_find_class(S, r) : NULL;
        IrVal mv;
        Node *impl;
        ClassInfo *bi;
        int nsl;
        int k;

        /* DEF-VTBL-OWNSLOT-01：主表 X_vt 含 X 的全部槽——位 0 基要赋的是直接基类
         * 的整张槽表（根槽 + 中间层声明的槽；sema 单基「继承副本 + 本类新增」
         * 保证它是 X 槽表的前缀），不只是链根的槽。 */
        bi = sema_find_class(S, ci->bases[0]);
        if (bi && ri && bi->nvslots < ri->nvslots) {
            bi = NULL;
        }
        nsl = bi ? bi->nvslots : (ri ? ri->nvslots : 0);
        if (ri && ri->nvslots) {
            /* 位 0 子对象（零调整 = this_ 本体）的表覆盖：tname = X_vt（派生表）。
             * __vtbl 成员按根视图的字段类型（ptr(R_v)——C 文本
             * `((struct R *)this_)->__vtbl = &X_vt` 把派生表赋进基类字段，
             * 装载器 hirl_member_ok 按 STRUCT 行字段类型比对）。 */
            /* X1-T2-b-1：基址转虚根视图（`((struct R *)this_)`——__vtbl / __owner 只声明在
             * 虚根类的 STRUCT 行里） */
            int rthis = ir_root_base(f, thisn, ci->key, r);

            mv = ir_member_raw(f, rthis,
                ctype_ptr(ctype_class(lo_printf("%s_v", l_flat(r)), 0)), 0);
            rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname))));
            mv = ir_member_raw(f, rthis, ownty, 9);
            rt = ir_chain(f, rt, ir_store(f, &mv, thisn));
            mv = ir_member_raw(f, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname)), timty, 0);
            rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, lo_printf("%s_ti", cname), "ptr(char)")));
            for (k = 0; k < nsl; k++) {
                const char *slot = bi ? bi->vslots[k] : ri->vslots[k];
                const char *owner = NULL;
                /* 镜像 l_ctor_vset 主表块：实现按全基 DFS 找（l_slot_impl_owner）。DEF-X1-OWNSLOT-NESTED-01
                 * （2026-12-20 T2-b-2b，黄金 X1″ 字节面抓到）：此前用 sema_chain_impl（只走主链）——位 0 直接基的
                 * 槽数多于链根时（E : D、D : VA, VB），主表要填直接基的整张槽表，其中非位 0 基声明的槽（VB 的 fb）
                 * 在主链上找不到，这条存储被跳过（模式 0 发 `E_vt.fb = …`，X1 漏发；该槽不被调用读到，VM 看不出）。 */
                impl = l_slot_impl_owner(S, cd, ci, slot, &owner);
                if (!impl) {
                    continue;
                }
                mv = ir_member_raw(f, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname)), slotmty, 9 * (k + 1));
                rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, impl->mname ? impl->mname : impl->s, "ptr(void)")));
            }
        }
        /* X1-T2-b-2a：附加表块（镜像 l_ctor_vset 的附加表循环，主表块之后、本类新槽之前）。
         * 每张附加表（l_extra_vts 序：直接基 i>0 的链根在前、嵌套虚根在后）：
         *   ((struct R *)&this_->__base<i>)->__vtbl = &X_vt<seq>;   接收者 = 强转包挂点子对象地址
         *   ((struct R *)&this_->__base<i>)->__owner = this_;
         *   X_vt<seq>.__ti = X_ti;
         *   X_vt<seq>.<槽> = impl | X_th<seq>_<槽>;                 实现者是挂点根自身 → 直填，否则 thunk
         * 接收者在降级文本里写了两遍，X1 也各发一份节点（不共用，见 ir_xvt_store）。 */
        {
            ExtraVt vts[S_MAX_MEMBERS];
            int nvt = l_extra_vts(S, ci, vts, S_MAX_MEMBERS);

            for (int v = 0; v < nvt && !IR_FAILED; v++) {
                const char *r = vts[v].root;
                ClassInfo *ri = sema_find_class(S, r);
                CType *rvt = ri ? ctype_ptr(ctype_class(lo_printf("%s_v", l_flat(r)), 0)) : NULL;
                const char *tvty = lo_printf("ptr(struct(%s_v))", l_flat(r));
                const char *tname = lo_printf("%s_vt%d", cname, vts[v].seq);
                IrVal mv;

                if (!ri || !rvt) {
                    ir_bug("附加虚表的虚根未登记");
                }
                rt = ir_xvt_store(f, rt, thisn, ci, &vts[v], rvt, 0, ir_sym(f, tname, tvty));
                rt = ir_xvt_store(f, rt, thisn, ci, &vts[v], ownty, 9, thisn);
                mv = ir_member_raw(f, ir_sym(f, tname, tvty), timty, 0);
                rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, lo_printf("%s_ti", cname), "ptr(char)")));
                for (int k = 0; k < ri->nvslots; k++) {
                    const char *slot = ri->vslots[k];
                    const char *owner = NULL;
                    Node *m = l_slot_impl_owner(S, cd, ci, slot, &owner);

                    if (!m) {
                        continue;
                    }
                    mv = ir_member_raw(f, ir_sym(f, tname, tvty), slotmty, 9 * (k + 1));
                    rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, (owner && !strcmp(owner, r)) ? (m->mname ? m->mname : m->s) : lo_printf("%s_th%d_%s", cname, vts[v].seq, slot), "ptr(void)")));
                }
            }
        }
        /* 本类新槽（不在任何基类的槽） */
        for (k = 0; k < ci->nvslots; k++) {
            int own = 1;
            int b;

            for (b = 0; b < ci->nbases; b++) {
                ClassInfo *bi = sema_find_class(S, ci->bases[b]);
                int j;
                if (!bi) {
                    continue;
                }
                for (j = 0; j < bi->nvslots; j++) {
                    if (!strcmp(bi->vslots[j], ci->vslots[k])) {
                        own = 0;
                        break;
                    }
                }
                if (!own) {
                    break;
                }
            }
            if (!own) {
                continue;
            }
            impl = sema_chain_impl(S, ci->key, ci->vslots[k]);
            if (!impl) {
                continue;
            }
            mv = ir_member_raw(f, ir_sym(f, lo_printf("%s_vt", cname), lo_printf("ptr(struct(%s_v))", cname)), slotmty, 9 * (k + 1));
            rt = ir_chain(f, rt, ir_store(f, &mv, ir_sym(f, impl->mname ? impl->mname : impl->s, "ptr(void)")));
        }
    }
    return rt;
}

/* 附加表块的一行（X1-T2-b-2a）：接收者 `((struct R *)&this_->__base<i>…)` 的字段
 * （类型 mty、偏移 off）存值节点 val。降级 C 的接收者文本每行各写一遍，这里每次调用
 * 各发一份 MEMBER 链 + CONV，不与别的行共用节点。 */
static int ir_xvt_store(IrFn *f, int rt, int thisn, ClassInfo *ci, ExtraVt *vt, CType *mty, int off, int val) {
    int sub = ir_path_subobj(f, thisn, ci->key, vt->path, vt->n);
    IrVal mv;

    if (IR_FAILED || sub < 0) {
        return rt;
    }
    sub = ir_node(f, "CONV", "NONE", lo_printf("ptr(%s)", ir_type_tok(ctype_class(vt->root, 0))),
        -1, 0, sub, -1, -1);
    mv = ir_member_raw(f, sub, mty, off);
    return ir_chain(f, rt, ir_store(f, &mv, val));
}


/* ---- X1-T2-a：dynamic_cast 的 __dc_N helper 表与发射（发射所需助手是本 TU 内 static）---- */
static char *DC_H[64];
static char *DC_T[64][16];
static char *DC_K[64][16]; /* 逐 ti 的类键（X1-T2-b-2a：owner 形按它算「动态类 → 目标类」的基路径） */
static int DC_NT[64];
static int DC_N;
static const char *DC_SRC[64]; /* 源类键（dynamic_cast 源静态类） */
static const char *DC_TGT[64]; /* 目标类键 */

void ir_dc_add(const char *hname, const char *tis[], const char *kcs[], int nt,
    const char *src, const char *tgt) {
    int idx;
    if (DC_N >= 64) {
        ir_fail("DC helper 超限");
        return;
    }
    if (nt > 16) {
        ir_fail("DC helper 的 ti 链超限（目标类及其派生类 ≥16）"); /* 定长表纪律：不静默丢条 */
        return;
    }
    idx = DC_N++;
    DC_H[idx] = lo_strdup(hname);
    DC_NT[idx] = 0;
    for (int k = 0; k < nt; k++) {
        DC_T[idx][DC_NT[idx]] = lo_strdup(tis[k]);
        DC_K[idx][DC_NT[idx]] = lo_strdup(kcs[k]);
        DC_NT[idx]++;
    }
    DC_SRC[idx] = src;
    DC_TGT[idx] = tgt;
}

static int DC_SEQ;

void ir_dc_reset(void) {
    DC_N = 0;
    DC_SEQ = 0;
}

int ir_dc_next_seq(void) {
    return ++DC_SEQ;
}

/* dc_result 的镜像（X1-T2-b-2a）：命中 ti 类 kc、且源类子对象或目标类子对象不在完整对象偏移 0
 * （l_dc_needs_owner）时，helper 返回的是目标类在动态类型 kc 对象里的子对象地址——
 * 降级 C `((struct T *)((struct SrcRoot *)obj)->__owner)`：obj 强转到源类链根视图 →
 * LOAD(__owner) → 强转到 kc。目标类不在完整对象偏移 0（基路径 n≥1）只出现在派生自多基类的
 * 类上。T2-b-2b：目标路径 nt ≥ 1 时在完整对象上接 ir_path_subobj（逐跳 MEMBER，镜像 dc_result 的
 * l_sub_ptr——nt = 1 的降级文本是 `&(full->__base)`，nt ≥ 2 是 `(&(&full->__base)->__base1)`）。 */
static int ir_dc_owner(IrFn *f, Sema *S, int obj, const char *src, const char *kc, const char *tgt) {
    int pt[S_MAX_BASEPATH];
    int nt = l_base_path(S, kc, tgt, pt, S_MAX_BASEPATH);
    const char *sr = l_root_of(S, src);
    IrVal own;
    int rcast, full;

    if (nt < 0) {
        ir_fail("dynamic_cast helper 的目标基路径求不出");
        return -1;
    }
    rcast = ir_node(f, "CONV", "NONE", lo_printf("ptr(%s)", ir_type_tok(ctype_class(sr, 0))),
        -1, 0, obj, -1, -1);
    own = ir_member_raw(f, rcast, ctype_ptr(ctype_void()), 9);
    full = ir_node(f, "CONV", "NONE", lo_printf("ptr(%s)", ir_type_tok(ctype_class(kc, 0))),
        -1, 0, ir_value(f, &own), -1, -1);
    if (nt == 0) {
        return full;
    }
    return ir_path_subobj(f, full, kc, pt, nt);
}

/* helper 函数体（镜像 l_dc_flush）：if (obj==0) return 0; 逐 ti 比对 return obj
 * （需要 owner 形的 ti：return ((struct T *)((struct SrcRoot *)obj)->__owner)）；
 * 尾 return 0。在自由函数后、main 前统一发射（与降级 C 的 funcs 段序一致）。 */
void ir_dc_flush(Sema *S, Scope *root) {
    for (int i = 0; i < DC_N; i++) {
        IrFn f;
        FnState fs;
        int rt, objslot, dynslot, obj, dyn, k;

        ir_fn_open(&f, root, DC_H[i], ctype_ptr(ctype_void()));
        ir_fn_param(&f, "obj", ctype_ptr(ctype_void()));
        ir_fn_param(&f, "dyn", ctype_ptr(ctype_void()));
        f.lc.cls = NULL;
        f.ret_void = 0;
        f.lc.fs = &fs;
        fs.fn_dtors = NULL;
        fs.dtors_so_far = NULL;
        rt = ir_prelude(&f, NULL);
        objslot = ir_find_slot(&f, "obj");
        dynslot = ir_find_slot(&f, "dyn");
        obj = ir_node(&f, "LOCAL", "-", "ptr(void)", objslot, 0, -1, -1, -1);
        dyn = ir_node(&f, "LOCAL", "-", "ptr(void)", dynslot, 0, -1, -1, -1);
        {
            /* 常量按指针型发出（T4 两操作数同型：ptr vs ptr） */
            int zero = ir_node(&f, "CONST", "-", "ptr(void)", -1, 0, -1, -1, -1);
            int eq = ir_node(&f, "ICMP", "EQ", "int", -1, 0, obj, zero, -1);
            int rz = ir_node(&f, "CONST", "-", "ptr(void)", -1, 0, -1, -1, -1);
            int thenr = ir_node(&f, "RETURN", "-", "-", -1, 0, rz, -1, -1);
            rt = ir_chain(&f, rt, ir_node(&f, "IF", "-", "-", -1, 0, eq, thenr, -1));
        }
        for (k = 0; k < DC_NT[i]; k++) {
            int tisym = ir_sym(&f, DC_T[i][k], "ptr(char)");
            int eq = ir_node(&f, "ICMP", "EQ", "int", -1, 0, dyn, tisym, -1);
            int robj;

            if (DC_SRC[i] && l_dc_needs_owner(S, DC_SRC[i], DC_TGT[i], DC_K[i][k])) {
                int full = ir_dc_owner(&f, S, obj, DC_SRC[i], DC_K[i][k], DC_TGT[i]);

                if (IR_FAILED) {
                    ir_fn_abort(&f);
                    return;
                }
                robj = ir_node(&f, "RETURN", "-", "-", -1, 0, full, -1, -1);
            } else {
                robj = ir_node(&f, "RETURN", "-", "-", -1, 0, obj, -1, -1);
            }
            rt = ir_chain(&f, rt, ir_node(&f, "IF", "-", "-", -1, 0, eq, robj, -1));
        }
        {
            int rz = ir_const(&f, 0);
            rt = ir_chain(&f, rt, ir_node(&f, "RETURN", "-", "-", -1, 0, rz, -1, -1));
        }
        if (IR_FAILED) {
            ir_fn_abort(&f);
            return;
        }
        f.root = rt < 0 ? ir_empty_seq(&f) : rt;
        ir_fn_close(&f);
    }
}

void ir_emit_ctors(Sema *S, Node *cd, Scope *root) {
    ClassInfo *ci = sema_find_class(S, cd->s2 ? cd->s2 : cd->s);
    (void)S;
    if (!ci) {
        return;
    }
    if (IR_FAILED) {
        return;
    }
    for (Node *ct = ci->ctors; ct && !IR_FAILED; ct = ct->next) {
        IrFn f;
        FnState fs;
        int rt;

        if (!ct->b || ct->deleted) {
            continue;
        }
        /* X1-T2-a：虚类的 ctor 照常发射——ir_ctor_vset 在初始化清单后追赋槽序 */
        ir_fn_open(&f, root, l_ctor_fname(ci->key, ct), ctype_void());
        ir_fn_param(&f, "this_", ctype_ptr(ctype_class(ci->key, 0)));
        for (Node *p = ct->items; p; p = p->next) {
            ir_fn_param(&f, p->s, p->ty);
        }
        f.lc.cls = ci->key;
        f.ret_void = 1;
        fs.fn_dtors = NULL;
        fs.dtors_so_far = NULL;
        f.lc.fs = &fs;
        rt = ir_prelude(&f, l_body_first(ct->b));
        /* 规范化初始化清单：X1-T1 收位 0 基类构造链（Base_ctor((Base*)this_, 实参…)
         * 零调整上转，C 文本同形）+ 标量成员步骤（this_->m = 实参），与 init_step_text 同序 */
        for (Node *st = ct->init_plan; st && !IR_FAILED; st = st->next) {
            int lhs, val = -1;
            if (st->f1 == SP_BASE) {
                int bargs[IR_MAXARGS];
                int bn = 0, bcallee;

                /* X1-T2-b-1：位 i>0 基 = `&this_->__base<i>`（MEMBER，无 CONV）；
                 * 位 0 仍是下面的 cast 形（CONV NONE 包裹）。 */
                if (!ir_gate_ctor_args(&f, st->items, st->sig)) {
                    ir_gate_fail();
                    break;
                }
                /* 首实参 = (struct Base*)this_：CONV NONE 包裹（镜像 C 文本显式上转）——
                   裸 LOCAL 会让消费端走 fast 直 ADDI，与 legacy 的 cast-arg 慢路径
                   staging 差一序（test31 红锁实证）；NONE 直通不产生指令。 */
                if (st->num == 0) {
                    if (sema_vroot_head(S, ci)) {
                        bargs[bn++] = ir_subobj(&f, ir_this(&f), ci->key, st->s2);
                    } else {
                        bargs[bn++] = ir_node(&f, "CONV", "NONE",
                            lo_printf("ptr(%s)", ir_type_tok(ctype_class(st->s2, 0))), -1, 0,
                            ir_this(&f), -1, -1);
                    }
                } else {
                    bargs[bn++] = ir_subobj(&f, ir_this(&f), ci->key, st->s2);
                }
                for (Node *a = st->items, *pp = st->sig ? st->sig->items : NULL; a;
                    a = a->next, pp = pp ? pp->next : NULL) {
                    if (bn >= IR_MAXARGS) {
                        ir_fail("构造实参数超限");
                        break;
                    }
                    bargs[bn++] = ir_value_arg(&f, a, pp);
                }
                if (IR_FAILED) {
                    break;
                }
                bcallee = ir_sym(&f, l_ctor_fname(st->s2, st->sig), "ptr(void)");
                rt = ir_chain(&f, rt, ir_node(&f, "EVAL", "-", "-", -1, 0, ir_call_node(&f, "void", bcallee, bargs, bn), -1, -1));
                continue;
            }
            if (st->f1 == SP_MEMBER) {
                /* W3.3：类类型成员构造（声明序）——M_ctor(&this_->m, 实参…); */
                CType *mty = ir_member_type(ci->key, st->s);
                ClassInfo *mi = (mty && type_kind(mty) == TY_STRUCT)
                    ? sema_find_class(GS, ctype_name(mty))
                    : NULL;
                int margs[IR_MAXARGS];
                int mn = 0, mcallee, moff, mid;

                if (!mi) {
                    ir_fail("成员或基类子对象初始化");
                    break;
                }
                if (!ir_gate_ctor_args(&f, st->items, st->sig)) {
                    ir_gate_fail();
                    break;
                }
                moff = ir_member_offset(ci->key, st->s);
                {
                    IrVal mv = ir_member_raw(&f, ir_this(&f), ctype_class(mi->key, 0), moff);

                    if (IR_FAILED || mv.id < 0) {
                        break;
                    }
                    mid = mv.id;
                }
                margs[mn++] = mid;
                for (Node *a = st->items, *pp = st->sig ? st->sig->items : NULL; a;
                    a = a->next, pp = pp ? pp->next : NULL) {
                    if (mn >= IR_MAXARGS) {
                        ir_fail("构造实参数超限");
                        break;
                    }
                    margs[mn++] = ir_value_arg(&f, a, pp);
                }
                if (IR_FAILED) {
                    break;
                }
                mcallee = ir_sym(&f, l_ctor_fname(st->s2, st->sig), "ptr(void)");
                rt = ir_chain(&f, rt, ir_node(&f, "EVAL", "-", "-", -1, 0, ir_call_node(&f, "void", mcallee, margs, mn), -1, -1));
                continue;
            }
            if (st->f1 != SP_SCALAR) {
                ir_fail("成员或基类子对象初始化");
            }
            for (Node *a = st->items; a && !IR_FAILED; a = a->next) {
                if (!ir_gate_assign_member(&f, ir_member_type(ci->key, st->s), a)) {
                    ir_gate_fail();
                    break;
                }
            }
            if (IR_FAILED) {
                break;
            }
            lhs = ir_this_member(&f, ci->key, st->s);
            for (Node *a = st->items; a; a = a->next) {
                val = ir_val(&f, a);
            }
            rt = ir_chain(&f, rt, ir_node(&f, "STORE", "-", "-", -1, 0, lhs, val, -1));
        }
        if (ci->nvslots > 0) {
            rt = ir_ctor_vset(&f, S, cd, ci, rt);
        }
        rt = ir_stmts(&f, rt, l_body_first(ct->b), 0);
        ir_emit_dtors(&f, &rt, L_DTOR_SCOPE, NULL); /* l_emit_ctors：用户体之后恒发本层析构 */
        if (IR_FAILED) {
            ir_fn_abort(&f);
            return;
        }
        f.root = rt < 0 ? ir_empty_seq(&f) : rt;
        ir_fn_close(&f);
    }
    if (!IR_FAILED && ci->dtor) {
        ir_emit_dtor_fn(S, cd, root, ci);
    }
}

void ir_emit_free_funcs(Sema *S, Scope *root) {
    if (IR_FAILED) {
        return;
    }
    for (int i = 0; i < S->nfuncs && !IR_FAILED; i++) {
        Node *fn = S->funcs[i];
        IrFn f;
        FnState fs;

        if (!fn->b) {
            continue;
        }
        ir_fn_open(&f, root, fn->mname ? fn->mname : fn->s, fn->ty);
        for (Node *p = fn->items; p; p = p->next) {
            ir_fn_param(&f, p->s, p->ty);
        }
        f.lc.method = fn;
        fs.fn_dtors = fn->fn_dtors;
        fs.dtors_so_far = NULL;
        f.lc.fs = &fs;
        ir_fn_finish(&f, l_body_first(fn->b), 0, fn->b);
    }
}

/* main「先降后发」（X1-T2-a）：建 main 的树期间收齐本 TU 的全部 __dc_N 注册（方法 / ctor /
 * 自由函数 / main 里的 dynamic_cast 站点），helper FUNC 在 main 文本之前发出——镜像降级 C 的
 * build_main → l_dc_flush → emit(main)：helper 在自由函数段之后、main 之前。 */
void ir_emit_main(Sema *S, Node *tu, Scope *root) {
    IrFn f;
    FnState fs;

    if (!tu->main_body || IR_FAILED) {
        return;
    }
    ir_fn_open(&f, root, "main", ctype_int(0));
    f.lc.terminate = 1;
    fs.fn_dtors = S->main_dtors;
    fs.dtors_so_far = NULL;
    f.lc.fs = &fs;
    if (ir_fn_build(&f, l_body_first(tu->main_body), 0, tu->main_body)) {
        ir_dc_flush(S, root);
        ir_fn_close(&f);
    }
}
