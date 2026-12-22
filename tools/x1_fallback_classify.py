#!/usr/bin/env python3
"""X1 回退函数的阻断原因分类（只读）。

tools/x1_preflight.py 只报「多少函数回退」；这里回答「为什么回退」。把一份 scratch 副本的
trirv_cc 注入一段分类代码（TRV_HIR_WHY=1 时生效），对每个回退函数打印它的全部阻断原因
标签：函数级条件（变参 / 返回类型 / sret）、语句级（左值形态、声明类型、VLA、goto…）、
表达式级（类型、调用位置、调用形态、运算符…）。

分类代码只调用既有谓词（hir_tree_ok / hir_expr_tree / hir_call_fast_ok …），并按同一批条件
给「节点自身原因」打标签：节点被拒且子节点都被收 → 自身原因；节点被拒但找不到自身原因也
没有子节点被拒 → UNKNOWN（分类器缺口，必须为 0，否则结论不可用）。不写任何仓库源码。

两个文本锚点（钩子行、插入点）随 cc/cc.c 演进会失效：失效时报错退出（anchor count），按报错更新
锚点后再跑，不要在锚点缺失时下结论。

用法：python3 tools/x1_fallback_classify.py [--json PATH] [--funcs] [--label 标签]
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_ROOT = _HERE
while not os.path.isfile(os.path.join(_ROOT, "tests", "_bootstrap.py")):
    _ROOT = os.path.dirname(_ROOT)
    if _ROOT == os.path.dirname(_ROOT):
        raise SystemExit("找不到仓库根（tests/_bootstrap.py）")
sys.path.insert(0, os.path.join(_ROOT, "tests"))
import _bootstrap  # noqa: E402
from _build_cache import (HOSTCC, HOST_STDCKDINT_INC, build_cport,  # noqa: E402
                          unity_deps)

ROOT = _bootstrap._R
GOLDEN = os.path.join(ROOT, "tests", "golden", "routeb-449962d.json")
HOOK = "          if(getenv(\"TRV_HIR_EXPR_STATS\")) TRV_HIR_FN_TOTAL++;\n"
HOOK_INS = "          if(getenv(\"TRV_HIR_WHY\")) xw_function(f,hbase);\n"
INSERT_BEFORE = "static HirNode *hir_expr_chain_lower(Node *e, HirCtx *hc){\n"
BLOCK = r'''
/* [X1W] scratch 专用（tools/x1_fallback_classify.py 注入）：回退函数的阻断原因分类。
 * 只调用既有谓词并按同一批条件给「节点自身原因」打标签；不改任何判定、不参与发码。 */
static const char *XW_FN;
static long XW_EMIT;
static void xw(const char *label){
    fprintf(stderr,"X1W %s %s\n",XW_FN?XW_FN:"?",label);
    XW_EMIT++;
}
static void xw2(const char *a,const char *b){
    char buf[96];
    snprintf(buf,sizeof buf,"%s:%s",a,b);
    xw(buf);
}
static void xwk(const char *a,int k){
    const char *t;
    switch(k){
    case TY_BOOL: case TY_TBOOL: t="bool"; break;
    case TY_CHAR: case TY_SCHAR: case TY_UCHAR: t="char"; break;
    case TY_SHORT: case TY_USHORT: t="short"; break;
    case TY_INT: t="int"; break;
    case TY_UINT: t="uint"; break;
    case TY_LONG: case TY_ULONG: case TY_LLONG: case TY_ULLONG: t="long"; break;
    case TY_FLOAT: case TY_DOUBLE: case TY_LDOUBLE: t="float"; break;
    case TY_PTR: t="ptr"; break;
    case TY_ARRAY: t="array"; break;
    case TY_STRUCT: case TY_UNION: t="agg"; break;
    case TY_ENUM: t="enum"; break;
    case TY_VOID: t="void"; break;
    case TY_COMPLEX: t="complex"; break;
    case TY_BITINT: t="bitint"; break;
    default: t="other"; break;
    }
    xw2(a,t);
}
static const char *xw_nodek(int k){
    switch(k){
    case N_NUM: return "num"; case N_STR: return "str"; case N_VAR: return "var"; case N_BIN: return "bin";
    case N_UN: return "un"; case N_ASSIGN: return "assign"; case N_CALL: return "call"; case N_INDEX: return "index";
    case N_MEMBER: return "member"; case N_SIZEOF: return "sizeof"; case N_PREINC: return "preinc";
    case N_POSTINC: return "postinc"; case N_DEREF: return "deref"; case N_ADDR: return "addr";
    case N_BLOCK: return "block"; case N_DECL: return "decl"; case N_IF: return "if"; case N_WHILE: return "while";
    case N_FOR: return "for"; case N_RETURN: return "return"; case N_EXPR: return "exprstmt"; case N_BREAK: return "break";
    case N_CONT: return "continue"; case N_FUNC: return "func"; case N_INITLIST: return "initlist";
    case N_VASTART: return "vastart"; case N_VAARG: return "vaarg"; case N_VAEND: return "vaend";
    case N_DOWHILE: return "dowhile"; case N_CAST: return "cast"; case N_LABEL: return "label"; case N_GOTO: return "goto";
    case N_SWITCH: return "switch"; case N_CASE: return "case"; case N_DEFAULT: return "default";
    case N_COMPOUND: return "compound";
    default: return "?";
    }
}
static int xw_is_agg_kind(int k){ return k==TY_STRUCT||k==TY_UNION||k==TY_ARRAY; }

/* 调用：pos=0 = 不允许顶层调用的位置（cond / arg / init / 树内）；pos=1 = 允许（语句 / return / 赋值右值） */
static void xw_expr(Node *n,int pos,const char *ctx);
static void xw_call(Node *n,int pos,const char *ctx){
    int i;
    Type *rt;
    (void)pos; (void)ctx;     /* F3-a-17 CALL-POS：表达式位置的调用已放开，不再按位置整族拒绝 */
    if(!n->s||!n->cx){ xw("call-shape:shapeless"); return; }
    if(!strcmp(n->s,"__builtin_tri_lit")){ xw("call-shape:builtin"); return; }
    if(n->s[0]=='('){
        /* F3-a-19 SMALL-4：(*target)(...) 间接调用已放开；F3-a-21 起目标按 call_target_reg 的
         * 解引用跳过规则校验（(*p)(...) 跳过 N_DEREF 只看 p）；其余间接形态仍回退 */
        Node *tgt=n->e; Type *tt;
        if(strcmp(n->s,"(*target)")||!tgt||has_any_call(tgt)){ xw("call-shape:indirect"); return; }
        tt=expr_type_adt(tgt);
        if(tgt->k==N_DEREF&&!(tt&&type_kind(tt)==TY_PTR)){
            if(!tgt->e||!hir_expr_tree(tgt->e)) xw("call-shape:indirect");
        } else if(!hir_expr_tree(tgt)) xw("call-shape:indirect");
        return;
    }
    /* 第十三片：syscall 调用已放开（慢路径 + ECALL）——继续检查实参 */
    if(findloc(n->s)!=NULL||global_find(n->s)!=NULL){ xw("call-shape:indirect"); return; }
    if(!is_known_fn(n->s)){ xw("call-shape:unknown"); return; }
    if(fn_is_variadic(n->s)) xw("call-shape:variadic");
    if(n->cx->nargs>8) xw("call-shape:nargs");
    rt=call_ret_adt(n);
    if(!rt||(type_kind(rt)!=TY_INT&&type_kind(rt)!=TY_PTR&&type_kind(rt)!=TY_CHAR&&type_kind(rt)!=TY_SCHAR
             &&type_kind(rt)!=TY_UCHAR&&type_kind(rt)!=TY_BOOL&&type_kind(rt)!=TY_VOID)) xwk("call-ret",rt?type_kind(rt):-1);
    for(i=0;i<n->cx->nargs;i++){
        Node *a=n->cx->args[i];
        Type *pa=call_param_adt(n,i);
        if(!pa||(type_kind(pa)!=TY_INT&&type_kind(pa)!=TY_PTR&&type_kind(pa)!=TY_CHAR&&type_kind(pa)!=TY_SCHAR
                 &&type_kind(pa)!=TY_UCHAR&&type_kind(pa)!=TY_BOOL)){ xwk("call-param",pa?type_kind(pa):-1); continue; }
        if(a&&a->k==N_NUM){ if(!hir_leaf_ok(a)) xw("lit:neg-or-wide"); continue; }
        if(a&&a->k==N_VAR){
            LocVar *v=findloc(a->s);
            if(!v){
                Global *gg=global_find(a->s);
                int gok=0;
                if(gg&&gg->adt){
                    if(type_kind(gg->adt)==TY_ARRAY&&type_base(gg->adt)){
                        int ek=type_kind(type_base(gg->adt));
                        gok=(ek==TY_INT||ek==TY_PTR||ek==TY_CHAR||ek==TY_SCHAR
                             ||ek==TY_UCHAR||ek==TY_BOOL);
                    } else if((type_kind(gg->adt)==TY_INT||type_kind(gg->adt)==TY_PTR
                               ||type_kind(gg->adt)==TY_CHAR||type_kind(gg->adt)==TY_SCHAR
                               ||type_kind(gg->adt)==TY_UCHAR||type_kind(gg->adt)==TY_BOOL)
                              &&!type_is_volatile(gg->adt)) gok=1;
                }
                if(!gok) xw("call-arg:global");
            }
            else if(v->is_static) xw("call-arg:static");
            else if(v->is_vla) xw("call-arg:vla");
            else if(!v->adt) xw("call-arg:notype");
            else if(type_kind(v->adt)==TY_ARRAY){
                Type *eb=type_base(v->adt);
                int ek=eb?type_kind(eb):-1;
                if(!eb||(ek!=TY_INT&&ek!=TY_PTR&&ek!=TY_CHAR&&ek!=TY_SCHAR&&ek!=TY_UCHAR&&ek!=TY_BOOL))
                    xwk("call-arg",ek);
            }
            else if(type_kind(v->adt)!=TY_INT&&type_kind(v->adt)!=TY_PTR
                    &&type_kind(v->adt)!=TY_CHAR&&type_kind(v->adt)!=TY_SCHAR
                    &&type_kind(v->adt)!=TY_UCHAR&&type_kind(v->adt)!=TY_BOOL)
                xwk("call-arg",v->adt?type_kind(v->adt):-1);
            else if(struct_of(v->adt)) xwk("call-arg",type_kind(v->adt));
            continue;
        }
        if(a&&hir_expr_tree(a)) continue;      /* 第十二片：一般实参表达式已放开 */
        xw2("call-arg-expr",xw_nodek(a?a->k:-1));
        xw_expr(a,0,"call-arg");
    }
}

static void xw_expr(Node *n,int pos,const char *ctx){
    long before;
    if(!n) return;
    switch(n->k){
    case N_NUM: case N_STR: case N_VAR: case N_BIN: case N_UN: case N_ASSIGN: case N_CALL:
    case N_INDEX: case N_MEMBER: case N_SIZEOF: case N_PREINC: case N_POSTINC: case N_DEREF:
    case N_ADDR: case N_VAARG: case N_CAST: case N_COMPOUND: case N_INITLIST: case N_IF:
        break;
    default: return;                      /* 语句种类交给 xw_stmt */
    }
    if((n->k==N_CALL&&pos)?hir_call_fast_ok(n):hir_expr_tree(n)) return;
    before=XW_EMIT;
    switch(n->k){                          /* 节点自身原因：与 hir_expr_tree 的 return 0 条件逐条同集 */
    case N_NUM: if(!hir_leaf_ok(n)) xw("lit:neg-or-wide"); break;
    case N_STR: xw("str"); break;
    case N_VAR: {
        LocVar *lv=findloc(n->s); Global *g;
        if(lv){ if(lv->is_vla) xw("var-local:vla");
                if(!lv->adt) xw("var-local:notype");
                else { int k=type_kind(lv->adt);
                       if(k==TY_ARRAY){
                           Type *eb=type_base(lv->adt); int ek=eb?type_kind(eb):-1;
                           if(!lv->spilled||lv->is_vla||lv->is_static||!eb
                              ||(ek!=TY_INT&&ek!=TY_PTR&&ek!=TY_CHAR&&ek!=TY_SCHAR
                                 &&ek!=TY_UCHAR&&ek!=TY_BOOL)) xwk("var-local",ek);
                       }
                       else if(k!=TY_INT&&k!=TY_PTR&&k!=TY_CHAR&&k!=TY_SCHAR&&k!=TY_UCHAR&&k!=TY_BOOL) xwk("var-local",k); } }
        else { g=global_find(n->s); if(!g) xw("var:unknown");
               else if(g->adt&&xw_is_agg_kind(type_kind(g->adt))) xwk("var-global",type_kind(g->adt));
               else if(g->adt&&!(type_kind(g->adt)==TY_INT||type_kind(g->adt)==TY_PTR
                                 ||type_kind(g->adt)==TY_CHAR||type_kind(g->adt)==TY_SCHAR
                                 ||type_kind(g->adt)==TY_UCHAR||type_kind(g->adt)==TY_BOOL))
                   xwk("var-global",type_kind(g->adt)); }
        break; }
    case N_CAST: { Type *t=expr_type_adt(n); int tk=t?type_kind(t):-1;
        Type *from=expr_type_adt(n->e);
        if(from&&type_kind(from)==TY_ARRAY&&t
           &&(tk==TY_PTR||hir_int_target(t))
           &&tk!=TY_BOOL&&tk!=TY_TBOOL&&tk!=TY_CHAR&&tk!=TY_SCHAR&&tk!=TY_UCHAR
           &&tk!=TY_BITINT&&tk!=TY_TINT2){
            if(!hir_expr_tree(n->e)) xw_expr(n->e,0,"cast-operand");
            break;
        }
        if(tk==TY_PTR){
            int ck=hir_conv_classify(expr_type_adt(n->e),t,H_CTX_CAST);
            if(ck!=H_CONV_NONE&&ck!=H_CONV_PTRINT) xw("cast:ptr-class");
        }
        else if(!hir_int_target(t)) xwk("cast",tk);
        else { int ck=hir_conv_classify(expr_type_adt(n->e),t,H_CTX_CAST);
               if(ck!=H_CONV_NONE&&ck!=H_CONV_EXT&&ck!=H_CONV_TRUNC&&ck!=H_CONV_TRUTH
                  &&ck!=H_CONV_PTRINT)
                   xw("cast:conv-class"); }
        break; }
    case N_ADDR:
        if(!n->e){ xw("addr:empty"); break; }
        if(n->e->k==N_VAR){
            LocVar *v=findloc(n->e->s);
            if(v){
                if(v->is_vla) xw("addr:vla");
                else if(v->is_static) xw("addr:static");
                else if(!v->adt) xw("addr:notype");
                else if(type_kind(v->adt)==TY_ARRAY) xw("addr:array");
                else if(!v->spilled) xw("addr:local-not-spilled");
            } else if(!global_find(n->e->s)) xw("addr:unknown");
        } else if(n->e->k==N_DEREF){
            /* F3-a-31 ADDR-DEREF：&*p 已放开（地址=指针值，rwcopy 包装） */
            if(!n->e->e||!hir_expr_tree(n->e->e)) xw("addr:deref-base");
        } else if(n->e->k==N_MEMBER){
            Node *m=n->e; Type *bt=expr_type_adt(m->l);
            if(!m->arrow){
                if(m->l->k!=N_VAR){ xw("addr:member-dot-base"); }
                else { LocVar *lv=findloc(m->l->s); Global *g;
                       if(lv){ if(!lv->adt||type_kind(lv->adt)!=TY_STRUCT||!lv->spilled) xw("addr:member-dot-base"); }
                       else { g=global_find(m->l->s); if(!g||!g->adt||type_kind(g->adt)!=TY_STRUCT) xw("addr:member-dot-base"); } }
            } else if(!hir_expr_tree(m->l)) xw("addr:member-base");
            if(m->arrow&&bt) bt=type_base(bt);
            if(!bt||type_kind(bt)!=TY_STRUCT||!type_struct_info(bt)) xw("addr:member-base");
        } else xw("addr:non-var");
        break;
    case N_DEREF: { Type *bt=n->e?expr_type_adt(n->e):NULL; Type *ty=bt?type_base(bt):NULL;
        if(!ty) xw("deref:notype");
        else if(xw_is_agg_kind(type_kind(ty))) xwk("deref-of",type_kind(ty));
        else { int k=type_kind(ty); if(k!=TY_INT&&k!=TY_PTR&&k!=TY_CHAR&&k!=TY_SCHAR&&k!=TY_UCHAR&&k!=TY_BOOL) xwk("deref-of",k); }
        break; }
    case N_INDEX: { Type *bt=n->l?expr_type_adt(n->l):NULL; Type *et=bt?type_base(bt):NULL; Global *g;
        if(!et) xw("index:notype"); else if(xw_is_agg_kind(type_kind(et))) xwk("index-of",type_kind(et));
        else { int k=type_kind(et); if(k!=TY_INT&&k!=TY_PTR&&k!=TY_CHAR&&k!=TY_SCHAR&&k!=TY_UCHAR&&k!=TY_BOOL) xwk("index-of",k); }
        if(!n->r) xw("index:nosub");
        else if(n->r->k!=N_NUM||n->r->numw<0){
            if(!hir_expr_tree(n->r)) xw("index:subscript");
        }
        if(n->l&&n->l->k==N_VAR){
            LocVar *lv=findloc(n->l->s);
            if(lv){
                if(type_kind(lv->adt)==TY_ARRAY){
                    if(lv->is_vla) xw("index:local-vla");
                    else if(lv->is_static) xw("index:local-static");
                    else if(!lv->spilled) xw("index:local-not-spilled");
                }
            } else { g=global_find(n->l->s); if(!g) xw("index:base-unknown");
                     else if(!(g->adt&&(type_kind(g->adt)==TY_ARRAY||type_kind(g->adt)==TY_PTR)))
                         xwk("index:base-var",g->adt?type_kind(g->adt):-1); } }
        break; }
    case N_MEMBER: { Type *bt=n->l?expr_type_adt(n->l):NULL;
        if(!n->arrow){
            Global *g;
            if(n->l->k!=N_VAR) { xw("member:dot-base"); break; }
            { LocVar *lv=findloc(n->l->s);
              if(lv){ if(!lv->adt||type_kind(lv->adt)!=TY_STRUCT||!lv->spilled){ xw("member:dot-base"); break; } }
              else { g=global_find(n->l->s); if(!g||!g->adt||type_kind(g->adt)!=TY_STRUCT){ xw("member:dot-base"); break; } } }
        }
        if(n->arrow&&bt) bt=type_base(bt);
        if(!bt||type_kind(bt)!=TY_STRUCT||!type_struct_info(bt)) xw("member:base");
        else { TypeStruct *sd=type_struct_info(bt); int mi,found=0;
               for(mi=0;mi<sd->nfields;mi++) if(sd->fields[mi].name&&!strcmp(sd->fields[mi].name,n->s)){ found=1;
                   if(!sd->fields[mi].type){ xw("member:notype"); }
                   else { int k=type_kind(sd->fields[mi].type);
                          if(k!=TY_INT&&k!=TY_PTR&&k!=TY_CHAR&&k!=TY_SCHAR&&k!=TY_UCHAR&&k!=TY_BOOL) xwk("member",k); } }
               if(!found) xw("member:missing"); }
        break; }
    case N_UN: if(!n->s) xw("un:none"); else if(strcmp(n->s,"-")&&strcmp(n->s,"!")&&strcmp(n->s,"~")) xw2("un-op",n->s); break;
    case N_ASSIGN: xw2("assign-expr",ctx); break;
    case N_PREINC: case N_POSTINC: xw("incdec"); break;
    case N_SIZEOF: xw("sizeof"); break;
    case N_COMPOUND: xw("compound-lit"); break;
    case N_INITLIST: xw("init-list"); break;
    case N_VAARG: xw("va-arg"); break;
    case N_IF: xw("ternary"); break;
    case N_CALL: xw_call(n,pos,ctx); break;
    case N_BIN: {
        const char *op=n->s;
        int arith = op&&(!strcmp(op,"+")||!strcmp(op,"-")||!strcmp(op,"*")||!strcmp(op,"/")||!strcmp(op,"%"));
        int cmp = op&&hir_cmp_op(op)>=0;
        if(!op) xw("bin:none");
        else if(!arith&&!cmp) xw2("bin-op",op);
        else if(!strcmp(op,"*")){
            int l=n->l&&n->l->k==N_NUM, r=n->r&&n->r->k==N_NUM;
            /* 第九片已放开：一侧字面量且强度削减成立（c 非 0/±1、另一侧非字面量、
             * 落 long long、mul_chain_cost<=12）——其余（超链长等）仍阻断 */
            if(l!=r){
                long long c;
                Node *nm=l?n->l:n->r, *vr=l?n->r:n->l;
                if(nm->numw!=(tri_wide)(long long)nm->numw) xw("bin:mul-lit-wide");
                else { c=(long long)nm->numw;
                       if(c==0||c==1||c==-1) xw("bin:mul-lit-trivial");
                       else if(vr->k==N_NUM) xw("bin:mul-lit-both");
                       else if(mul_chain_cost(c)>12) xw("bin:mul-lit-chain"); }
            } }
        else if(!strcmp(op,"+")||!strcmp(op,"-")){
            Type *lt=expr_type_adt(n->l), *rt2=expr_type_adt(n->r);
            int lk=lt?type_kind(lt):-1, rk=rt2?type_kind(rt2):-1;
            if(lk==TY_PTR||lk==TY_ARRAY||rk==TY_PTR||rk==TY_ARRAY) xw("bin:ptr-arith"); }
        break; }
    default: break;
    }
    switch(n->k){                          /* 子表达式（树内位置）继续找自身原因 */
    case N_CAST: xw_expr(n->e,0,"cast-operand"); break;
    case N_UN: xw_expr(n->e,0,"un-operand"); break;
    case N_DEREF: xw_expr(n->e,0,"deref-operand"); break;
    case N_BIN: xw_expr(n->l,0,"operand"); xw_expr(n->r,0,"operand"); break;
    case N_ASSIGN: xw_expr(n->l,0,"assign-lhs"); xw_expr(n->r,0,"assign-rhs"); break;
    case N_INDEX: xw_expr(n->l,0,"index-base"); if(n->r&&n->r->k!=N_NUM) xw_expr(n->r,0,"index-sub"); break;
    case N_MEMBER: xw_expr(n->l,0,"member-base"); break;
    case N_IF: xw_expr(n->cond,0,"ternary-cond"); xw_expr(n->then,0,"ternary-then"); xw_expr(n->els,0,"ternary-else"); break;
    case N_CALL: if(n->cx) for(int i=0;i<n->cx->nargs;i++) xw_expr(n->cx->args[i],0,"call-arg"); break;
    case N_PREINC: case N_POSTINC: xw_expr(n->e,0,"incdec-operand"); break;
    default: break;
    }
    if(XW_EMIT==before) xw2("UNKNOWN-expr",xw_nodek(n->k));
}

static int xw_agg_copy_rhs_ok(Node *rhs, Type *dstty){
    LocVar *rv;
    if(!rhs||rhs->k!=N_VAR||!rhs->s) return 0;
    if(!dstty||!(type_kind(dstty)==TY_STRUCT||type_kind(dstty)==TY_UNION)) return 0;
    rv=findloc(rhs->s);
    if(!rv||rv->is_static||rv->is_vla||!rv->adt||!rv->spilled) return 0;
    if(!(type_kind(rv->adt)==TY_STRUCT||type_kind(rv->adt)==TY_UNION)||type_is_volatile(rv->adt)) return 0;
    return type_compatible(dstty,rv->adt);
}
static void xw_assign(Node *as){           /* hir_assign_stmt_ok 口径 */
    LocVar *v=NULL;
    if(!as->l||!as->r){ xw("assign:shapeless"); return; }
    if(as->l->k==N_MEMBER){
        /* 第七片已放开：int 标量成员左值（p->x / g.x）、箭头基址可降级、右值不提到基址 */
        int ok=1;
        { Type *mt=expr_type_adt(as->l);
          if(!mt||(type_kind(mt)!=TY_INT&&type_kind(mt)!=TY_PTR&&type_kind(mt)!=TY_CHAR
                   &&type_kind(mt)!=TY_SCHAR&&type_kind(mt)!=TY_UCHAR&&type_kind(mt)!=TY_BOOL)){
              xwk("assign-lvalue:member",mt?type_kind(mt):-1); ok=0; } }
        if(ok&&as->l->arrow){ if(!hir_expr_tree(as->l->l)){ xw("assign-lvalue:member:base"); ok=0; } }
        if(ok&&!as->l->arrow){
            Global *g;
            if(as->l->l->k!=N_VAR){ xw("assign-lvalue:member:dot-base"); ok=0; }
            else {
                LocVar *lv=findloc(as->l->l->s);
                if(lv){ if(!lv->adt||type_kind(lv->adt)!=TY_STRUCT||!lv->spilled){ xw("assign-lvalue:member:dot-base"); ok=0; } }
                else { g=global_find(as->l->l->s); if(!g||!g->adt||type_kind(g->adt)!=TY_STRUCT){ xw("assign-lvalue:member:dot-base"); ok=0; } }
            }
        }
        if(ok&&as->l->l->k==N_VAR&&as->l->l->s&&hir_expr_mentions(as->r,as->l->l->s)
           &&as->r->k==N_BIN&&as->r->l==as->l){
            xw("assign-lvalue:member:self"); ok=0; }
        if(ok){
            if(as->r->k==N_NUM){ if(!hir_leaf_ok(as->r)) xw("lit:neg-or-wide"); }
            else if(as->r->k==N_CALL){ if(!hir_call_fast_ok(as->r)) xw_call(as->r,1,"assign-rhs"); }
            else xw_expr(as->r,1,"assign-rhs");
        }
        return;
    }
    if(as->l->k!=N_VAR){
        if(as->l->k==N_DEREF){
            /* 第二十二片 DEREF-WRITE：显式 `*p = v` 已放开（复合共享节点仍回退）。
             * ABI-1a：解引用聚合体左值 = 局部聚合体右值走整块拷贝（H_S_COPY）。 */
            int ok=1;
            { Type *lt=expr_type_adt(as->l);
              if(lt&&(type_kind(lt)==TY_STRUCT||type_kind(lt)==TY_UNION)){
                  if(as->l->e&&hir_expr_tree(as->l->e)
                     &&!(as->r->k==N_BIN&&as->r->l==as->l)
                     &&xw_agg_copy_rhs_ok(as->r,lt)) return;
              } }
            { Type *lt=expr_type_adt(as->l);
              if(!lt||!(type_kind(lt)==TY_INT||type_kind(lt)==TY_PTR||type_kind(lt)==TY_CHAR
                        ||type_kind(lt)==TY_SCHAR||type_kind(lt)==TY_UCHAR||type_kind(lt)==TY_BOOL)){
                  xwk("assign-lvalue:deref",lt?type_kind(lt):-1); ok=0; } }
            if(ok&&(!as->l->e||!hir_expr_tree(as->l->e))){ xw("assign-lvalue:deref:base"); ok=0; }
            if(ok&&as->r->k==N_BIN&&as->r->l==as->l){ xw("assign-lvalue:deref:self"); ok=0; }
            if(ok){
                if(as->r->k==N_NUM){ if(!hir_leaf_ok(as->r)) xw("lit:neg-or-wide"); }
                else if(as->r->k==N_CALL){ if(!hir_call_fast_ok(as->r)) xw_call(as->r,1,"assign-rhs"); }
                else xw_expr(as->r,1,"assign-rhs");
            }
        }
        else if(as->l->k==N_INDEX){
            /* 第二十七片 INDEX：显式 `d[i] = v` 已放开（复合共享节点仍回退） */
            int ok=1;
            { Type *lt=expr_type_adt(as->l);
              if(!lt||!(type_kind(lt)==TY_INT||type_kind(lt)==TY_PTR||type_kind(lt)==TY_CHAR
                        ||type_kind(lt)==TY_SCHAR||type_kind(lt)==TY_UCHAR||type_kind(lt)==TY_BOOL)){
                  xwk("assign-lvalue:index",lt?type_kind(lt):-1); ok=0; } }
            if(ok&&!hir_expr_tree(as->l)){ xw("assign-lvalue:index:expr"); ok=0; }
            if(ok&&as->r->k==N_BIN&&as->r->l==as->l){ xw("assign-lvalue:index:self"); ok=0; }
            if(ok){
                if(as->r->k==N_NUM){ if(!hir_leaf_ok(as->r)) xw("lit:neg-or-wide"); }
                else if(as->r->k==N_CALL){ if(!hir_call_fast_ok(as->r)) xw_call(as->r,1,"assign-rhs"); }
                else xw_expr(as->r,1,"assign-rhs");
            }
        }
        else if(as->l->k==N_CAST) xw("assign-lvalue:cast");
        else xw2("assign-lvalue",xw_nodek(as->l->k));
    } else {
        v=findloc(as->l->s);
        if(!v){
            /* 第八片已放开：全局标量/指针左值（store_glob 路径） */
            Global *g=global_find(as->l->s);
            if(!g||!g->adt){ xw("assign-lvalue:global-unknown"); }
            else if(type_kind(g->adt)!=TY_INT&&type_kind(g->adt)!=TY_PTR){ xwk("assign-lvalue:global",type_kind(g->adt)); }
            else if(type_is_volatile(g->adt)){ xw("assign-lvalue:global-volatile"); }
            else if(as->r->k==N_NUM){ if(!hir_leaf_ok(as->r)) xw("lit:neg-or-wide"); }
            else if(as->r->k==N_CALL){ if(!hir_call_fast_ok(as->r)) xw_call(as->r,1,"assign-rhs"); }
            else xw_expr(as->r,1,"assign-rhs");
            return;
        }
        if(v->adt&&(type_kind(v->adt)==TY_STRUCT||type_kind(v->adt)==TY_UNION)){
            /* ABI-1a：局部聚合体 = 局部聚合体（整块拷贝 H_S_COPY）已放开；
             * 其余聚合体右值形状仍按 xw_expr 的 var-local:agg 等标签回退。 */
            if(v->spilled&&!v->is_static&&!v->is_vla&&!type_is_volatile(v->adt)
               &&xw_agg_copy_rhs_ok(as->r,v->adt)) return;
        }
        if(0){
            if(v->is_static) xw("assign:static-local");
            if(v->is_vla) xw("assign:vla");
            if(!v->adt) xw("assign:notype");
            else if(type_kind(v->adt)!=TY_INT&&type_kind(v->adt)!=TY_PTR
                    &&type_kind(v->adt)!=TY_CHAR&&type_kind(v->adt)!=TY_SCHAR
                    &&type_kind(v->adt)!=TY_UCHAR&&type_kind(v->adt)!=TY_BOOL) xwk("assign-lvalue",type_kind(v->adt));
            if(v->adt&&type_is_volatile(v->adt)) xw("assign:volatile"); }
    }
    if(v&&hir_expr_mentions(as->r,as->l->s)&&!hir_self_update_ok(as->r,as->l->s)) xw("assign:self-mention");
    if(as->r->k==N_NUM){ if(!hir_leaf_ok(as->r)) xw("lit:neg-or-wide"); }
    else if(as->r->k==N_CALL){ if(!hir_call_fast_ok(as->r)) xw_call(as->r,1,"assign-rhs"); }
    else xw_expr(as->r,1,"assign-rhs");
}
static void xw_item(Node *e){              /* 表达式语句链的一项（hir_expr_stmt_ok 口径） */
    if(e->k==N_ASSIGN){ if(!hir_assign_stmt_ok(e)) xw_assign(e); return; }
    if(e->k==N_PREINC||e->k==N_POSTINC){ if(!hir_incdec_stmt_ok(e)) xw("incdec"); return; }
    if(e->k==N_CALL){ if(!hir_call_fast_ok(e)) xw_call(e,1,"expr-stmt"); return; }
    xw_expr(e,1,"expr-stmt");
}
static void xw_cond(Node *c){              /* hir_cond_tree_ok 口径 */
    if(!c){ xw("cond:none"); return; }
    if(!hir_expr_tree(c)) xw_expr(c,0,"cond");
    else if(c->k==N_BIN&&hir_cmp_op(c->s)>=0
            &&(type_is_uint_t(expr_type_adt(c->l))||type_is_uint_t(expr_type_adt(c->r)))) xw("cond:uint-compare");
}
static void xw_decl(Node *d){              /* hir_decl_stmt_ok 口径 */
    int i;
    if(!d->dx){ xw("decl:nodx"); return; }
    for(i=0;i<d->dx->ndecls;i++){
        LocVar *v=findloc(d->dx->dnames[i]);
        Node *ini=d->dx->dinit?d->dx->dinit[i]:NULL;
        if(!v) xw(d->dx->is_static?"decl:static-local":"decl:novar");
        else {
            if(v->is_static) xw("decl:static-local");
            if(v->is_vla) xw("decl:vla");
            if(!v->adt) xw("decl:notype");
            else if(!(type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_PTR
                      ||type_kind(v->adt)==TY_CHAR||type_kind(v->adt)==TY_SCHAR
                      ||type_kind(v->adt)==TY_UCHAR||type_kind(v->adt)==TY_BOOL
                      ||(ini==NULL&&(type_kind(v->adt)==TY_STRUCT||type_kind(v->adt)==TY_UNION||type_kind(v->adt)==TY_ARRAY))))
                xwk("decl",type_kind(v->adt));
            if(v->adt&&type_is_volatile(v->adt)) xw("decl:volatile"); }
        if(!ini) continue;
        if(ini->k==N_NUM){ if(!hir_leaf_ok(ini)) xw("lit:neg-or-wide"); }
        else if(!hir_expr_tree(ini)) xw_expr(ini,0,"decl-init");
    }
}
static void xw_stmt(Node *st,int depth){
    long before; int ok, i, save;
    Node *e;
    if(!st||depth>64) return;
    switch(st->k){
    case N_BLOCK: case N_DECL: case N_EXPR: case N_RETURN: case N_IF: case N_WHILE: case N_DOWHILE:
    case N_BREAK: case N_CONT: case N_FOR: case N_SWITCH: case N_LABEL: case N_GOTO:
    case N_VASTART: case N_VAEND:
        break;
    default: xw2("UNKNOWN-stmt",xw_nodek(st->k)); return;
    }
    ok=hir_tree_ok(st,depth);
    before=XW_EMIT;
    switch(st->k){
    case N_BLOCK:
        save=CG.CUR_SCOPE;
        if(!st->lx) xw("block:nolist");
        else {
            if(st->scope) CG.CUR_SCOPE=st->scope;
            for(i=0;i<st->lx->nitems;i++) xw_stmt(st->lx->items[i],depth+1); }
        CG.CUR_SCOPE=save;
        break;
    case N_DECL: xw_decl(st); break;
    case N_EXPR: for(e=st->expr;e;e=e->els) xw_item(e); break;
    case N_RETURN:
        if(st->expr){
            if(st->expr->k==N_CALL){ if(!hir_call_fast_ok(st->expr)) xw_call(st->expr,1,"return"); }
            else xw_expr(st->expr,1,"return"); }
        break;
    case N_IF: xw_cond(st->cond); xw_stmt(st->then,depth+1); xw_stmt(st->els,depth+1); break;
    case N_WHILE: case N_DOWHILE: xw_cond(st->cond); xw_stmt(st->stmt,depth+1); break;
    case N_BREAK: case N_CONT: break;
    case N_FOR:
        save=CG.CUR_SCOPE; if(st->scope) CG.CUR_SCOPE=st->scope;
        if(st->cond) xw_cond(st->cond);
        if(st->init){ if(st->init->k==N_DECL) xw_decl(st->init); else for(e=st->init;e;e=e->els) xw_item(e); }
        for(e=st->step;e;e=e->els) xw_item(e);
        xw_stmt(st->stmt,depth+1);
        CG.CUR_SCOPE=save;
        break;
    case N_SWITCH: {
        int seen=0, ndef=0;
        save=CG.CUR_SCOPE; if(st->scope) CG.CUR_SCOPE=st->scope;
        if(!st->cond) xw("switch:no-cond"); else xw_expr(st->cond,0,"switch-cond");
        if(!st->lx) xw("switch:nolist");
        else for(i=0;i<st->lx->nitems;i++){
            Node *it=st->lx->items[i];
            if(it->k==N_CASE){ seen=1; continue; }
            if(it->k==N_DEFAULT){ if(ndef) xw("switch:multi-default"); ndef=1; seen=1; continue; }
            if(!seen) xw("switch:stmt-before-case");
            xw_stmt(it,depth+1); }
        CG.CUR_SCOPE=save;
        break; }
    case N_LABEL: xw("label"); xw_stmt(st->stmt,depth+1); break;
    case N_GOTO: xw("goto"); break;
    case N_VASTART: case N_VAEND: xw("va"); break;
    default: break;
    }
    if(!ok&&XW_EMIT==before) xw2("UNKNOWN-stmt",xw_nodek(st->k));
}
static void xw_function(Node *f,int hbase){
    int save=CG.CUR_SCOPE;
    long before;
    XW_FN=f->s; XW_EMIT=0;
    if(!hbase){                           /* 函数级条件：与钩子里的 hbase 同集 */
        if(f->fx->variadic) xw("fn:variadic");
        {   /* 与钩子里的 hbase 同集：int / 指针 / void 都被接受 */
            Type *rt=CG.FUNC_RET_ADT;
            int rk=rt?type_kind(rt):-1;
            if(!(rt&&(rk==TY_INT||rk==TY_PTR||rk==TY_VOID||rk==TY_CHAR||rk==TY_SCHAR||rk==TY_UCHAR||rk==TY_BOOL)))
                xwk("fn:return-type",rk);
        }
        if(CG.FUNC_SRET) xw("fn:sret");
        if(CG.FUNC_RET_BITW) xw("fn:return-bitwidth");
    }
    if(f->fx->fbody&&f->fx->fbody->scope) CG.CUR_SCOPE=f->fx->fbody->scope;
    before=XW_EMIT;
    xw_stmt(f->fx->fbody,0);
    if(hbase&&XW_EMIT==before) xw("UNKNOWN-fn");
    CG.CUR_SCOPE=save;
}
'''
# 标签 → 可独立成片的切片。已落地的切片（谓词放开后相关标签不再出现）：PTR-SCALAR
# （指针标量，F3-a 第五片）、VOID-FN（F3-a 第六片）、MEMBER（第七片）、GLOBAL-WRITE（第八片）、
# MUL-LIT（第九片）、CHAR-BOOL（第十片）、VOID-CALL（第十一片）、CALL-ARG-EXPR（第十二片）、
# SYSCALL（第十三片）、GLOBAL-ARRAY（第十四片，全局数组名退化为首地址）、
# GLOBAL-UNKNOWN（第十五片，函数名作值 → 符号地址）、SMALL-1（第十六片，&& / || 短路）、
# CALL-POS（第十七片，表达式位置的调用）、SMALL-3（第十八片，语句位置 ++/--）、
# SMALL-4（第十九片，(*target)(...) 间接调用）、SMALL-2（第二十片，显式成员自赋值）、
# TERNARY（第二十一片，值语境三目 cond ? a : b）。
# 指针算术与 int→指针强转各留一片。
# est 是对 cc.c 净增行数的估计（不是实测），只用于量级判断；
# 匹配：以 ":" 结尾的前缀匹配，其余精确匹配；":char" / ":bool" 是子串匹配。
SLICES = [
    ("PTR-ARITH", 40, ("bin:ptr-arith",)),
    ("PTR-CAST", 40, ("cast:ptr-class",)),
    ("ADDR-LOCAL", 20, ("addr:local", "addr:non-var")),
    ("DEREF-WRITE", 20, ("assign-lvalue:deref",)),
    ("TERNARY", 40, ("ternary",)),
    ("CALL-ARG-EXPR", 50, ("call-arg-expr:",)),
    ("INDEX-RUNTIME", 50, ("index:subscript-not-nonneg-literal", "index:local-base", "index:base-var")),
    ("INDEX-WRITE", 25, ("assign-lvalue:index",)),
    ("AGG-LOCAL", 80, ("decl:agg", "decl:array", "var-local:agg", "var-local:array", "init-list")),
    ("AGG-ABI", 120, ("fn:sret", "call-ret:agg", "call-param:agg", "fn:return-type:agg", "assign-lvalue:agg",
                      "deref-of:", "index-of:")),
    ("SELF", 20, ("assign:self-mention",)),
    ("SMALL", 120, ()),          # 其余长尾：自增自减 / sizeof / 函数指针调用 / 成员自赋值 / for+continue …
]
EST_HEAP_PER_LINE = (720, 1940)  # M3-06 起 11 个增量片的实测净行成本区间（tryte/行；中位数约 1,430）
CAP = 50266112
PAUSE, RED = int(CAP * 0.49), int(CAP * 0.50)
PEAK = 24182982                  # fc1cfb3 实测峰值


def slice_of(label):
    for name, _, pats in SLICES:
        for pat in pats:
            if (pat.endswith(":") and label.startswith(pat)) or label == pat \
                    or (pat in (":char", ":bool") and pat in label):
                return name
    return "SMALL"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", default=None)
    ap.add_argument("--funcs", action="store_true", help="逐函数打印切片集合")
    ap.add_argument("--label", default=None, help="列出带该标签的函数")
    a = ap.parse_args()
    doc = json.load(open(GOLDEN, encoding="utf-8"))
    pos = sorted(k for k, v in doc["entries"].items() if v.get("kind") == "positive")
    scratch = _bootstrap.project_tmp("x1_classify")
    comp = os.path.join(scratch, "comp")
    os.makedirs(comp, exist_ok=True)
    entry = os.path.join(ROOT, "cc", "cc.c")
    for p in unity_deps(entry):
        if os.path.relpath(p, ROOT).startswith("cc/"):
            out = os.path.join(comp, os.path.basename(p))
            if not os.path.exists(out) or open(out, "rb").read() != open(p, "rb").read():
                open(out, "wb").write(open(p, "rb").read())
    text = open(entry, encoding="utf-8").read()
    for mark in (HOOK, INSERT_BEFORE):
        if text.count(mark) != 1:
            raise SystemExit("anchor count=%d: %r" % (text.count(mark), mark[:60]))
    text = text.replace(HOOK, HOOK + HOOK_INS, 1).replace(INSERT_BEFORE, BLOCK + INSERT_BEFORE, 1)
    open(os.path.join(comp, "cc.c"), "w", encoding="utf-8").write(text)
    cchost = os.path.join(scratch, "trirv_cc_why" + (".exe" if os.name == "nt" else ""))
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-o", cchost, os.path.join(comp, "cc.c")],
                       capture_output=True, text=True, timeout=600)
    if r.returncode:
        raise SystemExit("instrumented host build failed:\n" + r.stderr[-3000:])
    tricpp = build_cport()
    env = dict(os.environ, TRV_HIR_EXPR="1", TRV_HIR_EXPR_STATS="1", TRV_HIR_WHY="1")
    rows, occ, unknown = [], collections.Counter(), 0
    for name in pos:
        src = os.path.join(ROOT, "cpp", "tests", name)
        low = os.path.join(scratch, name.replace(".cpp", ".c"))
        r = subprocess.run([tricpp, src, low], cwd=ROOT, capture_output=True, text=True, env=dict(os.environ, TRV_CPP_IR="0"))
        if r.returncode != 0:
            continue
        tf = os.path.join(scratch, "%s.trvo" % name.replace(".cpp", ""))
        if os.path.exists(tf):
            os.remove(tf)
        r = subprocess.run([cchost, os.path.relpath(low, ROOT), os.path.relpath(tf, ROOT), "-I", "cpp/c/port"],
                           cwd=ROOT, capture_output=True, text=True, env=env)
        if r.returncode != 0:
            print("compile failed:", name, r.stderr[-400:])
            continue
        fnflag = dict((m.group(1), int(m.group(2))) for m in re.finditer(r"^HIRFN (\S+) (\d)$", r.stderr, re.M))
        labels = collections.defaultdict(set)
        for m in re.finditer(r"^X1W (\S+) (.+)$", r.stderr, re.M):
            labels[m.group(1)].add(m.group(2))
            occ[m.group(2)] += 1
        for fn, flag in fnflag.items():
            labs = sorted(labels.get(fn, ()))
            unknown += sum(1 for l in labs if l.startswith("UNKNOWN"))
            rows.append({"file": name, "fn": fn, "ir": flag, "labels": labs})
    fb = [x for x in rows if not x["ir"]]
    for x in fb:
        x["slices"] = sorted(set(slice_of(l) for l in x["labels"]))
    nfiles = len(set(x["file"] for x in rows))
    print("X1 回退分类：%d 个降级 C，函数 %d，IR %d，回退 %d；UNKNOWN 标签 %d" %
          (nfiles, len(rows), len(rows) - len(fb), len(fb), unknown))
    if a.label:
        for x in sorted(fb, key=lambda x: (x["file"], x["fn"])):
            if a.label in x["labels"]:
                print("  %s %s: %s" % (x["file"], x["fn"], " ".join(x["slices"])))
        return 1 if unknown else 0

    def left(lifted):
        return sum(1 for x in fb if set(x["slices"]) - set(lifted))

    print("\n按切片（一个函数可同时被多片阻断；节点数 = 该片标签的被拒节点数）")
    print("  %-15s %6s %8s %7s %7s %s" % ("切片", "函数", "仅此片", "节点", "估计行", "标签明细"))
    detail = collections.defaultdict(list)
    for l, n in sorted(occ.items(), key=lambda kv: -kv[1]):
        detail[slice_of(l)].append("%s(%d)" % (l, n))
    names = []
    for name, est, _ in SLICES:
        fns = [x for x in fb if name in x["slices"]]
        solo = sum(1 for x in fns if x["slices"] == [name])
        nodes = sum(n for l, n in occ.items() if slice_of(l) == name)
        if fns:
            names.append(name)
        print("  %-15s %6d %8d %7d %7d  %s" % (name, len(fns), solo, nodes, est, " ".join(detail.get(name, []))))
    print("\n放开模拟（函数的切片集合 ⊆ 已放开切片 才转 IR；贪心取当前边际最大）")
    greedy, cur, lines = [], len(fb), 0
    pool = list(names)
    while pool:
        best = max(pool, key=lambda c: (cur - left(greedy + [c]), c))
        gain = cur - left(greedy + [best])
        lines += dict((n, e) for n, e, _ in SLICES)[best]
        cov = len(rows) - (cur - gain)
        print("  + %-15s 回退 %4d → %4d（多覆盖 %3d；累计估计行 %4d ≈ 堆 +%d…%dk（中位 %dk）；覆盖率 %.1f%%）" %
              (best, cur, cur - gain, gain, lines, lines * EST_HEAP_PER_LINE[0] // 1000,
               lines * EST_HEAP_PER_LINE[1] // 1000, lines * 1430 // 1000, 100.0 * cov / len(rows)))
        greedy.append(best); pool.remove(best); cur -= gain
    led = json.load(open(os.path.join(ROOT, "docs", "progress-ledger.json"), encoding="utf-8"))
    peak_now = led["entries"][-1].get("heap_peak_tryte", PEAK)
    print("\n堆余量：49%% 暂停带 %dk，50%% 红线 %dk（峰值 %d = %.2f%%，容量 %d；取自账本末条）" %
          ((PAUSE - peak_now) // 1000, (RED - peak_now) // 1000, peak_now,
           100.0 * peak_now / CAP, CAP))
    if a.funcs:
        print()
        for x in sorted(fb, key=lambda x: (x["file"], x["fn"])):
            print("  %s %s: %s" % (x["file"], x["fn"], " ".join(x["slices"])))
    if a.json:
        json.dump({"rows": rows, "occ": dict(occ)}, open(a.json, "w"), ensure_ascii=False, indent=1)
        print("\n明细：%s" % a.json)
    return 1 if unknown else 0


if __name__ == "__main__":
    sys.exit(main())
