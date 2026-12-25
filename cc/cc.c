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
/* ---- gen_func_hir 辅助：从 HIR 树求调用/常量/帧槽面 ---- */
static int hirl_has_any_call(HirNode *n){
    if(!n) return 0;
    if(n->op == H_CALL) return 1;
    if(hirl_has_any_call(n->a) || hirl_has_any_call(n->b) || hirl_has_any_call(n->c)) return 1;
    return 0;
}

static int hirl_has_call(HirNode *n){
    int i;
    if(!n) return 0;
    if(n->op == H_CALL){
        int sys = 0;
        if(n->sub != 1 && n->a && n->a->op == H_SYM && n->a->u.symref
           && is_syscall_name(n->a->u.symref->name)) sys = 1;
        if(!sys) return 1;
        if(hirl_has_call(n->a)) return 1;
        if(n->u.call) for(i = 0; i < n->u.call->nargs; i++)
            if(hirl_has_call(n->u.call->args[i])) return 1;
        return 0;
    }
    if(hirl_has_call(n->a) || hirl_has_call(n->b) || hirl_has_call(n->c)) return 1;
    return 0;
}

static int hirl_max_args(HirNode *n){
    int m = 0, v, i;
    if(!n) return 0;
    if(n->op == H_CALL && n->u.call && n->u.call->nargs > m) m = n->u.call->nargs;
    v = hirl_max_args(n->a); if(v > m) m = v;
    v = hirl_max_args(n->b); if(v > m) m = v;
    v = hirl_max_args(n->c); if(v > m) m = v;
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++){
            v = hirl_max_args(n->u.call->args[i]);
            if(v > m) m = v;
        }
    return m;
}

static void hirl_argblk_walk(HirNode *n, int depth, int *maxd){
    int i;
    if(!n) return;
    if(n->op == H_CALL){
        if(depth > *maxd) *maxd = depth;
        depth++;
    }
    hirl_argblk_walk(n->a, depth, maxd);
    hirl_argblk_walk(n->b, depth, maxd);
    hirl_argblk_walk(n->c, depth, maxd);
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++)
            hirl_argblk_walk(n->u.call->args[i], depth, maxd);
}

static int hirl_is_rec(Type *adt);

/* 聚合体 ABI 批 A：HIR 树的 sret 调用点缓冲编号（镜像 sret_slot_walk:10118）——
 * 每个「返回聚合体的 H_CALL」在 CG.LOC 追加合成 spilled 槽（is_static=1：跳过
 * spillbase 调整与寄存器分配），c->sret_buf 指向该槽的 H_FRAME 节点（地址语义，
 * hir.h 契约原文），sret_bytes 累计。合成槽的 off 在 CG.SRET_BASE 赋值后统一置
 * SRET_BASE+k*size（gen_func_hir 收尾）。返回 -1 = 内存不足。 */
static int hirl_sret_walk(HirNode *n, HirCtx *hc, int *cur, int *cnt){
    int i;
    if(!n) return 0;
    if(n->op == H_CALL && n->u.call){
        HirCall *c = n->u.call;
        /* 装载路径的 c->fty 为空（HIR 文本只有返回类型）——节点 ty 即返回类型
           （hir_call 对 fty 也取 type_ret 作 n->ty，两路径同源）。 */
        Type *rt = c->fty ? type_ret(c->fty) : n->ty;
        if(rt && hirl_is_rec(rt)){
            /* 聚合体 ABI 批 C 改形：无条件暂存（镜像 legacy sret_slot_walk:10118——
               缓冲是调用方帧内的消费端产物，不由生产者指定） */
            LocVar *v = loc_new();
            HirNode *b;
            if(!v) return -1;
            v->name = "__sretbuf";
            v->ty = "int*";
            v->adt = rt;                          /* 缓冲尺寸 = 结构体本身（收尾循环用） */
            v->spilled = 1;
            v->is_static = 1;                     /* 跳过 spillbase 调整与寄存器分配（hir_sret_buf_walk 同） */
            v->scope = CG.CUR_SCOPE;
            b = hir_new(hc, H_FRAME);
            if(!b) return -1;
            b->u.slot = (int)(v - CG.LOC);
            b->ty = type_ptr(CX.types, rt, 0);
            c->sret_buf = b;
            (*cnt)++;
            *cur += (int)type_size(rt);
        }
        for(i = 0; i < c->nargs; i++)
            if(hirl_sret_walk(c->args[i], hc, cur, cnt)) return -1;
    }
    if(hirl_sret_walk(n->a, hc, cur, cnt)) return -1;
    if(hirl_sret_walk(n->b, hc, cur, cnt)) return -1;
    if(hirl_sret_walk(n->c, hc, cur, cnt)) return -1;
    return 0;
}

/* 聚合体 ABI 批 A：__sretptr 插在形参与局部之间后，局部槽的 CG.LOC 下标 = 槽号+1；
 * H_LOCAL/H_FRAME 的 u.slot（生产者槽号）同步重映射。只动这两类节点——H_S_EVAL 的
 * u.slot 是 ±1 步长，不是槽号。返回 -1 = 内存不足（本遍不分配，恒 0；签名对称）。 */
static int hirl_remap_slots(HirNode *n, int nparams){
    int i;
    if(!n) return 0;
    if((n->op == H_LOCAL || n->op == H_FRAME) && n->u.slot >= nparams) n->u.slot++;
    if(n->op == H_CALL && n->u.call){
        for(i = 0; i < n->u.call->nargs; i++)
            if(hirl_remap_slots(n->u.call->args[i], nparams)) return -1;
    }
    if(hirl_remap_slots(n->a, nparams)) return -1;
    if(hirl_remap_slots(n->b, nparams)) return -1;
    if(hirl_remap_slots(n->c, nparams)) return -1;
    return 0;
}

static void hirl_collect_consts(HirNode *n){
    int i;
    if(!n || CG.CC_N >= CC_MAX) return;
    if(n->op == H_CONST){
        if(n->sub == -1) return;
        {
            tri_wide v = hr_wide_of(n->u.w);
            tri_wide av = v < 0 ? -v : v;
            if(av > 1093){
                for(i = 0; i < CG.CC_N; i++) if(CG.CC_V[i] == v) return;
                CG.CC_V[CG.CC_N++] = v;
            }
        }
        return;
    }
    hirl_collect_consts(n->a);
    hirl_collect_consts(n->b);
    hirl_collect_consts(n->c);
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++) hirl_collect_consts(n->u.call->args[i]);
}

static void hirl_mark_frames(HirNode *n, int *flag, int nslots){
    int i;
    if(!n) return;
    if(n->op == H_FRAME && n->u.slot >= 0 && n->u.slot < nslots) flag[n->u.slot] = 1;
    /* test66 小批：值位置复合赋值（CADD/CSUB）的 __cmpd 槽（u.slot 1 基）必须落栈——
     * cv3 发射器以 h->off 走帧偏移，寄存器常驻会把地址暂存写进帧首（镜像 M3
     * collect_decls 对这些槽的直接 h->spilled=1）。 */
    if(n->op == H_BIN && hirl_cbin_sub(n->sub)
       && n->u.slot >= 1 && n->u.slot <= nslots) flag[n->u.slot - 1] = 1;
    hirl_mark_frames(n->a, flag, nslots);
    hirl_mark_frames(n->b, flag, nslots);
    hirl_mark_frames(n->c, flag, nslots);
    if(n->op == H_CALL && n->u.call)
        for(i = 0; i < n->u.call->nargs; i++)
            hirl_mark_frames(n->u.call->args[i], flag, nslots);
}

/* HIR 语句链是否以 H_S_RETURN 收尾（镜像 ends_with_return 的 AST 判定）。 */
static int hirl_ends_return(HirNode *n){
    if(!n) return 0;
    if(n->op == H_S_RETURN) return 1;
    if(n->op == H_S_SEQ && n->b) return hirl_ends_return(n->b);
    return 0;
}

static int hirl_slot_type_spilled(Type *adt){
    int k;
    if(!adt) return 0;
    k = type_kind(adt);
    if(k == TY_ARRAY) return 1;
    if(is_char_t(adt)) return 1;
    if(k == TY_BOOL) return 1;
    if(k == TY_BITINT) return 1;
    if(k == TY_STRUCT || k == TY_UNION) return 1;
    if(k == TY_TINT2 || k == TY_TBOOL) return 1;
    if(is_va_list_t(adt)) return 1;
    if(type_is_volatile(adt)) return 1;
    return 0;
}

static int hirl_is_rec(Type *adt){
    int k = adt ? type_kind(adt) : TY_VOID;
    return k == TY_STRUCT || k == TY_UNION;
}

/* 通用 gen_func_hir：逐条镜像 gen_func 的帧布局/寄存器/形参装载/序言尾声，函数体走既有的
 * hr_emit_expr（与 C 文本路径的 gen_stmt 由 hir_dual 证明指令序相同）。 */
