// clang-format off
/* be_cg_hir.c — SPLIT-CC SPLIT-2c 2c-4：HIR 形状/树检查、hr_* HIR 降低/发射、gen_func
 * （原 cc/cc.c:5602–9830 逐字迁出）。原位单次 include（cc.c:5602）；
 * 含 be_shared/be_cg_types/trirv_isa/hir.h/ctx（均已有 include guard，不改解析序），
 * 不含 be_link_types；standalone 条件包含 type.c + hir.c 取得完整 Type/HirCtx 定义，
 * EVAL+HIR 两组 extern 补齐跨片依赖；hirl_is_rec 前向声明留待后段定义。 */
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
#include "trirv_isa.h"
#include "hir.h"
#include "ctx.h"
#ifdef TRV_BE_ASM_OBJ_UNITY
#else
#include "type.c"
#include "hir.c"
#define TRV_BE_VIEW_NO_LINK 1
#define TRV_BE_VIEW_PROTOS_EVAL 1
#define TRV_BE_VIEW_PROTOS_HIR 1
#include "be_standalone.h"
#endif
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wundefined-internal"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
/* ---- M3-06c：双轨的形状组（F2-a）----
 * IR 路径接「函数体是一条 `return <整型表达式>;`」且返回类型为 int 的函数。
 * 表达式收：非负整数字面量；一元 - ! ~；二元 + - * / % 与 < <= > >= == !=。
 * `*` 的一个操作数是字面量、另一个不是时旧 eval_bin 会走乘法强度削减——本组不复制
 * 那条捷径，遇到即回退；比较的发射直接调用 emit_rel_u，与旧路径共用同一张表。
 * 发射逐步镜像旧 eval / eval_leaf / eval_bin 的整数路径；谓词外的函数走旧路径。 */
/* RFC-M4-04 boundary: C AST 字面量准入：读 NodeKind/TK 字面量形状；准入层判据，不进 HIR 发射。 */
static int hir_leaf_ok(Node *n){
    if(!n||n->k!=N_NUM) return 0;
    /* S18：浮点字面量（词法层挂 TRV_FLT_MARK，numw 是 TF40 raw）目标类型为浮点时准入；
     * 不经过宿主 double/host 转换，raw 由 hr_lower 原样进 H_CONST。 */
    if(n->s&&!strcmp(n->s,TRV_FLT_MARK))
        return ast_node_ty(n)&&type_is_float_t(ast_node_ty(n));
    /* DEF-HIR-LEAFOK-01（② 后续微批，2026-12-18）：撤负常量与 >2^63-1 两道回避闸——
     * hr_word_of/hr_wide_of（DEF-HIR-NEGCASE-01）后发射器对任意 tri_wide 常量两轨同形
     * （枚举负常量、超 64 位常量的红锁在 hir_dual：enum_neg_*、huge_const_ret）。 */
    return 1;
}

/* F3-a 第五片：指针标量。本目标上指针与 int 同宽（都是 1 个字）：旧路径按字搬运局部与形参
 * （eval_leaf 的 N_VAR——常驻寄存器直返、落栈则 load_off；load_mem 对 TY_PTR 与 TY_INT 同走 LW），
 * 所以 IR 侧把 TY_PTR 与 int 一样当「字标量」放行。
 * 指针算术不在本片：旧路径按元素大小缩放（eval_bin 的 lptr/rptr 分支发射 MUL/DIV），
 * IR 的 H_BIN 只做 ADD/SUB——谓词显式拒绝指针/数组操作数，避免静默错编
 * （全局指针参与 `+` 在本片之前就会走 IR 并静默少乘元素大小）。
 * W2.2-S1（2026-12-21）：int 之外的 8-tryte 整型同样按字标量放行——本目标上 short / unsigned short /
 * unsigned / long / unsigned long / long long / unsigned long long 与 int 同宽同值域（type_basic：
 * 除 char 系 / _Bool 外一律 size 8），旧路径按字搬运局部与形参，排除它们是判据口径而不是数据模型
 * （W2.1 盘点：含这一类拒绝点的回退函数 800 个、只卡它的 480 个）。符号性不归这里管：发射器按
 * 操作数类型选 DIVU / REMU / SLTU（镜像 eval_bin 的 uns 规则）；条件位的无符号比较仍由
 * hir_cond_tree_ok 拒（S2 的片）。char 系（1 tryte，LB/SB 窄化）与 _Bool 不在此列。
 * 红锁 tests/hir_word_scalar.py（9 种类型 × 17 形态，宿主 / 模式 0 / IR 三列）。 */
static int hir_lint_t(Type *t){               /* int 之外的 8-tryte 整型 */
    if(!t) return 0;
    switch(type_kind(t)){
    case TY_SHORT: case TY_USHORT: case TY_UINT: case TY_LONG: case TY_ULONG:
    case TY_LLONG: case TY_ULLONG: case TY_ENUM:
        return 1;
    default:
        return 0;
    }
}
static int hir_scalar_word(Type *t){          /* 字标量：int、其余 8-tryte 整型、指针、char 系、_Bool、浮点 */
    if(!t) return 0;
    if(hir_lint_t(t)) return 1;
    if(type_is_float_t(t)) return 1;          /* S18：float/double/ldouble 同一 8-tryte TF40 raw 载体 */
    switch(type_kind(t)){
    case TY_INT: case TY_PTR:
    case TY_CHAR: case TY_SCHAR: case TY_UCHAR:
    case TY_BOOL: case TY_BITINT:
        return 1;
    default:
        return 0;
    }
}
static int hir_va_state_ok(const char *name){
    LocVar *lv;
    if(!name) return 0;
    lv=findloc(name);
    return lv&&is_va_list_t(lv->adt)&&lv->spilled&&!lv->is_vla&&!lv->is_static;
}
static int hir_vaarg_ok(Type *ft, const char *name){
    return ft&&hir_scalar_word(ft)&&!type_is_float_t(ft)&&hir_va_state_ok(name);
}
/* W2.2-S8：数组型值/元素的口径——字标量，或元素本身是数组（二维及以上的下标与退化）。
 * 值语境的数组/数组元素 = 首地址（旧路径 eval_r 对 struct/union/array 一律给 pa；数组值按
 * 退化为 ptr(元素) 参与指针算术）。取址语境另收 struct/union 元素（hir_index_addr_ok）。 */
static int hir_arr_val_ok(Type *t){
    if(!t) return 0;
    return hir_scalar_word(t)||(type_kind(t)==TY_ARRAY&&type_base(t)!=NULL);
}
static int hir_ptr_arith(Type *t){             /* 参与算术要缩放的形态：指针与数组 */
    if(!t) return 0;
    return type_kind(t)==TY_PTR||type_kind(t)==TY_ARRAY;
}
static int hirl_is_rec(Type *adt);
/* RFC-M4-04 boundary:前置原型（C AST 表达式准入） */
static int hir_expr_tree(Node *n);   /* 前置：hir_call_fast_ok 的一般实参形态用 */
/* RFC-M4-04 boundary:前置原型（C AST 值位置 ++/-- 准入） */
static int hir_incdec_val_ok(Node *n);   /* 前置：hir_expr_tree 的 RFC-M4-03 值位置 ++/-- 用 */
/* RFC-M4-04 boundary:前置原型（C AST 值位置复合赋值准入） */
static int hir_compound_val_ok(Node *n);   /* 前置：hir_expr_tree 的 test66 值位置复合赋值用 */
/* W2.2-S4：变参调用的两个查表（准入 hir_call_fast_ok 与降低 hr_lower 的 N_CALL 同用，两边口径一致）。
 * fn_fixed_nparams：定参个数——本单元定义 / 导入的函数（FNS）优先，其次原型登记表（PROTOS）；都没有 = -1。
 *   与 fn_is_variadic 的查表同层（FNEYS 是 FNS 的派生表，不必再查）。
 * hir_call_arg_adt：第 i 个实参的落位类型。定参位置沿用 call_param_adt；变参位置没有形参类型
 *   （call_param_adt 对定参之外返回空——只去掉变参拒绝时，准入循环对每个带变参实参的调用都回退在
 *   「pa 为空」上），改取实参自身类型经缺省实参提升（char / short / _Bool / 枚举 → int，数组名退化为
 *   指针；cond_arm_type）。只对已知的变参被调方给；无原型调用仍返回空（不放宽）。
 * 浮点实参不在本片（FLOAT 类仍在准入层回退）；间接调用（函数指针）指向变参函数的也不在本片。
 * 红锁 tests/hir_variadic_call.py（变参调用在调用函数里的 24 种出现位置，宿主 / 模式 0 / IR 三列）。 */
static int fn_fixed_nparams(const char*name){
    int k;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) return symfn_nparams(k);
    for(k=0;k<SYM.NPROT;k++) if(!strcmp(SYM.PROTOS[k],name)) return SYM.PROTNP[k];
    return -1;
}
/* RFC-M4-04 boundary: C AST 调用实参类型推导：需 N_CALL 子树与形参表；边界类型判定，不进发射器。 */
static Type *hir_call_arg_adt(Node *n,int i){
    Type *pa=call_param_adt(n,i), *at;
    int nfx;
    if(pa) return pa;
    if(!fn_is_variadic(n->s)) return NULL;
    nfx=fn_fixed_nparams(n->s);
    if(nfx<0||i<nfx) return NULL;
    at=ast_node_ty(n->cx->args[i]);
    if(!at) return NULL;
    if(type_kind(at)==TY_ARRAY) at=type_ptr(CX.types,type_base(at),0);
    return cond_arm_type(at);
}
/* W2.2-S10：裸名调用的函数指针变量判据（镜像 eval_call 的 via_var：本单元已定义函数名的直调优先；
 * 否则局部/全局指针变量作被调对象，走 JLE 的间接通道）。 */
static int hir_fn_defined(const char*name){
    int k;
    for(k=0;k<SYM.NFN;k++)
        if(symfn_name(k)&&!strcmp(symfn_name(k),name)) return 1;
    return 0;
}
static int hir_via_var_ok(const char*name){
    LocVar *v;
    Global *g;
    if(hir_fn_defined(name)) return 1;
    v=findloc(name);
    if(v) return v->adt&&type_kind(v->adt)==TY_PTR&&!v->is_vla&&(!v->is_static||v->g!=NULL);
    g=global_find(name);
    return g&&g->adt&&type_kind(g->adt)==TY_PTR;
}
static int call_arity_bad_fast(const char*name,int nargs){
    int k, np=0, var=0;
    for(k=0;k<SYM.NFN;k++) if(!strcmp(symfn_name(k),name)) break;
    if(k<SYM.NFN){ np=symfn_nparams(k); var=symfn_variadic(k); }
    else if(findloc(name)||global_find(name)) return 0;
    else if(!fn_proto_sig(name,&np,&var)) return 0;
    if(np<0||var||!strcmp(name,"main")) return 0;
    return nargs!=np;
}
/* F2-b 第三片：调用只收旧路径「快速实参通道」的形态——直接命名函数（变参被调方自 W2.2-S4 起放行）、
 * 实参不超过寄存器窗口、实参只是非负字面量或 int 标量局部、形参全 int、返回 int。
 * 与 eval_call 的 fast 判据同集但更窄；任何一条不满足都回退旧路径。 */
/* RFC-M4-04 boundary: C AST 调用形态准入：遍历 N_CALL 节点/实参树；准入拒绝未覆盖形态。 */
static int hir_call_fast_ok(Node *n){
    int i, indirect;
    if(!n||n->k!=N_CALL||!n->s||!n->cx) return 0;
    /* M6 第一刀 a4：__atomic_* 内置与 tri_lit 同判例——只在 eval_call 拦截直发
     * AMO/LRW-SC 序列；走 HIR 快速通道会降成普通 JAL 落链接错。
     * 合并进同一 return（不加新 return——探针注入按 return 序号对模板，加行会
     * 使 hir_call_fast_ok 后续 ord 整体位移、探针构建错位）。 */
    if(!strcmp(n->s,"__builtin_tri_lit")||!strncmp(n->s,"__atomic_",9)) return 0;
    indirect = (n->s[0]=='(');
    if(indirect){
        /* F3-a-19 SMALL-4：间接调用 (*target)(...)。本片只收签名已知、目标表达式可降级且
         * 目标里不含嵌套调用的形态（目标求值顺序与暂存块由 H_CALL 慢路径逐条镜像）。
         * F3-a-21：目标按 call_target_reg 的解引用跳过规则校验（`(*p)(...)` 的 N_DEREF
         * 被跳过，直接校验 p——N_DEREF 值语境谓词只收字标量）。 */
        Node *tgt=n->e;
        Type *tt;
        if(strcmp(n->s,"(*target)")) return 0;
        if(!tgt||has_any_call(tgt)) return 0;
        tt=ast_node_ty(tgt);
        if(tgt->k==N_DEREF&&!(tt&&type_kind(tt)==TY_PTR)){
            if(!tgt->e||!hir_expr_tree(tgt->e)) return 0;
        } else if(!hir_expr_tree(tgt)) return 0;
    } else {
        if((findloc(n->s)!=NULL||global_find(n->s)!=NULL)&&!hir_via_var_ok(n->s)) return 0;   /* W2.2-S10：函数指针变量裸名调用 */
        /* W2.2-S14：未知的非 syscall 被调方不再拒收——旧路径把无原型/隐式声明按符号直发 JAL
         *（c89 跨单元由链接期解析），HIR 降低同样落到 H_SYM 直调。 */
    }
    if(n->cx->nargs>64
       ||(!indirect&&call_arity_bad_fast(n->s,n->cx->nargs)))
        return 0;   /* W2.2-S10：>8 实参经参数块（上限 64；超限回退）；W2.3：实参个数不符回退旧路径报诊断 */
    /* F3-a 第十一片：void 返回的调用也可走快速通道（语句位置的 g(); 与 return g(); 都走它）。
     * 旧路径 eval_call 对返回类型不做限制，按同一套实参/结果协议发码；返回 void 时结果寄存器
     * 里的值无人消费（语句位置丢弃，或 return g(); 直接留 a0）。
     * W2.2-S14：无原型/隐式声明的 call_ret_adt 为空，旧路径按字标量（缺省 int）发射，准入同口径放行。 */
    { Type *rt=call_ret_adt(n);
      /* 聚合体 ABI 批 B：聚合返回放行（慢路径 + sret 缓冲）。 */
      if(rt&&!(hir_scalar_word(rt)||type_kind(rt)==TY_VOID
                ||type_kind(rt)==TY_STRUCT||type_kind(rt)==TY_UNION)) return 0; }
    for(i=0;i<n->cx->nargs;i++){
        Node *a=n->cx->args[i];
        Type *pa=hir_call_arg_adt(n,i);   /* W2.2-S4：变参位置取实参自身类型经缺省实参提升 */
        /* 聚合形参放行（地址语义进 arg 块）；标量口径不变。
         * W2.2-S14：无形参表（无原型/隐式声明/变参位置以外）时 pa 为空，落位不设类型约束，靠后面的
         * 实参形态分支判定（旧路径同样看不到形参类型，跳过 FCVT 类转换）。 */
        if(pa&&!(hir_scalar_word(pa)||type_kind(pa)==TY_STRUCT||type_kind(pa)==TY_UNION
                 ||is_va_list_t(pa))) return 0;
        if(a&&a->k==N_NUM){ if(!hir_leaf_ok(a)) return 0; continue; }
        if(a&&a->k==N_VAR){
            LocVar *v=findloc(a->s);
            if(v){
                if(v->is_static){
                    if(!v->g||!v->adt) return 0;
                    if(type_kind(v->adt)==TY_ARRAY){
                        if(!type_base(v->adt)||!(hir_arr_val_ok(type_base(v->adt))
                           ||type_kind(type_base(v->adt))==TY_STRUCT||type_kind(type_base(v->adt))==TY_UNION)) return 0;
                        continue;
                    }
                    if(!hir_scalar_word(v->adt)||struct_of(v->adt)||type_is_volatile(v->adt)) return 0;
                    continue;
                }
                if(v->is_vla||!v->adt) return 0;
                /* F3-a-29 ARRAY-DECAY：数组实参（局部/全局数组名退化为首地址）走慢路径装载。 */
                /* DEF-HIR-ADMIT-EARLYRET-01（2026-12-20）：数组实参合格只是这一项合格，
                 * 后面的实参继续查（此前在这里 return 整个调用的结论，后面的实参没人查）。 */
                if(type_kind(v->adt)==TY_ARRAY){
                    if(!type_base(v->adt)||!(hir_arr_val_ok(type_base(v->adt))
                       ||type_kind(type_base(v->adt))==TY_STRUCT||type_kind(type_base(v->adt))==TY_UNION)) return 0;
                    continue;
                }
                /* 聚合体 ABI 批 C：按值传参的局部聚合体实参——地址语义进 arg 块
                 *（H_CALL 慢路径对聚合槽取址，镜像 legacy eval_call「struct 实参必须
                 * 传地址」12105；cpp_ir_dual 的 test59 钉住）。 */
                if(struct_of(v->adt)&&!type_is_volatile(v->adt)) continue;
                if((!hir_scalar_word(v->adt)&&!is_va_list_t(v->adt))||struct_of(v->adt)) return 0;
                continue;
            }
            { Global *g=global_find(a->s);
              if(g&&g->adt&&type_kind(g->adt)==TY_ARRAY
                 &&type_base(g->adt)&&(hir_arr_val_ok(type_base(g->adt))
                   ||type_kind(type_base(g->adt))==TY_STRUCT||type_kind(type_base(g->adt))==TY_UNION)) continue;
              /* F3-a-30 CALL-ARG-GLOBAL：全局标量/指针实参（IR 慢路径求值 → H_LOAD(H_SYM) 镜像 load_glob）。 */
              if(g&&g->adt&&hir_scalar_word(g->adt)&&!type_is_volatile(g->adt)) continue; }
            if(is_known_fn(a->s)) continue;   /* W2.2-S10：函数名作实参（函数指针退化） */
            return 0;
        }
        /* F3-a 第十二片：一般实参表达式（cast / 二元 / 成员读 / &地址…，无调用）。
         * 旧路径的慢路径（arg_stage 暂存块）已由 H_CALL 发射器逐条镜像。 */
        if(a&&hir_expr_tree(a)) continue;
        return 0;
    }
    return 1;
}

static int hir_cmp_op(const char *op){
    if(!strcmp(op,"<")) return H_CMP_LT;
    if(!strcmp(op,"<=")) return H_CMP_LE;
    if(!strcmp(op,">")) return H_CMP_GT;
    if(!strcmp(op,">=")) return H_CMP_GE;
    if(!strcmp(op,"==")) return H_CMP_EQ;
    if(!strcmp(op,"!=")) return H_CMP_NE;
    return -1;
}

static int hir_int_target(Type *t){
    if(!t) return 0;
    switch(type_kind(t)){
    case TY_BOOL: case TY_TBOOL:
    case TY_CHAR: case TY_SCHAR: case TY_UCHAR:
    case TY_SHORT: case TY_USHORT: case TY_INT: case TY_UINT:
    case TY_LONG: case TY_ULONG: case TY_LLONG: case TY_ULLONG:
    case TY_TINT: case TY_TINT2: case TY_ENUM:
        return 1;
    default:
        return 0;
    }
}

/* T0c-2 片 3：多级点号链（h.a.id）的**取址语境**判据——中间层是结构体成员，
 * 值语境的「成员必须字标量」不适用；逐层要求基址可寻址（变量名走 F3-a-32 的
 * 落栈局部/全局结构体口径，成员基址递归）。 */
/* RFC-M4-04 boundary: C AST 成员链准入：N_MEMBER/N_CALL 链形状；留在 AST 边界。 */
static int hir_dot_chain_ok(Node *m){
    Type *bt;
    if(!m) return 0;
    if(m->k==N_CALL){
        Type *ct=ast_node_ty(m);
        return ct&&(type_kind(ct)==TY_STRUCT||type_kind(ct)==TY_UNION)&&hir_call_fast_ok(m);
    }
    if(m->k!=N_MEMBER) return 0;
    if(m->arrow){
        Type *BT=ast_node_ty(m->l);
        TypeStruct *sd;
        int i;
        if(!BT||type_kind(BT)!=TY_PTR) return 0;
        bt=type_base(BT);
        if(!bt||(type_kind(bt)!=TY_STRUCT&&type_kind(bt)!=TY_UNION)||!type_struct_info(bt)) return 0;
        if(!hir_expr_tree(m->l)) return 0;
        sd=type_struct_info(bt);
        for(i=0;i<sd->nfields;i++)
            if(sd->fields[i].name&&!strcmp(sd->fields[i].name,m->s)) return 1;
        return 0;
    }
    if(m->l->k==N_VAR){
        LocVar *lv=findloc(m->l->s);
        if(lv) return lv->adt&&(type_kind(lv->adt)==TY_STRUCT||type_kind(lv->adt)==TY_UNION)&&lv->spilled;
        { Global *g=global_find(m->l->s);
          return g&&g->adt&&(type_kind(g->adt)==TY_STRUCT||type_kind(g->adt)==TY_UNION); }
    }
    if(m->l->k==N_MEMBER) return hir_dot_chain_ok(m->l);
    return 0;
}

/* W2.2-S6（含 S5）：下标表达式的**取址**判据（&arr[i] 与 arr[i].f 的基址共用）。
 * 与值读的 N_INDEX 判据（hir_expr_tree 内，元素须字标量）不同：取地址允许元素是字标量或聚合体
 * （struct/union）；局部数组须落栈、非 VLA/static；指针基址按值表达式判据。 */
/* RFC-M4-04 boundary: C AST 下标取址准入：读 N_INDEX 元素/基址形状；保留 AST 边界判据。 */
static int hir_index_addr_ok(Node *n){
    Type *bt=ast_node_ty(n->l);
    Type *et=bt?type_base(bt):NULL;
    if(!et) return 0;
    if(!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION
         ||type_kind(et)==TY_ARRAY)) return 0;
    if(!n->r) return 0;
    if(n->r->k==N_NUM){ if(n->numw<0) return 0; }
    else if(!hir_expr_tree(n->r)) return 0;
    if(n->l->k==N_VAR){
        LocVar *lv=findloc(n->l->s);
        if(lv){
            if(lv->adt&&type_kind(lv->adt)==TY_ARRAY){
                Type *el=type_base(lv->adt);
                if(!((lv->spilled&&!lv->is_vla&&!lv->is_static)||(lv->is_static&&lv->g))||!el) return 0;
                return hir_scalar_word(el)||type_kind(el)==TY_STRUCT||type_kind(el)==TY_UNION
                       ||type_kind(el)==TY_ARRAY;
            }
            return hir_expr_tree(n->l);
        }
        { Global *g=global_find(n->l->s);
          if(!g||!g->adt) return 0;
          if(type_kind(g->adt)==TY_ARRAY){
              Type *el=type_base(g->adt);
              if(!el) return 0;
              return hir_scalar_word(el)||type_kind(el)==TY_STRUCT||type_kind(el)==TY_UNION
                     ||type_kind(el)==TY_ARRAY;
          }
          if(type_kind(g->adt)==TY_PTR) return hir_expr_tree(n->l);
          return 0; }
    }
    return hir_expr_tree(n->l);
}
/* RFC-M4-04 boundary: C AST 表达式树准入总入口：需要 NodeKind/子节点遍历；HIR 准入边界，不进发射器。 */
static int hir_expr_tree(Node *n){
    if(!n) return 0;
    if(n->k==N_NUM) return hir_leaf_ok(n);
    if(n->k==N_STR) return n->s!=NULL;   /* W2.2-S3：字符串字面量（符号 __strocc_<strsym>，解析期已登记；降低见 hr_lower） */
    if(n->k==N_PREINC||n->k==N_POSTINC) return hir_incdec_val_ok(n);   /* RFC-M4-03：值位置 ++/--（条件位随之消解） */
    if(n->k==N_ASSIGN) return hir_compound_val_ok(n);   /* test66 小批：值位置复合赋值 */
    if(n->k==N_CALL) return hir_call_fast_ok(n);   /* F3-a-17 CALL-POS：表达式位置的调用 */
    if(n->k==N_CAST){
        /* F3-a-21 TERNARY 顺带根修：只放行发射器真正实现的转换（NONE/EXT/TRUNC/TRUTH）。
         * F3-a-28 PTRINT-CAST：指针↔整数显式强转（H_CONV_PTRINT，同宽搬运——旧路径
         * eval_cast 默认分支 `int v=eval(n->e); return v;`）。F2I/I2F 仍回退。
         * F3-a-29 ARRAY-DECAY：数组源强转（数组名先退化为首地址，指针/整型目标）同样放行。 */
        Type *to=ast_node_ty(n);
        { Type *from=ast_node_ty(n->e);
          if((to&&type_kind(to)==TY_VOID)||(from&&type_kind(from)==TY_ARRAY&&to
             &&(type_kind(to)==TY_PTR||hir_int_target(to))
             &&type_kind(to)!=TY_BOOL&&type_kind(to)!=TY_TBOOL&&type_kind(to)!=TY_CHAR
             &&type_kind(to)!=TY_SCHAR&&type_kind(to)!=TY_UCHAR
             &&type_kind(to)!=TY_BITINT&&type_kind(to)!=TY_TINT2))
              return hir_expr_tree(n->e);
        }
        int ck=hir_conv_classify(ast_node_ty(n->e),to,H_CTX_CAST);
        if((to&&type_kind(to)==TY_TINT2)||(ck!=H_CONV_NONE&&ck!=H_CONV_EXT&&ck!=H_CONV_TRUNC&&ck!=H_CONV_TRUTH
           &&ck!=H_CONV_PTRINT&&ck!=H_CONV_I2F&&ck!=H_CONV_F2I))
            return 0;   /* W2.3：__tint2 3^20 窄化 HIR 未实现，整函数回退 */
        if(to&&type_kind(to)==TY_PTR){
            if(ck==H_CONV_NONE) return hir_expr_tree(n->e);
            if(ck==H_CONV_PTRINT) return hir_int_target(ast_node_ty(n->e))&&hir_expr_tree(n->e);
            return 0;
        }
        if(ck==H_CONV_PTRINT) return type_kind(ast_node_ty(n->e))==TY_PTR
                                     &&hir_int_target(to)&&hir_expr_tree(n->e);
        return (hir_int_target(to)
                ||(to&&type_is_float_t(to)&&(ck==H_CONV_NONE||ck==H_CONV_I2F)))
               &&hir_expr_tree(n->e);
    }
    if(n->k==N_VAR){
        { LocVar *lv=findloc(n->s);
          if(lv){
              /* F3-a-29 ARRAY-DECAY：局部数组名退化为首地址；W2.2-S15：static 局部在 hoist 全局区。 */
              if(lv->adt&&type_kind(lv->adt)==TY_ARRAY)
                  return lv->is_static
                         ? (lv->g&&type_base(lv->adt)&&(hir_arr_val_ok(type_base(lv->adt))
                            ||type_kind(type_base(lv->adt))==TY_STRUCT||type_kind(type_base(lv->adt))==TY_UNION))
                         : (lv->spilled&&!lv->is_vla&&type_base(lv->adt)&&(hir_arr_val_ok(type_base(lv->adt))
                            ||type_kind(type_base(lv->adt))==TY_STRUCT||type_kind(type_base(lv->adt))==TY_UNION));
              return lv->is_static
                     ? (lv->g&&!struct_of(lv->adt)&&hir_scalar_word(lv->adt)&&!type_is_volatile(lv->adt))
                     : (lv->adt&&hir_scalar_word(lv->adt));
          } }
        { Global *g=global_find(n->s);
          if(!g) return is_known_fn(n->s);   /* F3-a-15 GLOBAL-UNKNOWN：函数名作值 → 符号地址 */
          if(g->adt&&type_kind(g->adt)==TY_ARRAY) return 1;   /* F3-a-14 GLOBAL-ARRAY：全局数组名退化为首地址 */
          if(g->adt&&(type_kind(g->adt)==TY_STRUCT||type_kind(g->adt)==TY_UNION)) return 0;   /* 结构体/联合体按地址：本组暂不收值 */
          /* F3-a-21 TERNARY 顺带根修：全局标量按字标量口径（double / unsigned / short /
           * long long 等旧路径走浮点或符号性语义的形态不得进 IR；此前一律 return 1）。 */
          return g->adt&&hir_scalar_word(g->adt); }
    }
    if(n->k==N_ADDR){
        /* F3-a 第十二片：& 取地址。旧路径 addr_of 支持所有已落栈局部（N_ADDR 在 collect_decls
         * 会把目标赶落栈；寄存器里的变量 old path 直接报错）、全局对象、以及成员（&p->x / &g.x）。
         * 数组/聚合体按地址的求值不走这里（它们本来就不经 N_ADDR）。 */
        if(!n->e) return 0;
        if(n->e->k==N_VAR){
            LocVar *v=findloc(n->e->s);
            /* F3-a-24 AGG-ADDR：&局部聚合体（struct/union）也放行——旧路径 addr_of 的局部变量分支
             * 只发 addr_add_off(r,8,v->off)，H_FRAME 发射同形；数组仍回退（数组名值上下文走首地址
             * 退化，不经 N_ADDR）。 */
            if(v) return ((v->spilled&&!v->is_vla)||(v->is_static&&v->g))&&v->adt!=NULL;
            return global_find(n->e->s)!=NULL;
        }
        /* F3-a-31 ADDR-DEREF：&*p（对解引用取地址 = 指针值本身）。旧 addr_of 的 N_DEREF 分支：
         * `int a=eval(lv->e); return rwcopy(a);`（常驻寄存器要拷进临时）。 */
        if(n->e->k==N_DEREF&&n->e->e&&hir_expr_tree(n->e->e)) return 1;
        if(n->e->k==N_MEMBER){
            Node *m=n->e;
            Type *bt=ast_node_ty(m->l);
            TypeStruct *sd;
            int i;
            if(!m->arrow){
                Global *g;
                if(m->l->k!=N_VAR&&!(m->l->k==N_MEMBER&&hir_dot_chain_ok(m->l))) return 0;
                /* F3-a-26 ADDR-MEMBER-LOCAL：&局部结构体.成员——本地结构体落栈槽（H_FRAME 基址）。
                 * 全局结构体仍走 H_SYM。 */
                if(m->l->k==N_VAR){
                    { LocVar *lv=findloc(m->l->s);
                      if(lv){
                          if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)||!lv->spilled) return 0;
                      } else {
                          g=global_find(m->l->s);
                          if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return 0;
                      } }
                }
            } else {
                if(!hir_expr_tree(m->l)) return 0;
                if(bt) bt=type_base(bt);
            }
            if(!bt||(type_kind(bt)!=TY_STRUCT&&type_kind(bt)!=TY_UNION)||!type_struct_info(bt)) return 0;
            sd=type_struct_info(bt);
            for(i=0;i<sd->nfields;i++)
                if(sd->fields[i].name&&!strcmp(sd->fields[i].name,m->s)) return 1;
            return 0;
        }
        return (n->e->k==N_COMPOUND&&hir_compound_val_ok(n->e))
               ||(n->e->k==N_INDEX&&hir_index_addr_ok(n->e));   /* W2.2-S5：&arr[i]（元素字标量或聚合体） */
    }
    if(n->k==N_DEREF){
        Type *bt=ast_node_ty(n->e);
        Type *ty=bt?type_base(bt):NULL;
        if(!ty) return 0;
        /* F3-a-21 顺带根修：解引用目标须字标量（double / long long 等不接）；W2.2-S8 收数组（值=首地址）。 */
        if(!hir_arr_val_ok(ty)) return 0;
        return hir_expr_tree(n->e);
    }
    if(n->k==N_INDEX){
        /* F3-a-27 INDEX：运行期下标（局部/全局数组与指针基址）读写进双轨。
         * 元素须字标量；下标为非常负常量或可降级表达式；局部数组须已落栈且非 VLA。 */
        Type *bt=ast_node_ty(n->l);
        Type *et=bt?type_base(bt):NULL;
        if(!et||!hir_arr_val_ok(et)) return 0;
        if(!n->r) return 0;
        if(n->r->k==N_NUM){ if(n->numw<0) return 0; }
        else if(!hir_expr_tree(n->r)) return 0;
        if(n->l->k==N_VAR){
            LocVar *lv=findloc(n->l->s);
            if(lv){
                if(lv->adt&&type_kind(lv->adt)==TY_ARRAY)
                    return ((lv->spilled&&!lv->is_vla&&!lv->is_static)||(lv->is_static&&lv->g))
                           &&type_base(lv->adt)&&hir_arr_val_ok(type_base(lv->adt));
                return hir_expr_tree(n->l);
            }
            { Global *g=global_find(n->l->s);
              if(!g||!g->adt) return 0;
              if(type_kind(g->adt)==TY_ARRAY)
                  return type_base(g->adt)&&hir_arr_val_ok(type_base(g->adt));
              if(type_kind(g->adt)==TY_PTR) return hir_expr_tree(n->l);
              return 0; }
        }
        return hir_expr_tree(n->l);
    }
    if(n->k==N_MEMBER){
        Type *bt=ast_node_ty(n->l);
        if(!n->arrow){
            /* F3-a-32 MEMBER-DOT-LOCAL：点号基址是结构体对象（全局 H_SYM 或落栈局部/形参 H_FRAME）。
             * T0c-2 片 3：多级点号链（h.a.id）——基址本身是点号成员表达式时按取址语境判据递归。 */
            Global *g;
            if(n->l->k==N_MEMBER||n->l->k==N_CALL){ if(!hir_dot_chain_ok(n->l)) return 0; }
            else if(n->l->k==N_INDEX&&hir_index_addr_ok(n->l)){ /* W2.2-S6：arr[i].f 的基址 */ }
            else if(n->l->k!=N_VAR) return 0;
            else { LocVar *lv=findloc(n->l->s);
              if(lv){
                  if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)
                     ||(!lv->spilled&&!(lv->is_static&&lv->g))) return 0;
              } else {
                  g=global_find(n->l->s);
                  if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return 0;
              } }
        }
        if(n->arrow&&bt) bt=type_base(bt);     /* 只有箭头形态取被引用类型（点号基址就是结构体本身） */
        if(!bt||(type_kind(bt)!=TY_STRUCT&&type_kind(bt)!=TY_UNION)||!type_struct_info(bt)) return 0;
        { TypeStruct *sd=type_struct_info(bt); int i;
          for(i=0;i<sd->nfields;i++)
              if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s))
                  /* F3-a-21 顺带根修：成员读入值必须是字标量（double / long / 位域等回退）。 */
                  return sd->fields[i].type
                         &&(hir_arr_val_ok(sd->fields[i].type)||hirl_is_rec(sd->fields[i].type))
                         ?(n->arrow?hir_expr_tree(n->l):1):0;   /* 点号：基址取地址，不再按值校验 */
        }
        return 0;
    }
    if(n->k==N_UN){
        if(!n->s) return 0;
        if((strcmp(n->s,"-")&&strcmp(n->s,"!")&&strcmp(n->s,"~"))
           ||(strcmp(n->s,"-")&&type_is_float_t(ast_node_ty(n->e)))) return 0;
        return hir_expr_tree(n->e);
    }
    if(n->k==N_SIZEOF){
        /* F3-a-25 SIZEOF：编译期折叠的 sizeof 按旧 eval_leaf 公式定值（类型形态取 cx->fty、
         * 串取 slen、其余取 expr_type_adt 的 type_size）；VLA/VMT 运行期步长形态仍回退。 */
        if(!n->s&&n->e){
            Node *e=n->e; LocVar *v=NULL; int vdepth=-1;
            if(e->k==N_VAR){ v=findloc(e->s); if(v&&v->is_vla) return 0; }
            else if(e->k==N_INDEX||e->k==N_DEREF){
                vmt_index_depth(e->k==N_INDEX?e->l:e->e,&v,&vdepth);
                if(rt_stride_off(v,vdepth)>=0) return 0;
            }
        }
        return 1;
    }
    if(n->k==N_IF){
        /* F3-a-21 TERNARY：值语境三目 cond ? a : b。条件走 hr_brfalse（同 if 口径）；两臂与结果都须是
         * 字标量；浮点/复数臂被臂谓词拒。W2.2-S2：条件位的无符号比较放行——hr_brfalse / hr_brtrue
         * 按操作数类型选 SLTU / SLT（镜像 gen_brfalse），原先那条「任一操作数无符号即回退」是过期判据。 */
        Type *rt;
        if(!n->cond||!n->then||!n->els) return 0;
        rt=ast_node_ty(n);
        if(!rt||!hir_scalar_word(rt)||type_is_float_t(rt)) return 0;
        return hir_expr_tree(n->cond)&&hir_expr_tree(n->then)&&hir_expr_tree(n->els);
    }
    if(n->k!=N_BIN||!n->s)
        return (n->k==N_COMPOUND&&hir_compound_val_ok(n))
               ||(n->k==N_VAARG&&hir_vaarg_ok(n->cx?n->cx->fty:NULL,
                                              n->e&&n->e->k==N_VAR?n->e->s:NULL));
    {
        const char *op=n->s;
        int arith = !strcmp(op,"+")||!strcmp(op,"-")||!strcmp(op,"*")
                 || !strcmp(op,"/")||!strcmp(op,"%");
        int cmp = hir_cmp_op(op)>=0;
        int logic = !strcmp(op,"&&")||!strcmp(op,"||");
        int bit = !strcmp(op,"&")||!strcmp(op,"|")||!strcmp(op,"^")
               || !strcmp(op,"<<")||!strcmp(op,">>");
        Type *lt=ast_node_ty(n->l), *rt=ast_node_ty(n->r);
        int lf=lt&&type_is_float_t(lt), rf=rt&&type_is_float_t(rt);
        /* S18：浮点数据面只接四则 (+ - * /) 与六比较；混合只接标量整数（I2F），
         * 其他一侧（指针/聚合/void）拒绝，不静默错编。 */
        if((!arith&&!cmp&&!logic&&!bit)
           ||((lf||rf)&&(!(arith||cmp)||(arith&&!strcmp(op,"%"))
              ||(lf&&!rf&&!(rt&&hir_int_target(rt)))
              ||(rf&&!lf&&!(lt&&hir_int_target(lt)))))) return 0;
        if(logic){
            /* F3-a 第十六片 SMALL-1：&& / || 短路。旧路径 eval_bin 的整数侧发射
             * （SLTU 真值 + 分支 + 落 0/1）逐条镜像；浮点真值（emit_ftruth）与复数
             * 本片不接，仍回退。 */
            if(float_truth_ok(NULL,ast_node_ty(n->l),NULL)
               ||float_truth_ok(NULL,ast_node_ty(n->r),NULL)) return 0;
        }
        if(!strcmp(op,"*")){
            int l=n->l&&n->l->k==N_NUM, r=n->r&&n->r->k==N_NUM;
            if(l!=r && !lf && !rf){
                /* F3-a 第九片：一侧字面量的乘法。旧路径对「小常量」走乘法强度削减
                 * （eval_bin 的 mul_chain_cost<=12 分支：mul_const_into 加法链 + 取负 +
                 * 落 TPOOL[d0]），IR 的 H_BIN 发射逐条镜像。不满足削减条件的（0/±1、
                 * 超 12 条链、不落 long long、另一侧也是字面量）旧路径走通用 MUL——
                 * 本片只在削减成立时放行，其余仍回退。 */
                Node *nm = l? n->l : n->r;
                /* DEF-HIR-STALE-01（④）：撤 0/±1、双字面量、cost>12 三道设计性回退——
                 * 乘法链 cost≤12 的削减在 H_BIN 发射里与旧路径同判据选路，其余形态两列
                 * 都走通用 MUL（arith_div 同族机制）；num_fits_ll 保留防 (long long)
                 * 截断误触削减（旧路径同守卫）。 */
                if(!nm||!num_fits_ll(nm)) return 0;
            }
        }
        if(!strcmp(op,"+")||!strcmp(op,"-")){
            /* 指针/数组参与加减：T0c-2 片 2b 起收「恰一侧指针的 ±」与「ptr-ptr 的 -」
             * （发射器三分支镜像 eval_bin）；其余组合仍拒——不静默错编。 */
            { int lp=hir_ptr_arith(ast_node_ty(n->l)), rp=hir_ptr_arith(ast_node_ty(n->r));
              if(lp&&rp){ if(strcmp(op,"-")) return 0; }
              else if(lp!=rp){ ; }
              else { ; } }
        }
    }
    return hir_expr_tree(n->l)&&hir_expr_tree(n->r);
}

