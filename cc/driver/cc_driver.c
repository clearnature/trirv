// clang-format off
/* cc_driver.c probe */
#ifndef TRV_CC_DRIVER_UNITY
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
extern int HIR_STR_BASE;
extern int HIR_TOTAL_NODES;
extern HirlRec *HIR_RECS;
extern int HIR_NREC, HIR_CAPREC;
extern HirlStr *HIR_STRS;
extern int HIR_NSTR, HIR_CAPSTR;
extern HirlStructEnt *HIR_STRUCTS;
extern int HIR_NSTRUCT, HIR_CAPSTRUCT;
extern char *symfn_name(int i);
extern Node *symfn_ast(int i);
extern HirlRec *symfn_hr(int i);
extern int symfn_nparams(int i);
extern int symfn_variadic(int i);
extern int symfn_is_static(int i);
extern Type *symfn_ret_adt(int i);
extern char *symfn_rettype(int i);
extern Type **symfn_ptypes_adt(int i);
extern char **symfn_ptypes(int i);
extern char **symfn_params(int i);
extern int symfn_has_fbody(int i);
extern int symfn_add_ast(Node *f, int kind);
extern int symfn_add_hir(HirlRec *hr, int hr_ix);
typedef unsigned long long trv_dl_u64;
typedef struct { trv_dl_u64 hi, lo; int kind, consumed, has_digit, neg; int path, werr; } TrvDlOut;
static int trv_dl_kmax = 1000;
static int trv_dl_window = 1;
extern int trv_declit(const char *s,int len,int allow_sep,TrvDlOut *out);
static void cx_init(void);
static int hirl_flag_strip(int *argc, char **argv, const char *flag);
static int tf40_selftest(void);   /* TF40 改名随 be_float.c（ADR-01 v2） */
static int tfparse_selftest(void);
static int fcode_selftest(void);
static int fmem_selftest(void);
static int fval_selftest(void);
static int rec_tsrc_selftest(void);
static int hir_l1_selftest(void);
static int hir_l2_selftest(void);
static int hir_l3_selftest(void);
static int hir_stage_selftest(void);
static int hr_slot_selftest(void);
static void tok_selftest(void);
static void parse_program(void);
static void strings_layout(void);
static void tvo_import(const char*path);
static void lower_function_now(int fnsidx);
static int ast_deep_check(void);
static void assign_glob_addrs(void);
static void gcl_lower_globals(void);
static void gen_glob_data(void);
static void *grow(void*p,int*cap,int need,int sz);
static int hirl_main(int argc, char **argv, char ***paths, int *npaths, int *cappaths);
static int is_syscall_name(const char*s);
static void emit_label(const char*name);
static void ast_release(Node *n,int keep);
static void ast_release_flush(void);
static void drop_jump_to_next(void);
static int hir_pass_gate(void);
static void out_emit_line(const char*line);
static void peephole(void);
static void rec_block_append_fblocks(int nfn);
static void rec_block_begin(void);
static void rec_block_end(void);
static void rec_concat_blocks(void);
static int rec_tsrc(long long r);
static void relabel_fns_order(int nfn);
static uint32_t* assemble_all(int*pn);
static void cg_out_release(void);
static void hir_verify_report(void);
static void put_u32(FILE*f,uint32_t v);
static void rec_finalize(void);
static void reloc_resolve(int after_asm);
static void tvo_export_line(const char*L,char*buf,size_t cap);
static int write_trv2(const char*path,uint32_t*prog,int n);
extern Arena PA_LABEL;
extern Arena PA_WRITE;
#ifndef TRI_STACK_BASE
#define TRI_STACK_BASE 262144
#endif
#endif
/* TRVO 导出模式：输出文件以 .trvo 结尾时写中间格式（可再链接）。
 * 文本行式：FUNC/PARAM/LINE/GLOB/STR/LBLBASE/END。
 * 2026-12-27 从 main 抽出：TRVO 导出含边界索引预扫（ASan 提速批），
 * 独立成函数使 main 回到 500 行硬上限内；行为不变。 */
