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
/* 分配字符串常量地址 *//* 分配字符串常量地址 */
static void strings_walk(Node*n){
    if(!n) return;
    if(n->k==N_STR){
        n->straddr=CG.STRBASE; CG.STRBASE+=n->slen+1;       /* 段数据含结尾 NUL */
        n->strsym=CG.NSTR;                               /* 符号 = STRSEG 下标（跨单元符号化）*/
        GROW(CG.STRSEG,CG.CAPSTR,CG.NSTR,char*); GROW(CG.STRLEN,CG.CAPSTRLEN,CG.NSTR,int);
        {   char*buf=malloc((size_t)n->slen+1);
            memcpy(buf,n->s,(size_t)n->slen); buf[n->slen]=0;
            CG.STRSEG[CG.NSTR]=buf; CG.STRLEN[CG.NSTR]=n->slen+1; CG.NSTR++; }
        return;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) strings_walk(all[i]);   /* N_DOWHILE: cond/stmt 已覆盖 */
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) strings_walk(n->lx->items[i]);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) strings_walk(n->cx->args[i]);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) strings_walk(n->dx->dinit[i]);
}
/* M3-04-β：函数体字符串收集（遍历顺序与 strings_walk 完全一致；只登记不分配）。
 * occurrence 内容指针属于 lex 解码缓冲（ast_release 不释放 Node.s），AST 释放后仍有效。 */
static void strings_collect(Node*n){
    if(!n) return;
    if(n->k==N_STR){
        if(CG.NOCC>=CG.CAPOCC){
            int nc=CG.CAPOCC?CG.CAPOCC*2:64;
            CG.OCC_TXT=realloc(CG.OCC_TXT,(size_t)nc*sizeof(char*));
            CG.OCC_LEN=realloc(CG.OCC_LEN,(size_t)nc*sizeof(int));
            CG.OCC_K=realloc(CG.OCC_K,(size_t)nc*sizeof(int));
            if(!CG.OCC_TXT||!CG.OCC_LEN||!CG.OCC_K){
                fprintf(stderr,"trirv_cc: out of memory（字符串 occurrence 表）\n"); exit(125);
            }
            CG.CAPOCC=nc;
        }
        CG.OCC_TXT[CG.NOCC]=n->s;
        CG.OCC_LEN[CG.NOCC]=n->slen;
        CG.OCC_K[CG.NOCC]=-1;
        n->strsym=CG.NOCC;
        CG.NOCC++;
        return;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) strings_collect(all[i]);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) strings_collect(n->lx->items[i]);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) strings_collect(n->cx->args[i]);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) strings_collect(n->dx->dinit[i]);
}
/* M3-04-β：布局——先全局 init（原 strings_walk 序），再函数 occurrence（FNS 序）。
 * 结果 STRSEG 顺序与全量 strings_walk 逐字节一致。 */
static void strings_layout(void){
    if(HIR_INPUT_MODE){ hirl_strings_layout(); return; }
    for(int i=0;i<SYM.NGLOB;i++) if(SYM.GLOBS[i].init) strings_walk(SYM.GLOBS[i].init);
    for(int o=0;o<CG.NOCC;o++){
        int k=CG.NSTR;
        CG.OCC_K[o]=k;
        GROW(CG.STRSEG,CG.CAPSTR,CG.NSTR,char*);
        GROW(CG.STRLEN,CG.CAPSTRLEN,CG.NSTR,int);
        {   char*buf=malloc((size_t)CG.OCC_LEN[o]+1);
            memcpy(buf,CG.OCC_TXT[o],(size_t)CG.OCC_LEN[o]); buf[CG.OCC_LEN[o]]=0;
            CG.STRSEG[k]=buf; CG.STRLEN[k]=CG.OCC_LEN[o]+1; CG.NSTR++; }
        CG.STRBASE+=CG.OCC_LEN[o]+1;
    }
}
/* ===================== 能力闸门 =====================
 * 编译器只承诺它真正实现的语义。对未实现特性（数组寻址、结构体成员、
 * 变参、栈传参...）必须显式拒绝——返回非零退出码，由统一后端回退到
 * Python 参考实现。宁可慢，也不能静默生成错误代码。
 */
/* gate_check（位运算/移位工作寄存器预扫描）已于 2026-11-22 随方案 A 退役：
 * 本征直发零工作寄存器，无需按函数预扫 AST 抢占 callee-saved。 */

/* 0.1.20：TRV 容器是 octet 口径；本征三进制方言里 & 是 TAND、>> 是 ÷3^k，
 * 不能拿来做字节拆分。改为纯整数除法（宿主 32-bit / guest 45-trit 同结果）。
 * 243..255 的 octet 由 binary stdio 的 fputc 编码成 2 tryte 写文件。 */
static void put_u32(FILE*f,uint32_t v){
    fputc((int)(v % 256u),f);
    fputc((int)((v / 256u) % 256u),f);
    fputc((int)((v / 65536u) % 256u),f);
    fputc((int)((v / 16777216u) % 256u),f);
}

/* 0.1.21：解析后一次性 AST 深度检查（显式栈 DFS，零递归）。
 * parse 深度帽只约束嵌套语法；左深链（1+1+…）是迭代解析出来的，但后续
 * collect_decls/strings_walk/eval/gen_stmt 都按 AST 深度递归。在任何递归
 * 遍历之前用本检查统一拒绝，guest 栈不再承担未定义深度（旧行为：深链
 * 溢出踩堆 → 乱码 token / duplicate main 静默错码）。 */
