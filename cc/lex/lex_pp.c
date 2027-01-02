// clang-format off
/* lex_pp.c —— SPLIT-CC SPLIT-1b：词法分析 + 预处理器段（从 cc/cc.c verbatim 迁出，2026-12-25）。
 *
 * 由 cc/cc.c unity include 保持自举单 TU；标准锁另按单文件独立 lint。
 * 本段是存量 cc/cc.c 的逐字搬移（CODING-STYLE 存量豁免；整文件 clang-format 会把 1,575 行
 * 膨至 3,081 行并改变自举堆形状），故本文件以 clang-format off 保留原排版；新增跨段接口见下。 */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wide.h"
#include "lex_kernel.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "ctx.h"

/* ===================== 词法分析 ===================== */
/* 40-trit 全精度整型：宿主 gcc 用 tri_wide；自举（trirv_cc 编自身）用
 * 原生 40-trit long（8 tryte）。0.1.20 去 tri_wide 依赖的抽象层。 */

typedef enum { TK_EOF,TK_ID,TK_NUM,TK_STR,TK_KW,TK_OP,TK_ERR } TokKind;   /* TK_ERR：词法层已报错的字面量（S4） */
/* W5.2 首片：诊断/词法统一用 SourceLoc（1 起始行、物理行内字节列）。Token 仍锁
 * 45 tryte（5×9 槽，W5.1 token 段锁）：行号留 Token.line，列号复用该 kind 的死槽
 * （TK_STR 用 numw，其余用 slen），只经 tok_srcloc() 读取。 */
typedef struct { int line; int col; } SourceLoc;
/* 枚举常量（B7-e）：enum 成员 → 编译期值，迁入统一表 SK_ENUMC——parse_type 注册、
 * parse_primary / named_const 查找；获得真块作用域（出块 sym_close 截断，反向扫描 =
 * 内层遮蔽外层）。原 LEX.ENUMC 平表（256 定容硬上限）退役。 */
typedef struct {
    TokKind kind;
    tri_wide numw;      /* TK_NUM 全 40-trit 精度；TK_STR 时存列号（SourceLoc 紧凑槽） */
    char *s;            /* TK_ID/TK_KW/TK_OP 文本, TK_STR 解码字节 */
    int slen;           /* TK_STR 长度；其余 kind 存列号（SourceLoc 紧凑槽） */
    int line;           /* 源行号（0=未记，tok_push 用 LEXLINE 补） */
} Token;
/* ---- token 分段表（3a-1b-1；W5.1 按需流式）----
 * 4096 token/段；tok_at 按需触发 lex_more，tok_release 在 parse 边界回收已消费整段。 */
#define TOK_SEG_SIZE 4096                    /* 4096 token/段（设计稿 §二）。显式十进制：TriRV 的 << 是×3^k（三值移位），1<<12=3^12 会把段放大 129.7 倍 */
#define TOK_SEG_MAX   512                    /* 512×4096=2,097,152 token；超帽硬报错 */
typedef struct { Token *tok; int cap; int base; } TokSeg;
/* ---- 模块状态 LEX（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 LEX.<成员>（不写 CX.xxx->）。 */
typedef struct LexState {
    TokSeg SEG[TOK_SEG_MAX];
    int NSEG;
    int NTOK;
    int IPOS;
    int LEXLINE;
    int LEXCOL;       /* W5.2 首片：当前 token 的 1 起始列号 */
    const char *LINESTART; /* W5.2 首片：当前物理行首（列号=指针差+1） */
    int ANON_SEQ;
    char **STAB;
    unsigned STABC;
    unsigned STABN;
    int FLOAT_SEEN;   /* 本文件出现过浮点类型名（parse_type 置位）：语义走查 fsem 的总开关 */
    const char *P;    /* W5.1：流式 lex 当前扫描位置（源文本在 parse 期保活） */
    int LEX_DONE;     /* W5.1：EOF token 已入流 */
    int LEX_BAD;      /* W5.1：词法当前逻辑行已报错（与 parser 的 CX.diag.bad 隔离） */
    int SEG_LIVE;     /* W5.1：当前存活 token 段数 */
    int SEG_LIVE_PEAK;/* W5.1：存活 token 段数峰值（×184,320 = token 段内存峰值） */
    tri_uw LITLIM;    /* 字面量上界（host 3^40-1 / guest TRI_UMAX） */
} LexState;
static LexState LEX;          /* 零初始化；非零默认值见 cx_init() */
static Token TOK_NIL;         /* 越界读哨兵：零初始化即 kind=TK_EOF、s=NULL、slen=0、line=0 */

/* 回溯保存栈（设计稿 §三）：元素是 int 下标（不是 Token*），与分段表天然兼容。
 * TOK_SAVE()/TOK_SAVE_AT(p) 压栈；TOK_RESTORE() 弹栈并写回 IPOS；TOK_DROP() 只弹栈不写回
 * （快路径成功后丢弃保存点）。栈满/栈空都是内部一致性错误，硬报错。 */
static int TOK_SAVED[32];
static int TOK_SP;
static void tok_internal_fatal(const char*w){ fprintf(stderr,"trirv_cc: internal: %s\n",w); exit(1); }
static void tok_save_at(int pos){
    if(TOK_SP>=32) tok_internal_fatal("token save stack overflow");
    TOK_SAVED[TOK_SP++]=pos;
}
static void tok_restore(void){
    if(TOK_SP<=0) tok_internal_fatal("token save stack underflow");
    LEX.IPOS=TOK_SAVED[--TOK_SP];
}
static void tok_drop(void){
    if(TOK_SP<=0) tok_internal_fatal("token save stack underflow");
    TOK_SP--;
}
#define TOK_SAVE()     tok_save_at(LEX.IPOS)
#define TOK_SAVE_AT(p) tok_save_at(p)
#define TOK_RESTORE()  tok_restore()
#define TOK_DROP()     tok_drop()
static void lex_more(int need);   /* W5.1：按需推进词法，直到已有 need 个 token 或 EOF */
/* 段表访问器：越界/空洞一致地返回 &TOK_NIL（TK_EOF、s=NULL）——旧实现的越界读是 UB。
 * W5.1：i 超出已产生 token 时按需推进 lexer（不再在 parse 前一次性分配全部段）。 */
static Token *tok_at(int i){
    int s, off;
    if(i>=0&&i>=LEX.NTOK&&!LEX.LEX_DONE) lex_more(i+1);
    if(i<0||i>=LEX.NTOK) return &TOK_NIL;
    s=i/TOK_SEG_SIZE; off=i%TOK_SEG_SIZE;
    if(s>=LEX.NSEG||!LEX.SEG[s].tok||off>=LEX.SEG[s].cap) return &TOK_NIL;
    return &LEX.SEG[s].tok[off];
}
/* 1b-1-release：语句/顶层声明边界回收已消费的整段。只在保存栈为空且无前端诊断时执行
 * （错误恢复可能回看更早的 token）；下界 = IPOS-12（tok_context 的诊断回看窗口）。
 * 只 free 整段，当前段与之后段保留；释放出的空洞供 AST/记录分配复用。 */
int TOK_SEG_FREED;
static void tok_release(void){
    int limit, s, i;
    if(TOK_SP!=0||CX.diag.count!=0) return;
    limit=LEX.IPOS-12;
    if(limit<=0) return;
    s=limit/TOK_SEG_SIZE;
    if(s>LEX.NSEG) s=LEX.NSEG;
    for(i=0;i<s;i++){
        if(LEX.SEG[i].tok&&LEX.SEG[i].base+LEX.SEG[i].cap<=limit){
            free(LEX.SEG[i].tok); LEX.SEG[i].tok=NULL; LEX.SEG[i].cap=0; LEX.SEG[i].base=0;
            LEX.SEG_LIVE--; TOK_SEG_FREED++;
        }
    }
}
static int isid0(int c){ return lex_id_start((unsigned char)c,LEX_DIALECT_C); }
static int isidc(int c){ return lex_id_cont((unsigned char)c,LEX_DIALECT_C); }

static void tok_push(Token t){
    int s, off;
    if(!t.line) t.line=LEX.LEXLINE;
    if(t.kind==TK_STR) t.numw=(tri_wide)LEX.LEXCOL; else t.slen=LEX.LEXCOL;
    s=LEX.NTOK/TOK_SEG_SIZE; off=LEX.NTOK%TOK_SEG_SIZE;
    if(s>=TOK_SEG_MAX) tok_internal_fatal("token segment table exhausted");
    if(!LEX.SEG[s].tok){
        LEX.SEG[s].tok=malloc((size_t)TOK_SEG_SIZE*sizeof(Token));
        if(!LEX.SEG[s].tok) tok_internal_fatal("out of memory (token segment)");
        LEX.SEG[s].cap=TOK_SEG_SIZE;
        LEX.SEG[s].base=s*TOK_SEG_SIZE;
        LEX.SEG_LIVE++;
        if(LEX.SEG_LIVE>LEX.SEG_LIVE_PEAK) LEX.SEG_LIVE_PEAK=LEX.SEG_LIVE;
        if(LEX.NSEG<=s) LEX.NSEG=s+1;
    }
    LEX.SEG[s].tok[off]=t;
    LEX.NTOK++;
}
static int is_kw(const char*s){ return lex_is_keyword(s,LEX_DIALECT_C); }
#ifdef TRV_LEX_PP_UNITY
static void alias_add(const char*a,const char*b);
static void weakg_add(const char*n);   /* 弱别名注册（定义见 find_label 区）*/
#else
void alias_add(const char*a,const char*b);
void weakg_add(const char*n);
#endif

/* ===================== 0.1.15 预处理器 =====================
 * 行指令：define/undef/include/ifdef/ifndef/if/else/elif/endif/pragma。
 * 对象宏/函数宏展开（深度帽 64）；#include 相对当前文件 + -I 搜索；
 * 找不到的头文件=硬错误（2026-12-04）。
 * 宏状态按源文件重置（每个源文件=独立预处理单元）。
 * 2026-12-05：C99 变参宏（`...`/`__VA_ARGS__`、GNU `args...`、`, ## __VA_ARGS__`）。
 * 此前形参表遇非标识符字符（`...` 即是）原地死循环——c-testsuite 00083/84/85/97
 * 四例 >300s 不返回（语料门禁跑的是 tri-tcc，未覆盖）。同批改诚实：宏名/形参名
 * 超长、形参数 >16 硬错误（此前静默截断）；宏表与宏体动态化（此前第 513 个宏、
 * 宏体第 4096 字节起静默丢弃）。 */
typedef struct { char *name; char *body; int funclike;
                 char *params[16]; int nparams;
                 int variadic; char vaname[128];   /* `...`=__VA_ARGS__；GNU `name...`=name */
               } PMacro;
/* ---- 模块状态 PP（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 PP.<成员>（不写 CX.xxx->）。 */
/* W5.2-3 / B3-1：SourceMap 旁路表（不进入 Token；默认关、零分配；仅 TRV_DIAG_COL/TRV_CTX 可见）。 */
typedef struct { int key; int file_id; int parent; int src_line; int depth; int flags; } SrcMapEnt;
typedef struct { const char *name; } SmFile;
static SrcMapEnt *SMAP;
static int NSM, CAPSM;
static SmFile *SMF;
static int NSMF, CAPSMF;
static int SM_ON, SM_KEY, SM_FRAME[65];
static int sm_wanted(void);
static int sm_file_id(const char *path);
static void sm_mark(int src_line, int depth, int flags);
static int sm_lookup(int line, int *file_id, int *src_line, int *depth, int *flags, int *parent);
static const char *sm_file_name(int id);
static void sm_show(int line);
static void sm_free(void);
typedef struct PpState {
    PMacro *PMACROS;
    int NPMAC;
    int CAPPMAC;
    char *PP_INC[16];
    int NPPINC;
    const char *PP_DIR;
    char *PP_OUT;
    int out_n;
    int PP_CAP;
    /* 当前预处理文件名/物理行号（include 缺失等诊断用）。递归进入 #include 时
     * 由调用者保存并在返回后恢复；续行按物理行计数，诊断行号与源文件一致。 */
    const char *PP_FILE;
    int PP_LINE;
} PpState;
static PpState PP;          /* 零初始化；非零默认值见 cx_init() */

static PMacro *pp_new_macro(const char *name, const char *body);