static void gen_func_hir(HirlRec *rec){
    HirFunction *hf;
    Type *oren;
    int i, k, pscope, spill = 0, ns = 0, fspill = 0, r;
    int anycall, hascall, arg_maxd = 0, narg_slots, argsz, sret_bytes = 0;
    int call_bytes, framesize, need_frame, abase, savbase, spillbase;
    int sregs[16];
    int nslots;
    int *addr_flag = NULL;
    if(!rec){ fprintf(stderr, "trirv_cc: internal: gen_func_hir 收到空记录\n"); exit(1); }
    hf = &rec->hfn;
    memset(CG.USEDREG, 0, sizeof(CG.USEDREG));
    CG.NLOC = 0; CG.CMPD_USED = 0; CG.NLOOP = 0;
    CG.CURFN = rec->name; CG.NFIXED = rec->nparams;
    CG.HIR_CALL_DEPTH = 0; CG.NVMTV = 0;
    for(i = 0; i < 256; i++) CG.VLA_MARK[i] = -1;
    CG.NBLK = 0; CG.NGOTOL = CG.NGOTOG = 0;
    CG.NSCOPE = 0; scope_new(-1); pscope = scope_new(0); CG.CUR_SCOPE = pscope;
    CG.FUNC_EPILOGUE = newlbl("epi");
    anycall = hirl_has_any_call(hf->body);
    hascall = hirl_has_call(hf->body);
    oren = rec->ret_adt;
    /* 聚合体 ABI 批 A：FUNC_SRET 从 AST 推导（gen_func:15221 同形）；装载路径（批 C）
     * 的合成节点 fx 为空时暂按 0。 */
    CG.FUNC_SRET = (oren && hirl_is_rec(oren)) ? 1 : 0;
    CG.FUNC_RET_BYTES = CG.FUNC_SRET ? (int)type_size(oren) : 0;
    CG.FUNC_RET_ADT = oren;
    CG.FUNC_RET_BITW = 0; CG.FUNC_RET_BITS = 0;
    if(oren && type_kind(oren) == TY_BITINT){
        CG.FUNC_RET_BITW = oren->bit_width;
        CG.FUNC_RET_BITS = oren->bit_signed;
    }
    CG.FUNC_RET_BOOL = oren && type_kind(oren) == TY_BOOL;
    abase = CG.FUNC_SRET ? 1 : 0;                       /* sret 占 a0（gen_func:15228 同形） */
    pp_set(!anycall && !rec->variadic, rec->nparams);
    nslots = hf->nslots;
    addr_flag = calloc((size_t)(nslots ? nslots : 1), sizeof(int));
    if(!addr_flag){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
    hirl_mark_frames(hf->body, addr_flag, nslots);
    for(i = 0; i < nslots; i++){
        HirSlot *sl = &hf->slots[i];
        LocVar *v = loc_new();
        v->name = rec->slot_names[i];
        v->ty = NULL;                            /* 类型串留空：HIR 发射只读 adt */
        v->adt = sl->ty;
        v->scope = pscope;
        v->spilled = 0;
        if(hirl_slot_type_spilled(sl->ty)) v->spilled = 1;
        if(addr_flag[i]) v->spilled = 1;
        if(sl->kind == H_SLOT_PARAM){
            int isarr = v->adt && type_kind(v->adt) == TY_ARRAY;
            int isrec = v->adt && (type_kind(v->adt) == TY_STRUCT || type_kind(v->adt) == TY_UNION);
            if(!anycall && !isarr && !is_char_t(v->adt)
               && !(v->adt && type_kind(v->adt) == TY_BOOL) && !isrec
               && !type_is_volatile(v->adt) && i < 8 - abase){
                v->reg = 10 + abase + i;
                reg_take(v->reg);
            }
        }
    }
    CG.CUR_SCOPE = pscope;
    free(addr_flag);
    /* 聚合体 ABI 批 A：sret 函数的 __sretptr 槽——必须排在形参之后、局部之前
       （gen_func:15375 同律「必须排在形参之后：下面按 LOC[i] 索引形参」：prologue
       参数循环按形参序号索引 CG.LOC[i]，插在最前会把 a1 写进 __sretptr 槽并吃掉
       首形参装载）。槽表序 = 形参→局部，插入后局部槽的 CG.LOC 下标 = 槽号+1，
       H_LOCAL/H_FRAME 的 u.slot 同步重映射（hirl_remap_slots）。 */
    CG.FUNC_SRET_LOC = -1;
    if(CG.FUNC_SRET){
        LocVar svb, *vb = loc_new();
        if(!vb){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
        vb->name = "__sretptr"; vb->ty = "int*";
        vb->adt = type_ptr(CX.types, slot_int_t(), 0);
        vb->spilled = 1; vb->scope = pscope;
        svb = *vb;                              /* 后移会覆写 vb 本体，先拷走 */
        for(i = CG.NLOC - 1; i > rec->nparams; i--) CG.LOC[i] = CG.LOC[i - 1];
        CG.LOC[rec->nparams] = svb;
        CG.FUNC_SRET_LOC = rec->nparams;
        if(hirl_remap_slots(hf->body, rec->nparams)){
            fprintf(stderr, "trirv_cc: out of memory\n"); exit(125);
        }
    }
    for(i = 0; i < CG.NLOC; i++)
        if(!CG.LOC[i].is_static && !CG.LOC[i].spilled
           && ((CG.LOC[i].adt && type_kind(CG.LOC[i].adt) == TY_TINT2)
               || (CG.LOC[i].adt && type_kind(CG.LOC[i].adt) == TY_TBOOL)
               || (CG.LOC[i].adt && type_kind(CG.LOC[i].adt) == TY_BITINT)))
            CG.LOC[i].spilled = 1;
    for(i = 0; i < CG.NLOC; i++){
        if(CG.LOC[i].is_static) continue;
        if(CG.LOC[i].spilled){
            if(CG.LOC[i].reg > 0){ CG.USEDREG[CG.LOC[i].reg] = 0; CG.LOC[i].reg = 0; }
            continue;
        }
        if(CG.LOC[i].reg > 0) continue;
        r = reg_alloc_persistent();
        if(r < 0) CG.LOC[i].spilled = 1;
        else CG.LOC[i].reg = r;
    }
    for(i = 0; i < CG.NLOC; i++)
        if(!CG.LOC[i].is_static && CG.LOC[i].spilled){
            if(!CG.LOC[i].adt){
                fprintf(stderr, "trirv_cc: internal: spilled local '%s' has no semantic type\n", CG.LOC[i].name);
                exit(1);
            }
            CG.LOC[i].off = spill;
            spill += (int)type_size(CG.LOC[i].adt);
        }
    if(getenv("TRV_DUMP_LOC")) for(i=0;i<CG.NLOC;i++)
        fprintf(stderr,"[hir-loc] %-12s ty=%-16s sp=%d off=%d reg=%d static=%d\n",CG.LOC[i].name,CG.LOC[i].ty,CG.LOC[i].spilled,CG.LOC[i].off,CG.LOC[i].reg,CG.LOC[i].is_static);
    CG.CC_N = 0;
    hirl_collect_consts(hf->body);
    if(!CG.PP_SAVED && CG.CC_N > 0){
        static int scout[6] = {9, 22, 23, 24, 25, 26};
        int got = 0;
        for(i = 0; i < 6 && got < CG.CC_N; i++)
            if(!CG.USEDREG[scout[i]]){ CG.USEDREG[scout[i]] = 1; CG.CC_R[got++] = scout[i]; }
        CG.CC_N = got;
    } else CG.CC_N = 0;
    ns = 0;
    if(CG.PP_SAVED){
        for(k = 0; k < CG.reg_pool_n; k++)
            if(CG.USEDREG[CG.PP_POOL[k]]) sregs[ns++] = CG.PP_POOL[k];
    } else {
        for(k = 0; k < CG.CC_N; k++) sregs[ns++] = CG.CC_R[k];
    }
    need_frame = hascall || spill > 0 || ns > 0 || fspill > 0;
    savbase = 0;
    spillbase = ns * 9;
    CG.FSPILL_OFF = fspill ? spillbase + spill : -1;
    CG.CSAVE_OFF = spillbase + spill + fspill;
    CG.ARG_OFF = CG.CSAVE_OFF + TPOOL_CAP * 9;
    narg_slots = 8;
    { int ma = hirl_max_args(hf->body); if(ma > narg_slots) narg_slots = ma + 2; }
    hirl_argblk_walk(hf->body, 0, &arg_maxd);
    /* 聚合体 ABI 批 A：sret 调用点缓冲编号（在 CG.LOC 已含参数/局部后、帧布局前）；
       *cur 的起点 = 0，sret_bytes 由 cnt 个槽各 ret 尺寸累计——合成槽的 off 在
       CG.SRET_BASE 赋值后统一置（见下方收尾循环）。 */
    { int sc = 0;
      if(hirl_sret_walk(hf->body, rec->hc, &sret_bytes, &sc)){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
    }
    argsz = narg_slots * 9;
    CG.ARG_SZ = argsz;
    CG.SRET_BASE = hascall ? (CG.ARG_OFF + (arg_maxd + 1) * argsz) : CG.CSAVE_OFF;
    /* 聚合体 ABI 批 A：合成 sret 槽的 off = SRET_BASE + k*size（不占 spill 区，遍历
       CG.LOC 里名字 __sretbuf 的合成槽，按 is_static 槽的顺序即 walk 顺序）。 */
    { int soff = 0;
      for(i = 0; i < CG.NLOC; i++)
          if(CG.LOC[i].is_static && CG.LOC[i].spilled && CG.LOC[i].adt
             && CG.LOC[i].name && !strcmp(CG.LOC[i].name, "__sretbuf")){
              CG.LOC[i].off = CG.SRET_BASE + soff;
              soff += (int)type_size(CG.LOC[i].adt);
          }
    }
    call_bytes = (hascall ? (TPOOL_CAP * 9 + (arg_maxd + 1) * argsz) : 0) + sret_bytes;
    framesize = 18 + ns * 9 + spill + fspill + call_bytes;
    CG.CUR_FRAME = need_frame ? framesize : -1;
    if(getenv("TRV_DUMP_CC"))
        fprintf(stderr, "[cc] %s: CC_N=%d ns=%d spill=%d hascall=%d need_frame=%d\n",
                rec->name, CG.CC_N, ns, spill, hascall, need_frame);
    if(need_frame){
        emit_ldst("SW", 8, 0, 2);
        if(hascall) emit_ldst("SW", 1, 9, 2);
        emit_ri("ADDI", FP, SP, 18);
        for(k = 0; k < ns; k++) emit_ldst("SW", sregs[k], savbase + k * 9, 8);
        if(framesize > 0){
            if(framesize <= 1093) emit_ri("ADDI", SP, SP, framesize);
            else { load_imm(SCRATCH, framesize); emit_rr("ADD", SP, SP, SCRATCH); }
        }
    }
    if(need_frame) for(i = 0; i < CG.NLOC; i++)
        if(CG.LOC[i].spilled && !CG.LOC[i].is_static) CG.LOC[i].off += spillbase;
    CG.TDN = 0;
    if(CG.FUNC_SRET) store_off(10, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t());   /* a0→__sretptr（15378 同形） */
    for(i = 8 - abase; i < rec->nparams; i++){
        LocVar *v = &CG.LOC[i];
        int rr = tacq();
        load_off(rr, 31, i * 9, slot_int_t());
        if(hirl_is_rec(v->adt)){
            int dst = tacq();
            addr_add_off(dst, 8, v->off);
            copy_words(dst, rr, (long long)type_size(v->adt));
        } else if(v->spilled) store_off(rr, 8, v->off, v->adt);
        else emit_ri("ADDI", v->reg, rr, 0);
        CG.TDN = 0;
    }
    for(i = 0; i < CG.CC_N; i++) load_imm128(CG.CC_R[i], (tri_wide)CG.CC_V[i]);
    CG.TDN = 0;
    for(i = 0; i < rec->nparams && i < 8 - abase; i++){
        LocVar *v = &CG.LOC[i];
        if(hirl_is_rec(v->adt)){
            int dst = tacq(), src = tacq();
            addr_add_off(dst, 8, v->off);
            emit_ri("ADDI", src, 10 + i + abase, 0);
            copy_words(dst, src, (long long)type_size(v->adt));
            CG.TDN = 0;
        } else if(v->spilled){
            if(is_char_t(v->adt) || (v->adt && type_kind(v->adt) == TY_BOOL)
               || (v->adt && type_kind(v->adt) == TY_TINT2)
               || (v->adt && type_kind(v->adt) == TY_TBOOL)
               || (v->adt && type_kind(v->adt) == TY_BITINT)){
                int rr = tacq();
                emit_ri("ADDI", rr, 10 + i + abase, 0);
                store_off(rr, 8, v->off, v->adt);
                CG.TDN = 0;
            } else {
                store_off(10 + i + abase, 8, v->off, v->adt);
            }
        } else if(v->reg != 10 + abase + i){
            emit_ri("ADDI", v->reg, 10 + i + abase, 0);
        }
    }
    CG.TDN = 0;
    CG.TN = 7;
    for(r = 10; r < 18; r++)
        if(!CG.USEDREG[r] && CG.TN < TPOOL_CAP) CG.TPOOL[CG.TN++] = r;
    CG.TY_ANNOT = 1;
    CG.TDN = 0;
    hr_emit_expr(hf->body);
    CG.TDN = 0;
    CG.TY_ANNOT = 0;
    if(!hirl_ends_return(hf->body)) emit_ri("ADDI", 10, ZERO, 0);
    lbl(CG.FUNC_EPILOGUE);
    if(need_frame){
        for(k = 0; k < ns; k++) emit_ldst("LW", sregs[k], savbase + k * 9, 8);
        if(hascall) emit_ldst("LW", 1, -9, 8);
        emit_ri("ADDI", SP, FP, -18);
        emit_ldst("LW", 8, 0, 2);
    }
    emit_jalr0(ZERO,RA);
    free(hf->slots);
    hf->slots = NULL;
    if(rec->hc){ hir_ctx_free(rec->hc); rec->hc = NULL; }
}

#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_asm.c"
#undef TRV_BE_ASM_OBJ_UNITY

/* 导入单元代码行里的 &__str_<k> → &__strimp_<base+k>（2026-12-05 根修）。
 * k 是该 TRVO 自己的 STR 序号，base 是本单元首条 STR 在合并 STRSEG 里的下标。
 * 此前的做法是读 STR 记录时去改写「已在 TVO_OUT 里的行」——而 TRVO 的 STR 记录排在
 * FUNC 之前，本单元的代码行当时还不存在，于是永远错过自己的改名，反被后面导入的、
 * 恰好有同号 STR 的单元改错；没人改名的落到合并 STRSEG 的前缀（= 首个导入单元的串）。
 * 生产拓扑（libc + musl + rt）实测：rt 的 strerror/perror/"%s" 的 "(null)" 整体错位一格，
 * libc 的 OOM 提示变成 rt 的 "(null)"。只认 "&__str_" + 数字 + 非数字边界
 * （&__str_1 与 &__str_12 不互混；&__strimp_ 第 7 字符是 'i'，不会当成 &__str_）。
 * 返回新串并释放 line；无引用时原样返回 line。 */
static char*tvo_str_rename(char *line,int base){
    size_t cap=strlen(line); int nref=0; size_t i;
    for(i=0;i+7<=cap;i++)
        if(line[i]=='&'&&!strncmp(line+i,"&__str_",7)&&line[i+7]>='0'&&line[i+7]<='9') nref++;
    if(!nref) return line;
    cap+=16*(size_t)nref+1;
    char*out=malloc(cap); size_t w=0;
    for(i=0;line[i];){
        if(line[i]=='&'&&!strncmp(line+i,"&__str_",7)&&line[i+7]>='0'&&line[i+7]<='9'){
            int k=atoi(line+i+7);
            w+=(size_t)snprintf(out+w,cap-w,"&__strimp_%d",k+base);
            i+=7; while(line[i]>='0'&&line[i]<='9') i++;
            continue;
        }
        out[w++]=line[i++];
    }
    out[w]=0; free(line); return out;
}
/* 导出端归一：OUT 里的 &__strimp_<j> 写成 &__str_<j>（j 不变——导出的 STR 记录就是整份
 * STRSEG，j 即本文件的 STR 序号）。导入单元的函数是转发闭包（A5a），其代码在 OUT 里
 * 是 &__strimp_；不归一的话下游会把它当「已改名」跳过，落到错误地址。 */
static void tvo_export_line(const char*L,char*buf,size_t cap){
    size_t w=0;
    for(;*L&&w+1<cap;){
        if(L[0]=='&'&&!strncmp(L,"&__strimp_",10)&&w+8<cap){
            memcpy(buf+w,"&__str_",7); w+=7; L+=10; continue;
        }
        if(L[0]=='&'&&!strncmp(L,"&__strocc_",10)){
            int o=atoi(L+10);
            int k=(o>=0&&o<CG.NOCC&&CG.OCC_K[o]>=0)?CG.OCC_K[o]:0;
            int n=snprintf(buf+w,cap-w,"&__str_%d",k);
            if(n<0||(size_t)n>=cap-w) return;
            w+=(size_t)n;
            const char*d=L+10; while(*d>='0'&&*d<='9')d++;
            L=d;
            continue;
        }
        buf[w++]=*L++;
    }
    buf[w]=0;
}
/* 把行内所有 _L<数字> token 改写为 _X<seq>_<数字>（定义与引用同形，全改）。
 * 标签出现在两种位置：行首 "LABEL:" 与跳转目标操作数。数字边界用
 * 非字母数字判定，_L1 与 _L12 不会互混。 */
static char*tvo_relabel(const char*line){
    size_t cap=strlen(line)*2+32;
    char*out=malloc(cap); size_t w=0;
    for(size_t i=0;line[i];){
        if(line[i]=='_'&&line[i+1]=='L'&&isdigit((unsigned char)line[i+2])){
            size_t j=i+2;
            while(isdigit((unsigned char)line[j])) j++;
            /* 前一个字符不能是标识符字符（避免 xy_L1 误改） */
            int prev_id=(i>0)&&(isalnum((unsigned char)line[i-1])||line[i-1]=='_');
            if(!prev_id){
                int orign=atoi(line+i+2);        /* 原编号，保留进新名 */
                w+=(size_t)snprintf(out+w,cap-w,"_X%d_%d",LINK.TVO_SEQ,orign);
                i=j; continue;
            }
        }
        /* 转发闭包再导入：前一跳已改名的 _X<unit>_<rest> 局部标签必须再次换前缀，
         * 否则与本次另一函数刚生成的 _X<TVO_SEQ>_<n> 撞名（tail S2 拒同一标签定义两次）。 */
        if(line[i]=='_'&&line[i+1]=='X'&&isdigit((unsigned char)line[i+2])){
            size_t j=i+2;
            int prev_id=(i>0)&&(isalnum((unsigned char)line[i-1])||line[i-1]=='_');
            if(!prev_id){
                while(isdigit((unsigned char)line[j])) j++;
                if(line[j]=='_'){
                    j++;
                    while(isalnum((unsigned char)line[j])||line[j]=='_') j++;
                    w+=(size_t)snprintf(out+w,cap-w,"_X%d_%.*s",LINK.TVO_SEQ,
                                        (int)(j-i-1),line+i+1);
                    i=j; continue;
                }
            }
        }
        out[w++]=line[i++];
    }
    out[w]=0;
    return out;
}
/* 用户源标签（C 的 goto 标签，如 musl memccpy/stpncpy 的 tail:）也须按单元改名：
 * 旧实现只改 _L<数字>，两个库单元各有 tail: 时 TRVO 导入后同一标签定义两次（tail S2 拒）。
 * 预扫收集本单元 LINE 里的用户标签，改写定义与分支/JAL zero 目标为 _X<seq>_<name>；
 * 仅分支/跳转目标改写，不碰 &符号取址与函数调用。 */
static int tvo_ulabel_gen(const char *s, size_t n){
    if(n<2||s[0]!='_') return 0;
    if(s[1]=='L'&&n>2&&isdigit((unsigned char)s[2])) return 1;
    if(s[1]=='X'&&n>2&&isdigit((unsigned char)s[2])) return 1;
    return 0;
}
static int tvo_ulabel_is_branch(const char *op){
    return !strcmp(op,"BEQ")||!strcmp(op,"BNE")||!strcmp(op,"BLT")||
           !strcmp(op,"BGE")||!strcmp(op,"BLTU")||!strcmp(op,"BGEU");
}
static char*tvo_ulabel_rename(char *line,char **labs,int nlabs){
    if(!labs||nlabs<=0) return line;
    char *p=line; while(*p==' '||*p=='\t') p++;
    size_t L=strlen(p);
    while(L&&(p[L-1]=='\n'||p[L-1]=='\r')) L--;
    if(L&&p[L-1]==':'){                       /* label definition */
        size_t i=0; while(i+1<L&&(isalnum((unsigned char)p[i])||p[i]=='_')) i++;
        if(i==L-1&&i>0){
            for(int k=0;k<nlabs;k++) if(strlen(labs[k])==i&&!strncmp(labs[k],p,i)){
                char buf[512];
                snprintf(buf,sizeof buf,"%.*s",(int)(p-line),line);
                size_t w=strlen(buf);
                snprintf(buf+w,sizeof(buf)-w,"_X%d_%s:",LINK.TVO_SEQ,labs[k]);
                return strdup(buf);
            }
        }
        return line;
    }
    char op[32]; int n=0;
    if(sscanf(p,"%31s%n",op,&n)<1) return line;
    int branch=tvo_ulabel_is_branch(op);
    int jal0=0;
    if(!strcmp(op,"JAL")){                     /* JAL zero, label = goto；JAL ra, fn 不改 */
        const char *q=p+3; while(*q==' '||*q=='\t') q++;
        if(!strncmp(q,"zero",4)&&(q[4]==','||q[4]==' '||q[4]=='\t')) jal0=1;
    }
    if(!branch&&!jal0) return line;
    /* 目标操作数必在行尾：匹配完整尾 token 是否属于本地标签集 */
    size_t e=L; while(e>0&&(p[e-1]==' '||p[e-1]=='\t')) e--;
    size_t b=e; while(b>0&&(isalnum((unsigned char)p[b-1])||p[b-1]=='_')) b--;
    if(b==e) return line;
    for(int k=0;k<nlabs;k++){
        size_t ln=strlen(labs[k]);
        if(ln==e-b&&!strncmp(labs[k],p+b,ln)){
            size_t pre=p-line+b;
            size_t need=pre+strlen("_X_")+ln+4+strlen(labs[k])+8;
            char *out=malloc(need); if(!out) return line;
            memcpy(out,line,pre); out[pre]=0;
            char tail[64]; snprintf(tail,sizeof tail,"_X%d_%s",LINK.TVO_SEQ,labs[k]);
            snprintf(out+pre,need-pre,"%s%.*s",tail,(int)(L-e),p+e);
            return out;
        }
    }
    return line;
}
/* 读一整行 TRVO 记录，不限长（GLOB 的 hex 初值可以很长；此前 fgets 的 1024 字缓冲把它
   截断，超长全局的初值后半段静默丢失）。返回 0 = EOF。行存 TVO_LINE（含换行）。 */
static int tvo_getline(FILE*fp){
    size_t n=0;
    for(;;){
        if(n+1024>=LINK.CAPTVO_LINE){ LINK.CAPTVO_LINE=LINK.CAPTVO_LINE?LINK.CAPTVO_LINE*2:4096; LINK.TVO_LINE=realloc(LINK.TVO_LINE,LINK.CAPTVO_LINE); }
        if(!fgets(LINK.TVO_LINE+n,1024,fp)){ if(!n) return 0; break; }
        n+=strlen(LINK.TVO_LINE+n);
        if(n&&LINK.TVO_LINE[n-1]=='\n') break;
    }
    return 1;
}
static void tvo_static_add(const char*name){
    if(LINK.NTVO_ST>=LINK.CAPTVO_ST){ LINK.CAPTVO_ST=LINK.CAPTVO_ST?LINK.CAPTVO_ST*2:16; LINK.TVO_ST=realloc(LINK.TVO_ST,(size_t)LINK.CAPTVO_ST*64); }
    snprintf(LINK.TVO_ST+64*LINK.NTVO_ST,64,"%s",name); LINK.NTVO_ST++;
}
static int tvo_static_idx(const char*s,size_t n){
    for(int k=0;k<LINK.NTVO_ST;k++) if(strlen(LINK.TVO_ST+64*k)==n&&!strncmp(LINK.TVO_ST+64*k,s,n)) return k;
    return -1;
}
static char*tvo_static_rename(char *line){
    if(!LINK.NTVO_ST) return line;
    size_t cap=strlen(line); int hit=0; size_t i,j;
    for(i=0;line[i];){
        if(isalnum((unsigned char)line[i])||line[i]=='_'){ j=i; while(isalnum((unsigned char)line[j])||line[j]=='_') j++;
            if(tvo_static_idx(line+i,j-i)>=0) hit++; i=j; } else i++;
    }
    if(!hit) return line;
    cap+=32*(size_t)hit+1;
    char*out=malloc(cap); size_t w=0;
    for(i=0;line[i];){
        if(isalnum((unsigned char)line[i])||line[i]=='_'){ j=i; while(isalnum((unsigned char)line[j])||line[j]=='_') j++;
            int k=tvo_static_idx(line+i,j-i);
            if(k>=0) w+=(size_t)snprintf(out+w,cap-w,"_XF%d_%s",LINK.TVO_UNIT,LINK.TVO_ST+64*k);
            else { memcpy(out+w,line+i,j-i); w+=j-i; }
            i=j; continue; }
        out[w++]=line[i++];
    }
    out[w]=0; free(line); return out;
}
/* GLOB 记录解析：<name> <tylen> <ty（含空白）> <size> <align> <hex>。类型字段带长度前缀，
 * 不再按空白分词；尺寸/对齐随记录走。 */
static int tvo_glob_parse(char *line,char *name,size_t ncap,char **ty,int *size,int *align,char **hex){
    char *p=line; while(*p&&*p!=' ') p++; while(*p==' ') p++;     /* 跳过关键字 */
    char *nm=p; while(*p&&*p!=' ') p++; if(!*p) return 0; *p++=0;
    snprintf(name,ncap,"%s",nm);
    while(*p==' ') p++;
    if(!(*p>='0'&&*p<='9')) return 0;
    int tylen=atoi(p); while(*p>='0'&&*p<='9') p++;
    while(*p==' ') p++;
    if(tylen<=0||strlen(p)<(size_t)tylen) return 0;
    *ty=p; p+=tylen; if(*p!=' ') return 0; *p=0;                  /* 类型串在此截断 */
    p++; while(*p==' ') p++;
    if(!(*p>='0'&&*p<='9')) return 0;
    *size=atoi(p); while(*p>='0'&&*p<='9') p++;
    while(*p==' ') p++;
    if(!(*p>='0'&&*p<='9')) return 0;
    *align=atoi(p); while(*p>='0'&&*p<='9') p++;
    while(*p==' ') p++;
    *hex=p;
    size_t L=strlen(p); while(L&&(p[L-1]=='\n'||p[L-1]=='\r')) p[--L]=0;
    return 1;
}
/* FUNC <name> <nparams> [v] [static] 的手工扫描：guest 运行库的 sscanf 是极简实现
 * （无 %c/%n），用它会令自举 stage1 与宿主行为分叉（L3 stage2 实测 exit 2）。
 * 返回 -1 = 坏记录；0 = 有效；1 = 有效且 static。*variadic 写 0/1（可传 NULL 忽略）。
 * 不用位标志：本征方言里 & 是逐 trit 取 min，1 & 4 == 1——按位判标志在 guest 上恒真
 * （2026-12-05 实测：导入函数全被当成 static 改名，sprintf/printf 全部 undefined reference）。 */
static int tvo_func_flags(const char*line,char*rname,size_t rcap,int*variadic){
    const char*q=strchr(line,' ');              /* "FUNC" 之后 */
    if(!q) return -1;
    while(*q==' ') q++;                         /* 名字（标识符，无空白） */
    const char*nm=q; while(*q&&*q!=' ') q++;
    size_t nl=(size_t)(q-nm);
    if(!nl||nl>=100||!*q) return -1;
    if(rcap) { memcpy(rname,nm,nl); rname[nl]=0; }
    if(variadic) *variadic=0;
    while(*q==' ') q++;                         /* 形参数（以 PARAM 记录为准，这里只越过） */
    int np=atoi(q); while(*q>='0'&&*q<='9') q++;
    (void)np;
    while(*q==' '||*q=='\t') q++;
    if(q[0]=='v'&&(q[1]==0||q[1]==' '||q[1]=='\t'||q[1]=='\n'||q[1]=='\r')){
        if(variadic) *variadic=1;
        q++; while(*q==' '||*q=='\t') q++;
    }
    if(!strncmp(q,"static",6)&&(q[6]==0||q[6]==' '||q[6]=='\t'||q[6]=='\n'||q[6]=='\r')) return 1;
    return 0;
}
/* .trvo 的 PARAM 记录按到达顺序先收进这样的表（DEF-TRVO-PARAM-01）：收的时候不按下标定位，
 * ENDFUNC 时核对下标集合恰为 0..n-1，再按实际个数建形参表。 */
typedef struct { int idx; char *name; char *ty; } TvoPRec;
/* PARAM <i> <name> <tylen> <ty>（类型带长度前缀，同 GLOB）拆解，在 line 上原地切断。
 * 返回 0 = 记录坏（下标 / 长度不是十进制整数、缺名字、类型长度不符）。 */
static int tvo_param_parse(char *line,TvoPRec *pr){
    char *q=line+6;
    if(!(*q>='0'&&*q<='9')) return 0;
    pr->idx=atoi(q); while(*q>='0'&&*q<='9') q++; while(*q==' ') q++;
    pr->name=q; while(*q&&*q!=' ') q++; if(!*q) return 0; *q++=0;
    while(*q==' ') q++;
    if(!(*q>='0'&&*q<='9')) return 0;
    int tl=atoi(q); while(*q>='0'&&*q<='9') q++; while(*q==' ') q++;
    if(tl<=0||strlen(q)<(size_t)tl) return 0;
    pr->ty=q; q[tl]=0;
    return 1;
}
static void tvo_import(const char*path){
    FILE*fp=fopen(path,"r"); if(!fp){perror(path);exit(1);}
    if(!tvo_getline(fp)||strncmp(LINK.TVO_LINE,"TRVO",4)!=0){
        fprintf(stderr,"link error: %s is not TRVO\n",path); exit(1);
    }
    int tvo_variadic=0;          /* 当前 FUNC 行的变参标志（FUNC name nparams [v] [static]） */
    int str_base=CG.NSTR;           /* 本单元首条 STR 在合并 STRSEG 里的下标（tvo_str_rename） */
    char *gname=NULL;            /* 最近一条被接受的 GLOB 的名字副本（RELOC 记录归属它） */
    /* LBLBASE 死码清理（2026-11-22 A5b）：主流程 LBL=0 重置令导入端续接失效
     * （防冲突实际靠 tvo_relabel 的 _X<seq>_ 改写）。格式字段保留兼容旧文件，
     * 导入端不再累加。 */
    LINK.NTVO_ST=0; LINK.TVO_UNIT++;       /* 每个导入单元一个 static 函数命名空间 */
    /* 预扫一遍，先收齐本单元全部 static 函数名与用户源标签（goto label）。
     * static 改名靠「已登记的名字表」逐行匹配，单遍流式导入只认得出向后引用
     * （2026-12-05 实测：插桩 libc 的 hs_take→hs_app；现已同时改为硬错误，见 asm_line 的 ASM_FINAL）。
     * 用户标签（非 _L/_X 生成名）也要按单元改名：musl memccpy/stpncpy 都有 tail:。 */
    char **ulabs=NULL; int nulabs=0, culabs=0;
    while(tvo_getline(fp)){
        if(!strncmp(LINK.TVO_LINE,"FUNC ",5)){
            char sn[224];
            if(tvo_func_flags(LINK.TVO_LINE,sn,sizeof sn,NULL)==1) tvo_static_add(sn);
        } else if(!strncmp(LINK.TVO_LINE,"LINE ",5)){
            char *q=LINK.TVO_LINE+5;
            size_t L=strlen(q);
            while(L&&(q[L-1]=='\n'||q[L-1]=='\r')) q[--L]=0;
            if(L>1&&q[L-1]==':'){
                size_t i=0; while(i+1<L&&(isalnum((unsigned char)q[i])||q[i]=='_')) i++;
                if(i==L-1&&i>0&&!tvo_ulabel_gen(q,i)){
                    int dup=0;
                    for(int k=0;k<nulabs;k++) if(strlen(ulabs[k])==i&&!strncmp(ulabs[k],q,i)){dup=1;break;}
                    if(!dup){
                        if(nulabs>=culabs){ culabs=culabs?culabs*2:16; ulabs=realloc(ulabs,(size_t)culabs*sizeof(char*)); }
                        char *cp=malloc(i+1); memcpy(cp,q,i); cp[i]=0; ulabs[nulabs++]=cp;
                    }
                }
            }
        }
    }
    fclose(fp); fp=fopen(path,"r"); if(!fp){perror(path);exit(1);}
    if(!tvo_getline(fp)||strncmp(LINK.TVO_LINE,"TRVO",4)!=0){
        fprintf(stderr,"link error: %s is not TRVO\n",path); exit(1);
    }
    while(tvo_getline(fp)){
        char *line=LINK.TVO_LINE;
        if(!strncmp(line,"GLOBW ",6)||!strncmp(line,"GLOB ",5)){
            /* GLOBW 弱全局（2026-11-22 A6 顺延）：主单元已有强初始化（AST init 非空）
               → 弱定义与 hex 数据整体让位（不注册回填，防覆盖强值）；否则同 GLOB。 */
            int weak=line[4]=='W';
            char name[128]; char *ty,*hex; int size=0,align=0;
            gname=NULL;
            if(!tvo_glob_parse(line,name,sizeof name,&ty,&size,&align,&hex)){
                fprintf(stderr,"link error: 坏的 GLOB 记录（%s）\n",path); exit(1);
            }
            Global*exg=global_find(name);
            int yield_=weak&&exg&&exg->init;
            if(!weak&&exg&&exg->init&&hex[0]){
                fprintf(stderr,"link error: duplicate global '%s'（主单元有初始化，导入单元亦有数据）\n",name);
                exit(1);
            }
            if(yield_) continue;
            {   /* 语义类型从 TRVO 线上的类型串取（导入导出是类型串的合法通道）；主单元已有同名对象时不重取 */
                Global*ig=global_add(name,ty,size,NULL,exg?NULL:type_from_string(CX.types,ty,struct_type_cb)); /* TRV-TY-EXEMPT: trvo TRVO 导入解码（既定编解码边界） C4 */
                if(ig){ ig->ext_size=size; if(align>0) ig->align=align; } }
            if(hex[0]){
                GROW(CG.TVO_GNAME,CG.CAPTGN,CG.NTG,sizeof(char*));
                GROW(CG.TVO_GHEX,CG.CAPTGH,CG.NTG,sizeof(char*));
                CG.TVO_GNAME[CG.NTG]=strdup(name); CG.TVO_GHEX[CG.NTG]=strdup(hex); CG.NTG++;
            }
            gname=strdup(name);
        } else if(!strncmp(line,"RELOC ",6)){
            int off=0,add=0; char sym[128];
            if(!gname) continue;                 /* 让位的弱全局：其重定位一并作废 */
            if(sscanf(line,"RELOC %d %127s %d",&off,sym,&add)!=3){
                fprintf(stderr,"link error: 坏的 RELOC 记录（%s）\n",path); exit(1);
            }
            int si=-1; char *gs=NULL;
            if(!strncmp(sym,"__str_",6)) si=str_base+atoi(sym+6);   /* 本单元 STR 序号 → 合并下标 */
            else gs=tvo_static_rename(strdup(sym));   /* 引用的是本单元的 static 函数时随 FUNC 记录一起改名（M2-3a B4） */
            GROW(SYM.RELOC,SYM.CAPRELOC,SYM.NRELOC,TReloc);
            SYM.RELOC[SYM.NRELOC].gname=gname; SYM.RELOC[SYM.NRELOC].off=off; SYM.RELOC[SYM.NRELOC].stridx=si;
            SYM.RELOC[SYM.NRELOC].gsym=gs; SYM.RELOC[SYM.NRELOC].addend=add; SYM.NRELOC++;
        } else if(!strncmp(line,"ALIAS ",6)){
            char an[128],rn[128];
            if(sscanf(line,"ALIAS %127s %127s",an,rn)==2) alias_add(an,rn);
        } else if(!strncmp(line,"STR ",4)){
            int len; if(sscanf(line,"STR %d",&len)==1){
                char *buf=malloc((size_t)len+1);
                const char*hex=line+4; while(*hex==' ')hex++;
                while(*hex>='0'&&*hex<='9')hex++;      /* 跳过长度字段 */
                while(*hex==' ')hex++;                  /* 长度后空格 */
                for(int k=0;k<len;k++){
                    unsigned b; sscanf(hex+2*k,"%2x",&b); buf[k]=(char)b;
                }
                /* 字符串符号化（2026-11-22 §5.7）：本单元代码里的 &__str_k 在读到 LINE 记录时
                   由 tvo_str_rename 改成 &__strimp_<str_base+k>（2026-12-05 根修，见其注释）。
                   STRBASE 同步预留，防与主单元字符串重叠（主 assign_strings 从推进后的
                   STRBASE 起分配）。 */
                GROW(CG.STRSEG,CG.CAPSTR,CG.NSTR,char*); GROW(CG.STRLEN,CG.CAPSTRLEN,CG.NSTR,int);
                CG.STRSEG[CG.NSTR]=buf; CG.STRLEN[CG.NSTR]=len; CG.NSTR++;
                CG.IMPORT_STR_BYTES += len;
            }
        } else if(!strncmp(line,"FUNC ",5)){
            char rname[224]; int tvo_static=0;
            int tvo_ff=tvo_func_flags(line,rname,sizeof rname,&tvo_variadic);
            if(tvo_ff<0) continue;
            tvo_static = tvo_ff==1;
            if(tvo_static){             /* 改名 _XF<unit>_<name>（名字已在预扫里登记），其 LINE 记录里的引用同改 */
                char mn[224]; snprintf(mn,sizeof mn,"_XF%d_%s",LINK.TVO_UNIT,rname);
                snprintf(rname,sizeof rname,"%s",mn);
            }
            {   /* 体首行插函数标签：assemble_all 的标签扫描靠它定位 */
                char lab[232]; snprintf(lab,sizeof(lab),"%s:",rname);
                GROW(LINK.TVO_OUT,LINK.CAPTVO,LINK.NTVO,char*); LINK.TVO_OUT[LINK.NTVO++]=strdup(lab);
            }
            LINK.TVO_SEQ++;                         /* 每个导入单元一个标签命名空间 */
            for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),rname)){
                fprintf(stderr,"link error: duplicate function '%s' (%s)\n",rname,path);
                exit(1);
            }
            Node*f=nnew(N_FUNC); f->fx->rettype=strdup("int"); f->s=strdup(rname);
            f->fx->variadic=tvo_variadic;         /* 调用点据此建 t6 变参数块 */
            f->fx->is_static=tvo_static;          /* 再导出时保留标记（转发闭包） */
            /* 形参表按实际个数建（同 parse_decl 的 2026-12-09 省堆；fx 负载零初始化）。
             * DEF-TRVO-PARAM-01：原先「下标 ≥ 32 硬报错」是定长表时代的遗留（37a16c5）——表自 1af180d 起按需
             * 增量分配，导出侧也不拦：编译器能编 200 个形参的函数，同一个单元 -l 导入时却被拒。
             * 现在记录先按到达顺序收进 prc，ENDFUNC 时核对下标恰为 0..n-1（坏记录 / 缺号 / 重号 / 越界都硬报错，
             * 不像以前把坏记录 continue 掉）；文件里的下标不拿来当分配尺寸。 */
            f->fx->fbody=NULL;                   /* 体在 TVO_OUT */
            {   TvoPRec *prc=NULL; int nprc=0, cprc=0;
                while(tvo_getline(fp)){
                    line=LINK.TVO_LINE;
                    if(!strncmp(line,"PARAM ",6)){
                        GROW(prc,cprc,nprc,TvoPRec);
                        if(!tvo_param_parse(line,&prc[nprc])){
                            fprintf(stderr,"link error: 坏的 PARAM 记录（%s：%s）\n",path,rname); exit(1);
                        }
                        prc[nprc].name=strdup(prc[nprc].name); prc[nprc].ty=strdup(prc[nprc].ty); nprc++;
                    } else if(!strncmp(line,"LINE ",5)){
                        char *src_line=strdup(line+5);
                        size_t L=strlen(src_line);
                        while(L&&(src_line[L-1]=='\n'||src_line[L-1]=='\r')) src_line[--L]=0;
                        GROW(LINK.TVO_OUT,LINK.CAPTVO,LINK.NTVO,char*);
                        { char *rl=tvo_relabel(src_line); rl=tvo_ulabel_rename(rl,ulabs,nulabs);
                        LINK.TVO_OUT[LINK.NTVO++]=tvo_str_rename(tvo_static_rename(rl),str_base); }
                    } else if(!strncmp(line,"ENDFUNC",7)) break;
                }
                if(nprc>0){
                    f->fx->params =calloc((size_t)nprc+1,sizeof(char*));
                    f->fx->ptypes=calloc((size_t)nprc+1,sizeof(char*));
                    if(!f->fx->params||!f->fx->ptypes){
                        fprintf(stderr,"trirv_cc: out of memory（形参表 %s）\n",rname); exit(125); }
                    int bad=0;
                    for(int a=0;a<nprc;a++){
                        int pi=prc[a].idx;
                        if(pi<0||pi>=nprc||f->fx->params[pi]) bad=1;
                        else { f->fx->params[pi]=prc[a].name; f->fx->ptypes[pi]=prc[a].ty; }
                    }
                    if(bad){
                        fprintf(stderr,"link error: %s：%s 的 PARAM 记录下标不合法（%d 条记录须恰为 0..%d）\n",
                                path,rname,nprc,nprc-1);
                        exit(1);
                    }
                    f->fx->nparams=nprc;
                }
                free(prc);
            }
            symfn_add_ast(f, SYMFN_IMPORT);
        } else if(!strncmp(line,"END",3)) break;
    }
    fclose(fp);
    for(int z=0;z<nulabs;z++) free(ulabs[z]);
    free(ulabs);
}

