// clang-format off
/* be_cg_eval.c — SPLIT-CC SPLIT-2c 2c-3：类型推导/左值寻址/eval/gen_stmt/collect_decls/调用分析
 * （原 cc/cc.c:5599–8428 逐字迁出）。原位单次 include（cc.c:5599）；
 * 含 be_shared/be_cg_types/trirv_isa/ctx（均已有 include guard，不改解析序），不含 be_link_types；
 * standalone 需完整 Type 定义，条件包含 type.c；前向 static 声明供块内先用的本片定义。 */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>
#include "be_shared.h"
#include "be_cg_types.h"

int emit_amo(const char*op,int rd,int rsrc,int raddr);   /* 定义在 be_cg_record_emit.c；原型在 be_shared.h（std_lock A 列独立编译口径） */
#include "trirv_isa.h"
#include "ctx.h"
#ifdef TRV_BE_ASM_OBJ_UNITY
#else
#include "type.c"
#define TRV_BE_VIEW_NO_LINK 1
#define TRV_BE_VIEW_PROTOS_EVAL 1
#include "be_standalone.h"
#endif
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wundefined-internal"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
static int eval_r(Node*n);
static void gen_stmt_r(Node*n);
static void gen_init_at(Type*adt,int off,Node*init,int*slot);
static Type *expr_type_adt(Node*n);
static int has_any_call(Node*n);
/* ===================== 类型推导与左值寻址 ===================== */
static int eval(Node*n);          /* forward */
static int cx_c2r_fixup(Node*src, Type*target, int r);   /* M6 第三刀：complex→实数取实部（定义在 eval_store 区） */
static void gen_brfalse(Node*c,const char*lbl);   /* forward：定义在 gen_stmt 之前 */
static void gen_brtrue(Node*c,const char*lbl);    /* forward */

/* dst = src * c（c>=2），src 保持不被修改。
 * VM 里一条 MUL 约 70ns、一条 ADD 约 5ns，所以小常量用"加倍累加"展开远快于乘法：
 *   c=3 -> dst=src; dst+=dst; dst+=src        (2 条 ADD)
 *   c=9 -> dst=src; 2x; 4x; 8x; +=src         (4 条 ADD)
 * 调用者必须保证 dst != src（src 是只读的常驻寄存器时尤其重要）。 */
static void mul_const_into(int dst,int src,long long c){
    if(c<0||c>4096){
        fprintf(stderr,"trirv_cc: 内部错误：mul_const_into 常量越界（%lld，成本判定失效）\n",c);
        exit(125);
    }
    emit_ri("ADDI", dst, src, 0);      /* dst = src */
    long long k=1;
    while(k*2<=c){ emit_rr("ADD", dst, dst, dst); k*=2; }
    while(k<c){    emit_rr("ADD", dst, dst, src); k++; }
}
/* 字面量是否真的落在 long long 内（num 是截断值，用 numw 校验） */
static int num_fits_ll(Node*n){ return n->numw==(tri_wide)(long long)n->numw; }
/* 字面量整数取值（用于移位量这类必须是编译期常量的位置）。
 * 顺带折叠一元负号：`-1` 在 AST 里是 N_UN('-', N_NUM)，不折叠就当成变量移位量，
 * 于是 `x << -1` 会静默走运行时路径（按 0 次处理），把 UB 藏起来。 */
static int node_const_int(Node*n,long long*out){
    if(!n) return 0;
    if(n->k==N_NUM&&num_fits_ll(n)){ *out=(long long)n->numw; return 1; }
    if(n->k==N_UN&&n->s&&!strcmp(n->s,"-")&&n->e&&n->e->k==N_NUM&&num_fits_ll(n->e)){
        *out=-(long long)n->e->numw; return 1;
    }
    return 0;
}
/* 展开后是否仍划算（MUL≈70ns vs ADD≈5ns，最多容 12 条） */
static int mul_chain_cost(long long c){
    long long ac=c<0?-c:c;
    /* D1 根因修复（2026-12-08）：旧实现 `n += (int)(ac-k)` 在 3^30 量级把
     * 6.5e13 的余数截断回绕成小值/负值 → 误判 <=12 预算 → mul_const_into 的
     * 余数逐单位循环发射 6.5e13 条 ADD（OUT 无上限 → SIGSEGV/20GB）。
     * 规模守卫 + 余数用 long long 判预算：超阈值直接回通用乘法。 */
    if(ac>4096) return 13;               /* 远超 12 条预算：不展开 */
    int n=1;                             /* 1 条 ADDI 拷贝 */
    long long k=1;
    while(k*2<=ac){ n++; k*=2; }
    if(ac-k>12) return 13;
    n += (int)(ac-k);
    return n;
}
static int fn_is_variadic(const char*name){
    /* 2026-12-04 根修：FNS（本单元定义 + TRVO 导入）优先。旧实现只查
       FNEYS（表建于 tvo_import 之前 → 导入函数永不在表）与原型登记：
       未给原型的变参调用（stdio.h 曾缺 sprintf）被当定参编译、不建 t6
       变参数块 → 被调方 va_list 读到垃圾且无任何诊断（自举 stage1 的
       type_to_string 经 sprintf 产出乱码类型名的直接根因）。 */
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),name)) return symfn_variadic(i);
    for(int i=0;i<CG.NFNRET;i++) if(!strcmp(CG.FNEYS[i],name)){ if(CG.FNVARGS[i]) return 1; break; }
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)) return SYM.PROTVAR[i];
    return 0;
}
/* 被调函数的原型签名（实参个数检查用，仅原型登记表）。返回 1=已知：
   *np=形参数（-1 = `()` 声明，个数未知）、*var=是否变参。 */
static int fn_proto_sig(const char*name,int*np,int*var){
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)){ *np=SYM.PROTNP[i]; *var=SYM.PROTVAR[i]; return 1; }
    return 0;
}
/* 调用点实参个数检查（2026-12-04）。已知签名且非变参时，实参多于形参 =
   调用变参函数却无原型（或约束违例）——旧实现静默丢弃多出的实参；
   实参少于形参 = 被调方读到调用者残留寄存器。两者都是静默错码，改硬报错。
   main 豁免"实参不足"（C 标准允许无参调用 main）。 */
static void call_arity_check(const char*name,int nargs,int line){
    int np=0, var=0;
    int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) break;
    if(k<SYM.NFN){ np=symfn_nparams(k); var=symfn_variadic(k); }
    else if(findloc(name)||global_find(name)) return;   /* fn-ptr 变量被调：无签名 */
    else if(!fn_proto_sig(name,&np,&var)) return;       /* 隐式声明：签名未知 */
    if(np<0||var) return;                  /* 个数未知 / 变参：形参数只是下界 */
    if(!strcmp(name,"main")) return;       /* main 豁免：C 标准允许无参调用；
                                              crt 以 main(argc,argv) 调用 `int main(void)`
                                              声明的程序也是通行写法（cc/crt.c） */
    if(nargs>np)
        fprintf(stderr,"L%d: error: too many arguments to function '%s' (%d > %d)——"
                       "调用变参函数必须先声明带 ... 的原型\n",line,name,nargs,np);
    else if(nargs<np)
        fprintf(stderr,"L%d: error: too few arguments to function '%s' (%d < %d)\n",
                       line,name,nargs,np);
    else return;
    exit(2);
}
static void fnret_add(Node*f){
    GROW(CG.FNRETS,CG.CAPFNRET,CG.NFNRET,char*);
    GROW(CG.FNVARGS,CG.CAPFNVARGS,CG.NFNRET,int);
    GROW(CG.FNEYS,CG.CAPFNEYS,CG.NFNRET,char*);
    { Type **na=(Type**)realloc(CG.FNRET_ADT,sizeof(Type*)*(size_t)CG.CAPFNRET);
      if(!na){ fprintf(stderr,"trirv_cc: out of memory（函数返回类型表）\n"); exit(125); }
      CG.FNRET_ADT=na; }
    CG.FNRETS[CG.NFNRET]=f->fx->rettype;
    CG.FNVARGS[CG.NFNRET]=f->fx->variadic;
    CG.FNEYS[CG.NFNRET]=f->s;
    CG.FNRET_ADT[CG.NFNRET]=f->fx->ret_adt;
    CG.NFNRET++;
}
/* type_from_ty_string 已删（桥接清零批）：N_VAR 的语义类型自 C1-2 起按构造恒有；
 * 当年的 wrapper 是为绕 stage1 的实参求值异常与 parse_decl ADT 丢失——两条根因都已根治。 */
static int type_is_tint_t(Type*t){
    if(!t) return 0;
    { TypeKind k=type_kind(t); return k==TY_TINT||k==TY_TBOOL; }
}
/* M6 第三刀：_Complex 载体判定（struct __trv_complex，按 tag 查——
 * qualified/指针剥层后的 TypeStruct 唯一标识） */
static void complex_eval_into(int dst,Node*a,Node*b,const char*op);
/* M6 第三刀尾单：complex→实数隐式转换落地（C11 6.3.1.7：值=实部）。
 * r=eval(src)（复数左值=载体地址）→ 原地加载 re 字。目标非浮点或源非复数不动作。 */
static Node *cx_part(Node*z,int im);   /* 复数分量合成助手（定义在 eval_store 前） */
static Node *cx_bin(const char*op,Node*l,Node*r);
int type_is_complex_t(Type*t){
    TypeStruct *sd=type_struct_info(t);
    return sd&&sd->tag&&!strcmp(sd->tag,"__trv_complex");
}

/* 深度包含：载体本身 / 指针·数组元素 / 聚合体字段含载体（深度限 8 防自引用环）。
 * F 槽预留判据用（合成节点 eval 期生成，源 AST 看不见——按类型存在性预留）。 */
/* 单次顶层查询内的局部记忆表：只记 struct/union 的 (TypeStruct*, 深度) 结果。
 * 类型图在单次查询期间不变，顶层入口清空表，避免跨编译单元的陈旧指针命中；
 * 深度上限 8 保证递归有限，表满时直接重算（只影响速度不影响结果）。
 * 注意：不用位运算哈希/掩码——三值目标上 & | ^ 与 << >> 不是二进制位语义。 */
typedef struct { TypeStruct *sd; unsigned char d, res; } CxMemo;
#define CX_MEMO_N 256
static CxMemo cx_memo[CX_MEMO_N];
static int cx_memo_n;
static int type_contains_complex_w(Type*t,int d){
    if(!t||d>8) return 0;
    int k=type_kind(t);
    if(k==TY_PTR||k==TY_ARRAY) return type_contains_complex_w(type_base(t),d+1);
    if(k!=TY_STRUCT&&k!=TY_UNION) return 0;
    TypeStruct*sd=type_struct_info(t);
    if(!sd) return 0;
    if(sd->tag&&!strcmp(sd->tag,"__trv_complex")) return 1;
    for(int i=0;i<cx_memo_n;i++)
        if(cx_memo[i].sd==sd&&cx_memo[i].d==(unsigned char)d) return cx_memo[i].res;
    int res=0;
    for(int i=0;i<sd->nfields;i++){
        Type*f=sd->fields[i].type;
        TypeKind fk=type_kind(f);
        if(fk==TY_PTR||fk==TY_ARRAY||fk==TY_STRUCT||fk==TY_UNION)
            if(type_contains_complex_w(f,d+1)){ res=1; break; }
    }
    if(cx_memo_n<CX_MEMO_N){
        cx_memo[cx_memo_n].sd=sd;
        cx_memo[cx_memo_n].d=(unsigned char)d;
        cx_memo[cx_memo_n].res=(unsigned char)res;
        cx_memo_n++;
    }
    return res;
}
static int type_contains_complex(Type*t){
    if(!t) return 0;
    cx_memo_n=0;
    return type_contains_complex_w(t,0);
}

static int type_is_uint_t(Type*t){
    /* 四种无符号整型（char 系不计——旧口径 uchar 不是无符号运算上下文） */
    if(!t) return 0;
    { TypeKind k=type_kind(t);
      if(k==TY_BITINT) return !t->bit_signed;
      return k==TY_UINT||k==TY_ULONG||k==TY_ULLONG||k==TY_USHORT; }
}
static int type_is_ptr_t(Type*t){
    return t && type_kind(t)==TY_PTR;
}
static int type_is_rec_t(Type*t){
    if(!t) return 0;
    { TypeKind k=type_kind(t); return k==TY_STRUCT||k==TY_UNION; }
}
/* B4-d：算术标量类型——C 6.5.16.2 要求复合赋值的两个操作数都是算术类型
 * （或左值是指针、右值是整数）。整数种类、三种浮点、枚举、_BitInt 与三值整数在内；
 * 指针 / 数组 / 聚合体 / 函数 / 复数载体 / 不透明类型都不算。放行复合赋值时两操作数
 * 都要过这一条：`p += 1.0`、`a += p`、`s /= 2.0` 在 HEAD 上被整体拦截拒绝，
 * 只按运算符放行会让它们编译通过并静默算成垃圾值。 */
static int type_is_arith_scalar(Type *t){
    if(!t) return 0;
    TypeKind k=type_kind(t);
    return (k>=TY_BOOL&&k<=TY_LDOUBLE)||k==TY_ENUM||k==TY_BITINT
        ||k==TY_TINT||k==TY_TINT2||k==TY_TBOOL;
}
/* P1.5：表达式类型的唯一视图。addr_of/表达式 load/全局 load-store/
 * 一元与二元运算的类型判定均走本函数；字符串 expr_type 已删除。 */
/* C 法可修改左值（2026-12-05）：赋值/复合赋值/++/-- 的目标须为左值形态
 * （变量/下标/成员/解引用）且非数组。此前不查——a + b = 5、f() = 7、
 * (a * 2)++、数组整体赋值均被静默编过（tri-tcc 拒绝）；cpp 前端降级文本
 * 一旦拼接出错也靠这里兜底。const 写保护仍未做（const 解析后丢弃）。 */
static void require_lvalue(Node*n,int line){
    int ok = n && (n->k==N_VAR || n->k==N_INDEX || n->k==N_MEMBER || n->k==N_DEREF);
    {   /* C23 constexpr 对象是只读的（10.37.3）；const 的写保护本编译器不追踪，
          但 constexpr 的值进了常量表——放行赋值会让后续常量折叠读到旧值。 */
        tri_wide cv;
        if(ok && n->k==N_VAR && cexpr_find(n->s,&cv)){
            fprintf(stderr,"L%d: error: assignment of read-only location '%s' (constexpr object)\n",
                    line,n->s?n->s:"?");
            exit(1);
        }
    }
    Type *t = ok ? expr_type_adt(n) : NULL;
    if(ok && t && (type_kind(t)==TY_ARRAY || type_kind(t)==TY_FUNC)) ok = 0;
    if(!ok){
        fprintf(stderr,"L%d: error: lvalue required as assignment/increment target\n",line);
        exit(2);
    }
}
/* 定义过的函数的返回类型（语义，M2-3a B2）：返回函数指针且签名已知时是「指向函数的指针」 */
static Type *fn_ret_adt(const char *name){
    for(int i=0;i<CG.NFNRET;i++) if(!strcmp(CG.FNEYS[i],name)) return CG.FNRET_ADT[i];
    for(int i=0;i<SYM.NFN;i++) if(!strcmp(symfn_name(i),name)&&symfn_ret_adt(i)) return symfn_ret_adt(i);   /* 解析期：定义即可查；TRVO 导入单元的 fx->ret_adt 为空，落到原型表 */
    for(int i=0;i<SYM.NPROT;i++) if(!strcmp(SYM.PROTOS[i],name)) return SYM.PROTRET_ADT[i];
    return NULL;
}
/* 函数 name 第 i 个形参的语义类型（fsem 传参转换检查用）；定义与原型都查。 */
static Type *fn_param_adt_now(const char *name,int i){
    int k;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)&&symfn_ptypes_adt(k)) return i<symfn_nparams(k)?symfn_ptypes_adt(k)[i]:NULL;   /* 导入单元的 ptypes_adt 为空，落到原型表 */
    for(k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name))
        return (SYM.PROTNP[k]>=0&&i<SYM.PROTNP[k]&&SYM.PROTPT_ADT[k])?SYM.PROTPT_ADT[k][i]:NULL;
    return NULL;
}
/* 调用点的被调函数类型（带签名）；NULL = 直接调用、或被调对象的类型里没有签名（强转过的指针等）。
 * 间接调用的目标节点原样挂在 n->e（含解引用那一层——函数指称 *fp 的类型就是函数）；裸名字是被调的
 * 函数指针变量（局部 / 形参 / 全局）。局部变量、形参、成员、全局的语义类型自 B1 起带签名。
 * 解析期查不到（局部变量表还没建）——返回 NULL，调用方回落到按名字查返回类型串的老路。 */
static Type *call_fn_type(Node *n){
    Type *t=NULL;
    if(!n||n->k!=N_CALL) return NULL;
    if(n->cx->fty) return n->cx->fty;
    if(n->e) t=expr_type_adt(n->e);
    else {
        LocVar *v=findloc(n->s);
        if(v) t=v->adt;
        else { Global *g=global_find(n->s); if(g) t=g->adt; }
        /* B4-e：解析期语义走查时 LOC 还没建（findloc 为空）——局部变量 / 形参的
         * 函数指针签名在 ptype 可见性表里；不查这里，签名已知的间接调用在 fsem
         * 阶段仍被当成「签名缺失」而拒绝。 */
        if(!t) t=ptype_find_adt(n->s);
    }
    if(!t) return NULL;
    if(type_kind(t)==TY_PTR) t=type_base(t);
    return type_kind(t)==TY_FUNC ? t : NULL;
}
/* 被调的返回语义类型（M3-3b B2）：签名已知取函数类型登记的，否则按名字查（直接调用 / 原型），
 * 都没有 = NULL。sret 判定与返回缓冲尺寸都走它。 */
static Type *call_ret_adt(Node *n){
    Type *ft=call_fn_type(n);
    return ft?type_ret(ft):fn_ret_adt(n->s);
}
/* B4-e：调用点第 i 个形参的语义类型。签名已知（函数指针 / 原型 / 定义）优先取签名，
 * 其次按名字查定义与原型；NULL = 个数未知或签名缺失（变参多出的实参、无原型调用）。
 * 实参整浮转换的判据与代码生成共用这一个入口。 */
static Type *call_param_adt(Node *n,int i){
    Type *ft=call_fn_type(n);
    if(ft){ int np=type_nparams(ft); if(np>=0&&i<np) return type_param(ft,i); }
    return fn_param_adt_now(n->s,i);
}
/* DEF-COND-TYPE-01：条件表达式两臂的整数提升（C23 6.3.1.1）——bool/char 系/short/enum
 * 先提升为 int，再做常用算术转换；不提升时 type_usual_arith(char,char) 会退回 char，
 * 与 C 的「char 两臂结果是 int」不符。位精度与 tint 系不在此列（各有既定语义）。 */
static Type *cond_arm_type(Type *t){
    if(!t) return t;
    int k=type_kind(t);
    if(k==TY_BOOL||k==TY_CHAR||k==TY_SCHAR||k==TY_UCHAR||
       k==TY_SHORT||k==TY_USHORT||k==TY_ENUM)
        return type_basic(CX.types,TY_INT);
    return t;
}
/* B6：表达式的类型计算（纯函数，不读缓存）。expr_type_adt 在它外面套缓存检查。 */
static Type *expr_type_calc(Node*n){
    Type *t;
    switch(n->k){
    case N_NUM: {
        /* U1-1：浮点字面量（s 挂 TRV_FLT_MARK="F"）→ 浮点类型。默认 double（C 约定无后缀为 double）。 */
        if(n->s&&!strcmp(n->s,TRV_FLT_MARK)) return type_basic(CX.types,TY_DOUBLE);
        /* 整型字面量后缀（2026-12-05）：L→long、LL→long long；U 组合为对应无符号。
         * 本 ABI 各整型同宽（8 tryte）——区分只为 _Generic/typeof 的类型标识。 */
        const char*suf=n->s;
        int hasL=0,ll=0,u=0;
        for(;suf&&*suf;suf++){ if(*suf=='l'||*suf=='L'){ hasL=1; if(suf[1]=='l'||suf[1]=='L') ll=1; } else u=1; }
        if(ll) return type_basic(CX.types,u?TY_ULLONG:TY_LLONG);
        if(hasL) return type_basic(CX.types,u?TY_ULONG:TY_LONG);
        if(u) return type_basic(CX.types,TY_UINT);
        return type_basic(CX.types,TY_INT);
    }
    case N_STR: return type_ptr(CX.types,type_basic(CX.types,TY_CHAR),0);
    case N_CAST: case N_COMPOUND:
        /* 强转 / 复合字面量的目标类型：解析期按构造存进 cx->fty（桥接清零批）。
           解析失败（目标没建成）返回 NULL——出错语句本就被毒化丢弃。 */
        return (n->cx&&n->cx->fty)?n->cx->fty:NULL;
    case N_SIZEOF: return type_basic(CX.types,TY_INT);
    case N_VAR: {
        LocVar*v=findloc(n->s);
        if(v) return v->adt;                  /* 语义类型按构造恒有（桥接清零批）；空 = 让调用方按未知处理 */
        {   /* 解析期可见性表（2026-12-05）：gen 期之前的局部变量/形参类型。先于全局查——块内同名局部
              遮蔽全局（此前全局抢先命中，遮蔽时拿到的是全局的类型）。gen 期本表恒空，顺序无影响。 */
            { Type *pa=ptype_find_adt(n->s);
              if(pa) return pa; }                 /* 解析期可见性表：语义类型按构造随名登记（桥接清零批） */
        }
        { Global*g=global_find(n->s);
          if(g) return g->adt; }
        return type_basic(CX.types,TY_INT);
    }
    case N_INDEX: {
        Type *bt=expr_type_adt(n->l);
        if(!bt) return type_basic(CX.types,TY_INT);
        if(type_kind(bt)==TY_ARRAY) return type_base(bt);
        return type_base(bt);
    }
    case N_MEMBER: {
        Type *bt=expr_type_adt(n->l);
        if(n->arrow&&bt) bt=type_base(bt);
        if(bt){
            TypeStruct *sd=type_struct_info(bt);
            if(sd){
                for(int i=0;i<sd->nfields;i++)
                    if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s))
                        return sd->fields[i].type?sd->fields[i].type
                               :type_basic(CX.types,TY_INT);
            }
        }
        return type_basic(CX.types,TY_INT);
    }
    case N_DEREF: {
        Type *bt=expr_type_adt(n->e);
        return bt?type_base(bt):NULL;
    }
    case N_ADDR: {
        Type *bt=expr_type_adt(n->e);
        return bt?type_ptr(CX.types,bt,0):NULL;
    }
    case N_ASSIGN: case N_PREINC: return expr_type_adt(n->k==N_ASSIGN?n->l:n->e);
    case N_POSTINC: return expr_type_adt(n->e);
    case N_CALL: {
        /* 被调签名已知（经函数指针）→ 返回类型的语义类型；直接调用返回函数指针 → 带签名的指针类型
         * （pick(0)(4) 这类调用结果再被调用时才有返回类型可查）；其余按返回类型串取 */
        Type *ft=call_fn_type(n);
        if(ft) return type_ret(ft);
        {   Type *ra=fn_ret_adt(n->s);
            if(ra) return ra; }
        return type_basic(CX.types,TY_INT);   /* 没登记过名字 = 隐式声明（C89 默认 int） */
    }
    case N_UN:
        if(n->e && !strcmp(n->s,"~")){
            Type *bt=expr_type_adt(n->e);
            if(bt&&(type_kind(bt)==TY_TINT||type_kind(bt)==TY_TBOOL)) return bt;
        }
        /* B4-c：一元负 `-` 的结果类型 = 操作数类型（C 6.5.3.3 提升；TriRV
         * 标量等宽，double -a 的结果仍是 double）。恒 int 曾令 (int)(-a)
         * 的 eval_cast 判 ef=0 走整→整直通，raw 未 f2i（t04 实证）。 */
        if(n->e && !strcmp(n->s,"-")){
            Type *bt=expr_type_adt(n->e);
            if(bt&&type_is_float_t(bt)) return bt;
        }
        return type_basic(CX.types,TY_INT);
    case N_BIN: {
        if(!strcmp(n->s,",")) return expr_type_adt(n->r);     /* 逗号表达式：类型取右操作数 */
        /* DEF-FCMP-TYPE-01：关系/相等/逻辑与/逻辑或的结果类型恒为 int（C23 6.5.8 / 6.5.9 /
         * 6.5.13 / 6.5.14），与操作数是否浮点无关。此前落到下面的 type_usual_arith：
         * double 上的 a==b 被标成 double，`int r=(a==b)` 再把 0/1 当 TF40 raw 截断成 0。 */
        if(!strcmp(n->s,"<")||!strcmp(n->s,">")||!strcmp(n->s,"<=")||
           !strcmp(n->s,">=")||!strcmp(n->s,"==")||!strcmp(n->s,"!=")||
           !strcmp(n->s,"&&")||!strcmp(n->s,"||"))
            return type_basic(CX.types,TY_INT);
        Type *lt=expr_type_adt(n->l), *rt=expr_type_adt(n->r);
        if(!strcmp(n->s,"&")||!strcmp(n->s,"|")){
            if(type_is_tint_t(lt)&&type_is_tint_t(rt)){
                if(type_kind(lt)==TY_TINT||type_kind(rt)==TY_TINT)
                    return type_basic(CX.types,TY_TINT);
                return type_basic(CX.types,TY_TBOOL);
            }
        }
        if(!strcmp(n->s,"+")||!strcmp(n->s,"-")){
            if(lt&&type_kind(lt)==TY_PTR&&rt&&type_kind(rt)!=TY_PTR) return lt;
            if(rt&&type_kind(rt)==TY_PTR&&lt&&type_kind(lt)!=TY_PTR) return rt;
            if(lt&&type_kind(lt)==TY_ARRAY)
                return type_ptr(CX.types,type_base(lt),0);
        }
        t=type_usual_arith(CX.types,lt,rt);
        return t?t:type_basic(CX.types,TY_INT);
    }
    case N_IF: {  /* DEF-COND-TYPE-01：结果类型 = 两臂的常用算术转换 */
        /* 恒 int 曾让 _Generic(c?x:y, double:…) 读错支，并让 (c?a:b)+1.0 把
         * TF40 raw 当整数做 i2f 换算（B4.5-a 探针）。指针两臂取该指针；数组先行退化；
         * 复数两臂保留复数载体；其余按整数提升后的常用算术转换。 */
        Type *lt=cond_arm_type(expr_type_adt(n->then));
        Type *rt=cond_arm_type(expr_type_adt(n->els));
        if(lt&&type_kind(lt)==TY_ARRAY) lt=type_ptr(CX.types,type_base(lt),0);
        if(rt&&type_kind(rt)==TY_ARRAY) rt=type_ptr(CX.types,type_base(rt),0);
        if(lt&&rt){
            if(type_kind(lt)==TY_PTR) return lt;
            if(type_kind(rt)==TY_PTR) return rt;
            Type *u=type_usual_arith(CX.types,lt,rt);
            if(u) return u;
        }
        return lt?lt:(rt?rt:type_basic(CX.types,TY_INT));
    }
    case N_VAARG: return (n->cx&&n->cx->fty)?n->cx->fty:type_basic(CX.types,TY_INT);
    default: return type_basic(CX.types,TY_INT);
    }
}
/* B6：表达式类型入口。记忆化窗口只在代码生成期（gen_stmt 递归里，CG.TY_ANNOT 置位）：
 * 首次计算发生在 CUR_SCOPE 已逐块就位的时点，结果与不缓存逐次重算逐字节一致；解析期
 * 不缓存——那时局部变量表还没建，N_VAR 落到可见性表 / 全局反推，答案会被字符串冻结。
 * 预标注遍历试过一版：findloc_at 按「变量作用域是否在查询作用域祖先链上」判可见，
 * 函数层的遍历看不到块内局部（struct S L; L.hi 被算成 int），已撤。 */