static char* pp_strdup(const char*s){
    int n=strlen(s); char*p=malloc(n+1); memcpy(p,s,n+1); return p;
}
static void pp_putc(char **out,int *n,int *cap,char c){
    if(*n+1>=*cap){ *cap=*cap?*cap*2:4096; *out=realloc(*out,*cap); }
    (*out)[(*n)++]=c; (*out)[*n]=0;
}
static void pp_puts(char **out,int *n,int *cap,const char*s){
    while(*s) pp_putc(out,n,cap,*s++);
}
static PMacro* pp_find(const char*name){
    for(int i=PP.NPMAC-1;i>=0;i--) if(!strcmp(PP.PMACROS[i].name,name)) return &PP.PMACROS[i];
    return NULL;
}
static void pp_undef(const char*name){
    for(int i=PP.NPMAC-1;i>=0;i--) if(!strcmp(PP.PMACROS[i].name,name)){
        free(PP.PMACROS[i].name); free(PP.PMACROS[i].body);
        for(int k=0;k<PP.PMACROS[i].nparams;k++) free(PP.PMACROS[i].params[k]);
        PP.PMACROS[i]=PP.PMACROS[--PP.NPMAC]; return;
    }
}
static char* pp_readfile(const char*path){
    FILE*fp=fopen(path,"r"); if(!fp) return NULL;
    fseek(fp,0,SEEK_END); long sz=ftell(fp); fseek(fp,0,SEEK_SET);
    char*buf=malloc((size_t)sz+2);
    if(!buf){ fclose(fp); return NULL; }
    if(fread(buf,1,(size_t)sz,fp)!=(size_t)sz){ fclose(fp); free(buf); return NULL; }
    buf[sz]=0; fclose(fp); return buf;
}
static char* pp_dirname(const char*path){
    const char*sl=strrchr(path,'/');
    if(!sl) return pp_strdup(".");
    int n=(int)(sl-path); char*d=malloc(n+1); memcpy(d,path,n); d[n]=0; return d;
}
static int pp_isid0(int c){ return isalpha(c)||c=='_'; }
static int pp_isidc(int c){ return isalnum(c)||c=='_'; }

static void pp_expand(const char *s, int depth, char **out, int *n, int *cap);

/* 函数宏实参：按顶层逗号切分（字符串/括号感知）。
 * 返回实参数；超过 max 返回 -1（此前第 max+1 个起静默丢弃）。
 * 2026-12-06：末尾空实参入列——`F(x,)` 的第二个实参是空（此前逗号后循环即退，实参数少一个、
 * 整个调用不展开）。 */
static int pp_split_args(const char *s, char **args, int max){
    int n=0; const char *p=s; int cont=1;      /* cont：上一个实参以逗号结束，后面还有一个 */
    if(!*s) return 0;
    while(cont && n<max){
        char *a=malloc(strlen(p)+1); int k=0, dep=0; char q=0; cont=0;
        while(*p){
            char c=*p;
            if(q){ a[k++]=c; if(c=='\\'&&p[1]){ a[k++]=*++p; } else if(c==q) q=0; p++; continue; }
            if(c=='"'||c=='\''){ q=c; a[k++]=c; p++; continue; }
            if(c=='('){ dep++; a[k++]=c; p++; continue; }
            if(c==')'){ dep--; a[k++]=c; p++; continue; }
            if(c==','&&dep==0){ p++; cont=1; break; }
            a[k++]=c; p++;
        }
        a[k]=0; args[n++]=a;
    }
    if(*p||cont){ for(int i=0;i<n;i++) free(args[i]); return -1; }
    return n;
}
/* 保证 out 还能再写 extra 个字符（含结尾 NUL）。 */
static void pp_reserve(char **out,int *n,int *cap,int extra){
    if(*n+extra+1>*cap){
        int nc=*cap?*cap:1024; while(*n+extra+1>nc) nc*=2;
        *out=realloc(*out,(size_t)nc); *cap=nc;
    }
}
/* 实参原文去首尾空白后写入。 */
static void pp_put_raw(char **out,int *n,int *cap,const char *a){
    int len=(int)strlen(a);
    while(len>0&&(a[0]==' '||a[0]=='\t'||a[0]=='\n')){ a++; len--; }
    while(len>0&&(a[len-1]==' '||a[len-1]=='\t'||a[len-1]=='\n')) len--;
    pp_reserve(out,n,cap,len);
    memcpy((*out)+*n,a,(size_t)len); *n+=len; (*out)[*n]=0;
}
/* `# 形参` → 字符串字面量（C11 6.10.3.2）：实参取未展开的原文；去首尾空白，中间空白序列压成一个
 * 空格；字符常量与字符串字面量里的 " 与 \ 前各补一个反斜杠。 */
static void pp_stringize(char **out,int *n,int *cap,const char *a){
    const char *p=a; char q=0; int esc=0, sp=0;
    while(*p==' '||*p=='\t'||*p=='\n') p++;
    pp_putc(out,n,cap,'"');
    for(; *p; p++){
        char c=*p;
        if(q){
            if(c=='\\'){ pp_putc(out,n,cap,'\\'); pp_putc(out,n,cap,'\\'); esc=p[1]!=0; continue; }
            if(c=='"'||c=='\''){ pp_putc(out,n,cap,'\\'); pp_putc(out,n,cap,c); if(!esc&&c==q) q=0; esc=0; continue; }
            pp_putc(out,n,cap,c); esc=0; continue;
        }
        if(c=='"'||c=='\''){
            q=c; if(sp){ pp_putc(out,n,cap,' '); sp=0; }
            pp_putc(out,n,cap,'\\'); pp_putc(out,n,cap,c); continue;
        }
        if(c==' '||c=='\t'||c=='\n'){ sp=1; continue; }
        if(sp){ pp_putc(out,n,cap,' '); sp=0; }
        pp_putc(out,n,cap,c);
    }
    pp_putc(out,n,cap,'"');
}
/* 宏体里 `#` 之后是不是形参：是则字符串化并返回宏体里的新位置，否则返回 NULL。 */
static const char *pp_hash_param(const char *p, char **params, int np, char **args,
                                 char **out, int *n, int *cap){
    const char *q=p+1; while(*q==' '||*q=='\t') q++;
    if(pp_isid0((unsigned char)*q)){
        const char *e=q; while(pp_isidc((unsigned char)*e)) e++;
        int len=(int)(e-q);
        if(len<255){ char name[256]; memcpy(name,q,(size_t)len); name[len]=0;
            for(int i=0;i<np;i++) if(!strcmp(params[i],name)){
                pp_stringize(out,n,cap,args[i]); return e; } }
    }
    return NULL;
}
/* 粘接结果必须是一个合法的预处理记号：标识符 / pp-数（可带前导 `.`）、2–3 字符的多字符运算符、
 * 或「编码前缀 + 字面量」。否则是未定义行为——clang 报错，这里同样报错而不是编出坏记号。 */
static int pp_paste_ok(const char *s,int len){
    static const char *ops[]={"<<=",">>=","...","==","!=","<=",">=","&&","||","<<",">>","++","--","->",
        "*=","/=","%=","+=","-=","&=","^=","|=","##",NULL};
    int allid=1, k=(s[0]=='.')?1:0;
    if(len<=1) return 1;
    for(int i=k;i<len;i++) if(!pp_isidc((unsigned char)s[i])){ allid=0; break; }
    if(allid) return 1;
    for(int i=0;ops[i];i++) if((int)strlen(ops[i])==len&&!memcmp(ops[i],s,(size_t)len)) return 1;
    if((s[0]=='L'||s[0]=='u'||s[0]=='U')&&(s[1]=='"'||s[1]=='\'')) return 1;
    if(len>2&&!memcmp(s,"u8",2)&&(s[2]=='"'||s[2]=='\'')) return 1;
    return 0;
}
/* 函数宏宏体替换：形参名 → 实参展开（C11 6.10.3）。
 *  - `# 形参` → 字符串字面量（pp_stringize），实参取未展开的原文；
 *  - `a ## b` → 粘接：左操作数是输出里已写入的最后一个记号，右操作数是形参（取未展开的实参原文）
 *    或下一个记号；形参后紧跟 `##` 时它自己也取原文、不展开（粘接之后才由再扫描展开）。
 *    GNU 逗号粘贴惯用法 `, ## __VA_ARGS__`：变参为空时连同前面的逗号一并吃掉；非空时不校验
 *    粘接结果（逗号紧贴变参原文，写出来的程序不变）。
 *  2026-12-06（M2-2）之前 # 与 ## 只是原样抄进输出，`#define S(x) #x` 与一般 `a##b` 都编不过
 *  （词法层报内部转储 / `expect ';' got 'end of file'`）。宏体的字符串字面量是单个记号：里面的
 *  内容不参与形参替换。 */
static void pp_subst(const char *body, char **params, int np, char **args,
                     char **out, int *n, int *cap, int depth, int isobj){
    const char *p=body; int seen=0;          /* seen：## 之前宏体里已有记号 */
    while(*p){
        if(*p=='"'||*p=='\''){
            char q=*p; pp_putc(out,n,cap,*p++);
            while(*p){
                if(*p=='\\'&&p[1]){ pp_putc(out,n,cap,*p++); pp_putc(out,n,cap,*p++); continue; }
                pp_putc(out,n,cap,*p); if(*p==q){ p++; break; } p++;
            }
            seen=1; continue;
        }
        if(p[0]=='#'&&p[1]=='#'){
            const char *r=p+2; while(*r==' '||*r=='\t') r++;
            const char *rt=r; int rlen=0;
            if(pp_isid0((unsigned char)*r)){
                const char *e=r; while(pp_isidc((unsigned char)*e)) e++;
                int len=(int)(e-r); char name[256]; int hit=-1;
                if(len<255){ memcpy(name,r,(size_t)len); name[len]=0;
                    for(int i=0;i<np;i++) if(!strcmp(params[i],name)){ hit=i; break; } }
                if(hit>=0){ rt=args[hit]; rlen=(int)strlen(rt); }
                else { rt=r; rlen=len; }
                p=e;
            } else if(*r){ rt=r; rlen=1; p=r+1; }
            else { cx_errorf("error: '##' cannot appear at end of macro expansion\n"); break; }
            if(!seen){ cx_errorf("error: '##' cannot appear at start of macro expansion\n"); }
            while(rlen>0&&(*rt==' '||*rt=='\t'||*rt=='\n')){ rt++; rlen--; }
            while(rlen>0&&(rt[rlen-1]==' '||rt[rlen-1]=='\t'||rt[rlen-1]=='\n')) rlen--;
            int e=*n; while(e>0&&((*out)[e-1]==' '||(*out)[e-1]=='\t'||(*out)[e-1]=='\n')) e--;
            int b=e; while(b>0&&pp_isidc((unsigned char)(*out)[b-1])) b--;
            if(b==e&&e>0) b=e-1;
            if(rlen>0){
                if(e>b&&!(e-b==1&&(*out)[b]==',')){
                    char cat[600]; int slen=e-b+rlen;
                    if(slen>=(int)sizeof(cat)){ fprintf(stderr,"error: pasted token too long\n"); exit(1); }
                    memcpy(cat,(*out)+b,(size_t)(e-b)); memcpy(cat+(e-b),rt,(size_t)rlen);
                    if(!pp_paste_ok(cat,slen)){
                        cx_errorf("error: pasting formed '%.*s', an invalid preprocessing token\n",
                                slen>200?200:slen,cat); rlen=0;
                    }
                }
                pp_reserve(out,n,cap,rlen);
                memmove((*out)+e+rlen,(*out)+e,(size_t)(*n-e+1));
                memcpy((*out)+e,rt,(size_t)rlen);
                *n+=rlen;
            } else if(e-b==1&&(*out)[b]==','){
                memmove((*out)+b,(*out)+e,(size_t)(*n-e+1)); *n-=e-b;
            }
            continue;
        }
        if(*p=='#'){
            if(isobj){ pp_putc(out,n,cap,*p++); seen=1; continue; }   /* 对象宏里 `#` 是普通记号 */
            const char *nx=pp_hash_param(p,params,np,args,out,n,cap);
            if(!nx){ cx_errorf("error: '#' is not followed by a macro parameter\n"); pp_putc(out,n,cap,*p++); continue; }
            p=nx; seen=1; continue;
        }
        if(pp_isid0((unsigned char)*p)){
            const char *q=p; while(pp_isidc((unsigned char)*q)) q++;
            int len=(int)(q-p); char name[256];
            seen=1;
            if(len<255){ memcpy(name,p,len); name[len]=0;
                int hit=-1;
                for(int i=0;i<np;i++) if(!strcmp(params[i],name)){ hit=i; break; }
                if(hit>=0){
                    const char *r=q; while(*r==' '||*r=='\t') r++;
                    if(r[0]=='#'&&r[1]=='#') pp_put_raw(out,n,cap,args[hit]);   /* 粘接的左操作数：原文 */
                    else pp_expand(args[hit], depth+1, out, n, cap);
                    p=q; continue; }
            }
            while(p<q) pp_putc(out,n,cap,*p++);
            continue;
        }
        if(*p!=' '&&*p!='\t'&&*p!='\n') seen=1;
        pp_putc(out,n,cap,*p++);
    }
}
/* __VA_OPT__(…) 改写：keep=0 删除整个构造；keep=1 换成括号内内容（括号按平衡配对，
 * 跳过其中的字符串/字符字面量）。不含该构造时返回 NULL。 */