static int trvo_export(const char*path){
        FILE*out=fopen(path,"wb"); if(!out){perror("out");return 1;}
        fprintf(out,"TRVO 1\n");
        fprintf(out,"LBLBASE %d\n",CG.LBL);          /* 标签计数续接用 */
        for(int i=0;i<SYM.NGLOB;i++){
            /* 类型字段带长度前缀：类型名可含空白（long long[8] / struct P），按空白分词会把
               "long long[8]" 截成 "long"——导入端把后半截当 hex 解码、尺寸按 8 算，与后续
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
        /* TRVO 导出边界索引（2026-12-27，ASan 提速批）：原实现每个函数都从 k=0
         * 重扫全部记录，且每条标签记录都对 SYM.NFN 线性查名——O(F*R + F*L*F)，
         * self 实测 1.17 亿次 rec_text / 98 亿次 strcmp（host 78.6s，ASan/UBSan
         * 编译器下放大到 ~258s，是 gate_fast 默认 304s 的主下界）。这里单遍预扫
         * 记录流，只对【函数名】标签建 [start,end) 边界表（函数名哈希查重），
         * 再按 FNS 序输出各自函数体；FUNC/PARAM/LINE/ENDFUNC 输出与原实现
         * 逐字节等价（scratch 实测 self .trvo sha256 a77de651… 不变）。
         * 仅 .trvo 路径执行；.trv/L3/自举堆路径不进本块，堆峰值不受影响。 */
        int *bpos=0,*bhit=0,*fstart=0,*fend=0,*htab=0;
        int nb=0,hcap=SYM.NFN*2+1;
        char lbuf[2048];                 /* 记录原文缓冲（预扫与函数体输出共用） */
        char tmp[128];                   /* 顶层标签名提取缓冲（预扫专用） */
        if(CG.NREC>0&&SYM.NFN>0){
            bpos=malloc(sizeof(int)*(size_t)CG.NREC);
            bhit=malloc(sizeof(int)*(size_t)CG.NREC);
            fstart=malloc(sizeof(int)*(size_t)SYM.NFN);
            fend=malloc(sizeof(int)*(size_t)SYM.NFN);
            htab=malloc(sizeof(int)*(size_t)hcap);
            if(!bpos||!bhit||!fstart||!fend||!htab){
                fprintf(stderr,"trirv_cc: out of memory（TRVO 导出边界索引）\n");
                return 125;
            }
            for(int i=0;i<SYM.NFN;i++){ fstart[i]=-1; fend[i]=-1; htab[i]=0; }
            for(int i=SYM.NFN;i<hcap;i++) htab[i]=0;
            for(int q=SYM.NFN-1;q>=0;q--){
                const char*s=symfn_name(q);
                unsigned h=5381u;
                for(;*s;s++) h=h*33u+(unsigned char)*s;
                unsigned k=h%(unsigned)hcap;
                while(htab[k]) k=(k+1u)%(unsigned)hcap;
                htab[k]=q+1;
            }
            for(int k=0;k<CG.NREC;k++){
                rec_text(rec_getv(k),lbuf,sizeof lbuf);
                size_t len=strlen(lbuf);
                if(!(len>0&&lbuf[len-1]==':')) continue;
                snprintf(tmp,sizeof tmp,"%.*s",(int)(len-1),lbuf);
                unsigned h=5381u;
                for(const char*p=tmp;*p;p++) h=h*33u+(unsigned char)*p;
                unsigned slot=h%(unsigned)hcap;
                int hit=-1;
                while(htab[slot]){
                    int q=htab[slot]-1;
                    if(!strcmp(symfn_name(q),tmp)){ hit=q; break; }
                    slot=(slot+1u)%(unsigned)hcap;
                }
                if(hit>=0){ bpos[nb]=k; bhit[nb]=hit; nb++; }
            }
            for(int b=0;b<nb;b++){
                int q=bhit[b];
                if(fstart[q]<0) fstart[q]=bpos[b];
                fend[q]=(b+1<nb)?bpos[b+1]:CG.NREC;
            }
        }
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
            char ebuf[2048];                 /* LINE 记录归一缓冲（见 tvo_export_line） */
            if(fstart) for(int k=fstart[i]+1;k<fend[i];k++){
                rec_text(rec_getv(k),lbuf,sizeof lbuf);
                tvo_export_line(lbuf,ebuf,sizeof ebuf); fprintf(out,"LINE %s\n",ebuf);
            }
            fprintf(out,"ENDFUNC\n");
        }
        free(bpos); free(bhit); free(fstart); free(fend); free(htab);
        fprintf(out,"END\n");
        fclose(out);
        if(getenv("TRV_HIR_EXPR_STATS")) fprintf(stderr,"HIRSTATS ir=%ld total=%ld\n",TRV_HIR_FN_IR,TRV_HIR_FN_TOTAL);
        fprintf(stderr,"[cc.c] exported TRVO %s (fns=%d globs=%d strs=%d)\n",path,SYM.NFN,SYM.NGLOB,CG.NSTR);
        return 0;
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
#ifndef __TRIRV__
    { const char*st=getenv("TRV_TF40ENC_SELFTEST");  /* B3-3a：binary64→TF40 编码与权威 oracle 逐位一致（ADR-01 v2 改名） */
      if(st&&*st) return tf40_selftest()?96:0; }
#endif /* __TRIRV__：binary64 位模式超 40-trit 词域，自检仅宿主列 */
    { const char*st=getenv("TRV_FPARSE_SELFTEST");   /* B3-4/U1-1：十进制文本→TF40 raw 三进制原生解析 */
      if(!st) st=getenv("TRV_F40PARSE_SELFTEST");    /* TF40 改名别名 */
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
                if(ai>=argc){
                    /* P0 清债：提前返回路径同样释放拼接缓冲与参数表（此前漏）。 */
                    for(int i=0;i<nf;i++) free(bufs[i]);
                    free(sizes); free(bufs);
                    fprintf(stderr,"-l needs file\n"); return 1;
                }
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
        free(sizes); free(bufs);   /* P0 清债：参数表本体退出期不再需要（36B/2 根除） */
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
    {   /* P0 清债（2026-12-27）：导入完成即释放路径串（宿主侧无后续读者）——
           此前每次含 .trvo/-l 输入的链接编译泄漏 N+1 个 strdup。 */
        for(int ti=0;ti<NTVOP;ti++) free(TRVO_PATHS[ti]);
        free(TRVO_PATHS); TRVO_PATHS=NULL; NTVOP=0; CAPTVOP=0;
    }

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
     * 这是栈方向决定的必要偏差）：argc@0 argv@8（argv 数组首地址，元素是
     * 指针，数组本身在 VM 构造的镜像里） */
    emit_label("_start");
    if(have_lsm){
        /* TriRV 形态（与 musl 签名的差异见 crt.c 头注释）：
         * __libc_start_main(argc, argv) —— main 在同一编译单元，
         * lsm 直接 JAL main，不需要 main 指针参数（避免了
         * "main 地址"这个编译期前向引用问题）。 */
        emit_ldst("LW", 10, 0, 0);            /* argc */
        emit_ldst("LW", 11, 8, 0);            /* argv 数组地址 */
        emit_jal(RA, "__libc_start_main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    } else {
        /* 直连链：也按 RISC-V main 约定传 argc/argv（envp 不传，兼容旧程序） */
        emit_ldst("LW", 10, 0, 0);            /* argc */
        emit_ldst("LW", 11, 8, 0);            /* argv */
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
        emit_ldst("LW", 11, 8, 0);
        emit_jal(RA, "__libc_start_main");
        emit_ri("ADDI", A7, ZERO, 93);
        emit0("ECALL");
    } else {
        emit_ldst("LW", 10, 0, 0);
        emit_ldst("LW", 11, 8, 0);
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

    /* TRVO 导出模式：独立函数 trvo_export（.trvo 中间格式，含边界索引预扫）。 */
    if(is_trvo) return trvo_export(argv[2]);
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