static Type *expr_type_adt(Node*n){
    if(!n) return type_basic(CX.types,TY_INT);
    if(n->k==N_ERR) return kTypeError;   /* S4：毒化表达式 */
    if(n->ty) return n->ty;
    Type *t=expr_type_calc(n);
    if(CG.TY_ANNOT) n->ty=t;
    return t;
}
/* W2.4-①b：AST 类型预标注阶段（HIR 前端准入/降低的显式输入契约）。
 * 在 gen_func 进入 IR 路径前、CG.TY_ANNOT=1 的窗口内走一遍语句/表达式树，按词法作用域把每个
 * 表达式节点的权威类型写进已有 Node.ty 槽；此后 HIR 准入/降低族只读 ast_node_ty，不再各自
 * 调 expr_type_adt。作用域切换与 gen_stmt/collect_decls 同律（块/switch/for），故结果与原惰性
 * 计算同源；HIR/发射器 ABI 不变（不增字段、不改 HirNode）。 */
static void ast_annot_stmt(Node *n, int scope);
static void ast_annot_expr(Node *n, int scope){
    int saved;
    if(!n) return;
    saved=CG.CUR_SCOPE; CG.CUR_SCOPE=scope;
    if(n->k!=N_ERR) (void)expr_type_adt(n);   /* 唯一写点仍是 expr_type_adt 的 TY_ANNOT 缓存 */
    switch(n->k){
    case N_NUM: case N_STR: case N_VAR: case N_ERR: break;
    case N_BIN: case N_ASSIGN: case N_INDEX:
        ast_annot_expr(n->l,scope); ast_annot_expr(n->r,scope); break;
    case N_UN: case N_CAST: case N_DEREF: case N_ADDR: case N_SIZEOF:
    case N_PREINC: case N_POSTINC: case N_VAARG: case N_VASTART: case N_VAEND:
        ast_annot_expr(n->e,scope); break;
    case N_CALL:
        ast_annot_expr(n->e,scope);
        if(n->cx) for(int i=0;i<n->cx->nargs;i++) ast_annot_expr(n->cx->args[i],scope);
        break;
    case N_MEMBER:
        ast_annot_expr(n->l,scope); break;
    case N_IF:
        ast_annot_expr(n->cond,scope); ast_annot_expr(n->then,scope); ast_annot_expr(n->els,scope); break;
    case N_INITLIST:
        if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_annot_expr(n->lx->items[i],scope);
        break;
    case N_COMPOUND:
        ast_annot_expr(n->e,scope); break;
    default: break;
    }
    /* for-init/step 的逗号链与 N_BIN 逗号链挂 els（不是 N_IF 的 else 臂——那条已在上面）；
     * 漏走会把链上后续节点的 Node.ty 留空，HIR 成员/运算判据回退。 */
    if(n->els && n->k!=N_IF) ast_annot_expr(n->els,scope);
    CG.CUR_SCOPE=saved;
}
static void ast_annot_stmt(Node *n, int scope){
    int saved;
    if(!n) return;
    saved=CG.CUR_SCOPE;
    if(n->k==N_BLOCK){
        if(n->scope) scope=n->scope;
        CG.CUR_SCOPE=scope;
        if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_annot_stmt(n->lx->items[i],scope);
        CG.CUR_SCOPE=saved;
        return;
    }
    CG.CUR_SCOPE=scope;
    switch(n->k){
    case N_DECL:
        if(n->dx){
            for(int i=0;i<n->dx->ndecls;i++){
                ast_annot_expr(n->dx->dinit?n->dx->dinit[i]:NULL,scope);
                if(n->dx->dvla_dims) for(int d=0;d<n->dx->dvla_ndims[i];d++)
                    ast_annot_expr(n->dx->dvla_dims[i][d],scope);
            }
        }
        break;
    case N_EXPR: ast_annot_expr(n->expr,scope); break;
    case N_RETURN: ast_annot_expr(n->expr,scope); break;
    case N_IF:
        ast_annot_expr(n->cond,scope); ast_annot_stmt(n->then,scope); ast_annot_stmt(n->els,scope); break;
    case N_WHILE: case N_DOWHILE:
        ast_annot_expr(n->cond,scope); ast_annot_stmt(n->stmt,scope); break;
    case N_FOR: {
        int fs=n->scope?n->scope:scope;
        CG.CUR_SCOPE=fs;
        if(n->init){ if(n->init->k==N_DECL) ast_annot_stmt(n->init,fs); else ast_annot_expr(n->init,fs); }
        ast_annot_expr(n->cond,fs); ast_annot_expr(n->step,fs); ast_annot_stmt(n->stmt,fs);
        break; }
    case N_SWITCH: {
        int ss=n->scope?n->scope:scope;
        ast_annot_expr(n->cond,scope);
        if(n->lx) for(int i=0;i<n->lx->nitems;i++) ast_annot_stmt(n->lx->items[i],ss);
        break; }
    default: break;
    }
    CG.CUR_SCOPE=saved;
}
/* HIR 准入/降低只读缓存；annotation 阶段保证 HIR 路径看到的节点均已填 Node.ty。
 * NULL / N_ERR 保留 expr_type_adt 的既有边界语义（NULL 操作数落 int，毒化节点返回错误类型）。 */
static Type *ast_node_ty(Node *n){
    if(!n) return type_basic(CX.types,TY_INT);
    if(n->k==N_ERR) return kTypeError;
    return n->ty;
}
/* U2：本函数是否含「同类型浮点四则」——决定 gen_func 是否为 raw↔freg 搬运预留
 * TRV_FVAL_CAP 个 8-tryte 栈槽。判据与 eval_bin 的 F 分派同源（左右操作数都是
 * float、op ∈ + - * /）：漏判会让搬运写出帧外，误判只多占帧、不改语义。
 * 帧大小先于代码生成确定，故在布局前先走一遍 AST；递归形状沿用 call_argblk_walk。 */
static int is_float_arith_op(const char*op){
    static const char* const A[]={"+","-","*","/"};
    for(int i=0;i<4;i++) if(!strcmp(op,A[i])) return 1;
    return 0;
}
/* B4-a：关系比较算子（值上下文与条件上下文共用），与 is_float_arith_op 对称。 */
static int is_float_cmp_op(const char*op){
    static const char* const C[]={"<",">","<=",">=","==","!="};
    for(int i=0;i<6;i++) if(!strcmp(op,C[i])) return 1;
    return 0;
}
/* B4-b：浮点真值/比较真实支持判据（fsem 放行与 gen_brfalse/gen_brtrue 共用）。
 * opt=NULL：裸真值，单操作数 lt 是浮点标量即可；
 * opt 非 NULL：关系比较，opt 是六比较算子且至少一侧浮点标量；
 * 复数分量、指针、数组、聚合体一律不支持（C 约束或 ABI 未覆盖）。 */
static int float_truth_ok(const char*opt,Type*lt,Type*rt){
    if(opt){
        if(!is_float_cmp_op(opt)) return 0;
        if(!lt||!rt) return 0;
        int lk=type_kind(lt),rk=type_kind(rt);
        if(lk==TY_PTR||lk==TY_ARRAY||rk==TY_PTR||rk==TY_ARRAY) return 0;
        return type_is_float_t(lt)||type_is_float_t(rt);
    }
    if(!lt) return 0;
    int k=type_kind(lt);
    if(k==TY_PTR||k==TY_ARRAY) return 0;
    return type_is_float_t(lt);
}
static int node_truth_ok(Node*n){ return float_truth_ok(NULL, expr_type_adt(n), NULL); }
static int float_slot_node_need(Node*n){
    int float_conv_slot_seen=0;
    if(!n) return 0;
    if(n->k==N_BIN && is_float_arith_op(n->s)
       && type_is_float_t(expr_type_adt(n->l))
       && type_is_float_t(expr_type_adt(n->r))) float_conv_slot_seen=1;
    /* U3：混合类型算术（一侧 float 一侧 int）也需搬运槽；锚点名供锁判据定位。 */
    if(n->k==N_BIN && is_float_arith_op(n->s)){
        int lf=type_is_float_t(expr_type_adt(n->l)), rf=type_is_float_t(expr_type_adt(n->r));
        if(lf!=rf) float_conv_slot_seen=1;
    }
    /* B4-a：浮点关系比较需 FLW 把两个 TF40 raw 搬进 freg（同算术），漏判则
     * FSPILL_OFF=-1 帧外写。混合类型（一侧整数）还要 FCVT.F 的搬运槽。 */
    /* M6 第三刀：复数分量四则（__real__/__imag__ 成员 + __cx_scratch 值上下文）
     * 全部经 F 搬运槽——合成节点 eval 期生成、源 AST 看不见，按 complex 类型
     * 存在性置位（漏判 = F 算术写出帧外，误判只多占帧不改语义）。 */
    if(n->k==N_DECL && n->dx && n->dx->dtypes_adt){
        for(int ci=0;ci<n->dx->ndecls;ci++)
            if(n->dx->dtypes_adt[ci]&&type_contains_complex(n->dx->dtypes_adt[ci])){ float_conv_slot_seen=1; break; }
    }
    { Type *cxt=n->k==N_VAR?expr_type_adt(n):(n->k==N_MEMBER?expr_type_adt(n->l):NULL);
      if(cxt&&type_contains_complex(cxt)) float_conv_slot_seen=1; }
    if(n->k==N_BIN && n->l && n->r){
        Type *clt=expr_type_adt(n->l), *crt=expr_type_adt(n->r);
        if((clt&&type_contains_complex(clt))||(crt&&type_contains_complex(crt))) float_conv_slot_seen=1;
    }
    if(n->k==N_RETURN && n->expr){
        Type *crt=expr_type_adt(n->expr);
        if(crt&&type_contains_complex(crt)) float_conv_slot_seen=1;
    }
    if(n->k==N_BIN && is_float_cmp_op(n->s)){
        int lf=type_is_float_t(expr_type_adt(n->l)), rf=type_is_float_t(expr_type_adt(n->r));
        if(lf||rf) float_conv_slot_seen=1;
    }
    /* B4-d: 浮点 ++/--（emit_fincdec 借 freg 搬 raw）漏判则 FSPILL_OFF=-1 帧外写。
     * 与 B4-a 比较判据同口径，带浮点类型判据。复合赋值不另设捷径：同类型浮点由下方递归进
     * N_BIN 的算术判据覆盖、整浮混合由 B4-0 的赋值判据覆盖；曾按运算符置位的捷径让每个
     * 含整数 += 的函数都多占一个 F 槽、帧布局变化，差分恒等实测 5 个目标文件变不同。 */
    if((n->k==N_PREINC||n->k==N_POSTINC)
       && n->e && type_is_float_t(expr_type_adt(n->e))) float_conv_slot_seen=1;
    /* B4-c：裸真值/`!`/一元负走 emit_ftruth（FEQ 借 freg 搬 raw）/emit_fneg_raw
     *（BGEU 分支读 raw），漏判则 FSPILL_OFF=-1 帧外写。与 B4-a 比较判据同口径。 */
    if(n->k==N_UN && (!strcmp(n->s,"!")||!strcmp(n->s,"-"))
       && node_truth_ok(n->e)) float_conv_slot_seen=1;
    /* B4-c：裸真值节点本身（if/while/for/do/三目的浮点 cond 经 gen_brfalse 的
     * emit_ftruth FEQ 借 freg 搬 raw）——节点本身浮点即占槽。 */
    if(node_truth_ok(n)) float_conv_slot_seen=1;
    if(n->k==N_BIN && (!strcmp(n->s,"&&")||!strcmp(n->s,"||"))){
        if(node_truth_ok(n->l) && node_truth_ok(n->r)) float_conv_slot_seen=1;
    }
    /* U3：显式整浮强转 / 标量转换目标也需搬运槽（如只有 (int)1.5、无算术的函数）。 */
    if(n->k==N_CAST){
        Type*ce=expr_type_adt(n->e); Type*ct=expr_type_adt(n);
        int ef=ce?type_is_float_t(ce):0, tf=ct?type_is_float_t(ct):0;
        if(ef!=tf) float_conv_slot_seen=1;
    }
    /* B4-0 bug B：赋值语句整浮转换（i=a / a=i）需 F 搬运槽——变量快路径也在
     * eval_store 存前调 emit_fcvt_raw。漏判则 FSPILL_OFF=-1、写出帧外（U2 同类硬错）。 */
    if(n->k==N_ASSIGN && n->l && n->r){
        int lf=type_is_float_t(expr_type_adt(n->l)), rf=type_is_float_t(expr_type_adt(n->r));
        if(lf!=rf) float_conv_slot_seen=1;
    }
    /* B4-e：return 的整浮转换（N_RETURN 发射 emit_fcvt_raw）需 F 搬运槽。
     * 返回类型在 gen_func 里于本 walk 之前设定（CG.FUNC_RET_ADT）。 */
    if(n->k==N_RETURN && n->expr && CG.FUNC_RET_ADT && !CG.FUNC_RET_BOOL

       && type_is_float_t(expr_type_adt(n->expr))!=type_is_float_t(CG.FUNC_RET_ADT))
        float_conv_slot_seen=1;
    /* B4-e：调用实参的整浮转换（eval_call 慢路径 emit_fcvt_raw）需 F 搬运槽。
     * 判据与 fsem / eval_call 共用 float_conv_ok（含 _Bool 真值以外的标量转换）。 */
    if(n->k==N_CALL && n->cx)
        for(int i=0;i<n->cx->nargs;i++){
            Node*arg=n->cx->args[i]; Type*pa=call_param_adt(n,i);
            if(pa&&arg&&float_conv_ok(arg,NULL,NULL,pa)){
                float_conv_slot_seen=1; break;
            }
        }
    /* B4-e：三目两臂的整浮转换（eval 的 N_IF 发射 emit_fcvt_raw）需 F 搬运槽。
     * 语句 if 的 expr_type_adt 不是浮点、两臂是语句，float_conv_ok 恒 0，不误置位。 */
    if(n->k==N_IF && n->then && n->els){
        Type*rt=expr_type_adt(n);
        if(rt&&(float_conv_ok(n->then,NULL,NULL,rt)||float_conv_ok(n->els,NULL,NULL,rt)))
            float_conv_slot_seen=1;
    }
    /* U3：浮点字面量参与（如 int a=1.0 的声明初始化、a=1.0 赋值）——
     * 这些节点在代码生成期可能触发 FCVT；误判只多占帧，漏判会写出帧外。 */
    if(n->k==N_NUM && n->s && !strcmp(n->s,TRV_FLT_MARK)) float_conv_slot_seen=1;
    /* U4-a：声明初始化的整浮转换（double a=...; __tbool b=a; char c=a）——
     * 初值是变量（N_VAR）而非字面量时上面的 N_NUM 判据抓不到，gen_init_at
     * 会按 expr_type_adt 判差异后调 emit_fcvt_raw。此处按声明目标类型与初值
     * 浮点性差异置位，宁可多占帧不漏判（漏判写出帧外是 U2 实测过的硬错）。 */
    if(n->k==N_DECL && n->dx && n->dx->dinit && n->dx->dtypes_adt)
        for(int i=0;i<n->dx->ndecls;i++){
            Node*ini=n->dx->dinit[i]; Type*tt=n->dx->dtypes_adt[i];
            if(!ini||!tt) continue;
            int ef=type_is_float_t(expr_type_adt(ini)), tf=type_is_float_t(tt);
            if(ef!=tf){ float_conv_slot_seen=1; break; }
        }
    return float_conv_slot_seen;
}
/* ---- _BitInt(N) 运行期回绕（2026-12-05）----
 * d 里是任意 40-trit 整数。常数不得走 SCRATCH（load_imm128 多段自覆写），用双临时。 */
/* 任意整数 → 原始位型：d = d mod 2^N（C 余数符号同被除数），负则 +2^N */
static void bitint_to_raw(int d,int n){
    int save=CG.TDN; int t=tacq(); int u=tacq();
    load_imm128(t,bitint_pow2(n));
    emit_rr("REM", d, d, t);
    emit_ri("SLTI", u, d, 0);             /* u = d < 0 */
    emit_rr("MUL", u, u, t);
    emit_rr("ADD", d, d, u);
    CG.TDN=save;
}
/* 任意整数 → 0..m−1（floor mod）。REM 是截断余数（负值保持负号），
 * 所以负时要补一个 m。常数走双临时，SCRATCH 不参与（load_imm 多段自覆写）。 */
static void mod_floor_imm(int d,long long m){
    int save=CG.TDN; int t=tacq();
    load_imm(t,m);
    emit_rr("REMU", d, d, t);             /* 无符号余数 = floor mod（负值按 3^40−v 解释，结果仍 0..m−1） */
    CG.TDN=save;
}
/* 原始位型（0..2^N−1）→ 有符号数学值：d ≥ 2^(N−1) 则减 2^N */
static void bitint_sign_extend(int d,int n){
    int save=CG.TDN; int t=tacq(); int u=tacq();
    load_imm128(t,bitint_pow2(n-1));
    emit_ri("ADDI", u, t, -1);            /* u = 2^(N−1) − 1 */
    emit_rr("SLTU", u, u, d); /* u = (2^(N−1)−1) < d */
    emit_rr("MUL", u, u, t);
    emit_rr("ADD", u, u, u);  /* u = (d ≥ half) · 2^N */
    emit_rr("SUB", d, d, u);
    CG.TDN=save;
}
/* 任意整数 → _BitInt(N) 规范值（cast / return 用） */
static void bitint_canon(int d,int n,int sgnd){
    bitint_to_raw(d,n);
    if(sgnd) bitint_sign_extend(d,n);
}
/* 两个位精度操作数的常用算术转换结果类型（C23 6.3.1.8）：同号取宽者、同宽异号取无符号、
 * 异号异宽取宽者（有符号者更宽时它能表示全部无符号值 → 有符号；否则无符号）。
 * 只有当**两个**操作数都是位精度类型时才返回非 NULL——与标准整型混合时，本目标的
 * int（40-trit）能表示全部 _BitInt(≤64) 的值，按 int 运算，无需回绕。
 * 运算结果必须回绕到该类型：`_BitInt(4) x=5,y=6; x+y` 是 −5 不是 11（位精度整数
 * 不做整型提升——clang/gcc/tri-tcc 同此口径）。 */
static Type*bitint_result_t(Type*a,Type*b){
    int wa,wb,sa,sb,w,s;
    if(!a||!b||type_kind(a)!=TY_BITINT||type_kind(b)!=TY_BITINT) return NULL;
    wa=type_bit_width(a); wb=type_bit_width(b); sa=a->bit_signed; sb=b->bit_signed;
    if(sa==sb){ w=wa>=wb?wa:wb; s=sa; }
    else if(wa==wb){ w=wa; s=0; }
    else if((!sa&&wa>wb)||(!sb&&wb>wa)){ w=wa>wb?wa:wb; s=0; }
    else { w=wa>wb?wa:wb; s=1; }
    return type_bitint(CX.types,w,s);
}
/* 左值是 _BitInt 时，把"刚存进去的值"所在寄存器规范化成数学值——赋值/自增表达式的值
 * 是赋值后对象的值（C23 6.5.16p3），存进去的是原始位型，表达式里要拿到的却是 −7 而非 9。 */
static void bitint_canon_t(Type *ty,int d){
    if(ty&&type_kind(ty)==TY_BITINT) bitint_canon(d,type_bit_width(ty),ty->bit_signed);
}
/* `_Bool` 左值的赋值 / 前置自增，其表达式值 = 归一后的对象值（C 6.5.16p3：赋值的值是
 * 左值在赋值后的值）。v 可能是常驻寄存器（右侧是寄存器变量）——不能就地改，先拷进临时。 */
static int bool_canon_value(Type *ty,int v){
    if(!ty||type_kind(ty)!=TY_BOOL) return v;
    if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI", c, v, 0); v=c; }
    emit_rr("SLTU", v, ZERO, v);
    return v;
}
/* auto 语义判定（C3）：TY_OPAQUE(auto)（parse_type_adt 2477 按构造给出）；同 is_va_list_t 口径 */
static int is_auto_t(Type *t){ return t&&type_kind(t)==TY_OPAQUE&&!strcmp(type_opaque_name(t),"auto"); }
/* va_list 语义判定（C3）：TY_OPAQUE(va_list)——ty_strcmp 误计修正的语义侧（吃 Type* 不吃串） */
static int is_va_list_t(Type *t){ return t&&type_kind(t)==TY_OPAQUE&&!strcmp(type_opaque_name(t),"va_list"); }
/* 合成槽规范单例（C2-e3b）：编译器自管的字槽（CSAVE/步长表/实参暂存/块标记/VLA 维度等）
 * 无声明可挂，统一 8-tryte int 槽；char 填充用 TY_CHAR（SB 截 1 tryte）。type_basic 走驻留表。 */
static Type *slot_int_t(void){ static Type *t; if(!t) t=type_basic(CX.types,TY_INT); return t; }
static Type *slot_char_t(void){ static Type *t; if(!t) t=type_basic(CX.types,TY_CHAR); return t; }
static void load_mem(int dst,int base,int off,Type *ty){
    TypeKind k=type_kind(ty);
    chk_off(off);
    if(k==TY_BITINT){                                         /* C23 _BitInt(N)：读原始位型 → 有符号还原 */
        emit_ldst("LW", dst, off, base);
        if(ty->bit_signed) bitint_sign_extend(dst,ty->bit_width);
        return;
    }
    if(k==TY_BOOL)                                            /* _Bool：对象里只会是 0/1 */
        emit_ldst("LBU", dst, off, base);
    else if(k==TY_SCHAR || k==TY_TBOOL)                       /* LB：符号扩展（TY_TBOOL=有符号字节容器） */
        emit_ldst("LB", dst, off, base);
    else if(k==TY_CHAR || k==TY_UCHAR)                        /* 其余 char 零扩展（串层 char_signed 同口径） */
        emit_ldst("LBU", dst, off, base);
    else if(k==TY_TINT2)
        emit_ldst("LW4", dst, off, base);
    else
        emit_ldst("LW", dst, off, base);
}
static void store_mem(int src,int base,int off,Type *ty){
    TypeKind k=type_kind(ty);
    chk_off(off);
    if(k==TY_BITINT){                                         /* C23 _BitInt(N)：存原始位型。
        在临时寄存器里回绕——不改写调用方的寄存器（`int c = (b = 9);` 的表达式值
        仍须是 b 的数学值 −7，不是原始位型 9）。 */
        int save=CG.TDN; int r=tacq();
        emit_ri("ADDI", r, src, 0);
        bitint_to_raw(r,ty->bit_width);
        emit_ldst("SW", r, off, base);
        CG.TDN=save; return;
    }
    if(k==TY_BOOL){                                           /* _Bool：归一到 0/1 再存 */
        int save=CG.TDN; int r=tacq();
        emit_rr("SLTU", r, ZERO, src);
        emit_ldst("SB", r, off, base);
        CG.TDN=save; return;
    }
    if(k==TY_CHAR || k==TY_SCHAR || k==TY_UCHAR || k==TY_TBOOL)
        emit_ldst("SB", src, off, base);
    else if(k==TY_TINT2)
        emit_ldst("SW4", src, off, base);
    else
        emit_ldst("SW", src, off, base);
}
/* 0.1.16：任意栈帧偏移（自举 TU 帧 >1093 tryte）。小偏移一条 ADDI/LW；
 * 大偏移先用 SCRATCH 物化偏移再相加。地址寄存器不得与 SCRATCH 冲突。 */
