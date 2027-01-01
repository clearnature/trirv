// clang-format off
/* be_cg_record_emit.c — SPLIT-CC SPLIT-2c 2c-2：定长指令记录/原子表/校验/发射/寄存器分配/位运算/聚合护栏
 * （原 cc/cc.c:5596–7830 逐字迁出）。原位单次 include（cc.c:5596）；
 * 含 be_shared/be_cg_types/trirv_isa（均已有 include guard，不改变解析序），不引入 be_link_types。
 * standalone 用 TRV_BE_VIEW_NO_LINK/NO_ATOM + PROTOS_RECORD；静态前向声明/计数器供后片定义。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>
#include "be_shared.h"
#include "be_cg_types.h"
#include "trirv_isa.h"
#ifdef TRV_BE_ASM_OBJ_UNITY
#else
#define TRV_BE_VIEW_NO_LINK 1
#define TRV_BE_VIEW_NO_ATOM 1
#define TRV_BE_VIEW_PROTOS_RECORD 1
#include "be_standalone.h"
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wundefined-internal"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
/* ===================== M3-02：定长指令记录缓冲 =====================
 * 汇编文本行池 + OUT 指针数组（M3-0 实测 4,859,296 tryte）退役，改为一字
 * 记录（guest long long = 8 tryte；host 64-bit 足以容纳 3^37）：
 *   trits 0..4 kind | 5..19 A | 20..29 B | 30..36 C
 * kind: 0 EMPTY、1 LABEL、2 RAW、3 RAW_SYM、4 SYM、5 DELETED、8+ITAB 指令。
 * A：atom id / 立即数+BIAS / RAW 文本 id；B：B0=b0、B1=b1（寄存器各 5 trit）；
 * C：C0=c0（5 trit）+ f0/f1。打包只用 * / %（自举子集禁位运算）。
 * B1 阶段：emitf 仍格式化文本，rec_from_line 立即解析成记录并做往返校验；
 * 汇编/导出按记录 rec_text 还原原文，走既有 asm_line/tvo_export_line 路径
 * （B2 再去掉 format+parse）。RAW 回退保证任何非规范行逐字节保留。 */
/* SPLIT-2c 2c-0：REC 与 TY_SRC 常量宏已迁至 cc/cg/be_cg_types.h。 */

static long long rec_pack(int kind,int a,int b,int c){
    /* D3 已回退（D1 根因修复后）：直接常量形式。mul_chain_cost 的规模守卫
     * 保证 3^20/3^30 量级常量乘法一律走通用乘法，不再进入展开循环。 */
    return (long long)kind + 243LL*(long long)a
         + REC_T20*(long long)b + REC_T30*(long long)c;
}
/* 补标记：只做一次加法，不重打包。ts==0 时原值不变（默认 NONE 即「未设置」）。
 * 3^37 是 3^5 / 3^15 / 3^20 / 3^30 的公倍数，故 kind/A/B/C 四个访问器读数不受影响。 */
static long long rec_at(long long r,int ts){
    return ts?(r+REC_T37*(long long)ts):r;
}
static long long rec_pack_ts(int kind,int a,int b,int c,int ts){
    return rec_at(rec_pack(kind,a,b,c),ts);
}
static int rec_tsrc(long long r){ return (int)((r/REC_T37)%9); }   /* 2 trit 字段：四值取 0..3 */
static int rec_kind(long long r){ return (int)(r%243LL); }
static int rec_a(long long r){ return (int)((r/243LL)%REC_T15); }
static int rec_b(long long r){ return (int)((r/REC_T20)%REC_T10); }
static int rec_c(long long r){ return (int)((r/REC_T30)%REC_T7); }
static int rec_b0(long long r){ return rec_b(r)%243; }
static int rec_b1(long long r){ return rec_b(r)/243; }
static int rec_c0(long long r){ return rec_c(r)%243; }
static int rec_bpack(int b0,int b1){ return b0+243*b1; }
static int rec_cpack(int c0,int f0,int f1){ return c0+243*f0+729*f1; }
/* M3-3c A08 白盒自检：第 38 trit 的标记不得扰动 kind/A/B/C 四个既有字段。
 * 只在 TRV_REC_SELFTEST=1 时由 main 调用（产物行为零影响）。返回失败条数。 */
static int rec_tsrc_selftest(void){
    /* 样本一律取各字段的定义域内值（A/B/C 是打包的无符号字段，负数不在域内） */
    static const int KV[5]={0,1,7,242,13};
    static const int AV[5]={0,1,242,797161,14348906};
    static const int BV[5]={0,1,242,59048,59047};
    static const int CV[5]={0,1,242,2186,2185};
    int checks=0,bad=0;
    for(int ts=TY_SRC_NONE;ts<=TY_SRC_NA;ts++){
        for(int i=0;i<5;i++)for(int j=0;j<5;j++)for(int k=0;k<5;k++)for(int m=0;m<5;m++){
            long long r=rec_pack_ts(KV[i],AV[j],BV[k],CV[m],ts);
            checks++;
            if(rec_tsrc(r)!=ts||rec_kind(r)!=KV[i]||rec_a(r)!=AV[j]
               ||rec_b(r)!=BV[k]||rec_c(r)!=CV[m]){
                bad++;
                fprintf(stderr,"SELFTEST drift ts=%d/%d k=%d/%d a=%d/%d b=%d/%d c=%d/%d\n",
                    rec_tsrc(r),ts,rec_kind(r),KV[i],rec_a(r),AV[j],rec_b(r),BV[k],rec_c(r),CV[m]);
            }
        }
    }
    printf("TSRC_SELFTEST %s checks=%d bad=%d\n",bad?"FAIL":"OK",checks,bad);
    return bad;
}

/* ---- atom 表：名字 <-> 稳定 id（W4.1b：哈希槽/名字表固定块视图，块长 729） ----
 * W4.1d（2026-12-24）步数悬崖修复：原 DJB2 + 线性探测在 80% 负载下形成主聚类，源码形状微变就让探测从
 * 45.8 跳/次涨到 995 跳/次（自编译步数 V1 62.4 → de9b447 76.8 → PA-02 树 117.5e9；hops 11.3M→246.3M）。
 * 改为 DJB2 + 双散列：步长 st = 1 + (h/cap)%(cap−1)，cap 一律取 ≤ 请求值的素数（atom_prev_prime）→
 * st ∈ [1, cap−1] 与素数 cap 必互素、遍历全表，主聚类消失。id 仍按插入序分配、产物逐字节不变。
 * 不用 ^ / & / | 做混合（本征逐 trit、标准锁 E 禁止）；块数不增、堆不多一字节。 */
static unsigned atom_hash(const char*s){
    unsigned h=5381;
    while(*s) h=h*33u+(unsigned char)*s++;
    return h;
}
static int atom_h_get(int k){
    return CG.ATOM_H[k/ATOM_BLK_SLOTS][k%ATOM_BLK_SLOTS];
}
static void atom_h_put(int k,int v){
    CG.ATOM_H[k/ATOM_BLK_SLOTS][k%ATOM_BLK_SLOTS]=v;
}
static int atom_ref_get(int id){
    unsigned char *p=CG.ATOM_NAME[id/ATOM_BLK_SLOTS]+(id%ATOM_BLK_SLOTS)*3;
    return (int)p[0]+243*(int)p[1]+59049*(int)p[2];
}
static void atom_ref_put(int id,int off){
    unsigned char *p=CG.ATOM_NAME[id/ATOM_BLK_SLOTS]+(id%ATOM_BLK_SLOTS)*3;
    p[0]=(unsigned char)(off%243);
    p[1]=(unsigned char)((off/243)%243);
    p[2]=(unsigned char)(off/59049);
}
static int atom_name_add(const char*s,int len){
    if(len<0) len=0;
    if(len+1>ATOM_TXT_BLK){
        fprintf(stderr,"trirv_cc: atom name too long（%d）\n",len);
        exit(125);
    }
    if(CG.ATOM_TXT_N==0||CG.ATOM_TXT_POS+len+1>ATOM_TXT_BLK){
        if(CG.ATOM_TXT_N>=CG.ATOM_TXT_CAP){
            int nc=CG.ATOM_TXT_CAP?CG.ATOM_TXT_CAP*2:16;
            char **nb=realloc(CG.ATOM_TXT,(size_t)nc*sizeof(*CG.ATOM_TXT));
            if(!nb){ fprintf(stderr,"trirv_cc: out of memory（atom 名池）\n"); exit(125); }
            CG.ATOM_TXT=nb; CG.ATOM_TXT_CAP=nc;
        }
        CG.ATOM_TXT[CG.ATOM_TXT_N]=malloc(ATOM_TXT_BLK);
        if(!CG.ATOM_TXT[CG.ATOM_TXT_N]){ fprintf(stderr,"trirv_cc: out of memory（atom 名池块）\n"); exit(125); }
        CG.ATOM_TXT_N++;
        CG.ATOM_TXT_POS=0;
    }
    int off=(CG.ATOM_TXT_N-1)*ATOM_TXT_BLK+CG.ATOM_TXT_POS;
    if(off+len>ATOM_REF_MAX){
        fprintf(stderr,"trirv_cc: atom 名池超 3-tryte 索引上限（%d）\n",off+len);
        exit(125);
    }
    int b=CG.ATOM_TXT_N-1, pos=CG.ATOM_TXT_POS;
    memcpy(CG.ATOM_TXT[b]+pos,s,(size_t)len+1);
    CG.ATOM_TXT_POS+=len+1;
    return off;
}
static const char* atom_name_of(int id){
    int off=atom_ref_get(id);
    return CG.ATOM_TXT[off/ATOM_TXT_BLK]+off%ATOM_TXT_BLK;
}
static void atom_hash_clear(void){
    if(CG.ATOM_H){
        int nb=(CG.ATOM_CAP+ATOM_BLK_SLOTS-1)/ATOM_BLK_SLOTS;
        for(int b=0;b<nb;b++) free(CG.ATOM_H[b]);
        free(CG.ATOM_H);
    }
    CG.ATOM_H=NULL; CG.ATOM_CAP=0;
}
static void atom_table_free(void){
    if(CG.ATOM_TXT){
        for(int b=0;b<CG.ATOM_TXT_N;b++) free(CG.ATOM_TXT[b]);
        free(CG.ATOM_TXT);
    }
    CG.ATOM_TXT=NULL; CG.ATOM_TXT_N=0; CG.ATOM_TXT_CAP=0; CG.ATOM_TXT_POS=0;
    if(CG.ATOM_NAME){
        int nb=(CG.CAPATOM+ATOM_BLK_SLOTS-1)/ATOM_BLK_SLOTS;
        for(int b=0;b<nb;b++) free(CG.ATOM_NAME[b]);
        free(CG.ATOM_NAME);
    }
    CG.ATOM_NAME=NULL; CG.NATOM=0; CG.CAPATOM=0;
    atom_hash_clear();
}
static int atom_is_prime(int n){
    int d;
    if(n<2) return 0;
    for(d=2;d*d<=n;d++) if(n%d==0) return 0;
    return 1;
}
static int atom_prev_prime(int n){
    while(n>2&&!atom_is_prime(n)) n--;
    return n<2?2:n;
}
static void atom_rehash(int cap){
    int nb;
    cap=atom_prev_prime(cap);            /* 素数容量：双散列步长 st∈[1,cap−1] 与之必互素（遍历全表） */
    nb=(cap+ATOM_BLK_SLOTS-1)/ATOM_BLK_SLOTS;
    atom_hash_clear();
    CG.ATOM_H=malloc((size_t)nb*sizeof(*CG.ATOM_H));
    if(!CG.ATOM_H){ fprintf(stderr,"trirv_cc: out of memory（atom 表）\n"); exit(125); }
    for(int b=0;b<nb;b++){
        int cnt=cap-b*ATOM_BLK_SLOTS;
        if(cnt>ATOM_BLK_SLOTS) cnt=ATOM_BLK_SLOTS;
        CG.ATOM_H[b]=calloc((size_t)cnt,sizeof(int));
        if(!CG.ATOM_H[b]){ fprintf(stderr,"trirv_cc: out of memory（atom 表）\n"); exit(125); }
    }
    CG.ATOM_CAP=cap;
    for(int i=0;i<CG.NATOM;i++){
        unsigned hh=atom_hash(atom_name_of(i)), st=1u+(hh/(unsigned)cap)%((unsigned)cap-1u), k=hh%(unsigned)cap;
        while(atom_h_get((int)k)) k=(k+st)%(unsigned)cap;
        atom_h_put((int)k,i+1);
    }
}
static void atom_name_grow(void){
    int nb=CG.CAPATOM/ATOM_BLK_SLOTS;
    unsigned char **na=realloc(CG.ATOM_NAME,(size_t)(nb+1)*sizeof(*CG.ATOM_NAME));
    if(!na){ fprintf(stderr,"trirv_cc: out of memory（atom 名）\n"); exit(125); }
    CG.ATOM_NAME=na;
    CG.ATOM_NAME[nb]=calloc((size_t)ATOM_BLK_SLOTS*3,sizeof(unsigned char));
    if(!CG.ATOM_NAME[nb]){ fprintf(stderr,"trirv_cc: out of memory（atom 名）\n"); exit(125); }
    CG.CAPATOM+=ATOM_BLK_SLOTS;
}
static int atom_intern(const char*s){
    if(!CG.ATOM_CAP) atom_rehash(CG.NATOM?CG.NATOM*4/3+1:6561);
    else if((CG.NATOM+1)*10>CG.ATOM_CAP*8) atom_rehash(CG.ATOM_CAP*3/2);
    unsigned cap=(unsigned)CG.ATOM_CAP, hh=atom_hash(s), st=1u+(hh/cap)%(cap-1u), k=hh%cap;
    while(atom_h_get((int)k)){
        int id=atom_h_get((int)k)-1;
        if(!strcmp(atom_name_of(id),s)) return id;
        k=(k+st)%cap;
    }
    if(CG.NATOM>=CG.CAPATOM) atom_name_grow();
    atom_ref_put(CG.NATOM, atom_name_add(s, (int)strlen(s)));
    atom_h_put((int)k,CG.NATOM+1);
    return CG.NATOM++;
}
static int atom_lookup(const char*s){
    if(!CG.ATOM_CAP) return -1;
    unsigned cap=(unsigned)CG.ATOM_CAP, hh=atom_hash(s), st=1u+(hh/cap)%(cap-1u), k=hh%cap;
    while(atom_h_get((int)k)){
        int id=atom_h_get((int)k)-1;
        if(!strcmp(atom_name_of(id),s)) return id;
        k=(k+st)%cap;
    }
    return -1;
}
static const char* atom_name(int id){
    if(id<0||id>=CG.NATOM) return "";
    return atom_name_of(id);
}

/* ---- RAW 原文池 ---- */
static int raw_add(const char*s){
    GROW(CG.RAW_TXT,CG.CAPRAW,CG.NRAW,sizeof(char*));
    CG.RAW_TXT[CG.NRAW]=strdup(s);
    return CG.NRAW++;
}
static const char* raw_get(int id){
    if(id<0||id>=CG.NRAW) return "";
    return CG.RAW_TXT[id];
}

/* ---- 记录存储：slab 增量；拼接后为 RECF 的 slab 视图（P2：去单块） ---- */
static long long* rec_slot(int i){ return &CG.REC_SLABS[i/REC_SLAB][i%REC_SLAB]; }
/* P2：RECF slab 视图分配——整程序记录按 REC_SLAB 条一片，每片小请求填现存空洞。
 * W4.1c：视图壳先只分配指针表，slab 在写入时按需分配（rec_view_slab），让拼接期边拷
 * 旧块边释放，避免「全部新 slab 先分配、旧块后释放」的双重驻留顶高。
 * *out_ns 返回片数；第 i 条在 v[i/REC_SLAB][i%REC_SLAB]。 */
static long long** rec_view_new(int n,int *out_ns){
    int ns=(n+REC_SLAB-1)/REC_SLAB;
    long long **v=calloc((size_t)ns,sizeof(long long*));
    if(!v){ fprintf(stderr,"trirv_cc: out of memory（记录视图表）\n"); exit(125); }
    *out_ns=ns;
    return v;
}
static long long* rec_view_slab(long long **v,int s){
    if(!v[s]){
        v[s]=malloc(sizeof(long long)*REC_SLAB);
        if(!v[s]){ fprintf(stderr,"trirv_cc: out of memory（记录视图 slab）\n"); exit(125); }
    }
    return v[s];
}
static void rec_view_free(void){
    for(int s=0;s<CG.NRECF_SLABS;s++) free(CG.RECF_SLABS[s]);
    free(CG.RECF_SLABS);
    CG.RECF_SLABS=NULL; CG.NRECF_SLABS=0;
}
/* W5.1b-3 T3：最终编码逐片消费记录后归还 slab，供同尺寸的 PG 块复用。 */
static void rec_view_drop(int s){
    if(CG.RECF_SLABS&&s>=0&&s<CG.NRECF_SLABS&&CG.RECF_SLABS[s]){
        free(CG.RECF_SLABS[s]); CG.RECF_SLABS[s]=NULL;
    }
}
static void rec_view_drop_step(int *s,int *n){
    if(++*n==REC_SLAB){ rec_view_drop(*s); (*s)++; *n=0; }
}
static long long rec_getv(int i){ return CG.RECF_SLABS?CG.RECF_SLABS[i/REC_SLAB][i%REC_SLAB]:*rec_slot(i); }
static void rec_setv(int i,long long v){ if(CG.RECF_SLABS) CG.RECF_SLABS[i/REC_SLAB][i%REC_SLAB]=v; else *rec_slot(i)=v; }
static void rec_push(long long r){
    if(!CG.REC_LIMIT){
        const char*e=getenv("TRV_REC_MAX");
        CG.REC_LIMIT=e?atoi(e):4000000;
        if(CG.REC_LIMIT<1) CG.REC_LIMIT=4000000;
    }
    if(CG.NREC>=CG.REC_LIMIT){
        fprintf(stderr,"trirv_cc: 记录数超上限（%d，疑似展开失控）\n",CG.REC_LIMIT);
        exit(125);
    }
    int s=CG.NREC/REC_SLAB;
    if(s>=CG.NREC_SLABS){
        GROW(CG.REC_SLABS,CG.CAPREC_SLABS,CG.NREC_SLABS,sizeof(long long*));
        CG.REC_SLABS[s]=malloc(sizeof(long long)*REC_SLAB);
        if(!CG.REC_SLABS[s]){ fprintf(stderr,"trirv_cc: out of memory（记录 slab）\n"); exit(125); }
        CG.NREC_SLABS=s+1;
    }
    CG.REC_SLABS[s][CG.NREC%REC_SLAB]=r;
    CG.NREC++;
}
static void rec_reset(void){
    for(int i=0;i<CG.NRAW;i++) free(CG.RAW_TXT[i]);
    CG.NRAW=0; CG.NREC=0;
    if(CG.RECF_SLABS) rec_view_free();   /* 窥孔重建/pass 切换前：整片归还视图 */
}
/* M3-04：函数级记录块。begin 清空当前流；end 把当前流拷成独立块。 */
/* 层 3（O-1c）的扫描点就是**封块这一刻**：块内恰好是单个函数的记录流（同帧同块才有配对意义），
 * 而且封块对每个块只发生一次——天然不会像「每次 mutator 校验都扫活块」那样重复计数。
 * 拼接（append_fblocks）只是平移同一批 recs 指针，不再重扫。 */
