#!/usr/bin/env python3
"""一般 C 的 IR 路径回退阻塞探针（W2.1 盘点用的工具入库；W2.2 每片开工前的「实测目标值」靠它）。

回答两个问题：回退的函数卡在哪些判据点上（形态类、四组分列、贪心边际排序）；把某个判据放宽之后
有多少函数整体翻到 IR 路径、新翻转的函数两轨是否逐字节相同。

做法：把一份 scratch 副本的 trirv_cc 的准入判据族（16 个函数）与降低族（4 个）的每条 return 包一层记录
（返回 0 / NULL = 一次拒绝；只记第一层——被调判据刚拒绝时，本帧紧接着的 return 0 算传播），
hir_tree_ok 的 7 处语句级短路放开成逐条记录（否则只知道块、不知道哪条语句），
TRV_HIR_WHY=1 时每个函数打印一行 HIRWHY。不写任何仓库源码。

自检（--check；tests/hir_survey_tool.py 用同一组判据）：
  ① 探针对每个函数的 IR / 回退判定 = 参考编译器（未插桩的同一份源码）的判定；
  ② 记录到的拒绝点都在 SITE 表里登记，且登记的语句原文（ANCHOR）与副本里对得上——判据函数里的 return
     增删会让序号漂移，原文对不上就是「锚要重对」，这时不得下结论；
  ③ 降低族的拒绝（准入放行却降不下去）必须为 0。

锚 = (函数名, 函数体内 return 语句的序号) + 该 return 所在语句的原文。序号在函数内部数，别的函数怎么改
都不影响；只有该函数自己的 return 增删才漂移，由语句原文兜住。改了准入判据族之后先跑 --check。

用法：
  python3 tools/hir_fallback_survey.py                    # 构建 + 扫掠 + 分布 + 贪心排序
  python3 tools/hir_fallback_survey.py --check            # 只做自检，有问题退出码 1
  python3 tools/hir_fallback_survey.py --src DIR          # 换一份源码（what-if 变体：DIR 下有 cc/cc.c 与依赖）
  python3 tools/hir_fallback_survey.py --base A.json --out B.json   # B 对 A：翻转函数数 + 两轨按函数字节比较
  python3 tools/hir_fallback_survey.py --list-sites       # 打印 ANCHOR 表的 Python 字面量（重对锚用）
扫掠面与 tests/hir_general_c.py（G-HIR-DUALTRACK）相同。产物落 tmp/hir_fallback_survey/（gitignore）。
"""
import argparse
import collections
import hashlib
import json
import os
import re
import shutil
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
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, unity_deps  # noqa: E402

ROOT = _bootstrap._R
SCRATCH = _bootstrap.project_tmp("hir_fallback_survey")
GROUPS = ("tests/corpus", "tests/matrix", "cc/*.c", "cpp/c/*.c")
PINC = ["-I", "cpp/c/port", "-I", "cc"]
VERBOSE = [True]

# ---- ① 判据点表 ----------------------------------------------------------------------------------
ADM = ["hir_leaf_ok", "hir_call_fast_ok", "hir_expr_tree", "hir_ret_expr_ok", "hir_self_update_ok",
       "hir_agg_copy_rhs_ok", "hir_assign_stmt_ok", "hir_decl_stmt_ok", "hir_incdec_lv_ok", "hir_incdec_stmt_ok",
       "hir_compound_lv_ok", "hir_compound_val_ok", "hir_incdec_val_ok", "hir_expr_stmt_ok", "hir_cond_tree_ok",
       "hir_tree_ok"]
LOW = ["hr_index_addr", "hir_expr_chain_lower", "hir_tree_lower", "hr_lower"]

TK = ["void", "bool", "char", "schar", "uchar", "short", "ushort", "int", "uint", "long", "ulong", "llong", "ullong",
      "float", "double", "ldouble", "ptr", "array", "func", "struct", "union", "enum", "bitint", "complex",
      "bitfield", "tint", "tint2", "tbool"]
NK = ["N_NUM", "N_STR", "N_VAR", "N_BIN", "N_UN", "N_ASSIGN", "N_CALL", "N_INDEX", "N_MEMBER", "N_SIZEOF",
      "N_PREINC", "N_POSTINC", "N_DEREF", "N_ADDR", "N_BLOCK", "N_DECL", "N_IF", "N_WHILE", "N_FOR", "N_RETURN",
      "N_EXPR", "N_BREAK", "N_CONT", "N_FUNC", "N_INITLIST", "N_VASTART", "N_VAARG", "N_VAEND", "N_DOWHILE",
      "N_CAST", "N_LABEL", "N_GOTO", "N_SWITCH", "N_CASE", "N_DEFAULT", "N_COMPOUND"]
CK = {-1: "ILLEGAL", 0: "NONE", 1: "EXT", 2: "TRUNC", 3: "I2F", 4: "F2I", 5: "TRUTH", 6: "PTRINT"}
LONG = {5, 6, 8, 9, 10, 11, 12, 21}          # short / unsigned / long / long long 系与枚举：目标上都是 9-tryte 一个字
FLOAT = {13, 14, 15}


def tk(k):
    return TK[k] if 0 <= k < len(TK) else "kind%d" % k


def nk(k):
    return NK[k] if 0 <= k < len(NK) else "N%d" % k


def ck_name(x):
    return {0: "NONE", 1: "EXT", 2: "TRUNC", 5: "TRUTH", 6: "PTRINT", -1: "ILLEGAL"}.get(x, CK.get(x, str(x)))


def _ty(k):                                  # 类型 kind → 形态子类
    if k in LONG:
        return "LONG"
    if k in FLOAT:
        return "FLOAT"
    if k in (19, 20):
        return "AGG"
    return "T:" + tk(k)


K = "(%s?type_kind(%s):-1)"
KB = "(type_base(%s)?type_kind(type_base(%s)):-1)"
# (函数, return 序号) → 拒绝时顺带记录的整型表达式（类型 kind / 节点种类 / 标志位）
EXTRA = {
    ("hir_call_fast_ok", 8): "(is_known_fn(n->s)?2:0)+(fn_is_variadic(n->s)?1:0)",
    ("hir_call_fast_ok", 10): K % ("rt", "rt"),
    ("hir_call_fast_ok", 11): K % ("pa", "pa"),
    ("hir_call_fast_ok", 12): "a->k",
    ("hir_call_fast_ok", 14): KB % ("v->adt", "v->adt"),
    ("hir_call_fast_ok", 15): K % ("v->adt", "v->adt"),
    ("hir_call_fast_ok", 16): "a?a->k:-1",
    ("hir_expr_tree", 7): "ck",
    ("hir_expr_tree", 13): KB % ("lv->adt", "lv->adt"),
    ("hir_expr_tree", 14): K % ("lv->adt", "lv->adt"),
    ("hir_expr_tree", 18): K % ("g->adt", "g->adt"),
    ("hir_expr_tree", 30): "n->e->k",
    ("hir_expr_tree", 32): K % ("ty", "ty"),
    ("hir_expr_tree", 34): K % ("et", "et"),
    ("hir_expr_tree", 41): KB % ("g->adt", "g->adt"),
    ("hir_expr_tree", 46): "n->l->k",
    ("hir_expr_tree", 47): K % ("lv->adt", "lv->adt"),
    ("hir_expr_tree", 50): K % ("sd->fields[i].type", "sd->fields[i].type"),
    ("hir_expr_tree", 61): K % ("rt", "rt"),
    ("hir_expr_tree", 63): "n->k",
    ("hir_assign_stmt_ok", 2): K % ("mt", "mt"),
    ("hir_assign_stmt_ok", 5): "as->l->l->k",
    ("hir_assign_stmt_ok", 16): K % ("lt", "lt"),
    ("hir_assign_stmt_ok", 22): K % ("lt", "lt"),
    ("hir_assign_stmt_ok", 30): K % ("g->adt", "g->adt"),
    ("hir_assign_stmt_ok", 37): K % ("v->adt", "v->adt"),
    ("hir_decl_stmt_ok", 4): K % ("v->adt", "v->adt"),
    ("hir_decl_stmt_ok", 8): "ini->k",
    ("hir_decl_stmt_ok", 9): K % ("v->adt", "v->adt"),
    ("hir_incdec_lv_ok", 3): K % ("v->adt", "v->adt"),
    ("hir_incdec_lv_ok", 5): K % ("g->adt", "g->adt"),
    ("hir_incdec_lv_ok", 6): K % ("mt", "mt"),
}

