#!/usr/bin/env python3
"""W2.4-①b：AST 类型预标注锁（HIR 前端准入/降低族不再调 expr_type_adt）。

W2.4-①b 迁移：gen_func 在 IR 路径选择前、CG.TY_ANNOT=1 窗口内调用 ast_annot_stmt
（块/switch/for 作用域与 gen_stmt/collect_decls 同律），把每个表达式节点的权威类型
写入既有 Node.ty；HIR 准入/降低族改为只读 ast_node_ty。HIR 发射器族另有
hir_backend_purity_lock 保持 0 expr_type_adt/0 AST Node*。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def strip_comments(t):
    t = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), t, flags=re.S)
    return re.sub(r"//[^\n]*", "", t)


def fn_body(text, sig):
    i = text.find(sig)
    if i < 0:
        return ""
    j = text.find("{", i)
    d = 0
    for k in range(j, len(text)):
        if text[k] == "{": d += 1
        elif text[k] == "}":
            d -= 1
            if d == 0: return text[i:k + 1]
    return ""


def source_problems(text):
    code = strip_comments(text)
    bad = []
    # HIR family functions: all hir_/hr_/hirl_ definitions after the HIR boundary
    names = ("hir_", "hr_", "hirl_")
    # scan function definition headers and count expr_type_adt calls inside each
    for m in re.finditer(r"^(?:static\s+)?(?:const\s+)?[A-Za-z_][\w \*]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{",
                         code, re.M):
        name = m.group(1)
        if not name.startswith(names):
            continue
        body = fn_body(code, m.group(0))
        if "expr_type_adt(" in body:
            bad.append("HIR 族 %s 仍调用 expr_type_adt" % name)
    if "static void ast_annot_stmt(Node *n, int scope);" not in code:
        bad.append("缺 ast_annot_stmt 预标注入口")
    if "static Type *ast_node_ty(Node *n){" not in code:
        bad.append("缺 ast_node_ty HIR 只读类型入口")
    if "if(hbase&&f->fx->fbody) ast_annot_stmt(f->fx->fbody,CG.CUR_SCOPE);" not in code:
        bad.append("gen_func 未在 HIR 准入前调用 ast_annot_stmt")
    ann = fn_body(code, "static void ast_annot_expr(Node *n, int scope){")
    if not ann or "n->ty=" in ann.replace(" ", "").replace("\n", ""):
        bad.append("ast_annot_expr 不得直接写 n->ty（缓存单写点仍是 expr_type_adt）")
    # annotation call must precede hir_tree_ok in gen_func
    gi = code.find("if(hbase&&f->fx->fbody) ast_annot_stmt(f->fx->fbody,CG.CUR_SCOPE);")
    hi = code.find("if(hbase&&hir_tree_ok(f->fx->fbody,0))", gi if gi >= 0 else 0)
    if gi >= 0 and hi < 0:
        bad.append("找不到 hir_tree_ok 调用点")
    if gi >= 0 and hi >= 0 and gi > hi:
        bad.append("ast_annot_stmt 必须在 hir_tree_ok 之前")
    return bad


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:300]) if not cond else ""))

    text = _ccsrc.read_unity(CC_SRC)
    probs = source_problems(text)
    check("A 源码锁：HIR 准入/降低族 0 expr_type_adt；ast_annot_stmt 在 hir_tree_ok 前", not probs, probs)

    cc = build_host_cc()
    d = _bootstrap.run_dir()
    src = os.path.join(d, "annot.c")
    with open(src, "w") as fp:
        fp.write("struct P{int x;int y;};\n"
                 "int q[3]={2,4,8};\n"
                 "int f(int n){ struct P p={3,5}; int a[3]={n, n+1, n+2};\n"
                 "  int s=0; for(int i=0;i<3;i++){ int n=i+1; s += a[i] + p.x + n; }\n"
                 "  return (n>0 ? q[2] + p.y : -1) + s; }\n"
                 "int main(void){ int i=0, j=0, s=0;\n"
                 "  for(i=0, j=1; i<3; i++, j++){ s += j; }\n"
                 "  return f(2) == 42 && s == 6 ? 0 : 1; }\n")
    a = os.path.join(d, "annot_hir.trvo")
    b = os.path.join(d, "annot_old.trvo")
    env1 = dict(os.environ); env1.pop("TRV_HIR_EXPR", None)
    env0 = dict(os.environ); env0["TRV_HIR_EXPR"] = "0"
    r1 = subprocess.run([cc, src, a], cwd=ROOT, env=env1, capture_output=True, text=True)
    r0 = subprocess.run([cc, src, b], cwd=ROOT, env=env0, capture_output=True, text=True)
    check("B 样例默认 HIR 编译 rc=0", r1.returncode == 0, (r1.stdout + r1.stderr)[-300:])
    check("B 样例旧路径编译 rc=0", r0.returncode == 0, (r0.stdout + r0.stderr)[-300:])
    if os.path.exists(a) and os.path.exists(b):
        check("B HIR 与旧路径产物逐字节相同（作用域/块遮蔽/成员/数组/三目）",
              open(a, "rb").read() == open(b, "rb").read())

    if "--red" in sys.argv:
        mut = text.replace("static int hir_expr_tree(Node *n){",
                           "static int hir_expr_tree(Node *n){ (void)expr_type_adt(0);")
        hit = any("expr_type_adt" in x for x in source_problems(mut))
        check("C 红自证：HIR 准入注入 expr_type_adt 必被报出", hit)
        mut2 = text.replace("if(hbase&&f->fx->fbody) ast_annot_stmt(f->fx->fbody,CG.CUR_SCOPE);",
                            "if(hbase&&f->fx->fbody) { }")
        hit2 = any("未在 HIR 准入前调用" in x for x in source_problems(mut2))
        check("C 红自证：删 ast_annot_stmt 调用必被报出", hit2)

    print("HIR_TYPE_ANNOT_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
