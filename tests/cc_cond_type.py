#!/usr/bin/env python3
"""DEF-COND-TYPE-01：条件表达式（三目）的结果类型必须是两臂的常用算术转换，不能恒为 int。

C23 6.5.15：条件表达式的结果类型由两臂做常用算术转换（或同为兼容指针类型）。
trirv_cc 的 expr_type_calc 没有 N_IF 分支，三目恒报 int：双浮点臂
`_Generic(c ? x : y, double:1, int:2)` 读到 2；运行期 `double g = c ? a : b;`
的初始化路径把 TF45 raw 当整数做 f2i，值被改坏（`if` 条件与直接打印不走该转换，故不暴露）。

段：
  G  _Generic 关联类型：双浮点 / 混合整浮 / long long / unsigned / 指针 / char 提升
  V  运行期值：算术上下文的逐 tryte 恒等（V3，基线真红）；声明初始化、赋值、返回
    上下文在既有 rsafe 白名单下本就闭环，作为回归保留；int、结构体三目回归
  R  --red 变异自证：把 N_IF 分支退回 int，G1 与 V3 必须变红

期望值不取自被测实现：_Generic 与值恒等由 C 语义与宿主 clang 独立给出。
用法：python3 tests/cc_cond_type.py [--red]
环境变量 TRV_CONDTYPE_CC / TRV_CONDTYPE_CC_SRC 可指定被测二进制 / 源码。
"""
import hashlib
import os
import shutil
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, unity_deps

