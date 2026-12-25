/* cpp_ir.h —— X1 的 C++ 前端 → Typed-HIR 模块文本生产者：内部接口（M4 领地，RFC-M4-02）。
 *
 * W3.7a X2 默认直出：tricpp.c 默认（及显式 TRV_CPP_IR=1）调用 cpp_ir_emit；
 * 旧 TRV_CPP_IR=0 / --text 已退役并明确报错（ADR adr-no-exceptions-single-hir.md）。四个文件：
 *   cpp_ir_emit.c   模块级：类型 token、STRUCT/STR/GLOB、函数序、文本输出、入口
 *   cpp_ir_stmt.c   函数帧（形参/槽）与语句
 *   cpp_ir_expr.c   表达式与调用
 *   cpp_ir_gate.c   准入门禁：C 前端 HIR 路径准入选件（hir_tree_ok 一族）的镜像，只判定不建节点；
 *                   每条会产出 C 语句的位置先过门禁——C 前端会回退旧路径的形状在这里拒收
 * 与共享 Node/Sema 注记/作用域机制相连，按单轨 Typed-HIR 生产模块文本；
 * 文本契约见 cc/hir.h「X1 HIR 1 模块文本契约」。历史 C 文本路径已退役
 * （ADR adr-no-exceptions-single-hir.md）。越界形态一律 ir_fail
 * （非零退出、不写任何产物），不静默回退（G-NOT-VACUOUS）。
 * 节点号 = 树的后序（子节点先于父节点建立）：每个节点都在它的子树之后建。 */
#ifndef CPP_IR_H
#define CPP_IR_H

#include "cpp_lower.h"

enum { IR_MAXPARAMS = 32,
    IR_MAXSLOTS = 96,
    IR_MAXARGS = 64,
    IR_MAXFRAMES = 96 };

typedef struct {
    const char *op; /* CONST / LOCAL / MEMBER / … */
    const char *sub; /* "-" / "ADD" / "1" … */
    const char *ty; /* 类型 token；语句节点为 "-" */
    const char *name; /* SYM 的符号名；其余 "-" */
    int slot; /* LOCAL/FRAME 的槽号、MEMBER 的成员偏移；其余 -1 */
    long long val; /* CONST 的值、SYM 的加数 */
    int a, b, c; /* 子节点号；-1 = 无 */
    int nargs; /* CALL 的实参个数；非 CALL 为 -1 */
    int args[IR_MAXARGS]; /* CALL 的实参节点号 */
} IrNode;

typedef struct {
    CType *ty;
    const char *name;
    int frame; /* 声明所在的作用域帧（ir_find_slot 只认当前帧的祖先链上的槽） */
} IrSlot;

/* 节点作为 C 左值/右值的形态（镜像 C 前端 hir_tree_lower 的地址节点约定）： */
enum {
    IRV_RVAL = 0, /* 右值节点（CONST / BIN / CALL / LOAD …） */
    IRV_LOCAL = 1, /* 标量局部或形参的 LOCAL 节点：值就是它本身；取址 = FRAME(槽)；赋值目标 = 它本身。
                        节点惰性创建（id<0，slot 记槽号）：ir_use / ir_value 才建，取址不建 */
    IRV_ADDR = 2, /* 地址形态的左值节点（MEMBER / SYM）：值 = LOAD(节点)；取址与赋值目标 = 它本身 */
    IRV_DEREF = 3 /* 指针值节点表示的左值 *p：值 = LOAD(节点)；取址与赋值目标 = 它本身（STORE sub=1） */
};

typedef struct {
    int id;
    int lv;
    int slot;
    CType *ty; /* 降级 C 里的类型（字面量恒 int；引用已按指针降级） */
} IrVal;

typedef struct {
    const char *name; /* 降级名（mangled / <Cls>_ctor / main） */
    CType *ret; /* 返回类型（C++ 视图；引用按指针降级） */
    int ret_void;
    int nparams;
    const char *pnames[IR_MAXPARAMS];
    int nslots;
    IrSlot slots[IR_MAXSLOTS];
    int fr_parent[IR_MAXFRAMES]; /* 作用域帧的父帧；-1 = 函数帧 */
    int nfr, fr_cur; /* 帧数、当前帧 */
    IrNode *nd;
    int n, cap;
    int root; /* 语句链根节点号 */
    LowerCtx lc;
} IrFn;

