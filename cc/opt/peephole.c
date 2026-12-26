// clang-format off
/* peephole.c — SPLIT-CC SPLIT-3：基本块内 ADDI 复制链传播（M3-02 B1 记录↔文本桥）。 */
#ifndef TRV_OPT_PEEP_UNITY
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../cg/be_shared.h"
#include "../cg/be_cg_types.h"
#include "../cg/trirv_isa.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
typedef struct { const char *who; int stage_bad; const char *last; } RecDiag;
enum { HIR_S0_OPEN = 0 };
extern CgState CG;
extern long long rec_getv(int i);
extern void rec_text(long long r, char *buf, int cap);
extern int find_reg(const char *s);
extern const char *regname(int r);
extern void rec_reset(void);
extern int rec_from_line(const char *line);
extern RecDiag HIRV_DG_PEEP;
extern int hir_verify_stage(const void *obj, int want, RecDiag *dg);
#endif
/* 窥孔优化：基本块内 ADDI 复制链传播 ============
 * ADDI rd, rs, 0 是寄存器复制。在基本块内维护 canonical[rd]=rs，
 * 把后续对 rd 的源引用替换为 rs，消除冗余 MOVE。
 * 遇到 label / 跳转 / 非复制指令即清空对应链（保守，保证语义）。
 */
static int parse_mov(const char*line,int*rd,int*rs){
    while(*line==' '||*line=='\t')line++;
    if(strncmp(line,"ADDI",4)||!isspace((unsigned char)line[4])) return 0;
    line+=4; while(*line==' '||*line=='\t')line++;
    char a[32]={0},b[32]={0},c[32]={0};
    char*dst[3]={a,b,c}; int k=0;
    while(*line&&k<3){
        const char*q=line; while(*q&&*q!=',')q++;
        int L=q-line; if(L>=32)L=31; memcpy(dst[k],line,L); dst[k][L]=0; k++;
        char*t=dst[k-1]; while(*t==' '||*t=='\t')t++; memmove(dst[k-1],t,strlen(t)+1);
        if(!*q)break;
        line=q+1;
    }
    if(k<3) return 0;
    if(strcmp(c,"0")&&strcmp(c,"zero")) return 0;
    int d=find_reg(a),s=find_reg(b);
    if(d<0||s<0||d==s) return 0;
    *rd=d;*rs=s; return 1;
}
static void peephole(void){
    /* M3-02 B1：记录<->文本桥。窥孔默认关闭；保留原算法逐行语义：
     * 物化全部记录为文本，跑原 copy-prop 链，再重新记录化。 */
    int nin=CG.NREC;
    char **IN=malloc(sizeof(char*)*(size_t)(nin?nin:1));
    if(!IN) return;
    for(int i=0;i<nin;i++){
        char b[2048];
        rec_text(rec_getv(i),b,sizeof(b));
        IN[i]=strdup(b);
    }
    char **NEW=malloc(sizeof(char*)*(size_t)(nin?nin:1));
    if(!NEW){ for(int i=0;i<nin;i++) free(IN[i]); free(IN); return; }
    int NNEW=0;
    int canon[32]; for(int i=0;i<32;i++)canon[i]=-1;
    for(int i=0;i<nin;i++){
        char*line=IN[i];
        char*s=line; while(*s==' '||*s=='\t')s++;
        if(*s=='_'||*s=='.'||strchr(s,':')){ for(int k=0;k<32;k++)canon[k]=-1; NEW[NNEW++]=strdup(line); continue; }
        char op[32]; sscanf(s,"%31s",op);
        if(!strcmp(op,"JAL")||!strcmp(op,"JALR")||!strcmp(op,"BEQ")||!strcmp(op,"BNE")||
           !strcmp(op,"ECALL")||!strcmp(op,"BLT")||!strcmp(op,"BGE")){
            for(int k=0;k<32;k++)canon[k]=-1;
            NEW[NNEW++]=strdup(line);
            continue;
        }
        int rd,rs;
        if(parse_mov(line,&rd,&rs)){
            int src = (canon[rs]>=0)?canon[rs]:rs;
            if(src==rd){ continue; }
            char nl[128]; snprintf(nl,sizeof(nl),"ADDI %s, %s, 0",regname(rd),regname(src));
            NEW[NNEW++]=strdup(nl);
            canon[rd]=src;
        } else {
            int wr=-1;
            char a[32]; if(sscanf(s,"%31s %31s",op,a)>=2){ wr=find_reg(a); }
            if(wr>=0) canon[wr]=-1;
            NEW[NNEW++]=strdup(line);
        }
    }
    rec_reset();
    for(int i=0;i<NNEW;i++) rec_from_line(NEW[i]);
    for(int i=0;i<nin;i++) free(IN[i]);
    for(int i=0;i<NNEW;i++) free(NEW[i]);
    free(IN); free(NEW);
    /* A14：peephole 走「记录→文本→记录」重建，收尾时 RECF 已被 rec_reset 释放、块表也已拼接掉，
     * 对象回到 S0-OPEN（记录在 slab 流里、无块）。此处校验的是重建后的记录流，不是原 RECF。 */
    hir_verify_stage(NULL,HIR_S0_OPEN,&HIRV_DG_PEEP);
}

// clang-format on
