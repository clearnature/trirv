#!/usr/bin/env python3
"""_sema_dump.py —— 0.1.6 P0：Python 侧 sema 注记 TSV 投影。
与 cpp/c/cpp_sema_dump.c 逐行同格式（P1 前禁用 _mat_* 物化阶段）。
用法：python3 tests/_sema_dump.py file.cpp  （成功=stdout dump，退出 0）"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "cpp", "src"))

from cpp_parser import (parse, Num, StrLit, Id, This, Member, MethodCall,  # noqa: E402
                        FreeCall, New, NamedCast, Bin, Un, Assign, VarDecl,
                        CtorStmt, CopyInit, ExprStmt, Return, If, While, For,
                        BlockStmt, Throw, Try, DeleteStmt, ParseError,
                        Cond, IncDec, Switch, CaseArm, Break, Continue)
from cpp_sema import Sema, SemaError  # noqa: E402

KIND = {
    "Num": 0, "StrLit": 1, "Id": 2, "This": 3, "Member": 4, "MethodCall": 5,
    "FreeCall": 6, "New": 7, "DeleteStmt": 8, "CopyInit": 9, "NamedCast": 10,
    "Throw": 11, "Try": 12, "Bin": 13, "Un": 14, "Assign": 15,
    "VarDecl": 16, "CtorStmt": 17, "ExprStmt": 18, "BlockStmt": 19,
    "Return": 20, "If": 21, "While": 22, "For": 23,
    # 2026-12-05 第一档（cpp_ast.h NKind 追加段）
    "Cond": 37, "IncDec": 38, "Switch": 39, "CaseArm": 40,
    "Break": 41, "Continue": 42,
}


def ty_s(t):
    if t is None:
        return "-"
    pre = "k" if getattr(t, "is_const", False) else ""
    k = t.kind
    if k == "int":
        return pre + "i"
    if k == "char":
        return pre + "c"
    if k == "bool":
        return pre + "b"
    if k == "void":
        return pre + "v"
    if k == "class":
        return f"{pre}C({t.name})"
    if k == "ref":
        return f"{pre}R({ty_s(t.pointee)})"
    if k == "ptr":
        return f"{pre}P({ty_s(t.pointee)})"
    return "?"


RK = {None: "n", "var": "v", "member": "m", "static": "s", "class": "c"}
BD = {None: "n", "ref": "R", "addr": "A", "deref": "D", "value": "V",
      "mat": "M"}
DC = {None: 0, "up": 1, "down": 2}
TI = {None: 0, "static": 1, "dyn": 2}


def g(e, name, default=None):
    return getattr(e, name, default)


def dump_expr(e, d):
    ind = "  " * d
    if e is None:
        print(f"{ind}E nil")
        return
    print(f"{ind}E e{KIND[type(e).__name__]} ty={ty_s(g(e, 'ty'))} "
          f"lv={1 if g(e, 'lval', False) else 0} "
          f"rk={RK.get(g(e, 'ref_kind'), 'n')} own={g(e, 'owner') or '-'} "
          f"bd={BD.get(g(e, 'bind'), 'n')} "
          f"sg={(getattr(g(e, 'sig'), 'name', None)) or '-'} "
          f"sgo={g(e, 'sig_owner') or '-'} rb={g(e, 'recv_base') or 0} "
          f"ub={g(e, 'up_base') or 0} dc={DC.get(g(e, 'dc_kind'), 0)} "
          f"cn={g(e, 'cname') or '-'} "
          f"ti={TI.get(g(e, 'ti_kind'), 0)}:{g(e, 'ti_class') or '-'} "
          f"call={1 if g(e, 'call') is not None else 0}")
    if isinstance(e, Bin):
        print(f"{ind}  BIN {e.op}")
        dump_expr(e.l, d + 1)
        dump_expr(e.r, d + 1)
    elif isinstance(e, Un):
        print(f"{ind}  UN {e.op}")
        dump_expr(e.e, d + 1)
    elif isinstance(e, Assign):
        if e.op is not None:
            print(f"{ind}  ASG {e.op}=")       # 复合赋值（与 C dump 同格式）
        dump_expr(e.lhs, d + 1)
        dump_expr(e.rhs, d + 1)
    elif isinstance(e, Cond):
        print(f"{ind}  COND")
        dump_expr(e.cond, d + 1)
        dump_expr(e.then, d + 1)
        dump_expr(e.els, d + 1)
    elif isinstance(e, IncDec):
        print(f"{ind}  INCDEC {e.op} post={1 if e.postfix else 0}")
        dump_expr(e.e, d + 1)
    elif isinstance(e, Member):
        print(f"{ind}  MEM {e.name} arrow={1 if e.arrow else 0}")
        dump_expr(e.obj, d + 1)
    elif isinstance(e, MethodCall):
        print(f"{ind}  MC {e.name} n={len(e.args)}")
        dump_expr(e.obj, d + 1)
        for a in e.args:
            dump_expr(a, d + 1)
    elif isinstance(e, FreeCall):
        print(f"{ind}  FC {e.name} n={len(e.args)} "
              f"targs={-1 if g(e, 'targs') is None else len(e.targs)}")
        for a in e.args:
            dump_expr(a, d + 1)
    elif isinstance(e, New):
        print(f"{ind}  NEW {e.cls} n={len(e.args)}")
        for a in e.args:
            dump_expr(a, d + 1)
    elif isinstance(e, NamedCast):
        print(f"{ind}  CAST {e.kind} to={ty_s(e.ty)}")
        dump_expr(e.expr, d + 1)
    elif isinstance(e, Num):
        print(f"{ind}  NUM {e.v}")
    elif isinstance(e, StrLit):
        print(f"{ind}  STR {e.v}")
    elif isinstance(e, Id):
        print(f"{ind}  ID {e.name}")
    elif isinstance(e, This):
        print(f"{ind}  THIS")


def dump_chain(ss, d):
    for s in ss or []:
        dump_stmt(s, d)


def dump_stmt(s, d):
    ind = "  " * d
    for (tn, ee) in (getattr(s, "hoists", None) or []):
        print(f"{ind}H {tn} k={KIND[type(ee).__name__]}")
    print(f"{ind}S k={KIND[type(s).__name__]} ty={ty_s(g(s, 'ty'))}", end="")
    if isinstance(s, VarDecl):
        print(f" name={s.name}")
        dump_expr(s.init, d + 1)
    elif isinstance(s, CtorStmt):
        sg = getattr(s, "sig", None)
        print(f" cls={s.cls} var={s.var} sg={1 if sg is not None else 0}")
        for a in s.args:
            dump_expr(a, d + 1)
    elif isinstance(s, CopyInit):
        print(f" cls={s.cls} var={s.var} uc={1 if s.user_copy else 0} "
              f"conv={1 if getattr(s, 'conv', None) is not None else 0}")
        dump_expr(s.init, d + 1)
    elif isinstance(s, ExprStmt):
        print()
        dump_expr(s.expr, d + 1)
    elif isinstance(s, Return):
        print()
        dump_expr(s.expr, d + 1)
    elif isinstance(s, If):
        print()
        dump_expr(s.cond, d + 1)
        dump_stmt(s.then, d + 1)
        if s.els is not None:
            dump_stmt(s.els, d + 1)
    elif isinstance(s, While):
        print()
        dump_expr(s.cond, d + 1)
        dump_stmt(s.body, d + 1)
    elif isinstance(s, For):
        print()
        if s.init is not None:
            dump_stmt(s.init, d + 1)
        if s.cond is not None:
            dump_expr(s.cond, d + 1)
        if s.step is not None:
            dump_expr(s.step, d + 1)
        if s.body is not None:
            dump_stmt(s.body, d + 1)
    elif isinstance(s, Switch):
        print()
        dump_expr(s.expr, d + 1)
        for arm in s.arms:
            print(f"{ind}  ARM lb={'case' if arm.label is not None else '-'}")
            dump_chain(arm.stmts, d + 2)
    elif isinstance(s, (Break, Continue)):
        print()
    elif isinstance(s, BlockStmt):
        print()
        dump_chain(s.stmts, d + 1)
    elif isinstance(s, Throw):
        print(f" thr={getattr(s, 'throw_cls', None) or '-'}")
        if s.expr is not None:
            dump_expr(s.expr, d + 1)
    elif isinstance(s, Try):
        print()
        dump_chain(s.try_body, d + 1)
        for (cty, cvar, cbody) in s.catches:
            print(f"{ind}  ARM ty={ty_s(cty)} var={cvar or '-'}")
            dump_chain(cbody, d + 2)
    elif isinstance(s, DeleteStmt):
        print(f" dtor={getattr(s, 'dtor_key', None) or '-'} "
              f"opdel={1 if getattr(s, 'op_delete', None) else '-'}")
        dump_expr(s.expr, d + 1)
    else:
        print()


def flags_of(d):
    acc = {"public": 0, "private": 1, "protected": 2}.get(
        getattr(d, "access", "public"), 0)
    f = acc
    if getattr(d, "is_const", False):
        f |= 4
    if getattr(d, "is_static", False):
        f |= 8
    if getattr(d, "is_virtual", False):
        f |= 16
    if getattr(d, "is_pure", False):
        f |= 32
    if getattr(d, "is_explicit", False):
        f |= 64
    return f


def params_s(d):
    ps = d.params
    dfls = getattr(d, "defaults", None)
    out = []
    for i, (pty, pn) in enumerate(ps):
        dfl = 0
        if dfls is not None and i < len(dfls) and dfls[i] is not None:
            dfl = 1
        out.append(f"{ty_s(pty)}:{pn}:{dfl}")
    return ";".join(out) if out else "-"


def dump(classes, funcs, gdecls, sdefs, tdecls, main):
    sema = Sema()
    sema.check(classes, funcs, gdecls, sdefs, tdecls, main)
    print(f"TU classes={len(sema.classes)} funcs={len(sema.funcs_list)}")
    for cd in classes:
        if getattr(cd, "forward", False):
            continue
        info = sema.classes.get(cd.key)
        if info is None:
            continue
        bases = getattr(cd, "bases_keys", None) or []
        print(f"C key={info.key} base={getattr(info, 'base', None) or '-'} "
              f"bases={','.join(bases) if bases else '-'} "
              f"vs={','.join(info.vslots) if info.vslots else '-'} "
              f"dtor={1 if info.dtor else 0} opnew={1 if info.has_op_new else 0} "
              f"opdel={1 if info.has_op_delete else 0}")
        for c in cd.ctors:
            inits = ";".join(t for (t, _a) in c.inits) if c.inits else "-"
            print(f"CT cls={info.key} params={params_s(c)} inits={inits} "
                  f"fn_dtors={len(getattr(c, 'fn_dtors', []) or [])}")
            dump_chain(c.body, 1)
        for m in cd.methods:
            print(f"M cls={info.key} name={m.name} f1={flags_of(m)} "
                  f"ret={ty_s(m.ret)} params={params_s(m)} "
                  f"fn_dtors={len(getattr(m, 'fn_dtors', []) or [])}")
            dump_chain(m.body, 1)
        for dt in getattr(cd, "dtors", [])[:1]:
            print(f"D cls={info.key}")
            dump_chain(dt.body, 1)
    for f in sema.funcs_list:
        print(f"F name={f.name} ns={getattr(f, 'ns', None) or '-'} "
              f"ret={ty_s(f.ret)} params={params_s(f)} "
              f"fn_dtors={len(getattr(f, 'fn_dtors', []) or [])}")
        dump_chain(f.body, 1)
    print(f"MAIN dtors={len(getattr(sema, 'main_dtors', []) or [])}")
    dump_chain(main, 1)


def main_cli(argv):
    if len(argv) < 2:
        print("usage: _sema_dump.py file.cpp", file=sys.stderr)
        return 2
    src = open(argv[1]).read()
    try:
        classes, funcs, gdecls, sdefs, tdecls, mb = parse(src)
        dump(classes, funcs, gdecls, sdefs, tdecls, mb)
    except ParseError as e:
        print(f"PARSE {e}", file=sys.stderr)
        return 2
    except SemaError as e:
        print(f"SEM {e}", file=sys.stderr)
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main_cli(sys.argv))