/* 返回表达式：普通表达式树，或顶层单次调用（调用嵌进二元/一元的形态留下一批）。 */
/* RFC-M4-04 boundary: C AST return 表达式准入：读 N_RETURN 子表达式；保留 AST 边界。 */
static int hir_ret_expr_ok(Node *e){
    if(!e) return 0;
    if(e->k==N_CALL) return hir_call_fast_ok(e);
    /* 聚合体 ABI 批 A：return 聚合局部（值语境=首地址，H_LOCAL 聚合槽已带） */
    if(e->k==N_VAR){ LocVar *v=findloc(e->s);
        if(v&&v->adt&&hirl_is_rec(v->adt)&&v->spilled&&!v->is_vla&&!v->is_static) return 1; }
    return hir_expr_tree(e);
}

/* F3-a 第三片：通用标量语句树。收无调用体里的多语句块、int 局部声明、
 * 赋值/表达式语句、if 与循环；for / switch / 聚合体 / VLA 仍回退。
 * 叶子表达式判定沿用 hir_expr_tree（无调用）与 hir_call_fast_ok（顶层调用）。 */
/* RFC-M4-04 boundary:前置原型（AST→HIR 降低入口） */
static HirNode *hr_lower(Node *n, HirCtx *hc);
static int hr_sw_walk(HirNode *s, int phase, int cv, char **cl, int k, int cbase, const char *deflbl, int *hasdef);

/* RFC-M4-04 boundary: C AST 名字扫描：在表达式子树查 N_VAR/N_CALL 名；边界扫描。 */
static int hir_expr_mentions(Node *e, const char *name){
    if(!e) return 0;
    if(e->k==N_NUM||e->k==N_STR||e->k==N_SIZEOF) return 0;
    if(e->k==N_VAR) return e->s&&!strcmp(e->s,name);
    if(e->k==N_BIN||e->k==N_ASSIGN)
        return hir_expr_mentions(e->l,name)||hir_expr_mentions(e->r,name);
    if(e->k==N_UN||e->k==N_DEREF||e->k==N_ADDR||e->k==N_CAST)
        return hir_expr_mentions(e->e,name);
    if(e->k==N_INDEX)
        return hir_expr_mentions(e->l,name)||hir_expr_mentions(e->r,name);
    if(e->k==N_MEMBER) return hir_expr_mentions(e->l,name);
    if(e->k==N_CALL){
        int i;
        if(!e->cx) return 1;
        for(i=0;i<e->cx->nargs;i++) if(hir_expr_mentions(e->cx->args[i],name)) return 1;
        return 0;
    }
    if(e->els) return hir_expr_mentions(e->els,name);
    return 1;                                  /* 不认识的形态保守算「提到」 */
}

/* 赋值语句：左值必须是普通 int 局部；右值不得提到左值（避开 eval_store 的
 * x=x±y / x=x*k 目标驱动捷径），且只能是字面量、无调用表达式树或顶层快调用。 */
/* x = x / x = x ± 小常量 / x = x ± y：旧 eval_store 的目标驱动捷径形态。 */
/* RFC-M4-04 boundary: C AST 自更新右值准入：识别自更新 RHS 形态；边界判据。 */
static int hir_self_update_ok(Node *rhs, const char *name){
    if(!rhs) return 0;
    if(rhs->k==N_VAR) return rhs->s&&!strcmp(rhs->s,name);
    if(rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&rhs->l->s&&!strcmp(rhs->l->s,name)
       &&(!strcmp(rhs->s,"+")||!strcmp(rhs->s,"-"))){
        if(rhs->r&&rhs->r->k==N_NUM){
            /* DEF-HIR-BIGADD-01（③）：去 |c|≤1093 界——发射器对越界常量走「常量池装载 +
             * 就地 ADD/SUB」（与旧路径 x=x op y 同形），任意 leaf-ok 常量两轨逐字节相同。 */
            if(!hir_leaf_ok(rhs->r)) return 0;
            return 1;
        }
        if(rhs->r&&hir_expr_mentions(rhs->r,name)) return 0;
        return rhs->r&&hir_expr_tree(rhs->r);
    }
    /* DEF-HIR-STALE-01（④，2026-12-18）：x *= / /= / %= 放行——旧路径目标驱动只对 + - 与
     * 乘法链（cost≤12），其余走通用 eval_bin；IR 侧乘法链的 cost 条件在 H_BIN 发射里与
     * 旧路径同判据选路、通用 MUL/DIV/REM 已镜像（arith_div/arith_mod/mul_lit_* 锁在案）。
     * num_fits_ll 保留：>2^63 的乘数在两侧 (long long) 截断同形，但削减不成立走通用——
     * 保守起见不进 HIR。 */
    if(rhs->k==N_BIN&&rhs->l&&rhs->l->k==N_VAR&&rhs->l->s&&!strcmp(rhs->l->s,name)
       &&(!strcmp(rhs->s,"*")||!strcmp(rhs->s,"/")||!strcmp(rhs->s,"%"))){
        if(rhs->r&&rhs->r->k==N_NUM) return hir_leaf_ok(rhs->r);
        if(rhs->r&&hir_expr_mentions(rhs->r,name)) return 0;
        return rhs->r&&hir_expr_tree(rhs->r);
    }
    return 0;
}

/* ABI-1a：聚合体整块拷贝右值——局部/形参落栈的 struct/union 局部，类型与左值兼容。
 * 旧路径 eval_store 的 type_is_rec_t 分支取 addr_of(n->r)（局部聚合体=帧槽地址）。 */
/* RFC-M4-04 boundary: C AST 聚合拷贝右值准入：按 N_ASSIGN/N_INIT 的 Node 形态判定；保留 AST 边界。 */
static int hir_agg_copy_rhs_ok(Node *rhs, Type *dstty){
    LocVar *rv;
    if(!rhs||!type_is_rec_t(dstty)) return 0;
    if(rhs->k==N_CALL){
        /* 聚合体 ABI 批 C 改形（M3 侧同步，2026-12-19）：返回聚合体的调用作拷贝右值
         * `r = call` → H_S_COPY(H_FRAME(dst), CALL)——sret 暂存由 hir_sret_buf_walk
         * 配槽，发射序与 legacy 两步（目标地址先入临时、调用自带 CSAVE 暂存、
         * copy_words 进目标）逐字节相同（cpp_ir_dual「按值返回类类型」钉住）。 */
        Type *rt=call_ret_adt(rhs);
        /* DEF-HIR-ADMIT-EARLYRET-01：实参也要过调用判据，否则放行了也降不下去。 */
        return rt&&type_is_rec_t(rt)&&type_compatible(dstty,rt)&&hir_call_fast_ok(rhs);
    }
    if(rhs->k==N_DEREF||rhs->k==N_INDEX){
        Type *rt=ast_node_ty(rhs);
        if(!rt||!type_is_rec_t(rt)||!type_compatible(dstty,rt)||type_is_volatile(rt)) return 0;
        if(rhs->k==N_DEREF) return rhs->e!=NULL&&hir_expr_tree(rhs->e);
        return hir_index_addr_ok(rhs);
    }
    if(rhs->k!=N_VAR||!rhs->s) return 0;
    rv=findloc(rhs->s);
    if(!rv||rv->is_static||rv->is_vla||!rv->adt||!rv->spilled) return 0;
    if(!type_is_rec_t(rv->adt)||type_is_volatile(rv->adt)) return 0;
    return type_compatible(dstty,rv->adt);
}

/* RFC-M4-04 boundary: C AST 赋值语句准入：读 N_ASSIGN 目标/右侧形状；保留 AST 边界。 */
static int hir_assign_stmt_ok(Node *as){
    LocVar *v;
    if(!as||as->k!=N_ASSIGN||!as->l||!as->r
       ||type_is_float_t(ast_node_ty(as->l))||type_is_float_t(ast_node_ty(as->r))) return 0;
    if(as->l->k==N_MEMBER){
        /* F3-a 第七片：成员左值（p->x / g.x）。类型必须是 int 标量（char/bool 归 CHAR-BOOL 片）；
         * 右值不得提到基址变量——旧路径的复合赋值（p->x = p->x + 1）有专门通道（地址只求一次），
         * 本片不复制那条通道，遇到即回退。 */
        Type *mt=ast_node_ty(as->l);
        if(!mt||(!hir_scalar_word(mt)&&!type_is_rec_t(mt))) return 0;
        if(as->l->arrow){
            if(!hir_expr_tree(as->l->l)) return 0;              /* 基址表达式要能降级 */
        } else if(as->l->l->k==N_MEMBER){
            /* T0c-2 片 3：多级点号链的成员赋值（h.a.id = v）——基址按取址语境判据递归。 */
            if(!hir_dot_chain_ok(as->l->l)) return 0;
        } else if(as->l->l->k==N_INDEX&&hir_index_addr_ok(as->l->l)){
            /* W2.2-S6：arr[i].f = v 的基址 —— 下标元素（结构体）取址判据 */
        } else {
            Global *g;
            if(as->l->l->k!=N_VAR) return 0;
            /* F3-a-32 MEMBER-DOT-LOCAL：局部/形参结构体成员左值（落栈 H_FRAME 基址）。 */
            { LocVar *lv=findloc(as->l->l->s);
              if(lv){
                  if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)||!lv->spilled) return 0;
              } else {
                  g=global_find(as->l->l->s);
                  if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return 0;
              } }
        }
        /* DEF-HIR-ASSIGN-HOLE-01（① 判据洞，2026-12-18）：复合赋值排除**不做基址限制**——旧路径
         * eval_store 的「地址只求一次」通道对任何非 N_VAR 左值触发（n->r->l==lv && lv->k!=N_VAR），
         * 链式成员（p->next->v += 1）与调用基址（getp()->v += 5）此前判走 HIR 却字节不同
         * （X1-T0b-2 审计与本子批探针实测：1351/1355、1089/1109）。与 DEREF/INDEX 两支的
         * 无条件排除同口径；显式自赋值（rhs 左因子是独立解析的节点，指针不等）不受影响。 */
        if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;   /* W2.2-S9：复合赋值走 __cmpd 地址一次通道（须有槽） */
        if(!type_is_rec_t(mt)&&as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(!type_is_rec_t(mt)&&as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return type_is_rec_t(mt)?hir_agg_copy_rhs_ok(as->r,mt):hir_expr_tree(as->r);
    }
    if(as->l->k==N_DEREF){
        /* F3-a-22 DEREF-WRITE：解引用左值 `*p = v`（显式形态两次求指针值，镜像 eval_store 的
         * N_DEREF 分支：先求 RHS，再求地址、存）；复合赋值（解析期展开成 N_BIN 且左因子与左值
         * 同一节点，`*p += 1`）走旧路径「地址只求一次」帧槽通道，同 SMALL-2 口径仍回退。
         * ABI-1a：解引用聚合体左值 = 局部聚合体右值走整块拷贝（H_S_COPY）。 */
        Type *lt=ast_node_ty(as->l);
        if(!lt) return 0;
        if(type_is_rec_t(lt)){
            if(!as->l->e||!hir_expr_tree(as->l->e)) return 0;
            if(as->r->k==N_BIN&&as->r->l==as->l) return 0;
            return hir_agg_copy_rhs_ok(as->r,lt);
        }
        if(!hir_scalar_word(lt)) return 0;
        if(!as->l->e||!hir_expr_tree(as->l->e)) return 0;
        if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;   /* W2.2-S9：复合赋值走 __cmpd 地址一次通道（须有槽） */
        if(as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return hir_expr_tree(as->r);
    }
    if(as->l->k==N_INDEX){
        /* F3-a-27 INDEX：下标左值显式赋值 `d[i] = v`（局部/全局数组与指针基址；显式两次求址，
         * 镜像 eval_store 的 N_INDEX 分支：先求 RHS，再 addr_of 求下标地址、store_mem）；
         * 复合赋值（解析期展开成 N_BIN 且左因子与左值同一节点，`p[i] += 1`）走旧路径
         * 「地址只求一次」帧槽通道，同 SMALL-2 口径仍回退。 */
        Type *lt=ast_node_ty(as->l);
        if(!lt||(!hir_scalar_word(lt)&&!type_is_rec_t(lt))) return 0;
        if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;   /* W2.2-S9：复合赋值走 __cmpd 地址一次通道（须有槽） */
        if(!(type_is_rec_t(lt)?hir_index_addr_ok(as->l):hir_expr_tree(as->l))) return 0;
        if(!type_is_rec_t(lt)&&as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(!type_is_rec_t(lt)&&as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return type_is_rec_t(lt)?hir_agg_copy_rhs_ok(as->r,lt):hir_expr_tree(as->r);
    }
    if(as->l->k!=N_VAR) return 0;
    v=findloc(as->l->s);
    if(!v||v->is_static){
        /* F3-a 第八片：全局标量/指针左值（g = v）。旧路径走 store_glob（无快路径）：
         * 先求右值，再 ADDI SCRATCH, ZERO, g 后 store_mem——IR 侧逐条镜像。
         * W2.2-S15：函数内 static 局部 = 全局区存储，同一条 store_glob 路径。 */
        Global *g=v?(v->is_static?v->g:NULL):global_find(as->l->s);
        if(!g||!g->adt) return 0;
        if(!hir_scalar_word(g->adt)||type_is_volatile(g->adt)) return 0;
        if(as->r->k==N_NUM) return hir_leaf_ok(as->r);
        if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);
        return hir_expr_tree(as->r);
    }
    if(v->is_vla||!v->adt) return 0;
    if(type_is_rec_t(v->adt)){
        if(!v->spilled||type_is_volatile(v->adt)) return 0;
        return hir_agg_copy_rhs_ok(as->r,v->adt);
    }
    if(!hir_scalar_word(v->adt)) return 0;
    if(hir_expr_mentions(as->r,as->l->s)&&!hir_self_update_ok(as->r,as->l->s)){
        /* DEF-HIR-STALE-01（④）：提到左值但非捷径形态（x = f(x)、x = -x、x = y + x……）
         * 旧路径走通用存储（x=g(); 的调用发射与通用 BIN 已镜像）——按一般表达式判据放行。 */
        if(!hir_expr_tree(as->r)) return 0;
    }
    if(as->r->k==N_NUM) return hir_leaf_ok(as->r);
    if(as->r->k==N_CALL) return hir_call_fast_ok(as->r);
    return hir_expr_tree(as->r);
}

/* W2.2-S17 初始化列表准入校验：只收 init 引擎能按 legacy 字节序列镜像的形态
 *（排除浮点/复数初始值、聚合体整体源的受限形态等）；未通过则回落旧路径。 */
/* RFC-M4-04 boundary: C AST 初始化列表准入：读 N_INITLIST 及其项；按类型/节点形状判定，保留 AST 边界。 */
static int hir_init_list_ok(Type *adt, Node *ini){
    int n0, n, i, ok=1;
    if(!adt||type_is_volatile(adt)||type_is_float_t(adt)) return 0;
    n0=init_list_expand(adt,0,ini); n=SYM.NISTEP;
    SYM.ICONSUME_DEPTH++;
    for(i=n0;i<n&&ok;i++){
        InitStep st=SYM.ISTEPS[i];
        if(!st.adt||!st.item||type_is_float_t(st.adt)){ ok=0; break; }
        if(st.item->k==N_STR){
            if(type_kind(st.adt)==TY_ARRAY&&is_char_array_t(st.adt)) continue;
            if(type_kind(st.adt)==TY_PTR) continue;
            ok=0; break;    /* W2.3：串→标量/非指针叶子回退旧路径，让 init_str_check 报诊断 */
        }
        { Type *it=ast_node_ty(st.item);
          if(it&&type_is_float_t(it)&&type_kind(st.adt)!=TY_BOOL){ ok=0; break; }
        }
        if(struct_of(st.adt)&&init_item_whole(st.item,st.adt)){
            if(st.item->k==N_CALL){ if(!hir_call_fast_ok(st.item)){ ok=0; break; } continue; }
            if(st.item->k==N_VAR){
                LocVar *rv=findloc(st.item->s);
                if(!rv||!rv->adt||!rv->spilled||rv->is_static||rv->is_vla
                   ||!type_is_rec_t(rv->adt)||!type_compatible(st.adt,rv->adt)){ ok=0; break; }
                continue;
            }
            if(st.item->k==N_COMPOUND){
                if(!hir_compound_val_ok(st.item)||!type_compatible(st.adt,ast_node_ty(st.item))){ ok=0; break; }
                continue;
            }
            ok=0; break;
        }
        if(!hir_expr_tree(st.item)){ ok=0; break; }
    }
    SYM.ICONSUME_DEPTH--;
    return ok;
}

/* RFC-M4-04 boundary: C AST 声明语句准入：读 N_DECL/dx->dinit 项；边界。 */
static int hir_decl_stmt_ok(Node *d){
    int i;
    if(!d||d->k!=N_DECL||!d->dx) return 0;
    for(i=0;i<d->dx->ndecls;i++){
        LocVar *v=findloc(d->dx->dnames[i]);
        Node *ini=d->dx->dinit?d->dx->dinit[i]:NULL;
        if(!v||v->is_vla||!v->adt||(v->is_static&&(!v->g||ini))) return 0;
        if(v->is_static) continue;   /* W2.2-S15/S20：hoist 后的 static 声明无运行期初值（全局区初始化）；聚合体 static 已由 hoist 接管 */
        if(!ini){
            /* F3-a-24 AGG-ADDR / F3-a-27 INDEX：无初值的局部聚合体 / 数组声明只占栈槽、不发码
             * （旧路径 gen_stmt N_DECL 的 `if(!dinit) continue`），与字标量无初值声明同样可进 IR。 */
            if(type_is_volatile(v->adt)&&type_kind(v->adt)==TY_ARRAY) return 0;
            if(!hir_scalar_word(v->adt)&&!struct_of(v->adt)&&type_kind(v->adt)!=TY_ARRAY
               &&!is_va_list_t(v->adt)) return 0;
            continue;
        }
        if(type_is_volatile(v->adt)&&!hir_scalar_word(v->adt)) return 0;
        if(ini->k==N_INITLIST&&v->spilled&&hir_init_list_ok(v->adt,ini)) continue;   /* W2.2-S17：本地数组/聚合体初始化（下路 init 引擎） */
        if(ini->k==N_COMPOUND&&v->spilled&&struct_of(v->adt)
           &&hir_compound_val_ok(ini)&&type_compatible(v->adt,ast_node_ty(ini))) continue;   /* S22：聚合体复合字面量初值 */
        /* 聚合体 ABI 批 B：带初值的聚合声明——初值须是聚合值源（快调用 / 落栈聚合局部）；
           标量口径不变。 */
        if(struct_of(v->adt)){
            /* DEF-HIR-ADMIT-EARLYRET-01（2026-12-20）：这个声明符合格只说明它自己，
             * 后面的声明符继续查（此前在这里 return 整条声明的结论）。 */
            if(ini->k==N_CALL){ if(!hir_call_fast_ok(ini)) return 0; }
            else if(ini->k==N_VAR){ LocVar *sv=findloc(ini->s);
                if(!(sv&&sv->adt&&hirl_is_rec(sv->adt)&&sv->spilled)) return 0; }
            else if(v->spilled&&(ini->k==N_DEREF||ini->k==N_INDEX)){
                Type *it=ast_node_ty(ini);
                if(!it||!type_is_rec_t(it)||!type_compatible(v->adt,it)||type_is_volatile(it)) return 0;
                if(ini->k==N_DEREF){ if(!ini->e||!hir_expr_tree(ini->e)) return 0; }
                else if(!hir_index_addr_ok(ini)) return 0;
            }
            else if(v->spilled&&ini->k==N_IF){
                Type *it=ast_node_ty(ini);
                if(!it||!type_is_rec_t(it)||!type_compatible(v->adt,it)||type_is_volatile(it)) return 0;
                if(!ini->cond||!ini->then||!ini->els) return 0;
                if(float_truth_ok(NULL,ast_node_ty(ini->cond),NULL)) return 0;
                if(!hir_expr_tree(ini->cond)) return 0;
                if(!hir_agg_copy_rhs_ok(ini->then,it)||!hir_agg_copy_rhs_ok(ini->els,it)) return 0;
            }
            else return 0;
            continue;
        }
        if((!hir_scalar_word(v->adt)
           &&!(type_kind(v->adt)==TY_ARRAY&&ini->k==N_STR&&is_char_array_t(v->adt)))
           ||(ini->k==N_STR&&type_kind(v->adt)!=TY_PTR&&type_kind(v->adt)!=TY_ARRAY)) return 0;   /* W2.3：串叶子非法目标回退旧路径报诊断 */
        if(ini->k==N_NUM){ if(!hir_leaf_ok(ini)) return 0; continue; }
        if(!hir_expr_tree(ini)) return 0;
    }
    return 1;
}

/* F3-a 第十八片 SMALL-3：语句位置的 ++/--（整型局部/成员/全局；值位置与指针 ++ 仍回退）。
 * 旧路径 eval_store 的 N_PREINC/N_POSTINC 有专用发射序列（表达式值丢弃但仍发旧值拷贝），
 * IR 侧经 H_S_EVAL 的 sub（1=前置 / 2=后置）与 u.slot（±1 步长）标记，发射逐字节镜像。 */
/* RFC-M4-03：++/-- 左值判据（语句位置与值位置共用——INT/CHAR/PTR 的局部/全局/成员；
 * volatile 拒；_Bool 拒=真依赖）。 */
/* RFC-M4-04 boundary: C AST 非变量左值 ++/-- 准入：读 N_DEREF/N_INDEX 形态；边界判据。 */
static int hir_incdec_mem_ok(Node *lv){
    Type *t;
    if(lv->k==N_DEREF){
        t=ast_node_ty(lv);
        if(!t||type_is_volatile(t)) return 0;
        if(!(type_kind(t)==TY_INT||type_kind(t)==TY_CHAR||type_kind(t)==TY_PTR||hir_lint_t(t))) return 0;
        return lv->e&&hir_expr_tree(lv->e);
    }
    if(lv->k==N_INDEX){
        t=ast_node_ty(lv);
        if(!t||type_is_volatile(t)) return 0;
        if(!(type_kind(t)==TY_INT||type_kind(t)==TY_CHAR||type_kind(t)==TY_PTR||hir_lint_t(t))) return 0;
        return hir_index_addr_ok(lv);
    }
    return 0;
}
/* RFC-M4-04 boundary: C AST ++/-- 左值准入：读 N_VAR/N_MEMBER/N_DEREF 左值形态；边界。 */
static int hir_incdec_lv_ok(Node *lv){
    if(!lv) return 0;
    if(lv->k==N_VAR){
        LocVar *v=findloc(lv->s);
        if(v){
            if(v->is_static){
                if(!v->g) return 0;
                return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR
                        ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt)) && !type_is_volatile(v->adt);
            }
            if(v->is_vla||!v->adt) return 0;
            /* DEF-HIR-STALE-01（④）：char 局部放行（LB/SB 窄化按槽类型，审计 5 变体
             * 含回绕实测同形）；_Bool 自增是真依赖（++b; b++ 字节不同）仍拒。
             * T0c-2 片 2a：指针局部放行——H_S_EVAL 发射器的 inc 镜像 inc_step_add
             * （pointee 缩放 ×元素大小），红锁 ptr_inc_stmt* 实测裁决。
             * W2.2-S1：其余 8-tryte 整型放行（局部 / 全局 / 成员；_Bool 仍拒）。 */
            return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR
                    ||type_kind(v->adt)==TY_PTR||type_kind(v->adt)==TY_BOOL||hir_lint_t(v->adt)) && !type_is_volatile(v->adt);
        }
        { Global *g=global_find(lv->s);
          if(!g||!g->adt) return 0;
          return (type_kind(g->adt)==TY_INT||type_kind(g->adt)==TY_PTR||hir_lint_t(g->adt))
                 && !type_is_volatile(g->adt); }
    }
    if(lv->k==N_MEMBER){
        Type *mt=ast_node_ty(lv);
        if(!mt||!(type_kind(mt)==TY_INT||hir_lint_t(mt))||type_is_volatile(mt)) return 0;
        if(lv->arrow){ if(!hir_expr_tree(lv->l)) return 0; }
        else {
            /* DEF-HIR-STALE-01（④）：局部结构体基址放行（H_FRAME 同形——addr_of 的
             * 局部结构体分支已镜像；全局基址口径不变）。 */
            if(lv->l->k!=N_VAR&&!(lv->l->k==N_MEMBER&&hir_dot_chain_ok(lv->l))) return 0;
            if(lv->l->k==N_VAR){
                { LocVar *b=findloc(lv->l->s);
                  if(b){ if(!b->adt||type_kind(b->adt)!=TY_STRUCT||!b->spilled) return 0; }
                  else { Global *g=global_find(lv->l->s);
                         if(!g||!g->adt||type_kind(g->adt)!=TY_STRUCT) return 0; } }
            }
        }
        return 1;
    }
    return hir_incdec_mem_ok(lv);
}

/* RFC-M4-04 boundary: C AST ++/-- 语句准入：按 N_PREINC/N_POSTINC 节点判；边界。 */
static int hir_incdec_stmt_ok(Node *e){
    if(!e||(e->k!=N_PREINC&&e->k!=N_POSTINC)||!e->e) return 0;
    return hir_incdec_lv_ok(e->e);
}