static int off_small(int off){ return off >= -1093 && off <= 1093; }
static void addr_add_off(int dst, int base, int off) {
    if (off_small(off)) { emit_ri("ADDI", dst, base, off); return; }
    if (dst == base) {
        load_imm(SCRATCH, off);
        emit_rr("ADD", dst, base, SCRATCH);
    } else {
        load_imm(dst, off);
        emit_rr("ADD", dst, base, dst);
    }
}
static void load_off(int dst, int base, int off, Type *ty) {
    if (off_small(off)) { load_mem(dst, base, off, ty); return; }
    int adr = (dst == SCRATCH) ? 31 : SCRATCH;
    load_imm(adr, off);
    emit_rr("ADD", adr, base, adr);
    load_mem(dst, adr, 0, ty);
}
static void store_off(int src, int base, int off, Type *ty) {
    if (off_small(off)) { store_mem(src, base, off, ty); return; }
    int adr = (src == SCRATCH) ? 31 : SCRATCH;
    load_imm(adr, off);
    emit_rr("ADD", adr, base, adr);
    store_mem(src, adr, 0, ty);
}
static void load_glob(int dst,Global*g){
    /* 数据地址符号化（2026-11-22 §5.7）：烘焙常量在跨单元重排后错位（ecvt IN[40]
       实测踩烂库全局）；&name 在汇编期绑定到合并后的新槽 */
    emit_ri_sym("ADDI", SCRATCH, ZERO, g->name);
    if(!g->adt){ fprintf(stderr,"internal: global '%s' has no semantic type\n",g->name); exit(1); }   /* C2-e3b：导入不可解码串=诚实内部错误 */
    load_mem(dst,SCRATCH,0,g->adt);
}
static void store_glob(int src,Global*g){
    emit_ri_sym("ADDI", SCRATCH, ZERO, g->name);
    if(!g->adt){ fprintf(stderr,"internal: global '%s' has no semantic type\n",g->name); exit(1); }   /* C2-e3b */
    store_mem(src,SCRATCH,0,g->adt);
}
/* 地址表达式的深度：以带运行期维度的数组变量（VMT 形参 / VLA）为根逐层数——取下标剥一层（深度 +1），
 * 解引用等价于 [0]（深度 +1），取地址回到指针（深度 -1），指针 ± 整数、p++ 的值不改深度。
 * 深度 d 的数组操作数再取下标，步长取第 d 个运行期步长槽：int (*p)[2][n] 的 (*p)[i][j]
 * 与 p[0][i][j] 同深度。此前只认「变量」与「下标链」，解引用出来的数组按 8 tryte 步进
 * （(*p)[i][j] 读错行，c50272c 起即如此）。取不到返回 0。 */
static int vmt_index_depth(Node*l, LocVar**out, int*depth){
    Node *inner=NULL;
    if(!l) return 0;
    if(l->k==N_VAR){ LocVar*v=findloc(l->s);
        if(v&&(v->is_vmt||v->is_vla)){ *out=v; *depth=0; return 1; } return 0; }
    if(l->k==N_INDEX||l->k==N_DEREF) inner=(l->k==N_INDEX)?l->l:l->e;
    else if(l->k==N_ADDR&&l->e) inner=l->e;      /* &a[i]：回到指针，深度减一 */
    else if(l->k==N_BIN&&l->s&&(!strcmp(l->s,"+")||!strcmp(l->s,"-"))){
        Type *lt=expr_type_adt(l->l);             /* 指针 ± 整数：只看指针一侧 */
        inner=(lt&&(type_is_ptr_t(lt)||type_kind(lt)==TY_ARRAY))?l->l:l->r;
    }
    else if((l->k==N_POSTINC||l->k==N_PREINC)&&l->e) inner=l->e;
    if(!inner) return 0;
    {   LocVar*v=NULL; int d=0;
        if(vmt_index_depth(inner,&v,&d)){
            if(l->k==N_ADDR){ if(d<1) return 0; *out=v; *depth=d-1; return 1; }
            *out=v; *depth=(l->k==N_INDEX||l->k==N_DEREF)?d+1:d; return 1; }
    }
    return 0;
}
/* 深度为 depth 的数组操作数取下标用的运行期步长槽（VMT 形参查 stride_off 表，VLA 查维度槽）。
 * 这一层是静态大小则返回 -1：调用方按类型大小算。下标、sizeof、指针运算三处共用。 */
static int rt_stride_off(LocVar*v,int depth){
    if(getenv("TRVStrideDbg")&&v&&v->name) fprintf(stderr,"[stride] var=%s depth=%d is_vmt=%d is_vla=%d nd=%d\n",v->name,depth,v->is_vmt,v->is_vla,v->vla_ndims);
    if(!v||depth<0) return -1;
    if(v->is_vmt){ VmtVar*vi=vmt_var_of(v); return (vi&&depth<vi->ndims)?vi->stride_off[depth]:-1; }
    if(v->is_vla){ int levels=v->vla_ndims-1; return depth<levels?v->off+16+8*depth:-1; }   /* 40-trit：槽=off+16+8*l（9-tryte 旧式残留已清） */
    return -1;
}
/* 标量初始化项：拆掉包着标量的花括号（`(int){{7}}`、成员 `{3}`、`int x = {7}`）。
 * 空列表原样返回（调用方按 0 处理）。与声明路径"标量 {x}：取第一个元素"同口径。 */
static Node*scalar_init_item(Node*init){
    Node*first=init;
    while(first&&first->k==N_INITLIST&&first->lx->nitems>0) first=first->lx->items[0];
    return first;
}
/* 把"元素的起始地址"算进寄存器并返回 */
static int addr_of(Node*n){
    Node*lv = (n->k==N_ADDR)? n->e : n;
    if(lv->k==N_COMPOUND&&!struct_of(lv->cx?lv->cx->fty:NULL)&&!(lv->cx&&lv->cx->fty&&type_kind(lv->cx->fty)==TY_ARRAY)){   /* C2-b */
        /* &(T){v}（标量复合字面量的地址）：对象落帧内匿名缓冲——值语境不占缓冲
           （eval_r N_COMPOUND 直接走标量求值），只有取地址才真的物化 */
        int base=CG.SRET_BASE+(lv->cx?lv->cx->sret_off:-1);
        int d0=CG.TDN; int v=eval(lv);
        store_off(v,8,base,lv->cx?lv->cx->fty:NULL);
        CG.TDN=d0;
        { int a=tacq(); addr_add_off(a,8,base); return a; }
    }
    if(lv->k==N_VAR){
        LocVar*v=findloc(lv->s);
        if(!v){
            Global*g=global_find(lv->s);
            if(g){ int r=tacq(); emit_ri_sym("ADDI", r, ZERO, g->name); return r; }
            {   /* &func 取函数地址豁免；真未声明 → 报错（静默地址 0 = 零页写）。
                   地址走符号 ADDI（汇编期绑定，含导入函数）——烘焙常量会被
                   peephole 前移变陈旧（cmp_char 44 vs 40 实证） */
                if(is_known_fn(lv->s)){ int r=tacq(); emit_ri_sym("ADDI", r, ZERO, lv->s); return r; }
            }
            fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
            exit(2);
        }
        if(v->is_static){
            int r=tacq();
            emit_ri_sym("ADDI", r, ZERO, v->g->name);
            return r;
        }
        if(v->is_vla){ int r=tacq(); load_off(r,8,v->off,slot_int_t()); return r; }
        if(!v->spilled){
            fprintf(stderr,"UNSUPPORTED: address of register-allocated local '%s'\n",lv->s);
            exit(2);
        }
        { int r=tacq();
        /* &x：x 的栈槽地址。指针变量也一样——&p 要的是 p 自身的
         * 槽地址（char**），不是 p 的值（那是 *p / N_DEREF 的语义，
         * 在 eval N_DEREF 分支处理）。 */
        addr_add_off(r, 8, v->off);
        return r; }
    }
    if(lv->k==N_DEREF){ int a=eval(lv->e); return rwcopy(a); }   /* *p 的地址= p 的值，不能改写 p */
    if(lv->k==N_INDEX){
        Type *bt=expr_type_adt(lv->l);
        Type *et=bt?type_base(bt):NULL;
        int es=et?(int)type_size(et):8;
        if(es<=0) es=8;
        int base = (bt && type_kind(bt)==TY_ARRAY)? addr_of(lv->l)
                                                    : rwcopy(eval(lv->l));
        LocVar *vv=NULL; int vdepth=-1;
        vmt_index_depth(lv->l,&vv,&vdepth);
        int stride_off=rt_stride_off(vv,vdepth);
        int rt_stride = stride_off>=0;
        int dbase = CG.TDN;                        /* base 之后的水位 = 结果所在深度+1 */
        int idx  = eval(lv->r);
        if(rt_stride){
            int st=tacq();
            load_off(st, 8, stride_off, slot_int_t());
            if(in_tpool(idx)) emit_rr("MUL", idx, idx, st);
            else { int t=tacq(); emit_rr("MUL", t, idx, st); idx=t; }
        } else if(es!=1){
            load_imm(SCRATCH,es);
            if(in_tpool(idx)) emit_rr("MUL", idx, idx, SCRATCH);
            else {                              /* 索引直接来自变量寄存器，缩放要用临时 */
                int t=tacq();
                emit_rr("MUL", t, idx, SCRATCH);
                idx=t;
            }
        }
        emit_rr("ADD", base, base, idx);
        /* 按标记回退水位：索引是表达式才占过临时，是变量则根本没占，
           用 TDN-- 会把 base 一起释放掉，导致上层复用 base 的寄存器。 */
        CG.TDN=dbase;
        return base;
    }
    if(lv->k==N_MEMBER){
        Type *bt=expr_type_adt(lv->l);
        int base;
        if(lv->arrow){
            base=rwcopy(eval(lv->l));
            if(bt) bt=type_base(bt);
        }
        else base=addr_of(lv->l);
        int off=-1;
        TypeStruct *sd=type_struct_info(bt);
        if(sd){
            for(int i=0;i<sd->nfields;i++)
                if(sd->fields[i].name&&!strcmp(sd->fields[i].name,lv->s)){
                    off=(int)sd->fields[i].offset; break;
                }
        }                                   /* 成员表从 Type ADT 取（C1-2 起定义即登记） */
        if(off<0){
            char *sty=bt?type_to_string(bt):NULL; /* TRV-TY-EXEMPT: member-diag 未知成员诊断打印 C4 */
            fprintf(stderr,"UNSUPPORTED: unknown member '%s' (base '%s', base-expr kind=%d name=%s, arrow=%d, fn=%s)\n",
                    lv->s,sty?sty:"(null)",lv->l?(int)lv->l->k:-1,(lv->l&&lv->l->s)?lv->l->s:"?",lv->arrow,CG.CURFN?CG.CURFN:"?");
            free(sty); exit(2);
        }
        if(off) addr_add_off(base,base,off);
        return base;
    }
    return eval(n);
}

static int eval(Node*n){
    if(++SYM.GDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"expression AST too deep on eval (>%d)\n",AST_DEPTH_MAX); exit(1); }
    /* M3-3c：表达式求值期间发射的记录带类型来源。按节点来源判（不按 n->ty 有无判）：
     * 合成节点= TEMP，源码节点= ADT。出 eval 即恢复——序言/尾声/_start/导入体仍是 NA。 */
    int ts0=CG.TSRC_CUR;
    CG.TSRC_CUR = (n&&n->synth)?TY_SRC_TEMP:TY_SRC_ADT;
    int r=eval_r(n);
    CG.TSRC_CUR=ts0;
    SYM.GDEPTH--;
    return r;
}
static LocVar *vmt_of(Node*n, int *depth){
    LocVar *v=NULL; int d=-1;
    if(vmt_index_depth(n,&v,&d)){ *depth=d; return v; }
    return NULL;
}
/* 自增自减的步长加法：dst = src + 步长。指针按所指对象的大小缩放（语义类型优先，取不到按布局串）；
 * 所指对象带运行期维度（指向数组的指针形参，p++ / --p）时步长在步长槽里，走 ADD / SUB——
 * 此前一律拼成立即数，p++ 走不满一行。d 只取 ±1。l 与 g 恰一非空（局部变量 / 全局量）。 */
static void inc_step_add(int dst,int src,LocVar *l,Global *g,int d){
    int so=(l&&l->is_vmt)?rt_stride_off(l,0):-1;
    if(so>=0){
        int st=tacq(); load_off(st,8,so,slot_int_t());
        emit_rr(d<0?"SUB":"ADD", dst, src, st);
        return;
    }
    long long es=0;
    Type *t=(l&&l->adt)?l->adt:(g?g->adt:NULL);
    if(t&&type_is_ptr_t(t)){ Type *et=type_base(t); if(et) es=type_size(et); }
    if(es<=0){ char *sty=l?l->ty:(g?g->ty:NULL);   /* 语义类型缺席（TRVO 导入等）退回布局串 */
        if(is_ptr(sty)){ char pb[160]; pointee(sty,pb,sizeof pb); es=ty_bytes(pb); } /* TRV-TY-EXEMPT: pointee-sentinel pointee 哨兵三连（B8 复核 Type* 空判定） C4 */
        else es=1; }
    emit_ri("ADDI", dst, src, d*es);
}
/* 原子标量判定：adt 顶层带 TQ_ATOMIC 且是 AMO 可及标量（int/char/lint/指针）。
 * 聚合体在声明处已拒绝（spec_out 诊断边界），这里只剩标量形态。 */
static Type *atomic_scalar_ty(Node*lv){
    Type*t=lv?expr_type_adt(lv):NULL;
    if(!t||!type_is_atomic(t)) return NULL;
    /* 8-tryte 整型判据本地展开（hir_lint_t 是 be_cg_hir.c static，unity 序不可前引） */
    switch(type_kind(t)){
    case TY_SHORT: case TY_USHORT: case TY_UINT: case TY_LONG: case TY_ULONG:
    case TY_LLONG: case TY_ULLONG: case TY_ENUM:
        return t;
    default: break;
    }
    if(type_is_ptr_t(t)||type_kind(t)==TY_INT||type_kind(t)==TY_CHAR) return t;
    return NULL;
    return NULL;
}
/* 原子 RMW 形态护栏：AMO 需要稳定地址与 ISA 对应算子；不满足 → 诚实拒绝。
 * 静默落到通用 load/改/store 在 ISR 窗口会丢更新（真语义禁令，不降级）。 */
static void atomic_shape_reject(int line,const char*what){
    fprintf(stderr,"L%d: UNSUPPORTED: 原子%s 仅支持对象名形态（成员/下标/解引用地址求值中"
            "或无 ISA 对应 AMO 算子——LRW/SCW 循环后续刀排期，不静默降级）\n",line,what);
    exit(2);
}
/* 间接调用的被调地址所在寄存器。解引用形态 (*fp)(…)：fp 指向函数时，函数指称的地址就是 fp 的值——
 * 那一层解引用不发射 load（类型未知也按这个旧口径）；fp 指向「函数指针」时（int (**pp)(int); (*pp)(…)，
 * 或 *(tab + i)）*fp 仍是指针，要多读一次——此前解析期把解引用丢掉，这类调用跳进数据。
 * 其余目标（变量 / 成员 / 下标 / 强转 / 调用结果）求值即得函数地址。 */
static int call_target_reg(Node *e){
    Type *t=expr_type_adt(e);
    if(e->k==N_DEREF&&!(t&&type_kind(t)==TY_PTR)) return eval(e->e);
    return eval(e);
}
/* 初始化式生成（gen_init_at）放临时寄存器的水位基线：语句级声明是 0；复合字面量在表达式里求值时是
 * 进入时的 TDN——外层表达式可能有活着的临时（`x * 2 + (struct P){7}.a` 应得 67，此前初始化式把水位
 * 归零、覆写外层的临时，实得 14）。eval_r N_COMPOUND 进入时置位、返回前复原。 */
static int eval_leaf(Node*n){
    switch(n->k){
    case N_NUM: {
        for(int i=0;i<CG.CC_N;i++) if(CG.CC_V[i]==n->numw) return CG.CC_R[i];  /* 已预装：只读共享 */
        int r=tacq(); load_imm128(r,n->numw); return r;
    }
    case N_STR: { int r=tacq(); char sb[64]; snprintf(sb,sizeof(sb),"__strocc_%d",n->strsym); emit_ri_sym("ADDI", r, ZERO, sb); return r; }
    case N_SIZEOF: {                                /* gen 期折叠：局部类型此刻已在 LOC 表
     * （TDN 不归零——组合表达式里归零会让后续求值复用本寄存器覆写 18，实证 88≠80） */
        int r=tacq();
        if(!n->s && n->e){
            Node*e=n->e; LocVar*v=NULL; int vdepth=-1;
            if(e->k==N_VAR){ v=findloc(e->s); if(v&&v->is_vla){ load_off(r,8,v->off+8,slot_int_t()); return r; } }
            else if(e->k==N_INDEX||e->k==N_DEREF){   /* 被取下标 / 被解引用的那一层：大小 = 该深度的步长槽 */
                vmt_index_depth(e->k==N_INDEX?e->l:e->e,&v,&vdepth);
                int so=rt_stride_off(v,vdepth);
                if(so>=0){ load_off(r,8,so,slot_int_t()); return r; }
            }
        }
        Type *sof=n->cx?n->cx->fty:NULL;   /* C2-c：类型形态走操作数语义类型（解析期随节点） */
        int sz = sof ? (int)type_size(sof)
             : (n->e&&n->e->k==N_STR) ? n->e->slen
             : (n->e ? (int)type_size(expr_type_adt(n->e)) : 8);
        load_imm(r, sz);
        return r;
    }
    case N_VAR: {
        LocVar*v=findloc(n->s);
        /* 局部 static：对象在全局区，名字仍按块作用域解析。 */
        if(v&&v->is_static){
            if((v->adt&&type_kind(v->adt)==TY_ARRAY)||struct_of(v->adt)) return addr_of(n);   /* C2-b */
            int r=tacq();
            load_glob(r,v->g);
            return r;
        }
        if(v&&v->is_vla) return addr_of(n);
        /* 全局优先级：局部遮蔽全局（C 作用域规则）。
         * 数组/结构体全局：值=地址；标量/指针全局：按类型 LW/LB。 */
        if(!v){
            Global*g=global_find(n->s);
            if(g){
                if((g->adt&&type_kind(g->adt)==TY_ARRAY)||struct_of(g->adt)) return addr_of(n);   /* C2-b */
                int r=tacq();
                load_glob(r,g);
                return r;
            }
            {   /* 函数名 -> 函数地址（函数指针语义，供 __libc_start_main(main) 等）。
                   地址走符号 ADDI（汇编期绑定，含导入函数）——烘焙常量会被
                   peephole 前移变陈旧（cmp_char 44 vs 40 实证） */
                if(is_known_fn(n->s)){ int r=tacq(); emit_ri_sym("ADDI", r, ZERO, n->s); return r; }
            }
        }
        /* 数组名求值 = 数组首地址（C 的退化规则）；结构体同理 —— 结构体右值的
         * "值"就是首地址，真正按值拷贝由赋值/传参/返回这些消费方自己做。 */
        if(v&&((v->adt&&type_kind(v->adt)==TY_ARRAY)||struct_of(v->adt))) return addr_of(n);   /* C2-b */
        /* 常驻寄存器里的变量直接返回其寄存器，省掉 `ADDI t, s, 0` 这次拷贝。
           结果因此是只读的，上级若要写必须先 dstof()。 */
        if(v&&!v->spilled&&v->reg>0) return v->reg;
        int r=tacq();
        if(!v){
            /* 诚实报错（2026-11-22，未声明标识符专项）：未知符号静默零页
               比编译失败危险得多（P4 实测 IN[k] 未声明 → 全 ±0 错码）。
               函数名豁免已在上方 fn_label_addr 分支完成；隐式声明函数的
               调用走 N_CALL 名字直发 + 链接期 scan_undef，不经此路径。 */
            fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",n->s);
            exit(2);
        }
        load_off(r,8,v->off,v->adt);                            /* 按类型选 LB/LBU/LW */
        return r;
    }
    case N_UN: {
        int a=eval(n->e);
        int d=dstof(a);                                  /* -x 不能原地改写 x */
        if(!strcmp(n->s,"-")){
            if(type_is_tint_t(expr_type_adt(n->e))){
                fprintf(stderr,"UNSUPPORTED: __tint has no unary '-' (Kleene system)\n");
                exit(2);
            }
            if(float_truth_ok(NULL,expr_type_adt(n->e),NULL)){
                d=emit_fneg_raw(a,CG.TDN);              /* B4-c: TF40 符号 trit 翻转 */
            } else {
                emit_rr("SUB", d, ZERO, a);
                bitint_canon_t(expr_type_adt(n->e),d);  /* C23：-x 的结果类型仍是 x 的位精度类型 */
            }
        }
        else if(!strcmp(n->s,"!")){
            if(float_truth_ok(NULL,expr_type_adt(n->e),NULL)){
                int tv=emit_ftruth(a,CG.TDN);
                d=tv; emit_ri("SLTIU", d, d, 1);        /* !a = !(a!=+0.0)，-0.0 也假 */
            } else emit_ri("SLTIU", d, a, 1);
        }
        else if(!strcmp(n->s,"~")){
            emit_rr1("TNOT", d, a);    /* 本征：2-t，~0=-1 */
            bitint_canon_t(expr_type_adt(n->e),d);
        }
        return d;
    }
    case N_DEREF: {
        Type *bt=expr_type_adt(n->e);
        Type *ty=bt?type_base(bt):NULL;
        /* 0.1.34 根修：struct/数组的“值”=首地址（与 N_VAR/N_MEMBER 同规则），
           *p 不得按标量 load_mem 读首字段——否则 `struct S b=*p;` 整块拷贝
           从首字段值当地址源，丢高偏移字段（RAII 同名用例挖出）。 */
        if(ty && (type_kind(ty)==TY_STRUCT || type_kind(ty)==TY_UNION
                  || type_kind(ty)==TY_ARRAY))
            return addr_of(n);
        int a=eval(n->e);
        int d=dstof(a);
        if(ty) load_mem(d,a,0,ty);
        else emit_ldst("LW", d, 0, a);
        return d;
    }
    case N_ADDR: return addr_of(n->e);
    case N_INDEX:
    case N_MEMBER: {
        Type *ty=expr_type_adt(n);
        int pa=addr_of(n);
        if(ty && (type_kind(ty)==TY_STRUCT || type_kind(ty)==TY_UNION))
            return pa;                            /* 成员本身是结构体：值是首地址 */
        if(ty && type_kind(ty)==TY_ARRAY) return pa; /* 数组成员退化为指针 */
        int d=dstof(pa);
        if(ty) load_mem(d,pa,0,ty);
        else emit_ldst("LW", d, 0, pa);
        return d;
    }
    default: break;
    }
    return -1;
}
/* U4-a：窄化 cast 的源求值——源是浮点标量时先经 FCVT.W.T 向零截断成全宽整数，
 * 再交回 eval_cast 的窄化分支做 REM/SLTU/bitint_canon/REMU；源是整数时原样返回。
 * 复数分量（__real__/__imag__ "类型视图 double、载荷整数"）排除，避免把整数载荷当 raw。 */
