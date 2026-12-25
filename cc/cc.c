/* cc.c — TriRV 优化 C 编译器（寄存器式代码生成，纯 C 实现）
 *
 * 与 cc.py（栈式、教学型）的区别：
 *   - 局部变量优先映射到物理寄存器（s1/s2-s6），不再每次 SW/LW 到栈帧槽
 *   - 表达式用寄存器传递（gen_expr 返回寄存器号），二元运算直接 OP rd,ra,rb
 *   - 纯寄存器函数无 prologue/epilogue
 *   - 常量折叠、立即数装载优化
 * 目标：消除 cc.py 中 83% 的栈搬运指令（70 条/迭代 -> ~5 条/迭代）。
 *
 * 输出 TRV1 格式（小端），现有 trirv_vm 可直接加载。
 * 用法: ./trirv_cc <src.c> <out.trv>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>

/* W5.2-4 / B4：与 cpp/c/cpp_lexer.c 共享的词法内核（字符类/关键字/运算符/转义）。 */
#include "lex_kernel.h"
#include "diag_kernel.h"

/* P1.4b：Type ADT 以 unity include 进入 trirv_cc，保持自举单 TU。
 * 生产布局逐步改走 Type ADT；字符串路径仅作迁移 shim。
 * M1 ③（2026-12-05）：TypeCtx 接 Arena——Arena 先于类型内核并入自举单元。 */
#include "arena.c"
#include "type.c"
#include "hir.c"

/* SPLIT-CC ctx 子系统：CompileCtx/CX 与统一诊断出口（cc/ctx.c；随 unity 入口并入自举单 TU）。 */
#include "ctx.c"
static void cx_init(void);    /* 定义在 main 之前：那时各模块状态都已定义完 */

/* SPLIT-CC SPLIT-2b：ISA 前缀迁至 cc/cg/trirv_isa.h；尾段按物理连续区间原位单次 include。 */
#include "cg/trirv_isa.h"
/* ===================== lex/pp（SPLIT-CC SPLIT-1b）=====================
 * 词法/预处理器段迁至 cc/lex/lex_pp.c；unity include 保持自举单 TU。 */
#define TRV_LEX_PP_UNITY 1
#include "lex/lex_pp.c"
#undef TRV_LEX_PP_UNITY
static const char*alias_follow(const char*n);       /* 弱别名跟随（定义在 find_label 区） */

#include "cg/be_shared.h"
static SymState SYM;          /* 零初始化；非零默认值见 cx_init() */
/* RFC-M4-04 符号表函数条目访问器（定义在 HirlRec 之后；早用点靠这些原型）。 */
static char *symfn_name(int i);
static Node *symfn_ast(int i);
static HirlRec *symfn_hr(int i);
static int symfn_nparams(int i);
static int symfn_variadic(int i);
static int symfn_is_static(int i);
static Type *symfn_ret_adt(int i);
static char *symfn_rettype(int i);
static Type **symfn_ptypes_adt(int i);
static char **symfn_ptypes(int i);
static char **symfn_params(int i);
static int symfn_has_fbody(int i);
static int symfn_add_ast(Node *f, int kind);
static int symfn_add_hir(HirlRec *hr, int hr_ix);

#define TRV_FE_C_UNITY 1
#include "fe_c/fe_c.c"
#undef TRV_FE_C_UNITY

#include "cg/be_cg_types.h"
#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_cg_state.c"
#undef TRV_BE_ASM_OBJ_UNITY

#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_cg_record_emit.c"
#undef TRV_BE_ASM_OBJ_UNITY
#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_cg_eval.c"
#undef TRV_BE_ASM_OBJ_UNITY
#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_cg_hir.c"
#undef TRV_BE_ASM_OBJ_UNITY
/* ===================== X1-T0b：TRV_CPP_IR 的 Typed-HIR 模块消费者（RFC-M4-02）=====================
 * CONSUMER 侧（M3 领地）：trirv_cc --hir in.hir out.trv 读入 HIR 1 模块文本（生产者是 M4 的
 * cpp/c/cpp_ir_emit.c）。T0b 把 T0a 的单函数楔子扩为模块文本：
 *   STRUCT <tag> <is_union> <nfields> <fname>:<tytok>:<offset> ...
 *   STR <len> <hex>
 *   GLOB <name> <tytok> <size> <align> <hex>
 *   FUNC <name> <rettytok> <nparams> <variadic> <static>
 *   PARAM <i> <name>
 *   SLOT <i> <param|local> <tytok> <align> <name>
 *   NODE <id> <op> <sub> <tytok|-> <slot|-> <val> <a> <b> <c> [<name|-> [<nargs> <arg0> ...]]
 *   ROOT <id>
 *   ENDFUNC
 *   END
 * 兼容 T0a 单函数文本（无 PARAM/END、NODE 10 字段）。类型 token 可递归：void/int/char/schar/
 * uchar/bool/ptr（=int*，兼容 T0a）/ptr(<ty>)/const(<ty>)/struct(<tag>)/union(<tag>)/array(<n>,<ty>)。
 * 装载即逐函数调 hir_verify（最小真实现 T1–T5/T9/T10，见 cc/hir.c）；违规非零退出、不写产物。
 * 打印 HIRCONS fns=<n> nodes=<m> 供 tests/cpp_ir_dual.py 的防真空断言核对。
 * 自举子集：纯 ISO C、无变长数组、无二元位运算、函数 ≤500 行。 */