ROOT = _bootstrap._R
CC_SRC = os.environ.get("TRV_CONDTYPE_CC_SRC") or os.path.join(ROOT, "cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
ANCHOR = "case N_IF: {  /* DEF-COND-TYPE-01"

# (名称, 源码, 期望退出码)。c=1 取 then 臂。
CASES = [
    ("G1 双浮点臂 _Generic 关联 double",
     "int main(void){ int c=1; double x=3, y=4;\n"
     "  int v = _Generic(c ? x : y, double: 1, int: 2, default: 3); return v; }", 1),
    ("G2 混合整浮臂 _Generic 关联 double",
     "int main(void){ int c=1;\n"
     "  return _Generic(c ? 1 : 2.5, double: 1, int: 2, default: 3); }", 1),
    ("G3 long long 两臂",
     "int main(void){ int c=1;\n"
     "  return _Generic(c ? 1LL : 2LL, long long: 1, int: 2, default: 3); }", 1),
    ("G4 unsigned 与 int 混合",
     "int main(void){ int c=1;\n"
     "  return _Generic(c ? 1 : 2u, unsigned: 1, int: 2, default: 3); }", 1),
    ("G5 指针两臂",
     "int main(void){ int c=1, i=7, j=8;\n"
     "  return _Generic(c ? &i : &j, int *: 1, default: 2); }", 1),
    ("G6 char 两臂提升为 int",
     "int main(void){ int c=1;\n"
     "  return _Generic(c ? (char)1 : (char)2, int: 1, char: 2, default: 3); }", 1),
    ("V1 声明初始化 double g = c ? a : b（逐 tryte 等于 a）",
     "int main(void){ int c=1; double a, b, g; long long ra=424242424242424242LL, rb=171717171717171717LL;\n"
     "  *(long long *)&a=ra; *(long long *)&b=rb; g = c ? a : b;\n"
     "  long long rg=*(long long *)&g; return rg==ra ? 0 : 1; }", 0),
    ("V2 赋值语句 double s; s = c ? a : b（逐 tryte 等于 a）",
     "int main(void){ int c=1; double a, b, s; long long ra=313131313131313131LL, rb=202020202020202020LL;\n"
     "  *(long long *)&a=ra; *(long long *)&b=rb; s = c ? a : b;\n"
     "  return *(long long *)&s==ra ? 0 : 2; }", 0),
    ("V3 算术上下文 (c ? a : b) + 1.0（逐 tryte 等于 a+1.0）",
     "int main(void){ int c=1; double a, b, s, e; long long ra=151515151515151515LL, rb=606060606060606060LL;\n"
     "  *(long long *)&a=ra; *(long long *)&b=rb; e = a + 1.0; s = (c ? a : b) + 1.0;\n"
     "  return *(long long *)&s==*(long long *)&e ? 0 : 3; }", 0),
    ("V4 返回 double 的函数 return c ? a : b（逐 tryte 等于 a）",
     "double f(int c){ double a, b; long long ra=111111111111111111LL, rb=222222222222222222LL;\n"
     "  *(long long *)&a=ra; *(long long *)&b=rb; return c ? a : b; }\n"
     "int main(void){ double r=f(1); return *(long long *)&r==111111111111111111LL ? 0 : 4; }", 0),
    ("V5 整数三目值回归（c=1 → 3；c=0 → 4）",
     "int main(void){ int c=1; int r=c?3:4; int s=0; s=(c-1)?3:4; return r*10+s; }", 34),
    ("V6 结构体三目按值拷贝回归",
     "struct S{ int a; int b; };\n"
     "int main(void){ int c=1; struct S x={1,2}, y={3,4}; struct S z = c ? x : y;\n"
     "  return z.a*10 + z.b; }", 12),
]


def compile_run(cc, scratch, name, src, want):
    cf = os.path.join(scratch, name.split()[0] + ".c")
    tf = os.path.join(scratch, name.split()[0] + ".trv")
    if os.path.exists(tf):
        os.remove(tf)
    with open(cf, "w") as f:
        f.write(src + "\n")
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                       text=True, timeout=180)
    if r.returncode != 0 or not os.path.exists(tf):
        return None, ((r.stderr or "") + (r.stdout or ""))[-240:]
    v = subprocess.run([VM, "-m", "50000000", os.path.relpath(tf, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    for line in v.stderr.splitlines():
        if "exit=" in line:
            return int(line.split("exit=")[-1].split()[0]) & 0xFF, ""
    return None, (v.stderr or "")[-160:]


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def build_mutant(text, scratch):
    if text.count(ANCHOR) != 1:
        return None, "N_IF 结果类型锚命中 %d 次，应为 1" % text.count(ANCHOR)
    # 把新增的 N_IF 分支整体退回「恒 int」——与修复前的 expr_type_calc 等价。
    start = text.index(ANCHOR)
    end = text.index("\n    }\n", start)
    mutated = text[:start] + "case N_IF: { return type_basic(CX.types,TY_INT); }\n" + text[end + len("\n    }\n"):]
    # 单轨 HIR：三目节点的类型在 hr_lower 里取 ast_node_ty(n)；同时把该类型退回 int，
    # 否则 expr_type_calc 的旧分支变异在 HIR 路径上不生效（V3 假绿）。
    h_old = "m->sub=-1; m->a=c; m->b=t; m->c=e; m->ty=ast_node_ty(n);"
    h_new = "m->sub=-1; m->a=c; m->b=t; m->c=e; m->ty=type_basic(CX.types,TY_INT);"
    if mutated.count(h_old) == 1:
        mutated = mutated.replace(h_old, h_new, 1)
    t_old = "static Type *ast_node_ty(Node *n){\n    if(!n) return type_basic(CX.types,TY_INT);\n    if(n->k==N_ERR) return kTypeError;\n    return n->ty;\n}"
    t_new = "static Type *ast_node_ty(Node *n){\n    if(!n) return type_basic(CX.types,TY_INT);\n    if(n->k==N_ERR) return kTypeError;\n    return n->k==N_IF?type_basic(CX.types,TY_INT):n->ty;\n}"
    if mutated.count(t_old) == 1:
        mutated = mutated.replace(t_old, t_new, 1)
    # 单轨 HIR 的三目值发射（V3 走这里）：强制走 else 臂，验证 V3 的值判据不是假绿。
    v_old = "if(n->op==H_BIN&&n->sub==-1){"
    v_new = "if(n->op==H_BIN&&n->sub==-1){ return hr_emit_expr(n->c);"
    if mutated.count(v_old) == 1:
        mutated = mutated.replace(v_old, v_new, 1)
    # V3 在当前树走 legacy 回退路径（HIRFN main 0）：再把 eval_r 的 N_IF then 臂改成 els，
    # 使 V3 的精确 bit 相等判据必红（不是假绿）。
    e_old = "int a=eval(n->then);"
    e_new = "int a=eval(n->els);"
    if mutated.count(e_old) == 1:
        mutated = mutated.replace(e_old, e_new, 1)
    if mutated == text:
        return None, "变异未改变源码"
    root = os.path.join(scratch, "mut")
    mut_src = _ccsrc.build_mutated_tree(root, mutated, original=text, entry=CC_SRC)
    exe = os.path.join(root, "cc_condtype_mut")
    b = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", root] + HOST_STDCKDINT_INC
                       + ["-o", exe, mut_src], cwd=ROOT, capture_output=True,
                      text=True, timeout=600)
    if b.returncode != 0 or not os.path.exists(exe):
        return None, "变异编译失败：" + (b.stderr or b.stdout)[-240:]
    return exe, ""


def main():
    cc = os.environ.get("TRV_CONDTYPE_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    rows = []

    def check(name, ok, detail=""):
        rows.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", name,
                           (": " + " ".join(str(detail).split())[-240:]) if not ok else ""))

    for name, src, want in CASES:
        got, err = compile_run(cc, scratch, name, src, want)
        check(name, got == want, err or "exit=%r want=%d" % (got, want))

    if "--red" in sys.argv:
        text = _ccsrc.read_unity(CC_SRC)
        mutant, why = build_mutant(text, scratch)
        check("R1 变异编译器构建成功", mutant is not None, why)
        if mutant:
            ref = os.environ.get("TRV_CONDTYPE_CC") or build_host_cc()
            check("R1 变异编译器与原样二进制不同", sha(mutant) != sha(ref))
            g1 = CASES[0]
            rg, _ = compile_run(ref, scratch, "red_ref_g1", g1[1], g1[2])
            mg, _ = compile_run(mutant, scratch, "red_mut_g1", g1[1], g1[2])
            check("R1 原样 G1 = 1、变异体 G1 = 2", rg == 1 and mg == 2,
                  "ref=%r mut=%r" % (rg, mg))
            v3 = CASES[8]
            rv, _ = compile_run(ref, scratch, "red_ref_v3", v3[1], v3[2])
            mv, _ = compile_run(mutant, scratch, "red_mut_v3", v3[1], v3[2])
            check("R1 原样 V3 值恒等、变异体 V3 值被改坏", rv == 0 and mv == 3,
                  "ref=%r mut=%r" % (rv, mv))

    passed = sum(rows)
    print("conditional-result-type lock: RESULT PASS %d / FAIL %d" %
          (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