static int eval_narrow_src(Node*src,int d0){
    int v=eval(src);
    Type*ett=expr_type_adt(src);
    /* 窄化整数源（char/bool/tbool/tint2/bitint）本就是整数载荷，不做 f2i；
     * 复数分量是"类型视图 double、载荷整数"，同样排除（既有 ABI）。 */
    if(is_narrow_int_type(ett)) return v;
    if(ett&&type_is_float_t(ett))
        return emit_fcvt_raw(v,0,d0);            /* f2i：向零截断 */
    return v;
}
static int eval_cast(Node*n,int d0){
    int ck_kind=-1;                           /* N_CAST 的目标语义种类（M3-3b B4-a：收窄判定按它） */
    switch(n->k){
    case N_CAST:
        { Type*ckt=expr_type_adt(n); ck_kind=ckt?(int)type_kind(ckt):-1; }
        /* (type)cast：TriRV 标量全部 40-trit 等宽，cast 是类型标注。
         * 例外是窄化目标 —— musl 常用形态是
         * 指针 cast 与 (unsigned) 取模，指针 cast 无操作；
         * 1-tryte（char/__tbool）mod 243 归一（signed REM ≡ mod+sx5）；
         * __tint2（C2 方案 A）mod 3^20 + sx20（与 tri-gen/py 同口径）。 */
        if(ck_kind==TY_CHAR){
            int v=eval_narrow_src(n->e,d0);      /* U4-a：源浮点先 f2i 再窄化 */
            int d=dstof(v);
            if(d!=v) emit_ri("ADDI", d, v, 0);   /* 源必须是 d 本体（dstof 可能新配） */
            mod_floor_imm(d,243);                /* DEF-CAST-NARROW-CAST-NEG-01：负值也要落到 0..242 */
            return d;
        }
        if(ck_kind==TY_BOOL){
            /* (_Bool)v = v != 0（C 6.3.1.2）。DEF-F2BOOL-CAST-01：源是浮点时必须走
             * 真值转换（FEQ(a,+0.0)）——先 f2i 向零截断会把 0.5 / 1e-10 变成 0，
             * 而 -0.0 的 raw 非零，raw != 0 又会把它判真。 */
            Type*et=expr_type_adt(n->e);
            if(et&&type_is_float_t(et)){
                int v=eval(n->e);
                return emit_ftruth(v,d0);
            }
            int v=eval_narrow_src(n->e,d0);      /* U4-a：窄化整数源原样归一 */
            return bool_canon_value(type_basic(CX.types,TY_BOOL),v);
        }
        if(ck_kind==TY_TBOOL){
            int v=eval_narrow_src(n->e,d0);      /* U4-a：源浮点先 f2i 再窄化 */
            int d=dstof(v);
            if(d!=v) emit_ri("ADDI", d, v, 0);
            mod_floor_imm(d,243);                /* 与 char 同一规则 */
            return d;
        }
        { int bw,bs; Type*cat=expr_type_adt(n);
          if(cat&&type_kind(cat)==TY_BITINT){ bw=cat->bit_width; bs=cat->bit_signed;   /* C2-f：语义版 */
              /* C23 cast 到 _BitInt(N)：化成规范值（原始位型 → 有符号还原）。
                 `(_BitInt(4))9` 的值是 −7，不是 9。 */
              int v=eval_narrow_src(n->e,d0);    /* U4-a：源浮点先 f2i 再位宽归一 */
              int d=dstof(v);
              if(d!=v) emit_ri("ADDI", d, v, 0);
              bitint_canon(d,bw,bs);
              return d;
          } }
        if(ck_kind==TY_TINT2){
            /* 常数装载不得用 SCRATCH（多段自覆写，见 load_imm128 守卫）——
               双临时 f/g 承载 3^20 与半阈值。 */
            int v=eval_narrow_src(n->e,d0);      /* U4-a：源浮点先 f2i 再窄化 */
            int f=tacq();
            int g=tacq();
            int d=dstof(v);
            load_imm(f,3486784401LL);       /* 3^20 */
            emit_rr("REMU", d, v, f);
            load_imm(g,1743392201LL);       /* 半阈值+1 */
            emit_rr("SLTU", f, d, g);
            emit_ri("SLTIU", f, f, 1);   /* d>=half → 负标志 */
            load_imm(g,3486784401LL);       /* g 复用：重装 3^20 */
            emit_rr("MUL", f, f, g);
            emit_rr("SUB", d, d, f);
            CG.TDN=d0+1;                       /* 回收 f/g 槽，d 保留为结果 */
            return d;
        }
        /* U3：标量整浮强转接 FCVT。源/目标类型由 expr_type_adt 给出：
         * 目标浮点 ← 源整数 → i2f；目标整数 ← 源浮点 → f2i（向零截断）。
         * 复数分量子树排除（__real__/__imag__ 是"类型视图 double、载荷整数"既有 ABI）。 */
        {
            int v=eval(n->e);
            int kind=conv_classify(expr_type_adt(n->e),expr_type_adt(n));
            if(kind==4) return cx_c2r_fixup(n->e,expr_type_adt(n),v);   /* CONV_C2R（fe_c:3131 定义；unity 序 be_cg_eval 在 fe_c 前用数字避免声明链） */   /* complex→实数=取实部 */
            if(kind==CONV_I2F) return emit_fcvt_raw(v,1,d0);   /* i2f：目标浮点 ← 源整数 */
            if(kind==CONV_F2I) return emit_fcvt_raw(v,0,d0); /* f2i */
            return v;
        }
    default: break;
    }
    return -1;
}
static int eval_compound(Node*n,int d0){
    switch(n->k){
    case N_COMPOUND: {
        /* 复合字面量：成员初始化写入帧内匿名缓冲，表达式值=缓冲首地址
         * （struct 表达式求值=首地址语义，与 sret 返回一致） */
        StructDef*sd=struct_of(expr_type_adt(n));
        int base=CG.SRET_BASE+(n->cx?n->cx->sret_off:-1);   /* 未经 sret_slot_walk 时按 -1 */
        if(!sd&&!(expr_type_adt(n)&&type_kind(expr_type_adt(n))==TY_ARRAY)){   /* C2-b：语义 kind */
            /* 标量复合字面量 (int){5}：直接走标量求值路径——值 = 初始化式经 (T) 转换，
               与 (T)v 同一条路，不占帧内缓冲（缓冲只给取地址，见 addr_of）。
               此前落到下面的数组缓冲路径：gen_init_at ↔ gen_init_list_node 对
               「标量类型 + 列表」互递归到栈溢出（rc=139）。 */
            Node*it=n->e?scalar_init_item(n->e):NULL;
            if(!it||it->k==N_INITLIST){                   /* (int){}：值为 0 */
                int z=tacq(); emit_ri("ADDI", z, ZERO, 0); return z;
            }
            /* 目标语义类型随复合字面量带上（DEF-CL-NARROW-01，2026-12-10）：这个临时强转节点此前只有类型串，
               下游按语义种类做的收窄（char / _Bool / __tbool / __tint2 / _BitInt）在它身上取不到类型而落空 */
            Node cv; memset(&cv,0,sizeof cv); cv.k=N_CAST; cv.s=n->s; cv.e=it; cv.ty=expr_type_adt(n);
            return eval(&cv);
        }
        if(!sd){
            /* 数组复合字面量 (int[3]){…}（2026-12-05；此前报"不是 struct"）。
               缓冲先整体清零——C11 6.5.2.5：未列出的成员/元素为 0，
               帧内缓冲是复用的，不清会读到上一轮调用的残留。 */
            int csz=(int)type_size(expr_type_adt(n));   /* C2-c */
            if(csz<=0||!n->e||(n->e->k!=N_INITLIST&&n->e->k!=N_STR)){
                fprintf(stderr,"UNSUPPORTED: 复合字面量类型 '%s' 不完整或初始化式非列表\n",n->s); exit(2);
            }
            int tb=CG.INIT_TDN_BASE; CG.INIT_TDN_BASE=d0;
            for(int zb=0; zb<csz; zb++) store_off(0, 8, base+zb, slot_char_t());
            int sub=0;
            gen_init_at(expr_type_adt(n), base, n->e, &sub);   /* C2-e1 */
            CG.TDN=d0;
            int ra=tacq();
            addr_add_off(ra, 8, base);
            CG.INIT_TDN_BASE=tb;
            return ra;
        }
        /* 初始化列表走与声明同一条路（部分花括号 / 扁平续填 / 字符串 / 嵌套聚合体值）。
           缓冲先整体清零：未列出的成员为 0（C11 6.5.2.5），帧内缓冲是复用的。 */
        if(!n->e||n->e->k!=N_INITLIST){
            fprintf(stderr,"UNSUPPORTED: 复合字面量类型 '%s' 的初始化式非列表\n",n->s); exit(2);
        }
        int tb=CG.INIT_TDN_BASE; CG.INIT_TDN_BASE=d0;
        {   int csz=(int)type_size(expr_type_adt(n)), zb;   /* C2-c */
            for(zb=0; zb<csz; zb++) store_off(0, 8, base+zb, slot_char_t()); }
        {   int sub=0; gen_init_at(expr_type_adt(n), base, n->e, &sub); }   /* C2-e1 */
        CG.TDN=d0;
        int r=tacq();
        addr_add_off(r, 8, base);
        CG.INIT_TDN_BASE=tb;
        return r;
    }
    default: break;
    }
    return -1;
}
static int eval_bin(Node*n,int d0){
    switch(n->k){
    case N_BIN: {
        const char*op=n->s;
        if(!strcmp(op,",")){                            /* 逗号表达式：左操作数求值后丢弃，值与类型取右操作数 */
            eval(n->l); CG.TDN=d0;
            int r=eval(n->r);
            if(r!=CG.TPOOL[d0]){ emit_ri("ADDI", CG.TPOOL[d0], r, 0); r=CG.TPOOL[d0]; }
            CG.TDN=d0+1; return r;
        }
        if(!strcmp(op,"&&")||!strcmp(op,"||")){          /* C 短路语义 */
            /* B4-c: -0.0 已可构造，浮点侧走 emit_ftruth 的 FEQ(a,+0.0)。
             * B4-e：按每侧自己的类型取真值——此前只有「两侧都是浮点」才走 FEQ，
             * 混合形态被 fsem 整体拒；放行后若仍按整侧口径会把 -0.0 判真。
             * 整数 / 指针 / 数组侧仍 SLTU(x != 0)。 */
            int ltf=float_truth_ok(NULL,expr_type_adt(n->l),NULL)
;
            int rtf=float_truth_ok(NULL,expr_type_adt(n->r),NULL)
;
            int a=eval(n->l);
            int d=dstof(a);
            if(ltf){
                int lv=emit_ftruth(a,CG.TDN);
                if(lv!=d) emit_ri("ADDI", d, lv, 0);
            } else emit_rr("SLTU", d, ZERO, a);   /* 整数/指针：bool(x) = (x != 0) */
            char*shortl=newlbl("short"),*endl=newlbl("logic");
            emit_branch(!strcmp(op,"&&")?"BEQ":"BNE", d, ZERO, shortl);
            int b=eval(n->r);
            int bd=dstof(b);
            if(rtf){
                int rv=emit_ftruth(b,CG.TDN);
                if(rv!=bd) emit_ri("ADDI", bd, rv, 0);
            } else emit_rr("SLTU", bd, ZERO, b);
            if(bd!=d) emit_ri("ADDI", d, bd, 0);
            emit_jal(ZERO, endl);
            lbl(shortl);
            emit_ri("ADDI", d, ZERO, !strcmp(op,"&&")?0:1);
            lbl(endl);
            CG.TDN=d0+1;
            return d;
        }
        /* 常量乘法强度削减：小常量展开成加法链，避开 70ns 的硬件乘法。
         * U1-0：浮点操作数不得走整数加法链——nm->numw 是 40-trit 位模式，
         * 把 TF40 raw 当整数常量展开即静默错编；先按 expr_type_adt 判类型，
         * 浮点一律落到下方通用数值路径（U2 才在该路径接 F 算术发射）。 */
        if(!strcmp(op,"*")&&(n->l->k==N_NUM||n->r->k==N_NUM)){
            Node*nm=n->r->k==N_NUM?n->r:n->l;
            Node*vr=n->r->k==N_NUM?n->l:n->r;
            long long c=(long long)nm->numw;
            if(num_fits_ll(nm)&&!type_is_float_t(expr_type_adt(nm))&&!type_is_float_t(expr_type_adt(vr))&&c!=0&&c!=1&&c!=-1&&vr->k!=N_NUM&&mul_chain_cost(c)<=12){
                int a=eval(vr);
                int d=tacq();                          /* 必须与 a 分开：a 的原值还要用 */
                mul_const_into(d,a,c<0?-c:c);
                if(c<0) emit_rr("SUB", d, ZERO, d);
                if(d!=CG.TPOOL[d0]){ emit_ri("ADDI", CG.TPOOL[d0], d, 0); d=CG.TPOOL[d0]; }
                CG.TDN=d0+1;
                return d;
            }
        }
        Type *lt=expr_type_adt(n->l), *rt=expr_type_adt(n->r);
        {   /* __tint/__tbool Kleene 门控（批B，2026-11-23）：与 tri-tcc C1 同口径。
               允许 & |（本征直发即 TAND/TOR）与 ==/!=（位型全等）；拒绝
               ^ < > <= >= + - * / % << >>；混 int 报错（==0/!=0 常量豁免）。
               && || 走 int 真值路径（与 tri-tcc 同，不入契约）。 */
            int ltint=type_is_tint_t(lt), rtint=type_is_tint_t(rt);
            if(ltint&&rtint){
                if(strcmp(op,"&")&&strcmp(op,"|")&&strcmp(op,"==")&&strcmp(op,"!=")){
                    fprintf(stderr,"UNSUPPORTED: __tint has no '%s' (Kleene system: no xor/order/arithmetic)\n",op);
                    exit(2);
                }
            } else if(ltint!=rtint){
                int zero_side = (n->l->k==N_NUM && n->l->numw==0)
                             || (n->r->k==N_NUM && n->r->numw==0);
                if(!((!strcmp(op,"==")||!strcmp(op,"!=")) && zero_side)){
                    fprintf(stderr,"UNSUPPORTED: implicit mixing of int and __tint/__tbool is not allowed\n");
                    exit(2);
                }
            }
        }
        int a=eval(n->l);
        int b=eval(n->r);
        /* U2/U3：浮点四则接 B3 F 后端。a/b 是 TF40 raw 所在的整数寄存器；
         * 经 gen_func 预留的专用槽 FLW 进 freg（虚拟号 64..95），由
         * FADD/FSUB/FMUL/FDIV 精确算术，再 FSW 回槽、LW 回 TPOOL[d0]——
         * 维持"结果落在窗口基址"的求值不变量。freg 虚拟号绝不进 TPOOL。
         * U3：混合类型（一侧 int）时整数侧先 FCVT.F 成 TF40 raw 再入 F 算术；
         * 比较 / 真值仍由 fsem 拦住（U4）。 */
        /* M6 第三刀：复数四则（值上下文）→ __cx_scratch 静态草稿槽（P5 __compl 判例）。
         * 结果=槽地址；赋值/初始化/返回/实参的聚合拷贝路径按地址统一覆盖。
         * 局限（照抄 P5）：嵌套复数表达式共享槽——赋值/初始化位走 direct 钩子不受影响。 */
        /* M6 尾单：操作数「含载体」即入钩子（嵌套 (a+b)*(c+d) 的内层 N_BIN 类型
         * 视图不是载体——按 type_contains_complex 判）。单槽时序自洽：re 合成树
         * 先整读 scratch，store re@0 后 im 树只读 +8（trit-40：double=8 tryte，
         * 未被我方覆写）。 */
        if(lt&&rt&&(type_contains_complex(lt)||type_contains_complex(rt))
           && type_is_complex_t(lt)==type_is_complex_t(rt)
           && op[0]&&strchr("+-*/",op[0])&&!op[1]){
            Global*g=global_find("__cx_scratch");
            if(!g){ fprintf(stderr,"internal: __cx_scratch 缺失\n"); exit(3); }
            int dst=tacq();
            emit_ri_sym("ADDI",dst,ZERO,g->name);
            complex_eval_into(dst,n->l,n->r,op);
            int res=tacq(); emit_ri("ADDI",res,dst,0);
            return res;
        }
        {
            int lf=type_is_float_t(lt), rf=type_is_float_t(rt);
            int same_f=lf&&rf, mixed=(lf!=rf);
            if((same_f||mixed) && is_float_arith_op(op)){
                if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F arithmetic without raw-move slot\n"); exit(2); }
                int ra=a, rb=b;
                /* 整数侧 → TF40 raw，落到独立槽（避免覆盖另一操作数） */
                if(mixed && !lf) ra=emit_fcvt_raw(a,1,d0+2);
                else if(mixed && !rf) rb=emit_fcvt_raw(b,1,d0+2);
                int fa=facq(), fb=facq();
                if(fa<0||fb<0){
                    fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F arithmetic > %d)\n",TRV_FVAL_CAP);
                    exit(2);
                }
                int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*8;
                store_off(ra, 8, so, slot_int_t());
                if(emit_flw_v("FLW", fa, 8, so)!=0){ fprintf(stderr,"internal: FLW lhs failed\n"); exit(2); }
                store_off(rb, 8, so, slot_int_t());
                if(emit_flw_v("FLW", fb, 8, so)!=0){ fprintf(stderr,"internal: FLW rhs failed\n"); exit(2); }
                const char*fop=!strcmp(op,"+")?"FADD":!strcmp(op,"-")?"FSUB":!strcmp(op,"*")?"FMUL":"FDIV";
                if(emit_farith_v(fop, fa, fa, fb)!=0){ fprintf(stderr,"internal: F arithmetic emit failed\n"); exit(2); }
                if(emit_fsw_v("FSW", fa, 8, so)!=0){ fprintf(stderr,"internal: FSW result failed\n"); exit(2); }
                int d=CG.TPOOL[d0];
                load_off(d, 8, so, slot_int_t());
                frel(); frel();
                CG.TDN=d0+1;
                return d;
            }
        }
        /* M6 第三刀：复数相等比较（C11 6.5.9）——合成树
         * (ra==rb) && (ia==ib)（!= 取反），分量走既有 double FEQ 路径。 */
        if((op[0]=='='&&op[1]=='=')||!strcmp(op,"!=")){
            Type*clt=expr_type_adt(n->l), *crt=expr_type_adt(n->r);
            if(getenv("TRV_MEMB")) fprintf(stderr,"[cxcmp] op=%s lk=%d rk=%d ck=%d\n",op,
                clt?type_kind(clt):-1,crt?type_kind(crt):-1,clt?type_contains_complex(clt):-1);
            if(clt&&crt&&type_is_complex_t(clt)&&type_is_complex_t(crt)){
                if(getenv("TRV_MEMB")) fprintf(stderr,"[cxcmp] 命中 op=%s\n",op);
                Node*eq=cx_bin("&&",
                    cx_bin("==",cx_part(n->l,0),cx_part(n->r,0)),
                    cx_bin("==",cx_part(n->l,1),cx_part(n->r,1)));
                if(!strcmp(op,"!=")){ Node*u=nnew(N_UN); u->s=strdup("!"); u->e=eq; eq=u; }
                return eval(eq);
            }
        }
        /* B4-a: 浮点关系比较接 F 发射（值上下文）。两侧 raw 经 FLW 借入 freg，
         * emit_fcmp_v 把 0/1 落整数寄存器 CG.TPOOL[d0]（不求 FSW/LW，结果本就是
         * 整数）。映射注意：FEQ/FLT/FLE 都是「fs1 op fs2」——
         *   < → FLT(a,b)；> → FLT(b,a) 交换；<= → FLE(a,b) 不交换；
         *   >= → FLE(b,a) 交换；== → FEQ(a,b)；!= → FEQ(a,b)+SLTIU 取反。
         * 前置方案 §2.1 曾把 <=/>= 的交换写反，此处以语义为准（锁用不对称值钉死）。
         * 混合类型（一侧整数）先把整数侧 FCVT.F 成 raw，与 U3 算术同构。 */
        if(is_float_cmp_op(op)
           && (type_is_float_t(lt)||type_is_float_t(rt))){
            if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F comparison without raw-move slot\n"); exit(2); }
            int ra=a, rb=b;
            if(!type_is_float_t(lt)&&type_is_float_t(rt)) ra=emit_fcvt_raw(a,1,d0+2);
            else if(type_is_float_t(lt)&&!type_is_float_t(rt)) rb=emit_fcvt_raw(b,1,d0+2);
            int fa=facq(), fb=facq();
            if(fa<0||fb<0){
                fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F comparison > %d)\n",TRV_FVAL_CAP);
                exit(2);
            }
            int so=CG.FSPILL_OFF + (fa-TRV_FVAL_BASE)*8;
            store_off(ra, 8, so, slot_int_t());
            if(emit_flw_v("FLW", fa, 8, so)!=0){ fprintf(stderr,"internal: FLW cmp lhs failed\n"); exit(2); }
            store_off(rb, 8, so, slot_int_t());
            if(emit_flw_v("FLW", fb, 8, so)!=0){ fprintf(stderr,"internal: FLW cmp rhs failed\n"); exit(2); }
            const char*fop; int swap=0, negate=0;
            if(!strcmp(op,"<"))       { fop="FLT"; }
            else if(!strcmp(op,">"))  { fop="FLT"; swap=1; }
            else if(!strcmp(op,"<=")) { fop="FLE"; }
            else if(!strcmp(op,">=")) { fop="FLE"; swap=1; }
            else if(!strcmp(op,"==")) { fop="FEQ"; }
            else                      { fop="FEQ"; negate=1; }   /* != */
            int d=CG.TPOOL[d0];
            if(emit_fcmp_v(fop, d, swap?fb:fa, swap?fa:fb)!=0){ fprintf(stderr,"internal: F compare emit failed\n"); exit(2); }
            if(negate) emit_ri("SLTIU", d, d, 1);
            frel(); frel();
            CG.TDN=d0+1;
            return d;
        }
        /* 目标寄存器优先复用本次表达式的私有临时；两侧都是常驻寄存器
           （`a * b` 这种纯变量运算）时才新取一个。 */
        int d = in_tpool(a)? a : (in_tpool(b)? b : tacq());
        if(d!=CG.TPOOL[d0]){                    /* 维持"结果落在 TPOOL[d0]"的不变量 */
            emit_ri("ADDI", CG.TPOOL[d0], d, 0);
            d=CG.TPOOL[d0];
        }
        if(!strcmp(op,"<<")||!strcmp(op,">>")){
            /* 三值本征移位（2026-11-22 方言拍板）：<< = ×3^k（SLLI），>> =
               ÷3^k 向零截断（SRAI，≡ 除法）或 raw ÷3^k（SRLI，无符号）。
               有符号性只看**左操作数**：移位量的符号性无关紧要，
               而 char/uchar 提升成 int 后必然非负，按有符号处理结果一致。 */
            int uns = type_is_uint_t(lt);
            int isl = op[0]=='<';
            long long k;
            if(node_const_int(n->r,&k)){
                if(k<0){ fprintf(stderr,"UNSUPPORTED: 移位量为负 %lld（C 语义未定义）\n",k); exit(2); }
                if(k>4096){ fprintf(stderr,"UNSUPPORTED: 移位量 %lld 过大\n",k); exit(2); }
                if(isl) emit_shl_k(d,a,k); else emit_shr_k(d,a,k,uns);
            } else {
                /* 变量移位：单条原生指令（移位量硬件取 mod 3^7） */
                if(isl) emit_rr("SLL", d, a, b);
                else emit_rr(uns?"SRL":"SRA", d, a, b);
            }
            bitint_canon_t(lt,d);                        /* 移位结果类型 = 左操作数的位精度类型 */
            CG.TDN=d0+1;
            return d;
        }
        /* 数组退化为指针（2026-12-04 根修）：`a + 1` `2 + a` `p - a` `&a[3] - a`
         * 里数组型操作数必须按"指向首元素的指针"参与 ± 与指针差。此前只认
         * TY_PTR，数组操作数落到通用 ADD——偏移不乘元素尺寸（`int a[4];
         * *(a+1)` 读 a+1 而不是 a+9），指针差把数组当地址整数再乘回去。
         * 自编译源码不走这条路径，自举固定点与既有套件都没暴露（探针 15/22 错）。 */
        int lptr=type_is_ptr_t(lt)||(lt&&type_kind(lt)==TY_ARRAY);
        int rptr=type_is_ptr_t(rt)||(rt&&type_kind(rt)==TY_ARRAY);
        int ldepth=-1, rdepth=-1;
        LocVar *lvmt=lptr?vmt_of(n->l,&ldepth):NULL;
        LocVar *rvmt=rptr?vmt_of(n->r,&rdepth):NULL;
        if((!strcmp(op,"+")||!strcmp(op,"-"))&&lptr&&!rptr){
            int so=rt_stride_off(lvmt,ldepth), st=-1;   /* 运行期步长：VMT 形参与 VLA，含解引用出来的数组 */
            if(so>=0){ st=tacq(); load_off(st,8,so,slot_int_t()); }
            Type *et=type_base(lt);
            int es=et?(int)type_size(et):8; if(es<=0) es=8;
            if((st>=0||es!=1)&&!in_tpool(b)){
                /* 缩放结果不得落在基址寄存器上：d 优先取 a 的临时槽（数组地址
                   `a + i` 里 a 是 ADDI 出来的临时，d==a 是常态），原地 MUL 会
                   冲掉基址，随后 ADD d,a,d 变成偏移自加（*(a+i) 读错，2026-12-04）。 */
                int t=(d==a)?tacq():d;
                if(st>=0) emit_rr("MUL", t, b, st);
                else { load_imm(SCRATCH,es);
                       emit_rr("MUL", t, b, SCRATCH); }
                emit_rr(op[0]=='+'?"ADD":"SUB", d, a, t);
                CG.TDN=d0+1; return d;
            }
            if(st>=0) emit_rr("MUL", b, b, st);
            else if(es!=1){ load_imm(SCRATCH,es); emit_rr("MUL", b, b, SCRATCH); }
        } else if(!strcmp(op,"+")&&rptr&&!lptr){
            int so=rt_stride_off(rvmt,rdepth), st=-1;
            if(so>=0){ st=tacq(); load_off(st,8,so,slot_int_t()); }
            Type *et=type_base(rt);
            int es=et?(int)type_size(et):8; if(es<=0) es=8;
            if((st>=0||es!=1)&&!in_tpool(a)){
                int t=(d==b)?tacq():d;             /* 同上：乘积不得冲掉基址 b */
                if(st>=0) emit_rr("MUL", t, a, st);
                else { load_imm(SCRATCH,es);
                       emit_rr("MUL", t, a, SCRATCH); }
                emit_rr("ADD", d, t, b);
                CG.TDN=d0+1; return d;
            }
            if(st>=0) emit_rr("MUL", a, a, st);
            else if(es!=1){ load_imm(SCRATCH,es); emit_rr("MUL", a, a, SCRATCH); }
        } else if(!strcmp(op,"-")&&lptr&&rptr){
            emit_rr("SUB", d, a, b);
            int so=rt_stride_off(lvmt,ldepth);
            if(so>=0){ int st=tacq(); load_off(st,8,so,slot_int_t());
                      emit_rr("DIV", d, d, st); }
            else { Type *et=type_base(lt); int es=et?(int)type_size(et):8; if(es<=0) es=8;
                   if(es!=1){ load_imm(SCRATCH,es); emit_rr("DIV", d, d, SCRATCH); } }
            CG.TDN=d0+1;
            return d;
        }
        if(!strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")){
            /* 三值本征：TAND(min)/TOR(max)/XOR(mod-3 加)，单条直发 */
            emit_rr(op[0]=='&'?"TAND":op[0]=='|'?"TOR":"XOR", d, a, b);
            { Type*brt=bitint_result_t(lt,rt); if(brt) bitint_canon_t(brt,d); }
            CG.TDN=d0+1;
            return d;
        }
        int uns = type_is_uint_t(lt)||type_is_uint_t(rt);
        const char*ins=binop_insn(op);
        int arith=strcmp(op,"<")&&strcmp(op,"<=")&&strcmp(op,">")&&strcmp(op,">=")
                 &&strcmp(op,"==")&&strcmp(op,"!=");
        Type*brt=arith?bitint_result_t(lt,rt):NULL;      /* 比较结果是 int 0/1，不回绕 */
        if(ins){
            if(uns&&!strcmp(ins,"DIV")) ins="DIVU";
            else if(uns&&!strcmp(ins,"REM")) ins="REMU";
            emit_rr(ins, d, a, b);
        }
        else emit_rel_u(op,d,a,b,uns);
        if(brt) bitint_canon_t(brt,d);                   /* 两个位精度操作数：结果回绕到结果类型 */
        CG.TDN=d0+1;                                        /* 释放右操作数 */
        return d;
    }
    default: break;
    }
    return -1;
}
/* B4-d：浮点标量 ++/-- 的公共体。整数路径 inc_step_add 的步长是 ADDI 1，对 TF40 raw 是错编
 * （raw(1.0)=492382671561522338679，不是 1）——改走 emit_fincdec（FADD/FSUB ±1.0，借 freg 搬 raw）。
 * 按存储方式各读一次、写一次：局部变量（常驻寄存器 / 帧槽）、全局与函数内 static、经地址访问的
 * 左值（*p / v[i] / s.m——地址只求一次，与复合赋值同一个 C 法：E1 只求值一次）。
 * postfix=1 时结果取旧值，否则取新值；结果落 TPOOL[进入时的基址]，TDN 回到基址 +1——返回值仍占着
 * 池位，不能清零（清零后同一表达式里的后续临时会复用这个寄存器，把结果冲掉）。
 * 左值不是浮点标量（或是复数分量：视图 double、载荷整数）时返回 0，调用方走整数路径。 */