static int HIR_INPUT_MODE = 0;            /* 1 = 本轮是 --hir 输入模式（lower_function_now 走 gen_func_hir） */
static int HIR_STR_BASE = 0;              /* 本模块首条 STR 在合并 STRSEG 里的下标（__strh_<k> 解析用） */
static int HIR_TOTAL_NODES = 0;

#define TRV_HIR_LOADER_UNITY 1
#include "hir/hir_loader.h"
#undef TRV_HIR_LOADER_UNITY


/* ---- RFC-M4-04 符号表函数条目访问器（内部，不改 HIR/ABI 契约）---- */
static HirlRec *HIR_RECS = NULL;
static int HIR_NREC = 0, HIR_CAPREC = 0;
static HirlStr *HIR_STRS = NULL;
static int HIR_NSTR = 0, HIR_CAPSTR = 0;
static HirlStructEnt *HIR_STRUCTS = NULL;
static int HIR_NSTRUCT = 0, HIR_CAPSTRUCT = 0;

static char *symfn_name(int i){
    return (i >= 0 && i < SYM.NFN) ? SYM.FNS[i].name : NULL;
}
static Node *symfn_ast(int i){
    return (i >= 0 && i < SYM.NFN) ? SYM.FNS[i].ast : NULL;
}
static HirlRec *symfn_hr(int i){
    if(i < 0 || i >= SYM.NFN || SYM.FNS[i].kind != SYMFN_HIR) return NULL;
    if(SYM.FNS[i].hr_ix < 0 || SYM.FNS[i].hr_ix >= HIR_NREC) return NULL;
    return &HIR_RECS[SYM.FNS[i].hr_ix];
}
static int symfn_nparams(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->nparams : 0; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->nparams : 0;
}
static int symfn_variadic(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->variadic : 0; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->variadic : 0;
}
static int symfn_is_static(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->is_static : 0; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->is_static : 0;
}
static Type *symfn_ret_adt(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->ret_adt : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->ret_adt : NULL;
}
static char *symfn_rettype(int i){
    if(i < 0 || i >= SYM.NFN || SYM.FNS[i].kind == SYMFN_HIR) return NULL;
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->rettype : NULL;
}
static Type **symfn_ptypes_adt(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->ptys : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->ptypes_adt : NULL;
}
static char **symfn_ptypes(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->ptypes : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->ptypes : NULL;
}
static char **symfn_params(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return NULL;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr ? hr->pnames : NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx ? SYM.FNS[i].ast->fx->params : NULL;
}
static int symfn_has_fbody(int i){
    HirlRec *hr;
    if(i < 0 || i >= SYM.NFN) return 0;
    if(SYM.FNS[i].kind == SYMFN_HIR){ hr = symfn_hr(i); return hr && hr->hfn.body != NULL; }
    return SYM.FNS[i].ast && SYM.FNS[i].ast->fx && SYM.FNS[i].ast->fx->fbody != NULL;
}
static int symfn_add_ast(Node *f, int kind){
    int i = SYM.NFN;
    SymFn *e;
    SYM.FNS = (SymFn *)grow15(SYM.FNS, &SYM.CAPFN, SYM.NFN, sizeof(SymFn));
    e = &SYM.FNS[SYM.NFN++];
    e->kind = kind;
    e->name = f->s;
    e->ast = f;
    e->hr_ix = -1;
    return i;
}
static int symfn_add_hir(HirlRec *hr, int hr_ix){
    int i = SYM.NFN;
    SymFn *e;
    SYM.FNS = (SymFn *)grow15(SYM.FNS, &SYM.CAPFN, SYM.NFN, sizeof(SymFn));
    e = &SYM.FNS[SYM.NFN++];
    e->kind = SYMFN_HIR;
    e->name = hr->name;
    e->ast = NULL;
    e->hr_ix = hr_ix;
    return i;
}


/* 在 argv 里剥掉一个开关（flags 可多处出现），返回是否出现；argc 相应减小。 */
#define TRV_HIR_LOADER_UNITY 1
#include "hir/hir_loader.c"
#undef TRV_HIR_LOADER_UNITY
#define TRV_HIR_GEN_UNITY 1
#include "hir/hir_gen.c"
#undef TRV_HIR_GEN_UNITY

#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_asm.c"
#undef TRV_BE_ASM_OBJ_UNITY

#define TRV_BE_TVO_UNITY 1
#include "cg/be_tvo.c"
#undef TRV_BE_TVO_UNITY
#define TRV_OPT_PEEP_UNITY 1
#include "opt/peephole.c"
#undef TRV_OPT_PEEP_UNITY

#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_obj.c"
#undef TRV_BE_ASM_OBJ_UNITY
#define TRV_BE_FLOAT_UNITY 1
#include "cg/be_float.c"
#undef TRV_BE_FLOAT_UNITY
#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_obj_write.c"
#undef TRV_BE_ASM_OBJ_UNITY
#define TRV_BE_DRIVER_UNITY 1
#include "driver/be_runtime.c"
#undef TRV_BE_DRIVER_UNITY
#define TRV_CC_DRIVER_UNITY 1
#include "driver/cc_driver.c"
#undef TRV_CC_DRIVER_UNITY