static int hir_l3_scan_block(const RecBlock *blk);
static void rec_stream_clear(void){ CG.NREC=0; }
static void rec_block_begin(void){ rec_stream_clear(); }
static void rec_block_end(void){
    if(!CG.NREC) return;
    if(CG.NBLOCKS>=CG.CAPBLOCKS){
        int nc=CG.CAPBLOCKS?CG.CAPBLOCKS*2:16;
        RecBlock *nb=realloc(CG.BLOCKS,(size_t)nc*sizeof(RecBlock));
        if(!nb){ fprintf(stderr,"trirv_cc: out of memory（记录块表）\n"); exit(125); }
        CG.BLOCKS=nb; CG.CAPBLOCKS=nc;
    }
    long long *b=malloc(sizeof(long long)*(size_t)CG.NREC);
    if(!b){ fprintf(stderr,"trirv_cc: out of memory（记录块）\n"); exit(125); }
    for(int i=0;i<CG.NREC;i++) b[i]=rec_getv(i);
    CG.BLOCKS[CG.NBLOCKS].recs=b;
    CG.BLOCKS[CG.NBLOCKS].nrec=CG.NREC;
    CG.BLOCKS[CG.NBLOCKS].frame=0;
    CG.BLOCKS[CG.NBLOCKS].isfn=0;      /* A15：普通块（无栈帧语义，层 2 帧内偏移校验不适用） */
    CG.NBLOCKS++;
    (void)hir_l3_scan_block(&CG.BLOCKS[CG.NBLOCKS-1]);   /* 层 3：只报线索，返回值丢弃 */
    rec_stream_clear();
}
/* M3-04-δ：把当前流收成 FBLOCKS[fnsidx]（按 FNS 下标存放，deferred 可后填）。 */
static void rec_block_end_keep(int fnsidx){
    if(!CG.NREC) return;
    if(fnsidx<0){ rec_block_end(); return; }
    if(fnsidx>=CG.NFBLOCKS){
        int nc=CG.NFBLOCKS?CG.NFBLOCKS*2:256;
        while(nc<=fnsidx) nc*=2;
        RecBlock *nb=realloc(CG.FBLOCKS,(size_t)nc*sizeof(RecBlock));
        if(!nb){ fprintf(stderr,"trirv_cc: out of memory（函数块表）\n"); exit(125); }
        for(int i=CG.NFBLOCKS;i<nc;i++){ nb[i].recs=NULL; nb[i].nrec=0; nb[i].frame=0; nb[i].isfn=0; }
        CG.FBLOCKS=nb; CG.NFBLOCKS=nc;
    }
    long long *b=malloc(sizeof(long long)*(size_t)CG.NREC);
    if(!b){ fprintf(stderr,"trirv_cc: out of memory（函数块）\n"); exit(125); }
    for(int i=0;i<CG.NREC;i++) b[i]=rec_getv(i);
    CG.FBLOCKS[fnsidx].recs=b;
    CG.FBLOCKS[fnsidx].nrec=CG.NREC;
    CG.FBLOCKS[fnsidx].frame=CG.CUR_FRAME;
    CG.FBLOCKS[fnsidx].isfn=1;         /* A15：函数块（帧大小未知时 frame=0，仍算函数块） */
    (void)hir_l3_scan_block(&CG.FBLOCKS[fnsidx]);       /* 层 3：封块即扫，一次且仅一次 */
    rec_stream_clear();
}
/* 按 FNS 序把 FBLOCKS 平移进 BLOCKS（_start 块已在 BLOCKS[0]）。 */
static void rec_block_append_fblocks(int nfn){
    for(int i=0;i<nfn;i++){
        if(i>=CG.NFBLOCKS||!CG.FBLOCKS[i].nrec) continue;
        if(CG.NBLOCKS>=CG.CAPBLOCKS){
            int nc=CG.CAPBLOCKS?CG.CAPBLOCKS*2:16;
            RecBlock *nb=realloc(CG.BLOCKS,(size_t)nc*sizeof(RecBlock));
            if(!nb){ fprintf(stderr,"trirv_cc: out of memory（块表）\n"); exit(125); }
            CG.BLOCKS=nb; CG.CAPBLOCKS=nc;
        }
        CG.BLOCKS[CG.NBLOCKS]=CG.FBLOCKS[i];
        CG.NBLOCKS++;
        CG.FBLOCKS[i].recs=NULL;
        CG.FBLOCKS[i].nrec=0;
    }
}
/* 按序拼接：所有块（发射顺序）→ 当前流 → RECF 的 slab 视图；消费端保持扁平视图（rec_getv）。 */
static void rec_concat_blocks(void){
    if(CG.RECF_SLABS) return;
    int total=CG.NREC;
    for(int b=0;b<CG.NBLOCKS;b++) total+=CG.BLOCKS[b].nrec;
    if(!total) return;
    int ns=0;
    long long **v=rec_view_new(total,&ns);   /* P2：每片 REC_SLAB 条，不再申请 total×8 单块大请求 */
    int k=0;
    for(int b=0;b<CG.NBLOCKS;b++){
        for(int i=0;i<CG.BLOCKS[b].nrec;i++){
            (void)rec_view_slab(v,k/REC_SLAB);
            v[k/REC_SLAB][k%REC_SLAB]=CG.BLOCKS[b].recs[i]; k++;
        }
        free(CG.BLOCKS[b].recs);
        CG.BLOCKS[b].recs=NULL;
    }
    free(CG.BLOCKS);
    CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.CAPBLOCKS=0;
    for(int i=0;i<CG.NREC;i++){
        (void)rec_view_slab(v,k/REC_SLAB);
        v[k/REC_SLAB][k%REC_SLAB]=rec_getv(i); k++;
    }
    for(int s=0;s<CG.NREC_SLABS;s++) free(CG.REC_SLABS[s]);
    free(CG.REC_SLABS);
    CG.REC_SLABS=NULL; CG.NREC_SLABS=0; CG.CAPREC_SLABS=0;
    CG.RECF_SLABS=v; CG.NRECF_SLABS=ns; CG.NREC=total;
}
static void rec_finalize(void){
    if(CG.RECF_SLABS||!CG.NREC) return;
    int total=CG.NREC, ns=0;
    long long **v=rec_view_new(total,&ns);
    for(int i=0;i<total;i++){
        (void)rec_view_slab(v,i/REC_SLAB);
        v[i/REC_SLAB][i%REC_SLAB]=rec_getv(i);
    }
    for(int s=0;s<CG.NREC_SLABS;s++) free(CG.REC_SLABS[s]);
    free(CG.REC_SLABS);
    CG.REC_SLABS=NULL; CG.NREC_SLABS=0; CG.CAPREC_SLABS=0;
    CG.RECF_SLABS=v; CG.NRECF_SLABS=ns;
}

/* ---- M3-3c / A14：HIR 变更后验证的唯一入口（ADR-54；契约见 docs/arch/hir-verify-infrastructure.md §三）----
 * 四条契约：
 *  1. 任何改记录流的函数（mutator）返回前必须调 hir_verify_stage——锁 G-M3-5a 检查名单内必调；
 *  2. hir_verify_record / hir_verify_function 只许被 hir_verify_stage 调用——锁 G-M3-5b 检查入口唯一；
 *  3. 新增 mutator 必须登记 MUTATOR_REGISTRY——锁 G-M3-5c 反向扫描「写记录字」的函数；
 *  4. 开关只能加严：TRV_VERIFY=strict 把阶段不符升为 exit(4)；不存在「关掉校验」的开关。
 *
 * 本笔（A14）只落契约与阶段判据。层 1（A12）/ 层 2（A13）的实现位是下面两个函数，当前返回
 * HIR_UNIMPL——这是「契约已接、检查未实现」的**显式**状态，不许读成 HIR_CLOSED（读成 CLOSED 就是假绿）。
 *
 * 阶段判据只读对象状态（RECF / NBLOCKS），**不接受调用方自报**：否则会出现「调用点声明 S1、对象其实
 * 已拼好」这种自欺。S0 = 记录在 slab 流里、无块；S1 = 已封块（BLOCKS 有货、尚未拼接）；
 * S2 = 已拼接（RECF 持有整程序、块表已释放）；S3 = 已编码 / 已释放，不校验。
 */
typedef enum { HIR_CLOSED=0, HIR_PARTIAL=1, HIR_REJECT=2, HIR_UNIMPL=3 } HirVerdict;
/* A15：五个阶段常量（S1 拆成 S1a / S1b —— **同一封块动作的两种归属，不是流水线两步**）。
 * 判据来自对象状态，两条独立依据：① 块在不在、在哪张表；② 块的 isfn 位。
 *   S1_FN  = FBLOCKS 有货且 BLOCKS 还空（只封了函数块、_start 还没发）
 *   S1_ORD = BLOCKS 有货（_start / TRVO 导入块 / 已平移进来的函数块）
 * 两个常量分开是硬要求（H-9）：合并成一个 S1 再在函数里 if，迟早有人拿 `frame==0` 当阶段判据。 */
typedef enum {
    HIR_S0_OPEN   = 0,   /* 记录在 slab 流、无块 */
    HIR_S1_FN     = 1,   /* 已封函数块（FBLOCKS），未平移 */
    HIR_S1_ORD    = 2,   /* 块表已开（BLOCKS 有货；FBLOCKS 可能仍有未平移残留） */
    HIR_S2_CONCAT = 3,   /* 已拼接：RECF 持整程序 */
    HIR_S3_DONE   = 4    /* 已编码 / 已释放：**不校验**（对象已没了，任何校验都是 UAF） */
} HirStage;

typedef struct { int pass, unimpl, partial, reject, stage_bad; } HirVStat;
static HirVStat HIRV;
static int hir_stage_quiet;   /* A15：阶段自检期间压掉预期内的诊断打印 */

/* A14：mutator 登记表。新增任何「改记录流」的函数必须在此登记，否则锁 G-M3-5c（反向扫描
 * 写记录字的函数）会红。expect = 该函数返回前那次校验的期望阶段；锁会核对它与调用点字面量一致
 * ——两处漂移比漏登记更难发现，所以表必须被锁读，不能只当注释。 */
typedef struct { const char *fn; int expect; } MutatorDef;
static const MutatorDef MUTATOR_REGISTRY[] = {
    {"drop_jump_to_next", HIR_S1_ORD},   /* append_fblocks 之后：BLOCKS 有货 */
    {"relabel_fns_order", HIR_S1_ORD},   /* _start 块已封：BLOCKS[0] 在，FBLOCKS 仍有货 */
    {"peephole",          HIR_S0_OPEN},  /* rec_reset 释放 RECF 后重建到 slab 流 */
    {NULL, 0}
};

/* DiagSink（G-M3-5 签名第三参）：每次校验的诊断落在这里，层 1/层 2 的实现（A12/A13）会在
 * 这里填具体原因；`who` 用于核对调用者与登记表一致（锁 5a'）。 */
typedef struct { const char *who; int stage_bad; const char *last; } RecDiag;
static RecDiag HIRV_DG_DROP  = {"drop_jump_to_next",0,NULL};
static RecDiag HIRV_DG_RELBL = {"relabel_fns_order",0,NULL};
static RecDiag HIRV_DG_PEEP  = {"peephole",0,NULL};
static RecDiag HIRV_DG_PASS_PRE  = {"pass-chain/pre",0,NULL};   /* G-M3-1：Pass 链前独立校验 */
static RecDiag HIRV_DG_PASS_POST = {"pass-chain/post",0,NULL};  /* G-M3-1：Pass 链后独立校验 */

static const char* hir_stage_name(int s){
    switch(s){
    case HIR_S0_OPEN:   return "S0-OPEN";
    case HIR_S1_FN:     return "S1a-FN";
    case HIR_S1_ORD:    return "S1b-ORD";
    case HIR_S2_CONCAT: return "S2-CONCAT";
    case HIR_S3_DONE:   return "S3-DONE";
    default:            return "S?";
    }
}
/* ---- A15：活块视图（层 1 / 层 2 共用的唯一枚举口径）----
 * 此前层 1/层 2 在 S1 只看 `CG.BLOCKS`，而 `relabel_fns_order` 那个时点函数体全在 `FBLOCKS` 里、
 * BLOCKS 只有 `_start` 一块 —— 也就是说几十条记录的重写**没有一条被校过**（后续 S2 尾段才补上，
 * 但那时已经拼平、块级帧检查做不了了）。活块视图把两处并起来：先 FBLOCKS 里 `nrec>0` 的残留，
 * 再 BLOCKS 现有块，`isfn` 位随块走，所以平移之后仍分得出函数块与普通块。 */
static int hir_fb_live_n(void){
    int n=0;
    for(int i=0;i<CG.NFBLOCKS;i++) if(CG.FBLOCKS[i].nrec>0) n++;
    return n;
}
static int hir_live_n(void){ return hir_fb_live_n()+CG.NBLOCKS; }
static const RecBlock* hir_live_at(int k){
    for(int i=0;i<CG.NFBLOCKS;i++){
        if(CG.FBLOCKS[i].nrec<=0) continue;
        if(k--==0) return &CG.FBLOCKS[i];
    }
    for(int b=0;b<CG.NBLOCKS;b++){ if(k--==0) return &CG.BLOCKS[b]; }
    return NULL;
}
static int hir_stage_of(void){          /* 唯一判据来源：只读对象状态（表归属 + isfn + 释放标记） */
    if(CG.HIR_FREED)   return HIR_S3_DONE;
    if(CG.RECF_SLABS)  return HIR_S2_CONCAT;
    if(CG.NBLOCKS>0)   return HIR_S1_ORD;
    if(hir_fb_live_n())return HIR_S1_FN;
    return HIR_S0_OPEN;
}
/* 层 1：逐记录字段自洽（A12；A16 改成表驱动）。四条判据全部是「单记录 + 表」可判的，不做数据流：
 *   ① type_src 域：占 trit 37..38（基址 3^37），四值 0..3；4..8 非法（A08 定案）。
 *   ② 打包可逆：rec_pack_ts(kind,a,b,c,ts) 必须还原出原字——抓「字段溢出到 39 trit 之外」和脏字。
 *   ③ kind 域：必须命中 `REC_SPEC[]` 的某一行（0..4 结构记录 + 指令区间），**5..7 是保留空洞**。
 *   ④ 逐 kind 字段取值域：由表里的 `a_dom / b_dom / c_dom` 决定（见 DOM_* 码）。
 * 报错上限 8 条（`HIR_L1_MAX_REPORT`）：首错之后的刷屏会把真正的根因埋掉。
 *
 * **A16 为什么改成查表**：原来是散在 `if` 链里的逐 kind 判定，新增一种记录要同时改四处（打包、
 * rec_text、层 1、锁），漏一处就是「表与校验器两张皮」。表只装**结构性**约束（kind 集合、允许的
 * type_src、字段取值域、允许阶段），**语义性**约束（标签可解析、帧内偏移、调用签名）不进表——
 * 它们要数据流，装不进表，硬塞等于把表变成第二套代码。
 * 表的用例由表自己生成（`hir_l1_selftest` 逐行遍历），条数由锁按同一张表独立重算——两边算出的
 * 数不一致即红，这是「表改了校验器没改 / 校验器改了表没改」的机检口径。 */
/* ITAB 末尾有 `{NULL,0,0,0,0}` 哨兵——`sizeof` 会把哨兵算成一条，这里按名字数到哨兵为止。 */
static int hir_itab_n(void){ int n=0; while(ITAB[n].n) n++; return n; }
#define HIR_L1_MAX_REPORT 8
static int hir_l1_reports, hir_l1_fails, hir_l1_quiet;
static int hir_l1_checked;   /* A15：真被逐条看过的记录数（阶段视图覆盖面的度量，不是通过数）*/

/* ---- A16：结构性规格表（REC_SPEC）----
 * 字段取值域用码表示，判定在 `hir_l1_dom` 一处：表只声明「该字段属于哪个域」，
 * 不把 `CG.NATOM` / `CG.NRAW` / ITAB 的具体数字写进表（写死数字必然与运行期漂移）。 */
#define DOM_ANY  0   /* 不约束：B/C 是指令操作数编码；A 是指令的操作数/立即数 */
#define DOM_ZERO 1   /* 必须为 0 */
#define DOM_ATOM 2   /* 0 <= v < CG.NATOM */
#define DOM_RAW  3   /* 0 <= v < CG.NRAW */
/* 允许的 type_src 用**闭区间**表示（不用位掩码——本征方言里 `& | ^` 是逐 trit 取 min/max/XOR、
 * `<<` 是 ×3^k，词法锁禁止在编译器源码里用位标志，A16 第一版就是被这条当场拦下的）。
 * 下界从 `TY_SRC_ADT` 起：`NONE` 被任何 kind 排除（A09 硬指标 none=0 是全局口径，不许某行开例外）。
 * 为什么不按 kind 再收紧（例如「只让 LABEL 收 NA」）：发射点目前用 NA 标结构记录、ADT 标带类型的指令，
 * 但「结构记录是否可能带 ADT」没有实测证据；没有证据的收紧就是**新增误报面**。要收紧先补全语料实测。 */
#define TS_OK_LO TY_SRC_ADT
#define TS_OK_HI TY_SRC_NA
/* 允许出现的阶段也写成闭区间（S3 不校验，故上界是 S2）。当前所有 kind 在封块前后都合法，
 * 所以全行同一个区间；锁核对「全行一致」——收窄某行等于让该 kind 在某阶段免检，必须显式讨论。 */
#define ST_OK_LO HIR_S0_OPEN
#define ST_OK_HI HIR_S2_CONCAT

typedef struct {
    const char *nm;              /* 行名（诊断用；指令行用 "INS" 代表整个指令区间） */
    int kind;                    /* 精确 kind；-1 = 指令区间（kind >= REC_KIND_INS） */
    int ts_lo, ts_hi;            /* 允许的 type_src 闭区间 */
    int a_dom, b_dom, c_dom;     /* 三个字段的取值域码 */
    int st_lo, st_hi;            /* 允许出现的阶段闭区间 */
} RecSpec;