static int float_incdec(Node*lv,int dec,int postfix,int*res){
    Type*ft=expr_type_adt(lv);
    if(!(ft&&type_is_float_t(ft))) return 0;
    int base=CG.TDN, pa=0; Global*gg=NULL; LocVar*l=NULL;
    if(lv->k==N_VAR){
        l=findloc(lv->s);
        if(l&&l->is_static) gg=l->g;               /* 函数内 static：存储在全局区 */
        else if(!l){
            gg=global_find(lv->s);
            if(!gg){
                fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                exit(2);
            }
        }
    } else pa=(lv->k==N_MEMBER||lv->k==N_INDEX||lv->k==N_DEREF)?addr_of(lv):eval(lv);
    int oldv=tacq(), d0=CG.TDN;
    if(pa) load_mem(oldv,pa,0,ft);
    else if(gg) load_glob(oldv,gg);
    else if(l->spilled) load_off(oldv,8,l->off,l->adt);
    else emit_ri("ADDI", oldv, l->reg, 0);
    int nv=emit_fincdec(oldv,d0,dec);
    if(pa) store_mem(nv,pa,0,ft);
    else if(gg) store_glob(nv,gg);
    else if(l->spilled) store_off(nv,8,l->off,l->adt);
    else if(l->reg!=nv) emit_ri("ADDI",l->reg,nv,0);
    int rv=postfix?oldv:nv;                        /* 后缀：旧值；前缀：新值 */
    int r0=CG.TPOOL[base];
    if(rv!=r0) emit_ri("ADDI", r0, rv, 0);         /* 经地址访问时基址被地址临时占着，写回后它就没用了 */
    CG.TDN=base+1;
    *res=r0;
    return 1;
}
/* M6 第三刀：复数分量合成树 —— __real__/__imag__ 生成 re/im 成员访问（N_MEMBER，
 * 类型视图 double），分量四则走既有 double F 路径（FADD/FSUB/FMUL/FDIV 精确算术）。
 * synth=1 标记合成节点（语义走查豁免，与复合赋值站点同口径）。 */
static Node *cx_part(Node*z,int im){
    Node*m=nnew(N_MEMBER); m->s=im?"im":"re"; m->l=z; m->synth=1; return m;
}
static Node *cx_bin(const char*op,Node*l,Node*r){
    Node*b=nnew(N_BIN); b->s=strdup(op); b->l=l; b->r=r; b->synth=1; return b;
}
/* (a op b) 的 re/im 分量表达式（C99 复数四则逐分量展开）：
 *   +/-: re=a.re∘b.re, im=a.im∘b.im
 *   *  : re=a.re*b.re - a.im*b.im, im=a.re*b.im + a.im*b.re
 *   /  : den=b.re*b.re + b.im*b.im; re=(a.re*b.re + a.im*b.im)/den, im=(a.im*b.re - a.re*b.im)/den */
static Node *cx_re_expr(Node*a,Node*b,const char*op){
    if(!strcmp(op,"+")||!strcmp(op,"-")) return cx_bin(op,cx_part(a,0),cx_part(b,0));
    if(!strcmp(op,"*")) return cx_bin("-",cx_bin("*",cx_part(a,0),cx_part(b,0)),
                                       cx_bin("*",cx_part(a,1),cx_part(b,1)));
    Node*den=cx_bin("+",cx_bin("*",cx_part(b,0),cx_part(b,0)),cx_bin("*",cx_part(b,1),cx_part(b,1)));
    return cx_bin("/",cx_bin("+",cx_bin("*",cx_part(a,0),cx_part(b,0)),cx_bin("*",cx_part(a,1),cx_part(b,1))),den);
}
static Node *cx_im_expr(Node*a,Node*b,const char*op){
    if(!strcmp(op,"+")||!strcmp(op,"-")) return cx_bin(op,cx_part(a,1),cx_part(b,1));
    if(!strcmp(op,"*")) return cx_bin("+",cx_bin("*",cx_part(a,0),cx_part(b,1)),
                                       cx_bin("*",cx_part(a,1),cx_part(b,0)));
    return cx_bin("/",cx_bin("-",cx_bin("*",cx_part(a,1),cx_part(b,0)),cx_bin("*",cx_part(a,0),cx_part(b,1))),
                  cx_bin("+",cx_bin("*",cx_part(b,0),cx_part(b,0)),cx_bin("*",cx_part(b,1),cx_part(b,1))));
}
/* 复数二元结果写入 dst 地址（re@0 / im@8，trit-40 double=8 tryte）：分量树各走一次 double F 求值 */
static void complex_eval_into(int dst,Node*a,Node*b,const char*op){
    int vre=eval(cx_re_expr(a,b,op));
    store_mem(vre,dst,0,slot_int_t());
    int vim=eval(cx_im_expr(a,b,op));
    store_mem(vim,dst,8,slot_int_t());
}
/* M6 第三刀尾单：complex→实数隐式转换落地（C11 6.3.1.7：值=实部，虚部丢弃）。
 * r=eval(src)（复数左值=载体地址）→ 原地加载 re 字。目标非浮点或源非复数不动作。 */
static int cx_c2r_fixup(Node*src, Type*target, int r){
    Type*st=expr_type_adt(src);
    if(st&&type_is_complex_t(st)&&target&&type_is_float_t(target))
        load_mem(r,r,0,slot_int_t());
    return r;
}

