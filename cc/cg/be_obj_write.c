// clang-format off
/* be_obj_write.c — SPLIT-CC SPLIT-2b：assemble_all/TRV2 writer 段（原 cc/cc.c:19774–20212 逐字迁出）。
 * 原位置单次 include；与 be_asm.c / be_obj.c 保持预处理顺序等价。 */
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
#define TRV_BE_VIEW_PROTOS_WRITE 1
#include "be_standalone.h"
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
static uint32_t* assemble_all(int*pn){
    /* 符号地址展开记录描述“本次汇编”的布局：跨调用累加会让 write_trv2 按
     * 旧布局的槽位回写（2026-12-04 实测：旧驱动 TRV2 路径汇编两次，长分支
     * 弛豫令两次布局错位，函数地址展开后静默错编——tests/cc_trv2_sym.py
     * 的 func/长函数×1、×2 两例在 HEAD 上 exit 20/154，期望 77）。
     * 注意：这是独立缺陷，不是自举 stage1 乱码的根因（那个是变参原型缺失，
     * 见 fn_is_variadic）。驱动现只汇编一次，此处复位是防御。 */
    LINK.NSYM=0;
    ASM.NUNDEF_LBLS=0;                  /* 每次汇编重新收集（见 ASM_FINAL） */
    /* 弛豫标记表（rlx_*）按需增长，汇编入口不再预分配 */
    /* 三阶段（2026-11-22 §5.7）：
     * 0) 定点迭代：标签收集 + &符号行展开计数。&引用可前向（如主程序引用
     *    导入单元的函数标签），首轮未命中按保守上界 7 条预占；LABS 每轮
     *    完整重建，前向引用次轮即可解析，迭代至标签位置不再变（实测 2~3 轮）。
     *    布局定点之后走判定轮给越窗的跳转打标记（DEF-RELAX-01，见 rlx_decide_pass），
     *    有新标记就回来重新数。
     * 1) 编码：LABS 已完整，&行精确展开（条数=计数轮的最终值）。
     * 外层（ADR-16，批次 3.4）：编码轮发现新的越窗 → RELAX_HIT 驱动
     * 再迭代（弛豫标记幂等，新增才算——实测 2 轮收敛）。 */
    int progcap_have=0;   /* prog 槽表现有容量（槽数）：外层再迭代时够用就复用，不重新分配 */
    /* TRV_MAP=1 keeps the legacy debug path; tests pass a per-run project-tmp filename. */
    const char*map_path=getenv("TRV_MAP");
    FILE *MAPF=map_path?fopen(!strcmp(map_path,"1")?"/tmp/map.dump":map_path,"w"):NULL;
    int encoded=0;                      /* DEF-RELAX-01：编码轮不再发现新标记才算编完 */
    for(int outer=0; outer<6; outer++){
    LINK.NSYMRAW=0;                  /* ARCH-TRAMPO：veneer 重写表每轮外层迭代重建（只有终轮 ASM_FINAL 登记） */
    int idx=0, rounds=0, settled=0;
    /* DEF-RELAX-01：两层定点。内层 = 计数轮，数到布局不再变（标签位置逐项等于上一轮——只比
     * 总槽数会漏掉总量相等的两套布局来回振荡，那种情况会拿着陈旧的标签表去编码）；布局定点
     * 之后走一遍判定轮（rlx_decide_pass），有新标记就回去重新数。到上限还没定点是硬错误：
     * 以前是带着没稳定的布局继续编码。 */
    while(!settled&&rounds<24){
        do{
        /* 上一轮标签名借用 atom 字符串（add_label 走 atom_intern），不得在此释放。 */
        /* 保存上一轮标签位置（前向引用计数用） */
        LINK.NPLAB=0;
        for(int q=0;q<LINK.NLAB;q++){
            lt_at(1,LINK.NPLAB)->name=lt_at(0,q)->name; lt_at(1,LINK.NPLAB)->idx=lt_at(0,q)->idx; LINK.NPLAB++;
        }
        lh_build(&LINK.PL_H,1,LINK.NPLAB);
        idx=0; LINK.NLAB=0; rounds++;
        lh_build(&LINK.LBL_H,0,0);
        for(int i=0;i<CG.NREC;i++){
            long long rec=rec_getv(i);
            int kd=rec_kind(rec);
            if(kd==REC_KIND_EMPTY) continue;
            if(kd==REC_KIND_LABEL){ add_label(atom_name(rec_a(rec)),idx); continue; }
            if(kd>=REC_KIND_INS){
                /* 计数轮只数槽数（DEF-RELAX-01：判越窗挪到布局定点之后的判定轮）：
                 * veneer 行占 TRV_TRAMPO_SLOTS 槽；分支弛豫行占 2 槽（ADR-16）。 */
                int rp=rlx_find(i);
                idx += (rp>=0&&ASM.RLX_TRAMPO[rp]) ? TRV_TRAMPO_SLOTS : 1 + (rp>=0);
                continue;
            }
            char line[512]; rec_text(rec,line,sizeof(line));
            char*s=line; while(*s==' '||*s=='\t')s++;
            int n=asm_txt_count(s,idx,1);
            if(n>=0) idx+=n;
            else idx += 1 + (rlx_find(i)>=0);
        }
        }while(!labels_settled()&&rounds<24);
        if(!labels_settled()) break;
        ASM.RELAX_HIT=0;
        rlx_decide_pass();                     /* 布局定点后判越窗；有新标记 → 布局要变 → 回去重数 */
        if(!ASM.RELAX_HIT) settled=1;
    }
    if(!settled){
        fprintf(stderr,"[asm] internal: 汇编定点不收敛——%d 轮计数后布局仍在变化（标签 / &符号 展开 / 弛豫标记）\n",rounds);
        exit(3);
    }
    /* 布局已定点：上一轮标签快照不再被编码轮读取（当前 LABS 与快照位置逐项相等）；
     * 归还 PL_H 分块，给 prog 细块腾出连续空洞。 */
    for(int c=0;c<LINK.PL_H.nblk;c++) free(LINK.PL_H.blk[c]);
    free(LINK.PL_H.blk);
    LINK.PL_H.blk=NULL; LINK.PL_H.nblk=0; LINK.PL_H.cap=0; LINK.NPLAB=0;
    /* 编码轮不再 atom_intern（标签名已建表、文本行只读 atom_name）；归还 atom 哈希槽表。 */
    atom_hash_clear();
    *pn=idx;
    if(getenv("TRV_LABEL_DEBUG")){
        FILE*lf=fopen("/tmp/labs.dump","w");
        for(int i=0;i<LINK.NLAB;i++) fprintf(lf,"%s %d\n",lt_at(0,i)->name,lt_at(0,i)->idx);
        fclose(lf);
    }
    /* 按实际所需分配（此前按行数满量 +64，自编译 2.04 倍超额）：计数轮已定点，
     * 编码轮恰好写 idx 槽；&符号行逐条最多十几个槽，写前有越界检查兜底。
     * W5.1b-3 T3：prog 块按需增量分配；编码逐片消费记录后归还同尺寸记录 slab，
     * 让后续 PG 块直接复用（不再在 RECF 459 块 + prog 437 块同时驻留时顶高 brk）。 */
    int progcap=idx+64;
    if(progcap_have>0) pg_zero();       /* 外层重跑复用旧块：与全新 calloc 等价 */
    idx=0;
    ASM.ASM_FINAL=1;                     /* 最终编码轮：未定义标签从这里起是硬错误 */
    ASM.NBADREG=0;                       /* 最终轮重算（弛豫可能重入多轮，防同一行记两次） */
    ASM.NBADCSR=0;                       /* ADR-64：最终轮重算非法 CSR 地址计数 */
    ASM.RELAX_HIT=0;                     /* DEF-RELAX-01：外层是否再迭代只看编码轮有没有新增标记
                                            （内层定点轮打过的标记已经算进这份布局，不必因此再编一遍） */
    { int drop_s=0, drop_n=0;
    for(int i=0;i<CG.NREC;i++, rec_view_drop_step(&drop_s,&drop_n)){
        if(idx+64>progcap_have){
            int got=pg_alloc(idx+64);
            if(got<idx+64){ fprintf(stderr,"[asm] prog alloc failed idx=%d cap=%d\n",idx,progcap); exit(3); }
            progcap_have=got;
        }
        ASM.RELAX_CUR=i;
        long long rec=rec_getv(i);
        int kd=rec_kind(rec);
        if(kd==REC_KIND_EMPTY) continue;
        if(kd==REC_KIND_LABEL){
            if(MAPF) fprintf(MAPF,"%s %d\n",atom_name(rec_a(rec)),idx);
            continue;
        }
        if(kd>=REC_KIND_INS){
            int rlx=rlx_find(i);
            if(rlx>=0&&ASM.RLX_TRAMPO[rlx]){
                /* ARCH-TRAMPO：JAL veneer——
                 * 1) sym_emit 装目标绝对地址（RAW_SYM 登记 → write_trv2 随流重写）；
                 * 2) JALR rd, 0(t3) 直接编码。
                 * rec_text(JAL 行) 会在诊断里出现一次，无碍。 */
                if(idx+TRV_TRAMPO_SLOTS>progcap){ fprintf(stderr,"[asm] prog overflow veneer idx=%d cap=%d\n",idx,progcap); exit(3); }
                int e0=idx;
                {   /* DEF-RELAX-01：veneer 的目标槽与分支同样每次取当前标签表 */
                    int lt=rec_label_slot(rec_a(rec),0);
                    if(lt>=0) ASM.RLX_LV[rlx]=lt;
                }
                long long taddr=(long long)ASM.RLX_LV[rlx]*4;
                long long h=taddr/2187, lo=taddr%2187; const long long HALF7=(2187-1)/2;
                if(lo>HALF7){ lo-=2187; h++; }
                PGW(idx)=encU(O_LUI,(int)h,28); idx++;               /* LUI t3, hi */
                /* 压缩 TRV2 的实际 tryte 偏移可能改变 lo；即使 slot*4 的 lo=0，也要预留可重写槽。 */
                if(lo || (ASM.OUT_FMT_TRV2&&tc_compact())){
                    PGW(idx)=encI(O_OPIMM,(int)lo,28,0,28); idx++;  /* ADDI t3,t3,lo */
                }
                /* RAW_SYM 登记 hi 槽：write_trv2 既有循环按流偏移重编（v=off[] 新值） */
                if(LINK.NSYMRAW>=LINK.CAPSYMRAW){
                    LINK.CAPSYMRAW=LINK.CAPSYMRAW?LINK.CAPSYMRAW*2:16;
                    LINK.SYMRAW_S=realloc(LINK.SYMRAW_S,(size_t)LINK.CAPSYMRAW*sizeof(int));
                    LINK.SYMRAW_L=realloc(LINK.SYMRAW_L,(size_t)LINK.CAPSYMRAW*sizeof(int));
                    if(!LINK.SYMRAW_S||!LINK.SYMRAW_L){ fprintf(stderr,"trirv_cc: out of memory（veneer sym）\n"); exit(125); }
                }
                if(ASM.ASM_FINAL){                    /* 仅最终编码轮登记重写表（计数轮 prog=NULL 时不登记） */
                    LINK.SYMRAW_S[LINK.NSYMRAW]=e0; LINK.SYMRAW_L[LINK.NSYMRAW]=ASM.RLX_LV[rlx]; LINK.NSYMRAW++;
                }
                PGW(idx)=encI(O_JALR,0,28,0,rec_b0(rec)); idx++;     /* JALR rd, 0(t3) */
                idx=e0+TRV_TRAMPO_SLOTS;                              /* 占满 5 槽（与计数轮一致） */
            } else if(rlx>=0){
                if(idx+2>progcap){ fprintf(stderr,"[asm] prog overflow relax idx=%d cap=%d\n",idx,progcap); exit(3); }
                ASM.RELAX_MODE=1;
                PGW(idx)=rec_encode(rec,idx); ASM.RELAX_MODE=0; idx++;
                PGW(idx)=encU(O_JAL,ASM.RLX_LV[rlx]-idx,ZERO); idx++;
            } else {
                if(idx+1>progcap){ fprintf(stderr,"[asm] prog overflow idx=%d cap=%d\n",idx,progcap); exit(3); }
                PGW(idx)=rec_encode(rec,idx); idx++;
            }
            continue;
        }
        char line[512]; rec_text(rec,line,sizeof(line));
        char*s=line; while(*s==' '||*s=='\t')s++;
        if(*s&&strchr(s,':')){ char*colon=strchr(s,':'); *colon=':';
            if(MAPF){ char nm[128]; snprintf(nm,sizeof(nm),"%.*s",(int)(colon-s),s); fprintf(MAPF,"%s %d\n",nm,idx); }
            char*t=colon+1; while(*t==' ')t++; if(!*t) continue; s=t;
        }
        if(*s&&strchr(s,'&')){
            char sym[128]; long long v; int rd; int is_lbl;
            if(sym_parse_lbl(s,sym,sizeof(sym),&v,&rd,&is_lbl)){
                fprintf(stderr,"[asm] unknown symbol &%s\n",sym);
                return NULL;
            }
            /* 容量按计数轮精确分配，一行 &sym 最多展开十几个槽：写前先验，越界诚实停机 */
            if(idx+32>progcap){ fprintf(stderr,"[asm] prog overflow sym idx=%d cap=%d\n",idx,progcap); exit(3); }
            if(is_lbl){
                int e0=idx; uint32_t sb[40]; int su=sym_emit(sb,0,rd,v);     /* sym_emit 最坏 16 槽（long long 40 trit → ≤3 段） */
                if(idx+su>progcap){ fprintf(stderr,"[asm] prog overflow sym idx=%d cap=%d\n",idx+su,progcap); exit(3); }
                pg_putn(idx,sb,su); idx+=su;
                if(LINK.NSYM>=LINK.CAPSYM){LINK.CAPSYM=LINK.CAPSYM?LINK.CAPSYM*2:16;LINK.SYM_S=realloc(LINK.SYM_S,sizeof(int)*LINK.CAPSYM);LINK.SYM_E=realloc(LINK.SYM_E,sizeof(int)*LINK.CAPSYM);LINK.SYM_LBL=realloc(LINK.SYM_LBL,sizeof(int)*LINK.CAPSYM);}
                LINK.SYM_S[LINK.NSYM]=e0; LINK.SYM_E[LINK.NSYM]=idx; LINK.SYM_LBL[LINK.NSYM]=v/4; LINK.NSYM++;
            } else {
                uint32_t sb[40]; int su=sym_emit(sb,0,rd,v);
                if(idx+su>progcap){ fprintf(stderr,"[asm] prog overflow sym idx=%d cap=%d\n",idx+su,progcap); exit(3); }
                pg_putn(idx,sb,su); idx+=su;
            }
            continue;
        }
        if(*s){
            uint32_t llo=0,lhi=0;
            int ln=asm_long_parse(s,&llo,&lhi);
            if(ln<0){ fprintf(stderr,"[asm] 长指令行非法（line: %s）\n",s); exit(3); }
            if(ln==1){
                if(idx+2>progcap){ fprintf(stderr,"[asm] prog overflow long idx=%d cap=%d\n",idx,progcap); exit(3); }
                PGW(idx)=llo; PGW(idx+1)=lhi; idx+=2;
            } else {
                if(idx+1>progcap){ fprintf(stderr,"[asm] prog overflow idx=%d cap=%d\n",idx,progcap); exit(3); }
                PGW(idx)=asm_line(s,idx); idx++;
            }
        }
    }
    }
    ASM.ASM_FINAL=0;
    if(ASM.RELAX_HIT){
        fprintf(stderr,"[asm] internal: 编码轮新增弛豫标记（记录 slab 已按 T3 回收，不能重读）\n");
        exit(3);
    }
    if(idx!=*pn){                        /* DEF-RELAX-01：编码布局必须与计数布局逐槽一致，否则标签表全是陈旧坐标 */
        fprintf(stderr,"[asm] internal: 编码布局与计数布局不一致（编码 %d 槽，计数 %d 槽）\n",idx,*pn);
        exit(3);
    }
    if(ASM.NBADOP){
        const char*ig=getenv("TRV_ASM_UNKNOWN");
        for(int k=0;k<ASM.NBADOP&&k<4;k++)
            fprintf(stderr,"[asm] 无法识别的助记符: %s\n",ASM.BADOP[k]);
        if(ig&&!strcmp(ig,"ignore")){
            fprintf(stderr,"[asm] 警告：%d 行未知助记符已按 NOP 放过（TRV_ASM_UNKNOWN=ignore）\n",ASM.NBADOP);
        } else {
            fprintf(stderr,"[asm] %d 行助记符无法识别（不再静默生成 NOP；"
                           "确认无害可设 TRV_ASM_UNKNOWN=ignore）\n",ASM.NBADOP);
            exit(3);
        }
    }
    if(ASM.NBADREG){
        for(int k=0;k<ASM.NBADREG&&k<4;k++)
            fprintf(stderr,"[asm] 非法寄存器名: %s\n",ASM.BADREG[k]);
        fprintf(stderr,"[asm] %d 处寄存器名无法识别（不再由 putf 越界兜底；"
                       "合法名见 REGTAB：zero/x0..x31 与 ABI 别名 ra/sp/gp/tp/s0..s11/t0..t6/a0..a7；"
                       "本项无 ignore 开关——放行只会产出脏字）\n",ASM.NBADREG);
        exit(3);
    }
    if(ASM.NBADCSR){
        fprintf(stderr,"[asm] %d 处 CSR 地址非法（ADR-64：原始域 0–4373 内每轴偏移 0–719 有效，"
                       "轴内偏移 720–728 为 ECC 拓扑冗余；不放行）\n",ASM.NBADCSR);
        exit(3);
    }
    if(ASM.NUNDEF_LBLS){
        const char *un=getenv("TRV_UNRESOLVED");
        int ignore = un&&!strcmp(un,"ignore-all");
        for(int k=0;k<ASM.NUNDEF_LBLS;k++)
            fprintf(stderr,"[asm] undefined label '%s'\n",ASM.UNDEF_LBLS[k]);
        if(!ignore){
            fprintf(stderr,"link error: %d 个未定义引用（目标文件允许，最终可执行链接不允许；"
                            "部分链接可显式设 TRV_UNRESOLVED=ignore-all）\n",ASM.NUNDEF_LBLS);
            exit(3);
        }
        fprintf(stderr,"[asm] 警告：%d 个未定义引用按 TRV_UNRESOLVED=ignore-all 放行，"
                        "对应调用点被编成跳转到自身\n",ASM.NUNDEF_LBLS);
    }
    if(!ASM.RELAX_HIT){ encoded=1; break; }
    ASM.RELAX_HIT=0;                /* 外层重迭代：prog 缓冲留给下一轮按需复用，不再释放 */
    } /* outer：弛豫布局再迭代 */
    if(!encoded){                   /* DEF-RELAX-01：编码轮到上限仍在发现越窗 = 定点没收敛，不得带着半成品返回 */
        fprintf(stderr,"[asm] internal: 弛豫布局外层迭代到上限（6 轮）编码轮仍有新标记\n");
        exit(3);
    }
    if(MAPF) fclose(MAPF);
    return (uint32_t*)PG_BLK;    /* 块表地址恒非空：旧 prog 判据沿用 */
}