# 细分标签函数：记录到的整型 → 细分名
SUB = {
    "ty": _ty,
    "ck": ck_name,
    "strnode": lambda x: "STR" if x == 1 else ("COMPLIT" if x == 35 else "NODE:" + nk(x)),
    "callflags": lambda x: {3: "VARARG", 2: "VARARG", 0: "UNKNOWN", 1: "UNKNOWN"}.get(x, str(x)),
    "argk": lambda x: "ARG:" + nk(x),
    "dot": lambda x: "DOT:" + nk(x),
    "addr": lambda x: "ADDR:" + nk(x),
    "assign_base": lambda x: "ASSIGN:" + nk(x),
    "init_kind": lambda x: "BRACE" if x == 24 else ("COPY:" + nk(x)),
    "basek": lambda x: "BASE:" + tk(x),
}
for _c in ("BINOP", "LIT", "LOCALARR", "ARG", "DECL", "INCDEC", "BASE", "LV", "VAL", "SELFX", "COND", "TERN", "KIND",
           "NULL/DEPTH", "EMPTYBLOCK", "SHADOW", "ARGS>8", "ASSIGN",
           # 以下六个在 W2.1 盘点里落在 OTHER（旧标签是「函数:行」）；类属待各片落地时再细分，这里保持读数不变
           "MEMBER-BASE-LOCAL", "LOCAL-STATIC-VLA", "MENTIONS-LV", "ADDR-LOCAL-ARRAY", "DOT-CHAIN", "TERN-FLOAT-COND"):
    SUB["=" + _c] = (lambda c: lambda x: c)(_c)
for _c in ("MEMBER", "DEREF", "INDEX"):      # 值位置复合赋值的左值形态：标签不带前缀
    SUB["=" + _c] = (lambda c: lambda x: c)(_c)

