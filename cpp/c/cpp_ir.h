/* cpp_ir.h —— X1 的 C++ 前端 → Typed-HIR 模块文本生产者：内部接口（M4 领地，RFC-M4-02）。
 *
 * 只在 TRV_CPP_IR=1 时由 tricpp.c 调用（入口 cpp_ir_emit，缺省仍走降级 C 文本）。三个文件：
 *   cpp_ir_emit.c   模块级：类型 token、STRUCT/STR/GLOB、函数序、文本输出、入口
 *   cpp_ir_stmt.c   函数帧（形参/槽）与语句
 *   cpp_ir_expr.c   表达式与调用
 * 与 cpp_lower_* 共用同一套 Node/Sema 注记和作用域机制，逐条镜像 l_expr / l_call / l_stmt1
 * 的决策与求值序，只是把 C 文本换成 HIR 节点；文本契约见 cc/hir.h「X1 HIR 1 模块文本契约」。
 * 两轨的最终 .trv 必须逐字节相同（tests/cpp_ir_dual.py）。越界形态一律 ir_fail
 * （非零退出、不写任何产物），不静默回退（G-NOT-VACUOUS）。 */
#ifndef CPP_IR_H
#define CPP_IR_H

#include "cpp_lower.h"

enum { IR_MAXPARAMS = 32,
    IR_MAXSLOTS = 96,
    IR_MAXARGS = 16 };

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
    CType *ty;
} IrVal;

typedef struct {
    const char *name; /* 降级名（mangled / <Cls>_ctor / main） */
    CType *ret; /* 返回类型（C++ 视图；引用按指针降级） */
    int ret_void;
    int nparams;
    const char *pnames[IR_MAXPARAMS];
    int nslots;
    IrSlot slots[IR_MAXSLOTS];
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
void ir_emit_line(const char *fmt, ...); /* 往模块文本追加一行 */

/* ---- cpp_ir_stmt.c ---- */
int ir_node(IrFn *f, const char *op, const char *sub, const char *ty, int slot,
    long long val, int a, int b, int c);
int ir_sym(IrFn *f, const char *name, const char *ty);
int ir_call_node(IrFn *f, const char *retty, int callee, const int *args, int nargs);
int ir_chain(IrFn *f, int prev, int cur); /* 语句链：任一端为空取另一端；否则 SEQ(prev, cur) */
void ir_fn_open(IrFn *f, Scope *root, const char *name, CType *ret);
void ir_fn_param(IrFn *f, const char *name, CType *ty);
int ir_new_slot(IrFn *f, const char *name, CType *ty);
int ir_find_slot(IrFn *f, const char *name); /* 最新声明优先；-1 = 不是本函数的局部 */
int ir_stmts(IrFn *f, int root, Node *body, int is_const); /* 把语句逐条接到 root 之后；空 = -1 */
int ir_use(IrFn *f, IrVal *v); /* 这个出现处的节点号（惰性 LOCAL 此刻才建） */
int ir_value(IrFn *f, IrVal *v); /* 取右值：ADDR / DEREF 包 LOAD，其余原样 */
/* 函数序与 lower_tu_run 的输出序一致 */
void ir_emit_methods(Sema *S, Node *cd, Scope *root);
void ir_emit_ctors(Sema *S, Node *cd, Scope *root);
void ir_emit_free_funcs(Sema *S, Scope *root);
void ir_emit_main(Sema *S, Node *tu, Scope *root);
extern int IR_FNS; /* 已写出的函数数（ir_fn_close 累加） */
extern int IR_NODES; /* 已写出的 HIR 节点数 */

/* ---- cpp_ir_expr.c ---- */
IrVal ir_expr(IrFn *f, Node *e, int want_ref);
IrVal ir_call(IrFn *f, Node *e, int want_ref);
int ir_addr(IrFn *f, IrVal *v); /* 左值的地址节点；右值 = ir_fail */
int ir_this_member(IrFn *f, const char *owner, const char *mem); /* this_->mem 的地址节点 */

#endif /* CPP_IR_H */