typedef struct { Node *n; int d; } AstFrame;
/* 子节点入栈（显式栈，不递归；扩容倍增） */
static void ast_push(AstFrame **st, int *sp, int *cap, Node *c, int d){
    if (!c) return;
    if (*sp >= *cap) {
        *cap *= 2;
        *st = realloc(*st, (size_t)(*cap) * sizeof(AstFrame));
    }
    (*st)[*sp].n = c;
    (*st)[*sp].d = d;
    (*sp)++;
}
static int ast_depth_ok(Node *root){
    int cap = 256, sp = 0;
    AstFrame *st = malloc((size_t)cap * sizeof(AstFrame));
    ast_push(&st, &sp, &cap, root, 1);
    while (sp > 0) {
        AstFrame f = st[--sp];
        Node *n = f.n;
        if (!n) continue;
        if (f.d > AST_DEPTH_MAX) { free(st); return 0; }
        ast_push(&st, &sp, &cap, n->l, f.d + 1);
        ast_push(&st, &sp, &cap, n->r, f.d + 1);
        ast_push(&st, &sp, &cap, n->e, f.d + 1);
        ast_push(&st, &sp, &cap, n->cond, f.d + 1);
        ast_push(&st, &sp, &cap, n->then, f.d + 1);
        ast_push(&st, &sp, &cap, n->els, f.d + 1);
        ast_push(&st, &sp, &cap, n->init, f.d + 1);
        ast_push(&st, &sp, &cap, n->step, f.d + 1);
        ast_push(&st, &sp, &cap, n->expr, f.d + 1);
        ast_push(&st, &sp, &cap, n->stmt, f.d + 1);
        if (n->fx) ast_push(&st, &sp, &cap, n->fx->fbody, f.d + 1);
        if (n->lx) for (int i = 0; i < n->lx->nitems; i++)
            ast_push(&st, &sp, &cap, n->lx->items[i], f.d + 1);
        if (n->cx) for (int i = 0; i < n->cx->nargs; i++)
            ast_push(&st, &sp, &cap, n->cx->args[i], f.d + 1);
        if (n->dx && n->dx->dinit) for (int i = 0; i < n->dx->ndecls; i++)
            ast_push(&st, &sp, &cap, n->dx->dinit[i], f.d + 1);
    }
    free(st);
    return 1;
}
/* AST 释放（2026-12-05 容量根修）。代码生成 + 未定义引用扫描之后，函数体 AST
   即死；全局初值 AST 在 gen_glob_data 之后即死。此前从不释放：自举编译器编译
   自身时 AST、token、OUT 文本并存，堆占用逼近 guest 内存上限（实测 99.86%），
   write_trv2 末段两笔大分配失败返回 NULL、未检查即写——砸穿低地址区（零页/
   全局/栈底），main 栈帧被毁、返回地址失效，VM 以 exit 0 停机且无产物。
   释放标记借 k 字段的 N_REL_QUEUED / N_REL_KEEP（M2-1 之前借 sret_off 的 -2/-3），
   防同一 Node 被两处引用时重复 free。keep=1 时保留根节点本体（fbody!=NULL 仍是
   "本单元有体"的判据）。字符串属 token，不释放；Type 对象驻留，不释放；
   负载结构（dx/lx/cx）属持久池，不释放——这里回收节点本体与负载里的动态数组。 */
static void ast_release(Node *n, int keep){
    if(!n||n->k==N_FUNC||n->k>=N_REL_QUEUED) return;  /* 已在释放队列 / 已保留的根 */
    n->k=keep?N_REL_KEEP:N_REL_QUEUED;
    /* 只入队、不在遍历中 free：同一 Node 被两个字段引用（别名）时，第二次
       到访必须还能读到标记——先 free 会让标记随内存失效（ASan 实测 UAF）。 */
    if(LINK.REL_N>=LINK.REL_CAP){ LINK.REL_CAP=LINK.REL_CAP?LINK.REL_CAP*2:1024;
        LINK.REL_Q=realloc(LINK.REL_Q,sizeof(Node*)*(size_t)LINK.REL_CAP);
        if(!LINK.REL_Q){ fprintf(stderr,"trirv_cc: out of memory（ast_release）\n"); exit(125); } }
    LINK.REL_Q[LINK.REL_N++]=n;
    ast_release(n->l,0); ast_release(n->r,0); ast_release(n->e,0);
    ast_release(n->cond,0); ast_release(n->then,0); ast_release(n->els,0);
    ast_release(n->init,0); ast_release(n->step,0); ast_release(n->expr,0);
    ast_release(n->stmt,0);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_release(n->lx->items[i],0);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) ast_release(n->cx->args[i],0);
    if(n->dx){
        NodeDeclExt *dx=n->dx;
        if(dx->dinit) for(int i=0;i<dx->ndecls;i++) ast_release(dx->dinit[i],0);
        if(dx->dvla_dims) for(int i=0;i<dx->ndecls;i++){      /* P3 VLA：每声明一组维度表达式 */
            if(!dx->dvla_dims[i]) continue;
            for(int d=0;dx->dvla_ndims&&d<dx->dvla_ndims[i];d++) ast_release(dx->dvla_dims[i][d],0);
            free(dx->dvla_dims[i]); dx->dvla_dims[i]=NULL;
        }
    }
    if(keep){                        /* 根节点保留本体：清空子引用与数组 */
        n->l=n->r=n->e=n->cond=n->then=n->els=n->init=n->step=n->expr=n->stmt=NULL;
        if(n->lx){ free(n->lx->items); n->lx->items=NULL; n->lx->nitems=0; }
        if(n->cx){ free(n->cx->args); n->cx->args=NULL; n->cx->nargs=0; }
        if(n->dx&&n->dx->dinit){ free(n->dx->dinit); n->dx->dinit=NULL; }
    }
}
/* 真正释放：每个函数体 gen 完立即 flush，队列只装得下一个函数的节点。 */
static void ast_release_flush(void){
    for(int i=0;i<LINK.REL_N;i++){
        Node *n=LINK.REL_Q[i];
        if(n->k==N_REL_KEEP) continue;
        if(n->lx) free(n->lx->items);
        if(n->cx) free(n->cx->args);
        if(n->dx){
            free(n->dx->dinit); free(n->dx->dnames); free(n->dx->dtypes); free(n->dx->dgnames);
            free(n->dx->dvla_dims); free(n->dx->dvla_ndims); free(n->dx->dtypes_adt);
        }
        free(n);
    }
    LINK.REL_N=0;
}
static int ast_deep_check(void){
    for (int i = 0; i < SYM.NFN; i++) {
        if (!symfn_ast(i)) continue;   /* RFC-M4-04：HIR 条目不挂假 AST */
        if (!ast_depth_ok(symfn_ast(i))) {
            fprintf(stderr, "AST too deep (>%d) in function '%s'\n",
                    AST_DEPTH_MAX, symfn_name(i) ? symfn_name(i) : "?");
            return 0;
        }
    }
    for (int i = 0; i < SYM.NGLOB; i++)
        if (!ast_depth_ok(SYM.GLOBS[i].init)) {
            fprintf(stderr, "AST too deep (>%d) in global '%s'\n",
                    AST_DEPTH_MAX, SYM.GLOBS[i].name);
            return 0;
        }
    return 1;
}

/* CompileCtx 初始化（M2-2/S3）：聚合各模块实例的指针，并**显式**写出全部非零默认值。
 * 模块实例都是零初始化的静态对象，声明处不带初值；凡原 static 带非零初值的字段只在这里赋值。 */