# (函数, return 序号) → (形态类, 细分标签函数名)。形态类见 CATS；序号在该函数体内数（EXHAUST 改动之后的文本）。
SITE = {
    ("hir_leaf_ok", 2): ("FLOAT", "=LIT"),
    ("hir_call_fast_ok", 7): ("CALL", "=SHADOW"),
    ("hir_call_fast_ok", 8): ("CALL", "callflags"),
    ("hir_call_fast_ok", 9): ("CALL", "=ARGS>8"),
    ("hir_call_fast_ok", 10): ("LONG", "ty"),
    ("hir_call_fast_ok", 11): ("LONG", "ty"),
    ("hir_call_fast_ok", 12): ("FLOAT", "=LIT"),
    ("hir_call_fast_ok", 13): ("STATIC", "=ARG"),
    ("hir_call_fast_ok", 14): ("LONG", "ty"),
    ("hir_call_fast_ok", 15): ("LONG", "ty"),
    ("hir_call_fast_ok", 16): ("CALL", "argk"),
    ("hir_expr_tree", 7): ("CAST", "ck"),
    ("hir_expr_tree", 13): ("LONG", "ty"),
    ("hir_expr_tree", 14): ("LONG", "ty"),
    ("hir_expr_tree", 18): ("LONG", "ty"),
    ("hir_expr_tree", 30): ("ADDRINDEX", "addr"),
    ("hir_expr_tree", 32): ("LONG", "ty"),
    ("hir_expr_tree", 34): ("LONG", "ty"),
    ("hir_expr_tree", 38): ("STATIC", "=LOCALARR"),
    ("hir_expr_tree", 41): ("LONG", "ty"),
    ("hir_expr_tree", 46): ("MEMBER", "dot"),
    ("hir_expr_tree", 47): ("OTHER", "basek"),
    ("hir_expr_tree", 50): ("LONG", "ty"),
    ("hir_expr_tree", 60): ("UCMP", "=TERN"),
    ("hir_expr_tree", 61): ("LONG", "ty"),
    ("hir_expr_tree", 63): ("STR", "strnode"),
    ("hir_expr_tree", 64): ("BITOP", "=BINOP"),
    ("hir_assign_stmt_ok", 2): ("LONG", "ty"),
    ("hir_assign_stmt_ok", 5): ("MEMBER", "assign_base"),
    ("hir_assign_stmt_ok", 8): ("COMPOUND", "=MEMBER"),
    ("hir_assign_stmt_ok", 14): ("COMPOUND", "=DEREF"),
    ("hir_assign_stmt_ok", 16): ("LONG", "ty"),
    ("hir_assign_stmt_ok", 18): ("COMPOUND", "=DEREF"),
    ("hir_assign_stmt_ok", 22): ("LONG", "ty"),
    ("hir_assign_stmt_ok", 23): ("COMPOUND", "=INDEX"),
    ("hir_assign_stmt_ok", 30): ("LONG", "ty"),
    ("hir_assign_stmt_ok", 37): ("LONG", "ty"),
    ("hir_decl_stmt_ok", 2): ("STATIC", "=DECL"),
    ("hir_decl_stmt_ok", 3): ("VOLATILE", "=DECL"),
    ("hir_decl_stmt_ok", 4): ("LONG", "ty"),
    ("hir_decl_stmt_ok", 5): ("VOLATILE", "=DECL"),
    ("hir_decl_stmt_ok", 8): ("AGGINIT", "init_kind"),
    ("hir_decl_stmt_ok", 9): ("LONG", "ty"),
    ("hir_decl_stmt_ok", 10): ("FLOAT", "=LIT"),
    ("hir_incdec_lv_ok", 2): ("STATIC", "=INCDEC"),
    ("hir_incdec_lv_ok", 3): ("LONG", "ty"),
    ("hir_incdec_lv_ok", 5): ("LONG", "ty"),
    ("hir_incdec_lv_ok", 6): ("LONG", "ty"),
    ("hir_incdec_lv_ok", 8): ("INCDEC", "=BASE"),
    ("hir_incdec_lv_ok", 12): ("INCDEC", "=LV"),
    ("hir_compound_val_ok", 2): ("COMPOUND", "=VAL"),
    ("hir_self_update_ok", 10): ("BITOP", "=SELFX"),
    ("hir_agg_copy_rhs_ok", 3): ("AGGINIT", "=ASSIGN"),
    ("hir_cond_tree_ok", 2): ("UCMP", "=COND"),
    ("hir_tree_ok", 1): ("STMT", "=NULL/DEPTH"),
    ("hir_tree_ok", 2): ("STMT", "=EMPTYBLOCK"),
    ("hir_tree_ok", 13): ("STMT", "=KIND"),
    ("hir_assign_stmt_ok", 6): ("OTHER", "=MEMBER-BASE-LOCAL"),
    ("hir_assign_stmt_ok", 34): ("OTHER", "=LOCAL-STATIC-VLA"),
    ("hir_self_update_ok", 5): ("OTHER", "=MENTIONS-LV"),
    ("hir_expr_tree", 20): ("OTHER", "=ADDR-LOCAL-ARRAY"),
    ("hir_expr_tree", 45): ("OTHER", "=DOT-CHAIN"),
    ("hir_expr_tree", 59): ("OTHER", "=TERN-FLOAT-COND"),
}
# 数组类型的拒绝点再分（形态类, 细分）
TARRAY = {
    ("hir_expr_tree", 50): ("ARRMEMBER", "MEMBER"),
    ("hir_expr_tree", 34): ("ARRMEMBER", "INDEX2D"),
    ("hir_decl_stmt_ok", 9): ("ARRDECL", "INIT"),
    ("hir_expr_tree", 13): ("ARRMEMBER", "DECAY"),
    ("hir_expr_tree", 32): ("ARRMEMBER", "DECAY"),
    ("hir_call_fast_ok", 14): ("ARRMEMBER", "DECAY"),
}
# (函数, return 序号) → 该 return 所在语句的原文（注释抹平、空白折叠）。--list-sites 生成，重对锚时整表替换。
ANCHOR = {
    ('hir_agg_copy_rhs_ok', 3): 'if(rhs->k!=N_VAR||!rhs->s) return 0;',
    ('hir_assign_stmt_ok', 2): 'if(!mt||!hir_scalar_word(mt)) return 0;',
    ('hir_assign_stmt_ok', 5): 'if(as->l->l->k!=N_VAR) return 0;',
    ('hir_assign_stmt_ok', 6): 'if(!lv->adt||type_kind(lv->adt)!=TY_STRUCT||!lv->spilled) return 0;',
    ('hir_assign_stmt_ok', 8): 'if(as->r->k==N_BIN&&as->r->l==as->l) return 0;',
    ('hir_assign_stmt_ok', 14): 'if(as->r->k==N_BIN&&as->r->l==as->l) return 0;',
    ('hir_assign_stmt_ok', 16): 'if(!hir_scalar_word(lt)) return 0;',
    ('hir_assign_stmt_ok', 18): 'if(as->r->k==N_BIN&&as->r->l==as->l) return 0;',
    ('hir_assign_stmt_ok', 22): 'if(!lt||!hir_scalar_word(lt)) return 0;',
    ('hir_assign_stmt_ok', 23): 'if(as->r->k==N_BIN&&as->r->l==as->l) return 0;',
    ('hir_assign_stmt_ok', 30): 'if(!hir_scalar_word(g->adt)||type_is_volatile(g->adt)) return 0;',
    ('hir_assign_stmt_ok', 34): 'if(v->is_static||v->is_vla||!v->adt) return 0;',
    ('hir_assign_stmt_ok', 37): 'if(!hir_scalar_word(v->adt)||type_is_volatile(v->adt)) return 0;',
    ('hir_call_fast_ok', 7): 'if(findloc(n->s)!=NULL||global_find(n->s)!=NULL) return 0;',
    ('hir_call_fast_ok', 8): 'if(!is_known_fn(n->s)||fn_is_variadic(n->s)) return 0;',
    ('hir_call_fast_ok', 9): 'if(n->cx->nargs>8) return 0;',
    ('hir_call_fast_ok', 10): 'if(!rt||!(hir_scalar_word(rt)||type_kind(rt)==TY_VOID ||type_kind(rt)==TY_STRUCT||type_kind(rt)==TY_UNION)) re',
    ('hir_call_fast_ok', 11): 'if(!pa||!(hir_scalar_word(pa)||type_kind(pa)==TY_STRUCT||type_kind(pa)==TY_UNION)) return 0;',
    ('hir_call_fast_ok', 12): 'if(!hir_leaf_ok(a)) return 0;',
    ('hir_call_fast_ok', 13): 'if(v->is_static||v->is_vla||!v->adt) return 0;',
    ('hir_call_fast_ok', 14): 'if(!type_base(v->adt)||!hir_scalar_word(type_base(v->adt))) return 0;',
    ('hir_call_fast_ok', 15): 'if(!hir_scalar_word(v->adt)||struct_of(v->adt)) return 0;',
    ('hir_call_fast_ok', 16): 'if(g&&g->adt&&hir_scalar_word(g->adt)&&!type_is_volatile(g->adt)) continue; } return 0;',
    ('hir_compound_val_ok', 2): 'if(e->r->k!=N_BIN||e->r->l!=e->l) return 0;',
    ('hir_cond_tree_ok', 2): 'if(c->k==N_BIN&&hir_cmp_op(c->s)>=0 &&(type_is_uint_t(expr_type_adt(c->l))||type_is_uint_t(expr_type_adt(c->r)',
    ('hir_decl_stmt_ok', 2): 'if(!v||v->is_static||v->is_vla||!v->adt) return 0;',
    ('hir_decl_stmt_ok', 3): 'if(type_is_volatile(v->adt)) return 0;',
    ('hir_decl_stmt_ok', 4): 'if(!hir_scalar_word(v->adt)&&!struct_of(v->adt)&&type_kind(v->adt)!=TY_ARRAY) return 0;',
    ('hir_decl_stmt_ok', 5): 'if(type_is_volatile(v->adt)) return 0;',
    ('hir_decl_stmt_ok', 8): '} else return 0;',
    ('hir_decl_stmt_ok', 9): 'if(!hir_scalar_word(v->adt)) return 0;',
    ('hir_decl_stmt_ok', 10): 'if(!hir_leaf_ok(ini)) return 0;',
    ('hir_expr_tree', 7): 'if(ck!=H_CONV_NONE&&ck!=H_CONV_EXT&&ck!=H_CONV_TRUNC&&ck!=H_CONV_TRUTH &&ck!=H_CONV_PTRINT) return 0;',
    ('hir_expr_tree', 13): 'if(lv->adt&&type_kind(lv->adt)==TY_ARRAY) return lv->spilled&&!lv->is_vla&&!lv->is_static &&type_base(lv->adt)',
    ('hir_expr_tree', 14): 'return lv->adt && hir_scalar_word(lv->adt);',
    ('hir_expr_tree', 18): 'return g->adt&&hir_scalar_word(g->adt);',
    ('hir_expr_tree', 20): 'if(v) return v->spilled&&!v->is_vla&&!v->is_static&&v->adt!=NULL &&type_kind(v->adt)!=TY_ARRAY;',
    ('hir_expr_tree', 30): 'return 0; } return 0;',
    ('hir_expr_tree', 32): 'if(!hir_scalar_word(ty)) return 0;',
    ('hir_expr_tree', 34): 'if(!et||!hir_scalar_word(et)) return 0;',
    ('hir_expr_tree', 38): 'if(lv->adt&&type_kind(lv->adt)==TY_ARRAY) return lv->spilled&&!lv->is_vla&&!lv->is_static &&type_base(lv->adt)',
    ('hir_expr_tree', 41): 'if(type_kind(g->adt)==TY_ARRAY) return type_base(g->adt)&&hir_scalar_word(type_base(g->adt));',
    ('hir_expr_tree', 45): 'if(!hir_dot_chain_ok(n->l)) return 0;',
    ('hir_expr_tree', 46): 'else if(n->l->k!=N_VAR) return 0;',
    ('hir_expr_tree', 47): 'if(!lv->adt||type_kind(lv->adt)!=TY_STRUCT||!lv->spilled) return 0;',
    ('hir_expr_tree', 50): 'i++) if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s)) return sd->fields[i].type&&hir_scalar_word(sd->f',
    ('hir_expr_tree', 59): 'if(float_truth_ok(NULL,expr_type_adt(n->cond),NULL) ||expr_has_cx_part(n->cond)) return 0;',
    ('hir_expr_tree', 60): 'if(n->cond->k==N_BIN&&hir_cmp_op(n->cond->s)>=0 &&(type_is_uint_t(expr_type_adt(n->cond->l))||type_is_uint_t(e',
    ('hir_expr_tree', 61): 'if(!rt||!hir_scalar_word(rt)) return 0;',
    ('hir_expr_tree', 63): 'if(n->k!=N_BIN||!n->s) return 0;',
    ('hir_expr_tree', 64): 'if(!arith&&!cmp&&!logic) return 0;',
    ('hir_incdec_lv_ok', 2): 'if(v->is_static||v->is_vla||!v->adt) return 0;',
    ('hir_incdec_lv_ok', 3): 'return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt))',
    ('hir_incdec_lv_ok', 5): 'return (type_kind(g->adt)==TY_INT||type_kind(g->adt)==TY_PTR||hir_lint_t(g->adt)) && !type_is_volatile(g->adt)',
    ('hir_incdec_lv_ok', 6): 'if(!mt||!(type_kind(mt)==TY_INT||hir_lint_t(mt))||type_is_volatile(mt)) return 0;',
    ('hir_incdec_lv_ok', 8): 'if(lv->l->k!=N_VAR) return 0;',
    ('hir_incdec_lv_ok', 12): 'return 1; } return 0;',
    ('hir_leaf_ok', 2): 'if(n->s&&!strcmp(n->s,TRV_FLT_MARK)) return 0;',
    ('hir_self_update_ok', 5): 'if(rhs->r&&hir_expr_mentions(rhs->r,name)) return 0;',
    ('hir_self_update_ok', 10): 'return rhs->r&&hir_expr_tree(rhs->r); } return 0;',
    ('hir_tree_ok', 1): 'if(!st||depth>64) return 0;',
    ('hir_tree_ok', 2): 'if(!st->lx) return 0;',
    ('hir_tree_ok', 13): 'return ok; } return 0;',
}

