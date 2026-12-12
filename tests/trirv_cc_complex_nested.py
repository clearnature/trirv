#!/usr/bin/env python3
"""B3-4/U4-b 复数载体 ABI 对齐 + type_has_complex 环检测性能回归锁。

U3 收缩令把复数载体整体跳过 FCVT（回退 U2 整数载荷 ABI），但 type_has_complex
只查"目标 + 直接成员一层"：嵌套 struct / 匿名 struct 内的复数载体漏报，叶子
double 走 FCVT 又无 raw-move 槽 → `internal: F conversion without raw-move slot`。

U4-b 按 docs/U4-PREFLIGHT.md §2 的 A+B 方案：visited 指针集判环（A）+ 深度上限
32 兜底（B），把一层查扩为递归查，让嵌套复数载体整体跳过 FCVT；同时锁住
mx455（40 层匿名 struct 嵌套）编译 < 5s，防环检测退化成无界递归（mx455 教训）。

对拍列：tri-tcc 明确报 `_Complex is not yet supported`，按 ADR-17 登记 tri-tcc
列豁免（有实证、不藏 XFAIL），用 trirv_cc + VM 两列端到端退出码对拍。

--red：源码文本变异自证（删 visited / 删深度兜底 / 删递归成员查）须真红。
"""
import os
import subprocess
import sys
import tempfile
import time

import _bootstrap  # noqa: F401

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc  # noqa: E402

CCSRC = os.path.join(R, "cc/trirv_cc.c")
VM = os.path.join(R, "vm/bin/trirv_vm")
TCC = os.path.join(R, "tinycc/trirv-tcc")
DEFS = ["-D__TRIRV__", "-I", os.path.join(R, "cpp/c/port_tcc"),
        "-I", os.path.join(R, "cpp/c"), "-I", os.path.join(R, "tinycc")]
LIBS = [os.path.join(R, "cpp/c/port_tcc/syscall_shim.c")]
CX_TCC_WAIVER = "_Complex is not yet supported"   # 实证串：tri-tcc 无复数能力

PASS = FAIL = 0
_EMIT_SINK = None


def emit(name, ok, detail=""):
    if _EMIT_SINK is not None:
        _EMIT_SINK.append((name, bool(ok)))
        return
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-58s %s" % (name, detail))


def fn_block(text, signature):
    """找到带函数体的定义（跳过前向声明），与 U3/U4-a 同构。"""
    pos = 0
    while True:
        i = text.find(signature, pos)
        if i < 0:
            return ""
        j = text.find("{", i)
        k = text.find(";", i)
        if j >= 0 and (k < 0 or j < k):
            depth = 0
            for p in range(j, len(text)):
                if text[p] == "{":
                    depth += 1
                elif text[p] == "}":
                    depth -= 1
                    if depth == 0:
                        return text[i:p + 1]
        pos = i + len(signature)
    return ""


def compact(s):
    return s.replace(" ", "").replace("\n", "").replace("\t", "")