static int eval_store(Node*n){
    switch(n->k){
    case N_ASSIGN: {
        Node*lv=n->l;
        require_lvalue(lv,(int)n->numw);
        /* M6 第三刀尾单：复数↔实数互转赋值（C11 6.3.1.7）——C2R 取实部；R2C re=值/im=0。
         * 置于一切快路径之前（fast 路径按节点形态分流，互转形态哪条都不匹配会静默错编）。 */
        {   Type*lt0=expr_type_adt(n->l), *rt0=expr_type_adt(n->r);
            if(lt0&&rt0&&(type_is_complex_t(lt0)!=type_is_complex_t(rt0))
               &&(type_is_float_t(lt0)||type_is_float_t(rt0))
               && type_kind(lt0)!=TY_PTR && type_kind(rt0)!=TY_PTR
               && type_kind(lt0)!=TY_ARRAY && type_kind(rt0)!=TY_ARRAY){
                int dst=addr_of(n->l);
                int v=eval(n->r);
                if(type_is_complex_t(lt0)){
                    store_mem(v,dst,0,slot_int_t());          /* R2C：re=值 */
                    { int z=tacq(); load_imm(z,0); store_mem(z,dst,8,slot_int_t()); }  /* im=0 */
                } else {
                    load_mem(v,dst,0,slot_int_t());           /* C2R：值=re 字 */
                }
                int res=tacq(); emit_ri("ADDI",res,dst,0);
                return res;
            } }
        /* M6 a3：原子复合赋值 x op= e → AMO（表达式值 = 新值 = 重读）。
         * 五算子映射：+=/-= → AMOADD（- 取负）、&= → AMOAND、|= → AMOOR、^= → AMOXOR。
         * 其余算子（* / % 移位）无 ISA AMO 对应 → 诚实拒绝（LRW/SCW 循环后续刀）。
         * 普通赋值 `=` 不在此分支：原子 store = 强制访存的普通 SW（单核 seq_cst ✓）。 */
        if(n->r&&n->r->k==N_BIN&&n->r->l==lv&&n->r->s&&n->r->s[0]){
            Type*at=atomic_scalar_ty(lv);
            if(at){
                if(lv->k!=N_VAR) atomic_shape_reject((int)n->numw,"复合赋值");
                const char*ops=n->r->s;
                int a=addr_of(lv);
                int rhs=eval(n->r->r);          /* C 法：rhs 只求值一次 */
                if(ops[1]||strchr("*/%",ops[0])){
                    /* a4c：无 ISA AMO 对应的算子（* / % << >>）→ LRW/SCW 保留集循环，
                     * 算术指令与非原子 N_BIN 同口径（SLL/SRL/SRA、uns?DIVU/REMU）。 */
                    int uns=type_is_uint_t(at);
                    const char*bin = ops[0]=='*' ? "MUL" : ops[0]=='/' ? (uns?"DIVU":"DIV")
                                   : ops[0]=='%' ? (uns?"REMU":"REM")
                                   : ops[0]=='<' ? "SLL"
                                   : (uns?"SRL":"SRA");      /* '>>' */
                    char*rl=newlbl("armw");
                    lbl(rl);
                    int old=tacq();
                    emit_amo("LRW",old,0,a);
                    int t=tacq();
                    emit_rr(bin,t,old,rhs);
                    int ok=tacq();
                    emit_amo("SCW",ok,t,a);
                    emit_branch("BNE",ok,ZERO,rl);
                    {   int nv=tacq();
                        load_mem(nv,a,0,at);
                        return nv;                 /* 表达式值 = 新值（重读） */
                    }
                }
                /* AMO 单指令算子：+ - & | ^ */
                const char*amo = ops[0]=='&' ? "AMOAND"
                               : ops[0]=='|' ? "AMOOR"
                               : ops[0]=='^' ? "AMOXOR" : "AMOADD";
                int src=tacq();
                if(ops[0]=='-') emit_rr("SUB",src,ZERO,rhs);   /* x -= e ⇔ AMOADD(x, 0-e) */
                else emit_ri("ADDI",src,rhs,0);
                int old=tacq();
                emit_amo(amo,old,src,a);
                {   int nv=tacq();
                    load_mem(nv,a,0,at);       /* 表达式值 = 新值（重读） */
                    return nv;
                }
            }
        }
        Type *lvty=expr_type_adt(lv);
        /* 复合赋值 × 非平凡左值：地址只求一次（C 法：E1 仅求值一次）。
         * 复合赋值在解析期展开成 N_ASSIGN{l=lv, s=op, r=Bin(op, lv, r)}——r 与 l
         * 共享同一 lv 节点；通用路径 eval(n->r) 与存储路径各走一遍 lv，
         * `*getp() += 5`、`p[i++] += 1` 的地址副作用执行两次（tri-tcc/宿主一次；
         * 2026-12-05 L6 变异模糊挖出）。修法：地址求一次 → 存进 collect_decls 为
         * 本语句站点分配的帧槽（右值可含调用，t/a 寄存器会被踩，只能落帧）→
         * 两侧左值换成 *槽，再走通用路径（读旧值、存回都经槽，无副作用）。
         * 地址不能留在临时池寄存器里跨 eval(b2)：求值契约要求 Bin 的结果落在
         * 窗口基址 TPOOL[d0]，池内但不在窗口基址的操作数会被当目标覆写。 */
        if(n->r&&n->r->k==N_BIN&&n->r->l==lv&&lv->k!=N_VAR&&lvty){
            if(n->strsym<1||n->strsym>CG.NLOC){
                fprintf(stderr,"internal: compound-assignment site '%s=' not pre-registered\n",n->r->s);
                exit(2);
            }
            CG.LOC[n->strsym-1].adt=type_ptr(CX.types,lvty,0);   /* type_base(槽类型)===lvty */
            int d0=CG.TDN;
            int pa=addr_of(lv);                       /* 地址恰一次 */
            LocVar*h=&CG.LOC[n->strsym-1];               /* addr_of 后按 下标重取（LOC 可能已扩容） */
            store_off(pa,8,h->off,h->adt);
            CG.TDN=d0;                                   /* 释放地址临时 */
            Node*un=nnew(N_VAR); un->s=h->name; un->synth=1;
            Node*dr=nnew(N_DEREF); dr->e=un; dr->synth=1;
            Node*b2=nnew(N_BIN); b2->s=n->r->s; b2->l=dr; b2->r=n->r->r; b2->synth=1;
            n->r=b2; n->l=dr; lv=dr;
        }
        /* M6 第三刀：复数四则赋值 —— 分量合成树走 double F 路径（精确），结果写入左值。 */
        if(lvty && type_is_complex_t(lvty) && n->r && n->r->k==N_BIN
           && (strchr("+-*/",n->r->s[0])&&!n->r->s[1])
           && type_is_complex_t(expr_type_adt(n->r->l))
           && type_is_complex_t(expr_type_adt(n->r->r))){
            int dst=addr_of(lv);
            complex_eval_into(dst,n->r->l,n->r->r,n->r->s);
            int res=tacq(); emit_ri("ADDI", res, dst, 0);
            return res;
        }
        if(type_is_rec_t(lvty)){                         /* 结构体/联合体整块拷贝 */
            int dst=addr_of(lv);
            int src=addr_of(n->r);
            int sz=(int)type_size(lvty); if(sz<0) sz=0;
            for(int o=0;o<sz;o+=8){
                emit_ldst("LW", SCRATCH, o, src);
                emit_ldst("SW", SCRATCH, o, dst);
            }
            int r=tacq();
            if(dst!=r) emit_ri("ADDI", r, dst, 0);
            return r;
        }
        /* —— 目标驱动求值：把右侧直接算进左值自己的常驻寄存器 ——
           只处理最常见且无副作用的形态（常量 / x op y / 另一个变量），
           其余仍走通用路径，行为完全不变。 */
        if(lv->k==N_VAR&&n->r){
            LocVar*tg=findloc(lv->s);
            Node*rhs=n->r;
            if(tg&&!tg->spilled&&tg->reg>0&&!type_is_ptr_t(lvty)){
                /* B4-d：下面三条整数捷径（x ± 小常量 → ADDI / x * 小常量 → 加法链 / x = x ± y）只对
                 * 「左值与右操作数都不是浮点标量」成立——浮点必须走通用路径的 eval_bin F 算术。
                 * 左值是浮点：a+=b 展开成 a=a+b，命中 ADDI 会拿整数加 raw（实测 a=-3+=2 得 0）；
                 * 右操作数是浮点：i=i+a 命中 x=x±y，做成整数加 raw（HEAD 5da4258 实测 i=5 得 4+raw(1.0)；
                 * 小指数字面量的 raw 是个小整数，i=i+1e-10 同样中招）。复合赋值放行后 i+=1.5 也走这里。 */
                int fast_int_ok = !(lvty&&type_is_float_t(lvty))
                    && !(rhs->k==N_BIN&&rhs->r
                        &&type_is_float_t(expr_type_adt(rhs->r)));
                if(rhs->k==N_NUM){
                    /* U3：浮点字面量（FLT_MARK）赋给整数变量须经 FCVT.W.T，不能
                     * 把 TF40 raw 当普通整数装进变量（否则 int a=1.0 得到 raw 低位）。
                     * B4-0：反向——整数字面量/字符常量（a='c'）赋给浮点变量须经 FCVT.F
                     * 转 TF40 raw，否则把整数当 raw 存，VM 解读出错（实测 a='c' 得 0）。 */
                    Type*rt=expr_type_adt(rhs);
                    int rf=rt?type_is_float_t(rt):0;
                    int lf=type_is_float_t(lvty);
                    /* M6 第三刀尾单：复数↔实数互转（C2R 取实部 / R2C 虚部置零） */
                    if(rt&&type_is_complex_t(expr_type_adt(rhs))&&lf){
                        int cxaddr=eval(rhs);
                        load_mem(tg->reg,cxaddr,0,slot_int_t());
                        return tg->reg;
                    }
                    if(rt&&lf&&type_is_complex_t(expr_type_adt(lv))&&type_is_float_t(expr_type_adt(rhs))){
                        int v2=eval(rhs);
                        store_mem(v2,tg->reg,0,slot_int_t());
                        { int z0=tacq(); load_imm(z0,0);
                        store_mem(z0,tg->reg,8,slot_int_t()); }
                        return tg->reg;
                    }
                    if(rt&&rf!=lf){
                        int d0=CG.TDN;
                        int tmp=tacq();
                        load_imm128(tmp,rhs->numw);
                        int cv=emit_fcvt_raw(tmp,lf?1:0,d0);   /* f2i 或 i2f */
                        if(cv!=tg->reg) emit_ri("ADDI", tg->reg, cv, 0);
                        CG.TDN=0;
                        return tg->reg;
                    }
                    load_imm128(tg->reg,rhs->numw); return tg->reg;
                }
                /* x = x ± 小常量 -> 一条 ADDI（浮点让路，见 fast_int_ok） */
                if(fast_int_ok
                   && rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&!strcmp(rhs->l->s,lv->s)&&
                   rhs->r&&rhs->r->k==N_NUM&&num_fits_ll(rhs->r)&&(!strcmp(rhs->s,"+")||!strcmp(rhs->s,"-"))){
                    long long c=(long long)rhs->r->numw; if(!strcmp(rhs->s,"-")) c=-c;
                    if(c>=-1093&&c<=1093){ emit_ri("ADDI", tg->reg, tg->reg, c); return tg->reg; }
                }
                /* x = x * 小常量：加法链比 MUL 快一个数量级（浮点让路，见 fast_int_ok） */
                if(fast_int_ok
                   && rhs->k==N_BIN&&!strcmp(rhs->s,"*")&&rhs->l&&rhs->l->k==N_VAR&&
                   !strcmp(rhs->l->s,lv->s)&&rhs->r&&rhs->r->k==N_NUM){
                    long long c=(long long)rhs->r->numw;
                    if(num_fits_ll(rhs->r)&&c!=0&&c!=1&&c!=-1&&mul_chain_cost(c)<=12){
                        int t=tacq();
                        mul_const_into(t,tg->reg,c<0?-c:c);
                        if(c<0) emit_rr("SUB", t, ZERO, t);
                        emit_ri("ADDI", tg->reg, t, 0);
                        CG.TDN=0;
                        return tg->reg;
                    }
                }
                /* x = x op y（只取无符号/移位歧义的 + -；& | ^ 走通用路径的适配层）。
                 * 浮点让路（见 fast_int_ok——复合赋值浮点必须走 eval_bin F 算术）。 */
                if(fast_int_ok
                   && rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&!strcmp(rhs->l->s,lv->s)&&rhs->r){
                    const char*op=rhs->s;
                    if(!strcmp(op,"+")||!strcmp(op,"-")){
                        int b=eval(rhs->r);
                        emit_rr(binop_insn(op), tg->reg, tg->reg, b);
                        CG.TDN=0;
                        return tg->reg;
                    }
                }
                /* x = 另一个常驻变量 */
                if(rhs->k==N_VAR){
                    LocVar*sv=findloc(rhs->s);
                    /* B4-0 bug B：整浮类型不匹配时不能裸 ADDI 拷 raw，须走下方通用路径
                     * 的 emit_fcvt_raw；同类型才可直拷。复数分量整数载荷同样排除。 */
                    Type*svt=expr_type_adt(rhs);
                    int rf=svt?type_is_float_t(svt):0;
                    int lf=lvty?type_is_float_t(lvty):0;
                    int tmismatch=rf!=lf

                                  && type_kind(lvty)!=TY_PTR && type_kind(lvty)!=TY_ARRAY
;
                    if(!tmismatch && sv&&!sv->spilled&&sv->reg>0&&!(sv->adt&&type_kind(sv->adt)==TY_ARRAY)){   /* C2-b */
                        if(sv->reg!=tg->reg) emit_ri("ADDI", tg->reg, sv->reg, 0);
                        return tg->reg;
                    }
                }
            }
        }
        int v=eval(n->r);                                /* 值（也可能是左值地址的来源） */
        int d1=CG.TDN;
        /* B4-0 bug B：赋值通用路径整浮转换（i=a 的 f2i / a=i 的 i2f）。
         * 声明初始化在 gen_init_at 已接；赋值语句此前缺此步，静默把 TF40 raw 当整数存。
         * 变量快路径已在上方对类型不匹配跳过，落到这里统一转换。
         * 只处理右值类型 adt 可靠的裸标量/算术形态——N_IF 三目、N_INITLIST 复合字面量的
         * expr_type_adt 不可靠（实测 cond?a:b / (double){a} 误报 int，误转 i2f 错编），
         * 复数分量左值是「视图 double、载荷整数」，也不能转。这些形态各自语义已闭环。 */
        {
            Type*rt=expr_type_adt(n->r);
            int rf=rt?type_is_float_t(rt):0;
            int lf=lvty?type_is_float_t(lvty):0;
            int rk=n->r?(int)n->r->k:-1;
            int rsafe=(rk==N_VAR||rk==N_BIN||rk==N_NUM||rk==N_CALL
                       ||rk==N_DEREF||rk==N_INDEX||rk==N_MEMBER||rk==N_UN||rk==N_CAST);
            if(rf!=lf && lvty && rsafe
               && type_kind(lvty)!=TY_PTR && type_kind(lvty)!=TY_ARRAY
){
                /* B4-d：目标是 _Bool 时用真值（非零即真，C 6.3.1.2），不向零截断——0.5 截成 0 会把真值丢掉
                 * （基线实测 b=0.5 得 0）。_Bool 局部变量恒走帧槽（collect_decls 的 spilled 判据），
                 * 上面的变量快路径见不到 _Bool 左值，所以浮点 → _Bool 只有这一处；复数分量已在上面的条件里排除 */
                v=(type_kind(lvty)==TY_BOOL)?emit_ftruth(v,d1):emit_fcvt_raw(v,lf?1:0,d1);
            }
        }
        if(lv->k==N_VAR){
            LocVar*l=findloc(lv->s);
            Global*gg=!l?global_find(lv->s):NULL;
            if(l&&l->is_static) store_glob(v,l->g);
            else if(gg) store_glob(v,gg);
            else if(!l){
                /* 赋值目的未声明：store 静默丢弃比零页更隐蔽，必须报错 */
                fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                exit(2);
            }
            else if(l->spilled){ store_off(v,8,l->off,l->adt); }
            else if(l->reg!=v) emit_ri("ADDI", l->reg, v, 0);
        } else if(lv->k==N_DEREF){
            Type *bt=expr_type_adt(lv->e);
            Type *ty=bt?type_base(bt):NULL;
            int pa=eval(lv->e);
            if(ty) store_mem(v,pa,0,ty);
            else store_mem(v,pa,0,slot_int_t());
        } else if(lv->k==N_INDEX||lv->k==N_MEMBER){
            Type *ty=expr_type_adt(lv);
            int pa=addr_of(lv);
            if(ty) store_mem(v,pa,0,ty);
            else store_mem(v,pa,0,slot_int_t());
        } else {
            int pa=eval(lv);
            emit_ldst("SW", v, 0, pa);
        }
        CG.TDN=d1;                                          /* 丢弃地址临时，保留值 */
        if(lvty&&type_kind(lvty)==TY_BITINT){
            /* v 可能是常驻寄存器（右侧是寄存器变量）——不能就地改，先拷进临时 */
            if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI", c, v, 0); v=c; }
            bitint_canon_t(lvty,v);
        }
        v=bool_canon_value(lvty,v);
        return v;
    }
    case N_POSTINC: {
        /* 后缀：表达式值为【旧值】，副作用是 +d 写回。
         * 0.1.20：指针 ++/-- 必须按 pointee 大小缩放（p++ 曾直接 +1，
         * 指针到 typedef struct 的表遍历每次只走 1 tryte → find_inst 全 miss）。 */
        Node*lv=n->e; int d=(int)n->numw;
        require_lvalue(lv,n->slen);
        /* M6 a3：原子标量 ++/-- → AMOADD（后缀值 = AMO 返回的旧值）。
         * 指针按 pointee 大小缩放（与 inc_step_add 同口径）。 */
        {   Type*at=atomic_scalar_ty(lv);
            if(at){
                if(lv->k!=N_VAR) atomic_shape_reject(n->slen,"++/--");
                int a=addr_of(lv);
                Type*et=type_is_ptr_t(at)?type_base(at):NULL;
                int es=(et&&(int)type_size(et)>0)?(int)type_size(et):1;
                int delta=tacq();
                load_imm(delta,(long long)d*es);
                int old=tacq();
                emit_amo("AMOADD",old,delta,a);
                if(n->k==N_POSTINC) return old;
                /* 前缀：新值 = 重读（原子访问纪律：必须落内存） */
                {   int nv=tacq();
                    load_mem(nv,a,0,at);
                    return nv;
                }
            } }
        /* B4-d: 浮点标量 ++/-- 走 float_incdec（结果 = 旧值） */
        {   int rv; if(float_incdec(lv,d<0,1,&rv)) return rv; }
        int oldv;
        if(lv->k==N_VAR){
            LocVar*l=findloc(lv->s);
            oldv=tacq();
            if(!l){
                Global*gg=global_find(lv->s);
                if(!gg){
                    fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                    exit(2);
                }
                {
                    load_glob(oldv,gg);
                    int r2=tacq();
                    inc_step_add(r2,oldv,NULL,gg,d);
                    store_glob(r2,gg);
                    return oldv;
                }
            } else if(l->is_static){
                load_glob(oldv,l->g);
                int r2=tacq();
                inc_step_add(r2,oldv,l,NULL,d);
                store_glob(r2,l->g);
                return oldv;
            } else if(!l->spilled){
                emit_ri("ADDI", oldv, l->reg, 0);
                inc_step_add(l->reg,l->reg,l,NULL,d);
            } else {
                load_off(oldv,8,l->off,l->adt);
                int r2=tacq();
                inc_step_add(r2,oldv,l,NULL,d);
                store_off(r2,8,l->off,l->adt);
            }
            return oldv;
        }
        Type *ty=expr_type_adt(lv);
        int step=d;
        if(type_is_ptr_t(ty)){
            Type *et=type_base(ty);
            int es=et?(int)type_size(et):8; if(es<=0) es=8;
            step=d*es;
        }
        int pa=(lv->k==N_MEMBER||lv->k==N_INDEX||lv->k==N_DEREF)?addr_of(lv):eval(lv);
        oldv=tacq();
        if(ty) load_mem(oldv,pa,0,ty); else load_mem(oldv,pa,0,slot_int_t());
        int r2=tacq();
        emit_ri("ADDI", r2, oldv, step);
        if(ty) store_mem(r2,pa,0,ty); else store_mem(r2,pa,0,slot_int_t());
        return oldv;
    }
    case N_PREINC: {
        Node*lv=n->e; int d=(int)n->numw;
        require_lvalue(lv,n->slen);
        /* M6 a3：原子标量 ++/--（前缀）——AMOADD 后重读新值 */
        {   Type*at=atomic_scalar_ty(lv);
            if(at){
                if(lv->k!=N_VAR) atomic_shape_reject(n->slen,"++/--");
                int a=addr_of(lv);
                Type*et=type_is_ptr_t(at)?type_base(at):NULL;
                int es=(et&&(int)type_size(et)>0)?(int)type_size(et):1;
                int delta=tacq();
                load_imm(delta,(long long)d*es);
                int old=tacq();
                emit_amo("AMOADD",old,delta,a);
                {   int nv=tacq();
                    load_mem(nv,a,0,at);
                    return nv;
                }
            } }
        /* B4-d: 浮点标量 ++/-- 走 float_incdec（结果 = 新值） */
        {   int rv; if(float_incdec(lv,d<0,0,&rv)) return rv; }
        if(lv->k==N_VAR){
            LocVar*l=findloc(lv->s);
            int r=tacq();
            if(!l){
                Global*gg=global_find(lv->s);
                if(!gg){
                    fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",lv->s);
                    exit(2);
                }
                load_glob(r,gg);
                inc_step_add(r,r,NULL,gg,d);
                store_glob(r,gg); if(gg->adt) bitint_canon_t(gg->adt,r); r=bool_canon_value(gg->adt,r); return r;
            } else if(l->is_static){
                load_glob(r,l->g);
                inc_step_add(r,r,l,NULL,d);
                store_glob(r,l->g); if(l->adt) bitint_canon_t(l->adt,r); r=bool_canon_value(l->adt,r); return r;
            } else if(!l->spilled){
                inc_step_add(l->reg,l->reg,l,NULL,d);
                if(l->reg!=r) emit_ri("ADDI", r, l->reg, 0);
            } else {
                load_off(r,8,l->off,l->adt);
                inc_step_add(r,r,l,NULL,d);
                store_off(r,8,l->off,l->adt);
            }
            if(l->adt) bitint_canon_t(l->adt,r);
            return bool_canon_value(l->adt,r);
        }
        Type *ty=expr_type_adt(lv);
        int step=d;
        if(type_is_ptr_t(ty)){
            Type *et=type_base(ty);
            int es=et?(int)type_size(et):8; if(es<=0) es=8;
            step=d*es;
        }
        int pa=(lv->k==N_MEMBER||lv->k==N_INDEX||lv->k==N_DEREF)?addr_of(lv):eval(lv);
        int r=tacq();
        if(ty) load_mem(r,pa,0,ty); else load_mem(r,pa,0,slot_int_t());
        emit_ri("ADDI", r, r, step);
        if(ty) store_mem(r,pa,0,ty); else store_mem(r,pa,0,slot_int_t());
        if(ty) bitint_canon_t(ty,r);
        return bool_canon_value(ty,r);
    }
    default: break;
    }
    return -1;
}
static int eval_call(Node*n,int d0){
    switch(n->k){
    case N_CALL: {
        int nargs=n->cx->nargs;
        int sn=syscall_no(n->s);
        /* __builtin_tri_lit(x, a)：Post 文字运算直发（2026-11-23 内建，与
           tri-tcc 同名同语义；ternary-isa-design.md §6.1）。a 编译期常量
           0..2；超界/非常量诚实报错（exit 2 口径）。结果类型同 x（词级 int）。 */
        /* M6 第一刀 a4（2026-12-29）：__atomic_* 内置拦截（GCC 兼容名，<stdatomic.h> 的落地基座）。
         * 单核语义锚：memory_order 全归一 seq_cst（order 实参收下即弃——签名兼容是头文件
         * 契约；consume→acquire 降级照抄 GCC/LLVM）。
         * exchange/test_and_set/clear = AMOSWAP 单指令；fetch_add/sub/and/or/xor = AMO 系列；
         * compare_exchange 与其余形态走 LRW/SCW 保留集循环（SC 0=成功、1=保留失效 →
         * BNE 重试；vm.c amo_exec 语义）。未实现名诚实拒绝，绝不静默落链接错。 */
        if(n->s&&!strncmp(n->s,"__atomic_",9)){
            int na=n->cx->nargs;
            Node*p0=na?n->cx->args[0]:NULL;
            Type*pt=p0?expr_type_adt(p0):NULL;
            Type*et=(pt&&type_kind(pt)==TY_PTR)?type_base(pt):slot_int_t();
            if(!p0||(pt&&type_kind(pt)!=TY_PTR)){
                fprintf(stderr,"UNSUPPORTED: %s 第 1 实参须为指向原子对象的指针\n",n->s); exit(2);
            }
            int a=eval(p0);                     /* 指针值 = 对象地址 */
            if(!strcmp(n->s,"__atomic_load_n")&&na==2){
                int r=tacq(); load_mem(r,a,0,et); return r;
            }
            if(!strcmp(n->s,"__atomic_store_n")&&na==3){
                int v=eval(n->cx->args[1]);
                store_mem(v,a,0,et);
                return v;                        /* GCC 语义：返回写入值 */
            }
            if(!strcmp(n->s,"__atomic_exchange_n")&&na==3){
                int v=eval(n->cx->args[1]);
                int old=tacq();
                emit_amo("AMOSWAP",old,v,a);
                return old;
            }
            if(!strncmp(n->s,"__atomic_fetch_",15)&&na==3){
                const char*o=n->s+15;
                const char*amo=NULL;
                if(!strcmp(o,"add")) amo="AMOADD";
                else if(!strcmp(o,"and")) amo="AMOAND";
                else if(!strcmp(o,"or")) amo="AMOOR";
                else if(!strcmp(o,"xor")) amo="AMOXOR";
                if(amo){
                    int v=eval(n->cx->args[1]);
                    int old=tacq();
                    emit_amo(amo,old,v,a);
                    return old;
                }
                if(!strcmp(o,"sub")){
                    /* 无 AMOSUB：0−v 后 AMOADD（40-trit 加法群取逆） */
                    int v=eval(n->cx->args[1]);
                    int nv=tacq();
                    emit_rr("SUB",nv,ZERO,v);
                    int old=tacq();
                    emit_amo("AMOADD",old,nv,a);
                    return old;
                }
            }
            if(!strcmp(n->s,"__atomic_compare_exchange_n")&&na>=4){
                /* LR-SC 循环：比较失败 *expected=old 且返 0（C11 7.17.7.4）；成功返 1 */
                int des=eval(n->cx->args[2]);
                int exp=eval(n->cx->args[1]);    /* 指针：指向期望旧值槽 */
                char*rl=newlbl("acas_r"),*fx=newlbl("acas_f"),*nd=newlbl("acas_d");
                lbl(rl);
                int old=tacq();
                emit_amo("LRW",old,0,a);
                int ev=tacq();
                load_mem(ev,exp,0,slot_int_t());
                emit_branch("BNE",old,ev,fx);    /* old != *expected → 失败路径 */
                int ok=tacq();
                emit_amo("SCW",ok,des,a);
                emit_branch("BNE",ok,ZERO,rl);   /* SC 失败(≠0) → 重试 */
                int d=tacq();
                emit_ri("ADDI",d,ZERO,1);
                emit_jal(ZERO,nd);
                lbl(fx);
                store_off(old,exp,0,slot_int_t());   /* *expected = old */
                emit_ri("ADDI",d,ZERO,0);
                lbl(nd);
                return d;
            }
            if(!strcmp(n->s,"__atomic_test_and_set")&&na==2){
                int one=tacq(); load_imm(one,1);
                int old=tacq();
                emit_amo("AMOSWAP",old,one,a);
                emit_rr("SLTU",old,ZERO,old);    /* bool(旧值) */
                return old;
            }
            if(!strcmp(n->s,"__atomic_clear")&&na==2){
                int zero=tacq(); emit_ri("ADDI",zero,ZERO,0);
                int old=tacq();
                emit_amo("AMOSWAP",old,zero,a);
                return zero;
            }
            fprintf(stderr,"UNSUPPORTED: __atomic builtin '%s' 未实现（M6 第一刀面外——诚实拒绝）\n",n->s);
            exit(2);
        }
        if(!strcmp(n->s,"__builtin_tri_lit")){
            Node *xa;
            if(nargs!=2){ fprintf(stderr,"UNSUPPORTED: __builtin_tri_lit expects 2 args\n"); exit(2); }
            xa=n->cx->args[1];
            if(xa->k!=N_NUM || xa->numw<0 || xa->numw>2){
                fprintf(stderr,"UNSUPPORTED: __builtin_tri_lit expects constant a in 0..2\n");
                exit(2);
            }
            {
                int r=eval(n->cx->args[0]);
                int d=tacq();
                emit_tlit((int)xa->numw,d,r);
                /* 结果在临时寄存器而非 a0——return 语境的 A0_DIRECT 必须清零，
                   否则 return-gen 跳过 a0 拷贝（return 直返 0 实证）。 */
                CG.A0_DIRECT = 0;
                return d;
            }
        }
        /* 间接调用：(*fp)(...) / (fn)(...) 形态，n->s=="(*target)"，
         * 目标表达式在 n->e。返回类型按 int（无签名信息）。 */
        int indirect = (n->s[0]=='(') && strstr(n->s,"target")!=NULL;
        /* 裸名形态的间接调用：`p(...)` 里的 p 不是函数而是局部/全局 fn-ptr 变量
           （解析期无法区分，这里按与下方三级解析相同的判据识别） */
        int via_var = 0;
        if(sn<0&&!indirect){
            int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),n->s)) break;
            via_var = (k==SYM.NFN) && (findloc(n->s)!=NULL || global_find(n->s)!=NULL);
        }
        if(sn<0&&!indirect&&!via_var) call_arity_check(n->s,nargs,(int)n->numw);
        /* 返回 struct 的调用走 sret：a0 = 本帧里那块返回缓冲的地址，
         * 实参寄存器窗口整体后移一位；调用完成后 a0 会把缓冲地址带回来。C2-a：判定改 sret_target（语义优先，回退串）。 */
        int sret, abase; { Type*rtt=call_ret_adt(n);
          sret = (sn<0) && struct_of(rtt)!=NULL; abase = sret?1:0; }
        int nreg  = 8-abase;
        /* "return f(...) 结果直留 a0"这个标记只对本层调用有效。实参里还有嵌套调用时
         * 内层调用会跟着跳过 `ADDI r, a0, 0`，把寄存器池里一个失效的旧值当返回值存下去。
         * 实测（修复前）：`return f(g(3),g(4))` 返回 0 而不是 34，且编译期毫无提示。
         * 2026-11-19 由契约测试的 f(g(),h()) 用例查出来。 */
        int direct_here = CG.A0_DIRECT;
        CG.A0_DIRECT = 0;
        /* 1) 活跃临时全部落栈：被调者会破坏 t 系列寄存器。索引=深度，嵌套不会互相覆盖。 */
        for(int i=0;i<d0;i++) store_off(CG.TPOOL[i], 8, CG.CSAVE_OFF+i*8, slot_int_t());
        /* 快路径：实参全是常量或标量变量、不超过寄存器窗口且非变参时，
           直接装进 a 寄存器，省掉"先写暂存区再读回"的两趟访存。 */
        /* 间接调用：被调签名在调用点不可知（fn-ptr 声明的形参表不入类型串）——
           一律按变参布置参数块（t6 = 块基址）。定参被调方忽略 t6，无副作用；
           实测（修复前）：`int (*p)(int,...)=add; p(3,1,2,3)` 静默读垃圾返回 0。 */
        int fast = (sn<0)&&nargs<=nreg&&!fn_is_variadic(n->s)&&!indirect&&!via_var;
        for(int i=0;i<nargs&&fast;i++){
            Node*arg=n->cx->args[i];
            if(arg->k==N_NUM) continue;
            /* struct 实参必须传地址，不能读第一个字，故不进快路径 */
            if(arg->k==N_VAR){ LocVar*v=findloc(arg->s); if(v&&!(v->adt&&type_kind(v->adt)==TY_ARRAY)&&!struct_of(v->adt)) continue; }   /* C2-b */
            fast=0;
        }
        /* DEF-F2BOOL-CAST-01：_Bool 形参的浮点实参需要真值转换，不走直接装载快路径。
         * B4-e：形参类型与实参浮点性不同（标量整浮转换）的实参也走慢路径——
         * 快路径直接 ADDI/装载原始值，不会发射 FCVT。 */
        for(int i=0;i<nargs&&fast;i++){
            Type*pa=call_param_adt(n,i);
            if(!pa) continue;
            Node*arg=n->cx->args[i];
            if(type_kind(pa)==TY_BOOL){
                Type*at=expr_type_adt(arg);
                if(at&&type_is_float_t(at)) fast=0;
            } else if(float_conv_ok(arg,NULL,NULL,pa))
                fast=0;
        }
        if(fast){
            for(int i=0;i<nargs;i++){
                Node*arg=n->cx->args[i];
                if(arg->k==N_NUM){ load_imm128(10+abase+i,arg->numw); continue; }
                LocVar*v=findloc(arg->s);
                if(!v && getenv("TRV_ASM_DEBUG"))
                  fprintf(stderr,"[asm-debug] fast-arg %d: 名字 %s findloc 未中\n",i,arg->s);
                if(!v){
                    /* 函数名实参 → 符号 &name（fn-ptr 传参，导入函数同支持）；
                       真未声明 → 诚实报错（原静默 ADDI 0 是零页风险） */
                    if(is_known_fn(arg->s))
                        emit_ri_sym("ADDI", 10+abase+i, ZERO, arg->s);
                    else{
                        fprintf(stderr,"UNSUPPORTED: undeclared identifier '%s'\n",arg->s);
                        exit(2);
                    }
                }
                else if(v->is_static) load_glob(10+abase+i, v->g);
                else if(!v->spilled&&v->reg>0){ if(v->reg!=10+abase+i) emit_ri("ADDI", 10+abase+i, v->reg, 0); }
                else load_off(10+abase+i, 8, v->off, v->adt);
            }
            if(sret){ addr_add_off(10, 8, CG.SRET_BASE+n->cx->sret_off); }
            if(indirect){
                /* 间接调用：目标表达式装临时寄存器再 JALR */
                int tr=call_target_reg(n->e);
                emit_jalr0(RA,tr);
            } else {
                /* 被调名三级解析（同慢路径）：
                 * 1) FNS 有体 → 直发 JAL；
                 * 2) 局部/形参/全局同名（fn-ptr 变量）→ 读槽 JALR；
                 * 3) 原型登记名 / 隐式声明（C89，跨单元后链）→ 符号直发 JAL。
                 * 勿走 eval(N_VAR)——未声明闸门会 exit(2)，切断 C89 隐式
                 * 声明的跨单元调用（musl_wide 批量 29 失败实证）。 */
                int known = 0;                 /* 1=FNS 直发 2=符号直发 3=fn-ptr 变量 */
                { int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),n->s)){known=1;break;} }
                if(!known && (findloc(n->s)||global_find(n->s))) known=3;
                if(!known) known=2;
                if(known==3){
                    Node*fnv=nnew(N_VAR); fnv->s=n->s; fnv->synth=1;
                    int tr=eval(fnv);
                    emit_jalr0(RA,tr);
                } else emit_jal(RA, n->s);
            }
        } else {
            int arg_stage = CG.ARG_OFF + n->cx->argblk * CG.ARG_SZ;   /* 本调用深度的独立暂存块 */
            /* 被调目标里含调用的间接调用先取被调地址（M2-3a B1）：目标可以是调用（pick(0)(4)）或含调用的
             * 表达式，放到实参之后再求值会踩掉已布置好的实参寄存器（实测 pick(0) 把 a0 改成 0，
             * inc(4) 读到垃圾得 21）。地址所在临时在求值实参期间保持活跃（TN 不低于它）：实参里的嵌套
             * 调用照常保存/恢复它。目标不含调用的保持原顺序，生成的指令与此前逐字节相同。 */
            int trg=-1, tkeep=0;
            int tfirst = indirect && has_any_call(n->e);
            if(tfirst){
                trg=call_target_reg(n->e);
                tkeep=1;
                if(trg==T6){                /* t6 随后要放参数块基址：先挪走 */
                    int t2=tacq(); emit_ri("ADDI", t2, T6, 0); trg=t2; tkeep=2;
                }
            }
            /* 2) 实参逐个求值后暂存（嵌套调用会破坏 a0-a7，故不能直接放进 a 寄存器）。
                struct 实参求值结果就是首地址（C 的按值传参由被调方入口拷贝实现）。 */
            for(int i=0;i<nargs;i++){
                Node*arg=n->cx->args[i];
                int r=eval(arg);
                /* DEF-F2BOOL-CAST-01：_Bool 形参收浮点实参时按真值（FEQ），
                 * 不把 raw 直接写进参数槽再靠 raw != 0 判真（-0.0 会错）。
                 * B4-e：其余标量整浮转换按形参类型发射 FCVT；判据与 fsem 共用
                 * float_conv_ok（指针/复数/聚合体已被语义层拒，不会到这里）。
                 * 形参类型经 call_param_adt 取——间接调用在签名已知时同样适用。 */
                { Type*pa=call_param_adt(n,i);
                  if(pa){
                      Type*at=expr_type_adt(arg);
                      if(type_kind(pa)==TY_BOOL){
                          if(at&&type_is_float_t(at))
                              r=emit_ftruth(r,CG.TDN);
                      } else if(float_conv_ok(arg,NULL,NULL,pa))
                          r=emit_fcvt_raw(r,type_is_float_t(pa),CG.TDN);
                  } }
                store_off(r, 8, arg_stage+i*8, slot_int_t());
                CG.TDN=d0+tkeep;
            }
            /* 变参或被调函数形参超过寄存器窗口：参数块在帧内连续排布，块基址进 t6。
               块放在帧内（而不是 sp 之下）是为了不与已求值的实参暂存区互相踩踏。 */
            int need_block = (sn<0) && (fn_is_variadic(n->s)||indirect||via_var||nargs>nreg);
            if(need_block) addr_add_off(31, 8, arg_stage);
            for(int i=0;i<nargs&&i<nreg;i++) load_off(10+abase+i, 8, arg_stage+i*8, slot_int_t());
            if(sn>=0){ load_imm(A7,sn); emit0("ECALL"); }
            else {
                if(sret){ addr_add_off(10, 8, CG.SRET_BASE+n->cx->sret_off); }
                if(indirect){
                    int tr=tfirst?trg:call_target_reg(n->e);
                    /* 目标寄存器若恰是 t6，会冲掉刚布置的参数块基址——先挪走再重建 */
                    if(!tfirst&&need_block&&tr==T6){ int t2=tacq(); emit_ri("ADDI", t2, T6, 0);
                        addr_add_off(T6, 8, arg_stage); tr=t2; }
                    emit_jalr0(RA,tr);
                } else {
                    /* 被调名三级解析（2026-11-22 未声明标识符专项重构）：
                     * 1) FNS 有体 → 直发 JAL（本编译单元可见定义）；
                     * 2) 局部/形参/全局同名 → 函数指针语义，读变量槽 JALR
                     *    （形参 fn-ptr 调用，如 qsort 的 cmp——不得被原型抢注）；
                     * 3) 原型登记名 / 隐式声明（C89）→ 符号直发 JAL：
                     *    .trvo 文本导出在导入期由被调方定义解析；
                     *    可执行链接由 scan_undef 兜底报 undefined reference。
                     * 坑实录：旧路径对 FNS 查无的名字合成 N_VAR 走静默兜底——
                     * 原型-only 调用（qsort_tri 的 memcpy）被编译成消失/跳错
                     * 目标的垃圾码，测试未踩到该分支故长期潜伏。 */
                    int known = 0;                 /* 1=FNS 直发 2=符号直发 3=fn-ptr 变量 */
                    { int k; for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),n->s)){known=1;break;} }
                    if(!known && (findloc(n->s)||global_find(n->s))) known=3;
                    if(!known) known=2;            /* 原型登记名 / 隐式声明 */
                    if(known==3){
                        Node*fnv=nnew(N_VAR); fnv->s=n->s; fnv->synth=1;
                        int tr=eval(fnv);
                        emit_jalr0(RA,tr);
                    } else emit_jal(RA, n->s);
                }
            }
        }
        /* 3) 恢复活跃临时，结果取回 */
        CG.A0_DIRECT = direct_here;                 /* 本层才是"直通 a0"的对象 */
        /* 活跃临时 ≥8 个时 TPOOL[7]==a0 本身是活跃临时：按序恢复会把 a0 里的
           返回值冲掉（2026-12-05 嵌套复合赋值契约挖出；纯表达式同样中招：
           `v[0]+(v[1]+…+(v[7]+f()))` 宿主 136、trirv_cc 44，HEAD 即错）。
           先恢复其余临时 → 返回值挪进新临时 → 最后恢复 a0 原值。
           A0_DIRECT（return f(...)）时活跃临时已无人使用，a0 原值不恢复。 */
        int a0ix=-1; for(int i=0;i<d0;i++) if(CG.TPOOL[i]==10){ a0ix=i; break; }
        for(int i=0;i<d0;i++) if(i!=a0ix) load_off(CG.TPOOL[i], 8, CG.CSAVE_OFF+i*8, slot_int_t());
        int r=tacq();
        if(!CG.A0_DIRECT) emit_ri("ADDI", r, 10, 0);   /* return f() 时 a0 已是结果 */
        if(a0ix>=0&&!CG.A0_DIRECT) load_off(10, 8, CG.CSAVE_OFF+a0ix*8, slot_int_t());   /* TF40：步长 8 */
        return r;
    }
    case N_VASTART: {
        LocVar*ab=findloc("__argbase");
        if(!ab){ fprintf(stderr,"UNSUPPORTED: va_start outside variadic function\n"); exit(2); }
        int pa=addr_of(n->e);
        int r=tacq();
        load_off(r, 8, ab->off, slot_int_t());
        if(CG.NFIXED) emit_ri("ADDI", r, r, CG.NFIXED*8);
        emit_ldst("SW", r, 0, pa);
        emit_ri("ADDI", r, ZERO, 0);
        return r;
    }
    case N_VAARG: {
        int pa=addr_of(n->e);
        int c=tacq(), v=tacq();
        emit_ldst("LW", c, 0, pa);
        load_mem(v,c,0,n->cx?n->cx->fty:NULL);
        emit_ri("ADDI", c, c, 8);
        emit_ldst("SW", c, 0, pa);
        emit_ri("ADDI", CG.TPOOL[d0], v, 0);
        CG.TDN=d0+1;
        return CG.TPOOL[d0];
    }
    case N_VAEND: { int r=tacq(); emit_ri("ADDI", r, ZERO, 0); return r; }
    default: break;
    }
    return -1;
}
static int eval_r(Node*n){
    if(!n||n->k==N_ERR){ int r=tacq(); emit_ri("ADDI", r, ZERO, 0); return r; }   /* 毒化表达式按 0（出错不进代码生成，此路不可达） */
    int d0=CG.TDN;
    switch(n->k){
    case N_COMPOUND: return eval_compound(n,d0);
    case N_NUM: case N_STR: case N_SIZEOF: case N_VAR: case N_UN:
    case N_DEREF: case N_ADDR: case N_INDEX: case N_MEMBER:
        return eval_leaf(n);
    case N_BIN: return eval_bin(n,d0);
    case N_ASSIGN: case N_POSTINC: case N_PREINC: return eval_store(n);
    case N_CALL: case N_VASTART: case N_VAARG: case N_VAEND: return eval_call(n,d0);
    case N_CAST: return eval_cast(n,d0);
    case N_DOWHILE:
    case N_IF: {
        /* 表达式层的三目 cond ? a : b（parse_expr 产 N_IF）。
         * 语句层的 if/else 也走这里（gen_stmt 直接处理，不进 eval）。
         * 生成：cond 假 -> else；then；跳末尾；else：els。 */
        char*els=newlbl("tern_els"),*end=newlbl("tern_end");
        gen_brfalse(n->cond,els);
        /* 结果统一落 TPOOL[d0]：两边求值后显式搬运。
         * 注意 eval 可能返回常驻寄存器（不占临时池），此时 dstof 会
         * tacq 一个未初始化的临时——必须先 ADDI 到 TPOOL[d0] 再用。 */
        int d=CG.TPOOL[d0];
        CG.TDN=d0+1;                          /* 预留结果槽 */
        Type*tcrt=bitint_result_t(expr_type_adt(n->then),expr_type_adt(n->els)); /* 两臂都是位精度：按常用算术转换回绕；与 int 混合则按 int（clang 实测 c?x:9 得 9） */
        Type*trt=expr_type_adt(n);            /* B4-e：结果类型（两臂常用算术转换）——选中臂按它转换 */
        int a=eval(n->then);
        if(a!=d) emit_ri("ADDI", d, a, 0);
        if(trt&&float_conv_ok(n->then,NULL,NULL,trt))
            d=emit_fcvt_raw(d,type_is_float_t(trt),d0);   /* B4-e：int 臂 → 浮点结果 */
        if(tcrt) bitint_canon_t(tcrt,d);
        emit_jal(ZERO, end);
        lbl(els);
        int b=eval(n->els);
        if(b!=d) emit_ri("ADDI", d, b, 0);
        if(trt&&float_conv_ok(n->els,NULL,NULL,trt))
            d=emit_fcvt_raw(d,type_is_float_t(trt),d0);
        if(tcrt) bitint_canon_t(tcrt,d);
        lbl(end);
        CG.TDN=d0+1;
        return d;
    }
    default:
        too_deep(2);
        return -1;
    }
}