static char* pp_va_opt(const char*body,int keep){
    char*out=NULL; int on=0,ocap=0;
    const char*p=body;
    if(!strstr(body,"__VA_OPT__")) return NULL;
    pp_putc(&out,&on,&ocap,0); on=0;
    while(*p){
        if(*p=='"'||*p=='\''){
            char q=*p; pp_putc(&out,&on,&ocap,*p++);
            while(*p){ pp_putc(&out,&on,&ocap,*p);
                if(*p=='\\'&&p[1]){ p++; pp_putc(&out,&on,&ocap,*p); }
                else if(*p==q){ p++; break; }
                p++; }
            continue;
        }
        if(!strncmp(p,"__VA_OPT__",10)&&!pp_isidc((unsigned char)p[10])){
            const char*q=p+10; while(*q==' '||*q=='\t')q++;
            if(*q=='('){
                int d=0; char qq=0; const char*st=q; const char*e=q;
                while(*e){
                    char c=*e;
                    if(qq){ if(c=='\\'&&e[1]) e++; else if(c==qq) qq=0; e++; continue; }
                    if(c=='"'||c=='\''){ qq=c; e++; continue; }
                    if(c=='(') d++;
                    else if(c==')'){ d--; if(!d){ e++; break; } }
                    e++;
                }
                if(d==0){
                    if(keep){ const char*i=st+1; while(i<e-1) pp_putc(&out,&on,&ocap,*i++); }
                    p=e; continue;
                }
            }
        }
        pp_putc(&out,&on,&ocap,*p++);
    }
    return out;
}
/* t 指向调用实参表的左括号：返回配对右括号之后的位置（括号平衡，跳过字符串/字符字面量）；
 * 不配对返回 NULL。 */
static const char *pp_call_end(const char *t){
    const char *u=t+1; int d=1; char q=0;
    while(*u&&d>0){
        char c=*u;
        if(q){ if(c=='\\'&&u[1]) u++; else if(c==q) q=0; u++; continue; }
        if(c=='"'||c=='\''){ q=c; u++; continue; }
        if(c=='(') d++; else if(c==')'){ d--; if(!d) break; }
        u++;
    }
    return d==0?u+1:NULL;
}
/* 文本 s[0..len) 末尾的标识符是不是函数式宏名：是则返回该宏。 */
static PMacro *pp_tail_funclike(const char *s,int len){
    int e=len; while(e>0&&(s[e-1]==' '||s[e-1]=='\t')) e--;
    int b=e; while(b>0&&pp_isidc((unsigned char)s[b-1])) b--;
    if(e>b&&e-b<255){
        char nm[256]; memcpy(nm,s+b,(size_t)(e-b)); nm[e-b]=0;
        PMacro *m=pp_find(nm);
        if(m&&m->funclike) return m;
    }
    return NULL;
}
/* 预定义名 __LINE__ / __FILE__（C11 6.10.8.1；M2-3a B5）：用户没有 #define 它们时，由预处理器按当前行号、
 * 当前文件名替换——不是登记在宏表里的宏，所以 #line 改过的行号与文件名、#include 进来的头文件都自然生效。
 * 返回替换文本（调用方释放）；不是这两个名字返回 NULL。不建模 #undef __LINE__。 */