/* ---- TRV2 发射（B1① 正式化）：槽制 prog → tryte delta 重写 → 流写出 ----
 * 1) 宽度表（首 tryte %27>=23 → TC 3 / 否则 4）
 * 2) 分支/跳转 imm：slot delta → tryte delta（BR 六向 + JAL + TC sf3/4）
 * 3) 函数地址常量段：sym_emit 展开值 slot*4 → 新流偏移（值变小 → 序列
 *    缩短时以 NOP(ADDI zero,zero,0) 填充原跨度，槽位稳定）
 * 4) pack_stream + 写 TRV2 容器（段表与 TRV1 同构——数据地址不受流打包影响） */
#ifdef TRV_BE_ASM_OBJ_UNITY
static void put_u32(FILE*f,uint32_t v);
#else
extern void put_u32(FILE*f,uint32_t v);
#endif
static int tc_getf(uint32_t v,int lo,int hi){
    uint32_t p=1,m=1;
    for(int i=0;i<lo;i++) p*=3;
    for(int i=0;i<hi-lo+1;i++) m*=3;
    return (int)((v/p)%m);
}
/* ---- TRV2 发射（B1① 正式化）：槽制 prog → tryte delta 重写 → 流写出 ----
 * 1) 宽度表（首 tryte %27>=23 → TC 3 / 否则 4）
 * 2) 跳转 imm：slot delta → tryte delta（BR 六向 + JAL + TC sf3/4）
 * 3) 函数地址常量段：sym_emit 展开值 slot*4 → 新流偏移（值变小 → 序列
 *    缩短以 NOP=ADDI zero,zero,0 填充，槽位稳定——词 0 非法不可用作填充）
 * 4) pack 流 + 写 TRV2 容器（段表与 TRV1 同构——数据地址不受流打包影响） */
