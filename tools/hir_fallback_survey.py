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

不挡路的拒绝点（2026-12-21 修正模型）：判据函数里有的 return 0 不是拒绝，是「快路径不适用、转一般路径」的回答
（hir_self_update_ok）。它们登记在 NONBLOCKING 里、不计入形态类。登记靠数据核两道：出现在走 IR 路径函数里的拒绝点
必须都已登记（自检 ⑤；全表扫掠时再核反向——登记了的必须真的在 IR 路径函数里出现过）；把登记的站点放进 --relax 的
放行表，翻转数必须是 0（tests/hir_survey_tool.py）。修正前 hir_self_update_ok#10 被记成 BITOP，158 个回退函数
因此带上 BITOP，而真卡位运算（hir_expr_tree#63）的只有 4 个：W2.1 盘点里 BITOP 一类虚高（回退阻塞盘点 §十二 3、§十三）。
注意不能按「是不是回退函数的最后一个事件」来判：hir_tree_ok 的语句级短路已放开，挡路的语句之后还有通过的语句时，
不挡路的记录会排在最后（实测 #10 是 58 个回退函数的最后一个事件）。

用法：
  python3 tools/hir_fallback_survey.py                    # 构建 + 扫掠 + 分布 + 贪心排序
  python3 tools/hir_fallback_survey.py --check            # 只做自检，有问题退出码 1
  python3 tools/hir_fallback_survey.py --src DIR          # 换一份源码（what-if 变体：DIR 下有 cc/cc.c 与依赖）
  python3 tools/hir_fallback_survey.py --base A.json --out B.json   # B 对 A：翻转函数数 + 两轨按函数字节比较
  python3 tools/hir_fallback_survey.py --list-sites       # 打印 ANCHOR 表的 Python 字面量（重对锚用）
  python3 tools/hir_fallback_survey.py --relax "S5,S6|S5,S6,S8"   # 按类软放行逐轮 what-if（准入层上限）：一轮一个规格、一次扫掠
扫掠面与 tests/hir_general_c.py（G-HIR-DUALTRACK）相同。产物落 tmp/hir_fallback_survey/（gitignore）。

按类软放行（--relax；规格 = 逗号并列的分片名 S5…S10 或「函数#序号[.附记]」，「|」分隔多轮、后一轮在前一轮上累加）：
放行表里的拒绝点记完事件（深度列记成负）后返回成功，遍历越过它继续走；不在表里的照常拒绝。函数一律按旧路径发，
所以给出的是「这几类全放行之后有多少函数在准入层不再被卡」的上限，不是落地读数——放行一个站点时它的子表达式
不再求值，同一实例里排在后面的检查也看不到；每片落地前的目标值仍要用真变体实测。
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
    ("hir_call_fast_ok", 9): K % ("rt", "rt"),
    ("hir_call_fast_ok", 10): K % ("pa", "pa"),
    ("hir_call_fast_ok", 11): "a->k",
    ("hir_call_fast_ok", 13): KB % ("v->adt", "v->adt"),
    ("hir_call_fast_ok", 14): K % ("v->adt", "v->adt"),
    ("hir_call_fast_ok", 16): KB % ("v->adt", "v->adt"),
    ("hir_call_fast_ok", 17): K % ("v->adt", "v->adt"),
    ("hir_call_fast_ok", 18): "a?a->k:-1",
    ("hir_expr_tree", 8): "ck",
    ("hir_expr_tree", 14): KB % ("lv->adt", "lv->adt"),
    ("hir_expr_tree", 15): K % ("lv->adt", "lv->adt"),
    ("hir_expr_tree", 19): K % ("g->adt", "g->adt"),
    ("hir_expr_tree", 31): "n->e->k",
    ("hir_expr_tree", 33): K % ("ty", "ty"),
    ("hir_expr_tree", 35): K % ("et", "et"),
    ("hir_expr_tree", 42): KB % ("g->adt", "g->adt"),
    ("hir_expr_tree", 47): "n->l->k",
    ("hir_expr_tree", 48): K % ("lv->adt", "lv->adt"),
    ("hir_expr_tree", 51): K % ("sd->fields[i].type", "sd->fields[i].type"),
    ("hir_expr_tree", 60): K % ("rt", "rt"),
    ("hir_expr_tree", 62): "n->k",
    ("hir_assign_stmt_ok", 2): K % ("mt", "mt"),
    ("hir_assign_stmt_ok", 5): "as->l->l->k",
    ("hir_assign_stmt_ok", 16): K % ("lt", "lt"),
    ("hir_assign_stmt_ok", 22): K % ("lt", "lt"),
    ("hir_assign_stmt_ok", 30): K % ("g->adt", "g->adt"),
    ("hir_assign_stmt_ok", 37): K % ("v->adt", "v->adt"),
    ("hir_decl_stmt_ok", 4): K % ("v->adt", "v->adt"),
    ("hir_decl_stmt_ok", 16): "ini->k",
    ("hir_decl_stmt_ok", 17): K % ("v->adt", "v->adt"),
    ("hir_incdec_lv_ok", 3): K % ("v->adt", "v->adt"),
    ("hir_incdec_lv_ok", 5): K % ("v->adt", "v->adt"),
    ("hir_incdec_lv_ok", 7): K % ("g->adt", "g->adt"),
    ("hir_incdec_lv_ok", 8): K % ("mt", "mt"),
}

# 细分标签函数：记录到的整型 → 细分名
SUB = {
    "ty": _ty,
    "ck": ck_name,
    # hir_expr_tree 末尾「非二元节点即拒」：S3 之后字符串不再落到这里，剩下的是复合字面量与别的节点种类
    "nonbin": lambda x: "COMPLIT" if x == 35 else ("STR" if x == 1 else "NODE:" + nk(x)),
    # hir_call_fast_ok 第 8 号：W2.2-S4 起变参被调方不再在这里拒收，只拒「被调方未知」——取值只会是 0 / 1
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
           "MEMBER-BASE-LOCAL", "LOCAL-STATIC-VLA", "MENTIONS-LV", "ADDR-LOCAL-ARRAY", "DOT-CHAIN", "TERN-FLOAT-COND",
           "ADDR-MEMBER-BASE"):
    SUB["=" + _c] = (lambda c: lambda x: c)(_c)
