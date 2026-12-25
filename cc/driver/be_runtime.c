// clang-format off
/* be_runtime.c probe */
#ifndef TRV_BE_DRIVER_UNITY
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wundefined-internal"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>
#include "../cg/be_shared.h"
#include "../cg/be_cg_types.h"
#include "../cg/be_link_types.h"
#include "../cg/trirv_isa.h"
#include "../ctx.h"
#include "../type.c"
#include "../hir.c"
#include "../hir/hir_loader.h"
#define TRV_LEX_PP_UNITY 1
#include "../lex/lex_pp.c"
#undef TRV_LEX_PP_UNITY
#define TRV_BE_VIEW_PROTOS_COMMON 1
#define TRV_BE_VIEW_PROTOS_STATE 1
#define TRV_BE_VIEW_PROTOS_RECORD 1
#define TRV_BE_VIEW_PROTOS_EVAL 1
#define TRV_BE_VIEW_PROTOS_HIR 1
#include "../cg/be_standalone.h"
extern int HIR_INPUT_MODE;
extern char *symfn_name(int i);
extern Node *symfn_ast(int i);
extern HirlRec *symfn_hr(int i);
extern int symfn_has_fbody(int i);
extern int symfn_add_ast(Node *f, int kind);
static void hirl_strings_layout(void);
#endif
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

