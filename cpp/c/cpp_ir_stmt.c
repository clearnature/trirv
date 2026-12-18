/* cpp_ir_stmt.c —— X1 生产者：函数帧与语句（M4 领地，RFC-M4-02）。
 *
 * 上下文搭法镜像 emit_methods / l_emit_ctors / emit_free_funcs / build_main（cpp_lower_tu.c、
 * cpp_lower_ctor.c），语句形态镜像 l_stmts / l_stmt1 / l_ret_stmt（cpp_lower_stmt.c）——
 * 也就是 C 前端解析降级 C 之后得到的 HIR：
 *   声明无初值   → 空 SEQ（声明在 C 路径里是空语句）
 *   声明带初值   → STORE(a=LOCAL, b=初值, c=同一个 LOCAL)；初值含调用时拆两步（空 SEQ + 赋值）
 *   构造语句     → EVAL(CALL(ctor, FRAME(槽), 实参…))，存储已由前导提升
 *   表达式语句   → 赋值：STORE 即语句；其余：EVAL(值)
 *   return       → RETURN(值 | 空)；引用返回取地址形态
 *   if           → IF(条件, 则链, 否链)；体是子作用域里的语句链
 * 语句链左深：SEQ(prev, cur)，首条语句就是链根；空链 = SEQ(NULL, NULL)。
 * 帧槽顺序 = 形参 → 提升的 RAII 存储（按存储名排序）→ 普通局部（声明出现序），与降级 C
 * 的声明序一致。 */
#include "cpp_ir.h"
#include <stdlib.h>
#include <string.h>

static int ir_stmt_one(IrFn *f, Node *s, int is_const);
static int ir_body(IrFn *f, Node *s, int is_const);