/* test66 小批（值位置复合赋值）的左值面：局部/全局 int·char·指针、解引用
 * （指针表达式可降级，cv3 的地址只求一次通道）；volatile 拒。成员/落栈之外的
 * 形态不在本批（honest scope，x1-m4-03-recon.md §九）。
 * W2.2-S1：局部 / 全局的其余 8-tryte 整型放行（hir_lint_t）。 */
/* RFC-M4-04 boundary: C AST 复合赋值左值准入：读 N_ASSIGN 形态；边界。 */
static int hir_compound_lv_ok(Node *lv){
    if(!lv) return 0;
    if(lv->k==N_VAR){
        LocVar *v=findloc(lv->s);
        if(v){
            if(v->is_static||v->is_vla||!v->adt) return 0;
            return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR
                    ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt))&&!type_is_volatile(v->adt);
        }
        { Global *g=global_find(lv->s);
          if(!g||!g->adt) return 0;
          return (type_kind(g->adt)==TY_INT||type_kind(g->adt)==TY_PTR||hir_lint_t(g->adt))
                 &&!type_is_volatile(g->adt); }
    }
    if(lv->k==N_DEREF){
        /* cv3：解引用左值——指针表达式可降级（__cmpd 槽由 collect_decls 同判据分配） */
        return lv->e&&hir_expr_tree(lv->e);
    }
    return 0;
}

/* RFC-M4-04 boundary:前置原型（C AST 表达式树准入） */
static int hir_expr_tree(Node *n);   /* 前置 */

/* test66 小批：值位置复合赋值判据——解析器把 a+=b 无条件解糖成 a = a+b 且左值节点
 * 共享指针（parse_assign 的 x->l=l 复用），故形态 = 自引用普通赋值（n->r->l == n->l
 * 指针恒等，覆盖 var 与 deref 两侧）；*= / /= / %= 值位置不在本批（honest scope）。 */
/* W2.2-S9：值位置普通赋值（`(d[i] = s[i])`、链式 `a = b = 0`）的准入——左值面与语句赋值同口径
 * （局部/全局标量、解引用、下标、成员；volatile/static/VLA/聚合体拒），右值走一般表达式树。 */
/* RFC-M4-04 boundary: C AST 值位置赋值准入：N_ASSIGN 目标/右值形态；边界。 */
static int hir_assign_val_ok(Node *as){
    Type *lt;
    if(!as||as->k!=N_ASSIGN||!as->l||!as->r
       ||type_is_float_t(ast_node_ty(as->l))||type_is_float_t(ast_node_ty(as->r))) return 0;
    if(as->l->k==N_MEMBER){
        Type *mt=ast_node_ty(as->l);
        if(!mt||!hir_scalar_word(mt)) return 0;
        if(as->l->arrow){ if(!hir_expr_tree(as->l->l)) return 0; }
        else if(as->l->l->k==N_MEMBER){
            if(!hir_dot_chain_ok(as->l->l)) return 0;
        } else if(as->l->l->k==N_INDEX&&hir_index_addr_ok(as->l->l)){ }
        else {
            Global *g;
            if(as->l->l->k!=N_VAR) return 0;
            { LocVar *lv=findloc(as->l->l->s);
              if(lv){
                  if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)||!lv->spilled) return 0;
              } else {
                  g=global_find(as->l->l->s);
                  if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return 0;
              } }
        }
        return hir_expr_tree(as->r);
    }
    if(as->l->k==N_DEREF){
        lt=ast_node_ty(as->l);
        if(!lt||!hir_scalar_word(lt)) return 0;
        if(!as->l->e||!hir_expr_tree(as->l->e)) return 0;
        return hir_expr_tree(as->r);
    }
    if(as->l->k==N_INDEX){
        lt=ast_node_ty(as->l);
        if(!lt||!hir_scalar_word(lt)) return 0;
        if(!hir_expr_tree(as->l)) return 0;
        return hir_expr_tree(as->r);
    }
    if(as->l->k!=N_VAR) return 0;
    { LocVar *v=findloc(as->l->s);
      if(v){
          if(v->is_static||v->is_vla||!v->adt) return 0;
          if(!hir_scalar_word(v->adt)||type_is_volatile(v->adt)) return 0;
          return hir_expr_tree(as->r);
      } }
    { Global *g=global_find(as->l->s);
      if(!g||!g->adt) return 0;
      if(!hir_scalar_word(g->adt)||type_is_volatile(g->adt)) return 0;
      return hir_expr_tree(as->r); }
}
/* RFC-M4-04 boundary: C AST 值位置复合赋值准入：N_ASSIGN 形态；边界。 */
static int hir_compound_val_ok(Node *e){
    /* S22：复合字面量准入（C99/C11 6.5.2.5）——值位置与 init 列表共用；浮点/复数/volatile 不纳入本片。 */
    if(e&&e->k==N_COMPOUND){
        Type *t=ast_node_ty(e);
        if(!t||type_is_float_t(t)||type_is_volatile(t)) return 0;
        if(!struct_of(t)&&type_kind(t)!=TY_ARRAY){
            if(!e->e||scalar_init_item(e->e)==NULL||scalar_init_item(e->e)->k==N_INITLIST) return 1;
            { Node cv; memset(&cv,0,sizeof cv); cv.k=N_CAST; cv.s=e->s; cv.e=scalar_init_item(e->e); cv.ty=t;
              return hir_expr_tree(&cv); }
        }
        if(!e->e||e->e->k!=N_INITLIST) return 0;
        return hir_init_list_ok(t,e->e);
    }
    if(!e||e->k!=N_ASSIGN||!e->l||!e->r) return 0;
    if(e->r->k!=N_BIN||e->r->l!=e->l) return hir_assign_val_ok(e);   /* W2.2-S9：值位置普通赋值 */
    if(strcmp(e->r->s,"+")&&strcmp(e->r->s,"-")) return 0;
    if(!hir_compound_lv_ok(e->l)) return 0;
    return hir_expr_tree(e->r->r);
}

/* RFC-M4-03：值位置 ++/-- 判据——左值面与语句位置同一套；进 hir_expr_tree 后
 * decl-init/赋值右值/调用实参/条件位的接点全部自动生效。 */
/* RFC-M4-04 boundary: C AST 值位置 ++/-- 准入：读 N_PREINC/N_POSTINC；边界。 */
static int hir_incdec_val_ok(Node *e){
    if(!e||(e->k!=N_PREINC&&e->k!=N_POSTINC)||!e->e) return 0;
    return hir_incdec_lv_ok(e->e);
}

/* RFC-M4-04 boundary: C AST 表达式语句准入：N_EXPR 形状；边界。 */
static int hir_expr_stmt_ok(Node *e){
    for(;e;e=e->els){
        if(e->k==N_ASSIGN){ if(!hir_assign_stmt_ok(e)) return 0; continue; }
        if(e->k==N_PREINC||e->k==N_POSTINC){ if(!hir_incdec_stmt_ok(e)) return 0; continue; }
        if(e->k==N_CALL){ if(!hir_call_fast_ok(e)) return 0; continue; }
        if(e->k==N_VASTART||e->k==N_VAEND){
            if(hir_va_state_ok(e->e&&e->e->k==N_VAR?e->e->s:NULL)) continue;
        }
        if(!hir_expr_tree(e)) return 0;
    }
    return 1;
}

/* W2.2-S2：条件位的无符号比较放行。原判据另有一条「顶层是无符号比较即回退」，是过期判据——
 * 条件发射器 hr_brfalse / hr_brtrue 早已按操作数类型选 SLTU / SLT（镜像 gen_brfalse / gen_brtrue
 * 的 uns 规则）。红锁 tests/hir_cond_unsigned.py（4 种无符号类型 + 2 个有符号对照 × 17 形态）。 */
/* RFC-M4-04 boundary: C AST 条件位表达式准入：N_IF/循环条件子树形态；边界。 */
static int hir_cond_tree_ok(Node *c){
    /* S18：裸浮点真值（if/while/for 的浮点标量条件）需要 emit_ftruth 的入口水位镜像，
     * 本片不接；浮点比较结果是 int，正常放行。 */
    if(!c||!hir_expr_tree(c)||float_truth_ok(NULL,ast_node_ty(c),NULL)) return 0;
    return 1;
}

/* F3-a-23 FOR-CONT：旧路径 N_FOR 的 cont 标签在 DEF-FOR-ALIGN-01 后已与 IR 的 for 形态同序
 * （start、cont、end，step 在 cont 之后）；带 continue 的 for 体经只读探针验证两轨逐字节相同，
 * 故撤去「循环体内无本层 continue」限制（原 hir_has_own_cont，本片删除）。 */

/* RFC-M4-04 boundary: C AST 语句树准入总入口：递归 NodeKind；边界层（拒绝即整函数回退）。 */
static int hir_tree_ok(Node *st, int depth){
    if(!st||depth>64) return 0;
    if(st->k==N_BLOCK){
        int i, save=CG.CUR_SCOPE, ok=1;
        if(!st->lx) return 0;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        for(i=0;i<st->lx->nitems;i++)
            if(!hir_tree_ok(st->lx->items[i],depth+1)){ ok=0; break; }
        CG.CUR_SCOPE=save;
        return ok;
    }
    if(st->k==N_DECL) return hir_decl_stmt_ok(st);
    if(st->k==N_EXPR) return hir_expr_stmt_ok(st->expr);
    if(st->k==N_RETURN) return !st->expr||hir_ret_expr_ok(st->expr);
    if(st->k==N_IF){
        if(!hir_cond_tree_ok(st->cond)) return 0;
        if(!hir_tree_ok(st->then,depth+1)) return 0;
        if(st->els&&!hir_tree_ok(st->els,depth+1)) return 0;
        return 1;
    }
    if(st->k==N_WHILE||st->k==N_DOWHILE){
        if(!hir_cond_tree_ok(st->cond)) return 0;
        return hir_tree_ok(st->stmt,depth+1);
    }
    if(st->k==N_BREAK||st->k==N_CONT||st->k==N_LABEL||st->k==N_GOTO) return 1;
    if(st->k==N_FOR){
        int save=CG.CUR_SCOPE, ok=1;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        if(st->cond&&!hir_cond_tree_ok(st->cond)) ok=0;
        if(ok&&st->init) ok=st->init->k==N_DECL?hir_decl_stmt_ok(st->init):hir_expr_stmt_ok(st->init);
        if(ok&&st->step&&!hir_expr_stmt_ok(st->step)) ok=0;
        if(ok&&!hir_tree_ok(st->stmt,depth+1)) ok=0;
        CG.CUR_SCOPE=save;
        return ok;
    }
    if(st->k==N_SWITCH){
        int i, seen=0, ndef=0, ok=1, save=CG.CUR_SCOPE;
        if(!st->cond||!hir_expr_tree(st->cond)||!st->lx) return 0;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        for(i=0;i<st->lx->nitems&&ok;i++){
            Node *it=st->lx->items[i];
            if(it->k==N_CASE){ seen=1; continue; }
            if(it->k==N_DEFAULT){ if(ndef) ok=0; ndef=1; seen=1; continue; }
            if(!seen||!hir_tree_ok(it,depth+1)) ok=0;
        }
        CG.CUR_SCOPE=save;
        return ok;
    }
    return 0;
}

/* DEF-HIR-NEGCASE-01（2026-12-18）：tri_wide → HirWord 的唯一转换。此前各站点
 * w.lo=(unsigned long long)numw 只写低位——符号位丢进零扩展（宿主列回读成大正数，
 * case -1 被当成 +2^64-1 落 default）、|v|≥2^63 的高位被截断。负号进 neg、绝对值
 * 按 2^64 乘除拆 hi/lo（E 锁禁移位：宿主是二进制位移、目标是 ×3^k/÷3^k，两列
 * 语义不同——乘除同义，load_imm128 的 3^20 分段同族）；消费侧一律经 hr_wide_of
 * 还原。guest 列 tri_uw 是 40-trit 无符号字、容得下 2^64，hi 上界 ~80，两列同源。 */
/* ADR-01 v2：TRI_HW 从 2^64 改为 3^20（40-trit 半字分割基）。
 * 原 2^64 超 40-trit 值域（3^40=1.216e19 < 2^64=1.845e19）→ guest 自举 literal overflow。
 * 3^20=3486784401 < 3^40 ✓：80-trit HirWord = hi×3^20 + lo，hi/lo 各 < 3^20 < 3^40 ✓。 */
#define TRI_HW ((tri_uw)3486784401ULL)   /* 3^20：40-trit 半字分割基 */
static HirWord hr_word_of(tri_wide v){
    HirWord w;
    tri_uw a;
    memset(&w,0,sizeof w);
    if(v<0){ w.neg=1; a=(tri_uw)(-v); } else a=(tri_uw)v;
    w.hi=(unsigned long long)(a/TRI_HW);
    w.lo=(unsigned long long)(a%TRI_HW);
    return w;
}

/* HirWord → tri_wide 的唯一还原（hr_word_of 的逆）。此前各站点 (tri_wide)w.lo
 * 在宿主列把负数零扩展成大正数（常量池判重、乘法削减、ADDI 界判全被带偏）。 */
static tri_wide hr_wide_of(HirWord w){
    tri_uw a=(tri_uw)w.lo + (tri_uw)w.hi*TRI_HW;
    tri_wide v=(tri_wide)a;
    return w.neg?-v:v;
}

/* 左值的**地址**（不是值）：局部变量 → H_LOCAL；成员（p->x / g.x）→ H_MEMBER（不带 load）。
 * 旧路径的地址序列：成员 = rwcopy(基址) + addr_add_off(成员偏移)（addr_of 的 N_MEMBER 分支），
 * IR 的 H_MEMBER 发射逐条同形。局部结构体的地址（&s）本片不接——H_LOCAL 给的是值不是地址。 */
/* F3-a-27 INDEX：下标地址节点（H_INDEX 发射 = 旧 addr_of 的 N_INDEX 分支）。
 * 数组基址（全局 H_SYM / 局部落栈 H_FRAME）与指针基址（值表达式）；下标可为非常负常量或
 * 可降级表达式。元素大小缩放与水位回退在 H_INDEX 发射里镜像 addr_of（es==1 不乘）。 */
/* RFC-M4-04 boundary: C AST→HirNode 降低助手：把 N_INDEX 地址节点转为 HIR 节点（需 Node* 输入）。 */
static HirNode *hr_index_addr(Node *lv, HirCtx *hc){
    Type *bt=ast_node_ty(lv->l);
    Type *et=bt?type_base(bt):NULL;
    HirNode *base=NULL, *idx, *ix;
    HirWord w;
    if(!et||!(hir_scalar_word(et)||type_kind(et)==TY_STRUCT||type_kind(et)==TY_UNION
              ||type_kind(et)==TY_ARRAY)||!lv->r) return NULL;
    /* W2.2-S6：聚合体元素取址（arr[i].f 的基址）也允许 */
    if(lv->l->k==N_VAR){
        LocVar *v=findloc(lv->l->s);
        if(v){
            if(v->is_vla||!v->adt) return NULL;
            if(type_kind(v->adt)==TY_ARRAY){
                if(v->is_static){
                    if(!v->g||!type_base(v->adt)
                       ||!(hir_scalar_word(type_base(v->adt))||type_kind(type_base(v->adt))==TY_STRUCT
                           ||type_kind(type_base(v->adt))==TY_UNION
                           ||type_kind(type_base(v->adt))==TY_ARRAY)) return NULL;
                    memset(&w,0,sizeof w);
                    base=hir_sym(hc,v->g->name,w);
                    if(!base) return NULL;
                    base->ty=type_ptr(CX.types,v->adt,0);
                } else {
                    if(!v->spilled||!type_base(v->adt)
                       ||!(hir_scalar_word(type_base(v->adt))||type_kind(type_base(v->adt))==TY_STRUCT
                           ||type_kind(type_base(v->adt))==TY_UNION
                           ||type_kind(type_base(v->adt))==TY_ARRAY)) return NULL;
                    base=hir_new(hc,H_FRAME);
                    if(!base) return NULL;
                    base->u.slot=(int)(v-CG.LOC); base->ty=type_ptr(CX.types,v->adt,0);
                }
            } else base=hr_lower(lv->l,hc);
        } else {
            Global *g=global_find(lv->l->s);
            if(!g||!g->adt) return NULL;
            if(type_kind(g->adt)==TY_ARRAY){
                memset(&w,0,sizeof w);
                base=hir_sym(hc,lv->l->s,w);
                if(!base) return NULL;
                base->ty=type_ptr(CX.types,g->adt,0);
            } else if(type_kind(g->adt)==TY_PTR) base=hr_lower(lv->l,hc);
            else return NULL;
        }
    } else base=hr_lower(lv->l,hc);
    if(!base) return NULL;
    if(lv->r->k==N_NUM){
        w=hr_word_of(lv->r->numw);
        idx=hir_const(hc,ast_node_ty(lv->r),w);
    } else idx=hr_lower(lv->r,hc);
    if(!idx) return NULL;
    ix=hir_new(hc,H_INDEX);
    if(!ix) return NULL;
    ix->a=base; ix->b=idx; ix->ty=type_ptr(CX.types,et,0);
    return ix;
}

/* RFC-M4-04 boundary: C AST→HirNode 降低助手：左值地址统一转换（Node* 输入，HIR 输出）。 */
static HirNode *hir_lvalue_addr(Node *lv, HirCtx *hc){
    if(lv->k==N_INDEX) return hr_index_addr(lv,hc);
    if(lv->k==N_VAR){
        LocVar *v=findloc(lv->s);
        HirNode *loc;
        if(!v){
            Global *g=global_find(lv->s);
            HirWord w;
            if(!g||!g->adt||type_kind(g->adt)==TY_ARRAY||type_kind(g->adt)==TY_STRUCT
               ||type_kind(g->adt)==TY_UNION) return NULL;
            memset(&w,0,sizeof w);
            loc=hir_sym(hc,lv->s,w);
            if(!loc) return NULL;
            loc->ty=type_ptr(CX.types,g->adt,0);
            return loc;
        }
        if(v->is_static&&v->g){
            HirWord w;
            memset(&w,0,sizeof w);
            loc=hir_sym(hc,v->g->name,w);
            if(!loc) return NULL;
            loc->ty=type_ptr(CX.types,v->adt,0);
            return loc;
        }
        loc=hir_new(hc,H_LOCAL); if(!loc) return NULL;
        loc->u.slot=(int)(v-CG.LOC); loc->ty=v->adt;
        return loc;
    }
    if(lv->k==N_MEMBER){
        Type *bt=ast_node_ty(lv->l), *mt=ast_node_ty(lv);
        HirNode *base, *m, *sym;
        TypeStruct *sd;
        int off=-1,i;
        if(lv->arrow&&bt) bt=type_base(bt);     /* 同谓词：点号不取被引用类型 */
        sd=bt?type_struct_info(bt):NULL;
        if(!sd||!mt) return NULL;
        for(i=0;i<sd->nfields;i++)
            if(sd->fields[i].name&&!strcmp(sd->fields[i].name,lv->s)){ off=(int)sd->fields[i].offset; break; }
        if(off<0) return NULL;
        if(lv->arrow){
            if(!bt||(type_kind(bt)!=TY_STRUCT&&type_kind(bt)!=TY_UNION)) return NULL;   /* 基址必须指向结构体/联合体 */
            base=hr_lower(lv->l,hc);
            if(!base) return NULL;
        } else if(lv->l->k==N_MEMBER){
            /* T0c-2 片 3：链的中间基址取址（H_MEMBER 的 ty 已是 ptr(成员结构体)）。 */
            base=hir_lvalue_addr(lv->l,hc);
            if(!base) return NULL;
        } else if(lv->l->k==N_INDEX){
            /* W2.2-S6：arr[i].f 的基址 = 下标元素地址（H_INDEX）。 */
            base=hr_index_addr(lv->l,hc);
            if(!base) return NULL;
        } else {
            LocVar *lvv=findloc(lv->l->s);
            Global *g=NULL;
            HirWord w;
            if(lv->l->k!=N_VAR) return NULL;
            /* F3-a-26 ADDR-MEMBER-LOCAL：点号基址可以是落栈局部结构体（H_FRAME）或全局结构体（H_SYM）；
             * 同名局部遮蔽全局——局部存在但不合条件即回退，不改查全局。 */
            if(lvv){
                if(!lvv->adt||(type_kind(lvv->adt)!=TY_STRUCT&&type_kind(lvv->adt)!=TY_UNION)) return NULL;
                if(lvv->is_static&&lvv->g){
                    memset(&w,0,sizeof w);
                    base=hir_sym(hc,lvv->g->name,w);
                    if(!base) return NULL;
                    base->ty=type_ptr(CX.types,lvv->adt,0);
                } else {
                    if(!lvv->spilled) return NULL;
                    base=hir_new(hc,H_FRAME);
                    if(!base) return NULL;
                    base->u.slot=(int)(lvv-CG.LOC); base->ty=type_ptr(CX.types,lvv->adt,0);
                }
            } else {
                g=global_find(lv->l->s);
                if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return NULL;
                memset(&w,0,sizeof w);
                sym=hir_sym(hc,lv->l->s,w);
                if(!sym) return NULL;
                sym->ty=type_ptr(CX.types,g->adt,0);
                base=sym;
            }
        }
        m=hir_new(hc,H_MEMBER); if(!m) return NULL;
        m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off;
        return m;
    }
    if(lv->k==N_DEREF){
        /* F3-a-22：解引用左值的地址 = 指针表达式的值（旧路径 eval_store 的 N_DEREF 分支：
         * `int pa=eval(lv->e)`）；节点 ty 保持指针类型（H_S_STORE 用 type_base(ty) 取被存类型）。 */
        if(!lv->e) return NULL;
        return hr_lower(lv->e,hc);
    }
    return NULL;
}

/* W2.2-S9（含 S7）：二元运算符 → H_BIN 子码（低位深助手：位运算 & / | 用表达式私有码 -5 / -6，
 * H_OP_AND/OR 保留给短路 && / ||，与 X1 文本 AND/OR 同；^ / << / >> 用既有 H_OP_XOR / SHL / SHR）。 */
static int hr_bin_sub(const char *s){
    if(!s) return H_OP_MOD;
    if(!strcmp(s,"+")) return H_OP_ADD;
    if(!strcmp(s,"-")) return H_OP_SUB;
    if(!strcmp(s,"*")) return H_OP_MUL;
    if(!strcmp(s,"/")) return H_OP_DIV;
    if(!strcmp(s,"&&")) return H_OP_AND;
    if(!strcmp(s,"||")) return H_OP_OR;
    if(!strcmp(s,"&")) return -5;
    if(!strcmp(s,"|")) return -6;
    if(!strcmp(s,"^")) return H_OP_XOR;
    if(!strcmp(s,"<<")) return H_OP_SHL;
    if(!strcmp(s,">>")) return H_OP_SHR;
    return H_OP_MOD;
}
/* W2.2-S9：复合赋值的 H_BIN 私有编码（-HirBinOp 式）：-3 += / -4 -=（既有），
 * -105 *= / -106 /= / -107 %%= / -108 &=（TAND）/ -109 |=（TOR）/ -110 ^= / -111 <<= / -112 >>=。
 * 发射器 hr_emit_compound_raw 按本表还原 bin.sub（位运算 TAND/TOR 的表达式码是 -5/-6）。 */
static int hr_compound_sub(const char *op){
    if(!op) return 0;
    if(!strcmp(op,"+")) return -3;
    if(!strcmp(op,"-")) return -4;
    if(!strcmp(op,"*")) return -105;
    if(!strcmp(op,"/")) return -106;
    if(!strcmp(op,"%%")) return -107;
    if(!strcmp(op,"&")) return -108;
    if(!strcmp(op,"|")) return -109;
    if(!strcmp(op,"^")) return -110;
    if(!strcmp(op,"<<")) return -111;
    if(!strcmp(op,">>")) return -112;
    return 0;
}
/* W2.2-S9：复合赋值值节点（语句位置与值位置共用）。非平凡左值（成员/解引用/下标）用
 * collect_decls 分配的 __cmpd 槽（strsym 1 基）——发射器地址恰一次 + 两侧经槽，镜像旧
 * eval_store 的地址一次通道；变量左值 u.slot=0。 */
/* RFC-M4-04 boundary: C AST→HirNode 降低助手：复合赋值节点生成（需 Node* 输入）。 */
static HirNode *hr_compound_node(Node *e, HirCtx *hc){
    int sub=hr_compound_sub(e->r->s);
    HirNode *lv, *b, *nd;
    if(!sub) return NULL;
    if(e->l->k!=N_VAR&&!e->strsym) return NULL;
    lv=hir_lvalue_addr(e->l,hc);
    if(!lv) return NULL;
    b=hr_lower(e->r->r,hc);
    if(!b) return NULL;
    nd=hir_new(hc,H_BIN);
    if(!nd) return NULL;
    nd->sub=sub; nd->a=lv; nd->b=b;
    nd->ty=ast_node_ty(e->l);
    nd->u.slot=e->strsym;
    return nd;
}
static HirNode *hr_va_stmt_node(HirCtx *hc, int is_start, const char *name){
    LocVar *lv;
    HirNode *a, *sn;
    if(!name) return NULL;
    lv=findloc(name);
    if(!lv||!is_va_list_t(lv->adt)||!lv->spilled||lv->is_vla||lv->is_static) return NULL;
    a=hir_new(hc,H_FRAME);
    if(!a) return NULL;
    a->u.slot=(int)(lv-CG.LOC);
    a->ty=type_ptr(CX.types,lv->adt,0);
    sn=hir_stmt(hc,is_start?H_S_VASTART:H_S_VAEND,a,NULL,NULL);
    return sn;
}
static HirNode *hr_vaarg_node(HirCtx *hc, Type *ft, const char *name){
    LocVar *lv;
    HirNode *a, *nd;
    if(!name||!ft) return NULL;
    lv=findloc(name);
    if(!lv||!is_va_list_t(lv->adt)||!lv->spilled||lv->is_vla||lv->is_static) return NULL;
    a=hir_new(hc,H_FRAME);
    if(!a) return NULL;
    a->u.slot=(int)(lv-CG.LOC);
    a->ty=type_ptr(CX.types,lv->adt,0);
    nd=hir_new(hc,H_VAARG);
    if(!nd) return NULL;
    nd->a=a;
    nd->ty=ft;
    return nd;
}
/* RFC-M4-04 boundary: C AST→HirNode 降低：表达式链/逗号链展开需 AST 形状。 */
static HirNode *hir_expr_chain_lower(Node *e, HirCtx *hc){
    HirNode *seq=NULL;
    for(;e;e=e->els){
        HirNode *sn, *val; HirWord w;
        if(e->k==N_ASSIGN){
            HirNode *loc;
            if(type_is_rec_t(ast_node_ty(e->l))){
                /* ABI-1a：聚合体拷贝赋值 → H_S_COPY(dst 地址, src 地址, ty=聚合体类型)。
                 * 镜像 eval_store 的 type_is_rec_t 分支：dst=addr_of(lv)（N_DEREF 经 rwcopy），
                 * src=addr_of(rhs)（局部聚合体 → H_FRAME 帧槽地址）。 */
                HirNode *dst, *src;
                if(e->l->k==N_VAR){
                    LocVar *lv=findloc(e->l->s);
                    if(!lv||!lv->spilled||!lv->adt) return NULL;
                    dst=hir_new(hc,H_FRAME);
                    if(!dst) return NULL;
                    dst->u.slot=(int)(lv-CG.LOC); dst->ty=type_ptr(CX.types,lv->adt,0);
                } else if(e->l->k==N_DEREF){
                    HirNode *p=hr_lower(e->l->e,hc), *b;
                    if(!p) return NULL;
                    b=hir_new(hc,H_BIN);
                    if(!b) return NULL;
                    b->sub=-2; b->a=p; b->ty=type_ptr(CX.types,ast_node_ty(e->l),0);
                    dst=b;
                } else if(e->l->k==N_INDEX||e->l->k==N_MEMBER){
                    dst=hir_lvalue_addr(e->l,hc);
                    if(!dst) return NULL;
                } else return NULL;
                if(e->r&&e->r->k==N_VAR){
                    LocVar *rv=findloc(e->r->s);
                    if(!rv||!rv->spilled||!rv->adt) return NULL;
                    src=hir_new(hc,H_FRAME);
                    if(!src) return NULL;
                    src->u.slot=(int)(rv-CG.LOC); src->ty=type_ptr(CX.types,rv->adt,0);
                } else if(e->r&&e->r->k==N_CALL){
                    /* 聚合体 ABI 批 C 改形：返回聚合体的调用作拷贝右值——a0=暂存缓冲
                       地址（hir_sret_buf_walk 配槽），H_S_COPY 发射序与 legacy 两步同。 */
                    src=hr_lower(e->r,hc);
                    if(!src) return NULL;
                } else if(e->r&&e->r->k==N_INDEX){
                    /* S19：下标聚合体右值 = 元素地址（镜像 addr_of(N_INDEX)）。 */
                    src=hir_lvalue_addr(e->r,hc);
                    if(!src) return NULL;
                } else if(e->r&&e->r->k==N_DEREF){
                    /* S19：解引用聚合体右值 = rwcopy(指针值)（镜像 addr_of(N_DEREF)）。 */
                    HirNode *p=hr_lower(e->r->e,hc), *w;
                    if(!p) return NULL;
                    w=hir_new(hc,H_BIN);
                    if(!w) return NULL;
                    w->sub=-2; w->a=p; w->ty=type_ptr(CX.types,ast_node_ty(e->r),0);
                    src=w;
                } else return NULL;
                sn=hir_stmt(hc,H_S_COPY,dst,src,NULL);
                if(!sn) return NULL;
            } else if(e->l->k!=N_VAR&&e->r&&e->r->k==N_BIN&&e->r->l==e->l){
                /* W2.2-S9：非平凡左值的语句位置复合赋值——镜像 eval_store 地址一次通道
                 * （collect_decls 的 __cmpd 槽）；复合节点作值求值、结果丢弃。 */
                HirNode *cn=hr_compound_node(e,hc);
                if(!cn) return NULL;
                sn=hir_stmt(hc,H_S_EVAL,cn,NULL,NULL);
            } else {
                loc=hir_lvalue_addr(e->l,hc);    /* 局部变量或成员左值（地址） */
                if(!loc) return NULL;
                if(e->r->k==N_NUM){ w=hr_word_of(e->r->numw);
                    val=hir_const(hc,ast_node_ty(e->r),w); }
                else val=hr_lower(e->r,hc);
                if(!val) return NULL;             /* DEF-HIR-DROP-NULLSTMT-01：赋值右值降不下去 = 整条失败 */
                sn=hir_stmt(hc,H_S_STORE,loc,val,NULL);
                if(sn&&e->l->k==N_DEREF) sn->sub=1;   /* F3-a-22：地址来自解引用值（非局部槽/成员地址节点） */
            }
        } else if(e->k==N_PREINC||e->k==N_POSTINC){
            /* F3-a-18 SMALL-3：语句位置 ++/-- → H_S_EVAL(sub=1 前置/2 后置, u.slot=±1) */
            HirNode *lv=hir_lvalue_addr(e->e,hc);
            if(!lv) return NULL;
            if(e->e->k==N_DEREF){
                HirNode *w=hir_new(hc,H_BIN);
                if(!w) return NULL;
                w->sub=-2; w->a=lv; w->ty=type_ptr(CX.types,ast_node_ty(e->e),0);
                lv=w;
            }
            sn=hir_stmt(hc,H_S_EVAL,lv,NULL,NULL);
            if(sn){ sn->sub=(e->k==N_POSTINC)?2:1; sn->u.slot=(int)e->numw; }
        } else if(e->k==N_VASTART||e->k==N_VAEND){
            if(!e->e||e->e->k!=N_VAR) return NULL;
            sn=hr_va_stmt_node(hc,e->k==N_VASTART,e->e->s);
        } else {
            /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：语句位置的表达式降不下去同样回传——
             * 此前把空节点塞进 H_S_EVAL，发射器报 internal: HIR null expr。 */
            HirNode *v=hr_lower(e,hc);
            if(!v) return NULL;
            sn=hir_stmt(hc,H_S_EVAL,v,NULL,NULL);
        }
        if(!sn) return NULL;
        seq=seq?hir_stmt(hc,H_S_SEQ,seq,sn,NULL):sn;
    }
    return seq?seq:hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);
}

/* W2.2-S17：本地数组/聚合体初始化 lowering——镜像 legacy gen_stmt N_DECL / gen_init_at
 * 的运行期发射序。私有 H_S_STORE sub 编码（C 前端内部，X1 生产者不产生）：
 *   sub=2 直落帧偏移标量存（u.slot=绝对帧偏移，ty=元素类型；b=值）
 *   sub=3 整对象零填（a=H_FRAME(v)；按 legacy 逐 byte store_off(0,...,slot_char_t())）
 *   sub=4 char 数组字符串拷入（b=H_SYM(__strocc_k)，ty=数组类型，u.slot=起始偏移，quals=slen）
 *   sub=5 聚合体整块拷贝到帧偏移（b=源地址值，ty=聚合类型，u.slot=绝对帧偏移） */
