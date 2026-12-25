/* ctx.h —— SPLIT-CC ctx 子系统：编译器显式上下文与统一诊断入口（SPLIT-1 前置片）。
 *
 * 从 cc/cc.c 顶部抽出 CompileCtx/CX/cx_errorf/err_gate，独立文件可由标准锁逐文件编译，
 * 供后续 lex/pp 等模块共用；语义与抽出前逐字节等价（无新增状态/无行为变化）。 */
#ifndef TRIRV_CTX_H
#define TRIRV_CTX_H

#include "arena.h"
#include "diag_kernel.h"
#include "type.h"

struct AsmState;
struct LexState;
struct PpState;
struct SymState;
struct CgState;
struct LinkState;

/* 显式上下文：聚合各模块状态的指针，并持有持久 Arena、函数级临时 Arena、类型上下文、
 * 错误计数与诊断缓冲。模块实例是单层的——模块内部引用写 ASM.X / LEX.X / PP.X / SYM.X /
 * CG.X / LINK.X，不经过这里；各模块状态的具体类型在各自代码段顶部定义（那里成员类型才齐），
 * 这里只需要前向声明的结构体标记。 */
typedef struct {
    struct AsmState *relax; /* 汇编弛豫与输出格式 */
    struct LexState *lex; /* 词法 */
    struct PpState *pp; /* 预处理 */
    struct SymState *sym; /* 符号与类型 */
    struct CgState *cg; /* 代码生成 */
    struct LinkState *link; /* 最终编码 */
    Arena *perm; /* 持久 Arena（Node 负载等全文件存活的对象） */
    Arena *fn_tmp; /* 函数级临时 Arena（尚未引入：恒 0） */
    TypeCtx *types; /* 类型上下文（原 TYPE_CTX；main 里 type_ctx_new 赋值） */
    DiagState diag; /* W5.2-5/B5：共享诊断状态（错误计数/上限/级联抑制） */
    char *diag_buf; /* 诊断缓冲：S4 不分配（cx_errorf 直接打印） */
} CompileCtx;

extern CompileCtx CX;

/* S4（M2-2）：统一诊断出口。消息原样打印（调用方的格式串自带 "L%d: error: " 等前缀，与此前
 * 逐一 fprintf 时逐字节相同）；计入 CX.diag.count，到上限温和中止。同一条语句/声明只报第一条：
 * 出错后 CX.diag.bad 置位，其后的诊断视为级联丢弃，由语句循环 / 顶层循环丢弃本条（没自然收尾才
 * 同步到边界）。不分配诊断缓冲，不用 setjmp。 */
void cx_errorf(const char *fmt, ...);

/* 出过诊断的编译到此为止：不进下一阶段、不留产物。前端结束（S4）与代码生成期（M2-3a B2）同一个闸门。 */
void err_gate(void);

#endif /* TRIRV_CTX_H */