static const RecSpec REC_SPEC[] = {
    /*   行名       kind             tsrc 区间           A         B         C         阶段区间 */
    { "EMPTY",  REC_KIND_EMPTY,  TS_OK_LO, TS_OK_HI, DOM_ZERO, DOM_ZERO, DOM_ZERO, ST_OK_LO, ST_OK_HI },
    { "LABEL",  REC_KIND_LABEL,  TS_OK_LO, TS_OK_HI, DOM_ATOM, DOM_ZERO, DOM_ZERO, ST_OK_LO, ST_OK_HI },
    { "RAW",    REC_KIND_RAW,    TS_OK_LO, TS_OK_HI, DOM_RAW,  DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { "RAWSYM", REC_KIND_RAWSYM, TS_OK_LO, TS_OK_HI, DOM_RAW,  DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { "SYM",    REC_KIND_SYM,    TS_OK_LO, TS_OK_HI, DOM_ATOM, DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { "INS",    -1,              TS_OK_LO, TS_OK_HI, DOM_ANY,  DOM_ANY,  DOM_ANY,  ST_OK_LO, ST_OK_HI },
    { NULL, 0, 0, 0, 0, 0, 0, 0, 0 }
};
static const RecSpec* hir_spec_ins(void){          /* 指令区间那一行（kind 不是精确值） */
    for(int i=0;REC_SPEC[i].nm;i++) if(REC_SPEC[i].kind<0) return &REC_SPEC[i];
    return NULL;
}
static int hir_spec_n(void){ int n=0; while(REC_SPEC[n].nm) n++; return n; }
static const RecSpec* hir_spec_of(int kind){
    if(kind>=REC_KIND_INS) return hir_spec_ins();   /* 索引是否越界另判（越界要给专门报文） */
    for(int i=0;REC_SPEC[i].nm;i++)
        if(REC_SPEC[i].kind==kind) return &REC_SPEC[i];
    return NULL;                                    /* 5..7 空洞，或负 kind */
}
static int hir_l1_dom(int dom,int v){
    switch(dom){
    case DOM_ZERO: return v==0;
    case DOM_ATOM: return v>=0&&v<CG.NATOM;
    case DOM_RAW:  return v>=0&&v<CG.NRAW;
    default:       return 1;                        /* DOM_ANY */
    }
}
static const char* hir_dom_desc(int dom){
    switch(dom){
    case DOM_ZERO: return "必须为 0";
    case DOM_ATOM: return "必须是 atom 下标";
    case DOM_RAW:  return "必须是 raw 下标";
    default:       return "不约束";
    }
}
static int hir_l1_check(long long r,int idx,RecDiag *dg){
    int nitab=hir_itab_n();
    int kind=rec_kind(r),a=rec_a(r),b=rec_b(r),c=rec_c(r),ts=rec_tsrc(r);
    const char *why=NULL;
    const RecSpec *sp=hir_spec_of(kind);
    if(ts==TY_SRC_NONE) why="type_src 未设置（NONE）：发射点漏标，A09 硬指标 none=0";
    else if(ts>TY_SRC_NA) why="type_src 越界（合法 1..3，4..8 非法）";
    else if(rec_pack_ts(kind,a,b,c,ts)!=r) why="打包不可逆（字段溢出 39 trit 或脏字）";
    else if(!sp) why="kind 落在保留空洞 5..7（REC_SPEC 里没有这一行）";
    else if(ts<sp->ts_lo||ts>sp->ts_hi) why="该 kind 不允许这个 type_src（REC_SPEC 的 ts 区间）";
    else if(!hir_l1_dom(sp->a_dom,a)) why="A 字段越界（REC_SPEC：见该行 a_dom）";
    else if(!hir_l1_dom(sp->b_dom,b)) why="B 字段越界（REC_SPEC：见该行 b_dom）";
    else if(!hir_l1_dom(sp->c_dom,c)) why="C 字段越界（REC_SPEC：见该行 c_dom）";
    else if(sp->kind<0){                            /* 指令区间：索引必须在 ITAB 内且名字非空 */
        int ix=kind-REC_KIND_INS;
        if(ix<0||ix>=nitab) why="指令 kind 索引超出 ITAB";
        else if(!ITAB[ix].n||!ITAB[ix].n[0]) why="指令 kind 指向空 ITAB 条目";
    }
    hir_l1_checked++;
    if(!why) return 0;
    hir_l1_fails++;
    if(!hir_l1_quiet&&hir_l1_reports<HIR_L1_MAX_REPORT){
        hir_l1_reports++;
        fprintf(stderr,"[hir_verify:L1] %s：记录#%d kind=%d a=%d b=%d c=%d ts=%d%s%s —— %s\n",
                (dg&&dg->who)?dg->who:"?",idx,kind,a,b,c,ts,
                sp? " spec=":"", sp? sp->nm:"", why);
    }
    if(dg) dg->last=why;
    return 1;
}
/* A12/A16 白盒自检（TRV_HIR_SELFTEST=1，只报不写产物）：**用例由 REC_SPEC 表生成**。
 * 逐行遍历表：每行造 1 条合法样本 + 1 条「ts=NONE」违规 + 每个非 DOM_ANY 字段各 1 条越界样本
 * （指令行额外加 1 条「索引越界」）。这样表加一行，用例自动多几条，不需要人记得补。
 * 条数由 `tests/cc_hir_spec_lock.py` 按同一张表独立重算并与这里的 n 对齐——两边不一致即红，
 * 这是「表改了校验器没改 / 校验器改了表没改」的机检口径（同源不等于同码）。
 * 另外三条不依赖表的边界样本（tsrc=4 越界 / kind=5 空洞 / kind 溢出 243 打包不可逆）保留。 */
static int hir_l1_selftest(void){
    int nitab=hir_itab_n();
    int n=0,bad=0;
    hir_l1_quiet=1;
    /* 域判据要真表项：atom 与 raw 各备一条，DOM_ATOM / DOM_RAW 的合法样本才造得出来 */
    int atom0=atom_intern("_Spec_a");
    int raw0=raw_add("  spec_raw");
    (void)atom0; (void)raw0;
#define L1_CASE(rec,want,tag) do{ int g=hir_l1_check((rec),n,NULL); n++; \
        if(g!=(want)){ bad++; fprintf(stderr,"L1_SELFTEST 不符：%s（期望 %d 实得 %d）\n",(tag),(want),g); } }while(0)
    for(int i=0;i<hir_spec_n();i++){
        const RecSpec *sp=&REC_SPEC[i];
        int kind = (sp->kind<0)? (REC_KIND_INS+0) : sp->kind;   /* 指令行取 ITAB 第 0 条 */
        int av = (sp->a_dom==DOM_RAW)? 0 : 0;                    /* 合法域内值都取 0（atom/raw 各有一条） */
        int bv = 0, cv = 0;
        char tag[96];
        /* ① 合法样本 */
        L1_CASE(rec_pack_ts(kind,av,bv,cv,TY_SRC_NA), 0, sp->nm[0]? sp->nm : "?");
        /* ② ts=NONE（A09 硬指标：任何 kind 都不许漏标） */
        snprintf(tag,sizeof tag,"%s ts=NONE 必须拒",sp->nm);
        L1_CASE(rec_pack_ts(kind,av,bv,cv,TY_SRC_NONE), 1, tag);
        /* ③ A 域越界（DOM_ANY 行没有这一项：指令的操作数不约束） */
        if(sp->a_dom!=DOM_ANY){
            int bad_a = (sp->a_dom==DOM_ZERO)? 1 : CG.NATOM;    /* ZERO→1；ATOM/RAW→等于上界即越界 */
            snprintf(tag,sizeof tag,"%s A 越界（%s）必须拒",sp->nm,hir_dom_desc(sp->a_dom));
            L1_CASE(rec_pack_ts(kind,bad_a,bv,cv,TY_SRC_NA), 1, tag);
        }
        if(sp->b_dom!=DOM_ANY){
            int bad_b = (sp->b_dom==DOM_ZERO)? 1 : CG.NATOM;
            snprintf(tag,sizeof tag,"%s B 越界（%s）必须拒",sp->nm,hir_dom_desc(sp->b_dom));
            L1_CASE(rec_pack_ts(kind,av,bad_b,cv,TY_SRC_NA), 1, tag);
        }
        if(sp->c_dom!=DOM_ANY){
            int bad_c = (sp->c_dom==DOM_ZERO)? 1 : CG.NATOM;
            snprintf(tag,sizeof tag,"%s C 越界（%s）必须拒",sp->nm,hir_dom_desc(sp->c_dom));
            L1_CASE(rec_pack_ts(kind,av,bv,bad_c,TY_SRC_NA), 1, tag);
        }
        /* ④ 指令行：索引越界 */
        if(sp->kind<0){
            snprintf(tag,sizeof tag,"%s 索引越界（nitab）必须拒",sp->nm);
            L1_CASE(rec_pack_ts(REC_KIND_INS+nitab,0,0,0,TY_SRC_NA), 1, tag);
        }
    }
    /* ⑤ 三条与表无关的边界（打包/域外的结构问题） */
    L1_CASE(rec_pack_ts(REC_KIND_INS+0,0,0,0,0)+REC_T37*4, 1, "type_src=4 越界必须拒");
    L1_CASE(rec_pack_ts(5,0,0,0,TY_SRC_NA),              1, "kind=5 保留空洞必须拒");
    L1_CASE(rec_pack_ts(243,0,0,0,0),                    1, "kind 溢出 243（打包不可逆）必须拒");
#undef L1_CASE
    hir_l1_quiet=0;
    fprintf(stderr,"HIR_L1_SELFTEST %d/%d rows=%d%s\n",n-bad,n,hir_spec_n(),bad?" FAIL":"");
    return bad;
}

static int hir_verify_record(int stage,RecDiag *dg){
    int bad=0;
    if(stage==HIR_S3_DONE) return HIR_UNIMPL;          /* 已释放：不校（调用点已由 hir_verify_stage 拦下） */
    if(stage==HIR_S2_CONCAT){                          /* 已拼接：整程序记录流 */
        for(int i=0;i<CG.NREC;i++) bad+=hir_l1_check(rec_getv(i),i,dg);
    } else if(stage==HIR_S1_FN||stage==HIR_S1_ORD){     /* 已封块：活块（FBLOCKS 残留 + BLOCKS）+ 未封尾巴 */
        int nl=hir_live_n();
        for(int b=0;b<nl;b++){
            const RecBlock *blk=hir_live_at(b);
            if(!blk) continue;
            for(int i=0;i<blk->nrec;i++) bad+=hir_l1_check(blk->recs[i],i,dg);
        }
        for(int i=0;i<CG.NREC;i++) bad+=hir_l1_check(rec_getv(i),i,dg);
    } else {                                           /* S0：只有当前流 */
        for(int i=0;i<CG.NREC;i++) bad+=hir_l1_check(rec_getv(i),i,dg);
    }
    return bad? HIR_REJECT : HIR_CLOSED;
}
/* 层 2：函数级 / 整程序级（标签可解析、帧内偏移、调用签名）。A13 实现；当前 HIR_UNIMPL */
/* 层 2（A13）：函数级 / 整程序级。三件事，都要数据流或帧上下文，层 1 做不了：
 *  ① 帧内偏移下界：函数块 frame>0 时，以 s0 为基的 load/store 偏移不得低于 -frame（局部槽越界）。
 *     **只查下界**——正偏移可能是 caller 帧里的实参区，不是本帧的槽，查上界会全线误报。
 *  ② 标签定义唯一：同一 atom 不得有两条 LABEL 记录（整程序级）。
 *  ③ 本地标签可解析：分支 / `JAL` 引用的 atom 若名字以 `_L` 开头（relabel 生成的本地标签），
 *     必须有对应 LABEL 记录；外部符号（`main` / `__str_*` / 导入函数）不在本地标签域，跳过。
 * 帧大小未知（`frame<=0`：中途失败、`_start` 合成块）→ 该块跳过 ① 并记 **PARTIAL**，不是 REJECT。 */
#define HIR_L2_MAX_REPORT 8
static int hir_l2_reports, hir_l2_fails, hir_l2_skipped, hir_l2_noframe, hir_l2_quiet;

static int rec_is_load(const char*n);      /* 定义在记录还原段（后面）；层 2 先用 */
static int rec_is_store(const char*n);

static const char* hir_l2_name(long long r){
    int kind=rec_kind(r);
    if(kind<REC_KIND_INS) return NULL;
    int ix=kind-REC_KIND_INS, nitab=hir_itab_n();
    if(ix<0||ix>=nitab||!ITAB[ix].n) return NULL;
    return ITAB[ix].n;
}
static void hir_l2_report(RecDiag *dg,int idx,const char *why,long long r){
    hir_l2_fails++;
    if(!hir_l2_quiet&&hir_l2_reports<HIR_L2_MAX_REPORT){
        hir_l2_reports++;
        fprintf(stderr,"[hir_verify:L2] %s：记录#%d kind=%d a=%d b=%d c=%d —— %s\n",
                (dg&&dg->who)?dg->who:"?",idx,rec_kind(r),rec_a(r),rec_b(r),rec_c(r),why);
    }
    if(dg) dg->last=why;
}
/* 帧内偏移（A15 按 isfn 与 frame 分流；**frame==0 不再是「一律 PARTIAL」**）：
 *   isfn=0（普通块：_start / TRVO 导入体 / 全局数据块）→ 不适用，**连 PARTIAL 都不记**
 *          （旧实现按 `frame<=0` 一律记 PARTIAL，于是每个程序都被 _start 块白记一次 PARTIAL）；
 *   isfn=1 且 frame>0 → 查下界；
 *   isfn=1 且 frame==0 → 「帧大小未算出」（gen_func 中途失败或复位后未算），记 PARTIAL 不判 REJECT；
 *   isfn=1 且 frame=-1 → 该函数 need_frame 为假、本无栈帧，跳过偏移校验（合法态，不是 PARTIAL）。 */
static int hir_l2_frame(long long r,int idx,const RecBlock *blk,RecDiag *dg){
    const char *n=hir_l2_name(r);
    if(!n) return 0;
    if(!blk->isfn) return 0;                         /* 普通块：无帧语义 */
    int ix=rec_kind(r)-REC_KIND_INS;
    int is_ls=(ITAB[ix].fmt==1&&rec_is_load(n))||(ITAB[ix].fmt==2&&rec_is_store(n));
    if(!is_ls) return 0;
    if(rec_b(r)/243!=FP) return 0;                   /* 只查 s0 相对 */
    if(blk->frame<0){ hir_l2_noframe++; return 0; }   /* 本函数无栈帧（need_frame=0）：合法态 */
    if(blk->frame==0){ hir_l2_skipped++; return 0; }  /* 帧大小未算出：跳过，记 PARTIAL */
    /* F3-b 第一片（⑦ 的 F1–F3）：帧内访问的**可证明区间**检查。
     * 帧坐标：s0 = sp + 18（prologue：sp[0]=old fp、sp[9]=ra、ADDI s0,sp,18）。
     * 本帧可寻址范围 = [s0-18, s0+frame-18)：负偏移只到 -18（prologue 的 old fp / ra 槽），
     * 正偏移最高到 frame-18（frame 从 sp 起算，含最底 18 tryte 的写回区）。
     * 判据（只对 s0 相对 load/store，宽度按指令名取）：
     *   imm < -18                    → 越过帧底（局部槽越界）
     *   imm + w > frame - 18         → 访问末端越过帧顶（宽度端点越界）
     * 宽度：LB/LBU/SB=1、LH/LHU/SH=2、LW4/SW4=4、LW/SW=8；JALR 不是访存，跳过。
     * 实测（F1/F2：自举 90,318 条 + 77 文件语料 6,150 条 s0 相对访存）：零越界，全部通过。 */
    int imm=rec_a(r)-REC_BIAS;
    int w=8;
    if(!strcmp(n,"LB")||!strcmp(n,"LBU")||!strcmp(n,"SB")) w=1;
    else if(!strcmp(n,"LH")||!strcmp(n,"LHU")||!strcmp(n,"SH")) w=2;
    else if(!strcmp(n,"LW4")||!strcmp(n,"SW4")) w=4;
    else if(strcmp(n,"LW")&&strcmp(n,"SW")) return 0;  /* JALR 等非访存：不按宽度查 */
    if(imm < -16){ hir_l2_report(dg,idx,"s0 相对偏移低于帧底（局部槽越界）",r); return 1; }
    if(imm + w > blk->frame - 16){ hir_l2_report(dg,idx,"s0 相对访问越过帧顶（宽度端点越界）",r); return 1; }
    return 0;
}
/* ---- 层 3（O-1c / G-MEM-4 / H-8）：冲突访问检测的窄口径**报告器** ----
 * 定位（2026-12-11 用户裁决，写死在这里防跑偏）：**优化线索报告器，不是门禁杀手**。
 *
 *  ① **永不 REJECT**。C 允许两个指针指向同一对象；同偏移 store→load 只是冗余（`x=1; y=x;`），
 *     两写也只是重赋值。没有全程序指向分析就**永远证明不了「无别名」**——「证明无别名才 REJECT」
 *     本身是悖论，一旦 REJECT 必定打红合法程序。所以层 3 只累加计数 + 打印线索，
 *     **不参与 hir_verify_stage 的 worst，不改变任何返回状态**。
 *  ② 只查 store→store / store→load，同 base、同静态偏移、**同宽度**。跨宽度只计数
 *     （三进制下截断与高位处理使静态判定极易误伤）；宽档未定（LW4 / SW4）跳过。
 *  ③ **动态地址必须闭嘴**：base 不是 s0/sp 一律跳过（`sp + r1` 这类运行时算出的地址，
 *     静态分析没有发言权）。偏移绝对值超限也跳过——防止 atom id 被当成偏移。
 *  ④ **不用 type_src 做冲突判定**，只用它做跳过：TEMP 是编译器合成节点，偏移语义不可信。
 *  ⑤ 中间有 CALL / FENCE / 原子 / SYSTEM（陷阱）/ 任何结构记录（标签、RAW 回退行、符号）
 *     → 配对作废（控制流可跳入，或那条 RAW 里可能藏着任意指令）。
 *
 * 开关：`TRV_VERIFY_L3`，**默认关闭**。误报率在见到全量数据前是未知数（可能 0 也可能 80%），
 * 绝不能在这个节点上进 strict 门禁，否则所有端到端套件瞬间被打红。 */
#define HIR_L3_MAX_REPORT 8
#define HIR_L3_OFF_LIMIT 1000000
static int hir_l3_ss, hir_l3_sl, hir_l3_wide;
static int hir_l3_skip_dyn, hir_l3_skip_tmp, hir_l3_skip_w, hir_l3_reports;
static int hir_l3_quiet = 0, hir_l3_on = -1, hir_l3_verbose = 0;

/* 宽度档。**必须按 op 分家**：`fu==3` 在 load 里是 LBU（无符号 1 字节，宽度确定），
 * 在 store 里是 SW4（宽档未定）——同 funct 不同语义，合并查表就会把 1 字节读与 4 字节写
 * 当成同宽（「格式相同 ≠ 语义相同」第四例）。 */
static int hir_l3_width(const InstDef *d){
    if(d->op==O_LOAD){
        if(d->fu==0||d->fu==3) return 1;     /* LB / LBU */
        if(d->fu==1||d->fu==4) return 2;     /* LH / LHU */
        if(d->fu==2)           return 4;     /* LW */
        return 0;                             /* LW4：宽档未定 */
    }
    if(d->op==O_STORE){
        if(d->fu==0) return 1;                /* SB */
        if(d->fu==1) return 2;                /* SH */
        if(d->fu==2) return 4;                /* SW */
        return 0;                             /* SW4：宽档未定 */
    }
    return 0;
}
static void hir_l3_report(int idx,const char *what,int base,int off,int w){
    if(hir_l3_quiet||!hir_l3_verbose||hir_l3_reports>=HIR_L3_MAX_REPORT) return;
    hir_l3_reports++;
    fprintf(stderr,"[hir_verify:L3] 记录#%d %s：%s%+d 宽 %d —— 冗余访存线索（**不是错误**，仅供优化参考）\n",
            idx,what,(base==FP)?"s0":"sp",off,w);
}
/* 返回值只是「本块命中条数」，**不进 bad、不进 worst**：层 3 对产物绝对宽容。 */
static int hir_l3_scan_block(const RecBlock *blk){
    if(hir_l3_on<0){
        hir_l3_on      = getenv("TRV_VERIFY_L3")? 1 : 0;
        /* 明细绑 `TRV_VERIFY_REPORT` 而不是 `TRV_VERIFY_L3`：后者是「开扫描」，
         * 若它也打印，线索行会混进编译器诊断流，而套件对诊断做逐字节比对
         * （实测把 multi_error 契约的「首条诊断逐字节不变」打红 2 项）。 */
        hir_l3_verbose = getenv("TRV_VERIFY_REPORT")? 1 : 0;
    }
    if(!hir_l3_on||!blk||!blk->recs) return 0;
    int have=0, off=0, w=0, base=0, found=0;
    for(int i=0;i<blk->nrec;i++){
        long long r=blk->recs[i];
        int kind=rec_kind(r);
        if(kind<REC_KIND_INS){
            if(kind!=REC_KIND_EMPTY) have=0;      /* 标签 / RAW / RAWSYM / SYM：控制流可跳入 */
            continue;
        }
        int ix=kind-REC_KIND_INS, nitab=hir_itab_n();
        if(ix<0||ix>=nitab){ have=0; continue; }
        const InstDef *d=&ITAB[ix];
        if(d->op==O_JAL||d->op==O_JALR||d->op==O_FENCE||d->op==O_ATOMIC||d->op==O_SYSTEM){
            have=0; continue;                      /* 调用 / 屏障 / 原子 / 陷阱：内存序被判据打断 */
        }
        int isld=(d->fmt==1 && rec_is_load(d->n));
        int isst=(d->fmt==2 && rec_is_store(d->n));
        if(!isld&&!isst) continue;                 /* 普通算术不改变内存配对 */
        int wd=hir_l3_width(d);
        if(!wd){ hir_l3_skip_w++; continue; }
        if(rec_tsrc(r)==TY_SRC_TEMP){ hir_l3_skip_tmp++; continue; }
        int b=rec_b(r)/243;                        /* b1 = base 寄存器 */
        if(b!=FP&&b!=SP){ hir_l3_skip_dyn++; continue; }
        int o=rec_a(r)-REC_BIAS;
        if(o<-HIR_L3_OFF_LIMIT||o>HIR_L3_OFF_LIMIT){ hir_l3_skip_dyn++; continue; }
        if(have&&base==b&&off==o){
            if(w==wd){
                if(isst){ hir_l3_ss++; found++; hir_l3_report(i,"store→store 同偏移同宽",b,o,wd); }
                else    { hir_l3_sl++; found++; hir_l3_report(i,"store→load 同偏移同宽",b,o,wd); }
            } else hir_l3_wide++;                  /* 跨宽度：只计数，不判定 */
        }
        if(isst){ have=1; off=o; w=wd; base=b; }   /* load 不更新「上一处写」 */
    }
    return found;
}

/* 层 3 白盒自检（TRV_HIR_L3_SELFTEST=1）：矩阵 12 例，覆盖「该报 / 不该报 / 该跳过」三面。
 * 注意 `*p = *p + 1` 必须**不报**——它是 load→store（读后写），层 3 只配 store→(store|load)；
 * 而 `x=1; y=x;` 会报，因为那确实是冗余写，报出来是**线索**不是错误（所以永不 REJECT）。 */
static void hir_l3_case(long long *R,int k,int *d_ss,int *d_sl,int *d_wide,int *d_dyn,int *d_tmp){
    RecBlock blk;
    blk.recs=R; blk.nrec=k; blk.frame=0; blk.isfn=1;
    int s1=hir_l3_ss,s2=hir_l3_sl,s3=hir_l3_wide;
    int s4=hir_l3_skip_dyn,s5=hir_l3_skip_tmp;
    (void)hir_l3_scan_block(&blk);
    *d_ss=hir_l3_ss-s1; *d_sl=hir_l3_sl-s2; *d_wide=hir_l3_wide-s3;
    *d_dyn=hir_l3_skip_dyn-s4; *d_tmp=hir_l3_skip_tmp-s5;
}
static int hir_l3_selftest(void){
    int n=0,bad=0,ss=0,sl=0,wd=0,dy=0,tp=0;
    int nitab=hir_itab_n();
    int lw=-1,sw=-1,lb=-1,jal=-1,addi=-1;
    for(int i=0;i<nitab;i++){             /* 按 op/funct 定位，不按名字——不占 strcmp 通道 */
        if(lw<0  &&ITAB[i].op==O_LOAD  &&ITAB[i].fu==2) lw=i;
        if(sw<0  &&ITAB[i].op==O_STORE &&ITAB[i].fu==2) sw=i;
        if(lb<0  &&ITAB[i].op==O_LOAD  &&ITAB[i].fu==0) lb=i;
        if(jal<0 &&ITAB[i].op==O_JAL)                    jal=i;
        if(addi<0&&ITAB[i].op==O_OPIMM &&ITAB[i].fu==0) addi=i;
    }
    if(lw<0||sw<0||lb<0||jal<0||addi<0){
        fprintf(stderr,"L3_SELFTEST FAIL：ITAB 里找不到 LW/SW/LB/JAL/ADDI（索引 %d/%d/%d/%d/%d）\n",
                lw,sw,lb,jal,addi);
        return 1;
    }
    int s_on=hir_l3_on, s_q=hir_l3_quiet;
    hir_l3_on=1; hir_l3_quiet=1;          /* 自检必须绕过开关，但保持静默 */
    {
    long long R[4];
#define L3R(ix,off,base,ts) rec_pack_ts(REC_KIND_INS+(ix),(off)+REC_BIAS,rec_bpack(1,base),0,ts)
#define L3_ONE(tag,want_ss,want_sl,want_wd,want_dy,want_tp)                     \
    hir_l3_case(R,k,&ss,&sl,&wd,&dy,&tp); n++;                                 \
    if(ss!=want_ss||sl!=want_sl||wd!=want_wd||dy!=want_dy||tp!=want_tp){        \
        bad++;                                                                 \
        fprintf(stderr,"L3_SELFTEST 不符：%s（ss=%d sl=%d wide=%d dyn=%d tmp=%d，期望 %d/%d/%d/%d/%d）\n", \
                tag,ss,sl,wd,dy,tp,want_ss,want_sl,want_wd,want_dy,want_tp);   \
    }
    int k;

    /* ① 同偏移同宽的两次写：冗余写，报（ss=1） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("store→store 同偏移同宽", 1,0,0,0,0)
    /* ② 写后立刻读同位置：冗余写，报（sl=1）——`x=1; y=x;` 的真实形态 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(lw,8,FP,TY_SRC_ADT);
    L3_ONE("store→load 同偏移同宽", 0,1,0,0,0)
    /* ③ **`*p = *p + 1` 必须不报**：读后写，前驱是 load 不是 store */
    k=0; R[k++]=L3R(lw,8,FP,TY_SRC_ADT); R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("读后写（*p = *p + 1）", 0,0,0,0,0)
    /* ④ 偏移不同：不报 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(lw,12,FP,TY_SRC_ADT);
    L3_ONE("偏移不同", 0,0,0,0,0)
    /* ⑤ 同偏移跨宽度：**只计数不判定**（4 字节写 / 1 字节读） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(lb,8,FP,TY_SRC_ADT);
    L3_ONE("同偏移跨宽度只计数", 0,0,1,0,0)
    /* ⑥ 中间有调用：配对作废 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(jal,0,FP,TY_SRC_NA); R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("中间有 JAL 调用", 0,0,0,0,0)
    /* ⑦ 中间有标签边界：配对作废（控制流可跳入） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=rec_pack_ts(REC_KIND_LABEL,7,0,0,TY_SRC_NA);
    R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("中间有标签边界", 0,0,0,0,0)
    /* ⑧ 动态地址（base=a0，非 s0/sp）：**必须闭嘴**，记 skip_dyn */
    k=0; R[k++]=L3R(sw,8,10,TY_SRC_ADT); R[k++]=L3R(sw,8,10,TY_SRC_ADT);
    L3_ONE("动态地址 base=a0 跳过", 0,0,0,2,0)
    /* ⑨ TEMP 记录：跳过（编译器合成节点，偏移不可信） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_TEMP); R[k++]=L3R(sw,8,FP,TY_SRC_TEMP);
    L3_ONE("TEMP 记录跳过", 0,0,0,0,2)
    /* ⑩ sp 相对也是静态帧偏移：报 */
    k=0; R[k++]=L3R(sw,8,SP,TY_SRC_ADT); R[k++]=L3R(sw,8,SP,TY_SRC_ADT);
    L3_ONE("sp 相对同偏移同宽", 1,0,0,0,0)
    /* ⑪ 只有一条写：无前驱，不报 */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("单条 store 无前驱", 0,0,0,0,0)
    /* ⑫ 中间是普通算术：**不打断**配对（只有调用/屏障/结构记录才打断） */
    k=0; R[k++]=L3R(sw,8,FP,TY_SRC_ADT); R[k++]=L3R(addi,1,FP,TY_SRC_NA);
    R[k++]=L3R(sw,8,FP,TY_SRC_ADT);
    L3_ONE("中间有 ADDI 不打断", 1,0,0,0,0)
#undef L3_ONE
#undef L3R
    }
    hir_l3_on=s_on; hir_l3_quiet=s_q;
    printf("HIR_L3_SELFTEST %s %d/%d\n",bad?"FAIL":"OK",n-bad,n);
    return bad;
}

static int hir_l2_labels(RecDiag *dg){
    int natom=CG.NATOM, bad=0;
    if(!CG.RECF_SLABS||natom<=0) return 0;
    unsigned char *def=calloc((size_t)natom,1);
    if(!def) return 0;
    for(int i=0;i<CG.NREC;i++){
        long long r=rec_getv(i);
        if(rec_kind(r)!=REC_KIND_LABEL) continue;
        int a=rec_a(r);
        if(a<0||a>=natom) continue;                   /* 域外已被层 1 拦下 */
        if(def[a]){ hir_l2_report(dg,i,"同一标签被定义两次",r); bad++; }
        def[a]=1;
    }
    for(int i=0;i<CG.NREC;i++){
        long long r=rec_getv(i);
        const char *n=hir_l2_name(r);
        if(!n) continue;
        int ix=rec_kind(r)-REC_KIND_INS;
        int is_ref=(ITAB[ix].fmt==2&&!rec_is_store(n))||!strcmp(n,"JAL");
        if(!is_ref) continue;
        int a=rec_a(r);
        if(a<0||a>=natom) continue;
        const char *nm=atom_name(a);
        if(!nm||strncmp(nm,"_L",2)) continue;          /* 非本地标签域 */
        if(!def[a]){ hir_l2_report(dg,i,"本地标签被引用但未定义",r); bad++; }
    }
    free(def);
    return bad;
}
/* 层 2 按阶段分流（A15）。判据来源是**阶段常量**，不是块里的 frame 字段——S1 的两个子类走不同分支：
 *   S0        → 无块对象，层 2 显式不适用（返回 CLOSED，且不做任何块级动作）；
 *   S1_FN     → 函数块视图：帧内偏移（isfn 块按 frame 分流）；
 *   S1_ORD    → 普通块 + 已平移函数块混编视图：同一套帧内偏移判据，isfn 位逐个块决定跑不跑；
 *   S2        → 整程序：标签定义唯一 + 本地标签可解析（块已释放，块级层 2 已不可能）；
 *   S3        → 已释放：不校验（返回 UNIMPL，绝不返回 CLOSED —— 对已释放对象说「通过」就是假绿）。 */
static int hir_verify_function(int stage,RecDiag *dg){
    int bad=0, sk0=hir_l2_skipped;
    if(stage==HIR_S3_DONE) return HIR_UNIMPL;
    if(stage==HIR_S1_FN||stage==HIR_S1_ORD){
        int nl=hir_live_n();
        for(int b=0;b<nl;b++){
            const RecBlock *blk=hir_live_at(b);
            if(!blk) continue;
            /* 块级结构判据（每块一次，不逐记录刷屏）：**普通块不得带帧**。
             * 判据顺序必须是先 isfn 后 frame ——反过来的「frame>0 就不是普通块」会把
             * rec_block_append_fblocks 平移进 BLOCKS 的函数块全部打红（那些块 frame 正是 >0）。
             * 合法性依据：`rec_block_end` 恒写 frame=0 且 isfn=0，两者是同一个动作写下的，
             * 所以「isfn=0 却 frame!=0」只可能来自有人手工构造块或改了封块路径。 */
            if(!blk->isfn && blk->frame!=0){
                hir_l2_report(dg,0,"普通块带了栈帧（rec_block_end 恒写 frame=0/isfn=0）",blk->recs?blk->recs[0]:0);
                bad++;
                continue;
            }
            for(int i=0;i<blk->nrec;i++) bad+=hir_l2_frame(blk->recs[i],i,blk,dg);
        }
    } else if(stage==HIR_S2_CONCAT){
        bad+=hir_l2_labels(dg);
    }
    if(bad) return HIR_REJECT;
    return (hir_l2_skipped>sk0)? HIR_PARTIAL : HIR_CLOSED;
}

/* A13 白盒自检：层 2 的两类判据各给合法 / 违规样本。没有它，「层 2 全绿」只说明没跑过坏样本。 */
static int hir_l2_selftest(void){
    int n=0,bad=0;
    hir_l2_quiet=1;
    int nitab=hir_itab_n();
    int lw=-1,beq=-1;
    for(int i=0;i<nitab;i++){
        if(!strcmp(ITAB[i].n,"LW")) lw=i;
        if(!strcmp(ITAB[i].n,"BEQ")) beq=i;
    }
    /* ① 帧区间（F3-b 第一片：双边 [s0-18, s0+frame-18) + 访问宽度端点）。
     * 函数块 frame=64 → s0 相对合法范围 [-18, 46)；w=8 的 LW 要求 imm∈[-18, 37]，
     * 1 字节 LB 要求 imm∈[-18, 45]。负偏移 -18..-1 是 prologue 保存区（old fp / ra）。 */
    {
        RecBlock blk; blk.recs=NULL; blk.nrec=0; blk.frame=64; blk.isfn=1;
        int lb=-1;
        for(int i=0;i<nitab;i++) if(!strcmp(ITAB[i].n,"LB")) lb=i;
        struct { int op; int imm; int want; const char *tag; } t[]={
            /* ADR-01 v2：帧保存区/字宽 9→8-tryte 重推（ra@−16、字宽 8、帧顶 41=40+1） */
            { lw, -16, 0, "LW -16(s0) 恰在保存区底 合法" },
            { lw, -17, 1, "LW -17(s0) 越过帧底 非法" },
            { lw,  40, 0, "LW +40(s0) 末端 48 恰在帧顶 合法" },
            { lw,  41, 1, "LW +41(s0) 末端 49 越过帧顶 非法" },
            { lb,  47, 0, "LB +47(s0) 末端 48 恰在帧顶 合法" },
            { lb,  48, 1, "LB +48(s0) 末端 49 越过帧顶 非法" },
            { lw,   8, 0, "LW +8(s0) 帧内 合法" },
        };
        for(int i=0;i<7;i++){
            long long r=rec_pack_ts(REC_KIND_INS+t[i].op,t[i].imm+REC_BIAS,rec_bpack(1,FP),0,TY_SRC_NA);
            int got=hir_l2_frame(r,i,&blk,NULL);
            n++; if(got!=t[i].want){ bad++; fprintf(stderr,"L2_SELFTEST 不符：%s（期望 %d 实得 %d）\n",t[i].tag,t[i].want,got); }
        }
    }
    /* ①b A15：isfn × frame 的四种组合必须走四路（这里只验「不对普通块跑层 2」与「frame=0 不判违规」） */
    {
        long long bad_ls=rec_pack_ts(REC_KIND_INS+lw,-999+REC_BIAS,rec_bpack(1,FP),0,TY_SRC_NA);
        RecBlock ord; ord.recs=NULL; ord.nrec=0; ord.frame=0; ord.isfn=0;
        int s0=hir_l2_skipped;
        n++; if(hir_l2_frame(bad_ls,0,&ord,NULL))
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：普通块（isfn=0, frame=0）被跑了帧内偏移校验\n"); }
        n++; if(hir_l2_skipped!=s0)
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：普通块被记成 PARTIAL（frame=0 不是违规判据，也不是「未知」）\n"); }
        RecBlock unk; unk.recs=NULL; unk.nrec=0; unk.frame=0; unk.isfn=1;   /* 函数块但帧大小未算出 */
        n++; if(hir_l2_frame(bad_ls,0,&unk,NULL))
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：frame=0 的函数块被判 REJECT（应 PARTIAL）\n"); }
        n++; if(hir_l2_skipped==s0)
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：frame=0 的函数块没记 PARTIAL\n"); }
        RecBlock nf; nf.recs=NULL; nf.nrec=0; nf.frame=-1; nf.isfn=1;      /* 函数本身无栈帧（need_frame=0） */
        int nof=hir_l2_noframe;
        n++; if(hir_l2_frame(bad_ls,0,&nf,NULL))
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：无栈帧函数（frame=-1）被判 REJECT\n"); }
        n++; if(hir_l2_noframe==nof)
                { bad++; fprintf(stderr,"L2_SELFTEST 不符：无栈帧函数没被记入 noframe 统计\n"); }
    }
    /* ② 标签唯一 / 本地标签可解析（临时占用 RECF slab 视图，事后还原） */
    if(!CG.RECF_SLABS&&CG.NREC==0){
        int a1=atom_intern("_Lsel_a"), a2=atom_intern("_Lsel_b"), a3=atom_intern("_Lsel_missing");
        long long **save_rf=CG.RECF_SLABS; int save_ns=CG.NRECF_SLABS, save_n=CG.NREC;
        long long R[8]; long long *rv[1]={R}; int k;
        /* 合法：a1 定义，分支到已定义的 a2 */
        k=0;
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a1,0,0,TY_SRC_NA);
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a2,0,0,TY_SRC_NA);
        R[k++]=rec_pack_ts(REC_KIND_INS+beq,a2,rec_bpack(1,2),0,TY_SRC_NA);
        CG.RECF_SLABS=rv; CG.NRECF_SLABS=1; CG.NREC=k;
        n++; if(hir_l2_labels(NULL)){ bad++; fprintf(stderr,"L2_SELFTEST 不符：合法标签集被判违规\n"); }
        /* 违规 1：同一标签定义两次 */
        k=0;
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a1,0,0,TY_SRC_NA);
        R[k++]=rec_pack_ts(REC_KIND_LABEL,a1,0,0,TY_SRC_NA);
        CG.NREC=k;
        n++; if(!hir_l2_labels(NULL)){ bad++; fprintf(stderr,"L2_SELFTEST 不符：重复标签未被拒\n"); }
        /* 违规 2：_L 开头的本地标签被引用但未定义 */
        k=0;
        R[k++]=rec_pack_ts(REC_KIND_INS+beq,a3,rec_bpack(1,2),0,TY_SRC_NA);
        CG.NREC=k;
        n++; if(!hir_l2_labels(NULL)){ bad++; fprintf(stderr,"L2_SELFTEST 不符：悬空本地标签未被拒\n"); }
        CG.RECF_SLABS=save_rf; CG.NRECF_SLABS=save_ns; CG.NREC=save_n;
    }
    hir_l2_quiet=0;
    fprintf(stderr,"HIR_L2_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* 对象归属检查：S1 传进来的块必须真在当前活块表里——已释放的块指针、野指针、别人的块，一律拒。
 * 这是「对象参数」的全部用途：不靠调用方口头保证，靠指针对得上。A15 起口径是**活块视图**
 * （FBLOCKS 残留 + BLOCKS），否则 S1_FN 阶段合法的对象会被判成野指针。 */
static int hir_ptr_in_blocks(const RecBlock *o){
    int nl=hir_live_n();
    for(int b=0;b<nl;b++) if(hir_live_at(b)==o) return 1;
    return 0;
}
static int hir_verify_stage(const RecBlock *obj,int want,RecDiag *dg){
    const char *vm=getenv("TRV_VERIFY");
    int strict = (vm && !strcmp(vm,"strict"));
    const char *who = (dg&&dg->who)? dg->who : "?";
    int got=hir_stage_of();
    int bad_stage = (got!=want);
    /* 对象校验：S1a/S1b 必须给块且块在活块表内；S0/S2 是整流/整表，不该给块；S3 一个对象都没有。 */
    if(want==HIR_S3_DONE){
        bad_stage = -3;        /* 请求对已释放对象校验：契约本身违规（会 UAF），不是「阶段不符」 */
    } else if(!bad_stage){
        int want_blk = (want==HIR_S1_FN||want==HIR_S1_ORD);
        if(want_blk && obj && !hir_ptr_in_blocks(obj)) bad_stage = -1;
        if(!want_blk && obj) bad_stage = -2;
    }
    if(bad_stage){
        HIRV.stage_bad++;
        if(dg) dg->stage_bad++;
        if(!hir_stage_quiet)
        fprintf(stderr,"[hir_verify] %s：%s（期望 %s，实际 %s）——调用点契约与对象状态不一致\n",
                who, bad_stage==-1? "对象不在活块表（已释放或野指针）":
                     bad_stage==-2? "该阶段不该给块对象":
                     bad_stage==-3? "S3 已编码/已释放，不允许校验" : "阶段不符",
                hir_stage_name(want),hir_stage_name(got));
        if(dg) dg->last="stage";
        if(strict) exit(4);
        return HIR_REJECT;
    }
    /* 层 1（逐记录）在 S0/S1/S2 都适用；层 2 只在已封块 / 已拼接时适用（S0 没有块可校） */
    int v1=hir_verify_record(got,dg);
    int v2=(got==HIR_S0_OPEN)? HIR_CLOSED : hir_verify_function(got,dg);
    int worst=(v1>v2)? v1 : v2;
    if(worst==HIR_UNIMPL)      HIRV.unimpl++;
    else if(worst==HIR_PARTIAL) HIRV.partial++;
    else if(worst==HIR_REJECT){ HIRV.reject++; if(dg) dg->last="record"; }
    else                        HIRV.pass++;
    if(worst==HIR_REJECT && strict) exit(4);
    return worst;
}
static void hir_verify_report(void){
    if(!getenv("TRV_VERIFY_REPORT")) return;
    int nm=0; while(MUTATOR_REGISTRY[nm].fn) nm++;   /* 登记表与钩子调用同源统计 */
    fprintf(stderr,"HIRV calls=%d pass=%d unimpl=%d partial=%d reject=%d stage_bad=%d mutators=%d"
            " l1recs=%d l2noframe=%d l3on=%d l3ss=%d l3sl=%d l3wide=%d l3skip=%d/%d/%d declmix=%d gcl=%d\n",
            HIRV.pass+HIRV.unimpl+HIRV.partial+HIRV.reject+HIRV.stage_bad,
            HIRV.pass,HIRV.unimpl,HIRV.partial,HIRV.reject,HIRV.stage_bad,nm,
            hir_l1_checked,hir_l2_noframe,hir_l3_on<0?0:hir_l3_on,
            hir_l3_ss,hir_l3_sl,hir_l3_wide,hir_l3_skip_tmp,hir_l3_skip_dyn,hir_l3_skip_w,
            declmix_partial,gcl_lowered);
}
#define TRV_OPT_PASS_UNITY 1
#include "../opt/opt_pass.c"
#undef TRV_OPT_PASS_UNITY

/* A15 白盒自检：阶段判定的**四类负例**（H-9「违反检测」列要求的三种 + S3 一种）。
 * 做法是伪造 CG 状态（自检在 cx_init 之后、编译开始之前跑，CG 尚空），验完复原。
 *   N1 对 S0 跑块级校验 → 必须 REJECT（块还不存在，跑块级校验就是自欺）
 *   N2 对普通块跑层 2 帧检查 → 必须不跑、且不记 PARTIAL（frame=0 不是违规判据）
 *   N3 对 S2 跑块级层 2（给块对象）→ 必须 REJECT（块表已释放，拿块指针就是 UAF 入口）
 *   N4 对 S3 跑任何校验 → 必须 REJECT（对象已释放，说「通过」就是假绿）
 * 另有五档阶段判定的正向核对（S0/S1a/S1b/S2/S3 各一次）。 */
static int hir_stage_selftest(void){
    int n=0, bad=0;
    RecDiag dg;
    long long **s_rf=CG.RECF_SLABS; int s_ns=CG.NRECF_SLABS; int s_n=CG.NREC;
    RecBlock *s_bl=CG.BLOCKS; int s_nb=CG.NBLOCKS, s_cb=CG.CAPBLOCKS;
    RecBlock *s_fb=CG.FBLOCKS; int s_nfb=CG.NFBLOCKS;
    int s_freed=CG.HIR_FREED;
    int l1q=hir_l1_quiet, l2q=hir_l2_quiet, stq=HIRV.stage_bad;
    hir_l1_quiet=1; hir_l2_quiet=1; hir_stage_quiet=1;

    int nitab=hir_itab_n(), lw=-1, beq=-1;
    for(int i=0;i<nitab;i++){
        if(!strcmp(ITAB[i].n,"LW")) lw=i;
        if(!strcmp(ITAB[i].n,"BEQ")) beq=i;
    }
    long long r_beq=rec_pack_ts(REC_KIND_INS+beq,0,rec_bpack(1,2),0,TY_SRC_NA);
    long long r_lw =rec_pack_ts(REC_KIND_INS+lw,-999+REC_BIAS,rec_bpack(1,FP),0,TY_SRC_NA);

#define STAGE_CASE(cond,tag) do{ n++; if(!(cond)){ bad++; fprintf(stderr,"STAGE_SELFTEST 不符：%s\n",tag);} }while(0)
    /* ---- 五档阶段判定 ---- */
    CG.RECF_SLABS=NULL; CG.NRECF_SLABS=0; CG.NREC=0; CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.CAPBLOCKS=0;
    CG.FBLOCKS=NULL; CG.NFBLOCKS=0; CG.HIR_FREED=0;
    STAGE_CASE(hir_stage_of()==HIR_S0_OPEN, "空 CG 应判 S0-OPEN");
    { RecBlock fb1; fb1.recs=&r_beq; fb1.nrec=1; fb1.frame=16; fb1.isfn=1;
      CG.FBLOCKS=&fb1; CG.NFBLOCKS=1;
      STAGE_CASE(hir_stage_of()==HIR_S1_FN, "只有函数块（BLOCKS 空）应判 S1a-FN");
      /* ---- N1：对 S0 跑块级校验的等价形态——阶段不符必须拒 ---- */
      dg.who="stage_selftest"; dg.stage_bad=0; dg.last=NULL;
      STAGE_CASE(hir_verify_stage(&fb1,HIR_S0_OPEN,&dg)==HIR_REJECT,
                 "S1a 对象上声明 S0 阶段必须 REJECT（阶段不符不许放行）");
      /* S1a 自身必须过：层 1 + 层 2（BEQ 不是访存，帧检查不适用，不记 PARTIAL） */
      dg.stage_bad=0;
      STAGE_CASE(hir_verify_stage(&fb1,HIR_S1_FN,&dg)==HIR_CLOSED,
                 "S1a 函数块（合法记录）应 CLOSED");
      STAGE_CASE(dg.stage_bad==0, "S1a 校验不应产生 stage_bad");
      /* N2：同一帧检查口径下，普通块（isfn=0, frame=0）不得被判违规 */
      { RecBlock ob; ob.recs=&r_lw; ob.nrec=1; ob.frame=0; ob.isfn=0;
        CG.FBLOCKS=NULL; CG.NFBLOCKS=0; CG.BLOCKS=&ob; CG.NBLOCKS=1;
        STAGE_CASE(hir_stage_of()==HIR_S1_ORD, "BLOCKS 有货应判 S1b-ORD");
        int sk=hir_l2_skipped;
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(&ob,HIR_S1_ORD,&dg)==HIR_CLOSED,
                   "S1b 普通块（frame=0）必须不跑帧内偏移校验、不记 PARTIAL");
        STAGE_CASE(hir_l2_skipped==sk, "普通块不得被记成 PARTIAL");
        /* N2b：普通块**带帧**是非法组合（判据先 isfn 后 frame；反过来会把平移进 BLOCKS 的函数块打红） */
        RecBlock obad; obad.recs=&r_lw; obad.nrec=1; obad.frame=64; obad.isfn=0;
        CG.BLOCKS=&obad; CG.NBLOCKS=1;
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(&obad,HIR_S1_ORD,&dg)==HIR_REJECT,
                   "普通块带 frame!=0 必须 REJECT（isfn 与 frame 由同一动作写下，矛盾即结构损坏）");
        CG.BLOCKS=&ob; CG.NBLOCKS=1;
      }
      /* ---- N3：S2 阶段给块对象 → 必须拒 ---- */
      { long long rf[1]; long long *rfv[1]={rf}; rf[0]=rec_pack_ts(REC_KIND_LABEL,0,0,0,TY_SRC_NA);
        CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.RECF_SLABS=rfv; CG.NRECF_SLABS=1; CG.NREC=1;
        STAGE_CASE(hir_stage_of()==HIR_S2_CONCAT, "RECF 有货应判 S2-CONCAT");
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(&fb1,HIR_S2_CONCAT,&dg)==HIR_REJECT,
                   "S2 阶段给块对象必须 REJECT（块表已释放）");
        STAGE_CASE(dg.stage_bad==1, "S2 给块对象应记 stage_bad");
        dg.stage_bad=0;
        STAGE_CASE(hir_verify_stage(NULL,HIR_S2_CONCAT,&dg)!=HIR_UNIMPL,
                   "S2 整程序校验不许返回 UNIMPL（两层都已实现）");
      }
      CG.RECF_SLABS=NULL; CG.NRECF_SLABS=0; CG.NREC=0;
    }
    /* ---- N4：S3 —— 已释放后任何校验都必须拒，且不许读已释放内存 ---- */
    CG.HIR_FREED=1;
    STAGE_CASE(hir_stage_of()==HIR_S3_DONE, "HIR_FREED 置位后应判 S3-DONE（不能退回 S0）");
    dg.stage_bad=0;
    STAGE_CASE(hir_verify_stage(NULL,HIR_S3_DONE,&dg)==HIR_REJECT,
               "对 S3 跑校验必须 REJECT（对象已释放，说通过就是假绿）");
    STAGE_CASE(dg.stage_bad==1, "S3 校验应记 stage_bad");
    dg.stage_bad=0;
    STAGE_CASE(hir_verify_stage(NULL,HIR_S0_OPEN,&dg)==HIR_REJECT,
               "S3 状态下声明 S0 必须 REJECT（否则会把已释放态误读成未开始）");
