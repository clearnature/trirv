#!/usr/bin/env python3
"""W4.1d A1 显式拒绝锁（2026-12-24）：嵌套 `_Complex` 形态全部在解析期被拒绝 + mx455 深嵌套性能回归。

背景：原 B3-4/U4-b 套件锁 P5 复数载体的嵌套 ABI 与 type_has_complex 环检测。W4.1d A-4 裁决 A1
撤销 P5 复数子集后，`_Complex` 在解析类型说明符时即显式拒绝；原 21 个嵌套/匿名/数组/写回/
传参/union 形态全部转为拒绝断言：非零退出、诊断含 `UNSUPPORTED: _Complex`、不产出产物。
mx455（40 层匿名 struct 嵌套，无 `_Complex`）保留为编译性能回归锁（< 5s）。
tri-tcc 同步拒绝 `_Complex`（两编译器一致，无豁免）。

--red：抽掉解析期显式拒绝（清空 cx_reject_complex 体 / 删调用点）→ 21 个形态须全部转红。
"""
import os
import subprocess
import sys
import tempfile
import time

import _bootstrap  # noqa: F401
import _ccsrc

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc  # noqa: E402

CCSRC = os.path.join(R, "cc/cc.c")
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


def compile_reject(cc, src, d, name, timeout=180):
    s = os.path.join(d, name + ".c")
    o = os.path.join(d, name + ".trv")
    if os.path.exists(o):
        os.remove(o)
    with open(s, "w", encoding="utf-8") as fp:
        fp.write(src)
    r = subprocess.run([cc, os.path.relpath(s, R), os.path.relpath(o, R)],
                       cwd=R, capture_output=True, text=True, timeout=timeout)
    err = (r.stdout or "") + (r.stderr or "")
    ok = r.returncode != 0 and "UNSUPPORTED: _Complex" in err and not os.path.exists(o)
    return ok, "rc=%d artifact=%s diag=%s" % (r.returncode, os.path.exists(o), err.strip()[-160:])


def tcc_reject_probe(d):
    """tri-tcc 对 _Complex 同样拒绝（证据：covers `_Complex is not yet supported`）。"""
    if not os.path.exists(TCC):
        return True, "tri-tcc 二进制不存在，跳过第二列"
    s = os.path.join(d, "tcc_cx.c")
    o = os.path.join(d, "tcc_cx.out")
    with open(s, "w", encoding="utf-8") as fp:
        fp.write("int main(void){ double _Complex z={2,3}; "
                 "return (int)(__real__ z + __imag__ z); }")
    r = subprocess.run([TCC] + DEFS + [os.path.relpath(s, R), "-o",
                                       os.path.relpath(o, R)] + LIBS,
                       cwd=R, capture_output=True, text=True, timeout=60)
    return (r.returncode != 0 and CX_TCC_WAIVER in (r.stderr or "")), (r.stderr or "")[-120:]


def build_mutant(d, text, tag):
    """从当前 cc/cc.c 构造变异体二进制（锚必须实际改变了文本；编译失败返回 None）。"""
    root = os.path.join(d, "mut_%s_src" % tag)
    mf = _ccsrc.build_mutated_tree(root, text, original=_ccsrc.read_unity(CCSRC), entry=CCSRC)
    exe = os.path.join(d, "mut_%s" % tag)
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", root] + HOST_STDCKDINT_INC
                       + ["-o", exe, mf], cwd=R, capture_output=True, text=True, timeout=300)
    return exe if r.returncode == 0 and os.path.exists(exe) else None


def main():
    cc = build_host_cc()
    d = tempfile.mkdtemp(dir=os.path.join(R, "tmp"))
    text = _ccsrc.read_unity(CCSRC)

    if "--red" not in sys.argv:
        # 1) 21 个嵌套/深层 `_Complex` 形态：解析期显式拒绝（非零、诊断、不产物）
        for i, (tag, src, _old) in enumerate(cases()):
            ok, detail = compile_reject(cc, src, d, "cx_%d" % i)
            emit("E %s → 显式拒绝（UNSUPPORTED: _Complex）" % tag, ok, detail)

        # 2) tri-tcc 第二列：同样拒绝
        ok, detail = tcc_reject_probe(d)
        emit("W tri-tcc _Complex 同样拒绝（两编译器一致）", ok, detail)

        # 3) mx455 性能回归锁（真计时）
        try:
            r, o, secs = compile_cc(cc, make_mx455(), d, "mx455", timeout=12)
            ok = r.returncode == 0 and secs < 5.0
            emit("P mx455（40 层匿名 struct）编译 < 5s", ok,
                 "rc=%d %.3fs %s" % (r.returncode, secs, (r.stderr or "")[-120:]))
        except subprocess.TimeoutExpired:
            emit("P mx455（40 层匿名 struct）编译 < 5s", False,
                 "TIMEOUT>12s（嵌套 struct 查找退化）")

    # --red 变异自证：抽掉解析期显式拒绝 → 21 个形态必须全部转红
    if "--red" in sys.argv:
        diag_line = r'fprintf(stderr,"L%d: UNSUPPORTED: _Complex 不支持（W4.1d A1 显式拒绝；P5 复数子集已撤）\n",cur_line());'
        mutants = [
            ("M1 删掉拒绝诊断（只剩 exit(2)、无标记）", text.replace(diag_line, "(void)cur;")),
            ("M2 抽掉三处 cx_reject_complex() 调用点", text.replace("cx_reject_complex();", "")),
        ]
        for tag, mutated in mutants:
            if mutated == text:
                emit("R %s" % tag, False, "变异锚未命中（源码里找不到锚）")
                continue
            exe = build_mutant(d, mutated, tag.split()[0])
            if not exe:
                emit("R %s" % tag, False, "变异体构建失败")
                continue
            red = 0
            for i, (ctag, src, _old) in enumerate(cases()):
                ok, _ = compile_reject(exe, src, d, "m_%d_%d" % (len(tag), i))
                if not ok:
                    red += 1
            emit("R %s：21 形态须全红（实际 %d/21）" % (tag, red), red == len(cases()), "red=%d" % red)

    print("cc_complex_nested: %d PASS / %d FAIL" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