def audit_text(text):
    """环检测结构判据：A+B 方案各要件必须在场。"""
    checks = []

    def e(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    thc = fn_block(text, "static int type_has_complex(")
    thcr = fn_block(text, "static int type_has_complex_r(")

    # A1 递归辅助函数存在（带 seen / depth 参数）
    e("A1 type_has_complex_r 递归辅助（seen+depth 参数）",
      "seen" in thcr and "depth" in thcr, "r-len=%d" % len(thcr))
    # A2 visited 指针集判环
    e("A2 visited 指针集判环（seen[i]==t 命中停分支）",
      "seen[i]==t" in compact(thcr), "r=%s" % compact(thcr)[:120])
    # A3 深度上限兜底 16（实证：32 会让 mx455 指数爆炸 167s，16 回 0.5s）
    e("A3 深度上限兜底（depth>16，实证值）",
      "depth>16" in compact(thcr))
    # A4 栈上 seen[32]，不进堆峰值
    e("A4 栈上 seen[32]（不 malloc）",
      "seen[32]" in compact(thc) and "malloc" not in compact(thc))
    # A5 递归查 struct 成员（slot_adt 递归调用，非一层 type_is_complex_t）
    e("A5 递归查 struct 成员 slot_adt",
      "type_has_complex_r(slot_adt" in compact(thcr))
    # A6 包装层调用递归辅助且从 depth=0 起
    e("A6 包装层调 type_has_complex_r(t,seen,0,0)",
      "type_has_complex_r(t,seen,0,0)" in compact(thc))
    # A7 复数整体跳过 FCVT 的语义入口仍在（gen_init_at 置 CG.IN_CX_INIT）
    gi = fn_block(text, "static void gen_init_at(")
    e("A7 gen_init_at 复数入口整体跳过 FCVT 保留",
      "type_has_complex(adt)" in gi and "CG.IN_CX_INIT=1" in compact(gi))
    return checks


def cases():
    """嵌套复数载体端到端对拍（re/im 为整数载荷，exit = re+im+整数，均 < 256）。"""
    c = []
    # 直接成员基线（U3 已绿，防回归）
    c.append(("直接成员基线", 'struct S { double _Complex z; int k; };\n'
              'int main(void){ struct S v={ {4,5}, 6 }; '
              'return __real__ v.z + __imag__ v.z + v.k; }', 15))
    # 嵌套 1~4 层
    c.append(("嵌套1层", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {4,5} }, 6 }; '
              'return __real__ v.i.z + __imag__ v.i.z + v.k; }', 15))
    c.append(("嵌套2层", 'struct A { double _Complex z; };\nstruct B { struct A a; int k; };\n'
              'struct C { struct B b; int m; };\n'
              'int main(void){ struct C v={ { { {4,5} }, 6 }, 7 }; '
              'return __real__ v.b.a.z + __imag__ v.b.a.z + v.b.k + v.m; }', 22))
    c.append(("嵌套3层", 'struct A { double _Complex z; };\nstruct B { struct A a; int k; };\n'
              'struct C { struct B b; int m; };\nstruct D { struct C c; int n; };\n'
              'int main(void){ struct D v={ { { { {4,5} }, 6 }, 7 }, 8 }; '
              'return __real__ v.c.b.a.z + __imag__ v.c.b.a.z + v.c.b.k + v.c.m + v.n; }', 30))
    c.append(("嵌套4层", 'struct A { double _Complex z; };\nstruct B { struct A a; int k; };\n'
              'struct C { struct B b; int m; };\nstruct D { struct C c; int n; };\n'
              'struct E { struct D d; int p; };\n'
              'int main(void){ struct E v={ { { { { {4,5} }, 6 }, 7 }, 8 }, 9 }; '
              'return __real__ v.d.c.b.a.z + __imag__ v.d.c.b.a.z '
              '+ v.d.c.b.k + v.d.c.m + v.d.n + v.p; }', 39))
    # 匿名 struct 内复数（U3 漏报主场景）
    c.append(("匿名struct内复数", 'struct S { struct { double _Complex z; } inner; int k; };\n'
              'int main(void){ struct S v={ { {4,5} }, 6 }; '
              'return __real__ v.inner.z + __imag__ v.inner.z + v.k; }', 15))
    c.append(("匿名2层内复数", 'struct S { struct { struct { double _Complex z; } a; } b; int k; };\n'
              'int main(void){ struct S v={ { { {4,5} } }, 6 }; '
              'return __real__ v.b.a.z + __imag__ v.b.a.z + v.k; }', 15))
    # 复数数组在嵌套 struct 内
    c.append(("嵌套内复数数组", 'struct I { double _Complex z[2]; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { { {4,5}, {6,7} } }, 8 }; '
              'return __real__ v.i.z[0] + __imag__ v.i.z[0] '
              '+ __real__ v.i.z[1] + __imag__ v.i.z[1] + v.k; }', 30))
    c.append(("嵌套struct数组内复数", 'struct I { double _Complex z; };\n'
              'struct O { struct I a[2]; int k; };\n'
              'int main(void){ struct O v={ { { {4,5} }, { {6,7} } }, 8 }; '
              'return __real__ v.a[0].z + __imag__ v.a[0].z '
              '+ __real__ v.a[1].z + __imag__ v.a[1].z + v.k; }', 30))
    # 写回后读
    c.append(("嵌套re写回", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {4,5} }, 6 }; __real__ v.i.z = 9; '
              'return __real__ v.i.z + __imag__ v.i.z + v.k; }', 20))
    c.append(("嵌套im写回", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {4,5} }, 6 }; __imag__ v.i.z = 9; '
              'return __real__ v.i.z + __imag__ v.i.z + v.k; }', 19))
    # 经指针读
    c.append(("嵌套指针读", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {4,5} }, 6 }; struct O *p=&v; '
              'return __real__ p->i.z + __imag__ p->i.z + p->k; }', 15))
    # 结构体拷贝
    c.append(("嵌套struct拷贝", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {4,5} }, 6 }; struct O w=v; '
              'return __real__ w.i.z + __imag__ w.i.z + w.k; }', 15))
    # 负值 / 零组合
    c.append(("嵌套负值", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {-3,7} }, 6 }; '
              'return __real__ v.i.z + __imag__ v.i.z + v.k; }', 10))
    c.append(("嵌套im零", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {9,0} }, 2 }; '
              'return __real__ v.i.z + __imag__ v.i.z + v.k; }', 11))
    c.append(("嵌套re零", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int main(void){ struct O v={ { {0,-5} }, 6 }; '
              'return __real__ v.i.z + __imag__ v.i.z + v.k; }', 1))
    c.append(("嵌套2层负值", 'struct A { double _Complex z; };\nstruct B { struct A a; int k; };\n'
              'struct C { struct B b; int m; };\n'
              'int main(void){ struct C v={ { { {-2,3} }, 4 }, 5 }; '
              'return __real__ v.b.a.z + __imag__ v.b.a.z + v.b.k + v.m; }', 10))
    c.append(("匿名2层写回", 'struct S { struct { struct { double _Complex z; } a; } b; int k; };\n'
              'int main(void){ struct S v={ { { {4,5} } }, 6 }; __real__ v.b.a.z = 9; '
              'return __real__ v.b.a.z + __imag__ v.b.a.z + v.k; }', 20))
    # 函数参数传嵌套 struct
    c.append(("嵌套传参", 'struct I { double _Complex z; };\nstruct O { struct I i; int k; };\n'
              'int f(struct O v){ return __real__ v.i.z + __imag__ v.i.z + v.k; }\n'
              'int main(void){ struct O v={ { {4,5} }, 6 }; return f(v); }', 15))
    # 深层数组混合
    c.append(("深层复数数组", 'struct A { double _Complex z[2]; };\n'
              'struct B { struct A a; int k; };\n'
              'int main(void){ struct B v={ { { {2,3}, {4,5} } }, 6 }; '
              'return __real__ v.a.z[1] + __imag__ v.a.z[1] + v.k; }', 15))
    # 嵌套 union 内复数
    c.append(("嵌套union内复数", 'struct S { union { double _Complex z; int i; } u; int k; };\n'
              'int main(void){ struct S v={ { {4,5} }, 6 }; '
              'return __real__ v.u.z + __imag__ v.u.z + v.k; }', 15))
    # 连续初始化多个嵌套复数成员
    c.append(("双嵌套复数成员", 'struct I { double _Complex z; };\n'
              'struct O { struct I a; struct I b; };\n'
              'int main(void){ struct O v={ { {1,2} }, { {3,4} } }; '
              'return __real__ v.a.z + __imag__ v.a.z '
              '+ __real__ v.b.z + __imag__ v.b.z; }', 10))
    return c


def make_mx455(n=40):
    """n 层匿名 struct 嵌套（mx455 性能回归载体，来自 init_matrix anon(N)）。"""
    s = "int v; int w;"
    for _ in range(n):
        s = "struct { %s };" % s
    return ("struct T { %s };\n" % s +
            "int main(void){ struct T o={ .v=1, 2 }; volatile struct T *q=&o; "
            "return q->v*10 + q->w + 128; }\n")


def compile_cc(cc, src, d, name, timeout=180):
    s = os.path.join(d, name + ".c")
    o = os.path.join(d, name + ".trv")
    open(s, "w").write(src)
    t0 = time.time()
    r = subprocess.run([cc, os.path.relpath(s, R), os.path.relpath(o, R)],
                       cwd=R, capture_output=True, text=True, timeout=timeout)
    return r, o, time.time() - t0


def tcc_waiver_probe(d):
    """实证 tri-tcc 对 _Complex 无能力——豁免必须有证据，不藏 XFAIL。"""
    s = os.path.join(d, "waiver.c")
    o = os.path.join(d, "waiver.out")
    open(s, "w").write("int main(void){ double _Complex z={2,3}; "
                       "return (int)(__real__ z + __imag__ z); }")
    r = subprocess.run([TCC] + DEFS + [os.path.relpath(s, R), "-o",
                                       os.path.relpath(o, R)] + LIBS,
                       cwd=R, capture_output=True, text=True, timeout=60)
    return r.returncode != 0 and CX_TCC_WAIVER in (r.stderr or "")


def main():
    global _EMIT_SINK
    cc = build_host_cc()
    d = tempfile.mkdtemp(dir=os.path.join(R, "tmp"))
    text = open(CCSRC, encoding="utf-8", errors="replace").read()

    if "--red" not in sys.argv:
        # 1) 环检测结构判据
        for name, ok, detail in audit_text(text):
            emit("S " + name, ok, detail)

        # 2) 嵌套复数端到端对拍（trirv_cc + VM 两列；tri-tcc 列 ADR-17 豁免）
        for tag, src, want in cases():
            r, o, _ = compile_cc(cc, src, d, "cx_" + tag.replace(" ", "_")[:18])
            got = None
            err = ""
            if r.returncode == 0 and os.path.exists(o):
                v = subprocess.run([VM, "-m", "100000000", o], cwd=R,
                                   capture_output=True, text=True, timeout=60)
                got = v.returncode
            else:
                err = ((r.stderr or "") + (r.stdout or ""))[-160:]
            emit("E %s → %d (cc+VM 两列)" % (tag, want),
                 got == want, "got=%r want=%d %s" % (got, want, err))

        # 3) tri-tcc 豁免实证（有证据才登记豁免）
        emit("W tri-tcc _Complex 豁免实证（%s）" % CX_TCC_WAIVER,
             tcc_waiver_probe(d))

        # 4) mx455 性能回归锁（真计时，非只看 returncode——depth=32 曾 167s 假绿）
        try:
            r, o, secs = compile_cc(cc, make_mx455(), d, "mx455", timeout=12)
            ok = r.returncode == 0 and secs < 5.0
            emit("P mx455（40 层匿名 struct）编译 < 5s", ok,
                 "rc=%d %.3fs %s" % (r.returncode, secs, (r.stderr or "")[-120:]))
        except subprocess.TimeoutExpired:
            emit("P mx455（40 层匿名 struct）编译 < 5s", False,
                 "TIMEOUT>12s（环检测退化成指数展开）")

    # --red 变异自证：删环检测要件须被结构判据抓到
    if "--red" in sys.argv:
        mutants = [
            ("删 visited 判环",
             text.replace("if(seen[i]==t) return 0;", "/* visited gone */"),
             "A2 visited"),
            ("删深度上限兜底",
             text.replace("if(!t||depth>16) return 0;", "if(!t) return 0;"),
             "A3 深度上限"),
            ("删递归成员查（退一层）",
             text.replace("type_has_complex_r(slot_adt(sd,i),seen,nseen+1,depth+1)",
                          "type_is_complex_t(slot_adt(sd,i))"),
             "A5 递归查 struct"),
            ("包装层不起步递归",
             text.replace("type_has_complex_r(t,seen,0,0)",
                          "type_is_complex_t(t)"),
             "A6 包装层调"),
        ]
        for tag, mutated, want in mutants:
            _EMIT_SINK = []
            for name, ok, _ in audit_text(mutated):
                emit(name, ok)
            caught = any((not ok) and want in name for name, ok in _EMIT_SINK)
            _EMIT_SINK = None
            emit("R %s" % tag, caught, "want check prefix=%s" % want)

    print("trirv_cc_complex_nested: %d PASS / %d FAIL" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