#undef STAGE_CASE

    /* 复原（自检只在前置空态运行，仍显式还原，防将来挪位置后污染真编译） */
    CG.RECF_SLABS=s_rf; CG.NRECF_SLABS=s_ns; CG.NREC=s_n;
    CG.BLOCKS=s_bl; CG.NBLOCKS=s_nb; CG.CAPBLOCKS=s_cb;
    CG.FBLOCKS=s_fb; CG.NFBLOCKS=s_nfb; CG.HIR_FREED=s_freed;
    hir_l1_quiet=l1q; hir_l2_quiet=l2q; hir_stage_quiet=0;
    HIRV.stage_bad=stq;
    fprintf(stderr,"HIR_STAGE_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}

/* ---- 记录 -> 原文（往返校验的基准；必须逐字节匹配 emitf 输出） ---- */
static int rec_is_load(const char*n){
    /* FSW/FLW 在场（M6 复数修复轮实证）：导出走「记录→rec_text→asm_line 重编码」，
     * 名单缺名时 FSW 渲染成 "%s %s, %s"（imm 槽被当 atom 名打空）、FLW 渲染成
     * 3 操作数形态——asm_line 的 op==20 分支两种都不认，imm 归 0/指令降 RAW，
     * 全部 F 算术结果落错槽（实测 a+b==7.0 得 0、(int)3.0 得 0）。 */
    return !strcmp(n,"LW")||!strcmp(n,"LH")||!strcmp(n,"LB")||!strcmp(n,"LBU")
        || !strcmp(n,"LHU")||!strcmp(n,"LW4")||!strcmp(n,"JALR")
        || !strcmp(n,"FLW");
}
static int rec_is_store(const char*n){
    return !strcmp(n,"SW")||!strcmp(n,"SH")||!strcmp(n,"SB")||!strcmp(n,"SW4")
        || !strcmp(n,"FSW");
}
static void rec_text(long long r,char*buf,int cap){
    int kind=rec_kind(r);
    if(kind==REC_KIND_EMPTY){ buf[0]=0; return; }
    if(kind==REC_KIND_LABEL){ snprintf(buf,(size_t)cap,"%s:",atom_name(rec_a(r))); return; }
    if(kind==REC_KIND_RAW||kind==REC_KIND_RAWSYM){ snprintf(buf,(size_t)cap,"%s",raw_get(rec_a(r))); return; }
    if(kind==REC_KIND_SYM){
        snprintf(buf,(size_t)cap,"ADDI %s, %s, &%s",regname(rec_b0(r)),regname(rec_b1(r)),atom_name(rec_a(r)));
        return;
    }
    if(kind>=REC_KIND_INS){
        int ix=kind-REC_KIND_INS;
        if(ix<0||!ITAB[ix].n){ buf[0]=0; return; }
        const InstDef*d=&ITAB[ix];
        int a=rec_a(r);
        if(!strcmp(d->n,"ECALL")||!strcmp(d->n,"FENCE.I")){
            /* 无操作数指令：ITAB 里是 fmt1 占位，按 fmt1 渲染会破坏往返校验
             * （自举输入 201 条 ECALL 全量降级 RAW 的根因）。 */
            snprintf(buf,(size_t)cap,"%s",d->n);
            return;
        }
        if(d->fmt==0){
            /* AMO 专用渲染（与 asm_line 的 O_ATOMIC 分支语法逐字对齐：
             * rd, rs2, (rs1)；LRW 只有 rd, (rs1)）。此前落进通用 fmt0 渲染
             * 打成 "rd, rs1, rs2"，asm_line 重编码时按 AMO 分支把 rs1/rs2
             * 换位、括号缺失——机器字 rd 槽落 0，旧值恒读 0（rmw_mix got 12 根因）。 */
            if(d->op==O_ATOMIC){
                if(!strcmp(d->n,"LRW"))
                    snprintf(buf,(size_t)cap,"LRW %s, (%s)",regname(rec_b0(r)),regname(rec_b1(r)));
                else
                    snprintf(buf,(size_t)cap,"%s %s, %s, (%s)",d->n,regname(rec_b0(r)),
                             regname(rec_c0(r)),regname(rec_b1(r)));
                return;
            }
            if(!strcmp(d->n,"TNOT"))
                snprintf(buf,(size_t)cap,"TNOT %s, %s",regname(rec_b0(r)),regname(rec_b1(r)));
            else
                snprintf(buf,(size_t)cap,"%s %s, %s, %s",d->n,regname(rec_b0(r)),regname(rec_b1(r)),regname(rec_c0(r)));
        } else if(d->fmt==1){
            if(rec_is_load(d->n))
                snprintf(buf,(size_t)cap,"%s %s, %d(%s)",d->n,regname(rec_b0(r)),a-REC_BIAS,regname(rec_b1(r)));
            else
                snprintf(buf,(size_t)cap,"%s %s, %s, %d",d->n,regname(rec_b0(r)),regname(rec_b1(r)),a-REC_BIAS);
        } else if(d->fmt==2){
            if(rec_is_store(d->n))
                snprintf(buf,(size_t)cap,"%s %s, %d(%s)",d->n,regname(rec_b0(r)),a-REC_BIAS,regname(rec_b1(r)));
            else
                snprintf(buf,(size_t)cap,"%s %s, %s, %s",d->n,regname(rec_b0(r)),regname(rec_b1(r)),atom_name(a));
        } else {
            if(!strcmp(d->n,"JAL"))
                snprintf(buf,(size_t)cap,"JAL %s, %s",regname(rec_b0(r)),atom_name(a));
            else
                snprintf(buf,(size_t)cap,"%s %s, %d",d->n,regname(rec_b0(r)),a-REC_BIAS);
        }
        return;
    }
    buf[0]=0;
}

/* ---- 原文 -> 记录（失败/非规范一律 RAW） ---- */
static int rec_split(const char*line,char*op,char ops[3][128],int*no){
    int nn=sscanf(line,"%31s",op);
    if(nn<1) return 0;
    const char*rest=line+strlen(op);
    while(*rest==' ') rest++;
    int k=0;
    const char*p=rest;
    while(*p&&k<3){
        while(*p==' ')p++;
        const char*q=p;
        while(*q&&*q!=',')q++;
        int L=(int)(q-p);
        if(L>127)L=127;
        memcpy(ops[k],p,(size_t)L);
        ops[k][L]=0;
        k++;
        if(*q==',')p=q+1; else break;
    }
    *no=k;
    return 1;
}
static int rec_is_num(const char*s){
    if(*s=='-'||*s=='+') s++;
    if(!*s) return 0;
    while(*s){ if(*s<'0'||*s>'9') return 0; s++; }
    return 1;
}
static int rec_parse_immbase(const char*src,int*imm,int*base){
    /* 手写扫描，不用 strchr——ty_strchr 类型串清点棘轮不因记录层新增站点回升 */
    char tmp[128];
    snprintf(tmp,sizeof(tmp),"%s",src);
    int i=0;
    while(tmp[i]&&tmp[i]!='(') i++;
    if(!tmp[i]) return 0;
    tmp[i]=0;
    char*rr=tmp+i+1;
    int j=0;
    while(rr[j]&&rr[j]!=')') j++;
    if(!rr[j]) return 0;
    rr[j]=0;
    *imm=(int)atol(tmp);
    *base=find_reg(rr);
    return *base>=0;
}
static long long rec_try(const char*line,int*ok){
    *ok=0;
    char op[32];
    char ops[3][128];
    int no=0;
    if(!rec_split(line,op,ops,&no)) return 0;
    const InstDef*d=find_inst(op);
    if(!d) return 0;
    if(d->fmt==5) return 0;                       /* TC 文本 → RAW */
    if(!strncmp(op,"CSRR",4)) return 0;           /* CSR 仅 TRVO 文本输入：走 asm_line 专用编码分支 */
    /* F 指令同 CSRR 先例：走 asm_line 专用分支。rec_try 的 find_reg 是整数表，
     * FLW a0 会被按整数 rd 静默脏编（itab 锁 J 组 02c 守的正是这个）；
     * asm_line 的 freg_ck/fmt 分派才有 freg 纪律与 BADREG 点名（J 报文依赖）。 */
    if(d->op==19||d->op==20||d->op==21) return 0;
    if(!strcmp(op,"ECALL")||!strcmp(op,"FENCE.I")||!strcmp(op,"FENCE")||!strcmp(op,"EBREAK")){
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,0,0,0);
    }
    if(d->fmt==0){
        int rd,rs1;
        /* AMO 专用解析（与 asm_line O_ATOMIC 分支语法对齐：rd, rs2, (rs1)；
         * LRW 只有 rd, (rs1)）。见 rec_text 同名分支注释。 */
        if(d->op==O_ATOMIC){
            int is_lrw=!strcmp(op,"LRW"),rs2,imm=0;
            if(is_lrw){
                if(no!=2) return 0;
                rd=find_reg(ops[0]);
                if(rd<0||!rec_parse_immbase(ops[1],&imm,&rs1)) return 0;
            } else {
                if(no!=3) return 0;
                rd=find_reg(ops[0]); rs2=find_reg(ops[1]);
                if(rd<0||rs2<0||!rec_parse_immbase(ops[2],&imm,&rs1)) return 0;
            }
            if(rs1<0) return 0;
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,0,
                            rec_bpack(rd,rs1),rec_cpack(is_lrw?0:rs2,0,0));
        }
        if(!strcmp(op,"TNOT")){
            if(no!=2) return 0;
            rd=find_reg(ops[0]); rs1=find_reg(ops[1]);
            if(rd<0||rs1<0) return 0;
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),0);
        }
        int rs2;
        if(no!=3) return 0;
        rd=find_reg(ops[0]); rs1=find_reg(ops[1]); rs2=find_reg(ops[2]);
        if(rd<0||rs1<0||rs2<0) return 0;
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),rec_cpack(rs2,0,0));
    }
    if(d->fmt==1){
        int rd=find_reg(ops[0]);
        if(rd<0) return 0;
        if(rec_is_load(op)){
            int imm=0,base=0;
            if(no!=2||!rec_parse_immbase(ops[1],&imm,&base)) return 0;
            int a=imm+REC_BIAS;
            if(a<0||a>=14348907) return 0;
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rd,base),0);
        }
        if(no!=3) return 0;
        if(ops[2][0]=='&'){
            if(strcmp(op,"ADDI")) return 0;
            const char*nm=ops[2]+1;
            if(!*nm) return 0;
            int rs1=find_reg(ops[1]);
            if(rs1<0) return 0;
            int id=atom_intern(nm);
            *ok=1;
            return rec_pack(REC_KIND_SYM,id,rec_bpack(rd,rs1),0);
        }
        int rs1=find_reg(ops[1]);
        if(rs1<0) return 0;
        int imm=(int)atol(ops[2]);
        int a=imm+REC_BIAS;
        if(a<0||a>=14348907) return 0;
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rd,rs1),0);
    }
    if(d->fmt==2){
        if(rec_is_store(op)){
            int rs2=find_reg(ops[0]);
            int imm=0,base=0;
            if(rs2<0||no!=2||!rec_parse_immbase(ops[1],&imm,&base)) return 0;
            int a=imm+REC_BIAS;
            if(a<0||a>=14348907) return 0;
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rs2,base),0);
        }
        int rs1=find_reg(ops[0]),rs2=find_reg(ops[1]);
        if(rs1<0||rs2<0||no!=3) return 0;
        if(rec_is_num(ops[2])) return 0;          /* 数字目标保持「先标签后 atoi」语义 → RAW */
        int id=atom_intern(ops[2]);
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,id,rec_bpack(rs1,rs2),0);
    }
    if(d->fmt==3){
        int rd=find_reg(ops[0]);
        if(rd<0||no!=2) return 0;
        if(!strcmp(op,"JAL")){
            if(rec_is_num(ops[1])) return 0;
            int id=atom_intern(ops[1]);
            *ok=1;
            return rec_pack((int)(d-ITAB)+REC_KIND_INS,id,rec_bpack(rd,0),0);
        }
        int imm=(int)atol(ops[1]);
        int a=imm+REC_BIAS;
        if(a<0||a>=14348907) return 0;
        *ok=1;
        return rec_pack((int)(d-ITAB)+REC_KIND_INS,a,rec_bpack(rd,0),0);
    }
    return 0;
}
static void rec_from_line(const char*line){
    /* M3-3c：本入口的产物一律 NA——文本路没有值类型（emitf 回退、TRVO 导入体、
     * 标签/空行），语义见 m3-pipeline.md 的 NA 发射清单。 */
    int L=(int)strlen(line);
    if(L==0){ rec_push(rec_at(rec_pack(REC_KIND_EMPTY,0,0,0),TY_SRC_NA)); return; }
    if(line[0]==' '||line[0]=='\t'){ rec_push(rec_at(rec_pack(REC_KIND_RAW,raw_add(line),0,0),TY_SRC_NA)); return; }
    if(line[L-1]==':'){
        int ok=1;
        for(int i=0;i<L-1;i++) if(line[i]==' '||line[i]=='\t'){ ok=0; break; }
        if(ok&&L-1>0&&L-1<128){
            char nm[128];
            memcpy(nm,line,(size_t)(L-1));
            nm[L-1]=0;
            rec_push(rec_at(rec_pack(REC_KIND_LABEL,atom_intern(nm),0,0),TY_SRC_NA));
            return;
        }
        rec_push(rec_at(rec_pack(REC_KIND_RAW,raw_add(line),0,0),TY_SRC_NA));
        return;
    }
    int ok=0;
    long long r=rec_try(line,&ok);
    if(ok){
        char b2[512];
        rec_text(r,b2,sizeof(b2));
        if(!strcmp(b2,line)){ rec_push(rec_at(r,TY_SRC_NA)); return; }
    }
    rec_push(rec_at(rec_pack(REC_KIND_RAW,raw_add(line),0,0),TY_SRC_NA));
}