/* ---- cpp_ir_emit.c ---- */
void ir_fail(const char *what); /* 形状不在本批范围：记下原因、置位 IR_FAILED（调用处随即返回；入口不写产物） */
extern int IR_FAILED; /* 毒化标志：置位后 ir_* 的入口一律返回 -1，不再建节点 */
void ir_bug(const char *what); /* 注记缺失 = 编译器自身缺陷 */
const char *ir_type_tok(CType *ty); /* CType → 类型 token；引用按指针降级 */
int ir_type_size(CType *ty); /* tryte 尺寸 */
int ir_type_align(CType *ty); /* 自然对齐（tryte） */
CType *ir_member_type(const char *ckey, const char *mem); /* 找不到 = NULL */
int ir_member_offset(const char *ckey, const char *mem); /* C 结构体布局里的偏移 */
int ir_base_off(ClassInfo *ci, int i); /* 基 i 子对象在类 ci 的 C 结构体里的偏移 */
int ir_subobj(IrFn *f, int base, const char *from, const char *to);
/* 对象地址 → 基类子对象地址节点 */
int ir_path_subobj(IrFn *f, int base, const char *from, const int *path, int n); /* 同上，基路径由调用方给（附加虚表挂点；不省略零偏移跳） */
int ir_member_base(IrFn *f, int base, const char *from, const char *to); /* 成员访问的基址：非零跳逐跳 MEMBER，零调整包 CONV NONE */
const char *ir_upcast_to(const char *from, const int *path, int n); /* 上转型注记的目标类键 */
int ir_addr_arg(IrFn *f, Node *a, IrVal *v); /* 取地址语境：带基路径注记的节点取值不再取地址 */
int ir_value_arg(IrFn *f, Node *a, Node *pp); /* ctor / new 的值位实参：引用形参收左值对象取地址 */
int ir_root_base(IrFn *f, int base, const char *cls, const char *root); /* 虚根头字段访问的基址（X1-T2-b-1） */
void ir_emit_line(const char *fmt, ...); /* 往模块文本追加一行 */

/* ---- cpp_ir_stmt.c ---- */
int ir_node(IrFn *f, const char *op, const char *sub, const char *ty, int slot,
    long long val, int a, int b, int c);
int ir_sym(IrFn *f, const char *name, const char *ty);
int ir_call_node(IrFn *f, const char *retty, int callee, const int *args, int nargs);
int ir_call_node_ind(IrFn *f, const char *retty, int callee, const int *args, int nargs);
int ir_ctor_vset(IrFn *f, Sema *S, Node *cd, ClassInfo *ci, int rt);
IrVal ir_member_raw(IrFn *f, int base, CType *mty, int off);
int ir_store(IrFn *f, IrVal *lhs, int rhs);
void ir_dc_flush(Sema *S, Scope *root);
void ir_dc_reset(void);
/* kcs = 逐 ti 的类键；src / tgt = dynamic_cast 的源静态类 / 目标类键（owner 形；可空） */
void ir_dc_add(const char *hname, const char *tis[], const char *kcs[], int nt,
    const char *src, const char *tgt);
int ir_dc_next_seq(void);
void ir_emit_thunks(Sema *S, Node *cd, Scope *root); /* 附加虚表的 thunk：逐类方法之后（X1-T2-b-2a） */

int ir_chain(IrFn *f, int prev, int cur); /* 语句链：任一端为空取另一端；否则 SEQ(prev, cur) */
int ir_const(IrFn *f, long long v); /* int 常量节点 */
void ir_fn_open(IrFn *f, Scope *root, const char *name, CType *ret);
void ir_fn_param(IrFn *f, const char *name, CType *ty);
int ir_new_slot(IrFn *f, const char *name, CType *ty); /* 登记在当前作用域帧 */
int ir_find_slot(IrFn *f, const char *name); /* 当前帧可见的最新声明；-1 = 不是本函数的局部 */
int ir_stmts(IrFn *f, int root, Node *body, int is_const); /* 把语句逐条接到 root 之后；空 = -1 */
int ir_expr_stmt(IrFn *f, Node *e); /* 表达式按语句位置降低：赋值 = STORE、++/-- = EVAL(sub)、其余 EVAL(值) */
int ir_use(IrFn *f, IrVal *v); /* 这个出现处的节点号（惰性 LOCAL 此刻才建） */
int ir_value(IrFn *f, IrVal *v); /* 取右值：ADDR / DEREF 包 LOAD，其余原样 */
int ir_is_const(IrFn *f, int id); /* 节点是 CONST */
CType *ir_decl_ty(CType *ty); /* 引用在降级 C 里是指针槽 */
/* 函数序与前端输出序一致（单轨 HIR） */
void ir_emit_methods(Sema *S, Node *cd, Scope *root);
void ir_emit_ctors(Sema *S, Node *cd, Scope *root);
void ir_emit_free_funcs(Sema *S, Scope *root);
void ir_emit_main(Sema *S, Node *tu, Scope *root); /* 「先降后发」：main 建树 → __dc_N helper → main 文本 */
extern int IR_FNS; /* 已写出的函数数（ir_fn_close 累加） */
extern int IR_NODES; /* 已写出的 HIR 节点数 */