CATS = [  # (类, 说明)
    ("LONG", "字标量口径不含 long / unsigned / short 系（目标上同为 9-tryte 一个字）：局部 / 全局 / 成员 / 形参 / 返回 / 下标元素 / ++-- 的类型判据，以及函数级闸门的返回类型"),
    ("STR", "字符串字面量（N_STR）"),
    ("CALL", "调用形态：变参调用 / 无原型调用 / 实参种类 / 实参超过 8 个 / 与函数同名"),
    ("VARARG", "（CALL 的子类）变参函数调用"),
    ("UNKNOWN", "（CALL 的子类）无原型（隐式声明）函数调用"),
    ("MEMBER", "成员访问形态：点号成员的基址不是变量（下标元素 . 成员 / 多级成员），读与赋值"),
    ("ARRMEMBER", "数组型成员（值语境退化、作下标基址）、二维数组下标"),
    ("ARRDECL", "局部数组初始化"),
    ("ADDRINDEX", "&arr[i] 取地址"),
    ("BITOP", "位运算与移位：x = x op … 的同形与一般位运算表达式"),
    ("STATIC", "static 局部 / VLA / 未落栈的局部数组"),
    ("UCMP", "条件里的无符号比较（if / while / for / 三目）"),
    ("AGGINIT", "聚合体花括号初始化 / 聚合体拷贝右值"),
    ("COMPOUND", "值位置复合赋值：成员 / 解引用 / 下标左值"),
    ("INCDEC", "++ / -- 左值不是变量或成员（p[i]++ / (*p)++）"),
    ("CAST", "未放行的强转类别"),
    ("FLOAT", "浮点字面量 / 浮点类型 / 整浮强转"),
    ("VOLATILE", "volatile"),
    ("STMT", "未支持的语句种类"),
    ("COMPLIT", "复合字面量"),
    ("OTHER", "其余零散拒绝点"),
]


def classify(fn, order, extra):
    """→ (形态类, 细分)。类型类拒绝点按 kind 再分：LONG 系归 LONG，数组 / 聚合体另立，其余归 OTHER。
    没登记的拒绝点归 LOWER（降低族）或 OTHER——自检②会把它们报出来，届时不得下结论。"""
    ent = SITE.get((fn, order))
    if ent is None:
        return ("LOWER", fn) if fn in LOW else ("OTHER", "%s#%d" % (fn, order))
    cls, sub = ent
    if sub.startswith("="):                       # 常量标签：不需要附记
        s = SUB[sub](None)
    else:
        s = SUB[sub](extra) if extra is not None else "?"
    if cls == "LONG":
        if s in ("LONG", "FLOAT"):
            return s, s
        if s == "T:array":
            return TARRAY.get((fn, order), ("OTHER", "T:array@%s#%d" % (fn, order)))
        return "OTHER", "%s@%s#%d" % (s, fn, order)
    if cls == "CALL":
        return (s, s) if s in ("VARARG", "UNKNOWN") else ("CALL", s)
    if cls == "ADDRINDEX":
        return ("ADDRINDEX" if s.endswith("N_INDEX") else "OTHER"), s
    if cls == "CAST":
        return ("FLOAT" if s in ("I2F", "F2I") else "CAST"), s      # 整浮互转归 FLOAT（与 W2.1 盘点同口径）
    return cls, s


def gate_cat(x):
    """函数级闸门的拒绝理由。"""
    hb = x["hb"]
    if hb[1] == "0":
        return "VARARG", "函数本身是变参定义"
    rk = x["rk"]
    if rk in LONG:
        return "LONG", "返回类型 " + tk(rk)
    if rk in FLOAT:
        return "FLOAT", "返回类型 " + tk(rk)
    return "OTHER", "闸门 hb=%s rk=%d" % (hb, rk)


# ---- ② 探针生成 ----------------------------------------------------------------------------------
RUNTIME = r'''
/* ---- 回退阻塞探针（tools/hir_fallback_survey.py 生成的 scratch 副本专用，不入库）---- */
static int hirp_ev[100000][3], hirp_nev=0, hirp_depth=0, hirp_rec[256], hirp_pending=0, hirp_hbv[5], hirp_rk=-1;
static void hirp_reset(void){ hirp_nev=0; hirp_depth=0; hirp_pending=0; memset(hirp_rec,0,sizeof hirp_rec); }
/* 值为 0 = 一次拒绝。刚有被调判据返回 0 时，本帧紧接着的 return 0 是传播（不是新理由）；
 * 否则是本实例自己的拒绝——每个实例只记第一笔（非穷尽判据记完即返回）。
 * has 非零时第三列记 EXTRA（类型 kind / 节点种类 / 标志位），否则记 INT_MIN。 */
static int hirp_x(int fnid, int ord, int extra, int has, int v){
    if(!v){
        if(hirp_pending) hirp_pending=0;
        else if(hirp_depth<256 && !hirp_rec[hirp_depth]){
            hirp_rec[hirp_depth]=1;
            if(hirp_nev<100000){ hirp_ev[hirp_nev][0]=hirp_depth; hirp_ev[hirp_nev][1]=fnid*100000+ord; hirp_ev[hirp_nev][2]=has?extra:(-2147483647-1); hirp_nev++; }
        }
    }
    return v;
}
static int hirp(int fnid, int ord, int v){ return hirp_x(fnid, ord, 0, 0, v); }
static int hirp2(int fnid, int ord, int extra, int v){ return hirp_x(fnid, ord, extra, 1, v); }
static void *hirpp(int fnid, int ord, void *v){ hirp(fnid, ord, v?1:0); return v; }
static void hirp_enter(void){ hirp_pending=0; hirp_depth++; if(hirp_depth<256) hirp_rec[hirp_depth]=0; }
static int hirp_leave(int v){ hirp_depth--; if(!v) hirp_pending=1; return v; }
static void *hirpp_leave(void *v){ hirp_depth--; if(!v) hirp_pending=1; return v; }
static void hirp_hb(int a,int b,int c,int d,int e, Type *t){ hirp_hbv[0]=a; hirp_hbv[1]=b; hirp_hbv[2]=c; hirp_hbv[3]=d; hirp_hbv[4]=e; hirp_rk=t?type_kind(t):-1; }
static void hirp_end(const char *name, int ir){
    int i;
    if(getenv("TRV_HIR_WHY")){
        fprintf(stderr,"HIRWHY %s %d hb=%d%d%d%d%d rk=%d ev=", name, ir,
                hirp_hbv[0],hirp_hbv[1],hirp_hbv[2],hirp_hbv[3],hirp_hbv[4], hirp_rk);
        for(i=0;i<hirp_nev;i++){
            fprintf(stderr,"%s%d:%d", i?",":"", hirp_ev[i][0], hirp_ev[i][1]);
            if(hirp_ev[i][2]!=(-2147483647-1)) fprintf(stderr,":%d", hirp_ev[i][2]);
        }
        fprintf(stderr,"\n");
    }
    hirp_nev=0;
}
'''

HBASE_OLD = '''      int hbase = hx && hx[0]=='1' && !f->fx->variadic
                  && CG.FUNC_RET_ADT
                  && (hir_scalar_word(CG.FUNC_RET_ADT)||type_kind(CG.FUNC_RET_ADT)==TY_VOID
                      ||hirl_is_rec(CG.FUNC_RET_ADT))
                  && !CG.FUNC_RET_BITW;
'''
HBASE_NEW = '''      int hb1 = hx && hx[0]=='1', hb2 = !f->fx->variadic, hb3 = CG.FUNC_RET_ADT!=NULL, hb5 = !CG.FUNC_RET_BITW;
      int hb4 = CG.FUNC_RET_ADT && (hir_scalar_word(CG.FUNC_RET_ADT)||type_kind(CG.FUNC_RET_ADT)==TY_VOID
                      ||hirl_is_rec(CG.FUNC_RET_ADT));
      int hbase = hb1&&hb2&&hb3&&hb4&&hb5;
      hirp_hb(hb1,hb2,hb3,hb4,hb5, CG.FUNC_RET_ADT);
'''