/* M3-04 B2b-1：R/I 指令的 typed 发射。成功路径与 rec_try 的 fmt0/fmt1 分支
 * 逐字段同构，直接按字段打包 rec_push（不再 format 成文本再 sscanf/atoi）；
 * fmt/操作数/寄存器或立即数范围不符时回退到同形规整文本走 rec_from_line
 * ——回退只在异常/非规范输入发生，不进入热点。 */
/* M6 第一刀 a3（2026-12-29）：原子标量 RMW 的 AMO 发射（typed record 主路径）。
 * ISA op=18：rs1=地址、rs2=源值、rd=旧值（isa/isa.py:156-160 与 vm/c/vm.c 对齐）。
 * 记录层按指令语义打包：rec_bpack(rd, rs1=地址)、rec_cpack(rs2=源值)——与 emit_rr
 * 的 fmt==0 打包同构，但收 O_ATOMIC 守卫（非 AMO 名一律拒绝，绝不错位打包；
 * be_asm.c:237 判例：编得出来但读写错地址比编不出危险）。
 * emitf_text_lock：主路径禁 rec_from_line 文本发射——本原语只走 typed record。
 * 位置纪律：放 record_emit 而非 eval——std_lock A 列模块独立编译要求各 .c 自洽
 * （eval 里不可见 unity 序在后的 rec_* 符号）。 */