/* ---- cpp_ir_expr.c ---- */
IrVal ir_expr(IrFn *f, Node *e, int want_ref);
IrVal ir_call(IrFn *f, Node *e, int want_ref);
int ir_addr(IrFn *f, IrVal *v); /* 左值的地址节点；右值 = ir_fail */
int ir_this(IrFn *f); /* this_ 的地址节点（FRAME） */
int ir_this_member(IrFn *f, const char *owner, const char *mem); /* this_->mem 的地址节点 */
int ir_alloc_call(IrFn *f, const char *ckey); /* new 的分配调用：__tri_new(sizeof(struct X)) */
const char *ir_conv_kind(CType *from, CType *to); /* hir_conv_classify(源, 目标, H_CTX_CAST) 的同判据 */

/* ---- cpp_ir_gate.c：C 前端 HIR 路径准入门禁的镜像（只判定，不建节点；0 = 拒收，理由见 ir_gate_why）---- */
int ir_gate_expr(IrFn *f, Node *e); /* 值语境表达式树（hir_expr_tree）：也是 if/while/for/switch 条件的判据 */
int ir_gate_addr(IrFn *f, Node *o); /* 取地址 &(o) */
int ir_gate_call(IrFn *f, Node *e); /* 调用（hir_call_fast_ok） */
int ir_gate_args(IrFn *f, Node *items); /* 调用实参链，按 sema 的绑定方式 */
int ir_gate_call_shape(IrFn *f, int nfixed, Node *items); /* 生产者自拼的调用：实参个数在寄存器窗口内 */
int ir_gate_ctor_args(IrFn *f, Node *items, Node *sig); /* ctor / new 实参链准入门禁（按形参判取地址语境） */
int ir_gate_assign(IrFn *f, Node *lhs, Node *rhs, const char *op); /* 赋值语句；op = 复合算符或 NULL */
int ir_gate_assign_local(IrFn *f, const char *store, CType *lty, Node *rhs); /* 两步声明 / 临时量的 x = expr */
int ir_gate_assign_member(IrFn *f, CType *mty, Node *rhs); /* 构造函数初始化清单的 this_->m = 实参 */
int ir_gate_incdec(IrFn *f, Node *lhs); /* 语句位置的 ++/-- */
int ir_gate_decl(IrFn *f, CType *dty, Node *init); /* 声明语句；init = NULL 表示无初值 */
int ir_gate_refdecl(IrFn *f, CType *dty, Node *init); /* 引用声明 T *r = … */
int ir_gate_newdecl(IrFn *f, Node *nw); /* 指针 + new 的声明 */
int ir_gate_return(IrFn *f, Node *e, int by_addr); /* return；by_addr = return &(表达式) */
int ir_gate_ref_value(IrFn *f, Node *e); /* 引用返回的源：引用变量本体按指针值放行（g_value=LVK_DEREF） */
int ir_gate_cond(IrFn *f, Node *e); /* if / while / for / switch 的条件（含装载器 T9） */
int ir_gate_expr_stmt(IrFn *f, Node *e); /* 表达式语句 / for 的步骤 */
int ir_gate_case(IrFn *f, long long cv); /* case 标签常量 */
const char *ir_gate_why(void); /* 最近一次拒收的理由 */
void ir_gate_fail(void); /* ir_fail（「C 前端对降级 C 回退旧路径——<理由>」） */

#endif /* CPP_IR_H */