static HirNode *hr_init_add(HirCtx *hc, HirNode *seq, HirNode *n){
    if(!n) return seq;
    return seq?hir_stmt(hc,H_S_SEQ,seq,n,NULL):n;
}
static HirNode *hr_init_dummy0(HirCtx *hc){
    HirWord w;
    memset(&w,0,sizeof w);
    return hir_const(hc,type_basic(CX.types,TY_INT),w);
}
/* RFC-M4-04 boundary: C AST→HirNode 降低助手：初始化列表构建需 Node* 树（按类型/偏移展开）。 */
static void hr_init_build(HirCtx *hc, Type *adt, int off, Node *init, HirNode *base,
                          HirNode **seq, int *slot, int *ok){
    if(!*ok) return;
    if(init&&init->k==N_INITLIST){
        int n0=init_list_expand(adt,off,init), nd=SYM.NISTEP, i;
        SYM.ICONSUME_DEPTH++;
        for(i=n0;i<nd&&*ok;i++){
            InitStep st=SYM.ISTEPS[i]; int sub=0;
            hr_init_build(hc,st.adt,st.off,st.item,base,seq,&sub,ok);
        }
        SYM.ICONSUME_DEPTH--;
        return;
    }
    if(init&&init->k==N_STR&&init_str_check(adt,init)){ *ok=0; return; }
    if(adt&&type_kind(adt)==TY_ARRAY){
        Type *el_t=adt; while(el_t&&type_kind(el_t)==TY_ARRAY) el_t=type_base(el_t);
        int es=(int)type_size(el_t);
        int isc=is_char_t(el_t);
        if(init&&init->k==N_STR&&isc){
            int dst=off+(*slot)*es;
            int cap=(es>0?(int)(type_size(adt)/es):0);
            int ncopy=init->slen; if(ncopy>cap) ncopy=cap;
            char sb[64]; HirWord w0; HirNode *sym,*nd;
            snprintf(sb,sizeof sb,"__strocc_%d",init->strsym);
            memset(&w0,0,sizeof w0);
            sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w0);
            if(!sym){ *ok=0; return; }
            sym->ty=type_ptr(CX.types,type_basic(CX.types,TY_CHAR),0);
            nd=hir_stmt(hc,H_S_STORE,base,sym,NULL);
            if(!nd){ *ok=0; return; }
            nd->sub=4; nd->u.slot=dst; nd->ty=adt; nd->quals=(unsigned)ncopy;
            *seq=hr_init_add(hc,*seq,nd);
            return;
        }
        if(init&&el_t&&type_is_float_t(el_t)){ *ok=0; return; }
        { HirNode *val=hr_lower(init,hc), *nd;
          if(!val){ *ok=0; return; }
          nd=hir_stmt(hc,H_S_STORE,base,val,NULL);
          if(!nd){ *ok=0; return; }
          nd->sub=2; nd->u.slot=off+(*slot)*es; nd->ty=el_t;
          *seq=hr_init_add(hc,*seq,nd);
          (*slot)++;
          return;
        }
    }
    if(adt&&type_is_float_t(adt)){ *ok=0; return; }
    if(struct_of(adt)&&init&&init_item_whole(init,adt)){
        HirNode *val=hr_lower(init,hc), *nd;
        if(!val){ *ok=0; return; }
        nd=hir_stmt(hc,H_S_STORE,base,val,NULL);
        if(!nd){ *ok=0; return; }
        nd->sub=5; nd->u.slot=off; nd->ty=adt;
        *seq=hr_init_add(hc,*seq,nd);
        return;
    }
    { HirNode *val=hr_lower(init,hc), *nd;
      if(!val){ *ok=0; return; }
      /* S19：初始化列表标量叶子的浮点→_Bool 转换（镜像 legacy gen_init_at 在 eval(init)
       * 之后按当前 TDN 做 emit_ftruth；marker=1 = 后置水位）。 */
      if(adt&&type_kind(adt)==TY_BOOL&&init&&ast_node_ty(init)
         &&type_is_float_t(ast_node_ty(init))){
          int ck=hir_conv_classify(ast_node_ty(init),adt,H_CTX_INIT);
          if(ck!=H_CONV_ILLEGAL){
              HirNode *cv=hir_conv(hc,ck,adt,val);
              if(!cv){ *ok=0; return; }
              cv->u.slot=1; val=cv;
          }
      }
      nd=hir_stmt(hc,H_S_STORE,base,val,NULL);
      if(!nd){ *ok=0; return; }
      nd->sub=2; nd->u.slot=off; nd->ty=adt;
      *seq=hr_init_add(hc,*seq,nd);
      return;
    }
}

/* RFC-M4-04 boundary: C AST→HirNode 降低树根：语句树递归转 HIR；需 AST 输入。 */
static HirNode *hir_tree_lower(Node *st, HirCtx *hc, int depth){
    if(!st||depth>64) return NULL;
    if(st->k==N_BLOCK){
        int save=CG.CUR_SCOPE, i;
        HirNode *slots[24], *seq=NULL;
        int nsl=0;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        for(i=0;i<st->lx->nitems;i++){
            HirNode *n=hir_tree_lower(st->lx->items[i],hc,depth+1), *cur;
            /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：子语句降不下去 = 整块失败，调用方据此整函数回退。
             * 此前把空返回当「没有可发的代码」跳过——声明初始化被整条丢掉，函数照发、裁决照报走了 IR。 */
            if(!n){ CG.CUR_SCOPE=save; return NULL; }
            /* W2.3：块语句链按二进制合并成平衡 H_S_SEQ（发射/校验递归深度 O(log n)）——
             * 200k 语句的长函数左深链会把发射器栈打爆（cc_trampo far 源默认开闸即崩）。 */
            cur=n;
            { int lv=0;
              while(lv<nsl&&slots[lv]){
                  HirNode *mg=hir_stmt(hc,H_S_SEQ,slots[lv],cur,NULL);
                  if(!mg){ CG.CUR_SCOPE=save; return NULL; }
                  slots[lv]=NULL; cur=mg; lv++;
              }
              if(lv>=24){ CG.CUR_SCOPE=save; return NULL; }
              slots[lv]=cur; if(lv>=nsl) nsl=lv+1;
            }
        }
        for(i=nsl-1;i>=0;i--) if(slots[i]){
            seq=seq?hir_stmt(hc,H_S_SEQ,seq,slots[i],NULL):slots[i];
            if(!seq){ CG.CUR_SCOPE=save; return NULL; }
        }
        CG.CUR_SCOPE=save;
        return seq?seq:hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);   /* 空块=空语句链 */
    }
    if(st->k==N_DECL){
        HirNode *slots[24], *seq=NULL;
        int i, nsl=0;
        for(i=0;i<st->dx->ndecls;i++){
            Node *ini=st->dx->dinit?st->dx->dinit[i]:NULL;
            LocVar *v;
            HirNode *loc, *val, *sn;
            HirWord w;
            if(!ini) continue;
            v=findloc(st->dx->dnames[i]);
            if(!v) return NULL;
            if(v->spilled&&(ini->k==N_INITLIST
               ||(type_kind(v->adt)==TY_ARRAY&&ini->k==N_STR&&is_char_array_t(v->adt)))){
                HirNode *base=hir_new(hc,H_FRAME), *node=NULL;
                int ok=1, slot=0;
                if(!base) return NULL;
                base->u.slot=(int)(v-CG.LOC); base->ty=type_ptr(CX.types,v->adt,0);
                if(ini->k==N_INITLIST){
                    HirNode *d=hr_init_dummy0(hc), *z;
                    if(!d) return NULL;
                    z=hir_stmt(hc,H_S_STORE,base,d,NULL);
                    if(!z) return NULL;
                    z->sub=3; z->ty=NULL;
                    node=hr_init_add(hc,node,z);
                }
                hr_init_build(hc,v->adt,v->off,ini,base,&node,&slot,&ok);
                if(!ok||!node) return NULL;
                if(ini->k==N_STR&&node->op==H_S_STORE&&node->sub==4) node->sub=6;
                sn=node;
            } else if(v->spilled&&struct_of(v->adt)
                      &&(ini->k==N_DEREF||ini->k==N_INDEX)){
                /* S19：聚合体声明拷贝源（N_DEREF/N_INDEX）——镜像 legacy N_DECL 通用路径
                 * 先 eval(init) 得源地址、再 tacq 目标槽地址并 copy_words；H_S_COPY 用
                 * u.slot=1 私有标记走「先源后目标」且无结果临时的声明拷贝序。 */
                HirNode *base=hir_new(hc,H_FRAME), *src;
                if(!base) return NULL;
                base->u.slot=(int)(v-CG.LOC); base->ty=type_ptr(CX.types,v->adt,0);
                if(ini->k==N_INDEX){
                    src=hir_lvalue_addr(ini,hc);
                } else {
                    HirNode *p=hr_lower(ini->e,hc), *w;
                    if(!p) return NULL;
                    w=hir_new(hc,H_BIN);
                    if(!w) return NULL;
                    w->sub=-2; w->a=p; w->ty=type_ptr(CX.types,ast_node_ty(ini),0);
                    src=w;
                }
                if(!src) return NULL;
                sn=hir_stmt(hc,H_S_COPY,base,src,NULL);
                if(!sn) return NULL;
                sn->u.slot=1;
            } else {
                loc=hir_new(hc,H_LOCAL);
                if(!loc) return NULL;
                loc->u.slot=(int)(v-CG.LOC); loc->ty=v->adt;
                if(ini->k==N_NUM){
                    w=hr_word_of(ini->numw);
                    val=hir_const(hc,ast_node_ty(ini),w);
                } else val=hr_lower(ini,hc);
                /* S18：声明初始化的整浮转换显式化（H_CONV；u.slot=0 = 镜像 legacy 非落栈字面量
                 * 初始化 d0 入口捕获 / 显式 cast 入口；u.slot=1 = 求值后按当前 TDN 转换，镜像
                 * gen_init_at / legacy N_DECL 通用路径在 eval(init) 之后取 d0 的次序）。 */
                {   Type *adt=v->adt, *ivt=ini?ast_node_ty(ini):NULL;
                    if(val&&adt&&ivt

                       &&type_kind(adt)!=TY_PTR&&type_kind(adt)!=TY_ARRAY
                       &&!struct_of(adt)&&!hirl_is_rec(adt)
                       &&type_is_float_t(ivt)!=type_is_float_t(adt)){
                        int ck=hir_conv_classify(ivt,adt,H_CTX_INIT);
                        if(ck!=H_CONV_ILLEGAL){
                            HirNode *cv=hir_conv(hc,ck,adt,val);
                            if(cv){ cv->u.slot=(!v->spilled&&ini->k==N_NUM)?0:1; val=cv; }
                        }
                    } }
                sn=hir_stmt(hc,H_S_STORE,loc,val,NULL);
                if(!val||!sn) return NULL;
                sn->c=loc;                              /* 标记：声明初始化（非赋值语句）——见 H_S_STORE 发射 */
            }
            { int lv=0;
              while(lv<nsl&&slots[lv]){
                  HirNode *mg=hir_stmt(hc,H_S_SEQ,slots[lv],sn,NULL);
                  if(!mg) return NULL;
                  slots[lv]=NULL; sn=mg; lv++;
              }
              if(lv>=24) return NULL;
              slots[lv]=sn; if(lv>=nsl) nsl=lv+1;
            }
        }
        for(i=nsl-1;i>=0;i--) if(slots[i]){
            seq=seq?hir_stmt(hc,H_S_SEQ,seq,slots[i],NULL):slots[i];
            if(!seq) return NULL;
        }
        return seq?seq:hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);
    }
    if(st->k==N_EXPR) return hir_expr_chain_lower(st->expr,hc);
    if(st->k==N_RETURN){
        /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：带值 return 的值降不下去 = 失败。
         * 此前空值被当成不带值的 return——`return g(...)[0];` 变成 `return;`，函数照发。 */
        HirNode *v=NULL;
        if(st->expr){ v=hr_lower(st->expr,hc); if(!v) return NULL; }
        return hir_stmt(hc,H_S_RETURN,v,NULL,NULL);
    }
    if(st->k==N_IF){
        HirNode *c=hr_lower(st->cond,hc);
        HirNode *t=hir_tree_lower(st->then,hc,depth+1);
        HirNode *el=NULL;
        /* DEF-HIR-DROP-NULLSTMT-01：else 支降不下去 = 失败。此前它与「没有 else」同为空，
         * `if (c) a; else <降不下去>;` 的 else 支被整支丢掉。 */
        if(st->els){ el=hir_tree_lower(st->els,hc,depth+1); if(!el) return NULL; }
        if(!c||!t) return NULL;
        return hir_stmt(hc,H_S_IF,c,t,el);
    }
    if(st->k==N_WHILE||st->k==N_DOWHILE){
        HirNode *c=hr_lower(st->cond,hc);
        HirNode *b=hir_tree_lower(st->stmt,hc,depth+1);
        HirNode *lp;
        if(!c||!b) return NULL;
        lp=hir_stmt(hc,H_S_LOOP,c,b,NULL);
        if(lp) lp->sub=(st->k==N_WHILE)?H_LOOP_WHILE:H_LOOP_DO_WHILE;
        return lp;
    }
    if(st->k==N_FOR){
        int save=CG.CUR_SCOPE;
        HirNode *init, *cond, *body, *step, *lp;
        if(st->scope) CG.CUR_SCOPE=st->scope;
        init=st->init?(st->init->k==N_DECL?hir_tree_lower(st->init,hc,depth+1)
                                           :hir_expr_chain_lower(st->init,hc)):NULL;
        cond=st->cond?hr_lower(st->cond,hc):NULL;
        body=hir_tree_lower(st->stmt,hc,depth+1);
        /* step 恒非空：没有 step 的 for（`for(;x;)` / `for(;;)`）也要走 for 形态——
         * 旧路径的 N_FOR 一样发那个空的 cont 标签，缺了它两轨标签编号就错一位。
         * 空链用空 H_S_SEQ 占位（发射时无指令）。 */
        step=st->step?hir_expr_chain_lower(st->step,hc):hir_stmt(hc,H_S_SEQ,NULL,NULL,NULL);
        CG.CUR_SCOPE=save;
        if((st->init&&!init)||(st->cond&&!cond)||!body||!step) return NULL;
        /* DEF-FOR-ALIGN-01（2026-12-15）：step 放第三个槽 c（c 非空 = for 形态），
         * 不折进循环体——旧路径 gen_stmt 的 N_FOR 是「体 → cont 标签 → step → 回跳」，
         * 那个空的 cont 标签也要发，否则两轨的标签编号与字节不同。 */
        lp=hir_stmt(hc,H_S_LOOP,cond,body,step);
        if(lp) lp->sub=H_LOOP_WHILE;         /* 先判条件；c 非空时按 for 形态发射 */
        return init?hir_stmt(hc,H_S_SEQ,init,lp,NULL):lp;
    }
    if(st->k==N_SWITCH){
        HirNode *cond=hr_lower(st->cond,hc), *segs=NULL, *cur=NULL;
        int save=CG.CUR_SCOPE, i;
        if(!cond) return NULL;
        if(st->scope) CG.CUR_SCOPE=st->scope;   /* case 体声明属于 switch 作用域 */
        for(i=0;i<st->lx->nitems;i++){
            Node *it=st->lx->items[i];
            if(it->k==N_CASE||it->k==N_DEFAULT){
                HirNode *seg;
                if(it->k==N_CASE){
                    HirWord w=hr_word_of(it->numw);
                    seg=hir_stmt(hc,H_S_CASE,hir_const(hc,slot_int_t(),w),NULL,NULL);
                    if(seg&&!seg->a) seg=NULL;
                } else seg=hir_stmt(hc,H_S_DEFAULT,NULL,NULL,NULL);
                if(!seg){ CG.CUR_SCOPE=save; return NULL; }
                cur=seg; segs=segs?hir_stmt(hc,H_S_SEQ,segs,cur,NULL):cur;
            } else {
                HirNode *sn=hir_tree_lower(it,hc,depth+1);
                if(!sn){ CG.CUR_SCOPE=save; return NULL; }
                cur->b=cur->b?hir_stmt(hc,H_S_SEQ,cur->b,sn,NULL):sn;
            }
        }
        CG.CUR_SCOPE=save;
        return hir_stmt(hc,H_S_SWITCH,cond,segs,NULL);
    }
    if(st->k==N_BREAK) return hir_stmt(hc,H_S_BREAK,NULL,NULL,NULL);
    if(st->k==N_CONT) return hir_stmt(hc,H_S_CONTINUE,NULL,NULL,NULL);
    if(st->k==N_LABEL){
        HirNode *g=hir_stmt(hc,H_S_TAG,NULL,NULL,NULL);
        if(g) g->u.sym=arena_strdup(&hc->pool,st->s);
        return g;
    }
    if(st->k==N_GOTO){
        HirNode *g=hir_stmt(hc,H_S_GOTO,NULL,NULL,NULL);
        if(g) g->u.sym=arena_strdup(&hc->pool,st->s);
        return g;
    }
    return NULL;
}

/* 字面量：镜像 eval_leaf 的 N_NUM（常量预装表 → tacq + load_imm128）。 */
static int hr_emit_const(tri_wide v){
    int i;
    for(i=0;i<CG.CC_N;i++) if(CG.CC_V[i]==v) return CG.CC_R[i];
    {
        int r=tacq();
        load_imm128(r,v);
        return r;
    }
}

static const char *hr_bin_insn(int sub){
    if(sub==H_OP_ADD) return "ADD";
    if(sub==H_OP_SUB) return "SUB";
    if(sub==H_OP_MUL) return "MUL";
    if(sub==H_OP_DIV) return "DIV";
    return "REM";
}

static const char *hr_cmp_insn(int sub){
    switch(sub){
    case H_CMP_LT: return "<";
    case H_CMP_LE: return "<=";
    case H_CMP_GT: return ">";
    case H_CMP_GE: return ">=";
    case H_CMP_EQ: return "==";
    default:       return "!=";
    }
}

static void hr_brfalse(HirNode *c, const char *lbl);
static void hr_brtrue(HirNode *c, const char *lbl);
/* RFC-M4-04 boundary:前置原型（AST→HIR 降低入口） */
static HirNode *hr_lower(Node *n, HirCtx *hc);
static int hr_emit_expr(HirNode *n);

/* test66 小批（值位置复合赋值）：H_BIN sub=-3(+=)/-4(-=) 的发射器。
 * a = 左值地址节点（变量左值 = H_LOCAL / H_SYM 节点，u.slot==0；非平凡左值 = hir_lvalue_addr
 * 的地址表达式，u.slot ≥1 = collect_decls 为本站点分配的 __cmpd 槽，1 基）；b = rhs；
 * ty = 左值对象类型。
 * 结构 = 旧路径 eval_store(N_ASSIGN) 的决策树镜像（复合赋值在解析期展开成 lv = lv op r）：
 *   ① 捷径面（legacy「目标驱动求值」）：寄存器常驻的变量左值 × 非指针对象——x ± 小常量 →
 *      一条 ADDI；x ± y → 右值求值（越界常量走常量池）后就地 ADD/SUB，临时全部释放；
 *   ② 通用路径：v = eval(lv op r)——读左值与 rhs 合成一个 H_BIN 交给 hr_emit_expr（指针算术
 *      缩放、大常量常量池、char 装载扩展沿用表达式发射器 = 旧 eval_bin 的同一份镜像），再按
 *      左值种类存储（落栈 / 常驻寄存器回拷 / 全局）；非平凡左值 = 地址只求一次 → 存 __cmpd 槽 →
 *      两侧经槽（旧路径的合成 *槽 节点）。
 * 此前按 cv0–cv3 四形态手写指令序列，三处与旧路径不符（2026-12-20 值位置复合赋值矩阵探针）：
 *   DEF-HIR-CVAL-DEREF-01  `(*p += …)`（p 是指针变量）的 a 是 H_LOCAL 值节点，被当成变量左值
 *     就地更新指针 p 本身——判据 = u.slot（变量左值 0，非平凡左值 ≥1），地址落可写临时（rwcopy）；
 *   DEF-HIR-CVAL-CONST-01  cv1/cv3 对 -= 的常量 rhs 先取负再发 SUB（双重取负：g -= 3 算成 g + 3）；
 *   DEF-HIR-CVAL-PTR-01    指针对象的左值（p += 1、*pp += 1）裸加不缩放（旧路径的捷径面不含指针，
 *     走 eval_bin 的缩放分支）；另 cv1 的大常量进临时而非常量池、收口 TDN=0 而非 d1。
 * raw 纪律 = 就地更新 + 返回自然寄存器；value 纪律 = raw（hr_emit_compound_val）。
 * 逐形态镜像探针见 x1-m4-03-recon.md §九；矩阵红锁 = hir_dual cmpnd_val_*。 */
static int hr_is_compound_sub(int sub){
    return sub==-3||sub==-4||(sub<=-105&&sub>=-112);
}
static int hr_compound_bin_sub(int sub){
    if(sub==-3) return H_OP_ADD;
    if(sub==-4) return H_OP_SUB;
    switch(sub){
    case -105: return H_OP_MUL;
    case -106: return H_OP_DIV;
    case -107: return H_OP_MOD;
    case -108: return -5;
    case -109: return -6;
    case -110: return H_OP_XOR;
    case -111: return H_OP_SHL;
    default:   return H_OP_SHR;
    }
}
static int hr_word_to_ll(HirWord w,long long *out){
    if(w.hi) return 0;
#ifdef __TRIRV__
    /* guest：TRI_HW=3^20 ⇒ lo<3^20 恒在 long long（40-trit）域内；原 2^63 常量超 40-trit 词域 */
    *out=w.neg?-(long long)w.lo:(long long)w.lo; return 1;
#else
    if(!w.neg){
        if(w.lo>9223372036854775807ULL) return 0;
        *out=(long long)w.lo; return 1;
    }
    if(w.lo>9223372036854775808ULL) return 0;
    if(w.lo==9223372036854775808ULL) *out=(-9223372036854775807LL-1);
    else *out=-(long long)w.lo;
    return 1;
#endif
}
/* HIR 侧的 node_const_int 镜像：H_CONST（非 sizeof 折叠）或 H_UN NEG(H_CONST)。 */
static int hr_const_int_node(HirNode *n,long long *out){
    HirNode *a;
    if(!n) return 0;
    if(n->op==H_CONST&&n->sub!=-1) return hr_word_to_ll(n->u.w,out);
    if(n->op!=H_UN||n->sub!=H_OP_NEG) return 0;
    a=n->a;
    if(!a||a->op!=H_CONST||a->sub==-1) return 0;
    { long long v; if(!hr_word_to_ll(a->u.w,&v)) return 0; *out=-v; return 1; }
}
static int hr_emit_compound_raw(HirNode *n){
    HirNode *lv=n->a;
    Type *oty=n->ty?n->ty:slot_int_t();          /* 左值对象类型 */
    const char *ins=(n->sub==-3)?"ADD":"SUB";
    HirNode ld, bin, sl;                          /* 合成节点：栈上构造，不进 HIR 文本 */
    int v, d1;
    /* ① 捷径面：寄存器常驻的变量左值 × 非指针对象（legacy 的 !tg->spilled && !type_is_ptr_t） */
    if((n->sub==-3||n->sub==-4)&&lv->op==H_LOCAL&&n->u.slot==0){
        LocVar *w=&CG.LOC[lv->u.slot];
        int scr=0;
        if(!w->spilled&&!(w->adt&&type_is_ptr_t(w->adt))) scr=1;
        if(scr){
            /* cv0/cv2：寄存器常驻——rhs 先求值（当前水位），就地 ADDI/ADD。
             * 常量 rhs：|c| ≤ 1093 → ADDI（-= 取负后相加）；越界常量与非常量同走 BIN 形。 */
            if(n->b->op==H_CONST && n->b->sub!=-1){
                long long c=(long long)hr_wide_of(n->b->u.w);
                if(n->sub==-4) c=-c;
                if(c>=-1093 && c<=1093){ emit_ri("ADDI", w->reg, w->reg, (int)c); return w->reg; }
            }
            {   /* x = x ± y：右值求值后就地 ADD/SUB，临时全部释放（legacy 的 CG.TDN=0） */
                int b=hr_emit_expr(n->b);
                emit_rr(ins, w->reg, w->reg, b);
                CG.TDN=0;
                return w->reg;
            }
        }
    }
    /* ② 通用路径 */
    memset(&ld,0,sizeof ld);
    memset(&bin,0,sizeof bin);
    memset(&sl,0,sizeof sl);
    ld.op=H_LOAD; ld.ty=oty;
    bin.op=H_BIN; bin.sub=hr_compound_bin_sub(n->sub);
    bin.a=&ld; bin.b=n->b; bin.ty=oty;
    if(n->u.slot>=1){
        /* 非平凡左值：地址恰一次 → 存 __cmpd 槽 → 释放地址临时（CG.TDN=d0）→ 两侧经槽。
         * 地址序列 = rwcopy(hr_emit_expr(lv))（旧 addr_of 的 N_DEREF 分支：常驻寄存器拷进
         * 临时；调用结果 / H_INDEX / H_MEMBER / 落栈装载的结果本就在临时池，rwcopy 原样）。 */
        LocVar *h=&CG.LOC[n->u.slot - 1];   /* 复合节点 u.slot=1 基 strsym（lv 是左值节点：CALL 的 u 是 call 指针） */
        Type *st=h->adt?h->adt:slot_int_t();
        int d0=CG.TDN;
        int pa=rwcopy(hr_emit_expr(lv));
        store_off(pa, 8, h->off, st);
        CG.TDN=d0;
        sl.op=H_LOCAL; sl.u.slot=n->u.slot - 1; sl.ty=st;
        ld.a=&sl;                              /* 读 = *槽（旧路径的合成 N_DEREF(N_VAR 槽)） */
    } else if(lv->op==H_LOCAL){
        ld=*lv;                                /* 变量值节点：寄存器常驻直取 / 落栈装载 */
    } else {
        ld.a=lv;                               /* 全局：H_LOAD(H_SYM) = load_glob 镜像 */
    }
    v=hr_emit_expr(&bin);
    d1=CG.TDN;
    if(n->u.slot>=1){
        int pa=hr_emit_expr(&sl);              /* 槽重载进 rhs 腾出的临时（LW t1） */
        store_mem(v, pa, 0, oty);
    } else if(lv->op==H_LOCAL){
        LocVar *w=&CG.LOC[lv->u.slot];
        if(w->spilled) store_off(v, 8, w->off, w->adt);
        else if(w->reg!=v) emit_ri("ADDI", w->reg, v, 0);
    } else {
        Global *g=global_find(lv->u.symref->name);
        if(!g){ fprintf(stderr,"trirv_cc: internal: HIR 复合赋值全局缺失\n"); exit(1); }
        store_glob(v, g);
    }
    CG.TDN=d1;                                 /* 丢弃地址临时，保留值（legacy 同序） */
    if(oty&&type_kind(oty)==TY_BITINT){
        if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI",c,v,0); v=c; }
        bitint_canon_t(oty,v);
    }
    v=bool_canon_value(oty, v);
    return v;
}

/* W2.2-S9：值位置普通赋值（H_BIN sub=-7）的发射器——镜像旧 eval_store 的 N_ASSIGN：
 * 目标驱动捷径（局部常驻寄存器 × 非指针对象：常量 / x=x±c / x=x*c / x=x±y / x=另一常驻 var）→
 * 通用路径（v=eval(rhs); d1=TDN; 整浮转换; 按左值种类存储; TDN=d1; bitint/bool 归一; return v）。
 * 左值节点 a：H_LOCAL（局部，含落栈）/ H_SYM（全局）/ 其余为地址表达式（H_MEMBER/H_INDEX/指针值）。 */
static int hr_assign_rsafe(int op){
    switch(op){
    case H_LOCAL: case H_SYM: case H_CONST: case H_BIN: case H_CALL:
    case H_LOAD: case H_UN: case H_CONV: case H_INDEX: case H_MEMBER:
        return 1;
    default: return 0;
    }
}
static int hr_emit_assign_val(HirNode *n){
    Type *lvty=n->ty?n->ty:slot_int_t();
    HirNode *lv=n->a, *rhs=n->b, *ra, *rb;
    int v, d1, direct_local=0, direct_global=0, rop, is_bin;
    Global *dg=NULL;
    if(lv->op==H_LOCAL&&lv->ty==lvty) direct_local=1;
    if(lv->op==H_SYM){
        dg=global_find(lv->u.symref->name);
        if(dg&&dg->adt==lvty){
            if(lv->ty&&type_base(lv->ty)==lvty){
                if(type_kind(dg->adt)!=TY_ARRAY) direct_global=1;
            }
        }
    }
    rop=rhs->op;
    ra=rhs->a; rb=rhs->b;
    is_bin=0; if(rop==H_BIN) is_bin=1;
    if(direct_local){
        LocVar *tg=&CG.LOC[lv->u.slot];
        int ok=0;
        if(tg){
            if(!tg->spilled&&tg->reg>0&&!type_is_ptr_t(lvty)) ok=1;
        }
        if(ok){
            int fast_int_ok=1, rsame=0, bconst=0;
            if(lvty&&type_is_float_t(lvty)) fast_int_ok=0;
            if(is_bin&&rb&&type_is_float_t(rb->ty)) fast_int_ok=0;
            if(is_bin&&ra&&ra->op==H_LOCAL&&ra->u.slot==lv->u.slot) rsame=1;
            if(is_bin&&rb&&rb->op==H_CONST&&rb->sub!=-1) bconst=1;
            if(rop==H_CONST&&rhs->sub!=-1){
                int rf=0, lf=type_is_float_t(lvty);
                if(rhs->ty) rf=type_is_float_t(rhs->ty);
                if(rhs->ty&&rf!=lf){
                    int d0=CG.TDN, tmp=tacq();
                    load_imm128(tmp,hr_wide_of(rhs->u.w));
                    { int cv=emit_fcvt_raw(tmp,lf?1:0,d0);
                      if(cv!=tg->reg) emit_ri("ADDI",tg->reg,cv,0); }
                    CG.TDN=0;
                    return tg->reg;
                }
                load_imm128(tg->reg,hr_wide_of(rhs->u.w));
                return tg->reg;
            }
            if(fast_int_ok&&is_bin&&rsame&&bconst){
                long long c;
                int sub=rhs->sub;
                if((sub==H_OP_ADD||sub==H_OP_SUB)&&hr_word_to_ll(rb->u.w,&c)){
                    if(sub==H_OP_SUB) c=-c;
                    if(c>=-1093&&c<=1093){
                        emit_ri("ADDI",tg->reg,tg->reg,(int)c);
                        return tg->reg;
                    }
                }
                if(sub==H_OP_MUL&&hr_word_to_ll(rb->u.w,&c)){
                    if(c!=0&&c!=1&&c!=-1&&mul_chain_cost(c)<=12){
                        int t=tacq();
                        mul_const_into(t,tg->reg,c<0?-c:c);
                        if(c<0) emit_rr("SUB",t,ZERO,t);
                        emit_ri("ADDI",tg->reg,t,0);
                        CG.TDN=0;
                        return tg->reg;
                    }
                }
            }
            if(fast_int_ok&&is_bin&&rsame&&rb){
                int sub=rhs->sub;
                if(sub==H_OP_ADD||sub==H_OP_SUB){
                    int b=hr_emit_expr(rb);
                    emit_rr(sub==H_OP_ADD?"ADD":"SUB",tg->reg,tg->reg,b);
                    CG.TDN=0;
                    return tg->reg;
                }
            }
            if(rop==H_LOCAL){
                LocVar *sv=&CG.LOC[rhs->u.slot];
                int tm=0, arr=0;
                if(sv){
                    int rf=0, lf=0;
                    if(rhs->ty) rf=type_is_float_t(rhs->ty);
                    if(lvty) lf=type_is_float_t(lvty);
                    if(rf!=lf) tm=1;
                    if(type_kind(lvty)==TY_PTR||type_kind(lvty)==TY_ARRAY) tm=0;
                    if(sv->adt&&type_kind(sv->adt)==TY_ARRAY) arr=1;
                    if(!tm&&!arr&&!sv->spilled&&sv->reg>0){
                        if(sv->reg!=tg->reg) emit_ri("ADDI",tg->reg,sv->reg,0);
                        return tg->reg;
                    }
                }
            }
        }
    }
    v=hr_emit_expr(rhs);
    d1=CG.TDN;
    {
        Type *rt=rhs->ty;
        int rf=0, lf=0, rsafe;
        if(rt) rf=type_is_float_t(rt);
        if(lvty) lf=type_is_float_t(lvty);
        rsafe=hr_assign_rsafe(rop);
        if(rf!=lf&&lvty&&rsafe){
            int conv=1;
            if(type_kind(lvty)==TY_PTR||type_kind(lvty)==TY_ARRAY) conv=0;
            if(conv){
                if(type_kind(lvty)==TY_BOOL) v=emit_ftruth(v,d1);
                else v=emit_fcvt_raw(v,lf?1:0,d1);
            }
        }
    }
    if(direct_local){
        LocVar *l=&CG.LOC[lv->u.slot];
        if(l->spilled) store_off(v,8,l->off,l->adt);
        else if(l->reg!=v) emit_ri("ADDI",l->reg,v,0);
    } else if(direct_global){
        if(!dg){ fprintf(stderr,"trirv_cc: internal: HIR 赋值全局缺失\n"); exit(1); }
        store_glob(v,dg);
    } else {
        int pa=hr_emit_expr(lv);
        store_mem(v,pa,0,lvty);
    }
    CG.TDN=d1;
    if(lvty&&type_kind(lvty)==TY_BITINT){
        if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI",c,v,0); v=c; }
        bitint_canon_t(lvty,v);
    }
    v=bool_canon_value(lvty,v);
    return v;
}