/* W4.1d B-4 Phase Arena · P_WRITE_TEMP（2026-12-24）：write_trv2 的检查点表 chk 与流缓冲 stream 从池里取
 * （固定大小、无 realloc；stream 原先「流写完即 free」的提前释放取消——整池在 write_trv2 返回后 reset）。
 * 最后读者是 write_trv2 自身；main 在调用之后内联 arena_reset（同样不新增函数符号）。 */
static Arena PA_WRITE;
static int write_trv2(const char*path,uint32_t*prog,int n){
    (void)prog;                         /* W4.1 起槽数据在块表（PGW）：形参保留，调用点与锚不变 */
    /* M3-02 B1-0（allocator 前置）：w 宽度表退役——它只用于累计 off（此后从未再读），
     * 循环内局部 ww 即可，省 1.44M。
     * 2026-12-15 DEF-OFF-CLIFF-01：off[] 原是 n+1 个 long long（每槽 8 tryte），
     * 自举时一次请求 2,069,271；cg_out_release 之后最大空闲块只剩约 913k 余量，
     * 源码再涨几十行就会首次适配失败 → brk 一次性 +2.07M（穿 50% 红线）。
     * 改成**检查点表**：每 OFF_CHK 槽存一个累计偏移，槽内偏移按当前槽宽就地重算。
     * 槽宽在指令重写前后稳定（实测 n=229,918 变化 0 次），故就地重算与原表逐槽等价，
     * 输出字节不变；单次请求降到 n/OFF_CHK 项（自举 129k tryte，余量近乎无穷）。
     * W4.1c-1（2026-12-24）：OFF_CHK 16→32——自举 chk 请求 166,815→~83.4k，落进 postasm
     * maxhole 118,422，消掉 write_trv2 末尾 brk +166,833（2×OFF_SCAN 扫描量可接受）。
     * 用宏而不是新函数：自举堆对「新增函数符号」敏感（RFC-M4-01 §七-1 实测 840k 台阶）。 */
#define OFF_CHK 32
/* ADR-63 长指令：低半字（opcode 26）槽宽 8；紧随的高半字宽 0（不单独写出）。 */
#define SLOTW(i) ( ((i)+1<n && (((PGW(i)%243)%27)==26)) ? 8 : \
                   ( (i)>0 && (((PGW((i)-1)%243)%27)==26) ) ? 0 : \
                   ( (((PGW(i)%243)%27)==23) ? 3 : 4 ) )
