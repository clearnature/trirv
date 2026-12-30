// clang-format off
/* fe_c.c — SPLIT-CC SPLIT-4：C 前端（解析/类型/声明/初值/全局布局/hoist；原 cc/cc.c 逐字迁出）。 */
#ifndef TRV_FE_C_UNITY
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
#include "ctx.h"
#include "../type.c"
#define TRV_LEX_PP_UNITY 1
#include "../lex/lex_pp.c"
#undef TRV_LEX_PP_UNITY
extern SymState SYM;
extern char *symfn_name(int i);
extern int symfn_has_fbody(int i);
extern int symfn_is_static(int i);
extern char *symfn_rettype(int i);
extern int symfn_add_ast(Node *f, int kind);
#endif
static void *ext_alloc(size_t n){
    /* M3-04-3a-2：函数体解析期间负载归本函数 Arena（随后可整体回收），
       其余（文件作用域 / 导入 / 生成期）归全文件持久池。CUR_EXT 只在
       parse_block 的调用栈上非空，所以 nnew 的调用点无需知道归属。 */
    Arena *pool=SYM.CUR_EXT?SYM.CUR_EXT:&SYM.EXT_POOL;
    void *p=arena_alloc_zero(pool,n);
    if(!p){ fprintf(stderr,"trirv_cc: out of memory（Node 负载）\n"); exit(125); }
    return p;
}
static Node* nnew(NodeKind k){
    Node*n=calloc(1,sizeof(Node)); n->k=k;
    /* 这些种类一定会用到各自的负载，创建时即挂载 */
    switch(k){
    case N_DECL: n->dx=ext_alloc(sizeof(NodeDeclExt)); break;
    case N_FUNC: n->fx=ext_alloc(sizeof(NodeFuncExt)); break;
    case N_BLOCK: case N_INITLIST: case N_SWITCH: n->lx=ext_alloc(sizeof(NodeListExt)); break;
    case N_CALL: n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->sret_off=-1; break;
    case N_SIZEOF: n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->sret_off=-1; break;   /* C2-c：fty 存 sizeof 操作数的语义类型 */
    default: break;
    }
    return n;
}
static void vmt_add_multi(Node*fn,int idx,int ndims,int elem,
                          Node **dims,long long *stats){
    if(ndims<=0 || ndims>VMT_MAXD) return;
    if(SYM.NVMT>=SYM.CAPVMT){
        int nc=SYM.CAPVMT?SYM.CAPVMT*2:16;
        VmtEntry *na=(VmtEntry*)realloc(SYM.VMT,(size_t)nc*sizeof(VmtEntry));
        if(!na){ fprintf(stderr,"trirv_cc: out of memory（VMT）\n"); exit(125); }
        SYM.VMT=na; SYM.CAPVMT=nc;
    }
    VmtEntry *e=&SYM.VMT[SYM.NVMT++];
    e->fn=fn; e->idx=idx; e->ndims=ndims; e->elem=elem;
    for(int i=0;i<ndims;i++){ e->dim[i]=dims[i]; e->stat[i]=stats[i]; }
}
/* M3-04-2a：函数下降完即删本函数的 VMT/VOLP 条目。
 * 键是 N_FUNC（常驻），条目本身只有 gen_func 消费；流式下降后不再需要。
 * 不删的后果：条目跨函数累积，且 VMT 定长 64 会在多 VLA 形参 TU 里静默丢弃。 */
static void vmt_drop_fn(Node*fn){
    int w=0;
    for(int i=0;i<SYM.NVMT;i++) if(SYM.VMT[i].fn!=fn) SYM.VMT[w++]=SYM.VMT[i];
    SYM.NVMT=w;
}
static void *grow(void*p,int*cap,int need,int sz){
    if(need>=*cap){ *cap=(*cap?*cap*2:8); while(need>=*cap)*cap*=2; p=realloc(p,*cap*sz); }
    return p;
}
static void *grow15(void*p,int*cap,int need,int sz){
    if(need>=*cap){ int nc=*cap?*cap*3/2:8; if(nc<=need) nc=need+1; *cap=nc; p=realloc(p,(size_t)nc*sz); }
    return p;
}

/* ===================== 递归下降 Parser ===================== */
static Token* cur(void){ return tok_at(LEX.IPOS); }
static int at(const char*v){ Token*t=cur(); return t->s&&!strcmp(t->s,v)&&(t->kind==TK_OP||t->kind==TK_KW); }
static int atk(TokKind k){ return cur()->kind==k; }
/* S4：结尾记号不越过——出错恢复后各循环在文件尾停得住 */
static Token* take(void){
    Token*t=tok_at(LEX.IPOS);
    if(t->kind==TK_EOF) return t;
    LEX.IPOS++;
    return t;
}
/* 诊断用的 token 描述（2026-12-05）：TK_NUM/TK_STR 的 s 不是词文本（数字的 s 现为
   后缀串），此前 expect 报错一律打 "got '(null)'"——`_BitInt(65) x` 的真实位置
   （数字 65 处）被掩盖。只影响报错文本。 */
static void tri_wide_dec(tri_wide v,char*out,size_t cap);
static const char*tok_desc(void){
    static char nb[48];
    Token*t=cur();
    if(!t) return "?";
    if(t->kind==TK_NUM){ tri_wide_dec(t->numw,nb,sizeof(nb)); return nb; }
    if(t->kind==TK_STR) return "string literal";
    if(t->kind==TK_EOF) return "end of file";
    return t->s?t->s:"?";
}
/* SourceLoc 读取口：行号取 Token.line，列号取该 kind 的紧凑槽（见 Token 注释）。 */
static void tok_srcloc(Token*t, SourceLoc*out){
    out->line=t->line;
    out->col=t->kind==TK_STR?(int)t->numw:t->slen;
}
static int tok_line(Token*t){ SourceLoc l; tok_srcloc(t,&l); return l.line; }
static int cur_line(void){ return tok_line(cur()); }
/* 报错时的 token 上下文（TRV_CTX=1 开启，默认关——不改变任何现有输出）：
 * "expect … got …" 只给一个 token，定位嵌套声明/表达式里的出错点全靠猜。 */
static void tok_context(void){
    int i;
    for(i=LEX.IPOS-12;i<LEX.IPOS;i++){
        Token*t=tok_at(i);
        if(i>=0&&t->s){ SourceLoc loc; tok_srcloc(t,&loc); fprintf(stderr,"    tok[%d]=L%d:%d '%s'\n",i,loc.line,loc.col,t->s); }
    }
    { Token*t=cur(); SourceLoc loc; tok_srcloc(t,&loc);
      fprintf(stderr,"    tok[%d]=L%d:%d '%s'  <- here\n",LEX.IPOS,loc.line,loc.col,tok_desc());
      sm_show(loc.line); }
}
static Token* expect(const char*v){ if(!at(v)){ cx_errorf("L%d: expect '%s' got '%s'\n",cur_line(),v,tok_desc()); if(getenv("TRV_CTX")) tok_context(); return cur();} return take(); }
static int accept(const char*v){
    if(!at(v)) return 0;
    LEX.IPOS++;
    return 1;
}
/* 段表/保存栈自检（TRV_TOK_SELFTEST=1 时在 lex 之后、解析之前执行；正常产物零影响）：
 * 段边界 4095/4096、8191/8192 的 tok_at 寻址，保存栈往返，越界哨兵。 */
typedef struct { TokKind kind; tri_wide numw; char *s; int slen; int line; } TokSnap;
static void tok_snap(int i, TokSnap *o){
    Token *t=tok_at(i);
    o->kind=t->kind; o->numw=t->numw; o->s=t->s; o->slen=t->slen; o->line=t->line;
}
static int tok_snap_eq(int i, const TokSnap *o){
    Token *t=tok_at(i);
    return t->kind==o->kind&&t->numw==o->numw&&t->s==o->s&&t->slen==o->slen&&t->line==o->line;
}
static void tok_selftest(void){
    int i, bad=0, ntok=LEX.NTOK, saved=LEX.IPOS;
    TokSnap a,b,c,d,back;
    if(ntok<8193){ fprintf(stderr,"TRV_TOK_SELFTEST: ntok=%d too small (>=8193 required)\n",ntok); exit(1); }
    if(LEX.NSEG!=(ntok+TOK_SEG_SIZE-1)/TOK_SEG_SIZE) bad++;
    for(i=0;i<LEX.NSEG;i++){
        if(!LEX.SEG[i].tok||LEX.SEG[i].base!=i*TOK_SEG_SIZE) bad++;
        if(LEX.SEG[i].cap<=0||LEX.SEG[i].cap>TOK_SEG_SIZE) bad++;
    }
    for(i=0;i<ntok;i++){
        int s=i/TOK_SEG_SIZE, off=i%TOK_SEG_SIZE;
        if(tok_at(i)!=&LEX.SEG[s].tok[off]) bad++;
    }
    tok_snap(4084,&back); tok_snap(4095,&a); tok_snap(4096,&b); tok_snap(8191,&c); tok_snap(8192,&d);
    TOK_SAVE_AT(4095); TOK_RESTORE();
    if(LEX.IPOS!=4095) bad++;
    TOK_SAVE();
    take(); take(); take();
    TOK_RESTORE();
    if(LEX.IPOS!=4095) bad++;
    TOK_SAVE_AT(4096); TOK_RESTORE();
    if(LEX.IPOS!=4096) bad++;
    if(tok_at(LEX.IPOS-12)!=&LEX.SEG[0].tok[4084]) bad++;
    if(!tok_snap_eq(LEX.IPOS-12,&back)) bad++;
    if(!tok_snap_eq(4095,&a)||!tok_snap_eq(4096,&b)||!tok_snap_eq(8191,&c)||!tok_snap_eq(8192,&d)) bad++;
    if(tok_at(ntok)->kind!=TK_EOF||tok_at(ntok)->s!=NULL) bad++;
    if(tok_at(-1)->kind!=TK_EOF||tok_at(-1)->s!=NULL) bad++;
    TOK_SAVE_AT(saved); TOK_RESTORE();
    if(TOK_SP!=0) bad++;
    if(bad){ fprintf(stderr,"TRV_TOK_SELFTEST FAIL bad=%d\n",bad); exit(1); }
    printf("TRV_TOK_SELFTEST ok nseg=%d seg_size=%d\n",LEX.NSEG,TOK_SEG_SIZE);
    exit(0);
}
/* S4：名字位（声明符 / 标签 / 成员 / 形参 / goto 标签）上是数字或字符串字面量时，不能直接取 take()->s：
 * 数字记号的 s 是后缀串（多半为空），后面的 strcmp / strdup 空指针崩溃——顶层 `int 5;`、`typedef int 5;`、
 * `goto 5;` 即 SIGSEGV；`struct S { int 5; };`、`void f(int 5){}` 则静默编过。只拦这两种（其余记号照旧走
 * 原有的 expect 诊断，首条诊断不变）：报错、不吃记号、名字记空串。 */
static char* take_name(int line){
    if(atk(TK_NUM)||atk(TK_STR)){ cx_errorf("L%d: error: expected identifier, got '%s'\n",line,tok_desc()); return ""; }
    return take()->s;
}
/* 数组维度：子集只接受正整数字面量（40-trit 全精度）。
 * 上限 3^14=4782968 trytes：16MiB 栈的约 29%，给多对象留余量；
 * 禁止 atoi/int 截断造成静默小帧。 */
#define TRI_MAX_OBJ_BYTES 4782969
static void tri_wide_dec(tri_wide v,char*out,size_t cap){
    char tmp[64]; int n=0, neg=v<0;
    tri_uw u = neg ? (tri_uw)(-(v+1)) + 1 : (tri_uw)v;
    do { tmp[n++]=(char)('0'+(int)(u%10)); u/=10; } while(u);
    if(neg) tmp[n++]='-';
    if((size_t)n>=cap) n=(int)cap-1;
    for(int i=0;i<n;i++) out[i]=tmp[n-1-i];
    out[n]=0;
}
/* DEF-DECL-MIX-01（2026-12-11）的降级计数：同一声明里混写函数声明符时，块作用域的原型
 * 不登记（与既有单条块内原型同口径）——记数而不是报错。TRV_VERIFY_REPORT 里可见。 */
static int declmix_partial;
/* DEF-GLOB-CL-01（2026-12-11）：文件作用域复合字面量落地计数。按值形态剥进静态展开路，
 * 取址形态建匿名静态对象；两者都在这里计数，TRV_VERIFY_REPORT 的 gcl 字段可见。 */
static int gcl_lowered, gcl_anon_seq;
static Node *parse_expr(void);
static Node* parse_comma_expr(void);
static Node* parse_assign(void);
static int const_eval(Node*n, tri_wide*out);
static Type* incomplete_agg(Type *adt);   /* 不完整聚合体诊断（语义版，定义在后段） */
static void array_dim_text(char*out,size_t cap){
    Token*t=cur();
    /* 字面量打头的算式（int a[1+2]、a[1 ? 2 : 3]）也走常量表达式通道（M2-3a B3）：此前只认孤零零的字面量，
       其后跟运算符就报 expect ']' */
    if(t->kind!=TK_NUM||!tok_at(LEX.IPOS+1)->s||strcmp(tok_at(LEX.IPOS+1)->s,"]")){
        /* 命名常量 / 常量表达式维度（2026-12-05）：`enum {N=5}; int a[N];`、
           `constexpr int K=3; int b[K+1];`、`int c[sizeof(int)]`——C89 起就合法，
           此前只认数字字面量（"must be a positive integer literal"）。
           运行期维度（VLA）不走这里：调用方先判 TK_NUM / 标识符再分流。 */
        int dln=tok_line(t);
        Node*de=parse_expr(); tri_wide dv=0;
        if(!const_eval(de,&dv)){
            cx_errorf("L%d: array size must be a constant expression\n",dln); out[0]='1'; out[1]=0; return;
        }
        if(dv<=0||dv>TRI_MAX_OBJ_BYTES){
            char vs[64]; tri_wide_dec(dv,vs,sizeof(vs));
            cx_errorf("L%d: array size %s outside [1, %d]\n",dln,vs,TRI_MAX_OBJ_BYTES); out[0]='1'; out[1]=0; return;
        }
        tri_wide_dec(dv,out,cap);
        return;
    }
    take();
    tri_wide v=t->numw;
    if(v<=0 || v>TRI_MAX_OBJ_BYTES){
        char vs[64]; tri_wide_dec(v,vs,sizeof(vs));
        cx_errorf("L%d: array size %s outside [1, %d]\n",
                tok_line(t),vs,TRI_MAX_OBJ_BYTES); out[0]='1'; out[1]=0; return;
    }
    tri_wide_dec(v,out,cap);
}


static Node *parse_expr(void);
static Node *parse_stmt(void);
static Node *parse_stmt_rc(void);
static Node *parse_block(void);

/* 别名查找（B7-d）：两段式全在统一表——先块级（depth≥0，反向扫描=最内层先命中，
 * 与旧 LTDEFS 平表同序），未命中再文件级（depth<0，**正序**扫描=先来者先命中，
 * 与旧 TYPEDEFS 平表同序）。 */
static SymEnt *typedef_ent(const char*name){
    int i;
    for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==SK_TYPEDEF&&SYM.SE[i].depth>=0&&!strcmp(SYM.SE[i].name,name)) return &SYM.SE[i];
    for(i=0;i<SYM.NSE;i++) if(SYM.SE[i].kind==SK_TYPEDEF&&SYM.SE[i].depth<0&&!strcmp(SYM.SE[i].name,name)) return &SYM.SE[i];
    return NULL;
}
/* 是不是别名名（M3-3b B3-c：全部调用点都只做存在性判断，别名条目不再存类型串）。 */
static int typedef_find(const char*name){
    return typedef_ent(name)!=NULL;
}
/* 别名登记的函数类型（M2-3a B1）；查找顺序同 typedef_find（块作用域先于文件作用域）。 */
static Type *typedef_find_adt(const char*name){
    SymEnt*e=typedef_ent(name); return e?e->adt:NULL;
}
/* 别名登记的布局类型（M2-3b C1）；查找顺序同上。 */
static Type *typedef_find_ladt(const char*name){
    SymEnt*e=typedef_ent(name); return e?e->ladt:NULL;
}
static void struct_def_semi(const char*name);
static void skip_attr(void){
    /* M6 第二刀（2026-12-29）：布局属性从「诚实拒收」升级为「捕获-消费」。
     * [[packed]] / [[aligned(N)]]（及 GNU 拼写，含 [[gnu::…]]）→ 挂起旗标，
     * 由 struct/union 定义位消费（struct_def_semi 读 SYM.DEF_*）；未消费的旗标
     * 在下一个属性扫描点诚实拒绝（泄漏守卫——静默忽略会把偏移错位带到运行期）。
     * 其余属性（maybe_unused 等）照旧忽略；vector_size 照旧拒绝。 */
    /* 泄漏守卫在 spec_out 终点（未消费到 struct/union 定义位 = 诚实拒绝）；
     * skip_attr 自身可多次连续扫描（struct 后 / tag 后 / 成员后均为合法捕获位），合并旗标。 */
    while(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){
        int aln=cur_line();
        take(); take();
        int depth=2;
        while(depth>0&&!atk(TK_EOF)){
            if(at("[")) depth++;
            else if(at("]")) depth--;
            else if(cur()->s){
                const char*w=cur()->s;
                if(!strcmp(w,"packed")||!strcmp(w,"__packed__")||!strcmp(w,"gnu::packed")){
                    SYM.ATTR_PACKED=1;
                }
                else if(!strcmp(w,"aligned")||!strcmp(w,"__aligned__")||!strcmp(w,"gnu::aligned")){
                    /* [[aligned(N)]]：peek "(N)" 捕获 N（cur 仍是 aligned 本 token）；
                     * 缺 N = 无实参形式（语义=抬到最大适度对齐——无对应目标值，诚实拒绝） */
                    Token*n1=tok_at(LEX.IPOS+1);
                    if(n1&&n1->s&&!strcmp(n1->s,"(")){
                        take(); take();                 /* aligned ( */
                        if(atk(TK_NUM)){ SYM.ATTR_ALIGN=(int)cur()->numw; take(); }
                        else { cx_errorf("L%d: fatal error: [[aligned]] 需要整数实参"
                                "（[[aligned(N)]]；无实参形式未支持）\n",aln); }
                        if(at(")")) take();
                    } else {
                        cx_errorf("L%d: fatal error: [[aligned]] 需要整数实参"
                                "（[[aligned(N)]]；无实参形式未支持）\n",aln);
                    }
                    continue;   /* 已消费 aligned(N)：cur=首个 ']'，交回深度计数（勿再走循环尾 take） */
                }
                else if(!strcmp(w,"vector_size")){
                    cx_errorf("L%d: error: [[gnu::vector_size]] is not supported on TriRV\n",aln);
                }
            }
            take();
        }
    }
    while(at("__attribute__")){
        take();
        if(!at("(")) continue;
        take();                       /* 外层 ( */
        if(at("(")) take();           /* GCC 惯用双括号：内层 ( 可选拼写 */
        for(;;){                      /* 实参逐个：packed / aligned(N) / 其他（跳过） */
            if(atk(TK_EOF)) break;
            if(at(")")){ take(); break; }                /* 关闭（内层或单层） */
            if(cur()->s){
                const char*w=cur()->s;
                if(!strcmp(w,"packed")||!strcmp(w,"__packed__")){
                    SYM.ATTR_PACKED=1; take(); continue;
                }
                if(!strcmp(w,"aligned")||!strcmp(w,"__aligned__")){
                    take();
                    if(at("(")){ take();
                        if(atk(TK_NUM)){ SYM.ATTR_ALIGN=(int)cur()->numw; take(); }
                        else { cx_errorf("L%d: fatal error: aligned 需要整数实参"
                                "（aligned(N)）\n",cur_line()); }
                        if(at(")")) take();
                    }
                    continue;
                }
            }
            take();
        }
        if(at(")")) take();           /* GCC 双括号外层闭合（可选拼写） */
    }
}
/* 限定符：const 解析后丢弃（无写保护检查）；volatile 记入 LAST_TYPE_VOLATILE，
 * 由声明处写进 Type ADT 的 quals（TQ_VOLATILE）并强制访存。 */
static int accept_qual(void){
    if(accept("const")) return 1;
    /* restrict（C99 6.7.3.1）及 GNU 拼写：只约束别名的优化许可，本编译器不做相应优化——
     * 语法上接受即可。2026-12-05 前连语法都不认（libc 常见 `int * restrict d` 被拒）。 */
    if(accept("restrict")||accept("__restrict")||accept("__restrict__")) return 1;
    if(accept("volatile")){ SYM.LAST_TYPE_VOLATILE=1; return 1; }
    /* C11 限定符位的 _Atomic（int _Atomic x;）：旗标置位同说明符位，spec_out 统一落 TQ_ATOMIC。
     * volatile 别名置位理由同上（原子 ⊇ volatile 访存纪律）。 */
    if(accept("_Atomic")){ SYM.LAST_TYPE_ATOMIC=1; SYM.LAST_TYPE_VOLATILE=1; return 1; }
    return 0;
}
static Type *expr_type_adt(Node*n);                  /* P1.5：唯一的表达式类型视图 */
static void algn_add(const char*name){
    SYM.ALGN=realloc(SYM.ALGN,(size_t)(SYM.NALGN+1)*64);
    snprintf(SYM.ALGN+(size_t)SYM.NALGN*64,64,"%s",name?name:""); SYM.NALGN++;
}
static int typeof_align_ok(const char*name);        /* 定义在 global_find 之后（查 Global.align） */
static int alignas_arg(void);                        /* C11 _Alignas 实参（定义在 ty_align_of 之后） */
static void alignas_trailing(void);
static int align_effective(const char *name,int align,int natural,int line);
static int bitint_spec(int uns);              /* C23 _BitInt(N) 说明符：返回宽度（定义在 parse_type 之后） */
/* ---- B7：作用域栈与统一表 ---- */
static void sym_open(void){
    if(SYM.NSCOPE>=SYM.CAPSCOPE){
        SYM.CAPSCOPE=SYM.CAPSCOPE?SYM.CAPSCOPE*2:64;
        SYM.SCOPE=realloc(SYM.SCOPE,(size_t)SYM.CAPSCOPE*sizeof(int));
        if(!SYM.SCOPE){ fprintf(stderr,"trirv_cc: out of memory（作用域栈）\n"); exit(125); }
    }
    SYM.SCOPE[SYM.NSCOPE++]=SYM.NSE;
}
static void sym_close(void){
    if(SYM.NSCOPE>0) SYM.NSE=SYM.SCOPE[--SYM.NSCOPE];
}
static SymEnt *sym_put(const char *name,int kind){
    if(SYM.NSE>=SYM.CAPSE){
        SYM.CAPSE=SYM.CAPSE?SYM.CAPSE*2:64;
        SYM.SE=realloc(SYM.SE,(size_t)SYM.CAPSE*sizeof(SymEnt));
        if(!SYM.SE){ fprintf(stderr,"trirv_cc: out of memory（符号表）\n"); exit(125); }
    }
    {   SymEnt*e=&SYM.SE[SYM.NSE++];
        e->name=name; e->kind=kind; e->depth=SYM.NSCOPE-1;
        e->adt=NULL; e->ladt=NULL; e->uname=NULL; e->ukind=0; e->udef=0; e->val=0;
        return e; }
}
/* 时间序反向扫描：最内层/最新登记先命中（与各原平表的反向扫描同序）。 */
/* DEF-ENUM-SHADOW-01 修复（W4.1d A 轨）：名字在当前作用域栈里是不是可见的枚举常量。
   普通标识符命名空间从栈顶往下（SE 时间序，sym_close 已截断封闭作用域）第一个同名的非标签条目即
   可见者：它是 SK_ENUMC 才算枚举常量——被内层同名变量/形参/typedef/constexpr 遮蔽时返回 0。 */
static int is_enum_const_visible(const char *name){
    int i;
    for(i=SYM.NSE-1;i>=0;i--){
        int k=SYM.SE[i].kind;
        if(k!=SK_TAG&&!strcmp(SYM.SE[i].name,name)) return k==SK_ENUMC;
    }
    return 0;
}
static SymEnt *sym_find_top(const char *name,int kind){
    int i;
    for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==kind&&!strcmp(SYM.SE[i].name,name)) return &SYM.SE[i];
    return NULL;
}
static void ptype_push(const char *name, Type *adt){
    SymEnt*e=sym_put(name,SK_VAR);
    e->adt=adt;
}
static Type *ptype_find_adt(const char *name){
    SymEnt*e=sym_find_top(name,SK_VAR); return e?e->adt:NULL;
}
/* 是不是解析期可见的形参名（两个调用点都只做存在性判断）。 */
static int ptype_is_param(const char *name){
    return sym_find_top(name,SK_VAR)!=NULL;
}
/* C23 constexpr 对象的值表（2026-12-05）：const_eval 的 N_VAR 分支查这里——
   `constexpr int K = 3; constexpr int L = K + 1; static_assert(L == 4);`
   B7-b 迁入统一表（SK_CEXPR）：条目按时间序追加、出块由 sym_close 截断到本层基线。
   文件作用域条目在其后任何 sym_open/close 循环的基线之内，不被回收——原 depth=-1
   灰技巧连同 >512 定容上限一并退役（统一表按需扩容）。 */
static void cexpr_add(const char*name, tri_wide val){
    SymEnt*e=sym_put(name,SK_CEXPR); e->val=val;
}
static int cexpr_find(const char*name, tri_wide*out){
    SymEnt*e=sym_find_top(name,SK_CEXPR);
    if(e){ *out=e->val; return 1; }
    return 0;
}
/* 具名整型常量：constexpr 对象、枚举常量（const_eval / 静态初值折叠共用） */
static int named_const(const char*name, tri_wide*out){
    if(!name) return 0;
    if(cexpr_find(name,out)) return 1;
    { SymEnt*e=is_enum_const_visible(name)?sym_find_top(name,SK_ENUMC):NULL;   /* DEF-ENUM-SHADOW-01：被内层同名变量遮蔽时不可见 */
      if(e){ *out=e->val; return 1; } }
    return 0;
}
static const char* tag_kind_str(int k){ return k==1?"union":k==2?"enum":"struct"; }
static const char* tag_uname(int i){ return (i>=0&&i<SYM.NSE)?SYM.SE[i].uname:"?"; }
/* 当前作用域的同名标签（无则 -1）。下标而非指针返回：SE 扩容会搬内容（下标不变）。 */
static int tag_same_scope(const char*name){
    int i;
    for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==SK_TAG&&!strcmp(SYM.SE[i].name,name)&&SYM.SE[i].depth==SYM.NSCOPE-1) return i;
    return -1;
}
static int tag_new(const char*name,int kind){
    SymEnt*e=sym_put(name,SK_TAG);   /* name 借用记号串（存活整编译） */
    e->ukind=kind;
    if(SYM.NSCOPE-1>=0){ char ub[112]; snprintf(ub,sizeof(ub),"%s@%d",name,SYM.TAG_SEQ++); e->uname=strdup(ub); }
    else e->uname=name;
    return SYM.NSE-1;
}
static void tag_check_kind(int i,int kind,int line){
    if(SYM.SE[i].ukind!=kind){
        cx_errorf("L%d: error: use of tag '%s' with tag type that does not match previous declaration"
                " (previously declared as %s)\n",line,SYM.SE[i].name,tag_kind_str(SYM.SE[i].ukind));
    }
}
/* 定义体开始（defining=1）或独立的 `struct S;` 声明（defining=0）：当前作用域已有同名标签
 * → 同一类型（种类须一致；重复定义报错）；没有 → 在当前作用域**新建**（遮蔽外层同名的
 * 其他类型——不同作用域的标签是不同类型，C11 6.7.2.3p5）。 */
static int tag_declare(const char*name,int kind,int line,int defining){
    int t=tag_same_scope(name);
    if(t>=0){
        tag_check_kind(t,kind,line);
        if(defining&&SYM.SE[t].udef){
            cx_errorf("L%d: error: redefinition of '%s %s'\n",line,tag_kind_str(kind),name);
        }
        return t;
    }
    return tag_new(name,kind);
}
/* 类型引用（`struct S *p;`、`struct S f(…)`、成员指针、sizeof）：当前作用域有同名标签用之；
 * 否则绑定到可见的外层标签（不新建——`struct S *p` 是最常见的写法，不能把它变成新类型）；
 * 都没有才新建（引用即前向声明）。 */
static int tag_ref(const char*name,int kind,int line){
    int i,t=tag_same_scope(name);
    if(t<0){
        for(i=SYM.NSE-1;i>=0;i--) if(SYM.SE[i].kind==SK_TAG&&!strcmp(SYM.SE[i].name,name)){ t=i; break; }
    }
    if(t<0) return tag_new(name,kind);
    tag_check_kind(t,kind,line);
    return t;
}
static void ltypedef_add(const char*name,Type *adt,Type *ladt){
    /* B7-c：条目按构造借用声明处名字（Token/AST 存活整编译）。M3-3b B3-c：别名条目不再存
     * 类型串（real 形参退役），只存语义类型。 */
    SymEnt*e=sym_put(name,SK_TYPEDEF);
    e->adt=adt; e->ladt=ladt;
}
/* enum 定义体 { A [= 整型常量表达式], B, … }：成员注册到 ENUMC 表。
 * 2026-12-05 起枚举值可写常量表达式（`A = 1 << 4`、`B = A + 1`、`S = sizeof(int)`）——
 * 此前只认 ±数字字面量；表满（>256）此前静默丢弃后续常量，现诚实报错。 */
static void enum_body(void){
    tri_wide next=0;
    expect("{");
    while(!at("}")&&!atk(TK_EOF)){
        int eln;
        char*em_name;
        tri_wide em_val=next;
        if(!atk(TK_ID)) break;
        eln=cur_line();
        em_name=take()->s;
        if(accept("=")){
            Node*ee=parse_expr();           /* C11 6.7.2.2：枚举值是 constant-expression = 条件表达式（含 ?:） */
            if(!const_eval(ee,&em_val)){
                cx_errorf("L%d: enumerator value for '%s' must be an integer constant expression\n",
                        eln,em_name);
            }
        }
        { SymEnt*e=sym_put(em_name,SK_ENUMC);   /* B7-e：名字借用记号串；块作用域由当前层基线承载 */
          e->val=em_val; }
        next=em_val+1;
        if(!accept(",")) break;
    }
    expect("}");
}
                /* P1.4b：Type ADT 驻留上下文（main 里创建）。
                                          * 2026-12-05 定义前移至此：typeof 在 parse_type 内用到。 */
static char* parse_type(void);            /* 函数体内 typeof 分支递归用到 */
static void decl_array_quals(void);       /* 抽象数组维度里的 static / 限定词（定义见声明符文法一节） */

/* 类型串的唯一打印出口（M2-3b C1）：类型串从 Type* 打印，只给代码生成与 TRVO 用。 */
static char *ty_print(Type *t){ return t?type_to_string(t):NULL; }   /* TRV-TY-EXEMPT: print 诊断/产出打印唯一出口（ty_print 驻点） C4 */
static Type *struct_type_cb(const char *agg);
static Type *type_apply_atomic(Type *t);   /* _Atomic 落 Type ADT（定义在 type_apply_volatile 旁） */
/* 说明符收尾：带出语义类型与布局类型，类型串由布局类型打印；没有布局类型时按语义类型打印，
 * 两个都没有只得空串（分配失败）。 */
static char *spec_out(Type **padt, Type **pldt, Type *t, Type *lt, int nst, int *pnstars){
    /* _Atomic 说明符统一应用点（M6 第一刀）：声明位与类型名位（cast/sizeof）都经 spec_out
     * 收口——散在 N 处落 TQ 必漏一处即静默丢原子性。
     * 诊断边界（C11 6.7.2.4 + 本仓锁表回退排期）：
     *   数组/函数 → 硬错误（C11 禁止）；聚合体 → 第一刀显式拒绝（锁表回退排期，绝不静默降级）；
     *   原子重嵌套 → 静默跳过（type_qualified 幂等）。指针形态（星已剥，t=基底）→ 原子基底。 */
    if(SYM.LAST_TYPE_ATOMIC && t && !type_is_atomic(t)){
        int k=type_kind(t);
        if(k==TY_ARRAY||k==TY_FUNC){
            cx_errorf("L%d: error: atomic applied to invalid type (array/function cannot be atomic-qualified)\n",
                    cur_line());
        } else if(k==TY_STRUCT||k==TY_UNION){
            cx_errorf("L%d: UNSUPPORTED: _Atomic 聚合体需要锁表回退（M6 后续刀，暂拒绝——不静默降级）\n",
                    cur_line());
        } else {
            t=type_apply_atomic(t);
        }
    }
    /* M6 第二刀：布局属性泄漏守卫——旗标只能被 struct/union 定义位消费；
     * 活到说明符收口 = 消费位不存在（[[packed]] int x 等），诚实拒绝不静默。 */
    if(SYM.ATTR_PACKED||SYM.ATTR_ALIGN){
        cx_errorf("L%d: fatal error: packed/aligned 仅支持 struct/union 定义位"
                "（置于 struct 关键字之前；对象对齐请用 _Alignas）\n",cur_line());
        SYM.ATTR_PACKED=0; SYM.ATTR_ALIGN=0;
    }
    if(pnstars) *pnstars=nst;
    if(padt) *padt=t;
    if(pldt) *pldt=lt;
    if(!lt) lt=t;
    return lt?ty_print(lt):strdup("");
}
/* 多声明符的后续声明符从「吸收星号之前的说明符串」起步：趁还没吃星号先记一份。 */
static void spec_pbase(Type *lt, char *pbase){
    char *bs=ty_print(lt);
    snprintf(pbase,256,"%s",bs?bs:"");
    free(bs);
}
/* 说明符按名取聚合体类型（"struct X" / "union X"）。struct_type_cb 认不出（标签还没定义）就给不完整的那份，
 * 与此前按类型串取类型的口径相同。成员里还有认不出的类型时它第一次交不出（空），但类型已进缓存，再取一次
 * 拿得到不完整的那份：语义类型沿用第一次的结果，布局类型取缓存里的——类型串照样打印得出来。 */
static void agg_spec_type(const char *name, int isu, Type **ps, Type **pl){
    Type *t=struct_type_cb(name);
    *ps=t; *pl=t?t:struct_type_cb(name);
    if(!*ps&&!*pl) *ps=*pl=type_struct_incomplete(CX.types,name+(isu?6:7),isu);
}
/* 声明符 / 说明符的数组维度套在类型的最外层：T d[N] 是 N 个 T（C11 6.7.6p1）。书写顺序 d[N][M]
 * 里先写的 N 是最外层，所以维度收齐之后从最后一维往回叠（lens 按书写顺序；空维度 [] 记 -1）。
 * 基类型自身是数组时这一点才是关键：typedef int G[2][3]; G x[2] 的 x 是 2 个 G，即 int[2][2][3]；
 * 把 [2] 接到 G 的维度后面（int[2][3][2]）会让 x 成了「2 个 [3] 个 [2]」，逐级下标的跨距全错。
 * t 为空一路返回空。 */
static Type *dims_fold(Type *t, const long long *lens, int n){
    int i;
    for(i=n-1;t&&i>=0;i--) t=type_array(CX.types,t,lens[i],0);
    return t;
}
static char *dims_print(Type *lt, const long long *lens, int n){
    lt=dims_fold(lt,lens,n);
    return lt?ty_print(lt):NULL;
}
/* 声明符维度的布局基类型：只在它自身是数组类型时返回（先脱掉本声明符的 nptr 个 '*'）；
 * 其余情况的布局串照旧接尾，与按构造打印逐字节相同。 */
static Type *dcl_arr_base(Type *lt, int nptr){
    while(lt&&nptr>0){ lt=type_ptr(CX.types,lt,0); nptr--; }
    return lt&&type_kind(lt)==TY_ARRAY?lt:NULL;
}
/* 声明符的数组维度（书写顺序）：维度表按需增长——不设新的维度上限。dims_init 之后逐维 dims_push，
 * 用完 dims_free（超过内置的 16 维才占堆）。 */
typedef struct { long long *v; long long buf[16]; int n, cap; } Dims;
static void dims_init(Dims *d){ d->v=d->buf; d->n=0; d->cap=16; }
static void dims_push(Dims *d, long long len){
    if(d->n>=d->cap){
        int nc=d->cap*2;
        long long *nv=realloc(d->v==d->buf?NULL:d->v,(size_t)nc*sizeof(long long));
        if(!nv){ fprintf(stderr,"trirv_cc: out of memory（数组维度表）\n"); exit(125); }
        if(d->v==d->buf) memcpy(nv,d->buf,sizeof d->buf);
        d->v=nv; d->cap=nc;
    }
    d->v[d->n++]=len;
}
static void dims_free(Dims *d){ if(d->v!=d->buf) free(d->v); }
/* 说明符之后的抽象数组 T[N][M]（2026-12-05）：紧跟类型的 "[" 只可能是类型名的一部分（声明 `int a[4]` 的
 * "[" 在名字之后，到不了这里）——sizeof(int[4])、_Alignof(int[4])、_Generic 关联类型、typedef int Row[4];
 * 数组别名再套维度 sizeof(A[3]) 都需要它。三个出口（typeof、别名、其余说明符）统一走这里。
 * 维度收齐后从最后一维往回叠（dims_fold）：书写顺序 = 外维在前，int[2][3] 就是 2 个 int[3]；
 * 别名自身是数组时新维在它的外层（typedef int G[2]; sizeof(G[3]) 是 int[2][3]）。
 * 维度表按需增长——不设新的维度上限。 */
static void spec_abstract_arrays(Type **pt, Type **plt){
    Type *t0=*pt, *lt0=*plt, *t=t0, *lt=lt0;
    long long dlbuf[16], *dl=dlbuf; int nd=0, cap=16;
    if(!at("[")||SYM.PT_NO_ARRAY) return;
    while(at("[")){
        take();
        decl_array_quals();                /* [static N] / [const N]（抽象形参 int[static 3]） */
        char cnt[32]=""; long long alen=-1;   /* 空维度 [] = 不完整数组类型（int[]） */
        if(!at("]")){ array_dim_text(cnt,sizeof(cnt)); alen=atoi(cnt); }
        expect("]");
        if(nd>=cap){
            long long *nb=realloc(dl==dlbuf?NULL:dl,(size_t)cap*2*sizeof(long long));
            if(!nb){ fprintf(stderr,"trirv_cc: out of memory（数组维度表）\n"); exit(125); }
            if(dl==dlbuf) memcpy(nb,dlbuf,sizeof dlbuf);
            dl=nb; cap*=2;
        }
        dl[nd++]=alen;
        lt=dims_fold(lt0,dl,nd); t=dims_fold(t0,dl,nd);
    }
    if(dl!=dlbuf) free(dl);
    *pt=t; *plt=lt;
}
/* W4.1d A1（2026-12-24 蓝图定稿）：_Complex 显式拒绝——P5 复数子集撤销（真语义留 Month 4–6 tricpp 轨）。
   解析期拒绝、exit(2)、不出产物；不静默回退。原 complex_type() 无调用点，随之删除。 */
/* M6 第三刀（2026-12-29）：_Complex 真语义复活（P5 载体原样：re/im 两个 TF40 字）。
 * A1 撤销的原因是自举堆收口，不是语义缺陷；本刀按 M6-pending「A1 显式拒 7 例转真支持」恢复，
 * 并补 P5 缺的乘除（F 族分量四则）——见 eval 侧 complex_bin_into / complex_mul_into。 */
static void complex_struct_init(void);
static const char *struct_key(int is_union,const char*name);   /* 定义在布局表区（前置引用） */
static Global* global_add(const char*name,char*ty,int size,Node*init,Type *adt);   /* 全局登记（前置引用） */
static Type *complex_type(void){
    complex_struct_init();
    Type *t=struct_type_cb("struct __trv_complex");
    return t?t:type_struct_incomplete(CX.types,"__trv_complex",0);
}
static int fsem_is_cx(Type *t);   /* 载体判定（定义在 fsem 区；同 be_cg_eval 口径） */
/* 载体登记：__trv_complex { double re @0; double im @9 }（size 18 / align 9）。
 * 手工 StructDef（哨兵不进标签表；type.c layout_struct 的自然布局与之一致：
 * 两成员各 9-槽、聚合 18）——成员访问 / 初始化 / 拷贝走普通聚合体机器。 */
static void complex_struct_init(void){
    { int ci; for(ci=0;ci<SYM.NSTRUCT;ci++)
        if(!strcmp(SYM.STRUCTS[ci].name,"__trv_complex")) return; }
    StructDef sd={0};
    sd.name=strdup("__trv_complex");
    sd.ikey=struct_key(0,"__trv_complex");
    sd.m=calloc(2,sizeof(Member));   /* M6 第三刀：calloc——Member.anon（2026-12-05 新增字段）
                                      * 在 P5 时代不存在，malloc 残留垃圾会让 slot_off 野指针解引用 */
    sd.m[0].name=strdup("re"); sd.m[0].ty=strdup("double"); sd.m[0].off=0;
    sd.m[1].name=strdup("im"); sd.m[1].ty=strdup("double"); sd.m[1].off=8;
    sd.m[0].adt=type_basic(CX.types,TY_DOUBLE);
    sd.m[1].adt=type_basic(CX.types,TY_DOUBLE);
    sd.nm=2; sd.cap=2; sd.size=16; sd.aln=8;
    GROW(SYM.STRUCTS,SYM.CAPSTRUCT,SYM.NSTRUCT,StructDef);
    SYM.STRUCTS[SYM.NSTRUCT++]=sd;
    /* M6 第三刀：复数四则的静态草稿槽（P5 __compl 判例）——值上下文结果地址。
     * 局限（照抄 P5）：嵌套复数表达式共享槽（(a+b)*(c+d) 外层覆写内层）——
     * 赋值/初始化/返回位走 direct 钩子（complex_eval_into 入真实左值）不受影响。 */
    global_add("__cx_scratch","struct __trv_complex",16,NULL,sd.m[0].adt?struct_type_cb("struct __trv_complex"):NULL);   /* TF40：载体 16 tryte */
}
/* 说明符解析本体（M2-3b C1：按构造给类型）。padt 带出说明符的语义类型 S，pldt 带出布局类型 L，返回的类型串
 * 由 L 打印——说明符自己不再拼串。S 与 L 只在别名说明符上不同：别名登记时函数指针记 "int*"、函数类型别名记
 * 返回类型，别名说明符取登记的那份布局类型。只有名字的类型——关键字类型 va_list、C23 auto 的推断标记、被回落支
 * 接受的未知类型名——是不透明类型（type_opaque），名字就是类型串。
 * pbase 非空时（256 字节缓冲）带出吸收星号之前的说明符串——多声明符（int *a, b;）的后续声明符
 * 从它起步；别名自带的星号留在里面（typedef char *strp; strp a, b; 的 b 也是 strp）。
 * 按调用传参而不是记在全局：说明符里可以嵌着成员解析（struct X { T a; } x;），内层 parse_type
 * 会把全局量覆盖成成员的类型。 */
static char* parse_type_adt(Type **padt, Type **pldt, int *pnstars, char *pbase){
    Type *t=NULL, *lt=NULL;            /* 语义类型 / 布局类型 */
    int nst=0;                         /* 类型名之后吸收的星号个数 */
    skip_attr();
    if(padt) *padt=NULL;
    if(pldt) *pldt=NULL;
    if(pnstars) *pnstars=0;
    SYM.LAST_TYPE_STATIC=0;
    SYM.LAST_TYPE_VOLATILE=0;
    SYM.LAST_TYPE_ATOMIC=0;
    SYM.LAST_TYPE_ALIGN=0;
    SYM.LAST_TYPE_CONSTEXPR=0;
    SYM.LAST_TYPE_TAGGED=0;
    for(;;){
        if(accept("static")){ SYM.LAST_TYPE_STATIC=1; continue; }
        /* _Thread_local：VM 单线程，线程存储 == 静态存储（文件作用域=普通全局，块内=static） */
        if(accept("_Thread_local")){ SYM.LAST_TYPE_STATIC=1; continue; }
        if(accept("inline")||accept("register")) continue;
        if(accept("_Noreturn")||accept("__noreturn__")) continue;     /* C11：调用约定提示，不生成代码 */
        if(at("_Atomic")){
            /* C11 原子类型（M6 第一刀，2026-12-29）：此前整块拒收。两种说明符形态：
             *   _Atomic T    —— 记 LAST_TYPE_ATOMIC，由 spec_out 统一落 TQ_ATOMIC
             *   _Atomic(T)   —— 括号形态：T 必须是原子兼容类型，就地吸收为当前说明符类型
             * 类型名位置（cast/sizeof）与说明符位同走 parse_type_adt → 本支，一处实现两处覆盖。
             * 语义锚：单核 VM 上 seq_cst load/store = 强制访存的普通 LW/SW（禁优化合并）；
             * RMW/CAS 由 codegen 映射 ISA AMO/LR-SC（opcode 18）。consume→acquire 降级（照抄 GCC/LLVM）。
             * volatile 旗标别名置位：原子 ⊇ volatile 的强制访存/禁合并纪律，复用既有
             * TOP_VOLATILE/PARAM_VOL/volatile 禁优化面；TQ_ATOMIC 另记供 AMO codegen 判别。 */
            take();
            SYM.LAST_TYPE_ATOMIC=1;
            SYM.LAST_TYPE_VOLATILE=1;
            if(at("(")){                       /* _Atomic(T)：括号形态 */
                Type*sadt=NULL,*sltt=NULL;
                take();
                (void)parse_type_adt(&sadt,&sltt,NULL,NULL);
                if(!sadt||!strlen(sadt?ty_print(sadt):"")){
                    cx_errorf("L%d: error: '_Atomic' requires a type name\n",cur_line());
                } else {
                    expect(")");
                    t=sadt; lt=sltt;           /* 内层类型顶替说明符类型；原子性由 spec_out 统一落 */
                    /* 括号形态是**完整说明符**：此处必须直接收口返回——若 continue 回循环，
                     * 后随的声明符名（裸 TK_ID）会被循环后的「未知类型名回落支」吃成
                     * opaque 类型（_Atomic(int) y = 7 曾报 expect ';' got '7'，即此根因）。
                     * 收口序列照抄 typedef 别名路径（星/限定/对齐/抽象数组维）。 */
                    if(pbase) spec_pbase(lt,pbase);
                    while(at("*")){ take(); nst++; if(t) t=type_ptr(CX.types,t,0); if(lt) lt=type_ptr(CX.types,lt,0); }
                    while(accept_qual()){ }
                    alignas_trailing();
                    spec_abstract_arrays(&t,&lt);
                    skip_attr();
                    return spec_out(padt,pldt,t,lt,nst,pnstars);
                }
            }
            continue;
        }
        if(accept("constexpr")){ SYM.LAST_TYPE_CONSTEXPR=1; continue; }   /* C23 */
        if(accept("_Alignas")){ SYM.LAST_TYPE_ALIGN=alignas_arg(); continue; }   /* 说明符首位 */
        if(accept("auto")){
            /* C23 10.37.1：`auto` 是存储类说明符**也是**类型说明符。
             *   auto int x;   —— 旧存储类用法（后面还有类型说明符）：继续读类型。
             *   auto x = 1;   —— 类型推断：返回标记串 "auto"，由声明处用初始化式推导。 */
            if(!(atk(TK_KW)||(atk(TK_ID)&&typedef_find(cur()->s)))){
                t=lt=type_opaque(CX.types,"auto");
                return spec_out(padt,pldt,t,lt,0,pnstars);
            }
            continue;
        }
        break;
    }
    if(!(atk(TK_KW)||atk(TK_ID))){ cx_errorf("L%d: parse_type: bad token '%s'\n",cur_line(),cur()->s); return strdup(""); }
    while(accept_qual()){ }               /* 限定符：const 丢弃；volatile 记入 quals */
    while(accept("extern")){ }              /* 存储类说明符：纯引用语义（2026-11-22 A3）——
                                               不分配存储，绑定到定义单元的符号 */
    /* C11 typeof / C23 typeof_unqual（2026-12-05）：由已解析表达式的类型或类型名
     * 得到声明类型。类型形态直接取说明符的类型；表达式形态取 expr_type_adt。
     * typeof_unqual = 去顶层限定（本实现 const 丢弃、仅 volatile 记入 quals——去 volatile 即去限定）。
     * 两形态以"先试类型、失败回退表达式"区分。表达式的类型是函数指针时，类型串照旧是 "?*"——
     * type_to_string 对函数类型打 "?"，这串按一个指针字用，语义类型是带签名的那份。 */
    if(at("typeof")||at("typeof_unqual")||at("__typeof")||at("__typeof__")){
        int unqual=!strcmp(cur()->s,"typeof_unqual");
        int ln=cur_line();
        take();
        expect("(");
        TOK_SAVE();
        if(atk(TK_KW)||atk(TK_ID)){
            /* 类型形态：先吃 ")" 确认是类型，再回溯重新取 */
            int is_ty=1;
            TOK_SAVE();
            if(atk(TK_KW)||typedef_find(cur()->s)){ (void)parse_type(); if(!at(")")) is_ty=0; }
            else is_ty=0;
            TOK_RESTORE();
            if(is_ty){ char *ts=parse_type_adt(&t,&lt,NULL,NULL); free(ts); }   /* 说明符出错时 ts 是空串、类型为空 */
        }
        if(!t&&!lt){
            TOK_RESTORE();
            Node*e=parse_expr();
            /* _Alignas 的对齐不在本编译器的类型里：typeof(_Alignas 对象) 若静默取
               基础类型，_Alignof(typeof(x)) / 按它声明的对象都会丢对齐——诚实拒绝。 */
            if(e && e->k==N_VAR && !typeof_align_ok(e->s)){
                cx_errorf("L%d: error: typeof applied to an object declared _Alignas"
                        " ('%s') is not yet supported (alignment is not carried in the type)\n",
                        ln,e->s?e->s:"?");
            }
            t=expr_type_adt(e);
            if(!t){ cx_errorf("L%d: typeof: cannot determine expression type\n",ln); t=type_basic(CX.types,TY_INT); }
            if(unqual) t=type_basic(CX.types,type_kind(t));   /* 去限定：回到基本形态（保留 kind）*/
            if(!t){ cx_errorf("L%d: typeof: unsupported expression type\n",ln); t=type_basic(CX.types,TY_INT); }
            lt=t;
        }
        else TOK_DROP();               /* 类型形态成功：保存点作废（不回溯） */
        expect(")");
        SYM.LAST_TYPE_VOLATILE=0; SYM.LAST_TYPE_ATOMIC=0;  /* typeof 取源类型的限定；本实现不追踪 const */
        if(pbase) spec_pbase(lt,pbase);
        while(at("*")){ take(); nst++; if(t) t=type_ptr(CX.types,t,0); if(lt) lt=type_ptr(CX.types,lt,0); }
        while(accept_qual()){ }           /* 指针说明符后的限定符 */
        alignas_trailing();
        spec_abstract_arrays(&t,&lt);
        skip_attr();
        return spec_out(padt,pldt,t,lt,nst,pnstars);
    }
    /* typedef 别名（0.1.16 勘误：必须放在 const/extern 之后——
     * `extern PTok *P_toks;` 曾因 extern 先行而退化成裸 "PTok*"，
     * 结构体数组下标按 8 缩放 → 词法器 token 表全错）。类型串从别名登记的布局类型打印。 */
    if(atk(TK_ID)&&typedef_find(cur()->s)){
        t=typedef_find_adt(cur()->s); lt=typedef_find_ladt(cur()->s);
        take();
        if(!lt) lt=t;
        if(pbase) spec_pbase(lt,pbase);
        while(at("*")){ take(); nst++; if(t) t=type_ptr(CX.types,t,0); if(lt) lt=type_ptr(CX.types,lt,0); }
        while(accept_qual()){ }       /* 指针说明符后的限定词 */
        alignas_trailing();
        spec_abstract_arrays(&t,&lt);  /* 数组别名再套维度：sizeof(A[3])、int f(A[3]) */
        return spec_out(padt,pldt,t,lt,nst,pnstars);
    }
    /* char 的符号性：RISC-V psABI 规定 char 默认无符号（GCC DEFAULT_SIGNED_CHAR=0），
     * 与 TriRV 的 tryte 值域 0..242 天然吻合。故 char/unsigned char 走 LBU 零扩展，
     * 只有显式 signed char 走 LB 符号扩展取 -121..121。 */
    /* 整型变体是**不同的类型**（2026-12-05，C11 _Generic / C23 typeof 的正确性前提）：
     * 此前 long/short 一律归一成 "int"、unsigned long 归一成 "unsigned"，
     * `_Generic(1L, int: 1)` 会静默命中 int 支。本 ABI 各整型同宽（8 tryte）——
     * 区别只在类型标识（与 ILP32 下 int≡long 同宽同理）。类型串就是 Type ADT 的
     * basic_name（short / unsigned short / long / unsigned long / long long / unsigned long long）。
     * 无符号性判定见 type_is_uint_t()——按种类判，勿按 "unsigned" 全等判。 */
    if(accept("unsigned")){
        while(accept_qual()){ }              /* unsigned const char 顺序 */
        if(accept("char")) t=type_basic(CX.types,TY_UCHAR);
        else if(accept("_BitInt")) t=type_bitint(CX.types,bitint_spec(1),0);
        else if(accept("short")){ accept("int"); t=type_basic(CX.types,TY_USHORT); }
        else { int nl=0; while(accept("long")) nl++; accept("int");
               t=type_basic(CX.types,nl==0?TY_UINT:nl==1?TY_ULONG:TY_ULLONG); }
    } else if(accept("signed")){
        while(accept_qual()){ }
        if(accept("char")) t=type_basic(CX.types,TY_SCHAR);
        else if(accept("_BitInt")) t=type_bitint(CX.types,bitint_spec(0),1);
        else if(accept("short")){ accept("int"); t=type_basic(CX.types,TY_SHORT); }
        else { int nl=0; while(accept("long")) nl++; accept("int");
               t=type_basic(CX.types,nl==0?TY_INT:nl==1?TY_LONG:TY_LLONG); }
    } else if(accept("short")){
        accept("int");
        t=type_basic(CX.types,TY_SHORT);
    } else if(accept("long")){
        if(at("double")){
            take();
            /* P5 豁免：long double _Complex 与 _Complex long double 是同一类型（本目标浮点同宽）。
             * 此前这个拼写落到下面的 else、把 `_Complex` 留在原地，报的是 expect ';' got …。 */
            if(accept("_Complex")) t=complex_type();   /* M6 第三刀：long double _Complex 同载体（浮点同宽） */
            else t=type_basic(CX.types,TY_LDOUBLE);   /* 否则（无 _Complex 后缀）才是 long double 本身 */
            /* TRV-TEMP-FLOAT-GUARD: 放行——long double 是与 double 同宽的载体类型（声明、原型、
             * 指针、同类型搬运）；算术、比较、整浮转换在语义层拦（fsem）。此前这一支是解析期硬拒。 */
            LEX.FLOAT_SEEN=1;
        }
        else { int nl=0; while(accept("long")) nl++; accept("int");
               t=type_basic(CX.types,nl==0?TY_LONG:TY_LLONG); }
    } else if(accept("_BitInt")){
        /* C23 _BitInt(N)：位精度整数（2026-12-05）。对象里存 n 位二补码原始位型，
           读写经 load_mem/store_mem 做回绕/符号还原（见 bitint_of）。 */
        t=type_bitint(CX.types,bitint_spec(0),1);
    } else if(accept("__tint2")){
        /* __tint2（2026-11-23 C2 方案 A）：4-tryte/20-trit 档——存取即窄化
           （SW4 mod 3^20 截断 / LW4 sx20 符号扩展），寄存器内 int 语义 */
        t=type_basic(CX.types,TY_TINT2);
    } else if(accept("__tint")){
        /* __tint（批B）：Kleene 逻辑词（8 tryte，与 int 同宽）——& | ~ ==
           != 真值判断直发，^/序比较/算术/混 int 门控拒绝 */
        t=type_basic(CX.types,TY_TINT);
    } else if(accept("__tbool")){
        /* __tbool（批B）：1-tryte Kleene 布尔（值域 0/1/2，与 __tint 同编码）——
           有符号 LB 容器（与 tri-tcc VT_DEFSIGN 口径一致，精确往返） */
        t=type_basic(CX.types,TY_TBOOL);
    } else if(accept("_Complex")){
        if(getenv("TRV_MEMB")) fprintf(stderr,"[cx] accept long=%d double=%d float=%d cur=%s\n",
                accept("long"),accept("double"),accept("float"),cur()->s?cur()->s:"?");
        /* M6 第三刀（P5 原样）：_Complex [long|double|float] → 两 TF40 字载体 ABI
         * （re/im 各 8 tryte，总 16）。float/double 在本目标同宽。 */
        accept("long"); accept("double"); accept("float");
        /* C11 6.7.2.4p3：complex of complex 无效——显式拒绝（不静默当结构体） */
        if(at("_Complex")){
            cx_errorf("L%d: fatal error: complex of complex (nested _Complex) is not valid C\n",
                    cur_line());
        }
        t=complex_type();
        LEX.FLOAT_SEEN=1;                 /* 分量豁免（is_cx_part）依赖此旗标 */
        while(accept_qual()){ }
    } else if(at("double")||at("float")){
        /* 放行——独立的 double / float 是 8-tryte 载体类型（变量、形参、返回类型、指针、强转、成员、
         * typedef、sizeof(类型)…都经这里）；同类型搬运是原样拷贝，算术、比较、真值与整浮转换在语义层
         * 拦（fsem）。此前这一支是解析期硬拒（同日步骤 3 初版）。 */
        /* TRV-TEMP-FLOAT-GUARD: lift when TF40 lands post-M3 */
        const char*kw=cur()->s; take();
        if(accept("_Complex")) t=complex_type();   /* M6 第三刀：double _Complex / float _Complex 同载体 */
        else t=type_basic(CX.types,!strcmp(kw,"double")?TY_DOUBLE:TY_FLOAT);
        LEX.FLOAT_SEEN=1;
    } else if(accept("bool")||accept("_Bool")){
        /* _Bool / bool（C99/C23）：1-tryte 对象（与 tri-tcc 同 ABI：sizeof 1、数组步长 1），
           存取即归一——赋值/初始化/传参/返回/转换一律落 0/1（见 store_mem 的 _Bool 分支、
           N_RETURN、N_CAST）。类型串与 Type ADT 的 basic_name 一致。 */
        while(accept_qual()){ }
        t=type_basic(CX.types,TY_BOOL);
    } else if(accept("int")){
        while(accept_qual()){ }
        t=type_basic(CX.types,TY_INT);
    }
    else if(accept("char")) t=type_basic(CX.types,TY_CHAR);
    else if(accept("void")) t=type_basic(CX.types,TY_VOID);
    else if(accept("enum")){
        /* enum 解析：可选名 + { 成员 }；类型=int。成员注册到 ENUMC 表，后续表达式查找
         * 为编译期常量。标签进标签命名空间（与 struct/union 同名即冲突）。 */
        SYM.LAST_TYPE_TAGGED=1;
        if(atk(TK_ID)){
            int eln=cur_line(); const char*en=cur()->s; take();
            tag_declare(en,2,eln,at("{")?1:0);
        }
        if(at("{")) enum_body();
        t=type_basic(CX.types,TY_INT);      /* enum 类型 = int */
        SYM.LAST_TYPE_TAGGED=1;
    }
    else if(at("struct")||at("union")){
        /* union（2026-12-05）：此前全文无 union——连关键字都不是。类型串 "union X"，
         * 与 "struct X" 按双键（标签, 种类）区分；布局见 struct_def_semi。 */
        int isu=!strcmp(cur()->s,"union");
        int sln=cur_line();
        SYM.LAST_TYPE_TAGGED=1;
        take();
        skip_attr();                     /* struct __attribute__((…)) T：合法位置 */
        char aname[128];
        if(at("{")){
            /* 匿名 struct 定义（typedef struct {...} NAME; 用）：
            生成内部名并解析成员体 */
            char anm[32]; snprintf(anm,sizeof(anm),"__anon%d",LEX.ANON_SEQ++);
            { int sv=SYM.LAST_TYPE_VOLATILE;
            SYM.DEF_IS_UNION=isu; SYM.DEF_PACKED=SYM.ATTR_PACKED; SYM.DEF_ALIGN=SYM.ATTR_ALIGN;
            SYM.ATTR_PACKED=0; SYM.ATTR_ALIGN=0;            /* 定义位消费（M6 第二刀） */
            struct_def_semi(anm); SYM.DEF_IS_UNION=0; SYM.LAST_TYPE_VOLATILE=sv; }
            snprintf(aname,sizeof(aname),"%s %s",isu?"union":"struct",anm);
            SYM.LAST_TYPE_TAGGED=1;           /* 成员解析会复位标志：定义体之后再置位 */
        } else {
            /* 带标签的 struct T / union T。独立的 `struct T;` 是声明（当前作用域没有则新建）；
             * 其余是类型引用（绑定可见的同名标签，不新建）。类型名用 uname（块作用域唯一）。
             * 定义体由 struct_def_semi 登记（它自己再调 tag_declare(defining=1)）。 */
            char*nm=take_name(cur_line());
            int ti=-1;
            skip_attr();                 /* struct T __attribute__((…)) {…} */
            if(nm&&*nm&&!at("{")) ti=at(";")?tag_declare(nm,isu?1:0,sln,0):tag_ref(nm,isu?1:0,sln);
            if(at("{")){ int sv=SYM.LAST_TYPE_VOLATILE;
            SYM.DEF_IS_UNION=isu; SYM.DEF_PACKED=SYM.ATTR_PACKED; SYM.DEF_ALIGN=SYM.ATTR_ALIGN;
            SYM.ATTR_PACKED=0; SYM.ATTR_ALIGN=0;
            struct_def_semi(nm); SYM.DEF_IS_UNION=0; SYM.LAST_TYPE_VOLATILE=sv; }   /* typedef struct T {…} T; */   /* typedef struct T {…} T; */
            if(ti<0&&nm&&*nm) ti=tag_same_scope(nm);      /* 刚定义的标签：类型名用它在当前作用域的 uname */
            if(ti>=0) snprintf(aname,sizeof(aname),"%s %s",isu?"union":"struct",tag_uname(ti));
            else snprintf(aname,sizeof(aname),"%s %s",isu?"union":"struct",nm?nm:"?");
            SYM.LAST_TYPE_TAGGED=1;           /* 成员解析会复位标志：定义体之后再置位 */
        }
        agg_spec_type(aname,isu,&t,&lt);
    }
    else if(accept("va_list")) t=lt=type_opaque(CX.types,"va_list");
    else { t=lt=type_opaque(CX.types,take()->s); }     /* 只认得名字：不透明类型，名字就是类型串 */
    if(!lt) lt=t;
    if(pbase) spec_pbase(lt,pbase);
    while(at("*")){ take(); nst++; if(t) t=type_ptr(CX.types,t,0); if(lt) lt=type_ptr(CX.types,lt,0); }
    while(accept_qual()){ }              /* int * restrict p：指针说明符后的限定符 */
    alignas_trailing();                  /* int _Alignas(16) x; 类型之后的说明符 */
    /* 抽象数组类型 T[N]（2026-12-05）：紧跟类型的 "[" 只可能是类型名的一部分
       （声明 `int a[4]` 的 "[" 在名字之后，到不了这里）——sizeof(int[4])、
       _Alignof(int[4])、_Generic 关联类型、typedef int Row[4]; 都需要它。 */
    spec_abstract_arrays(&t,&lt);
    skip_attr();
    {   char *s=spec_out(padt,pldt,t,lt,nst,pnstars);
        if(s&&(int)strlen(s)>=252){ fprintf(stderr,"L%d: type name too long\n",cur_line()); exit(1); }
        return s; }
}
static char* parse_type(void){ return parse_type_adt(NULL,NULL,NULL,NULL); }

static Node* parse_unary(void);   /* forward：cast 在 parse_primary 里递归用 */
static char *parse_type_name(Type **fnptr, Type **adtout);   /* 类型名 = 说明符 + 抽象声明符；fnptr 仅在「指向函数的指针」时带出签名类型，adtout 恒带语义类型 */

/* cast 消歧：当前在 "(" 之后。KW 类型 -> 一定 cast。
 * （变量名与 KW 不会有交集，无需二义分析） */
static int is_cast_ambiguous(void){
    (void)0;
    return 0;   /* KW 分支总走 cast；此钩子留作将来 (fn)(x) 二义扩展 */
}

static Node* parse_initval(void);       /* 复合字面量 (T){...} 引用 */
static void gen_init_at(Type*adt,int off,Node*init,int*slot);
             /* 当前初始化列表的目标类型（指定初始化器脱糖用，定义见后） */
/* 「char 的数组」只按语义类型判：对象类型本身，或「说明符 + 吸收的星号数 + 维度数」（旧声明符循环还没有
 * 语义类型时用）。识别的是 char s[] = {"abc"} 这种花括号可省的写法（M2-3a B3）。 */
static int type_is_char_array(Type *obj){
    TypeKind k;
    if(!obj||type_kind(obj)!=TY_ARRAY) return 0;
    k=type_kind(type_base(obj));
    return k==TY_CHAR||k==TY_SCHAR||k==TY_UCHAR;
}
static int spec_is_char_array(Type *spec, int nstars, int ndim){
    Type *el; TypeKind k;
    if(!spec||nstars) return 0;
    if(type_kind(spec)==TY_ARRAY){ if(ndim) return 0; el=type_base(spec); }
    else { if(ndim!=1) return 0; el=spec; }
    k=type_kind(el);
    return k==TY_CHAR||k==TY_SCHAR||k==TY_UCHAR;
}
/* 初始化式是「花括号里单个字符串字面量」而目标类型是 char 的数组：C 里这对花括号可省，按省略后的形态交给
 * 下游（整个数组由串填充，与 char s[] = "abc" 同一条路）。此前这种写法被展开成「首元素 = 串地址」：
 * 局部静默错值、静态重定位越界。 */
static Node *unwrap_char_str(Node *init, int is_char_array){
    if(!is_char_array||!init||init->k!=N_INITLIST||init->lx->nitems!=1) return init;
    return init->lx->items[0]->k==N_STR?init->lx->items[0]:init;
}
/* 复合字面量的空第一维（M2-3a B3）：(int[]){5, 6, 7} 按初始化表回填，与声明 int a[] = {…} 同一规则。
 * 内维定长（一行 m 个标量）时：花括号子项与字符串各占一行，散项凑满一行算一行。不是这种形态的原样返回。 */
static char *compound_fill_dim(char *ty, Node *init){
    char *b=strchr(ty,'[');
    long m=1, rows=0, fill=0;
    if(!b||b[1]!=']') return ty;
    for(char *p=b+2;*p=='[';p=strchr(p,']')+1) m*=atoi(p+1);   /* atoi：自举链接单元有它（strtol 没有） */
    if(init&&init->k==N_STR) rows=init->slen;                       /* (char[]){"abc"}：slen 含结尾 NUL */
    else{
        if(!init||init->k!=N_INITLIST) return ty;
        for(int i=0;i<init->lx->nitems;i++){
            Node*it=init->lx->items[i];
            if(m>1&&(it->k==N_INITLIST||it->k==N_STR)){ rows+=(fill>0); fill=0; rows++; }
            else if(++fill>=m){ rows++; fill=0; }
        }
        rows+=(fill>0);
    }
    if(rows<1) return ty;
    char buf[256]; snprintf(buf,sizeof(buf),"%.*s[%ld]%s",(int)(b-ty),ty,rows,b+2);
    return strdup(buf);
}
static Node* parse_primary(void){
    if(atk(TK_ERR)){ take(); CX.diag.bad=1; return nnew(N_ERR); }   /* S4：词法层已报错的字面量——毒化并丢弃所在语句 */
    if(atk(TK_NUM)){ Token*tk=take(); Node*n=nnew(N_NUM); n->numw=tk->numw; n->s=tk->s; return n; }
    if(atk(TK_STR)){
        Token*t=take(); Node*n=nnew(N_STR); n->s=t->s; n->slen=t->slen;
        n->numw=tok_line(t);                        /* 借 numw 放源行（同赋值 / 调用）：落位期的诊断要指向这一行（DEF-DIAG-STRLEAF-01） */
        while(atk(TK_STR)){                        /* 相邻字符串字面量拼接 */
            Token*s2=take();
            int l1=n->slen>0?n->slen-1:0;          /* 前段去掉结尾 NUL */
            int total=l1+s2->slen;                 /* s2->slen 含 NUL */
            char*buf=malloc((size_t)total+1);
            memcpy(buf,n->s,(size_t)l1);
            memcpy(buf+l1,s2->s,(size_t)s2->slen);
            buf[total]=0; n->s=buf; n->slen=total;
        }
        return n;
    }
    /* C11 _Generic(ctrl, T1: e1, T2: e2, …, default: ed)（2026-12-05）：
     * 控制表达式**不求值**（仅取类型）；按其类型在关联列表里选一支，结果即该支
     * 表达式；未匹配且无 default = 编译错误。类型比较用规范类型串（与 typeof 同源）。
     * 本目标类型模型下各整型同宽（8 tryte）但**类型身份不同**（parse_type 自
     * 2026-12-05 起保留 short/long/long long 及无符号变体的独立类型串），
     * 故 `_Generic(1L, long: 2)` 命中 long 支、`_Generic(1, long: 2)` 不命中。 */
    if(at("_Generic")){
        int ln=cur_line();
        take(); expect("(");
        Node*ctrl=parse_expr();
        Type*ct=expr_type_adt(ctrl);
        /* C11 6.5.1.1p3：控制表达式的类型 = 经左值转换、数组→指针、函数→指针后的类型。
         * （2026-12-05 补：此前数组实参按 "int[2]" 比对，对 int* 支落空。） */
        if(ct){
            TypeKind ck=type_kind(ct);
            if(ck==TY_ARRAY) ct=type_ptr(CX.types,type_base(ct),0);
            else if(ck==TY_FUNC) ct=type_ptr(CX.types,ct,0);
            else if(ck<TY_PTR) ct=type_basic(CX.types,ck);      /* 去顶层限定 */
        }
        char*cts=ct?type_to_string(ct):NULL; /* TRV-TY-EXEMPT: generic-dispatch _Generic 控制类型渲染（分派已 type_same 语义化，此渲染仅 no-match 诊断） C4 */
        expect(",");
        Node*chosen=NULL; Node*dflt=NULL; int ndflt=0;
        for(;;){
            int is_dflt=accept("default");
            Type*aty_adt=NULL;
            if(!is_dflt){
                /* 关联类型名带限定符（const/volatile/restrict）：trirv_cc 不追踪限定符（const 在
                   parse_type 里丢弃），带限定符的一支会与无限定的一支被当成同一类型、静默选错
                   （`_Generic(p, const char *: 2, char *: 1)` 对 char *p 选了 2）。诚实拒绝。 */
                int q=LEX.IPOS, dep=0, qhit=0;
                for(;tok_at(q)->kind!=TK_EOF;q++){
                    const char*qt=tok_at(q)->s;
                    if(!qt) continue;
                    if(!strcmp(qt,"(")||!strcmp(qt,"[")) dep++;
                    else if(!strcmp(qt,")")||!strcmp(qt,"]")) dep--;
                    else if(!strcmp(qt,":")&&dep<=0) break;
                    else if(!strcmp(qt,"const")||!strcmp(qt,"volatile")||!strcmp(qt,"restrict")
                            ||!strcmp(qt,"__restrict")||!strcmp(qt,"__restrict__")) qhit=1;
                }
                if(qhit){
                    fprintf(stderr,"L%d: UNSUPPORTED: _Generic 关联类型带限定符——trirv_cc 不追踪 const/volatile"
                                    "（请改用无限定的关联类型）\n",ln); exit(2);
                }
                parse_type_name(NULL,&aty_adt);   /* B8-d：关联类型名走语义出参（与 cast/复合字面量同一条路） */
            }
            expect(":");
            /* 延迟解析：只有匹配支才解析（非匹配支仍需 token 配平跳过） */
            int start=LEX.IPOS, depth=0;
            for(;;){
                if(atk(TK_EOF)){ fprintf(stderr,"L%d: _Generic: unterminated association list\n",ln); exit(1); }
                if(at("(")||at("[")) depth++;
                else if(at(")")||at("]")){ if(depth==0) break; depth--; }
                else if(at(",")&&depth==0) break;
                take();
            }
            int match = is_dflt ? 0 : (ct&&aty_adt&&type_same(ct,aty_adt));   /* B8-d：分派语义化；cts 只剩 no-match 诊断 */
            if(is_dflt){
                ndflt++;
                if(ndflt>1){ cx_errorf("L%d: _Generic: multiple default associations\n",ln); }
                TOK_SAVE();             /* 压入关联体末尾 sv */
                TOK_SAVE_AT(start);     /* 压入关联体起点锚点 */
                TOK_RESTORE();          /* IPOS = start */
                dflt=parse_expr();
                TOK_RESTORE();          /* IPOS = sv */
            }
            else if(match&&!chosen){
                TOK_SAVE();
                TOK_SAVE_AT(start);
                TOK_RESTORE();
                chosen=parse_expr();
                TOK_RESTORE();
            }
            if(at(",")){ take(); continue; }
            break;
        }
        expect(")");
        if(!chosen){
            if(!dflt){ cx_errorf("L%d: _Generic: no matching association for type '%s'\n",ln,cts?cts:"?"); chosen=nnew(N_ERR); }
            chosen=dflt;
        }
        return chosen;
    }
    if(accept("(")){
        /* cast 探测： "(" 后是类型关键字/typedef别名 则按 cast 解析。
         * TriRV 所有标量等宽（40-trit 字），指针 cast 是类型标注；
         * (char)/(unsigned char) 整数 cast 有 mod 243 截断语义。 */
        /* 以"能开头表达式的关键字"起始的括号不是 cast：sizeof / _Alignof / _Generic
           （它们不可能是类型名）。此前 `(sizeof(x) == 9)` 被当 cast 解析——
           `(int)(sizeof …)` 一类写法因此编不过（2026-12-05）。 */
        if((atk(TK_KW) && !at("(")
            && !at("sizeof") && !at("_Alignof") && !at("_Generic")
            && !at("__real__") && !at("__imag__")   /* M6 第三刀：分量关键字起头的是表达式（P5 判例 3361 同源） */
            && !is_cast_ambiguous()) ||
           (atk(TK_ID) && typedef_find(cur()->s))){
            /* 统一回溯探测：parse_type 后若紧跟 '{' → 复合字面量
             * (TYPE){init}；否则回溯按 cast 解析（(char)x 等）。
             * 注意 C99 语法 (type){init} 的 ')' 在 type 之后、'{' 之前，
             * 所以 parse_type 返回时 cur==")" 需先回溯再看 "{"。 */
            TOK_SAVE();
            Type *ctgt=NULL;   /* 目标语义类型：复合字面量与强转共用出参（桥接清零批） */
            char*sv = parse_type_name(NULL,&ctgt);
            /* (type){init}：type 之后是 ')' 再 '{'——先吃 ')' 再探测 */
            expect(")");
            if(at("{")){
                TOK_DROP();   /* 复合字面量：不回退，保存槽作废 */
                Type*svadt=SYM.INIT_TY_ADT; SYM.INIT_TY_ADT=ctgt;   /* 复合字面量：列表按目标语义类型脱糖
                                                                       （DEF-CL-CTX-01：此前语义上下文是外层遗留值） */
                Node*init=parse_initval();
                SYM.INIT_TY_ADT=svadt;
                Node*n=nnew(N_COMPOUND); n->s=sv;
                if(ctgt){ n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->fty=ctgt; n->cx->sret_off=-1; }   /* 借调用负载的 fty 槽存目标语义类型 */
                n->e=unwrap_char_str(init,type_is_char_array(expr_type_adt(n)));   /* (char[]){"abc"} */
                { char *pre=sv;
                sv=compound_fill_dim(sv,n->e);
                n->s=sv;
                if(ctgt&&type_kind(ctgt)==TY_ARRAY&&sv!=pre&&sv&&strchr(sv,'[')){
                    /* 空首维被回填：ADT 最外层维度同步成列表行数（sizeof 走语义类型） */
                    Type *base=type_base(ctgt);
                    char *b=strchr(sv,'['); long rows=0;
                    if(b&&b[1]!=']') rows=atol(b+1);
                    if(rows>0) ctgt=type_array(CX.types,base,(int)rows,0);
                    n->cx->fty=ctgt;
                }
                }
                return n;
            }
            TOK_RESTORE();   /* 非 {：回溯重走 cast 路径（会再次吃 ')'） */
            { Type *cadt=NULL;
              sv = parse_type_name(&cadt,&ctgt);   /* ctgt 复用外层出参 */
              expect(")");
              Node*n=nnew(N_CAST); n->s=sv;
              if(ctgt){ n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->fty=ctgt; n->cx->sret_off=-1; }   /* 借调用负载的 fty 槽（M2-3a B2 起只存函数指针，本批起恒存） */
              n->e=parse_unary();
              return n; }
        }
        Node*n=parse_comma_expr(); expect(")"); return n;   /* 括号里是完整 expression：可带逗号 */
    }
    if(atk(TK_ID)){
        char*name=take()->s;
        if(!strcmp(name,"__func__")&&SYM.CUR_FN_NAME){
            /* C11 6.4.2.2：函数体开头隐含 static const char __func__[] = "函数名";
               按字符串字面量节点交给下游（slen 含结尾 NUL；sizeof 走 N_SIZEOF 的串分支） */
            Node*n=nnew(N_STR); n->s=strdup(SYM.CUR_FN_NAME); n->slen=(int)strlen(SYM.CUR_FN_NAME)+1;
            return n;
        }
        /* 枚举常量查找：TK_ID → N_NUM（编译期值替换；B7-e 起块作用域，内层遮蔽外层） */
        { SymEnt*ee = is_enum_const_visible(name)?sym_find_top(name,SK_ENUMC):NULL;   /* DEF-ENUM-SHADOW-01：被内层同名变量遮蔽时不可见 */
          if (ee) {
              Node*n = nnew(N_NUM);
              n->numw = ee->val;
              return n;
          } }
        /* 变参内建：va_arg 第二个实参是类型，不能按表达式解析 */
        if(!strcmp(name,"va_start")||!strcmp(name,"va_arg")||!strcmp(name,"va_end")){
            if(accept("(")){
                Node*n=nnew(!strcmp(name,"va_start")?N_VASTART:(!strcmp(name,"va_arg")?N_VAARG:N_VAEND));
                n->e=parse_expr();
                if(n->k==N_VAARG){ Type *vadt=NULL; expect(","); n->s=parse_type_adt(&vadt,NULL,NULL,NULL);
                    if(vadt){ n->cx=ext_alloc(sizeof(NodeCallExt)); n->cx->fty=vadt; n->cx->sret_off=-1; } }
                else if(n->k==N_VASTART && at(",")){ take(); parse_expr(); } /* va_start(ap,last) */
                expect(")");
                return n;
            }
        }
        if(accept("(")){
            /* 被调名所在源行借用 num（N_CALL 不用它；Node 每多一个字段，
               自编译多耗 ~1.4MB 堆——已贴着 guest 内存上限，见 ast_release） */
            Node*n=nnew(N_CALL); n->s=name; n->numw=tok_line(tok_at(LEX.IPOS-1));
            int cap=0;
            if(!at(")")){
                do { n->cx->args=grow(n->cx->args,&cap,n->cx->nargs,sizeof(Node*));
                     n->cx->args[n->cx->nargs++]=parse_expr(); } while(accept(","));
            }
            expect(")");
            return n;
        }
        /* 函数指针调用：(*fp)(...) 形态（当前 token 是 "*"）。
         * 名字已消费（TK_ID 后紧跟 "(" 时早退；这里 name 后是 "(" 且再后 "*"）。
         * 实际上进入本分支时 cur=="("：name 已 take，accept 那次 "(" 没发生。 */
        if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")){
            take();                               /* ( */
            take();                               /* * */
            Node*target=parse_expr();             /* fp 表达式 */
            expect(")");
            if(accept("(")){
                Node*n=nnew(N_CALL);
                n->s=strdup("(*target)");         /* 间接调用标记 */
                n->e=target;                      /* 目标表达式挂在 e 上 */
                int cap=0;
                if(!at(")")){
                    do { n->cx->args=grow(n->cx->args,&cap,n->cx->nargs,sizeof(Node*));
                         n->cx->args[n->cx->nargs++]=parse_expr(); } while(accept(","));
                }
                expect(")");
                return n;
            }
            /* (*fp) 不跟调用：退化为普通解引用 */
            Node*d=nnew(N_DEREF); d->e=target; return d;
        }
        Node*n=nnew(N_VAR); n->s=name; return n;
    }
    int fresh=!CX.diag.bad;
    cx_errorf("L%d: parse_primary: bad '%s' (prev='%s')\n",cur_line(),cur()->s,
            LEX.IPOS>0&&tok_at(LEX.IPOS-1)->s?tok_at(LEX.IPOS-1)->s:"?");
    if(fresh){ int k; for(k=LEX.IPOS-3;k<LEX.IPOS+3;k++)
        if(k>=0&&k<LEX.NTOK&&tok_at(k)->s) fprintf(stderr,"   tok[%d]='%s'\n",k,tok_at(k)->s); }
    return nnew(N_ERR);
}
static int ty_has_ptr(Type *t);   /* 前置：类型图里任一层是指针（定义在指针初始化检查之前） */
static int type_is_float_t(Type *t);     /* 前置：常量窄化的源浮点判定（conv_narrow_const） */
static Node* parse_postfix(void){
    Node*n=parse_primary();
    for(;;){
        if(accept("[")){ Node*i=parse_comma_expr(); expect("]"); Node*x=nnew(N_INDEX); x->l=n; x->r=i; n=x; }
        else if(at("(")&&(n->k==N_DEREF||n->k==N_VAR||n->k==N_MEMBER||n->k==N_INDEX||n->k==N_CALL
                          ||(n->k==N_CAST&&ty_has_ptr(n->cx?n->cx->fty:NULL)))){   /* M3-3b B4-a：语义判定 */
            /* 间接调用（批次 2.6 加裸变量形态；M2-3a B1 加下标与调用结果形态）：
             *   (*fp)(...)          —— 解引用调用
             *   (fp)(...)           —— 裸括号（括号表达式产出 N_VAR）
             *   ((cmpfun)cmp)(...)  —— 函数指针类型 cast 后调用（qsort_nr）
             *   tab[i](...) / o.tab[i](...) / get()(…)  —— 函数指针数组的元素、调用结果
             * 目标节点原样挂 n->e（含解引用那一层），s 标记 "(*target)"；被调地址怎么取见 call_target_reg。 */
            take();                               /* ( */
            Node*call=nnew(N_CALL);
            call->s=strdup("(*target)");
            call->numw=tok_line(tok_at(LEX.IPOS-1));   /* 调用所在行（诊断用；N_CALL 的数值槽不放数值，只放行号） */
            call->e=n;
            int cap=0;
            if(!at(")")){
                do { call->cx->args=grow(call->cx->args,&cap,call->cx->nargs,sizeof(Node*));
                     call->cx->args[call->cx->nargs++]=parse_expr(); } while(accept(","));
            }
            expect(")");
            n=call;
        }
        else if(at(".")||at("->")){
            int arrow = at("->"); take();
            char*mt=take_name(cur_line());
            Node*x=nnew(N_MEMBER); x->l=n; x->s=mt; x->arrow=arrow; n=x;
        }
        else if(accept("++")){ Node*x=nnew(N_POSTINC); x->e=n; x->numw=1; x->slen=cur_line(); n=x; }
        else if(accept("--")){ Node*x=nnew(N_POSTINC); x->e=n; x->numw=-1; x->slen=cur_line(); n=x; }
        else break;
    }
    return n;
}
static int ty_bytes(const char*ty);                  /* sizeof 用（定义在后段） */
static Type *expr_type_adt(Node*n);                  /* P1.5：唯一的表达式类型视图 */

/* ===================== 编译期常量表达式求值（2026-12-05，C11/C23）=====================
 * 服务于 _Static_assert / constexpr / _Alignas / 枚举 / _Generic 的整型常量表达式。
 * 口径：与运行期**逐条对齐**——算术按 40-trit 有符号字回绕；位运算按**三值本征**
 * （AND=min、OR=max、XOR=(a+b) mod 3，逐 trit；移位=乘/除 3 的幂；~ = -x-1）。
 * 黄金例见 docs/ARCH-ROUTE-B-BLUEPRINT.md STD-TRV-ABI-01（1<<1=3、6^3=0、13&7=4 …）。
 * 每条规则都以 VM 运行期为准，门禁 tests/cc_const_eval.py 让宿主与 guest 两列的
 * 折叠结果都对齐运行期实测。
 * 返回 0 = 非常量（含变量/调用/浮点），调用方决定拒绝还是回退。 */
static int const_eval(Node*n, tri_wide*out);

/* 40-trit 字的模 3^40。宿主 tri_wide 是 __int128，装得下；guest 上 tri_wide 就是 40-trit 字，
 * 3^40 在字内回绕成 0——此后硬件乘加自己按 3^40 回绕，**不能再取模**（除零：自举编译器
 * 求值带 + - * 的 _Static_assert 即 exit 136，2026-12-05 L3 实证）。下面每个助手都先判 M 是否为 0：
 * 为 0 就让硬件回绕，不为 0 才在更宽的宿主整数上模拟同一种回绕。 */
static tri_wide tri_word_mod(void){
    static tri_wide m=0; static int inited=0;
    if(!inited){ inited=1; m=1; for(int i=0;i<40;i++) m*=3; }
    return m;
}
/* 折回 40-trit 有符号字：范围 ±(3^40-1)/2，越过就减/加 3^40（VM 实测：3^39+3^39 = -3^39、
   (3^40-1)/2+1 = -(3^40-1)/2、-(3^40-1)/2-1 = +(3^40-1)/2）。 */
static tri_wide tri_wrap(tri_wide v){
    tri_wide M=tri_word_mod();
    if(!M) return v;
    v%=M;
    { tri_wide half=M/2; if(v>half) v-=M; else if(v<-half) v+=M; }
    return v;
}
/* 有符号字 → 无符号规范形 0..3^40-1（VM 实测：(unsigned)(-1) = 3^40-1） */
static tri_uw tri_to_uword(tri_wide a){
    tri_wide M=tri_word_mod();
    if(!M) return (tri_uw)a;
    { tri_uw ua=(tri_uw)(a%M); if(a<0) ua=(tri_uw)(ua+(tri_uw)M); return ua; }
}
/* 无符号规范形 → 有符号字：位运算得到的字超过 (3^40-1)/2 时按有符号读为负数
   （VM 实测：2<<44 = -3^39、5*3^39 = -3^39） */
static tri_wide tri_from_uword(tri_uw q){
    tri_wide M=tri_word_mod();
    if(!M) return (tri_wide)q;
    return tri_wrap((tri_wide)q);
}
/* 40-trit 字相乘：guest 硬件回绕；宿主 |a|,|b| ≤ 3^40，乘积到 3^90 超 __int128——
   对无符号规范形做「倍加」取模（每步中间量 < 2·3^40），不用位运算 */
static tri_wide tri_mul_wrap(tri_wide a, tri_wide b){
    tri_wide M=tri_word_mod();
    if(!M) return a*b;
    { tri_uw m=(tri_uw)M, x=tri_to_uword(a), y=tri_to_uword(b), r=0;
      while(y){
          if(y%2) r=(tri_uw)((r+x)%m);
          x=(tri_uw)((x*2)%m); y/=2;
      }
      return tri_from_uword(r); }
}
/* 三值位运算：值先规范化到无符号规范形，逐 trit 运算后转回有符号字。 */
static tri_wide tri_bitop(const char*op, tri_wide a, tri_wide b){
    tri_wide M=tri_word_mod();
    tri_uw ua=tri_to_uword(a), ub=tri_to_uword(b);
    tri_uw r=0, p=1;
    if(!strcmp(op,"<<")||!strcmp(op,">>")){
        tri_wide k=(tri_wide)ub;
        if(k<0||k>=40){ return 0; }   /* TF40：3^40 档，≥40 恒 0 */
        tri_uw q=ua;
        if(op[0]=='<'){
            /* 每步取模：宿主上不取模会累计到 3^90 溢出；guest 上 M 为 0，硬件自己回绕 */
            for(tri_wide i=0;i<k;i++){ q=(tri_uw)(q*3); if(M) q=(tri_uw)(q%(tri_uw)M); }
            return tri_from_uword(q);
        }
        for(tri_wide i=0;i<k;i++) q=(tri_uw)(q/3);
        return tri_from_uword(q);
    }
    for(int i=0;i<40;i++){                     /* TF40 */
        int x=(int)(ua%3), y=(int)(ub%3), z;
        ua/=3; ub/=3;
        if(op[0]=='&') z = x<y?x:y;
        else if(op[0]=='|') z = x>y?x:y;
        else z = (x+y)%3;                      /* ^ */
        r=(tri_uw)(r+(tri_uw)z*p); p=(tri_uw)(p*3);
    }
    return tri_from_uword(r);
}
/* ---- F1：窄化的唯一常量规则（const_eval / s_static / s_ival 三处只许调这里）----
 * 目标语义取自 STD-TRV-ABI-01 的 VM 实测：char / __tbool 是 1 tryte（5 trit），
 * 收窄 = floor mod 243（值域 0..242；`(char)300`→57、`(char)-130`→113）；
 * _Bool 取真值；__tint2 = mod 3^20 后折回有符号。
 * 浮点源不在这里处理：静态浮点初值有自己的编码路径（I-31），由 from_float 让路。 */
static tri_wide conv_narrow_const(Type *to,int from_float,tri_wide v){
    int k=to?type_kind(to):TY_ERROR;
    if(from_float) return v;
    if(k==TY_CHAR||k==TY_TBOOL){ tri_wide m=v%243; if(m<0) m+=243; return m; }
    if(k==TY_BOOL) return v!=0;
    if(k==TY_TINT2){
        tri_wide P=(tri_wide)3486784401LL; tri_wide m=v%P;
        if(m<0) m+=P;
        if(m>=(tri_wide)1743392201LL) m-=P;
        return m;
    }
    return v;
}
static int const_eval(Node*n, tri_wide*out){
    if(!n) return 0;
    switch(n->k){
    case N_NUM: *out=n->numw; return 1;
    case N_SIZEOF: {
        Type *sof=n->cx?n->cx->fty:NULL;   /* C2-c：类型形态的操作数语义类型（解析期随节点） */
        int sz = sof ? (int)type_size(sof)
             : (n->e&&n->e->k==N_STR) ? n->e->slen    /* sizeof("abc") / sizeof(__func__)：串的元素数 */
             : (n->e ? (int)type_size(expr_type_adt(n->e)) : 9);
        *out=sz; return 1;
    }
    case N_UN: {
        tri_wide v;
        if(!const_eval(n->e,&v)) return 0;
        if(!strcmp(n->s,"-")) *out=tri_wrap(-v);
        else if(!strcmp(n->s,"!")) *out=(v==0);
        else if(!strcmp(n->s,"~")) *out=tri_wrap(-v-1);   /* VM 实测：~x = -x-1（~0=-1、~2=-3），不是逐 trit +1 */
        else if(!strcmp(n->s,"+")) *out=v;
        else return 0;
        return 1;
    }
    case N_CAST: { int ok=const_eval(n->e,out);
                   if(ok){ Type*ct=expr_type_adt(n); Type*st=expr_type_adt(n->e);
                           *out=conv_narrow_const(ct, st&&type_is_float_t(st), *out); }
                   return ok; }
    case N_VAR: {
        /* 命名常量（2026-12-05）：C23 constexpr 对象、枚举常量。此前两者在
           _Static_assert / _Alignas / 数组维度等常量表达式里都"不是常量"。 */
        return named_const(n->s,out);
    }
    case N_IF: {                                          /* 三目（M2-3a B3）：值取选中的一臂，另一臂不求值（C23 6.6） */
        tri_wide c;
        if(!const_eval(n->cond,&c)) return 0;
        return const_eval(c?n->then:n->els,out);
    }
    case N_BIN: {
        tri_wide a,b;
        if(!const_eval(n->l,&a)||!const_eval(n->r,&b)) return 0;
        const char*op=n->s;
        if(!strcmp(op,",")){ *out=b; return 1; }          /* 逗号：值取右操作数（ISO C 的整数常量表达式不收逗号，这里按 GCC 折叠扩展收） */
        if(!strcmp(op,"+")) *out=tri_wrap(a+b);
        else if(!strcmp(op,"-")) *out=tri_wrap(a-b);
        else if(!strcmp(op,"*")) *out=tri_mul_wrap(a,b);
        else if(!strcmp(op,"/")){ if(!b) return 0; *out=tri_wrap(a/b); }
        else if(!strcmp(op,"%")){ if(!b) return 0; *out=a%b; }
        else if(!strcmp(op,"<<")||!strcmp(op,">>")||!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^"))
            *out=tri_bitop(op,a,b);
        else if(!strcmp(op,"<")) *out=a<b;
        else if(!strcmp(op,">")) *out=a>b;
        else if(!strcmp(op,"<=")) *out=a<=b;
        else if(!strcmp(op,">=")) *out=a>=b;
        else if(!strcmp(op,"==")) *out=a==b;
        else if(!strcmp(op,"!=")) *out=a!=b;
        else if(!strcmp(op,"&&")) *out=(a!=0)&&(b!=0);
        else if(!strcmp(op,"||")) *out=(a!=0)||(b!=0);
        else return 0;
        return 1;
    }
    default: return 0;
    }
}

/* C11 _Static_assert(expr, "msg") / C23 static_assert(expr)（2026-12-05）：整型常量
 * 表达式在解析期求值；为 0 即编译错误并输出位置。C23 允许省略消息字符串。
 * 表达式非常量 = 诚实拒绝（不得静默跳过断言）。 */
static void parse_static_assert(int ln){
    static Node *sa_sink;                 /* 丢弃的断言表达式挂这里：进程存活期可达，
                                             ASAN/LSan 不再记 unreachable 泄漏（TF40 轮回归实录） */
    tri_wide v=0;
    expect("(");
    Node*e=parse_expr();
    int ice=const_eval(e,&v);
    if(!ice){
        cx_errorf("L%d: _Static_assert: expression is not an integer constant expression\n",ln);
    }
    if(at(",")){
        take();
        if(atk(TK_STR)) take();
        else if(!at(")")){
            cx_errorf("L%d: _Static_assert: expected string literal message\n",cur_line());
        }
    }
    expect(")");
    expect(";");
    if(ice&&v==0){
        cx_errorf("L%d: error: static assertion failed\n",ln);
    }
    /* 保留链：被丢弃的断言表达式保持进程存活期可达（N_IF 的 cond/then 求值已结束，
     * 复用这两节做惰性单链），ASAN/LSan 不再记 unreachable 泄漏（TF40 轮回归实录）。 */
    e->cond=NULL; e->then=sa_sink; sa_sink=e;
}
static Type *struct_type_cb(const char *ty);
static Type *struct_type_of(StructDef *sd);
static int ty_align_of(Type *adt);   /* C11 _Alignof（adt = 语义类型；ty 仍用于 StructDef 的 _Alignas 覆盖）*/
static int parse_decl_simple_adt(Type *base, char **out_ty, char **out_name,
                                 int *out_empty, Type **out_adt);

/* 剥掉最外层 n 级指针（不够剥就有多少剥多少）。多声明符（int *a, b;）的后续声明符，语义类型 =
 * 说明符的语义类型剥掉类型名之后吸收的那几个星号——按个数剥，别名自带的星号（typedef int (*F)(int);
 * F a, b;）不会被误剥成函数类型。 */
static Type *type_peel_ptr(Type *t, int n){
    while(n>0&&t&&type_kind(t)==TY_PTR){ t=type_base(t); n--; }
    return t;
}

/* ===================== 递归下降声明符（M2-3a B1，ADR-48）=====================
 * 文法（C11 6.7.6）：
 *   声明符     := 指针_opt 直接声明符
 *   指针       := '*' 限定词*
 *   直接声明符 := 标识符 | '(' 声明符 ')' | 直接声明符 '[' 维度 ']' | 直接声明符 '(' 形参表 ')'
 * 只接手旧循环处理不了的形态：括号嵌套（函数指针 / 指向数组的指针）、函数后缀（函数类型 typedef）、
 * 说明符本身是函数类型（typedef int F(int); 之后的 F *p）。简单声明符仍走旧循环，产物逐字节不变。
 * 每个声明符给两份类型：布局类型串 lty——代码生成与 TRVO 照旧吃串，指向函数的指针打印成 "int*"
 * （与旧口径相同）；语义类型——CX.types 驻留的 Type*，经 type_ptr / type_array / type_func 构造，
 * 函数指针带完整签名。算子按出现顺序入表、从后往前折叠，与 cc/type.c 的 decl_parse 同一算法：
 *   int (*d)[2]        → [名字 d, 指针, 数组 2]  → int[2] → 指向它的指针
 *   int (*tab[2])(int) → [名字, 数组 2, 函数(int), 指针] → 函数 → 指针 → 数组
 * 旧路径在四处把函数指针抹成 "int*"、签名解析后丢弃——根因是声明符靠字面匹配 ( * 名 )。 */
/* ltype（M2-3b C1）：布局类型——lty 由它打印；type 是语义类型（函数指针带签名）。 */
typedef struct { char *lty; Type *type; Type *ltype; Type *fty; const char *name; int had_empty;
                 int fn_lp, fn_lp_end, end;    /* 声明的是函数时：它自己的形参表 ( … ) 与整个声明符在记号流里的位置 */
               } DclInfo;
enum { DOP_NAME, DOP_PTR, DOP_ARR, DOP_FUNC };
typedef struct { int kind; const char *name; char dim[32]; int len;
                 Type **params; int nparams; int variadic;
                 int lp, lp_end;                /* 函数后缀的 ( … ) 在记号流里的位置 */
               } DOp;
typedef struct { DOp *v; int n, cap; } DOpList;

static int decl_declarator(DOpList *L, int abstract);
static int decl_suffixes(DOpList *L);
static int decl_parse_dcl(Type *base, Type *base_ladt, int abstract, int ret_spelling, DclInfo *out);

static void dop_add(DOpList *L, DOp op){
    if(L->n>=L->cap){
        int nc=L->cap?L->cap*2:8;
        DOp *nv=realloc(L->v,(size_t)nc*sizeof(DOp));
        if(!nv){ fprintf(stderr,"trirv_cc: out of memory（声明符算子表）\n"); exit(125); }
        L->v=nv; L->cap=nc;
    }
    L->v[L->n++]=op;
}
static void dop_free(DOpList *L){
    for(int i=0;i<L->n;i++) if(L->v[i].params) free(L->v[i].params);
    free(L->v); L->v=NULL; L->n=0; L->cap=0;
}
/* 当前记号处是不是括号声明符的起点：'(' 后紧跟 '*' 或 '(' */
static int at_complex_declarator(void){
    const char *nx=tok_at(LEX.IPOS+1)->s;
    return at("(") && nx && (!strcmp(nx,"*")||!strcmp(nx,"("));
}
/* 说明符是函数类型别名、记号却是「名字 (」：那是原型 / 定义的本来的写法（F f(int);）——别名的布局串就是
 * 返回类型的串，交给旧路径按函数处理，不走文法。 */
static int fn_alias_direct(void){
    const char *nx=tok_at(LEX.IPOS+1)->s;
    return cur()->kind==TK_ID && nx && !strcmp(nx,"(");
}
/* '[' 之内的限定词与 static（C11 6.7.6.3：形参数组 [static 3] / [const 3]）：首维退化成指针之后
 * 对代码生成没有语义，语法上接受。 */
static void decl_array_quals(void){
    while(accept_qual()){ }
    accept("static");
    while(accept_qual()){ }
}
/* 数组维度：空 [] 记 len=-1（不完整数组类型，由初始化式回填）；其余走统一通道
 * （40-trit 字面量 / 常量表达式 + 上限校验，array_dim_text）。 */
static void decl_array_dim(DOp *op){
    memset(op,0,sizeof *op);
    op->kind=DOP_ARR; op->len=-1;
    if(at("]")) return;
    array_dim_text(op->dim,sizeof(op->dim));
    op->len=atoi(op->dim);
}

static int decl_param_list(DOp *f){
    /* 函数后缀的形参表（类型、数组退化、嵌套的函数指针 / 指向数组的指针形参、...）。只要语义类型。 */
    int cap=0;
    expect("(");
    if(accept(")")) return 1;                        /* ()：不带形参信息 */
    if(at("void")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,")")){ take(); take(); return 1; }
    for(;;){
        Type *padt=NULL, *pldt=NULL;
        char dims[8][32];
        int empty[8], ndim=0;
        if(accept("...")){ f->variadic=1; break; }
        SYM.PT_NO_ARRAY=1; { char *ps=parse_type_adt(&padt,&pldt,NULL,NULL); free(ps); } SYM.PT_NO_ARRAY=0;
        while(accept_qual()){ }
        if(at_complex_declarator()){
            DclInfo di;
            if(!decl_parse_dcl(padt,pldt,1,0,&di)) return 0;
            padt=di.type;
        } else if(atk(TK_ID)) take();                 /* 形参名 */
        while(at("[")){
            if(tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }
            take(); decl_array_quals();
            if(ndim>=8){ cx_errorf("L%d: error: too many array dimensions in a parameter\n",cur_line()); return 0; }
            empty[ndim]=at("]")?1:0;
            dims[ndim][0]=0;
            if(!empty[ndim]) array_dim_text(dims[ndim],sizeof(dims[ndim]));
            expect("]");
            ndim++;
        }
        /* 数组形参退化（C11 6.7.6.3p7）：首维成指针，内层维度保留——int m[][3] 是指向 int[3] 的指针 */
        {   int i;
            for(i=ndim-1;i>=1;i--) if(!empty[i]) padt=type_array(CX.types,padt,(long long)atoi(dims[i]),0);
            if(ndim>0) padt=type_ptr(CX.types,padt,0); }
        if(!padt) padt=type_basic(CX.types,TY_INT);
        if(f->nparams>=cap){
            int nc=cap?cap*2:8;
            Type **np=realloc(f->params,(size_t)nc*sizeof(Type*));
            if(!np){ fprintf(stderr,"trirv_cc: out of memory（形参类型表）\n"); exit(125); }
            f->params=np; cap=nc;
        }
        f->params[f->nparams++]=padt;
        if(!accept(",")) break;
    }
    if(!at(")")){ cx_errorf("L%d: error: expected ')' after the parameter list\n",cur_line()); return 0; }
    take();
    return 1;
}

static int decl_declarator(DOpList *L, int abstract){
    /* 声明符 := 指针_opt 直接声明符；括号里的声明符递归，其后缀在出括号之后 */
    int nptr=0;
    DOp op;
    while(at("*")){ take(); while(accept_qual()){ } nptr++; }
    /* 直接声明符以 '(' 起头：有名字的声明符里它只能是括号声明符（函数后缀只出现在直接声明符之后），
     * 所以 int (*p)[2]、int (*(*p)[2])(int)、int ((f))(void) 都进这一支；抽象声明符里 '(' 也可能是
     * 不带名字的函数后缀（int (int)），只有 '(*…' / '((…' 才算括号声明符。 */
    if(at("(")&&(!abstract||at_complex_declarator())){
        take();
        if(!decl_declarator(L,abstract)) return 0;
        if(!at(")")){ cx_errorf("L%d: error: expected ')' to close the declarator\n",cur_line()); return 0; }
        take();
        if(!decl_suffixes(L)) return 0;
    } else if(atk(TK_ID)){
        memset(&op,0,sizeof op); op.kind=DOP_NAME; op.name=cur()->s; take();
        dop_add(L,op);
        if(!decl_suffixes(L)) return 0;
    } else {
        if(!abstract){ cx_errorf("L%d: error: expected identifier, got '%s'\n",cur_line(),tok_desc()); return 0; }   /* 与 take_name 同措辞 */
        memset(&op,0,sizeof op); op.kind=DOP_NAME;
        dop_add(L,op);
        if(!decl_suffixes(L)) return 0;
    }
    memset(&op,0,sizeof op); op.kind=DOP_PTR;
    for(int i=0;i<nptr;i++) dop_add(L,op);
    return 1;
}

static int decl_suffixes(DOpList *L){
    /* 直接声明符的后缀：数组与函数，按出现顺序入表 */
    DOp op;
    for(;;){
        if(at("[")){
            if(tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }   /* [[attr]] */
            take(); decl_array_quals(); decl_array_dim(&op);
            expect("]");
            dop_add(L,op);
        } else if(at("(")){
            memset(&op,0,sizeof op); op.kind=DOP_FUNC; op.lp=LEX.IPOS;
            if(!decl_param_list(&op)) return 0;
            op.lp_end=LEX.IPOS;
            dop_add(L,op);
        } else break;
    }
    return 1;
}

static int decl_fold(DOpList *L, Type *base, Type *base_ladt, int ret_spelling, DclInfo *out){
    /* 从最后一个算子往前把类型叠到说明符上，语义类型与布局类型各叠一份，布局类型打印成布局类型串。
     * 折叠途中「当前类型是函数」的那一层没有对象布局：再被指针包住就是函数指针，到头都没被包住则声明
     * 的是函数本身。
     * 函数指针的布局串有两种既有口径：多数位置打印成 "int*"；形参表打印成「返回类型的串 + "*"」
     * （void (*fn)(void) 的形参是 "void*"）。ret_spelling 选后一种——目标文件（TRVO）的 PARAM 记录
     * 带这个串，口径变了产物就不再逐字节相同。 */
    Type *t=base, *lt=base_ladt, *rlt=NULL;   /* t：语义类型；lt：布局类型；rlt：函数后缀出现时的返回类型 */
    /* 说明符本身是函数类型别名（typedef int F(int);）时，再套数组或函数后缀都不是合法类型 */
    int fnbase=(base&&type_kind(base)==TY_FUNC)?1:0;
    int isfunc=0, ok=1, i;
    /* 语义类型允许缺位：说明符的 Type* 构造不出来（t 进来就是空）时构造函数一路返回空，
     * 布局类型照常叠。缺位不是错误——不报错、不丢声明。 */
    if(!lt) lt=base;
    for(i=L->n-1;ok&&i>=0;i--){
        DOp *op=&L->v[i];
        if(op->kind==DOP_NAME){ out->name=op->name; continue; }
        if(op->kind==DOP_PTR){
            if(isfunc){
                lt=type_ptr(CX.types,(ret_spelling&&rlt)?rlt:type_basic(CX.types,TY_INT),0);
                isfunc=0;
            }
            else lt=type_ptr(CX.types,lt,0);
            t=type_ptr(CX.types,t,0);
        } else if(op->kind==DOP_ARR){
            if(isfunc||fnbase){ cx_errorf("L%d: error: an array of functions is not a valid type\n",cur_line()); ok=0; break; }
            if(op->len<0) out->had_empty=1;
            /* 与语义类型同序外套：折叠从最里层的后缀写起，后写的后缀是外维——int (*q)[2][3] → int[2][3]* */
            lt=type_array(CX.types,lt,op->len,0);
            t=type_array(CX.types,t,op->len,0);
        } else {
            if(isfunc||fnbase){ cx_errorf("L%d: error: a function returning a function is not a valid type\n",cur_line()); ok=0; break; }
            rlt=lt; isfunc=1;
            if(t) t=type_func(CX.types,t,op->params,op->nparams,op->variadic);
            free(op->params); op->params=NULL;
            /* 折叠从最外层往里走：后写的是最里层的函数后缀——声明的是函数时，那就是它自己的形参表 */
            out->fn_lp=op->lp; out->fn_lp_end=op->lp_end;
        }
    }
    if(ok){
        if(isfunc) lt=rlt;                          /* 声明的是函数：布局类型 = 返回类型 */
        if(t&&(isfunc||type_kind(t)==TY_FUNC)) out->fty=t;
        out->type=t; out->ltype=lt;
        out->lty=ty_print(lt);
        if(!out->lty) out->lty=strdup("int");
    }
    return ok;
}

/* 解析一个声明符。base / base_ladt = 说明符的语义类型与布局类型（首声明符的 '*' 已被 parse_type 并入）。
 * 成功返回 1；失败返回 0——此时已报错、记号停在出错处，由调用方决定怎样跳过这条声明。 */
static int decl_parse_dcl(Type *base, Type *base_ladt, int abstract, int ret_spelling, DclInfo *out){
    DOpList L={0};
    int ok;
    memset(out,0,sizeof *out);
    ok=decl_declarator(&L,abstract)&&decl_fold(&L,base,base_ladt,ret_spelling,out);
    out->end=LEX.IPOS;
    dop_free(&L);
    return ok;
}

/* 类型名（sizeof / _Alignof / 强转的操作数，C11 6.7.7）：说明符 + 可选的抽象声明符。
 * 以 "(*" 开头的抽象声明符（int (*)(int)、int (*)[3]、int (*[2])(void)）交给声明符文法，得到布局串
 * （函数指针 "int*"）；其余形态 parse_type 自己已覆盖（int *、int[3]）。此前 sizeof(int (*)(int))
 * 与 (int (*)(int))p 这类写法在说明符之后遇到 '(' 即报错。 */
static char *parse_type_name(Type **fnptr, Type **adtout){
    Type *tnadt=NULL, *tnldt=NULL, *dt=NULL;
    char *s=parse_type_adt(&tnadt,&tnldt,NULL,NULL);
    DclInfo tndi;
    dt=tnadt;                                 /* 说明符自己就是函数指针别名（(F)p）时 */
    if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")){
        if(!decl_parse_dcl(tnadt,tnldt,1,0,&tndi)) return s;   /* 已报错：记号停在出错处 */
        if(!tndi.fty) s=tndi.lty;
        dt=tndi.type;
    }
    /* 类型名是「指向函数的指针」时带出它的语义类型（强转后即调用的目标要靠它建返回缓冲区） */
    if(fnptr) *fnptr=(dt&&type_kind(dt)==TY_PTR&&type_kind(type_base(dt))==TY_FUNC)?dt:NULL;
    if(adtout) *adtout=dt;                  /* 按构造的语义类型：强转 / 复合字面量 / _Alignof 直接用它 */
    return s;
}

/* —— 形参表里的两件配套（定义在 parse_program 之前）—— */
/* 括号声明符形参（当前记号是开头的 '('）里有没有函数后缀：有 = 函数指针 / 函数指针数组，整个声明符交给
 * 文法；没有 = 指向数组的指针 (*p)[m][k]，运行期维度留给原来的 VMT 循环。扫到本形参表的 ',' 或 ')' 为止。 */
static int param_fn_suffix(void){
    int i, depth=1;                      /* 开头的 '(' 已算在内 */
    for(i=LEX.IPOS+1;;i++){
        if(tok_at(i)->kind==TK_EOF) return 0;
        { const char *s=tok_at(i)->s;
        if(!s) continue;                 /* TK_NUM / TK_STR 的 s 为空 */
        if(!strcmp(s,"(")){ if(depth==0) return 1; depth++; }
        else if(!strcmp(s,"[")) depth++;
        else if(!strcmp(s,"]")){ if(depth>0) depth--; }
        else if(!strcmp(s,")")){ if(depth==0) return 0; depth--; }
        else if(!strcmp(s,",")&&depth==0) return 0;
        }
    }
    return 0;
}
/* 越界安全的记号读取：分段表按 NTOK 定界、越界返回 &TOK_NIL 哨兵，文件尾前瞻不得直取 */
static const char *tok_s(int i){ return tok_at(i)->s; }
static int tok_kind(int i){ return tok_at(i)->kind; }
/* tok[lp] 是形参表开头的 '('：扫到配对的 ')'，看后面是不是函数体的 '{' */
static int params_then_body(int lp){
    int i, d=0;
    for(i=lp;;i++){
        if(tok_at(i)->kind==TK_EOF) return 0;
        { const char *s=tok_at(i)->s;
        if(!s) continue;
        if(!strcmp(s,"(")||!strcmp(s,"[")) d++;
        else if(!strcmp(s,")")||!strcmp(s,"]")){
            d--;
            if(d==0){ const char *nx=tok_s(i+1); return nx&&!strcmp(nx,"{"); }
        }
        }
    }
    return 0;
}
/* 声明符出错后的收尾：跳到本形参的末尾（同一形参表里的 ',' 或收尾的 ')'），让外面的循环照常往下走 */
static void decl_skip_param(void){
    int d=0;
    while(!atk(TK_EOF)){
        if(at("(")||at("[")) d++;
        else if(at(")")){ if(d==0) return; d--; }
        else if(d==0&&(at(",")||at(";")||at("{"))) return;
        take();
    }
}
/* 数组形参退化成指针后的布局串（C11 6.7.6.3p7）：去掉第一维、尾加 '*'。
 * "int*[2]" → "int**"；"int*[2][3]" → "int*[3]*"（指向数组的指针）；不是数组则原样返回。 */
static char *param_decay_lty(const char *lty){
    const char *br=strchr(lty,'['), *cl=br?strchr(br,']'):NULL;
    char buf[256];
    size_t pl, rl;
    if(!br||!cl) return strdup(lty);
    pl=(size_t)(br-lty); rl=strlen(cl+1);
    if(pl+rl+2>sizeof(buf)) return strdup(lty);
    memcpy(buf,lty,pl); memcpy(buf+pl,cl+1,rl);
    buf[pl+rl]='*'; buf[pl+rl+1]=0;
    return strdup(buf);
}
/* expr_type 字符串 shim 已退场（P1.5）：类型判定统一走 expr_type_adt。 */
static Node* parse_unary(void){
    if(getenv("TRV_MEMB")&&cur()->s&&!strncmp(cur()->s,"size",4)) fprintf(stderr,"[unary] cur='%s'\n",cur()->s);
    /* C11 _Alignof(T) / C23 alignof(T)（2026-12-05）：解析期折叠为 N_NUM。
     * 只接受类型形态（标准亦只定义 _Alignof(type-name)）；表达式形态诚实拒绝。 */
    if(at("_Alignof")||at("alignof")){
        int ln=cur_line();
        take();
        if(!at("(")){ cx_errorf("L%d: %s requires a parenthesized type name\n",ln,tok_at(LEX.IPOS-1)->s);return nnew(N_ERR); }
        take();
        { Type *aladt=NULL; (void)parse_type_name(NULL,&aladt);
        expect(")");
        { Type *ibad=incomplete_agg(aladt);           /* 按语义类型判（M3-3b B3-a） */
          if(ibad){
            char *ib=ty_print(ibad);
            cx_errorf("L%d: error: invalid application of '_Alignof' to an incomplete type '%s'\n",ln,ib?ib:"?"); free(ib); return nnew(N_ERR);
          } }
        Node*n=nnew(N_NUM);
        n->numw=ty_align_of(aladt);
        return n;
        }                                   /* aladt 声明块 */
    }                                       /* _Alignof */
    /* sizeof（批次 6.3a：musl `sizeof *f` / `sizeof(struct S)` 面）——
     * 编译期常量折叠为 N_NUM。括号形态优先按类型名解析（类型起始词或
     * typedef 名判定；误入表达式时回溯），表达式形态含无括号一元式。 */
    if(at("sizeof")){
        take();
        static const char*tykw[]={"int","char","void","unsigned","signed",
                                  "struct","union","const","va_list","__tint2","__tint","__tbool",
                                  "long","short","bool","_Bool","enum","_Complex","double","float",
                                  "typeof","typeof_unqual","__typeof","__typeof__",
                                  "_Alignas","constexpr","_Thread_local","_BitInt","_Atomic",NULL};   /* 2026-12-05：C11/C23 */
        Node*out=nnew(N_SIZEOF);
        if(at("(")){
            /* 前瞻判定（IPOS+1，"(" 尚未吃掉——at() 只看当前词，曾用
             * at(tykw) 测 "(" 恒假致 sizeof(类型) 全数坠入表达式路） */
            int is_type=0;
            { Token*n1=tok_at(LEX.IPOS+1);
              for(int k=0;tykw[k];k++) if(n1->s&&!strcmp(n1->s,tykw[k])){is_type=1;break;}
              if(!is_type&&n1->kind==TK_ID&&typedef_find(n1->s)) is_type=1; }
            take();                                  /* ( */
            if(is_type){
                { Type*sadt=NULL; char*ty=parse_type_name(NULL,&sadt);
                expect(")");
                { Type*ibad=incomplete_agg(sadt);      /* 按语义类型判（M3-3b B3-a） */
                  if(ibad){
                    char *ibn=ty_print(ibad);
                    cx_errorf("L%d: error: invalid application of 'sizeof' to an incomplete type '%s'\n",
                            tok_line(tok_at(LEX.IPOS-1)),ibn?ibn:"?"); free(ibn); return nnew(N_ERR);
                  } }
                out->s=strdup(ty);
                out->cx->fty=sadt; }   /* C2-c：操作数语义类型随节点（三处消费点 type_size 直取） */                   /* gen 期折叠（局部类型
                 * 解析期未入 LOC 表——解析期折叠曾得 int 幻影 9，审计侧案发点） */
                return out;
            }
            out->e=parse_comma_expr();                 /* 非类型：表达式形态（括号是 sizeof 自己的，操作数可带逗号） */
            expect(")");
            return out;
        }
        out->e=parse_unary();                        /* sizeof *f / sizeof x */
        return out;
    }
    /* M6 第三刀：__real__ / __imag__ → re/im 成员访问（P5 ABI：表达式层脱糖成 N_MEMBER，
     * 类型视图 double、载荷整数——求值/语义各挂点按 is_cx_part 系判据豁免）。 */
    if(atk(TK_KW)&&(!strcmp(cur()->s,"__real__")||!strcmp(cur()->s,"__imag__"))){
        int im=!strcmp(cur()->s,"__imag__"); take();
        Node*x=nnew(N_MEMBER); x->s=im?"im":"re"; x->l=parse_unary();
        return x;
    }
    if(accept("++")){ int ln=cur_line(); Node*x=nnew(N_PREINC); x->numw=1; x->e=parse_unary(); x->slen=ln; return x; }
    if(accept("--")){ int ln=cur_line(); Node*x=nnew(N_PREINC); x->numw=-1; x->e=parse_unary(); x->slen=ln; return x; }
    if(accept("-")){ Node*x=nnew(N_UN); x->s="-"; x->e=parse_unary(); return x; }
    if(accept("+")){ return parse_unary(); }
    if(accept("!")){ Node*x=nnew(N_UN); x->s="!"; x->e=parse_unary(); return x; }
    if(accept("~")){ Node*x=nnew(N_UN); x->s="~"; x->e=parse_unary(); return x; }
    if(accept("*")){ Node*x=nnew(N_DEREF); x->e=parse_unary(); return x; }
    if(accept("&")){ Node*x=nnew(N_ADDR); x->e=parse_unary(); return x; }
    return parse_postfix();
}
/* 二元优先级 climbing */
static int prec(const char*op){
    if(!strcmp(op,"*")||!strcmp(op,"/")||!strcmp(op,"%"))return 10;
    if(!strcmp(op,"+")||!strcmp(op,"-"))return 9;
    if(!strcmp(op,"<<")||!strcmp(op,">>"))return 8;
    if(!strcmp(op,"<")||!strcmp(op,"<=")||!strcmp(op,">")||!strcmp(op,">="))return 7;
    if(!strcmp(op,"==")||!strcmp(op,"!="))return 6;
    if(!strcmp(op,"&"))return 5;
    if(!strcmp(op,"^"))return 4;
    if(!strcmp(op,"|"))return 3;
    if(!strcmp(op,"&&"))return 2;
    if(!strcmp(op,"||"))return 1;
    return -1;
}
static Node* parse_bin(int minp){
    Node*l=parse_unary();
    for(;;){
        Token*t=cur(); if(t->kind!=TK_OP)break;
        int p=prec(t->s); if(p<minp)break;
        take(); Node*r=parse_bin(p+1);
        Node*x=nnew(N_BIN); x->s=t->s; x->l=l; x->r=r; l=x;
    }
    return l;
}
static Node* parse_expr_r(void);            /* 0.1.16：三目在赋值右侧 */
static Node* parse_assign(void){
    Node*l=parse_bin(1);
    if(at("=")){
        take(); Node*r=parse_expr_r();
        Node*x=nnew(N_ASSIGN); x->l=l; x->r=r; x->numw=cur_line(); return x;   /* 数值槽放行号（左值诊断用） */
    }
    /* 复合赋值 a+=b -> a = a+b */
    static const char*cs[]={"*=","/=","%=","+=","-=","<<=",">>=","&=","^=","|=",NULL};
    for(int i=0;cs[i];i++) if(at(cs[i])){
        take(); Node*r=parse_expr_r();
        char op[4]; strncpy(op,cs[i],strlen(cs[i])-1); op[strlen(cs[i])-1]=0;
        Node*bin=nnew(N_BIN); bin->s=strdup(op); bin->l=l; bin->r=r;
        Node*x=nnew(N_ASSIGN); x->l=l; x->r=bin; x->numw=cur_line();
        /* DEF-COMPOUND-AGG-01：C23 6.5.16.2 要求左操作数是可修改的算术类型左值
         * （指针仅 += / -=）。聚合体左值此前只在任一侧浮点时才被检查，且那套检查
         * 受 FLOAT_SEEN 门控——`struct S s; s *= 1;` 两侧都非浮点，语义走查整体跳过，
         * 于是被放行、再被代码生成整块拷贝，值静默不变。判据放在解析层展开处：
         * 总是执行，解析错误保证零产物，且类型在此已登记。 */
        { Type*clt=expr_type_adt(l);
          /* P5 `_Complex` 在载体层是 struct __trv_complex，但语义上是算术类型
           * （C23 6.2.5p11），复合赋值合法；不排除会把 `z1 += z2` 误拒。 */
          if(clt
             &&!fsem_is_cx(clt)   /* M6 第三刀：载体语义上是算术类型（C23 6.2.5p11，
                                          * P5 注释预言的 z1 += z2 误拒在此落地豁免） */
             &&(type_kind(clt)==TY_STRUCT||type_kind(clt)==TY_UNION))
              cx_errorf("L%d: error: compound assignment '%s=' to aggregate type is not allowed"
                        " (C23 6.5.16.2 requires an arithmetic type)\n",(int)x->numw,op); }
        return x;
    }
    return l;
}
static Node* parse_expr_r(void){  /* F8f 包装式：体在此，帽在包装 */
    /* 三目 cond ? a : b（右结合，优先级在赋值之上、|| 之下） */
    Node*c=parse_assign();
    if(at("?")){
        take();
        Node*a=parse_comma_expr();          /* C11 6.5.15：第二操作数是 expression，可带逗号 */
        expect(":");
        Node*b=parse_expr();
        Node*n=nnew(N_IF);
        n->cond=c; n->then=a; n->els=b;
        return n;
    }
    return c;
}

/* 0.1.21/0.1.22：AST 递归深度帽统一口径。旧 20000 只按宿主 8MB 栈校准；
 * 自举编译器在 guest 栈上运行（16 MiB）。帽取 4320——项目离散数学库的
 * 全息维度常数（Sovereign.Algebra.Holographic.4320D 的 refl 分解；
 * Sovereign.Synthesis.Physics.HolographicSpace.theorem-maximality-4320）：
 *   4320 = 2×12×36×5
 *        （手征 × Z/12Z 涡旋根 × 水态 36=3×12 × 五行）
 *        = 3^6×6 − 54
 *        （T^6=GF(3)^6 的 729 格点 × 六爻方向 6，减去规范群
 *          G = (F₃,+)³ ⋊ F₃^* 的阶 54 = 3^3×2 的规范等价自由度。
 *          3 阶因子是特征 3 域的**加法群** (F₃,+)：生成元作用 x↦x+1
 *          （平移），对应库 ProjectiveCore 的 c3 x = x ⊕ T₁ / x +₃ y
 *          = x ⊕ y；**不是乘法群**——F₃ 的乘法群 F₃^* = {±1} 只有 2 阶，
 *          它以取负 x↦−x（手征/Frobenius，库的 c2: T₁↔T₂）作用在加法
 *          三元组上。即 4320 个独立自由度/基模。轨道分解是
 *          27×1+54×13=729，“轨道数=4320”在数学库中已作为假命题撤除，
 *          勿混用。）
 * 不是 2^12=4096 这类二进制口径。工程余量：4320 层 × 实测 ~2.1KB/层
 * ≈9.1 MiB，16 MiB 栈留约 1.75×。解析/初始化器/表达式生成/语句生成
 * 四处同帽，超帽诚实报错，绝不靠栈溢出（曾静默破坏记号表/AST → 乱码
 * token/duplicate main）。 */
#define AST_DEPTH_MAX 4320
static Node* parse_stmt_r(void);
static Node* parse_initval_r(void);
static int eval_r(Node*n);
static void gen_stmt_r(Node*n);
static StructDef* struct_find(const char*ty);
static int is_array(const char*ty);
static int is_ptr(const char*ty);
static char* array_elem(const char*ty);
static int obj_size(Type *t);   /* 前置：对象尺寸（语义版，定义在尺寸解码入口之后） */
static void desg_add(Node*item,int is_member,const char*name,int index,int line){
    if(SYM.NDESG>=SYM.CAPDESG){
        SYM.CAPDESG=SYM.CAPDESG?SYM.CAPDESG*2:256;
        SYM.DESG=realloc(SYM.DESG,(size_t)SYM.CAPDESG*sizeof(Desg));
    }
    SYM.DESG[SYM.NDESG].item=item; SYM.DESG[SYM.NDESG].is_member=is_member; SYM.DESG[SYM.NDESG].name=name;
    SYM.DESG[SYM.NDESG].index=index; SYM.DESG[SYM.NDESG].line=line; SYM.DESG[SYM.NDESG].used=0;   /* used 必须显式清零：
        表改到堆上后不再是 BSS（ASan 构建实测：残留非零 → 设计器被当成已消费 → 生成期无限递归） */
    SYM.NDESG++;
}
/* 下标而非指针（表会扩容搬家）；-1 = 无 */
static int desg_of(Node*item){
    for(int i=SYM.NDESG-1;i>=0;i--) if(SYM.DESG[i].item==item&&!SYM.DESG[i].used) return i;
    return -1;
}
static Node* init_zero_node(void){
    Node*z=nnew(N_NUM); z->numw=0; return z;
}
static int is_auto_t(Type *t);    /* C3：TY_OPAQUE(auto) 语义判定（定义在合成槽区） */
static int is_va_list_t(Type *t); /* 同上（va_list） */
static StructDef* struct_of(Type *t);            /* 前置：布局表按 Type* 恒等反查（定义在后段） */
static int init_member_index(Type*adt,const char*name){
    StructDef*sd=struct_of(adt);           /* M3-3b B2：语义键 */
    if(!sd) return -1;
    for(int i=0;i<sd->nm;i++) if(!strcmp(sd->m[i].name,name)) return i;
    return -1;
}
/* ---- 叶子字段视图（ADR-52 §4.2）：初始化落位的统一坐标 ----
 * 槽 = 位置项可以从本层列表直接命中的子对象：数组的各元素；结构体的普通成员各一槽、匿名 struct/union 整组一槽；
 * union 只有首槽（C11 6.7.9：一份列表只初始化 union 的一个成员）。标量叶子 = 按位置走的叶子，agg_cap = 叶子数。
 * 光标 = (槽 k, 槽内叶子 p)。成员下标只用于按名查找，不参与排位——2026-12-05 加匿名成员之前成员下标恰等于
 * 槽下标，之后分叉（DEF-INIT-ANON-02）；多叶子槽里「一格」也不等于「一个叶子」（DEF-INIT-DESIG-01）。 */
static Type*slot_adt(StructDef*sd,int mi);   /* 前置：槽三件与叶子容量定义在初始化展开区 */
static int slot_next(StructDef*sd,int mi);
static int agg_cap(Type*adt);
static int init_item_whole(Node*it,Type*subadt);
static int init_slot_place(Type*sat,int soff,int pos,Node*it,Type**tgt,int*toff,int*whole);
static int view_nslot(Type*adt){                 /* 槽数；标量 0；不完整数组 -1 */
    StructDef*sd; Type*et; int es,c;
    if(!adt) return 0;
    if(type_kind(adt)==TY_ARRAY){
        et=type_base(adt); es=(int)type_size(et);
        c=es>0?(int)(type_size(adt)/es):0;
        return c>0?c:-1;
    }
    sd=struct_of(adt);
    if(!sd) return 0;
    if(sd->is_union) return 1;
    c=0;
    for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)) c++;
    return c;
}
static int view_slot_mi(StructDef*sd,int k){     /* 槽 k 的首成员下标（越界 = sd->nm） */
    int mi=0;
    while(k>0&&mi<sd->nm){ mi=slot_next(sd,mi); k--; }
    return mi;
}
static int view_mslot(StructDef*sd,int mi){      /* 成员 mi 所在的槽：数起点在它之前的槽，停在包含它的那一槽 */
    int k=0, i=0, nx;
    while(i<sd->nm&&i<mi){
        nx=slot_next(sd,i);
        if(mi<nx) break;
        i=nx; k++;
    }
    return k;
}
static Type*view_slot(Type*adt,int k){           /* 槽 k 的语义类型（匿名组 = 匿名聚合体自身）；越界 NULL */
    StructDef*sd; int mi;
    if(!adt||k<0) return NULL;
    if(type_kind(adt)==TY_ARRAY) return type_base(adt);
    sd=struct_of(adt);
    if(!sd) return NULL;
    mi=view_slot_mi(sd,k);
    if(mi>=sd->nm) return NULL;
    return slot_adt(sd,mi);
}
static int slot_cap(Type*adt,int k){             /* 槽的叶子数；取不到按 1 */
    Type*st=view_slot(adt,k); int c=st?agg_cap(st):1;
    return c>0?c:1;
}
/* 光标推进（与展开器 init_slot_item 共用位置决策 init_slot_place）：叶子项 p+1（槽满进下一槽）；整体项
 * （子列表 / 字符串 / 聚合体值）按它实际占掉的子对象推进——子列表占从 p 起的最大子对象，字符串占从 p 起
 * 第一个 char 数组——占满即进下一槽。DEF-INIT-STR-01（2026-12-10）：此前整体项在 p>0 时一律「关掉当前槽」，
 * 与展开器是同一个错（`struct P a[2] = { 1, "ab", 2, [1].n[2] = 9 }` 的 2 被归进 a[0]、展开时丢弃）。 */
static void cursor_step(Type*adt,int*k,int*p,Node*it){
    int np=init_slot_place(view_slot(adt,*k),0,*p,it,NULL,NULL,NULL);
    if(np>=slot_cap(adt,*k)){ (*k)++; *p=0; } else *p=np;
}
/* 把带设计器的列表展开成位置列表（原地替换 items）。ADR-52 §4.3：位置表按槽索引、光标按叶子推进；
 * skip = union 之下的空位不写。 */
static Node* parse_initval(void);
static void init_desugar_h(Type*adt,Node*n,int skip);
static void init_desugar_union(Type*adt,StructDef*sd,Node*n,int selfi);
static void init_oom(const char*what){ fprintf(stderr,"trirv_cc: out of memory（%s）\n",what); exit(125); }
/* 空位（ADR-52 §4.4）：槽里没有被显式初始化的子对象。
 * skip（union 之下）→ 不写：union 的任何字节都可能已被别的成员的显式项写过，补零会盖掉它；
 * 叶子数为 1 的槽 → 零节点（现版行为；清零契约下冗余，保留它为的是生成代码逐字节不变）；
 * 多叶子槽 → {0}：展开后是「首叶子写 0」一步并整槽跳过，等于现版落在槽首的那一步，而后面的表项
 * 不再被误当成槽内的后续叶子（DEF-INIT-DESIG-01）。 */
static Node*init_hole(Type*st,int skip){
    Node*z=init_zero_node(),*h;
    if(!st) return z;
    if(skip) return nnew(N_INITLIST);
    if(agg_cap(st)<=1) return z;
    h=nnew(N_INITLIST);
    h->lx->items=malloc(sizeof(Node*));
    if(!h->lx->items) init_oom("初始化空位");
    h->lx->nitems=1; h->lx->items[0]=z;
    return h;
}
/* 设计器命中的槽；不合法时报诊断并返回 -1。is_member：1 成员名 / 0 下标 / 2 槽（解析器为匿名层建的内部设计器） */
static int desg_slot(Type*adt,Desg*d){
    char*tn;
    if(d->is_member==1){
        int mi=init_member_index(adt,d->name);
        if(mi<0){
            tn=ty_print(adt);
            cx_errorf("L%d: error: unknown field '%s' in initializer of '%s'\n",d->line,d->name?d->name:"?",tn?tn:"?");
            free(tn); return -1;
        }
        return view_mslot(struct_of(adt),mi);
    }
    if(d->is_member==2) return d->index;
    if(!(adt&&type_kind(adt)==TY_ARRAY)){
        tn=ty_print(adt);
        cx_errorf("L%d: error: array designator used on non-array type '%s'\n",d->line,tn?tn:"?");
        free(tn); return -1;
    }
    return d->index;
}
static void init_desugar_h(Type*adt,Node*n,int skip){
    StructDef*sd=struct_of(adt);
    int selfi=desg_of(n);                     /* 本列表自身的设计器（链式包装列表） */
    int any=selfi>=0, ni=n->lx->nitems, ck=0, cp=0, maxk=-1;   /* ck/cp：本层叶子光标 */
    Node**vals,**out,***ent; int*slot,*ecap,*ene; unsigned char*ovr;
    for(int i=0;i<ni;i++) if(desg_of(n->lx->items[i])>=0) any=1;
    if(sd&&sd->is_union){                     /* union 层：只进入一个成员（ADR-52 §4.5） */
        Node*f=ni>0?n->lx->items[0]:NULL;
        if(any) init_desugar_union(adt,sd,n,selfi);
        /* 纯位置列表：超出首成员容量的项是多余项。带花括号的子列表解析完脱糖一次、父表收尾还会再来一次——
         * 脱糖后的 union 列表每一项都是成员跳转项，不能按位置列表截 */
        else if(ni>slot_cap(adt,0)&&!(f&&f->k==N_INITLIST&&f->numw>0)) n->lx->nitems=slot_cap(adt,0);
        return;
    }
    if(!any) return;                          /* 纯位置列表：原样 */
    vals=malloc(sizeof(Node*)*(size_t)(ni?ni:1));
    slot=malloc(sizeof(int)*(size_t)(ni?ni:1));
    ovr=calloc((size_t)(ni?ni:1),1);
    if(!vals||!slot||!ovr) init_oom("设计器脱糖");
    for(int i=0;i<ni;i++){                    /* 一次遍历：每个初始化项落到哪个槽 */
        Node*item=n->lx->items[i],*val;
        int di=desg_of(item); Desg*d=di<0?NULL:&SYM.DESG[di];
        int k;
        if(i==0&&selfi>=0){ d=&SYM.DESG[selfi]; val=item; }   /* 本列表自身是包装：第 0 项整体是它的内容
                                                               （哪怕第 0 项又是更深一层的包装——它的设计器属于下一层） */
        else if(d) val=d->item->lx->items[0];                  /* 项级设计器：拆掉一层包装 */
        else val=item;
        if(d){
            k=desg_slot(adt,d);
            if(k<0){ free(vals); free(slot); free(ovr); return; }
            ovr[i]=!(val->k==N_INITLIST&&desg_of(val)>=0);   /* 值里没有更深一层的设计器 → 整槽覆盖（C11 6.7.9p19） */
            d->used=1;                       /* 本层设计器已消费 */
            ck=k; cp=0;
        } else {
            if(selfi>=0&&!(adt&&type_kind(adt)==TY_ARRAY)&&!sd){
                char*tn=ty_print(adt);
                cx_errorf("L%d: error: braces around scalar initializer of '%s' contain a designator\n",
                        cur_line(),tn?tn:"?");
                free(tn); free(vals); free(slot); free(ovr); return;
            }
            val=item; k=ck;
            /* 整体项落在槽中间：留在本槽，展开器按 init_slot_place 落到从 cp 开始的子对象（不再先关掉当前槽） */
        }
        vals[i]=val; slot[i]=k;
        if(k>maxk) maxk=k;
        ck=k; cursor_step(adt,&ck,&cp,val);
    }
    if(maxk>=65536){
        fprintf(stderr,"error: designated initializer expands to too many elements (>65536)\n"); exit(1);
    }
    { int nk=maxk+1;
      ent=calloc((size_t)nk,sizeof(Node**)); ecap=calloc((size_t)nk,sizeof(int));
      ene=calloc((size_t)nk,sizeof(int)); out=calloc((size_t)nk,sizeof(Node*));
      if(!ent||!ecap||!ene||!out) init_oom("设计器槽表");
      for(int i=0;i<ni;i++){                  /* 槽表：每槽的条目按列表顺序 */
          int k=slot[i]; void*g;
          if(ovr[i]){ free(ent[k]); ent[k]=NULL; ecap[k]=0; ene[k]=0; }   /* 整槽覆盖：丢弃本槽之前的条目 */
          if(ene[k]>=ecap[k]){
              g=grow(ent[k],&ecap[k],ene[k],sizeof(Node*));
              if(!g) init_oom("槽条目");
              ent[k]=(Node**)g;
          }
          ent[k][ene[k]]=vals[i]; ene[k]++;
      }
      for(int k=0;k<nk;k++){
          Type*st=view_slot(adt,k);
          if(!ene[k]){ out[k]=init_hole(st,skip); continue; }
          if(ene[k]==1){
              out[k]=ent[k][0];
              if(out[k]->k==N_INITLIST) init_desugar_h(st,out[k],skip);   /* 子列表 / 包装：按槽类型继续脱糖 */
              free(ent[k]);
          } else {
              Node*M=nnew(N_INITLIST);       /* 同一子对象的多项（更细粒度的再初始化、省花括号的续接）并成它的列表 */
              M->lx->items=ent[k]; M->lx->nitems=ene[k];
              init_desugar_h(st,M,skip);
              out[k]=M;
          }
      }
    }
    free(ecap); free(ene); free(vals); free(slot); free(ovr);
    free(n->lx->items);
    n->lx->items=out; n->lx->nitems=maxk+1;
    if(selfi>=0) SYM.DESG[selfi].used=1;             /* 本列表已是纯位置列表 */
}
/* union 层（ADR-52 §4.5）：只进入一个成员。同一成员的项按列表顺序各发一个成员跳转项（numw = 成员下标 + 1，
 * 展开器直接落到该成员）；位置项续进当前跳转项。设计器换成员时前一个成员的初始化整个作废（U5）。
 * 不给别的成员补零；成员耗尽后的位置项是多余项，丢弃。成员之下空位不写。
 * 纯位置列表且项数不超过首成员容量时原样返回（与现版一致）。 */
static void init_desugar_union(Type*adt,StructDef*sd,Node*n,int selfi){
    int ni=n->lx->nitems, nout=0, cur=0, filled=0, cap=slot_cap(adt,0), jcap=0;
    Node*J=NULL;
    Node**out=malloc(sizeof(Node*)*(size_t)(ni?ni:1));
    if(!out) init_oom("union 初始化列表");
    for(int i=0;i<ni;i++){
        Node*item=n->lx->items[i],*val; Type*mt; void*g;
        int di=desg_of(item); Desg*d=di<0?NULL:&SYM.DESG[di];
        if(i==0&&selfi>=0) d=&SYM.DESG[selfi];       /* 本列表自身是包装：第 0 项整体是它的内容 */
        if(d){
            int mi; char*tn;
            if(d->is_member==1){
                mi=init_member_index(adt,d->name);
                if(mi<0){
                    tn=ty_print(adt);
                    cx_errorf("L%d: error: unknown field '%s' in initializer of '%s'\n",d->line,d->name?d->name:"?",tn?tn:"?");
                    free(tn); free(out); return;
                }
            } else if(d->is_member==2) mi=view_slot_mi(sd,d->index);
            else {
                tn=ty_print(adt);
                cx_errorf("L%d: error: array designator used on non-array type '%s'\n",d->line,tn?tn:"?");
                free(tn); free(out); return;
            }
            val=(d==&SYM.DESG[selfi]&&i==0)?item:d->item->lx->items[0];   /* 项级设计器才拆一层包装 */
            if(cur!=mi&&nout>0) nout=0;      /* U5：设计器换成员 → 前一个成员的初始化整个作废
                                                （C11 6.7.9p19 同一子对象的覆盖；同宽成员上与「后写覆盖」同值） */
            mt=slot_adt(sd,mi);
            if(val->k==N_INITLIST){ J=val; jcap=val->lx->nitems; }   /* 列表值：它自己就是该成员的列表 */
            else {
                J=nnew(N_INITLIST); jcap=1;
                J->lx->items=malloc(sizeof(Node*));
                if(!J->lx->items) init_oom("union 成员列表");
                J->lx->items[0]=val; J->lx->nitems=1;
            }
            J->numw=(tri_wide)mi+1; cur=mi; out[nout++]=J;
            cap=agg_cap(mt); if(cap<1) cap=1;
            filled=init_slot_place(mt,0,0,val,NULL,NULL,NULL);   /* 按初始化式实际占掉的叶子算（与展开器同一判法） */
            d->used=1;
        } else {
            int whole, np;
            if(!J){                          /* 还没有设计器：位置项进首成员 */
                cur=0; J=nnew(N_INITLIST); J->numw=1; jcap=0; out[nout++]=J;
            }
            mt=slot_adt(sd,cur); val=item;
            np=init_slot_place(mt,0,filled,val,NULL,NULL,&whole);
            if(filled>=cap||(whole&&filled>0)) continue;     /* 多余项 */
            g=grow(J->lx->items,&jcap,J->lx->nitems,sizeof(Node*));
            if(!g) init_oom("union 成员列表");
            J->lx->items=(Node**)g;
            J->lx->items[J->lx->nitems]=val; J->lx->nitems++;
            filled=np;
        }
    }
    for(int i=0;i<nout;i++) init_desugar_h(slot_adt(sd,(int)out[i]->numw-1),out[i],1);
    free(n->lx->items);
    n->lx->items=out; n->lx->nitems=nout;
    if(selfi>=0) SYM.DESG[selfi].used=1;
}
static void init_desugar(Type*adt,Node*n){ init_desugar_h(adt,n,0); }
/* 位置项的顺延目标（C11 6.7.9p17：位置项初始化"前一项之后"的下一个子对象）是一层**帧栈**：设计器链之后
 * 的位置项先续接到最内层，内层耗尽（光标越过本层最后一个槽）就向外弹一层继续（`{ .p.y = 1, 4 }` 的 4 落到
 * p 之后的成员；`{ [1][1]=5, [0][0]=1, 2 }` 的 2 落到 [0][1]；union 层选中成员之后即耗尽）。帧 = 该层的
 * 包装列表 + 所在类型 + 叶子光标。链经过的每一层一帧（成员在匿名组里时路径穿过匿名层）；最外层不占栈位。 */
#define INIT_FR_MAX 40
#define INIT_LV_MAX 96                        /* 链经过的层数上限（设计器步数 + 穿过的匿名层） */
typedef struct { Node *list; Type *adt; int k; int p; } InitFr;
typedef struct { int kind; const char*name; int idx; Type *lt; int slot; Node *wrap; } InitLv;
static Node* parse_init_item(Type*adt,int*ck,int*cp,InitFr*fr,int*nfr){
    int ln=cur_line();
    Node*val,*raw;
    InitLv*lv; int nl=0,nst=0; Type*cadt;
    if(!at(".")&&!at("[")){
        Type*svadt=SYM.INIT_TY_ADT;
        Node*it;
        SYM.INIT_TY_ADT=view_slot(adt,*ck);   /* 位置项的期望类型 = 光标所在槽 */
        it=parse_initval(); SYM.INIT_TY_ADT=svadt;
        cursor_step(adt,ck,cp,it);
        return it;
    }
    lv=malloc(sizeof(InitLv)*INIT_LV_MAX);    /* 堆上分配：不给每个初始化项增加栈帧（guest 栈小） */
    if(!lv) init_oom("设计器链");
    cadt=adt;
    while(at(".")||at("[")){
        if(nst>=32){ free(lv); fprintf(stderr,"L%d: error: designator chain too deep (>32)\n",ln); exit(1); }
        if(nl>=INIT_LV_MAX){ free(lv); fprintf(stderr,"L%d: error: initializer designator path too deep (>%d)\n",ln,INIT_LV_MAX); exit(1); }
        if(accept(".")){
            StructDef*csd; int mi;
            if(!atk(TK_ID)){ cx_errorf("L%d: error: expected member name after '.' in initializer\n",ln); free(lv); return nnew(N_ERR); }
            {   const char*mn=cur()->s; take();
                csd=struct_of(cadt); mi=csd?init_member_index(cadt,mn):-1;   /* 成员存在性走语义谓词 */
                if(!cadt||mi<0){
                    cx_errorf("L%d: error: unknown field '%s' in initializer%s\n",ln,mn,cadt?"":" (braced scalar has no members)");
                    free(lv); return nnew(N_ERR);
                }
                /* 匿名层：成员在匿名组里 → 本层记「槽设计器」（匿名聚合体没有名字），进组再找，
                 * 直到它是该层的普通成员 */
                while(csd&&csd->m[mi].anon){
                    if(nl>=INIT_LV_MAX){ free(lv); fprintf(stderr,"L%d: error: initializer designator path too deep (>%d)\n",ln,INIT_LV_MAX); exit(1); }
                    lv[nl].kind=2; lv[nl].name=NULL; lv[nl].idx=view_mslot(csd,mi); lv[nl].lt=cadt; lv[nl].slot=lv[nl].idx; nl++;
                    cadt=csd->anon_adt[csd->m[mi].anon-1]; csd=struct_of(cadt); mi=init_member_index(cadt,mn);
                }
                lv[nl].kind=1; lv[nl].name=mn; lv[nl].idx=0; lv[nl].lt=cadt; lv[nl].slot=view_mslot(csd,mi); nl++;
                cadt=csd->m[mi].adt;
            }
            nst++;
        } else {
            Node*e; tri_wide v=0;
            take();
            e=parse_expr();
            if(!const_eval(e,&v)||v<0){
                cx_errorf("L%d: error: array designator index must be a non-negative integer constant\n",ln);
                free(lv); return nnew(N_ERR);
            }
            expect("]");
            if(!(cadt&&type_kind(cadt)==TY_ARRAY)){
                char*tn=ty_print(adt);   /* 诊断文本：走打印唯一出口，不入产物 */
                cx_errorf("L%d: error: array designator used on non-array type '%s'\n",ln,tn?tn:"?");
                free(tn); free(lv); return nnew(N_ERR);
            }
            {   int cnt=(int)type_array_len(cadt);   /* 语义维度（与类型串首维同值；空维度 = -1 不查） */
                if(cnt>0&&v>=cnt){
                    cx_errorf("L%d: error: array designator index %lld exceeds array bounds (%d)\n",ln,(long long)v,cnt);
                    free(lv); return nnew(N_ERR);
                }
            }
            lv[nl].kind=0; lv[nl].name=NULL; lv[nl].idx=(int)v; lv[nl].lt=cadt; lv[nl].slot=(int)v; nl++;
            cadt=type_base(cadt);
            nst++;
        }
    }
    expect("=");
    { Type*svadt=SYM.INIT_TY_ADT;
      SYM.INIT_TY_ADT=cadt; val=parse_initval(); SYM.INIT_TY_ADT=svadt; }
    raw=val;                                  /* 链最内层的初始化式 */
    for(int i=nl-1;i>=0;i--){                 /* 一层一个包装，由内到外；包装自身的设计器 = 该层选中的子对象 */
        Node*w=nnew(N_INITLIST);
        w->lx->items=malloc(sizeof(Node*));
        if(!w->lx->items) init_oom("设计器包装");
        w->lx->nitems=1; w->lx->items[0]=val;
        desg_add(w,lv[i].kind,lv[i].name,lv[i].idx,ln);
        val=w; lv[i].wrap=w;
    }
    /* 调用方的光标：最外层包装是整体项，落在链首所选槽之后；链只有一层时按初始化式本身推进 */
    *ck=lv[0].slot; *cp=0; cursor_step(adt,ck,cp,nl==1?raw:lv[0].wrap);
    /* 帧：第 1..nl-1 层各一帧（内层在后），光标落在该层被选中的槽之后；最内层按初始化式本身推进
     * （叶子项落进聚合体成员 → 还能在它内部续接） */
    *nfr=0;
    /* 定长表纪律：帧栈满 = 硬报错，不静默丢帧（丢了最内层的帧，续接项会写给外层，静默算错——
     * 实测：匿名 struct 嵌套 41 层、`{ .v = 1, 2 }` 曾编出 w = 0）。帧数 = 链经过的层数 − 1。 */
    if(nl-1>INIT_FR_MAX){
        cx_errorf("L%d: error: designator nesting depth exceeds %d\n",ln,INIT_FR_MAX+1);
        free(lv); return nnew(N_ERR);
    }
    for(int i=1;i<nl;i++){
        InitFr*cf=&fr[i-1];
        cf->list=lv[i].wrap; cf->adt=lv[i].lt; cf->k=lv[i].slot; cf->p=0;
        cursor_step(cf->adt,&cf->k,&cf->p,i==nl-1?raw:lv[i].wrap);
        (*nfr)++;
    }
    free(lv);
    return val;
}

/* initlist or expr（嵌套初始化器也受 AST_DEPTH_MAX 约束） */
static Node* parse_initval(void){
    /* M3-04-2c：DESG 条目键是初始化项 Node*，只在本次顶层初始化内有效。
       最外层进入时清空上一组（嵌套列表走 EDEPTH>0，不会误清外层尚未消费的条目）。 */
    if(SYM.EDEPTH==0) SYM.NDESG=0;
    if(++SYM.EDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"initializer nesting too deep (>%d)\n",AST_DEPTH_MAX); exit(1); }
    Node*n=parse_initval_r(); SYM.EDEPTH--; return n;
}
static Node* parse_initval_r(void){
    if(accept("{")){
        Node*n=nnew(N_INITLIST); int cap=0;
        Type*ladt=SYM.INIT_TY_ADT; int curk=0, curp=0;   /* 本层的叶子光标 */
        InitFr fr[INIT_FR_MAX]; int nfr=0;   /* 位置项的续接帧栈（最内层 = fr[nfr-1]） */
        if(!at("}")){
            for(;;){
                /* 先弹掉已耗尽的内层帧（`.p.y = 1, 4`：y 是 p 的末成员 → 4 属于外层；union 层选中成员后即耗尽） */
                while(nfr>0&&fr[nfr-1].k>=view_nslot(fr[nfr-1].adt)) nfr--;
                if(nfr>0&&!at(".")&&!at("[")){
                    /* 链式设计器之后的位置项：续接到最内层未耗尽的帧 */
                    InitFr*cf=&fr[nfr-1];
                    int icap=cf->list->lx->nitems;
                    Node*it; Type*svadt;
                    cf->list->lx->items=grow(cf->list->lx->items,&icap,cf->list->lx->nitems,sizeof(Node*));
                    svadt=SYM.INIT_TY_ADT;
                    SYM.INIT_TY_ADT=view_slot(cf->adt,cf->k);
                    it=parse_initval(); SYM.INIT_TY_ADT=svadt;
                    cf->list->lx->items[cf->list->lx->nitems]=it; cf->list->lx->nitems++;
                    cursor_step(cf->adt,&cf->k,&cf->p,it);
                } else {
                    n->lx->items=grow(n->lx->items,&cap,n->lx->nitems,sizeof(Node*));
                    n->lx->items[n->lx->nitems]=parse_init_item(ladt,&curk,&curp,fr,&nfr); n->lx->nitems++;                }
                if(!accept(",")) break;
                if(at("}")) break;            /* 尾逗号 */
            }
        }
        expect("}");
        init_desugar(ladt,n);                 /* 指定初始化器 → 位置列表（无设计器则原样） */
        return n;
    }
    return parse_expr();
}

static Node* parse_decl_nosemi(void);   /* for(init) 用：声明不吃分号 */
/* volatile 说明符落到 Type ADT（2026-12-04：此前 volatile 关键字直接解析失败）。
 * 指针类型限定的是被指对象（volatile T *p），其余限定对象自身。驻留：同一
 * 基类型 + 限定复用同一 Type（type_same 比较 quals，兼容判定不丢限定符）。 */
static Type *type_apply_volatile(Type *t){
    if(!t) return t;
    if(type_kind(t)==TY_PTR){
        Type *b=type_base(t);
        Type *qb=type_qualified(CX.types,b,TQ_VOLATILE);
        return qb==b ? t : type_ptr(CX.types,qb,type_quals(t));
    }
    return type_qualified(CX.types,t,TQ_VOLATILE);
}
/* _Atomic 说明符落到 Type ADT（M6 第一刀，2026-12-29）。指针形态限定被指对象
 * （_Atomic T *p → p: ptr(atomic T)，与 volatile 同判据）；其余限定对象自身。
 * 驻留语义与 volatile 相同：同一基类型+限定复用同一 Type（type_same 比较 quals）。 */
static Type *type_apply_atomic(Type *t){
    if(!t) return t;
    if(type_kind(t)==TY_PTR){
        Type *b=type_base(t);
        Type *qb=type_qualified(CX.types,b,TQ_ATOMIC);
        return qb==b ? t : type_ptr(CX.types,qb,type_quals(t));
    }
    return type_qualified(CX.types,t,TQ_ATOMIC);
}
/* C11 6.7.2.4p4：原子数组无效——数组维在 spec_out（说明符收口）之后由声明符挂上，
 * 收口处的数组检查看不到；本检查在对象类型就绪处（局部 cadt / 全局 top_obj_commit）调用。 */
static void atomic_array_check(Type*t,int line,const char*name){
    if(!t||type_kind(t)!=TY_ARRAY) return;
    Type*b=type_base(t);
    if(b&&type_is_atomic(b))
        cx_errorf("L%d: error: atomic cannot be applied to arrays ('%s' is an array of atomic elements)\n",
                line,name?name:"?");
}
static void vol_param_add(Node*fn,int idx){
    if(SYM.NVOLP>=SYM.CAPVOLP){            /* 定长表超限纪律：超限检测 + 动态扩容，不静默丢条 */
        int nc=SYM.CAPVOLP?SYM.CAPVOLP*2:128;
        VolParam*nv=realloc(SYM.VOLP,(size_t)nc*sizeof(VolParam));   /* 元素非指针宽：手写 realloc，不走 GROW */
        if(!nv){ fprintf(stderr,"trirv_cc: out of memory（volatile 形参表）\n"); exit(125); }
        SYM.VOLP=nv; SYM.CAPVOLP=nc;
    }
    SYM.VOLP[SYM.NVOLP].fn=fn; SYM.VOLP[SYM.NVOLP].idx=idx; SYM.NVOLP++;
    if(SYM.NVOLP>SYM.VOLP_PEAK) SYM.VOLP_PEAK=SYM.NVOLP;
}
/* M3-04-2a：函数下降完即删本函数的 VOLP 条目（键=常驻 N_FUNC；只有 gen_func 消费）。 */
static void volp_drop_fn(Node*fn){
    int w=0;
    for(int i=0;i<SYM.NVOLP;i++) if(SYM.VOLP[i].fn!=fn) SYM.VOLP[w++]=SYM.VOLP[i];
    SYM.NVOLP=w;
}
static int vol_param_of(Node*fn,int idx){
    for(int i=0;i<SYM.NVOLP;i++) if(SYM.VOLP[i].fn==fn&&SYM.VOLP[i].idx==idx) return 1;
    return 0;
}
static void alnd_add(Node*fn,int idx,int align){
    /* 定长表超限纪律（DEF-ALND-01，2026-12-11）：与 VOLP 同法——超限检测 + 动态扩容，
     * 不静默丢条。旧 `if(NALND<256)` 让第 257 个起的局部 static 静默退回默认对齐。 */
    if(SYM.NALND>=SYM.CAPALND){
        int nc=SYM.CAPALND?SYM.CAPALND*2:256;
        AlignDecl*nv=realloc(SYM.ALND,(size_t)nc*sizeof(AlignDecl));   /* 元素非指针宽：手写 realloc，不走 GROW */
        if(!nv){ cx_errorf("internal: _Alignas side table out of memory\n"); return; }
        SYM.ALND=nv; SYM.CAPALND=nc;
    }
    SYM.ALND[SYM.NALND].decl=fn; SYM.ALND[SYM.NALND].idx=idx; SYM.ALND[SYM.NALND].align=align; SYM.NALND++;
    if(SYM.NALND>SYM.ALND_PEAK) SYM.ALND_PEAK=SYM.NALND;
}
static int alnd_of(Node*fn,int idx){
    for(int i=0;i<SYM.NALND;i++) if(SYM.ALND[i].decl==fn&&SYM.ALND[i].idx==idx) return SYM.ALND[i].align;
    return 0;
}
/* 2026-12-05 省堆：声明符数组按实际个数收缩。parse_decl 按 64 槽预分配
   （4 数组 × 576 tryte），而一条声明通常只有 1–2 个声明符——自编译 1,945 条
   局部声明常驻 4.6M tryte（解析完成时活跃堆的 15%）。所有读取都以 ndecls 为界
   （ast_release 释放的也是收缩后的指针）。做成独立函数：parse_decl 不新增局部
   变量（见 parse_vla_decl 前的注意事项）。guest 的 realloc = malloc+copy+free，
   腾出的整块正好被下一条声明的预分配复用。 */
static void decl_fit(Node *n){
    int k=n->dx->ndecls>0?n->dx->ndecls:1;
    n->dx->dnames    =realloc(n->dx->dnames,    sizeof(char*)*(size_t)k);
    n->dx->dtypes    =realloc(n->dx->dtypes,    sizeof(char*)*(size_t)k);
    n->dx->dtypes_adt=realloc(n->dx->dtypes_adt,sizeof(Type*)*(size_t)k);
    n->dx->dinit     =realloc(n->dx->dinit,     sizeof(Node*)*(size_t)k);
}
/* S4/e：指针对象的初始化式是**非常量的整数表达式**时报错（C11 6.7.9p11：必须是指针类型或空指针
 * 常量）。在册缺口 `int *q = (int){7};`（标量复合字面量此前照收、q 指向地址 7）与忘写 & 的
 * `int *p = a;`、`(long)&a` 都在这里拦。只报能证明是整数的形态：标量复合字面量 / 强转到整数类型 /
 * 类型已知的整数变量——调用、函数名等在这台编译器里类型推断按 int 兜底，据此报会误拒函数名初始化
 * 函数指针。**整数常量照收**：`int *p = 500;` 是裸地址扩展（clang 报错），既有契约与用例依赖它，
 * 要收紧须同步改那些用例。数组的花括号初始化不在此查（逐元素路径在代码生成期）。 */
static Global* global_find(const char*name);   /* 定义在后；这里查全局变量的类型 */
/* 类型图里任一层是指针（= 原先「类型串里出现 '*'」）：本层、数组的元素、函数的返回类型与形参。
 * M3-3b B4-a：强转后调用的判定、块内 / 文件作用域纯类型声明的判定、常量折叠 N_CAST 也走它。 */
static int ty_has_ptr(Type *t){
    int i;
    if(!t) return 0;
    if(type_kind(t)==TY_PTR) return 1;
    if(type_kind(t)==TY_ARRAY) return ty_has_ptr(type_base(t));
    if(type_kind(t)==TY_FUNC){
        if(ty_has_ptr(type_ret(t))) return 1;
        for(i=0;i<type_nparams(t);i++) if(ty_has_ptr(type_param(t,i))) return 1;
    }
    return 0;
}
static void ptr_init_check(Type *dt,Node*init,int line){
    Type*t; tri_wide v=0; int k, certain;
    if(!init||!ty_has_ptr(dt)||init->k==N_INITLIST||init->k==N_STR) return;
    certain=init->k==N_COMPOUND||init->k==N_CAST||(init->k==N_VAR&&(ptype_is_param(init->s)||global_find(init->s)));
    t=expr_type_adt(init); k=t?type_kind(t):TY_ERROR;
    if(!certain||!((k>=TY_BOOL&&k<=TY_ULLONG)||k==TY_ENUM||k==TY_BITINT)) return;
    if(const_eval(init,&v)) return;          /* 整数常量（含空指针常量 0）：照收 */
    {   char *dtn=ty_print(dt);              /* 诊断文本走打印唯一出口（与原先直接打印类型串逐次相同，探针 6） */
        const char *dname=dtn?dtn:"?";
        cx_errorf("L%d: error: incompatible integer to pointer conversion initializing '%s' with an expression of type '%s'\n",
            line,dname,type_to_string(t)); /* TRV-TY-EXEMPT: intptr-diag int→ptr 转换诊断打印 C4 */
        free(dtn); }
}
static Node* parse_decl(void){
    /* 声明: type name[=init], name[=init], ... ; */
    if(at("typedef")){
        /* 块作用域 typedef（C11 6.7.8p4）：与顶层同一套声明符文法（M2-3a B1）——函数指针
         * typedef int (*F)(int);、函数类型 typedef int F(int);（别名登记 TY_FUNC）、数组别名
         * typedef int A[3];、多声明符 typedef int *P, (*FP)(void);。别名进统一表（SK_TYPEDEF）。
         * 出错返回毒化节点：错误已报，记号停在出错处，由语句层同步。 */
        Type *tadt=NULL, *tldt=NULL;      /* 说明符的语义类型 / 布局类型 */
        int td_nstars=0;
        char *real;
        take();
        char ltbase[256];                 /* 吸收星号之前的说明符串：其余声明符的基类型 */
        real=parse_type_adt(&tadt,&tldt,&td_nstars,ltbase);
        Type *ltbase_adt=type_peel_ptr(tadt,td_nstars);
        Type *ltbase_ldt=type_peel_ptr(tldt,td_nstars);
        int ltb_first=1;
        for(;;){
            DclInfo ltdi;
            Type *db=ltb_first?tadt:ltbase_adt, *db_l=ltb_first?tldt:ltbase_ldt;
            if(!decl_parse_dcl(db,db_l,0,0,&ltdi)) return nnew(N_ERR);
            if(!strcmp(ltb_first?real:ltbase,"auto")){
                cx_errorf("L%d: error: 'auto' cannot be used in a typedef\n",cur_line());
            }
            ltypedef_add(ltdi.name,ltdi.fty?ltdi.fty:ltdi.type,ltdi.ltype);
            if(!accept(",")){
                if(!SYM.DECL_KEEP_SEMI) expect(";");
                return nnew(N_BLOCK);
            }
            ltb_first=0;
        }
    }
    Type *ty_adt=NULL;                    /* 说明符的语义类型（M2-3a B1） */
    Type *ty_ldt=NULL;                    /* 说明符的布局类型（M2-3b C1）：声明符文法打印类型串用 */
    int ty_nstars=0;                      /* 类型名之后吸收的星号个数（首声明符的 '*' 已并入 ty） */
    char base[256];
    char*ty=parse_type_adt(&ty_adt,&ty_ldt,&ty_nstars,base);
    if(!*ty){                                   /* S4：类型串为空 = 此处已报错 */
        while(!at(";")&&!atk(TK_EOF)){
            LEX.IPOS++;
        }
        return nnew(N_BLOCK);
    }
    if(at(";")&&SYM.LAST_TYPE_TAGGED&&!ty_has_ptr(ty_adt)&&!(ty_adt&&type_kind(ty_adt)==TY_ARRAY)){   /* M3-3b B4-a：语义判定（原：类型串不含 '*' 与 '['） */
        /* 块内纯类型声明（无声明符）：struct S; / struct S { … }; / union U { … }; /
         * enum E { … };——只声明标签（与枚举常量），不产生语句。此前被当成缺声明符报错
         * （改动前基准即如此；三列差分同源探针挖出）。 */
        if(!SYM.DECL_KEEP_SEMI) take();
        return nnew(N_BLOCK);
    }
    int is_static=SYM.LAST_TYPE_STATIC;
    int is_volatile=SYM.LAST_TYPE_VOLATILE;
    int dalign=SYM.LAST_TYPE_ALIGN;          /* C11 _Alignas：局部 static 生效；其余见下 */
    int dis_auto=is_auto_t(ty_adt);     /* C23 auto：逐声明符用初始化式推导；C3 语义判定 */
    char*auto_first=NULL;                /* 首个声明符的推导结果：同一声明须一致 */
    Type*auto_first_adt=NULL;            /* C3：推导一致性按 adt（type_same），串留诊断 */
    int dconstexpr=SYM.LAST_TYPE_CONSTEXPR;  /* C23 constexpr：初始化式必须是常量表达式 */
    /* base = ty 去掉类型名之后吸收的那几个 '*'：后续声明符各自的星号独立叠加
     * （int *a, *b 的 b 也是 int*；若叠加则会错成 int**）。别名自带的星号留在 base 里
     * （typedef char *strp; strp a, b; 的 b 也是 strp——此前被剥成 char）。
     * base_adt0 = 对应的语义类型（M2-3a B1）。 */
    Type *base_adt0=type_peel_ptr(ty_adt,ty_nstars);
    Type *base_ldt0=type_peel_ptr(ty_ldt,ty_nstars);   /* 对应的布局类型 */
    Node*n=nnew(N_DECL);
    n->dx->is_static=is_static;
    n->dx->dnames=malloc(sizeof(char*)*64);
    n->dx->dtypes=malloc(sizeof(char*)*64);
    n->dx->dtypes_adt=malloc(sizeof(Type*)*64);
    n->dx->dinit =malloc(sizeof(Node*)*64);
    do{
next_declarator:                    /* DEF-DECL-MIX-01：混写的函数声明符之后，继续解析下一个声明符 */
        char*dty=NULL, *name=NULL;
        int had_empty=0, adt_ok=0, nst=0, ndim=0;
        Type *dadt=NULL;                     /* 声明符的语义类型（函数指针带签名）；没有就是 NULL */
        Type *base_adt=n->dx->ndecls==0?ty_adt:base_adt0;
        char buf[256];
        /* 说明符是函数类型别名时不交给简单声明符解析器：它认不出「函数的数组」是非法类型
           （typedef int F(int); F a[2]; 曾被静默收成数组），交给下面的文法报错。 */
        if(CX.types && base_adt && type_kind(base_adt)!=TY_FUNC)
            adt_ok=parse_decl_simple_adt(base_adt,&dty,&name,&had_empty,&dadt);
        if(!adt_ok){
        /* 首声明符的星号已在 parse_type 并入 ty；后续声明符从 base 起步。语义类型同步按构造给出
           （M2-3b C1-2）：星号、数组维度依次套在说明符类型上，登记处不再从布局串反推。 */
        dadt=n->dx->ndecls==0?ty_adt:base_adt0;
        if(n->dx->ndecls==0) dty=ty;
        else {
            /* 坑实录（ASAN stack-use-after-scope 抓获）：base 是本函数栈缓冲，
               裸存进 AST（n->dtypes）返回即悬垂——多声明符局部（int i, dp, j;
               的 dp/j）后来读 ty 时踩栈残留，症状随负载漂移（『address of
               register-allocated local』随机假错，batch_musl 间歇红）。
               修复 = strdup；首声明符 ty 已是 parse_type 的堆串无需处理。 */
            dty=strdup(base);
            while(at("*")){ take(); nst++;
                snprintf(buf,sizeof(buf),"%s*",dty);
                dty=strdup(buf);
                if(dadt) dadt=type_ptr(CX.types,dadt,0);
            }
            while(accept_qual()){ }       /* int a, * restrict b; */
        }
        /* 括号嵌套 / 函数后缀 / 函数类型别名的声明符（M2-3a B1）：递归下降文法 decl_parse_dcl。
           之后与简单声明符走同一段收尾（初始化式、auto / constexpr、登记、_Alignas），',' 之后可以接着声明
           别的名字。此前这里是字面匹配 ( * 名 ) 之后直接 return：签名丢弃、类型记 "int*"。 */
        int via_gram=0;
        if(at_complex_declarator()||(base_adt&&type_kind(base_adt)==TY_FUNC&&!fn_alias_direct())){
            DclInfo di;
            Type *gb=base_adt, *gl=n->dx->ndecls==0?ty_ldt:base_ldt0;
            int gk;
            for(gk=0;gk<nst;gk++){ if(gb) gb=type_ptr(CX.types,gb,0); if(gl) gl=type_ptr(CX.types,gl,0); }
            if(!decl_parse_dcl(gb,gl,0,0,&di)) return nnew(N_ERR);
            if(di.fty){
                cx_errorf("L%d: error: '%s' is declared as a function type; declare a pointer (*name) or use a typedef\n",
                          cur_line(),di.name?di.name:"?");
                return nnew(N_ERR);
            }
            name=(char*)di.name; dty=di.lty;
            dadt=di.type;                        /* 空首维的回填见下（只换最外层的长度） */
            via_gram=1;
        }
        if(!via_gram){
        name=take_name(cur_line());
        if(at("(")){                       /* 块内函数原型：extern T f(...); */
            int dp=0;
            do{ if(at("("))dp++; else if(at(")"))dp--;
                else if(atk(TK_EOF)) break;
                take(); }while(dp>0);
            /* DEF-DECL-MIX-01：同一声明里混写的函数声明符（int *p, f(void);）。
               块内原型不登记（与既有单条块内原型同口径——调用按名字直发），**不降级成错误**；
               已解析的对象声明符必须保留：此前这里无条 return，把它们静默丢掉了
               （`int a, f(void);` 之后用 a 报 undeclared——明拒还能看见，静默丢声明更坏）。 */
            if(n->dx->ndecls>0) declmix_partial++;      /* 混写的降级计数（不是错误） */
            if(at(",")){ take(); goto next_declarator; }
            if(!SYM.DECL_KEEP_SEMI) expect(";");
            if(n->dx->ndecls==0) return nnew(N_BLOCK);  /* 纯原型：不产生语句 */
            return n;
        }
        /* 数组维度并入类型: int a[100] -> "int[100]"；语义类型同序外套（dims_fold） */
        had_empty=0;
        Dims dd; dims_init(&dd);
        for(;;){
            if(at("[")) ndim++;
            /* 声明符之后的属性可夹在维度之间：int x [[maybe_unused]]; int y[3] [[attr]] [4] */
            if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }
            if(!at("[")) break;
            take(); char cnt[32]=""; 
            if(!at("]")) array_dim_text(cnt,sizeof(cnt)); else had_empty=1;  /* [] 空维度 */
            expect("]");
            if(!strcmp(cnt,"0")){ if(!had_empty){ cx_errorf(  /* 0.1.1c F8e */
                "zero-size array\n"); } }
            dims_push(&dd,*cnt?(long long)atoi(cnt):-1);
            snprintf(buf,sizeof(buf),"%s[%s]",dty,cnt);
            dty=strdup(buf);                 /* 按实际长度分配（此前 malloc(256)） */
        }
        if(dadt&&dd.n) dadt=dims_fold(dadt,dd.v,dd.n);
        dims_free(&dd);
        }
        }
        /* 首声明符名字后面既没有星号也没有维度（int x; / F f;）：说明符的类型就是它的类型——三条路
           （简单声明符解析器 / 文法 / 旧循环）都从说明符的语义类型起步，别名是函数指针时签名由此保住。 */
        { Type *ibad=incomplete_agg(dadt);              /* 对象类型必须完整（C11 6.7p7）；按语义类型判（M3-3b B3-a） */
          if(ibad){
            char *ib=ty_print(ibad);
            cx_errorf("L%d: error: variable '%s' has incomplete type '%s'\n",cur_line(),name?name:"?",ib?ib:"?"); free(ib);
          } }
        Node*init=NULL;
        if(accept("=")){ SYM.INIT_TY_ADT=dadt; init=parse_initval(); SYM.INIT_TY_ADT=NULL; }
        if(init) init=unwrap_char_str(init,dadt?type_is_char_array(dadt)      /* char s[] = {"abc"} */
                     :spec_is_char_array(n->dx->ndecls==0?ty_adt:base_adt0,
                                         n->dx->ndecls==0?ty_nstars:nst,ndim));
        ptr_init_check(dadt,init,cur_line());
        if(dis_auto){
            /* C23 10.37：auto 的类型 = 初始化式的类型（去掉顶层限定；数组/函数类型不可）。
             * 每个声明符各自推导：`auto a = 1, b = &a;`。 */
            int aln=cur_line();
            if(!init){
                cx_errorf("L%d: error: 'auto' requires an initializer\n",aln); break;
            }
            if(init->k==N_INITLIST){
                cx_errorf("L%d: error: cannot deduce 'auto' from a braced initializer list\n",aln);
            }
            Type*it=expr_type_adt(init);
            if(!it){
                cx_errorf("L%d: error: cannot deduce the type of initializer for 'auto' '%s'\n",
                        aln,name?name:"?"); it=type_basic(CX.types,TY_INT);
            }
            if(type_kind(it)==TY_ARRAY) it=type_ptr(CX.types,type_base(it),0);   /* 数组→指针 */
            else if(type_kind(it)==TY_FUNC) it=type_ptr(CX.types,it,0);          /* 函数→指针 */
            if(type_kind(it)==TY_ARRAY||type_kind(it)==TY_FUNC){
                cx_errorf("L%d: error: 'auto' '%s' deduced as %s type, which is not allowed\n",
                        aln,name?name:"?",type_kind(it)==TY_ARRAY?"array":"function");
            }
            { Type*ut=type_kind(it)<TY_PTR?type_basic(CX.types,type_kind(it)):it;   /* 基本类型去顶层限定 */
              char*ds=ty_print(ut);
              if(!ds){
                  cx_errorf("L%d: error: unsupported deduced type for 'auto' '%s'\n",aln,name?name:"?"); dty=strdup("int");
              }
              else { dty=strdup(ds); free(ds); }
              dadt=ut; }                        /* auto 的语义类型 = 推导出的类型 */
            if(auto_first_adt&&!type_same(auto_first_adt,dadt)){
                cx_errorf("L%d: error: 'auto' deduced as '%s' in one declarator and as '%s' in another\n",
                        aln,auto_first,dty);
            }
            if(!auto_first){ auto_first=dty; auto_first_adt=dadt; }
        }
        if(dconstexpr){
            /* C23 constexpr 对象：初始化式必须是整型/地址常量表达式（浮点常量本编译器不支持） */
            int cln=cur_line();
            if(!init){
                cx_errorf("L%d: error: constexpr variable '%s' requires an initializer\n",
                        cln,name?name:"?"); break;
            }
            if(init->k!=N_STR&&init->k!=N_INITLIST){
                tri_wide cv=0;
                if(!const_eval(init,&cv)&&!(init->k==N_UN&&!strcmp(init->s,"&"))){
                    cx_errorf("L%d: error: constexpr variable '%s' must be initialized by a"
                            " constant expression\n",cln,name?name:"?");
                }
                if(init->k!=N_UN) cexpr_add(name,cv);   /* 地址常量不进值表 */
            } else if(init->k==N_INITLIST){
                cx_errorf("L%d: error: constexpr variable '%s' of aggregate type is not yet supported\n",
                        cln,name?name:"?");
            }
        }
        if(had_empty){
            /* 空第一维：C 语义由初始化器推断（本地 char s[]="abc" 面）。回填后的语义类型 = 把最外层的
               不完整数组换成推断出的元素个数 */
            int n=0;
            if(init&&init->k==N_STR) n=init->slen;      /* slen 含结尾 NUL（词法层口径）；此前多算一个元素，sizeof 偏大（M2-3a B3） */
            else if(init&&init->k==N_INITLIST) n=init->lx->nitems;
            if(n<=0){ fprintf(stderr,"UNSUPPORTED: 本地空数组需带初始化器\n"); exit(2); }
            if(dadt&&type_kind(dadt)==TY_ARRAY&&type_array_len(dadt)<0)
                dadt=type_array(CX.types,type_base(dadt),n,0);
            char tmp[256]; snprintf(tmp,sizeof(tmp),"%s",dty);
            char *br=strchr(tmp,'['), *cl=br?strchr(br,']'):NULL;
            char buf2[320];
            if(br&&cl){ *br=0; snprintf(buf2,sizeof(buf2),"%s[%d]%s",tmp,n,cl+1); }
            else snprintf(buf2,sizeof(buf2),"%s[%d]",tmp,n);
            dty=strdup(buf2);
        }
        n->dx->dnames[n->dx->ndecls]=name;
        n->dx->dtypes[n->dx->ndecls]=dadt?ty_print(dadt):strdup(dty);   /* C2-f：ADT 打印取代串规范化 */
        /* 拆成独立语句：同一表达式里先写 n->dtypes 再把它作为 call 实参，
         * 在自举 stage1 上曾出现实参读到 NULL（ADT 丢失）；显式分步稳定。 */
        {
            Type *cadt=dadt;                /* 声明处按构造给出的语义类型（函数指针带签名）；空 = 给不出 */
            atomic_array_check(cadt,(int)n->numw,name);   /* M6：C11 原子数组禁 */
            if(is_volatile&&cadt) cadt=type_apply_volatile(cadt);
            n->dx->dtypes_adt[n->dx->ndecls]=cadt;
        }
        ptype_push(n->dx->dnames[n->dx->ndecls],
                   n->dx->dtypes_adt?n->dx->dtypes_adt[n->dx->ndecls]:NULL);   /* 解析期可见（语义类型随名） */
        if(dalign){
            /* C11 _Alignas 局部对象：降对齐即报；局部 static 提升为全局后按对齐落址；
             * 非 static 局部依赖运行期栈重对齐——未实现，诚实拒绝（绝不静默忽略：
             * 被忽略的 _Alignas 会让对齐假设在运行期才崩）。 */
            int dln=cur_line();
            (void)align_effective(name,dalign,ty_align_of(n->dx->dtypes_adt[n->dx->ndecls]),dln);   /* C3：语义对齐 */
            if(is_static){ alnd_add(n,n->dx->ndecls,dalign); algn_add(name); }
            else {
                cx_errorf("L%d: error: _Alignas(%d) on non-static local '%s' is not yet supported"
                        " (stack realignment; use a static or file-scope object)\n",
                        dln,dalign,n->dx->dnames[n->dx->ndecls]);
            }
        }
        n->dx->dinit [n->dx->ndecls]=init;
        n->dx->ndecls++;
    } while(accept(","));
    decl_fit(n);
    if(!SYM.DECL_KEEP_SEMI) expect(";");
    return n;
}
static int is_decl_start(void);
/* P3：VLA 声明走独立入口，parse_decl 保持 P2 原样（自举 stage1 对
 * parse_decl 帧/寄存器形状极敏感，原地加局部变量会触发误编译）。 */
static int is_vla_decl_ahead(void){
    if(!is_decl_start()) return 0;
    int q=LEX.IPOS;
    for(;;q++){
        Token*tq=tok_at(q);
        const char*s=tq->s;
        if(tq->kind==TK_EOF) break;
        if(!s||!strcmp(s,";")||!strcmp(s,"=")||!strcmp(s,",")
           ||!strcmp(s,")")||!strcmp(s,"{")) break;
        if(!strcmp(s,"[")&&tok_at(q+1)->s&&!strcmp(tok_at(q+1)->s,"[")){
            /* C23 属性 [[…]] 不是数组维度（2026-12-05）：扫到配对的 ]]，不计运行期维度——
               否则 `int x [[maybe_unused]];` 被当成 VLA，进 parse_vla_decl 后在 '[' 上炸 */
            int ad=0;
            for(;; q++){
                Token*tq2=tok_at(q);
                if(tq2->kind==TK_EOF) break;
                const char*t=tq2->s;
                if(t&&!strcmp(t,"[")) ad++;
                else if(t&&!strcmp(t,"]")){ ad--; if(ad==0) break; }
            }
            q++;
            continue;
        }
        if(!strcmp(s,"[")){
            /* 扫到配对的 ]：维度里出现标识符（sizeof 亦然）即运行期维度。
             * 2026-12-05：旧判定只看 `[` 后第一个 token 是否数字——`int v[2 * n]`
             * 被当成定长数组，随后在 parse_decl 里报 expect ']'（诚实但错拒）。 */
            /* W4.1d A-2（enum-VLA）：整个维度恰好是一个「当前可见的枚举常量」→ 整数常量表达式（C11 6.6p6），
               定长数组、不算运行期维度；其余带标识符的维度（N+1、被同名变量遮蔽、混有变量、sizeof）照旧走 VLA。
               what-if：6/6 目标翻 HIRFN=1、易 2 个单元产物（diffid 基线迁移笔）；红锁 tests/hir_enum_vla.py。 */
            int depth=0, runtime=0, nid=0, nother=0; const char*only=NULL;
            for(q++;;q++){
                Token*tq2=tok_at(q);
                if(tq2->kind==TK_EOF) break;
                const char*t=tq2->s;
                if(!t){ nother++; continue; }
                if(!strcmp(t,"[")||!strcmp(t,"(")) depth++;
                else if(!strcmp(t,"]")){ if(depth==0) break; depth--; }
                else if(!strcmp(t,")")) depth--;
                else if(tq2->kind==TK_KW&&!strcmp(t,"sizeof")) runtime=1;
                else if(tq2->kind==TK_ID){ nid++; only=t; }
                else nother++;
            }
            if(nid&&!runtime&&nother==0&&depth==0&&is_enum_const_visible(only)) runtime=0;
            else if(nid) runtime=1;
            if(runtime) return 1;
        }
    }
    return 0;
}
static Node* parse_vla_decl(void){
    Type *vadt=NULL;                    /* 说明符的语义类型（类型名之后的星号已并入） */
    char*base=parse_type_adt(&vadt,NULL,NULL,NULL);
    Node*n=nnew(N_DECL);
    /* 本入口固定只声明一个声明符（ndecls=1）：数组按 1 槽分配（2026-12-05 省堆；
       原按 64 槽，每条 VLA 声明多占 3.1K tryte）。 */
    n->dx->dnames=malloc(sizeof(char*));
    n->dx->dtypes=malloc(sizeof(char*));
    n->dx->dtypes_adt=malloc(sizeof(Type*));
    n->dx->dinit=calloc(1,sizeof(Node*));
    n->dx->dvla_dims=malloc(sizeof(Node**));
    n->dx->dvla_ndims=calloc(1,sizeof(int));
    char*name=take_name(cur_line());
    Node**dims=NULL; int nd=0;
    while(at("[")){
        take();
        if(at("]")){ fprintf(stderr,"UNSUPPORTED: empty VLA dimension\n"); exit(2); }
        Node*d=parse_expr(); expect("]");
        if((d->k==N_NUM&&d->numw<=0)
           ||(d->k==N_UN&&d->e&&d->e->k==N_NUM&&d->numw<=0)){
            fprintf(stderr,"UNSUPPORTED: VLA dimension must be positive\n"); exit(2);
        }
        dims=realloc(dims,sizeof(Node*)*(size_t)(nd+1)); dims[nd++]=d;
    }
    char buf[256]; snprintf(buf,sizeof(buf),"%s*",base);
    n->dx->dnames[0]=name; n->dx->dtypes[0]=vadt?ty_print(vadt):strdup(buf);   /* C2-f：ADT 打印取代串规范化 */
    { Type*bt=vadt;                    /* 语义类型按构造给出（M2-3b C1-2）：每一维都是运行期维度 */
      for(int d=nd-1;d>=0&&bt;d--) bt=type_array(CX.types,bt,-1,1);
      n->dx->dtypes_adt[0]=bt; }
    n->dx->dvla_dims[0]=dims; n->dx->dvla_ndims[0]=nd; n->dx->ndecls=1;
    if(accept("=")){ fprintf(stderr,"UNSUPPORTED: VLA initializer\n"); exit(2); }
    expect(";");
    return n;
}
/* for(init;...) 的声明：分号属于 for 语法，声明本身不吃 */
static Node* parse_decl_nosemi(void){
    SYM.DECL_KEEP_SEMI=1; Node*n=parse_decl(); SYM.DECL_KEEP_SEMI=0;
    return n;
}
static int is_decl_start(void){
    Token*t=cur();
    if(t->kind==TK_ID && typedef_find(t->s)) return 1;   /* typedef 别名 */
    if(t->kind==TK_KW){
        /* 坑实录：类型清单共三处硬编码（is_kw / parse_type accept 链 /
           本表）——新类型三处都要补，漏一处即 parse_primary: bad 报错 */
        static const char*dt[]={"int","char","void","unsigned","signed","struct","union","va_list","const","extern","__tint2","__tint","__tbool",
            "static","inline","register","long","short","enum","__attribute__","volatile","_Complex","double","float",
            "typedef",                     /* 块作用域 typedef（2026-12-05） */
            "bool","_Bool",               /* C99 _Bool / C23 bool：此前 bool 是宏，走不到这里 */
            "typeof","typeof_unqual",       /* C11 / C23（2026-12-05）*/
            "__typeof","__typeof__",         /* GNU 拼写 */
            "_Noreturn","_Atomic",           /* C11 */
            "_Alignas",                    /* C11：_Alignas(N) 出现在声明说明符首位 */
            "constexpr",                   /* C23 */
            "auto",                        /* C23 类型推断 auto x = init; */
            "_Thread_local",               /* C11 */
            "_BitInt",                     /* C23 */
            NULL};
        for(int i=0;dt[i];i++) if(!strcmp(t->s,dt[i])){
            /* struct X; 与 struct X f() 区分：先看后面 */
            return 1;
        }
    }
    return 0;
}

static Node* parse_stmt(void){
    if(++SYM.PDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"statement nesting too deep (>%d)\n",AST_DEPTH_MAX); exit(1); }
    Node*n=parse_stmt_r(); SYM.PDEPTH--; return n;
}
/* 单语句体（if/else/while/do/for 的体）：C 法——声明不是语句，标签语句的
 * "后继语句"在块内是兄弟节点。两者出现在单语句位时此前被静默接受：
 *   if (c) int x;      → x 泄漏到外层块（tri-tcc 拒绝，本编译器编过）
 *   while (c) lab: x;  → 体=空标签，x 变无条件语句（静默错编）
 * 2026-12-05：诚实拒绝。 */
static Node* parse_body_stmt(void){
    int ln=cur_line();
    Node*n=parse_stmt();
    if(n->k==N_DECL){
        cx_errorf("L%d: declaration is not a statement（声明须置于块中）\n",ln); }
    if(n->k==N_LABEL){
        cx_errorf("L%d: label is not allowed as a single-statement body（标签语句须置于块中）\n",ln); }
    return n;
}
static Node* parse_expr_r(void);
/* 逗号表达式（M2-3a B3）：expression = 赋值表达式 (',' 赋值表达式)*，左结合。节点用 N_BIN、算子
 * ","：左操作数求值后丢弃，值与类型取右操作数。表达式语句与 for 的 init / step 段照旧走 ->els 链。 */
static Node* parse_comma_expr(void){
    Node*n=parse_expr();
    while(at(",")){
        take(); Node*x=nnew(N_BIN); x->s=","; x->l=n; x->r=parse_expr(); n=x;
    }
    return n;
}
static Node* parse_expr(void){
    if(++SYM.EDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"expression nesting too deep (>%d)\n",AST_DEPTH_MAX); exit(1); }
    Node*n=parse_expr_r(); SYM.EDEPTH--; return n;
}
static Node* parse_stmt_r(void){  /* F8f 包装式：体在此，帽在包装 */
    /* C23 属性出现在语句首：[[maybe_unused]] int x; / [[fallthrough]]; */
    if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")) skip_attr();
    /* C11 _Static_assert（块作用域，2026-12-05）：不生成代码——消费并求值后返回空语句 */
    if(at("_Static_assert")){ int ln=cur_line(); take(); parse_static_assert(ln); return nnew(N_EXPR); }
    /* C 标签语句 name:（musl strlcpy 的 finish: 惯用法）——
       TK_ID + ":" 且非 case/default 形态 */
    if(atk(TK_ID)&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,":")
       &&strcmp(cur()->s,"case")&&strcmp(cur()->s,"default")){
        Node*n=nnew(N_LABEL); n->s=strdup(cur()->s);
        take(); take();                       /* name : */
        return n;
    }
    if(at("{")) return parse_block();
    if(accept("if")){
        expect("("); Node*n=nnew(N_IF); n->cond=parse_comma_expr(); expect(")");
        n->then=parse_body_stmt();
        if(accept("else")) n->els=parse_body_stmt();
        return n;
    }
    if(accept("while")){
        expect("("); Node*n=nnew(N_WHILE); n->cond=parse_comma_expr(); expect(")");
        n->stmt=parse_body_stmt(); return n;
    }
    if(accept("do")){
        /* do body while(cond); —— 用 N_FOR 表示：init=NULL cond=条件
           step=NULL，stmt=体。执行顺序：体 -> 判条件（do-while 语义）。
           gen 侧对 N_FOR 是 {init; while(cond){ stmt; step;} }，
           与 do-while 不符 —— 所以专门发 N_DOWHILE。 */
        Node*n=nnew(N_DOWHILE);
        n->stmt=parse_body_stmt();
        expect("while"); expect("("); n->cond=parse_comma_expr(); expect(")"); expect(";");
        return n;
    }
    if(accept("for")){
        expect("("); Node*n=nnew(N_FOR);
        if(!at(";")){
            if(is_decl_start()){
                n->init=parse_decl_nosemi();
            } else {
                n->init=parse_assign();
                Node*ci=n->init;
                while(accept(",")){ ci->els=parse_assign(); ci=ci->els; }
            }
        }
        expect(";");
        if(!at(";")) n->cond=parse_comma_expr();
        expect(";");
        if(!at(")")){
            /* step 段支持逗号列表 i++, r++（musl 双指针惯用法）：
               首个进 n->step，其余挂 n->els 链（gen FOR 分支逐个 eval）。 */
            n->step=parse_assign();
            Node*cur=n->step;
            while(accept(",")){
                Node*nx=parse_assign();
                cur->els=nx; cur=nx;
            }
        }
        expect(")"); n->stmt=parse_body_stmt(); return n;
    }
    if(accept("switch")){
        expect("("); Node*n=nnew(N_SWITCH); n->cond=parse_comma_expr(); expect(")");
        expect("{");
        /* 扁平收集：N_CASE/N_DEFAULT/普通语句（动态——自举源码 switch >64 项） */
        int scap=64;
        n->lx->items=malloc(sizeof(Node*)*scap);
        while(!at("}")&&!atk(TK_EOF)){
            if(accept("case")){
                /* case 常量表达式:（M2-3a B3：C11 6.8.1 constant-expression = 条件表达式，解析期 const_eval。
                 * 此前只收（可带负号的）字面量，其余报「must be an integer literal」） */
                int cln=cur_line();
                tri_wide cv=0;
                if(!const_eval(parse_expr(),&cv))
                    cx_errorf("L%d: error: case label is not an integer constant expression\n",cln);
                expect(":");
                Node*c=nnew(N_CASE);
                c->numw=cv;      /* 40-trit 全精度，勿经 int 截断 */
                n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));
                n->lx->items[n->lx->nitems++]=c;
            } else if(accept("default")){
                expect(":");
                n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));
                n->lx->items[n->lx->nitems++]=nnew(N_DEFAULT);
            } else {
                n->lx->items=grow(n->lx->items,&scap,n->lx->nitems,sizeof(Node*));
                n->lx->items[n->lx->nitems++]=parse_stmt_rc();
            }
        }
        expect("}");
        return n;
    }
    if(accept("goto")){
        Node*n=nnew(N_GOTO); n->s=take_name(cur_line()); expect(";"); return n;
    }
    if(accept("return")){
        Node*n=nnew(N_RETURN);
        if(!at(";")) n->expr=parse_comma_expr();
        expect(";"); return n;
    }
    if(accept(";")) return nnew(N_BLOCK);   /* 空语句 ";"（for(...); 惯用法） */
    if(accept("break")){ expect(";"); return nnew(N_BREAK); }
    if(accept("continue")){ expect(";"); return nnew(N_CONT); }
    if(is_vla_decl_ahead()) return parse_vla_decl();
    if(is_decl_start()) return parse_decl();
    Node*n=nnew(N_EXPR); n->expr=parse_expr();
    /* 逗号表达式语句 n--, d[n]=s[n];：沿 els 链逐个求值 */
    {
        Node*cur=n->expr;
        while(accept(",")){ cur->els=parse_assign(); cur=cur->els; }
    }
    if(atk(TK_ID)&&n->expr->k==N_VAR&&!n->expr->els){
        /* `Q q = 1;` 而 Q 不是可见的类型名（典型：出了作用域的块内 typedef）——
         * 此前报 "expect ';' got 'q'"，指向错误的位置。C 里"标识符 标识符"不可能是
         * 表达式语句，所以这里一定是把未知类型名当了表达式。 */
        cx_errorf("L%d: error: unknown type name '%s' (not a typedef name visible here;\n"
                "  block-scope typedefs are not visible outside their block)\n",cur_line(),n->expr->s);
    }
    expect(";"); return n;
}

static Type *fn_ret_adt(const char *name);
static Type *fn_param_adt_now(const char *name,int i);
static Type *call_fn_type(Node *n);       /* B4-e：调用点签名（定义在语义类型助手区） */
static Type *call_param_adt(Node *n,int i);   /* B4-e：第 i 个形参语义类型（含间接调用签名） */
static const char *fn_ret_type_now(const char *name);
static int fsem_via_fnptr(const char *name);
static int type_is_arith_scalar(Type *t);   /* B4-d：复合赋值两操作数的类型判据 */
static int type_is_float_t(Type *t){
    TypeKind k=t?type_kind(t):TY_INT;
    return k==TY_FLOAT||k==TY_DOUBLE||k==TY_LDOUBLE;
}
static const char *float_name_of(Type *t){
    TypeKind k=t?type_kind(t):TY_INT;
    return k==TY_FLOAT?"float":k==TY_LDOUBLE?"long double":"double";
}
/* tystr_is_float 已删（桥接清零批）：fsem 全部走语义类型（type_is_float_t）。 */
static Type*slot_adt(StructDef*sd,int mi);   /* 前置：匿名槽的语义类型（定义在初始化展开区） */
/* 诊断里的类型名：给了语义类型就打印它，其次取表达式的类型（M3-3b B3-a：入参由类型串换成 Type*，
 * 文本经打印唯一出口 ty_print——与原先直接打印类型串逐次相同，探针 5 S1/S10 共 1,242 次）。 */
static const char *fsem_tyname(Node *n, Type *tt, char *buf, int bsz){
    Type *t;
    if(tt){ char *s=ty_print(tt); snprintf(buf,bsz,"%s",s?s:"int"); free(s); return buf; }
    t=expr_type_adt(n);
    if(type_is_float_t(t)) return float_name_of(t);
    if(t){ char *s=type_to_string(t); snprintf(buf,bsz,"%s",s?s:"int"); free(s); return buf; } /* TRV-TY-EXEMPT: exprname-diag 表达式类型名诊断打印 C4 */
    return "int";
}
/* 整浮转换：from（表达式节点 fn 或语义类型 fty）→ to（节点 tn / 语义类型 tty）。 */
/* M6 第三刀：载体判定（fe_c 侧；与 be_cg_eval 的 type_is_complex_t 同口径按 tag；
 * 命名独立——unity 中两 static 同名会重定义） */
static int fsem_is_cx(Type*t){
    TypeStruct*sd=type_struct_info(t);
    return sd&&sd->tag&&!strcmp(sd->tag,"__trv_complex");
}
static void float_conv(int line, Node *fn, Type *fty, Node *tn, Type *tty){
    char a[40], b[40], msg[96];
    snprintf(msg,sizeof(msg),"%s -> %s",fsem_tyname(fn,fty,a,sizeof a),fsem_tyname(tn,tty,b,sizeof b));
    { Type *cxfn=expr_type_adt(fn), *cxtn=expr_type_adt(tn);
    if(fsem_is_cx(cxfn)||fsem_is_cx(cxtn))
        snprintf(msg+strlen(msg),sizeof(msg)-strlen(msg),
                 "（复数↔实数隐式转换未支持：取实部用 __real__ c 或 (double)c；实数入复数直接赋值）");
    }
    float_guard(loc_line(line),"conversion",msg,-1,NULL);                   /* TRV-TEMP-FLOAT-GUARD */
}
/* U3：窄化整数类型——eval_cast 对这些目标先做 mod 取模再返回，无法直接承载 FCVT，
 * "转换+窄化"组合留 U4。fsem 放行判据与 gen_init_at/eval_store 发射判据共用此口径。 */
static int is_narrow_int_type(Type*t){
    if(!t) return 0;
    int k=type_kind(t);
    return k==TY_CHAR||k==TY_BOOL||k==TY_TBOOL||k==TY_TINT2||k==TY_BITINT;
}
/* U3：纯标量数值整浮转换能否放行。只有一侧浮点、另一侧是整数标量，且都不是
 * 指针/数组/结构/复数时才是 FCVT 能真实发射的形态（U3 放行面）；其余（指针↔浮点、
 * 聚合体、复数分量）仍走 float_conv 拒绝，留 U4。fn/fty 描述源，tn/tty 描述目标。 */
/* ---- F1-b：转换分类的唯一判据 ----
 * 返回 HirConv 的语义子集（与 cc/hir.h 的 H_CONV_* 对齐）：
 *   CONV_ILLEGAL 不能转换（指针 / 数组 / 聚合 / 复数 / 类型未知）
 *   CONV_NONE    表示相同（同浮点性、整数之间、指针之间）
 *   CONV_I2F     整数 → 浮点
 *   CONV_F2I     浮点 → 整数，向零截断
 *   CONV_TRUTH   标量 → _Bool / __tbool（真值）
 * 合法性判定与「要发什么转换」只在这里分叉；fsem 的放行、eval_cast 的发射都调它，
 * 别处不许再写一份 type_is_float_t 的比较来判整浮转换。 */
#define CONV_ILLEGAL (-1)
#define CONV_NONE    0
#define CONV_I2F     1
#define CONV_F2I     2
#define CONV_TRUTH   3
#define CONV_C2R     4
#define CONV_R2C     5   /* M6 第三刀尾单：complex → 实数（C11 6.3.1.7：值=实部，虚部丢弃） */
static int conv_classify(Type *from, Type *to){
    if(!from||!to) return CONV_ILLEGAL;
    int fk=type_kind(from), tk=type_kind(to);
    if(fk==TY_PTR||fk==TY_ARRAY||tk==TY_PTR||tk==TY_ARRAY) return CONV_ILLEGAL;
    /* M6 第三刀尾单：complex → 实数标量（值=实部；emission=cx_c2r_fixup 原地载 re） */
    if(fsem_is_cx(from)&&type_is_float_t(to)) return CONV_C2R;
    /* M6 第三刀尾单：实数 → complex（C11 6.3.1.7：re=值，im=0；emission=store re/zero im） */
    if(type_is_float_t(from)&&fsem_is_cx(to)) return CONV_R2C;
    if(fk==TY_STRUCT||fk==TY_UNION||tk==TY_STRUCT||tk==TY_UNION) return CONV_ILLEGAL;
    if(tk==TY_BOOL||tk==TY_TBOOL) return CONV_TRUTH;
    int f=type_is_float_t(from), t=type_is_float_t(to);
    if(f==t) return CONV_NONE;
    return f?CONV_F2I:CONV_I2F;
}
static int float_conv_ok(Node *fn, Type *fty, Node *tn, Type *tty){
    Type *fs = fty ? fty : (fn?expr_type_adt(fn):NULL);
    Type *tt = tty ? tty : (tn?expr_type_adt(tn):NULL);
    int k=conv_classify(fs,tt);
        /* M6 第三刀尾单裁决：C2R/R2C 仅在显式强转位支持（eval_cast）；隐式转换位
     * （init/assign/实参/返回/三目）保持诚实拒绝——emission 未全接线，放行=静默垃圾。
     * 用户口径：取实部用 __real__ c 或 (double)c；实数入复数直接赋。 */
    if(k==CONV_C2R||k==CONV_R2C) return 0;
    if(k!=CONV_I2F&&k!=CONV_F2I&&k!=CONV_TRUTH) return 0;   /* 同浮点性/非法一律不是整浮转换 */
    /* 旧口径：整数 → _Bool 不在这里放行（由 Bool 的专门判据管），只放行浮点 → _Bool */
    if(k==CONV_TRUTH && !type_is_float_t(fs)) return 0;
    /* 复数分量是「类型视图 double、载荷整数」，不属于整浮转换（U4-b 范围） */
    return 1;
}
static void float_on(int line, const char *kind, const char *what, Type *t){
    char ex[48]; snprintf(ex,sizeof(ex)," on '%s'",float_name_of(t));
    float_guard(loc_line(line),kind,what,-1,ex);                            /* TRV-TEMP-FLOAT-GUARD */
}
static int is_float_arith_op(const char*op);   /* U2：定义在下游类型层，fsem 先行引用 */
static int is_float_cmp_op(const char*op);     /* B4-a：关系比较算子，fsem 先行引用 */
/* B4-b：浮点真值/比较是否真实支持——opt=NULL 裸真值（单操作数浮点），
 * opt 非 NULL 关系比较（两侧至少一个浮点）。复数/指针/数组一律不支持。 */
static int float_truth_ok(const char*opt,Type*lt,Type*rt);
/* B4-e：&&/|| 的操作数只需是标量真值（C 6.5.14「each of the operands shall have
 * scalar type」）：浮点标量走 emit_ftruth（FEQ(a,+0.0)，-0.0 为假），整数 / 指针 /
 * 数组（求值为首地址）走 SLTU(x != 0)。复数载体（P5，结构体表示）与聚合体不在内。 */
static int truth_scalar_ok(Type *t){
    if(!t) return 1;                        /* 类型未知：按整数口径，行为与放行前一致 */
    int k=type_kind(t);
    return k!=TY_STRUCT&&k!=TY_UNION;
}
static int fsem(Node *n, int line);
/* 初始化式对目标语义类型 tadt 的整浮转换检查。标量：初始化表达式（或单元素花括号）；数组：逐元素
 * 按元素类型；结构体/联合体：花括号项数不超过成员数、成员全是标量时逐成员对照，其余（嵌套聚合、
 * 花括号省略）只走查表达式。M3-3b B3-a：数组 / 聚合体判定按 Type*（原类型串形参退役）。 */
static void fsem_init(Node *init, Type *tadt, int line){
    int tf=type_is_float_t(tadt), n, i, flat=1;
    StructDef *sd;
    if(!init||init->k==N_STR) return;
    if(init->k!=N_INITLIST){
        int ef=fsem(init,line);
        /* U3/B4-c：纯标量初始化整浮转换放行（如 int a=1.0）。ef 是 fsem 的
         * 放行协议值（浮点放行分支恒 0），不是类型——类型判据必须用
         * expr_type_adt：B4-c 放开 N_UN 一元负后 `double b=-a` 的 ef=0 而
         * init.adt=double，按 ef!=tf 会误判成 i2f（L2 double->double 实证）。 */
        Type*iat=expr_type_adt(init);
        int eft=iat?type_is_float_t(iat):(ef>0?1:0);
        if(ef>=0&&eft!=tf && !float_conv_ok(init,NULL,NULL,tadt))
            float_conv(line, init,NULL,NULL,tadt);
        return;
    }
    n=init->lx->nitems;
    if(tadt&&type_kind(tadt)==TY_ARRAY){
        for(i=0;i<n;i++) fsem_init(init->lx->items[i],type_base(tadt),line);
        return;
    }
    sd=struct_of(tadt);
    if(sd&&!strcmp(sd->name,"__trv_complex")){   /* P5：{1, 2} 以整数初值写 re/im 是既有用法，豁免 */
        for(i=0;i<n;i++) (void)fsem(init->lx->items[i],line);
        return;
    }
    if(sd){
        for(i=0;i<sd->nm;i++){
            Type *mat=slot_adt(sd,i);
            if(sd->m[i].anon||(mat&&type_kind(mat)==TY_ARRAY)||struct_of(mat)) flat=0;   /* C2-b */
        }
        if(flat&&n<=sd->nm){
            for(i=0;i<n;i++) fsem_init(init->lx->items[i],sd->m[i].adt,line);
            return;
        }
    } else if(n==1){
        fsem_init(init->lx->items[0],tadt,line);
        return;
    }
    for(i=0;i<n;i++) (void)fsem(init->lx->items[i],line);
}
static int fsem_call(Node *n, int line){
    int i;
    if(n->numw>0) line=(int)n->numw;
    if(n->e||fsem_via_fnptr(n->s)){      /* 经函数指针：签名能从调用点类型取到就按直接调用的同一判据检查 */
        Type *ft=call_fn_type(n);
        (void)fsem(n->e,line);
        for(i=0;i<n->cx->nargs;i++){
            Node *arg=n->cx->args[i];
            int af=fsem(arg,line);
            Type *pa=ft?call_param_adt(n,i):NULL;
            if(ft&&pa){
                /* B4-e：签名已知——标量整浮转换与直接调用同一条判据（代码生成
                 * eval_call 慢路径按同一入口转换）。 */
                if(af>=0&&af!=type_is_float_t(pa)
                   && !(type_kind(pa)==TY_BOOL)
                   && !float_conv_ok(arg,NULL,NULL,pa))
                    float_conv(line,arg,NULL,NULL,pa);
            } else if(!ft&&af>0){
                /* 签名缺失：保留 ABI 守卫（C 要求原型一致，无法判定形参载体）。 */
                float_guard(loc_line(line),"argument","indirect call",-1," (function-pointer signatures are not modelled)");   /* TRV-TEMP-FLOAT-GUARD */
            }
            /* ft 已知但 pa=NULL：变参多出的实参，按 8-tryte 载体传递（与直接调用同口径） */
        }
        return ft?type_is_float_t(type_ret(ft)):0;
    }
    for(i=0;i<n->cx->nargs;i++){
        Node *arg=n->cx->args[i];
        int af=fsem(arg,line);
        Type *pa=call_param_adt(n,i);
        /* DEF-F2BOOL-CAST-01：浮点实参 → _Bool 形参是可行真值转换（emit_ftruth），
         * 不属被拦截的数值整浮转换；复数分量仍拒。
         * B4-e：标量整浮实参转换放行（eval_call 慢路径发射 FCVT）。 */
        if(pa&&af>=0&&af!=type_is_float_t(pa)
           && !(type_kind(pa)==TY_BOOL)
           && !float_conv_ok(arg,NULL,NULL,pa))
            float_conv(line,arg,NULL,NULL,pa);
    }
    { Type *ra=fn_ret_adt(n->s); return ra?type_is_float_t(ra):0; }
}
/* 表达式的浮点性：1 = 浮点值，0 = 非浮点，-1 = P5 复数分量（豁免）。line 是所在语句的首行；
 * 赋值与调用自带源行（n->numw）、自增自带 n->slen，诊断尽量指向准确的那一行。 */
static int fsem(Node *n, int line){
    Type *lt,*rt; int f,g,k; const char *op;
    if(!n) return 0;
    switch(n->k){
    case N_NUM: return (n->s&&!strcmp(n->s,TRV_FLT_MARK))?1:0;    /* U1-1：浮点字面量返回浮点性；整型返回 0 */
    case N_STR: case N_SIZEOF: case N_ERR: return 0;    /* sizeof 的操作数不求值；毒化表达式不报 */
    case N_VAR: return type_is_float_t(expr_type_adt(n));
    case N_INDEX:
        if(fsem(n->r,line)>0) float_on(line,"truth","array subscript",expr_type_adt(n->r));
        (void)fsem(n->l,line);
        return type_is_float_t(expr_type_adt(n));
    case N_MEMBER:
        (void)fsem(n->l,line);
        return type_is_float_t(expr_type_adt(n));
    case N_DEREF: (void)fsem(n->e,line); return type_is_float_t(expr_type_adt(n));
    case N_ADDR: (void)fsem(n->e,line); return 0;
    case N_UN:
        f=fsem(n->e,line);
        /* B4-c: `!`（emit_ftruth FEQ）与一元负 `-`（emit_fneg_raw 符号 trit
         * 翻转）按已接通能力放行；复数分量（视图 double、载荷整数）仍拒；
         * `~` 对浮点是 C 约束违规，永久拒。 */
        int float_neg_ok = !strcmp(n->s,"-")
            && float_truth_ok(NULL,expr_type_adt(n->e),NULL);
        if(f>0 && !((!strcmp(n->s,"!")||!strcmp(n->s,"-"))
                    && float_truth_ok(NULL,expr_type_adt(n->e),NULL))
                && !float_neg_ok)
            float_on(line, !strcmp(n->s,"-")?"negation":!strcmp(n->s,"!")?"truth":"operation", n->s,
                     expr_type_adt(n->e));
        /* B4-e（DEF-FNEG-CONTEXT-01）：一元负的结果仍是浮点值（C 6.5.3.3；expr_type_calc
         * 自 B4-c 起已按此标注）。此前恒返回 0，外层赋值/二元操作数/return 把 -a 当整数，
         * `x=-a` 误报 double -> double、`b+(-a)` 误报 arithmetic。float_neg_ok 已含
         * 「操作数是浮点标量且非复数分量」三条判据；`!` 与 `~` 仍返回 0。 */
        return float_neg_ok;
    case N_BIN:
        if(!strcmp(n->s,",")) return fsem(n->r,line);   /* 逗号表达式：浮点性只看右操作数（左操作数的值丢弃） */
        f=fsem(n->l,line); g=fsem(n->r,line);
        if(!(f>0||g>0)) return 0;
        lt=expr_type_adt(n->l); rt=expr_type_adt(n->r);
        k=type_kind(lt); if((k==TY_PTR||k==TY_ARRAY)&&g<=0) return 0;      /* 指针 ± 整数 */
        k=type_kind(rt); if((k==TY_PTR||k==TY_ARRAY)&&f<=0) return 0;
        op=n->s;
        /* U2 放行判据：同类型浮点四则已由 B3 F 后端真实发射，不再一律 float_on。
         * 比较 / 真值 / 混合类型 / 一元负 / 整浮转换仍拦（U3/U4）。这个布尔量是
         * N_BIN 块内唯一放行开关，红锁靠它定位契约是否被无声回退。 */
        int float_arith_ok = (f>0 && g>0 && lt && rt
                              && type_is_float_t(lt) && type_is_float_t(rt)
                              && is_float_arith_op(op));
        /* U3 混合算术放行：一侧浮点、另一侧整数标量，op ∈ 四则；结果按浮点计。
         * 比较 / 真值（< > == != && ||）不放行，仍走下方 float_on（U4）。 */
        int mixed_arith_ok = (lt && rt && is_float_arith_op(op)
                              && ((type_is_float_t(lt)&&!type_is_float_t(rt)
                                   && type_kind(rt)!=TY_PTR&&type_kind(rt)!=TY_ARRAY)
                               || (type_is_float_t(rt)&&!type_is_float_t(lt)
                                   && type_kind(lt)!=TY_PTR&&type_kind(lt)!=TY_ARRAY)));
        if(float_arith_ok || mixed_arith_ok) return 1;   /* 结果仍是浮点值 */
        /* B4-a: 比较放行判据：关系比较由 eval_bin 的 emit_fcmp_v 真实发射，
         * 结果落整数域（0/1）——返回 0 而非 1。复数分量、指针 mix、非比较
         * 形态仍走下方 float_on 拒绝。 */
        int float_cmp_ok = is_float_cmp_op(op)
            && (f>0||g>0) && lt && rt

            && type_kind(lt)!=TY_PTR && type_kind(lt)!=TY_ARRAY
            && type_kind(rt)!=TY_PTR && type_kind(rt)!=TY_ARRAY
            && (type_is_float_t(lt)||type_is_float_t(rt));
        if(float_cmp_ok) return 0;                       /* 比较结果是整数 */
        /* B4-c: 真值放行——&&/|| 两侧浮点由 emit_ftruth 的 FEQ(a,+0.0) 短路实现，
         * 结果落整数域（0/1）——返回 0。-0.0 已可构造且语义正确。
         * B4-e：不再要求两侧都是浮点——每侧只需是标量真值（浮点侧 FEQ、整数/指针侧
         * SLTU，eval_bin 按每侧类型分派）；复数载体与聚合体仍拒。 */
        int float_logic_ok = (!strcmp(op,"&&")||!strcmp(op,"||"))
 && (f>0||g>0)
            && truth_scalar_ok(expr_type_adt(n->l))
            && truth_scalar_ok(expr_type_adt(n->r));
        if(float_logic_ok) return 0;
        float_on(line, (!strcmp(op,"&&")||!strcmp(op,"||"))?"truth"
                     : (op[0]=='<'||op[0]=='>'||!strcmp(op,"==")||!strcmp(op,"!="))?"comparison":"arithmetic",
                     op, expr_type_adt(f>0?n->l:n->r));
        return 0;
    case N_ASSIGN:
        if(n->numw>0) line=(int)n->numw;
        if(n->r&&n->r->k==N_BIN&&n->r->l==n->l){    /* 复合赋值 a op= b：解析成 a = a op b，左操作数共用同一节点 */
            f=fsem(n->l,line); g=fsem(n->r->r,line);
            if(f>0||g>0){
                lt=expr_type_adt(n->l); k=type_kind(lt);
                if(!((k==TY_PTR||k==TY_ARRAY)&&g<=0)){
                    /* B4-d: += -= *= /= 浮点已由解析层展开 a=a op b + eval_bin 的
                     * F 算术（B4-a）+ eval_store 通用路径真实实现，放行；
                     * %= 对浮点是 C 约束违规，永久拒。
                     * 放行还要求两操作数都是算术标量（C 6.5.16.2）：指针 / 数组 / 聚合体
                     * 作某一侧配浮点（p += 1.0、a += p、s /= 2.0）是约束违规，只按运算符
                     * 放行会让它们编译通过并静默算错（XPASS 扫掠实测 10 个形态）。 */
                    int b4d_ok = (!strcmp(n->r->s,"+")||!strcmp(n->r->s,"-")
                                  ||!strcmp(n->r->s,"*")||!strcmp(n->r->s,"/"))

                        && type_is_arith_scalar(lt)
                        && type_is_arith_scalar(expr_type_adt(n->r->r));
                    if(!b4d_ok){
                        char opb[8]; snprintf(opb,sizeof(opb),"%s=",n->r->s);
                        float_on(line,"arithmetic",opb,expr_type_adt(f>0?n->l:n->r->r));
                    }
                }
            }
            return f<0?g:f;
        }
        f=fsem(n->l,line); g=fsem(n->r,line);
        /* U3：纯标量赋值整浮转换放行（走 FCVT）；复合/聚合/指针仍拒绝 */
        /* B4-0 bug A：目标节点由 f（左=目标）选反了——f=0 时 from/to 都选中 n->r（浮点），
         * 误报 "double -> double"。目标节点应按 g（右=源）反选：f?n->r:n->l，与 N_IF
         * 5277 行 f?n->then:n->els / f?n->els:n->then 的互补写法一致。 */
        if(f>=0&&g>=0&&f!=g
           && !float_conv_ok(g?n->r:n->l, NULL, f?n->r:n->l, NULL))
            float_conv(line, g?n->r:n->l, NULL, f?n->r:n->l, NULL);
        return f<0?g:f;
    case N_PREINC: case N_POSTINC:
        if(n->slen>0) line=n->slen;
        /* B4-d: 浮点标量 ++/-- 由 emit_fincdec（FADD/FSUB ±1.0，B4-d 新发射器）
         * 真实实现，放行；复数分量（视图 double、载荷整数）仍拒。 */
        if(fsem(n->e,line)>0
           && !(type_is_float_t(expr_type_adt(n->e))))
            float_on(line,"arithmetic",n->numw>0?"++":"--",expr_type_adt(n->e));
        /* 结果仍是浮点值：外层表达式（b=a++、a++ 参与算术、return x++）据此判类型。
         * 此前一律返回 0，a++ 作操作数时外层按「一侧整数」错拒（floating-point arithmetic '+'）。 */
        return (n->e&&type_is_float_t(expr_type_adt(n->e)))?1:0;
    case N_IF:                                             /* 表达式位置的三目 */
        /* B4-c: 真值放行——三目 cond 是浮点标量时由 gen_brfalse 的
         * emit_ftruth（FEQ(a,+0.0)）实现，不再拦截。 */
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","?:",expr_type_adt(n->cond));
        f=fsem(n->then,line); g=fsem(n->els,line);
        /* B4-e：两臂整浮性不同时按标量转换放行（C 6.5.15 常用算术转换），
         * eval 的 N_IF 在选中臂落槽后发射 FCVT；指针 / 复数 / 聚合体仍拒。 */
        if(f>=0&&g>=0&&f!=g
           && !float_conv_ok(f?n->then:n->els,NULL,f?n->els:n->then,NULL))
            float_conv(line, f?n->then:n->els, NULL, f?n->els:n->then, NULL);
        return f<0?g:f;
    case N_CAST:
        f=fsem(n->e,line); g=(n->cx&&n->cx->fty)?type_is_float_t(n->cx->fty):0;   /* 目标语义类型在 cx->fty（桥接清零批） */
        /* U3：纯标量数值转换放行（走 FCVT），指针/复数/聚合体仍拒绝；(void) 是丢弃 */
        if(f>=0&&f!=g&&strcmp(n->s,"void")
           && !float_conv_ok(n->e,NULL,NULL,n->cx?n->cx->fty:NULL))
            float_conv(line, n->e,NULL,NULL,n->cx?n->cx->fty:NULL);
        return g;
    case N_CALL: return fsem_call(n,line);
    case N_VAARG: (void)fsem(n->e,line); return (n->cx&&n->cx->fty)?type_is_float_t(n->cx->fty):0;
    case N_COMPOUND:
        fsem_init(n->e, n->cx?n->cx->fty:NULL, line);
        return (n->cx&&n->cx->fty)?type_is_float_t(n->cx->fty):0;
    case N_INITLIST:
        for(k=0;k<n->lx->nitems;k++) (void)fsem(n->lx->items[k],line);
        return 0;
    default: return 0;
    }
}
/* 逗号列表（表达式语句、for 的 init/step 段）：逐项走查，返回最后一项的浮点性。
 * 三目的 els 是第三臂，不是列表。 */
static int fsem_chain(Node *e,int line){
    int f=0;
    for(; e; e=(e->k==N_IF)?NULL:e->els) f=fsem(e,line);
    return f;
}
/* 一条语句（不含嵌套块——块由它自己的 parse_block 循环逐条检查）。 */
static void fsem_stmt(Node *n, int line){
    int i;
    if(!n||n->k==N_BLOCK) return;
    switch(n->k){
    case N_DECL:
        for(i=0;i<n->dx->ndecls;i++) fsem_init(n->dx->dinit[i],
                            n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL, line);
        break;
    case N_EXPR: fsem_chain(n->expr,line); break;
    case N_RETURN:
        if(n->expr){
            i=fsem(n->expr,line);
            /* DEF-F2BOOL-CAST-01：浮点表达式 return 给 _Bool 函数是真值转换，放行 */
            if(SYM.CUR_FN_RET_ADT&&i>=0&&i!=type_is_float_t(SYM.CUR_FN_RET_ADT)
               && !(type_kind(SYM.CUR_FN_RET_ADT)==TY_BOOL)
               && !float_conv_ok(n->expr,NULL,NULL,SYM.CUR_FN_RET_ADT))   /* B4-e：标量整浮转换放行（N_RETURN 接 FCVT） */
                float_conv(line, n->expr,NULL,NULL,SYM.CUR_FN_RET_ADT);
        }
        break;
    case N_IF:
        /* B4-c: 语句级真值放行——if/while/for/do 的浮点标量 cond 由
         * gen_brfalse/gen_brtrue 的 FEQ(a,+0.0) / 复用 F 比较实现；
         * switch（浮点控制表达式）C 约束违规仍拒（永久豁免）。 */
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","if",expr_type_adt(n->cond));
        fsem_stmt(n->then,line); fsem_stmt(n->els,line); break;
    case N_WHILE:
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","while",expr_type_adt(n->cond));
        fsem_stmt(n->stmt,line); break;
    case N_DOWHILE:
        fsem_stmt(n->stmt,line);
        if(fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","do-while",expr_type_adt(n->cond));
        break;
    case N_FOR:
        if(n->init){ if(n->init->k==N_DECL) fsem_stmt(n->init,line); else fsem_chain(n->init,line); }
        if(n->cond&&fsem(n->cond,line)>0
           && !float_truth_ok(NULL,expr_type_adt(n->cond),NULL))
            float_on(line,"truth","for",expr_type_adt(n->cond));
        if(n->step) fsem_chain(n->step,line);
        fsem_stmt(n->stmt,line); break;
    case N_SWITCH:
        if(fsem(n->cond,line)>0) float_on(line,"truth","switch",expr_type_adt(n->cond));
        for(i=0;i<n->lx->nitems;i++) fsem_stmt(n->lx->items[i],line);   /* 体内语句平铺，与外层同作用域 */
        break;
    default: break;
    }
}
/* S4：语句级恢复。本条语句期间出过错（含词法层已报错、这里才被毒化的）→ 丢弃本条（毒化节点的唯一
 * 出口）；没在 ; 或本条自己的 } 上自然收尾、或一个记号都没吃，才同步到本条的 ; 或 }——花括号从语句
 * 起点数配平（`int v[3] = {[9] = 1};` 的初始化列表括号在此之前已吃掉，从出错处起数会把它当成块尾）。
 * 进入前就带着错的（外层构造的头出了错）原样带出去：由外层语句循环丢弃外层整条。不用 setjmp。 */
static Node* parse_stmt_rc(void){
    int p0=LEX.IPOS, e0=CX.diag.count, b0=CX.diag.bad, d=0, i;
    Node*n=parse_stmt();
    if(CX.diag.count!=e0||CX.diag.bad!=b0||p0==LEX.IPOS){
        Token*pv=LEX.IPOS>p0?tok_at(LEX.IPOS-1):NULL;
        for(i=p0;i<LEX.IPOS;i++){ Token*t=tok_at(i); if(t->s&&!strcmp(t->s,"{")) d++; else if(t->s&&!strcmp(t->s,"}")) d--; }
        if(p0==LEX.IPOS||d>0||!(pv->s&&(!strcmp(pv->s,";")||!strcmp(pv->s,"}")))){
            while(!atk(TK_EOF)){                 /* 同步：到本条的 ; 或本条最后一个 } 为止，块的 } 留给块循环 */
                if(at("{")) d++;
                else if(at("}")){
                    if(d<=0) break;
                    LEX.IPOS++;
                    d--;
                    if(!d) break;
                    continue;
                }
                else if(at(";")&&!d){
                    LEX.IPOS++;
                    break;
                }
                LEX.IPOS++;
            }
        }
        n=nnew(N_EXPR);
    }
    CX.diag.bad=b0;
    return n;
}
static Node* parse_block(void){
    expect("{"); Node*n=nnew(N_BLOCK); int cap=0;
    sym_open();                                    /* 解析期作用域：块内声明出块即不可见（B7：统一表本层基线） */
    while(!at("}")&&!atk(TK_EOF)){
        int ln=cur_line();
        int e0=CX.diag.count;
        n->lx->items=grow(n->lx->items,&cap,n->lx->nitems,sizeof(Node*));
        n->lx->items[n->lx->nitems++]=parse_stmt_rc();
        if(LEX.FLOAT_SEEN&&CX.diag.count==e0) fsem_stmt(n->lx->items[n->lx->nitems-1],ln);   /* TRV-TEMP-FLOAT-GUARD：语句解析完即查；出过错的语句已丢弃，不走查 */
        tok_release();                             /* 1b-1-release：本语句已消费的段可回收 */
    }
    sym_close();
    expect("}"); return n;
}

/* GROW 宏已迁至 cc/cg/be_shared.h（2c-0）。 */


/* 布局表整数键（M3-3b B1）：聚合体的规范类型串 "struct <uname>" / "union <uname>" 进驻留池，
 * 返回池里那份的指针。标签名长度不设上限（按实际长度分配）；每条聚合体登记一次。 */
static const char* struct_key(int is_union,const char*name){
    size_t cap;
    char*kb;
    const char*k;
    cap=strlen(name?name:"")+8;        /* 最长前缀 "union " 6 字 + 结尾 NUL */
    kb=malloc(cap);
    if(!kb){ fprintf(stderr,"trirv_cc: out of memory（布局表键）\n"); exit(125); }
    snprintf(kb,cap,"%s%s",is_union?"union ":"struct ",name?name:"");
    k=str_intern(kb,(int)strlen(kb));
    free(kb);
    return k;
}
/* 布局表查找——整数键（M3-3b B1）。键 = 规范类型串在驻留池里的指针（StructDef.ikey）：
 * 类型串 → 池内指针 → 逐条比指针；不解析类型串前缀，也不拿类型串做比较。struct X 与
 * union X 是不同的类型（共用标签命名空间：见 tag_declare）——前缀是键的一部分，两份键不同。
 * 查不到 = 这个串不是任何已定义聚合体的规范类型串（标量/指针/数组/别名名/未定义标签）。
 * 手里只有类型串的调用点走这里；拿到 Type* 的走 struct_of（按指针恒等反查）。 */
static StructDef* struct_find(const char*ty){
    const char*k;
    int i;
    if(!ty) return NULL;
    k=str_pool_find(ty,(int)strlen(ty));
    if(!k) return NULL;
    for(i=0;i<SYM.NSTRUCT;i++)
        if(SYM.STRUCTS[i].ikey==k) return &SYM.STRUCTS[i];
    return NULL;
}
/* Type* → 布局表（C2-a）：按聚合体定义（TypeStruct）恒等反查（线性扫表，自编译 31 条，非热点）。
 * 哨兵（__trv_complex 手工登记）与导入不透明聚合体 adt=NULL，查不到 = 与旧串路径同判。
 * 不在 TY_HELPER_NAMES 闭集：吃 Type* 不吃类型串，不是字符串类型助手。
 * DEF-QUAL-AGG-01（2026-12-09，B2-a 引入）：此前按 Type 指针恒等。限定形态（type_qualified）是
 * **共享 sdef 的浅拷贝**——`volatile struct P` 成员 / 变量的语义类型与布局表里那份不是同一个
 * 指针，按指针查落空，括号初始化被当成标量只填第一个成员（成员 / 局部 / 全局三种位置都错）。 */
static StructDef* struct_of(Type *t){
    int i, k;
    TypeStruct *ts;
    if(!t) return NULL;
    k=type_kind(t);
    if(k!=TY_STRUCT&&k!=TY_UNION) return NULL;
    ts=type_struct_info(t);
    for(i=0;i<SYM.NSTRUCT;i++){
        Type *a=SYM.STRUCTS[i].adt;
        if(a&&(a==t||(ts&&type_struct_info(a)==ts))) return &SYM.STRUCTS[i];
    }
    return NULL;
}

/* C2-d：char 系（plain/unsigned/signed char）判定的语义版——吃 Type* 不吃串，不入闭集 */
static int is_char_t(Type *t){
    if(!t) return 0;
    int k=type_kind(t);
    return k==TY_CHAR||k==TY_UCHAR||k==TY_SCHAR;
}
/* 不完整聚合体诊断（C11 6.7p7 / 6.5.3.4p1 / 6.7.2.1p3；2026-12-05）：`struct S;` 前向声明
 * 此前被拒，所以"从未定义的 struct 当完整类型用"进不来；现在前向声明可用，这一路必须
 * 有诊断——否则 ty_bytes 取不到布局按 0 处理（sizeof 得 9、对象不占空间）静默错编。
 * M3-3b B3-a：按语义类型判（原按类型串剥维度后查布局表；两者在 18,353 次现场上一致，探针 5）——
 * 数组看元素类型；元素是没进布局表的聚合体 = 不完整；指针 / 其他类型 / 语义缺席 = 完整。
 * 返回 NULL = 类型完整（或不是聚合体）；否则返回那个不完整聚合体的语义类型（诊断里打印用）。 */
static Type* incomplete_agg(Type *adt){
    if(!adt) return NULL;
    while(type_kind(adt)==TY_ARRAY) adt=type_base(adt);
    if(type_kind(adt)!=TY_STRUCT&&type_kind(adt)!=TY_UNION) return NULL;
    return struct_of(adt)?NULL:adt;
}

static Type *struct_type_cb(const char *ty){
    StructDef *sd;
    if(!CX.types) return NULL;
    sd=struct_find(ty);
    if(!sd) return NULL;
    return struct_type_of(sd);
}
/* 聚合体的 Type ADT 类型：按 StructDef 在表里的下标缓存，第一次取时把成员登记进去。结构体定义收尾时
 * 也调它（C1-2）：类型全程按构造传之后，不再有「生成期按类型串查一次」顺带补成员的那一步——
 * typedef struct Node Node; 写在 struct Node 的定义之前时，别名的语义类型是定义前建的那份不完整
 * 类型，没人补就一直没有成员（e->k 报 unknown member）。按标签名进驻池的不完整类型只有一份，
 * 这里补全的就是那份。 */
static Type *struct_type_of(StructDef *sd){
    Type *t;
    TypeField *fs;

    int idx, i, ok = 1;
    if(!CX.types) return NULL;
    idx=(int)(sd-SYM.STRUCTS);
    if(idx<0 || idx>=SYM.NSTRUCT) return NULL;
    if(idx>=SYM.TYPE_STRUCT_CAP){
        int old=SYM.TYPE_STRUCT_CAP;
        Type **n=realloc(SYM.TYPE_STRUCT_CACHE,(size_t)(idx+1)*sizeof(Type*));
        if(!n) return NULL;
        memset(n+old,0,(size_t)(idx+1-old)*sizeof(Type*));
        SYM.TYPE_STRUCT_CACHE=n;
        SYM.TYPE_STRUCT_CAP=idx+1;
    }
    if(!SYM.TYPE_STRUCT_CACHE) return NULL;
    if(SYM.TYPE_STRUCT_CACHE[idx]) return SYM.TYPE_STRUCT_CACHE[idx];
    t=type_struct_incomplete(CX.types,sd->name,sd->is_union);
    if(!t) return NULL;
    SYM.TYPE_STRUCT_CACHE[idx]=t;
    sd->adt=t;    /* C2-a：反向挂点（struct_of 反查）；缓存命中路径同一份 sd，不再重设 */
    fs=calloc((size_t)(sd->nm?sd->nm:1),sizeof(TypeField));
    if(!fs) return NULL;
    for(i=0;i<sd->nm;i++){
        fs[i].name=sd->m[i].name;
        fs[i].type=sd->m[i].adt;                    /* 登记时按构造给出（M2-3b C1-2）；为空只可能是说明符给不出类型 */
        fs[i].bit_pos=0;
        fs[i].bit_size=0;
        if(!fs[i].type){ ok=0; break; }
    }
    if(ok) type_struct_complete(CX.types,t,fs,sd->nm);
    free(fs);
    if(ok && sd->layout_fix){
        /* 布局真值 = StructDef。两份布局此前恒一致（成员都落在 8 的倍数、互不重叠），
           两种新形态首次让它们分叉：① _Alignas 成员的槽对齐 lcm(9,N) 不是 ADT
           layout_struct 的默认 9 规则能推出的（addr_of 取 ADT 偏移，`&s.x - &s`
           曾算出 9 而非 72）；② 匿名 struct/union 成员被注入外层后彼此重叠，
           ADT 的顺序布局会把它们排开（sizeof(struct V) 曾算成 45 而非 36）。
           仅 layout_fix 聚合体才校正，其余聚合体的 ADT 值保持原样（既有行为不变）。 */
        TypeStruct *ts=type_struct_info(t);
        if(ts){
            for(i=0;i<sd->nm;i++)
                if(i<ts->nfields) ts->fields[i].offset=(unsigned)sd->m[i].off;
            t->align=(unsigned)(sd->aln>0?sd->aln:8);   /* TF40：槽宽 8 tryte */
            t->size=(unsigned)sd->size;
        }
    }
    return ok?t:NULL;
}

/* 类型自然对齐（tryte；C11 6.7.5 "不得削弱对齐" 的判定基准，与 tri-tcc 同口径）：
 * char 系/__tbool=1，__tint2=4，数组取元素，struct/union 取 aln，其余标量与指针 9。 */
static int natural_gcd(int a,int b){ int g=a>0?a:1, h=b; while(h){ int r=g%h; g=h; h=r; } return g; }
static int natural_lcm(int a,int b){ return a/natural_gcd(a,b)*b; }
/* _Alignas 的生效对齐：align < 自然对齐 → 诚实拒绝（C11/C23 6.7.5 约束）；
 * 否则 lcm(自然, align)——TriRV 的 8-tryte 槽不是 2 的幂，只能取最小公倍数
 * 同时满足两者（与 tri-tcc 的 tri_lcm(base,a) 同规则，两列布局一致）。 */
static int align_effective(const char*name,int align,int natural,int line){
    if(align&&align<natural){
        cx_errorf("L%d: error: '_Alignas' specifiers cannot reduce alignment of '%s'"
                        " (requested %d, natural %d)\n",line,name?name:"?",align,natural);
    }
    if(align&&align>natural) return natural_lcm(natural,align);
    return natural;
}

/* C23 _BitInt(N) 说明符（2026-12-05）：解析 "(常量表达式)" 并做约束检查，返回宽度 N。
 * 宽度上限 64——与 tri-tcc 第二列同口径（>64 的 _BitInt/_BinBig 出主线，ADR-43）。
 * 类型由 type_bitint 按宽度构造，类型串（"_BitInt(N)" / "unsigned _BitInt(N)"）由它打印。 */
static int bitint_spec(int uns){
    int ln=cur_line();
    expect("(");
    Node*e=parse_expr(); tri_wide v=0;
    if(!const_eval(e,&v)){
        cx_errorf("L%d: error: '_BitInt' argument is not an integer constant expression\n",ln);
    }
    expect(")");
    if(v<=0){
        cx_errorf("L%d: error: '_BitInt' argument '%lld' is not a positive integer constant expression\n",
                ln,(long long)v); v=8;
    }
    if(!uns&&v<2){
        cx_errorf("L%d: error: 'signed _BitInt' argument must be at least 2\n",ln); v=2;
    }
    if(v>64){
        cx_errorf("L%d: error: bit-precise integer type '_BitInt(%lld)' is not supported:"
                " the maximum width is 64 (trirv_cc; _BitInt(N>64) is out of mainline per ADR-43)\n",
                ln,(long long)v); v=64;
    }
    return (int)v;
}
/* C11 _Alignof(T) / alignof(T)（2026-12-05）：类型名 → 对齐（tryte）。
 * 规则 = Type ADT 的 align（与 layout_struct / ty_bytes 同源）：
 * char、__tbool 为 1；__tint2 为 4；struct/union/数组取成员/元素最大对齐
 * （layout_struct 默认 9）；其余标量与指针 9。
 * 在解析期折叠为 N_NUM——类型此时已完整登记（C 作用域规则），不新增节点种类。 */
static int ty_align_of(Type *adt){
    if(!adt) return 8;   /* 毒化兜底（TF40 槽宽）；原串回退分支（is_char_ty/is_bool_ty/__tint2/__tbool 的 strcmp）随语义化退役 */
    {   /* 已登记的聚合体以布局真值为准（_Alignas 成员抬高了 aln 时 ADT 不知道）；
         * 数组对齐 = 元素对齐 */
        StructDef*sd=struct_of(adt);   /* C2-a：语义类型反查（adt 空只可能是毒化语句，到不了这） */
        if(sd&&sd->aln>0) return sd->aln;
        if(type_kind(adt)==TY_ARRAY){ int a=ty_align_of(type_base(adt)); return a>0?a:8; }   /* C2-f：语义递归 */
    }
    if(type_align(adt)>0) return (int)type_align(adt);
    return 9;
}
/* C11 _Alignas 实参（2026-12-05）：_Alignas(常量表达式) 或 _Alignas(类型名)。
 * 类型形态以"类型关键字或 typedef 名开头"识别——sizeof/_Alignof 开头的是
 * 常量表达式（它们也是关键字），必须排除。值须为正（否则诚实拒绝）。 */
static int const_eval(Node*n, tri_wide*out);
static int alignas_arg(void){
    int ln=cur_line();
    int a=0;
    expect("(");
    if(((atk(TK_KW)&&!at("sizeof")&&!at("_Alignof"))
        ||(atk(TK_ID)&&typedef_find(cur()->s)))){
        Type*aatd=NULL; (void)parse_type_adt(&aatd,NULL,NULL,NULL);   /* C3：串只喂 aty 诊断；对齐随 adt */
        a=ty_align_of(aatd);
    } else {
        Node*e=parse_expr();
        tri_wide v=0;
        if(!const_eval(e,&v)){
            cx_errorf("L%d: error: _Alignas argument must be an integer constant expression\n",ln); v=8;
        }
        a=(int)v;
    }
    expect(")");
    if(a<=0){
        cx_errorf("L%d: error: alignment must be positive\n",ln); a=8;
    }
    return a;
}
static void alignas_trailing(void){ if(accept("_Alignas")) SYM.LAST_TYPE_ALIGN=alignas_arg(); }

/* P1.4c：声明/typedef 的字符串类型经 Type ADT 规范化；无法解析的
 * 旧形态（如 va_list）原样保留。 */

/* P1.4d：用 decl_parse 接住“指针/名字/数组”声明符；遇到函数参数表、
 * 函数指针等复杂形态返回 0，由旧路径兜底。 */
static int parse_decl_simple_adt(Type *base, char **out_ty, char **out_name,
                                 int *out_empty, Type **out_adt)
{
    TOK_SAVE();
    int nd=0, pos=0, empty=0, i, compound=0;
    DeclToken dt[16];
    DeclResult r;
    char *ty;
    while(!atk(TK_EOF)){
        Token *t=cur();
        if(at(",")||at("=")||at(";")||at("{")) break;
        if(at("(")) goto fail;                  /* 函数/函数指针：旧路径 */
        if(at("*")){
            if(nd>=16) goto fail;
            dt[nd].kind=DT_STAR; dt[nd].text=NULL;
            dt[nd].num=0; dt[nd].type=NULL; nd++; compound=1; take(); continue;
        }
        if(atk(TK_KW) && t->s && (!strcmp(t->s,"const")
                || !strcmp(t->s,"volatile") || !strcmp(t->s,"restrict")
                || !strcmp(t->s,"_Atomic"))){    /* C11：int _Atomic *p 声明符位（qual_from_text → TQ_ATOMIC） */
            if(nd>=16) goto fail;
            dt[nd].kind=DT_QUAL; dt[nd].text=t->s;
            dt[nd].num=0; dt[nd].type=NULL; nd++; take(); continue;
        }
        if(at("[")){
            if(nd>=16) goto fail;
            dt[nd].kind=DT_LBRACK; dt[nd].text=NULL;
            dt[nd].num=0; dt[nd].type=NULL; nd++; compound=1; take();
            if(atk(TK_NUM)){
                Token *n=cur();
                if(n->numw<=0 || n->numw>TRI_MAX_OBJ_BYTES) goto fail;
                if(nd>=16) goto fail;
                dt[nd].kind=DT_NUM; dt[nd].text=NULL;
                dt[nd].num=(long long)n->numw; dt[nd].type=NULL; nd++; take();
            } else if(at("]")) {
                empty=1;
            } else goto fail;
            if(!at("]")) goto fail;
            if(nd>=16) goto fail;
            dt[nd].kind=DT_RBRACK; dt[nd].text=NULL;
            dt[nd].num=0; dt[nd].type=NULL; nd++; take();
            continue;
        }
        if(atk(TK_ID)){
            if(nd>=16) goto fail;
            dt[nd].kind=DT_IDENT; dt[nd].text=t->s;
            dt[nd].num=0; dt[nd].type=NULL; nd++; take(); continue;
        }
        goto fail;
    }
    if(!nd || !compound) goto fail;
    if(!decl_parse(CX.types,base,dt,nd,&pos,0,&r) || pos!=nd) goto fail;
    ty=type_to_string(r.type); /* TRV-TY-EXEMPT: decl-out-ty 声明产物类型串（B8 串层退役收口点） C4 */
    if(!ty) goto fail;
    *out_ty=ty; *out_name=(char*)r.name; *out_empty=empty;
    if(out_adt) *out_adt=r.type;               /* 它构造的语义类型：基类型带签名时（函数指针别名）随之带上 */
    TOK_DROP();                                /* 快路径成功：不回溯，保存槽作废 */
    return 1;
fail:
    for(i=0;i<nd;i++) { /* no owned payload in tokens */ }
    TOK_RESTORE();
    return 0;
}
/* 无符号整型判定（串层）。**全等**匹配——"unsigned*"（指针）不是无符号整数，
 * 不得用前缀匹配（指针算术/比较不因指向 unsigned 而改用无符号运算）。
 * 2026-12-05 起整型变体各有独立类型串，四个无符号串全部登记。 */
/* C23 位精度整数 _BitInt(N) / unsigned _BitInt(N)（2026-12-05，N=1..64）。
 * 表示与 tri-tcc 第二列一致：**对象里存 n 位二补码原始位型**（非负 0..2^N−1）；
 * 读出即按符号性还原成数学值——寄存器里就是普通 40-trit 整数，此后运算/比较
 * 无需特殊处理（N≤64 的值域 −2^63..2^64−1 完全落在 40-trit 字内）。
 * 回绕点 = 存入 _BitInt 对象（store_mem*）、cast 到 _BitInt（eval N_CAST）、
 * 函数返回 _BitInt（N_RETURN）、静态初值（init_encode）。
 * 只认"恰为 _BitInt(N)"的串：带星号或方括号后缀的是指针/数组，不是位精度整数本身。 */
static tri_wide bitint_pow2(int n){ tri_wide v=1; for(int i=0;i<n;i++) v*=2; return v; }
/* 任意整数 → _BitInt(N) 的原始位型（v mod 2^N，非负）——编译期版本 */
static tri_wide bitint_raw_const(tri_wide v,int n){
    tri_wide m=bitint_pow2(n), r=v%m;
    return r<0?r+m:r;
}
static int is_ptr(const char*ty){ return ty&&ty[0]&&ty[strlen(ty)-1]=='*'; }
/* 真数组：带维度且不是"指向数组的指针"（int[3]* 是指针，大小仍是 9） */
static int is_array(const char*ty){
    return ty && strchr(ty,'[') && ty[strlen(ty)-1]!='*';
}
static void pointee(const char*ty,char*buf,size_t cap);   /* forward：所指类型写进调用方的缓冲 */

/* 柔性数组成员（int a[]、int a[][3]）：最外层维度为空（语义维度 < 0）。 */
static int is_flex_array(Type *t){
    return t&&type_kind(t)==TY_ARRAY&&type_array_len(t)<0;
}
static void struct_def_semi(const char*name){
    int isu=SYM.DEF_IS_UNION;                 /* union 布局：成员一律偏移 0，尺寸=最大成员 */
    /* M6 第二刀：[[packed]]/[[aligned(N)]]（GNU 同义）——packed 成员紧排（槽对齐 1、
     * 无 9 槽尾垫）；aligned(N) 抬聚合体对齐与尺寸圆整（与成员 _Alignas 的 lcm 机制合取）。
     * packed 即 layout_fix=1：StructDef 偏移/尺寸/对齐权威覆写 ADT（既有机制）。 */
    int dpacked=SYM.DEF_PACKED; int dalnovr=SYM.DEF_ALIGN;
    SYM.DEF_PACKED=0; SYM.DEF_ALIGN=0;
    int tg=-1;
    StructDef sd={0};
    sd.is_union=isu;
    /* 标签先登记（体内自引用指针可见）；布局挂在唯一名 uname 上：块作用域的
     * `struct S { … }` 遮蔽文件作用域的 struct S，两者类型串不同（"struct S@n"） */
    if(name&&*name&&strncmp(name,"__anon",6)){
        tg=tag_declare(name,isu?1:0,cur_line(),1); sd.name=strdup(tag_uname(tg)); }
    else sd.name=strdup(name);              /* 匿名：__anonN 本身已唯一，不进标签表 */
    expect("{");
    int pos=0, maxaln=8;                                /* 成员对齐最大值（__tint2=4 档时 4） */
    while(!at("}")){
        int mln=cur_line(), m0=LEX.IPOS;   /* S4：整轮没吃记号（文件尾/失步）即停 */
        Type *mty_adt=NULL, *mty_ldt=NULL;   /* 成员说明符的语义类型 / 布局类型（M2-3a B1 / M2-3b C1） */
        int mty_nstars=0;                /* 类型名之后吸收的星号个数（首声明符的 '*' 已并入 mty） */
        char mbase[256];
        char*mty=parse_type_adt(&mty_adt,&mty_ldt,&mty_nstars,mbase);
        int malign=SYM.LAST_TYPE_ALIGN;                     /* 成员上的 _Alignas（C11 6.7.5） */
        SYM.MEMB_VOLATILE=SYM.LAST_TYPE_VOLATILE;
        /* 匿名 struct/union 成员（C11 6.7.2.1；2026-12-05）：`union { int b; int c; };`
         * 无声明符——其成员**注入外层聚合体**，按 s.b 直接访问。
         * 外层 struct：匿名聚合体按其对齐落位，成员偏移 = 基址 + 内部偏移；
         * 外层 union：一律偏移 0。 */
        if(at(":")){
            cx_errorf("L%d: error: bit-fields are not supported on TriRV (struct members are 8-tryte slots;"
                    " ADR-43) — use an int or _BitInt(N) member\n",mln); take(); (void)parse_assign();
        }
        if(at(";")){
            StructDef*an=struct_of(mty_adt);   /* M3-3b B3-a：语义键（这里说明符是聚合体，手上有它的 Type*） */
            if(!an){
                cx_errorf("L%d: error: declaration does not declare anything"
                        " (anonymous member must have struct or union type)\n",mln); take(); continue;
            }
            take();
            { int aaln=(dpacked&&!(an->packed))?1:(an->aln>0?an->aln:8);   /* packed 外层：匿名聚合紧排落位 */
              if(malign){
                  (void)align_effective(an->name,malign,ty_align_of(an->adt),mln);   /* 降对齐 → 拒绝；C3：语义对齐 */
                  aaln=natural_lcm(aaln,malign);
                  sd.layout_fix=1;
              }
              int abase=isu?0:((pos+aaln-1)/aaln)*aaln;   /* 匿名成员自身的落位（union 内恒 0） */
              if(aaln>maxaln) maxaln=aaln;
              sd.layout_fix=1;                /* 注入成员重叠：ADT 布局以本表为准 */
              /* 记组：初始化时匿名 struct/union 整体算一个槽（C11 6.7.9——匿名 union 只吃
                 一个初始化式，落首成员；此前注入后无从分辨，`{1,2,3,{4,5}}` 把 {4,5} 喂给了
                 同组的第二个成员） */
              {   int g=sd.nanon+1; int *no; Type **na;
                  no=realloc(sd.anon_off,(size_t)g*sizeof(int));
                  if(!no){ fprintf(stderr,"trirv_cc: out of memory（匿名成员组）\n"); exit(125); }
                  sd.anon_off=no;
                  na=realloc(sd.anon_adt,(size_t)g*sizeof(Type*));
                  if(!na){ fprintf(stderr,"trirv_cc: out of memory（匿名成员组）\n"); exit(125); }
                  sd.anon_adt=na;
                  sd.anon_off[g-1]=abase; sd.anon_adt[g-1]=an->adt; sd.nanon=g; }   /* B2：组的类型 = 匿名聚合体自身 */

              for(int k=0;k<an->nm;k++){
                  GROW(sd.m,sd.cap,sd.nm,Member);
                  sd.m[sd.nm].name=an->m[k].name;
                  sd.m[sd.nm].ty=an->m[k].ty;
                  sd.m[sd.nm].adt=an->m[k].adt;
                  sd.m[sd.nm].anon=sd.nanon;
                  sd.m[sd.nm].off=abase+an->m[k].off;   /* 内部成员保留相对偏移：
                                                          union { struct { lo; hi; }; } 的 hi 在 9 */
                  sd.nm++;
              }
              if(isu){ if(an->size>pos) pos=an->size; }
              else pos=abase+an->size; }
            continue;
        }
        /* 成员多声明符（批次 6.3a：musl FILE 的 `*rpos, *rend;` 面）——
         * 与局部多声明符同语义：后续声明符自带 `*`/数组维度逐个展开。
         * 基础类型的星号已由 parse_type 吃掉，此处只补本声明符自带的。 */
        int mfirst=1;
        Type *mbase_adt=type_peel_ptr(mty_adt,mty_nstars);   /* 其余声明符的基类型（语义） */
        Type *mbase_ldt=type_peel_ptr(mty_ldt,mty_nstars);   /* 对应的布局类型 */
        for(;;){
            char *mty2, *mn;
            Type *gadt=NULL;              /* 成员的语义类型：文法给出（函数指针带签名），简单声明符在下面按构造给出 */
            Type *dbase=mfirst?mty_adt:mbase_adt;
            if(at_complex_declarator()||(dbase&&type_kind(dbase)==TY_FUNC&&!fn_alias_direct())){
                /* 括号嵌套 / 函数类型别名的成员声明符（M2-3a B1）：递归下降文法。布局走下面同一段代码，
                   语义类型带函数签名。此前这里字面匹配 ( * 名 )、跳过参数表、成员记 int* 型且 adt 为空——
                   musl FILE 的 `size_t (*read)(…)` 与 C++ 前端降级出的虚表槽位都走这里。 */
                DclInfo di;
                if(!decl_parse_dcl(dbase,mfirst?mty_ldt:mbase_ldt,0,0,&di)){
                    while(!at(";")&&!at("}")&&!atk(TK_EOF)) take();
                    break;
                }
                mfirst=0;
                if(di.fty){
                    cx_errorf("L%d: error: field '%s' is declared as a function type\n",mln,di.name?di.name:"?");
                    while(!at(";")&&!at("}")&&!atk(TK_EOF)) take();
                    break;
                }
                mty2=di.lty; mn=(char*)di.name;
                gadt=di.type;             /* 成员没有初始化式回填：空维度就是不完整数组类型，照常带类型 */
                goto member_reg;          /* 数组 / 函数后缀已由文法解析完 */
            }
            int stars=0;
            while(accept("*")) stars++;
            while(accept_qual()){ }                   /* int * restrict p; */
            /* 首声明符的星号已在 parse_type 并入 mty；后续声明符从
             * 去尾星号的基类型起步（int *a, *b 的 b 也是 int*）。 */
            Type *msb=mfirst?mty_adt:mbase_adt;   /* 本声明符的语义基类型（声明符自带的 '*' 之后） */
            Type *mbl;                             /* 说明符类型自身是数组时的布局基类型（维度按构造叠加） */
            Dims md; dims_init(&md);               /* 成员的数组维度（书写顺序） */
            for(int k=0;k<stars&&msb;k++) msb=type_ptr(CX.types,msb,0);
            if(mfirst){ mty2=mty; mbl=dcl_arr_base(mty_ldt,0); mfirst=0; }
            else {
                mty2=strdup(mbase);
                for(int k=0;k<stars;k++){
                    char b2[256]; snprintf(b2,sizeof(b2),"%s*",mty2);
                    mty2=strdup(b2);
                }
                mbl=dcl_arr_base(mbase_ldt,stars);
            }
            mn=take_name(cur_line());
            if(at(":")){                    /* 位域：命名成员形态 */
                cx_errorf("L%d: error: bit-fields are not supported on TriRV (struct members are 8-tryte slots;"
                        " ADR-43) — use an int or _BitInt(N) member\n",mln); take(); (void)parse_assign();
            }
            /* 成员数组维度必须走 dim_text（TK_NUM 的 s 字段为 NULL——
             * cur()->s 直取会得到 "char[(null)]"→bytes=0，审计侧案发点） */
            for(;;){
                if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }  /* [[attr]] */
                if(!accept("[")) break;
                char cnt[32]="";
                if(!at("]")) array_dim_text(cnt,sizeof(cnt));
                expect("]");
                dims_push(&md,*cnt?(long long)atoi(cnt):-1);
                char buf[96]; snprintf(buf,sizeof(buf),"%s[%s]",mty2,cnt);
                mty2=strdup(buf);
            }
            /* 说明符类型是数组别名（typedef int G[2][3]; struct S { G g[2]; }）：成员是 2 个 G，int[2][2][3] */
            if(mbl&&md.n){ char *ps=dims_print(mbl,md.v,md.n); if(ps) mty2=ps; }
            /* 简单声明符的语义类型按构造给出（M2-3b C1-2）：星号与维度套在说明符类型上，不再从布局串反推 */
            gadt=dims_fold(msb,md.v,md.n);
            dims_free(&md);
member_reg:
            /* 柔性数组成员（C99 6.7.2.1p16；2026-12-05）：`int a[];`——空首维、尺寸 0、
               只能是 struct 的最后一个成员（union 里非法）。存储由调用方按需多给
               （malloc(sizeof(struct F)+n*elem)）。此前 ty_bytes("int[]") 直接炸在
               "object size exceeds limit"。 */
            if(is_flex_array(gadt)){                 /* M3-3b B4-a：语义判定（原：首维 [] 且尾非 '*'） */
                int fln=cur_line();
                if(isu){
                    cx_errorf("L%d: error: flexible array member '%s' in a union\n",fln,mn?mn:"?");
                }
                if(!(at(";")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"}"))){
                    cx_errorf("L%d: error: flexible array member '%s' must be the last member\n",
                            fln,mn?mn:"?");
                }
                if(sd.nm==0){
                    cx_errorf("L%d: error: flexible array member '%s' in a struct with no other members\n",
                            fln,mn?mn:"?");
                }
            }
            { Type *ibad=incomplete_agg(gadt);              /* 成员类型必须完整（C11 6.7.2.1p3）；按语义类型判 */
              if(ibad){
                char *ib=ty_print(ibad);
                cx_errorf("L%d: error: field '%s' has incomplete type '%s'\n",mln,mn?mn:"?",ib?ib:"?"); free(ib);
              } }
            int aln = dpacked ? 1 : ((gadt&&type_kind(gadt)==TY_TINT2) ? 4 : 8);      /* packed：紧排（M6 第二刀）；
                                                               其余 8-对齐（TF40 槽）、__tint2 4-档 */
            if(malign){
                /* _Alignas(N)：N < 成员类型自然对齐 = 约束违例；否则槽对齐 = lcm(基础槽, N)
                 * （char _Alignas(8) → 72，与 tri-tcc 同规则） */
                (void)align_effective(mn,malign,ty_align_of(gadt),mln);   /* C3：语义对齐 */
                aln=natural_lcm(aln,malign);
                sd.layout_fix=1;
            }
            int off=isu?0:((pos+aln-1)/aln)*aln;
            if(aln>maxaln) maxaln=aln;
            int flexm = is_flex_array(gadt);
            int msz=flexm?0:obj_size(gadt);                /* 柔性数组成员：不占尺寸；M3-3b B3-b：按语义类型取尺寸 */
            if(flexm) sd.layout_fix=1;                      /* ADT 把 0 尺寸当 9：布局以本表为准 */
            if(isu){ if(msz>pos) pos=msz; } else pos=off+msz;
            GROW(sd.m,sd.cap,sd.nm,Member);
            sd.m[sd.nm].name=mn; sd.m[sd.nm].ty=mty2; sd.m[sd.nm].off=off; sd.m[sd.nm].anon=0;
            { Type *madt=gadt;                      /* 文法或按构造给出；为空只可能是说明符给不出类型 */
              if(SYM.MEMB_VOLATILE&&madt) madt=type_apply_volatile(madt);
              sd.m[sd.nm].adt=madt; }
            sd.nm++;
            if(getenv("TRV_MEMB")) fprintf(stderr,"[memb-def] %s ty='%s' off=%d bytes=%d\n",mn,mty2?mty2:"(null)",off,msz);
            skip_attr();                              /* 成员声明符后的属性 */
            if(!accept(",")) break;
        }
        expect(";");
        if(m0==LEX.IPOS) break;
    }
    expect("}"); skip_attr();                          /* } __attribute__((…)) */

    /* M6 第二刀：packed 尺寸=紧排累计（无尾垫）、对齐=1；aligned(N) 抬对齐并圆整尺寸。
       两者合取：成员紧排 + 聚合体按 N 圆整（GNU 同语义）。 */
    if(dalnovr>0&&dalnovr>maxaln) maxaln=dalnovr;
    sd.packed=dpacked; sd.aln_ovr=dalnovr;
    if(dpacked){
        sd.aln=dalnovr>0?dalnovr:1;
        sd.size=dalnovr>0?((pos+dalnovr-1)/dalnovr)*dalnovr:pos;
    } else {
        sd.size=((pos+maxaln-1)/maxaln)*maxaln;   /* 尺寸按 maxalign 圆整（含 __tint2
                                                     成员的结构体 4-圆整，其余 9-圆整） */
        sd.aln=maxaln;                             /* 聚合体对齐要求（_Alignas 成员可抬高） */
    }
    if(dpacked||dalnovr>0) sd.layout_fix=1;    /* StructDef 布局权威覆写 ADT（既有机制） */
    sd.ikey=struct_key(sd.is_union,sd.name);   /* M3-3b B1：布局表整数键（匿名 __anonN 同样登记，与旧串键同判） */
    if(getenv("TRV_MEMB")) fprintf(stderr,"[sdef] %s size=%d nm=%d pos=%d\n",sd.name,sd.size,sd.nm,pos);
    GROW(SYM.STRUCTS,SYM.CAPSTRUCT,SYM.NSTRUCT,StructDef);
    SYM.STRUCTS[SYM.NSTRUCT++]=sd;
    if(tg>=0) SYM.SE[tg].udef=1;
    (void)struct_type_of(&SYM.STRUCTS[SYM.NSTRUCT-1]);   /* 定义完成即登记进 Type ADT */
}
/* typedef 名解引用（批次 6.3a：musl FILE 经 `typedef struct _IO_FILE FILE;`
 * 使用——成员访问按别名查不到结构体，先解一层 typedef） */
/* 去掉最外层 [n]：int[5] -> int；int[3][4] -> int[4]；int[6]*[2] -> int[6]*。
 * 最外层的维度组是**结尾那段连续维度组的第一组**，不能笼统取第一个 '['：打印口径（type_to_string）是
 * 元素类型串 + 维度组序列、外维在前，元素类型自身是数组时维度组直接续在后面（int[2][3] 是「2 个 int[3]」），
 * 是指向数组的指针时中间隔一个 '*'（int[6]*[2] 是「2 个 int[6]*」）。取第一个 '[' 会把 int[6]*[2] 的
 * 元素类型取成 int*[2]，「指向数组的指针」数组的初始化式从第 2 项起就存错位置。
 * M3-3b B3-b：array_count（同一回扫取首维）已退役，数组首维一律读语义维度 type_array_len。 */
static char* array_elem(const char*ty){
    const char*b=NULL, *e;
    size_t n=ty?strlen(ty):0;
    char*out;
    if(n&&ty[n-1]==']'){
        while(n>0&&ty[n-1]==']'){
            while(n>0&&ty[n-1]!='[') n--;
            if(n==0){ n=0; break; }             /* 括号不配平：不是类型串 */
            b=ty+n-1; n--;
        }
    }
    if(!b) return strdup(ty);
    e=strchr(b,']');
    out=malloc(strlen(ty)+1);
    memcpy(out,ty,(size_t)(b-ty)); out[b-ty]=0;
    if(e&&e[1]) strcat(out,e+1);
    return out;
}
static void pointee(const char*ty,char*buf,size_t cap){
    if(!is_ptr(ty)){ snprintf(buf,cap,"%s",ty?ty:""); return; }
    snprintf(buf,cap,"%s",ty);
    buf[strlen(buf)-1]=0;
}
/* 十进制串 → tri_wide；只接受纯数字（维度由 array_dim_text 校验生成）。
 * 超 TRI_MAX_OBJ_BYTES 即视为非法，防 int 截断/乘积溢出。 */
static int dec_tri(const char*p,tri_wide*out){
    tri_wide v=0; const char*start=p;
    if(!p||!*p) return 0;
    for(;*p&&*p!=']';p++){
        if(*p<'0'||*p>'9') return 0;
        int d=*p-'0';
        if(v > (TRI_MAX_OBJ_BYTES-d)/10) return 0;
        v=v*10+d;
    }
    if(p==start) return 0;
    *out=v; return 1;
}
static tri_wide ty_bytes_w(const char*ty,int*ok){
    if(!ty) return 9;
    /* C3b：桥优先——Type ADT 接管全部尺寸（标量/复合/静态数组递归）；布局表
       与串层递归只兜空结构(size=0)与桥未解码的残量。CX.types 自 main 起恒非空。 */
    Type *adt=type_from_string(CX.types,ty,struct_type_cb); /* TRV-TY-EXEMPT: decode 尺寸解码唯一入口（ty_bytes_w） C4 */
    if(adt && type_kind(adt)!=TY_VOID && type_size(adt)>0)
        return (tri_wide)type_size(adt);
    if(is_array(ty)){
        char*el=array_elem(ty);
        const char*b=strchr(ty,'[');
        tri_wide n=0;
        if(!b || !dec_tri(b+1,&n) || n<=0 || n>TRI_MAX_OBJ_BYTES){
            free(el); *ok=0; return 0;
        }
        tri_wide es=ty_bytes_w(el,ok);
        free(el);
        if(!*ok || es<=0 || n > TRI_MAX_OBJ_BYTES/es){ *ok=0; return 0; }
        return n*es;
    }
    StructDef*sd=struct_find(ty);   /* 空结构 size=0：桥的 >0 门放不到，布局表兜 */
    if(sd){
        if(sd->size<0 || sd->size>TRI_MAX_OBJ_BYTES){ *ok=0; return 0; }
        return sd->size;
    }
    return 9;
}
/* 尺寸合法化：越限 / 非法维度即报错退出（ty_bytes 与语义版 obj_size 同一条检查）。 */
static int size_checked(tri_wide n,int ok){
    if(!ok || n<0 || n>TRI_MAX_OBJ_BYTES){
        fprintf(stderr,"object size exceeds limit %d (or invalid array dimension)\n",
                TRI_MAX_OBJ_BYTES);
        exit(1);
    }
    return (int)n;
}
static int ty_bytes(const char*ty){
    int ok=1; return size_checked(ty_bytes_w(ty,&ok),ok);
}
/* 对象尺寸（语义版，M3-3b B3-b）：ty_bytes_w 的同口径回退——ADT 正尺寸 → 数组按元素递归 → 布局表
 * 尺寸（空结构 size=0）→ 8；语义缺席按 8。给没有类型串的调用点用（成员布局）。尺寸解码入口
 * ty_bytes 的输入本身就是类型串（TRVO 导入 / 指针步长哨兵 / VMT 参数块），仍在。 */
static tri_wide obj_size_w(Type *t,int *ok){
    StructDef *sd;
    long long n;
    tri_wide es;
    if(!t) return 9;
    if(type_kind(t)!=TY_VOID&&type_size(t)>0) return (tri_wide)type_size(t);
    if(type_kind(t)==TY_ARRAY){
        n=type_array_len(t);
        if(n<=0||n>TRI_MAX_OBJ_BYTES){ *ok=0; return 0; }
        es=obj_size_w(type_base(t),ok);
        if(!*ok || es<=0 || n > TRI_MAX_OBJ_BYTES/es){ *ok=0; return 0; }
        return (tri_wide)n*es;
    }
    sd=struct_of(t);
    if(sd){
        if(sd->size<0 || sd->size>TRI_MAX_OBJ_BYTES){ *ok=0; return 0; }
        return sd->size;
    }
    return 9;
}
static int obj_size(Type *t){
    int ok=1; return size_checked(obj_size_w(t,&ok),ok);
}

    /* 0.1.16：原型返回类型/变参——
    per-file 编译与 imported 变参函数调用都要用（旧实现只有定义进 FNRETS） */

/* 函数 name 的返回类型串，同一口径；没见过的名字返回 NULL。 */
static const char *fn_ret_type_now(const char *name){
    int k;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) return symfn_rettype(k);
    for(k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name)) return SYM.PROTRETS[k];
    return NULL;
}

/* 函数声明/定义处的链接（C11 6.2.2p4/p7；2026-12-06 M2-2/S2）。此前原型表不记 static：`static int g(void);`
 * 之后的 `int g(void){…}` 被当外部导出，与另一 TU 的同名外部函数同链报假 duplicate function。
 *  - 原型带 static：登记为内部链接，只增不减（`extern` 原型不改已确定的链接）；若此前有过不带 static
 *    的原型或定义，是内外链接混用（UB）——照 clang 报错。原型表只收本源码里的原型，TRVO 导入的函数
 *    不在其中，所以「一个 TU 的外部 g 与另一个 TU 的 static g 并存」的合法写法不受影响。
 *  - 定义：原型登记过 static 就是内部链接；自带 static 而原型都没带 static，同样报错。 */
static int fn_defined_external(const char *name){
    for(int i=0;i<SYM.NFN;i++) if(symfn_has_fbody(i)&&!symfn_is_static(i)&&!strcmp(symfn_name(i),name)) return 1;
    return 0;
}
static int fn_link_static(const char *name,int fn_static){
    int seen=0, ps=0;
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)){ seen=1; ps=SYM.PROTSTATIC[i]; break; }
    if(ps) return 1;
    if(fn_static&&(seen||fn_defined_external(name))){
        cx_errorf("error: static declaration of '%s' follows non-static declaration\n",name);
    }
    return fn_static;
}



static Global* global_find(const char*name);

static const int GBASE = 200;            /* 全局区起始 tryte 地址（避开零页与低地址暂存） */
_Static_assert(sizeof(GBASE) == sizeof(int), "GBASE");
static int typeof_align_ok(const char*name){
    if(!name) return 1;
    for(int i=0;i<SYM.NALGN;i++) if(!strcmp(SYM.ALGN+(size_t)i*64,name)) return 0;
    { Global*ga=global_find(name); if(ga&&ga->align) return 0; }
    return 1;
}
static Global* global_find(const char*name){
    for(int i=0;i<SYM.NGLOB;i++) if(!strcmp(SYM.GLOBS[i].name,name)) return &SYM.GLOBS[i];
    for(int i=0;i<SYM.NHGLOB;i++) if(!strcmp(SYM.HGLOB[i].name,name)) return &SYM.HGLOB[i];
    return NULL;
}

/* 裸名字调用 name(...) 是不是经函数指针：解析期语法上分不出，按名字的可见声明判断——
 * 局部/形参的同名对象优先（遮蔽函数）；其次是本文件的定义/原型，那是函数；再是全局对象
 * （函数指针全局）；都不是 = 没声明过的外部函数，按未知签名放行。 */
static int fsem_via_fnptr(const char *name){
    if(ptype_is_param(name)) return 1;
    if(fn_ret_type_now(name)) return 0;
    return global_find(name)!=NULL;
}
static int is_weakg(const char*n){
    for(int i=0;i<SYM.NWEAKG;i++) if(!strcmp(SYM.WEAKG_NAMES[i],n)) return 1;
    return 0;
}
static void weakg_add(const char*n){
    GROW(SYM.WEAKG_NAMES,SYM.CAPWEAKG,SYM.NWEAKG,sizeof(char*));
    SYM.WEAKG_NAMES[SYM.NWEAKG++]=strdup(n);
}

/* T11 AMP 共享页窗口：guest 以 `int __amp_shared[N];`（N*9 ≤ 64 tryte）
 * 声明保留符号，地址固定在地址空间顶部窗口（双 VM 常量一致）。
 * 非 AMP 运行（单实例）窗口照常可读写——语义退化为普通内存。 */
/* 0.1.20：不能用 1<<20 表示 2^20——本征方言 << 是 ×3^k。
 * VM 内存 64 MiB（C/PyVM 同），AMP 共享窗固定地址空间顶部 64 tryte；
 * 编译器保留符号地址必须与 vm 的 MEMSZ-64 同步。 */
#define AMP_SHARED_BASE (67108864-64)
#define AMP_SHARED_SZ   64
static int amp_reserved(const char*n){ return !strcmp(n,"__amp_shared"); }

static Global* global_add(const char*name,char*ty,int size,Node*init,Type *adt){
    /* A3 同名合并（2026-11-22，C file-scope tentative/common 语义）：
     * - 双方均有初值 → 重复定义，诚实报错；
     * - 单方有初值 → 初值方为准（tentative 让位，槽共用）；
     * - 双方 tentative → 合并一块，尺寸取大。
     * 坑实录：旧实现同名全局各得一块独立存储且无报错——跨单元读写静默不同步
     * （R2 实证：库 GLOB hex=42 与主 tentative 零条目并存，两路读不一致）。 */
    Global*ex=global_find(name);
    if(ex){
        int ex_init=(ex->init!=NULL);
        int nw_init=(init!=NULL);
        if(ex_init && nw_init && !ex->weak){
            fprintf(stderr,"link error: duplicate global '%s'（双方均有初始化）\n",name);
            exit(1);
        }
        if(size>ex->size) ex->size=size;        /* common 模型：尺寸取大 */
        if(nw_init && (!ex_init || ex->weak)){  /* 弱让位：新强定义接管（弱标记清除） */
            ex->init=init; ex->weak=0;
        }
        if(adt) ex->adt=adt;                    /* 语义类型由声明处按构造给出（M2-3b C1-2）；空 = 保持原样 */
        return ex;
    }
    GROW(SYM.GLOBS,SYM.CAPGLOB,SYM.NGLOB,Global);
    Global*g=&SYM.GLOBS[SYM.NGLOB++];
    memset(g,0,sizeof(*g));
    /* 坑实录（T9b 根因）：ty 必须 strdup——TRVO 导入传栈上 char[128] 行缓冲，
       后续行复用即悬垂（类型变垃圾字节 → ty_bytes 塌成 9 → 数组全局互相
       重叠 → SD_E 常量被踩 → ec 初始化循环边界永假 → 直链自旋）。
       既有调用方（声明路径）早已 strdup，仅导入路径裸传——修在此处防御全部来路。 */
    g->name=strdup(name); g->ty=ty?strdup(ty):NULL; g->size=size; g->init=init;
    g->adt=adt;                                /* 声明处按构造给出；TRVO 导入处从线上的类型串取；其余为空 */
    /* ty 可为 NULL：HIR 装载（--hir）的全局只带语义类型 adt，不建类型串通道
       （STD-TRV-SELFHOST-03 的 bridge 棘轮）；.trv 产出路径不读 ty 串 */
    if(getenv("TRV_TYPE_ASSERT") && g->adt && size>0
       && (int)type_size(g->adt)!=size){
        fprintf(stderr,"TYPE MISMATCH global '%s' ty=%s size=%d adt=%u\n",
                g->name,g->ty,size,type_size(g->adt));
        exit(3);
    }
    if(amp_reserved(name)) g->addr=AMP_SHARED_BASE;   /* 保留符号：地址固定，见 assign_glob_addrs */
    return g;
}
/* 40-trit 字 -> 8 tryte 数据。不能用 v % 3^40 归一：guest 的 tri_wide=long
 * 是 40-trit 有符号容器，3^40 本身会回绕成 0（stage2 在第一个数值全局
 * PW 的 enc_word 处 SIGFPE 的根因）。逐位除 243 取余，负值按 C 截断
 * 余数归一，等价于 40-trit 补码的低 8 位。 */
static void enc_word(tri_wide v,unsigned char*d,int nbytes){
    tri_wide vv=v;
    for(int b=0;b<nbytes&&b<9;b++){
        tri_wide r=vv%243;
        if(r<0) r+=243;                 /* C 余数向零截断，负数要归一到 [0,243) */
        d[b]=(unsigned char)r;
        vv=(vv-r)/243;                  /* 关键：不能直接 vv/243——-1/243=0，
                                         * 会把 -1 编成 {242,0,...} 而不是全 2
                                         * （全局 static int x=-1; x<0 曾为假）。 */
    }
}
/* ===================== 静态初值的常量折叠 =====================
 * 文件作用域对象与 static 局部对象的初值必须是常量表达式。2026-12-04 前只认
 * 三种形态（整数字面量 / 取负字面量 / 取全局地址与数组名），`int *p=&g;`
 * `T *p=(T*)0;` `2+3` `(char*)"s"` `&a[2]` 一律报"必须是编译期常量"
 * （40 例基本形态探针仅 13 例可编译，tri-tcc 40/40）。这里按运行期指令
 * 同一口径折叠（见 emit_shl_k / N_BIN / N_CAST 处的注释）：
 *   + - * / %   值运算；DIV/REM 向零截断，除零报错
 *   & | ^       逐 trit min / max / (a+b) mod 3（TAND/TOR/XOR；操作数是 3^40
 *               补码的普通 3 进制数字串，不是平衡三进制数字）
 *   ~           逐 trit (2-t)（TNOT）
 *   << >>       ×3^k / ÷3^k 向零截断，k≥45 得 0
 *   比较 ! && ||  结果 0/1；三目按常量条件取支；cast 窄化同运行期
 * 地址常量：&全局 / 数组名 / &a[i] / &s.m / 成员数组 / 字符串字面量，可 ± 整数
 * （按被指对象尺寸缩放）。gen_glob_data 运行时全局与字符串地址已分配，直接写值。
 * 自举约束（L3）：折叠结果在宿主（__int128）与 guest（40-trit long）上必须
 * 逐值一致——这里不用 << & | ^ ~ 这些两端语义不同的运算符，只用 + - * / %
 * 与比较；中间值超出 40-trit 在宿主上诚实报错（guest 上本就回绕）。
 * 函数地址作初值（f / &f / (T)f，M2-3a B4）：记一条指向函数名的重定位，汇编结束、标签地址最终确定之后按
 * 标签地址回填（reloc_resolve）；TRVO 线上与对象地址同一条 RELOC 记录。仍不支持：函数地址参与算术或
 * 复合表达式、static 局部对象之间互相取址（gen_glob_data 时 LocVar 尚未建立）。 */
static Type *expr_type_adt(Node*n);
static int type_is_uint_t(Type*t);
static int is_known_fn(const char*name);
static int find_label(const char*n);
static tri_wide s_pow3(int k){ tri_wide p=1; while(k-->0) p*=3; return p; }
static tri_wide s_half(void){                     /* (3^40-1)/2 = 3^39 + Σ3^i(i<44) */
    tri_wide h=0; for(int i=0;i<39;i++) h=h*3+1;
    return s_pow3(39)+h;
}
/* 40-trit 补码的低 40 位 → 普通 3 进制数字（0..2）。负数靠"补 3 再取模"落到
 * 0..2：-1 → 全 2。与 enc_word 同一手法（宿主/guest 逐值一致）。 */
static void s_digits(tri_wide v,unsigned char*d){
    for(int i=0;i<40;i++){
        tri_wide r=v%3; if(r<0) r+=3;
        d[i]=(unsigned char)r;
        v=(v-r)/3;
    }
}
/* 数字串 → 有符号值。首位 0 即非负，Horner 累加不超上限；首位 1/2 为负数
 * （值 = 数字串 - 3^40），幅值 = Σ(2-d_i)3^i + 1，同样 Horner 累加——
 * 两端都不需要装下 3^40。 */
static tri_wide s_pack(const unsigned char*d){
    tri_wide acc=0;
    if(d[39]==0){
        for(int i=39;i>=0;i--) acc=acc*3+d[i];
        return acc;
    }
    for(int i=39;i>=0;i--) acc=acc*3+(2-d[i]);
    return -(acc+1);
}
/* mode 0=min(TAND) 1=max(TOR) 2=(a+b) mod 3(XOR) */
static tri_wide s_tritop(int mode,tri_wide a,tri_wide b){
    unsigned char da[40],db[40],dr[40];   /* TF40 */
    s_digits(a,da); s_digits(b,db);
    for(int i=0;i<40;i++){                     /* TF40 */
        int x=da[i],y=db[i];
        dr[i]=(unsigned char)(mode==0?(x<y?x:y):mode==1?(x>y?x:y):(x+y)%3);
    }
    return s_pack(dr);
}
static void s_fail(Node*n,const char*why){   /* exit(2) 收尾；_Noreturn 被
    selfhost C23 子集词法锁禁用（B 类 C11 关键字）——base-a2 该项按
    「std_lock 阻断」结项，显式 -Wimplicit-fallthrough 实测 0 */
    fprintf(stderr,"UNSUPPORTED: 全局初始化 '%s' 不是常量表达式：%s（kind=%d sym=%s）\n",
            SYM.current_glob_name?SYM.current_glob_name:"?",why,n->k,n->s?n->s:"?");
    exit(2);
}
static void s_range(Node*n,tri_wide v){
    tri_wide h=s_half();
    if(v>h||v<-h) s_fail(n,"中间值超出 40-trit");
}
/* 整数常量经 cast 到 ctt 之后的收窄：静态折叠的 N_CAST（s_static）与含浮点字面量的整数常量
 * 求值（s_ival，B4.5-a）共用这一份口径——此前这段内联在 s_static 的 N_CAST 分支里。 */
static tri_wide s_cast_narrow(Type*ctt,int from_float,tri_wide v){
    if(ty_has_ptr(ctt)) return v;             /* 指针 cast 无操作 */
    return conv_narrow_const(ctt,from_float,v);
}
/* 指针/数组操作数所指对象的尺寸（同 addr_of / N_BIN 运行期口径） */
static int s_elemsize(Node*pn){
    Type *t=expr_type_adt(pn);
    Type *et=t?type_base(t):NULL;
    int es=et?(int)type_size(et):8;   /* TF40 兜底 */
    return es>0?es:8;
}
static int s_static(Node*n,SVal*out);
/* 取左值表达式的地址（常量）：out = 对象地址 + 偏移 */
static int s_addrn(Node*lv,SVal*out){
    memset(out,0,sizeof(*out));
    if(lv->k==N_VAR){
        Global*g=global_find(lv->s);
        if(!g){
            if(is_known_fn(lv->s)) s_fail(lv,"函数地址参与算术或复合表达式作数据初值暂不支持（只支持 f / &f / 强转）");
            return 0;
        }
        out->sym=g; return 1;
    }
    if(lv->k==N_ADDR) return s_addrn(lv->e,out);
    if(lv->k==N_DEREF||lv->k==N_CAST) return s_static(lv->e,out);   /* *p 的地址 = p 的值；指针 cast 无操作 */
    if(lv->k==N_INDEX){
        Type *bt=expr_type_adt(lv->l);
        if(!(bt&&type_kind(bt)==TY_ARRAY)){       /* 指针常量[下标] */
            if(!s_static(lv->l,out)) return 0;
        } else if(!s_addrn(lv->l,out)) return 0;
        SVal ix; if(!s_static(lv->r,&ix)) return 0;
        if(ix.sym) s_fail(lv,"下标不是整数常量");
        out->v+=ix.v*s_elemsize(lv->l);
        return 1;
    }
    if(lv->k==N_MEMBER){
        Type *bt=expr_type_adt(lv->l);
        if(lv->arrow){ if(!s_static(lv->l,out)) return 0; if(bt) bt=type_base(bt); }
        else if(!s_addrn(lv->l,out)) return 0;
        int off=-1;
        TypeStruct *sd=bt?type_struct_info(bt):NULL;
        if(sd){
            for(int i=0;i<sd->nfields;i++)
                if(sd->fields[i].name&&!strcmp(sd->fields[i].name,lv->s)){
                    off=(int)sd->fields[i].offset; break;
                }
        }                                   /* C1-2 起结构体定义即登记进 Type ADT，串回退已死（桥接清零批） */
        if(off<0) s_fail(lv,"未知成员");
        out->v+=off;
        return 1;
    }
    return 0;
}
/* 常量表达式求值。返回 1 表示 out 有效；0 表示不是常量（调用方保留原报错）。 */
static int s_static(Node*n,SVal*out){
    memset(out,0,sizeof(*out));
    if(!n) return 0;
    switch(n->k){
    case N_NUM: out->v=n->numw; return 1;
    /* 字符串字面量 = 地址（strings_walk 已分配）。记下是哪条串：init_encode 据此写重定位
       （"…"+3 这类地址常量经这里折叠，sym 为空，只有这里知道它指向字符串）。 */
    case N_STR: SYM.SVAL_STRSYM=n->strsym; SYM.SVAL_STRADDR=n->straddr; out->v=n->straddr; return 1;
    case N_VAR: {
        { tri_wide cv; if(named_const(n->s,&cv)){ out->v=cv; return 1; } }   /* constexpr / 枚举常量 */
        Global*g=global_find(n->s);
        if(!g){
            if(is_known_fn(n->s)) s_fail(n,"函数地址参与算术或复合表达式作数据初值暂不支持（只支持 f / &f / 强转）");
            return 0;
        }
        { Type *t=expr_type_adt(n);
          if(t&&(type_kind(t)==TY_ARRAY||type_kind(t)==TY_STRUCT||type_kind(t)==TY_UNION)){
              out->sym=g; return 1;              /* 数组/结构体右值 = 首地址 */
          }
        }
        s_fail(n,"读取了非常量对象的值");
    }
    /* fall through */
    case N_ADDR: return s_addrn(n->e,out);
    case N_INDEX: case N_MEMBER: case N_DEREF: {
        Type *t=expr_type_adt(n);
        if(t&&(type_kind(t)==TY_ARRAY||type_kind(t)==TY_STRUCT||type_kind(t)==TY_UNION))
            return s_addrn(n,out);
        return 0;
    }
    case N_SIZEOF:
        { Type *sof=n->cx?n->cx->fty:NULL;   /* C2-c */
          if(sof) out->v=(tri_wide)type_size(sof);
          else { Type *st=expr_type_adt(n->e); out->v=st?(tri_wide)type_size(st):8; } }
        return 1;
    case N_CAST: {
        SVal in; if(!s_static(n->e,&in)) return 0;
        if(in.sym){ *out=in; return 1; }
        { Type*st=expr_type_adt(n->e);
          out->v=s_cast_narrow(expr_type_adt(n), st&&type_is_float_t(st), in.v); }
        return 1;
    }
    case N_UN: {
        SVal in; if(!s_static(n->e,&in)) return 0;
        if(in.sym){
            if(!strcmp(n->s,"-")||!strcmp(n->s,"!")||!strcmp(n->s,"~")) s_fail(n,"对地址做算术");
            *out=in; return 1;
        }
        tri_wide v=in.v;
        if(!strcmp(n->s,"-")) v=-v;
        else if(!strcmp(n->s,"!")) v=(v==0);
        else if(!strcmp(n->s,"~")){             /* TNOT：逐 trit (2-t) */
            unsigned char d[40]; s_digits(v,d);
            for(int i=0;i<40;i++) d[i]=(unsigned char)(2-d[i]);
            v=s_pack(d);
        }
        else if(strcmp(n->s,"+")) return 0;
        out->v=v; return 1;
    }
    case N_IF: {                                 /* 三目 cond ? a : b */
        SVal c; if(!s_static(n->cond,&c)||c.sym) return 0;
        return s_static(c.v?n->then:n->els,out);
    }
    case N_BIN: {
        const char*op=n->s;
        SVal l,r;
        if(!s_static(n->l,&l)||!s_static(n->r,&r)) return 0;
        int isadd=!strcmp(op,"+"), issub=!strcmp(op,"-");
        if(l.sym||r.sym){                        /* 地址 ± 整数 / 同对象地址相减 */
            if(!isadd&&!issub) s_fail(n,"地址只能参与 +/-");
            if(l.sym&&r.sym){
                if(!(issub&&l.sym==r.sym)) s_fail(n,"只有同一对象的地址才能相减");
                out->v=(l.v-r.v)/s_elemsize(n->l);
                return 1;
            }
            if(r.sym&&!isadd) s_fail(n,"整数不能减地址");
            {   SVal *a=l.sym?&l:&r, *b=l.sym?&r:&l;
                out->sym=a->sym;
                out->v=isadd?a->v+b->v*s_elemsize(l.sym?n->l:n->r)
                            :a->v-b->v*s_elemsize(l.sym?n->l:n->r);
            }
            return 1;
        }
        tri_wide av=l.v,bv=r.v;
        if(!strcmp(op,"&&")||!strcmp(op,"||")){
            out->v=!strcmp(op,"&&")?(av!=0&&bv!=0):(av!=0||bv!=0); return 1;
        }
        if(!strcmp(op,"<<")||!strcmp(op,">>")){
            if(bv<0) s_fail(n,"移位量为负");
            if(bv>4096) s_fail(n,"移位量过大");
            if(bv>=45||av==0){ out->v=0; return 1; }
            {   tri_wide p=s_pow3((int)bv);
                if(op[0]=='<'){
                    tri_wide lim=s_half()/p;
                    if(av>lim||av<-lim) s_fail(n,"左移结果超出 40-trit");
                    out->v=av*p;
                } else {
                    if(type_is_uint_t(expr_type_adt(n->l))&&av<0)
                        s_fail(n,"无符号负常量右移（需 3^40 补码原值，自举两端无法一致表达）");
                    out->v=av/p;                 /* SRA：÷3^k 向零截断 */
                }
            }
            return 1;
        }
        if(!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")){
            out->v=s_tritop(op[0]=='&'?0:op[0]=='|'?1:2,av,bv); return 1;
        }
        if((type_is_uint_t(expr_type_adt(n->l))||type_is_uint_t(expr_type_adt(n->r)))
           &&(av<0||bv<0)) s_fail(n,"无符号与负常量混合运算（需 3^40 补码原值）");
        if(!strcmp(op,"+")) out->v=av+bv;
        else if(!strcmp(op,"-")) out->v=av-bv;
        else if(!strcmp(op,"*")) out->v=av*bv;
        else if(!strcmp(op,"/")||!strcmp(op,"%")){
            if(bv==0) s_fail(n,"除数为零");
            out->v=!strcmp(op,"/")?av/bv:av%bv;
        }
        else if(!strcmp(op,"<")) out->v=av<bv;
        else if(!strcmp(op,">")) out->v=av>bv;
        else if(!strcmp(op,"<=")) out->v=av<=bv;
        else if(!strcmp(op,">=")) out->v=av>=bv;
        else if(!strcmp(op,"==")) out->v=av==bv;
        else if(!strcmp(op,"!=")) out->v=av!=bv;
        else return 0;
        /* 宿主 __int128 不回绕：值域检查即足够；guest 40-trit 回绕后值域仍
           "合法"，再用符号矛盾/整除关系兜住（两端同一判定，结论一致）。 */
        if(!strcmp(op,"+")&&((av>0&&bv>0&&out->v<0)||(av<0&&bv<0&&out->v>0))) s_fail(n,"加法结果超出 40-trit");
        if(!strcmp(op,"-")&&((av>=0&&bv<0&&out->v<0)||(av<0&&bv>0&&out->v>0))) s_fail(n,"减法结果超出 40-trit");
        if(!strcmp(op,"*")&&av!=0&&out->v/av!=bv) s_fail(n,"乘法结果超出 40-trit");
        s_range(n,out->v);
        return 1;
    }
    default: return 0;
    }
}
static void reloc_add(const char *gsym,int stridx,long long addend,unsigned char *d){
    if(!SYM.RELOC_CUR||!SYM.RELOC_BASE||!d||d<SYM.RELOC_BASE) return;
    GROW(SYM.RELOC,SYM.CAPRELOC,SYM.NRELOC,TReloc);
    SYM.RELOC[SYM.NRELOC].gname=SYM.RELOC_CUR; SYM.RELOC[SYM.NRELOC].off=(int)(d-SYM.RELOC_BASE);
    SYM.RELOC[SYM.NRELOC].stridx=stridx; SYM.RELOC[SYM.NRELOC].gsym=gsym; SYM.RELOC[SYM.NRELOC].addend=addend; SYM.NRELOC++;
}

/* 初始化表达式 -> tryte 数据。只接受编译期常量：
 *   标量/指针：整数常量（可负）；指针也可为字符串（strinit=1，地址后填）
 *   数组：{a,b,c} 逐元素；char 数组可整体 "abc"，不足补零（NUL 由 calloc 保证）
 *   其余常量表达式（算术/位运算/cast/地址常量）：交 s_static 折叠（见上）
 */
static Node*scalar_init_item(Node*init);       /* 定义在 addr_of 之前（标量复合字面量） */
static void istep_add(Type*adt,int off,Node*item){
    if(SYM.NISTEP>=SYM.CAPISTEP){
        SYM.CAPISTEP=SYM.CAPISTEP?SYM.CAPISTEP*2:64;
        SYM.ISTEPS=realloc(SYM.ISTEPS,(size_t)SYM.CAPISTEP*sizeof(InitStep));
        if(!SYM.ISTEPS){ fprintf(stderr,"trirv_cc: out of memory（初始化列表展开）\n"); exit(125); }
    }
    SYM.ISTEPS[SYM.NISTEP].adt=adt; SYM.ISTEPS[SYM.NISTEP].off=off; SYM.ISTEPS[SYM.NISTEP].item=item; SYM.NISTEP++;
}
/* 结构体的「初始化槽」（C11 6.7.9）：普通成员各占一槽；匿名 struct/union 成员的内部成员
   已注入本表（同一个 anon 组号），初始化时整体算一槽——匿名 union 只吃一个初始化式（落
   首成员），匿名 struct 按嵌套结构体的规则续填。 */
/* 槽的语义类型（M3-3b B2）：匿名组成员 → 匿名聚合体自身；其余 → 成员自己的类型。 */
static Type*slot_adt(StructDef*sd,int mi){
    int g=sd->m[mi].anon; return (g&&sd->anon_adt)?sd->anon_adt[g-1]:sd->m[mi].adt;
}
static int slot_off(StructDef*sd,int mi){
    int g=sd->m[mi].anon; return g?sd->anon_off[g-1]:sd->m[mi].off;
}
static int slot_next(StructDef*sd,int mi){
    int g=sd->m[mi].anon;
    if(g){ while(mi<sd->nm&&sd->m[mi].anon==g) mi++; return mi; }
    return mi+1;
}
/* 聚合体的标量叶子容量：数组 = 元素个数 × 元素容量；结构体 = 各槽容量之和（union 取
   首成员——无设计器时只初始化首成员）；标量 = 1；尺寸不可知（不完整数组）= -1。
 * M3-3b B2：只按 Type*（原类型串形参退役）；聚合体经 struct_of 反查布局表。 */
static int agg_cap(Type*adt){
    if(adt&&type_kind(adt)==TY_ARRAY){                 /* C2-e1：元素个数 = 尺寸比（不完整=0 → -1 同旧） */
        Type*et_t=type_base(adt);
        int es=(int)type_size(et_t); int c=es>0?(int)(type_size(adt)/es):0;
        if(c<=0) return -1;
        {   int ec=agg_cap(et_t); return ec<0?-1:c*ec; }
    }
    {   StructDef*sd=struct_of(adt);
        if(sd){
            if(sd->nm<=0) return 1;
            if(sd->is_union) return agg_cap(slot_adt(sd,0));   /* DEF-INIT-ANON-01：按首槽取（首成员可能是匿名组） */
            {   int n=0;
                for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)){
                    int c=agg_cap(slot_adt(sd,mi)); if(c<0) return -1; n+=c; }
                return n; } }
    }
    return 1;
}
/* 聚合体 adt（基址 off）内第 pos 个标量叶子的偏移与语义类型，pos ∈ [0, agg_cap(adt))。
 * M3-3b B2：只按 Type*（原返回类型串、经 str_intern 驻留的做法退役）。 */
static void agg_leaf(Type*adt,int off,int pos,int*loff,Type**lout){
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type*et_t=type_base(adt);
        int ec=agg_cap(et_t); int es=(int)type_size(et_t);
        agg_leaf(et_t, off+(ec>0?pos/ec:0)*es, ec>0?pos%ec:0, loff, lout);
        return;
    }
    {   StructDef*sd=struct_of(adt);
        if(sd){
            if(sd->is_union){ agg_leaf(slot_adt(sd,0), off+slot_off(sd,0), pos, loff, lout); return; }   /* DEF-INIT-ANON-01 */
            for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)){
                Type*sat=slot_adt(sd,mi);
                int c=agg_cap(sat); if(c<1) c=1;
                if(pos<c){ agg_leaf(sat, off+slot_off(sd,mi), pos, loff, lout); return; }
                pos-=c;
            } } }
    *loff=off; if(lout) *lout=adt;
}
/* 初始化项是否「整体作用于聚合体子对象 subty」：char 数组的字符串，或值类型为结构体/
   联合体/数组的表达式。花括号子列表不在此问（调用方按 N_INITLIST 直接判、递归展开）。 */
static int init_item_whole(Node*it,Type*subadt){
    if(it->k==N_STR){
        if(!(subadt&&type_kind(subadt)==TY_ARRAY)) return 0;
        {   Type*b=subadt; while(b&&type_kind(b)==TY_ARRAY) b=type_base(b);
            return b&&is_char_t(b); }
    }
    {   Type*t=expr_type_adt(it); TypeKind k=t?type_kind(t):TY_VOID;
        return k==TY_STRUCT||k==TY_UNION||k==TY_ARRAY; }
}

static int init_list_expand(Type*adt,int off,Node*list);   /* 前置：下面的游标助手与它互相递归 */
/* agg_cap 的「至少 1」版：游标推进时把尺寸不可知 / 0 字段的聚合体当一个叶子算。 */
static int agg_cap1(Type*adt){
    int c=agg_cap(adt); return c<1?1:c;
}
/* 聚合体 adt（基址 off）里含第 pos 个标量叶子的直接子对象（数组的元素 / 结构体的槽）：
 * *coff = 子对象基址偏移，*cat = 子对象类型，*cstart = 子对象首叶子在 adt 内的序号。
 * 没有子对象（标量）时 *cat = NULL。 */
static void agg_child(Type*adt,int off,int pos,int*coff,Type**cat,int*cstart){
    *cat=NULL;
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type*et_t=type_base(adt);
        int es=(int)type_size(et_t); int ec=agg_cap1(et_t);
        if(es<=0) return;
        int i=pos/ec;
        *coff=off+i*es; *cat=et_t; *cstart=i*ec; return;
    }
    {   StructDef*sd=struct_of(adt);
        if(sd){
            if(sd->is_union){ *coff=off+slot_off(sd,0); *cat=slot_adt(sd,0); *cstart=0; return; }
            int b=0;
            for(int mi=0;mi<sd->nm;mi=slot_next(sd,mi)){
                Type*sat=slot_adt(sd,mi);
                int c=agg_cap1(sat);
                if(pos<b+c){ *coff=off+slot_off(sd,mi); *cat=sat; *cstart=b; return; }
                b+=c;
            } } }
}
/* 字符串字面量能否整体初始化类型为 adt 的对象：C11 6.7.9p14 的「字符类型数组」——元素本身是 char 系。
 * init_item_whole 的串分支按最内层元素判（`char n[2][3]` 也算），那是「串占满一个槽」的判法；
 * 往里找落点时按一维判：`struct { char n[2][3]; } x = { "ab", "cd" };` 两个串分别落 n[0]、n[1]。 */
static int init_str_fits(Type*adt){
    return adt&&type_kind(adt)==TY_ARRAY&&is_char_t(type_base(adt));
}
/* 聚合体值能否整体落到类型为 cur 的子对象：字符串、数组类型的表达式照 init_item_whole 的判定；
 * 结构体 / 联合体值要求是同一个聚合体定义，否则继续往里找
 * （`struct { int x; struct { P p; int y; } w; } s = { 1, p0 };` 落到 w.p，不落到 w）。 */
static int init_whole_ok(Node*it,Type*cur){
    Type*et=expr_type_adt(it);
    TypeStruct*es=type_struct_info(et), *cs=type_struct_info(cur);
    if(!es) return 1;
    return cs==es;
}
/* 位置决策（不发射；解析期设计器路径的光标推进 cursor_step 与它共用同一份）。
 * 槽（sat，基址 soff）已填 pos 个叶子时，初始化项 it 落到哪里；返回推进后的 pos（≥ agg_cap1(sat) 即本槽填满）。
 * C11 6.7.9p17–20 的「下一个子对象」：
 *   · 标量 → 第 pos 个叶子（叶子项）；
 *   · 子列表 → 从 pos 开始的最大子对象（pos==0 是本槽；否则是恰好从 pos 开始的直接子对象；没有这样的
 *     子对象 = 子对象已填到一半，子列表只是这个叶子的花括号标量初始化式，6.7.9p11）；
 *   · 字符串 → 从 pos 起、顺着「恰好从 pos 开始」的子对象往里找，第一个 char 数组；
 *   · 聚合体值 → 同上，第一个与它同定义的聚合体；
 *   · 往里找不到落点的字符串 / 聚合体值 = 叶子项（`char *p` 成员 ← 字符串）。
 * *tgt / *toff = 目标子对象的类型与偏移，*whole = 1 整体项、0 叶子项（三个指针都可为 NULL）。
 * DEF-INIT-STR-01（2026-12-10）：此前整体项在 pos>0 时一律跳过本槽去填下一个（`struct P a[2] = { 1, "ab",
 * { 2, "c" } }` 把 "ab" 当标量存进 n[0]、把 {2,"c"} 丢给不存在的 a[2]），在 pos==0 时又只认「本槽」不往里找
 * （`struct { char n[3]; } s[2] = { "ab", "cd" }` 把串地址存进 n[0]）。 */
static int init_slot_place(Type*sat,int soff,int pos,Node*it,Type**tgt,int*toff,int*whole){
    Type*cur=sat; int coff=soff, cstart=0, rpos=pos;
    /* 三个出参各自独立判空：调用方有只传 whole 的（union 脱糖），出参的清零不能挂在别的指针上 */
    if(tgt){ *tgt=sat; *toff=soff; }
    if(whole) *whole=0;
    if(it->k==N_INITLIST){
        if(pos>0){
            Type*nt=NULL; int noff=0, ns=0;
            agg_child(sat,soff,pos,&noff,&nt,&ns);
            if(!nt||ns!=pos) return pos+1;
            if(tgt){ *tgt=nt; *toff=noff; }
            if(whole) *whole=1;
            return ns+agg_cap1(nt);
        }
        if(whole) *whole=1;
        return agg_cap1(sat);
    }
    for(;;){
        if(it->k==N_STR?init_str_fits(cur):(init_item_whole(it,cur)&&init_whole_ok(it,cur))){
            if(tgt){ *tgt=cur; *toff=coff; }
            if(whole) *whole=1;
            return cstart+agg_cap1(cur);
        }
        {   Type*nt=NULL; int noff=0, ns=0;
            agg_child(cur,coff,rpos,&noff,&nt,&ns);
            if(!nt||ns!=rpos) break;
            cur=nt; coff=noff; cstart+=ns; rpos=0; }
    }
    return pos+1;
}
/* 发射：按 init_slot_place 的落点追加 ISTEPS，返回推进后的 pos。 */
static int init_slot_item(Type*sat,int soff,int pos,Node*it){
    Type*tgt=sat; int toff=soff, whole=0;
    int np=init_slot_place(sat,soff,pos,it,&tgt,&toff,&whole);
    if(whole){
        if(it->k==N_INITLIST) init_list_expand(tgt,toff,it);
        else istep_add(tgt,toff,it);
    } else {
        int lo=0; Type*ladt=NULL;
        agg_leaf(sat,soff,pos,&lo,&ladt);
        if(it->k==N_INITLIST) init_list_expand(ladt,lo,it);   /* 叶子的花括号标量初始化式 */
        else istep_add(ladt,lo,it);
    }
    return np;
}

/* 展开 {…} → 追加到 ISTEPS；返回本次追加的起始下标。
 * M3-3b B2：只按 Type*（原类型串形参退役）；聚合体经 struct_of 反查布局表，槽的类型取 slot_adt。 */
static int init_list_expand(Type*adt,int off,Node*list){
    int n0;
    StructDef*sd;
    if(!list||list->k!=N_INITLIST||!list->lx) return SYM.NISTEP;
    if(SYM.IEXPAND_DEPTH==0&&SYM.ICONSUME_DEPTH==0) SYM.NISTEP=0;   /* 缓冲只按最大的一棵初始化树计；消费中的
                                                     循环还握着下标区间，此时嵌套展开只能追加 */
    SYM.IEXPAND_DEPTH++; n0=SYM.NISTEP;
    if((sd=struct_of(adt))!=NULL){             /* 结构体：按槽顺序（匿名聚合体整体一槽） */
        int mi=0, pos=0;                        /* mi=当前槽的首成员；pos=当前（聚合体）槽内已填的叶子数 */
        for(int i=0;i<list->lx->nitems;i++){
            Node*it=list->lx->items[i];
            if(it->k==N_INITLIST&&it->numw>0){   /* 成员跳转项（ADR-52 §4.5）：union 列表按列表顺序落到指定成员 */
                int jm=(int)it->numw-1; if(jm>=sd->nm) break;
                init_list_expand(slot_adt(sd,jm), off+slot_off(sd,jm), it);
                continue;
            }
            if(mi>=sd->nm) break;
            Type*sat=slot_adt(sd,mi); int soff=off+slot_off(sd,mi);
            pos=init_slot_item(sat,soff,pos,it);
            if(pos>=agg_cap1(sat)){ mi=slot_next(sd,mi); pos=0; }
        }
    } else if(adt&&type_kind(adt)==TY_ARRAY){   /* 数组：子列表/字符串/聚合体值归位，标量扁平续填 */
        Type*et_t=type_base(adt);
        int es=(int)type_size(et_t);
        int count=es>0?(int)(type_size(adt)/es):0;
        Node**items=list->lx->items; int ni=list->lx->nitems;
        if(is_char_t(et_t)&&ni>0&&items[0]->k==N_STR){
            /* C11 6.7.9p14：char 数组由字符串字面量初始化时花括号可省——`{ "ab" }` 整体落本数组，其后的项
               是多余项。声明最外层的这种写法由 unwrap_char_str 拆开；成员 / 元素位置的 `{ "ab" }`
               （`struct P a[2] = { 1, { "ab" } }`）此前走到下面的元素循环，被当成「首元素 = 串地址」。 */
            istep_add(adt,off,items[0]);
        } else if(count<=0||es<=0){                    /* 尺寸不可知：按最内层元素顺序铺 */
            Type*el_t=et_t;
            while(el_t&&type_kind(el_t)==TY_ARRAY) el_t=type_base(el_t);
            for(int i=0;i<list->lx->nitems;i++) istep_add(el_t, off+i*(int)type_size(el_t), list->lx->items[i]);
        } else {
            int idx=0, pos=0;
            for(int i=0;i<list->lx->nitems&&idx<count;i++){
                pos=init_slot_item(et_t,off+idx*es,pos,list->lx->items[i]);
                if(pos>=agg_cap1(et_t)){ idx++; pos=0; }
            }
        }
    } else {                                    /* 标量：花括号包着单个标量（`{7}`、`{{7}}`） */
        Node*it=scalar_init_item(list);
        if(it&&it->k!=N_INITLIST) istep_add(adt, off, it);
    }
    SYM.IEXPAND_DEPTH--;
    return n0;
}

/* 0.1.16：聚合初始化递归编码（数组/结构体/嵌套花括号）。
 * 字符串地址在本函数调用前已分配（main 中 strings_walk -> gen_glob_data）。 */
/* 标量叶子编码：_Bool 的静态初值归一到 0/1（`_Bool g = 5;` → 1） */
static void enc_scalar(Type*adt,tri_wide v,unsigned char*d,int size){   /* ty 形参随 bool 判定语义化而移除（C2-e1） */
    enc_word((adt&&type_kind(adt)==TY_BOOL)?(v!=0):v,d,size<9?size:9);   /* C2-e1 */
}
/* 字符串字面量作初始化式的约束检查（DEF-DIAG-STRLEAF-01；C11 6.7.9p2、p14）。落位的两条路径——运行期
 * gen_init_at、静态期 init_encode——动手之前都先过这一道，判据只有这一份：
 *   落点是 char 系数组 → 字符数（slen 含结尾 NUL，减 1）不得超过元素数，恰好装下字符时不要 NUL；
 *                        多维数组按第一行算（整个数组 ← 一个串只发生在声明最外层）；
 *   落点是指针         → 合法，存串地址（含指针数组的元素）；
 *   其余               → 不合。此前把串地址静默存进标量（char c = "abc" 得到的是地址的截断值）。
 * 两条路径对超长串本来就是截到容量、不越界，缺的只是诊断。本实现只有报错通道：clang 默认对超长只警告
 * （-pedantic-errors 才是错），这里按后者。没有语义类型的目标不判。返回 1 = 已报诊断，调用方不落位。 */
static int init_str_check(Type*tgt,Node*str){
    char pre[24]; int ln=str->numw>0?(int)str->numw:0;
    pre[0]=0; if(ln) snprintf(pre,sizeof pre,"L%d: ",ln);
    if(tgt&&type_kind(tgt)==TY_ARRAY){
        Type*in=tgt; while(in&&type_kind(in)==TY_ARRAY) in=type_base(in);   /* 最内层元素 */
        if(is_char_t(in)){
            Type*row=type_base(tgt); if(!(row&&type_kind(row)==TY_ARRAY)) row=tgt;
            int es=(int)type_size(in), cap=es>0?(int)(type_size(row)/es):0;
            if(str->slen-1>cap){
                cx_errorf("%serror: initializer-string for char array is too long (%d characters, array of %d)\n",
                          pre,str->slen-1,cap);
                return 1;
            }
            return 0;
        }
        tgt=type_base(tgt);                 /* 非 char 系元素的数组：串作为地址存进一个元素，看元素类型 */
    }
    if(!tgt) return 0;
    if(type_kind(tgt)==TY_PTR) return 0;
    {   char*tn=ty_print(tgt);
        cx_errorf("%serror: initializing '%s' with a string literal\n",pre,tn?tn:"?");
        free(tn); }
    return 1;
}
static int is_char_array_t(Type*t){
    Type*b=t;
    if(!t||type_kind(t)!=TY_ARRAY) return 0;
    while(b&&type_kind(b)==TY_ARRAY) b=type_base(b);
    return b&&is_char_t(b);   /* DEF-INIT-STR-02（2026-12-10）：char 系三种都认。此前只认 plain char，
                                 signed / unsigned char 数组的 "pq" 落到下面按串地址记重定位（link error: 重定位越界；
                                 结构体成员位置则截成 3 个 tryte 的错值）；运行期路径（gen_init_at）一直是按 is_char_t 判的 */
}
/* B4.5-a（DEF-FLOAT-STATIC-INIT-01）：静态初值的浮点常量求值。定义在 TF40 档位常量之后
 * （emit_fneg_raw 之后，与编译期 TF40 助手同处）。init_encode 按叶子目标类型分派到这里：
 *   目标是浮点类型          → s_fval：值 = TF40 raw
 *   初值子树里有浮点字面量  → s_ival：值 = 换算 / 截断后的整数
 * 两者都返回 1 表示 *out 有效；0 表示折叠不了，*why 给原因，调用方负责诊断。 */
static int fnum_in(Node*n);
static int s_fval(Node*n,tri_wide*out,const char**why);
static int s_ival(Node*n,Type*tgt,tri_wide*out,const char**why);
static void init_encode(Type*adt,Node*init,unsigned char*d,int size,
                        int *strinit,int cxinit){   /* C2-e1/B2：只按 Type*（声明处按构造）；cxinit 镜像运行期 P5 豁免 */
    if(!init) return;
    if(init->k==N_INITLIST){
        /* 与运行期同一份展开（部分花括号 / 扁平续填 / 字符串 / 聚合体值）；未列出的叶子
           由 calloc 保证为 0 */
        int n0=init_list_expand(adt,0,init), n=SYM.NISTEP;
        SYM.ICONSUME_DEPTH++;
        for(int i=n0;i<n;i++){
            InitStep st=SYM.ISTEPS[i];
            int sz=st.adt?(int)type_size(st.adt):8;   /* C2-e1；M3-3b B2：串兜底退役，无语义类型按未知尺寸 9 */
            if(st.off>=size) break;
            if(sz<1||st.off+sz>size) sz=size-st.off;
            init_encode(st.adt,st.item,d+st.off,sz,strinit,cxinit);
        }
        SYM.ICONSUME_DEPTH--;
        return;
    }
    if(init->k==N_COMPOUND){
        /* DEF-GLOB-CL-01：复合字面量按值作文件作用域初值（`struct S g=(struct S){1,2};`、
         * `char g=(char){300};`）。C11 6.5.2.5 的匿名对象与目标对象同型，初值就是它自己的
         * 初始化列表——剥掉节点后交给下面同一条静态展开路，不再另造存储。
         * 取址形态 `&(T){...}` 已在 gcl_lower_globals 里换成匿名全局名，不会走到这里。
         * 标准口径：项目目标语言是 STD-TRV-LANG-02 的 C23 目标集，此处按 C23 6.5.2.5
         * （该条自 C99 6.5.2.5 起未变）判；宿主参考列也必须用 -std=c23，不用 c11。 */
        Type *ct=expr_type_adt(init);
        Type *ca=ct?ct:adt;
        init_encode(ca,init->e,d,size,strinit,cxinit);
        return;
    }
    if(init->k==N_STR){
        if(init_str_check(adt,init)) return;   /* DEF-DIAG-STRLEAF-01：与运行期同一道检查 */
        if(is_char_array_t(adt)){   /* M3-3b B2：语义判定。DEF-INIT-STR-02：判据由只认 plain char 扩到 char 系（见 is_char_array_t） */
            for(int i=0;i<init->slen&&i<size;i++) d[i]=(unsigned char)init->s[i];
        } else {
            enc_word(init->straddr,d,size<9?size:9);
            reloc_add(NULL,init->strsym,0,d);
        }
        return;
    }
    { int bw;
      if(adt&&type_kind(adt)==TY_BITINT){ bw=adt->bit_width;   /* C2-f：语义版（原串解析退役，bs 随之不再读）；_BitInt 全局对象初值存原始位型 */
          tri_wide cv=0; int known=0;
          if(init->k==N_NUM){ cv=init->numw; known=1; }
          else { SVal sv; if(s_static(init,&sv)&&!sv.sym){ cv=sv.v; known=1; } }
          if(!known){
              fprintf(stderr,"UNSUPPORTED: _BitInt 全局初始化 '%s' 必须是整型常量表达式\n",
                      SYM.current_glob_name?SYM.current_glob_name:"?");
              exit(2);
          }
          enc_word(bitint_raw_const(cv,bw),d,size<9?size:9); return;
      } }
    if(!cxinit&&((adt&&type_is_float_t(adt))||fnum_in(init))){   /* B4.5-a：P5 复数载体延用整数载荷，其余目标走 TF40 求值 */
        tri_wide fv; const char*why=NULL; int ff=(adt&&type_is_float_t(adt))?1:0;
        if((ff?s_fval(init,&fv,&why):s_ival(init,adt,&fv,&why))){
            if(ff) enc_word(fv,d,size<9?size:9); else enc_scalar(adt,fv,d,size);
            return;
        }
        cx_errorf("error: 初始化 '%s'（数据偏移 %d tryte）：%s\n",
                  SYM.current_glob_name?SYM.current_glob_name:"?",(int)(d-SYM.RELOC_BASE),why?why:"不是常量表达式");
        return;
    }
    if(init->k==N_NUM){ enc_scalar(adt,init->numw,d,size); return; }
    if(init->k==N_UN&&!strcmp(init->s,"-")&&init->e->k==N_NUM){
        enc_scalar(adt,-init->e->numw,d,size); return;
    }
    if(init->k==N_VAR){ tri_wide cv;
        if(named_const(init->s,&cv)){ enc_scalar(adt,cv,d,size); return; } }
    {   /* 函数地址作初值（M2-3a B4）：f / &f / (T)f / (T)&f。函数地址到汇编结束才最终确定（窥孔优化会前移标签，
           导入单元的代码后拼），所以数据里先写 0、记一条指向函数名的重定位：reloc_resolve(0) 对它延后，
           汇编之后由 reloc_resolve(1) 按标签地址回填。 */
        Node*fv=init;
        while(fv->k==N_CAST) fv=fv->e;
        if((fv->k==N_ADDR||(fv->k==N_UN&&fv->s&&!strcmp(fv->s,"&")))&&fv->e->k==N_VAR) fv=fv->e;
        if(fv->k==N_VAR&&is_known_fn(fv->s)){ enc_scalar(adt,0,d,size); reloc_add(fv->s,-1,0,d); return; }
    }
    if(init->k==N_VAR || (init->k==N_UN&&!strcmp(init->s,"&")&&init->e->k==N_VAR)){
        Node*v = init->k==N_VAR ? init : init->e;
        if(is_known_fn(v->s)) s_fail(v,"函数地址参与算术或复合表达式作数据初值暂不支持（只支持 f / &f / 强转）");
        if(init->k==N_VAR){
            /* 裸全局名只有数组/结构体才是"首地址"常量。标量全局的**值**不是
               常量表达式（`int a=1; int b=a;`，GCC 报 initializer element is
               not constant）——旧路径不查类型，静默编成 b=&a（2026-12-04 根修）。 */
            Global*vg=global_find(v->s);
            int isaddr=0;
            if(vg){                         /* 语义类型取登记处的（C1-2）；取不到（不透明类型名等）才按布局串判 */
                Type *vt=vg->adt;
                if(vt) isaddr=(type_kind(vt)==TY_ARRAY||type_kind(vt)==TY_STRUCT
                               ||type_kind(vt)==TY_UNION);
                else isaddr=(is_array(vg->ty)||struct_of(vg->adt)!=NULL);
            }
            if(!isaddr) s_fail(v,"读取了非常量对象的值");
        }
        /* 逐元素记重定位（与下面常量折叠一支同一做法）。此前只把符号名经 addrsym 交给调用方、在对象的
           首地址补一条：静态指针数组的初始化表里写裸数组名 / 结构体名
           （static char *names[2] = {buf1, buf2};）时只有首元素拿到地址（还是最后那个名字），其余元素是 0。 */
        enc_scalar(adt,0,d,size);
        reloc_add(v->s,-1,0,d);
        return;
    }
    {   SVal sv;                                  /* 常量表达式折叠（s_static） */
        SYM.SVAL_STRSYM=-1;
        if(s_static(init,&sv)){
            tri_wide a=sv.v;
            if(sv.sym) a+=sv.sym->addr;           /* 地址常量：此时地址已分配 */
            enc_scalar(adt,a,d,size);
            if(sv.sym) reloc_add(sv.sym->name,-1,sv.v,d);
            else if(SYM.SVAL_STRSYM>=0) reloc_add(NULL,SYM.SVAL_STRSYM,sv.v-SYM.SVAL_STRADDR,d);
            SYM.SVAL_STRSYM=-1;
            return;
        }
    }
    fprintf(stderr,"UNSUPPORTED: 全局初始化必须是编译期常量（got kind=%d sym=%s）\n",
            init->k,init->s?init->s:"?");
    exit(2);
}
static void global_init_data(Type*adt,Node*init,unsigned char**out_data,
                             int size,int *strinit){
    unsigned char*d=calloc(1,(size_t)size);
    if(!d && size>0){ fprintf(stderr,"out of memory for global data (%s)\n",
                                SYM.current_glob_name?SYM.current_glob_name:"?"); exit(2); }
    SYM.RELOC_CUR=SYM.current_glob_name; SYM.RELOC_BASE=d;   /* init_encode 的重定位按它算偏移 */
    *strinit=0;
    init_encode(adt,init,d,size,strinit,0);   /* C2-e1；静态 P5 豁免已撤（W4.1d A1-b） */
    *out_data=d;
}
/* 地址分配与数据生成挪到 STRBASE 定义之后（见 "全局变量（续）"）。 */

/* S4：顶层同步——从出错声明的起点数花括号配平，向前跳到它的 ; 或函数体的 }。 */
static void top_resync(int start){
    int d=0;
    for(int i=start;i<LEX.IPOS;i++){
        if(tok_at(i)->s&&!strcmp(tok_at(i)->s,"{")) d++; else if(tok_at(i)->s&&!strcmp(tok_at(i)->s,"}")) d--; }
    while(!atk(TK_EOF)){
        if(at("{")) d++;
        else if(at("}")){
            if(d<=0){
                LEX.IPOS++;
                return;
            }
            d--;
        }
        else if(at(";")&&!d){
            LEX.IPOS++;
            return;
        }
        LEX.IPOS++;
    }
}
/* 形参的数组退化（C11 6.7.6.3p7）：说明符类型套上声明符维度之后要是数组，首维退化为指针、内层维度保留——
 * int a[5] → int*，int m[][3] → int[3]*。返回退化后的布局串；运行期维度（VLA）照旧记进 VMT。
 * 布局串按构造给出：声明符维度套在说明符类型的外层（dims_fold），整个类型是数组就取「指向首元素的指针」。
 * 数组别名再带维度时这一点才是关键——typedef int G[2][3]; int f(G x[2]) 的 x 是「2 个 G」退化的指针，
 * 即 int[2][3]*；按布局串拆分会把说明符自带的维度排到前面，得到 int[3][2]*。
 * 说明符自带的维度（抽象数组形参 int f(int[3])）只在说明符类型真是数组时才拆出来记下：别名是指向数组的
 * 指针（typedef int (*PA)[2][3]; int f(PA p)）时串是 int[2][3]*，它已经是指针，拆了会把行指针削成 int[3]*。
 * *psem：形参的语义类型，按构造给出——说明符类型套上声明符维度（运行期维度记成 VLA），整个类型是数组
 * 就取「指向首元素的指针」，否则就是说明符类型（星号已被 parse_type_adt 吸收在内）。
 * 单维数组形参因此 = 指向说明符类型的指针，对函数指针别名元素（typedef int (*F)(int); int f(F t[2])）保住签名。
 * 布局串仍从布局类型打印（pldt 套上声明符维度）：函数指针别名打印成 int*，上例的串是 int**；
 * 从语义类型打印会得到 ?**（函数类型在串里没有写法）。
 * 数组别名带运行期维度（typedef int G[2][3]; int f(int n, G m[n])）：m 是指向 G 的指针，布局串 int[2][3]*；
 * 内维也是运行期时（G m[n][k]）VMT 的元素大小取说明符类型的大小（此前按削掉维度的串取，别名全丢）。 */
static char *param_array_decay(Node *f, char *pt, Type *padt, Type *pldt, Type **psem){
    char dims[128]="";
    char *pbase=strdup(pt);
    int vrt=0, nsl=0;
    int srt[VMT_MAXD];                  /* 声明符维度是运行期的 */
    Node *vd[VMT_MAXD]; long long vs[VMT_MAXD]; long long sl[VMT_MAXD]; int vn=0;
    int pelem=padt?(int)type_size(padt):8;   /* 说明符类型的大小：VMT 最内层元素 */
    if(pelem<=0) pelem=8;
    if(!padt||type_kind(padt)==TY_ARRAY){ char*br0=strchr(pbase,'[');
        if(br0){ snprintf(dims,sizeof(dims),"%s",br0); *br0=0; } }
    while(accept("[")){                   /* [static N] / [const N]：限定词与 static 对退化后的指针无语义 */
        decl_array_quals(); char cnt[32]="";
        Node *dd=NULL; long long sc=-1; int rt=0;
        if(!at("]")){
            if(cur()->kind==TK_NUM){
                sc=(long long)cur()->numw; array_dim_text(cnt,sizeof(cnt));
            } else { dd=parse_expr(); rt=1; snprintf(cnt,sizeof(cnt),"0"); sc=-1; }
        }
        expect("]");
        if(nsl<VMT_MAXD){ sl[nsl]=sc; srt[nsl]=rt; nsl++; }   /* 声明符维度（书写顺序；空维 -1） */
        if(rt) vrt=1;                          /* 任一括号含运行期维度即 VLA 形参——含首维（int a[n][5] 内维静态：不注册 VMT 则形参走 is_vla 而 stride 槽不初始化 */
        if(nsl>=2){                       /* 声明符的首维退化为指针，只保留它的内层维度 */
            if(vn>=VMT_MAXD){ fprintf(stderr,"UNSUPPORTED: too many VLA dimensions\n"); exit(2); }
            vd[vn]=dd; vs[vn]=sc; vn++;
            if(rt) vrt=1;
        }
        char tmp[160]; snprintf(tmp,sizeof(tmp),"[%s]",cnt);
        strncat(dims,tmp,sizeof(dims)-strlen(dims)-1);
    }
    if(padt&&nsl<VMT_MAXD){             /* 语义类型：说明符类型套上声明符维度（外维在前） */
        Type *L=padt; int i;
        for(i=nsl-1;L&&i>=0;i--) L=type_array(CX.types,L,srt[i]?-1:sl[i],srt[i]?1:0);
        if(L&&type_kind(L)==TY_ARRAY) *psem=type_ptr(CX.types,type_base(L),0);
    }
    if(vrt){
        vmt_add_multi(f,f->fx->nparams,vn,pelem,vd,vs);
        char pbuf[256]; snprintf(pbuf,sizeof(pbuf),"%s*",pbase); pt=strdup(pbuf);
    } else if(dims[0]){
        int by_adt=0;
        if(padt&&pldt){                   /* 布局串从布局类型打印：与语义类型只差函数类型的写法 */
            Type *L=dims_fold(pldt,sl,nsl);
            if(L&&type_kind(L)==TY_ARRAY){
                char *ps=ty_print(type_ptr(CX.types,type_base(L),0));
                if(ps){ pt=ps; by_adt=1; }
            }
        }
        if(!by_adt){
            /* 去掉第一维（它退化为指针），其余维度保留 */
            char*first_end=strchr(dims,']');
            char rest[128]=""; if(first_end&&first_end[1]) snprintf(rest,sizeof(rest),"%s",first_end+1);
            char buf[256]; snprintf(buf,sizeof(buf),"%s%s*",pbase,rest);   /* pbase：抽象形态下 pt 自带 [..] */
            pt=strdup(buf);
        }
    }
    if(!*psem) *psem=padt;               /* 没有数组后缀：语义类型就是说明符类型 */
    free(pbase);
    return pt;
}
static void hoist_static_walk(Node*n,const char*fn);   /* M3-04-β：函数体解析完立即 hoist */
static void strings_collect(Node*n);                  /* M3-04-β：函数体字符串 occurrence */
static int defer_scan(Node*fbody,NodeFuncExt*fx);     /* M3-04-γ：deferred 预扫 */
static void fnret_add(Node*f);                        /* M3-04-δ：FNRETS 增量 */
static void lower_function_now(int fnsidx);    /* M3-04-δ：parse 期函数级下降（RFC-M4-04 去 Node* 形参） */
static int ast_depth_ok(Node *root);                 /* AST 深度单函数检查（定义在后） */
static void ast_release(Node *n,int keep);            /* AST 释放（定义在后） */
static void ast_release_flush(void);
/* M3-04-3a-2（堆门禁根修，证据：峰值 20,550,870 > 本批前 18,964,458，Δ+1,586,412）：
 * 函数体 Arena 的块容量不能取 ARENA_DEFAULT_CHUNK（4320 字 = guest 38,880 / host
 * 34,560 字节）。deferred 函数的 Arena 按归属模型活到最终 lower，64 个默认块在解析
 * 完成点（= 堆峰值点）常驻约 2.49M tryte，盖过按函数回收 EXT 的收益。函数体负载
 * 本身很小（设计探针：80,925 个节点共 520,808 字节，885 个函数均值约 0.6KB），
 * 块取默认块的 1/32（135 字：guest 1,215 tryte / host 1,088 字节对齐后）：常规函数
 * 一块够用，大函数由 Arena 追加下一块（guest 每块块头/对齐开销约 54 tryte）。deferred
 * 的 64 个 Arena 在峰值点因此只占约 80K tryte，而不是 2.49M。 */
#define FN_EXT_CHUNK ((size_t)135 * sizeof(void *))
/* —— DEF-DECL-MIX-01（2026-12-11）：同一声明里混写函数声明符 ——
 * C11 6.7 允许一条声明里既有对象声明符又有函数声明符：`struct S *p, f(void);` 声明对象 p
 * 与函数 f（f 的返回类型是**说明符类型** struct S，不是 struct S*——星号只属于 p）。
 * 此前顶层在 ',' 之后只认对象声明符（把 f 收成全局变量，紧接着在 '(' 上报
 * `expect ';' got '('`）；块作用域则整条声明无条 return，把已解析的对象静默丢掉
 * （`int a, f(void);` 之后用 a 报 undeclared）——明拒还能看见，静默丢声明更坏。
 * 定位（用户 2026-12-11 裁决）：**按 PARTIAL 处理**——合法形态一律正确编译、绝不新增 REJECT；
 * 块作用域的原型不登记（与既有单条块内原型同口径），计入 declmix 而不是报错。 */
/* ',' 之后的声明符是不是函数声明符：[星号与限定词序列] 标识符 '('。
 * `(*f)(void)` 不在此列——那是函数指针**对象**，at_complex_declarator() 已经接住。 */
static int top_fn_decl_ahead(void){
    int i=LEX.IPOS;
    for(;;){
        const char *s=tok_s(i);
        if(s&&!strcmp(s,"*")){ i++; continue; }
        if(s&&(!strcmp(s,"const")||!strcmp(s,"volatile")||!strcmp(s,"restrict"))){ i++; continue; }
        break;
    }
    return tok_kind(i)==TK_ID && tok_s(i+1) && !strcmp(tok_s(i+1),"(");
}
/* 顶层声明的容器：四条平行数组（64 槽预分配；收尾 decl_fit 收缩）。
 * 混写函数声明符时要把已收集的对象**提前提交**，提交后容器必须重建——否则后续声明符
 * 会写进已经 free 的数组（这正是「先提交再继续」最容易踩的坑）。 */
static void decl_container_init(Node *decl){
    decl->dx->dnames    =malloc(sizeof(char*)*64);
    decl->dx->dtypes    =malloc(sizeof(char*)*64);
    decl->dx->dinit     =malloc(sizeof(Node*)*64);
    decl->dx->dtypes_adt=malloc(sizeof(Type*)*64);
    decl->dx->ndecls=0;
}
static void decl_container_free(Node *decl){
    free(decl->dx->dnames); free(decl->dx->dtypes);
    free(decl->dx->dinit);  free(decl->dx->dtypes_adt);
    decl->dx->dnames=NULL; decl->dx->dtypes=NULL;
    decl->dx->dinit=NULL;  decl->dx->dtypes_adt=NULL;
    decl->dx->ndecls=0;
}
/* 原型登记（两条路共用）：① 常规原型路径——形参表已逐个解析出 ptypes / ptypes_adt；
 * ② 同一声明里混写的函数声明符——形参类型直接取自声明符文法给出的函数类型。
 * 去重按名字（重复原型只登记一次）；`static` 跟在非 static 原型 / 定义之后仍报错。
 * 形参类型数组归本表持有，活到进程结束（与常规路径同口径）。 */
static void proto_register(const char *name,const char *ret,Type *ret_adt,
                           int variadic,int nparams,char **ptypes,Type **ptypes_adt,int is_static)
{
    int k2, seen=0;
    for(k2=0;k2<SYM.NPROT;k2++) if(!strcmp(SYM.PROTOS[k2],name)){seen=1;break;}
    if(!seen){
        SYM.PROTOS=grow(SYM.PROTOS,&SYM.CAPPROT,SYM.NPROT,sizeof(char*));
        if(SYM.NPROT>=SYM.CAPPRET){SYM.CAPPRET=SYM.CAPPRET?SYM.CAPPRET*2:16;
            SYM.PROTRETS=realloc(SYM.PROTRETS,sizeof(char*)*SYM.CAPPRET);
            SYM.PROTVAR=realloc(SYM.PROTVAR,sizeof(int)*SYM.CAPPRET);
            SYM.PROTNP=realloc(SYM.PROTNP,sizeof(int)*SYM.CAPPRET);
            SYM.PROTSTATIC=realloc(SYM.PROTSTATIC,sizeof(int)*SYM.CAPPRET);
            SYM.PROTPT=realloc(SYM.PROTPT,sizeof(char**)*SYM.CAPPRET);
            SYM.PROTPT_ADT=realloc(SYM.PROTPT_ADT,sizeof(Type**)*SYM.CAPPRET);
            SYM.PROTRET_ADT=realloc(SYM.PROTRET_ADT,sizeof(Type*)*SYM.CAPPRET);}
        SYM.PROTOS[SYM.NPROT]=strdup(name);
        SYM.PROTRETS[SYM.NPROT]=strdup(ret?ret:"int");
        SYM.PROTRET_ADT[SYM.NPROT]=ret_adt;
        SYM.PROTVAR[SYM.NPROT]=variadic;
        SYM.PROTNP[SYM.NPROT]=nparams;
        SYM.PROTSTATIC[SYM.NPROT]=0;
        SYM.PROTPT[SYM.NPROT]=ptypes;
        SYM.PROTPT_ADT[SYM.NPROT]=ptypes_adt;
        k2=SYM.NPROT; SYM.NPROT++;
    }
    if(is_static){                     /* 此前有过非 static 的原型或定义 = 混用链接，报错 */
        if((seen&&!SYM.PROTSTATIC[k2])||fn_defined_external(name)){
            cx_errorf("error: static declaration of '%s' follows non-static declaration\n",name);
        }
        SYM.PROTSTATIC[k2]=1;               /* 只增不减：`extern` 原型不改已确定的链接 */
    }
}
/* 从函数类型登记原型：形参类型串由 ADT 打印（形参名对代码生成无意义，PROTPT 只存类型）。
 * noar=1（`f()` 无原型信息）时形参个数记 -1、两张形参类型表为 NULL——与常规路径同口径。 */
static void proto_register_ftype(const char *name,Type *fty,const char *ret_sp,int is_static,int noar)
{
    int np=noar?0:type_nparams(fty), i;
    char **pt=NULL; Type **padt=NULL;
    if(np>0){
        pt=malloc(sizeof(char*)*(size_t)np);
        padt=malloc(sizeof(Type*)*(size_t)np);
        if(!pt||!padt){ fprintf(stderr,"trirv_cc: out of memory（混写声明的原型形参表）\n"); exit(125); }
        for(i=0;i<np;i++){
            Type *q=type_param(fty,i);
            char *s=ty_print(q);               /* 经 ty_print 驻点：bridge 棘轮必须保持 0 */
            pt[i]=s?s:strdup("int");
            padt[i]=q;
        }
    }
    proto_register(name,ret_sp,type_ret(fty),type_variadic(fty),noar?-1:np,pt,padt,is_static);
}
/* 提交一条对象声明（声明符全部解析完、记号已在 ';'）：完整性检查、空首维回填、登记全局表、
 * 对齐与 constexpr、浮点语义。抽成函数是为了让「同一声明里混写函数声明符」能在中途提交
 * （`struct S *p, f(void);` 的 p 必须在 f 的原型登记之前落地）。 */
static void top_obj_commit(Node *decl,int decl_ln,int galign,int gconstexpr,int top_vol){
    for(int i=0;i<decl->dx->ndecls;i++){
        char*gty=decl->dx->dtypes[i];
        Type*gadt=decl->dx->dtypes_adt?decl->dx->dtypes_adt[i]:NULL;   /* C2-b：语义 kind 与 gty 同源 */
        atomic_array_check(gadt,decl_ln,decl->dx->dnames[i]);   /* M6：C11 原子数组禁 */
        { Type *ibad=incomplete_agg(gadt);          /* 对象类型必须完整（C11 6.7p7）；按语义类型判 */
          if(ibad){
            char *ib=ty_print(ibad);
            cx_errorf("L%d: error: variable '%s' has incomplete type '%s'\n",
                    cur_line(),decl->dx->dnames[i],ib?ib:"?"); free(ib);
          } }
        int gfill=0;                              /* 回填后的首维元素数（0 = 没有回填） */
        if(gadt&&type_kind(gadt)==TY_ARRAY){
            /* 未显式给维度且初始化为字符串/列表的：C 语义由初始化推断。
               我们的 dim_text 对空维度记 "0" —— 这里按初始化补齐。 */
            int cnt=(int)type_array_len(gadt); if(cnt<0) cnt=0;   /* M3-3b B3-b：语义首维（空维度记 -1 → 0） */
            Node*init=decl->dx->dinit[i];
            if(cnt==0&&init){
                if(init->k==N_STR) cnt=init->slen;   /* slen 含结尾 NUL；此前多算一个元素（M2-3a B3） */
                else if(init->k==N_INITLIST) cnt=init->lx->nitems;
            }
            if(cnt<=0){ fprintf(stderr,"UNSUPPORTED: 全局数组需要显式维度\n"); exit(2); }
            /* 0.1.16 勘误：空维度是**第一维**——必须就地替换 [0]，
               不能把 [n] 追加到末维（BINLV[][5] → 曾变 char*[5][10]，元素跨距/下标全错）。 */
            { char tmp[256]; snprintf(tmp,sizeof(tmp),"%s",gty);
              char *br=strchr(tmp,'['), *cl=br?strchr(br,']'):NULL;
              char buf[320];
              if(br&&cl){ *br=0; snprintf(buf,sizeof(buf),"%s[%d]%s",tmp,cnt,cl+1); }
              else snprintf(buf,sizeof(buf),"%s[%d]",gty,cnt);
              gty=strdup(buf); }
            gfill=cnt;
        }
        {   Type *gcdt=decl->dx->dtypes_adt[i];
            if(gcdt&&type_kind(gcdt)==TY_ARRAY&&type_array_len(gcdt)<0&&gfill>0)
                gcdt=type_array(CX.types,type_base(gcdt),gfill,0);   /* 空首维：按初始化式回填 */
            Global*gg=global_add(decl->dx->dnames[i],gty,0,decl->dx->dinit[i],gcdt);
            if(top_vol&&gg->adt) gg->adt=type_apply_volatile(gg->adt);
            if(galign){ (void)align_effective(decl->dx->dnames[i],galign,ty_align_of(gg->adt),0); gg->align=galign; }
            if(gconstexpr){
                tri_wide cv=0;
                if(!decl->dx->dinit[i]){
                    cx_errorf("error: constexpr variable '%s' requires an initializer\n",decl->dx->dnames[i]); decl->dx->dinit[i]=nnew(N_ERR);
                }
                if(decl->dx->dinit[i]->k!=N_STR&&decl->dx->dinit[i]->k!=N_INITLIST){
                    if(!const_eval(decl->dx->dinit[i],&cv)){
                        cx_errorf("error: constexpr variable '%s' must be initialized by a"
                                " constant expression\n",decl->dx->dnames[i]);
                    }
                    cexpr_add(decl->dx->dnames[i],cv);   /* 文件作用域条目：之后任何 sym_open/close 的基线都含它，不回收 */
                }
            }
            gg->weak = is_weakg(decl->dx->dnames[i]);
            if(getenv("TRV_ASM_DEBUG")&&gg->weak) fprintf(stderr,"[weakg] parse 标记 %s\n",decl->dx->dnames[i]); }
        if(LEX.FLOAT_SEEN&&!CX.diag.bad) fsem_init(decl->dx->dinit[i],
            decl->dx->dtypes_adt?decl->dx->dtypes_adt[i]:NULL,decl_ln);   /* TRV-TEMP-FLOAT-GUARD：全局初值；出过错的声明不走查 */
    }
    decl_container_free(decl);
}
static void parse_program(void){
    int TOP_VOLATILE = 0;   /* 原文件级 static，仅本函数先写后读：下放为局部（M2-2/S3）*/
    int PARAM_VOL = 0;   /* 原文件级 static，仅本函数先写后读：下放为局部（M2-2/S3）*/
    int top_start=0;
    while(!atk(TK_EOF)){
        if(CX.diag.bad){                      /* S4：上一个顶层声明出过错——没在 ; 或 } 上收尾才同步到声明边界 */
            Token*pv=LEX.IPOS>top_start?tok_at(LEX.IPOS-1):NULL;
            if(top_start==LEX.IPOS||!(pv->s&&(!strcmp(pv->s,";")||!strcmp(pv->s,"}")))) top_resync(top_start);
            CX.diag.bad=0;
            if(atk(TK_EOF)) break;         /* 同步恰落在文件尾：不再多走一轮 */
        }
        top_start=LEX.IPOS;
        tok_release();                           /* 1b-1-release：上一顶层声明已消费的段可回收 */
        if(getenv("TRV_TOP")) fprintf(stderr,"[top] '%s' kind=%d\n",cur()->s,cur()->kind);
        skip_attr();                         /* [[noreturn]] void f(…) / [[deprecated]] int x; */
        if(at("_Static_assert")||at("static_assert")){ int ln=cur_line(); take(); parse_static_assert(ln); continue; }
        if(at("typedef")){
            take();
            if(getenv("TRV_TOP")) fprintf(stderr,"[typedef] cur='%s' IPOS=%d\n",cur()->s,LEX.IPOS);
            /* 声明符文法（M2-3a B1，与块作用域同一套）：函数指针 typedef int (*F)(int);、函数类型
             * typedef int F(int);（别名登记 TY_FUNC）、数组别名 typedef int A[3];、指针别名、
             * 多声明符 typedef int *P, A[2], (*FP)(void);。布局类型串与旧口径相同（函数指针 "int*"），
             * 语义类型带签名——此前形如 ( * 名 ) 的只记 "int*"、签名解析完就丢。 */
            Type *tdadt=NULL, *tdldt=NULL;   /* 说明符的语义类型 / 布局类型 */
            int td_nstars=0;
            char tdbase[256];             /* 吸收星号之前的说明符串：其余声明符的基类型 */
            char *tdreal=parse_type_adt(&tdadt,&tdldt,&td_nstars,tdbase);
            Type *tdbase_adt=type_peel_ptr(tdadt,td_nstars);
            Type *tdbase_ldt=type_peel_ptr(tdldt,td_nstars);
            int tdfirst=1;
            for(;;){
                DclInfo tddi;
                Type *db=tdfirst?tdadt:tdbase_adt, *db_l=tdfirst?tdldt:tdbase_ldt;
                /* 出错即离开：错误已报，记号停在出错处，交给 parse_program 循环头同步到声明边界 */
                if(!decl_parse_dcl(db,db_l,0,0,&tddi)) break;
                if(!strcmp(tdfirst?tdreal:tdbase,"auto")){
                    cx_errorf("L%d: error: 'auto' cannot be used in a typedef\n",cur_line());
                }
                if(!accept(",")){
                    expect(";");
                    { SymEnt*e=sym_put(tddi.name,SK_TYPEDEF);   /* B7-d：文件级别名（stamp −1，永不截断） */
                      e->adt=tddi.fty?tddi.fty:tddi.type; e->ladt=tddi.ltype; }
                    break;
                }
                { SymEnt*e=sym_put(tddi.name,SK_TYPEDEF);
                  e->adt=tddi.fty?tddi.fty:tddi.type; e->ladt=tddi.ltype; }
                tdfirst=0;
            }
            if(getenv("TRV_TOP")) fprintf(stderr,"[alias] real='%s' nm='%s'\n",tdreal,cur()->s);
            continue;
        }
        /* DEF-TOPDECL-01（2026-12-09）：这里原有 enum 与 struct/union 两个特判分支，把关键字开头的
         * 定义当纯类型声明吃掉后 continue，定义后带声明符的写法（`struct S { int a; } s;`、
         * `enum E { A } e;`、`enum E e;`）于是报 "expect ';'"。带 static 等前缀的同一写法走下面的
         * 通用声明路径一直正常，说明 parse_type 本就支持这些形态——特判删除，统一走通用路径；
         * 纯类型声明由下面「at(";") && LAST_TYPE_TAGGED」一支收尾。 */
        Type *ret_adt=NULL;                    /* 说明符的语义类型（M2-3a B1） */
        Type *ret_ldt=NULL;                    /* 说明符的布局类型（M2-3b C1） */
        int ret_nstars=0;                      /* 类型名之后吸收的星号个数（首声明符的 '*' 已并入 ret） */
        char ret_spec_base[256];              /* 吸收星号之前的说明符串：其余声明符的基类型 */
        char*ret=parse_type_adt(&ret_adt,&ret_ldt,&ret_nstars,ret_spec_base);
        Type *ret_spec_adt=ret_adt;            /* 说明符的语义类型留一份：括号声明符会把 ret / ret_adt 换成
                                                 首声明符的类型 */
        int fn_static=SYM.LAST_TYPE_STATIC;     /* 函数定义带 static：TRVO 导出时不进全局命名空间 */
        TOP_VOLATILE=SYM.LAST_TYPE_VOLATILE;
        /* C11 _Alignas（2026-12-05）：文件作用域对象的原始请求值；降对齐在此即报
         * （生效对齐到 assign_glob_addrs 统一算）。函数声明带 _Alignas 无对象语义，忽略。 */
        int galign=SYM.LAST_TYPE_ALIGN;
        int gconstexpr=SYM.LAST_TYPE_CONSTEXPR;   /* C23 constexpr（文件作用域对象） */
        if(is_auto_t(ret_adt)){
            cx_errorf("L%d: error: 'auto' is not allowed at file scope (C23 6.9.2p1)\n",cur_line());
        }
        if(at(";")&&SYM.LAST_TYPE_TAGGED&&!ty_has_ptr(ret_adt)&&!(ret_adt&&type_kind(ret_adt)==TY_ARRAY)){   /* M3-3b B4-a：语义判定 */
            /* 纯类型声明（无声明符）：struct S; / union U;——此前落进对象声明路径，
             * 把下一行当声明符报 "expect ';' got …"（改动前基准即如此）。 */
            take(); continue;
        }
        skip_attr();
        /* 括号声明符（M2-3a B1）：int (*gp)(void); / int (*gp)(void) = 0; / int (*tab[2])(int), (*p)(void);
         * F *fp;（F 是函数类型别名）——声明符文法 decl_parse_dcl，语义类型带签名（此前字面匹配 ( * 名 )、
         * 跳过参数表、一律记 "int*"）。两种写法是函数定义：
         *   int (*f)(形参表) { … }      —— 名字外的括号只是写法：f 就是返回 ret 的函数，形参表走常规路径；
         *   int (*f(形参表)) { … }      —— f 返回 ret*（*f(…) 的类型是 ret）。两种写法的形参都由常规路径登记。 */
        int gvia=0;                             /* 1 = 首声明符已由文法解析完：gname_gram / ret 已是它的 */
        int fn_lp_end=-1, dcl_end=0;          /* 括号写法的函数：形参表解析完后记号跳到 dcl_end */
        char *gname_gram=NULL;
        Type *gobj_adt=NULL;                   /* 首声明符的语义类型（空 = 登记时按布局串取） */
        if(at("(")&&tok_s(LEX.IPOS+1)&&!strcmp(tok_s(LEX.IPOS+1),"*")
           &&tok_kind(LEX.IPOS+2)==TK_ID&&tok_s(LEX.IPOS+3)&&!strcmp(tok_s(LEX.IPOS+3),")")
           &&tok_s(LEX.IPOS+4)&&!strcmp(tok_s(LEX.IPOS+4),"(")&&params_then_body(LEX.IPOS+4)){
            /* int (*f)(形参表) { 函数体 }：名字外的括号只是写法，f 就是返回类型为 ret 的函数。
               形参表交给下面的常规路径登记——此前整个声明符靠字面匹配，参数表被跳过、f 成了无形参函数
               （函数体用到形参即报未声明）。__libc_start_main 即此形态。 */
            take(); expect("*");
            gname_gram=take_name(cur_line());
            expect(")");
            gvia=1;
        } else if(at_complex_declarator()||(ret_adt&&type_kind(ret_adt)==TY_FUNC&&!fn_alias_direct())){
            DclInfo gdi;
            if(!decl_parse_dcl(ret_adt,ret_ldt,0,0,&gdi)) continue;   /* 已报错：循环头同步到声明边界 */
            if(gdi.fty){
                /* 声明的是函数（int (*six(void)) {…} 按 C 是「返回 int* 的函数」——*six(void) 是 int，
                 * 此前一律当成返回 int）。返回类型取折叠后的串；形参表交回下面的常规路径登记：
                 * 记号退回到它自己的形参表（文法记下了位置），常规路径解析完形参再跳到声明符末尾。 */
                gname_gram=(char*)gdi.name;
                ret=gdi.lty;
                ret_adt=gdi.fty?type_ret(gdi.fty):ret_adt;   /* 返回类型的语义类型：返回函数指针时带签名 */
                fn_lp_end=gdi.fn_lp_end; dcl_end=gdi.end;
                LEX.IPOS=gdi.fn_lp;
                gvia=1;
            }
            gname_gram=(char*)gdi.name; ret=gdi.lty;
            gobj_adt=gdi.type;                  /* 空首维的回填在收尾处（只换最外层的长度） */
            gvia=1;
        }
        char*name=gvia?gname_gram:take_name(cur_line());
        skip_attr();
        /* 全局声明：type name ; / type name = init ; / type name[N] ... ;
         * type name, name2 ;   （函数则下一个 token 是 "("） */
        if(!at("(")){
            /* 顶层声明：首个名字已在上面 take()。此处处理它的维度/初始化，
             * 以及后续 `, name` 声明（每个名字可带自己的维度）。 */
            char*base_ty=strdup(ret);
            char gbase[256]; memcpy(gbase,ret_spec_base,sizeof(gbase));
            int gfirst=1, gpend=0;
            int decl_ln=cur_line();         /* 声明首行（全局初值的语义诊断用） */
            /* 栈上的临时声明容器（k 为 0 即 N_NUM，只借 dx 的平行数组用）：负载也在栈上 */
            NodeDeclExt dext={0}; Node dmy={0}; Node*decl=&dmy; decl->dx=&dext;
            decl_container_init(decl);
            char*gn=name;                       /* 首个名字（已在 746 行取过） */
            /* 括号声明符（M2-3a B1）：首声明符若已由文法解析完，语义类型在 gobj_adt；',' 之后再遇括号声明符
             * （int a, (*fp)(void);）同样走文法。gadt_cur / gty_gram 在循环里从 ',' 分支传到下一轮。 */
            Type *gbase_adt=type_peel_ptr(ret_spec_adt,ret_nstars);   /* 其余声明符的基类型（语义） */
            Type *gbase_ldt=type_peel_ptr(ret_ldt,ret_nstars);       /* 对应的布局类型 */
            Type *gadt_cur=gvia?gobj_adt:ret_adt;    /* 首声明符的语义类型（空 = 给不出） */
            char *gty_gram=NULL;
            int gstars=ret_nstars;               /* 当前声明符在类型名之后吸收的星号数 */
            for(;;){
                char*gty;
                int gnd=0;                       /* 当前声明符的维度数 */
                Dims gd; dims_init(&gd);         /* 当前声明符的维度（书写顺序） */
                Type *glt=NULL;                 /* 说明符类型自身是数组时的布局基类型（维度按构造叠加） */
                if(gfirst){ gty=base_ty; glt=dcl_arr_base(ret_ldt,0); gfirst=0; }
                else if(gty_gram){ gty=gty_gram; gty_gram=NULL; }
                else {
                    gty=strdup(gbase); gstars=gpend;
                    for(int k=0;k<gpend;k++){ char b2[256]; snprintf(b2,sizeof(b2),"%s*",gty); gty=strdup(b2); }
                    glt=dcl_arr_base(gbase_ldt,gpend);
                    gadt_cur=gbase_adt;         /* 其余声明符：说明符的基类型套上自带的星号 */
                    for(int k=0;k<gpend&&gadt_cur;k++) gadt_cur=type_ptr(CX.types,gadt_cur,0);
                }
                for(;;){
                    if(at("[")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"[")){ skip_attr(); continue; }  /* [[attr]] */
                    if(!at("[")) break;
                    take(); gnd++; char cnt[32]="";
                    if(!at("]")) array_dim_text(cnt,sizeof(cnt));   /* 空维度 [] */
                    expect("]");
                    dims_push(&gd,*cnt?(long long)atoi(cnt):-1);
                    char buf[256]; snprintf(buf,sizeof(buf),"%s[%s]",gty,cnt);
                    gty=strdup(buf);
                }
                /* 说明符类型是数组别名（typedef int G[2][3]; G x[2];）：x 是 2 个 G，int[2][2][3] */
                if(glt&&gd.n){ char *ps=dims_print(glt,gd.v,gd.n); if(ps) gty=ps; }
                /* 语义类型按构造给出（M2-3b C1-2）：说明符类型套上声明符的维度，不再从布局串反推 */
                if(gadt_cur&&gd.n) gadt_cur=dims_fold(gadt_cur,gd.v,gd.n);
                dims_free(&gd);
                Node*init=NULL;
                if(accept("=")){ SYM.INIT_TY_ADT=gadt_cur; init=parse_initval(); SYM.INIT_TY_ADT=NULL; }   /* C2-e2：gadt_cur = 维度折叠后的语义类型 */
                if(init) init=unwrap_char_str(init,gadt_cur?type_is_char_array(gadt_cur)   /* static char g[] = {"abc"} */
                     :spec_is_char_array(decl->dx->ndecls==0?ret_spec_adt:gbase_adt,gstars,gnd));
                ptr_init_check(gadt_cur,init,decl_ln);
                decl->dx->dnames[decl->dx->ndecls]=gn;
                decl->dx->dtypes[decl->dx->ndecls]=gty;
                decl->dx->dinit [decl->dx->ndecls]=init;
                decl->dx->dtypes_adt[decl->dx->ndecls]=gadt_cur;
                decl->dx->ndecls++;
                if(!accept(",")) break;
                /* DEF-DECL-MIX-01：逗号之后可能是**函数声明符**（T *p, f(void), g(int);）。
                   它们不是对象，登记进原型表即可；已收集的对象声明符要先提交（C 里同一声明的
                   每个声明符各自独立：p 是对象、f 是函数，f 的返回类型取说明符基类型，不含 p 的 '*'）。
                   只登记、绝不因「混写」报错——这是「按 PARTIAL 处理」的落点。 */
                {
                    int gfn_end=0;
                    while(top_fn_decl_ahead()){
                        DclInfo gdi2;
                        int gnoar;
                        if(!decl_parse_dcl(gbase_adt,gbase_ldt,0,0,&gdi2)){ gfn_end=1; break; }
                        if(!gdi2.fty) break;                 /* ahead 已判「名字 (」；空签名交回下面的常规路径 */
                        if(decl->dx->ndecls>0) top_obj_commit(decl,decl_ln,galign,gconstexpr,TOP_VOLATILE);
                        if(tok_s(gdi2.fn_lp_end)&&!strcmp(tok_s(gdi2.fn_lp_end),"{")){
                            /* 带函数体的形态（`int *p, f(void){ … }`）：这不是原型，是**函数定义**——
                               交回顶层常规路径（形参表 / 函数体 / hoist / 下降都在那里）。
                               返回类型取声明符折叠出的 fty：`*f(void)` 是「返回 int* 的函数」，
                               不能用说明符基类型。记号回退到它自己的形参表。 */
                            char *grt=ty_print(type_ret(gdi2.fty));
                            ret=grt?grt:strdup("int");
                            ret_adt=type_ret(gdi2.fty);
                            name=(char*)gdi2.name;
                            LEX.IPOS=gdi2.fn_lp;
                            goto top_fn_begin;
                        }
                        { const char *gfr=ty_print(type_ret(gdi2.fty));
                          gnoar=(gdi2.fn_lp>0&&tok_s(gdi2.fn_lp+1)&&!strcmp(tok_s(gdi2.fn_lp+1),")"));
                          proto_register_ftype(gdi2.name,gdi2.fty,gfr,fn_static,gnoar);
                          free((char*)gfr); }
                        decl_container_init(decl);           /* 提交后容器已释放：重建，后续声明符还要往里写 */
                        if(!accept(",")){ gfn_end=1; break; }
                    }
                    if(gfn_end) break;
                }
                if(at_complex_declarator()||(gbase_adt&&type_kind(gbase_adt)==TY_FUNC&&!fn_alias_direct())){
                    DclInfo gdi2;
                    if(!decl_parse_dcl(gbase_adt,gbase_ldt,0,0,&gdi2)) break;  /* 已报错：停在原地，由 expect(";") 收尾 */
                    if(gdi2.fty){
                        cx_errorf("L%d: error: function '%s' has no parameter list written after its name\n",
                                  cur_line(),gdi2.name?gdi2.name:"?");
                        break;
                    }
                    gty_gram=gdi2.lty; gn=(char*)gdi2.name;
                    gadt_cur=gdi2.type;           /* 空首维的回填在收尾处（只换最外层的长度） */
                } else {
                    gpend=0; while(accept("*")) gpend++;
                    while(accept_qual()){ }               /* int a, * restrict b; */
                    gn=take_name(cur_line());                   /* 下一声明的名字 */
                    gadt_cur=NULL;
                }
            }
            expect(";");
            top_obj_commit(decl,decl_ln,galign,gconstexpr,TOP_VOLATILE);
            continue;
        }
top_fn_begin:                           /* DEF-DECL-MIX-01：混写的函数定义从这里接回常规路径 */
        expect("(");
        int noar = at(")");                  /* `f()`：形参个数未知（C 无原型声明） */
        Node*f=nnew(N_FUNC); f->fx->rettype=ret; f->fx->ret_adt=ret_adt; f->s=name; f->fx->is_static=fn_link_static(name,fn_static);
        /* DEF-PARAM-01（2026-12-10）：三张形参表原各按 32 分配、写入无边界检查——第 33 个形参起堆越界 + 栈越界
         * （padts 原是栈数组 Type *[32]），33–64 个报 internal、≥100 个编译器段错误。改成同步按需翻倍。 */
        int pcap=32;                      /* 三张表的公共容量 */
        f->fx->ptypes=malloc(sizeof(char*)*(size_t)pcap);
        f->fx->params =malloc(sizeof(char*)*(size_t)pcap);
        Type **padts=malloc(sizeof(Type*)*(size_t)pcap);   /* 各形参的语义类型，形参表读完后按个数分配登记 */
        if(!f->fx->ptypes||!f->fx->params||!padts){ fprintf(stderr,"trirv_cc: out of memory（形参表）\n"); exit(125); }
        if(!at(")")){
            int void_only = (ret_adt&&type_kind(ret_adt)==TY_VOID) && at("void")   /* C3b：语义判定 */
                            && tok_at(LEX.IPOS+1)->s && !strcmp(tok_at(LEX.IPOS+1)->s,")");
            if(void_only) take();              /* 吃掉 void，留给 expect(")") */
            if(!void_only){
                do{
                    char anbuf[32];
                    if(accept("...")){ f->fx->variadic=1; break; }
                    if(at("void") && tok_at(LEX.IPOS+1)->s && !strcmp(tok_at(LEX.IPOS+1)->s,")")) {
                        take(); break;                     /* (void) 形参表：lookahead 再吃 */ 
                    }
                    if(f->fx->nparams>=pcap){      /* DEF-PARAM-01：三张表同步翻倍（写在任何一个形参之前） */
                        char **nt,**nn; Type **na;
                        pcap*=2;
                        nt=realloc(f->fx->ptypes,sizeof(char*)*(size_t)pcap);
                        nn=realloc(f->fx->params, sizeof(char*)*(size_t)pcap);
                        na=realloc(padts,          sizeof(Type*)*(size_t)pcap);
                        if(!nt||!nn||!na){ fprintf(stderr,"trirv_cc: out of memory（形参表扩容）\n"); exit(125); }
                        f->fx->ptypes=nt; f->fx->params=nn; padts=na;
                    }
                    Type *padt=NULL, *pldt=NULL;    /* 形参说明符的语义类型 / 布局类型 */
                    char*pt=parse_type_adt(&padt,&pldt,NULL,NULL);
                    PARAM_VOL=SYM.LAST_TYPE_VOLATILE;
                    padts[f->fx->nparams]=NULL;
                    Type *psem=NULL;                 /* 形参的语义类型：说明符与声明符按构造给出（C1-2） */
                    /* 函数类型的形参按 C 语义调整成函数指针（C11 6.7.6.3p8）。别名的布局串只是返回类型的串
                     * （"int"），此前这个形参被静默当成 int；这里补上指针层。 */
                    if(padt&&type_kind(padt)==TY_FUNC){
                        char pb[256]; snprintf(pb,sizeof(pb),"%s*",pt); pt=strdup(pb);
                        padt=type_ptr(CX.types,padt,0);
                    }
                    /* 括号声明符形参（M2-3a B1）按括号之后有没有函数后缀分两路（param_fn_suffix）：
                     * 有 = 函数指针，走下面的声明符文法；没有 = 指向数组的指针 (*p)[m][k]，运行期维度
                     * 留给 VMT 原循环。布局类型串两种都是 "T*"（本 ABI 指针等宽）。 */
                    if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")&&param_fn_suffix()){
                        /* 函数指针 / 函数指针数组形参，含原型里的无名形态 int (*)(int)：整个声明符交给文法
                         * （M2-3a B1）。此前只认 ( * 名 ) 后跟参数表这一种：参数表逐层跳过、类型只记 "T*"、
                         * 签名丢弃；数组与无名形态直接报错。语义类型 = 指向被指函数的指针
                         * （数组形参按 C 语义退化成指向首元素的指针）。 */
                        DclInfo pdi;
                        int pabs=0, psj=LEX.IPOS+1;      /* pabs：括号里只有指针、没有名字 */
                        char *pn;
                        while(tok_at(psj)->s&&!strcmp(tok_at(psj)->s,"*")) psj++;
                        if(tok_at(psj)->s&&!strcmp(tok_at(psj)->s,")")) pabs=1;
                        if(!decl_parse_dcl(padt,pldt,pabs,1,&pdi)){ decl_skip_param(); continue; }
                        if(pdi.fty){
                            cx_errorf("L%d: error: parameter '%s' is declared as a function type\n",
                                      cur_line(),pdi.name?pdi.name:"?");
                            decl_skip_param(); continue;
                        }
                        if(pabs){
                            snprintf(anbuf,sizeof(anbuf),"_p%d",f->fx->nparams);
                            pn=strdup(anbuf);
                        } else pn=(char*)pdi.name;
                        pt=param_decay_lty(pdi.lty);
                        if(PARAM_VOL) vol_param_add(f,f->fx->nparams);
                        f->fx->ptypes[f->fx->nparams]=pt;
                        f->fx->params [f->fx->nparams]=pn;
                        if(pdi.type){
                            Type *pdt=pdi.type;          /* 数组形参退化：指向首元素 */
                            if(type_kind(pdt)==TY_ARRAY) pdt=type_ptr(CX.types,type_base(pdt),0);
                            padts[f->fx->nparams]=pdt;
                        }
                        f->fx->nparams++;
                        continue;                        /* 回 do-while 判定 "," */
                    }
                    if(at("(")&&tok_at(LEX.IPOS+1)->s&&!strcmp(tok_at(LEX.IPOS+1)->s,"*")){
                        /* 指向数组的指针形参 (*p)[m][k]：括号后没有函数后缀，运行期维度走 VMT（P3）。 */
                        take();                          /* ( */
                        expect("*");
                        char*pn=take_name(cur_line());               /* 名字 */
                        expect(")");                     /* ) */
                        char pdims[128]="";
                        char *pbase=strdup(pt);
                        Node *vd[VMT_MAXD]; long long vs[VMT_MAXD]; int srt[VMT_MAXD];
                        int pndim=0, prt=0;
                        while(at("[")){                   /* (*p)[N] 指向数组：静态内维保留 */
                            take(); decl_array_quals(); char cnt[32]=""; Node *dd=NULL; long long sc=-1;
                            if(!at("]")){
                                if(cur()->kind==TK_NUM){
                                    dd=NULL; sc=(long long)cur()->numw;
                                    array_dim_text(cnt,sizeof(cnt));
                                } else { dd=parse_expr(); prt++; snprintf(cnt,sizeof(cnt),"0"); sc=-1; }
                            }
                            expect("]");
                            if(pndim>=VMT_MAXD){ fprintf(stderr,"UNSUPPORTED: too many VLA dimensions\n"); exit(2); }
                            vd[pndim]=dd; vs[pndim]=sc; srt[pndim]=(dd!=NULL); pndim++;
                            char dtmp[160]; snprintf(dtmp,sizeof(dtmp),"[%s]",cnt);
                            strncat(pdims,dtmp,sizeof(pdims)-strlen(pdims)-1);
                        }
                        char pbuf[256];
                        if(prt){
                            vmt_add_multi(f,f->fx->nparams,pndim,ty_bytes(pbase),vd,vs); /* TRV-TY-EXEMPT: vmt VMT 参数块尺寸（ABI 边界；已批豁免维持） C4 */
                            snprintf(pbuf,sizeof(pbuf),"%s*",pbase); pt=strdup(pbuf);
                        } else {
                            /* 说明符是数组别名（typedef int G[2][3]; int f(G (*p)[2])）：p 指向「2 个 G」，
                               维度套在它的外层——int[2][2][3]*；按串接尾会得到 int[2][3][2]* */
                            Type *pab=dcl_arr_base(pldt,0);
                            char *ps=pab?dims_print(pab,vs,pndim):NULL;
                            if(ps){ snprintf(pbuf,sizeof(pbuf),"%s*",ps); free(ps); pt=strdup(pbuf); }
                            else { snprintf(pbuf,sizeof(pbuf),"%s%s*",pbase,pdims); pt=strdup(pbuf); }
                        }
                        {   /* 语义类型：说明符类型套上维度（运行期维度记成 VLA）再取指针 */
                            Type *S=padt; int i;
                            for(i=pndim-1;S&&i>=0;i--) S=type_array(CX.types,S,srt[i]?-1:vs[i],srt[i]?1:0);
                            if(S) padts[f->fx->nparams]=type_ptr(CX.types,S,0);
                        }
                        if(PARAM_VOL) vol_param_add(f,f->fx->nparams);
                        f->fx->ptypes[f->fx->nparams]=pt;
                        f->fx->params [f->fx->nparams]=pn;
                        f->fx->nparams++;
                        continue;                        /* 回 do-while 判定 "," */
                    }
                    /* const 限定词剥离（批次 6.3a：musl 原型 `const char *` 面——
                     * 参数语境 parse_type 不吃 const，先剥再解析） */
                    while(accept_qual()) { }
                    if(SYM.LAST_TYPE_VOLATILE) PARAM_VOL=1;
                    /* 匿名形参（批次 6.3a：musl 头文件原型 `void *memcpy(void *, …)`
                     * 面——parse_type 已吃掉 `*`，此处若当前 token 是 "," 或 ")"
                     * 即无名形参，合成占位名；有名字（含定义）走原路径 */
                    char*pn;
                    if(at(",")||at(")")){
                        /* 必须逐参 strdup——static 缓冲会被下一个匿名形参覆写（悬垂） */
                        snprintf(anbuf,sizeof(anbuf),"_p%d",f->fx->nparams);
                        pn=strdup(anbuf);
                    } else {
                        pn=take_name(cur_line());
                    }
                    /* 数组形参退化指针 */
                    pt=param_array_decay(f,pt,padt,pldt,&psem);
                    if(PARAM_VOL) vol_param_add(f,f->fx->nparams);
                    f->fx->ptypes[f->fx->nparams]=pt;
                    f->fx->params [f->fx->nparams]=pn;
                    padts[f->fx->nparams]=psem;
                    f->fx->nparams++;
                } while(accept(","));
            }
            if(f->fx->nparams>0){              /* 形参的语义类型表：按形参个数分配（原 memcpy 把份数静默截到 32） */
                f->fx->ptypes_adt=calloc(f->fx->nparams,sizeof(Type*));
                memcpy(f->fx->ptypes_adt,padts,sizeof(Type*)*(size_t)f->fx->nparams);
            }
        }
        free(padts);
        expect(")");
        /* 括号写法的函数：跳过声明符余下的部分 */
        if(fn_lp_end>=0){
            LEX.IPOS=dcl_end;
            fn_lp_end=-1;
        }
        skip_attr();
        if(accept(";")){                       /* 函数原型声明：只有签名，无体 */
            /* 2026-11-22 登记原型名：N_CALL 解析用它区分「原型/隐式声明 →
               符号直发 JAL（TRVO 导入期解析 / 链接期 scan_undef 收口）」与
               「彻底未声明的变量语境误用 → gen 报错」。此前原型被整体丢弃，
               原型-only 调用（如 qsort_tri 的 memcpy）落进 fn-ptr 形参合成的
               N_VAR 静默兜底——调用消失或跳错目标（潜伏错码，测试未踩到
               msort_wide 分支故长期未暴露）。 */
            proto_register(name,ret,ret_adt,f->fx->variadic,noar?-1:f->fx->nparams,
                           noar?NULL:f->fx->ptypes,noar?NULL:f->fx->ptypes_adt,fn_static);
            continue;                          /* 签名不参与代码生成；供调用的 FNRETS 在统一阶段建表 */
        }
        for(int k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)){
                cx_errorf("link error: duplicate function '%s'\n",name);
            }
            { sym_open();                       /* B7：函数形参作用域——形参进统一表，体解析完截断 */
              for(int pi=0;pi<f->fx->nparams;pi++) if(f->fx->params[pi]) ptype_push(f->fx->params[pi],f->fx->ptypes_adt?f->fx->ptypes_adt[pi]:NULL);
              SYM.CUR_FN_RET=ret; SYM.CUR_FN_RET_ADT=ret_adt; SYM.CUR_FN_NAME=name;
              /* M3-04-3a-2：函数体（语句/声明/表达式）的 Node 负载建在本函数专属 Arena。
                 f 与 f->fx 已在上面的 nnew(N_FUNC) 创建——那时 CUR_EXT 为空，故 fx 本体
                 在持久 EXT_POOL，能活到 deferred 的最终 lower 与整个 gen 期。 */
              { Arena *a=calloc(1,sizeof(Arena));
                if(!a){ fprintf(stderr,"trirv_cc: out of memory（函数 ext arena）\n"); exit(125); }
                arena_init(a,FN_EXT_CHUNK);   /* 按函数负载体量取块，不用全文件默认块：见 FN_EXT_CHUNK */
                SYM.CUR_EXT=a; f->fx->fbody=parse_block(); SYM.CUR_EXT=NULL;   /* TRV-TEMP-FLOAT-GUARD：return 的转换检查 */
                f->fx->ext_arena=a; }
              SYM.CUR_FN_RET=NULL; SYM.CUR_FN_RET_ADT=NULL; SYM.CUR_FN_NAME=NULL;
              sym_close(); }
        hoist_static_walk(f->fx->fbody,name);   /* 1.4：局部 static 立即提升（staged） */
        SYM.NALND=0;                            /* M3-04-2b：ALND 只被本次 hoist 消费；键是局部声明
                                                   Node*（随后可能随 AST 释放被复用），必须清尾 */
        strings_collect(f->fx->fbody);          /* 1.5：字符串 occurrence（同 walk 序） */
        int need_defer=defer_scan(f->fx->fbody,f->fx);   /* 1.6：deferred 预扫 */
        if(need_defer){
            GROW(SYM.DEFER_FNS,SYM.CAPDEFER,SYM.NDEFER,int);
            SYM.DEFER_FNS[SYM.NDEFER++]=SYM.NFN;
            if(getenv("TRV_DEFER_DEBUG")) fprintf(stderr,"[defer] %s\n",name);
        }
        int fnsidx=SYM.NFN;
        symfn_add_ast(f, SYMFN_AST);
        fnret_add(f);                                   /* FNRETS 增量（流式下降期可查前序函数） */
        /* M3-04-δ 根修：已有前端诊断时不做流式下降。多错误恢复契约要求把整个
         * 文件的解析期诊断一次报全（旧流程 parse 全量 → err_gate），流式下降若
         * 在第一个出错的函数后继续 gen，会让 err_gate 提前退出而截断后续诊断。
         * 有错时留 AST 不下降：调用方（main）在 parse_program 后统一 err_gate
         * 退出，不产生任何产物；无错时照常 Parse-Lower-Free。 */
        if(!need_defer&&!CX.diag.count) lower_function_now(fnsidx);   /* 1.3：可解析函数立即 Parse-Lower-Free */
    }
}

/* M3-04-β：hoisted static 追加到 HGLOB（不直接进 GLOBS——文件全局必须排在
 * hoisted 之前；tvo_import 之后再按 FNS 顺序合并）。同名合并语义同 global_add。 */
static Global* global_add_staged(const char*name,char*ty,int size,Node*init,Type *adt){
    Global*ex=global_find(name);
    if(ex){
        int ex_init=(ex->init!=NULL);
        int nw_init=(init!=NULL);
        if(ex_init&&nw_init&&!ex->weak){
            fprintf(stderr,"link error: duplicate global '%s'（双方均有初始化）\n",name);
            exit(1);
        }
        if(size>ex->size) ex->size=size;
        if(nw_init&&(!ex_init||ex->weak)){ ex->init=init; ex->weak=0; }
        if(adt) ex->adt=adt;
        return ex;
    }
    GROW(SYM.HGLOB,SYM.CAPHGLOB,SYM.NHGLOB,Global);
    Global*g=&SYM.HGLOB[SYM.NHGLOB++];
    memset(g,0,sizeof(*g));
    g->name=strdup(name); g->ty=strdup(ty); g->size=size; g->init=init; g->adt=adt;
    return g;
}
/* M3-04-3a-2：hoisted static 初值 AST 的 ext 负载重挂。
 * 函数体的 Node 负载归本函数 Arena（lower 末尾 destroy），而 static 局部声明的初值子树
 * 在 hoist 时已转移给 Global.init（无论函数是否 deferred，初值都活到全局数据生成之后）。
 * 这里把子树里每个节点的负载结构（dx/fx/lx/cx）按同尺寸复制进持久 GINIT_POOL 再改指针；
 * 负载里的数组（items/args/dinit/dnames…）是独立的 heap 分配，随 init AST 自己存活，不复制。
 * 重挂的 kind 必须覆盖解析期所有能拿到 ext 负载的节点：nnew 挂载的 5 类
 * （N_DECL / N_FUNC / N_BLOCK,N_INITLIST,N_SWITCH / N_CALL / N_SIZEOF）之外，
 * N_CAST、N_COMPOUND、N_VAARG 的 cx 也是 parse 期 ext_alloc 出来的（强转/复合字面量/
 * va_arg 的目标语义类型，见 parse_unary 与 va_arg 分支）；漏掉这三类，arena 销毁后
 * ast_deep_check / ast_release_flush / expr_type_adt 就会读到已释放的负载。 */
static void *ginit_rehome(void *p,size_t n){
    void *q;
    if(!p) return NULL;
    /* M3-04-3a-2：本池只装 hoisted init 的 ~224 B 负载，首次分配同样按函数负载粒度
       定块（全零 Arena 用默认块也能工作，但会在堆峰值点白占一个 38,880 tryte 的默认
       块；理由见 FN_EXT_CHUNK）。chunk==0 即从未初始化（本池没有别的 arena_init 调用）。 */
    if(SYM.GINIT_POOL.chunk==0) arena_init(&SYM.GINIT_POOL,FN_EXT_CHUNK);
    q=arena_alloc(&SYM.GINIT_POOL,n);
    if(!q){ fprintf(stderr,"trirv_cc: out of memory（hoisted init 负载）\n"); exit(125); }
    memcpy(q,p,n);
    return q;
}
static void hoist_rehome(Node*n){
    if(!n) return;
    switch(n->k){
    case N_DECL:   n->dx=(NodeDeclExt*)ginit_rehome(n->dx,sizeof(NodeDeclExt)); break;
    case N_FUNC:   n->fx=(NodeFuncExt*)ginit_rehome(n->fx,sizeof(NodeFuncExt)); break;
    case N_BLOCK: case N_INITLIST: case N_SWITCH:
                   n->lx=(NodeListExt*)ginit_rehome(n->lx,sizeof(NodeListExt)); break;
    case N_CALL: case N_SIZEOF: case N_CAST: case N_COMPOUND: case N_VAARG:
                   n->cx=(NodeCallExt*)ginit_rehome(n->cx,sizeof(NodeCallExt)); break;
    default: break;
    }
    { Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
      for(int i=0;i<10;i++) hoist_rehome(all[i]); }
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) hoist_rehome(n->lx->items[i]);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) hoist_rehome(n->cx->args[i]);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) hoist_rehome(n->dx->dinit[i]);
}
static void hoist_static_walk(Node*n,const char*fn){
    if(!n) return;
    if(n->k==N_DECL && n->dx->is_static){
        n->dx->dgnames=calloc(64,sizeof(char*));
        for(int i=0;i<n->dx->ndecls;i++){
            char gname[256];
            snprintf(gname,sizeof(gname),"__static_%s_%d",fn?fn:"g",SYM.STATIC_SEQ++);
            /* 初值所有权转移给 Global；strings_walk(GLOBS[i].init) 负责字符串
             * 地址分配。非常量初值由 global_init_data 诚实拒绝。
             * M3-04-3a-2：转移前先把初值子树的负载重挂到持久 GINIT_POOL——
             * 函数 Arena 销毁后 Global.init 仍被 gen_glob_data 使用。 */
            hoist_rehome(n->dx->dinit[i]);
            {   Global*hg=global_add_staged(gname,n->dx->dtypes[i],0,n->dx->dinit[i],
                                    n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL);
                hg->align=alnd_of(n,i); }          /* C11 _Alignas 局部 static；语义类型随局部声明带过去 */
            n->dx->dgnames[i]=strdup(gname);
            n->dx->dinit[i]=NULL;
        }
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) hoist_static_walk(all[i],fn);
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) hoist_static_walk(n->lx->items[i],fn);
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) hoist_static_walk(n->cx->args[i],fn);
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) hoist_static_walk(n->dx->dinit[i],fn);
}


// clang-format on