static int hr_emit_compound_val(HirNode *n){
    /* legacy 自更新通道返回 tg->reg raw（eval_store 11832/11851 实读）——cv0 的
     * `ADDI a1,a0,0` 是外层 store（r=a1 ← x=a0 的值），不是物化。value 纪律 = raw。 */
    return hr_emit_compound_raw(n);
}

/* F3-a-18 SMALL-3：语句位置 ++/-- 的发射，逐条镜像 eval_store 的 N_PREINC/N_POSTINC
 * （局部常驻/落栈、全局、成员三种左值 × 前置/后置；整型步长 1 由 inc_step_add 给出）。 */
/* RFC-M4-03：值位置 ++/-- 的发射器 = 语句位置同一序列 + 结果寄存器返回值
 * （post 各分支结果 = 装载出的旧值 oldv；pre = 自增后的新值 r）。指令序列与
 * 语句位置零差异（hir_dual 片 2a 已证镜像）；语句位置调用点丢弃返回值。 */
static int hr_emit_incdec_val(HirNode *lv, int post, int d){
    /* T0c-2 片 2a：指针 ++/-- 步长按 pointee 缩放（镜像 inc_step_add 的规则——
     * p++ 曾被 X1 生产者错编成 +1 的同一根因面，HIR 发射器侧补齐）；
     * lv->ty 就是左值对象类型（int* 的 type_base = int，es=8）。 */
    if(lv->ty){
        /* 对象类型：H_LOCAL 的 ty 就是对象类型；H_SYM/H_MEMBER 的 ty 是「指向对象的
         * 指针」（hir.h 契约），先剥一层。对象本身是指针才缩放（int 全局 g++ 步长 1、
         * int* 全局 gp++ 步长 8、p->n++ 步长 1、p->p++ 步长 8）。 */
        Type *obj=(lv->op==H_LOCAL)?lv->ty:type_base(lv->ty);
        if(obj&&type_is_ptr_t(obj)){
            Type *et=type_base(obj);
            int es=et?(int)type_size(et):8; if(es<=0) es=8;
            d*=es;
        }
    }
    Type *ty=lv->ty?type_base(lv->ty):NULL;
    if(lv->op==H_LOCAL){
        LocVar *v=&CG.LOC[lv->u.slot];
        if(!v->spilled){
            if(post){
                int oldv=tacq();
                emit_ri("ADDI", oldv, v->reg, 0);
                emit_ri("ADDI", v->reg, v->reg, d);
                return oldv;
            } else {
                int r=tacq();
                emit_ri("ADDI", v->reg, v->reg, d);
                emit_ri("ADDI", r, v->reg, 0);
                if(v->adt&&type_kind(v->adt)==TY_BITINT) bitint_canon_t(v->adt,r);
                return bool_canon_value(v->adt,r);
            }
        }
        if(post){
            int oldv=tacq();
            load_off(oldv,8,v->off,v->adt);
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            store_off(r2,8,v->off,v->adt);
            return oldv;
        } else {
            int r=tacq();
            load_off(r,8,v->off,v->adt);
            emit_ri("ADDI", r, r, d);
            store_off(r,8,v->off,v->adt);
            if(v->adt&&type_kind(v->adt)==TY_BITINT) bitint_canon_t(v->adt,r);
            return bool_canon_value(v->adt,r);
        }
    }
    if(lv->op==H_SYM){
        Global *g=global_find(lv->u.symref->name);
        if(!g){ fprintf(stderr,"trirv_cc: internal: HIR incdec 全局缺失\n"); exit(1); }
        if(post){
            int oldv=tacq();
            load_glob(oldv,g);
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            store_glob(r2,g);
            return oldv;
        } else {
            int r=tacq();
            load_glob(r,g);
            emit_ri("ADDI", r, r, d);
            store_glob(r,g);
            return r;
        }
    }
    if(lv->op==H_MEMBER){
        int pa=hr_emit_expr(lv);
        if(post){
            int oldv=tacq();
            if(ty) load_mem(oldv,pa,0,ty); else load_mem(oldv,pa,0,slot_int_t());
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            if(ty) store_mem(r2,pa,0,ty); else store_mem(r2,pa,0,slot_int_t());
            return oldv;
        } else {
            int r=tacq();
            if(ty) load_mem(r,pa,0,ty); else load_mem(r,pa,0,slot_int_t());
            emit_ri("ADDI", r, r, d);
            if(ty) store_mem(r,pa,0,ty); else store_mem(r,pa,0,slot_int_t());
            return r;
        }
    }
    if(lv->op==H_INDEX||(lv->op==H_BIN&&lv->sub==-2)){
        int pa=hr_emit_expr(lv);
        if(post){
            int oldv=tacq();
            if(ty) load_mem(oldv,pa,0,ty); else load_mem(oldv,pa,0,slot_int_t());
            int r2=tacq();
            emit_ri("ADDI", r2, oldv, d);
            if(ty) store_mem(r2,pa,0,ty); else store_mem(r2,pa,0,slot_int_t());
            return oldv;
        } else {
            int r=tacq();
            if(ty) load_mem(r,pa,0,ty); else load_mem(r,pa,0,slot_int_t());
            emit_ri("ADDI", r, r, d);
            if(ty) store_mem(r,pa,0,ty); else store_mem(r,pa,0,slot_int_t());
            if(ty) bitint_canon_t(ty,r);
            return bool_canon_value(ty,r);
        }
    }
    fprintf(stderr,"trirv_cc: internal: HIR incdec 左值形态未接 op=%d\n",lv->op); exit(1);
    return 0; /* 不可达 */
}

/* 表达式 IR → 机械发射：镜像 eval / eval_leaf / eval_bin 的整数路径。 */
/* T0c-2 片 2b：指针算术的 H_BIN 三分支（镜像 eval_bin，cc.c:11627-11680）——
 * 恰一侧指针的 ± 按元素大小缩放（静态 es 走 load_imm(SCRATCH,es)+MUL；缩放结果
 * 不落基址寄存器的临时规则同源），ptr-ptr 的 - 先 SUB 后 DIV。a/b 已求值、d0 为
 * 进入 hr_emit_expr 时的 TDN 水位；不适用返回 -1，适用返回目的寄存器。
 * （T-M3-03 函数边界拆分：hr_emit_expr 500 行棘轮，发射顺序不变。） */
static int hirl_is_rec(Type *adt);

/* S18：浮点节点发射助手——逐条镜像 legacy 的 float 分支（eval_bin / eval_cast /
 * eval_leaf N_UN / N_RETURN），复用既有 F 指令包装与临时水位；不另写一套算法。 */
static int hr_is_implicit_i2f(HirNode *x){
    return x&&x->op==H_CONV&&x->sub==H_CONV_I2F&&x->u.slot==2;
}
static int hr_emit_fun(HirNode *n){
    int a=hr_emit_expr(n->a);
    int d=dstof(a);                       /* 同 eval_leaf N_UN：先取得可写目标槽 */
    if(n->sub==H_OP_NEG){
        d=emit_fneg_raw(a,CG.TDN);        /* TF40 符号 trit 翻转，保 -0.0 */
        return d;
    }
    fprintf(stderr,"trirv_cc: internal: HIR 未知浮点一元 op=%d\n",n->sub);
    exit(1);
}
static int hr_emit_fbin(HirNode *n){
    int d0=CG.TDN;
    int li=hr_is_implicit_i2f(n->a), ri=hr_is_implicit_i2f(n->b);
    int a=hr_emit_expr(li?n->a->a:n->a);
    int b=hr_emit_expr(ri?n->b->a:n->b);
    int ra=a, rb=b, fa, fb, so, d;
    /* 镜像 eval_bin 混合转换：两操作数先求值，整数侧在 d0+2 转 raw */
    if(li) ra=emit_fcvt_raw(a,1,d0+2);
    else if(ri) rb=emit_fcvt_raw(b,1,d0+2);
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F arithmetic without raw-move slot\n"); exit(2); }
    fa=facq(); fb=facq();
    if(fa<0||fb<0){
        fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F arithmetic > %d)\n",TRV_FVAL_CAP);
        exit(2);
    }
    so=CG.FSPILL_OFF+(fa-TRV_FVAL_BASE)*8;
    store_off(ra,8,so,slot_int_t());
    if(emit_flw_v("FLW",fa,8,so)!=0){ fprintf(stderr,"internal: FLW lhs failed\n"); exit(2); }
    store_off(rb,8,so,slot_int_t());
    if(emit_flw_v("FLW",fb,8,so)!=0){ fprintf(stderr,"internal: FLW rhs failed\n"); exit(2); }
    { const char *fop = n->sub==H_OP_ADD?"FADD":n->sub==H_OP_SUB?"FSUB":
                        n->sub==H_OP_MUL?"FMUL":n->sub==H_OP_DIV?"FDIV":NULL;
      if(!fop){ fprintf(stderr,"trirv_cc: internal: HIR 浮点二元未知 op=%d\n",n->sub); exit(1); }
      if(emit_farith_v(fop,fa,fa,fb)!=0){ fprintf(stderr,"internal: F arithmetic emit failed\n"); exit(2); } }
    if(emit_fsw_v("FSW",fa,8,so)!=0){ fprintf(stderr,"internal: FSW result failed\n"); exit(2); }
    d=CG.TPOOL[d0];
    load_off(d,8,so,slot_int_t());
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}
static int hr_emit_fcmp(HirNode *n){
    int d0=CG.TDN;
    int li=hr_is_implicit_i2f(n->a), ri=hr_is_implicit_i2f(n->b);
    int a=hr_emit_expr(li?n->a->a:n->a);
    int b=hr_emit_expr(ri?n->b->a:n->b);
    int ra=a, rb=b, fa, fb, so, d, swap=0, negate=0;
    const char *fop;
    if(li) ra=emit_fcvt_raw(a,1,d0+2);
    else if(ri) rb=emit_fcvt_raw(b,1,d0+2);
    if(CG.FSPILL_OFF<0){ fprintf(stderr,"internal: F comparison without raw-move slot\n"); exit(2); }
    fa=facq(); fb=facq();
    if(fa<0||fb<0){
        fprintf(stderr,"UNSUPPORTED: freg pool exhausted (nested F comparison > %d)\n",TRV_FVAL_CAP);
        exit(2);
    }
    so=CG.FSPILL_OFF+(fa-TRV_FVAL_BASE)*8;
    store_off(ra,8,so,slot_int_t());
    if(emit_flw_v("FLW",fa,8,so)!=0){ fprintf(stderr,"internal: FLW cmp lhs failed\n"); exit(2); }
    store_off(rb,8,so,slot_int_t());
    if(emit_flw_v("FLW",fb,8,so)!=0){ fprintf(stderr,"internal: FLW cmp rhs failed\n"); exit(2); }
    switch(n->sub){
    case H_CMP_LT: fop="FLT"; break;
    case H_CMP_GT: fop="FLT"; swap=1; break;
    case H_CMP_LE: fop="FLE"; break;
    case H_CMP_GE: fop="FLE"; swap=1; break;
    case H_CMP_EQ: fop="FEQ"; break;
    default:       fop="FEQ"; negate=1; break;   /* H_CMP_NE */
    }
    d=CG.TPOOL[d0];
    if(emit_fcmp_v(fop,d,swap?fb:fa,swap?fa:fb)!=0){ fprintf(stderr,"internal: F compare emit failed\n"); exit(2); }
    if(negate) emit_ri("SLTIU",d,d,1);
    frel(); frel();
    CG.TDN=d0+1;
    return d;
}
static int hr_ret_conv_needed(HirNode *a){
    if(!a||!a->ty||!CG.FUNC_RET_ADT||CG.FUNC_RET_BOOL) return 0;
    return type_is_float_t(a->ty)!=type_is_float_t(CG.FUNC_RET_ADT);
}

/* 聚合体 ABI 批 A：sret 函数的聚合返回——寄存器序镜像 legacy N_RETURN 第一分支：tacq#1 =
 * 缓冲（__sretptr 的值），tacq#2 = 源地址（旧路径 addr_of(expr)），copy_words(缓冲←源)，
 * a0 = 缓冲。源地址三种形态：H_LOCAL（局部聚合槽 = 首地址）；H_CALL（聚合返回的调用 =
 * 被调方写入的暂存缓冲地址——不开 A0_DIRECT，结果拷进临时；活跃的缓冲指针临时由调用序列
 * 经跨调用区保存/恢复）；H_MEMBER（W2.2-S11：聚合体成员值 = H_MEMBER 地址，镜像
 * addr_of(N_MEMBER)）。
 * DEF-HIR-RET-SRET-CALL-01（2026-12-20）：此前调用形态落进「调用直接 return」分支，直返被调方
 * 缓冲（已死帧）的 a0，本函数从未往调用方给的返回缓冲写——与旧路径 ABI 不自洽、字节不同。
 * 返回 1 = 已处理（聚合返回）；0 = 非聚合 / 形态未接（调用方走标量路径）。
 * （T-M3-03 边界拆分：hr_emit_expr 500 行棘轮。） */
static int hr_emit_sret_ret(HirNode *a){
    if(!(CG.FUNC_SRET && a->ty && hirl_is_rec(a->ty))) return 0;
    if(a->op != H_LOCAL && a->op != H_CALL && a->op != H_MEMBER
       && !(a->op==H_BIN&&a->sub==-9)) return 0;
    {
        int bp = tacq();
        int r;
        load_off(bp, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t());
        r = hr_emit_expr(a);
        copy_words(bp, r, CG.FUNC_RET_BYTES);
        emit_ri("ADDI",10,bp,0);
    }
    return 1;
}

/* 标量返回的窄化/归一/落 a0（gen_stmt N_RETURN 尾段同形；T-M3-03 边界拆分：
 * hr_emit_expr 500 行棘轮）。S18：补返值整浮转换与浮点→_Bool 的 emit_ftruth，
 * 次序逐条镜像 legacy N_RETURN（ret_conv → 窄化 → bool 真值 → bool 归一 → a0）。 */
static void hr_emit_ret_narrow(HirNode *a, int r){
    Type *at=a?a->ty:NULL;
    if(hr_ret_conv_needed(a))
        r=emit_fcvt_raw(r,type_is_float_t(CG.FUNC_RET_ADT),CG.TDN);
    if(ret_narrow_needed()){
        int rk=type_kind(CG.FUNC_RET_ADT);
        if(rk==TY_CHAR||rk==TY_TBOOL) mod_floor_imm(r,243);
    }
    if(CG.FUNC_RET_BOOL&&at&&type_is_float_t(at))
        r=emit_ftruth(r,CG.TDN);
    if(CG.FUNC_RET_BOOL) r=bool_canon_value(type_basic(CX.types,TY_BOOL),r);
    if(r!=10) emit_ri("ADDI",10,r,0);
}

static int hr_emit_ptrarith(HirNode *n, int a, int b, int d0){
    Type *lt=n->a?n->a->ty:NULL, *rt=n->b?n->b->ty:NULL;
    int lptr=hir_ptr_arith(lt), rptr=hir_ptr_arith(rt);
    /* DEF-HIR-ICMP-PTRGT-01（2026-12-21）：sub 只在 BIN 节点上是 HirBinOp，ICMP 的是 HirCmpOp——
     * H_CMP_GT 与 H_OP_SUB 同值、H_CMP_LE 与 H_OP_ADD 同值；两个指针的 p > q 作值时曾按指针差发射。 */
    if(n->op!=H_BIN) return -1;
    if(!((n->sub==H_OP_ADD||n->sub==H_OP_SUB)&&(lptr!=rptr))
       &&!(n->sub==H_OP_SUB&&lptr&&rptr)) return -1;
    if((n->sub==H_OP_ADD||n->sub==H_OP_SUB)&&(lptr!=rptr)){
        int base=lptr?a:b, idx=lptr?b:a;
        Type *pt=lptr?lt:rt;
        Type *et=type_base(pt);
        int es=et?(int)type_size(et):8; if(es<=0) es=8;
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        int t=idx;      /* DEF-HIR-LOOPIDX-SUM-01（2026-12-20）：元素大小为 1 时没有乘法块，t 就是下标寄存器
                           （此前停在 d——镜像 eval_bin 的通用尾 ADD d,a,b；单条指令读 base 与 idx、写 d，
                           d 与二者重合也无妨）。 */
        if(es!=1){
            load_imm(SCRATCH,es);
            if(in_tpool(idx)) t=idx;
            else t=(d==base)?tacq():d;
            emit_rr("MUL", t, idx, SCRATCH);
        }
        if(lptr) emit_rr(n->sub==H_OP_ADD?"ADD":"SUB", d, base, t);
        else emit_rr("ADD", d, t, base);
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
        CG.TDN=d0+1;
        return d;
    }
    {
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        emit_rr("SUB", d, a, b);
        { Type *et=type_base(lt); int es=et?(int)type_size(et):8; if(es<=0) es=8;
          if(es!=1){ load_imm(SCRATCH,es); emit_rr("DIV", d, d, SCRATCH); } }
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
        CG.TDN=d0+1;
        return d;
    }
}

/* T-M3-03 函数边界拆分（test66 批）：H_S_STORE 语句发射整体迁出 hr_emit_expr
 * （棘轮 509 → ≤500）；块体逐行原样搬移，发射顺序不变。 */
static int hr_emit_store_stmt(HirNode *n){
    if(n->sub==2){
        int r, tb=CG.INIT_TDN_BASE;
        CG.TDN=tb; r=hr_emit_expr(n->b);
        store_off(r,8,n->u.slot,n->ty);
        CG.TDN=tb;
        return 0;
    }
    if(n->sub==3){
        LocVar *v=&CG.LOC[n->a->u.slot];
        int i, sz=(int)type_size(v->adt);
        for(i=0;i<sz;i++) store_off(0,8,v->off+i,slot_char_t());
        return 0;
    }
    if(n->sub==4||n->sub==6){
        Type *arr=n->ty, *el=arr;
        int es, cap, ncopy, sa, ch, b;
        while(el&&type_kind(el)==TY_ARRAY) el=type_base(el);
        es=el?(int)type_size(el):1; if(es<=0) es=1;
        cap=arr?(int)type_size(arr)/es:0;
        ncopy=(int)n->quals; if(ncopy>cap) ncopy=cap;
        if(n->sub==4) CG.TDN=CG.INIT_TDN_BASE;   /* gen_init_at 串项：从 CG.INIT_TDN_BASE 起保留水位泄漏 */
        sa=tacq();
        emit_ri_sym("ADDI",sa,ZERO,n->b->u.symref->name);
        for(b=0;b<ncopy;b++){
            ch=tacq();
            emit_ldst("LB",ch,b,sa);
            store_off(ch,8,n->u.slot+b,slot_char_t());
        }
        if(n->sub==6) CG.TDN=0;                  /* N_DECL 直接串声明分支：复制后归零（legacy 12962） */
        for(b=ncopy;b<cap;b++) store_off(0,8,n->u.slot+b,slot_char_t());
        return 0;
    }
    if(n->sub==5){
        int r, dst, tb=CG.INIT_TDN_BASE;
        CG.TDN=tb;
        r=hr_emit_expr(n->b);
        dst=tacq();
        addr_add_off(dst,8,n->u.slot);
        copy_words(dst,r,(long long)type_size(n->ty));
        CG.TDN=tb;
        return 0;
    }
    if(n->sub!=1&&n->a->op==H_SYM){
        CG.TDN=0;
        /* 全局左值：镜像 store_glob——ADDI SCRATCH, ZERO, g 后 store_mem（地址用 SCRATCH，
         * 不占临时池，与旧路径逐字节一致）；_Bool 左值镜像 eval_store 末尾的归一。 */
        int v=hr_emit_expr(n->b);
        Type *sty=n->a->ty?type_base(n->a->ty):NULL;
        emit_ri_sym("ADDI",SCRATCH,ZERO,n->a->u.symref->name);
        store_mem(v,SCRATCH,0,sty?sty:slot_int_t());
        if(!n->c) bool_canon_value(sty,v);
        CG.TDN=0;
        return 0;
    }
    if(n->a->op!=H_LOCAL||n->sub==1){
        /* 成员左值：镜像 eval_store 的 N_INDEX/N_MEMBER 分支——先求值、再取地址、存完释放
         * 地址临时（CG.TDN=d1）；地址序列 = rwcopy(基址) + addr_add_off(成员偏移)。 */
        CG.TDN=0;
        int v=hr_emit_expr(n->b);
        int d1=CG.TDN;
        int pa=hr_emit_expr(n->a);
        Type *sty=n->a->ty?type_base(n->a->ty):NULL;
        store_mem(v,pa,0,sty?sty:slot_int_t());
        CG.TDN=d1;                              /* 先丢地址临时再归一（与 eval_store 同序） */
        if(!n->c&&sty&&type_kind(sty)==TY_BITINT){
            if(!in_tpool(v)){ int c=tacq(); emit_ri("ADDI",c,v,0); v=c; }
            bitint_canon_t(sty,v);
        }
        if(!n->c) bool_canon_value(sty,v);      /* 赋值语句：镜像 eval_store 的 _Bool 归一；声明初始化不做 */
        CG.TDN=0;
        return 0;
    }
    {
        LocVar *v=&CG.LOC[n->a->u.slot];
        CG.TDN=0;
        /* DEF-HIR-LOCALCST-01（2026-12-18）：常量直写捷径的双口径——decl-init（n->c 标记）
         * legacy 直写不分类型（gen_stmt 的 N_DECL init：load_imm128 直落目标寄存器）；
         * 赋值则指针目标走通用两步（fast_int_ok 不含指针：prev=0 物化+拷贝）。
         * libc_whitebox 的 prev=0 与 hir_dual 的 int *q=0 两例分别钉住两侧。 */
        if(!v->spilled&&n->b->op==H_CONST&&n->b->sub!=-1
           &&(n->c||!(v->adt&&type_is_ptr_t(v->adt)))){ load_imm128(v->reg,hr_wide_of(n->b->u.w)); return 0; }
        if(v->spilled&&n->b->op==H_CONST&&n->b->sub!=-1){          /* 有调用时局部强制落栈：镜像通用初始化路径 */
            int r=hr_emit_const(hr_wide_of(n->b->u.w));
            store_off(r,8,v->off,v->adt);
            if(!n->c) bool_canon_value(v->adt,r);
            CG.TDN=0;
            return 0;
        }
        /* DEF-HIR-LOCALCST-01 同族：x=x±… 捷径只对非指针目标——legacy 的 fast_int_ok
         * 不含指针（指针目标走通用 eval_bin 的缩放分支），HIR 捷径曾对指针直发裸 ADD。 */
        if(!v->spilled&&!(v->adt&&type_is_ptr_t(v->adt))&&n->b->op==H_BIN
           && (n->b->sub==H_OP_ADD||n->b->sub==H_OP_SUB)
           && n->b->a->op==H_LOCAL&&n->b->a->u.slot==n->a->u.slot){
            HirNode *rhs=n->b->b;               /* 镜像 eval_store 的 x=x±c / x=x±y 捷径 */
            if(rhs->op==H_BIN&&hr_is_compound_sub(rhs->sub)){
                /* test66 小批：复合 rhs（s += (k+=10)）——raw 更新内层后就地 ADD 外层（cv2） */
                int kb=hr_emit_compound_raw(rhs);
                emit_rr(hr_bin_insn(n->b->sub),v->reg,v->reg,kb);
                CG.TDN=0;
                return 0;
            }
            if(rhs->op==H_CONST&&rhs->sub!=-1){
                long long c=(long long)hr_wide_of(rhs->u.w);
                if(n->b->sub==H_OP_SUB) c=-c;
                if(c>=-1093&&c<=1093){ emit_ri("ADDI",v->reg,v->reg,(int)c); return 0; }
                /* DEF-HIR-BIGADD-01（③，2026-12-18）：越界常量镜像旧路径 x=x op y 的原地加
                 * ——常量池装载 + 就地 ADD/SUB；此前掉通用存储路径（重复求 x + 结果回拷，
                 * 多一至两条 ADDI）。判据侧同步放行（hir_self_update_ok 去 |c|≤1093 界）。 */
                { int b=hr_emit_const(hr_wide_of(rhs->u.w));
                  emit_rr(hr_bin_insn(n->b->sub),v->reg,v->reg,b);
                  CG.TDN=0;
                  return 0; }
            } else {
                int b=hr_emit_expr(rhs);
                emit_rr(hr_bin_insn(n->b->sub),v->reg,v->reg,b);
                CG.TDN=0;
                return 0;
            }
        }
        {   /* 通用存储：镜像 N_DECL/N_ASSIGN 的通用路径（求值→落寄存器或槽） */
            int r;
            CG.TDN=0;
            r=hr_emit_expr(n->b);
            /* 聚合体 ABI 批 B：聚合目标 = 从源地址整块拷贝（12790 同形——decl-init
               `struct P p = mk(5)` 的调用结果寄存器里是缓冲地址）。 */
            if(v->adt&&hirl_is_rec(v->adt)){
                int dst=tacq();
                addr_add_off(dst,8,v->off);
                copy_words(dst,r,(long long)type_size(v->adt));
            }
            else if(v->spilled) store_off(r,8,v->off,v->adt);
            else if(v->reg!=r) emit_ri("ADDI",v->reg,r,0);
            if(v->spilled&&!n->c) bool_canon_value(v->adt,r);
            CG.TDN=0;
            return 0;
        }
    }
}