/* 初始化列表：把 {…} 铺到 s0+off 开始的连续槽位。
   slot 是本层"已填充的标量槽"游标，用于 C 的扁平初始化语义。
   M3-3b B2：只按 Type*（展开步 InitStep 不再带类型串）。 */
static void gen_init_at(Type*adt,int off,Node*init,int*slot);

static void gen_init_list_node(Type*adt,int off,Node*init){
    /* 展开（与静态期 init_encode 同一份）后逐步生成；ISTEPS 在生成期间可能被嵌套的
       复合字面量再追加（realloc 会搬家），所以按值取步、只走到本次的终点。 */
    int n0=init_list_expand(adt,off,init), n=SYM.NISTEP;
    SYM.ICONSUME_DEPTH++;                            /* 生成中若再展开（嵌套复合字面量）只能追加 */
    for(int i=n0;i<n;i++){
        InitStep st=SYM.ISTEPS[i]; int sub=0;
        gen_init_at(st.adt, st.off, st.item, &sub);
    }
    SYM.ICONSUME_DEPTH--;
}

static void gen_init_at(Type*adt,int off,Node*init,int*slot){
    if(getenv("TRV_MEMB")) fprintf(stderr,"[init] gen_init_at adt=%d init_k=%d off=%d\n",type_kind(adt),init?init->k:-1,off);
    if(init&&init->k==N_INITLIST){
        gen_init_list_node(adt,off,init);
        return;
    }
    if(init&&init->k==N_STR&&init_str_check(adt,init)) return;   /* DEF-DIAG-STRLEAF-01：与静态期同一道检查；出过错的编译不落位 */
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type*el_t=adt; while(el_t&&type_kind(el_t)==TY_ARRAY) el_t=type_base(el_t);   /* C2-e1：最内层元素语义类型 */
        int es=(int)type_size(el_t);
        /* char 数组的字符串初始化（成员/元素位置：`struct S { char m[4]; } s = { "AB", 7 }`、
           `char m[2][3] = {"ab","cd"}`）：逐字符拷入 + 尾部补 NUL，与顶层声明同一做法。
           此前落到下面把串【地址】整字存进首元素（VM 实测 "AB" 得 85 0 0 0）。 */
        {   int isc=is_char_t(el_t);   /* C2-e1：char 系元素判定走语义 kind */
        if(init->k==N_STR&&isc){
            int dst=off+(*slot)*es;
            int ncopy=init->slen, cap=(es>0?(int)(type_size(adt)/es):0);   /* C2-e1：元素数 = 尺寸比 */
            if(ncopy>cap) ncopy=cap;                 /* 无 NUL 形态（C 标准 §6.7.9） */
            CG.TDN=CG.INIT_TDN_BASE;
            {   int sa=tacq();                      /* 全程驻留：TDN 停在 sa 之上，ch 每轮取同一临时 */
                { char sb[64]; snprintf(sb,sizeof(sb),"__strocc_%d",init->strsym); emit_ri_sym("ADDI", sa, ZERO, sb); }
                for(int b=0;b<ncopy;b++){
                    int ch=tacq();
                    emit_ldst("LB", ch, b, sa);
                    store_off(ch,8,dst+b,slot_char_t());
                } }
            for(int b=ncopy;b<cap;b++) store_off(0,8,dst+b,slot_char_t());
            return;
        } }
        {   /* M6 第三刀尾单：复数↔实数互转初始化（C11 6.3.1.7） */
            Type*sadt2=expr_type_adt(init); Type*elt2=el_t;
            if(sadt2&&elt2&&(type_is_complex_t(sadt2)!=type_is_complex_t(elt2))
               &&(type_is_float_t(sadt2)||type_is_float_t(elt2))
               && type_kind(sadt2)!=TY_PTR && type_kind(elt2)!=TY_ARRAY){
                int va=eval(init);
                if(type_is_complex_t(sadt2)){
                    int v2=tacq(); load_mem(v2,va,0,elt2);           /* C2R：取实部 */
                    store_off(v2, 8, off + (*slot)*es, el_t);
                } else {
                    store_off(va, 8, off + (*slot)*es, el_t);        /* R2C：re=值 */
                    { int z=tacq(); load_imm(z,0); store_off(z, 8, off + (*slot)*es + 8, slot_int_t()); }  /* im=0 */
                }
                CG.TDN=CG.INIT_TDN_BASE;
                return;
            }
        }
        if(getenv("TRV_MEMB")) fprintf(stderr,"[init] 数组元素位 adt=%d\n",type_kind(adt));
        store_off(eval(init), 8, off + (*slot)*es, el_t);   /* M3-3b B2：原此处的 ty_print(el_t) 结果从未被使用，删 */
        (*slot)++;
        return;
    }
    CG.TDN=CG.INIT_TDN_BASE; int r=eval(init);
    /* U3：标量初始化的整浮转换（int a=1.0 / double d=i）。eval(init) 得到的是
     * init 自身类型的载体（浮点=TF40 raw、整数=普通整数），与目标 adt 浮点性不同
     * 时经 FCVT 转换；聚合体拷贝路径（下方 struct_of 分支）不在此列。 */
    {
        Type*ivt=expr_type_adt(init);
        int ivf=ivt?type_is_float_t(ivt):0, taf=adt?type_is_float_t(adt):0;
        if(ivf!=taf
           && !(adt&&(type_kind(adt)==TY_PTR||type_kind(adt)==TY_ARRAY))
){
            int d0=CG.TDN;
            /* DEF-F2BOOL-CAST-01：_Bool 目标 ← 浮点标量按真值（FEQ），不先截断 */
            if(ivf&&adt&&type_kind(adt)==TY_BOOL)
                r=emit_ftruth(r,d0);
            else
                r=emit_fcvt_raw(r, taf?1:0, d0);   /* 目标浮点←i2f，目标整数←f2i */
        }
    }
    /* 结构体目标 + 值类型为聚合体的表达式（`struct Q q = { p, 3 }`、`{ mk(1,2), 3 }`、
       `(struct Q){ (struct P){7,8}, 9 }`）：表达式的值是首地址，要从源地址整块拷入——与顶层
       声明 `struct P b = a;` 同一做法。此前走下面的 store_off，把源地址存进了第一个成员
       （静默错编：262162 0 3）。标量项不在此列（列表层的扁平续填已把标量送到叶子）。 */
    if(struct_of(adt)&&init_item_whole(init,adt)){   /* C2-e1；M3-3b B2：语义键 */
        int dst=tacq();
        addr_add_off(dst, 8, off);
        copy_words(dst,r,(long long)type_size(adt));
    } else store_off(r,8,off,adt);
    CG.TDN=CG.INIT_TDN_BASE;
}

/* 生成"cond 为假就跳到 lbl"的最短序列。
 * 关系运算的取反不需要先算出 0/1 再取反——把取反直接融进分支条件：
 *   i <= n  =>  SLT t, n, i ; BNE t, zero, end   （n<i 则退出）
 * 比 "SLT t,i,n ; SLTIU t,t,1 ; BEQ t,zero,end" 少一条，循环每轮都省。 */
static void gen_brfalse(Node*c,const char*lbl){
    /* M6 第三刀：复数相等比较（条件上下文）——合成 (ra==rb)&&(ia==ib) 递归；
     * != 取反。分量走既有 double FEQ 路径。 */
    if(c&&c->k==N_BIN&&(!strcmp(c->s,"==")||!strcmp(c->s,"!="))){
        Type*clt=expr_type_adt(c->l), *crt=expr_type_adt(c->r);
        if(clt&&crt&&type_is_complex_t(clt)&&type_is_complex_t(crt)){
            Node*eq=cx_bin("&&",
                cx_bin("==",cx_part(c->l,0),cx_part(c->r,0)),
                cx_bin("==",cx_part(c->l,1),cx_part(c->r,1)));
            if(!strcmp(c->s,"!=")){ Node*u=nnew(N_UN); u->s=strdup("!"); u->e=eq; eq=u; }
            gen_brfalse(eq, lbl); return;
        }
    }
    int base=CG.TDN;                 /* 表达式内三目：保留外层活跃临时 */
    CG.TDN=base;
    if(c&&c->k==N_BIN){
        const char*op=c->s;
        int rel = !strcmp(op,"<")||!strcmp(op,">")||!strcmp(op,"<=")||
                  !strcmp(op,">=")||!strcmp(op,"==")||!strcmp(op,"!=");
        if(rel){
            /* B4-b: gen_brfalse 浮点 rel 分支。B4-a 只修了 eval_bin 值上下文，
             * 条件上下文此前仍走下方整数 SLT/SUB——负值 raw 序颠倒，`if(-3<-2)`
             * 静默取假（假绿，比拦截更危险）。浮点 rel 复用 eval(c) 的 B4-a
             * emit_fcmp_v 比较块得整数 0/1，再按「比较为真不跳、为假跳」分支。 */
            if(float_truth_ok(op, expr_type_adt(c->l), expr_type_adt(c->r))){
                int d=eval(c);                              /* 0/1，落 CG.TPOOL[base] */
                emit_branch("BEQ", d, ZERO, lbl);           /* 假(0)跳 lbl */
                CG.TDN=base;
                return;
            }
            int uns=type_is_uint_t(expr_type_adt(c->l))
                   ||type_is_uint_t(expr_type_adt(c->r));
            const char*SL=uns?"SLTU":"SLT";
            int a=eval(c->l);
            int b=eval(c->r);
            int d=in_tpool(a)? a : (in_tpool(b)? b : tacq());
            if(d!=CG.TPOOL[base]){ emit_ri("ADDI", CG.TPOOL[base], d, 0); d=CG.TPOOL[base]; }
            if(!strcmp(op,"<")){        emit_rr(SL, d, a, b); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,">=")){  emit_rr(SL, d, a, b); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,">")){   emit_rr(SL, d, b, a); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,"<=")){  emit_rr(SL, d, b, a); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,"==")){  emit_rr("SUB", d, a, b);       emit_branch("BNE", d, ZERO, lbl); }
            else {                      emit_rr("SUB", d, a, b);       emit_branch("BEQ", d, ZERO, lbl); }
            CG.TDN=base;
            return;
        }
    }
    int v=eval(c);
    /* B4-c：裸浮点真值（if(a) 等非 rel 形态）——emit_ftruth 走 FEQ(a,+0.0)，
     * -0.0 正确为假。复数分量（视图 double、载荷整数）排除——fsem 真值放行
     * 同口径，漏排会在无搬运槽时帧外写（复数正例实证）。 */
    if(float_truth_ok(NULL, expr_type_adt(c), NULL)){
        int d=emit_ftruth(v, base);
        emit_branch("BEQ", d, ZERO, lbl);
        CG.TDN=base;
        return;
    }
    emit_branch("BEQ", v, ZERO, lbl);
    CG.TDN=base;
}
/* gen_brtrue：条件为真跳 lbl（do-while 尾部判断用）。
 * 与 gen_brfalse 同构：关系运算直接取反分支，其余 SLTIU+BEQ 翻转。 */
static void gen_brtrue(Node*c,const char*lbl){
    /* M6 第三刀：复数相等比较（条件上下文）——合成 (ra==rb)&&(ia==ib) 递归；
     * != 取反。分量走既有 double FEQ 路径。 */
    if(c&&c->k==N_BIN&&(!strcmp(c->s,"==")||!strcmp(c->s,"!="))){
        Type*clt=expr_type_adt(c->l), *crt=expr_type_adt(c->r);
        if(clt&&crt&&type_is_complex_t(clt)&&type_is_complex_t(crt)){
            Node*eq=cx_bin("&&",
                cx_bin("==",cx_part(c->l,0),cx_part(c->r,0)),
                cx_bin("==",cx_part(c->l,1),cx_part(c->r,1)));
            if(!strcmp(c->s,"!=")){ Node*u=nnew(N_UN); u->s=strdup("!"); u->e=eq; eq=u; }
            gen_brtrue(eq, lbl); return;
        }
    }
    int base=CG.TDN;                 /* 同 gen_brfalse：三目在表达式内不重置水位 */
    CG.TDN=base;
    if(c&&c->k==N_BIN){
        const char*op=c->s;
        int rel = !strcmp(op,"<")||!strcmp(op,">")||!strcmp(op,"<=")||
                  !strcmp(op,">=")||!strcmp(op,"==")||!strcmp(op,"!=");
        if(rel){
            /* B4-b: gen_brtrue 浮点 rel 分支。与 gen_brfalse 同构，浮点 rel 复用
             * eval(c) 的 emit_fcmp_v 结果（0/1），按「真跳、假不跳」分支。 */
            if(float_truth_ok(op, expr_type_adt(c->l), expr_type_adt(c->r))){
                int d=eval(c);                              /* 0/1 */
                emit_branch("BNE", d, ZERO, lbl);           /* 真(1)跳 lbl */
                CG.TDN=base;
                return;
            }
            int uns=type_is_uint_t(expr_type_adt(c->l))
                   ||type_is_uint_t(expr_type_adt(c->r));
            const char*SL=uns?"SLTU":"SLT";
            int a=eval(c->l);
            int b=eval(c->r);
            int d=in_tpool(a)? a : (in_tpool(b)? b : tacq());
            if(d!=CG.TPOOL[base]){ emit_ri("ADDI", CG.TPOOL[base], d, 0); d=CG.TPOOL[base]; }
            if(!strcmp(op,"<")){        emit_rr(SL, d, a, b); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,">=")){  emit_rr(SL, d, a, b); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,">")){   emit_rr(SL, d, b, a); emit_branch("BNE", d, ZERO, lbl); }
            else if(!strcmp(op,"<=")){  emit_rr(SL, d, b, a); emit_branch("BEQ", d, ZERO, lbl); }
            else if(!strcmp(op,"==")){  emit_rr("SUB", d, a, b);       emit_branch("BEQ", d, ZERO, lbl); }
            else {                      emit_rr("SUB", d, a, b);       emit_branch("BNE", d, ZERO, lbl); }
            CG.TDN=base;
            return;
        }
    }
    int v=eval(c);
    if(float_truth_ok(NULL, expr_type_adt(c), NULL)){
        int d=emit_ftruth(v, base);
        emit_branch("BNE", d, ZERO, lbl);
        CG.TDN=base;
        return;
    }
    emit_branch("BNE", v, ZERO, lbl);
    CG.TDN=base;
}

/* P3 VLA 运行时分配（栈向上）：基址对齐到 8（40-trit 字），size/stride 落隐式槽，
 * 分配量按 8 对齐抬高 sp；返回/函数尾声由 s0 统一恢复。 */
static void gen_vla_decl(Node*n,int i,LocVar*v){
    Node **dims=n->dx->dvla_dims[i];
    int nd=v->vla_ndims, elem=v->vla_elem;
    if(nd<1||nd>8){ fprintf(stderr,"UNSUPPORTED: VLA with %d dimensions\n",nd); exit(2); }
    int accoff=v->off+16+8*nd;          /* 累加器槽 */
    int a=tacq(); load_imm(a,elem);
    store_off(a,8,accoff,slot_int_t()); CG.TDN=0;
    /* 40-trit 语义修订：slot[l]（0..nd-2）= 第 l 层下标的步距 = elem×dims[l+1..nd-1]。
     * 旧实现把 dims[0] 也乘进 slot[0]（槽值=分配总量），帧内自洽但与跨函数
     * （VMT 形参/静态布局）的地址口径差 dims[0] 倍。首维只进分配总量。 */
    for(int l=nd-2;l>=0;l--){
        int d=eval(dims[l+1]);
        int acc=tacq();
        load_off(acc,8,l==nd-2?accoff:(v->off+16+8*(l+1)),slot_int_t());
        emit_rr("MUL", acc, acc, d);
        store_off(acc,8,v->off+16+8*l,slot_int_t());
        CG.TDN=0;
    }
    int st=tacq();
    if(nd>=2) load_off(st,8,v->off+16,slot_int_t()); else load_imm(st,elem);
    int d0=eval(dims[0]);
    emit_rr("MUL", st, st, d0);
    int total=st;
    store_off(total,8,v->off+8,slot_int_t());
    int base=tacq();
    emit_ri("ADDI", base, SP, 8);
    load_imm(SCRATCH,8);
    emit_rr("DIV", base, base, SCRATCH);
    emit_rr("MUL", base, base, SCRATCH);
    store_off(base, 8, v->off, slot_int_t());
    int al=tacq();
    emit_ri("ADDI", al, total, 8);
    emit_rr("DIV", al, al, SCRATCH);
    emit_rr("MUL", al, al, SCRATCH);
    emit_rr("ADD", SP, base, al);
    CG.TDN=0;
}
static int ends_with_return(Node*n){
    if(!n) return 0;
    if(n->k==N_RETURN) return 1;
    if(n->k==N_BLOCK&&n->lx->nitems>0) return ends_with_return(n->lx->items[n->lx->nitems-1]);
    return 0;
}

static void ngtlbl(char tab[][64], const char*s){
    for(int i=0;i<(tab==CG.GOTOL?CG.NGOTOL:CG.NGOTOG);i++)
        if(!strcmp(tab[i],s)) return;
    strcpy(tab[tab==CG.GOTOL?CG.NGOTOL++:CG.NGOTOG++],s);
}
static void goto_check(void){
    for(int i=0;i<CG.NGOTOG;i++){
        int found=0;
        for(int j=0;j<CG.NGOTOL;j++) if(!strcmp(CG.GOTOG[i],CG.GOTOL[j])){found=1;break;}
        if(!found){ fprintf(stderr,
            "undefined label '%s' for goto\n", CG.GOTOG[i]); exit(1); }
    }
}

/* B4-e：return 表达式与当前函数返回类型之间是否需要整浮转换（_Bool 目标按真值，
 * 不算）。A0_DIRECT 只在不需要转换时启用——否则被调结果直接留在 a0，浮点函数会
 * 把整数 raw 当 TF40 返回（T20 的红锁形态）。 */
/* DEF-CAST-NARROW-RET-01：返回类型是窄类型（char / __tbool / __tint2）时，
 * 结果必须先归一才能交给调用方；直返调用结果的 a0 快路径要为此让路。 */
static int ret_narrow_needed(void){
    int k;
    if(!CG.FUNC_RET_ADT) return 0;
    k=type_kind(CG.FUNC_RET_ADT);
    return k==TY_CHAR||k==TY_TBOOL||k==TY_TINT2;
}
static int ret_conv_needed(Node *expr){
    Type *re;
    if(!expr||!CG.FUNC_RET_ADT||CG.FUNC_RET_BOOL) return 0;
    re=expr_type_adt(expr);
    if(!re) return 0;
    return type_is_float_t(re)!=type_is_float_t(CG.FUNC_RET_ADT);
}