/* M3-04-γ：deferred 预扫。下降时不可解析的名字（非局部/形参/FNS/PROTOS/GLOB/
 * typedef/enum/syscall/builtin）→ 整函数 deferred。保守：宁可多延迟，不静默错编。 */
static int defer_name_known(const char*n,char**locals,int nloc,NodeFuncExt*fx){
    if(!n||!*n) return 1;
    if(!strcmp(n,"(*target)")||!strcmp(n,"__builtin_tri_lit")) return 1;
    for(int i=0;i<nloc;i++) if(locals[i]&&!strcmp(locals[i],n)) return 1;
    if(fx) for(int p=0;p<fx->nparams;p++) if(fx->params[p]&&!strcmp(fx->params[p],n)) return 1;
    for(int i=0;i<SYM.NFN;i++) if(symfn_name(i)&&!strcmp(symfn_name(i),n)) return 1;
    /* M3-04-δ 根修：`()` 声明的原型不算「签名已知」——PROTNP<0 表示形参个数未知，
     * 变参标志/返回签名要等 TRVO 导入后才由 FNS 给出（fn_is_variadic 优先查 FNS）。
     * 流式下降发生在导入之前，若按原型表把 `int sprintf();` 当定参，调用点不建
     * t6 变参块 → 被调方 va_list 读垃圾（varargs a2 实测 "(null)0"）。整函数延后。 */
    for(int i=0;i<SYM.NPROT;i++)
        if(SYM.PROTOS[i]&&!strcmp(SYM.PROTOS[i],n)&&SYM.PROTNP[i]>=0) return 1;
    if(global_find(n)) return 1;
    if(typedef_find(n)) return 1;
    { tri_wide v; if(named_const(n,&v)) return 1; }
    if(is_syscall_name(n)) return 1;
    return 0;
}
static void defer_collect_locals(Node*n,char***arr,int*cap,int*cnt){
    if(!n) return;
    if(n->k==N_DECL&&n->dx&&n->dx->dnames){
        for(int i=0;i<n->dx->ndecls;i++){
            const char*dn=n->dx->dnames[i];
            if(!dn) continue;
            if(*cnt>=*cap){
                int nc=*cap?*cap*2:32;
                char**na=realloc(*arr,(size_t)nc*sizeof(char*));
                if(!na){ fprintf(stderr,"trirv_cc: out of memory（defer locals）\n"); exit(125); }
                *arr=na; *cap=nc;
            }
            (*arr)[(*cnt)++]= (char*)dn;
        }
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) defer_collect_locals(all[i],arr,cap,cnt);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) defer_collect_locals(n->lx->items[i],arr,cap,cnt);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) defer_collect_locals(n->cx->args[i],arr,cap,cnt);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) defer_collect_locals(n->dx->dinit[i],arr,cap,cnt);
}
static int defer_walk_unknown(Node*n,char**locals,int nloc,NodeFuncExt*fx){
    if(!n) return 0;
    if((n->k==N_VAR||n->k==N_CALL)&&n->s&&!defer_name_known(n->s,locals,nloc,fx)){
        if(getenv("TRV_DEFER_DEBUG")) fprintf(stderr,"[defer-name] %s\n",n->s);
        return 1;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) if(defer_walk_unknown(all[i],locals,nloc,fx)) return 1;
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(defer_walk_unknown(n->lx->items[i],locals,nloc,fx)) return 1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(defer_walk_unknown(n->cx->args[i],locals,nloc,fx)) return 1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(defer_walk_unknown(n->dx->dinit[i],locals,nloc,fx)) return 1;
    return 0;
}
static int defer_scan(Node*fbody,NodeFuncExt*fx){
    char**loc=NULL; int cap=0,n=0;
    defer_collect_locals(fbody,&loc,&cap,&n);
    int r=defer_walk_unknown(fbody,loc,n,fx);
    free(loc);
    return r;
}
static void scan_undef_node(Node*n,int *nundef,char (*names)[64]){
    if(!n) return;
    switch(n->k){
    case N_CALL:
        if(!is_syscall_name(n->s) && strncmp(n->s,"(*target)",9)!=0){
            int known=0;
            /* __builtin_tri_lit：gen 期直发内建（2026-11-23），非外部符号——
               本遍历与 gen 各走各的 AST（双点白名单教训，同 tinycc
               tri_patch_symbol/tri_sym_final），漏一点即 undefined reference。 */
            if(!strcmp(n->s,"__builtin_tri_lit")) known=1;
            const char*real=alias_follow(n->s);
            for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),n->s)){known=1;break;}
            if(!known && real){
                for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),real)){known=1;break;}
            }
            if(!known){
                for(int i=0;i<LINK.NUNDEF_PARAMS;i++)
                    if(!strcmp(LINK.UNDEF_PARAMS[i],n->s)){known=1;break;}
            }
            if(!known && global_find(n->s)) known=1;   /* 全局变量（函数指针表） */
            /* 扫描运行于 gen_func 之后：findloc 恰覆盖本函数形参+局部——
               fn-ptr 局部（如 int (*lp)(int)）作被调目标由此合法化 */
            /* 扫描运行于 gen_func 之后：本函数任意作用域的局部都算已知
               （不能只用当前 CUR_SCOPE——块内局部在 gen_stmt 返回后已离开视野） */
            if(!known && findloc_any(n->s)) known=1;
            if(!known && (*nundef)<60){
                snprintf(names[*nundef],64,"%s",n->s);
                (*nundef)++;
            }
        }
        for(int i=0;i<n->cx->nargs;i++) scan_undef_node(n->cx->args[i],nundef,names);
        return;
    default:
        break;                                   /* 其余节点：只递归子节点 */
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) scan_undef_node(all[i],nundef,names);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) scan_undef_node(n->lx->items[i],nundef,names);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) scan_undef_node(n->cx->args[i],nundef,names);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) scan_undef_node(n->dx->dinit[i],nundef,names);
}

