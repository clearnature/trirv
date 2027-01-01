// clang-format off
/* be_obj.c — SPLIT-CC SPLIT-2b：prog/sym/记录编码/弛豫判定段（原 cc/cc.c:18737–19009 逐字迁出）。
 * 原位置单次 include；与 be_asm.c / be_obj_write.c 保持预处理顺序等价。 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wide.h"
#include "arena.h"
#include "type.h"
#include "trirv_isa.h"
#include "be_shared.h"
#include "be_cg_types.h"
#include "be_link_types.h"
#ifdef TRV_BE_ASM_OBJ_UNITY
#else
#define TRV_BE_VIEW_NO_PG 1
#define TRV_BE_VIEW_PROTOS_COMMON 1
#include "be_standalone.h"
static const int SCRATCH=4;
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
/* 两遍汇编 */
/* ---- 符号地址装载展开（2026-11-22 §5.7，链接器首案核心） ----
 * LINE 里的 `&name` 地址引用（数据全局/函数）由 assemble_all 在汇编期展开为
 * load_imm128 等价的分段装载序列（1~N 条）。两遍（计数/编码）走同一生成器，
 * 标签下标保持一致。动机：数据地址（如 qs_tmp_wide@2511）超出 ADDI 的 IMM7
 * （±1093），且烘焙 gen 期常量会被跨单元重排/peephole 弄错位——符号化 +
 * 汇编期展开一次解决。 */
/* ---- L15 W4.1 细块视图：prog 指令槽表（汇编与 TRV2 发射共用）--------------------------------
 * 计数轮定出槽数后整块 calloc(progcap) 是一次 2.4M 请求，放不进降低点之后最大只剩 246,510 的空闲洞
 * （W4.1 RFC 实测）→ 顶高 brk 2,399,382。改成固定块长 3^6 = 729 槽（6,561 tryte）逐块 calloc：
 * 每块落得进碎洞；块数上限 3^6 = 729（531,441 槽），超限硬报错。取槽只经 PGW(i)（下标实参不得带
 * 副作用——宏里求值两次）；pg_alloc 失败时返回实际槽数 < cap，由调用方诚实停机。 */
static uint32_t*PG_BLK[PG_MAXC];
static int PG_N;
static int pg_alloc(int cap){                 /* 增量分配块表，返回累计容量（槽数）；失败返回已分配容量 */
    int need=(cap+PG_SLOTS-1)/PG_SLOTS; int c;
    if(need>PG_MAXC) return 0;
    for(c=PG_N;c<need;c++){
        PG_BLK[c]=calloc((size_t)PG_SLOTS,sizeof(uint32_t));
        if(!PG_BLK[c]) return PG_N*PG_SLOTS;
        PG_N=c+1;
    }
    return PG_N*PG_SLOTS;
}
static void pg_zero(void){                    /* 复用：全部块清零（与整块 memset 等价） */
    int c;
    for(c=0;c<PG_N;c++) memset(PG_BLK[c],0,(size_t)PG_SLOTS*sizeof(uint32_t));
}
static void pg_putn(int idx,const uint32_t*w,int used){ int k; for(k=0;k<used;k++) PGW(idx+k)=w[k]; }
static int sym_emit_seg(uint32_t*prog,int idx,int rd,long long n){
    if(n<0){ idx=sym_emit_seg(prog,idx,rd,-n);
             if(prog) prog[idx]=encR(O_OP,1,rd,0,0,rd);   /* SUB rd, zero, rd */
             return idx+1; }
    long long h=n/2187, lo=n%2187; const long long HALF7=(2187-1)/2;
    if(lo>HALF7){ lo-=2187; h++; }
    if(h==0){ if(prog) prog[idx]=encI(O_OPIMM,(int)lo,0,0,rd); return idx+1; }
    if(prog) prog[idx]=encU(O_LUI,(int)h,rd);                      /* LUI rd, h */
    idx++;
    if(lo){ if(prog) prog[idx]=encI(O_OPIMM,(int)lo,rd,0,rd); idx++; }  /* ADDI rd, rd, lo */
    return idx;
}
static int sym_emit(uint32_t*prog,int idx,int rd,long long v){
    if(v==0){ if(prog) prog[idx]=encI(O_OPIMM,0,0,0,rd); return idx+1; }
    const long long B=3486784401LL; const long long HALFB=(B-1)/2;
    long long segs[8]; int ns=0; long long m=v;
    while(m){ long long seg=m%B; m/=B; if(seg>HALFB){seg-=B;m++;} segs[ns++]=seg; }
    idx=sym_emit_seg(prog,idx,rd,segs[ns-1]);
    for(int i=ns-2;i>=0;i--){
        if(prog) prog[idx]=encI(O_OPIMM,20,rd,4,rd);              /* SLLI rd, rd, 20 */
        idx++;
        idx=sym_emit_seg(prog,idx,SCRATCH,segs[i]);
        if(prog) prog[idx]=encR(O_OP,0,SCRATCH,rd,0,rd);          /* ADD rd, rd, tp */
        idx++;
    }
    return idx;
}
/* 从汇编行解析 &sym 的值与目的寄存器（操作数一）；成功返回 0。
 * is_lbl=1 表示值来自函数标签（TRV2 发射需随流重排重写）——
 * 全局数据地址不受流打包影响，标记 0。 */