# 语句级放开（原文行 → 替换行）。块 / if / while / for / switch 的子检查逐个走完（不再遇第一条失败就停）；
# 块出口 `return ok` 前补传播标志，免得它被当成一条独立理由。
EXHAUST = [
    (["            if(!hir_tree_ok(st->lx->items[i],depth+1)){ ok=0; break; }"],
     ["            if(!hir_tree_ok(st->lx->items[i],depth+1)){ ok=0; }"]),
    (["        CG.CUR_SCOPE=save;",
      "        return ok;",
      "    }",
      "    if(st->k==N_DECL) return hir_decl_stmt_ok(st);"],
     ["        CG.CUR_SCOPE=save;",
      "        if(!ok) hirp_pending=1;",
      "        return ok;",
      "    }",
      "    if(st->k==N_DECL) return hir_decl_stmt_ok(st);"]),
    (["    if(st->k==N_IF){",
      "        if(!hir_cond_tree_ok(st->cond)) return 0;",
      "        if(!hir_tree_ok(st->then,depth+1)) return 0;",
      "        if(st->els&&!hir_tree_ok(st->els,depth+1)) return 0;",
      "        return 1;",
      "    }"],
     ["    if(st->k==N_IF){",
      "        int ok=1;",
      "        if(!hir_cond_tree_ok(st->cond)) ok=0;",
      "        if(!hir_tree_ok(st->then,depth+1)) ok=0;",
      "        if(st->els&&!hir_tree_ok(st->els,depth+1)) ok=0;",
      "        if(!ok) hirp_pending=1;",
      "        return ok;",
      "    }"]),
    (["        if(!hir_cond_tree_ok(st->cond)) return 0;",
      "        return hir_tree_ok(st->stmt,depth+1);"],
     ["        { int ok=hir_cond_tree_ok(st->cond);",
      "          if(!hir_tree_ok(st->stmt,depth+1)) ok=0;",
      "          if(!ok) hirp_pending=1;",
      "          return ok; }"]),
    (["        if(ok&&st->init) ok=st->init->k==N_DECL?hir_decl_stmt_ok(st->init):hir_expr_stmt_ok(st->init);",
      "        if(ok&&st->step&&!hir_expr_stmt_ok(st->step)) ok=0;",
      "        if(ok&&!hir_tree_ok(st->stmt,depth+1)) ok=0;",
      "        CG.CUR_SCOPE=save;",
      "        return ok;",
      "    }",
      "    if(st->k==N_SWITCH){"],
     ["        if(st->init&&!(st->init->k==N_DECL?hir_decl_stmt_ok(st->init):hir_expr_stmt_ok(st->init))) ok=0;",
      "        if(st->step&&!hir_expr_stmt_ok(st->step)) ok=0;",
      "        if(!hir_tree_ok(st->stmt,depth+1)) ok=0;",
      "        CG.CUR_SCOPE=save;",
      "        if(!ok) hirp_pending=1;",
      "        return ok;",
      "    }",
      "    if(st->k==N_SWITCH){"]),
    (["        for(i=0;i<st->lx->nitems&&ok;i++){"],
     ["        for(i=0;i<st->lx->nitems;i++){"]),
    (["        CG.CUR_SCOPE=save;",
      "        return ok;",
      "    }",
      "    return 0;"],
     ["        CG.CUR_SCOPE=save;",
      "        if(!ok) hirp_pending=1;",
      "        return ok;",
      "    }",
      "    return 0;"]),
]


def say(line):
    if VERBOSE[0]:
        print(line)
        sys.stdout.flush()


def mask(lines):
    """逐行屏蔽注释与字符串 / 字符字面量的内容（保留列位置），返回屏蔽后的行列表。"""
    out, state = [], 0      # 0 代码 1 行注释 2 块注释 3 字符串 4 字符
    for raw in lines:
        res, k, n = [], 0, len(raw)
        while k < n:
            c, two = raw[k], raw[k:k + 2]
            if state == 0:
                if two == "//":
                    state = 1; res.append("  "); k += 2
                elif two == "/*":
                    state = 2; res.append("  "); k += 2
                elif c == '"':
                    state = 3; res.append(" "); k += 1
                elif c == "'":
                    state = 4; res.append(" "); k += 1
                else:
                    res.append(c); k += 1
            elif state == 1:
                res.append(" "); k += 1
            elif state == 2:
                if two == "*/":
                    state = 0; res.append("  "); k += 2
                else:
                    res.append(" "); k += 1
            else:
                if c == "\\" and k + 1 < n:
                    res.append("  "); k += 2
                elif (state == 3 and c == '"') or (state == 4 and c == "'"):
                    state = 0; res.append(" "); k += 1
                else:
                    res.append(" "); k += 1
        out.append("".join(res))
    return out


def find_body(M, start):
    """从 start 起找第一个 '{'，配对到 '}' → (体起始偏移含 '{'，体结束偏移含 '}')。"""
    i = M.index("{", start)
    depth = 0
    for j in range(i, len(M)):
        if M[j] == "{":
            depth += 1
        elif M[j] == "}":
            depth -= 1
            if depth == 0:
                return i, j
    raise SystemExit("花括号不配对")


def param_names(params):
    names = []
    for decl in params.split(","):
        ids = re.findall(r"[A-Za-z_]\w*", decl)
        if ids:
            names.append(ids[-1])
    return names


def replace_lines(lines, old, new):
    hits = [i for i in range(len(lines) - len(old) + 1) if lines[i:i + len(old)] == old]
    if len(hits) != 1:
        raise SystemExit("按行替换的锚出现 %d 次：%r（准入判据族改了？先对锚再下结论）" % (len(hits), old[0][:70]))
    lines[hits[0]:hits[0] + len(old)] = new


def stmt_text(M, ret_at, semi):
    """return 所在语句的原文（屏蔽文本、空白折叠）：从 return 之前最近的 ; { } 之后到分号。
    语句太短（光秃秃的 `return 0;`）时把前一句也带上，免得序号漂到相邻的 return 上还认得出来。"""
    start = ret_at
    while True:
        k = start - 1
        while k >= 0 and M[k] not in ";{}":
            k -= 1
        if len(" ".join(M[k + 1:semi + 1].split())) >= 16 or k < 0:    # 按折叠后的长度算（缩进不算）
            break
        start = k                          # 语句太短：把前一句也带上
    return " ".join(M[k + 1:semi + 1].split())[:110]


def make_probe(text):
    """cc.c 全文 → (插桩后的全文, sidecar)。sidecar = {函数号: {name, ptr, returns:[{ord, line, text, stmt}]}}。"""
    orig = text.split("\n")
    lines = list(orig)
    for old, new in EXHAUST:
        replace_lines(lines, old, new)
    T = "\n".join(lines)
    M = "\n".join(mask(lines))
    assert len(M) == len(T)

    out = T
    edits = []        # (偏移, 长度, 替换文本)
    info = {}
    fid = 0
    used = set()
    for names in (ADM, LOW):
        for name in names:
            hit = None
            for m in re.finditer(r"^static\s+(int|HirNode\s*\*)\s*" + name + r"\s*\(", M, re.M):
                depth, pc = 0, None
                for j in range(M.index("(", m.start()), len(M)):
                    if M[j] == "(":
                        depth += 1
                    elif M[j] == ")":
                        depth -= 1
                        if depth == 0:
                            pc = j
                            break
                if M[pc + 1:pc + 3].strip().startswith("{"):
                    hit = (m, pc)
                    break
            if hit is None:
                raise SystemExit("找不到定义：%s" % name)
            m, pc = hit
            is_ptr = m.group(1).startswith("HirNode")
            params = T[M.index("(", m.start()) + 1:pc].strip()
            if params == "void":
                params = ""
            args = ", ".join(param_names(params)) if params else ""
            b0, b1 = find_body(M, pc)
            fid += 1
            ret_s = "HirNode *" if is_ptr else "int"
            # ① 定义改名 F_，前面补一条原型（与既有原型重复无害）
            name_at = M.index(name, m.start())
            edits.append((name_at + len(name), 0, "_"))
            edits.append((m.start(), 0, "static %s %s(%s);\n" % (ret_s, name, params)))
            # ② 体内 return 语句打点（序号在函数体内数）
            returns = []
            for rm in re.finditer(r"(?<![\w])return(?![\w])", M[b0:b1 + 1]):
                rs = b0 + rm.start()
                semi = M.index(";", rs)
                expr = T[b0 + rm.end():semi].strip()
                order = len(returns) + 1
                returns.append(dict(ord=order, line=T.count("\n", 0, rs) + 1, text=re.sub(r"\s+", " ", expr)[:150],
                                    stmt=stmt_text(M, rs, semi)))
                if not expr:
                    raise SystemExit("%s 第 %d 个 return：void return" % (name, order))
                extra = EXTRA.get((name, order)) if not is_ptr else None
                if extra is not None:
                    used.add((name, order))
                    edits.append((b0 + rm.end(), 0, " hirp2(%d, %d, %s, (" % (fid, order, extra)))
                else:
                    edits.append((b0 + rm.end(), 0, " hirp%s(%d, %d, (" % ("p" if is_ptr else "", fid, order)))
                edits.append((semi, 0, "))"))
            # ③ 体后包装（维护调用深度与传播标志）
            leave = "hirpp_leave" if is_ptr else "hirp_leave"
            var = "HirNode *r_" if is_ptr else "int r_"
            edits.append((b1 + 1, 0, "\nstatic %s %s(%s){ %s; hirp_enter(); r_=%s_(%s); return %s(r_); }\n"
                          % (ret_s, name, params, var, name, args, leave)))
            info[str(fid)] = dict(name=name, ptr=is_ptr, returns=returns,
                                  body=(T.count("\n", 0, b0) + 1, T.count("\n", 0, b1) + 1))
    missing = sorted(set(EXTRA) - used)
    if missing:
        raise SystemExit("EXTRA 表里有对不上的拒绝点（cc.c 改了？）：%s" % missing)

    # ④ 探针运行时、闸门打点、入口 / 裁决挂钩
    anchor = "static long TRV_HIR_FN_TOTAL=0, TRV_HIR_FN_IR=0;"
    if T.count(anchor) != 1:
        raise SystemExit("探针运行时的插入锚出现 %d 次" % T.count(anchor))
    edits.append((T.index(anchor), 0, RUNTIME))
    if T.count(HBASE_OLD) != 1:
        raise SystemExit("函数级闸门 hbase 的锚出现 %d 次（闸门改了？先对锚再下结论）" % T.count(HBASE_OLD))
    edits.append((T.index(HBASE_OLD), len(HBASE_OLD), HBASE_NEW))
    a = "if(hbase&&hir_tree_ok(f->fx->fbody,0)){"
    if T.count(a) != 1:
        raise SystemExit("IR 路径入口的锚出现 %d 次" % T.count(a))
    edits.append((T.index(a), 0, "hirp_reset();\n          "))
    a = 'if(getenv("TRV_HIR_EXPR_STATS")) fprintf(stderr,"HIRFN %s %d\\n",f->s,hdid);'
    if T.count(a) != 1:
        raise SystemExit("裁决打印的锚出现 %d 次" % T.count(a))
    edits.append((T.index(a) + len(a), 0, " hirp_end(f->s,hdid);"))

    for off, ln, rep in sorted(edits, key=lambda e: (e[0], e[1]), reverse=True):
        out = out[:off] + rep + out[off + ln:]
    return out, info