/* M3-04-δ：函数级 Parse→Lower→Emit→Free（parse 期与非 deferred 路径共用）。
 * RFC-M4-04：入参改为符号表下标；C 模式经 symfn_ast 取 AST N_FUNC，--hir 模式经
 * symfn_hr 取 HirlRec，不再伪造 N_FUNC/N_BLOCK 假 AST。 */
static void lower_function_now(int fnsidx){
    int prev=CG.CUR_LOWER_FN;
    Node *f = HIR_INPUT_MODE ? NULL : symfn_ast(fnsidx);
    HirlRec *rec = HIR_INPUT_MODE ? symfn_hr(fnsidx) : NULL;
    const char *fname = symfn_name(fnsidx);
    CG.CUR_LOWER_FN=fnsidx;
    CG.CUR_FRAME=0;                       /* M3-3c：本函数未算出帧大小前为未知 */
    rec_block_begin();
    emit_label(fname);                    /* 函数入口标签（旧主循环在 gen 前发射） */
    if(HIR_INPUT_MODE){
        gen_func_hir(rec);
    } else {
        if(!f || !f->fx || !f->fx->fbody){
            fprintf(stderr,"trirv_cc: internal: lower_function_now 找不到函数 AST '%s'\n", fname?fname:"?");
            exit(1);
        }
        if(!ast_depth_ok(f->fx->fbody)){
            fprintf(stderr,"AST too deep (>%d) in function '%s'\n",AST_DEPTH_MAX,fname?fname:"?");
            exit(1);
        }
        gen_func(f);
    }
    /* 不在此 err_gate：流式下降把 gen 插进 parse 流，若在第一个 gen 期诊断后
       立刻退出，会截断后续函数的解析期诊断（多错误恢复契约要求一次报全）。
       产物安全由 parse_program 之后的统一 err_gate 保证——它在任何写出之前。 */
    goto_check();
    if(!CG.IS_TRVO && !HIR_INPUT_MODE){
        static char undef_names[64][64];
        int nundef=0;
        const char **pset=malloc(sizeof(char*)*(size_t)(f->fx->nparams?f->fx->nparams:1));
        for(int p=0;p<f->fx->nparams;p++) pset[p]=f->fx->params[p];
        LINK.UNDEF_PARAMS=pset; LINK.NUNDEF_PARAMS=f->fx->nparams;
        scan_undef_node(f->fx->fbody,&nundef,undef_names);
        if(nundef){
            for(int u=0;u<nundef;u++){
                if(CG.NPEND_UNDEF>=CG.CAPPEND_UNDEF){
                    int nc=CG.CAPPEND_UNDEF?CG.CAPPEND_UNDEF*2:16;
                    CG.PEND_UNDEF_NAME=realloc(CG.PEND_UNDEF_NAME,(size_t)nc*sizeof(char*));
                    CG.PEND_UNDEF_FN=realloc(CG.PEND_UNDEF_FN,(size_t)nc*sizeof(char*));
                    if(!CG.PEND_UNDEF_NAME||!CG.PEND_UNDEF_FN){
                        fprintf(stderr,"trirv_cc: out of memory（pending undef）\n"); exit(125);
                    }
                    CG.CAPPEND_UNDEF=nc;
                }
                CG.PEND_UNDEF_NAME[CG.NPEND_UNDEF]=strdup(undef_names[u]);
                CG.PEND_UNDEF_FN[CG.NPEND_UNDEF]=strdup(f->s);
                CG.NPEND_UNDEF++;
            }
        }
        free(pset);
    }
    if(!HIR_INPUT_MODE){
        ast_release(f->fx->fbody,1);          /* Node 先死（记录已生成） */
        ast_release_flush();
        /* M3-04-3a-2：函数体负载的 Arena 在这里整体回收。保留的根节点（keep=1）的
           lx/cx/dx 指针仍指向 Arena 内的负载——Arena 销毁前必须先清（子节点已由
           ast_release 释放；根节点的 lx 数组也已由 flush 归还）。fbody 本体保留在 heap，
           "本单元有体"的判据不变。deferred 函数在最终 lower 时走同一路径。 */
        if(f->fx->fbody){ f->fx->fbody->lx=NULL; f->fx->fbody->cx=NULL; f->fx->fbody->dx=NULL; }
        if(f->fx->ext_arena){ arena_destroy(f->fx->ext_arena); free(f->fx->ext_arena); f->fx->ext_arena=NULL; }
    }
    rec_block_end_keep(fnsidx);
    /* M3-04-2a：本函数的 VMT/VOLP 侧表条目随下降结束失效（键是常驻 N_FUNC，
       但条目只有 gen_func 消费）。 */
    if(f){ vmt_drop_fn(f); volp_drop_fn(f); }
    /* M3-04-δ 根修：LOC 只在 gen 期内有效。流式下降把 gen 插进 parse 流，
       不清空则后续函数解析期的 expr_type_calc(N_VAR) 会先命中上一函数残留的
       LocVar（实测：stdckdint.h 的 tri_ckd_put_ull 形参 r 遮蔽 main 的 int r，
       _Generic 控制类型被算成 unsigned long long*）。清空即恢复「解析期查名
       走 PTYPES、gen 期走 LOC」的旧不变式。 */
    CG.NLOC=0;
    CG.CUR_LOWER_FN=prev;
}
/* M3-04-δ：按 FNS 序重编号本地 _L 标签（恢复旧编号，保 TRVO 字节恒等）。
 * 依据 newlbl 的创建序（LBL_SEQ）：旧实现 pass1 按 FNS 序创建标签。 */