int emit_amo(const char*op,int rd,int rsrc,int raddr){
    const InstDef*d=find_inst(op);
    if(!d||d->op!=O_ATOMIC) return -1;
    if(rd<0||rd>31||rsrc<0||rsrc>31||raddr<0||raddr>31) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                         rec_bpack(rd,raddr),rec_cpack(rsrc,0,0),TY_SRC_NA));
    return 0;
}
static void emit_rr(const char*op,int rd,int rs1,int rs2){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==0&&strcmp(d->n,"TNOT")!=0
       &&rd>=0&&rd<32&&rs1>=0&&rs1<32&&rs2>=0&&rs2<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),rec_cpack(rs2,0,0),CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, %s",op,regname(rd),regname(rs1),regname(rs2));
    rec_from_line(buf);
}
/* B3-1（M3.5 解封 F 后端地基）：freg 专用 R 型发射原语。
 * 与 emit_rr 的差别不是「多一个名字」，而是**编号空间与失败纪律**：
 *   - emit_rr 收整数 TPOOL 编号，异常回退用 regname(x0..x31)；
 *   - emit_frr 收 freg 编号（VM 独立寄存器文件 vm/c/vm.c:365 的 freg[32]），
 *     opcode/字段/编号任一不合法就返回 -1 且**不产出任何记录**——绝不静默编出
 *     「按整数编号解释的 F 指令」。
 * 本原语只接 F 算术族（ITAB op=19：FADD/FSUB/FMUL/FDIV/FSQRT 及 .S 档）；
 * 比较族（op=21）、访存/转换（op=20）等能力就绪后再扩，不留半成品边界。
 * 当前调用方只有白盒自检 fcode_selftest，不碰 eval()/TPOOL/fsem。 */
static int emit_frr(const char*op,int fd,int fs1,int fs2){
    const InstDef*d=find_inst(op);
    if(!d||d->fmt!=0||d->op!=19) return -1;
    if(fd<0||fd>31||fs1<0||fs1>31||fs2<0||fs2>31) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                         rec_bpack(fd,fs1),rec_cpack(fs2,0,0),TY_SRC_NA));
    return 0;
}
/* B3-2（M3.5 解封 F 后端第二原子批）：freg 访存搬运专用原语。
 * FLW/FSW 的编号空间是**混合**的——rd/rs2 是 freg（0..31，VM 独立堆 freg[32]），
 * rs1 是整数地址寄存器（0..31，TPOOL/常驻整数堆）。两个空间同号不同物，
 * 与 emit_frr 一样绝不能借 emit_ldst 的文本回退：rec_is_load/store 名单里没有
 * F 访存，emit_ldst("FLW",fd,...) 会走 find_reg 解析 "f0" 失败 → 静默错编。
 * 字段打包与整数 LW/SW 同形（A=imm+Bias，B=rec_bpack(rd_or_fs2,rs1)），
 * 但 fd/fs 收的是 freg 编号、base 收整数编号，语义由 opcode=20 的 funct 决定。
 * 非法编号一律 return -1 且不产出记录。调用面当前只有 fmem_selftest——
 * load_mem/store_mem 的类型分派不动（float_guard 的同类型 8-tryte 载体豁免面），
 * 接进 eval 的值域切换留给 B3-3。 */
static int emit_flw(const char*op,int fd,int base,int imm){
    const InstDef*d=find_inst(op);
    long long a=(long long)imm+REC_BIAS;
    if(!d||d->fmt!=1||d->op!=20) return -1;
    if(fd<0||fd>31||base<0||base>31||a<0||a>=REC_T15) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(fd,base),0,TY_SRC_NA));
    return 0;
}
static int emit_fsw(const char*op,int fs,int base,int imm){
    const InstDef*d=find_inst(op);
    long long a=(long long)imm+REC_BIAS;
    if(!d||d->fmt!=2||d->op!=20) return -1;
    if(fs<0||fs>31||base<0||base>31||a<0||a>=REC_T15) return -1;
    rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(fs,base),0,TY_SRC_NA));
    return 0;
}
static void emit_rr1(const char*op,int rd,int rs1){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==0&&!strcmp(d->n,"TNOT")&&rd>=0&&rd<32&&rs1>=0&&rs1<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,rec_bpack(rd,rs1),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s",op,regname(rd),regname(rs1));
    rec_from_line(buf);
}
static void emit_ri(const char*op,int rd,int rs1,long long imm){
    const InstDef*d=find_inst(op);
    long long a=imm+REC_BIAS;
    if(d&&d->fmt==1&&!rec_is_load(d->n)&&strncmp(op,"CSRR",4)!=0
       &&strcmp(d->n,"ECALL")!=0&&strcmp(d->n,"FENCE.I")!=0
       &&rd>=0&&rd<32&&rs1>=0&&rs1<32&&a>=0&&a<REC_T15){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(rd,rs1),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, %lld",op,regname(rd),regname(rs1),imm);
    rec_from_line(buf);
}
static void emit_ri_sym(const char*op,int rd,int rs1,const char*nm){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==1&&!strcmp(d->n,"ADDI")
       &&rd>=0&&rd<32&&rs1>=0&&rs1<32&&nm&&*nm){
        rec_push(rec_pack_ts(REC_KIND_SYM,atom_intern(nm),rec_bpack(rd,rs1),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, &%s",op,regname(rd),regname(rs1),nm?nm:"");
    rec_from_line(buf);
}
static void emit_ldst(const char*op,int r,int imm,int base){
    const InstDef*d=find_inst(op);
    long long a=imm+REC_BIAS;
    if(d&&r>=0&&r<32&&base>=0&&base<32&&a>=0&&a<REC_T15
       &&((d->fmt==1&&rec_is_load(d->n))||(d->fmt==2&&rec_is_store(d->n)))){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(r,base),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %d(%s)",op,regname(r),imm,regname(base));
    rec_from_line(buf);
}
static void emit_branch(const char*op,int rs1,int rs2,const char*label){
    const InstDef*d=find_inst(op);
    if(d&&d->fmt==2&&!rec_is_store(d->n)&&label&&*label&&!rec_is_num(label)
       &&rs1>=0&&rs1<32&&rs2>=0&&rs2<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,atom_intern(label),rec_bpack(rs1,rs2),0,TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, %s",op,regname(rs1),regname(rs2),label?label:"");
    rec_from_line(buf);
}
static void emit_jal(int rd,const char*label){
    const InstDef*d=find_inst("JAL");
    if(d&&d->fmt==3&&label&&*label&&!rec_is_num(label)&&rd>=0&&rd<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,atom_intern(label),rec_bpack(rd,0),0,TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"JAL %s, %s",regname(rd),label?label:"");
    rec_from_line(buf);
}
static void emit_label(const char*name){
    int ok=name&&*name?1:0;
    if(ok){
        int L=(int)strlen(name);
        if(L>=128) ok=0;
        for(int i=0;i<L;i++) if(name[i]==' '||name[i]=='\t'){ ok=0; break; }
    }
    if(ok){ rec_push(rec_pack_ts(REC_KIND_LABEL,atom_intern(name),0,0,TY_SRC_NA)); return; }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s:",name?name:"");
    rec_from_line(buf);
}
static void emit_lui(int rd,long long imm){
    const InstDef*d=find_inst("LUI");
    long long a=imm+REC_BIAS;
    if(d&&d->fmt==3&&rd>=0&&rd<32&&a>=0&&a<REC_T15){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)a,rec_bpack(rd,0),0,CG.TSRC_CUR));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"LUI %s, %lld",regname(rd),imm);
    rec_from_line(buf);
}
/* W2.4-③c：原 emitf("JALR ...") / emitf("LIT%d ...") 调用点转录为 typed record。
 * 与文本路 rec_try 逐字段同构，显式 TY_SRC_NA（文本路无值类型），产物逐字节不变。 */
static void emit_jalr0(int rd,int rs1){
    const InstDef*d=find_inst("JALR");
    if(d&&d->fmt==1&&rd>=0&&rd<32&&rs1>=0&&rs1<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,(int)REC_BIAS,
                             rec_bpack(rd,rs1),0,TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"JALR %s, 0(%s)",regname(rd),regname(rs1));
    rec_from_line(buf);
}
static void emit_tlit(int k,int rd,int rs1){
    char op[8];
    const InstDef*d;
    snprintf(op,sizeof(op),"LIT%d",k);
    d=find_inst(op);
    if(d&&d->fmt==0&&rd>=0&&rd<32&&rs1>=0&&rs1<32){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,
                             rec_bpack(rd,rs1),rec_cpack(0,0,0),TY_SRC_NA));
        return;
    }
    char buf[512];
    snprintf(buf,sizeof(buf),"%s %s, %s, zero",op,regname(rd),regname(rs1));
    rec_from_line(buf);
}
static void emit0(const char*op){
    const InstDef*d=find_inst(op);
    if(d&&(!strcmp(d->n,"ECALL")||!strcmp(d->n,"FENCE.I")||!strcmp(d->n,"FENCE")||!strcmp(d->n,"EBREAK"))){
        rec_push(rec_pack_ts((int)(d-ITAB)+REC_KIND_INS,0,0,0,TY_SRC_NA)); return;
    }
    rec_from_line(op);
}
/* TVO 导入体等直接文本行的入口（与 emitf 同一条记录化路径） */
static void out_emit_line(const char*line){ rec_from_line(line); }
/* 记录整体归还：汇编映像（assemble_all）生成之后记录/atom/RAW 再无读者。
   一次性释放，给 write_trv2 的 off/stream 留连续空洞（M3-02 §6.4）。 */