# ---- ③ 构建与采集 --------------------------------------------------------------------------------
def sweep_sets():
    """与 tests/hir_general_c.py 的 sweep_sets 相同（tests/hir_survey_tool.py 钉住这一点）。"""
    import glob
    return [
        ("tests/corpus", sorted(glob.glob(os.path.join(ROOT, "tests/corpus/**/*.c"), recursive=True)), PINC),
        ("tests/matrix", sorted(glob.glob(os.path.join(ROOT, "tests/matrix/*.c"))), ["-I", "cpp/c/port"]),
        ("cc/*.c", sorted(glob.glob(os.path.join(ROOT, "cc/*.c"))), PINC),
        ("cpp/c/*.c", sorted(glob.glob(os.path.join(ROOT, "cpp/c/*.c"))), PINC + ["-I", "cpp/c"]),
    ]


def stage(src_root):
    """把 src_root/cc/cc.c 与它的 unity 依赖按相对路径抄进 scratch/src/<指纹>/；src_root 下没有的依赖退回仓库源码
    （what-if 变体目录只需放改过的文件）。→ (副本根目录, [包含目录], 源码指纹)。"""
    entry = os.path.join(src_root, "cc", "cc.c")
    if not os.path.isfile(entry):
        raise SystemExit("源码根下没有 cc/cc.c：%s" % src_root)
    # 依赖清单取两处的并集：变体自己的入口、仓库的入口（unity_deps 对找不到的包含文件是跳过的，
    # 所以只放了一个 cc.c 的变体目录要靠仓库这份清单才知道依赖什么）
    rels = set()
    for e in (entry, os.path.join(ROOT, "cc", "cc.c")):
        for p in unity_deps(e):
            rels.add(os.path.relpath(p, os.path.dirname(os.path.dirname(e))).replace(os.sep, "/"))
    deps = []
    for r in sorted(rels):
        q = os.path.join(src_root, r)
        if not os.path.isfile(q):
            q = os.path.join(ROOT, r)
        if not os.path.isfile(q):
            raise SystemExit("unity 依赖找不到：%s" % r)
        deps.append((q, r))
    h = hashlib.sha256()
    for q, r in sorted(deps, key=lambda t: t[1]):
        with open(q, "rb") as fp:
            h.update(r.encode("utf-8") + b"\0" + fp.read() + b"\0")
    key = h.hexdigest()[:16]
    dst_root = os.path.join(SCRATCH, "src", key)
    for q, r in deps:
        dst = os.path.join(dst_root, r)
        if not os.path.exists(dst) or os.path.getsize(dst) != os.path.getsize(q):
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(q, dst)
    return dst_root, [os.path.join(dst_root, "cpp", "port_host"), os.path.join(dst_root, "cc")], key


def build(cc_file, out, inc_dirs):
    """宿主构建（按内容指纹缓存：产物已在就跳过）。先写临时名再原子改名——门禁并行时两个进程
    可能同时发现产物不在，各编各的，不能让它们往同一个文件里写。"""
    if os.path.exists(out):
        return
    inc = []
    for d in inc_dirs:
        inc += ["-I", d]
    tmp = "%s.%d" % (out, os.getpid())
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + inc + ["-o", tmp, cc_file],
                       cwd=ROOT, capture_output=True, text=True, timeout=600)
    if r.returncode:
        raise SystemExit("宿主构建失败（%s）：\n%s" % (os.path.basename(out), r.stderr[-3000:]))
    os.replace(tmp, out)


def build_pair(src_root):
    """同一份源码的两个构建（探针 / 参考），按内容指纹缓存在 scratch 下。
    → (探针编译器, 参考编译器, sidecar, 指纹)。src_root 下有 cc/cc.c；缺的依赖取仓库源码。"""
    src_root = os.path.abspath(src_root)
    dst_root, inc_dirs, _ = stage(src_root)
    with open(os.path.join(src_root, "cc", "cc.c"), encoding="utf-8") as fp:
        text = fp.read()
    probe_text, sidecar = make_probe(text)
    key = hashlib.sha256((text + probe_text + RUNTIME).encode("utf-8")).hexdigest()[:16]
    pdir = os.path.join(SCRATCH, "build", key)
    os.makedirs(pdir, exist_ok=True)
    pf = os.path.join(dst_root, "cc", "cc_probe_%s.c" % key)   # 挨着依赖放：cc.c 用 "type.c" 这样的相对包含
    if not os.path.exists(pf):
        with open(pf, "w", encoding="utf-8") as fp:
            fp.write(probe_text)
    probe, ref = os.path.join(pdir, "trirv_cc_probe"), os.path.join(pdir, "trirv_cc_ref")
    build(pf, probe, inc_dirs)
    build(os.path.join(dst_root, "cc", "cc.c"), ref, inc_dirs)
    return probe, ref, sidecar, key


def hir_env(mode, why):
    env = {k: v for k, v in os.environ.items() if not k.startswith("TRV_HIR_EXPR")}
    env.pop("TRV_HIR_WHY", None)
    env.update(TRV_HIR_EXPR=str(mode), TRV_HIR_EXPR_STATS="1")
    if why:
        env["TRV_HIR_WHY"] = "1"
    return env


def stats(stderr):
    """TRV_HIR_EXPR_STATS=1 的裁决行 → {函数名: 1 走了 IR / 0 回退}。"""
    return {a: int(b) for a, b in re.findall(r"^HIRFN (\S+) ([01])$", stderr, re.M)}


def run_cc(cc, args, mode=1, why=False, timeout=900):
    return subprocess.run([cc] + args, cwd=ROOT, capture_output=True, text=True,
                          env=hir_env(mode, why), timeout=timeout)


def parse_why(lines, sidecar):
    """HIRWHY 行 → {函数名: (闸门五位, 返回类型 kind, [(深度, 函数, 序号, 附记)])}。"""
    info = {}
    for l in lines:
        m = re.match(r"HIRWHY (\S+) ([01]) hb=([01]{5}) rk=(-?\d+) ev=(.*)$", l)
        if not m:
            raise SystemExit("HIRWHY 行解析不了：%r" % l[:120])
        ev = []
        for tok in m.group(5).split(","):
            if not tok:
                continue
            parts = tok.split(":")
            fid, order = int(parts[1]) // 100000, int(parts[1]) % 100000
            ev.append([int(parts[0]), sidecar[str(fid)]["name"], order] + ([int(parts[2])] if len(parts) > 2 else []))
        info[m.group(1)] = (m.group(3), int(m.group(4)), ev)
    return info