static int sym_parse_lbl(const char*line,char*sym,int symcap,long long*val,int*rd,int*is_lbl);
static int sym_parse(const char*line,char*sym,int symcap,long long*val,int*rd){
    int dummy; return sym_parse_lbl(line,sym,symcap,val,rd,&dummy);
}
static int sym_parse_lbl(const char*line,char*sym,int symcap,long long*val,int*rd,int*is_lbl){
    *is_lbl=0;
    const char*amp=strchr(line,'&'); if(!amp) return -1;
    snprintf(sym,symcap,"%s",amp+1);
    char*e2=sym; while(*e2&&!isspace((unsigned char)*e2)&&*e2!=',')e2++; *e2=0;
    int la=find_label(sym);
    if(la<0 && !ASM.RELAX_MODE) la=prev_label(sym);   /* 计数期前向引用：上一轮布局 */
    if(la>=0){ *val=(long long)la*4; *is_lbl=1; }
    else if(!strncmp(sym,"__strocc_",9)||!strncmp(sym,"__strimp_",9)||!strncmp(sym,"__str_",6)
            ||!strncmp(sym,"__strh_",7)){
        /* 字符串符号（2026-11-22 §5.7 字符串符号化）：__str_<k>（主单元）/
           __strimp_<j>（导入单元，经改名映射）/ __strocc_<o>（M3-04-β 函数体
           occurrence，经 OCC_K 映射到最终 k）/ __strh_<k>（X1-T0b HIR 模块串，
           模块内下标 + HIR_STR_BASE）——k/j = STRSEG 下标，
           地址 = STRSEG_START + 前缀和 STRLEN[0..k-1] */
        int k=-1;
        if(!strncmp(sym,"__strocc_",9)){
            int o=atoi(sym+9);
            if(o<0||o>=CG.NOCC||CG.OCC_K[o]<0) return -1;
            k=CG.OCC_K[o];
        }
        else if(!strncmp(sym,"__strimp_",9)) k=atoi(sym+9);
        else if(!strncmp(sym,"__strh_",7)) k=HIR_STR_BASE+atoi(sym+7);
        else k=atoi(sym+6);
        if(k<0||k>CG.NSTR) return -1;
        long long a=CG.STRSEG_START;
        for(int t=0;t<k&&t<CG.NSTR;t++) a+=CG.STRLEN[t];
        *val=a;
    }
    else { Global*gd=global_find(sym); if(!gd) return -1; *val=gd->addr; }
    {   /* 目的寄存器 = 助记符后的第一个操作数 */
        char op[32]; if(sscanf(line,"%31s",op)!=1) return -1;
        const char*p=line+strlen(op); while(*p==' '||*p=='\t')p++;
        char rn[32]; int k=0;
        while(*p&&*p!=','&&*p!=' '&&*p!='\t'&&k<31) rn[k++]=*p++;
        rn[k]=0;
        *rd=find_reg(rn);
    }
    return *rd>=0?0:-1;
}