static char *pp_predef(const char *name){
    char *b; const char *c; size_t n=3;
    if(!strcmp(name,"__LINE__")){ b=malloc(16); if(b) snprintf(b,16,"%d",PP.PP_LINE); return b; }
    if(strcmp(name,"__FILE__")) return NULL;
    for(c=PP.PP_FILE?PP.PP_FILE:"";*c;c++) n+=(*c=='"'||*c=='\\')?2:1;
    b=malloc(n); if(!b) return NULL;
    char *w=b; *w++='"';
    for(c=PP.PP_FILE?PP.PP_FILE:"";*c;c++){ if(*c=='"'||*c=='\\') *w++='\\'; *w++=*c; }
    *w++='"'; *w=0;
    return b;
}
static void pp_expand(const char *s, int depth, char **out, int *n, int *cap){
    if(depth>64){ fprintf(stderr,"macro expansion too deep\n"); exit(1); }
    const char *p=s;
    while(*p){
        if(*p=='"'||*p=='\''){
            char q=*p; pp_putc(out,n,cap,*p++);
            while(*p){ pp_putc(out,n,cap,*p);
                if(*p=='\\'&&p[1]){ p++; pp_putc(out,n,cap,*p); }
                else if(*p==q){ p++; break; }
                p++;
            }
            continue;
        }
        if(p[0]=='/'&&p[1]=='/'){ while(*p&&*p!='\n') pp_putc(out,n,cap,*p++); continue; }
        if(p[0]=='/'&&p[1]=='*'){ pp_putc(out,n,cap,*p++); pp_putc(out,n,cap,*p++);
            while(*p&&!(p[0]=='*'&&p[1]=='/')) pp_putc(out,n,cap,*p++);
            if(*p){ pp_putc(out,n,cap,*p++); pp_putc(out,n,cap,*p++); } continue; }
        if(pp_isid0((unsigned char)*p)){
            const char *q=p; while(pp_isidc((unsigned char)*q)) q++;
            int len=(int)(q-p); char name[256];
            if(len>=255){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            memcpy(name,p,len); name[len]=0;
            PMacro *m=pp_find(name);
            if(!m){ char *pd=pp_predef(name);        /* __LINE__ / __FILE__：按当前行号、文件名替换 */
                     if(pd){ pp_expand(pd,depth+1,out,n,cap); free(pd); p=q; continue; } }
            if(!m){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            if(!m->funclike){
                /* 对象宏里的 `##` 同样粘接（C11 6.10.3.3；`#` 在对象宏里是普通记号）。绝大多数对象宏
                 * 不含 ##：先 strstr 再走替换路径，不给每次展开添分配。 */
                char *sub=NULL; int sn=0, scap=0; const char *body=m->body;
                if(strstr(body,"##")){
                    pp_putc(&sub,&sn,&scap,0); sn=0;
                    pp_subst(body,NULL,0,NULL,&sub,&sn,&scap,depth+1,1);
                    body=sub;
                }
                /* 替换列表末尾是函数式宏名、实参在其后的源码里（`#define NAME F2` +
                 * `NAME(11)`）：把调用接到替换文本后面整体再展开（C11 6.10.3.4 的「连同其后各
                 * 预处理记号再扫描」）。此前 F2 被孤立展开、后面的 (11) 原样留下，到链接期才报
                 * undefined reference。 */
                const char *t=q; while(*t==' '||*t=='\t') t++;
                int bl=(int)strlen(body); const char *ce=NULL;
                if(*t=='('&&pp_tail_funclike(body,bl)) ce=pp_call_end(t);
                if(ce){
                    char *comb=malloc((size_t)(bl+1+(ce-t)+1));
                    if(!comb){ fprintf(stderr,"oom\n"); exit(1); }
                    memcpy(comb,body,(size_t)bl); comb[bl]=' ';
                    memcpy(comb+bl+1,t,(size_t)(ce-t)); comb[bl+1+(ce-t)]=0;
                    pp_expand(comb,depth+1,out,n,cap); free(comb); free(sub); p=ce; continue;
                }
                pp_expand(body, depth+1, out, n, cap); free(sub); p=q; continue;
            }
            const char *r=q; while(*r==' '||*r=='\t') r++;
            if(*r!='('){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            /* 解析实参（括号平衡） */
            r++; const char *argstart=r; int dep=1; char qq=0;
            while(*r&&dep>0){
                char c=*r;
                if(qq){ if(c=='\\'&&r[1]) r++; else if(c==qq) qq=0; r++; continue; }
                if(c=='"'||c=='\''){ qq=c; r++; continue; }
                if(c=='(') dep++; else if(c==')'){ dep--; if(!dep) break; }
                r++;
            }
            if(dep!=0){ while(p<q) pp_putc(out,n,cap,*p++); continue; }
            char *argtext=malloc((size_t)(r-argstart)+1);
            memcpy(argtext,argstart,(size_t)(r-argstart)); argtext[r-argstart]=0;
            char *args[16]; int na=0;
            if(*argtext) na=pp_split_args(argtext,args,16);
            else if(m->nparams==1&&!m->variadic){ args[0]=pp_strdup(""); na=1; }   /* `F()`：一个空实参 */
            /* 实参数须等于形参数；变参宏：≥ 具名形参数（多出的并入变参） */
            if(na<0 || !((!m->variadic&&na==m->nparams)||(m->variadic&&na>=m->nparams))){
                while(p<q) pp_putc(out,n,cap,*p++);
                for(int i=0;i<na;i++) free(args[i]);
                free(argtext); continue;
            }
            char *params2[18]; char *args2[18]; int np2=m->nparams; char *vatext=NULL;
            for(int i=0;i<m->nparams;i++){ params2[i]=m->params[i]; args2[i]=args[i]; }
            if(m->variadic){
                int len=0; for(int i=m->nparams;i<na;i++) len+=(int)strlen(args[i])+2;
                vatext=malloc((size_t)len+1); if(!vatext){ fprintf(stderr,"oom\n"); exit(1); }
                vatext[0]=0;
                {   /* P0 清债（2026-12-27）：手动拼接替代 strcat——vatext 是精确尺寸缓冲，
                       行为逐字节等价（off 计入分隔符与实参）；消除 unbounded_strfmt ×2。 */
                    size_t voff=0;
                    for(int i=m->nparams;i<na;i++){
                        if(i>m->nparams){ memcpy(vatext+voff,", ",2); voff+=2; }
                        size_t al=strlen(args[i]); memcpy(vatext+voff,args[i],al); voff+=al;
                    }
                    vatext[voff]=0;
                }
                params2[np2]=m->vaname; args2[np2]=vatext; np2++;
            }
            /* __VA_OPT__(…)（C23 6.10.5.2）：变参实参为空 → 整体消失；否则换成括号内内容。
             * 此前被当普通标识符原样留在输出里（2026-12-05 覆盖面探针）。 */
            char *vo=NULL;
            if(m->variadic&&strstr(m->body,"__VA_OPT__")){
                int keep=0; const char*vt;
                for(vt=vatext;vt&&*vt;vt++) if(*vt!=' '&&*vt!='\t'){ keep=1; break; }
                vo=pp_va_opt(m->body,keep);
            }
            char *sub=NULL; int sn=0, scap=0; pp_putc(&sub,&sn,&scap,0); sn=0;
            pp_subst(vo?vo:m->body,params2,np2,args2,&sub,&sn,&scap,depth+1,0);
            /* 替换列表末尾拼出的函数式宏名，实参在其后的源码里——`CAT(F,2)(11)` → `F2(11)`：
             * 把紧跟的调用接到替换文本后面整体再展开，并把读指针推到该调用之后。 */
            {   const char *t=r+1; while(*t==' '||*t=='\t') t++;
                if(*t=='('&&pp_tail_funclike(sub,sn)){
                    const char *ce=pp_call_end(t);
                    if(ce){
                        char *comb=malloc((size_t)(sn+1+(ce-t)+1));
                        if(!comb){ fprintf(stderr,"oom\n"); exit(1); }
                        memcpy(comb,sub,(size_t)sn); comb[sn]=' ';
                        memcpy(comb+sn+1,t,(size_t)(ce-t)); comb[sn+1+(ce-t)]=0;
                        free(sub); sub=comb; r=ce-1;      /* 下方统一的 p=r; if(*p==')') p++ */
                    }
                }
            }
            pp_expand(sub,depth+1,out,n,cap);
            free(sub); free(vo); free(argtext); free(vatext);
            for(int i=0;i<na;i++) free(args[i]);
            p=r; if(*p==')') p++;
            continue;
        }
        pp_putc(out,n,cap,*p++);
    }
}

/* #if 表达式：defined(X) → 1/0；宏展开；四则/比较/逻辑 */
static long long pp_expr(const char **pp);
static long long pp_primary(const char **pp){
    const char *p=*pp;
    while(*p==' '||*p=='\t') p++;
    if(*p=='('){ p++; long long v=pp_expr(&p); while(*p==' ')p++; if(*p==')')p++; *pp=p; return v; }
    if(*p=='!'){ p++; *pp=p; return !pp_primary(pp); }
    if(*p=='-'){ p++; *pp=p; return -pp_primary(pp); }
    if(isdigit((unsigned char)*p)){ long long v=0; while(isdigit((unsigned char)*p)){ v=v*10+(*p-'0'); p++; }
        while(*p=='u'||*p=='U'||*p=='l'||*p=='L') p++;   /* 整型后缀（2026-12-05：此前不跳，
                            `0L + 1` 的 "L" 截断表达式 → 结果 0） */
        *pp=p; return v; }
    if(pp_isid0((unsigned char)*p)){
        const char*q=p; while(pp_isidc((unsigned char)*q))q++;
        char nm[256]; int len=(int)(q-p); if(len>255)len=255; memcpy(nm,p,len); nm[len]=0;
        *pp=q; PMacro*m=pp_find(nm); char*pd=NULL;
        if(!m){ pd=pp_predef(nm); if(!pd) return 0; }   /* #if __LINE__ … */
        char*sub=NULL; int sn=0,scap=0; pp_putc(&sub,&sn,&scap,0); sn=0;
        pp_expand(m?m->body:pd,1,&sub,&sn,&scap); free(pd);
        const char*sp=sub; long long v=pp_expr(&sp); free(sub); return v;
    }
    *pp=p; return 0;
}
static long long pp_mul(const char **pp){
    long long v=pp_primary(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(*p=='*'){ p++; *pp=p; v*=pp_primary(pp); }
        else if(*p=='/'){ p++; *pp=p; long long b=pp_primary(pp); if(b) v/=b; }
        else if(*p=='%'){ p++; *pp=p; long long b=pp_primary(pp); if(b) v%=b; }
        else break; }
    return v;
}
static long long pp_add(const char **pp){
    long long v=pp_mul(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(*p=='+'){ p++; *pp=p; v+=pp_mul(pp); }
        else if(*p=='-'){ p++; *pp=p; v-=pp_mul(pp); }
        else break; }
    return v;
}
static long long pp_cmp(const char **pp){
    long long v=pp_add(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(!strncmp(p,"<=",2)){ p+=2; *pp=p; v=v<=pp_add(pp); }
        else if(!strncmp(p,">=",2)){ p+=2; *pp=p; v=v>=pp_add(pp); }
        else if(*p=='<'){ p++; *pp=p; v=v<pp_add(pp); }
        else if(*p=='>'){ p++; *pp=p; v=v>pp_add(pp); }
        else if(!strncmp(p,"==",2)){ p+=2; *pp=p; v=v==pp_add(pp); }
        else if(!strncmp(p,"!=",2)){ p+=2; *pp=p; v=v!=pp_add(pp); }
        else break; }
    return v;
}
static long long pp_and(const char **pp){
    long long v=pp_cmp(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(!strncmp(p,"&&",2)){ p+=2; *pp=p; long long b=pp_cmp(pp); v=v&&b; } else break; }
    return v;
}
static long long pp_expr(const char **pp){
    long long v=pp_and(pp); for(;;){ const char*p=*pp; while(*p==' ')p++;
        if(!strncmp(p,"||",2)){ p+=2; *pp=p; long long b=pp_and(pp); v=v||b; } else break; }
    return v;
}
/* 当前预处理文件所在目录（__has_include("…") 的检索起点；嵌套 #include 时由
   include 分支保存/恢复）。 */
/* include 路径的词法规范化（DEF-INCDOT-01，2026-12-13）：逐组件重排——丢掉空组件与 "."，用 "X/.." 抵消
 * 前一个普通组件；开头的 ".." 保留（lead 之后才允许抵消："./../x" 是 "../x"，不能吃成 "x"——那会把
 * 一个逃出沙箱的路径静默换成树内的另一个文件）。结果写进 dst（不长于 src），返回是否与 src 不同；
 * 容量不足返回 0 = 不规范化。 */
static int pp_lexnorm(char *dst,int cap,const char *src){
    const char *p; int abs=(src[0]=='/'), base=abs?1:0, pos=base, lead=base;
    if(cap<2||strlen(src)>=(size_t)cap) return 0;
    dst[0]='/';
    for(p=src+base;;){
        const char *q=p; int len;
        while(*q&&*q!='/') q++;
        len=(int)(q-p);
        if(len==1&&p[0]=='.') ;                                   /* "." 丢弃 */
        else if(len==2&&p[0]=='.'&&p[1]=='.'){
            if(pos>lead){ int k=pos;                             /* 前面有普通组件：连同它前面的斜线一起抵消 */
                while(k>base&&dst[k-1]!='/') k--;
                pos=(k>base)?k-1:base; }
            else{                                                 /* 开头的 ".."：保留，之后不能再被抵消 */
                if(pos>base) dst[pos++]='/';
                dst[pos++]='.'; dst[pos++]='.'; lead=pos;
            }
        }else if(len>0){
            if(pos>base) dst[pos++]='/';
            memcpy(dst+pos,p,(size_t)len); pos+=len;
        }
        if(!*q) break;
        p=q+1;
    }
    if(pos==base&&!abs){ dst[0]='.'; pos=1; }
    dst[pos]=0;
    return strcmp(dst,src)!=0;
}
/* 打开 include：原始路径优先（宿主上原本打得开的路径一字不动）；打不开且能词法规范化时，用规范化后的
 * 路径重试，成功就把 full 换成实际打开的路径。VM 沙箱拒绝带 ".." 的路径（vm/c/vm.c 6.3b）：自举之后
 * "../../x" 这类 include 只有这样才解析得了——同一个编译器源码，宿主靠操作系统解析 `..`，guest 被沙箱
 * 拒（DEF-INCDOT-01，锁 tests/cc_include_dotdot.py）。开头的 ".." 规范化消不掉，仍被沙箱拒。 */
static FILE *pp_open_inc(char *full,int cap){
    FILE *fp=fopen(full,"r");
    if(!fp){                                       /* 原始路径打不开：词法规范化后重试 */
        char nm[2048];
        if(pp_lexnorm(nm,(int)sizeof nm,full)&&strcmp(nm,".")){ fp=fopen(nm,"r"); if(fp) snprintf(full,(size_t)cap,"%s",nm); }
    }
    return fp;
}
/* 头文件存在性：与 #include 同一检索顺序（绝对路径 / 双引号=当前目录→-I / 尖括号=-I） */
static int pp_include_exists(const char *path,int quoted){
    char full[2048];
    if(path[0]=='/'){ snprintf(full,sizeof(full),"%s",path); FILE*fp=pp_open_inc(full,(int)sizeof full); if(fp){ fclose(fp); return 1; } return 0; }
    if(quoted&&PP.PP_DIR){ snprintf(full,sizeof(full),"%s/%s",PP.PP_DIR,path);
        FILE*fp=pp_open_inc(full,(int)sizeof full); if(fp){ fclose(fp); return 1; } }
    for(int di=0;di<PP.NPPINC;di++){ snprintf(full,sizeof(full),"%s/%s",PP.PP_INC[di],path);
        FILE*fp=pp_open_inc(full,(int)sizeof full); if(fp){ fclose(fp); return 1; } }
    return 0;
}
/* C23 6.10.1 函数式操作符（2026-12-05）：在宏展开**之前**求值（实参不展开）。
 * __has_include(<h>|"h")：按 #include 的检索顺序判存在；
 * __has_c_attribute(x)：返回标准规定的值（未知为 0）；
 * __has_builtin / __has_attribute：本编译器除 __builtin_tri_lit 外无内建 → 0。 */
static long long pp_has_op(const char *op,const char *a,int len){
    while(len>0&&(a[0]==' '||a[0]=='\t')){ a++; len--; }
    while(len>0&&(a[len-1]==' '||a[len-1]=='\t')) len--;
    char arg[512]; int k=0;
    for(int i=0;i<len&&k<511;i++) if(a[i]!=' '&&a[i]!='\t') arg[k++]=a[i];
    arg[k]=0;
    if(!strcmp(op,"__has_include")){
        if(arg[0]=='<'&&k>1&&arg[k-1]=='>'){ arg[k-1]=0; return pp_include_exists(arg+1,0); }
        if(arg[0]=='"'&&k>1&&arg[k-1]=='"'){ arg[k-1]=0; return pp_include_exists(arg+1,1); }
        return 0;
    }
    if(!strcmp(op,"__has_c_attribute")){
        static const struct { const char*n; long long v; } ca[]={
            {"deprecated",201904LL},{"fallthrough",201904LL},{"maybe_unused",201904LL},
            {"nodiscard",202003LL},{"noreturn",202202LL},{"unsequenced",202207LL},
            {"reproducible",202207LL},{"likely",201803LL},{"unlikely",201803LL},{NULL,0}};
        for(int i=0;ca[i].n;i++) if(!strcmp(arg,ca[i].n)) return ca[i].v;
        return 0;
    }
    if(!strcmp(op,"__has_builtin")) return !strcmp(arg,"__builtin_tri_lit")?2001LL:0LL;
    return 0;
}
static long long pp_eval(const char *expr){
    /* defined(X)/defined X 先行替换；__has_include 等函数式操作符在宏展开前求值 */
    char *buf=NULL; int n=0,cap=0; pp_putc(&buf,&n,&cap,0); n=0;
    const char *p=expr;
    while(*p){
        {   static const char*fops[]={"__has_include","__has_c_attribute","__has_builtin","__has_attribute",NULL};
            int foi=-1;
            for(int k=0;fops[k];k++){ size_t L=strlen(fops[k]);
                if(!strncmp(p,fops[k],L)&&!pp_isidc((unsigned char)p[L])){ foi=(int)k; break; } }
            if(foi>=0){
                const char*q=p+strlen(fops[foi]); while(*q==' ')q++;
                long long r=0;
                if(*q=='('){
                    const char*a=q+1,*e=a; int d=0;
                    for(e=a;*e;e++){ if(*e=='(')d++; else if(*e==')'){ if(d==0) break; d--; } }
                    r=pp_has_op(fops[foi],a,(int)(e-a));
                    q=*e?e+1:e;
                } else {
                    cx_errorf("error: missing '(' after %s in preprocessor condition\n",fops[foi]); r=0; q=p+strlen(fops[foi]);
                }
                { char nb[32]; snprintf(nb,sizeof(nb),"%lld",r); pp_puts(&buf,&n,&cap,nb); }
                p=q; continue;
            }
        }
        if(!strncmp(p,"defined",7)&&!pp_isidc((unsigned char)p[7])){
            const char*q=p+7; while(*q==' ')q++;
            int paren=0; if(*q=='('){ paren=1; q++; while(*q==' ')q++; }
            const char*s2=q; while(pp_isidc((unsigned char)*q))q++;
            char nm[256]; int len=(int)(q-s2); if(len>255)len=255; memcpy(nm,s2,len); nm[len]=0;
            while(*q==' ')q++;
            if(paren&&*q==')')q++;
            pp_puts(&buf,&n,&cap, pp_find(nm)?"1":"0");
            p=q; continue;
        }
        pp_putc(&buf,&n,&cap,*p++);
    }
    char *exp=NULL; int en=0,ecap=0; pp_putc(&exp,&en,&ecap,0); en=0;
    pp_expand(buf,0,&exp,&en,&ecap);
    const char *ep=exp; long long v=pp_expr(&ep);
    free(buf); free(exp); return v;
}

typedef struct { int active, taken, parent; } PCond;
static void pp_process(char *src, const char *dir, int depth);
/* #include 的操作数（C11 6.10.2）：字面量 "…" / <…>，或经宏展开后成为其一。
 * 2026-12-05 覆盖面探针：非字面量操作数（`#define H "x.h"` + `#include H`）此前被
 * **静默跳过**——头文件不存在也编过。 */
static void pp_do_include(const char*q,const char*dir,int depth){
    char*ex=NULL; int en=0,ecap=0;
    while(*q==' '||*q=='\t')q++;
    if(!(*q=='"'||*q=='<')){
        pp_putc(&ex,&en,&ecap,0); en=0;
        pp_expand(q,0,&ex,&en,&ecap);
        q=ex; while(*q==' '||*q=='\t')q++;
    }
    if(!(*q=='"'||*q=='<')){
        cx_errorf("%s:%d: fatal error: #include expects \"FILENAME\" or <FILENAME>\n",
                PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE); return;
    }
    {
        char path[1024]; int pn=0;
        int quoted=(*q=='"');
        char close=quoted?'"':'>'; q++;
        while(*q&&*q!=close&&pn<1023) path[pn++]=*q++;
        path[pn]=0; if(*q)q++;
        char full[2048]; FILE*fp=NULL;
        /* 检索顺序：双引号 = 当前文件目录 → -I 列表；尖括号 = -I 列表。
         * 找不到=硬错误。2026-12-04 前此处静默跳过，include 路径配错
         * 后靠隐式声明继续编译——大体积构建里等于静默错编。 */
        if(path[0]=='/'){
            snprintf(full,sizeof(full),"%s",path);
            fp=pp_open_inc(full,(int)sizeof(full));
        } else if(quoted){
            snprintf(full,sizeof(full),"%s/%s",dir,path);
            fp=pp_open_inc(full,(int)sizeof(full));
        }
        for(int di=0;!fp&&di<PP.NPPINC;di++){
            snprintf(full,sizeof(full),"%s/%s",PP.PP_INC[di],path);
            fp=pp_open_inc(full,(int)sizeof(full));
        }
        if(!fp){
            fprintf(stderr,"%s:%d: fatal error: '%s' file not found\n",
                    PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,path);
            exit(1);
        }
        fclose(fp);
        char*sub=pp_readfile(full);
        if(sub){ char*idir=pp_dirname(full);
            const char*sf=PP.PP_FILE; int sl=PP.PP_LINE; const char*sd=PP.PP_DIR;
            if(SM_ON) SM_FRAME[depth<64?depth:64]=sm_file_id(sf);
            PP.PP_FILE=full; PP.PP_LINE=0;
            pp_process(sub,idir,depth+1);
            PP.PP_FILE=sf; PP.PP_LINE=sl; PP.PP_DIR=sd;
            free(idir); free(sub); }
    }
    free(ex);
}
/* 注释先于宏处理删除（C11 翻译阶段 3 先于阶段 4）：注释里的字符（换行除外）换成空格——跨行的块
 * 注释仍占原来的行数，行号不变；字符串/字符字面量里的注释拼法不动；行注释以反斜杠结尾时续到
 * 下一行（先拼接、后删注释）；引号不跨物理行（`#error don't` 里的撇号不吞后文）。就地改写 src。
 * 此前注释原样进 #if 表达式、宏体与宏实参、留给词法器去删（2026-12-06 实测）：#if 表达式里夹
 * 块注释（常量 1 后跟注释再 `+ 0`）静默走假分支；`#define X 1` 后跟行注释时，展开出的注释起点
 * 吞掉同一行其后的源码；`#` 字符串化把注释抄进字符串；粘接运算符右侧的注释被当成操作数。 */
static void pp_strip_comments(char *s){
    int q=0, esc=0, lc=0, bc=0, splice=0;
    for(char *p=s; *p; p++){
        char c=*p;
        if(bc){
            if(c=='*'&&p[1]=='/'){ *p=' '; *++p=' '; bc=0; }
            else if(c!='\n') *p=' ';
            continue;
        }
        if(lc){
            if(c=='\n'){ if(!splice) lc=0; splice=0; }
            else { if(c=='\\') splice=1; else if(c!=' '&&c!='\t'&&c!='\r') splice=0; *p=' '; }
            continue;
        }
        if(c=='\\'&&p[1]=='\n'){ p++; continue; }          /* 续行：原样留给逻辑行拼接 */
        if(q){
            if(esc) esc=0;
            else if(c=='\\') esc=1;
            else if(c==q||c=='\n') q=0;
            continue;
        }
        if(c=='/'&&(p[1]=='/'||p[1]=='*')){         /* 先记种类、再抹空格 */
            int line=(p[1]=='/'); *p=' '; p[1]=' '; p++; lc=line; bc=!line; splice=0; continue;
        }
        if(c=='"'||c=='\'') q=c;
    }
}
/* 读一个逻辑行（续行：反斜杠 + 换行合并）到 *line（容量 *lcap，不够就倍增）；返回消耗的物理行数。 */
static int pp_read_line(const char **pp, char **line, int *lcap){
    const char *p=*pp; int ln=0, phys=1;
    while(*p && *p!='\n'){
        if(*p=='\\' && p[1]=='\n'){ p+=2; phys++; continue; }
        if(ln+1>=*lcap){ *lcap*=2; *line=realloc(*line,(size_t)*lcap); }
        (*line)[ln++]=*p++;
    }
    if(*p=='\n') p++;
    (*line)[ln]=0;
    *pp=p;
    return phys;
}
/* 行内字符串/字符字面量之外的括号差（左 − 右）。 */
static int pp_paren_delta(const char *s){
    int d=0; char q=0;
    for(; *s; s++){
        char c=*s;
        if(q){ if(c=='\\'&&s[1]) s++; else if(c==q) q=0; continue; }
        if(c=='"'||c=='\'') q=c;
        else if(c=='(') d++;
        else if(c==')') d--;
    }
    return d;
}
static void pp_process(char *src, const char *dir, int depth){
    PCond st[64]; int sp=0;
    char name[256];
    PP.PP_DIR=dir;
    pp_strip_comments(src);
    st[0].active=1; st[0].taken=0; st[0].parent=1;
    const char *p=src;
    char *line=malloc(8192); int ln=0; int lcap=8192;
    while(*p||ln){
        /* 逻辑行（续行 \\ + \n 合并） */
        int phys=pp_read_line(&p,&line,&lcap); ln=(int)strlen(line);
        PP.PP_LINE+=phys; CX.diag.bad=0;   /* S4：每个逻辑行重新记账 */
        if(getenv("PP_TRACE")) fprintf(stderr,"[ppt] %d %.*s\n",PP.out_n,ln<50?ln:50,line);
        const char *q=line; while(*q==' '||*q=='\t')q++;
        int active=st[sp].active;
        if(*q=='#'){
            q++; while(*q==' '||*q=='\t')q++;
            char d[32]; int dn=0;
            while(*q&&!isspace((unsigned char)*q)&&dn<31) d[dn++]=*q++;
            d[dn]=0;
            if(!strcmp(d,"define")&&active){
                while(*q==' ')q++;
                int nn=0;
                while(*q&&(pp_isidc((unsigned char)*q))&&nn<255) name[nn++]=*q++;
                name[nn]=0;
                if(!nn||pp_isidc((unsigned char)*q)){
                    cx_errorf("%s:%d: error: invalid or too-long macro name\n",PP.PP_FILE,PP.PP_LINE); goto skip; }
                int funclike=(*q=='(');
                char *params[16]; int np=0;
                int variadic=0; char vaname[128]="__VA_ARGS__";
                if(funclike){
                    q++;
                    while(*q&&*q!=')'){
                        while(isspace((unsigned char)*q))q++;
                        if(*q==')')break;
                        if(q[0]=='.'&&q[1]=='.'&&q[2]=='.'){ variadic=1; q+=3; }
                        else{
                            char pn[128]; int k=0;
                            while(*q&&(pp_isidc((unsigned char)*q))&&k<127) pn[k++]=*q++;
                            if(!k||pp_isidc((unsigned char)*q)){
                                cx_errorf("%s:%d: error: invalid character or too-long name in macro parameter list of '%s'\n",
                                        PP.PP_FILE,PP.PP_LINE,name); goto skip; }
                            pn[k]=0;
                            while(isspace((unsigned char)*q))q++;
                            if(q[0]=='.'&&q[1]=='.'&&q[2]=='.'){ variadic=1; memcpy(vaname,pn,(size_t)k+1); q+=3; }
                            else if(np<16) params[np++]=pp_strdup(pn);
                            else { fprintf(stderr,"%s:%d: error: too many macro parameters in '%s' (>16)\n",
                                           PP.PP_FILE,PP.PP_LINE,name); exit(1); }
                        }
                        while(isspace((unsigned char)*q))q++;
                        /* C 法：形参之间必须有逗号（`X Y` 曾被当成 `X,Y` 静默接受） */
                        if(*q!=','&&*q!=')'&&*q){
                            cx_errorf("%s:%d: error: ',' expected in macro parameter list of '%s'\n",
                                    PP.PP_FILE,PP.PP_LINE,name); goto skip; }
                        if(*q==',')q++;
                    }
                    if(*q==')')q++;
                }
                while(*q==' '||*q=='\t')q++;
                char *body=NULL; int bn=0, bcap=0; pp_putc(&body,&bn,&bcap,0); bn=0;
                pp_puts(&body,&bn,&bcap,q);
                pp_undef(name);
                PMacro*m=pp_new_macro(name,"");
                free(m->body); m->body=body;
                m->funclike=funclike; m->nparams=np; m->variadic=variadic;
                memcpy(m->vaname,vaname,sizeof(vaname));
                for(int i=0;i<np;i++) m->params[i]=params[i];
            } else if(!strcmp(d,"undef")&&active){
                while(*q==' ')q++;
                int nn=0;
                while(*q&&pp_isidc((unsigned char)*q)&&nn<255) name[nn++]=*q++;
                name[nn]=0; pp_undef(name);
            } else if(!strcmp(d,"include")&&active){
                pp_do_include(q,dir,depth);
            } else if(!strcmp(d,"ifdef")||!strcmp(d,"ifndef")){
                while(*q==' ')q++;
                int nn=0;
                while(*q&&pp_isidc((unsigned char)*q)&&nn<255) name[nn++]=*q++;
                name[nn]=0;
                int cond=pp_find(name)!=NULL;
                if(!strcmp(d,"ifndef")) cond=!cond;
                if(sp<63){ sp++; st[sp].parent=active; st[sp].taken=active&&cond;
                    st[sp].active=active&&cond; }
            } else if(!strcmp(d,"if")){
                int cond=(int)pp_eval(q);
                if(sp<63){ sp++; st[sp].parent=active; st[sp].taken=active&&cond;
                    st[sp].active=active&&cond; }
            } else if(!strcmp(d,"else")){
                if(sp>0){ st[sp].active=st[sp].parent&&!st[sp].taken;
                    if(st[sp].active) st[sp].taken=1; }
            } else if(!strcmp(d,"elif")){
                if(sp>0){ int cond=(st[sp].parent&&!st[sp].taken)?(int)pp_eval(q):0;   /* 非活动分支不求值 */
                    st[sp].active=st[sp].parent&&!st[sp].taken&&cond;
                    if(st[sp].active) st[sp].taken=1; }
            } else if(!strcmp(d,"endif")){
                if(sp>0) sp--;
            } else if(!strcmp(d,"pragma")){
                /* #pragma pack：TriRV 结构体成员一律占 8-tryte 槽，做不了紧排。
                 * 静默忽略会把偏移错位带到运行期——诚实拒绝（仅活动分支）。 */
                if(active){ const char*q2=q;
                    while(*q2==' '||*q2=='\t')q2++;
                    if(!strncmp(q2,"pack",4)&&!pp_isidc((unsigned char)q2[4])){
                        cx_errorf("%s:%d: fatal error: #pragma pack is not supported on TriRV (struct members are 8-tryte slots)\n",
                                PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE); goto skip;
                    }
                }
                /* 保留给词法器（#pragma weak 等） */
                sm_mark(PP.PP_LINE,depth,0);
                pp_puts(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,"#pragma ");
                pp_puts(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,q);
                pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,'\n');
                SM_KEY+=1;
            } else if(!strcmp(d,"error")){
                /* C89 起 #error 必须使翻译失败。此前被当未知指令**静默忽略**——libc 头里的
                 * "#error unsupported platform" 守卫形同虚设（2026-12-05 覆盖面探针挖出）。
                 * 仅活动分支生效（#if 0 里的 #error 不算）。 */
                if(active){
                    while(*q==' '||*q=='\t')q++;
                    cx_errorf("%s:%d: fatal error: #error%s%s\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,*q?" ":"",q); goto skip;
                }
            } else if(!strcmp(d,"warning")){
                if(active){
                    while(*q==' '||*q=='\t')q++;
                    fprintf(stderr,"%s:%d: warning: %s\n",PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,q);
                }
            } else if(!strcmp(d,"line")){
                /* #line 数字 ["文件"]：改此后的诊断行号/文件名，__LINE__ / __FILE__ 随之（M2-3a B5） */
                if(active){
                    char*ex=NULL; int en=0,ecap=0; pp_putc(&ex,&en,&ecap,0); en=0;
                    pp_expand(q,0,&ex,&en,&ecap);
                    { const char*e=ex; long long nl=pp_expr(&e);
                      if(nl>0&&nl<=2000000000){
                          PP.PP_LINE=(int)nl-1;                        /* 下一行读入时 +1 */
                          { char mk[48]; snprintf(mk,sizeof(mk),"# %lld\n",nl);   /* 转写给词法器的行标记 */
                            pp_puts(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,mk); SM_KEY=(int)nl; }
                      }
                      while(*e==' '||*e=='\t')e++;
                      if(*e=='"'){
                          char fn[1024]; int k=0; e++;
                          while(*e&&*e!='"'&&k<1023) fn[k++]=*e++;
                          fn[k]=0; PP.PP_FILE=strdup(fn);
                      } }
                    free(ex);
                }
            } else if(!strcmp(d,"elifdef")||!strcmp(d,"elifndef")){
                /* C23 6.10.4。此前被当未知指令忽略——直接落到 #else，宏取错值（静默错编）。
                 * 条件只在"外层活动且尚无分支命中"时才求值（非活动分支不求值）。 */
                if(sp>0){
                    int cond=0;
                    if(st[sp].parent&&!st[sp].taken){
                        int nn=0;
                        while(*q==' '||*q=='\t')q++;
                        while(*q&&pp_isidc((unsigned char)*q)&&nn<255) name[nn++]=*q++;
                        name[nn]=0;
                        if(!nn){
                            cx_errorf("%s:%d: error: macro name missing after #%s\n",
                                    PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,d); goto skip;
                        }
                        cond=pp_find(name)!=NULL;
                        if(!strcmp(d,"elifndef")) cond=!cond;
                    }
                    st[sp].active=st[sp].parent&&!st[sp].taken&&cond;
                    if(st[sp].active) st[sp].taken=1;
                }
            } else if(!strcmp(d,"ident")||!strcmp(d,"sccs")||!strcmp(d,"assert")||!strcmp(d,"unassert")){
                /* GNU 无语义指令：忽略 */
            } else if(active&&d[0]){
                /* 未知指令必须诊断（clang/gcc 同此）。此前一律静默忽略：#embed、#include_next、
                 * 拼错的 #inclued 都编过。仅活动分支（#if 0 块里的旧行不报）。 */
                if(!strcmp(d,"embed"))
                    cx_errorf("%s:%d: fatal error: #embed is not supported by trirv_cc (C23 7.6)\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE);
                else if(!strcmp(d,"include_next"))
                    cx_errorf("%s:%d: fatal error: #include_next is not supported by trirv_cc"
                            " (header search chain is not modelled)\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE);
                else
                    cx_errorf("%s:%d: fatal error: invalid preprocessing directive '#%s'\n",
                            PP.PP_FILE?PP.PP_FILE:"<input>",PP.PP_LINE,d);
                goto skip;   /* S4：未知指令整行跳过 */
            }
skip:       /* S4：出错的指令到此，按行尾收场 */
            if(!*p && !ln) break;
            continue;
        }
        /* 函数式宏调用可以跨行（C11 6.10.3.1：调用的实参由其后的预处理记号组成）。两种情形把后续逻辑行
         * 接上（以空格相连）：本行在字符串/字符字面量之外左括号多于右括号——接到配平为止；本行末尾是
         * 函数式宏名——下一行以 `(` 开头才接（`SQ` 换行 `(8)`）。遇到指令行即停（实参里夹指令行的写法
         * 仍不支持——调用不配平、不展开，照旧响亮失败）。
         * 此前按逻辑行孤立展开：`F(1,` 换行 `2)` 里的 F 不展开，被当成函数指针，到链接期才报
         * undefined reference。接进来的物理行在行尾补回等量换行，其后的诊断行号不变。 */
        int extra=0;
        if(active&&*q!='#'){
            int open=pp_paren_delta(line);
            for(;;){
                if(open<=0&&!pp_tail_funclike(line,ln)) break;
                if(!*p) break;
                int c2=8192; char *l2=malloc((size_t)c2);
                if(!l2){ fprintf(stderr,"oom\n"); exit(1); }
                const char *p2=p; int ph2=pp_read_line(&p2,&l2,&c2);
                const char *q2=l2; while(*q2==' '||*q2=='\t')q2++;
                if(*q2=='#'||(open<=0&&*q2!='(')){ free(l2); break; }
                p=p2; PP.PP_LINE+=ph2; extra+=ph2;
                open+=pp_paren_delta(l2);
                int need=ln+1+(int)strlen(l2)+1;
                while(need>lcap){ lcap*=2; line=realloc(line,(size_t)lcap); }
                line[ln++]=' '; strcpy(line+ln,l2); ln=(int)strlen(line);
                free(l2);
            }
        }
        { int src_start=PP.PP_LINE-phys-extra+1;
          sm_mark(src_start,depth,extra>0?1:0); }
        if(active){
            pp_expand(line,0,&PP.PP_OUT,&PP.out_n,&PP.PP_CAP);
        }
        pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,'\n');
        while(extra>0){ pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,'\n'); extra--; }
        SM_KEY+=1+extra;
        if(!*p&&!ln) break;
    }
    free(line);
}
static PMacro *pp_new_macro(const char *name, const char *body){
    if(PP.NPMAC>=PP.CAPPMAC){
        PP.CAPPMAC=PP.CAPPMAC?PP.CAPPMAC*2:512;
        PP.PMACROS=realloc(PP.PMACROS,(size_t)PP.CAPPMAC*sizeof(PMacro));
        if(!PP.PMACROS){ fprintf(stderr,"oom\n"); exit(1); }
    }
    PMacro *m=&PP.PMACROS[PP.NPMAC++];
    memset(m,0,sizeof(*m));
    m->name=pp_strdup(name); m->body=pp_strdup(body);
    return m;
}
static void pp_builtin(void){
    pp_new_macro("NULL","0");
    pp_new_macro("size_t","unsigned");
    pp_new_macro("true","1");
    pp_new_macro("false","0");
    pp_new_macro("__TRIRV__","1");
    /* C11/C23 关键字的标准头等价物（与 <stdbool.h>/<stdalign.h>/<stddef.h> 一致；
     * 2026-12-05）：C23 起这些是关键字，但其在 <stdbool.h> 等头里的宏形态不变。
     * nullptr = void* 0（sizeof(nullptr)==指针宽 9；可比较、可判真）。 */
    pp_new_macro("static_assert","_Static_assert");
    pp_new_macro("alignof","_Alignof");
    pp_new_macro("alignas","_Alignas");   /* C23 <stdalign.h> 等价物；不带头的 alignas(16) */
    pp_new_macro("nullptr","((void*)0)");
    pp_new_macro("nullptr_t","void*");
    pp_new_macro("thread_local","_Thread_local");
    /* 标准版本与能力宏（2026-12-05）：此前一个都没定义——`#if __STDC_VERSION__ >= 201112L`
     * 一律走假分支，C11/C23 头文件里的对应代码路径从未被走到。按 C23 口径声明；
     * 明确不具备的能力用 NO_* 宏如实标出（_Atomic：非目标；线程：VM 单线程）。
     * 不声明 __STDC_IEC_559__（无浮点后端）、不声明 __STDC_NO_VLA__（VLA 已支持）。 */
    pp_new_macro("__STDC__","1");
    pp_new_macro("__STDC_VERSION__","202311L");
    pp_new_macro("__STDC_HOSTED__","1");
    pp_new_macro("__STDC_NO_ATOMICS__","1");
    pp_new_macro("__STDC_NO_THREADS__","1");
}
static char* pp_file(const char*path){
    char*src=pp_readfile(path);
    if(!SM_KEY) SM_KEY=1;
    SM_ON=sm_wanted();
    if(!src){ fprintf(stderr,"cannot read %s\n",path); exit(1); }
    char*dir=pp_dirname(path);
    PP.PP_OUT=NULL; PP.out_n=0; PP.PP_CAP=0; pp_putc(&PP.PP_OUT,&PP.out_n,&PP.PP_CAP,0); PP.out_n=0;
    pp_builtin();
    PP.PP_FILE=path; PP.PP_LINE=0;
    if(SM_ON&&path) SM_FRAME[0]=sm_file_id(path);
    pp_process(src,dir,0);
    if(getenv("TRV_PP_DUMP")) fprintf(stderr,"[PP]%s[/PP]\n",PP.PP_OUT);
    free(src); free(dir);
    return PP.PP_OUT;
}
static void pp_reset(void){
    for(int i=0;i<PP.NPMAC;i++){ free(PP.PMACROS[i].name); free(PP.PMACROS[i].body);
        for(int k=0;k<PP.PMACROS[i].nparams;k++) free(PP.PMACROS[i].params[k]); }
    PP.NPMAC=0;
}
/* W5.1b-3 T1：预处理完成、源文本已拼成 src 后，宏状态不再被词法/语法/代码生成读取。
 * 提前释放宏体（每宏 4,096 初容）/宏表/宏名与 -I 目录，给 parse 期复用。 */
static void pp_free_state(void){
    pp_reset();
    free(PP.PMACROS); PP.PMACROS=NULL; PP.CAPPMAC=0;
    for(int i=0;i<PP.NPPINC;i++){ free(PP.PP_INC[i]); PP.PP_INC[i]=NULL; }
    PP.NPPINC=0;
    PP.PP_OUT=NULL; PP.out_n=0; PP.PP_CAP=0;
}

/* 2026-12-05 省堆：标识符/运算符文本驻留。词法器原先每出一个 token 就 malloc 一份
   文本，且从不释放（AST 节点、符号表按指针引用名字，没有任何 free(n->s)）——
   自编译约 6.2 万个小块，guest 上每块连头 27 tryte，共约 1.7M。驻留后同文本共享
   一份，读侧（strcmp/strlen）不变，也不依赖指针序。表在堆上（不占静态数据区），
   开放寻址，装填过 7 成即翻倍；下标取模，不假设表长是 2 的幂。 */
/* 乘加散列（不用 FNV-1a 的 ^：实现标准锁禁用二元位运算，见 tests/selfhost_std_lock.py
 * E 条）。乘子与 2^32、3^40 都互素，逐字符可逆；散列值只在本次进程内使用。 */
static unsigned str_hash(const char*s,int len){
    unsigned h=2166136261u;
    for(int i=0;i<len;i++) h=h*16777619u+(unsigned char)s[i];
    return h;
}
static void stab_grow(void){
    unsigned nc=LEX.STABC*2+1, i, j;
    char **nt=calloc(nc,sizeof(char*));
    if(!nt){ fprintf(stderr,"trirv_cc: out of memory（str_intern）\n"); exit(125); }
    for(i=0;i<LEX.STABC;i++) if(LEX.STAB[i]){
        j=str_hash(LEX.STAB[i],(int)strlen(LEX.STAB[i]))%nc;
        while(nt[j]) if(++j==nc) j=0;
        nt[j]=LEX.STAB[i];
    }
    free(LEX.STAB); LEX.STAB=nt; LEX.STABC=nc;
}
static char*str_intern(const char*s,int len){
    unsigned h, i;
    if(!LEX.STAB){
        LEX.STABC=6561; LEX.STAB=calloc(LEX.STABC,sizeof(char*)); LEX.STABN=0;   /* 6561 = 3^8 */
        if(!LEX.STAB){ fprintf(stderr,"trirv_cc: out of memory（str_intern）\n"); exit(125); }
    }
    if((LEX.STABN+1)*10>LEX.STABC*7) stab_grow();
    h=str_hash(s,len); i=h%LEX.STABC;
    while(LEX.STAB[i]){
        if(!strncmp(LEX.STAB[i],s,(size_t)len)&&!LEX.STAB[i][len]) return LEX.STAB[i];
        if(++i==LEX.STABC) i=0;
    }
    { char*d=malloc((size_t)len+1); memcpy(d,s,(size_t)len); d[len]=0;
      if(!d){ fprintf(stderr,"trirv_cc: out of memory（str_intern）\n"); exit(125); }
      LEX.STAB[i]=d; LEX.STABN++; return d; }
}
/* 驻留池只查不插：s 已在池里就返回池里那份，否则 NULL（不往池里添临时串）。
 * 布局表整数键的查找用：调用方传来的类型串多半是标量/指针/数组，查不到即罢。 */
static int sm_wanted(void){
    const char *a=getenv("TRV_DIAG_COL"), *b=getenv("TRV_CTX");
    return (a&&a[0]=='1'&&a[1]==0)||(b&&b[0]=='1'&&b[1]==0);
}
static void sm_grow_map(void){
    int nc=CAPSM?CAPSM*3/2:64; if(nc<=NSM) nc=NSM+1;
    SrcMapEnt *ns=realloc(SMAP,(size_t)nc*sizeof(SrcMapEnt));
    if(!ns){ fprintf(stderr,"trirv_cc: out of memory（source map）\n"); exit(125); }
    SMAP=ns; CAPSM=nc;
}
static void sm_grow_files(void){
    int nc=CAPSMF?CAPSMF*3/2:8; if(nc<=NSMF) nc=NSMF+1;
    SmFile *ns=realloc(SMF,(size_t)nc*sizeof(SmFile));
    if(!ns){ fprintf(stderr,"trirv_cc: out of memory（source map）\n"); exit(125); }
    SMF=ns; CAPSMF=nc;
}
static int sm_file_id(const char *path){
    if(!path) return -1;
    for(int i=0;i<NSMF;i++) if(!strcmp(SMF[i].name,path)) return i;
    if(NSMF>=CAPSMF) sm_grow_files();
    SMF[NSMF].name=str_intern(path,(int)strlen(path));
    return NSMF++;
}
static const char *sm_file_name(int id){
    return (id>=0&&id<NSMF)?SMF[id].name:"<input>";
}
static void sm_mark(int src_line,int depth,int flags){
    if(!SM_ON) return;
    int fid=sm_file_id(PP.PP_FILE?PP.PP_FILE:"<input>");
    if(depth<0) depth=0;
    if(depth>64) depth=64;
    int parent=depth>0?SM_FRAME[depth-1]:-1;
    SM_FRAME[depth]=fid;
    if(NSM>0){
        SrcMapEnt *e=&SMAP[NSM-1];
        if(e->file_id==fid&&e->parent==parent&&e->depth==depth&&e->flags==flags&&
           e->src_line+(SM_KEY-e->key)==src_line) return;
    }
    if(NSM>=CAPSM) sm_grow_map();
    SMAP[NSM].key=SM_KEY; SMAP[NSM].file_id=fid; SMAP[NSM].parent=parent;
    SMAP[NSM].src_line=src_line; SMAP[NSM].depth=depth; SMAP[NSM].flags=flags;
    NSM++;
}
static int sm_lookup(int line,int *file_id,int *src_line,int *depth,int *flags,int *parent){
    if(!SM_ON||NSM<=0) return 0;
    for(int i=NSM-1;i>=0;i--){
        SrcMapEnt *e=&SMAP[i];
        if(e->key<=line){
            if(file_id) *file_id=e->file_id;
            if(src_line) *src_line=e->src_line+(line-e->key);
            if(depth) *depth=e->depth;
            if(flags) *flags=e->flags;
            if(parent) *parent=e->parent;
            return 1;
        }
    }
    return 0;
}
static void sm_show(int line){
    int fid,sl,dep,fl,par;
    if(!sm_lookup(line,&fid,&sl,&dep,&fl,&par)) return;
    fprintf(stderr,"    src=%s:%d d=%d m=%d",sm_file_name(fid),sl,dep,fl);
    if(par>=0) fprintf(stderr," parent=%s",sm_file_name(par));
    fprintf(stderr,"\n");
}
static void sm_free(void){
    free(SMAP); SMAP=NULL; NSM=0; CAPSM=0;
    free(SMF); SMF=NULL; NSMF=0; CAPSMF=0;
    SM_ON=0; memset(SM_FRAME,0,sizeof(SM_FRAME));
}
static char*str_pool_find(const char*s,int len){
    unsigned h, i;
    if(!LEX.STAB||!s||len<0) return NULL;
    h=str_hash(s,len); i=h%LEX.STABC;
    while(LEX.STAB[i]){
        if(!strncmp(LEX.STAB[i],s,(size_t)len)&&!LEX.STAB[i][len]) return LEX.STAB[i];
        if(++i==LEX.STABC) i=0;
    }
    return NULL;
}

/* TRV-TEMP-FLOAT-GUARD: lift when TF40 lands post-M3 */
/* 目标语言侧的临时浮点拦截——全部拦截点的唯一出口（grep 本标记即得全部调用点）：
 *   词法层：浮点字面量两处；
 *   语义层（2026-12-06 用户拍板，取代同日初版「parse_type 见类型名就拒」）：浮点算术 / 比较 / 真值 /
 *   整浮转换，见下文 fsem 一族。放行的是「同类型 8-tryte 载体搬运」——声明、原型、指针、sizeof、
 *   va_arg、同类型赋值/传参/返回；guest libc 的浮点接口单元（ecvt/fcvt/gcvt 的 double 形参 = TF40
 *   raw 载体）靠它原生编译，不再经 long long 载体副本。
 * trirv_cc 还没有浮点后端：double / float 目前退化成 8-tryte 整数。带字面量或做运算的程序一旦编过
 * 就是静默算错——`double a = 1, b = 2; a / b` 宿主 0.5、guest 0，`(double)1 / 2` 同理。这是**目标语言
 * 的临时缺口**，不是能力口径：TF40（VM 硬件 F 扩展，独立浮点寄存器堆）排在里程碑 M3 之后接入
 * trirv_cc；接通并通过 tri-tcc / VM 浮点对拍后，走 ADR-45 修订一次性拆除本函数与全部调用点。
 * 豁免：P5 `_Complex float` / `_Complex double`（含 long double 拼写）落 pair 结构体，不经过这里。 */
/* U1-1：十进制文本→TF40 raw 三进制原生解析（定义在 TriBn 设施后；词法层在此前向声明）。 */
/* B4.5-0′（DEF-FPARSE-01）：解析失败必须响亮。trv_dec_to_tf40 置 trv_fparse_err 后返回 0，
 * 词法层两处调用点据此报错并压 TK_ERR。内核 trv_declit.c 只有内部错（容量 / 循环上限 /
 * 除法不变量——按定容推导正常输入到不了），没有位数上限，不再有任何静默形态。 */
#ifdef TRV_LEX_PP_UNITY
static tri_uw trv_dec_to_tf40(const char *s,int len);
static int trv_fparse_err;
static void fparse_diag(SourceLoc loc,const char *lit,int len);
#else
tri_uw trv_dec_to_tf40(const char *s,int len);
static int trv_fparse_err;
void fparse_diag(SourceLoc loc,const char *lit,int len);
#endif
/* W5.2-2a：诊断位置统一走 SourceLoc；默认文本保持 L%d，TRV_DIAG_COL=1 时附列。 */
static int diag_col_on(void){
    const char*e=getenv("TRV_DIAG_COL");
    return e&&e[0]=='1'&&e[1]==0;
}
static int loc_has_col(SourceLoc loc){ return diag_col_on()&&loc.col>0; }
static SourceLoc loc_line(int line){ SourceLoc l; l.line=line; l.col=0; return l; }
static SourceLoc lex_loc(void){ SourceLoc l; l.line=LEX.LEXLINE; l.col=LEX.LEXCOL; return l; }
/* U1-1：浮点字面量标记——写入 Token/Node.s（原存整型后缀），供 expr_type_calc/fsem 识别。
 * 用 "F" 单字符；整型后缀 L/LL/U 不与此冲突（大小写敏感，只有字面量为浮点时写此标记）。 */
#define TRV_FLT_MARK "F"

/* TRV-TEMP-FLOAT-GUARD: lift when TF40 lands post-M3（函数定义；U1-1 后仅 hex 字面量与语义层调用） */
static void float_guard(SourceLoc loc, const char *kind, const char *name, int namelen, const char *extra){
    if(namelen<0) namelen=(int)strlen(name);
    if(!extra) extra="";
    if(loc_has_col(loc))
        cx_errorf("L%d:%d: error: floating-point %s '%.*s'%s is not supported yet: trirv_cc has no"
                " floating-point backend (TRV-TEMP-FLOAT-GUARD; the TF40 backend is scheduled after"
                " milestone M3 - see docs/DECISIONS.md ADR-45)\n",loc.line,loc.col,kind,namelen,name,extra);
    else
        cx_errorf("L%d: error: floating-point %s '%.*s'%s is not supported yet: trirv_cc has no"
                " floating-point backend (TRV-TEMP-FLOAT-GUARD; the TF40 backend is scheduled after"
                " milestone M3 - see docs/DECISIONS.md ADR-45)\n",loc.line,kind,namelen,name,extra);
    if(loc_has_col(loc)) sm_show(loc.line);
}

/* DEF-LEX-ESCAPE-01：转义解码规则在共享内核 cc/lex_kernel.h（W5.2-4/B4）；
 * 本适配层保留原指针约定：*pp 指向反斜杠，返回后停在最后一个已消费字符上，
 * 未知转义/反斜杠后无非十六进制位取字符本身。 */
static int lex_escape(const char **pp){
    LexEscape e = lex_parse_escape(*pp + 1);
    if (e.kind == LEX_ESCAPE_NO_HEX) {
        *pp += 1;
        return 'x';
    }
    *pp += e.consumed;
    return e.val_mod;
}

static void lex(const char*src){
    LEX.P=src; LEX.LINESTART=src; LEX.LEXCOL=1; LEX.LEX_DONE=0; LEX.LEXLINE=1; LEX.LEX_BAD=0; CX.diag.bad=0;   /* 词法层按行记账：预处理层的错误不带到词法 */
#ifdef __TRIRV__
    LEX.LITLIM=TRI_UMAX;                     /* guest 的 3^40 会回绕，直接取全 trit 2 */
#else
    { tri_uw litlim=1; for(int i=0;i<40;i++) litlim*=3; LEX.LITLIM=litlim-1; }   /* 宿主精确容纳 3^40 */
#endif
}
static void lex_more(int need){
    const char*p=LEX.P;
    tri_uw litlim=LEX.LITLIM;
    int saved_bad;
    if(LEX.LEX_DONE) return;
    saved_bad=CX.diag.bad; CX.diag.bad=LEX.LEX_BAD;   /* W5.1：lexer 与 parser 共用 cx_errorf，但错误行状态各管各 */
    while((need<0||LEX.NTOK<need)&&*p){
        if(*p=='\n'){ LEX.LEXLINE++; LEX.LEX_BAD=0; CX.diag.bad=0; p++; LEX.LINESTART=p; continue; }   /* 每行报第一条，其余视为级联 */
        if(isspace((unsigned char)*p)){p++;continue;}
        if(p[0]=='/'&&p[1]=='/'){ while(*p&&*p!='\n')p++; continue; }
        if(p[0]=='/'&&p[1]=='*'){ p+=2; while(*p&&!(p[0]=='*'&&p[1]=='/')){ if(*p=='\n'){LEX.LEXLINE++; LEX.LINESTART=p+1;} p++; }
            if(!*p){ fprintf(stderr,"unterminated block comment\n"); exit(1); }  /* 0.1.1c F8b */
            p+=2; continue; }
        if(*p=='#'){                                        /* 行指令（2026-11-22 A6）：
               #pragma weak a = b —— 弱别名（a 引用绑 b 的体，强定义可覆盖）；
               其余 # 行跳过（本编译器无预处理指令集） */
            p++;
            while(*p==' ')p++;
            if(isdigit((unsigned char)*p)){
                /* 行标记 `# N`：pp 把 #line N 转写成这一行（GCC 风格）。其后第一条物理行是第 N 行——
                 * 先置 N-1，本行末尾的换行再 +1。 */
                long long n=0;
                while(isdigit((unsigned char)*p)){ n=n*10+(*p-'0'); p++; }
                if(n>0&&n<=2000000000) LEX.LEXLINE=(int)n-1;
                while(*p&&*p!='\n')p++;
                continue;
            }
            if(!strncmp(p,"pragma",6)&&!isalnum((unsigned char)p[6])&&p[6]!='_'){ p+=6;
                while(*p==' ')p++;
                if(!strncmp(p,"weak",4)&&!isalnum((unsigned char)p[4])&&p[4]!='_'){ p+=4;
                    while(*p==' ')p++;
                    char a[128]={0},b[128]={0};
                    int k=0; while(*p&&!isspace((unsigned char)*p)&&*p!='='&&k<127) a[k++]=*p++;
                    a[k]=0; while(*p==' ')p++;
                    if(*p=='='){ p++; while(*p==' ')p++;
                        k=0; while(*p&&!isspace((unsigned char)*p)&&k<127) b[k++]=*p++;
                        b[k]=0;
                        if(b[0]) alias_add(a,b);
                    } else {
                        /* 无目标形态 = 弱全局（A6 顺延）：同名强定义让位之 */
                        weakg_add(a);
                        if(getenv("TRV_ASM_DEBUG")) fprintf(stderr,"[weakg] %s\n",a);
                    }
                }
            }
            while(*p&&*p!='\n')p++;
            continue;
        }
        LEX.LEXCOL=(int)(p-LEX.LINESTART)+1;
        Token t={0};
        if(lex_is_digit((unsigned char)*p)){
            /* 40-trit 字面量用 tri_wide 暂存，但每次乘加先按目标字值域做预检。
             * host 的 __int128 在 39 位十进制数处也会回绕；guest 的 3^40 在 long 里回绕成 0，
             * 两边都不能先累加再比较。litlim 在 lex 入口精确算为 3^40-1。 */
            tri_wide v=0; int ovf=0; int base=10;
            const char*num_start=p;                  /* 字面量首字符（诊断文本锚） */
            if(p[0]=='0'&&(p[1]=='x'||p[1]=='X')){ base=16; p+=2; }
            /* C23 二进制字面量 0b/0B（2026-12-05）：值是二进制位型，但在三值目标
             * 里按普通整数值（3^40 域内）落位——与 0x 十六进制同一处理口径。 */
            else if(p[0]=='0'&&(p[1]=='b'||p[1]=='B')
                    && (p[2]=='0'||p[2]=='1'||p[2]=='\'')){ base=2; p+=2; }
            /* C89 八进制字面量：前导 0 后紧跟 0-7 才切八进制（单独的 `0` 不切）。
             * 2026-12-05 补：此前 0755 被按十进制 755 处理（静默错值）。 */
            else if(p[0]=='0' && p[1]>='0' && p[1]<='7'){ base=8; p+=1; }
            const char*end=p; const char* lit_start=p;   /* C1 报错文本锚 */
            for(;;){
                /* C23 数字分隔符 '：两个数字/字母之间跳过（首尾不允许——下面 d<0 即断） */
                if(*end=='\'' && end[1] && (isalnum((unsigned char)end[1]))){
                    const char*pre=end-1;
                    if(pre>=lit_start && isalnum((unsigned char)*pre)){ end++; continue; }
                }
                int d=lex_digit_val((unsigned char)*end);
                if(d<0||d>=base) break;
                {   tri_uw uv=(tri_uw)v, ud=(tri_uw)d, ub=(tri_uw)base;
                    if(uv > (litlim-ud)/ub){ ovf=1; }
                    else if(!ovf) v=(tri_wide)(uv*ub+ud); }
                end++;
            }
            /* 浮点字面量：词法层识别，经 float_guard 统一拒绝（TRV-TEMP-FLOAT-GUARD）。
             * trirv_cc **没有 F 后端**——VM 的 F 扩展（FADD/FLW/FCVT…）目前只有 tri-tcc 第二列在用。
             * 此前 `1.5` 被切成 `1 . 5`、`1e5` 被切成 `1 e5`，报的是莫名其妙的 parse 错误。
             * 2026-12-05 首版只认「点后带数字」与指数两种形态，`1.` 报 expect ';' got 'return'、
             * `1f` 报 expect ';' got 'f'——响亮失败但不知所云；2026-12-06 补齐这两种形态。
             * 十进制小数 / 指数 / f 后缀、十六进制浮点均覆盖。`1L` 是长整型字面量，不拦。 */
            {   const char*f=end; int isflt=0;
                /* `1.`：点后没有数字也是浮点字面量（点后再跟 `.` 的不算，如 GNU case 区间 `1 ... 5`） */
                if(*f=='.'){ const char*g=f+1; while(*g>='0'&&*g<='9')g++; if(g>f+1||f[1]!='.') isflt=1; f=g; }
                if((base==10&&(*f=='e'||*f=='E'))||(base==16&&(*f=='p'||*f=='P'))){
                    const char*g=f+1; if(*g=='+'||*g=='-')g++; if(*g>='0'&&*g<='9') isflt=1;
                }
                /* `1f` / `1F`：只有 f/F 后缀、无小数点与指数。十六进制的 f 是数字位，扫描已吃掉。 */
                if(!isflt&&base!=16&&(*f=='f'||*f=='F')&&!isidc((unsigned char)f[1])) isflt=1;
                if(isflt){
                    const char*g=end;                 /* 小数部分、指数、后缀 f/F/l/L */
                    if(*g=='.'){ g++; while((*g>='0'&&*g<='9')||(*g=='\''&&g[1]>='0'&&g[1]<='9'))g++; }
                    if(*g=='e'||*g=='E'||*g=='p'||*g=='P'){ g++; if(*g=='+'||*g=='-')g++;
                        while((*g>='0'&&*g<='9')||(*g=='\''&&g[1]>='0'&&g[1]<='9'))g++; }
                    if(*g=='f'||*g=='F'||*g=='l'||*g=='L') g++;
                    /* U1-1 解封十进制形态：三进制原生解析，文本→TF40 raw 入 numw，s 挂浮点标记。
                     * 十六进制浮点（0x1p3）语义不同（p 是 2 的幂，非 10 的幂），本解析器按十进制字符
                     * 走位会静默错编（格式相同≠字段语义相同）——保持 float_guard 拒绝，留给 U3 按
                     * C23 hex-float 语义单独实现。 */
                    /* TRV-TEMP-FLOAT-GUARD: hex 浮点字面量（0x1p3）暂拒，留给 U3 */
                    if(base==16){ float_guard(lex_loc(),"literal",num_start,(int)(g-num_start),NULL);
                        t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=g; continue; }
                    /* U1-1：字面量本身携带浮点类型，必须置 FLOAT_SEEN 让 fsem 语义走查覆盖
                     * 「只有浮点字面量、无浮点类型名」的程序（如 int x = 1.5 的整浮转换拦截）。 */
                    LEX.FLOAT_SEEN=1;
                    { char*ff=malloc((size_t)(g-num_start)+1); memcpy(ff,num_start,(size_t)(g-num_start)); ff[g-num_start]=0;
                      t.numw=trv_dec_to_tf40(ff,(int)(g-num_start)); free(ff); }
                    if(trv_fparse_err){ fparse_diag(lex_loc(),num_start,(int)(g-num_start));
                        t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=g; continue; }
                    t.s=TRV_FLT_MARK; t.kind=TK_NUM; tok_push(t); p=g; continue;
                }
            }
            /* C 整型后缀 U/L/LL（宿主源码与自举互编都要）。2026-12-05：后缀串记入
             * t.s（TK_NUM 的 s 此前恒 NULL）——供 _Generic/typeof 区分 int/long/long long。 */
            { const char*suf=end; int is_u=0, lcnt=0;
              while(*end=='u'||*end=='U'||*end=='l'||*end=='L') end++;
              if(end>suf){ char*ss=malloc((size_t)(end-suf)+1); memcpy(ss,suf,(size_t)(end-suf)); ss[end-suf]=0; t.s=ss; }
              /* D-21b（ADR-65）：后缀域按四段域收口。
               * ULL 精确域上界 2^63-1：uv/8 >= 2^60 即 uv >= 2^63；
               * LL 有符号精确域上界 2^62-1：uv/4 >= 2^60 即 uv >= 2^62。
               * 用除法比较避免大常数物化（host/guest 同口径；见 ADR-65 §5）。 */
              for(const char*q=suf; q<end; q++){
                  if(*q=='u'||*q=='U') is_u=1;
                  else if(*q=='l'||*q=='L') lcnt++;
              }
              if(!ovf){
                  tri_uw uv=(tri_uw)v;
                  if(lcnt>=2 && is_u && uv/8 >= 1152921504606846976ULL)
                      cx_errorf("literal overflow: %.*s suffix ULL exceeds unsigned long long domain (2^63-1)\n",
                                (int)(end-lit_start), lit_start);
                  else if(lcnt>=2 && !is_u && uv/4 >= 1152921504606846976ULL)
                      cx_errorf("literal overflow: %.*s suffix LL exceeds signed long long domain (2^62-1)\n",
                                (int)(end-lit_start), lit_start);
              }
            }
            {   /* 0.1.1a C1：字面量全程由每次乘加前的 litlim 守卫检查。
                 * host 分支保留这条最终比较作防御；溢出标记必须一起检查，不能让累加回绕逃过它。 */
#ifdef __TRIRV__
                if(ovf){ cx_errorf(
                    "literal overflow: %.*s exceeds 40-trit word (3^40)\n",
                    (int)(end-lit_start), lit_start); }
#else
                tri_wide lim=1; for(int i=0;i<40;i++) lim*=3;
                if(ovf||v>=lim){ cx_errorf(
                    "literal overflow: %.*s exceeds 40-trit word (3^40)\n",
                    (int)(end-lit_start), lit_start); }
#endif
            }
            t.kind=TK_NUM; t.numw=v; tok_push(t); p=end; continue;
        }
        if(*p=='"'){
            /* 0.1.21 根修：字面量缓冲原为 malloc(1024) 无界写入——>1KB 的
               字符串直接踩坏堆（20KB 字面量 stage0 rc=133、stage1 静默
               损坏实证）。改为倍增扩容 + 1 MiB 帽，超帽诚实报错。
               帽用十进制：本征方言里 1<<20 是 3^20（×3^k），不是 2^20。 */
            p++; int scap=1024; char *sbuf=malloc(scap); int sn=0;
            while(*p&&*p!='"'){
                char c;
                if(*p=='\\'&&p[1]){ c=(char)lex_escape(&p); p++; }   /* DEF-LEX-ESCAPE-01：与字符字面量共用解码 */
                else c=*p++;
                if(sn+1>=scap){
                    if(scap>=1048576){ fprintf(stderr,"string literal too long (>1 MiB)\n"); exit(1); }
                    scap*=2; sbuf=realloc(sbuf,(size_t)scap);
                }
                sbuf[sn++]=c;
            }
            if(*p)p++;
            if(sn+1>=scap){ scap*=2; sbuf=realloc(sbuf,(size_t)scap); }
            sbuf[sn++]='\0';
            /* 2026-12-05 省堆：收到实际长度。1024 的起步容量对短串是纯浪费——
               自编译 2,228 条字面量常驻 2.28M tryte，而请求字节合计不到 0.2M。
               缓冲此后只读（拼接字面量另开新缓冲），长度就是 slen（含结尾 NUL）。 */
            sbuf=realloc(sbuf,(size_t)sn);
            t.kind=TK_STR; t.s=sbuf; t.slen=sn; tok_push(t); continue;
        }
        if(*p=='\''){
            p++; char c=*p;
            if(c=='\\'&&p[1]) c=(char)lex_escape(&p);            /* DEF-LEX-ESCAPE-01：与字符串字面量共用解码 */
            t.kind=TK_NUM; t.numw=(tri_wide)(unsigned char)c; tok_push(t);
            p++; if(*p=='\'')p++; continue;
        }
        if(isid0((unsigned char)*p)){
            const char*q=p; while(isidc((unsigned char)*q))q++;
            int len=q-p; char*s=str_intern(p,len);
            if((*q=='"'||*q=='\'')&&(!strcmp(s,"L")||!strcmp(s,"u")||!strcmp(s,"U")||!strcmp(s,"u8"))){
                /* L"x" / u"x" / U"x" / u8"x"（及字符形式）：无宽字符运行时（libc 缺口清单里的
                 * wchar 项）。此前拆成标识符 + 字符串，报 "expect ';' got 'string literal'"。 */
                cx_errorf("L%d: error: %s string literals are not supported by trirv_cc"
                        " (no wide/char16_t/char32_t/char8_t runtime)\n",LEX.LEXLINE,s); t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=q; continue;
            }
            t.s=s; t.kind=is_kw(s)?TK_KW:TK_ID; tok_push(t); p=q; continue;
        }
        if(*p=='\\'){
            fprintf(stderr,"L%d: error: universal character names (\\u, \\U) in identifiers are not supported\n",
                    LEX.LEXLINE);
            exit(1);
        }
        if(*p=='.'&&p[1]>='0'&&p[1]<='9'){
            /* 无整数部分的浮点字面量（.5 / .5e3）：U1-1 解封，三进制原生解析 */
            const char*g=p+1; while(*g>='0'&&*g<='9')g++;
            if(*g=='e'||*g=='E'){ g++; if(*g=='+'||*g=='-')g++; while(*g>='0'&&*g<='9')g++; }
            if(*g=='f'||*g=='F'||*g=='l'||*g=='L') g++;
            LEX.FLOAT_SEEN=1;   /* U1-1：同上，字面量浮点类型触发 fsem 语义走查 */
            { char*ff=malloc((size_t)(g-p)+1); memcpy(ff,p,(size_t)(g-p)); ff[g-p]=0;
              t.numw=trv_dec_to_tf40(ff,(int)(g-p)); free(ff); }
            if(trv_fparse_err){ fparse_diag(lex_loc(),p,(int)(g-p));
                t.kind=TK_ERR; t.s="<error>"; tok_push(t); p=g; continue; }
            t.s=TRV_FLT_MARK; t.kind=TK_NUM; tok_push(t); p=g; continue;
        }
        /* 多字符运算符（共享表 cc/lex_kernel.h；C 方言顺序） */
        { const char*op=lex_match_punct(p,LEX_PUNCT_UNBOUNDED,LEX_DIALECT_C);
          if(op){ t.kind=TK_OP; t.s=(char*)op; tok_push(t); p+=strlen(op); continue; } }
        { t.kind=TK_OP; t.s=str_intern(p,1); tok_push(t); p++; }
    }
    LEX.P=p; LEX.LEX_BAD=CX.diag.bad; CX.diag.bad=saved_bad;
    if(!*p){
        Token e={0}; LEX.LEXCOL=(int)(p-LEX.LINESTART)+1;
        e.kind=TK_EOF; e.s=""; tok_push(e);
        LEX.LEX_DONE=1;
    }
}
#pragma GCC diagnostic pop
// clang-format on