def survey(probe, ref, sidecar, key, files=None):
    """探针过扫掠面：逐函数记录 IR 与否、闸门位、拒绝点序列；自检①（与参考编译器的裁决逐函数比对）。
    files=None 用 sweep_sets()；否则 files = [(组, 源文件绝对路径, 包含路径)]。
    两轨对象落 <scratch>/obj-<指纹>/，供按函数切块比较。"""
    obj = os.path.join(SCRATCH, "obj-" + key)
    os.makedirs(obj, exist_ok=True)
    sets = sweep_sets() if files is None else files
    recs, mismatch, skipped = [], [], []
    for group, srcs, inc in sets:
        for src in srcs:
            rs = os.path.relpath(src, ROOT)
            tag = "%s_%s" % (group.replace("/", "_").replace("*", "x"), os.path.basename(src)[:-2])
            o0, o1 = os.path.join(obj, tag + "_0.trvo"), os.path.join(obj, tag + "_1.trvo")
            for p in (o0, o1):
                if os.path.exists(p):
                    os.remove(p)
            if run_cc(ref, inc + [rs, os.path.relpath(o0, ROOT)], mode=0).returncode != 0 or not os.path.exists(o0):
                skipped.append(rs)
                continue
            r = run_cc(probe, inc + [rs, os.path.relpath(o1, ROOT)], why=True)
            fn = stats(r.stderr or "")
            why = [l for l in (r.stderr or "").split("\n") if l.startswith("HIRWHY ")]
            rf = stats(run_cc(ref, inc + [rs, os.path.relpath(os.path.join(obj, "ref.trvo"), ROOT)]).stderr or "")
            if fn != rf:
                mismatch.append(rs)
            info = parse_why(why, sidecar) if r.returncode == 0 else {}
            for name, ir in fn.items():
                hb, rk, ev = info.get(name, ("?????", -2, []))
                recs.append(dict(group=group, file=rs, obj=tag, fn=name, ir=ir, hb=hb, rk=rk, ev=ev))
            say("   %-13s %-52s 函数 %4d  IR %4d  rc %d" % (
                group, rs, len(fn), sum(1 for v in fn.values() if v == 1), r.returncode))
    return dict(sidecar=sidecar, key=key, mismatch=mismatch, skipped=skipped, recs=recs)


def attach(data):
    """给每条记录补 sites（函数, 序号, 附记）与 cats（形态类, 细分）。"""
    for x in data["recs"]:
        x["sites"] = [(e[1], e[2], (e[3] if len(e) > 3 else None)) for e in x["ev"]]
        x["cats"] = [classify(f, o, ex) for f, o, ex in x["sites"]]
    return data


def selfcheck(data, anchors=True):
    """三项自检 → 问题清单（空 = 通过）。① 裁决一致 ② 拒绝点全部登记且锚原文相符 ③ 降低族拒绝为 0。
    anchors=False 跳过 ②（what-if 变体删了 return、序号漂移时用；这时变体的分类结果不可信，只看翻转与字节）。"""
    problems = []
    for f in data["mismatch"]:
        problems.append("① 探针与参考编译器的裁决不一致：%s" % f)
    if not data["recs"]:
        problems.append("① 扫掠面为空（模式 0 一个文件都编不了？）")
    if not anchors:
        return problems
    side = data["sidecar"]
    by = {v["name"]: v for v in side.values()}
    # ②a 登记表里的每个拒绝点都要在源码里找得到，且语句原文与登记一致
    for (fn, order), ent in sorted(SITE.items()):
        v = by.get(fn)
        r = v["returns"][order - 1] if v and order <= len(v["returns"]) else None
        if r is None:
            problems.append("② 登记的拒绝点在源码里找不到：%s#%d（该函数的 return 增删了？重对锚）" % (fn, order))
        elif (fn, order) in ANCHOR and r["stmt"] != ANCHOR[(fn, order)]:
            problems.append("② 锚原文不符：%s#%d 登记为 %r，源码里是 %r" % (fn, order, ANCHOR[(fn, order)], r["stmt"]))
        elif (fn, order) not in ANCHOR:
            problems.append("② 拒绝点没有登记语句原文（跑 --list-sites 生成 ANCHOR）：%s#%d" % (fn, order))
    for (fn, order) in sorted(EXTRA):
        if (fn, order) not in SITE:
            problems.append("② EXTRA 表里有没登记进 SITE 的拒绝点：%s#%d" % (fn, order))
    seen = set()
    for x in data["recs"]:
        for f, o, _ in x["sites"]:
            if (f, o) in seen:
                continue
            seen.add((f, o))
            if f in LOW:
                problems.append("③ 降低族拒绝（准入放行却降不下去）：%s 在 %s:%s" % (f, x["file"], x["fn"]))
            elif (f, o) not in SITE:
                stmt = by[f]["returns"][o - 1]["stmt"] if f in by and o <= len(by[f]["returns"]) else "?"
                problems.append("② 未登记的拒绝点：%s#%d（语句 %s）" % (f, o, stmt))
    return problems


# ---- ④ 分析 --------------------------------------------------------------------------------------
def table(recs, title):
    """形态类 × 四组：含该类的回退函数数、只卡它的函数数、首阻塞函数数。"""
    fb = [x for x in recs if not x["ir"]]
    print("\n== %s ==" % title)
    print("函数 %d，IR 路径 %d，回退 %d" % (len(recs), len(recs) - len(fb), len(fb)))
    anyc = collections.defaultdict(collections.Counter)
    firstc = collections.defaultdict(collections.Counter)
    alone = collections.Counter()
    for x in fb:
        if not x["sites"]:
            cats = [gate_cat(x)[0]]
        else:
            cats = sorted(set(c for c, _ in x["cats"]))
        for c in cats:
            anyc[c][x["group"]] += 1
        firstc[cats[0]][x["group"]] += 1
        if len(cats) == 1:
            alone[cats[0]] += 1
    tot = {g: sum(1 for x in fb if x["group"] == g) for g in GROUPS}
    print("%-9s %5s %5s %6s | %s | 首阻塞（四组）" % (
        "类", "合计", "单独", "单独%", " ".join("%6s" % g.split("/")[-1] for g in GROUPS)))
    for c, _ in CATS + [("LOWER", "")]:
        if not anyc[c] and not firstc[c]:
            continue
        n = sum(anyc[c].values())
        print("%-9s %5d %5d %5.1f%% | %s | %s" % (c, n, alone[c], 100.0 * alone[c] / max(n, 1),
                                                  " ".join("%6d" % anyc[c][g] for g in GROUPS),
                                                  " ".join("%6d" % firstc[c][g] for g in GROUPS)))
    print("   （回退函数按组：" + "，".join("%s %d" % (g, tot[g]) for g in GROUPS) + "；单独 = 只卡在这一类的函数数）")
    gate = collections.Counter("%s:%s" % gate_cat(x) for x in fb if not x["sites"])
    if gate:
        print("   闸门拒绝：" + "，".join("%s %d" % kv for kv in gate.most_common()))


def greedy(recs, title):
    """剩余回退里准入拒绝的函数：按「修完这一片后整函数翻过去」的边际收益贪心排序。
    模型：一片 = 一类形态的拒绝点全部放行。表达式内部只记到首阻塞，所以估值偏高（上限）。"""
    sets = [set(c for c, _ in x["cats"]) for x in recs if not x["ir"] and x["sites"]]
    print("\n== %s ==" % title)
    print("   回退 %d（准入拒绝 %d + 闸门拒绝 %d）" % (
        sum(1 for x in recs if not x["ir"]), len(sets), sum(1 for x in recs if not x["ir"]) - len(sets)))
    chosen, done, total, rest = [], 0, len(sets), list(sets)
    while True:
        gain = collections.Counter()
        for s in rest:
            rem = s - set(chosen)
            if len(rem) == 1:
                gain[next(iter(rem))] += 1
        if not gain:
            break
        c, n = gain.most_common(1)[0]
        chosen.append(c)
        done += n
        rest = [s for s in rest if not (s <= set(chosen))]
        print("   第 %2d 片 %-9s 边际 +%-4d 累计 +%d（占准入拒绝 %5.1f%%；还卡着 %d 个函数）" % (
            len(chosen), c, n, done, 100.0 * done / max(total, 1), len(rest)))
    if rest:
        tail = collections.Counter()
        for s in rest:
            for c in s - set(chosen):
                tail[c] += 1
        print("   需要两片以上同时修才翻的剩余 %d 个函数，按卡点：" % len(rest)
              + "，".join("%s %d" % kv for kv in tail.most_common(12)))