static int hr_emit_vaarg(HirNode *n){
    int d0=CG.TDN, pa, c, v;
    pa=hr_emit_expr(n->a);
    c=tacq(); v=tacq();
    emit_ldst("LW", c, 0, pa);
    load_mem(v, c, 0, n->ty);
    emit_ri("ADDI", c, c, 8);   /* TF40：字=8 tryte（旧 45-trit 是 9——va_arg 第二变参起全错，串修复主根因） */
    emit_ldst("SW", c, 0, pa);
    emit_ri("ADDI", CG.TPOOL[d0], v, 0);
    CG.TDN=d0+1;
    return CG.TPOOL[d0];
}
static int hr_emit_vastmt(HirNode *n){
    if(n->op==H_S_VASTART){
        LocVar *ab=findloc("__argbase");
        int pa, r;
        if(!ab){ fprintf(stderr,"trirv_cc: internal: va_start outside variadic function\n"); exit(1); }
        CG.TDN=0;
        pa=hr_emit_expr(n->a);
        r=tacq();
        load_off(r, 8, ab->off, slot_int_t());
        if(CG.NFIXED) emit_ri("ADDI", r, r, CG.NFIXED*8);
        emit_ldst("SW", r, 0, pa);
        emit_ri("ADDI", r, ZERO, 0);
        CG.TDN=0;
    } else {
        CG.TDN=0;
        { int r=tacq(); emit_ri("ADDI", r, ZERO, 0); }
        CG.TDN=0;
    }
    return 0;
}
static int hr_emit_expr(HirNode *n){
    if(!n){ fprintf(stderr,"trirv_cc: internal: HIR null expr\n"); exit(1); }
    if(n->op==H_VAARG) return hr_emit_vaarg(n);
    if(n->op==H_S_VASTART||n->op==H_S_VAEND) return hr_emit_vastmt(n);
    if(n->op==H_CONST){
        if(n->sub==-1){ int r=tacq(); load_imm128(r,hr_wide_of(n->u.w)); return r; }  /* sizeof 折叠：不走常量缓存 */
        return hr_emit_const(hr_wide_of(n->u.w));
    }
    if(n->op==H_INCDEC){
        /* RFC-M4-03：值位置 ++/--——发射序列与语句位置同一套（hr_emit_incdec_val），
         * 结果 = 后置旧值 / 前置新值。 */
        return hr_emit_incdec_val(n->a, n->sub==2, n->u.slot);
    }
    if(n->op==H_UN){
        int a=hr_emit_expr(n->a);
        int d=dstof(a);                            /* 一元不原地改写操作数（同 eval_leaf） */
        if(n->sub==H_OP_NEG) emit_rr("SUB", d, ZERO, a);
        else if(n->sub==H_OP_LNOT) emit_ri("SLTIU", d, a, 1);
        else if(n->sub==H_OP_NOT) emit_rr1("TNOT", d, a);
        else { fprintf(stderr,"trirv_cc: internal: HIR 未知一元 op=%d\n",n->sub); exit(1); }
        return d;
    }
    if(n->op==H_FUN) return hr_emit_fun(n);
    if(n->op==H_FBIN) return hr_emit_fbin(n);
    if(n->op==H_FCMP) return hr_emit_fcmp(n);
    if(n->op==H_LOCAL){
        LocVar *v=&CG.LOC[n->u.slot];
        if(v->spilled){
            /* 聚合体 ABI 批 A：聚合槽值语境 = 首地址（镜像 legacy 11184/11208）。 */
            if(v->adt&&hirl_is_rec(v->adt)){ int d=tacq(); addr_add_off(d,8,v->off); return d; }
            int d=tacq(); load_off(d,8,v->off,v->adt); return d;
        }
        return v->reg;
    }
    if(n->op==H_FRAME){
        /* &局部变量：镜像 addr_of 的 N_VAR 落栈分支——tacq 后 addr_add_off(r, s0, off)。
         * 契约里 H_FRAME 的 slot 是帧槽号；当前尚无帧槽表，槽号即 CG.LOC 下标（同 H_LOCAL）。 */
        LocVar *v=&CG.LOC[n->u.slot];
        int r=tacq();
        addr_add_off(r,8,v->off);
        return r;
    }
    if(n->op==H_CALL){
        HirCall *c=n->u.call;
        int indirect=(n->sub==1);
        const char *name=(n->a&&n->a->op==H_SYM&&n->a->u.symref)?n->a->u.symref->name:NULL;
        int d0=CG.TDN, i, a0ix=-1, r;
        int direct_here=CG.A0_DIRECT;
        if(!c||(!indirect&&!name)){ fprintf(stderr,"trirv_cc: internal: HIR 调用缺被调名\n"); exit(1); }
        int sn=indirect?-1:syscall_no(name);
        /* W2.2-S4：变参被调方强制慢路径（镜像 eval_call 的 fast 判据里的「非变参」一条）——被调方从参数块
         * 读定参、va_start 读参数块基址（t6），实参必须整块暂存后再装载。 */
        int nreg=8-(c->sret_buf?1:0);          /* 寄存器窗口：sret 占 a0（镜像 eval_call 的 abase） */
        int fast=(!indirect)&&(sn<0)&&!(name&&fn_is_variadic(name))&&c->nargs<=nreg;
        /* 聚合体 ABI 批 B：聚合实参强制慢路径（12105 同形：struct 实参必须传地址）；
           sret 不强制——全标量实参走 fast（legacy 12107 无 sret 排除，缓冲单条直达 a0）。 */
        for(i=0;i<c->nargs&&fast;i++)
            if(c->args[i]->op!=H_CONST||c->args[i]->sub==-1){
                if(c->args[i]->op!=H_LOCAL) fast=0;
                else { LocVar *av=&CG.LOC[c->args[i]->u.slot];
                       if(av->adt&&hirl_is_rec(av->adt)) fast=0; }
            }
        CG.A0_DIRECT=0;
        for(i=0;i<d0;i++) store_off(CG.TPOOL[i],8,CG.CSAVE_OFF+i*8,slot_int_t());
        if(fast){
            for(i=0;i<c->nargs;i++){
                HirNode *a=c->args[i];
                if(a->op==H_CONST){ load_imm128(10+(c->sret_buf?1:0)+i,hr_wide_of(a->u.w)); continue; }
                if(a->op==H_LOCAL){
                    LocVar *v=&CG.LOC[a->u.slot];
                    if(!v->spilled&&v->reg>0){ if(v->reg!=10+(c->sret_buf?1:0)+i) emit_ri("ADDI",10+(c->sret_buf?1:0)+i,v->reg,0); }
                    else load_off(10+(c->sret_buf?1:0)+i,8,v->off,v->adt);
                    continue;
                }
            }
            /* sret 缓冲单条直达 a0（12151 同形：addr_add_off(10, 8, SRET_BASE+off)） */
            if(c->sret_buf) addr_add_off(10, 8, CG.LOC[c->sret_buf->u.slot].off);
            emit_jal(RA,name);
        } else {
            /* F3-a 第十二片：慢路径——镜像 eval_call 的 else 分支。每个实参在 d0 水位下求值后
             * 写进本调用深度的暂存块（ARG_OFF + argblk*ARG_SZ；F3-a-17 起表达式位置的调用
             * 允许嵌套，深度由 CG.HIR_CALL_DEPTH 按发射期嵌套计数镜像 NodeCallExt.argblk），
             * 再统一 load_off 进 a0.. 寄存器发 JAL。 */
            int arg_stage=CG.ARG_OFF + CG.HIR_CALL_DEPTH*CG.ARG_SZ;
            CG.HIR_CALL_DEPTH++;
            for(i=0;i<c->nargs;i++){
                int r;
                CG.TDN=d0;
                r=hr_emit_expr(c->args[i]);
                store_off(r,8,arg_stage+i*8,slot_int_t());
                CG.TDN=d0;
            }
            CG.HIR_CALL_DEPTH--;
            if((sn<0)&&(indirect||(name&&fn_is_variadic(name))||c->nargs>nreg)) addr_add_off(T6,8,arg_stage);      /* 镜像 eval_call 的 need_block（间接/变参/>窗口） */
            for(i=0;i<c->nargs&&i<nreg;i++) load_off(10+(c->sret_buf?1:0)+i,8,arg_stage+i*8,slot_int_t());
            /* 聚合体 ABI 批 B：sret 缓冲单条直达 a0——次序镜像 legacy 12209：实参装载
               之后才发 a0（此前放在装载前，type_whitebox 的 arena_mark 双轨差一序）。 */
            if(c->sret_buf) addr_add_off(10, 8, CG.LOC[c->sret_buf->u.slot].off);
            if(indirect){
                /* F3-a-19 SMALL-4：被调地址在实参装载后求值（镜像 call_target_reg）；t6 被参数
                 * 块基址占用时先挪走再重建（与 eval_call 同序）。 */
                int tr=hr_emit_expr(n->a);
                if(tr==T6){ int t2=tacq(); emit_ri("ADDI",t2,T6,0); addr_add_off(T6,8,arg_stage); tr=t2; }
                emit_jalr0(RA,tr);
            } else if(sn>=0){ load_imm(A7,sn); emit0("ECALL"); }   /* 镜像 eval_call：syscall 固定慢路径 + ECALL */
            else emit_jal(RA,name);
        }
        CG.A0_DIRECT=direct_here;
        for(i=0;i<d0;i++) if(CG.TPOOL[i]==10){ a0ix=i; break; }
        for(i=0;i<d0;i++) if(i!=a0ix) load_off(CG.TPOOL[i],8,CG.CSAVE_OFF+i*8,slot_int_t());
        r=tacq();
        if(!CG.A0_DIRECT) emit_ri("ADDI",r,10,0);
        if(a0ix>=0&&!CG.A0_DIRECT) load_off(10,8,CG.CSAVE_OFF+a0ix*8,slot_int_t());
        return r;
    }
    if(n->op==H_S_SEQ){
        if(n->a) hr_emit_expr(n->a);
        if(n->b) hr_emit_expr(n->b);
        return 0;
    }
    if(n->op==H_S_EVAL){
        CG.TDN=0;
        if(n->a&&(n->a->op==H_LOCAL||n->a->op==H_SYM||n->a->op==H_MEMBER
                  ||n->a->op==H_INDEX||(n->a->op==H_BIN&&n->a->sub==-2))
           &&(n->sub==1||n->sub==2)){
            (void)hr_emit_incdec_val(n->a,n->sub==2,n->u.slot);   /* F3-a-18 SMALL-3：语句位置 ++/-- */
            CG.TDN=0;
            return 0;
        }
        hr_emit_expr(n->a);
        CG.TDN=0;
        return 0;
    }
    if(n->op==H_S_SWITCH){
        int cv=hr_emit_expr(n->a), cbase=CG.TDN, hasdef=0;
        int ncase=hr_sw_walk(n->b,0,0,NULL,0,0,NULL,&hasdef);
        char *end=newlbl("swend"), *deflbl=hasdef?newlbl("swdef"):NULL;
        char **clbl=malloc(sizeof(char*)*(size_t)(ncase?ncase:1));
        if(!clbl){ fprintf(stderr,"trirv_cc: out of memory（switch）\n"); exit(125); }
        hr_sw_walk(n->b,1,0,clbl,0,0,deflbl,&hasdef);
        GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*); GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
        GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
        CG.LOOPEND[CG.NLOOP]=end;
        CG.LOOPCONT[CG.NLOOP]=(CG.NLOOP>0)?CG.LOOPCONT[CG.NLOOP-1]:NULL;
        CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
        hr_sw_walk(n->b,2,cv,clbl,0,cbase,deflbl,&hasdef);
        emit_jal(ZERO,deflbl?deflbl:end);
        CG.TDN=0;
        hr_sw_walk(n->b,3,0,clbl,0,0,deflbl,&hasdef);
        lbl(end); CG.NLOOP--;
        free(clbl);
        return 0;
    }
    if(n->op==H_S_IF){
        if(!n->c){                              /* 镜像 gen_stmt N_IF 无 else 分支 */
            char *end=newlbl("endif");
            hr_brfalse(n->a,end);
            hr_emit_expr(n->b);
            lbl(end);
        } else {
            char *els=newlbl("else"), *end=newlbl("endif");
            hr_brfalse(n->a,els);
            hr_emit_expr(n->b);
            emit_jal(ZERO,end);
            lbl(els);
            hr_emit_expr(n->c);
            lbl(end);
        }
        return 0;
    }
    if(n->op==H_S_LOOP){
        if(n->sub==H_LOOP_WHILE&&n->c){        /* for 形态：镜像 gen_stmt 的 N_FOR */
            /* DEF-FOR-ALIGN-01：旧路径 N_FOR 的标签顺序与落点——start、cont、end 依次分配，
             * 体发完落在空的 cont 标签上，step 在 cont 之后、回跳之前。少发 cont 标签，
             * 两轨的标签编号（LBLBASE）与后续 _L 号就整体错一位。 */
            char *start=newlbl("for"), *cont=newlbl("cont"), *end=newlbl("end");
            lbl(start);
            if(n->a) hr_brfalse(n->a,end);
            GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*);
            GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
            GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
            CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont; CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
            hr_emit_expr(n->b);
            lbl(cont);
            CG.TDN=0;
            hr_emit_expr(n->c);
            CG.NLOOP--;
            emit_jal(ZERO,start);
            lbl(end);
            CG.TDN=0;
            return 0;
        }
        if(n->sub==H_LOOP_WHILE){               /* 镜像 gen_stmt N_WHILE */
            char *start=newlbl("while"), *end=newlbl("end");
            lbl(start);
            if(n->a) hr_brfalse(n->a,end);
            GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*);
            GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
            GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
            CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=start;
            CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
            hr_emit_expr(n->b);
            CG.NLOOP--;
            emit_jal(ZERO,start);
            lbl(end);
        } else {                                /* 镜像 gen_stmt N_DOWHILE */
            char *start=newlbl("do"), *cont=newlbl("cont"), *end=newlbl("end");
            lbl(start);
            GROW(CG.LOOPEND,CG.CAPLOOP,CG.NLOOP,char*);
            GROW(CG.LOOPCONT,CG.CAPLOOPC,CG.NLOOP,char*);
            GROW(CG.LOOPBLK,CG.CAPLOOPB,CG.NLOOP,int);
            CG.LOOPEND[CG.NLOOP]=end; CG.LOOPCONT[CG.NLOOP]=cont;
            CG.LOOPBLK[CG.NLOOP]=CG.NBLK; CG.NLOOP++;
            hr_emit_expr(n->b);
            CG.NLOOP--;
            lbl(cont);
            hr_brtrue(n->a,start);
            lbl(end);
        }
        return 0;
    }
    if(n->op==H_S_GOTO){
        emit_jal(ZERO,n->u.sym); ngtlbl(CG.GOTOG,n->u.sym);
        return 0;
    }
    if(n->op==H_S_TAG){
        lbl(n->u.sym); ngtlbl(CG.GOTOL,n->u.sym);
        if(n->b){ CG.TDN=0; hr_emit_expr(n->b); CG.TDN=0; }
        return 0;
    }
    if(n->op==H_S_BREAK||n->op==H_S_CONTINUE){
        int isbr=(n->op==H_S_BREAK);
        if(isbr){ if(CG.NLOOP<=0){ fprintf(stderr,"break outside loop\n"); exit(1); } }
        else if(CG.NLOOP<=0||!CG.LOOPCONT[CG.NLOOP-1]){ fprintf(stderr,"continue outside loop\n"); exit(1); }
        for(int i=CG.NBLK-1;i>=CG.LOOPBLK[CG.NLOOP-1];i--)
            if(CG.BLKMARK[i]){ LocVar*m=CG.BLKMARK[i]; int r=tacq();
                load_off(r,8,m->off,slot_int_t()); emit_ri("ADDI", SP, r, 0); CG.TDN=0; break; }
        emit_jal(ZERO, isbr?CG.LOOPEND[CG.NLOOP-1]:CG.LOOPCONT[CG.NLOOP-1]);
        return 0;
    }
    if(n->op==H_S_COPY){
        /* ABI-1a：聚合体整块拷贝——镜像 eval_store 的 type_is_rec_t 分支：
         * dst=addr_of(lv)、src=addr_of(rhs)、逐字 LW/SCRATCH/SW/SCRATCH、tacq 结果位
         * 并（dst!=r 时）ADDI r,dst,0（语句结果丢弃，但指令序列必须一致）。
         * S19：u.slot=1 = 私有声明拷贝标记（镜像 legacy N_DECL 通用路径：先源值后目标槽、
         * 无结果临时；与赋值 H_S_COPY 的「先目标后源」不同）。 */
        int dst, src;
        int decl=(n->u.slot==1);
        Type *ct=n->a&&n->a->ty?type_base(n->a->ty):NULL;
        int sz=ct?(int)type_size(ct):0; if(sz<0) sz=0;
        if(decl){
            CG.TDN=0;
            src=hr_emit_expr(n->b);
            dst=hr_emit_expr(n->a);
        } else {
            dst=hr_emit_expr(n->a);
            src=hr_emit_expr(n->b);
        }
        copy_words(dst,src,sz);
        if(!decl){
            int r=tacq();
            if(dst!=r) emit_ri("ADDI",r,dst,0);
        }
        CG.TDN=0;
        return 0;
    }
    if(n->op==H_S_STORE) return hr_emit_store_stmt(n);   /* T-M3-03 拆分：块体见 hr_emit_store_stmt */
    if(n->op==H_S_RETURN){
        int r;
        CG.TDN=0;
        /* 镜像 gen_stmt 的 N_RETURN 分支序：① sret 函数的聚合返回（局部聚合 / 聚合返回的调用）
         * 先于「调用直接 return」；② call 分支要求 !ret_narrow_needed()（char/__tbool 返回不走
         * A0_DIRECT）；③ 非 call 分支做返回窄化（char/__tbool mod 243）与 _Bool 归一。 */
        if(n->a && hr_emit_sret_ret(n->a)){
            CG.TDN=0;
        } else if(n->a&&n->a->op==H_CALL&&!ret_narrow_needed()&&!hr_ret_conv_needed(n->a)){
            CG.A0_DIRECT=!CG.FUNC_RET_BOOL;
            hr_emit_expr(n->a);
            CG.A0_DIRECT=0;
        } else if(n->a){
            r = hr_emit_expr(n->a);
            hr_emit_ret_narrow(n->a,r);
        } else emit_ri("ADDI",10,ZERO,0);       /* 无值返回（void 函数）：镜像旧路径的 else 分支 */
        CG.TDN=0;
        if(CG.FUNC_EPILOGUE) emit_jal(ZERO, CG.FUNC_EPILOGUE);
        else emit_jalr0(ZERO,RA);
        return 0;
    }
    if(n->op==H_SYM){
        int r=tacq();
        emit_ri_sym("ADDI", r, ZERO, n->u.symref->name);
        return r;
    }
    if(n->op==H_LOAD){
        if(n->a&&n->a->op==H_SYM){                     /* 全局标量：镜像 load_glob */
            int d=tacq();
            emit_ri_sym("ADDI", SCRATCH, ZERO, n->a->u.symref->name);
            load_mem(d,SCRATCH,0,n->ty);
            return d;
        }
        {
            int a=hr_emit_expr(n->a);
            int d=dstof(a);
            load_mem(d,a,0,n->ty);
            return d;
        }
    }
    if(n->op==H_INDEX){
        Type *et=n->ty?type_base(n->ty):NULL;
        int base=rwcopy(hr_emit_expr(n->a));   /* F3-a-27：常量基址（s 系寄存器）不能就地累加 */
        int dbase=CG.TDN;
        int idx=hr_emit_expr(n->b);
        int es=et?(int)type_size(et):9;
        if(es<=0) es=9;
        if(es!=1){
            load_imm(SCRATCH,es);
            if(in_tpool(idx)) emit_rr("MUL", idx, idx, SCRATCH);
            else { int t=tacq(); emit_rr("MUL", t, idx, SCRATCH); idx=t; }
        }
        emit_rr("ADD", base, base, idx);
        CG.TDN=dbase;
        return base;
    }
    if(n->op==H_MEMBER){
        int base=rwcopy(hr_emit_expr(n->a));
        int off=n->u.slot;
        if(off) addr_add_off(base,base,off);
        return base;
    }
    if(n->op==H_CONV){
        Type *to=n->ty;
        TypeKind tk=to?type_kind(to):TY_ERROR;
        int marker=n->u.slot;
        int d0=CG.TDN;
        int a=hr_emit_expr(n->a);
        int td=(marker==1)?CG.TDN:d0;   /* slot=1：legacy 调用/声明通用路径在求值后取水位 */
        if(n->sub==H_CONV_NONE||n->sub==H_CONV_EXT) return a;   /* 同宽/加宽：只换类型 */
        if(n->sub==H_CONV_TRUNC&&(tk==TY_CHAR||tk==TY_TBOOL)){
            if(n->a&&n->a->ty&&type_is_float_t(n->a->ty))
                a=emit_fcvt_raw(a,0,td);
            { int d=dstof(a);
              if(d!=a) emit_ri("ADDI",d,a,0);
              mod_floor_imm(d,243);
              return d; }
        }
        if(n->sub==H_CONV_TRUNC||n->sub==H_CONV_PTRINT){
            /* 旧路径 eval_cast 的默认分支：标量都是 40-trit 字，除 char/__tbool 外不做窄化
             * （schar/uchar/short… 恒等）；F3-a-28：指针↔整数转换同宽搬运（仅换类型）。 */
            return a;
        }
        if(n->sub==H_CONV_I2F||n->sub==H_CONV_F2I)
            return emit_fcvt_raw(a,n->sub==H_CONV_I2F?1:0,td);
        if(n->sub==H_CONV_TRUTH){
            /* S18：浮点源走 FEQ(a,+0.0) 取反（_Bool/-0.0 语义），整数源走既有非零归一。 */
            if(n->a&&n->a->ty&&type_is_float_t(n->a->ty))
                return emit_ftruth(a,td);
            if(tk==TY_TBOOL){
                int d=dstof(a);
                if(d!=a) emit_ri("ADDI",d,a,0);
                mod_floor_imm(d,243);
                return d;
            }
            return bool_canon_value(to,a);
        }
        fprintf(stderr,"trirv_cc: internal: HIR 双轨未接转换 kind=%d tk=%d\n",n->sub,(int)tk);
        exit(1);
    }
    if(n->op==H_BIN||n->op==H_ICMP){
        if(n->op==H_BIN&&n->sub==-9){
            int tb=CG.INIT_TDN_BASE, d0=CG.TDN, r;
            CG.INIT_TDN_BASE=d0;
            if(n->b) hr_emit_expr(n->b);
            CG.TDN=d0;
            r=hr_emit_expr(n->a);
            CG.INIT_TDN_BASE=tb;
            return r;
        }
        int d0=CG.TDN;
        if(n->op==H_BIN&&hr_is_compound_sub(n->sub)){
            /* test66 小批：值位置复合赋值——value 纪律（raw + dstof）；W2.2-S9 扩到其余运算符 */
            return hr_emit_compound_val(n);
        }
        if(n->op==H_BIN&&n->sub==-7){
            /* W2.2-S9：值位置普通赋值（H_BIN sub=-7） */
            return hr_emit_assign_val(n);
        }
        if(n->op==H_BIN&&n->sub==-2){
            /* F3-a-31 ADDR-DEREF：镜像旧 addr_of N_DEREF 的 rwcopy(eval(e))——常驻寄存器要拷进
             * 临时；tpool 结果原样返回。 */
            return rwcopy(hr_emit_expr(n->a));
        }
        if(n->op==H_BIN&&n->sub==-1){
            /* F3-a-21 TERNARY：镜像 eval_r 的 N_IF 发射（整数/指针、非位精度两臂）——
             * 条件假走 els；结果统一落 TPOOL[d0]（常驻寄存器返回值先显式搬运）；
             * 当臂求值后水位不回退（与旧路径逐条同序），到末尾才收口到 d0+1。 */
            char *els=newlbl("tern_els"), *end=newlbl("tern_end");
            hr_brfalse(n->a, els);
            int d=CG.TPOOL[d0];
            CG.TDN=d0+1;
            int a=hr_emit_expr(n->b);
            if(a!=d) emit_ri("ADDI", d, a, 0);
            emit_jal(ZERO, end);
            lbl(els);
            int b=hr_emit_expr(n->c);
            if(b!=d) emit_ri("ADDI", d, b, 0);
            lbl(end);
            CG.TDN=d0+1;
            return d;
        }
        if(n->op==H_BIN&&n->sub==H_OP_MUL
           &&(n->a->op==H_CONST||n->b->op==H_CONST)){
            /* F3-a 第九片：镜像 eval_bin 的乘法强度削减（mul_chain_cost<=12）。
             * 谓词只放行削减成立的一侧字面量形态，这里按旧路径逐条发：
             * 求值另一侧 → tacq 新寄存器 → mul_const_into 加法链 → 负则取负 →
             * 结果落 TPOOL[d0]。 */
            HirNode *nm = n->b->op==H_CONST? n->b : n->a;
            HirNode *vr = n->b->op==H_CONST? n->a : n->b;
            long long c=(long long)hr_wide_of(nm->u.w);
            if((vr->op!=H_CONST||vr->sub==-1)&&nm->sub!=-1&&c!=0&&c!=1&&c!=-1&&mul_chain_cost(c)<=12){
                int a=hr_emit_expr(vr);
                int d=tacq();
                mul_const_into(d,a,c<0?-c:c);
                if(c<0) emit_rr("SUB",d,ZERO,d);
                if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
                CG.TDN=d0+1;
                return d;
            }
        }
        if(n->op==H_BIN&&(n->sub==H_OP_AND||n->sub==H_OP_OR)){
            /* F3-a 第十六片 SMALL-1：镜像 eval_bin 的 && / || 短路发射（整数真值侧）。
             * 谓词把浮点真值/复数排除在外；标签创建序（short→logic）与旧路径一致。 */
            int a=hr_emit_expr(n->a);
            int d=dstof(a);
            emit_rr("SLTU", d, ZERO, a);
            char *shortl=newlbl("short"), *endl=newlbl("logic");
            emit_branch(n->sub==H_OP_AND?"BEQ":"BNE", d, ZERO, shortl);
            int b=hr_emit_expr(n->b);
            int bd=dstof(b);
            emit_rr("SLTU", bd, ZERO, b);
            if(bd!=d) emit_ri("ADDI", d, bd, 0);
            emit_jal(ZERO, endl);
            lbl(shortl);
            emit_ri("ADDI", d, ZERO, n->sub==H_OP_AND?0:1);
            lbl(endl);
            CG.TDN=d0+1;
            return d;
        }
        /* test66 小批：复合节点作 BIN 操作数 = raw 纪律（legacy eval 通道，cv2 实证） */
        int a=(n->a->op==H_BIN&&hr_is_compound_sub(n->a->sub))?hr_emit_compound_raw(n->a):hr_emit_expr(n->a);
        int b=(n->b->op==H_BIN&&hr_is_compound_sub(n->b->sub))?hr_emit_compound_raw(n->b):hr_emit_expr(n->b);
        { int pr=hr_emit_ptrarith(n,a,b,d0); if(pr>=0) return pr; }
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        if(d!=CG.TPOOL[d0]){ emit_ri("ADDI",CG.TPOOL[d0],d,0); d=CG.TPOOL[d0]; }
        if(n->op==H_BIN&&(n->sub==H_OP_SHL||n->sub==H_OP_SHR)){
            /* W2.2-S9（S7）：三值本征移位——镜像 eval_bin：常量走 emit_shl_k / emit_shr_k，变量走
             * SLL / SRA（无符号 SRL）；有符号性只看左操作数（type_is_uint_t(lt)）。 */
            int uns=type_is_uint_t(n->a?n->a->ty:NULL);
            int isl=(n->sub==H_OP_SHL);
            long long k;
            if(hr_const_int_node(n->b,&k)){
                if(k<0){ fprintf(stderr,"UNSUPPORTED: 移位量为负 %lld（C 语义未定义）\n",k); exit(2); }
                if(k>4096){ fprintf(stderr,"UNSUPPORTED: 移位量 %lld 过大\n",k); exit(2); }
                if(isl) emit_shl_k(d,a,k); else emit_shr_k(d,a,k,uns);
            } else {
                if(isl) emit_rr("SLL",d,a,b);
                else emit_rr(uns?"SRL":"SRA",d,a,b);
            }
            bitint_canon_t(n->a?n->a->ty:NULL,d);
            CG.TDN=d0+1;
            return d;
        }
        if(n->op==H_BIN&&(n->sub==-5||n->sub==-6||n->sub==H_OP_XOR)){
            /* W2.2-S9（S7）：三值本征位运算 TAND(min)/TOR(max)/XOR(mod-3 加)，单条直发 */
            emit_rr(n->sub==-5?"TAND":n->sub==-6?"TOR":"XOR",d,a,b);
            { Type *brt=bitint_result_t(n->a?n->a->ty:NULL,n->b?n->b->ty:NULL);
              if(brt) bitint_canon_t(brt,d); }
            CG.TDN=d0+1;
            return d;
        }
        {   /* 符号性按两操作数类型（镜像 eval_bin 的 uns = type_is_uint_t(lt)||type_is_uint_t(rt)）：
             * 无符号除法/取模用 DIVU/REMU，比较用 SLTU。 */
            int uns=type_is_uint_t(n->a?n->a->ty:NULL)||type_is_uint_t(n->b?n->b->ty:NULL);
            if(n->op==H_ICMP) emit_rel_u(hr_cmp_insn(n->sub),d,a,b,uns);
            else {
                const char *ins=hr_bin_insn(n->sub);
                if(uns&&!strcmp(ins,"DIV")) ins="DIVU";
                else if(uns&&!strcmp(ins,"REM")) ins="REMU";
                emit_rr(ins,d,a,b);
            }
        }
        CG.TDN=d0+1;
        return d;
    }
    fprintf(stderr,"trirv_cc: internal: HIR 双轨遇到未接节点 op=%d\n",n->op);
    exit(1);
}

/* switch 段链分相遍历：phase 0=计数（*hasdef 记默认）、1=贴标签、2=分发、3=体。 */
static int hr_sw_walk(HirNode *s, int phase, int cv, char **cl, int k, int cbase,
                      const char *deflbl, int *hasdef){
    if(!s) return k;
    if(s->op==H_S_SEQ){
        k=hr_sw_walk(s->a,phase,cv,cl,k,cbase,deflbl,hasdef);
        return hr_sw_walk(s->b,phase,cv,cl,k,cbase,deflbl,hasdef);
    }
    if(s->op==H_S_CASE){
        if(phase==0) return k+1;
        if(phase==1){ cl[k]=newlbl("case"); return k+1; }
        if(phase==2){
            int t2=tacq();
            load_imm128(t2,hr_wide_of(s->a->u.w));
            emit_rr("SUB",t2,cv,t2);
            emit_branch("BEQ",t2,ZERO,cl[k]);
            CG.TDN=cbase;
            return k+1;
        }
        lbl(cl[k]);
        if(s->b){ CG.TDN=0; hr_emit_expr(s->b); CG.TDN=0; }
        return k+1;
    }
    if(s->op==H_S_DEFAULT){
        if(phase==0){ if(hasdef) *hasdef=1; return k; }
        if(phase<3) return k;
        lbl(deflbl);
        if(s->b){ CG.TDN=0; hr_emit_expr(s->b); CG.TDN=0; }
    }
    return k;
}