/* DEF-RELAX-01：文本行的槽位记法。计数轮与判定轮共用这一份（各写一遍，汇编文本上的 strchr 清点
 * 就翻倍）。返回这一行占的槽数：
 *   带标签的行  → 先记标签（add=1 时；判定轮的标签已由计数轮登记，不重复），冒号后的指令占 1 槽
 *   &符号 行    → 解析得展开条数；未命中（首轮前向引用）按保守上界 7 槽
 *   普通指令行  → -1，由调用方编码并按弛豫标记占槽 */
static int asm_txt_count(char*s,int idx,int add){
    if(*s&&strchr(s,':')){ char*colon=strchr(s,':'); *colon=0; if(add) add_label(s,idx); *colon=':';
        char*t=colon+1; while(*t==' '||*t=='\t')t++; return *t?(asm_long_is(t)?2:1):0; }
    else if(*s&&strchr(s,'&')){
        char sym[128]; long long v; int rd;
        if(sym_parse(s,sym,sizeof(sym),&v,&rd))
            return 7;                     /* 未命中（首轮前向引用）：保守上界 */
        return sym_emit(NULL,idx,rd,v)-idx; /* 仅计数 */
    }
    else if(*s&&asm_long_is(s)) return 2;  /* ADR-63：长指令占 2 槽 */
    return -1;
}


/* M3-02 B2a：记录级编码——汇编侧不再把指令行还原成文本再逐行解析。
 * RAW/RAW_SYM/SYM 行仍走文本路径（rec_text + asm_line/sym_parse_lbl）；
 * 指令记录直接按字段编码。ASM.CURASM 仍用 rec_text 生成，保持诊断原文。 */