#define OFF_SCAN(chk,prog,idx,acc) do{ int _c=(idx)/OFF_CHK,_b=_c*OFF_CHK; \
        (acc)=(chk)[_c]; \
        for(int _k=_b;_k<(idx);_k++) (acc)+=SLOTW(_k); }while(0)
    int nchk=n/OFF_CHK+2;
    long long *chk=arena_alloc(&PA_WRITE,sizeof(long long)*(size_t)nchk);
    if(!chk){                        /* 未检查时 NULL 写会砸穿零页/全局/栈底（实测） */
        fprintf(stderr,"trirv_cc: out of memory（write_trv2: n=%d）\n",n);
        return 1;
    }
    /* D-03/G-06：TRV_PACK12=1 要求流由 12-tryte 包组成。
     * - 仅 PACK12：tc_compact() 已关闭 TC，流为纯 TI 包（3 槽/包）；
     * - PACK12+TRV_COMPACT：TC 与 TI 可共存，但每个包必须纯：4 个 TC 槽
     *   （12 tryte）或 3 个 TI 槽（12 tryte）。这里按槽位做 3/4 步长 DP，
     *   选出可保留的 4 连 TC 组；其余原 TC 槽展开成等义全宽 TI 指令。
     * 不插入中段填充槽，槽号/标签/分支目标不变；尾部仍只补 NOP 到整包。
     * 槽宽选择在分支重写与 chk 表构建之前完成，后续 tryte 距离按最终宽度算。 */
    int pack12=getenv("TRV_PACK12")!=NULL;
    int pack12_pad=0;
    if(pack12){
        for(int i=0;i<n;i++)
            if(SLOTW(i)==8){
                fprintf(stderr,"TRV2: TRV_PACK12 不支持 ADR-63 长指令（slot%d）\n",i);
                return 1;
            }
        int has_tc=0;
        for(int i=0;i<n;i++)
            if(SLOTW(i)==3){ has_tc=1; break; }
        int allow_tc=getenv("TRV_COMPACT")!=NULL;
        if(has_tc && !allow_tc){
            fprintf(stderr,"TRV2: TRV_PACK12 要求纯 TI 流（发现 TC；启用 TRV_COMPACT 才允许纯 TC 包）\n");
            return 1;
        }
        if(has_tc){
            static const int tc_rg[8]={5,6,7,8,9,10,11,12}; /* tc_reg 的逆映射 */
            unsigned char *reach=(unsigned char*)malloc((size_t)n+1);
            if(!reach){
                fprintf(stderr,"trirv_cc: out of memory（TRV_PACK12 reach n=%d）\n",n);
                return 1;
            }
            reach[0]=1;
            for(int i=1;i<=n;i++){
                int r=0;
                if(i>=3 && reach[i-3]) r=1;             /* 3 TI 包 */
                if(i>=4 && reach[i-4]){                  /* 4 TC 包（当前仍是 TC） */
                    int alltc=1;
                    for(int k=i-4;k<i;k++)
                        if(SLOTW(k)!=3){ alltc=0; break; }
                    if(alltc) r=1;
                }
                reach[i]=(unsigned char)r;
            }
            int end=n;
            while(end>0 && !reach[end]) end--;
            int pos=end;
            while(pos>0){
                int took=0;
                if(pos>=4 && reach[pos-4]){
                    int alltc=1;
                    for(int k=pos-4;k<pos;k++)
                        if(SLOTW(k)!=3){ alltc=0; break; }
                    if(alltc){
                        for(int k=pos-4;k<pos;k++) reach[k]=2; /* 2=保留为 TC */
                        pos-=4; took=1;
                    }
                }
                if(!took) pos-=3;
            }
            pack12_pad=(3-(n-end))%3;
            for(int i=0;i<n;i++){
                if(SLOTW(i)==3 && reach[i]!=2){
                    uint32_t v=PGW(i);
                    int sf=tc_getf(v,3,4);
                    uint32_t nw=0;
                    if(sf==0){                            /* C-ADDI → ADDI */
                        int rd_s=tc_getf(v,5,7), rs1_s=tc_getf(v,8,10), im=tc_getf(v,11,14);
                        if(im>40) im-=81;
                        nw=encI(O_OPIMM, im, tc_rg[rs1_s], 0, tc_rg[rd_s]);
                    } else if(sf==1 || sf==2){            /* C-LW/SW → LW/SW (s0) */
                        int r_s=tc_getf(v,5,7), im=tc_getf(v,8,14);
                        if(im>1093) im-=2187;
                        nw=(sf==1) ? encI(O_LOAD, im, TC_FP, 2, tc_rg[r_s])
                                   : encS(O_STORE, im, tc_rg[r_s], TC_FP, 2);
                    } else if(sf==3 || sf==4){            /* C-BEQ/BNE → BEQ/BNE rs,0 */
                        int r_s=tc_getf(v,5,7), im=tc_getf(v,8,14);
                        if(im>1093) im-=2187;
                        nw=encS(O_BRANCH, im, 0, tc_rg[r_s], sf==3?0:1);
                    } else if(sf==5){                     /* C-J/C-JAL → JAL */
                        int link=tc_getf(v,5,5), im=tc_getf(v,6,14);
                        if(im>9841) im-=19683;
                        nw=encU(O_JAL, im, link?1:0);
                    } else {
                        fprintf(stderr,"TRV2: TRV_PACK12 无法展开 TC sf%d slot%d\n",sf,i);
                        free(reach);
                        return 1;
                    }
                    PGW(i)=nw;
                }
            }
            free(reach);
        } else {
            pack12_pad=(3-(n%3))%3;
        }
    }
    int pad_slots=pack12_pad;
    long long off_total0=0;       /* 重写前的总长（写检查点表时顺带算） */
    {   /* 检查点表：chk[c] = 槽 c*OFF_CHK 的累计 tryte 偏移 */
        long long acc=0;
        chk[0]=0;
        for(int i=0;i<n;i++){
            acc+=SLOTW(i);
            if((i+1)%OFF_CHK==0) chk[(i+1)/OFF_CHK]=acc;
        }
        off_total0=acc;
    }
    const uint32_t P8=6561u,P17=129140163u,P7=2187u,P3=27u;   /* 3^8 3^17 3^7 3^3 */
    long long offi=0, offprev=0;     /* 槽 i 的累计偏移（宽度重写前后稳定，按槽累加） */
    for(int i=0;i<n;i++){
        int wwi=SLOTW(i);
        if(wwi==0) continue;                             /* 长指令高半字：低半字一次写 8 tryte */
        uint32_t v=PGW(i);
        offi=offprev; offprev+=wwi;
        if(wwi==8) continue;                             /* 长指令：无 TC/分支重写 */
        if(wwi==3){                                      /* TC：sf3/4 分支重编 */
            int sf=tc_getf(v,3,4);
            if(sf==5){                                   /* C-J/C-JAL：imm9 槽距→tryte 距 */
                int t6=tc_getf(v,6,6),t7=tc_getf(v,7,7),hi=tc_getf(v,8,14);
                int imm9=t6+3*t7+hi*9;
                int delta=imm9<=9841?imm9:imm9-19683;
                int tgt=i+delta;
                if(tgt<0||tgt>n){fprintf(stderr,"TRV2: C-J 越界 slot%d\n",i);return 1;}
                long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
                if(nd<-9841||nd>9841){fprintf(stderr,"TRV2: C-J 超 imm9 slot%d %lld\n",i,nd);return 1;}
                int nim=(int)((nd%19683+19683)%19683);
                PGW(i)=v+(uint32_t)(nim%9-t6-3*t7)*(uint32_t)729u
                          +(uint32_t)(nim/9-hi)*(uint32_t)6561u;
            } else if(sf==3||sf==4){
                int imm=tc_getf(v,8,14);
                int delta=imm<=1093?imm:imm-2187;
                int tgt=i+delta;
                if(tgt<0||tgt>n){fprintf(stderr,"TRV2: TC 分支越界 slot%d\n",i);return 1;}
                long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
                if(nd<-1093||nd>1093){fprintf(stderr,"TRV2: TC 分支超窗 slot%d %lld\n",i,nd);return 1;}
                int nim=(int)((nd%2187+2187)%2187);
                PGW(i)=v+(uint32_t)(nim-imm)*P8;
            }
            continue;
        }
        int op=(int)(v%27);
        if(op==4){                                       /* BR：imm7=t17..19*81+t3..6 */
            int lo=tc_getf(v,3,6),hi=tc_getf(v,17,19);
            int imm=hi*81+lo;
            int delta=imm<=1093?imm:imm-2187;
            int tgt=i+delta;
            if(tgt<0||tgt>n){fprintf(stderr,"TRV2: 分支越界 slot%d\n",i);return 1;}
            long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
            if(nd<-1093||nd>1093){fprintf(stderr,"TRV2: 分支超 delta7 slot%d %lld\n",i,nd);return 1;}
            int nim=(int)((nd%2187+2187)%2187);
            PGW(i)=v+(uint32_t)(nim/81-hi)*P17+(uint32_t)(nim%81-lo)*P3;
        } else if(op==5){                                /* JAL：imm13=t7..19 */
            int imm=tc_getf(v,7,19);
            int delta=imm<=797161?imm:imm-1594323;
            int tgt=i+delta;
            if(tgt<0||tgt>n){fprintf(stderr,"TRV2: JAL 越界 slot%d\n",i);return 1;}
            long long nd,oftgt; OFF_SCAN(chk,prog,tgt,oftgt); nd=oftgt-offi;
            if(nd<-797161||nd>797161){fprintf(stderr,"TRV2: JAL 超 imm13 slot%d (%lld)\n",i,nd);return 1;}
            int nim=(int)((nd%1594323+1594323)%1594323);
            PGW(i)=v+(uint32_t)(nim-imm)*P7;
        }
    }
    /* 函数地址常量段重编：rd 取自段首词 t3..6；缩短部分填 NOP（词值 1=ADDI zero,zero,0） */
    uint32_t NOP=0; NOP=putf(NOP,0,2,1);
    for(int s=0;s<LINK.NSYM;s++){
        long long nv; OFF_SCAN(chk,prog,LINK.SYM_LBL[s],nv);
        int e0=LINK.SYM_S[s],e1=LINK.SYM_E[s];
        int rd=tc_getf(PGW(e0),3,6);
        uint32_t buf[8];
        int used=sym_emit(buf,0,rd,nv);
        if(used>e1-e0){fprintf(stderr,"TRV2: sym 段溢出 slot%d\n",e0);return 1;}
        for(int i=e0;i<e1;i++)
            PGW(i)=(i-e0<used)?buf[i-e0]:NOP;
    }
    /* ARCH-TRAMPO：veneer LUI 槽随流重编。SYMRAW 记录为（槽号, 标签槽）：
     * 新地址 = off[标签槽]（write_trv2 的 off[] 已是 tryte 偏移，勿再 ×4——
     * 与上方 LINK.SYM 段重编 nv=off[SYM_LBL[s]] 同口径）。
     * veneer 前缀语义与 sym_emit_seg 一致：lo=%2187 越半则进位。
     * LUI 恒 4 tryte，槽宽不变；JALR 词不动。 */
    for(int s=0;s<LINK.NSYMRAW;s++){
        int e0=LINK.SYMRAW_S[s];
        long long taddr; OFF_SCAN(chk,prog,LINK.SYMRAW_L[s],taddr);
        long long h=taddr/2187, lo=taddr%2187; const long long HALF7=(2187-1)/2;
        if(lo>HALF7){ lo-=2187; h++; }
        PGW(e0)=encU(O_LUI,(int)h,28);
        /* lo 槽（e0+1，若 lo!=0）：与编码轮同判据刷新 */
        if(PGW(e0+1)%27==O_OPIMM && tc_getf(PGW(e0+1),9,12)==28 && tc_getf(PGW(e0+1),3,6)==28)
            PGW(e0+1)=encI(O_OPIMM,(int)lo,28,0,28);
    }
    FILE*f=fopen(path,"wb"); if(!f){perror("trv2");return 1;}
    fwrite("TRV2",1,4,f);
    { long long offtot; OFF_SCAN(chk,prog,n,offtot);
      offtot += (long long)pad_slots*4;
      put_u32(f,1); put_u32(f,(uint32_t)offtot); }
    {   /* 段数 = 字符串段 + 非零初始化全局段（与 TRV1 同构） */
        int nseg=CG.NSTR;
        for(int i=0;i<SYM.NGLOB;i++){ Global*g=&SYM.GLOBS[i];
            int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
            if(nz) nseg++; }
        put_u32(f,nseg);
    }
    /* 0.1.20：指令流先缓冲再一次 fwrite——guest stdio 无缓冲，逐 tryte fputc 会
     * 退化成每字节一次 write 系统调用（318KB → 318k 次）。
     * 2026-12-15：整条流缓冲 malloc(off[n]) 改成 64KB 分块——整块请求在自举时
     * 恰好顶过释放空洞（switch/for 后 n=229,262 时 off[n]=917,048），首次适配
     * 失败会把 brk 再抬 917k（49.9% 台阶的根因）；分块后输出字节不变。 */
    {
        unsigned char *stream=arena_alloc(&PA_WRITE,32768);
        long long sp=0;
        if(!stream){ fprintf(stderr,"trirv_cc: out of memory（write_trv2: stream）\n"); return 1; }
        for(int i=0;i<n;i++){
            int ww=SLOTW(i);                               /* 长指令低半字 8、高半字 0 */
            if(ww==0) continue;
            if(ww==8 && sp>32768-8){ fwrite(stream,1,(size_t)sp,f); sp=0; }
            uint32_t p=1;
            if(ww==8){                                     /* 低 4 tryte + 高 4 tryte */
                for(int j=0;j<4;j++){
                    stream[sp++]=(unsigned char)(((uint32_t)PGW(i)/p)%243u);
                    p*=243u;
                }
                p=1;
                for(int j=0;j<4;j++){
                    stream[sp++]=(unsigned char)(((uint32_t)PGW(i+1)/p)%243u);
                    p*=243u;
                }
            } else {
                for(int j=0;j<ww;j++){
                    uint32_t t=((uint32_t)PGW(i)/p)%243u;   /* 每 tryte 5 trit */
                    stream[sp++]=(unsigned char)t;
                    p*=243u;
                }
            }
            if(sp>32768-4){ fwrite(stream,1,(size_t)sp,f); sp=0; }
        }
        for(int i=0;i<pad_slots;i++){
            stream[sp++]=1; stream[sp++]=0; stream[sp++]=0; stream[sp++]=0; /* ADDI x0,x0,0 */
            if(sp>32768-4){ fwrite(stream,1,(size_t)sp,f); sp=0; }
        }
        if(sp) fwrite(stream,1,(size_t)sp,f);
    }
    /* 段表（与 TRV1 同构）：字符串段 + 非零初始化全局段 */
    {
        int addr=CG.STRSEG_START;
        for(int i=0;i<CG.NSTR;i++){
            put_u32(f,(uint32_t)addr); put_u32(f,(uint32_t)CG.STRLEN[i]);
            fwrite(CG.STRSEG[i],1,(size_t)CG.STRLEN[i],f);
            addr+=CG.STRLEN[i];
        }
    }
    for(int i=0;i<SYM.NGLOB;i++){
        Global*g=&SYM.GLOBS[i];
        int nz=0; for(int b=0;b<g->size;b++) if(g->data[b]) nz++;
        if(!nz) continue;
        put_u32(f,(uint32_t)g->addr); put_u32(f,(uint32_t)g->size);
        fwrite(g->data,1,(size_t)g->size,f);
    }
    fclose(f);
    long long offtot_dbg=0; OFF_SCAN(chk,prog,n,offtot_dbg);
    {   /* 槽宽不变量自校验：重写只动 trit≥3，宽度（低 3 trit）不该变。
         * 一旦变了，写出的字节数与头部声明的长度就对不上（产物损坏）——当场报错，不写坏文件。 */
        long long tot1=0;
        for(int i=0;i<n;i++) tot1+=SLOTW(i);
        if(tot1!=off_total0){
            fprintf(stderr,"trirv_cc: internal: TRV2 槽宽在重写中变化（%lld → %lld）\n",off_total0,tot1);
            return 1;
        }
    }
    if(getenv("TRV_TRV2_DEBUG"))
        fprintf(stderr,"[trv2] slots=%d stream=%lld bytes（槽制 %d 字节）\n",
                n,offtot_dbg,4*n);
    return 0;
}
#pragma GCC diagnostic pop
// clang-format on
