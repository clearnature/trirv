// clang-format off
/* be_tvo.c probe */
#ifndef TRV_BE_TVO_UNITY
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
#include "be_shared.h"
#include "be_cg_types.h"
#include "be_link_types.h"
#include "trirv_isa.h"
#include "../ctx.h"
#include "../type.c"
#include "../hir.c"
#include "../hir/hir_loader.h"
#define TRV_BE_VIEW_PROTOS_COMMON 1
#define TRV_BE_VIEW_PROTOS_STATE 1
#define TRV_BE_VIEW_PROTOS_RECORD 1
#define TRV_BE_VIEW_PROTOS_EVAL 1
#define TRV_BE_VIEW_PROTOS_HIR 1
#include "be_standalone.h"
typedef struct { const char *who; int stage_bad; const char *last; } RecDiag;
enum { HIR_S1_ORD = 2 };
static RecDiag HIRV_DG_RELBL = {"relabel_fns_order",0,NULL};
static int hir_verify_stage(const RecBlock *obj,int want,RecDiag *dg);
extern int HIR_INPUT_MODE;
extern char *symfn_name(int i);
extern Node *symfn_ast(int i);
extern HirlRec *symfn_hr(int i);
extern int symfn_add_ast(Node *f, int kind);
extern Type *struct_type_cb(const char *agg);
static void gen_func_hir(HirlRec *rec){ (void)rec; }
static void gen_func(Node *f){ (void)f; }
static void alias_add(const char*a,const char*b);
static int ast_depth_ok(Node *root);
static void ast_release(Node *n,int keep);
static void ast_release_flush(void);
static void emit_label(const char*name);
static LocVar* findloc_any(const char*name);
static void goto_check(void);
static int is_syscall_name(const char*s);
static int named_const(const char*name, tri_wide*out);
static void rec_block_begin(void);
static void rec_block_end_keep(int fnsidx);
static int typedef_find(const char*name);
static void vmt_drop_fn(Node*fn);
static void volp_drop_fn(Node*fn);
static long long rec_pack_ts(int kind,int a,int b,int c,int ts);
static int rec_tsrc(long long r);
static void rec_block_append_fblocks(int nfn);
static Type *expr_type_calc(Node*n);
#endif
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
        if(isalnum((unsigned char)line[i])||line[i]=='_'){ j=i;
            while(isalnum((unsigned char)line[j])||line[j]=='_') j++;
            if(tvo_static_idx(line+i,j-i)>=0) hit++;
            i=j; } else i++;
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
            /* M6 第一刀 a4（2026-12-29）：__atomic_* 内置族同判例——eval_call 拦截
               直发 AMO/LRW-SC 序列，非外部符号（tri_lit 双点白名单同源）。 */
            if(!strncmp(n->s,"__atomic_",9)) known=1;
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