static int rec_label_slot(int atomid,int allow_prev){
    const char*n=atom_name(atomid);
    int lt=find_label(n);
        if(lt<0&&allow_prev&&ASM.RELAX_MODE) lt=prev_label(n);
        if(lt<0&&!ASM.RELAX_MODE) lt=prev_label(n);   /* ARCH-TRAMPO：veneer 判距需要上一轮布局（前向引用） */
        if(lt<0&&ASM.ASM_FINAL) asm_undef(n);
    return lt;
}
static uint32_t rec_encode(long long r,int idx){
    int kind=rec_kind(r);
    int ix=kind-REC_KIND_INS;
    const InstDef*d=&ITAB[ix];
    int a=rec_a(r), b=rec_b(r), c=rec_c(r);
    int b0=b%243,b1=b/243,c0=c%243;
    int imm=a-REC_BIAS;
    { char lb[512]; rec_text(r,lb,sizeof lb); snprintf(ASM.CURASM,sizeof ASM.CURASM,"%s",lb); }
    if(!strcmp(d->n,"ECALL")) return encI(O_SYSTEM,0,0,0,0);
    if(!strcmp(d->n,"FENCE.I")) return encI(O_FENCE,1,0,0,0);
    if(d->fmt==0){
        if(!strcmp(d->n,"TNOT")) return encR(O_TLOGIC,2,0,b1,0,b0);
        return encR(d->op,d->f2,c0,b1,d->fu,b0);
    }
    if(d->fmt==1){
        if(rec_is_load(d->n)){
            if(tc_compact()&&!strcmp(d->n,"LW")&&b1==TC_FP&&tc_reg(b0)>=0
               &&imm>=-IMM7_LIM&&imm<=IMM7_LIM)
                return enc_tc(1,tc_reg(b0),imm);
            return encI(d->op,imm,b1,d->fu,b0);
        }
        if(tc_compact()&&!strcmp(d->n,"ADDI")&&tc_reg(b0)>=0&&tc_reg(b1)>=0
           &&imm>=-40&&imm<=40)
            return enc_tc_addi(tc_reg(b0),tc_reg(b1),imm);
        return encI(d->op,imm,b1,d->fu,b0);
    }
    if(d->fmt==2){
        if(rec_is_store(d->n)){
            if(tc_compact()&&!strcmp(d->n,"SW")&&b1==TC_FP&&tc_reg(b0)>=0
               &&imm>=-IMM7_LIM&&imm<=IMM7_LIM)
                return enc_tc(2,tc_reg(b0),imm);
            return encS(d->op,imm,b0,b1,d->fu);
        }
        /* B3-2：FSW 是访存（rs2=freg 源、rs1=整数地址），但不在 rec_is_store 名单，
         * 若落到下方 branch 路径会把 rs2/rs1 串反、立即数当分支偏移丢掉——静默错编。
         * opcode=20 的 S 型访存档（funct 2/3）按 S 编码，字段同 SW：rec_bpack(fs,base)。 */
        if(d->op==20){
            return encS(d->op,imm,b0,b1,d->fu);
        }
        int rp=rlx_find(ASM.RELAX_CUR);
        int lt=rec_label_slot(a,1);
        int bimm=(lt>=0)?(lt-idx):0;
        int lim=br_window_slots();
        /* DEF-RELAX-01：已标记的分支不再判距。形态固定为反条件短跳（imm=2）+ 编码轮的 JAL，
         * 目标槽每次取当前标签表——窗内的已标记分支照样正确（与距离无关）。此前窗内的已标记
         * 分支要么走 TC 压缩再跟一条陈旧目标的 JAL（短跳成立、不成立也跳），要么 JAL 指向
         * 标记那一刻的旧位置。 */
        if(rp>=0){
            if(lt>=0) ASM.RLX_LV[rp]=lt;
            int rev=(d->fu%2)?d->fu-1:d->fu+1;
            return encS(d->op,2,b1,b0,rev);
        }
        if(tc_compact()&&b1==0&&lt>=0&&tc_reg(b0)>=0&&bimm>=-lim&&bimm<=lim)
            return enc_tc(!strcmp(d->n,"BEQ")?3:4,tc_reg(b0),bimm);
        if(lt>=0&&(bimm>lim||bimm<-lim)){
            if(rlx_mark(ASM.RELAX_CUR,lt)) ASM.RELAX_HIT=1;
            int rev=(d->fu%2)?d->fu-1:d->fu+1;
            return encS(d->op,ASM.RELAX_MODE?2:bimm,b1,b0,rev);
        }
        return encS(d->op,bimm,b1,b0,d->fu);
    }
    if(!strcmp(d->n,"JAL")){
        int lt=rec_label_slot(a,0);
        if(lt<0&&ASM.RELAX_MODE) lt=prev_label(atom_name(a));   /* ARCH-TRAMPO：计数轮前向引用用上一轮布局（否则首轮永远看不到越窗） */
        int jimm=(lt>=0)?(lt-idx):0;
        int rp=rlx_find(ASM.RELAX_CUR);
        if(rp>=0){                                               /* DEF-RELAX-01：已标记的 veneer，目标槽同样每次刷新 */
            if(lt>=0) ASM.RLX_LV[rp]=lt;
            if(!ASM.RELAX_MODE) return encU(O_JAL,jimm,b0);
            return encU(O_JAL,199290,b0);
        }
        if(tc_compact()&&lt>=0&&(b0==ZERO||b0==RA)&&jimm>=-2460&&jimm<=2460)
            return enc_tc_jump(b0==RA?1:0,jimm);
        /* ARCH-TRAMPO：JAL 越窗 → veneer-in-place。判据用槽距保守窗
         * IMM13_LIM/4：TRV2 密度 3~4 tryte/槽，4×199290=796160 ≤ 797161
         * 确定装得下；199291 起可能越窗 → 必跳板（可能越就跳，绝不漏）。
         * TRV1 槽制 imm13 就是槽距，同一窗同样保守。TC 近调用（±2460）
         * 已在上面先行，远距必不满足 TC 窗，互不干扰。 */
        if(lt>=0&&ASM.OUT_FMT_TRV2&&(jimm>TRV_TRAMPO_SLOTWIN||jimm<-TRV_TRAMPO_SLOTWIN)){
            if(rlx_mark2(ASM.RELAX_CUR,lt,1)) ASM.RELAX_HIT=1; /* veneer 标记；布局将变 → 外层再迭代 */
            if(!ASM.RELAX_MODE) return encU(O_JAL,jimm,b0);   /* 编码轮：占位词被 veneer 覆盖 */
            return encU(O_JAL,199290,b0);                     /* 计数轮占位（值无意义） */
        }
        return encU(O_JAL,jimm,b0);
    }
    return encU(d->op,imm,b0);                /* LUI */
}