/* 条件为假跳 lbl：镜像 gen_brfalse 的比较快路径（SLT/SUB + 直接条件分支）。 */
static void hr_brfalse(HirNode *c, const char *lbl){
    int base=CG.TDN;
    CG.TDN=base;
    if(c&&c->op==H_ICMP){
        int a=hr_emit_expr(c->a);
        int b=hr_emit_expr(c->b);
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        const char *sl=(type_is_uint_t(c->a?c->a->ty:NULL)||type_is_uint_t(c->b?c->b->ty:NULL))?"SLTU":"SLT";
        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }
        switch(c->sub){
        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_GE: emit_rr(sl,d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_GT: emit_rr(sl,d,b,a); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_LE: emit_rr(sl,d,b,a); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_EQ: emit_rr("SUB",d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        default:       emit_rr("SUB",d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        }
        CG.TDN=base;
        return;
    }
    { int v=hr_emit_expr(c);
      if(c&&c->ty&&type_is_float_t(c->ty)){
          int d=emit_ftruth(v, base);
          emit_branch("BEQ", d, ZERO, lbl);
      } else emit_branch("BEQ",v,ZERO,lbl); }
    CG.TDN=base;
}

/* 条件为真跳 lbl：镜像 gen_brtrue 的比较快路径。 */
static void hr_brtrue(HirNode *c, const char *lbl){
    int base=CG.TDN;
    CG.TDN=base;
    if(c&&c->op==H_ICMP){
        int a=hr_emit_expr(c->a);
        int b=hr_emit_expr(c->b);
        int d=in_tpool(a)?a:(in_tpool(b)?b:tacq());
        const char *sl=(type_is_uint_t(c->a?c->a->ty:NULL)||type_is_uint_t(c->b?c->b->ty:NULL))?"SLTU":"SLT";
        if(d!=CG.TPOOL[base]){ emit_ri("ADDI",CG.TPOOL[base],d,0); d=CG.TPOOL[base]; }
        switch(c->sub){
        case H_CMP_LT: emit_rr(sl,d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_GE: emit_rr(sl,d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_GT: emit_rr(sl,d,b,a); emit_branch("BNE",d,ZERO,lbl); break;
        case H_CMP_LE: emit_rr(sl,d,b,a); emit_branch("BEQ",d,ZERO,lbl); break;
        case H_CMP_EQ: emit_rr("SUB",d,a,b); emit_branch("BEQ",d,ZERO,lbl); break;
        default:       emit_rr("SUB",d,a,b); emit_branch("BNE",d,ZERO,lbl); break;
        }
        CG.TDN=base;
        return;
    }
    { int v=hr_emit_expr(c);
      if(c&&c->ty&&type_is_float_t(c->ty)){
          int d=emit_ftruth(v, base);
          emit_branch("BNE", d, ZERO, lbl);
      } else emit_branch("BNE",v,ZERO,lbl); }
    CG.TDN=base;
}

/* 操作数对齐（typed-hir.md R5；未决 1 已定「转换一律落显式节点」）：BIN/ICMP 两操作数里 char 系与
 * _Bool 的整数提升。公共类型 = 两操作数各按 cond_arm_type 提升后的常用算术转换，且须是字宽整数。
 * 只收恒落栈的窄类型，产物字节不变：它们进不了发射器的快捷形态（x=x±c 捷径要求局部常驻、乘法
 * 强度削减只认常量操作数），发射器对 CONV 的 NONE/EXT 是直通，type_is_uint_t 对它们恒假。
 * 常量操作数不动。short/enum 可常驻、ushort 按无符号参与符号性判定、同表示的 int/unsigned/long
 * 互转还没有节点：这些归 M3-10 F4，这里不碰。 */
static HirNode *hr_promote_op(HirCtx *hc, HirNode *x, Type *ct){
    int kind;
    if(!x || !x->ty || !ct || x->op == H_CONST) return x;
    if(!(is_char_t(x->ty) || type_kind(x->ty) == TY_BOOL)) return x;
    if(type_kind(x->ty) == type_kind(ct)) return x;
    kind = hir_conv_classify(x->ty, ct, H_CTX_CAST);
    if(kind != H_CONV_NONE && kind != H_CONV_EXT) return x;
    return hir_conv(hc, kind, ct, x);
}

static void hr_align_operands(HirCtx *hc, HirNode **pa, HirNode **pb){
    HirNode *a = *pa, *b = *pb;
    Type *ct;
    TypeKind ck;
    int na, nb;
    if(!a || !b || !a->ty || !b->ty) return;
    na = is_char_t(a->ty) || type_kind(a->ty) == TY_BOOL;
    nb = is_char_t(b->ty) || type_kind(b->ty) == TY_BOOL;
    if(!na && !nb) return;
    ct = type_usual_arith(CX.types, cond_arm_type(a->ty), cond_arm_type(b->ty));
    if(!ct || type_is_error(ct)) return;
    ck = type_kind(ct);
    if(ck != TY_INT && ck != TY_UINT && ck != TY_LONG && ck != TY_ULONG
       && ck != TY_LLONG && ck != TY_ULLONG) return;
    *pa = hr_promote_op(hc, a, ct);
    *pb = hr_promote_op(hc, b, ct);
}

/* RFC-M4-04 boundary: C AST→HirNode 降低主入口：表达式递归转 HIR；AST→HIR 边界核心，保留 Node*。 */
static HirNode *hr_lower(Node *n, HirCtx *hc){
    /* DEF-HIR-ADMIT-EARLYRET-01（2026-12-20）：入口判空——未支持的节点种类不得落进
     * 末尾的二元分支去对空子节点递归（此前字符串字面量就这样崩）。 */
    int comp_addr=0;
    if(n&&n->k==N_ADDR&&n->e&&n->e->k==N_COMPOUND){ n=n->e; comp_addr=1; }
    if(!n) return NULL;
    if(n->k==N_COMPOUND){
        /* S22：复合字面量降低（私有值包装 H_BIN sub=-9，C 前端内部约定；0 新 HIR 节点）。
         * 标量值语境直接按 (T)init 求值；聚合/数组及取址用合成帧槽（off=SRET_BASE+cx->sret_off），
         * b=初始化语句链（零填 H_S_STORE sub=3 + hr_init_build），a=H_FRAME 地址；发射先 b 后 a。 */
        Type *t=ast_node_ty(n), *ty;
        HirNode *base,*seq,*w,*d,*v=NULL;
        int sl,off,ok=1,okslot=0;
        if(!t) return NULL;
        if(!struct_of(t)&&type_kind(t)!=TY_ARRAY){
            if(!n->e||scalar_init_item(n->e)==NULL||scalar_init_item(n->e)->k==N_INITLIST){
                HirWord w0; memset(&w0,0,sizeof w0); v=hir_const(hc,t,w0);
            } else {
                Node cv; memset(&cv,0,sizeof cv);
                cv.k=N_CAST; cv.s=n->s; cv.e=scalar_init_item(n->e); cv.ty=t; v=hr_lower(&cv,hc);
            }
            if(!v||!comp_addr) return v;
        } else if(!n->e||n->e->k!=N_INITLIST) return NULL;
        if(!n->cx) return NULL;
        { LocVar *lv=loc_new();
          if(!lv) return NULL;
          lv->name="__compl"; lv->ty=NULL; lv->adt=t; lv->spilled=1; lv->is_static=1;
          lv->scope=CG.CUR_SCOPE; lv->off=CG.SRET_BASE+n->cx->sret_off;
          sl=(int)(lv-CG.LOC); off=lv->off; }
        base=hir_new(hc,H_FRAME);
        if(!base) return NULL;
        base->u.slot=sl; base->ty=type_ptr(CX.types,t,0);
        if(v){
            seq=hir_stmt(hc,H_S_STORE,base,v,NULL); if(!seq) return NULL;
            seq->sub=2; seq->ty=t; seq->u.slot=off; ty=type_ptr(CX.types,t,0);
        } else {
            d=hr_init_dummy0(hc); seq=hir_stmt(hc,H_S_STORE,base,d,NULL); if(!seq) return NULL;
            seq->sub=3; seq->ty=NULL;
            hr_init_build(hc,t,off,n->e,base,&seq,&okslot,&ok);
            if(!ok||!seq) return NULL;
            ty=comp_addr?type_ptr(CX.types,t,0):(type_kind(t)==TY_ARRAY?type_ptr(CX.types,type_base(t),0):t);
        }
        w=hir_new(hc,H_BIN); if(!w) return NULL;
        w->sub=-9; w->a=base; w->b=seq; w->ty=ty;
        return w;
    }
    if(n->k==N_STR){
        /* W2.2-S3：字符串字面量 → H_SYM。符号名与旧路径叶子同形（__strocc_<o>，o = 解析期
         * strings_collect 登记的 occurrence 下标，最终布局时同样改名映射）；ty = char *。
         * 名字复制进 HIR 池（hir_sym 只存指针；不用 strdup——自举子集的在册例外只减不增）。
         * 红锁 tests/hir_str_literal.py（22 种出现位置，宿主 / 模式 0 / IR 三列）。 */
        char sb[64]; HirWord w; HirNode *sym;
        memset(&w,0,sizeof w);
        snprintf(sb,sizeof(sb),"__strocc_%d",n->strsym);
        sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w);
        if(!sym||!sym->u.symref||!sym->u.symref->name) return NULL;
        sym->ty=ast_node_ty(n);
        return sym;
    }
    if(n->k==N_VAARG){
        if(!n->e||n->e->k!=N_VAR) return NULL;
        return hr_vaarg_node(hc,n->cx?n->cx->fty:NULL,n->e->s);
    }
    if(n->k==N_NUM){
        HirWord w=hr_word_of(n->numw);
        return hir_const(hc,ast_node_ty(n),w);
    }
    if(n->k==N_PREINC||n->k==N_POSTINC){
        /* RFC-M4-03：值位置 ++/-- → H_INCDEC（a=左值地址、sub=1 前置/2 后置、
         * u.slot=±1 步长、ty=左值对象类型；与 H_S_EVAL 的左值取址同一函数）。 */
        HirNode *lv=hir_lvalue_addr(n->e,hc), *nd;
        if(!lv) return NULL;
        if(n->e->k==N_DEREF){
            HirNode *w=hir_new(hc,H_BIN);
            if(!w) return NULL;
            w->sub=-2; w->a=lv; w->ty=type_ptr(CX.types,ast_node_ty(n->e),0);
            lv=w;
        }
        nd=hir_new(hc,H_INCDEC);
        if(!nd) return NULL;
        nd->a=lv; nd->ty=ast_node_ty(n->e);
        nd->sub=(n->k==N_POSTINC)?2:1;
        nd->u.slot=(int)n->numw;
        return nd;
    }
    if(n->k==N_ASSIGN&&n->r&&n->r->k==N_BIN&&n->r->l==n->l){
        /* W2.2-S9：值位置复合赋值（自引用解糖形态）→ H_BIN 复合节点（运算符私有码见 hr_compound_sub）。 */
        return hr_compound_node(n,hc);
    }
    if(n->k==N_ASSIGN){
        /* W2.2-S9：值位置普通赋值（`(d[i] = s[i])`、链式 `a = b = 0`）→ H_BIN sub=-7：
         * a=左值地址节点（H_LOCAL/H_SYM/H_MEMBER/H_INDEX/指针值），b=右值；ty=左值类型。 */
        Type *lvty=ast_node_ty(n->l);
        HirNode *lv, *rhs, *nd;
        if(!lvty||type_is_rec_t(lvty)||!n->r) return NULL;
        lv=hir_lvalue_addr(n->l,hc);
        if(!lv) return NULL;
        rhs=hr_lower(n->r,hc);
        if(!rhs) return NULL;
        nd=hir_new(hc,H_BIN);
        if(!nd) return NULL;
        nd->sub=-7; nd->a=lv; nd->b=rhs; nd->ty=lvty; nd->u.slot=0;
        return nd;
    }
    if(n->k==N_UN){
        HirNode *a=hr_lower(n->e,hc);
        int op = !strcmp(n->s,"-")?H_OP_NEG:!strcmp(n->s,"!")?H_OP_LNOT:H_OP_NOT;
        if(!a) return NULL;
        if(strcmp(n->s,"-")==0 && ast_node_ty(n->e) && type_is_float_t(ast_node_ty(n->e))
){
            HirNode *m=hir_new(hc,H_FUN);
            if(!m) return NULL;
            m->sub=H_OP_NEG; m->a=a; m->ty=ast_node_ty(n);
            return m;
        }
        return hir_un(hc,op,a);
    }
    if(n->k==N_CAST){
        HirNode *a=hr_lower(n->e,hc);
        Type *nt=ast_node_ty(n);
        int kind=hir_conv_classify(ast_node_ty(n->e),nt,H_CTX_CAST);
        if(!a) return NULL;
        /* F3-a-29 ARRAY-DECAY：数组源强转按同宽搬运（H_CONV_NONE；数组已降为地址）。 */
        if(kind==H_CONV_ILLEGAL&&n->e&&ast_node_ty(n->e)
           &&type_kind(ast_node_ty(n->e))==TY_ARRAY)
            kind=H_CONV_NONE;
        /* W2.2-S10.5：legacy eval_cast 对目标 TY_CHAR 无条件 mod 243（包括 char 系等宽源与指针源）；
         * 分类器按表示宽只给 NONE/PTRINT，这里改落 H_CONV_TRUNC（发射器已有 mod 分支）。 */
        if(nt&&type_kind(nt)==TY_CHAR&&(kind==H_CONV_NONE||kind==H_CONV_PTRINT)) kind=H_CONV_TRUNC;
        return (nt&&type_kind(nt)==TY_VOID)?a:hir_conv(hc,kind,nt,a);
    }
    if(n->k==N_SIZEOF){
        /* F3-a-25 SIZEOF：镜像 eval_leaf 的 N_SIZEOF 折叠（tacq + load_imm，不走常量池缓存）。
         * H_CONST 置 sub=-1 标记：发射器所有按字面量 H_CONST 走的快路径据此让路。 */
        Type *sof=n->cx?n->cx->fty:NULL;
        int sz = sof ? (int)type_size(sof)
             : (n->e&&n->e->k==N_STR) ? n->e->slen
             : (n->e ? (int)type_size(ast_node_ty(n->e)) : 8);
        HirWord w=hr_word_of(sz); HirNode *m;
        m=hir_const(hc,ast_node_ty(n),w);
        if(m) m->sub=-1;
        return m;
    }
    if(n->k==N_IF){
        /* F3-a-21 TERNARY：值语境三目 → H_BIN 三目形态（sub=-1，a=cond、b=then、c=els）。
         * 不新增 hir.h 枚举；发射器在 H_BIN 入口优先认 sub=-1。 */
        HirNode *c=hr_lower(n->cond,hc), *t=hr_lower(n->then,hc), *e=hr_lower(n->els,hc);
        HirNode *m;
        if(!c||!t||!e) return NULL;
        m=hir_new(hc,H_BIN);
        if(!m) return NULL;
        m->sub=-1; m->a=c; m->b=t; m->c=e; m->ty=ast_node_ty(n);
        return m;
    }
    if(n->k==N_CALL){
        HirNode *argbuf[8], **args=argbuf, *callee, *cn;
        HirWord w;
        int i, indirect, via_var=0;
        if(!hir_call_fast_ok(n)) return NULL;
        indirect = (n->s[0]=='(');
        if(!indirect&&!hir_fn_defined(n->s)&&(findloc(n->s)||global_find(n->s))) via_var=1;
        if(n->cx->nargs>8){
            args=arena_alloc_zero(&hc->pool,(size_t)n->cx->nargs*sizeof(HirNode*));
            if(!args) return NULL;
        }
        for(i=0;i<n->cx->nargs;i++){
            Node *a=n->cx->args[i];
            if(a->k==N_NUM){
                w=hr_word_of(a->numw);
                args[i]=hir_const(hc,ast_node_ty(a),w);
            } else if(a->k==N_VAR){
                args[i]=hr_lower(a,hc);          /* F3-a-29 ARRAY-DECAY：局部数组实参经 H_FRAME 首地址 */
            } else {
                /* 一般实参表达式：直接降到值树（hr_lower） */
                args[i]=hr_lower(a,hc);
            }
            if(!args[i]) return NULL;
            /* S18：实参整浮转换显式化（H_CONV；u.slot=1 记号 = 求值后按当前 TDN 转换，
             * 镜像 eval_call 慢路径在 eval(arg) 之后调 emit_ftruth/emit_fcvt_raw 的次序）。 */
            { Type *at=ast_node_ty(a), *pa=hir_call_arg_adt(n,i);
              if(pa&&at){
                  int ck=hir_conv_classify(at,pa,H_CTX_ARG);
                  if((ck==H_CONV_TRUTH&&type_is_float_t(at))||ck==H_CONV_I2F||ck==H_CONV_F2I){
                      HirNode *cv=hir_conv(hc,ck,pa,args[i]);
                      if(!cv) return NULL;
                      cv->u.slot=1;
                      args[i]=cv;
                  }
              } }
        }
        if(via_var){
            /* W2.2-S10：函数指针变量裸名调用——被调对象值节点（局部=H_LOCAL / 全局=LOAD(SYM)），
             * 走间接通道（sub=1：慢路径 + 参数块 t6 + 实参装载后 JALR）。 */
            LocVar *v=findloc(n->s);
            if(v){
                if(v->is_static){
                    Global *g=v->g;
                    memset(&w,0,sizeof w);
                    callee=hir_sym(hc,g->name,w);
                    if(callee){ callee->ty=type_ptr(CX.types,g->adt,0); callee=hir_load(hc,g->adt,0,callee); }
                } else {
                    callee=hir_new(hc,H_LOCAL);
                    if(callee){ callee->u.slot=(int)(v-CG.LOC); callee->ty=v->adt; }
                }
            } else {
                Global *g=global_find(n->s);
                memset(&w,0,sizeof w);
                callee=hir_sym(hc,n->s,w);
                if(callee){ callee->ty=type_ptr(CX.types,g->adt,0); callee=hir_load(hc,g->adt,0,callee); }
            }
            if(!callee) return NULL;
            indirect=1;
        } else if(indirect){
            /* F3-a-19 SMALL-4：目标表达式（镜像 call_target_reg 的解引用跳过规则） */
            Node *t=n->e;
            Type *tt=ast_node_ty(t);
            if(t->k==N_DEREF&&!(tt&&type_kind(tt)==TY_PTR)) callee=hr_lower(t->e,hc);
            else callee=hr_lower(t,hc);
        } else {
            memset(&w,0,sizeof w);
            callee=hir_sym(hc,n->s,w);
        }
        if(!callee) return NULL;
        { Type *ptbuf[8], **pt=ptbuf, *rt=call_ret_adt(n), *ft;
          if(!rt) rt=type_basic(CX.types,TY_INT);   /* W2.2-S14：无原型/隐式声明调用缺省 int */
          /* W2.2-S4：变参被调方的函数类型只带定参、带上变参标志；各实参的落位类型与准入同口径。 */
          if(n->cx->nargs>8){
              pt=arena_alloc_zero(&hc->pool,(size_t)n->cx->nargs*sizeof(Type*));
              if(!pt) return NULL;
          }
          { int nfx=fn_fixed_nparams(n->s), nv=!indirect&&fn_is_variadic(n->s); if(nfx<0||nfx>n->cx->nargs) nfx=n->cx->nargs;
            for(i=0;i<n->cx->nargs;i++) pt[i]=hir_call_arg_adt(n,i);
            ft=type_func(CX.types,rt,pt,nv?nfx:n->cx->nargs,nv); }
          cn=hir_call(hc,ft,callee,NULL,args,n->cx->nargs);
          if(cn&&indirect) cn->sub=1;                  /* sub=1：间接调用标记 */
          return cn; }
    }
    if(n->k==N_VAR){
        LocVar *lv=findloc(n->s);
        if(lv){
            HirNode *loc;
            if(lv->is_static){
                Global *g=lv->g;
                HirWord w;
                if(!g) return NULL;
                memset(&w,0,sizeof w);
                loc=hir_sym(hc,g->name,w);
                if(!loc) return NULL;
                loc->ty=type_ptr(CX.types,lv->adt,0);
                if(lv->adt&&type_kind(lv->adt)==TY_ARRAY){
                    loc->ty=type_ptr(CX.types,type_base(lv->adt),0);
                    return loc;
                }
                return hir_load(hc,lv->adt,0,loc);
            }
            /* F3-a-29 ARRAY-DECAY：局部数组名退化为首元素地址（H_FRAME）。ty = ptr(元素)——数组名作值表达式的
             * C 类型，与全局数组名分支（F3-a-14）同形。
             * DEF-HIR-ARRDECAY-SCALE-01（2026-12-21，矩阵 #109）：此前写 ptr(数组)（只为过 T11 槽校验），而发射器
             * 按 ty 的被指向类型取缩放与存储宽度——`arr + i` 按整个数组缩放、`a - p` 除以整个数组的大小、`*arr = v`
             * 发成宽存。T11 相应增补「数组槽 + 被指向类型 = 元素类型」放行（hr_slot_check_walk）。
             * 红锁 tests/hir_arrdecay_arith.py（11 种元素类型 × 15 形态 + 7 对照，宿主 / 模式 0 / IR 三列）。 */
            if(lv->adt&&type_kind(lv->adt)==TY_ARRAY){
                loc=hir_new(hc,H_FRAME);
                if(!loc) return NULL;
                loc->u.slot=(int)(lv-CG.LOC);
                loc->ty=type_ptr(CX.types,type_base(lv->adt),0);
                return loc;
            }
            loc=hir_new(hc,H_LOCAL);
            if(!loc) return NULL;
            loc->u.slot=(int)(lv-CG.LOC);
            loc->ty=lv->adt;
            return loc;
        }
    }
    if(n->k==N_ADDR&&n->e){
        if(n->e->k==N_DEREF){
            /* F3-a-31 ADDR-DEREF：&*p 的地址 = p 的值（旧 addr_of：rwcopy(eval(e))）。
             * H_BIN 节点 sub=-2 标记 rwcopy 包装：发射器入口按 sub==-2 产 rwcopy(子值)。 */
            HirNode *a;
            if(!n->e->e||!hir_expr_tree(n->e->e)) return NULL;
            a=hr_lower(n->e->e,hc);
            if(!a) return NULL;
            { HirNode *m=hir_new(hc,H_BIN);
              if(!m) return NULL;
              m->sub=-2; m->a=a; m->ty=ast_node_ty(n);
              return m; }
        }
        if(n->e->k==N_INDEX){                              /* W2.2-S5：&arr[i] = 下标元素地址 */
            return hr_index_addr(n->e,hc);
        }
        if(n->e->k==N_VAR){
            LocVar *lv=findloc(n->e->s);
            if(lv){
                HirNode *f;
                if(lv->is_static){
                    HirWord w;
                    if(!lv->g||!lv->adt) return NULL;
                    memset(&w,0,sizeof w);
                    f=hir_sym(hc,lv->g->name,w);
                    if(!f) return NULL;
                    f->ty=type_ptr(CX.types,lv->adt,0);
                    return f;
                }
                if(!lv->spilled||lv->is_vla||!lv->adt) return NULL;
                f=hir_new(hc,H_FRAME);
                if(!f) return NULL;
                f->u.slot=(int)(lv-CG.LOC); f->ty=type_ptr(CX.types,lv->adt,0);
                return f;
            }
            /* 全局对象：落到下方 H_SYM 分支 */
        } else if(n->e->k==N_MEMBER){
            HirNode *m=hir_lvalue_addr(n->e,hc);
            if(!m) return NULL;
            return m;
        } else return NULL;
    }
    if(n->k==N_VAR||n->k==N_ADDR){
        Node *v = (n->k==N_ADDR)? n->e : n;
        Global *g=global_find(v->s);
        HirWord w;
        HirNode *sym;
        if(!g){
            if(n->k!=N_VAR||!is_known_fn(v->s)) return NULL;   /* F3-a-15 GLOBAL-UNKNOWN：函数名作值 */
            memset(&w,0,sizeof w);
            sym=hir_sym(hc,v->s,w);
            if(!sym) return NULL;
            sym->ty=ast_node_ty(n);
            return sym;
        }
        memset(&w,0,sizeof w);
        sym=hir_sym(hc,v->s,w);
        sym->ty=type_ptr(CX.types,g->adt,0);
        if(n->k==N_ADDR) return sym;
        if(g->adt&&type_kind(g->adt)==TY_ARRAY){          /* F3-a-14 GLOBAL-ARRAY：数组名退化为首地址（镜像 addr_of 的 H_SYM） */
            sym->ty=type_ptr(CX.types,type_base(g->adt),0);
            return sym;
        }
        return hir_load(hc,g->adt,0,sym);                 /* 标量/指针全局：按值取 */
    }
    if(n->k==N_DEREF){
        Type *bt=ast_node_ty(n->e);
        Type *ty=bt?type_base(bt):NULL;
        HirNode *a=hr_lower(n->e,hc);
        if(!a||!ty) return NULL;
        if(type_kind(ty)==TY_ARRAY){
            /* W2.2-S8：指向数组的指针解引用 = 数组首地址（旧 eval_r 的 addr_of(n)=rwcopy） */
            HirNode *m=hir_new(hc,H_BIN);
            if(!m) return NULL;
            m->sub=-2; m->a=a; m->ty=type_ptr(CX.types,type_base(ty),0);
            return m;
        }
        return hir_load(hc,ty,0,a);
    }
    if(n->k==N_INDEX){
        /* F3-a-27 INDEX：下标值 = hir_load(et, H_INDEX 地址)；地址构造见 hr_index_addr。 */
        Type *bt=ast_node_ty(n->l);
        Type *et=bt?type_base(bt):NULL;
        HirNode *ix=hr_index_addr(n,hc);
        if(!ix||!et) return NULL;
        if(type_kind(et)==TY_ARRAY){
            /* W2.2-S8：元素是数组 → 值 = 行首地址（旧 eval_r 的 pa）；类型退化为 ptr(元素) */
            HirNode *c=hir_conv(hc,H_CONV_NONE,type_ptr(CX.types,type_base(et),0),ix);
            return c?c:ix;
        }
        return hir_load(hc,et,0,ix);
    }
    if(n->k==N_MEMBER){
        Type *bt=ast_node_ty(n->l);
        Type *mt=ast_node_ty(n);
        HirNode *base;
        TypeStruct *sd;
        int off=-1,i;
        if(!n->arrow&&n->l->k==N_MEMBER){
            /* T0c-2 片 3：链的中间基址取**地址**（hir_lvalue_addr 不带 load；
             * 值装载只发生在最外层的 hir_load）。 */
            base=hir_lvalue_addr(n->l,hc);
        } else if(!n->arrow&&n->l->k==N_CALL){
            base=hr_lower(n->l,hc);
        } else if(!n->arrow&&n->l->k==N_INDEX){
            /* W2.2-S6：arr[i].f 的基址 = 下标元素地址（H_INDEX），H_MEMBER 取偏移后装载。 */
            base=hr_index_addr(n->l,hc);
        } else if(!n->arrow){
            /* F3-a-32 MEMBER-DOT-LOCAL：点号基址=局部/形参结构体（H_FRAME）或全局结构体（H_SYM）。 */
            LocVar *lvv=findloc(n->l->s);
            Global *g=NULL;
            HirWord w;
            if(n->l->k!=N_VAR) return NULL;
            if(lvv){
                if(!lvv->adt||(type_kind(lvv->adt)!=TY_STRUCT&&type_kind(lvv->adt)!=TY_UNION)) return NULL;
                if(lvv->is_static&&lvv->g){
                    memset(&w,0,sizeof w);
                    base=hir_sym(hc,lvv->g->name,w);
                    if(!base) return NULL;
                    base->ty=type_ptr(CX.types,lvv->adt,0);
                } else {
                    if(!lvv->spilled) return NULL;
                    base=hir_new(hc,H_FRAME);
                    if(!base) return NULL;
                    base->u.slot=(int)(lvv-CG.LOC); base->ty=type_ptr(CX.types,lvv->adt,0);
                }
            } else {
                g=global_find(n->l->s);
                if(!g||!g->adt||(type_kind(g->adt)!=TY_STRUCT&&type_kind(g->adt)!=TY_UNION)) return NULL;
                memset(&w,0,sizeof w);
                base=hir_sym(hc,n->l->s,w);
                if(!base) return NULL;
                base->ty=type_ptr(CX.types,g->adt,0);
            }
        } else base=hr_lower(n->l,hc);
        if(n->arrow&&bt) bt=type_base(bt);     /* 同谓词 */
        sd=bt?type_struct_info(bt):NULL;
        if(!base||!sd||!mt) return NULL;
        for(i=0;i<sd->nfields;i++)
            if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s)){ off=(int)sd->fields[i].offset; break; }
        if(off<0) return NULL;
        {
            HirNode *m=hir_new(hc,H_MEMBER);
            if(!m) return NULL;
            m->a=base; m->ty=type_ptr(CX.types,mt,0); m->u.slot=off;
            if(type_kind(mt)==TY_ARRAY){
                /* W2.2-S8：数组成员的值 = 首地址（旧 eval_r 的 pa）；类型退化为 ptr(元素) */
                HirNode *c=hir_conv(hc,H_CONV_NONE,type_ptr(CX.types,type_base(mt),0),m);
                return c?c:m;
            }
            if(hirl_is_rec(mt)){ m->ty=mt; return m; }   /* 聚合体成员值 = 地址（旧 eval_r 的 pa） */
            return hir_load(hc,mt,0,m);
        }
    }
    /* DEF-HIR-ADMIT-EARLYRET-01：只有二元表达式走这一支，其余未支持的种类显式返回空。 */
    if(n->k!=N_BIN||!n->s) return NULL;
    {
        int cmp=hir_cmp_op(n->s);
        HirNode *a=hr_lower(n->l,hc), *b=hr_lower(n->r,hc);
        Type *lt=ast_node_ty(n->l), *rt=ast_node_ty(n->r);
        int lf=lt&&type_is_float_t(lt), rf=rt&&type_is_float_t(rt);
        if(!a||!b) return NULL;
        hr_align_operands(hc,&a,&b);      /* R5：char 系/_Bool 操作数的整数提升落显式 CONV */
        if(lf||rf){
            /* S18：浮点二元接既有 H_FCMP / H_FBIN。混合一侧的隐式整数提升落 H_CONV
             * （u.slot=2 记号 = 由 H_FCMP/H_FBIN 发射器按 legacy eval_bin 次序、在两操作数
             * 求值之后统一用 d0+2 转换；显式 cast 的 marker=0 不受此记号影响）。 */
            Type *ft=ast_node_ty(n);
            HirNode *res;
            if(!ft||!type_is_float_t(ft)) ft=lf?lt:rt;
            if(cmp>=0){
                if(!lf){
                    int k=hir_conv_classify(a->ty,ft,H_CTX_CAST);
                    if(k!=H_CONV_I2F) return NULL;
                    a=hir_conv(hc,k,ft,a);
                    if(!a) return NULL;
                    a->u.slot=2;
                }
                if(!rf){
                    int k=hir_conv_classify(b->ty,ft,H_CTX_CAST);
                    if(k!=H_CONV_I2F) return NULL;
                    b=hir_conv(hc,k,ft,b);
                    if(!b) return NULL;
                    b->u.slot=2;
                }
                res=hir_cmp(hc,1,cmp,a,b);
                if(res) res->ty=type_basic(CX.types,TY_INT);
                return res;
            }
            if(strcmp(n->s,"+")&&strcmp(n->s,"-")&&strcmp(n->s,"*")&&strcmp(n->s,"/"))
                return NULL;
            if(!lf){
                int k=hir_conv_classify(a->ty,ft,H_CTX_CAST);
                if(k!=H_CONV_I2F) return NULL;
                a=hir_conv(hc,k,ft,a);
                if(!a) return NULL;
                a->u.slot=2;
            }
            if(!rf){
                int k=hir_conv_classify(b->ty,ft,H_CTX_CAST);
                if(k!=H_CONV_I2F) return NULL;
                b=hir_conv(hc,k,ft,b);
                if(!b) return NULL;
                b->u.slot=2;
            }
            res=hir_fbin(hc,hr_bin_sub(n->s),a,b);
            if(res) res->ty=ft;
            return res;
        }
        if(cmp>=0){
            HirNode *cnode=hir_cmp(hc,0,cmp,a,b);
            if(cnode) cnode->ty=type_basic(CX.types,TY_INT);   /* 比较结果恒为 int（DEF-FCMP-TYPE-01） */
            return cnode;
        }
        {
            int sub=hr_bin_sub(n->s);
            HirNode *bnode=hir_bin(hc,sub,a,b);
            if(bnode) bnode->ty=ast_node_ty(n);   /* 结果类型按常用算术转换（hir_bin 只填 a->ty，混符号时会错） */
            return bnode;
        }
    }
}

/* F3-b 第二片（T11）：从 HIR 树收集「帧槽使用」并做范围与类型自检——校验器吃 IR 的第一步。
 * 现阶段 H_LOCAL / H_FRAME 的 u.slot 就是 CG.LOC 下标（帧槽表本体是下一片的 HirSlot 重构）。
 * 判据（与 typed-hir.md T11 一致）：
 *   - 槽号在 [0, CG.NLOC) 内（越界即报错）；
 *   - H_LOCAL：槽对象是标量（非聚合体），且 ty 与对象语义类型同型（指针相等或 kind 相同）；
 *   - H_FRAME：是取地址，槽对象类型与 ty 的被指向类型一致，且对象已落栈（spilled）；
 *     数组槽另认「被指向类型 = 元素类型」（数组名退化 = 首元素地址；DEF-HIR-ARRDECAY-SCALE-01）。
 * 违规一律停在编译期（内部错误，进程退出非 0），不得静默生成代码。 */
/* F3-b 第三片：带类型的帧槽表。发射前从编译器的局部表建 HirFunction.slots——
 * 每个条目一个 HirSlot（形参 H_SLOT_PARAM、其余 H_SLOT_LOCAL；ty=语义类型；align=自然对齐）。
 * 现阶段槽号与 CG.LOC 下标一一对应（H_LOCAL / H_FRAME 的 u.slot 即该下标）；帧槽与局部表
 * 分开编号是契约的最终形态，留待后续片。slots 由 hir_slot_new 分配，函数结束即 free。 */
static void hr_build_slots(HirFunction *fn){
    int i;
    memset(fn,0,sizeof *fn);
    fn->name=CG.CURFN;
    fn->fty=NULL;
    fn->is_static=0;
    for(i=0;i<CG.NLOC;i++){
        LocVar *v=&CG.LOC[i];
        int kind=(i<CG.NFIXED)?H_SLOT_PARAM:H_SLOT_LOCAL;
        int al=v->adt?(int)type_align(v->adt):0;
        if(hir_slot_new(fn,v->adt,kind,al)<0){
            fprintf(stderr,"trirv_cc: internal: 帧槽表分配失败（T11）\n"); exit(125);
        }
    }
}
/* T11 槽校验：读 HirFunction.slots（槽号在表内、槽类型存在、节点类型与槽一致）。
 * 「是否落栈」不在 HirSlot 契约里，仍由编译器局部表 CG.LOC[sl].spilled 提供。 */
static int hr_slot_check_walk(HirNode *n,const HirFunction *fn){
    int bad=0;
    if(!n) return 0;
    if(n->op==H_LOCAL||n->op==H_FRAME){
        int sl=n->u.slot;
        const HirSlot *s;
        if(!fn||sl<0||sl>=fn->nslots){ fprintf(stderr,"[hir_slot] 槽号越界：%s slot=%d nslots=%d\n",
            n->op==H_LOCAL?"H_LOCAL":"H_FRAME",sl,fn?fn->nslots:0); return 1; }
        s=&fn->slots[sl];
        if(!s->ty){ fprintf(stderr,"[hir_slot] 槽无语义类型：slot=%d\n",sl); return 1; }
        if(n->op==H_LOCAL){
            if(n->ty&&n->ty!=s->ty&&type_kind(n->ty)!=type_kind(s->ty)){
                fprintf(stderr,"[hir_slot] H_LOCAL 类型与槽不符：slot=%d n->ty=%d slot.ty=%d\n",
                    sl,(int)type_kind(n->ty),(int)type_kind(s->ty)); return 1; }
            /* 聚合体 ABI 批 A：聚合体槽的 H_LOCAL 合法（值语境=首地址，H_LOCAL 发射器
               已按 hirl_is_rec 返回 addr_add_off）；ARRAY 仍拒。 */
            if(type_kind(s->ty)==TY_ARRAY){
                fprintf(stderr,"[hir_slot] H_LOCAL 指向数组槽：slot=%d\n",sl); return 1; }
        } else {
            Type *bt=n->ty?type_base(n->ty):NULL;
            /* 聚合体 ABI 批 A：sret 合成槽（槽 ty=结构体本身，H_FRAME 取地址）按
               kind 同型放行；其余指针解引用口径不变。
               DEF-HIR-ARRDECAY-SCALE-01：数组槽上的 H_FRAME 另认「被指向类型 = 元素类型」——数组名退化
               = 首元素地址，与数组对象首址同址；只此一种（被指向类型须恰为元素类型），别的仍拒。 */
            if(!bt||!(bt==s->ty
                      ||(hirl_is_rec(s->ty)&&type_kind(bt)==type_kind(s->ty))
                      ||(type_kind(s->ty)==TY_ARRAY&&bt==type_base(s->ty)))){
                fprintf(stderr,"[hir_slot] H_FRAME 被指向类型与槽不符：slot=%d\n",sl); return 1; }
            if(sl<CG.NLOC&&!CG.LOC[sl].spilled){ fprintf(stderr,"[hir_slot] H_FRAME 槽对象未落栈：slot=%d\n",sl); return 1; }
        }
    }
    if(n->op==H_S_STORE){ if(n->a) bad+=hr_slot_check_walk(n->a,fn); if(n->b) bad+=hr_slot_check_walk(n->b,fn); return bad; }
    bad+=hr_slot_check_walk(n->a,fn); bad+=hr_slot_check_walk(n->b,fn); bad+=hr_slot_check_walk(n->c,fn);
    if(n->op==H_CALL&&n->u.call){
        HirCall *c=n->u.call; int i;
        for(i=0;i<c->nargs;i++) bad+=hr_slot_check_walk(c->args[i],fn);
    }
    /* H_SWITCH 的 case 链挂在 b，已由上面覆盖 */
    return bad;
}
/* T11 白盒自检（TRV_HIR_SLOT_SELFTEST=1）：用栈上的假 LocVar 表验证七类判定。 */
static int hr_slot_selftest(void){
    int n=0,bad=0;
    LocVar arr[3]; HirNode t; HirFunction fn;
    LocVar *old=CG.LOC; int oldn=CG.NLOC;
    int made_types=0;
    if(!CX.types){ CX.types=type_ctx_new(NULL); made_types=1; }
    memset(arr,0,sizeof arr);
    arr[0].name="s_int"; arr[0].adt=type_basic(CX.types,TY_INT); arr[0].spilled=1;
    arr[1].name="s_ptr"; arr[1].adt=type_ptr(CX.types,type_basic(CX.types,TY_INT),0); arr[1].spilled=0;
    arr[2].name="s_arr"; arr[2].adt=type_array(CX.types,type_basic(CX.types,TY_INT),3,0); arr[2].spilled=1;
    CG.LOC=arr; CG.NLOC=3; CG.NFIXED=1;
    memset(&fn,0,sizeof fn);
    { int i; for(i=0;i<3;i++) hir_slot_new(&fn,arr[i].adt,i==0?H_SLOT_PARAM:H_SLOT_LOCAL,0); }
    memset(&t,0,sizeof t);
    t.op=H_LOCAL; t.u.slot=0; t.ty=arr[0].adt;
    n++; if(hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：合法 H_LOCAL 被拒\n"); }
    t.u.slot=5;
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：槽号越界未被拒\n"); }
    t.u.slot=2; t.ty=arr[2].adt;
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：聚合体槽上的 H_LOCAL 未被拒\n"); }
    t.op=H_FRAME; t.u.slot=0; t.ty=type_ptr(CX.types,arr[0].adt,0);
    n++; if(hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：合法 H_FRAME 被拒\n"); }
    t.u.slot=1; t.ty=type_ptr(CX.types,arr[1].adt,0);   /* 槽 1 = 指针对象（未落栈），&槽 1 的类型是指向它的指针 */
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：未落栈槽上的 H_FRAME 未被拒\n"); }
    t.u.slot=2; t.ty=type_ptr(CX.types,type_base(arr[2].adt),0);   /* DEF-HIR-ARRDECAY-SCALE-01：数组名退化 = 首元素地址 */
    n++; if(hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：数组槽上退化的 H_FRAME 被拒\n"); }
    t.ty=type_ptr(CX.types,type_basic(CX.types,TY_CHAR),0);
    n++; if(!hr_slot_check_walk(&t,&fn)){ bad++; fprintf(stderr,"SLOT_SELFTEST 不符：数组槽上被指向类型不符的 H_FRAME 未被拒\n"); }
    free(fn.slots);
    CG.LOC=old; CG.NLOC=oldn;
    /* 临时 TypeCtx 不释放：类型对象在自举口径下是欠账（OWNERSHIP 第 8 组 debt：从未被调用），
     * 且本自检在 main 早期返回、进程即退出，不构成常驻泄漏。 */
    (void)made_types;
    fprintf(stderr,"HIR_SLOT_SELFTEST %d/%d%s\n",n-bad,n,bad?" FAIL":"");
    return bad;
}
/* 聚合体 ABI 批 A（进程内路径）：HIR 树的 sret 调用点缓冲配槽——每个「返回聚合体
 * 的 H_CALL」在 CG.LOC 追加合成槽（is_static=1：跳过寄存器分配与 spillbase 调整），
 * off = CG.SRET_BASE + cur（gen_func 的帧布局已含 sret_bytes——AST 侧 sret_slot_walk
 * 15336 先行累计），c->sret_buf 指向该槽的 H_FRAME 节点（地址语义）。 */
static int hir_sret_buf_walk(HirNode *n, HirCtx *hc, int *cur){
    int i;
    if(!n) return 0;
    if(n->op == H_CALL && n->u.call){
        HirCall *c = n->u.call;
        /* 同 hirl_sret_walk：装载路径 c->fty 为空时以节点 ty（=返回类型）为准 */
        Type *rt = c->fty ? type_ret(c->fty) : n->ty;
        if(rt && hirl_is_rec(rt)){
            /* 聚合体 ABI 批 C 改形：无条件暂存（消费端产物，生产者不再预置 sret_buf） */
            LocVar *v = loc_new();
            HirNode *b;
            if(!v) return -1;
            v->name = "__sretbuf";
            v->ty = "int*";
            v->adt = rt;
            v->spilled = 1;
            v->is_static = 1;
            v->scope = CG.CUR_SCOPE;
            v->off = CG.SRET_BASE + *cur;
            *cur += (int)type_size(rt);
            b = hir_new(hc, H_FRAME);
            if(!b) return -1;
            b->u.slot = (int)(v - CG.LOC);
            b->ty = type_ptr(CX.types, rt, 0);
            c->sret_buf = b;
        }
        for(i = 0; i < c->nargs; i++)
            if(hir_sret_buf_walk(c->args[i], hc, cur)) return -1;
    }
    if(hir_sret_buf_walk(n->a, hc, cur)) return -1;
    if(hir_sret_buf_walk(n->b, hc, cur)) return -1;
    if(hir_sret_buf_walk(n->c, hc, cur)) return -1;
    return 0;
}

/* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：发射前的结构校验——树内 lowering 手工搭的节点（hir_stmt /
 * hir_new 站点）不得带空子节点进入发射器。值节点按 cc/hir.h 的节点表核必需子节点（构造器
 * hir_bin / hir_load 一类天然满格，这里兜的是手工站点）；语句只认树内 lowering 会产出的 12 种。
 * 违规 = 内部错误（进程退出非 0、不出产物），与 T11 帧槽校验同一口径，不得静默生成代码。 */
static int hr_tree_struct_bad(HirNode *n);
static int hr_val_struct_bad(HirNode *n){
    int need;
    if(!n) return 1;
    if(n->op==H_CONST||n->op==H_SYM||n->op==H_FRAME||n->op==H_LOCAL) return 0;
    if(n->op==H_CALL){
        HirCall *c=n->u.call; int i;
        if(!n->a||!c||c->nargs<0) return 1;
        for(i=0;i<c->nargs;i++) if(!c->args||hr_val_struct_bad(c->args[i])) return 1;
        return 0;
    }
    if(n->op==H_BIN&&n->sub==-9)          /* S22：复合字面量包装（b 为初始化语句链） */
        return !n->a||!n->b||hr_val_struct_bad(n->a)||hr_tree_struct_bad(n->b);
    if(n->op==H_BIN&&n->sub==-1)          /* 三目：a 条件、b 则、c 否 */
        return !n->a||!n->b||!n->c||hr_val_struct_bad(n->a)||hr_val_struct_bad(n->b)||hr_val_struct_bad(n->c);
    if(n->op==H_BIN&&n->sub==-2) need=1;  /* rwcopy：只有 a */
    else if(n->op==H_ADD||n->op==H_SUB||n->op==H_ICMP||n->op==H_FCMP||n->op==H_FBIN
            ||n->op==H_INDEX||n->op==H_BIN) need=2;
    else if(n->op==H_LOAD||n->op==H_MEMBER||n->op==H_CONV||n->op==H_UN||n->op==H_FUN
            ||n->op==H_VAARG||n->op==H_INCDEC) need=1;
    else return 1;                        /* H_NONE / 表外种类 */
    if(!n->a||hr_val_struct_bad(n->a)) return 1;
    return need==2&&(!n->b||hr_val_struct_bad(n->b));
}

static int hr_tree_struct_bad(HirNode *n){
    if(!n) return 1;
    if(n->op==H_S_SEQ)                    /* 空链（a、b 皆空）合法 */
        return n->a? hr_tree_struct_bad(n->a)||(n->b?hr_tree_struct_bad(n->b):0) : n->b!=NULL;
    if(n->op==H_S_IF)
        return !n->a||!n->b||hr_val_struct_bad(n->a)||hr_tree_struct_bad(n->b)||(n->c?hr_tree_struct_bad(n->c):0);
    if(n->op==H_S_LOOP)
        return !n->b||(n->a?hr_val_struct_bad(n->a):0)||hr_tree_struct_bad(n->b)||(n->c?hr_tree_struct_bad(n->c):0);
    if(n->op==H_S_SWITCH)
        return !n->a||hr_val_struct_bad(n->a)||(n->b?hr_tree_struct_bad(n->b):0);
    if(n->op==H_S_CASE)
        return !n->a||hr_val_struct_bad(n->a)||(n->b?hr_tree_struct_bad(n->b):0);
    if(n->op==H_S_DEFAULT)
        return n->a!=NULL||(n->b?hr_tree_struct_bad(n->b):0);
    if(n->op==H_S_BREAK||n->op==H_S_CONTINUE)
        return n->a!=NULL||n->b!=NULL||n->c!=NULL;
    if(n->op==H_S_GOTO)
        return !n->u.sym||!*n->u.sym||n->a!=NULL||n->b!=NULL||n->c!=NULL;
    if(n->op==H_S_TAG)
        return !n->u.sym||!*n->u.sym||n->a!=NULL||n->c!=NULL||(n->b?hr_tree_struct_bad(n->b):0);
    if(n->op==H_S_RETURN)
        return (n->a?hr_val_struct_bad(n->a):0)||n->b!=NULL||n->c!=NULL;
    if(n->op==H_S_STORE||n->op==H_S_COPY)
        return !n->a||!n->b||hr_val_struct_bad(n->a)||hr_val_struct_bad(n->b);
    if(n->op==H_S_EVAL)
        return !n->a||hr_val_struct_bad(n->a)||n->b!=NULL||n->c!=NULL;
    if(n->op==H_S_VASTART)
        return !n->a||hr_val_struct_bad(n->a)||(n->b?hr_val_struct_bad(n->b):0)||n->c!=NULL;
    if(n->op==H_S_VAEND)
        return (n->a?hr_val_struct_bad(n->a):0)||n->b!=NULL||n->c!=NULL;
    return 1;                             /* 树内 lowering 不产出的语句种类，或值节点站在语句位 */
}

/* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：返回 1 = 函数体已按 IR 发射；0 = lowering 失败，调用方
 * 改走旧路径（整函数回退）。此前树为空时函数体被静默发成空，调用方仍记本函数走了 IR。 */
static int gen_tree_body_via_hir(Node *body){
    HirCtx *hc=hir_ctx_new(CX.types);
    HirNode *tree;
    HirFunction fn;
    if(!hc){ fprintf(stderr,"trirv_cc: HIR ctx oom\n"); exit(125); }
    tree=hir_tree_lower(body,hc,0);
    if(!tree){ hir_ctx_free(hc); return 0; }
    if(hr_tree_struct_bad(tree)){
        fprintf(stderr,"trirv_cc: internal: HIR 树结构校验失败（发射前）\n"); exit(1);
    }
    /* 聚合体 ABI 批 A：sret 缓冲配槽（T11 校验前——合成槽也在 H_FRAME 里被校验） */
    if(tree){   /* 树里可能有对 sret 函数的调用（本函数不 sret 也一样） */
        int sc = 0;
        if(hir_sret_buf_walk(tree, hc, &sc)){ fprintf(stderr, "trirv_cc: out of memory\n"); exit(125); }
    }
    hr_build_slots(&fn);
    if(tree&&hr_slot_check_walk(tree,&fn)){
        fprintf(stderr,"trirv_cc: internal: HIR 帧槽校验失败（T11）\n"); exit(1);
    }
    CG.TDN=0;
    if(tree) hr_emit_expr(tree);
    CG.TDN=0;
    free(fn.slots);
    hir_ctx_free(hc);
    return 1;
}

static void gen_func(Node*f){
    CG.NLOC=0; CG.CMPD_USED=0; memset(CG.USEDREG,0,sizeof(CG.USEDREG)); CG.NLOOP=0; CG.CURFN=f->s; CG.NFIXED=f->fx->nparams;
    CG.HIR_CALL_DEPTH=0;
    CG.NVMTV=0;                         /* 步长表按函数登记：形参序号在每个函数里重新数，不能沿用前面函数的条目 */
    for(int i=0;i<256;i++) CG.VLA_MARK[i]=-1;
    CG.NBLK=0;
    CG.NGOTOL=CG.NGOTOG=0;                                /* C2：per-function 标签集 */
    /* 0.1.20：函数级作用域树。0=根，1=形参，2=函数体块，其后动态子节点。 */
    CG.NSCOPE=0; scope_new(-1); int pscope=scope_new(0); CG.CUR_SCOPE=pscope;

    CG.FUNC_EPILOGUE=newlbl("epi");
    int anycall=has_any_call(f->fx->fbody);
    int hascall=has_call(f->fx->fbody);
    for(int vi=0;vi<SYM.NVMT;vi++) if(SYM.VMT[vi].fn==f){
        for(int d=0;d<SYM.VMT[vi].ndims;d++)
            if(SYM.VMT[vi].stat[d]<0 && has_call(SYM.VMT[vi].dim[d])){
                anycall=1; hascall=1;
            }
    }
    /* sret：返回 struct 的函数多一个隐藏参数 a0 = 调用方给的返回缓冲地址。
     * 参数寄存器的编号整体后移一位（a1..a7），与 Python 后端一致。 */
    CG.FUNC_SRET = struct_of(f->fx->ret_adt)!=NULL;   /* C2-a；M3-3b B2：语义键 */
    CG.FUNC_RET_BYTES = CG.FUNC_SRET ? (int)type_size(f->fx->ret_adt) : 0;   /* C3 */
    CG.FUNC_RET_ADT = f->fx->ret_adt;   /* B4-e：return 整浮转换判据（fsem 侧同源） */
    CG.FUNC_RET_BITW = 0; CG.FUNC_RET_BITS = 0;
    { Type*rat=f->fx->ret_adt;   /* C2-d：本单元定义恒有语义返回类型（导入函数不进 gen_func） */
      if(rat&&type_kind(rat)==TY_BITINT){ CG.FUNC_RET_BITW=rat->bit_width; CG.FUNC_RET_BITS=rat->bit_signed; }   /* C2-f：语义版 */
      CG.FUNC_RET_BOOL = rat&&type_kind(rat)==TY_BOOL; }
    int abase = CG.FUNC_SRET?1:0;
    pp_set(!anycall&&!f->fx->variadic, f->fx->nparams);   /* 必须在寄存器分配之前定池 */
    for(int i=0;i<f->fx->nparams;i++){
        LocVar*v=loc_new(); v->name=f->fx->params[i]; v->ty=f->fx->ptypes[i]; v->scope=pscope;
        /* 语义类型取解析期登记的（C1-2：形参的说明符与声明符按构造给出）；取不到的（不透明类型名等）为空 */
        v->adt=(f->fx->ptypes_adt&&i<f->fx->nparams)?f->fx->ptypes_adt[i]:NULL;
        if(vol_param_of(f,i)&&v->adt) v->adt=type_apply_volatile(v->adt);
        int isarr=(v->adt&&type_kind(v->adt)==TY_ARRAY);   /* C2-f：语义版 */
        /* 形参同理：char 类形参必须在入口按 tryte 归一化，故落栈后用 LB/LBU 读回。
         * struct 形参按值传：入口从 aN（= 源地址）逐字拷进本地副本，之后它就是
         * 一个普通结构体局部变量 —— 修改与调用方完全隔离。 */
        v->spilled = isarr || is_char_t(v->adt) || (v->adt&&type_kind(v->adt)==TY_BOOL) || (v->adt&&type_kind(v->adt)==TY_BITINT) || struct_of(v->adt)!=NULL   /* C2-d */
                     || (v->adt&&type_kind(v->adt)==TY_TINT2) || (v->adt&&type_kind(v->adt)==TY_TBOOL)
                     || is_va_list_t(v->adt)    /* va_arg 需取 ap 的地址：必须落槽 */
                     || type_is_volatile(v->adt);
        /* 叶子函数没有调用会踩 a0-a7，形参可以直接留在它到达时的寄存器里，
           省掉 `ADDI sN, aM, 0` 这次搬运。池从 a_nparams 起，不会与它们冲突。 */
        if(!anycall&&!isarr&&!is_char_t(v->adt)&&!(v->adt&&type_kind(v->adt)==TY_BOOL)&&!struct_of(v->adt)&&!type_is_volatile(v->adt)&&i<8-abase){
            v->reg=10+abase+i; reg_take(v->reg);
        }
    }
    VmtEntry *vent[16]; int vhid[16][9]; int vmv[16]; int nvent=0;
    for(int vi=0;vi<SYM.NVMT&&nvent<16;vi++) if(SYM.VMT[vi].fn==f){
        int idx=SYM.VMT[vi].idx;
        if(idx>=0&&idx<CG.NLOC&&SYM.VMT[vi].ndims>0){
            CG.LOC[idx].is_vmt=1; CG.LOC[idx].vmt_elem=SYM.VMT[vi].elem;   /* 语义类型已在形参登记处给出 */
            VmtVar *vv=&CG.VMTV[CG.NVMTV]; vv->var_idx=idx; vv->ndims=SYM.VMT[vi].ndims;
            for(int d=0;d<=SYM.VMT[vi].ndims;d++){
                LocVar*h=loc_new(); h->name=strdup("__vmt_stride");
                h->ty="int"; h->adt=slot_int_t(); h->spilled=1; h->scope=pscope;
                vhid[nvent][d]=CG.NLOC-1;
            }
            vent[nvent]=&SYM.VMT[vi]; vmv[nvent]=CG.NVMTV; CG.NVMTV++; nvent++;
        }
    }
    if(f->fx->variadic){ LocVar*vb=loc_new(); vb->name="__argbase"; vb->ty="int"; vb->adt=type_basic(CX.types,TY_INT); vb->spilled=1; vb->scope=pscope; }
    CG.FUNC_SRET_LOC=-1;
    if(CG.FUNC_SRET){ LocVar*vb=loc_new(); vb->name="__sretptr"; vb->ty="int*"; vb->adt=type_ptr(CX.types,slot_int_t(),0); vb->spilled=1; vb->scope=pscope;
                   CG.FUNC_SRET_LOC=CG.NLOC-1; }   /* 必须排在形参之后：下面按 LOC[i] 索引形参 */
    collect_decls(f->fx->fbody,pscope);
    CG.CUR_SCOPE=pscope;
    /* __tint2 局部强制落槽（2026-11-23 C2 方案 A）：存取即窄化语义只在
       SW4/LW4 路径上，寄存器驻留值会绕过截断/符号扩展（x=4000000000
       寄存器驻留直比 513215599 失败实证）——与 char/struct 同款处理 */
    for(int i=0;i<CG.NLOC;i++)
      if(!CG.LOC[i].is_static && !CG.LOC[i].spilled && ((CG.LOC[i].adt&&type_kind(CG.LOC[i].adt)==TY_TINT2) || (CG.LOC[i].adt&&type_kind(CG.LOC[i].adt)==TY_TBOOL)   /* C3：kind 判定 */
                                                   || (CG.LOC[i].adt&&type_kind(CG.LOC[i].adt)==TY_BITINT)))
        CG.LOC[i].spilled=1;   /* 存取即窄化口径：tint2/tbool 必经 LW4|LB / SW4|SB */
    for(int i=0;i<CG.NLOC;i++){
        if(CG.LOC[i].is_static) continue;                                /* 全局存储，不占帧/寄存器 */
        if(CG.LOC[i].spilled){
            if(CG.LOC[i].reg>0){ CG.USEDREG[CG.LOC[i].reg]=0; CG.LOC[i].reg=0; }   /* 取址后已落栈，归还寄存器 */
            continue;
        }
        if(CG.LOC[i].reg>0) continue;                                    /* 形参已就地占用 a 寄存器 */
        int r=reg_alloc_persistent();
        if(r<0) CG.LOC[i].spilled=1; else CG.LOC[i].reg=r;
    }
    int spill=0;
    for(int i=0;i<CG.NLOC;i++) if(!CG.LOC[i].is_static&&CG.LOC[i].spilled){
        if(!CG.LOC[i].adt&&!CG.LOC[i].is_vla){   /* C2-f：stride 语义化后 NULL adt 会静默算 0 造成槽别名 */
            fprintf(stderr,"internal: spilled local '%s' has no semantic type\n",CG.LOC[i].name);
            exit(1);
        }
        CG.LOC[i].off=spill;
        spill += CG.LOC[i].is_vla ? 16 + 8*(CG.LOC[i].vla_ndims+1) : (int)type_size(CG.LOC[i].adt);
    }
    /* 位运算/移位不再占任何 callee-saved 工作寄存器（2026-11-22 本征直发，
       方案 A 的 s7-s11 + s2-s6/s1 抢占机制退役）——工作寄存器需求归零。 */
    /* 大常量预装到空闲的 callee-saved 寄存器（仅叶子函数：那里 s 系是空的） */
    CG.CC_N=0;
    int fslot=collect_fn_consts(f->fx->fbody,1);
    if(!CG.PP_SAVED&&CG.CC_N>0){
        static int scout[6]={9,22,23,24,25,26};
        int got=0;
        for(int i=0;i<6&&got<CG.CC_N;i++)
            if(!CG.USEDREG[scout[i]]){ CG.USEDREG[scout[i]]=1; CG.CC_R[got++]=scout[i]; }
        CG.CC_N=got;                       /* 寄存器不够就少缓存几个 */
    } else CG.CC_N=0;
    /* 收集实际用到的、需要保存的寄存器（caller-saved 池无需保存） */
    int sregs[16],ns=0;
    if(CG.PP_SAVED){
        for(int k=0;k<CG.reg_pool_n;k++) if(CG.USEDREG[CG.PP_POOL[k]]) sregs[ns++]=CG.PP_POOL[k];
    } else {
        for(int k=0;k<CG.CC_N;k++) sregs[ns++]=CG.CC_R[k];   /* 常量缓存用的 s 寄存器同样要存 */
    }
    /* U2：只有本函数确有同类型浮点四则时才预留 F raw 搬运槽——整数函数帧布局
     * 逐字节不变（沿用 U1-0 的零漂移纪律）。每槽 8 tryte，TRV_FVAL_CAP 槽对应
     * facq 的 8 个 freg 虚拟号；槽号按分配深度递增，嵌套算术互不覆盖。
     * fspill>0 也算 need_frame：叶子函数原本无帧，但 F 搬运必须有 s0 相对槽。 */
    int fspill = fslot ? TRV_FVAL_CAP*8 : 0;
    int need_frame = hascall || spill>0 || ns>0 || fspill>0;
    if(getenv("TRV_DUMP_CC")) fprintf(stderr,"[cc] %s: CC_N=%d ns=%d spill=%d hascall=%d need_frame=%d\n",f->s,CG.CC_N,ns,spill,hascall,need_frame);
    /* 帧布局: s0 = 原sp+16; 原sp[0]=old fp, [8]=ra; saved s 寄存器从 s0+0 起;
     * spill 在 saved 之后，F 搬运槽在 spill 之后，跨调用区再在其后。
     * sp 抬升量须覆盖到 CSAVE/SRET/ARG 全顶部。 */
    int savbase=0;
    int spillbase=ns*8;
    CG.FSPILL_OFF = fspill ? spillbase + spill : -1;   /* spill 之后、跨调用区之前 */
    /* 跨调用区：TPOOL_CAP 个临时保存槽（按深度索引）+ 8 个实参暂存槽 */
    CG.CSAVE_OFF = spillbase + spill + fspill;
    CG.ARG_OFF   = CG.CSAVE_OFF + TPOOL_CAP*8;
    int narg_slots = 8; { int ma=max_args(f->fx->fbody); if(ma>narg_slots) narg_slots=ma+2; }
    int arg_maxd=0; call_argblk_walk(f->fx->fbody,0,&arg_maxd);
    int argsz=narg_slots*8; CG.ARG_SZ=argsz;
    /* sret 缓冲跟在实参暂存区之后：每个返回 struct 的调用点各占一块。 */
    /* 无签名的函数指针调用检查与 sret 缓冲编号共用一遍 AST（W2.4-③b，替代独立 sret_slot_walk）；
     * 除调用返回缓冲外，复合字面量 (TYPE){...} 的匿名临时缓冲也在此分配。 */
    int sret_bytes=0;
    untyped_agg_walk(f->fx->fbody,f->fx->ret_adt,0,&sret_bytes,1);
    /* 无调用的叶子函数：实参暂存区/跨调用区不存在，sret/compound
     * 缓冲直接从 CSAVE_OFF 起（不必留 ARG 区） */
    CG.SRET_BASE = hascall ? (CG.ARG_OFF + (arg_maxd+1)*argsz) : CG.CSAVE_OFF;
    int call_bytes = (hascall ? (TPOOL_CAP*8 + (arg_maxd+1)*argsz) : 0) + sret_bytes;
    int framesize=16+ns*8+spill+fspill+call_bytes;   /* sp 抬到帧顶（含 F 搬运槽） */
    /* M3-3c 三态：-1 = 本函数无栈帧（need_frame 假，s0 相对访问不存在）；>0 = 帧大小。
       未封块时 RecBlock.frame 保持 0（层 2 报 PARTIAL）。 */
    CG.CUR_FRAME = need_frame ? framesize : -1;
    if(need_frame){
        emit_ldst("SW", 8, 0, 2);
        if(hascall) emit_ldst("SW", 1, 8, 2);    /* 叶子函数不调别人，ra 不会被覆盖 */
        emit_ri("ADDI", FP, SP, 16);
        for(int k=0;k<ns;k++) emit_ldst("SW", sregs[k], savbase+k*8, 8);
        if(framesize>0){
            if(framesize<=1093) emit_ri("ADDI", SP, SP, framesize);   /* 小帧一步到位 */
            else { load_imm(SCRATCH,framesize); emit_rr("ADD", SP, SP, SCRATCH); }
        }
    }
    if(getenv("TRV_DUMP_LOC")) for(int i=0;i<CG.NLOC;i++)
        fprintf(stderr,"[loc] %-8s ty=%-10s sp=%d off=%d reg=%d\n",CG.LOC[i].name,CG.LOC[i].ty,CG.LOC[i].spilled,CG.LOC[i].off,CG.LOC[i].reg);
    /* spill 偏移改为相对 s0 */
    if(need_frame) for(int i=0;i<CG.NLOC;i++) if(CG.LOC[i].spilled) CG.LOC[i].off += spillbase;
    /* 步长槽的最终偏移在这里才定：此前在 spillbase 调整之前就拷进 VmtVar，叶函数
       spillbase=0 看不出来，非叶函数全部下移 ns*9——stride[1] 正好写进同函数的
       形参槽（形参当场被踩，p3 探针 VM −20 / 宿主 0，c50272c 起即如此）。 */
    for(int vi=0;vi<nvent;vi++){
        VmtVar *vv=&CG.VMTV[vmv[vi]];
        for(int d=0;d<=vent[vi]->ndims;d++)
            vv->stride_off[d]=CG.LOC[vhid[vi][d]].off;
    }
    /* 变参函数：参数块基址在 t6，存入隐藏槽供 va_start/va_arg 使用 */
    if(f->fx->variadic){ LocVar*vb=findloc("__argbase");
        if(vb){ store_off(31, 8, vb->off, slot_int_t()); } }
    /* sret：a0 是调用方给的返回缓冲地址。后面的参数拷贝只用临时寄存器，不碰 a0。 */
    if(CG.FUNC_SRET){ store_off(10, 8, CG.LOC[CG.FUNC_SRET_LOC].off, slot_int_t()); }
    CG.TDN=0;
    /* 参数寄存器窗口：sret 占掉 a0，只剩 a1..a7。多出来的从参数块 t6 + i*8 取
     * （块内索引不随 sret 平移，与调用方的存放位置一一对应；TF40 字=8 tryte）。 */
    for(int i=8-abase;i<f->fx->nparams;i++){
        LocVar*v=&CG.LOC[i];
        int r=tacq(); load_off(r, 31, i*8, slot_int_t());
        if(struct_of(v->adt)){                   /* 块里放的是源地址：拷进本地副本 */
            int dst=tacq();
            addr_add_off(dst, 8, v->off);
            copy_words(dst,r,(long long)type_size(v->adt));   /* C2-c */
        }
        else if(v->spilled) store_off(r,8,v->off,v->adt);
        else emit_ri("ADDI", v->reg, r, 0);
        CG.TDN=0;
    }
    for(int i=0;i<CG.CC_N;i++) load_imm128(CG.CC_R[i],(tri_wide)CG.CC_V[i]);   /* 大常量只装一次 */
    /* 参数装载（在帧建立后） */
    CG.TDN=0;
    for(int i=0;i<f->fx->nparams&&i<8-abase;i++){
        LocVar*v=&CG.LOC[i];
        if(struct_of(v->adt)){
            /* 按值传参：aN 里是源地址，逐字拷进本地副本后就是普通结构体局部变量，
             * 之后的成员读写与取址全都走既有路径，调用方完全看不到这里的变化。 */
            int dst=tacq(), src=tacq();
            addr_add_off(dst, 8, v->off);
            emit_ri("ADDI", src, 10+i+abase, 0);
            copy_words(dst,src,(long long)type_size(v->adt));   /* C2-c */
            CG.TDN=0;
        }
        else if(v->spilled){
            /* 形参落栈时也按类型写：char 形参用 SB 把入参截到 1 tryte，
             * 后续 LB/LBU 读回时符号性才与 C 一致；__tint2 形参同理——
             * SW4 把入参截/符号化到 20-trit（实参寄存器传的是全宽词，
             * 不截则 callee 读到未窄化值）。 */
            if(is_char_t(v->adt) || (v->adt&&type_kind(v->adt)==TY_BOOL) || (v->adt&&type_kind(v->adt)==TY_TINT2) || (v->adt&&type_kind(v->adt)==TY_TBOOL) || (v->adt&&type_kind(v->adt)==TY_BITINT)){   /* C2-f */
                int r=tacq(); emit_ri("ADDI", r, 10+i+abase, 0);
                store_off(r,8,v->off,v->adt); CG.TDN=0;
            } else { store_off(10+i+abase, 8, v->off, v->adt); }
        }
        else if(v->reg!=10+abase+i) emit_ri("ADDI", v->reg, 10+i+abase, 0);
    }
    CG.TDN=0;
    /* 表达式临时池扩展：7 个固定槽 + 当前函数未被局部/形参占用的 a0-a7。
     * 非叶函数的形参已迁到 s 系，a 系在体内空闲；叶函数的 a 系被
     * 形参/局部占用，只补 USEDREG 为空的。调用点会保存全部活跃临时。 */
    CG.TN=7;
    for(int r=10;r<18;r++) if(!CG.USEDREG[r] && CG.TN<TPOOL_CAP) CG.TPOOL[CG.TN++]=r;
    /* VMT 形参：等所有形参落位后按内层→外层求值维度，写每层 stride 槽。 */
    for(int vi=0;vi<nvent;vi++){
        VmtVar *vv=&CG.VMTV[vmv[vi]];
        int nd=vent[vi]->ndims;
        int a=tacq(); load_imm(a,vent[vi]->elem);
        store_off(a,8,vv->stride_off[nd],slot_int_t()); CG.TDN=0;
        for(int l=nd-1;l>=0;l--){
            int d;
            if(vent[vi]->stat[l]>=0){ d=tacq(); load_imm(d,vent[vi]->stat[l]); }
            else d=eval(vent[vi]->dim[l]);
            int acc=tacq();
            load_off(acc,8,vv->stride_off[l+1],slot_int_t());
            emit_rr("MUL", acc, acc, d);
            store_off(acc,8,vv->stride_off[l],slot_int_t());
            CG.TDN=0;
        }
    }
    CG.TY_ANNOT=1;                          /* B6：本函数体生成期间记忆化表达式类型 */
    {   /* W4.1d A 轨：撤 TRV_HIR_EXPR=0 逃生舱——IR 路径是唯一代码生成路径（环境变量不再改变分派）。
         * 仅保留准入层（VMT / 返回类型 / 形状）与 hir_tree_ok 失败时的整函数回退；
         * W2.3 默认开闸暴露 VMT（运行期数组形参步长表）HIR 发射未实现：
         * 有 VMT 元数据的函数整函数回退旧路径。 */
      int hvmt=0;
      for(int vmi=0;vmi<SYM.NVMT;vmi++) if(SYM.VMT[vmi].fn==f){ hvmt=1; break; }
      /* 返回类型：int / 指针按字标量走（见 hir_scalar_word）；void 函数本片也进双轨——
       * 旧路径对无值 return 发的是「ADDI 10,ZERO,0 + 尾声跳转」，IR 侧逐条镜像。
       * sret / 位宽返回 / _Bool 返回仍回退（各自的返回协议不同）。 */
      int hbase = !hvmt
                  && CG.FUNC_RET_ADT
                  && (hir_scalar_word(CG.FUNC_RET_ADT)||type_kind(CG.FUNC_RET_ADT)==TY_VOID
                      ||hirl_is_rec(CG.FUNC_RET_ADT))
                  && !CG.FUNC_RET_BITW;
      int hsc=CG.CUR_SCOPE;                 /* 与 gen_stmt 的 N_BLOCK 切换同步：局部变量在块作用域里 */
      int hdid=0;                           /* 本函数是否走 IR（按函数计数，防整文件口径掩盖回退） */
      if(hbase&&f->fx->fbody) ast_annot_stmt(f->fx->fbody,CG.CUR_SCOPE);   /* W2.4-①b：显式类型预标注 */
      if(hbase&&f->fx->fbody&&f->fx->fbody->k==N_BLOCK&&f->fx->fbody->scope)
          CG.CUR_SCOPE=f->fx->fbody->scope;
      if(hbase&&hir_tree_ok(f->fx->fbody,0)){
          /* DEF-HIR-DROP-NULLSTMT-01（2026-12-20）：准入放行后 lowering 仍可能失败——整函数回退旧路径，
           * 按回退计数；STATS 下多打一行 HIRFB <函数名>，把这种不一致与准入拒收分开。 */
          hdid=gen_tree_body_via_hir(f->fx->fbody);
          if(getenv("TRV_HIR_EXPR_STATS")){
              TRV_HIR_FN_TOTAL++;
              if(hdid) TRV_HIR_FN_IR++;
              else fprintf(stderr,"HIRFB %s\n",f->s);
          }
          if(!hdid) gen_stmt(f->fx->fbody);
      }
      else {
          if(getenv("TRV_HIR_EXPR_STATS")) TRV_HIR_FN_TOTAL++;
          gen_stmt(f->fx->fbody);
      }
      if(getenv("TRV_HIR_EXPR_STATS")) fprintf(stderr,"HIRFN %s %d\n",f->s,hdid);
      CG.CUR_SCOPE=hsc; }
    CG.TY_ANNOT=0;
    if(!ends_with_return(f->fx->fbody)) emit_ri("ADDI", 10, ZERO, 0);   /* 仅兜底路径需要 */
    lbl(CG.FUNC_EPILOGUE);
    if(need_frame){
        for(int k=0;k<ns;k++) emit_ldst("LW", sregs[k], savbase+k*8, 8);
        if(hascall) emit_ldst("LW", 1, -8, 8);
        emit_ri("ADDI", SP, FP, -16);
        emit_ldst("LW", 8, 0, 2);
    }
    emit_jalr0(ZERO,RA);
}


#pragma GCC diagnostic pop
// clang-format on