/* 表达式的值节点（值语境；引用变量读 (*r)、成员/全局读 LOAD） */
static int ir_val(IrFn *f, Node *e) {
    IrVal v = ir_expr(f, e, 0);
    return ir_value(f, &v);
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

int ir_sym(IrFn *f, const char *name, const char *ty) {
    int id = ir_node(f, "SYM", "-", ty, -1, 0, -1, -1, -1);
    f->nd[id].name = name;
    return id;
}

int ir_call_node(IrFn *f, const char *retty, int callee, const int *args, int nargs) {
    int id = ir_node(f, "CALL", "-", retty, -1, 0, callee, -1, -1);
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

/* 引用在降级 C 里是指针槽 */
static CType *ir_decl_ty(CType *ty) {
    return (ty && ctype_is_ref(ty)) ? ctype_ptr(ctype_pointee(ty)) : ty;
}

void ir_fn_open(IrFn *f, Scope *root, const char *name, CType *ret) {
    memset(f, 0, sizeof *f);
    int k = ret ? type_kind(ret) : TY_VOID;

    f->name = name;
    f->ret = ret;
    f->ret_void = k == TY_VOID;
    if (k == TY_STRUCT || k == TY_UNION) {
        ir_fail("按值返回的类类型");
    }
    f->lc.sc = sema_scope_new(root);
    f->lc.eh_flag = GS->eh_flag;
    f->lc.store = l_store_child(NULL);
    f->lc.dtors = l_dtor_child(NULL);
}

void ir_fn_param(IrFn *f, const char *name, CType *ty) {
    CType *dty = ir_decl_ty(ty);
    int k = dty ? type_kind(dty) : TY_INT;

    if (f->nparams >= IR_MAXPARAMS || !name) {
        ir_fail("形参数超限或无名形参");
        return;
    }
    if (k == TY_STRUCT || k == TY_UNION) {
        /* 按值传递的类类型：C 前端对含它的函数走旧代码生成（X1 的回退族，T0c 收口），
         * 直出路径一律走 HIR 发射——两轨产物必然不同，这里必须拒，不能接。 */
        ir_fail("按值传递的类类型形参");
        return;
    }
    if (k == TY_CHAR || k == TY_BOOL) {
        ir_fail("char / bool 槽");
        return;
    }
    sema_sc_declare(f->lc.sc, name, ty);
    f->pnames[f->nparams++] = name;
    ir_new_slot(f, name, dty);
}

int ir_new_slot(IrFn *f, const char *name, CType *ty) {
    int k = ty ? type_kind(ty) : TY_INT;

    if (f->nslots >= IR_MAXSLOTS) {
        ir_fail("帧槽数超限");
        return -1;
    }
    if (k == TY_CHAR || k == TY_BOOL) {
        ir_fail("char / bool 槽");
        return -1;
    }
    f->slots[f->nslots].ty = ty;
    f->slots[f->nslots].name = name;
    return f->nslots++;
}

int ir_find_slot(IrFn *f, const char *name) {
    for (int i = f->nslots - 1; i >= 0; i--) {
        if (!strcmp(f->slots[i].name, name)) {
            return i;
        }
    }
    return -1;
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

/* 前导：RAII 存储提升（l_ctor_prelude 负责命名与排序；声明串丢弃，声明在 C 路径里是空语句）。 */
static int ir_prelude(IrFn *f, Node *body) {
    const char **vars, **cls;
    int n, root = -1;

    l_ctor_prelude(body);
    n = l_ctor_prelude_table(&vars, &cls);
    for (int i = 0; i < n; i++) {
        ClassInfo *ci = sema_find_class(GS, cls[i]);
        if (!ci) {
            ir_bug("提升对象的类未登记");
        }
        if (ci->dtor) {
            ir_fail("带析构的对象");
        }
        ir_new_slot(f, vars[i], ctype_class(ci->key, 0));
        root = ir_chain(f, root, ir_node(f, "SEQ", "-", "-", -1, 0, -1, -1, -1));
    }
    return root;
}

int ir_stmts(IrFn *f, int root, Node *body, int is_const) {
    for (Node *s = body; s; s = s->next) { /* 逐条并入：链节点的建立序 = 语句序 */
        root = ir_chain(f, root, ir_stmt_one(f, s, is_const));
    }
    return root;
}

/* 块 / 单语句体：子作用域（存储名链与析构链各下一层，镜像 l_body_scope）。 */
static int ir_body(IrFn *f, Node *s, int is_const) {
    LStore *st = f->lc.store;
    LDtor *dt = f->lc.dtors;
    int root;

    if (s->k == NK_BLOCK) {
        return ir_stmts(f, -1, s->items, is_const);
    }
    f->lc.store = l_store_child(st);
    f->lc.dtors = l_dtor_child(dt);
    root = ir_stmt_one(f, s, is_const);
    if (l_scope_dtors(&f->lc)[0]) {
        ir_fail("作用域退出时的析构");
    }
    f->lc.store = st;
    f->lc.dtors = dt;
    return root;
}

static int ir_stmt_one(IrFn *f, Node *s, int is_const) {
    LowerCtx *c = &f->lc;

    if (IR_FAILED) {
        return -1;
    }
    if (s->hoists) {
        ir_fail("物化临时量");
        return -1;
    }
    switch (s->k) {
    case NK_VARDECL: {
        CType *dty;
        int slot, lhs, val;
        IrVal rhs;

        sema_sc_declare(c->sc, s->s, s->ty); /* 与 l_stmt1 同：先登记再发射 */
        dty = ir_decl_ty(s->ty);
        slot = ir_new_slot(f, s->s, dty);
        if (!s->a) {
            return ir_node(f, "SEQ", "-", "-", -1, 0, -1, -1, -1);
        }
        if (s->ty && ctype_is_ref(s->ty)) {
            lhs = ir_node(f, "LOCAL", "-", ir_type_tok(dty), slot, 0, -1, -1, -1);
            if (s->a->sty && ctype_is_ref(s->a->sty)) {
                rhs = ir_expr(f, s->a, 1);
            } else {
                IrVal av = ir_expr(f, s->a, 0);
                rhs.id = ir_addr(f, &av);
            }
            return ir_node(f, "STORE", "-", "-", -1, 0, lhs, rhs.id, lhs);
        }
        if (type_kind(dty) == TY_PTR && s->a->k == NK_NEW) {
            ir_fail("new");
            return -1;
        }
        if (l_has_call(s->a)) { /* 两步：T x; x = expr; */
            int empty = ir_node(f, "SEQ", "-", "-", -1, 0, -1, -1, -1);
            lhs = ir_node(f, "LOCAL", "-", ir_type_tok(dty), slot, 0, -1, -1, -1);
            val = ir_val(f, s->a);
            return ir_chain(f, empty, ir_node(f, "STORE", "-", "-", -1, 0, lhs, val, -1));
        }
        lhs = ir_node(f, "LOCAL", "-", ir_type_tok(dty), slot, 0, -1, -1, -1);
        val = ir_val(f, s->a);
        return ir_node(f, "STORE", "-", "-", -1, 0, lhs, val, lhs);
    }
    case NK_CTORSTMT: {
        ClassInfo *ci = sema_find_class(GS, s->s);
        const char *store = s->mname ? s->mname : s->s2;
        int args[IR_MAXARGS];
        int nargs = 0, slot, callee;

        l_store_declare(c, s->s2, store);
        if (ci && ci->dtor) {
            ir_fail("带析构的对象");
            return -1;
        }
        slot = ir_find_slot(f, store);
        if (slot < 0) {
            ir_fail("未提升的构造语句");
            return -1;
        }
        callee = ir_sym(f, l_ctor_fname(s->s, s->sig), "ptr(void)");
        args[nargs++] = ir_node(f, "FRAME", "-", lo_printf("ptr(%s)", ir_type_tok(f->slots[slot].ty)),
            slot, 0, -1, -1, -1);
        for (Node *a = s->items; a; a = a->next) {
            if (nargs >= IR_MAXARGS) {
                ir_fail("构造实参数超限");
                return -1;
            }
            args[nargs++] = ir_val(f, a);
        }
        return ir_node(f, "EVAL", "-", "-", -1, 0,
            ir_call_node(f, "void", callee, args, nargs), -1, -1);
    }
    case NK_EXPRSTMT: {
        IrVal v = ir_expr(f, s->a, 0);
        if (s->a->k == NK_ASSIGN && !s->a->call) {
            return v.id; /* 赋值语句：STORE 即语句 */
        }
        return ir_node(f, "EVAL", "-", "-", -1, 0, ir_value(f, &v), -1, -1);
    }
    case NK_RETURN: {
        int x = -1;
        IrVal v;

        if (l_live_dtors(c)[0]) {
            ir_fail("return 前的析构");
        }
        if (!s->a) {
            x = -1;
        } else if (c->method && c->method->ty && ctype_is_ref(c->method->ty)) {
            int isref = s->a->sty && ctype_is_ref(s->a->sty);
            v = ir_expr(f, s->a, isref ? 1 : 0);
            x = isref ? ir_value(f, &v) : ir_addr(f, &v); /* 引用 = 指针值；其余 = 取地址 */
        } else {
            x = ir_val(f, s->a);
        }
        return ir_node(f, "RETURN", "-", "-", -1, 0, x, -1, -1);
    }
    case NK_IF: {
        int cond = ir_val(f, s->a); /* 条件节点先于分支节点 */
        int then = ir_body(f, s->b, is_const);
        int els = s->c ? ir_body(f, s->c, is_const) : -1;
        if (then < 0) {
            then = ir_node(f, "SEQ", "-", "-", -1, 0, -1, -1, -1);
        }
        if (s->c && els < 0) {
            els = ir_node(f, "SEQ", "-", "-", -1, 0, -1, -1, -1);
        }
        return ir_node(f, "IF", "-", "-", -1, 0, cond, then, els);
    }
    case NK_BLOCK:
        return ir_body(f, s, is_const);
    default:
        ir_fail("该语句种类");
    }
    return -1;
}

/* 越界后的函数帧：节点表直接丢弃（节点不会写出，计数不累加）。 */
static void ir_fn_abort(IrFn *f) {
    free(f->nd);
    f->nd = NULL;
    f->n = f->cap = 0;
}

/* 函数收尾：前导 + 函数体 + 尾部析构检查；返回后写出文本。 */
static void ir_fn_finish(IrFn *f, Node *body, int is_const, Node *bnode) {
    int root;
    if (IR_FAILED) {
        ir_fn_abort(f);
        return;
    }
    root = ir_prelude(f, body);
    root = ir_stmts(f, root, body, is_const);
    if (!l_ends_return(bnode) && l_scope_dtors(&f->lc)[0]) {
        ir_fail("函数尾部的析构");
    }
    if (IR_FAILED) {
        ir_fn_abort(f);
        return;
    }
    f->root = root < 0 ? ir_node(f, "SEQ", "-", "-", -1, 0, -1, -1, -1) : root;
    ir_fn_close(f);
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
        if (m->f2 == 1 && m->s2) {
            ir_fail("类外定义的特殊成员");
            return;
        }
        if (FBIT(m->f1, F_VIRTUAL)) {
            ir_fail("虚函数");
            return;
        }
        is_const = FBIT(m->f1, F_CONST) ? 1 : 0;
        ir_fn_open(&f, root, m->mname ? m->mname : m->s, m->ty);
        if (!FBIT(m->f1, F_STATIC)) {
            ir_fn_param(&f, "this_", ctype_ptr(ctype_class(ci->key, is_const)));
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
        if (ci->nvslots) {
            ir_fail("虚表");
            return;
        }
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
        /* 规范化初始化清单：本批只收标量成员步骤（this_->m = 实参），与 init_step_text 同序 */
        for (Node *st = ct->init_plan; st; st = st->next) {
            int lhs, val = -1;
            if (st->f1 != SP_SCALAR) {
                ir_fail("成员或基类子对象初始化");
            }
            lhs = ir_this_member(&f, ci->key, st->s);
            for (Node *a = st->items; a; a = a->next) {
                val = ir_val(&f, a);
            }
            rt = ir_chain(&f, rt, ir_node(&f, "STORE", "-", "-", -1, 0, lhs, val, -1));
        }
        rt = ir_stmts(&f, rt, l_body_first(ct->b), 0);
        if (l_scope_dtors(&f.lc)[0]) {
            ir_fail("构造函数尾部的析构");
        }
        if (IR_FAILED) {
            ir_fn_abort(&f);
            return;
        }
        f.root = rt < 0 ? ir_node(&f, "SEQ", "-", "-", -1, 0, -1, -1, -1) : rt;
        ir_fn_close(&f);
    }
    if (ci->dtor) {
        ir_fail("析构函数");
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
    ir_fn_finish(&f, l_body_first(tu->main_body), 0, tu->main_body);
}