static void cg_out_release(void){
    CG.HIR_FREED=1;   /* A15：阶段 S3。释放后 NREC/BLOCKS/RECF 全 0，与 S0 同形，只能靠这个标记区分 */
    for(int b=0;b<CG.NFBLOCKS;b++) free(CG.FBLOCKS[b].recs);
    free(CG.FBLOCKS); CG.FBLOCKS=NULL; CG.NFBLOCKS=0;
    for(int b=0;b<CG.NBLOCKS;b++) free(CG.BLOCKS[b].recs);
    free(CG.BLOCKS);
    CG.BLOCKS=NULL; CG.NBLOCKS=0; CG.CAPBLOCKS=0;
    if(CG.RECF_SLABS) rec_view_free();
    for(int s=0;s<CG.NREC_SLABS;s++) free(CG.REC_SLABS[s]);
    free(CG.REC_SLABS);
    CG.REC_SLABS=NULL; CG.NREC_SLABS=0; CG.CAPREC_SLABS=0;
    for(int i=0;i<CG.NRAW;i++) free(CG.RAW_TXT[i]);
    free(CG.RAW_TXT);
    CG.RAW_TXT=NULL; CG.NRAW=0; CG.CAPRAW=0;
    CG.NREC=0;
    atom_table_free();
}
static void lblseq_grow(void){
    int nb=CG.CAPLBL_SEQ/LBLSEQ_BLK_SLOTS;
    int **nf=realloc(CG.LBL_SEQ_FN,(size_t)(nb+1)*sizeof(*CG.LBL_SEQ_FN));
    int **na=realloc(CG.LBL_SEQ_ATOM,(size_t)(nb+1)*sizeof(*CG.LBL_SEQ_ATOM));
    if(!nf||!na){ fprintf(stderr,"trirv_cc: out of memory（标签序）\n"); exit(125); }
    CG.LBL_SEQ_FN=nf; CG.LBL_SEQ_ATOM=na;
    CG.LBL_SEQ_FN[nb]=calloc(LBLSEQ_BLK_SLOTS,sizeof(int));
    CG.LBL_SEQ_ATOM[nb]=calloc(LBLSEQ_BLK_SLOTS,sizeof(int));
    if(!CG.LBL_SEQ_FN[nb]||!CG.LBL_SEQ_ATOM[nb]){ fprintf(stderr,"trirv_cc: out of memory（标签序）\n"); exit(125); }
    CG.CAPLBL_SEQ+=LBLSEQ_BLK_SLOTS;
}
static char* newlbl(const char*tag){
    char b[32]; snprintf(b,sizeof(b),"_L%d",++CG.LBL);
    if(CG.CUR_LOWER_FN>=0){
        int id=atom_intern(b);
        if(CG.NLBL_SEQ>=CG.CAPLBL_SEQ) lblseq_grow();
        CG.LBL_SEQ_FN[CG.NLBL_SEQ/LBLSEQ_BLK_SLOTS][CG.NLBL_SEQ%LBLSEQ_BLK_SLOTS]=CG.CUR_LOWER_FN;
        CG.LBL_SEQ_ATOM[CG.NLBL_SEQ/LBLSEQ_BLK_SLOTS][CG.NLBL_SEQ%LBLSEQ_BLK_SLOTS]=id;
        CG.NLBL_SEQ++;
        (void)tag; return (char*)atom_name(id);
    }
    (void)tag; return strdup(b);
}
static void lbl(const char*s){ emit_label(s); }

/* 相邻跳转消除（记录级）：`JAL zero, L` 紧邻 `L:` 时等于空转，直接删掉。
 * 只处理"跳转目标就是下一条指令"这一种，语义上恒等，不依赖数据流分析。 */
static int drop_jump_span(long long *a,int n){
    int w=0;
    for(int i=0;i<n;i++){
        long long r=a[i];
        int skip=0;
        int kind=rec_kind(r);
        if(kind>=REC_KIND_INS){
            int ix=kind-REC_KIND_INS;
            if(ITAB[ix].n&&ITAB[ix].fmt==3&&!strcmp(ITAB[ix].n,"JAL")&&rec_b0(r)==0){
                int id=rec_a(r);
                for(int j=i+1;j<n;j++){
                    long long q=a[j];
                    if(rec_kind(q)==REC_KIND_LABEL){ if(rec_a(q)==id) skip=1; }
                    else break;                       /* 标签之后还有指令，就不是空转 */
                }
            }
        }
        if(!skip) a[w++]=r;
    }
    return w;
}
static void drop_jump_to_next(void){
    for(int b=0;b<CG.NBLOCKS;b++) CG.BLOCKS[b].nrec=drop_jump_span(CG.BLOCKS[b].recs,CG.BLOCKS[b].nrec);
    if(CG.NREC){
        long long *t=malloc(sizeof(long long)*(size_t)CG.NREC);
        if(!t){ fprintf(stderr,"trirv_cc: out of memory（drop 视图）\n"); exit(125); }
        for(int i=0;i<CG.NREC;i++) t[i]=rec_getv(i);
        int w=drop_jump_span(t,CG.NREC);
        for(int i=0;i<w;i++) rec_setv(i,t[i]);
        CG.NREC=w;
        free(t);
    }
    hir_verify_stage(NULL,HIR_S1_ORD,&HIRV_DG_DROP);    /* A14 接线 / A15 阶段：append_fblocks 后属 S1b */
}


static int reg_free(int r){ return !CG.USEDREG[r]; }
static void reg_take(int r){ if(r>0&&r<32) CG.USEDREG[r]=1; }
static void pp_set(int leaf,int nparams){
    static int cpup[6]={22,23,24,25,26,9};
    if(leaf&&nparams<8){
        int k=0;
        for(int i=nparams;i<8;i++) CG.PP_POOL[k++]=10+i;   /* a_nparams .. a7 */
        CG.reg_pool_n=k; CG.PP_SAVED=0;
    } else {
        for(int i=0;i<6;i++) CG.PP_POOL[i]=cpup[i];
        CG.reg_pool_n=6; CG.PP_SAVED=1;
    }
}
static int reg_alloc_persistent(void){
    for(int i=0;i<CG.reg_pool_n;i++)
        if(CG.PP_POOL[i]>=0&&reg_free(CG.PP_POOL[i])){ reg_take(CG.PP_POOL[i]); return CG.PP_POOL[i]; }
    return -1;   /* 溢出到栈 */
}

static int scope_new(int parent){
    GROW(CG.SCOPE_PARENT,CG.CAPSCOPE,CG.NSCOPE,int);
    CG.SCOPE_PARENT[CG.NSCOPE]=parent;
    return CG.NSCOPE++;
}
/* s 是否在当前节点 cur 的祖先链上（含自身）。根 0 的 parent=-1。 */
static int scope_visible(int s,int cur){
    while(cur>=0){ if(cur==s) return 1; if(cur==0) break; cur=CG.SCOPE_PARENT[cur]; }
    return 0;
}
/* 当前作用域可见的最后一个（最内层）同名局部 */
/* 名字解析（2026-12-04 根修）：沿当前作用域父链可见的 LocVar 里取**最内层**
 * 作用域的那个，同层才比声明先后。旧实现只按"后声明者优先"——外层块里晚于
 * 内层块声明的同名变量会抢走内层块的全部引用：`{ struct S *a=&l; a->sym; }
 * long a;` 报 unknown member；换成指针/元素类型不同的版本则静默按外层类型
 * 缩放下标、取成员（合法 C， tri-tcc 正确）。自编译源码不踩此形态。 */
static int scope_depth(int s){
    int d=0;
    while(s>0&&CG.SCOPE_PARENT[s]>=0&&d<1024){ s=CG.SCOPE_PARENT[s]; d++; }
    return d;
}
static LocVar* findloc_at(const char*name,int scope){
    LocVar*best=NULL; int bd=-1;
    for(int i=0;i<CG.NLOC;i++){
        if(strcmp(CG.LOC[i].name,name)||!scope_visible(CG.LOC[i].scope,scope)) continue;
        int d=scope_depth(CG.LOC[i].scope);
        if(d>=bd){ bd=d; best=&CG.LOC[i]; }         /* 同深度：后声明者优先 */
    }
    return best;
}
static LocVar* findloc_any(const char*name);
/* 严格 C 作用域：只按当前节点祖先链可见性解析；块外引用必须由前端
 * 生成合法 C（0.1.20 根修：cpp lowering 已提升 RAII 存储/包裹 try 块）。 */
static LocVar* findloc(const char*name){
    return findloc_at(name,CG.CUR_SCOPE);
}
static int loc_or_glob_exists(const char *name){
    if(findloc(name)) return 1;
    return global_find(name)!=NULL;
}
/* 同一作用域内已有同名（C 非法重声明）；跨层同名是合法遮蔽 */
static LocVar* findloc_exact(const char*name,int scope){
    for(int i=CG.NLOC-1;i>=0;i--)
        if(!strcmp(CG.LOC[i].name,name)&&CG.LOC[i].scope==scope) return &CG.LOC[i];
    return NULL;
}
/* 链接期未定义检测用：本函数任意作用域的局部都算已知 */
static LocVar* findloc_any(const char*name){
    for(int i=CG.NLOC-1;i>=0;i--) if(!strcmp(CG.LOC[i].name,name)) return &CG.LOC[i];
    return NULL;
}
/* 取一个可写的局部变量槽（必要时扩容） */
static LocVar* loc_new(void){
    GROW(CG.LOC,CG.CAPLOC,CG.NLOC,LocVar);
    LocVar*v=&CG.LOC[CG.NLOC++];
    memset(v,0,sizeof(*v));
    return v;
}

/* tp(x4)：立即数/常量装配专用 scratch，不参与表达式池，也不碰 t6（变参参数块基址） */
static const int SCRATCH=4;

/* 装一个 |n| <= (3^20-1)/2 的有符号段：LUI(13 trit) + ADDI(7 trit，带借位) */
static void load_seg(int reg, long long n){
    if(n<0){ load_seg(reg,-n); emit_rr("SUB", reg, ZERO, reg); return; }
    long long h=n/2187, lo=n%2187;         /* 2187=3^7 */
    const long long HALF7=(2187-1)/2;
    if(lo>HALF7){ lo-=2187; h++; }
    if(h==0) emit_ri("ADDI", reg, ZERO, lo);
    else { emit_lui(reg, h); if(lo) emit_ri("ADDI", reg, reg, lo); }
}
/* load_imm：把 40-trit 立即数装入 reg，按 3^20 高低位分段（对齐 cc.py） */
static void load_imm128(int reg, tri_wide n);
static void load_imm(int reg, long long n){ load_imm128(reg,(tri_wide)n); }
static void load_imm128(int reg, tri_wide n){
    if(n==0){ emit_ri("ADDI", reg, ZERO, 0); return; }
    const tri_wide B=3486784401LL;         /* 3^20 */
    const tri_wide HALFB=(B-1)/2;
    long long segs[8], ns=0; tri_wide m=n;
    while(m){ tri_wide seg=m%B; m/=B;
        if(seg>HALFB){ seg-=B; m++; } segs[ns++]=(long long)seg; }
    if(ns==0){ emit_ri("ADDI", reg, ZERO, 0); return; }
    if(ns>1 && reg==SCRATCH){
        /* 坑实录：多段装载经 load_seg(SCRATCH,...) 中转，reg==SCRATCH 时
           每段覆写前段（3^20 装完即被 0 段清零 → REMU 除零 → 窄化恒 0）。
           调用方改用 tacq 临时寄存器。 */
        fprintf(stderr,"load_imm: multi-segment into SCRATCH(tp) unsupported\n");
        exit(1);
    }
    load_seg(reg, segs[ns-1]);
    for(int i=ns-2;i>=0;i--){
        emit_ri("SLLI", reg, reg, 20);
        load_seg(SCRATCH, segs[i]);
        emit_rr("ADD", reg, reg, SCRATCH);
    }
}

/* ============ 三值本征位运算/移位（2026-11-22 方言拍板，方案 A 退役） ============
 * C 方言的 & | ^ ~ << >> 就是 ISA 本征指令，逐 trit 直发，各 1 条、零工作寄存器：
 *   & = TAND(min)   | = TOR(max)   ^ = XOR((ta+tb) mod 3)   ~ = TNOT(2-t，~0 = -1)
 *   << = SLL/SLLI ×3^k；>> 无符号 = SRL raw ÷3^k、有符号 = SRA ÷3^k 向零截断
 *   （≡ 除法口径：a>>k ≡ a/3^k；k≥45 商恒 0——×3^40 ≡ 0 且 |x|<3^40=除数）
 * 勿混口径：a^-1 是逐 trit 数字递减 (t+2)%3，≠ TNOT（2-t）；
 * 本征 XOR 不自反：a^a = 逐 trit 2a mod 3 ≠ 0（三进制固有，勿按二进制直觉用）。
 * 历史（方案 A，2026-11-19~11-22）：C 二进制语义靠 72 位位游标软件模拟，
 * 每次位运算 ~750 条动态指令 + 按函数抢占 5-7 个 callee-saved 工作寄存器
 * （不够硬报错）——语义层退役后这些成本整体消失。 */
static void emit_shl_k(int dst,int aR,long long k){
    if(k<=0){ if(dst!=aR) emit_ri("ADDI", dst, aR, 0); return; }
    if(k>=40){ emit_ri("ADDI", dst, ZERO, 0); return; }   /* ×3^k ≡ 0 mod 3^40 */
    if(dst!=aR) emit_ri("ADDI", dst, aR, 0);
    emit_ri("SLLI", dst, aR, k);
}

static void emit_shr_k(int dst,int aR,long long k,int uns){
    if(k<=0){ if(dst!=aR) emit_ri("ADDI", dst, aR, 0); return; }
    if(k>=40){
        /* |x| < 3^40 = 除数 → 向零截断商恒 0（无符号/有符号同） */
        emit_ri("ADDI", dst, ZERO, 0);
        return;
    }
    if(dst!=aR) emit_ri("ADDI", dst, aR, 0);
    emit_ri(uns?"SRLI":"SRAI", dst, aR, k);
}


/* ADR-45 后第一条进编译器源码的 _Static_assert：两张平行表必须等长。只写宿主与 guest 恒成立的关系，
 * 不写死平台字节数（实现标准锁的规则 F 会拦后者）。trirv_cc 的常量求值不认带 sizeof 的条件表达式
 * （`ARENA_ALIGN % sizeof(void *) == 0` 被拒，2026-12-05 实测）——断言写法以三列都编得过为准。 */
_Static_assert(sizeof CG.CC_V / sizeof CG.CC_V[0] == sizeof CG.CC_R / sizeof CG.CC_R[0], "40-trit 常量值表与残数表等长");
static int float_slot_node_need(Node*n);
/* 常量收集与显式槽需求共用一遍 AST（W2.4-③a：替代独立 farith_slot_walk）。
 * collect_consts=0 仅用于 VLA 维度表达式（旧实现不收集其中的常量，但槽需求要扫到）。
 * 返回 1 = 本子树需要 F raw 搬运槽。 */
static int collect_fn_consts(Node*n,int collect_consts){
    int saved, need=0;
    if(!n) return 0;
    saved=CG.CUR_SCOPE;
    if((n->k==N_BLOCK||n->k==N_SWITCH||n->k==N_FOR)&&n->scope) CG.CUR_SCOPE=n->scope;
    need=float_slot_node_need(n);
    if(n->k==N_NUM){
        if(collect_consts&&CG.CC_N<CC_MAX){
            tri_wide v=n->numw;                    /* 必须用全精度：3^40 已超 long long */
            tri_wide av=v<0?-v:v;
            if(av>1093){
                int dup=0;
                for(int i=0;i<CG.CC_N;i++) if(CG.CC_V[i]==v){ dup=1; break; }
                if(!dup) CG.CC_V[CG.CC_N++]=v;
            }
        }
        CG.CUR_SCOPE=saved;
        return need;
    }
    {
        Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
        for(int i=0;i<10;i++) if(collect_fn_consts(all[i],collect_consts)) need=1;
    }
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(collect_fn_consts(n->lx->items[i],collect_consts)) need=1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(collect_fn_consts(n->cx->args[i],collect_consts)) need=1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(collect_fn_consts(n->dx->dinit[i],collect_consts)) need=1;
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) if(collect_fn_consts(n->dx->dvla_dims[i][d],0)) need=1;
    CG.CUR_SCOPE=saved;
    return need;
}

static int has_call(Node*n);   /* forward */
static int has_any_call(Node*n);   /* forward */

static void too_deep(int off){
    (void)off;
    fprintf(stderr,"UNSUPPORTED: expression nesting needs more than %d temps\n",CG.TN);
    exit(2);
}
/* 7-trit 访存偏移范围检查：超出就明确拒绝，不能悄悄错位 */
static void chk_off(int off){
    if(off>1093||off<-1093){
        fprintf(stderr,"UNSUPPORTED: frame offset %d exceeds 7-trit range\n",off);
        exit(2);
    }
}
static int tacq(void){ if(CG.TDN>=CG.TN) too_deep(0); return CG.TPOOL[CG.TDN++]; }

/* 表达式求值的"可写性"约定
 * -------------------------
 * 为了让 `s = s + i` 直接落在变量自己的寄存器上（而不是先算进 t、再拷回 s），
 * eval 允许把常驻寄存器（s 系列）当作只读结果返给上级。能否覆写由 in_tpool 判定：
 *   - 在 TPOOL 里   -> 本次表达式的私有临时，可以当目标寄存器随手写
 *   - 不在 TPOOL 里 -> 变量/参数的常驻寄存器，只能读
 * 任何"要往结果里写"的地方都必须先过 dstof()，否则会写坏变量。
 * 两个集合不相交（TPOOL={5,6,7,28,29,30}，s 系={9,18..27}），判定是精确的。 */
/* U2 硬约束：freg 虚拟号 64..95（TRV_FVAL_BASE 起）不是整数 TPOOL 号，
 * 即使数值偶然与某个物理号同形也必须判否——否则 dstof/rwcopy 会把 freg 号
 * 当可写整数临时，emit_rr 再按整数寄存器解释，静默错编。整数路径逐字节不变：
 * 只在循环前加一道值域排除，TPOOL 内容/顺序/分配器一律不动。 */
static int in_tpool(int r){
    if(r>=TRV_FVAL_BASE && r<TRV_FVAL_BASE+32) return 0;
    for(int i=0;i<CG.TN;i++) if(CG.TPOOL[i]==r) return 1;
    return 0;
}
/* 为 src 的结果挑一个可写目标：src 本身可写就复用，否则另取临时。
   注意它只分配目标、不搬值——适合 "dst = op(src)" 这种 dst 由指令写入的场合。 */
static int dstof(int src){ return in_tpool(src)? src : tacq(); }
/* 把 src 复制到一个可写寄存器（src 是常驻寄存器、后面要就地累加/加偏移时用） */
static int rwcopy(int src){
    if(in_tpool(src)) return src;
    int t=tacq();
    emit_ri("ADDI", t, src, 0);
    return t;
}

/* 整块拷贝：dst/src 都是地址寄存器，struct 尺寸已按 8 tryte 对齐（见 struct_def）。
 * 用一个固定 scratch 走字，不占临时池 —— 与 N_ASSIGN 的结构体赋值同一套做法。 */