/* ARCH-TRAMPO：veneer 展开槽固定 5（sym_emit 绝对地址最坏 4 槽 + JALR 1 槽）。
 * 编码轮遇 TRV_TRAMPO 标记行：sym_emit 装目标绝对地址到 t3（SYM 段登记，
 * write_trv2 既有循环随流重写），随后 JALR rd, 0(t3)。rd 沿用原 JAL rd：
 * JALR ra 链接=下一条，与原 JAL ra 返回地址逐位一致；JALR zero 纯跳。
 * t3(=28) 是 caller-clobbered 临时，调用点活跃临时在 JAL 前已压 CSAVE，
 * veneer 执行窗口内无人持有跨 JAL 存活的 t3 值。 */

/* DEF-RELAX-01：判距对象 = 条件分支 + JAL（其余指令的编码与标签无关）。 */
static int rec_is_jump(const InstDef*d){
    return !strcmp(d->n,"JAL")||(d->fmt==2&&d->op!=20&&!rec_is_store(d->n));
}
/* DEF-RELAX-01：判定轮。汇编的定点分两层——计数轮只数布局（标签位置、&符号 展开、已标记行的
 * 槽数），数到布局不再变（labels_settled）才走这一遍：只对跳转行判越窗、打标记，目标取本轮
 * LABS、位置取本轮计数，同一份坐标。有新标记 → 布局要变 → 外层回计数轮重新定点。
 *
 * 此前的做法是计数轮里边数边判，拿「上一轮标签坐标 − 本轮指令坐标」判距：前向 &符号 首轮
 * 按 7 槽预占、次轮展开回缩，跟在后面的前向分支被整批误标为越窗；而按当前标签表已解析的
 * 向后分支又不标。已标记的行还只在再次越窗时刷新目标槽——窗内的永不刷新，最终编码出
 * 「反条件短跳 + JAL 陈旧槽」：目标落在程序外是 TRV2: JAL 越界（错拒），落在程序内是
 * 静默错跳。
 * idx 的记法与计数轮逐行相同，坐标 = 进入本轮时定点的那份布局：本轮新打的标记不占槽（布局
 * 还没按它重数）。若让新标记当场占槽，遍历到后半程序时 idx 已比标签表多出几百槽——向后分支
 * 被判长、向前分支被判短（自编译实测：第 1 波 508 个标记里有 342 条向后分支属误标）。 */
static void rlx_decide_pass(void){
    int idx=0;
    for(int i=0;i<CG.NREC;i++){
        long long rec=rec_getv(i);
        int kd=rec_kind(rec);
        if(kd==REC_KIND_EMPTY) continue;
        if(kd==REC_KIND_LABEL) continue;
        if(kd>=REC_KIND_INS){
            int was=rlx_find(i);               /* 进入本轮前就有的标记 */
            if(rec_is_jump(&ITAB[kd-REC_KIND_INS])){
                ASM.RELAX_CUR=i; ASM.RELAX_MODE=1;
                rec_encode(rec,idx);
                ASM.RELAX_MODE=0;
            }
            idx += (was>=0&&ASM.RLX_TRAMPO[was]) ? TRV_TRAMPO_SLOTS : 1 + (was>=0);
            continue;
        }
        char line[512]; rec_text(rec,line,sizeof(line));
        char*s=line; while(*s==' '||*s=='\t')s++;
        int n=asm_txt_count(s,idx,0);
        if(n>=0){ idx+=n; continue; }      /* 带标签 / &符号 行：记法同计数轮 */
        int was=rlx_find(i);
        ASM.RELAX_CUR=i; ASM.RELAX_MODE=1;
        asm_line(s,idx);
        ASM.RELAX_MODE=0;
        idx += 1 + (was>=0);
    }
}
#pragma GCC diagnostic pop
// clang-format on