for _c in ("MEMBER", "DEREF", "INDEX"):      # 值位置复合赋值的左值形态：标签不带前缀
    SUB["=" + _c] = (lambda c: lambda x: c)(_c)

# (函数, return 序号) → (形态类, 细分标签函数名)。形态类见 CATS；序号在该函数体内数（EXHAUST 改动之后的文本）。
SITE = {
    ("hir_leaf_ok", 2): ("FLOAT", "=LIT"),
    ("hir_call_fast_ok", 7): ("CALL", "=SHADOW"),
    ("hir_call_fast_ok", 8): ("CALL", "=ARGS>8"),
    ("hir_call_fast_ok", 9): ("LONG", "ty"),
    ("hir_call_fast_ok", 10): ("LONG", "ty"),
    ("hir_call_fast_ok", 11): ("FLOAT", "=LIT"),
    ("hir_call_fast_ok", 12): ("STATIC", "=ARG"),
    ("hir_call_fast_ok", 13): ("LONG", "ty"),
    ("hir_call_fast_ok", 14): ("LONG", "ty"),
    ("hir_call_fast_ok", 15): ("STATIC", "=ARG"),
    ("hir_call_fast_ok", 16): ("LONG", "ty"),
    ("hir_call_fast_ok", 17): ("LONG", "ty"),
    ("hir_call_fast_ok", 18): ("CALL", "argk"),
    ("hir_expr_tree", 8): ("CAST", "ck"),
    ("hir_expr_tree", 14): ("LONG", "ty"),
    ("hir_expr_tree", 15): ("LONG", "ty"),
    ("hir_expr_tree", 19): ("LONG", "ty"),
    ("hir_expr_tree", 31): ("ADDRINDEX", "addr"),
    ("hir_expr_tree", 33): ("LONG", "ty"),
    ("hir_expr_tree", 35): ("LONG", "ty"),
    ("hir_expr_tree", 39): ("STATIC", "=LOCALARR"),
    ("hir_expr_tree", 42): ("LONG", "ty"),
    ("hir_expr_tree", 47): ("MEMBER", "dot"),
    ("hir_expr_tree", 48): ("OTHER", "basek"),
    ("hir_expr_tree", 51): ("LONG", "ty"),
    ("hir_expr_tree", 60): ("LONG", "ty"),
    ("hir_expr_tree", 62): ("NONBIN", "nonbin"),
    ("hir_expr_tree", 63): ("BITOP", "=BINOP"),
    ("hir_expr_tree", 65): ("FLOAT", "=LIT"),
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
    ("hir_decl_stmt_ok", 16): ("AGGINIT", "init_kind"),
    ("hir_decl_stmt_ok", 17): ("LONG", "ty"),
    ("hir_decl_stmt_ok", 18): ("FLOAT", "=LIT"),
    ("hir_incdec_lv_ok", 2): ("STATIC", "=INCDEC"),
    ("hir_incdec_lv_ok", 3): ("LONG", "ty"),
    ("hir_incdec_lv_ok", 4): ("STATIC", "=INCDEC"),
    ("hir_incdec_lv_ok", 5): ("LONG", "ty"),
    ("hir_incdec_lv_ok", 7): ("LONG", "ty"),
    ("hir_incdec_lv_ok", 8): ("LONG", "ty"),
    ("hir_incdec_lv_ok", 10): ("INCDEC", "=BASE"),
    ("hir_incdec_lv_ok", 14): ("INCDEC", "=LV"),
    ("hir_compound_val_ok", 7): ("COMPOUND", "=VAL"),
    ("hir_self_update_ok", 10): ("BITOP", "=SELFX"),
    ("hir_agg_copy_rhs_ok", 6): ("AGGINIT", "=ASSIGN"),
    ("hir_tree_ok", 1): ("STMT", "=NULL/DEPTH"),
    ("hir_tree_ok", 2): ("STMT", "=EMPTYBLOCK"),
    ("hir_tree_ok", 13): ("STMT", "=KIND"),
    ("hir_assign_stmt_ok", 6): ("OTHER", "=MEMBER-BASE-LOCAL"),
    ("hir_assign_stmt_ok", 34): ("OTHER", "=LOCAL-STATIC-VLA"),
    ("hir_self_update_ok", 5): ("OTHER", "=MENTIONS-LV"),
    ("hir_expr_tree", 21): ("OTHER", "=ADDR-LOCAL-ARRAY"),
    ("hir_expr_tree", 24): ("OTHER", "=ADDR-MEMBER-BASE"),
    ("hir_expr_tree", 46): ("OTHER", "=DOT-CHAIN"),
}
# 数组类型的拒绝点再分（形态类, 细分）
TARRAY = {
    ("hir_expr_tree", 51): ("ARRMEMBER", "MEMBER"),
    ("hir_expr_tree", 35): ("ARRMEMBER", "INDEX2D"),
    ("hir_decl_stmt_ok", 17): ("ARRDECL", "INIT"),
    ("hir_expr_tree", 14): ("ARRMEMBER", "DECAY"),
    ("hir_expr_tree", 33): ("ARRMEMBER", "DECAY"),
    ("hir_call_fast_ok", 13): ("ARRMEMBER", "DECAY"),
    ("hir_call_fast_ok", 16): ("ARRMEMBER", "DECAY"),
}
# (函数, return 序号) → 该 return 所在语句的原文（注释抹平、空白折叠）。--list-sites 生成，重对锚时整表替换。
ANCHOR = {
    ('hir_agg_copy_rhs_ok', 6): 'if(rhs->k!=N_VAR||!rhs->s) return 0;',
    ('hir_assign_stmt_ok', 2): 'if(!mt||(!hir_scalar_word(mt)&&!type_is_rec_t(mt))) return 0;',
    ('hir_assign_stmt_ok', 5): 'if(as->l->l->k!=N_VAR) return 0;',
    ('hir_assign_stmt_ok', 6): 'if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION)||!lv->spilled) return 0;',
    ('hir_assign_stmt_ok', 8): 'if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;',
    ('hir_assign_stmt_ok', 14): 'if(as->r->k==N_BIN&&as->r->l==as->l) return 0;',
    ('hir_assign_stmt_ok', 16): 'if(!hir_scalar_word(lt)) return 0;',
    ('hir_assign_stmt_ok', 18): 'if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;',
    ('hir_assign_stmt_ok', 22): 'if(!lt||(!hir_scalar_word(lt)&&!type_is_rec_t(lt))) return 0;',
    ('hir_assign_stmt_ok', 23): 'if(as->r->k==N_BIN&&as->r->l==as->l&&!as->strsym) return 0;',
    ('hir_assign_stmt_ok', 30): 'if(!hir_scalar_word(g->adt)||type_is_volatile(g->adt)) return 0;',
    ('hir_assign_stmt_ok', 34): 'if(v->is_vla||!v->adt) return 0;',
    ('hir_assign_stmt_ok', 37): 'if(!hir_scalar_word(v->adt)) return 0;',
    ('hir_call_fast_ok', 7): 'if((findloc(n->s)!=NULL||global_find(n->s)!=NULL)&&!hir_via_var_ok(n->s)) return 0;',
    ('hir_call_fast_ok', 8): 'if(n->cx->nargs>64 ||(!indirect&&call_arity_bad_fast(n->s,n->cx->nargs))) return 0;',
    ('hir_call_fast_ok', 9): 'if(rt&&!(hir_scalar_word(rt)||type_kind(rt)==TY_VOID ||type_kind(rt)==TY_STRUCT||type_kind(rt)==TY_UNION)) ret',
    ('hir_call_fast_ok', 10): 'if(pa&&!(hir_scalar_word(pa)||type_kind(pa)==TY_STRUCT||type_kind(pa)==TY_UNION ||is_va_list_t(pa))) return 0;',
    ('hir_call_fast_ok', 11): 'if(!hir_leaf_ok(a)) return 0;',
    ('hir_call_fast_ok', 12): 'if(!v->g||!v->adt) return 0;',
    ('hir_call_fast_ok', 13): 'if(!type_base(v->adt)||!(hir_arr_val_ok(type_base(v->adt)) ||type_kind(type_base(v->adt))==TY_STRUCT||type_kin',
    ('hir_call_fast_ok', 14): 'if(!hir_scalar_word(v->adt)||struct_of(v->adt)||type_is_volatile(v->adt)) return 0;',
    ('hir_call_fast_ok', 15): 'if(v->is_vla||!v->adt) return 0;',
    ('hir_call_fast_ok', 16): 'if(!type_base(v->adt)||!(hir_arr_val_ok(type_base(v->adt)) ||type_kind(type_base(v->adt))==TY_STRUCT||type_kin',
    ('hir_call_fast_ok', 17): 'if((!hir_scalar_word(v->adt)&&!is_va_list_t(v->adt))||struct_of(v->adt)) return 0;',
    ('hir_call_fast_ok', 18): 'if(is_known_fn(a->s)) continue; return 0;',
    ('hir_compound_val_ok', 7): 'if(e->r->k!=N_BIN||e->r->l!=e->l) return hir_assign_val_ok(e);',
    ('hir_decl_stmt_ok', 2): 'if(!v||v->is_vla||!v->adt||(v->is_static&&(!v->g||ini))) return 0;',
    ('hir_decl_stmt_ok', 3): 'if(type_is_volatile(v->adt)&&type_kind(v->adt)==TY_ARRAY) return 0;',
    ('hir_decl_stmt_ok', 4): 'if(!hir_scalar_word(v->adt)&&!struct_of(v->adt)&&type_kind(v->adt)!=TY_ARRAY &&!is_va_list_t(v->adt)) return 0',
    ('hir_decl_stmt_ok', 5): 'if(type_is_volatile(v->adt)&&!hir_scalar_word(v->adt)) return 0;',
    ('hir_decl_stmt_ok', 16): '} else return 0;',
    ('hir_decl_stmt_ok', 17): 'if((!hir_scalar_word(v->adt) &&!(type_kind(v->adt)==TY_ARRAY&&ini->k==N_STR&&is_char_array_t(v->adt))) ||(ini-',
    ('hir_decl_stmt_ok', 18): 'if(!hir_leaf_ok(ini)) return 0;',
    ('hir_expr_tree', 8): 'if((to&&type_kind(to)==TY_TINT2)||(ck!=H_CONV_NONE&&ck!=H_CONV_EXT&&ck!=H_CONV_TRUNC&&ck!=H_CONV_TRUTH &&ck!=H',
    ('hir_expr_tree', 14): 'if(lv->adt&&type_kind(lv->adt)==TY_ARRAY) return lv->is_static ? (lv->g&&type_base(lv->adt)&&(hir_arr_val_ok(t',
    ('hir_expr_tree', 15): 'return lv->is_static ? (lv->g&&!struct_of(lv->adt)&&hir_scalar_word(lv->adt)&&!type_is_volatile(lv->adt)) : (l',
    ('hir_expr_tree', 19): 'return g->adt&&hir_scalar_word(g->adt);',
    ('hir_expr_tree', 21): 'if(v) return ((v->spilled&&!v->is_vla)||(v->is_static&&v->g))&&v->adt!=NULL;',
    ('hir_expr_tree', 24): 'if(m->l->k!=N_VAR&&!(m->l->k==N_MEMBER&&hir_dot_chain_ok(m->l))) return 0;',
    ('hir_expr_tree', 31): 'return (n->e->k==N_COMPOUND&&hir_compound_val_ok(n->e)) ||(n->e->k==N_INDEX&&hir_index_addr_ok(n->e));',
    ('hir_expr_tree', 33): 'if(!hir_arr_val_ok(ty)) return 0;',
    ('hir_expr_tree', 35): 'if(!et||!hir_arr_val_ok(et)) return 0;',
    ('hir_expr_tree', 39): 'if(lv->adt&&type_kind(lv->adt)==TY_ARRAY) return ((lv->spilled&&!lv->is_vla&&!lv->is_static)||(lv->is_static&&',
    ('hir_expr_tree', 42): 'if(type_kind(g->adt)==TY_ARRAY) return type_base(g->adt)&&hir_arr_val_ok(type_base(g->adt));',
    ('hir_expr_tree', 46): 'if(!hir_dot_chain_ok(n->l)) return 0;',
    ('hir_expr_tree', 47): 'else if(n->l->k!=N_VAR) return 0;',
    ('hir_expr_tree', 48): 'if(!lv->adt||(type_kind(lv->adt)!=TY_STRUCT&&type_kind(lv->adt)!=TY_UNION) ||(!lv->spilled&&!(lv->is_static&&l',
    ('hir_expr_tree', 51): 'i++) if(sd->fields[i].name&&!strcmp(sd->fields[i].name,n->s)) return sd->fields[i].type &&(hir_arr_val_ok(sd->',
    ('hir_expr_tree', 60): 'if(!rt||!hir_scalar_word(rt)||type_is_float_t(rt)) return 0;',
    ('hir_expr_tree', 62): 'if(n->k!=N_BIN||!n->s) return (n->k==N_COMPOUND&&hir_compound_val_ok(n)) ||(n->k==N_VAARG&&hir_vaarg_ok(n->cx?',
    ('hir_expr_tree', 63): 'if((!arith&&!cmp&&!logic&&!bit) ||((lf||rf)&&(!(arith||cmp)||(arith&&!strcmp(op, )) ||(lf&&!rf&&!(rt&&hir_int_',
    ('hir_expr_tree', 65): 'if(!nm||!num_fits_ll(nm)) return 0;',
    ('hir_incdec_lv_ok', 2): 'if(!v->g) return 0;',
    ('hir_incdec_lv_ok', 3): 'return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR ||type_kind(v->adt)==TY_PTR||hir_lint_t(v->adt))',
    ('hir_incdec_lv_ok', 4): 'if(v->is_vla||!v->adt) return 0;',
    ('hir_incdec_lv_ok', 5): 'return (type_kind(v->adt)==TY_INT||type_kind(v->adt)==TY_CHAR ||type_kind(v->adt)==TY_PTR||type_kind(v->adt)==',
    ('hir_incdec_lv_ok', 7): 'return (type_kind(g->adt)==TY_INT||type_kind(g->adt)==TY_PTR||hir_lint_t(g->adt)) && !type_is_volatile(g->adt)',
    ('hir_incdec_lv_ok', 8): 'if(!mt||!(type_kind(mt)==TY_INT||hir_lint_t(mt))||type_is_volatile(mt)) return 0;',
    ('hir_incdec_lv_ok', 10): 'if(lv->l->k!=N_VAR&&!(lv->l->k==N_MEMBER&&hir_dot_chain_ok(lv->l))) return 0;',
    ('hir_incdec_lv_ok', 14): 'return hir_incdec_mem_ok(lv);',
    ('hir_leaf_ok', 2): 'if(n->s&&!strcmp(n->s,TRV_FLT_MARK)) return ast_node_ty(n)&&type_is_float_t(ast_node_ty(n));',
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
    if cls == "NONBIN":                         # 复合字面量自成一类，其余非二元节点归 OTHER
        return ("COMPLIT" if s == "COMPLIT" else "OTHER"), s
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
static int hirp_rs[4096], hirp_re[4096], hirp_nr=-1, hirp_ptr=0, hirp_softv=-1;
static void hirp_reset(void){ hirp_nev=0; hirp_depth=0; hirp_pending=0; memset(hirp_rec,0,sizeof hirp_rec); }
/* 按类软放行（TRV_HIR_SOFT=1 + TRV_HIR_SOFT_SITES="站点id[.附记],…"；站点id = 函数号×100000+序号，附记 = 第三列的值，
 * 不写 = 任意）：判据自己的拒绝落在放行表里时，事件照记（深度列记成 −d−1）但返回成功，遍历越过它继续走；
 * 不在表里的拒绝照常返回 0。不开 TRV_HIR_SOFT 时返回值与事件都和原来一样。 */
static int hirp_soft(void){ if(hirp_softv<0) hirp_softv=getenv("TRV_HIR_SOFT")?1:0; return hirp_softv; }
static void hirp_relax_init(void){
    const char *e; char buf[16384], *t;
    if(hirp_nr>=0) return;
    hirp_nr=0; e=getenv("TRV_HIR_SOFT_SITES");
    if(!e||strlen(e)>=sizeof buf) return;
    strcpy(buf,e);
    for(t=strtok(buf,",");t&&hirp_nr<4096;t=strtok(NULL,",")){
        char *dot=strchr(t,'.');
        if(dot){ *dot=0; hirp_re[hirp_nr]=atoi(dot+1); } else hirp_re[hirp_nr]=(-2147483647-1);
        hirp_rs[hirp_nr++]=atoi(t);
    }
}
/* 值为 0 = 一次拒绝。刚有被调判据返回 0 时，本帧紧接着的 return 0 是传播（不是新理由）；
 * 否则是本实例自己的拒绝——每个实例只记第一笔（非穷尽判据记完即返回）。
 * has 非零时第三列记 EXTRA（类型 kind / 节点种类 / 标志位），否则记 INT_MIN。 */
static int hirp_x(int fnid, int ord, int extra, int has, int v){
    if(!v){
        if(hirp_pending) hirp_pending=0;
        else{
            if(hirp_depth<256 && !hirp_rec[hirp_depth]){
                hirp_rec[hirp_depth]=1;
                if(hirp_nev<100000){ hirp_ev[hirp_nev][0]=hirp_depth; hirp_ev[hirp_nev][1]=fnid*100000+ord; hirp_ev[hirp_nev][2]=has?extra:(-2147483647-1); hirp_nev++; }
            }
            /* 本实例自己的拒绝落在放行表里 → 事件照记（深度列取负作记号）后返回成功；指针判据（降低族）不放行 */
            if(hirp_soft()&&!hirp_ptr){
                int i, hit=0;
                hirp_relax_init();
                for(i=0;i<hirp_nr&&!hit;i++)
                    hit=hirp_rs[i]==fnid*100000+ord&&(hirp_re[i]==(-2147483647-1)||(has&&hirp_re[i]==extra));
                if(hit){
                    if(hirp_nev>0) hirp_ev[hirp_nev-1][0]=-hirp_ev[hirp_nev-1][0]-1;
                    return 1;
                }
            }
        }
    }
    return v;
}
static int hirp(int fnid, int ord, int v){ int r; hirp_ptr=0; r=hirp_x(fnid, ord, 0, 0, v); hirp_ptr=0; return r; }
static int hirp2(int fnid, int ord, int extra, int v){ return hirp_x(fnid, ord, extra, 1, v); }
static void *hirpp(int fnid, int ord, void *v){ hirp_ptr=1; hirp_x(fnid, ord, 0, 0, v?1:0); hirp_ptr=0; return v; }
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

HBASE_OLD = '''      int hbase = !hvmt
                  && CG.FUNC_RET_ADT
                  && (hir_scalar_word(CG.FUNC_RET_ADT)||type_kind(CG.FUNC_RET_ADT)==TY_VOID
                      ||hirl_is_rec(CG.FUNC_RET_ADT))
                  && !CG.FUNC_RET_BITW;
'''
HBASE_NEW = '''      int hb1 = !hvmt, hb2 = 1, hb3 = CG.FUNC_RET_ADT!=NULL, hb5 = !CG.FUNC_RET_BITW;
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
        if state == 1:          # 行注释到行尾结束（SPLIT-CC 模块文件首行有 // clang-format off）
            state = 0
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
    edits.append((T.index(a) + len(a) - 2, 0, "&&!hirp_soft()"))      # 不开 TRV_HIR_SOFT 时恒真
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
            # 落位的相对路径：依赖在源码根之下的按源码根算（变体自己的），否则按仓库算——变体树嵌在仓库 tmp/ 下时
            # 按入口所在目录算会带 ../、抄入目的地逃出 scratch（尖括号 include 由 unity_deps 跟到源码根里的转发头，
            # 源码根没有 cpp/c/port_host 才跟到仓库的；tests/test_script_paths.py 在写守卫下验这一段）
            p = os.path.normpath(p)
            for base in (os.path.normpath(src_root), ROOT):
                if p == base or p.startswith(base + os.sep):
                    rels.add(os.path.relpath(p, base).replace(os.sep, "/"))
                    break
            else:
                raise SystemExit("unity 依赖既不在源码根之下、也不在仓库之下：%s" % p)
    deps = []
    for r in sorted(rels):
        assert not r.startswith("../"), r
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
    return dst_root, [os.path.join(dst_root, "cpp", "c", "port_host"), os.path.join(dst_root, "cc")], key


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


def unity_text(entry, root):
    """把 entry 的引号 include 递归展开成一份单文件文本（SPLIT-CC 后 cc.c 的判据族在
    cc/lex、cc/cg 等模块里；探针插桩需要看到与 unity 编译相同的函数/锚顺序）。
    只展开 root 之下存在的本地文件；已展开过的文件保留原 include 行（头文件有 guard，
    重复包含由预处理器处理；模块只出现一次）。"""
    seen = set()
    base_dir = os.path.dirname(os.path.abspath(entry))

    def visit(path):
        if path in seen:
            return ""
        seen.add(path)
        with open(path, encoding="utf-8", errors="replace") as fp:
            lines = fp.readlines()
        out = []
        for line in lines:
            m = re.match(r'^([ \t]*#[ \t]*include[ \t]*)"([^"\n]+)"', line)
            if m:
                inc = m.group(2)
                q = os.path.normpath(os.path.join(os.path.dirname(path), inc))
                if not os.path.isfile(q):
                    q = os.path.normpath(os.path.join(root, "cc", inc))
                if os.path.isfile(q) and q.startswith(root + os.sep):
                    if q not in seen:
                        out.append(visit(q))
                        continue
                    rel = os.path.relpath(q, base_dir).replace(os.sep, "/")
                    out.append(m.group(1) + '"' + rel + '"\n')
                    continue
            out.append(line)
        return "".join(out)

    return visit(os.path.abspath(entry))


def build_pair(src_root):
    """同一份源码的两个构建（探针 / 参考），按内容指纹缓存在 scratch 下。
    → (探针编译器, 参考编译器, sidecar, 指纹)。src_root 下有 cc/cc.c；缺的依赖取仓库源码。"""
    src_root = os.path.abspath(src_root)
    dst_root, inc_dirs, deps_key = stage(src_root)
    text = unity_text(os.path.join(dst_root, "cc", "cc.c"), dst_root)
    probe_text, sidecar = make_probe(text)
    # 键覆盖 unity 依赖的全部内容（deps_key）——被包含的模块 / 头文件改了也要重建，不能只看 cc.c
    key = hashlib.sha256((deps_key + "\0" + probe_text + "\0" + RUNTIME).encode("utf-8")).hexdigest()[:16]
    pdir = os.path.join(SCRATCH, "build", key)
    os.makedirs(pdir, exist_ok=True)
    pf = os.path.join(dst_root, "cc", "cc_probe_%s.c" % key)   # 挨着依赖放：cc.c 用 "type.c" 这样的相对包含
    if not os.path.exists(pf):
        with open(pf, "w", encoding="utf-8") as fp:
            fp.write(probe_text)
    probe, ref = os.path.join(pdir, "trirv_cc_probe"), os.path.join(pdir, "trirv_cc_ref")
    if not (os.path.exists(probe) and os.path.exists(ref)):
        # 宿主构建必须带仓库自带的 <stdckdint.h> 入口（转发头 cpp/c/port_host）：没有这个入口时，自带该头的宿主工具链
        # （Apple clang 21）会被静默用上（2026-12-21 之前这里写错了目录，一直用的是 SDK 那份），没有该头的宿主则直接编不过
        got = resolved_includes(inc_dirs, pf, "stdckdint.h")
        want = os.path.realpath(os.path.join(inc_dirs[0], "stdckdint.h"))
        if got[:1] != [want]:
            raise SystemExit("探针构建包含的 <stdckdint.h> 不是仓库自带的入口 %s，而是 %s" % (
                os.path.relpath(want, ROOT), [os.path.relpath(x, ROOT) if x.startswith(ROOT) else x for x in got] or "（找不到）"))
    build(pf, probe, inc_dirs)
    build(os.path.join(dst_root, "cc", "cc.c"), ref, inc_dirs)
    return probe, ref, sidecar, key


def resolved_includes(inc_dirs, src, name):
    """用预处理器的 -H 看 src 实际包含了哪些叫 name 的头（去重、保序）。"""
    inc = []
    for d in inc_dirs:
        inc += ["-I", d]
    r = subprocess.run([HOSTCC, "-std=gnu11", "-H", "-E", "-o", os.devnull] + inc + [src],
                       cwd=ROOT, capture_output=True, text=True, timeout=600)
    if r.returncode:
        raise SystemExit("预处理失败（%s）：%s" % (os.path.basename(src), r.stderr[-2000:]))
    out = []
    for l in r.stderr.split("\n"):
        p = l.lstrip(". ").strip()
        if os.path.basename(p) == name:
            q = os.path.realpath(p if os.path.isabs(p) else os.path.join(ROOT, p))
            if q not in out:
                out.append(q)
    return out


def hir_env(mode, why, soft=None):
    env = {k: v for k, v in os.environ.items() if not k.startswith("TRV_HIR_EXPR")}
    env.pop("TRV_HIR_WHY", None)
    env.pop("TRV_HIR_SOFT", None)                 # 外层环境里的软放行设置不得漏进普通扫掠
    env.pop("TRV_HIR_SOFT_SITES", None)
    env.update(TRV_HIR_EXPR=str(mode), TRV_HIR_EXPR_STATS="1")
    if why:
        env["TRV_HIR_WHY"] = "1"
    if soft is not None:
        env["TRV_HIR_SOFT"] = "1"
        env["TRV_HIR_SOFT_SITES"] = ",".join("%d" % sid + ("" if ex is None else ".%d" % ex) for sid, ex in soft)
    return env


def stats(stderr):
    """TRV_HIR_EXPR_STATS=1 的裁决行 → {函数名: 1 走了 IR / 0 回退}。"""
    return {a: int(b) for a, b in re.findall(r"^HIRFN (\S+) ([01])$", stderr, re.M)}


def run_cc(cc, args, mode=1, why=False, timeout=900, soft=None):
    return subprocess.run([cc] + args, cwd=ROOT, capture_output=True, text=True,
                          env=hir_env(mode, why, soft), timeout=timeout)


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


def survey(probe, ref, sidecar, key, files=None, soft=None):
    """探针过扫掠面：逐函数记录 IR 与否、闸门位、拒绝点序列；自检①（与参考编译器的裁决逐函数比对）。
    files=None 用 sweep_sets()；否则 files = [(组, 源文件绝对路径, 包含路径)]。
    两轨对象落 <scratch>/obj-<指纹>/，供按函数切块比较。
    soft≠None 是按类软放行的一轮：只跑软放行的探针（判据照跑、函数不进 IR 路径），不比裁决、不出两轨对象。"""
    obj = os.path.join(SCRATCH, "obj-" + key)
    os.makedirs(obj, exist_ok=True)
    sets = sweep_sets() if files is None else files
    recs, mismatch, skipped = [], [], []
    for group, srcs, inc in sets:
        for src in srcs:
            rs = os.path.relpath(src, ROOT)
            tag = "%s_%s" % (group.replace("/", "_").replace("*", "x"), os.path.basename(src)[:-2])
            if soft is not None:
                r = run_cc(probe, inc + [rs, os.path.relpath(os.path.join(obj, tag + "_s.trvo"), ROOT)], why=True, soft=soft)
                if r.returncode != 0:
                    skipped.append(rs)
                    continue
                fn = stats(r.stderr or "")
                why = [l for l in (r.stderr or "").split("\n") if l.startswith("HIRWHY ")]
            else:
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
    return dict(sidecar=sidecar, key=key, mismatch=mismatch, skipped=skipped, recs=recs,
                face="full" if files is None else "partial")


# 不挡路的拒绝点：hir_self_update_ok 的 return 0 是「快路径不适用」的回答——它唯一的调用点接住之后改走一般表达式判据：
#   hir_assign_stmt_ok：if(hir_expr_mentions(as->r,as->l->s)&&!hir_self_update_ok(as->r,as->l->s)){ if(!hir_expr_tree(as->r)) return 0; }
# 序号在该函数体内数，受自检 ② 的锚原文约束。这张表是否还成立由数据核（见 selfcheck ⑤ 与 tests/hir_survey_tool.py）：
# 判据函数里新增一条「先试快路径、不通再走一般路径」的 return，要登记进来；哪个调用点改成直接 return 0，要把它挪出去。
NONBLOCKING = {("hir_self_update_ok", 5), ("hir_self_update_ok", 10)}


def seen_in_ir(recs):
    """在走 IR 路径的函数里出现过的拒绝点（记到了它、函数照样走 IR）→ {(函数, 序号)}。"""
    out = set()
    for x in recs:
        if x["ir"]:
            out |= set((e[1], e[2]) for e in x["ev"])
    return out


def attach(data):
    """给每条记录补 sites（函数, 序号, 附记）与 cats（形态类, 细分）；登记为不挡路的拒绝点（NONBLOCKING）不计入 cats。"""
    noise = set(NONBLOCKING)
    data["noise"] = sorted(noise)
    for x in data["recs"]:
        x["sites"] = [(e[1], e[2], (e[3] if len(e) > 3 else None)) for e in x["ev"]]
        x["cats"] = [classify(f, o, ex) for f, o, ex in x["sites"] if (f, o) not in noise]
    return data


def selfcheck(data, anchors=True):
    """五项自检 → 问题清单（空 = 通过）。① 裁决一致 ② 拒绝点全部登记且锚原文相符 ③ 降低族拒绝为 0
    ④ 每个有事件的回退函数都还有真实卡点（不挡路的剔除没有剔过头）
    ⑤ 出现在走 IR 路径函数里的拒绝点都登记为不挡路；全表扫掠时登记了的也都真的出现过（按数据核 NONBLOCKING）。
    anchors=False 跳过 ②（what-if 变体删了 return、序号漂移时用；这时变体的分类结果不可信，只看翻转与字节）。"""
    problems = []
    for f in data["mismatch"]:
        problems.append("① 探针与参考编译器的裁决不一致：%s" % f)
    if not data["recs"]:
        problems.append("① 扫掠面为空（模式 0 一个文件都编不了？）")
    side = data["sidecar"]
    by = {v["name"]: v for v in side.values()}
    if anchors:                                     # ② 只对当前源码要求；③④⑤ 对任何源码都必须过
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
            elif anchors and (f, o) not in SITE:
                stmt = by[f]["returns"][o - 1]["stmt"] if f in by and o <= len(by[f]["returns"]) else "?"
                problems.append("② 未登记的拒绝点：%s#%d（语句 %s）" % (f, o, stmt))
    # ④ 回退函数必须还有真实卡点：有事件、形态类却为空 = 不挡路的剔除把挡路的拒绝也剔掉了
    for x in data["recs"]:
        if not x["ir"] and x["sites"] and not x["cats"]:
            problems.append("④ 回退函数没有真实卡点（有事件、却全被判成不挡路）：%s:%s" % (x["file"], x["fn"]))
    # ⑤ 不挡路的登记表按数据核：记到了某个拒绝点、函数照样走 IR ⟹ 它不挡路，必须登记；全表扫掠时登记了的必须出现过
    seen = seen_in_ir(data["recs"])
    for f, o in sorted(seen - set(NONBLOCKING)):
        problems.append("⑤ 不挡路的拒绝点没登记：%s#%d（出现在走 IR 路径的函数里；登记进 NONBLOCKING 之前先核实它的调用点）" % (f, o))
    if data.get("face") == "full":
        for f, o in sorted(set(NONBLOCKING) - seen):
            problems.append("⑤ 登记为不挡路、却没在走 IR 路径的函数里出现过：%s#%d（它变成挡路了？）" % (f, o))
    return problems


# W2.2 各片的软放行规格（--relax 用）：站点 = 函数#序号[.附记]，附记 = EXTRA 记到的类型 kind / 节点种类，不写 = 任意。
# 序号在该函数体内数，受自检 ② 的锚原文约束（判据函数的 return 增删 → 锚原文不符 → 不得下结论）。
# 来源：S5 只读诊断（回退阻塞盘点 §十二 3、4）。分片的定义随计划调整，改这里。
RELAX_SLICES = collections.OrderedDict([
    # &arr[i] 取地址。标量元素与结构体元素是同一条：放行它之后元素类型不再检查（hir_expr_tree#35.19 在诊断的各轮里都没被触发）
    ("S5", ["hir_expr_tree#31.7"]),
    ("S6", ["hir_assign_stmt_ok#5.7", "hir_expr_tree#47.7"]),             # 成员基址是下标元素 arr[i].f
    ("S7", ["hir_expr_tree#63"]),                                          # 位运算与移位
    ("S8", ["hir_call_fast_ok#16.17", "hir_expr_tree#14.17", "hir_expr_tree#33.17", "hir_expr_tree#35.17",
            "hir_expr_tree#51.17"]),                                       # 数组型成员 / 二维下标（#39/#42 两个数组基址站点 EXTRA 没记类型，真变体实测 +93）
    ("ARRINIT", ["hir_decl_stmt_ok#17.17"]),                                # 局部数组初始化（ARRDECL）：用户裁决后置，不属于 S8 落地范围
    ("S9", ["hir_assign_stmt_ok#8", "hir_assign_stmt_ok#18", "hir_assign_stmt_ok#23", "hir_compound_val_ok#7"]),  # 值位置复合赋值
    ("S10", ["hir_call_fast_ok#7", "hir_call_fast_ok#8", "hir_call_fast_ok#18.2"]),  # 调用杂项（不含无原型被调方 = UNKNOWN）
])


def relax_spec(spec, sidecar):
    """放行表规格 → [(站点id, 附记或 None)]。规格 = 逗号并列的分片名（RELAX_SLICES）或「函数#序号[.附记]」。
    站点必须是登记过的拒绝点（没登记的先登记再放行），且在源码里找得到。"""
    by = {v["name"]: (int(k), v) for k, v in sidecar.items()}
    out = []
    for tok in [t.strip() for t in spec.split(",") if t.strip()]:
        for one in RELAX_SLICES.get(tok, [tok]):
            m = re.match(r"^([A-Za-z_]\w*)#(\d+)(?:\.(-?\d+))?$", one)
            if not m:
                raise SystemExit("放行表规格读不了：%r（应为 分片名 或 函数#序号[.附记]）" % one)
            fn, order = m.group(1), int(m.group(2))
            extra = int(m.group(3)) if m.group(3) is not None else None
            if (fn, order) not in SITE:
                raise SystemExit("放行表里的拒绝点没登记：%s#%d（先登记进 SITE 再放行）" % (fn, order))
            if fn not in by or order > len(by[fn][1]["returns"]):
                raise SystemExit("放行表里的拒绝点在源码里找不到：%s#%d" % (fn, order))
            out.append((by[fn][0] * 100000 + order, extra))
    if not out:
        raise SystemExit("放行表是空的")
    return out


def relax_report(base, cur, title, soft):
    """按类软放行一轮的读数。cur = 软放行扫掠的采集（放行表里的拒绝点记完事件后返回成功，深度列记成 −d−1；
    函数一律按旧路径发）；base = 同一份源码的首阻塞采集；soft = 这一轮的放行表。
    回退函数里不再有真实拒绝（未放行、且不是不挡路的）的，就是这几类全放行之后会在准入层整体翻过去的函数——
    上限口径。→ (会翻过去的记录, 仍卡的记录)"""
    noise = set(base["noise"])
    fb = [x for x in base["recs"] if not x["ir"] and x["sites"]]
    rm = {(x["file"], x["fn"]): x for x in cur["recs"]}
    flip, still, rest, hit, miss = [], [], collections.Counter(), collections.Counter(), []
    for x in fb:
        y = rm.get((x["file"], x["fn"]))
        if y is None:
            miss.append(x["file"] + ":" + x["fn"])
            continue
        real = [(e[1], e[2], e[3] if len(e) > 3 else None) for e in y["ev"] if e[0] >= 0 and (e[1], e[2]) not in noise]
        rel = [e for e in y["ev"] if e[0] < 0]
        for e in rel:
            hit[(e[1], e[2])] += 1
        if not real and rel:
            flip.append(x)
        else:
            still.append(x)
            for c in sorted(set(classify(f, o, ex)[0] for f, o, ex in real)):
                rest[c] += 1
    ir = sum(x["ir"] for x in base["recs"])
    tot = len(base["recs"])
    names = {v["name"]: int(k) for k, v in base["sidecar"].items()}
    tok = ["%s#%d%s" % (fn, sid % 100000, "" if ex is None else ".%d" % ex)
           for sid, ex in soft for fn, k in names.items() if k * 100000 <= sid < (k + 1) * 100000 and k * 100000 + sid % 100000 == sid]
    print("\n== 按类软放行（准入层上限）：%s ==" % title)
    print("   放行表 %d 条：%s" % (len(soft), " ".join(tok)))
    idle = [t for t in tok if all(hit.get((t.split("#")[0], int(t.split("#")[1].split(".")[0])), 0) == 0 for _ in [0])]
    print("   真的放行过事件的站点 %d 个；没触发的：%s" % (len(hit), " ".join(idle) if idle else "无"))
    g = collections.Counter(x["group"] for x in flip)
    print("   准入层会翻过去 +%d（IR 路径 %d → %d = %.1f%%）；按组 %s" % (
        len(flip), ir, ir + len(flip), 100.0 * (ir + len(flip)) / max(tot, 1), "，".join("%s %d" % kv for kv in g.most_common())))
    cc = sum(1 for x in flip if x["file"] == "cc/cc.c")
    print("   仍卡 %d + 闸门 %d（基线记录缺失 %d）；会翻的里 cc/cc.c %d 个" % (
        len(still), sum(1 for x in base["recs"] if not x["ir"] and not x["sites"]), len(miss), cc))
    print("   仍卡的按剩余卡点：" + "，".join("%s %d" % kv for kv in rest.most_common()))
    return flip, still


# ---- ④ 分析 --------------------------------------------------------------------------------------
def table(recs, title):
    """形态类 × 四组：含该类的回退函数数、只卡它的函数数、首阻塞函数数。"""
    fb = [x for x in recs if not x["ir"]]
    print("\n== %s ==" % title)
    print("函数 %d，IR 路径 %d，回退 %d" % (len(recs), len(recs) - len(fb), len(fb)))
    noise = set(NONBLOCKING)
    if noise:
        print("   不计入的不挡路拒绝点（登记表 NONBLOCKING）：" + "，".join(
            "%s#%d（回退函数里出现 %d 个）" % (f, o, sum(1 for x in fb if any(sf == f and so == o for sf, so, _ in x["sites"])))
            for f, o in sorted(noise)))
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
        print("%3d / %3d   %-20s#%-3d %-44s %s%s" % (first[(f, o)], n, f, o, dist[:44], stmt[:60],
                                                   "   ← 不挡路，不计入" if (f, o) in NONBLOCKING else ""))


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
    ap.add_argument("--relax", default=None, metavar="规格[|规格…]",
                    help="按类软放行的逐轮 what-if（准入层上限）：一轮一个规格、一次扫掠，「|」分隔多轮。规格 = 逗号并列的"
                         "分片名（%s）或 函数#序号[.附记]。基线 = --base 给的采集，没给就用本次的采集" % " / ".join(RELAX_SLICES))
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
    if a.relax:
        base = load(a.base) if a.base is not None else data
        for spec in [t.strip() for t in a.relax.split("|") if t.strip()]:
            soft = relax_spec(spec, sidecar)
            relax_report(base, attach(survey(probe, ref, sidecar, key, soft=soft)), spec, soft)
    return 0


if __name__ == "__main__":
    sys.exit(main())
