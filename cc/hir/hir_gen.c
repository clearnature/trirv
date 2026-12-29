// clang-format off
/* hir_gen.c — SPLIT-CC SPLIT-5 5-1：HIR 树分析辅助与 gen_func_hir（原 cc/cc.c:206–624 逐字迁出）。
 * 原位单次 include（cc/cc.c 原 hir_loader.c 之后）；不改解析序与产物。
 * standalone 条件包含 be_cg_hir.c 取得 hr_ 函数/类型/后端原型面；unity 由 cc.c 提供。 */
#ifndef TRV_HIR_GEN_UNITY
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
#include "../cg/trirv_isa.h"
#include "hir_loader.h"
#include "../cg/be_cg_hir.c"
extern int is_syscall_name(const char*s);
static int hirl_cbin_sub(int sub);
#endif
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
    spillbase = ns * 8;
    CG.FSPILL_OFF = fspill ? spillbase + spill : -1;
    CG.CSAVE_OFF = spillbase + spill + fspill;
    CG.ARG_OFF = CG.CSAVE_OFF + TPOOL_CAP * 8;
    narg_slots = 8;
    { int ma = hirl_max_args(hf->body); if(ma > narg_slots) narg_slots = ma + 2; }
    hirl_argblk_walk(hf->body, 0, &arg_maxd);
    /* 聚合体 ABI 批 A：sret 调用点缓冲编号（在 CG.LOC 已含参数/局部后、帧布局前）；
       *cur 的起点 = 0，sret_bytes 由 cnt 个槽各 ret 尺寸累计——合成槽的 off 在
       CG.SRET_BASE 赋值后统一置（见下方收尾循环）。 */
    { int sc = 0;
      if(hirl_sret_walk(hf->body, rec->hc, &sret_bytes, &sc)){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
    }
    argsz = narg_slots * 8;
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
    call_bytes = (hascall ? (TPOOL_CAP * 8 + (arg_maxd + 1) * argsz) : 0) + sret_bytes;
    framesize = 16 + ns * 8 + spill + fspill + call_bytes;
    CG.CUR_FRAME = need_frame ? framesize : -1;
    if(getenv("TRV_DUMP_CC"))
        fprintf(stderr, "[cc] %s: CC_N=%d ns=%d spill=%d hascall=%d need_frame=%d\n",
                rec->name, CG.CC_N, ns, spill, hascall, need_frame);
    if(need_frame){
        emit_ldst("SW", 8, 0, 2);
        if(hascall) emit_ldst("SW", 1, 8, 2);
        emit_ri("ADDI", FP, SP, 16);
        for(k = 0; k < ns; k++) emit_ldst("SW", sregs[k], savbase + k * 8, 8);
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
        load_off(rr, 31, i * 8, slot_int_t());   /* TF40：字=8 tryte（旧 45-trit 残 9——>8 参函数第 9 参起全错） */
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
        for(k = 0; k < ns; k++) emit_ldst("LW", sregs[k], savbase + k * 8, 8);
        if(hascall) emit_ldst("LW", 1, -8, 8);
        emit_ri("ADDI", SP, FP, -16);
        emit_ldst("LW", 8, 0, 2);
    }
    emit_jalr0(ZERO,RA);
    free(hf->slots);
    hf->slots = NULL;
    if(rec->hc){ hir_ctx_free(rec->hc); rec->hc = NULL; }
}