static void cx_init(void){
    CX.relax=&ASM;
    CX.lex=&LEX;
    CX.pp=&PP;
    CX.sym=&SYM;
    CX.cg=&CG;
    CX.link=&LINK;
    CX.perm=&SYM.EXT_POOL;
    CX.fn_tmp=0;
    CX.types=0;
    diag_init(&CX.diag,DIAG_CAP_DEFAULT); CX.diag_buf=0;   /* 错误上限 20：到即温和中止 */
    /* 非零默认值（原声明初值，共 11 项）*/
    ASM.COMPACT_MODE = -1;
    LEX.LEXLINE = 1;
    SM_KEY = 1;
    SYM.SVAL_STRSYM = -1;
    CG.STRBASE = 100;
    CG.GLOB_END = 200;
    CG.STRSEG_START = 100;
    CG.PP_POOL[0] = 18;
    CG.PP_POOL[1] = 19;
    CG.PP_POOL[2] = 20;
    CG.PP_POOL[3] = 21;
    CG.PP_POOL[4] = 22;
    CG.PP_POOL[5] = 9;
    CG.PP_POOL[6] = -1;
    CG.PP_POOL[7] = -1;
    CG.reg_pool_n = 6;
    CG.PP_SAVED = 1;
    CG.TPOOL[0] = 5;
    CG.TPOOL[1] = 6;
    CG.TPOOL[2] = 7;
    CG.TPOOL[3] = 28;
    CG.TPOOL[4] = 29;
    CG.TPOOL[5] = 30;
    CG.TPOOL[6] = 27;
    CG.TN = 7;
    CG.TSRC_CUR = TY_SRC_NA;   /* M3-3c：函数下降之外的发射（序言/尾声/_start/导入体）默认不适用 */
}