def other(recs):
    c = collections.Counter()
    for x in recs:
        if not x["ir"]:
            for cls, s in set(x["cats"]):
                if cls == "OTHER":
                    c[s] += 1
    if c:
        print("\n== OTHER 的细分（回退函数数）==\n   " + "，".join("%s %d" % kv for kv in c.most_common(30)))


def sites(data):
    first, anyc, ex = collections.Counter(), collections.Counter(), collections.defaultdict(collections.Counter)
    for x in data["recs"]:
        if x["ir"] or not x["sites"]:
            continue
        first[(x["sites"][0][0], x["sites"][0][1])] += 1
        for f, o, e in set(x["sites"]):
            anyc[(f, o)] += 1
            ex[(f, o)][e] += 1
    by = {v["name"]: v for v in data["sidecar"].values()}
    print("\n== 逐拒绝点（首阻塞函数数 / 出现函数数  函数#序号  细分分布  语句原文）==")
    for (f, o), n in sorted(anyc.items(), key=lambda kv: -kv[1]):
        dist = " ".join("%s×%d" % (classify(f, o, e)[1], c) for e, c in ex[(f, o)].most_common(6))
        stmt = by[f]["returns"][o - 1]["stmt"] if f in by and o <= len(by[f]["returns"]) else "?"
        print("%3d / %3d   %-20s#%-3d %-44s %s" % (first[(f, o)], n, f, o, dist[:44], stmt[:60]))


def split_object(data):
    """两轨 .trvo（纯文本）按函数切块 → {函数名: 块}；块 = FUNC 行到 ENDFUNC 行（含）。与门禁同一口径。"""
    blocks, cur, name = {}, None, None
    for line in data.decode("utf-8", "replace").split("\n"):
        if line.startswith("FUNC "):
            name = line.split(" ")[1]
            cur = [line]
        elif cur is not None:
            cur.append(line)
            if line.startswith("ENDFUNC"):
                blocks[name] = "\n".join(cur)
                cur = None
    return blocks


def whatif(base, cur, title="变体"):
    """cur 对 base：翻转 / 反向丢失的函数数（逐组）、变体里走 IR 路径的函数两轨按函数字节比较。
    只证明「与旧路径同形」，不证明语义正确。"""
    assert not base["mismatch"] and not cur["mismatch"], (base["mismatch"], cur["mismatch"])
    bi = {(x["file"], x["fn"]): x for x in base["recs"]}
    flipped = [x for x in cur["recs"] if x["ir"] and (x["file"], x["fn"]) in bi and not bi[(x["file"], x["fn"])]["ir"]]
    lost = [x for x in cur["recs"] if not x["ir"] and (x["file"], x["fn"]) in bi and bi[(x["file"], x["fn"])]["ir"]]
    print("\n== what-if（探针实测）：%s ==" % title)
    print("IR 路径 %d → %d（翻转 %d；反向丢失 %d）；回退 %d → %d" % (
        sum(x["ir"] for x in base["recs"]), sum(x["ir"] for x in cur["recs"]), len(flipped), len(lost),
        sum(1 for x in base["recs"] if not x["ir"]), sum(1 for x in cur["recs"] if not x["ir"])))
    per = collections.Counter(x["group"] for x in flipped)
    perb = collections.Counter(x["group"] for x in base["recs"] if x["ir"])
    for g in GROUPS:
        t = sum(1 for x in cur["recs"] if x["group"] == g)
        if not t:
            continue
        fb_b = sum(1 for x in base["recs"] if x["group"] == g and not x["ir"])
        fb_w = sum(1 for x in cur["recs"] if x["group"] == g and not x["ir"])
        print("   %-13s IR %4d → %4d（%5.1f%%）；回退 %4d → %4d" % (
            g, perb[g], perb[g] + per[g], 100.0 * (perb[g] + per[g]) / t, fb_b, fb_w))
    objdir = os.path.join(SCRATCH, "obj-" + cur["key"])
    cache, same, diffl = {}, 0, []
    fl = set((x["file"], x["fn"]) for x in flipped)
    for x in cur["recs"]:
        if not x["ir"]:
            continue
        o = x["obj"]
        if o not in cache:
            p0, p1 = os.path.join(objdir, o + "_0.trvo"), os.path.join(objdir, o + "_1.trvo")
            if not (os.path.exists(p0) and os.path.exists(p1)):
                cache[o] = None
            else:
                with open(p0, "rb") as f0, open(p1, "rb") as f1:
                    cache[o] = (split_object(f0.read()), split_object(f1.read()))
        b = cache[o]
        if b is None:
            continue
        if b[0].get(x["fn"]) == b[1].get(x["fn"]):
            same += 1
        else:
            diffl.append(x)
    nf = [x for x in diffl if (x["file"], x["fn"]) in fl]
    print("变体里走 IR 路径的 %d 个函数，两轨按函数逐字节比较：相同 %d，不同 %d（其中新翻转的 %d）" % (
        same + len(diffl), same, len(diffl), len(nf)))
    c = collections.Counter(x["file"] for x in nf)
    if c:
        print("   新翻转且字节不同的按文件：" + "，".join("%s %d" % kv for kv in c.most_common(14)))
    return flipped, nf


# ---- ⑤ 命令行 ------------------------------------------------------------------------------------
def load(path):
    with open(path, encoding="utf-8") as fp:
        d = json.load(fp)
    return attach(d)


def dump(data, path):
    slim = dict(key=data["key"], mismatch=data["mismatch"], skipped=data["skipped"],
                sidecar=data["sidecar"], recs=[{k: v for k, v in x.items() if k != "cats"} for x in data["recs"]])
    with open(path, "w", encoding="utf-8") as fp:
        json.dump(slim, fp, ensure_ascii=False)


def list_sites():
    """打印 ANCHOR 表的 Python 字面量：当前源码里每个登记的拒绝点所在语句的原文。"""
    _, _, sidecar, _ = build_pair(ROOT)
    by = {v["name"]: v for v in sidecar.values()}
    print("ANCHOR = {")
    for fn, order in sorted(SITE):
        print("    (%r, %d): %r," % (fn, order, by[fn]["returns"][order - 1]["stmt"]))
    print("}")


def main():
    ap = argparse.ArgumentParser(description="一般 C 的 IR 路径回退阻塞探针")
    ap.add_argument("--src", default=None, help="另一份源码的根目录（下有 cc/cc.c 与依赖）：what-if 变体")
    ap.add_argument("--base", default=None, help="基线采集的 JSON；给了就做 what-if 比较")
    ap.add_argument("--out", default=None, help="本次采集结果落盘（JSON）")
    ap.add_argument("--check", action="store_true", help="只做自检，有问题退出码 1")
    ap.add_argument("--sites", action="store_true", help="另打印逐拒绝点明细")
    ap.add_argument("--list-sites", action="store_true", help="打印 ANCHOR 表的 Python 字面量")
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args()
    if a.list_sites:
        list_sites()
        return 0
    VERBOSE[0] = not a.quiet
    src_root = ROOT if a.src is None else os.path.abspath(a.src)
    probe, ref, sidecar, key = build_pair(src_root)
    data = attach(survey(probe, ref, sidecar, key))
    tot, ir = len(data["recs"]), sum(x["ir"] for x in data["recs"])
    print("合计：函数 %d，IR 路径 %d（%.1f%%），回退 %d；模式 0 编不了的文件 %d；裁决不一致文件 %d；源码指纹 %s" % (
        tot, ir, 100.0 * ir / max(tot, 1), tot - ir, len(data["skipped"]), len(data["mismatch"]), key))
    if a.check:
        problems = selfcheck(data)
        for p in problems:
            print("自检不过：" + p)
        return 1 if problems else 0
    # ①③ 对任何源码都必须过；②（拒绝点登记与锚原文）只对当前源码要求——what-if 变体删了 return 会让序号漂移，
    # 那时变体的分类结果不可信，只做翻转与字节比较。
    problems = selfcheck(data, anchors=(a.src is None))
    for p in problems:
        print("自检不过：" + p)
    if problems:
        return 1
    if a.src is None:
        table(data["recs"], "全部")
        for g in GROUPS:
            table([x for x in data["recs"] if x["group"] == g], g)
        greedy(data["recs"], "贪心排序（每片 = 一类形态的拒绝点全部放行；上限）")
        other(data["recs"])
        if a.sites:
            sites(data)
    if a.base is not None:
        whatif(load(a.base), data, "变体 " + (os.path.basename(src_root.rstrip("/\\")) if a.src else "当前源码"))
    if a.out:
        dump(data, a.out)
        print("采集结果：" + a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