static void relabel_fns_order(int nfn){
    if(!CG.NLBL_SEQ){ hir_verify_stage(NULL,HIR_S1_ORD,&HIRV_DG_RELBL); return; }   /* 早退分支也要过钩子：名单内必调 */
    int natom=CG.NATOM;
    int *map=malloc(sizeof(int)*(size_t)(natom?natom:1));
    if(!map){ fprintf(stderr,"trirv_cc: out of memory（标签重编号）\n"); exit(125); }
    for(int i=0;i<natom;i++) map[i]=-1;
    int seq=0;
    for(int fn=0;fn<nfn;fn++)
        for(int k=0;k<CG.NLBL_SEQ;k++){
            if(CG.LBL_SEQ_FN[k/LBLSEQ_BLK_SLOTS][k%LBLSEQ_BLK_SLOTS]!=fn) continue;
            int old=CG.LBL_SEQ_ATOM[k/LBLSEQ_BLK_SLOTS][k%LBLSEQ_BLK_SLOTS];
            if(old<0||old>=natom||map[old]>=0) continue;
            char b[32]; snprintf(b,sizeof(b),"_L%d",++seq);
            map[old]=atom_intern(b);
        }
    for(int b=0;b<2;b++){
        RecBlock *arr=b?CG.FBLOCKS:CG.BLOCKS;
        int n=b?CG.NFBLOCKS:CG.NBLOCKS;
        for(int i=0;i<n;i++)
            for(int k=0;k<arr[i].nrec;k++){
                long long r=arr[i].recs[k];
                int kind=rec_kind(r), a=rec_a(r);
                if(a<0||a>=natom||map[a]<0) continue;
                /* M3-3c：重打包必须带走原记录的 type_src，否则标记退化成 NONE（层 1 会拒） */
                if(kind==REC_KIND_LABEL||kind==REC_KIND_SYM)
                    arr[i].recs[k]=rec_pack_ts(kind,map[a],rec_b(r),rec_c(r),rec_tsrc(r));
                else if(kind>=REC_KIND_INS){
                    int ix=kind-REC_KIND_INS;
                    if(ITAB[ix].n&&((ITAB[ix].fmt==3&&!strcmp(ITAB[ix].n,"JAL"))
                                    ||(ITAB[ix].fmt==2&&!rec_is_store(ITAB[ix].n))))
                        arr[i].recs[k]=rec_pack_ts(kind,map[a],rec_b(r),rec_c(r),rec_tsrc(r));
                }
            }
    }
    free(map);
    hir_verify_stage(NULL,HIR_S1_ORD,&HIRV_DG_RELBL);   /* A14 接线 / A15 阶段 S1b：_start 块已封、FBLOCKS 仍有货 */
}
#define TRV_OPT_PEEP_UNITY 1
#include "opt/peephole.c"
#undef TRV_OPT_PEEP_UNITY

#define TRV_BE_ASM_OBJ_UNITY 1
#include "cg/be_obj.c"
#undef TRV_BE_ASM_OBJ_UNITY
/* ===================== B3-3a 浮点字面量 TF45 编码地基 =====================
 * binary64 位模式 → TF45 45-trit raw 的精确编码（round-to-nearest）。
 * 与 tinycc/tri-gen.c 的 tri_tf45_bin64_exact 同构、与 float/float.py 的
 * FloatFormat.encode 逐位对拍。全程整数运算（32-bit limb bignum），无 double/frexp/
 * log/pow——这是**自举硬约束**：cc.c 会被 trirv_cc 自身编译（std_lock），
 * 源码里一旦出现浮点字面量或浮点算术就触发 float_guard，自举即红。
 *
 * 为何输入是 binary64 位模式而非十进制文本：tri-gen 权威路径是 strtod → binary64 →
 * 编码。十进制精确值 1/10 与 binary64 近似 0.1（0x3FB999999999999A）编码差 1 ulp
 * （原型实测 0x…2A1 vs 权威 0x…2A2）。字面量文本先经宿主 strtod 得 binary64 位模式，
 * 再喂本函数——这一步在调用方（B3-3b 接词法层时）完成，本批只锁编码算法本身。
 *
 * 当前调用面只有 tf45_selftest 白盒探针（TRV_TF45ENC_SELFTEST）；不碰词法层
 * float_guard（解拦截属 D4/U1），不进 eval_bin（算术发射属 B3-3b）。调用面封闭。 */
#define TRV_BN_LIMBS 80
/* 二进制幂用乘法构造——位运算锁（E）禁止 << >> | & ^：三值 guest 上语义不同。
 * 本段只在 host 自检调用，但锁按词法全扫源码，故一律乘除模拟。 */
static uint64_t trv_pow2u(int n){ uint64_t r=1; while(n-->0) r*=2; return r; }
static tri_uw trv_pow2w(int n){ tri_uw r=1; while(n-->0) r*=2; return r; } /* 宽域 2^n（n=64 不回绕） */
typedef struct { uint32_t w[TRV_BN_LIMBS]; int n; } TriBn;
static void trv_bn_zero(TriBn *a){ memset(a,0,sizeof *a); }
static void trv_bn_trim(TriBn *a){ while(a->n>0&&a->w[a->n-1]==0) a->n--; }
static void trv_bn_from_u64(TriBn *a,uint64_t v){
    trv_bn_zero(a); a->w[0]=(uint32_t)(v%4294967296ULL); a->w[1]=(uint32_t)(v/4294967296ULL); a->n=2; trv_bn_trim(a);
}
static void trv_bn_copy(TriBn *d,const TriBn *s){ memcpy(d,s,sizeof *d); }
static int trv_bn_cmp(const TriBn *a,const TriBn *b){
    int i; if(a->n!=b->n) return a->n<b->n?-1:1;
    for(i=a->n-1;i>=0;i--) if(a->w[i]!=b->w[i]) return a->w[i]<b->w[i]?-1:1;
    return 0;
}
static void trv_bn_shl(TriBn *a,int bits){
    int words,i; if(bits<=0||a->n==0) return;
    words=bits/32; bits%=32;
    if(words){
        for(i=TRV_BN_LIMBS-1;i>=0;i--) a->w[i]=(i>=words)?a->w[i-words]:0;
        a->n+=words; if(a->n>TRV_BN_LIMBS) a->n=TRV_BN_LIMBS;
    }
    if(bits){
        uint32_t carry=0;
        for(i=0;i<a->n;i++){
            uint64_t wide=(uint64_t)a->w[i]*trv_pow2u(bits)+carry; /* 模拟 (w<<bits)|carry */
            carry=(uint32_t)(a->w[i]/trv_pow2u(32-bits));         /* 模拟 w>>(32-bits) */
            a->w[i]=(uint32_t)(wide%4294967296ULL);
        }
        if(carry&&a->n<TRV_BN_LIMBS) a->w[a->n++]=carry;
    }
    trv_bn_trim(a);
}
static void trv_bn_mul3(TriBn *a){
    uint64_t carry=0; int i;
    for(i=0;i<a->n;i++){ uint64_t x=(uint64_t)a->w[i]*3+carry; a->w[i]=(uint32_t)(x%4294967296ULL); carry=x/4294967296ULL; }
    if(carry&&a->n<TRV_BN_LIMBS) a->w[a->n++]=(uint32_t)carry;
}
static void trv_bn_mul3n(TriBn *a,int n){ while(n-->0) trv_bn_mul3(a); }
static void trv_bn_sub(TriBn *a,const TriBn *b){
    int64_t borrow=0; int i;
    for(i=0;i<a->n;i++){
        int64_t x=(int64_t)a->w[i]-(i<b->n?b->w[i]:0)-borrow;
        borrow=x<0; a->w[i]=(uint32_t)(x+borrow*4294967296LL);
    }
    trv_bn_trim(a);
}
static int trv_bn_bitlen(const TriBn *a){
    uint32_t top; int b=0; if(a->n==0) return 0;
    top=a->w[a->n-1]; while(top){b++;top/=2;} return (a->n-1)*32+b;
}
static int trv_bn_bit(const TriBn *a,int i){
    if(i<0||i/32>=a->n) return 0; return (int)((a->w[i/32]/trv_pow2u(i%32))%2);
}
/* 正 N/D 四舍五入（半上），商预期 ≤ 3^34，返回 uint64。 */
static uint64_t trv_bn_div_round(const TriBn *N,const TriBn *D){
    TriBn rem,tmp; uint64_t q=0; int i,bl=trv_bn_bitlen(N);
    trv_bn_zero(&rem);
    for(i=bl-1;i>=0;i--){
        trv_bn_shl(&rem,1);
        if(trv_bn_bit(N,i)){ rem.w[0]+=1; if(rem.n==0) rem.n=1; }
        trv_bn_trim(&rem);
        if(trv_bn_cmp(&rem,D)>=0){ trv_bn_sub(&rem,D); if(i<64) q+=trv_pow2u(i); }
    }
    trv_bn_copy(&tmp,&rem); trv_bn_shl(&tmp,1);
    if(trv_bn_cmp(&tmp,D)>=0) q++;
    return q;
}
/* v=m×2^e2（m>0）与 3^k 比较：返回 trv_bn_cmp 口径。 */
static int trv_bin64_cmp_pow3(uint64_t m,int e2,long k){
    TriBn N,D,L,R;
    trv_bn_from_u64(&N,m); trv_bn_from_u64(&D,1);
    if(e2>=0) trv_bn_shl(&N,e2); else trv_bn_shl(&D,-e2);
    trv_bn_copy(&L,&N); trv_bn_copy(&R,&D);
    if(k>=0) trv_bn_mul3n(&R,(int)k); else trv_bn_mul3n(&L,(int)-k);
    return trv_bn_cmp(&L,&R);
}
/* TF45 档位常量：bias / max_exp（float/float.py TF45）；3^34/3^44 由 trv_tf_p3 乘出 */
#define TRV_TF_BIAS_W   29524L
#define TRV_TF_MAXEXP_W 59049L                  /* 3^10-1 */
static tri_uw trv_tf_p3(int n){ tri_uw r=1; while(n-->0) r*=3; return r; } /* n≥0 */
/* binary64 位模式 → TF45 raw（tri_uw 45-trit 字，实测 <3^45）。与权威逐位一致。
 * 入参是位模式，函数体内无浮点、无位运算——自举双锁（H+E）安全。
 * 位的拆解全部用除/取模：sign=u/2^63，exp=(u/2^52)%2^11，frac=u%2^52，隐式位=+2^52。 */
static tri_uw trv_tf45_enc_bits(uint64_t u){
    uint64_t frac,m; int sign,exp,e2; long e3,k,E; tri_uw M,PM,PS,INF;
    sign=(int)(u/9223372036854775808ULL);                  /* 2^63 */
    exp=(int)((u/4503599627370496ULL)%2048);               /* (u/2^52) mod 2^11 */
    frac=u%4503599627370496ULL;                            /* u mod 2^52 */
    PM=trv_tf_p3(34); PS=trv_tf_p3(44); INF=(tri_uw)TRV_TF_MAXEXP_W*PM;
    if(exp==2047) return frac?(PS+INF+1):(sign?PS+INF:INF);       /* NaN / ±Inf */
    if(exp==0){m=frac;e2=-1074;} else {m=frac+4503599627370496ULL;e2=exp-1075;} /* 隐式位 2^52 */
    if(!m) return sign?PS:0;                                       /* ±0 */
    {   int bl=0; uint64_t t=m; while(t){bl++;t/=2;}
        e3=(long)((bl-1+e2)*6309/10000);                            /* log3 粗估 */
        while(trv_bin64_cmp_pow3(m,e2,e3)<0) e3--;                   /* 精确修正下界 */
        while(trv_bin64_cmp_pow3(m,e2,e3+1)>=0) e3++;
    }
    k=33-e3;
    {   TriBn N,D; uint64_t mm;
        trv_bn_from_u64(&N,m); trv_bn_from_u64(&D,1);
        if(e2>=0) trv_bn_shl(&N,e2); else trv_bn_shl(&D,-e2);
        if(k>=0) trv_bn_mul3n(&N,(int)k); else trv_bn_mul3n(&D,(int)-k);
        mm=trv_bn_div_round(&N,&D);
        M=(tri_uw)mm;
        if(M>=PM){ M/=3; e3++; }
    }
    E=e3+TRV_TF_BIAS_W;
    if(E>=TRV_TF_MAXEXP_W) return sign?PS+INF:INF;                   /* 上溢 */
    if(E<=0) return sign?PS:0;                                        /* 下溢 */
    return (sign?PS:0)+(tri_uw)E*PM+M;
}