static void gen_stmt(Node*n){
    if(++SYM.PDEPTH>AST_DEPTH_MAX){
        fprintf(stderr,"statement AST too deep on gen (>%d)\n",AST_DEPTH_MAX); exit(1); }
    gen_stmt_r(n);
    SYM.PDEPTH--;
}
static void gen_stmt_r(Node*n){
    if(!n) return;
    switch(n->k){
    case N_BLOCK: {
        int save=CG.CUR_SCOPE;
        if(n->scope) CG.CUR_SCOPE=n->scope;
        int mkix=(n->scope>0&&n->scope<256)?CG.VLA_MARK[n->scope]:-1;
        LocVar*mark=mkix>=0?&CG.LOC[mkix]:NULL;
        if(mark){ int r=tacq(); emit_ri("ADDI", r, SP, 0);
                  store_off(r,8,mark->off,slot_int_t()); CG.TDN=0; }
        /* 2026-12-05：标记栈改动态——此前定长 64，超深嵌套静默跳过 push 却照常
         * pop，深度记账漂移，break/continue 的 VLA sp 回卷会取错标记 */
        GROW(CG.BLKMARK,CG.CAPBLKM,CG.NBLK,LocVar*);
        CG.BLKMARK[CG.NBLK++]=mark;
        for(int i=0;i<n->lx->nitems;i++) gen_stmt(n->lx->items[i]);
        if(CG.NBLK>0) CG.NBLK--;
        if(mark){ int r=tacq(); load_off(r,8,mark->off,slot_int_t());
                  emit_ri("ADDI", SP, r, 0); CG.TDN=0; }
        CG.CUR_SCOPE=save;
        break;
    }
    case N_LABEL: lbl(n->s); ngtlbl(CG.GOTOL,n->s); break;
    case N_GOTO:  emit_jal(ZERO, n->s); ngtlbl(CG.GOTOG,n->s); break;
    case N_SWITCH: {
        /* switch 生成：cond 求值 → 逐 case BEQ 跳转；无匹配跳 default/end；
         * case 体顺序生成（fall-through）；break 落 end。 */
        int save=CG.CUR_SCOPE;
        int cv=eval(n->cond);
        if(n->scope) CG.CUR_SCOPE=n->scope;   /* case 体声明属于 switch 作用域 */
        int cbase=CG.TDN;              /* 保持 cv 存活；case 常量临时用深层槽 */
        char*end=newlbl("swend");
        /* switch 占 break 栈一层；continue 目标沿用外层循环的记录，块栈回卷
         * 以 switch 入口为界（2026-12-05 根修：此前只压 LOOPEND——switch 内
         * continue 取到 LOOPCONT[NLOOP-1]=未初始化槽 → 跳垃圾标签，VM 静默
         * exit 0；break 则把 sp 回卷到外层循环入口，误释放循环体内 switch
         * 之前声明的 VLA）。 */
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end;
        CG.LOOPCONT[CG.NLOOP]=(CG.NLOOP>0)?CG.LOOPCONT[CG.NLOOP-1]:NULL;
        CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        /* 建 case 值→标签 映射 */
        int ncase=0; char*deflbl=0;
        for(int i=0;i<n->lx->nitems;i++){
            if(n->lx->items[i]->k==N_CASE) ncase++;
            else if(n->lx->items[i]->k==N_DEFAULT) deflbl=newlbl("swdef");
        }
        char**clbl=malloc(sizeof(char*)*(size_t)(ncase?ncase:1));
        { int k=0;
          for(int i=0;i<n->lx->nitems;i++) if(n->lx->items[i]->k==N_CASE)
              clbl[k++]=newlbl("case"); }
        /* 分发 */
        int k=0;
        for(int i=0;i<n->lx->nitems;i++){
            if(n->lx->items[i]->k==N_CASE){
                int t2=tacq();
                /* case 常量按 40-trit 全精度物化：ADDI 直发会把 2^31 截成
                 * 负数（IMM7 overflow），2^63..2^64 截成 0/-1 → 永不匹配。
                 * 与 N_NUM 同走 load_imm128，禁止 (int) 窄化。 */
                load_imm128(t2, n->lx->items[i]->numw);
                emit_rr("SUB", t2, cv, t2);
                emit_branch("BEQ", t2, ZERO, clbl[k]);
                CG.TDN=cbase;          /* 比较用临时回收；cv 不被后续 case 覆写 */
                k++;
            }
        }
        emit_jal(ZERO, deflbl?deflbl:end);
        CG.TDN=0;                      /* 分发结束，case 体各自从零水位生成 */
        /* 体：N_CASE 输出对应标签，N_DEFAULT 输出 default 标签 */
        k=0;
        for(int i=0;i<n->lx->nitems;i++){
            Node*it=n->lx->items[i];
            if(it->k==N_CASE){ lbl(clbl[k]); k++; }
            else if(it->k==N_DEFAULT){ lbl(deflbl); }
            else gen_stmt(it);
        }
        lbl(end);
        CG.NLOOP--;
        CG.CUR_SCOPE=save;
        break;
    }
    case N_DECL:
        for(int i=0;i<n->dx->ndecls;i++){
            LocVar*v=findloc(n->dx->dnames[i]); if(!v) continue;
            if(v->is_vla){ gen_vla_decl(n,i,v); continue; }
            if(!n->dx->dinit[i]) continue;
            /* DEF-DIAG-STRLEAF-01：局部声明的串初始化有三条落位路径——标量走 eval(:10509)、
             * char 数组走逐字符拷贝(:10486)、列表走 gen_init_at(:10466)。后两条里 gen_init_at 已
             * 带判据，前两条绕过了它。这里在分派前统一过一次同一份判据，覆盖全部路径（不新增
             * gen_init_at 调用方，锁 L12 不动）；合法形态（串→指针、char 数组未超长）不报。 */
            if(n->dx->dinit[i]->k==N_STR&&init_str_check(v->adt,n->dx->dinit[i])) continue;
            if(n->dx->dinit[i]->k==N_INITLIST){
                if(v->spilled){
                    /* C §6.7.9：初始化式未列出的元素=0（审计实证：不清零会
                     * 读到上一栈帧残留；现有用例恰在 main 首帧+内存初始全零
                     * 而侥幸全绿）。整块清零后再按列表填。 */
                    int sz=(int)type_size(v->adt);   /* C2-c：语义尺寸（v->adt 按构造恒有） */
                    for(int zb=0; zb<sz; zb++)
                        store_off(0, 8, v->off+zb, slot_char_t());
                    int slot=0;
                    gen_init_at(v->adt, v->off, n->dx->dinit[i], &slot);   /* C2-e1 */
                }
                else {                                   /* 标量 {x}：取第一个元素 */
                    Node*first=n->dx->dinit[i];
                    while(first&&first->k==N_INITLIST&&first->lx->nitems>0) first=first->lx->items[0];
                    CG.TDN=0; int r=eval(first);
                    if(v->reg!=r) emit_ri("ADDI", v->reg, r, 0);
                    CG.TDN=0;
                }
                continue;
            }
            if(!v->spilled&&n->dx->dinit[i]->k==N_NUM){
                Node*ini=n->dx->dinit[i];
                Type*ivt=expr_type_adt(ini);
                int ivf=ivt?type_is_float_t(ivt):0;
                int vtf=v->adt?type_is_float_t(v->adt):0;
                if(ivf!=vtf){   /* U3：整浮字面量初始化须经 FCVT，不能直接装入 */
                    int d0=CG.TDN; int tmp=tacq();
                    load_imm128(tmp,ini->numw);
                    int cv;
                    /* DEF-F2BOOL-CAST-01：_Bool ← 浮点字面量按真值，不先截断 */
                    if(ivf&&v->adt&&type_kind(v->adt)==TY_BOOL)
                        cv=emit_ftruth(tmp,d0);
                    else cv=emit_fcvt_raw(tmp,vtf?1:0,d0);   /* i2f / f2i */
                    if(cv!=v->reg) emit_ri("ADDI",v->reg,cv,0);
                } else {
                    load_imm128(v->reg,ini->numw);
                }
                CG.TDN=0; continue;
            }
            /* char 数组字符串初始化（审计 2026-11-24 破案：原 SW 整字存的是
             * 字符串【地址】——`char m[3]="AB"` 得 200 幻影期望值，且
             * 8-tryte 整字越界写相邻局部变量）。C 语义=逐字符拷入：
             * LB 源串逐字节 → SB 落槽；≥N 截断（C 允许无 NUL 形态） */
            {   int isc=0;
            if(v->adt&&type_kind(v->adt)==TY_ARRAY){ isc=is_char_t(type_base(v->adt)); }   /* C3：语义 char 判定 */  /* C2-b */
            if(isc&&n->dx->dinit[i]->k==N_STR){
                Node*st=n->dx->dinit[i];
                int sa=tacq();                      /* 全程驻留：sa 与 ch 必须不同
                 * 寄存器（TDN 过早归零会让 LB 自毁源地址——首字节 65 后续 0 实证） */
                { char sb[64]; snprintf(sb,sizeof(sb),"__strocc_%d",st->strsym); emit_ri_sym("ADDI", sa, ZERO, sb); }
                int ncopy=st->slen;
                {
                  int cap=(int)type_array_len(v->adt); if(cap<0) cap=0;   /* M3-3b B3-b：语义首维 */
                  if(ncopy>cap) ncopy=cap;          /* 无 NUL 形态（C 标准 §6.7.9） */
                }
                for(int b2=0;b2<ncopy;b2++){
                    int ch=tacq();
                    emit_ldst("LB", ch, b2, sa);
                    store_off(ch, 8, v->off+b2, slot_char_t());
                }
                CG.TDN=0;
                /* 其余元素补 NUL（仅当数组比串长——C 要求尾部零填充） */
                { int cap=(int)type_array_len(v->adt); if(cap<0) cap=0;
                  for(int b2=ncopy;b2<cap;b2++)
                      store_off(0, 8, v->off+b2, slot_char_t());
                }
                continue;
            } }
            CG.TDN=0; int r=eval(n->dx->dinit[i]);
            /* U3：通用初始化路径的整浮转换（double d=i / int a=d）。
             * 前两条快路径（N_INITLIST / N_NUM）已各自处理，这里是第三条。 */
            {
                Type*ivt=expr_type_adt(n->dx->dinit[i]);
                int ivf=ivt?type_is_float_t(ivt):0;
                int vtf=v->adt?type_is_float_t(v->adt):0;
                if(ivf!=vtf
                   && !(v->adt&&(type_kind(v->adt)==TY_PTR||type_kind(v->adt)==TY_ARRAY))
){
                    int d0=CG.TDN;
                    /* DEF-F2BOOL-CAST-01：_Bool 目标 ← 浮点表达式按真值（FEQ） */
                    if(ivf&&v->adt&&type_kind(v->adt)==TY_BOOL)
                        r=emit_ftruth(r,d0);
                    else
                        r=emit_fcvt_raw(r,vtf?1:0,d0);
                }
            }
            if(v->spilled){
                if(struct_of(v->adt)){          /* struct 初始化 = 从源地址整块拷入 */
                    int dst=tacq();
                    addr_add_off(dst, 8, v->off);
                    copy_words(dst,r,(long long)type_size(v->adt));   /* C2-c */
                } else store_off(r,8,v->off,v->adt);
            }
            else if(v->reg!=r) emit_ri("ADDI", v->reg, r, 0);
            CG.TDN=0;
        }
        break;
    case N_EXPR: CG.TDN=0;
        for(Node*s=n->expr; s; s=s->els){ CG.TDN=0; eval(s); }
        CG.TDN=0; break;
    case N_IF: {
        if(!n->els){ char*end=newlbl("endif");
            gen_brfalse(n->cond,end); gen_stmt(n->then); lbl(end);
        } else { char*els=newlbl("else"),*end=newlbl("endif");
            gen_brfalse(n->cond,els);
            gen_stmt(n->then); emit_jal(ZERO, end);
            lbl(els); gen_stmt(n->els); lbl(end);
        }
        break;
    }
    case N_WHILE: {
        char*start=newlbl("while"),*end=newlbl("end");
        lbl(start); gen_brfalse(n->cond,end);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=start; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        gen_stmt(n->stmt); CG.NLOOP--;
        emit_jal(ZERO, start); lbl(end); break;
    }
    case N_DOWHILE: {
        /* do body while(cond); —— 体先执行，条件放尾部判断。
         * continue 跳到条件判断处（cont 标签）。 */
        char*start=newlbl("do"),*cont=newlbl("cont"),*end=newlbl("end");
        lbl(start);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        gen_stmt(n->stmt); CG.NLOOP--;
        lbl(cont);
        gen_brtrue(n->cond,start);
        lbl(end); break;
    }
    case N_FOR: {
        int save=CG.CUR_SCOPE;
        if(n->scope) CG.CUR_SCOPE=n->scope;   /* for-init 声明的作用域覆盖 init/cond/step/body */
        CG.TDN=0;
        if(n->init){
            if(n->init->k==N_DECL) gen_stmt(n->init);
            else for(Node*s=n->init; s; s=s->els){ CG.TDN=0; eval(s); }
        }
        CG.TDN=0;
        char*start=newlbl("for"),*cont=newlbl("cont"),*end=newlbl("end");
        lbl(start);
        if(n->cond) gen_brfalse(n->cond,end);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        gen_stmt(n->stmt); lbl(cont);
        if(n->step){
            /* 逗号 step 链：沿 els 逐个求值（值丢弃） */
            for(Node*s=n->step; s; s=s->els){ CG.TDN=0; eval(s); CG.TDN=0; }
        }
        CG.NLOOP--;
        emit_jal(ZERO, start); lbl(end);
        CG.CUR_SCOPE=save;
        break;
    }
    case N_RETURN:
        CG.TDN=0;
        if(CG.FUNC_SRET && n->expr){
            /* 返回 struct：把值拷进调用方给的缓冲，再把缓冲地址带回去。
             * struct 类型表达式求值 = 首地址，直接 addr_of 即可覆盖变量/成员/调用三种形态。 */
            int dst=tacq();
            load_off(dst, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t());
            {
                int src=addr_of(n->expr);
                copy_words(dst,src,CG.FUNC_RET_BYTES);
            }
            emit_ri("ADDI", 10, dst, 0);
            CG.TDN=0;
        } else if(n->expr&&n->expr->k==N_CALL
                  && strcmp(n->expr->s,"__builtin_tri_lit")!=0
                  && strncmp(n->expr->s,"__atomic_",9)!=0   /* __atomic_* 钩子结果在 tacq 临时寄存器（M6 a4），
                                                             * 非 a0 ABI——直留 a0 会静默丢返回值（rmw_mix 实证） */
                  && !ret_conv_needed(n->expr)
                  && !ret_narrow_needed()){    /* return f(...)：结果直接留在 a0。
                       __builtin_tri_lit 结果在临时寄存器（gen 期直发，非 a0 ABI），
                       走下方通用拷贝路径——结构性误判实证：return 直返 0。
                       B4-e：返回类型与调用返回类型浮点性不同（int f() 由 double 函数
                       return）时必须走通用路径接 FCVT，不能直留 a0。 */
            /* 返回类型是 _Bool：结果不能直接留在 a0——取通用拷贝路径做归一 */
            CG.A0_DIRECT=!CG.FUNC_RET_BOOL; eval(n->expr); CG.A0_DIRECT=0;
        } else if(n->expr){ int r=eval(n->expr);
            /* B4-e：返回值整浮转换（C 6.8.6.4 的赋值转换）——返回类型与表达式
             * 浮点性不同且都是标量时发射 FCVT；_Bool 目标走下方真值路径，
             * _BitInt 目标在整数化之后按位宽回绕。 */
            if(ret_conv_needed(n->expr))
                r=emit_fcvt_raw(r,type_is_float_t(CG.FUNC_RET_ADT),CG.TDN);
            /* 返回类型是 _BitInt(N)：`return 9;`（_BitInt(4)）交给调用方的必须是 −7 */
            if(CG.FUNC_RET_BITW) bitint_canon(r,CG.FUNC_RET_BITW,CG.FUNC_RET_BITS);
            /* DEF-CAST-NARROW-RET-01：窄返回类型按目标语义归一（char / __tbool 落 0..242） */
            if(ret_narrow_needed()){
                int rk=type_kind(CG.FUNC_RET_ADT);
                if(rk==TY_CHAR||rk==TY_TBOOL) mod_floor_imm(r,243);
            }
            /* DEF-F2BOOL-CAST-01：返回 _Bool 且表达式是浮点标量 → 真值（FEQ），不先截断 */
            if(CG.FUNC_RET_BOOL&&n->expr){
                Type*rte=expr_type_adt(n->expr);
                if(rte&&type_is_float_t(rte))
                    r=emit_ftruth(r,CG.TDN);
            }
            /* 返回类型是 _Bool：`return 5;` 交给调用方的必须是 1（转换在被调方做） */
            if(CG.FUNC_RET_BOOL) r=bool_canon_value(type_basic(CX.types,TY_BOOL),r);
            if(r!=10) emit_ri("ADDI", 10, r, 0); }
        else emit_ri("ADDI", 10, ZERO, 0);
        CG.TDN=0;
        if(CG.FUNC_EPILOGUE) emit_jal(ZERO, CG.FUNC_EPILOGUE);
        else emit_jalr0(ZERO,RA);
        break;
    case N_BREAK: case N_CONT: {
        int isbr=(n->k==N_BREAK);
        /* break：循环或 switch 内；continue：须在循环内（switch 层继承的外层目标非空） */
        if(isbr){ if(CG.NLOOP<=0){ fprintf(stderr,"break outside loop\n"); exit(1); } }
        else if(CG.NLOOP<=0||!CG.LOOPCONT[CG.NLOOP-1]){ fprintf(stderr,"continue outside loop\n"); exit(1); }
        for(int i=CG.NBLK-1;i>=CG.LOOPBLK[CG.NLOOP-1];i--)
            if(CG.BLKMARK[i]){ LocVar*m=CG.BLKMARK[i]; int r=tacq();
                load_off(r,8,m->off,slot_int_t()); emit_ri("ADDI", SP, r, 0); CG.TDN=0; break; }
        emit_jal(ZERO, isbr?CG.LOOPEND[CG.NLOOP-1]:CG.LOOPCONT[CG.NLOOP-1]);
        break;
    }
    default: break;
    }
}

static void collect_decls(Node*n,int scope){
    if(!n) return;
    switch(n->k){
    case N_DECL:
        for(int i=0;i<n->dx->ndecls;i++){
            /* 严格 C：同一作用域内重声明非法，诚实拒绝；父链同名是合法遮蔽，
             * 分配独立槽/类型。cpp 前端已根修为生成合法的 try 块/RAII 前导。 */
            if(findloc_exact(n->dx->dnames[i],scope)){
                fprintf(stderr,"redeclaration of '%s' in same scope\n",n->dx->dnames[i]);
                exit(1);
            }
            int vi=CG.NLOC;                       /* v 在 LOC 的下标：跨 loc_new 后按此重取 */
            LocVar*v=loc_new(); v->name=n->dx->dnames[i]; v->ty=n->dx->dtypes[i];
            v->adt=n->dx->dtypes_adt?n->dx->dtypes_adt[i]:NULL; v->scope=scope;
            if(n->dx->dvla_ndims&&n->dx->dvla_ndims[i]>0){
                char eb[256]; snprintf(eb,sizeof(eb),"%s",v->ty);
                int el=strlen(eb); if(el>0&&eb[el-1]=='*') eb[--el]=0;
                /* v->adt 是声明处按构造给出的（parse_vla_decl：各维都是运行期维度），这里直接用 */
                v->is_vla=1; v->vla_ndims=n->dx->dvla_ndims[i];
                { Type*ebt=v->adt; while(ebt&&type_kind(ebt)==TY_ARRAY) ebt=type_base(ebt);   /* C3：解包全部数组层取基元素宽度（v->ty 存基类型串，旧口径同） */
                  v->vla_elem=ebt?(int)type_size(ebt):8; }
                v->spilled=1;
                /* 标记槽按函数内 scope 号索引、定长 256：此前 scope≥256 静默不建
                 * 标记 → 块退出不回收 VLA 栈（循环内=栈无界增长）→ 诚实拒绝 */
                if(scope>=256){ fprintf(stderr,
                    "VLA in function with too many scopes (>%d)\n",255); exit(1); }
                if(scope>=0&&CG.VLA_MARK[scope]<0){
                    LocVar*m=loc_new(); m->name="__vla_mark"; m->ty="int*"; m->adt=type_ptr(CX.types,slot_int_t(),0);
                    m->spilled=1; m->scope=scope; CG.VLA_MARK[scope]=CG.NLOC-1;
                }
                v=&CG.LOC[vi];                    /* 上面的 loc_new 可能已扩容 LOC */
            }
            if(getenv("TRV_TYPE_ASSERT") && v->adt && !v->is_vla
               && (int)type_size(v->adt)!=ty_bytes(v->ty)){ /* TRV-TY-EXEMPT: type-assert 调试期跨源对账（B8 复核 NDEBUG 编译掉） C4 */
                fprintf(stderr,"TYPE MISMATCH local '%s' ty=%s adt=%u\n",
                        v->name,v->ty,type_size(v->adt));
                exit(3);
            }
            if(n->dx->dgnames&&n->dx->dgnames[i]){
                /* 0.1.20：局部 static 已提升为唯一 BSS 全局；名字解析仍按
                 * 块作用域可见，存取走全局地址，不占帧槽/寄存器。 */
                v->is_static=1;
                v->g=global_find(n->dx->dgnames[i]);
                if(!v->g){
                    fprintf(stderr,"internal: hoisted static '%s' missing global '%s'\n",
                            n->dx->dnames[i],n->dx->dgnames[i]);
                    exit(2);
                }
                continue;
            }
            int isarr=(v->adt&&type_kind(v->adt)==TY_ARRAY);   /* C2-f：语义版 */
            /* 1-tryte 整数必须落栈：赋值要按 tryte 截断（SB mod 243），读取要按符号性
             * 扩展（LB/LBU）。放在寄存器里就没有这个归一化点，signed char c=200
             * 会原样返回 200 而不是 -43。 */
            v->spilled = v->is_vla || isarr || struct_of(v->adt)!=NULL
                       || (v->adt&&type_kind(v->adt)==TY_BITINT)          /* _BitInt：存取即回绕，必须经类型化存取 */
                       || is_va_list_t(v->adt) || is_char_t(v->adt) || (v->adt&&type_kind(v->adt)==TY_BOOL)   /* C2-d */
                       || type_is_volatile(v->adt)   /* volatile 对象每次访问都落内存槽 */
                       || type_is_atomic(v->adt);    /* M6 a3：原子对象必须落内存——AMO 需要稳定地址 */
        }
        /* 初始化式里可能取址/调用，需要继续扫描（&x 必须把 x 赶到栈上） */
        for(int i=0;i<n->dx->ndecls;i++) collect_decls(n->dx->dinit[i],scope);
        if(n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
            for(int d=0;d<n->dx->dvla_ndims[i];d++)
                collect_decls(n->dx->dvla_dims[i][d],scope);
        break;
    case N_BLOCK: {
        int s=scope_new(scope); n->scope=s;
        for(int i=0;i<n->lx->nitems;i++) collect_decls(n->lx->items[i],s);
        break;
    }
    case N_IF: collect_decls(n->cond,scope);collect_decls(n->then,scope);collect_decls(n->els,scope); break;
    case N_WHILE: collect_decls(n->cond,scope);collect_decls(n->stmt,scope); break;
    case N_DOWHILE: collect_decls(n->cond,scope);collect_decls(n->stmt,scope); break;
    case N_FOR: {
        /* C99：for-init 声明的 i 属于 for 自己的作用域，循环体是子作用域 */
        int s=scope_new(scope); n->scope=s;
        collect_decls(n->init,s);collect_decls(n->cond,s);
        collect_decls(n->step,s);collect_decls(n->stmt,s);
        break;
    }
    case N_EXPR: collect_decls(n->expr,scope); break;
    case N_RETURN: collect_decls(n->expr,scope); break;
    /* 取址的局部变量必须落栈：寄存器里的变量没有地址 */
    case N_ADDR:
        if(n->e&&n->e->k==N_VAR){ LocVar*v=findloc_at(n->e->s,scope); if(v) v->spilled=1; }
        collect_decls(n->e,scope);
        break;
    case N_ASSIGN:
        collect_decls(n->l,scope); collect_decls(n->r,scope);
        /* 复合赋值 × 非平凡左值（Bin 左操作数与赋值目标共享节点）：按语句站点
         * 分配"地址暂存槽"（帧内 8 tryte），供 eval N_ASSIGN 保证地址只求一次；
         * 嵌套/递归各站点各一份。名字取函数内 NLOC 保证唯一（名字区每函数重置）；
         * strsym 存 1 基 LOC 下标（0=无槽；该字段此前仅 N_STR 使用）。 */
        if(!n->strsym&&n->r&&n->r->k==N_BIN&&n->r->l==n->l&&n->l->k!=N_VAR){
            if(CG.CMPD_USED+32>CMPD_ARENA_BYTES){
                fprintf(stderr,"too many compound-assignment sites in one function (>%d)\n",
                        CMPD_MAX_SITES); exit(1); }
            char*nm=CG.CMPD_ARENA+CG.CMPD_USED;
            CG.CMPD_USED+=1+snprintf(nm,32,"__cmpd_%d",CG.NLOC);
            LocVar*h=loc_new(); h->name=nm; h->ty="int*"; h->adt=type_ptr(CX.types,slot_int_t(),0); h->spilled=1; h->scope=scope;
            n->strsym=CG.NLOC;
        }
        break;
    case N_BIN: collect_decls(n->l,scope); collect_decls(n->r,scope); break;
    case N_UN: collect_decls(n->e,scope); break;
    case N_PREINC: collect_decls(n->e,scope); break;
    case N_SWITCH: {
        /* switch 体一个作用域（case 标签不另开）；控制表达式在外层求值 */
        int s=scope_new(scope); n->scope=s;
        collect_decls(n->cond,scope);
        for(int i=0;i<n->lx->nitems;i++) collect_decls(n->lx->items[i],s);
        break;
    }
    case N_POSTINC: collect_decls(n->e,scope); break;
    case N_DEREF: collect_decls(n->e,scope); break;
    case N_CAST: collect_decls(n->e,scope); break;   /* *(int*)&x：取址藏在 cast 里，漏扫则 x 留寄存器 → 取址 UNSUPPORTED */
    /* 花括号里同样可能取址/调用：初始化列表 { &x }、复合字面量 (T){…}。此前落 default
       不扫 → x 留在寄存器 → "address of register-allocated local"（2026-12-05）。 */
    case N_COMPOUND: collect_decls(n->e,scope); break;
    case N_INITLIST: for(int i=0;i<n->lx->nitems;i++) collect_decls(n->lx->items[i],scope); break;
    case N_INDEX: collect_decls(n->l,scope); collect_decls(n->r,scope); break;
    case N_MEMBER: collect_decls(n->l,scope); break;
    case N_SIZEOF: if(n->e) collect_decls(n->e,scope); break;
    case N_CALL: for(int i=0;i<n->cx->nargs;i++) collect_decls(n->cx->args[i],scope); break;
    case N_VASTART: case N_VAARG: case N_VAEND: collect_decls(n->e,scope); break;
    default: break;
    }
}

/* 判断表达式/语句里是否含"真实函数调用"（非 syscall）。syscall 用 ECALL 不改 ra。 */
static int is_syscall_name(const char*s){
    /* 坑实录：与 syscall_no 是双点白名单（scan_undef/表驱动各一份），
       新增 syscall 名必须两处同步——coreid/msend/mrecv 曾漏此处致
       undefined reference（2026-11-23 T11 AMP）。 */
    static const char*sys[]={"write","read","read8","write8","exit","brk","getcwd","openat","close",
        "lseek","readv","writev","newfstatat","fstat","exit_group","set_tid_address",
        "futex","clock_gettime","sched_yield","rt_sigaction","rt_sigprocmask",
        "rt_sigreturn","uname","getpid","gettid","munmap","mmap","mprotect","getrandom",
        "coreid","msend","mrecv","mrecvw","mipi","unlink","rename",NULL};
    for(int i=0;sys[i];i++) if(!strcmp(s,sys[i])) return 1;
    return 0;
}
static int max_args(Node*n){
    if(!n) return 0;
    int m=0;
    if(n->k==N_CALL&&n->cx->nargs>m) m=n->cx->nargs;
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++){ int v=max_args(all[i]); if(v>m) m=v; }
    if(n->lx) for(int i=0;i<n->lx->nitems;i++){ int v=max_args(n->lx->items[i]); if(v>m) m=v; }
    if(n->cx) for(int i=0;i<n->cx->nargs;i++){ int v=max_args(n->cx->args[i]); if(v>m) m=v; }
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++){ int v=max_args(n->dx->dinit[i]); if(v>m) m=v; }
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++){ int v=max_args(n->dx->dvla_dims[i][d]); if(v>m) m=v; }
    return m;
}
static int has_any_call(Node*n){
    if(!n) return 0;
    if(n->k==N_CALL) return 1;                 /* 含 syscall：ECALL 同样吃 a0-a7 */
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) if(has_any_call(all[i])) return 1;
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(has_any_call(n->lx->items[i])) return 1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(has_any_call(n->cx->args[i])) return 1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(has_any_call(n->dx->dinit[i])) return 1;
/* 局部 VLA 维度表达式（2026-12-05）：此前各预遍历都不走 dvla_dims——
       维度里的调用让函数被当成叶子：ra 不存、形参留在 a 系被调用冲掉
       （`int v[n + f(1)]` 实测 n 变成 f 的返回值，HEAD 即错）。 */
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) if(has_any_call(n->dx->dvla_dims[i][d])) return 1;
    return 0;
}
static int has_call(Node*n){
    if(!n) return 0;
    if(n->k==N_CALL){
        if(!is_syscall_name(n->s)) return 1;
        /* 0.1.16：syscall 本身不 clobber ra，但实参里的普通调用会——
         * fseek 的 lseek(fd_of(f),…) 曾因此漏存 ra（返回跳回函数中部死循环）。 */
        if(n->e && has_call(n->e)) return 1;
        for(int i=0;i<n->cx->nargs;i++) if(has_call(n->cx->args[i])) return 1;
        return 0;
    }
    Node*all[]={n->l,n->r,n->e,n->cond,n->then,n->els,n->init,n->step,n->stmt,n->expr};
    for(int i=0;i<10;i++) if(has_call(all[i])) return 1;
    if(n->lx) for(int i=0;i<n->lx->nitems;i++) if(has_call(n->lx->items[i])) return 1;
    if(n->cx) for(int i=0;i<n->cx->nargs;i++) if(has_call(n->cx->args[i])) return 1;
    if(n->dx&&n->dx->dinit) for(int i=0;i<n->dx->ndecls;i++) if(has_call(n->dx->dinit[i])) return 1;
    if(n->dx&&n->dx->dvla_dims) for(int i=0;i<n->dx->ndecls;i++)
        for(int d=0;d<n->dx->dvla_ndims[i];d++) if(has_call(n->dx->dvla_dims[i][d])) return 1;
    return 0;
}
static long TRV_HIR_FN_TOTAL=0, TRV_HIR_FN_IR=0;   /* X1 预检：本 TU 的函数覆盖统计 */

#pragma GCC diagnostic pop
// clang-format on