int main(int argc,char**argv){
    char b[2048]; cx_init();
    { int hm0 = hirl_flag_strip(&argc, argv, "--hir"); if(hm0) HIR_INPUT_MODE = 2; }
    { int hm = hirl_flag_strip(&argc, argv, "--hir"); (void)hm; }
    /* W4.1d B-3：毒化默认开（arena.c 初值 1）；显式关 = TRV_ARENA_POISON=0（宿主）/ --no-arena-poison（guest）；--arena-poison 幂等 */
    { const char*ap=getenv("TRV_ARENA_POISON"); if(ap&&ap[0]=='0'&&ap[1]==0) arena_poison_enable(0); }
    { if(hirl_flag_strip(&argc, argv, "--no-arena-poison")) arena_poison_enable(0); (void)hirl_flag_strip(&argc, argv, "--arena-poison"); }
    { const char*st=getenv("TRV_REC_SELFTEST");          /* M3-3c A08 白盒探针 */
      if(st&&*st) return rec_tsrc_selftest()?90:0; }
    { const char*st=getenv("TRV_HIR_SELFTEST");          /* M3-3c A12/A13/A15 白盒探针：层 1 + 层 2 + 阶段判定 */
      if(st&&*st){ int b1=hir_l1_selftest(); int b2=hir_l2_selftest(); int b3=hir_stage_selftest();
                   return (b1+b2+b3)?91:0; } }
#ifdef TRV_HIR_SELFTEST
    { const char*st=getenv("TRV_HIR_NODE_SELFTEST");     /* M3-06：Typed-HIR 构造层自检 */
      if(st&&*st) return hir_selftest(); }
#endif
    { const char*st=getenv("TRV_FREG_SELFTEST");     /* 02b-0：F 寄存器面（FRTAB + freg_ck） */
      if(st&&*st) return freg_selftest()?92:0; }
    { const char*st=getenv("TRV_FCODE_SELFTEST");    /* B3-1：F 算术机器码与权威 ISA 逐位一致 */
      if(st&&*st) return fcode_selftest()?94:0; }
    { const char*st=getenv("TRV_FMEM_SELFTEST");     /* B3-2：F 访存机器码与混合编号空间自检 */
      if(st&&*st) return fmem_selftest()?95:0; }
    { const char*st=getenv("TRV_TF45ENC_SELFTEST");  /* B3-3a：binary64→TF45 编码与权威 oracle 逐位一致 */
      if(st&&*st) return tf45_selftest()?96:0; }
    { const char*st=getenv("TRV_FPARSE_SELFTEST");   /* B3-4/U1-1：十进制文本→TF45 raw 三进制原生解析 */
      if(st&&*st) return tfparse_selftest()?98:0; }
    { const char*in=getenv("TRV_FPARSE_IN");         /* B4.5-0′：逐字面量白盒（tests/cc_fparse_edge.py）。
                                                     * 以 '|' 分隔；每个字面量一行 "FP <hi> <lo> <rc> <kind> <consumed> <path> <werr>"。
                                                     * TRV_FPARSE_KMAX 把进大数的有效数字上限调小（不低于 TRV_DL_KMIN），
                                                     * 逼短字面量走尾部精确细化；TRV_FPARSE_NOWIN=1 关闭窗口路径——
                                                     * 同一批字面量开关两版的输出必须逐字节相同（层 5′ 的同构对拍）。 */
      if(in&&*in){
          const char*p=in; const char*km=getenv("TRV_FPARSE_KMAX"); const char*nw=getenv("TRV_FPARSE_NOWIN");
          if(km&&*km){ int v=atoi(km); if(v>0) trv_dl_kmax=v; }
          if(nw&&*nw) trv_dl_window=0;
          for(;;){
              const char*q=p; while(*q&&*q!='|') q++;      /* 手写扫描不用 strchr：ty_strchr 棘轮只降不升（实现标准锁 L 节）*/
              int len=*q?(int)(q-p):(int)strlen(p);
              TrvDlOut o;
              int rc=trv_declit(p,len,1,&o);
              fprintf(stderr,"FP %llu %llu %d %d %d %d %d\n",(unsigned long long)o.hi,(unsigned long long)o.lo,rc,o.kind,o.consumed,o.path,o.werr);
              if(!*q) break;
              p=q+1;
          }
          return 0;
      } }
    { const char*st=getenv("TRV_FVAL_SELFTEST");     /* B3-3b：freg 值域设施（混合编号/8槽池/算术搬运FCVT逐位对拍） */
      if(st&&*st) return fval_selftest()?97:0; }
    { const char*st=getenv("TRV_HIR_SLOT_SELFTEST"); /* F3-b：T11 帧槽范围/类型自检 5 例 */
      if(st&&*st) return hr_slot_selftest()?99:0; }
    { const char*st=getenv("TRV_HIR_L3_SELFTEST");   /* M3-3d-2（O-1c）：层 3 冲突访问矩阵 12 例 */
      if(st&&*st) return hir_l3_selftest()?93:0; }
    CX.types=type_ctx_new(NULL);
    if(argc<3){ fprintf(stderr,"usage: %s <src.c> <out.trv> [out.asm] [-l lib.c ...]\n",argv[0]); return 1; }
    /* 0.1.16：位置参数与选项顺序无关——把前两个非选项挪到 argv[1]/[2]，
     * 第三个（可选汇编 dump）挪到 argv[3]。-l/-I 及其值不参与定位。 */
    {
        int pos[8], np=0;
        for(int i=1;i<argc;i++){
            if(!strcmp(argv[i],"-l")||!strcmp(argv[i],"-I")){ i++; continue; }
            if(argv[i][0]=='-'&&argv[i][1]=='I') continue;
            if(np<8) pos[np++]=i;
        }
        if(np<2){ fprintf(stderr,"missing src/out\n"); return 1; }
        for(int k=0;k<np&&k<3;k++){
            int dst=k+1;
            if(pos[k]!=dst){ char*t=argv[dst]; argv[dst]=argv[pos[k]]; argv[pos[k]]=t; }
        }
    }
    /* 多文件（mini 链接器）：-l 库文件与主文件按序拼接成一个翻译单元。
     * C 的链接语义中最常用的"先原型后定义 + 重复定义检测"由此获得：
     *   - 顺序：命令行出现顺序（-l 库在前、主文件在后也支持）
     *   - 重复函数定义：parse_program 检测 FNS 重名 -> 报错
     *   - 调用先于定义：两遍代码生成兜底（前向引用已解决） */
    static char **TRVO_PATHS; static int NTVOP, CAPTVOP;   /* 待导入的 .trvo */
    /* 0.1.15：-I 先全量收集（源文件在其后处理，顺序无关） */
    for(int ii=1;ii<argc;ii++){
        if(!strcmp(argv[ii],"-I")&&ii+1<argc){
            if(PP.NPPINC<16) PP.PP_INC[PP.NPPINC++]=pp_strdup(argv[ii+1]);
        } else if(argv[ii][0]=='-'&&argv[ii][1]=='I'&&argv[ii][2]){
            if(PP.NPPINC<16) PP.PP_INC[PP.NPPINC++]=pp_strdup(argv[ii]+2);
        }
    }
    /* 3a-1b-1：TRV_TOK_SELFTEST 段表自检的 include 兜底。
     * 自检在宿主直接运行，脚本命令不带构建脚本的 -I（diffid 的 self 输入带
     * -I cpp/c/port，见 tmp/routeb/step9/diffid.py:42）；这里按源文件位置补同一
     * 个 port 目录，使自检看到与自编译一致的 token 流。仅环境变量置位时生效：
     * 正常编译与产物零影响。 */
    if(getenv("TRV_TOK_SELFTEST") && PP.NPPINC<16){
        char *d1=pp_dirname(argv[1]);   /* <root>/cc 或 <root>/tests */
        char *d2=pp_dirname(d1);        /* <root>；不用 ".."——VM 沙箱拒绝带 .. 的路径 */
        char ib[2048];
        snprintf(ib,sizeof(ib),"%s/cpp/c/port",d2);
        PP.PP_INC[PP.NPPINC++]=pp_strdup(ib);
        free(d1); free(d2);
    }
    if(HIR_INPUT_MODE == 2){
        if(hirl_main(argc, argv, &TRVO_PATHS, &NTVOP, &CAPTVOP)) return 1;
    } else {
    {   /* 拼接所有源文件 */
        long total=0;
        int *sizes=malloc(sizeof(int)*(size_t)argc);
        char **bufs=malloc(sizeof(char*)*(size_t)argc);
        int nf=0;
        for(int ai=1;ai<argc;ai++){
            if(!strcmp(argv[ai],"-l")){ ai++;
                if(ai>=argc){ fprintf(stderr,"-l needs file\n"); return 1; }
            } else if(!strcmp(argv[ai],"-I")){ ai++; continue;
            } else if(argv[ai][0]=='-'&&argv[ai][1]=='I'){
                continue;
            } else if(ai!=1) continue;   /* 只认 argv[1]（主文件）与 -l */
            {   /* .trvo 输入：不入拼接缓冲，登记延后导入 */
                size_t L=strlen(argv[ai]);
                if(L>5&&!strcmp(argv[ai]+L-5,".trvo")){
                    TRVO_PATHS=grow(TRVO_PATHS,&CAPTVOP,NTVOP,sizeof(char*));
                    TRVO_PATHS[NTVOP++]=strdup(argv[ai]);
                    continue;
                }
            }
            pp_reset();
            char*src=pp_file(argv[ai]);
            long sz=(long)strlen(src);
            if(sz==0||src[sz-1]!='\n'){ src[sz]='\n'; src[sz+1]=0; sz++; }   /* 拼接边界保证 */
            bufs[nf]=src; sizes[nf]=(int)sz; total+=sz; nf++;
        }
        char*src=malloc((size_t)total+1); long off=0;
        for(int i=0;i<nf;i++){ memcpy(src+off,bufs[i],(size_t)sizes[i]); off+=sizes[i]; }
        src[total]=0;
        lex(src);                      /* W5.1：初始化流式 lex；token 由 tok_at 按需推进（parse 期保活 src） */
        LEX.IPOS=0;
        if(getenv("TRV_LEX_EAGER")) lex_more(-1);   /* 测试/兜底：强制一次性 lex（默认关） */
        if(getenv("TRV_TOK_SELFTEST")){ lex_more(-1); tok_selftest(); }
        { for(int i=0;i<nf;i++) free(bufs[i]); }
        pp_free_state();               /* W5.1b-3 T1：parse 前释放宏状态 */
        CG.IS_TRVO = strlen(argv[2])>5 && !strcmp(argv[2]+strlen(argv[2])-5,".trvo");
        parse_program();
        LEX.P=NULL; LEX.LEX_DONE=1; free(src);
        sm_free();
        if(getenv("TRV_TABLE_DEBUG"))
            fprintf(stderr,"[tables] parse-end VMT=%d/%d VOLP=%d/%d ALND=%d/%d DESG=%d/%d NDEFER=%d EXT live=%d peak=%d VOLP peak=%d ALND peak=%d\n",
                    SYM.NVMT,SYM.CAPVMT,SYM.NVOLP,SYM.CAPVOLP,SYM.NALND,SYM.CAPALND,SYM.NDESG,SYM.CAPDESG,SYM.NDEFER,
                    (int)SYM.EXT_POOL.live,(int)SYM.EXT_POOL.peak,SYM.VOLP_PEAK,SYM.ALND_PEAK);
        if(getenv("TRV_TABLE_DEBUG")) fprintf(stderr,"[tables] seg_freed=%d nseg=%d ntok=%d seg_live=%d seg_live_peak=%d\n",
                TOK_SEG_FREED,LEX.NSEG,LEX.NTOK,LEX.SEG_LIVE,LEX.SEG_LIVE_PEAK);
        err_gate();                /* S4：前端出过错——不进代码生成、不留产物 */
        if (!ast_deep_check()) exit(1);   /* 0.1.21：递归遍历前的总闸 */
        /* 此后不再读 token（AST 只借用 token 的字符串指针，字符串各自独立分配，不随段释放）；
           预处理文本同理。W5.1 按需词法下 token 段在 parse 期已随语句/顶层边界回收，
           这里只清理 EOF 前未到回收线的尾段并复位段计数（free 不降 brk，峰值以历史高水位为准）。
           token 段峰值由 LEX.SEG_LIVE_PEAK 记录（TRV_TABLE_DEBUG 输出 seg_live_peak）；
           正常自编译热点不再由 4,096-token 段预分配主导；
           W5.1 验收与实测口径见 docs/arch/w5.1-token-segment-recon.md 与
           docs/arch/w5-merge-wall-measurement.md。 */
        { int si; for(si=0;si<LEX.NSEG;si++) if(LEX.SEG[si].tok){
              free(LEX.SEG[si].tok); LEX.SEG[si].tok=NULL; LEX.SEG[si].cap=0; LEX.SEG[si].base=0; LEX.SEG_LIVE--; } }
        LEX.NSEG=0; LEX.NTOK=0;
    }
    }
    /* 能力闸门：未实现特性直接拒绝，交由统一后端回退到 Python 参考实现。
     * struct 按值传参/返回已于 2026-11-19 实现（见 gen_func 的 prologue 拷贝与
     * N_RETURN 的 sret 拷贝），不再拦截。位运算/移位工作寄存器闸门
     * （gate_check 循环）已于 2026-11-22 随本征直发退役。 */
    /* A5a（2026-11-22）：导入体 LINE 的 JAL 符号引用同样受 UNDEF 检测——
     * 闭包导出不携带缺失上游时，链接期诚实报错（旧行为：导入体不扫描，
     * 缺失引用静默通过 → 运行期跳空）。syscall 内建豁免。 */
    for(int k2=0;k2<LINK.NTVO;k2++){
        const char*t=LINK.TVO_OUT[k2];
        if(!strncmp(t,"JAL ra, ",8)){
            const char*fn=t+8;
            int known=0;
            { int q; for(q=0;q<SYM.NFN;q++) if(!strcmp(symfn_name(q),fn)){known=1;break;} }
            if(!known && syscall_no((char*)fn)<0){
                fprintf(stderr,"link error: undefined reference to '%s' (in imported body)\n",fn);
                exit(1);
            }
        }
    }

    /* 函数名表（δ-1：清空后按完整 FNS 重建，含 TRVO 导入） */
    CG.NFNRET=0;
    for(int i=0;i<SYM.NFN;i++){
        GROW(CG.FNRETS,CG.CAPFNRET,CG.NFNRET,char*); GROW(CG.FNVARGS,CG.CAPFNVARGS,CG.NFNRET,int);
        GROW(CG.FNEYS,CG.CAPFNEYS,CG.NFNRET,char*);
        CG.FNRETS[CG.NFNRET]=symfn_rettype(i); CG.FNVARGS[CG.NFNRET]=symfn_variadic(i); CG.FNEYS[CG.NFNRET]=symfn_name(i);
        { Type **na=(Type**)realloc(CG.FNRET_ADT,sizeof(Type*)*(size_t)CG.CAPFNRET);   /* 与 FNRETS 同步扩容 */
          if(!na){ fprintf(stderr,"trirv_cc: out of memory（函数返回类型表）\n"); exit(125); }
          CG.FNRET_ADT=na; }
        CG.FNRET_ADT[CG.NFNRET]=symfn_ret_adt(i); CG.NFNRET++;
    }
    /* TRVO 目标文件导入：FNS/GLOBS/STRSEG 追加（在地址分配之前，
     * 让导入的全局/字符串参与统一布局；函数汇编体在 assemble 前 append）。 */
    for(int ti=0;ti<NTVOP;ti++) tvo_import(TRVO_PATHS[ti]);

    /* 0.1.20：局部 static 必须在全局地址分配之前提升为 BSS 全局 */
    /* M3-04-β：hoisted static 在 tvo_import 之后按 FNS 顺序合并——保持
       「文件全局 → 导入全局 → hoisted」的地址序（与全量 hoist 时代一致）。 */
    for(int i=0;i<SYM.NHGLOB;i++){
        GROW(SYM.GLOBS,SYM.CAPGLOB,SYM.NGLOB,Global);
        SYM.GLOBS[SYM.NGLOB++]=SYM.HGLOB[i];
    }
    free(SYM.HGLOB); SYM.HGLOB=NULL; SYM.NHGLOB=0; SYM.CAPHGLOB=0;

    /* DEF-GLOB-CL-01：文件作用域复合字面量下降为匿名全局 + 按值剥开。必须在地址分配前，
       且必须在 TRVO 导入 / static 提升之后，匿名对象才和它们一起进统一布局。 */
    gcl_lower_globals();
    /* 全局变量：地址分配 -> 字符串段接在其后 -> 数据生成（依赖字符串地址） */
    assign_glob_addrs();
    CG.STRSEG_START = CG.GLOB_END;              /* 字符串段写出起点=全局区末尾（导入串在最前） */
    /* 字符串地址分配：先扫全局初始化表达式（指针 -> 字符串字面量），
       再扫所有函数体 */
    strings_layout();                       /* M3-04-β：GLOB init 先、函数 occurrence 后（原 strings_walk 序） */
    /* C2 内存映射纪律（2026-11-22）：数据区顶（全局+字符串末尾）不得越过栈基址。
       旧行为：静默编译 → 栈帧与静态数据重叠 → 运行期互相踩踏（静默错码）。
       布局：数据 200..STACK_BASE-1（GBASE=200 起全局、字符串接后），栈向上。 */
    if (CG.STRBASE > TRI_STACK_BASE) {
        fprintf(stderr,
                "UNSUPPORTED: 数据区顶 %d 越过栈基址 %d——全局/字符串过大 "
                "（内存映射：数据 %d..%d，栈 %d+；需内存映射升级或缩小静态数据）\n",
                CG.STRBASE, TRI_STACK_BASE, GBASE, TRI_STACK_BASE - 1, TRI_STACK_BASE);
        exit(2);
    }
    gen_glob_data();
    err_gate();                /* DEF-DIAG-STRLEAF-01：全局 / static 的初值到这里才编码（第一道闸门之后），落位期的诊断
                                  在这里再拦一次——同样是出错即止、不留产物，也不导出 .trvo */
    /* 是否有用户定义的 __libc_start_main（决定 crt0 走 musl 链还是直连 main） */
    int have_lsm=0;
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),"__libc_start_main")) have_lsm=1;
    /* 第一遍的 _start（占位）；第二遍在上面循环里重新 emit。
     * 进程信息在零页固定地址（本 VM 栈向上生长，sp 惯例会立刻被第一帧覆盖，
     * 这是栈方向决定的必要偏差）：argc@0 argv@9（argv 数组首地址，元素是
     * 指针，数组本身在 VM 构造的镜像里） */
    emit_label("_start");
    if(have_lsm){
        /* TriRV 形态（与 musl 签名的差异见 crt.c 头注释）：
         * __libc_start_main(argc, argv) —— main 在同一编译单元，
         * lsm 直接 JAL main，不需要 main 指针参数（避免了
         * "main 地址"这个编译期前向引用问题）。 */
        emit_ldst("LW", 10, 0, 0);            /* argc */
        emit_ldst("LW", 11, 9, 0);            /* argv 数组地址 */
        emit_jal(RA, "__libc_start_main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    } else {
        /* 直连链：也按 RISC-V main 约定传 argc/argv（envp 不传，兼容旧程序） */
        emit_ldst("LW", 10, 0, 0);            /* argc */
        emit_ldst("LW", 11, 9, 0);            /* argv */
        emit_jal(RA, "main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    }
    /* 两遍生成：函数地址（fn_label_addr）依赖 OUT 里的标签行号，
     * 而 __libc_start_main 这类前向引用在第一遍时 main 还没生成。
     * 第一遍：_start + 每函数"标签+1条返回"占位，只为锁定标签行号；
     * 第二遍：清空重生成（此时 fn_label_addr 能查到正确地址）。 */
    {   /* 0.1.1c F8a：可执行 .trv 必须有 main（回审——空文件/缺 main
         * 曾静默产出；.trvo 目标文件豁免） */
        int is_trvo_out = strlen(argv[2])>5 &&
            !strcmp(argv[2]+strlen(argv[2])-5,".trvo");
        if(!is_trvo_out){
            int have_main=0;
            for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),"main")) have_main=1;
            if(!have_main){ fprintf(stderr,
                "no 'main' defined (executable output requires main)\n");
                exit(1); }
        }
    }
    /* M3-04-δ-2：单遍收口。streamed 函数已在 parse 期 Parse-Lower-Free；
       deferred 函数此刻在完整表（导入/合并/布局）上按 FNS 序后降。 */
    for(int d=0; d<SYM.NDEFER; d++){
        int fi=SYM.DEFER_FNS[d];
        if(fi>=0&&fi<SYM.NFN&&symfn_has_fbody(fi))
            lower_function_now(fi);
    }
    /* M3-04-δ：流式下降期登记的未定义引用，在 deferred 全部后降之后、
       以完整 FNS（含 TRVO 导入）核验——位置必须在此（旧链接期检查也是在
       全部函数 gen 完之后）。早期版本放在 tvo_import 后：deferred 函数的
       未定义引用登记不进这次检查，漏到汇编期才以「undefined label」报出。 */
    for(int u=0;u<CG.NPEND_UNDEF;u++){
        int known=0;
        for(int q=0;q<SYM.NFN;q++) if(!strcmp(symfn_name(q),CG.PEND_UNDEF_NAME[u])){known=1;break;}
        if(!known && !is_syscall_name(CG.PEND_UNDEF_NAME[u])){
            fprintf(stderr,"link error: undefined reference to '%s' (in %s)\n",
                    CG.PEND_UNDEF_NAME[u],CG.PEND_UNDEF_FN[u]);
            exit(1);
        }
    }
    free(CG.PEND_UNDEF_NAME); free(CG.PEND_UNDEF_FN);
    CG.PEND_UNDEF_NAME=NULL; CG.PEND_UNDEF_FN=NULL; CG.NPEND_UNDEF=0; CG.CAPPEND_UNDEF=0;
    for(int i=0;i<SYM.NGLOB;i++) ast_release(SYM.GLOBS[i].init,0);
    ast_release_flush();
    for(int i=0;i<SYM.NGLOB;i++) SYM.GLOBS[i].init=NULL;
    /* _start 合成块（顺序第一，固定标签不占 _L） */
    rec_block_begin();
    emit_label("_start");
    if(have_lsm){
        emit_ldst("LW", 10, 0, 0);
        emit_ldst("LW", 11, 9, 0);
        emit_jal(RA, "__libc_start_main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    } else {
        emit_ldst("LW", 10, 0, 0);
        emit_ldst("LW", 11, 9, 0);
        emit_jal(RA, "main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    }
    rec_block_end();
    relabel_fns_order(SYM.NFN);          /* _L 按 FNS 序重编号（TRVO 字节恒等） */
    for(int b=0;b*LBLSEQ_BLK_SLOTS<CG.CAPLBL_SEQ;b++){ free(CG.LBL_SEQ_FN[b]); free(CG.LBL_SEQ_ATOM[b]); }
    free(CG.LBL_SEQ_FN); free(CG.LBL_SEQ_ATOM); CG.LBL_SEQ_FN=NULL; CG.LBL_SEQ_ATOM=NULL; CG.NLBL_SEQ=0; CG.CAPLBL_SEQ=0;
    rec_block_append_fblocks(SYM.NFN);   /* _start 块之后按 FNS 序平移函数块 */
    free(CG.FBLOCKS); CG.FBLOCKS=NULL; CG.NFBLOCKS=0;   /* W5.1b-3 T2：已平移完，数组不再读 */
    drop_jump_to_next();
    /* T10d TC 压缩发射：编码期选取在 asm_line（fmt==1/2 的 tc_compact()
     * 检查点），此处不再做文本层改写——OUT 文本保持规范全宽助记符，
     * asm dump / TRVO 导出 / 差分测试读到的都是同一份全宽口径；
     * TRV_COMPACT=1 只在编码字节层面生效。 */
    /* TRVO 导入的汇编体：两遍 gen 已定稿，append 到 OUT 末尾
     * （assemble_all 的标签扫描会自动解析它们之间的引用）。
     * 必须在 asm dump / peephole / assemble_all 之前。 */
    rec_block_begin();
    for(int i=0;i<LINK.NTVO;i++) out_emit_line(LINK.TVO_OUT[i]);
    free(LINK.TVO_OUT); LINK.TVO_OUT=NULL; LINK.NTVO=0; LINK.CAPTVO=0;
    rec_block_end();
    /* W4.1b：函数/导入体/relabel 完成后拼接峰前释放 atom 哈希；拼接期无 atom 查找
     * （TRV_PEEP 重建在拼接后）；汇编期 add_label 首次 atom_intern 按 NATOM 重建。 */
    atom_hash_clear();
    rec_concat_blocks();                 /* M3-04：块按序拼成扁平 RECF（消费端不变） */
    /* G-M3-1：拼接后、Pass 链前后各做一次独立整程序校验；空 Link 时零产物影响。 */
    if(!hir_pass_gate()) return 1;
    /* M3-3c 标记分布探针（TRV_TSRC_STAT=1，只报不写产物）：A09 覆盖率的机检口径 */
    if(getenv("TRV_TSRC_STAT")){
        int c[9];
        for(int i=0;i<9;i++) c[i]=0;
        for(int i=0;i<CG.NREC;i++){ int t=rec_tsrc(rec_getv(i)); if(t>=0&&t<9) c[t]++; }
        fprintf(stderr,"TSRC_STAT records=%d none=%d adt=%d temp=%d na=%d other=%d\n",
                CG.NREC,c[0],c[1],c[2],c[3],c[4]+c[5]+c[6]+c[7]+c[8]);
    }
    if(getenv("TRV_DUMP_ASM")){ for(int i=0;i<CG.NREC;i++){ rec_text(rec_getv(i),b,sizeof(b)); fprintf(stderr,"%s\n",b); } }
    /* 第三个位置参数（可选）：把汇编文本写入文件。必须确认 argv[3] 不是
     * 选项——`-I cpp/c/port` 会把 "-I" 放在 argv[3]，旧实现遂在 cwd
     * 生成名为 "-I" 的 asm 垃圾文件（全量门禁多套件踩到）。 */
    if(argc>=4 && argv[3][0]!='-'){
        FILE*af=fopen(argv[3],"w");
        if(af){ for(int i=0;i<CG.NREC;i++){ rec_text(rec_getv(i),b,sizeof(b)); fprintf(af,"%s\n",b); } fclose(af); }
    }
    /* 窥孔 copy-propagation 原型：目前正确性未达交付标准（跨指令寄存器状态维护
       不完整，个别程序会破坏循环终止），默认关闭。仅在 TRV_PEEP=1 时启用供研究。
       寄存器式代码生成本身已消除绝大部分栈搬运，是主要收益来源。 */
    if(getenv("TRV_PEEP")) peephole();
    rec_finalize();          /* M3-02：slab 收成单块，释放后给 off 留连续洞 */
    hir_verify_report();     /* A14：TRV_VERIFY_REPORT=1 时打印校验调用统计（只报，不影响产物） */
    /* 输出格式必须在汇编前定：TRV2（默认）的分支窗比 TRV1 窄，长分支弛豫
     * 决策要按最终格式做。2026-12-04 根修（自举 stage1 误编译根因）：此前
     * TRV2 路径先按 TRV1 窗汇编一次（结果丢弃），再按 TRV2 窗汇编第二次；
     * 符号地址展开记录（SYM_S 等与 NSYM）跨调用累加，write_trv2 把第一次调用的
     * 陈旧记录按旧布局槽位回写，覆盖无关指令（编译器自身 96k 指令里 34 槽
     * 被静默改写；小程序两次布局恰好相同故从未暴露）。现在只汇编一次，
     * assemble_all 入口另复位 NSYM 作纵深防御。 */
    int is_trvo = strlen(argv[2])>5 && !strcmp(argv[2]+strlen(argv[2])-5,".trvo");
    {   int is_trv2=1;
        const char*fmt=getenv("TRV_FORMAT");
        if(fmt&&!strcmp(fmt,"1")) is_trv2=0;
        ASM.OUT_FMT_TRV2=(is_trv2&&!is_trvo);
    }
    /* TRVO 导出不消费汇编结果（导出的是 OUT 文本行与全局数据）。目标文件允许未定义
     * 引用（留给链接期），而最终编码轮的未定义标签现为硬错误（见 ASM_FINAL）——库单元
     * 的 _start 里 `JAL ra, main` 并没有 main。导出模式因此不汇编。 */
    int n=0; uint32_t*prog=NULL;
    if(!is_trvo){
        prog=assemble_all(&n);
        reloc_resolve(1);            /* 函数地址初值：标签地址此刻才最终确定（M2-3a B4） */
        arena_reset(&PA_LABEL);      /* W4.1d B-5 P_LABEL：lt_at 的最后一个读者已过。严禁挪到 reloc_resolve 之前 */
        if(prog) cg_out_release();   /* 映像已生成：行池与 OUT 让位给 write_trv2 的 w/off/stream */
    }

    /* TRVO 导出模式：输出文件以 .trvo 结尾时写中间格式（可再链接）。
     * 文本行式：FUNC/PARAM/LINE/GLOB/STR/LBLBASE/END。 */
    if(is_trvo){
        FILE*out=fopen(argv[2],"wb"); if(!out){perror("out");return 1;}
        fprintf(out,"TRVO 1\n");
        fprintf(out,"LBLBASE %d\n",CG.LBL);          /* 标签计数续接用 */
        for(int i=0;i<SYM.NGLOB;i++){
            /* 类型字段带长度前缀：类型名可含空白（long long[8] / struct P），按空白分词会把
               "long long[8]" 截成 "long"——导入端把后半截当 hex 解码、尺寸按 9 算，与后续
               全局重叠（2026-12-05 实测）。格式：GLOB <name> <tylen> <ty> <size> <align> <hex>：
               尺寸与 _Alignas 原始值随记录走，导入端不再按类型串重推（struct 在导入单元
               未必可见）。 */
            fprintf(out,"%s %s %d %s %d %d ",SYM.GLOBS[i].weak?"GLOBW":"GLOB",SYM.GLOBS[i].name,
                    (int)strlen(SYM.GLOBS[i].ty),SYM.GLOBS[i].ty,SYM.GLOBS[i].size,SYM.GLOBS[i].align);
            /* 初值字节 hex（gen_glob_data 后 data 有效；坑实录：曾不导初值——
               导入端 global_add(init=NULL) 全零，strtod_tri 的 SD_P34=3^34
               等常量全丢 → raw=0。真实管线此前全走源码拼接未触发。） */
            if(SYM.GLOBS[i].data)
                for(int b=0;b<SYM.GLOBS[i].size;b++)
                    fprintf(out,"%02x",SYM.GLOBS[i].data[b]);
            fprintf(out,"\n");
            /* 地址初值重定位：RELOC <off> <sym> <addend>。字符串目标写成本文件的 STR 序号
               （= STRSEG 下标：下面的 STR 记录就是整份 STRSEG）。 */
            for(int r=0;r<SYM.NRELOC;r++) if(SYM.RELOC[r].gname&&!strcmp(SYM.RELOC[r].gname,SYM.GLOBS[i].name)){
                char rsym[160];
                if(SYM.RELOC[r].stridx>=0) snprintf(rsym,sizeof rsym,"__str_%d",SYM.RELOC[r].stridx);
                else snprintf(rsym,sizeof rsym,"%s",SYM.RELOC[r].gsym?SYM.RELOC[r].gsym:"?");
                fprintf(out,"RELOC %d %s %d\n",SYM.RELOC[r].off,rsym,(int)SYM.RELOC[r].addend);
            }
        }
        for(int i=0;i<CG.NSTR;i++){
            fprintf(out,"STR %d ",CG.STRLEN[i]);
            for(int k=0;k<CG.STRLEN[i];k++) fprintf(out,"%02x",(unsigned char)CG.STRSEG[i][k]);
            fprintf(out,"\n");
        }
        for(int i=0;i<LINK.NALIAS;i++)
            fprintf(out,"ALIAS %s %s\n",LINK.ALIAS_NAMES[i],LINK.ALIAS_REAL[i]);
        for(int i=0;i<SYM.NFN;i++){
            /* A5a 闭包转发导出（2026-11-22）：导入函数（fbody==NULL）连同
             * 本单元函数一并导出——.trvo 链可传递，下游一次 -l 拿到完整闭包。
             * 若下游同时 -l 上游原件 → duplicate function 诚实报错（安全网）。
             * TRV_NO_FORWARD=1 恢复旧行为（平铺半闭包）。 */
            if(!symfn_has_fbody(i) && getenv("TRV_NO_FORWARD")) continue;
            fprintf(out,"FUNC %s %d%s%s\n",symfn_name(i),symfn_nparams(i),symfn_variadic(i)?" v":"",
                    symfn_is_static(i)?" static":"");   /* static 函数：导入端改名，不进全局命名空间 */
            for(int p=0;p<symfn_nparams(i);p++)
                fprintf(out,"PARAM %d %s %d %s\n",p,symfn_params(i)[p],
                        (int)strlen(symfn_ptypes(i)[p]),symfn_ptypes(i)[p]);   /* 同 GLOB：类型带长度前缀 */
            /* 该函数的汇编行：OUT 里从 "name:" 之后到下一个顶层标签之前 */
            int in_fn=0;
            char ebuf[2048];                 /* LINE 记录归一缓冲（见 tvo_export_line） */
            for(int k=0;k<CG.NREC;k++){
                char lbuf[2048];
                rec_text(rec_getv(k),lbuf,sizeof lbuf);
                const char*L=lbuf;
                size_t len=strlen(L);
                if(len>0&&L[len-1]==':'){
                    char tmp[128]; snprintf(tmp,sizeof(tmp),"%.*s",(int)(len-1),L);
                    /* 边界只认【函数名】标签；局部标签 _L* 照抄为 LINE */
                    int is_fn_boundary=0;
                    for(int q=0;q<SYM.NFN;q++) if(!strcmp(symfn_name(q),tmp)){is_fn_boundary=1;break;}
                    if(in_fn && is_fn_boundary) break;      /* 下一个函数开始 */
                    if(!in_fn && !strcmp(tmp,symfn_name(i))){ in_fn=1; continue; }
                    if(!in_fn) continue;
                    /* 函数体内局部标签：原样 LINE */
                }
                if(in_fn){ tvo_export_line(L,ebuf,sizeof ebuf); fprintf(out,"LINE %s\n",ebuf); }
            }
            fprintf(out,"ENDFUNC\n");
        }
        fprintf(out,"END\n");
        fclose(out);
        if(getenv("TRV_HIR_EXPR_STATS")) fprintf(stderr,"HIRSTATS ir=%ld total=%ld\n",TRV_HIR_FN_IR,TRV_HIR_FN_TOTAL);
        fprintf(stderr,"[cc.c] exported TRVO %s (fns=%d globs=%d strs=%d)\n",argv[2],SYM.NFN,SYM.NGLOB,CG.NSTR);
        return 0;
    }
    /* TRV2 默认输出（ADR-17 切默认，3b.2，2026-11-24）；TRV_FORMAT=1 显式回退
     * TRV1（ADR-17：TRV1 容器只读，不再加功能——编译器侧保留出口供差分对照）。 */
    if(ASM.OUT_FMT_TRV2){
        if(!prog){return 1;}
        int rc=write_trv2(argv[2],prog,n);
        arena_reset(&PA_WRITE);     /* W4.1d B-4 P_WRITE_TEMP：chk/stream 的最后读者是 write_trv2 */
        if(rc==0)
            fprintf(stderr,"[cc.c] compiled %s: %d instructions -> %s (TRV2)\n",
                    argv[1],n,argv[2]);
        return rc;
    }
    /* 写 TRV1 */
    FILE*out=fopen(argv[2],"wb"); if(!out){perror("out");return 1;}
    fwrite("TRV1",1,4,out);
    put_u32(out,1); put_u32(out,n);
    {   /* 段数 = 字符串段 + 非零初始化的全局段 */
        int nseg=CG.NSTR;
        for(int i=0;i<SYM.NGLOB;i++){ Global*g=&SYM.GLOBS[i];
            int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
            if(nz) nseg++; }
        put_u32(out,nseg);
    }
    for(int i=0;i<n;i++) put_u32(out,PGW(i));
    /* 字符串段：每个地址一个 segment（起点 = 分配前的 STRBASE，不是当前值） */
    {
        int addr=CG.STRSEG_START;
        for(int i=0;i<CG.NSTR;i++){
            put_u32(out,addr); put_u32(out,CG.STRLEN[i]);
            fwrite(CG.STRSEG[i],1,CG.STRLEN[i],out);
            addr+=CG.STRLEN[i];
        }
    }
    /* 全局变量段（跳过全零：内存镜像天然为 0，省文件体积） */
    for(int i=0;i<SYM.NGLOB;i++){
        Global*g=&SYM.GLOBS[i];
        int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
        if(!nz) continue;
        put_u32(out,g->addr); put_u32(out,g->size);
        fwrite(g->data,1,(size_t)g->size,out);
    }
    fclose(out);
    if(getenv("TRV_HIR_EXPR_STATS"))
        fprintf(stderr,"HIRSTATS ir=%ld total=%ld\n",TRV_HIR_FN_IR,TRV_HIR_FN_TOTAL);
    fprintf(stderr,"[cc.c] compiled %s: %d instructions, %d strings, %d globals -> %s\n",argv[1],n,CG.NSTR,SYM.NGLOB,argv[2]);
    return 0;
}