/* B3-3a 编码自检（TRV_TF45ENC_SELFTEST=1，只报不写产物、main 早期返回）：
 * 期望 raw 由 float/float.py 的 TF45.encode 离线逐位生成并固化（高低 64 位），
 * 覆盖 ±0/±1/常见十进制小数/大整数/π/e 等。证明 trv_tf45_enc_bits 与权威 oracle
 * 逐位一致；不依赖本函数自证（期望值来自独立 Python 模块）。 */
static int tf45_selftest(void){
    static const struct { uint64_t bits; uint64_t hi,lo; const char*nm; } C[]={
        {0x0000000000000000ULL,0x00ULL,0x0000000000000000ULL,"0.0"},
        {0x8000000000000000ULL,0x35ULL,0x62710dff03187271ULL,"-0.0"},
        {0x3ff0000000000000ULL,0x1aULL,0xb12ea707ae5edb77ULL,"1.0"},
        {0xbff0000000000000ULL,0x50ULL,0x139fb506b1774de8ULL,"-1.0"},
        {0x3ff8000000000000ULL,0x1aULL,0xb13886ff818c3939ULL,"1.5"},
        {0xbff8000000000000ULL,0x50ULL,0x13a994fe84a4abaaULL,"-1.5"},
        {0x4004000000000000ULL,0x1aULL,0xb14c46ef27e6f4bcULL,"2.5"},
        {0x3fe0000000000000ULL,0x1aULL,0xb0fd47308e7c06b0ULL,"0.5"},
        {0x3fb999999999999aULL,0x1aULL,0xb09e7ab23cc882a2ULL,"0.1"},
        {0x400921fb54442d18ULL,0x1aULL,0xb16ad5775939ca10ULL,"pi"},
        {0x4005bf0a8b145769ULL,0x1aULL,0xb150968d9d9aade6ULL,"e"},
        {0x4024000000000000ULL,0x1aULL,0xb1a7586adfdeaab4ULL,"10"},
        {0x4059000000000000ULL,0x1aULL,0xb220483952a1f784ULL,"100"},
        {0x40f86a0000000000ULL,0x1aULL,0xb38cd77337d98a2eULL,"1e5"},
        {0x3ee4f8b588e368f1ULL,0x1aULL,0xaeb225a4046b0762ULL,"1e-5"},
        {0x405edd2f1a9fbe77ULL,0x1aULL,0xb2260052ba0020ecULL,"123.456"},
        {0x401c000000000000ULL,0x1aULL,0xb1843c1629e80804ULL,"7"},
        {0x4022000000000000ULL,0x1aULL,0xb1a526a5947f4089ULL,"9"},
        {0x403b000000000000ULL,0x1aULL,0xb1e06674878f7312ULL,"27"},
        {0x3fe8000000000000ULL,0x1aULL,0xb10c17244b401352ULL,"0.75"},
        {0x4202a05f20000000ULL,0x1aULL,0xb5f4878b8600fea8ULL,"1e10"},
        {0x3ddb7cdfd9d7bdbbULL,0x1aULL,0xac5353ce2978e73dULL,"1e-10"}
    };
    int bad=0,k,n=(int)(sizeof C/sizeof C[0]);
    for(k=0;k<n;k++){
        tri_uw got=trv_tf45_enc_bits(C[k].bits);
        tri_uw want=(tri_uw)C[k].hi*trv_pow2w(64)+(tri_uw)C[k].lo;   /* hi×2^64 + lo */
        if(got!=want){
            fprintf(stderr,"TF45ENC %s: got 0x%llx%016llx want 0x%llx%016llx\n",C[k].nm,
                    (unsigned long long)(got/trv_pow2w(64)),(unsigned long long)got,
                    C[k].hi,(unsigned long long)C[k].lo);
            bad++;
        }
    }
    fprintf(stderr,"TF45ENC_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* ===== B4.5-0′（DEF-FPARSE-01）：浮点字面量 = 精确十进制→TF45 内核（与 guest strtod 同一份源码）=====
 * U1-1 的解析器是一份手写走位：uint64 累加器 + 80 limb 的 TriBn——第 20 位有效数字回绕、10^772 起装不下
 * （1e800 静默错编、1e20000 让编译器挂死）、尾数进位方向写反（值成 1/9）、没有值域检查、遇 C23 数字
 * 分隔符即停（1'000.5 编成 1.0）。2026-12-13 用户裁决升级为架构级重写：
 *   cc/declit.c 是唯一实现（七层；线性小商除法；尾部精确细化，没有位数上限；显式值域与指数检查），
 *   本文件与 libc-musl/musl/strtod.c 各自 #include 它——host/guest 同构。
 *   纪律见 docs/hard-gates.md G-FLOAT-PARSE，锁见 tests/cc_fparse_edge.py。
 * 这里只剩薄封装：内核给 (hi, lo) 两个 64 位半部，拼成 45-trit 字。 */
#include "declit.c"
static tri_uw trv_dec_to_tf45(const char *s,int len){
    TrvDlOut out;
    trv_fparse_err=trv_declit(s,len,1,&out);       /* 字面量文本允许数字分隔符 ' */
    return (tri_uw)out.hi*trv_pow2w(64)+(tri_uw)out.lo;
}
/* B4.5-0′：字面量转换出内部错——响亮失败。正常输入到不了；到了就是内核缺陷，不得静默。 */
static void fparse_diag(SourceLoc loc,const char *lit,int len){
    if(loc_has_col(loc))
        cx_errorf("L%d:%d: error: floating constant '%.*s' cannot be converted to TF45"
                  " (trirv_declit internal error %d)\n",loc.line,loc.col,len,lit,trv_fparse_err);
    else
        cx_errorf("L%d: error: floating constant '%.*s' cannot be converted to TF45"
                  " (trirv_declit internal error %d)\n",loc.line,len,lit,trv_fparse_err);
}

/* TRV_FPARSE_SELFTEST=1：十进制文本经 trv_dec_to_tf45 与精确判据 tests/_tf45_dec.py 的固化期望
 * 逐位对拍，拆 hi×2^64+lo。前 15 组是 U1-1 的常规形态；B4.5-0′ 追加进位 / 20 位 / 分隔符 / 大指数 /
 * 值域两端 / 百位数字，以及尾部精确细化（超过 1000 位有效数字）与符号的现场构造用例。 */
static int tfparse_selftest(void){
    static const struct { const char*s; uint64_t hi,lo; } C[]={
        {"1.5",26ULL,12770105175357274425ULL},
        {"0.5",26ULL,12753427993657607856ULL},
        {"1.0",26ULL,12767325645073996663ULL},
        {"1.",26ULL,12767325645073996663ULL},
        {"2.5",26ULL,12775664235923829948ULL},
        {"0.1",26ULL,12726744502938141345ULL},
        {"1e5",26ULL,12937952719386806830ULL},
        {"1.5e-3",26ULL,12667782327038970190ULL},
        {"3.141592653589793",26ULL,12784265200819358224ULL},
        {"100.0",26ULL,12835338349042595716ULL},
        {"0.75",26ULL,12757597289082524498ULL},
        {"1e-5",26ULL,12588165294832944993ULL},
        {"1e10",26ULL,13111253448500772520ULL},
        {"123.456",26ULL,12836948143174066412ULL},
        {"0.0",0ULL,0ULL},
        {"16677181699666568.6",26ULL,13334349822862660009ULL},     /* 3^34-0.4：进位到 3^34 */
        {"98765432109876543210.0",26ULL,13460584445580735344ULL},  /* 20 位有效数字 */
        {"1'000.5",26ULL,12869459084989170048ULL},                 /* 数字分隔符 */
        {"1e800",28ULL,3831531380263985179ULL},                    /* 旧容量装不下 */
        {"1e14087",53ULL,7076789095305330664ULL},                  /* 上溢 → +Inf */
        {"1e-14087",0ULL,0ULL},                                    /* 下溢 → +0 */
        {"-0.0",53ULL,7093466277004997233ULL},                     /* 负零：符号 trit */
        {"3.1415926535897932384626433832795028841971693993751058209749445923078164062862089986280348253421170679",
         26ULL,12784265200819358224ULL}                            /* π 的 100 位 = π 的 16 位 */
    };
    int bad=0,k,n=(int)(sizeof C/sizeof C[0]);
    for(k=0;k<n;k++){
        tri_uw want=(tri_uw)C[k].hi*trv_pow2w(64)+(tri_uw)C[k].lo;
        tri_uw got=trv_dec_to_tf45(C[k].s,(int)strlen(C[k].s));
        if(got!=want){
            bad++; fprintf(stderr,"FPARSE %s: got %llu:%llu want %llu:%llu\n",C[k].s,
                (unsigned long long)(got/trv_pow2w(64)),(unsigned long long)got,
                (unsigned long long)(want/trv_pow2w(64)),(unsigned long long)want);
        }
    }
    {   /* B4.5-0′：尾部精确细化——前 1000 位进大数，其余逐位比对（期望 = 同值的短写法） */
        static char big[1600];
        tri_uw one,want_up,want_dn; int i;
        one=trv_dec_to_tf45("1.0",3); want_up=trv_dec_to_tf45("16677181699666568.6",19); want_dn=trv_dec_to_tf45("16677181699666568.4",19);
        for(i=0;i<1520;i++) big[i]='0';
        big[0]='1'; big[1]='.'; big[1502]='1'; big[1503]=0;      /* 1.000…0001（1502 位有效数字）→ 舍到 1.0 */
        if(trv_dec_to_tf45(big,1503)!=one||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 1.000…0001\n"); }
        for(i=0;i<1520;i++) big[i]='0';
        memcpy(big,"16677181699666568.5",19); big[1519]=0;          /* 平局 + 1500 个 0：平局即升 */
        if(trv_dec_to_tf45(big,1519)!=want_up||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 平局+零\n"); }
        big[1518]='1';                                             /* 平局 + ε：升 */
        if(trv_dec_to_tf45(big,1519)!=want_up||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 平局+ε\n"); }
        memcpy(big,"16677181699666568.4",19);                       /* 中点 − ε：不升 */
        for(i=19;i<1519;i++) big[i]='9';
        if(trv_dec_to_tf45(big,1519)!=want_dn||trv_fparse_err){ bad++; fprintf(stderr,"FPARSE 尾部 中点−ε\n"); }
        n+=4;
    }
    fprintf(stderr,"FPARSE_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* B3-1 机器码自检（TRV_FCODE_SELFTEST=1，只报不写产物、main 早期返回）：
 * 证明 emit_frr → rec → rec_encode 这条链产出的 F 算术机器码与权威 ISA
 * （isa/isa.py 的 enc_R/INST；期望值由该模块离线逐位生成后固化于此）一致。
 * 期望表覆盖四条算术 opcode 与边界寄存器号（0/31/中间值）；
 * 另测越界编号与非 F opcode 必须被拒且不产出记录——「越界静默编出」比报错危险。 */
static int fcode_selftest(void){
    static const struct { const char*op; int fd,fs1,fs2; uint32_t want; } C[]={
        {"FADD",0,0,0,129140182u},
        {"FADD",31,31,31,179175205u},
        {"FADD",5,28,30,177521131u},
        {"FSUB",0,31,17,156856033u},
        {"FMUL",15,7,23,165952171u},
        {"FDIV",31,0,15,153062425u}
    };
    int n=0,bad=0;
    for(unsigned k=0;k<sizeof(C)/sizeof(C[0]);k++){
        int before=CG.NREC, rc=emit_frr(C[k].op,C[k].fd,C[k].fs1,C[k].fs2);
        n++;
        if(rc!=0||CG.NREC!=before+1){
            bad++; fprintf(stderr,"FCODE_SELFTEST %s f%d,f%d,f%d 发射失败(rc=%d,nrec+%d)\n",
                           C[k].op,C[k].fd,C[k].fs1,C[k].fs2,rc,CG.NREC-before);
            continue;
        }
        uint32_t w=rec_encode(rec_getv(before),before);
        n++;
        if(w!=C[k].want){
            bad++; fprintf(stderr,"FCODE_SELFTEST %s f%d,f%d,f%d 编码 %u 应为 %u\n",
                           C[k].op,C[k].fd,C[k].fs1,C[k].fs2,w,C[k].want);
        }
    }
    { /* 越界：freg 只有 f0..f31；越界/非 F opcode 必须返回 -1 且不产出记录 */
        const int badv[][3]={{32,0,0},{-1,0,0},{0,32,0},{0,0,-1},{0,0,32}};
        for(unsigned k=0;k<sizeof(badv)/sizeof(badv[0]);k++){
            int before=CG.NREC;
            int rc=emit_frr("FADD",badv[k][0],badv[k][1],badv[k][2]);
            n++;
            if(rc!=-1||CG.NREC!=before){
                bad++; fprintf(stderr,"FCODE_SELFTEST 越界 (%d,%d,%d) 未被拒(rc=%d,nrec+%d)\n",
                               badv[k][0],badv[k][1],badv[k][2],rc,CG.NREC-before);
            }
        }
        int before=CG.NREC;
        int rc=emit_frr("ADD",1,2,3);
        n++;
        if(rc!=-1||CG.NREC!=before){
            bad++; fprintf(stderr,"FCODE_SELFTEST 非 F opcode ADD 未被拒(rc=%d,nrec+%d)\n",
                           rc,CG.NREC-before);
        }
    }
    fprintf(stderr,"FCODE_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* B3-2 机器码 + 编号空间自检（TRV_FMEM_SELFTEST=1，只报不写产物、main 早期返回）：
 * 证明 emit_flw/emit_fsw → rec → rec_encode 产出的 F 访存机器码与权威 ISA
 * （isa/isa.py:encode 离线逐位生成的固化期望值）一致。重点钉住两点：
 *   ① FLW 的 rd=freg / rs1=整数地址寄存器混合编号（rec_bpack(fd,base)）；
 *   ② FSW 的 S 型访存编码——它不在 rec_is_store 名单，rec_encode 为其单独走
 *      opcode=20 的 S 型分支；若退化到 branch 路径会串 rs2/rs1 且丢立即数。
 * 另测 fd/fs/base 越界必须 return -1 且不产出记录（「越界静默编出」比报错危险）。 */
static int fmem_selftest(void){
    static const struct { const char*op; int fd,base,imm; uint32_t want; } C[]={
        {"FLW",0,8,0,159671u},
        {"FLW",31,2,100,159474710u},
        {"FLW",15,5,-40,3423112508u},
        {"FLW.S",0,8,0,157484u},
        {"FSW",0,8,0,164045u},
        {"FSW",31,2,100,178610636u},
        {"FSW",15,5,-40,3381665186u},
        {"FSW.S",0,8,0,161858u}
    };
    int n=0,bad=0;
    for(unsigned k=0;k<sizeof(C)/sizeof(C[0]);k++){
        int isld=!strncmp(C[k].op,"FLW",3);
        int before=CG.NREC;
        int rc=isld?emit_flw(C[k].op,C[k].fd,C[k].base,C[k].imm)
                   :emit_fsw(C[k].op,C[k].fd,C[k].base,C[k].imm);
        n++;
        if(rc!=0||CG.NREC!=before+1){
            bad++; fprintf(stderr,"FMEM_SELFTEST %s f%d,(%d) imm%d 发射失败(rc=%d,nrec+%d)\n",
                           C[k].op,C[k].fd,C[k].base,C[k].imm,rc,CG.NREC-before);
            continue;
        }
        uint32_t w=rec_encode(rec_getv(before),before);
        n++;
        if(w!=C[k].want){
            bad++; fprintf(stderr,"FMEM_SELFTEST %s f%d,(%d) imm%d 编码 %u 应为 %u\n",
                           C[k].op,C[k].fd,C[k].base,C[k].imm,w,C[k].want);
        }
    }
    { /* 越界：freg 编号 0..31、整数地址寄存器 0..31；越界必须返回 -1 且不产出记录 */
        const int badv[][2]={{32,0},{-1,0},{0,32},{0,-1},{32,32}};
        for(unsigned k=0;k<sizeof(badv)/sizeof(badv[0]);k++){
            int before=CG.NREC;
            int rc=emit_flw("FLW",badv[k][0],badv[k][1],0);
            n++;
            if(rc!=-1||CG.NREC!=before){
                bad++; fprintf(stderr,"FMEM_SELFTEST FLW 越界 (%d,%d) 未被拒(rc=%d,nrec+%d)\n",
                               badv[k][0],badv[k][1],rc,CG.NREC-before); }
            before=CG.NREC;
            rc=emit_fsw("FSW",badv[k][0],badv[k][1],0);
            n++;
            if(rc!=-1||CG.NREC!=before){
                bad++; fprintf(stderr,"FMEM_SELFTEST FSW 越界 (%d,%d) 未被拒(rc=%d,nrec+%d)\n",
                               badv[k][0],badv[k][1],rc,CG.NREC-before); }
        }
    }
    fprintf(stderr,"FMEM_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* B3-3b（解封批次2·F 后端第三原子笔续）：freg 值域设施地基。
 * 字面描述（值域切换接 eval + eval_bin 算术发射 + FCVT 对拍）经开工前验真不可整段照做：
 * 词法层字面量接入与 eval_bin 生产调用都要解 float_guard 才有端到端判据（属 D4/U1），
 * 越出本笔。本笔只落可原子验收的值域设施：混合编号判定 + 8 槽 freg 分配器 +
 * 算术/搬运/转换三类发射包装，调用面封闭只在白盒自检。
 *
 * 混合编号空间：整数寄存器物理号 0..31（REGTAB/TPOOL 零改动）；freg 虚拟号
 * 64..95 = 64 + 物理 freg 0..31。这样"整数 5 号寄存器"与"f5"不再同号同形——
 * 同为 int 5 与 69，混用即刻被 fidx 判据拒绝，不靠注释纪律。物理号只在发射
 * 包装内部由 trv_fidx() 换算，绝不出值域层。8 槽口径同 tri-gen 的浮点槽位。 */
static int trv_is_fval(int v){ return v>=TRV_FVAL_BASE && v<TRV_FVAL_BASE+32; }
static int trv_fidx(int v){ return trv_is_fval(v)? v-TRV_FVAL_BASE : -1; }
static int trv_fval(int i){ return (i>=0&&i<32)? TRV_FVAL_BASE+i : -1; }
static int facq(void){ if(CG.FDN>=TRV_FVAL_CAP) return -1; return trv_fval(CG.FDN++); }
static void frel(void){ if(CG.FDN>0) CG.FDN--; }
static int fin_fp(int v){ int i=trv_fidx(v); return i>=0 && i<CG.FDN; }

/* 值域严格发射包装：freg 参数必须是 fval 虚拟号，整数号混入一律 return -1 且不产记录。
 * FCVT 本身也是混合编号：FCVT.W/.W.T 的 rd 是整数、rs1 是 freg；FCVT.F 反之；
 * 方向由 ITAB funct（5/8=f2i，7=i2f）判定，逆方向即拒。 */
static int emit_farith_v(const char*op,int fd,int fs1,int fs2){
    int d=trv_fidx(fd),a=trv_fidx(fs1),b=trv_fidx(fs2);
    if(d<0||a<0||b<0) return -1;
    return emit_frr(op,d,a,b);
}
static int emit_flw_v(const char*op,int fd,int base,int imm){
    int d=trv_fidx(fd);
    if(d<0||base<0||base>31) return -1;
    return emit_flw(op,d,base,imm);
}
static int emit_fsw_v(const char*op,int fs,int base,int imm){
    int s=trv_fidx(fs);
    if(s<0||base<0||base>31) return -1;
    return emit_fsw(op,s,base,imm);
}
/* B4-a：F 比较专用值域包装。与 emit_farith_v 的关键差异（B3-3b「格式相同≠字段
 * 语义相同」同型陷阱）：算术 fd/fs1/fs2 全是 freg；比较的 **rd 是整数寄存器**
 * （结果 0/1 落整数域），fs1/fs2 才是 freg。emit_frr 硬编码 op==19 不能复用，
 * 此处按 ITAB 条目直接 rec_pack（与 emit_fcvt_v 同构）。op 白名单 FEQ/FLT/FLE
 * （op=21 且 f2=1 的 TF45 档，排除 .S 档 f2=0）；rd 整数 0..31、fs 必须 fval
 * 虚拟号（trv_fidx 换算），混入整数号一律 return -1 且不产记录。 */
static int emit_fcmp_v(const char*op,int rd,int fs1,int fs2){
    const InstDef*d=find_inst(op);
    if(!d||d->fmt!=0||d->op!=21||d->f2!=1) return -1;
    if(strcmp(op,"FEQ")&&strcmp(op,"FLT")&&strcmp(op,"FLE")) return -1;
    if(rd<0||rd>31) return -1;
    int a=trv_fidx(fs1),b=trv_fidx(fs2);
    if(a<0||b<0) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                         rec_bpack(rd,a),rec_cpack(b,0,0),TY_SRC_NA));
    return 0;
}
static int emit_fcvt_v(const char*op,int rd,int rs1){
    const InstDef*d=find_inst(op);
    if(!d||d->fmt!=0||d->op!=20) return -1;
    int f2i=(d->fu==5||d->fu==8);
    if(!f2i&&d->fu!=7) return -1;
    int fd,fs;
    if(f2i){ fs=trv_fidx(rs1); if(fs<0||rd<0||rd>31) return -1; fd=rd; }
    else   { fd=trv_fidx(rd);  if(fd<0||rs1<0||rs1>31) return -1; fs=rs1; }
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                         rec_bpack(fd,fs),rec_cpack(0,0,0),TY_SRC_NA));
    return 0;
}

/* U3：整数寄存器 v 与 TF45 raw 的双向转换，结果落 TPOOL[d0]（维持求值不变量）。
 * 浮点值的运行时载体始终是整数寄存器里的 TF45 raw，freg 只在指令瞬间借用：
 *   to_float=1 (i2f)：v 是普通整数 → FCVT.F(rd=freg, rs1=v) → FSW → LW 回 TPOOL[d0]（raw）
 *   to_float=0 (f2i)：v 是 TF45 raw → FLW 进 freg → FCVT.W.T(rd=整数, rs1=freg) → TPOOL[d0]（整数，向零截断）
 * 方向由 emit_fcvt_v 按 ITAB funct 硬校验；逆方向传入即 return -1。 */
static int emit_fcvt_raw(int v,int to_float,int d0){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F conversion without raw-move slot\n"); exit(2); }
    int d=CG.TPOOL[d0];
    int ff=facq();
    if(ff<0){ fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F conversion > %d)\n",TRV_FVAL_CAP); exit(2); }
    int so=CG.FSPILL_OFF + (ff-TRV_FVAL_BASE)*9;
    if(to_float){
        /* i2f：整数 v → FCVT.F → freg；再 FSW/LW 回整数寄存器（TF45 raw） */
        if(emit_fcvt_v("FCVT.F", ff, v)!=0){ fprintf(stderr,"internal: FCVT.F emit failed\n"); exit(2); }
        if(emit_fsw_v("FSW", ff, 8, so)!=0){ fprintf(stderr,"internal: FSW i2f failed\n"); exit(2); }
        if(d!=v) emit_ri("ADDI", d, v, 0);   /* 先让 d 有 v 值兜底（下面覆盖） */
        load_off(d, 8, so, slot_int_t());
    } else {
        /* f2i：raw v → FLW 进 freg → FCVT.W.T → 整数寄存器 d */
        store_off(v, 8, so, slot_int_t());
        if(emit_flw_v("FLW", ff, 8, so)!=0){ fprintf(stderr,"internal: FLW f2i failed\n"); exit(2); }
        if(emit_fcvt_v("FCVT.W.T", d, ff)!=0){ fprintf(stderr,"internal: FCVT.W.T emit failed\n"); exit(2); }
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI", CG.TPOOL[d0], d, 0); d=CG.TPOOL[d0]; }
    }
    frel();
    CG.TDN=d0+1;
    return d;
}

/* B4-c：TF45 精确取负 = 翻转符号 trit。raw = s*3^44 + rest（rest < 3^44），
 * 故 raw<P_SIGN → +P_SIGN，否则 -P_SIGN。整数 SUB(0,raw) / -raw 都不对：
 * FSUB(0,a) 把 +0 变 +0，得不到 -0。P_SIGN 常量用编译期乘法链避免 ULL 溢出。 */
#define TF45_PSIGN ((tri_wide)1*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3*3)
static int emit_fneg_raw(int v,int d0){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F neg without raw-move slot\n"); exit(2); }
    int t=tacq();                         /* TPOOL[d0]：P_SIGN 常量槽 */
    load_imm128(t, TF45_PSIGN);
    int d=tacq();                         /* TPOOL[d0+1]：结果槽（不得与 t 同槽——
                                           * load_imm128 多段装载会覆写 t 自身，实测） */
    char*neg=newlbl("fnegn"),*end=newlbl("fnege");
    emit_branch("BGEU", v, t, neg);      /* s=1：raw>=P_SIGN，减符号权重 */
    emit_rr("ADD", d, v, t);             /* s=0：加符号权重 */
    emit_jal(ZERO,end);
    lbl(neg); emit_rr("SUB", d, v, t);
    lbl(end); CG.TDN=d0+2; return d;
}

/* ---- B4.5-a（DEF-FLOAT-STATIC-INIT-01）：静态初值的浮点常量求值 ----
 * 此前 init_encode 没有浮点概念：纯 N_NUM 把 TF45 raw 当整数原样写（正字面量碰巧对）；
 * 一元负按整数取负再编码（`double g=-3.0;` 得 0、`double g=-1e-14131;` 丢负号）；
 * 整数字面量给浮点目标不换算（`double g=3;` 得 0）；其余经 s_static 的整数算术把 raw 当整数
 * 运算（`double g=1.0-4.0;` 得垃圾、`int g=(int)3.9;` 得 raw 当整数）。运行期路径
 * （gen_init_at → emit_fcvt_raw → VM 的 FCVT）一直是对的，只有静态存储期这一条路错。
 *
 * 两条换算与 float/float.h 的运行期实现逐位同算法——tf_from_i128 / tf_to_i128_trunc：
 * 全程只用乘 / 除 / 取模 / 加减 / 比较，中间值不越 3^34 与 45-trit 有符号范围，宿主 __int128
 * 与 guest 45-trit long 同结果。三列互证见 tests/cc_fstatic_init.py 的 C 段
 * （静态初值 = 运行期同值 = 十进制判据）。
 *   范围外：浮点 → 整数的有限值越出 45-trit 有符号范围时，C 是未定义行为，运行期给的是回绕值
 *   （实测 `int x=(int)1e22;` 得 1137061880347498661358）；编译期不复现垃圾，响亮拒绝。
 *   Inf / NaN → 0，与运行期一致。
 *   _Bool ← 浮点按 C 语义：值 ≠ 0 即 1（±Inf 也是 1）。运行期今天是「截断后非零」
 *   （`(_Bool)0.5` 得 0，DEF-F2BOOL-CAST-01），那一半归 B4.5-c。
 * 折叠不了的——浮点算术 / 比较 / 调用，以及含浮点字面量的整数算术组合（`3*(int)2.0`）——
 * 同样响亮拒绝，不再静默出值；完整的编译期浮点折叠归 N-M4-1。
 * 一元负 = 翻转符号 trit（同 emit_fneg_raw）：整数取负不适用于 ±0，得不到 −0。 */
#define FSI_WHY_NC    "不是常量表达式"
#define FSI_WHY_FOLD  "浮点常量表达式无法在编译期折叠——编译期浮点算术 / 比较折叠归 N-M4-1"
#define FSI_WHY_RANGE "浮点常量转整数超出 45-trit 有符号范围（C 未定义行为；运行期得到的是回绕值）"

/* 浮点字面量节点：词法层在 s 上挂 TRV_FLT_MARK，numw 是 TF45 raw */
static int is_flit(Node*n){ return n&&n->k==N_NUM&&n->s&&!strcmp(n->s,TRV_FLT_MARK); }
/* 子树里有没有浮点字面量：整数目标的初值据此决定走不走换算 */
static int fnum_in(Node*n){
    if(!n) return 0;
    if(is_flit(n)) return 1;
    return fnum_in(n->e)||fnum_in(n->l)||fnum_in(n->r)||fnum_in(n->cond)||fnum_in(n->then)||fnum_in(n->els);
}
/* 整数 → TF45 raw（同 tf_from_i128）。e = 使 x ≥ 3^e 的最大值；e ≤ 33 时尾数 M = x·3^(33−e)
 * 精确，否则 M = x / 3^(e−33)，2r ≥ 除数进位（最近舍入、半升）；M 到 3^34 则 M/3、e 加一
 * （x = 3^(e+1)−1 会进上来）。零带符号。 */
static tri_wide tf_raw_from_int(tri_wide a){
    tri_wide x=a<0?-a:a, p=1, m3=1, d3=1, M, r, P34=s_pow3(34);
    int e=0, i;
    if(!x) return a<0?TF45_PSIGN:0;
    while(x>=p*3){ p*=3; e++; }
    if(e<=33){ for(i=e;i<33;i++) m3*=3; M=x*m3; }
    else { for(i=33;i<e;i++) d3*=3; M=x/d3; r=x%d3; if(2*r>=d3) M+=1; }
    if(M>=P34){ M/=3; e+=1; }
    return (a<0?TF45_PSIGN:0)+(tri_wide)(e+TRV_TF_BIAS_W)*P34+M;
}
/* TF45 raw → 向零截断的整数（同 tf_to_i128_trunc）。阶码 59048 是 ±Inf / NaN，得 0。
 * 小数点左侧有 e3 位就把尾数乘 3 e3 次；每次乘之前先判会不会越出 45-trit 有符号范围——
 * 越了是 C 的未定义行为，*ok=0 交给调用方响亮拒绝。e3 < 0 且 −e3 ≥ 34 时商必为 0。 */
static tri_wide tf_int_from_raw(tri_wide raw,int*ok){
    tri_wide neg=raw>=TF45_PSIGN, r=neg?raw-TF45_PSIGN:raw, P34=s_pow3(34);
    tri_wide E=r/P34, M=r-E*P34, x, d3, lim=s_half()/3;
    long e3; int i;
    *ok=1;
    if(E>=TRV_TF_MAXEXP_W-1) return 0;
    if(E==0&&M==0) return 0;
    e3=(long)E-TRV_TF_BIAS_W-33;
    if(e3>=0){ x=M; for(i=0;i<e3;i++){ if(x>lim){ *ok=0; return 0; } x*=3; } }
    else { if(-e3>=34) return 0; d3=1; for(i=0;i<-e3;i++) d3*=3; x=M/d3; }
    return neg?-x:x;
}
/* 值 = TF45 raw。接受：浮点字面量、一元 ±、浮点类型之间的 cast、三目（条件是整数常量）、
 * 任意整数常量表达式（先折成整数再换算）。
 * 三目按结构取选中的一臂再换算，不看这个节点自己的类型：expr_type_calc 没有 N_IF 分支，
 * 条件表达式现在一律落默认的 int（两臂都是浮点也是；DEF-COND-TYPE-01，另批修）。 */
static int s_fval(Node*n,tri_wide*out,const char**why){
    Type*et=expr_type_adt(n);
    if(n->k==N_IF){ tri_wide c; if(!s_ival(n->cond,NULL,&c,why)) return 0; return s_fval(c?n->then:n->els,out,why); }
    if(!(et&&type_is_float_t(et))){              /* 整数类型的表达式 → 整数 → TF45 */
        if(!s_ival(n,NULL,out,why)) return 0;
        *out=tf_raw_from_int(*out); return 1;
    }
    if(is_flit(n)){ *out=n->numw; return 1; }
    if(n->k==N_UN&&n->s&&n->e){
        if(!strcmp(n->s,"+")) return s_fval(n->e,out,why);
        if(!strcmp(n->s,"-")){
            if(!s_fval(n->e,out,why)) return 0;
            *out=(*out<TF45_PSIGN)?*out+TF45_PSIGN:*out-TF45_PSIGN; return 1;
        }
    }
    if(n->k==N_CAST&&n->e) return s_fval(n->e,out,why);
    *why=FSI_WHY_FOLD; return 0;
}
/* 值 = 整数。子树里没有浮点字面量的直接交给 s_static；有的只接受「求值会经过浮点」的那几种：
 * 浮点 → 整数（就在这里换算；目标 tgt 是 _Bool 时按 C 语义判非零）、一元 + - !、三目、cast。
 * 其余（含浮点字面量的整数算术组合等）折叠不了。sizeof 的操作数不求值，照旧走 s_static。 */
static int s_ival(Node*n,Type*tgt,tri_wide*out,const char**why){
    Type*et=expr_type_adt(n);
    SVal sv;
    if(!fnum_in(n)){
        if(!s_static(n,&sv)||sv.sym){ *why=FSI_WHY_NC; return 0; }
        *out=sv.v; return 1;
    }
    if(et&&type_is_float_t(et)){
        tri_wide rv; int inr=1;
        if(!s_fval(n,&rv,why)) return 0;
        if(tgt&&(type_kind(tgt)==TY_BOOL||type_kind(tgt)==TY_TBOOL)){
            *out=!(rv==0||rv==TF45_PSIGN); return 1;
        }
        *out=tf_int_from_raw(rv,&inr);
        if(!inr){ *why=FSI_WHY_RANGE; return 0; }
        return 1;
    }
    switch(n->k){
    case N_SIZEOF:                                   /* 操作数不求值：里面的浮点字面量不算数 */
        if(!s_static(n,&sv)||sv.sym){ *why=FSI_WHY_NC; return 0; }
        *out=sv.v; return 1;
    case N_UN:
        if(!n->s||!n->e) break;
        if(!strcmp(n->s,"+")) return s_ival(n->e,tgt,out,why);
        if(!strcmp(n->s,"-")){ if(!s_ival(n->e,tgt,out,why)) return 0; *out=-*out; return 1; }
        if(!strcmp(n->s,"!")){ if(!s_ival(n->e,NULL,out,why)) return 0; *out=(*out==0); return 1; }
        break;
    case N_IF:
        if(!s_ival(n->cond,NULL,out,why)) return 0;
        { int c=(*out!=0); return s_ival(c?n->then:n->els,tgt,out,why); }
    case N_CAST:
        {   Type*ct=expr_type_adt(n);
            if(!ct||ty_has_ptr(ct)) break;
            if(!s_ival(n->e,ct,out,why)) return 0;
            *out=s_cast_narrow(ct,0,*out); return 1; }
    default: break;
    }
    *why=FSI_WHY_FOLD; return 0;
}

/* B4-d：浮点 ++/-- 的 ±1.0 步长。整数路径 inc_step_add 的 ADDI 1 对 TF45 raw
 * 是错编（raw(1.0)=492382671561522338679 ≠ 1）——旧值经 FLW 进 freg，FADD/FSUB
 * 步长后 FSW 写回，旧值/新值都落整数寄存器。dec=1 时步长取负（FSUB 用正步长
 * 等价）。返回新值所在寄存器（CG.TPOOL[d0]）。 */
static int emit_fincdec(int oldv,int d0,int dec){
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F incdec without raw-move slot\n"); exit(2); }
    int fa=facq(), fb=facq();
    if(fa<0||fb<0){ fprintf(stderr,"UNSUPPORTED: freg pool exhausted\n"); exit(2); }
    int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*9;
    store_off(oldv, 8, so, slot_int_t());
    if(emit_flw_v("FLW", fa, 8, so)!=0) exit(2);
    int one=tacq(); load_imm128(one, (tri_wide)1);
    if(emit_fcvt_v("FCVT.F", fb, one)!=0) exit(2);       /* fb = raw(1.0) */
    if(dec){                                             /* B4-d: -- 走 FSUB 正步长 */
        if(emit_farith_v("FSUB", fa, fa, fb)!=0) exit(2);
    } else {
        if(emit_farith_v("FADD", fa, fa, fb)!=0) exit(2);
    }
    if(emit_fsw_v("FSW", fa, 8, so)!=0) exit(2);
    int d=CG.TPOOL[d0];
    load_off(d, 8, so, slot_int_t());
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}

/* B4-c：裸浮点真值 bool(a) = (a != +0.0)。+0.0 由 FCVT.F(ZERO) 直接产出
 *（比 B4-b 原拟双 FLW 少一次搬运），FEQ 结果取反得真值——-0.0 正确为假
 *（TF45 raw=0 唯一对应 +0.0、raw=P_SIGN 唯一对应 -0.0，FEQ 走 VM tf_cmp
 * 真 TF45 语义）。ARCH-TRAMPO 跳板已兜底 imm13，不再做整数 SLTU 收缩。
 * 关系比较不走这里，仍走 B4-a 的 emit_fcmp_v。 */
static int emit_ftruth(int v,int d0){
    /* B4-c: 浮点真值转换（FEQ(a,+0.0) 取反） */
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F truth without raw-move slot\n"); exit(2); }
    int fa=facq(), fz=facq();
    if(fa<0||fz<0){
        fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F truth > %d)\n",TRV_FVAL_CAP);
        exit(2);
    }
    int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*9;          /* fa/fz 先后共用同一搬运槽 */
    store_off(v, 8, so, slot_int_t());
    if(emit_flw_v("FLW", fa, 8, so)!=0){ fprintf(stderr,"internal: FLW truth a failed\n"); exit(2); }
    if(emit_fcvt_v("FCVT.F", fz, ZERO)!=0){ fprintf(stderr,"internal: FCVT.F truth zero failed\n"); exit(2); }
    int d=CG.TPOOL[d0];
    if(emit_fcmp_v("FEQ", d, fa, fz)!=0){ fprintf(stderr,"internal: F truth FEQ emit failed\n"); exit(2); }
    emit_ri("SLTIU", d, d, 1);                             /* a==+0.0 → 1 取反成 a!=+0.0 */
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}

/* B3-3b 白盒自检（TRV_FVAL_SELFTEST=1，只报不写产物、main 早期返回）：
 * 逐位对拍 isa.encode 固化期望值（算术/搬运/转换三类各取边界寄存器号），
 * 钉住 fval 虚拟号→物理号的换算；越界与整数号混入必须 return -1 且不产记录；
 * 分配器 8 槽边界与"释放后可复用"亦测。调用面封闭，不碰 eval/eval_bin/lex/fsem。 */
static int fval_selftest(void){
    static const struct { const char*op; int fd,fs1,fs2; uint32_t want; } A[]={
        {"FADD",64,65,66,132348511u},{"FSUB",71,95,79,153667576u},
        {"FMUL",95,64,71,140305654u},{"FDIV",79,72,88,167568364u}
    };
    static const struct { const char*op; int fd,base,imm; uint32_t want; } M[]={
        {"FLW",64,5,0,100622u},{"FLW",95,27,100,159966785u},
        {"FSW",79,10,-40,3381763601u},{"FSW",64,31,0,616754u}
    };
    static const struct { const char*op; int rd,rs1; uint32_t want; } V[]={
        {"FCVT.W",5,67,70139u},{"FCVT.W.T",10,84,411446u},{"FCVT.F",71,13,271397u}
    };
    /* B4-a：F 比较固化组（edge 寄存器号：rd=0/5/31 整数，fs1/fs2=fval 64..95）。
     * want 与 isa.encode(FEQ/FLT/FLE, rd, 物理freg, 物理freg) 逐位对拍。 */
    static const struct { const char*op; int rd,fs1,fs2; uint32_t want; } C[]={
        {"FEQ",0,64,65,130734507u},{"FLT",5,95,64,129752679u},{"FLE",31,72,88,167566611u}
    };
    int n=0,bad=0;
    { /* 编号判定边界 */
        struct { int v,w; } B[]={{63,-1},{64,0},{95,31},{96,-1},{-1,-1}};
        for(unsigned k=0;k<sizeof(B)/sizeof(B[0]);k++){
            n++; if(trv_fidx(B[k].v)!=B[k].w){ bad++;
                fprintf(stderr,"FVAL_SELFTEST fidx(%d)=%d want %d\n",B[k].v,trv_fidx(B[k].v),B[k].w); }
        }
        n++; if(trv_fval(0)!=64||trv_fval(31)!=95||trv_fval(32)!=-1||trv_fval(-1)!=-1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST trv_fval 边界错\n"); }
    }
    for(unsigned k=0;k<sizeof(A)/sizeof(A[0]);k++){
        int before=CG.NREC;
        int rc=emit_farith_v(A[k].op,A[k].fd,A[k].fs1,A[k].fs2);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",A[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=A[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",A[k].op,w,A[k].want); }
    }
    for(unsigned k=0;k<sizeof(M)/sizeof(M[0]);k++){
        int ld=!strncmp(M[k].op,"FLW",3), before=CG.NREC;
        int rc=ld?emit_flw_v(M[k].op,M[k].fd,M[k].base,M[k].imm)
                 :emit_fsw_v(M[k].op,M[k].fd,M[k].base,M[k].imm);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",M[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=M[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",M[k].op,w,M[k].want); }
    }
    for(unsigned k=0;k<sizeof(V)/sizeof(V[0]);k++){
        int before=CG.NREC;
        int rc=emit_fcvt_v(V[k].op,V[k].rd,V[k].rs1);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",V[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=V[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",V[k].op,w,V[k].want); }
    }
    for(unsigned k=0;k<sizeof(C)/sizeof(C[0]);k++){
        int before=CG.NREC;
        int rc=emit_fcmp_v(C[k].op,C[k].rd,C[k].fs1,C[k].fs2);
        n++; if(rc!=0||CG.NREC!=before+1){ bad++;
            fprintf(stderr,"FVAL_SELFTEST %s 发射失败(rc=%d,nrec+%d)\n",C[k].op,rc,CG.NREC-before); continue; }
        uint32_t w=rec_encode(rec_getv(before),before); n++;
        if(w!=C[k].want){ bad++; fprintf(stderr,"FVAL_SELFTEST %s 编码 %u want %u\n",C[k].op,w,C[k].want); }
    }
    { /* 整数号混入 freg 槽、fval 混入整数槽、越界、非 F opcode：全拒且不产记录 */
        struct { const char*op; int a,b,c; } X[]={
            {"FADD",5,65,66},{"FADD",64,5,66},{"FADD",64,65,5},
            {"FLW",5,5,0},{"FLW",64,63,0},{"FSW",5,5,0},{"FSW",64,-1,0},
            {"FCVT.W",67,3,0},{"FCVT.F",7,67,0},{"ADD",64,65,66},{"FCVT.W",64,3,0}
        };
        for(unsigned k=0;k<sizeof(X)/sizeof(X[0]);k++){
            int before=CG.NREC,rc;
            if(!strcmp(X[k].op,"FADD")||!strcmp(X[k].op,"ADD"))
                rc=emit_farith_v(X[k].op,X[k].a,X[k].b,X[k].c);
            else if(!strcmp(X[k].op,"FLW")) rc=emit_flw_v(X[k].op,X[k].a,X[k].b,X[k].c);
            else if(!strcmp(X[k].op,"FSW")) rc=emit_fsw_v(X[k].op,X[k].a,X[k].b,X[k].c);
            else rc=emit_fcvt_v(X[k].op,X[k].a,X[k].b);
            n++; if(rc!=-1||CG.NREC!=before){ bad++;
                fprintf(stderr,"FVAL_SELFTEST %s 混用未被拒(rc=%d,nrec+%d)\n",X[k].op,rc,CG.NREC-before); }
        }
        /* B4-a：F 比较逆例——rd 混入 fval、fs 混入整数、越界、.S 档、非比较 opcode */
        { struct { const char*op; int rd,fs1,fs2; } Y[]={
            {"FEQ",64,65,66},{"FEQ",5,5,66},{"FLT",5,65,5},
            {"FLE",32,64,65},{"FEQ.S",5,64,65},{"FADD",5,64,65}
          };
          for(unsigned k=0;k<sizeof(Y)/sizeof(Y[0]);k++){
            int before=CG.NREC;
            int rc=emit_fcmp_v(Y[k].op,Y[k].rd,Y[k].fs1,Y[k].fs2);
            n++; if(rc!=-1||CG.NREC!=before){ bad++;
                fprintf(stderr,"FVAL_SELFTEST FCMP %s 混用未被拒(rc=%d,nrec+%d)\n",Y[k].op,rc,CG.NREC-before); }
          }
        }
    }
    { /* 分配器：8 槽全满后第 9 次拒；释放后复用；fin_fp 只看已分配槽 */
        int save=CG.FDN; CG.FDN=0;
        int ok=1; for(int i=0;i<TRV_FVAL_CAP;i++){ int v=facq(); if(v!=64+i) ok=0; }
        n++; if(!ok){ bad++; fprintf(stderr,"FVAL_SELFTEST facq 序列错\n"); }
        n++; if(facq()!=-1){ bad++; fprintf(stderr,"FVAL_SELFTEST facq 满池未拒\n"); }
        n++; if(!fin_fp(64)||!fin_fp(71)||fin_fp(72)||fin_fp(5)){ bad++;
            fprintf(stderr,"FVAL_SELFTEST fin_fp 判据错\n"); }
        frel(); n++;
        if(facq()!=71){ bad++; fprintf(stderr,"FVAL_SELFTEST frel 后未复用\n"); }
        CG.FDN=save;
    }
    fprintf(stderr,"FVAL_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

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