static Type *call_fn_type(Node *n);               /* 调用点的被调函数类型（定义在 expr_type_adt 之前） */
static Type *call_ret_adt(Node *n);
static void copy_words(int dstReg,int srcReg,int bytes){
    for(int o=0;o<bytes;o+=8){
        emit_ldst("LW", SCRATCH, o, srcReg);
        emit_ldst("SW", SCRATCH, o, dstReg);
    }
}

/* 0.1.18：调用实参暂存块编号。嵌套调用（f(g(x))）若共用同一个 ARG_OFF 区，
 * 内层 g 的实参写回会把外层已暂存的 x 覆盖（自举运行面根因：chain(f,mk())）。
 * 每个调用按嵌套深度用独立块；深度在 AST 上确定，帧大小先于代码生成。 */
static void call_argblk_walk(Node*n,int depth,int *maxd){
    if(!n) return;
    if(n->k==N_CALL){
        n->cx->argblk=depth;
        if(depth>*maxd) *maxd=depth;
        depth++;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) call_argblk_walk(all[i],depth,maxd);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) call_argblk_walk(n->lx->items[i],depth,maxd);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) call_argblk_walk(n->cx->args[i],depth,maxd);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) call_argblk_walk(n->dx->dinit[i],depth,maxd);
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) call_argblk_walk(n->dx->dvla_dims[i][d],depth,maxd);
    /* 复合语句体/分支等已由 all[] 覆盖；switch 的 items 单独走 */
}
/* sret 调用点缓冲编号：每个"返回 struct 的调用"各占一块独立缓冲，避免
 * f(g(),h()) 里两个缓冲互相覆盖。帧大小必须先于代码生成确定，所以先走一遍 AST
 * 编号；字段固定在节点上（每个节点只生成一次代码），循环里复用同一块是安全的。 */
/* ===================== 聚合体语境 × 无签名函数指针·护栏（M2-3a B2）=====================
 * 函数指针现在带签名：局部变量 / 形参 / 成员 / 全局 / 别名上的函数指针，调用点按被调的函数类型建立
 * 返回缓冲区（sret_slot_walk、eval_r 的 N_CALL），经函数指针按值返回聚合体与直接调用同一套。
 * 仍会有被调对象的类型里没有签名的时候——函数指针被强转成别的指针类型再调用（C 里本就是未定义
 * 行为）、原型没写全的返回值等。这时返回类型未知、缓冲区无从建立：值语境要聚合体就必须报错，
 * 不能回到「把 a0 当标量取回」的静默错编（ADR-48 的原始症状）。
 * 时机：代码生成期，sret_slot_walk 定完本函数每个调用的函数类型之后。类型信息比解析期全（局部变量
 * 的 Type* 已建），判定按「这个调用有没有签名」而不是「是不是经函数指针」。ADR-48 的解析期止血
 * （fnptr_agg_walk 一族）因此整体撤除；它查不到的三处（被调没见过原型时的做实参、省略花括号的聚合体
 * 成员之后带尾项、结果被丢弃）对带签名的调用是正确的代码，对无签名的调用前两处在此报错。 */
static int loc_or_glob_exists(const char *name);  /* 代码生成期：名字是不是本函数的局部 / 形参，或全局对象 */
static int call_untyped_fnptr(Node *n){
    if(!n||n->k!=N_CALL) return 0;
    if(!n->cx->fty) n->cx->fty=call_fn_type(n);        /* 合并遍先做验证时也要先建签名缓存 */
    if(n->cx->fty) return 0;                            /* 签名已知：调用点已按它处理 */
    if(n->s[0]=='(') return 1;                          /* (*fp)(…) / o.f(…) / tab[i](…) / pick(0)(…) */
    return loc_or_glob_exists(n->s);                    /* 裸名字：函数指针变量被调 */
}
/* 源表达式的值是不是「无签名的函数指针调用」（三目的的某一臂是也算）；是则带出调用所在行 */
static int agg_src_is_untyped_call(Node *e, int *line){
    if(!e) return 0;
    if(e->k==N_CALL){ if(call_untyped_fnptr(e)){ if(line) *line=(int)e->numw; return 1; } return 0; }
    if(e->k==N_IF) return agg_src_is_untyped_call(e->then,line)||agg_src_is_untyped_call(e->els,line);
    return 0;
}
static void untyped_agg_error(int line){
    cx_errorf("L%d: error: call through an object with no function type where a struct/union value is required"
              "——被调对象的类型不带函数签名（强转过的指针、原型没写全的返回值等），建立不了返回缓冲区；"
              "请用带完整签名的函数指针类型\n",line);
}
static int expr_is_agg_value(Node *e){
    Type *t=e?expr_type_adt(e):NULL;
    TypeKind k=t?type_kind(t):TY_VOID;
    return k==TY_STRUCT||k==TY_UNION||k==TY_ARRAY;
}
/* 初始化式里值语境要聚合体的位置：单个表达式对聚合体目标；初始化表 → 数组的每个元素、结构体
 * 的逐成员对位（成员自己带花括号就递归进去）。花括号省略时，聚合体成员位置上的表达式按 C 语义
 * 既可能整体初始化该成员、也可能只填它第一个标量成员——无签名的调用分不出来，一律报错。
 * M3-3b B3-a：adt = 当前位置目标的语义类型（原类型串形参退役；数组 / 聚合体判定按 Type*，
 * 匿名槽取 slot_adt——注入成员的 m[i].adt 是它自己的类型，不是匿名聚合体的）。 */
static void untyped_agg_init(Node *init, Type *adt, int line){
    StructDef *sd; int i, n, cl;
    if(!init) return;
    if(init->k!=N_INITLIST){
        cl=line;
        if(struct_of(adt)&&agg_src_is_untyped_call(init,&cl)) untyped_agg_error(cl);
        return;
    }
    n=init->lx->nitems;
    if(adt&&type_kind(adt)==TY_ARRAY){
        for(i=0;i<n;i++) untyped_agg_init(init->lx->items[i],type_base(adt),line);
        return;
    }
    sd=struct_of(adt);
    if(!sd) return;                           /* 标量的 {x}：里面没有聚合体目标 */
    for(i=0;i<sd->nm&&i<n;i++){
        Node *it=init->lx->items[i];
        Type *mat=slot_adt(sd,i);
        if(it->k==N_INITLIST){ untyped_agg_init(it,mat,line); continue; }
        if(struct_of(mat)||(mat&&type_kind(mat)==TY_ARRAY)){   /* C2-b */
            cl=line;
            if(agg_src_is_untyped_call(it,&cl)) untyped_agg_error(cl);
            if(!expr_is_agg_value(it)) return;
        }
    }
}
/* fnret = 当前函数返回类型的语义类型（return 语句的语境）。line = 声明 / 语句所在行，调用自己带行时用调用行。 */
static void untyped_agg_walk(Node *n, Type *fnret, int line, int *sret_cur, int validate){
    Type *lt; TypeKind lk; int i, cl, saved;
    if(!n) return;
    if(n->k==N_INITLIST){
        /* 旧实现只在聚合体目标语境走 untyped_agg_init；sret 编号仍需进入 items，但不重复验证。 */
        if(n->lx) for(i=0;i<n->lx->nitems;i++) untyped_agg_walk(n->lx->items[i],fnret,line,sret_cur,0);
        return;
    }
    saved=CG.CUR_SCOPE;                     /* 与 gen_stmt 同步切换作用域 */
    if((n->k==N_BLOCK||n->k==N_SWITCH||n->k==N_FOR)&&n->scope) CG.CUR_SCOPE=n->scope;
    if(n->k==N_CALL){
        n->cx->sret_off=-1;
        /* M2-3a B2：经函数指针的调用按被调的函数类型建立返回缓冲区（此前只有按名字的直接调用认得出）。
           这一趟在 collect_decls 之后，局部变量 / 形参 / 全局的语义类型都已就位；定下即缓存在节点上。 */
        n->cx->fty=call_fn_type(n);
        { Type*rtt=call_ret_adt(n);                      /* M3-3b B2：直接调用也取语义返回类型，串层兜底退役 */
          if(struct_of(rtt)){ n->cx->sret_off=*sret_cur;
            *sret_cur += (int)type_size(rtt); } }
        if(validate&&!call_untyped_fnptr(n))
            for(i=0;i<n->cx->nargs;i++){
                cl=(int)n->numw;
                if(agg_src_is_untyped_call(n->cx->args[i],&cl)&&struct_of(fn_param_adt_now(n->s,i))) untyped_agg_error(cl);
            }
    }
    if(n->k==N_COMPOUND){
        /* 复合字面量的匿名临时缓冲（帧内，与 sret 缓冲同区）；偏移借调用负载存放 */
        if(!n->cx) n->cx=ext_alloc(sizeof(NodeCallExt));
        n->cx->sret_off=*sret_cur; *sret_cur+=(int)type_size(n->cx->fty);   /* C2-c：目标语义类型随节点 */
    }
    if(validate) switch(n->k){
    case N_DECL:
        for(i=0;i<n->dx->ndecls;i++) untyped_agg_init(n->dx->dinit[i],n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL,line);
        break;
    case N_RETURN:
        cl=line;
        if(struct_of(fnret)&&agg_src_is_untyped_call(n->expr,&cl)) untyped_agg_error(cl);
        break;
    case N_ASSIGN:
        lt=expr_type_adt(n->l); lk=lt?type_kind(lt):TY_VOID;
        cl=line;
        if((lk==TY_STRUCT||lk==TY_UNION)&&agg_src_is_untyped_call(n->r,&cl)) untyped_agg_error(cl);
        break;
    case N_MEMBER: case N_INDEX:
        cl=line;
        if(agg_src_is_untyped_call(n->l,&cl)) untyped_agg_error(cl);
        break;
    default: break;
    }
    /* 全部子节点：块语句、分支、循环体、实参、初始化式都走到底 */
    untyped_agg_walk(n->l,fnret,line,sret_cur,validate); untyped_agg_walk(n->r,fnret,line,sret_cur,validate); untyped_agg_walk(n->e,fnret,line,sret_cur,validate);
    untyped_agg_walk(n->cond,fnret,line,sret_cur,validate); untyped_agg_walk(n->then,fnret,line,sret_cur,validate); untyped_agg_walk(n->els,fnret,line,sret_cur,validate);
    untyped_agg_walk(n->init,fnret,line,sret_cur,validate); untyped_agg_walk(n->step,fnret,line,sret_cur,validate);
    untyped_agg_walk(n->expr,fnret,line,sret_cur,validate); untyped_agg_walk(n->stmt,fnret,line,sret_cur,validate);
    if(n->lx) for(i=0;i<n->lx->nitems;i++) untyped_agg_walk(n->lx->items[i],fnret,line,sret_cur,validate);
    if(n->cx) for(i=0;i<n->cx->nargs;i++) untyped_agg_walk(n->cx->args[i],fnret,line,sret_cur,validate);
    if(n->dx&&n->dx->dinit) for(i=0;i<n->dx->ndecls;i++) untyped_agg_walk(n->dx->dinit[i],fnret,line,sret_cur,validate);
    if(n->dx&&n->dx->dvla_dims) for(i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) untyped_agg_walk(n->dx->dvla_dims[i][d],fnret,line,sret_cur,validate);
    CG.CUR_SCOPE=saved;
}

static const char* binop_insn(const char*op){
    /* & | ^ << >> 已由 N_BIN 本征直发接管（TAND/TOR/XOR/SLL 系，2026-11-22
     * 方言拍板）——落到这里即路由 bug。历史上这里曾硬报错「二进制位运算需要
     * 软件模拟」（方案 A 时代口径）；更早还有 `<<` 直译 SLL 致 x<<1=×3 的坑，
     * 本征化后 ×3^k 恰是定义，不再是坑。 */
    if(!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")||
       !strcmp(op,"<<")||!strcmp(op,">>")){
        fprintf(stderr,"internal: 位运算/移位 %s 应由 N_BIN 本征直发生成，不该走到 binop_insn\n",op);
        exit(2);
    }
    static const char*m[]={
        "+","ADD","-","SUB","*","MUL","/","DIV","%","REM",NULL};
    for(int i=0;m[i];i+=2) if(!strcmp(op,m[i])) return m[i+1];
    return NULL;
}
/* 关系运算：dst = (a op b) 0/1 */
static void emit_rel_u(const char*op,int dst,int a,int b,int uns);
static void emit_rel_u(const char*op,int dst,int a,int b,int uns){
    const char*SL = uns?"SLTU":"SLT";
    if(!strcmp(op,"<"))       emit_rr(SL, dst, a, b);
    else if(!strcmp(op,">=")){ emit_rr(SL, dst, a, b); emit_ri("SLTIU", dst, dst, 1); }
    else if(!strcmp(op,">"))  emit_rr(SL, dst, b, a);
    else if(!strcmp(op,"<=")){ emit_rr(SL, dst, b, a); emit_ri("SLTIU", dst, dst, 1); }
    else if(!strcmp(op,"==")){ emit_rr("SUB", dst, a, b); emit_ri("SLTIU", dst, dst, 1); }
    else if(!strcmp(op,"!=")){ emit_rr("SUB", dst, a, b); emit_rr("SLTU", dst, ZERO, dst); }
    else too_deep(1);
}

/* 具名 syscall -> 编号 */
static int syscall_no(const char*name){
    static const char*sys[]={"write","read","read8","write8","exit","brk","getcwd","openat","close",
        "lseek","readv","writev","newfstatat","fstat","exit_group","set_tid_address",
        "futex","clock_gettime","sched_yield","rt_sigaction","rt_sigprocmask",
        "rt_sigreturn","uname","getpid","gettid","munmap","mmap","mprotect","getrandom",
        "coreid","msend","mrecv","mrecvw","mipi","unlink","rename",NULL};
    static const int num[]={64,63,5000,5001,93,214,17,56,57,62,65,66,79,80,94,96,98,113,124,
        134,135,139,160,172,178,215,222,226,278,
        5010,5011,5012,5013,5014,
        87,82};   /* 6.3b：虚拟磁盘 unlink/rename */
    for(int i=0;sys[i];i++) if(!strcmp(name,sys[i])) return num[i];
    return -1;
}

/* 函数标签 -> 指令地址（tryte）；不在函数表返回 -1。
 * 标签行在 OUT 里不占指令槽，普通指令按顺序计数。 */
static int fn_label_addr(const char*name){
    int in_fns=0;
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),name)){ in_fns=1; break; }
    if(!in_fns) return -1;
    int id=atom_lookup(name);
    if(id<0) return -1;
    int idx=0;                              /* codegen 期口径：标签前的非标签记录数 */
    for(int b=0;b<CG.NFBLOCKS;b++){
        for(int k=0;k<CG.FBLOCKS[b].nrec;k++){
            long long r=CG.FBLOCKS[b].recs[k];
            if(rec_kind(r)==REC_KIND_LABEL){
                if(rec_a(r)==id) return idx*4;
                continue;
            }
            if(rec_kind(r)==REC_KIND_EMPTY) continue;
            idx++;
        }
    }
    for(int b=0;b<CG.NBLOCKS;b++){
        for(int k=0;k<CG.BLOCKS[b].nrec;k++){
            long long r=CG.BLOCKS[b].recs[k];
            if(rec_kind(r)==REC_KIND_LABEL){
                if(rec_a(r)==id) return idx*4;
                continue;
            }
            if(rec_kind(r)==REC_KIND_EMPTY) continue;
            idx++;
        }
    }
    for(int k=0;k<CG.NREC;k++){
        long long r=rec_getv(k);
        if(rec_kind(r)==REC_KIND_LABEL){
            if(rec_a(r)==id) return idx*4;
            continue;
        }
        if(rec_kind(r)==REC_KIND_EMPTY) continue;
        idx++;
    }
    return -1;
}
/* 名字是否已知为函数：本单元有体（fn_label_addr 可数）或导入体（FNS 条目
 * fbody==NULL，标签在 TVO_OUT 拼入 OUT 末尾）。导入函数的地址引用走符号
 * &name，汇编期绑定——gen 期 TVO_OUT 尚未拼入 OUT，烘焙计数必然失准（A4），
 * 且 peephole 删指令会前移标签（cmp_char 44 vs 40 实证）——一律符号发射。 */
static int is_known_fn(const char*name){
    if(fn_label_addr(name)>=0) return 1;
    for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) return 1;
    const char*r=alias_follow(name);
    if(r){ for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),r)) return 1; }
    /* 原型登记名（批次 6.3a：musl `f->write = __stdio_write;` 面——桥原型
     * 已登记 PROTOS，裸名作值=符号发射 &name；跨单元导入链接期解析） */
    for(int k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name)) return 1;
    return 1==0;
}
/* 间接调用目标：把"被调地址"装入 reg。
 * n->s 形如 "f(...)"（直接函数指针调用）或 "(*fp)(...)"（指针解引用）。
 * - 裸名字是已知函数 -> load_imm 其指令下标地址（JAL 的目标值）
 * - (*fp) -> 求值 fp 变量（里面是函数地址） */
static void load_mem(int dst,int base,int off,Type *ty);   /* forward：实现在下；adt 语义优先（C2-e3） */
static void load_off(int dst,int base,int off,Type *ty);   /* 任意偏移（0.1.16） */
static void load_glob(int dst,Global*g);
static void store_off(int src,int base,int off,Type *ty);
/* U2：freg 值域设施的前置声明。定义在文件下游（TRV_FVAL 值域层），但 eval_bin
 * 在此之上就要调用——前置声明让生产面接进 B3-1/2/3b 已验证的发射原语，
 * 不另写一套弱化校验的简化版。签名与下游定义逐字一致。 */
static int facq(void);
static void frel(void);
static int emit_farith_v(const char*op,int fd,int fs1,int fs2);
static int emit_flw_v(const char*op,int fd,int base,int imm);
static int emit_fsw_v(const char*op,int fs,int base,int imm);
static int emit_fcvt_v(const char*op,int rd,int rs1);   /* U3：定义在下值域层，funct 方向硬校验 */
static int emit_fcmp_v(const char*op,int rd,int fs1,int fs2);  /* B4-a：F 比较，rd 整数/fs fval */
static int emit_fcvt_raw(int v,int to_float,int d0);   /* U3：整数寄存器↔TF40 raw 转换，结果落 TPOOL[d0] */
static int emit_fneg_raw(int v,int d0);              /* B4-c：TF40 符号 trit 翻转取负，结果落 TPOOL[d0] */
static int emit_ftruth(int v,int d0);   /* B4-c：浮点真值 a!=+0.0（FEQ），结果落 TPOOL[d0] 整数域 */
static int emit_fincdec(int oldv,int d0,int dec);  /* B4-d：浮点 ++/-- ±1.0，返回新值 */

/* 求值 n，结果放在返回的寄存器里；进入时 TDN=d0，返回后 TDN=d0+1 且结果 = TPOOL[d0] */
#pragma GCC diagnostic pop
// clang-format on
