#!/usr/bin/env python3
"""tri-tcc ABI/字面量差分模糊（T1/T2/T3）。

同一随机 C 源交 tri-tcc 与 trirv_cc（主路线参考）编译，双 VM 运行，
比较 exit/stdout；分歧即失败并把源码落盘 tmp/tcc_fuzz/seed-<seed>/。
覆盖：1..16 个 int 参数（含 >8 栈参数）、struct 按值/返回/sret+
多参数、45-trit 字面量算术/比较（>2^64）、超域字面量拒绝。

用法：python3 tests/trirv_tcc_abi_fuzz.py [N] [seed]
默认 N=64, seed=0（门禁确定性）。
"""
import os
import random
import sys

import _bootstrap  # noqa: F401

import trirv_tcc_abi_e2e as abi

P45 = 3 ** 45


def gen_params(rng):
    n = rng.randint(1, 16)
    names = [chr(ord('a') + i) for i in range(n)]
    coef = [rng.randint(-9, 9) for _ in range(n)]
    vals = [rng.randint(-30, 30) for _ in range(n)]
    terms = []
    for c, nm in zip(coef, names):
        if c == 1:
            terms.append(nm)
        elif c == -1:
            terms.append("0-" + nm)
        else:
            terms.append("%d*%s" % (c, nm))
    expr = "+".join(terms) if terms else "0"
    return ("int f(%s){return %s;} int main(){return f(%s);}" %
            (",".join("int " + x for x in names), expr,
             ",".join(str(v) for v in vals)))


def gen_struct(rng):
    k = rng.randint(1, 4)
    fields = ["int x%d" % i for i in range(k)]
    vals = [rng.randint(-50, 50) for _ in range(k)]
    mode = rng.randint(0, 2)
    decl = "struct P{%s;};" % ";".join(fields)
    init = "struct P p;" + "".join("p.x%d=%d;" % (i, vals[i]) for i in range(k))
    if mode == 0:
        coef = [rng.randint(-7, 7) for _ in range(k)]
        terms = []
        for c, i in zip(coef, range(k)):
            terms.append(("" if c == 1 else "%d*" % c) + "p.x%d" % i)
        return (decl + "int f(struct P p,int q){return %s+q;} "
                "int main(){%s return f(p,%d);}" %
                ("+".join(terms), init, rng.randint(-20, 20)))
    if mode == 1:
        coef = [rng.randint(-9, 9) for _ in range(k)]
        ret = "+".join("%d*s.x%d" % (c, i) for i, c in enumerate(coef))
        return (decl + "struct P mk(){struct P r;%s return r;} "
                "int main(){struct P s=mk(); return %s;}" %
                ("".join("r.x%d=%d;" % (i, vals[i]) for i in range(k)), ret))
    # sret + 9 个 int 参数（隐藏 a0 后 7 个寄存器 + 2 个栈槽）
    n = 9
    names = [chr(ord('a') + i) for i in range(n)]
    ret = "+".join("%d*p.x%d" % (rng.randint(-5, 5), i) for i in range(k))
    return (decl + "struct P f(struct P p,%s){return p;} "
            "int main(){%s struct P s=f(p,%s); return %s;}" %
            (",".join("int " + x for x in names), init,
             ",".join(str(rng.randint(-9, 9)) for _ in range(n)),
             "+".join("%d*s.x%d" % (rng.randint(-5, 5), i) for i in range(k))))


def gen_invalid(rng):
    """T4/T3 拒绝面：位域 / _BitInt / 超域字面量——两列都必须拒绝。"""
    k = rng.randint(0, 2)
    if k == 0:
        return ("struct S{int a:%d;int b:%d;}; int main(){struct S s;"
                "s.a=1;s.b=2;return s.a+s.b;}" %
                (rng.randint(1, 9), rng.randint(1, 9)), "reject")
    if k == 1:
        return ("int main(){ _BitInt(%d) x=1; return (int)x; }" %
                rng.choice([2, 8, 16, 32, 64]), "reject")
    bad = P45 + rng.randint(0, 10 ** 12)
    return ("int main(){ long x=%d; return (int)x; }" % bad, "reject")


def gen_literal(rng):
    a = rng.randrange(P45)
    b = rng.randrange(P45)
    small = rng.randint(1, 1000)
    kinds = ["+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>"]
    op = rng.choice(kinds)
    if op == "/":
        b = b or 1
    if op == "%":
        b = b or 1
    if op == "<<":
        expr = "x << %d" % rng.randint(0, 44)
    elif op == ">>":
        expr = "x >> %d" % rng.randint(0, 44)
    else:
        expr = "x %s y" % op
    if rng.random() < 0.35:
        cmp = rng.choice(["==", "!=", "<", ">", "<=", ">="])
        core = "return (int)(x %s y);" % cmp
    else:
        core = "return (int)((%s) %% 251);" % expr
    src = ("int main(){ long x=%d; long y=%d; %s }" % (a, b, core))
    # 10% 超域拒绝样本（3^45 + k）
    if rng.random() < 0.10:
        bad = P45 + rng.randint(0, 10 ** 12)
        src = "int main(){ long x=%d; return (int)x; }" % bad
        return src, "reject"
    return src, "run"


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 64
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    rng = random.Random(seed)
    os.makedirs(abi.OUT, exist_ok=True)
    faildir = os.path.join(_bootstrap.project_tmp("tcc_fuzz"),
                           "seed-%d" % seed)
    os.makedirs(faildir, exist_ok=True)

    ok, why = abi.tcc_fresh()
    print(f"  · tri-tcc：{why}")
    if not ok:
        print(f"  FAIL [tri-tcc] {why}")
        return 1
    libs, err = abi.build_cc_libs(abi.OUT)
    if err:
        print(f"  FAIL [cc-libs] {err}")
        return 1

    run = rej = bad = 0
    for i in range(n):
        if rng.random() < 0.12:
            src, mode = gen_invalid(rng)
            kind = 3
        else:
            kind = rng.randint(0, 2)
        if kind == 3:
            pass
        elif kind == 0:
            src = gen_params(rng)
            mode = "run"
        elif kind == 1:
            src = gen_struct(rng)
            mode = "run"
        else:
            src, mode = gen_literal(rng)
        tag = "fz%03d" % i
        tr, tout, terr = abi.compile_run_tcc(src, tag)
        cr, cout, cerr = abi.compile_run_cc(src, tag, libs)
        good = True
        why = ""
        if mode == "reject":
            if terr is None:            # tri-tcc 必须拒绝
                good, why = False, "tri-tcc accepted over-range literal"
            elif cr is not None:        # 参考实现也必须拒绝
                good, why = False, "trirv_cc accepted over-range literal"
            else:
                rej += 1
        else:
            if terr is not None:
                good, why = False, "tri-tcc compile: " + terr
            elif cerr is not None:
                good, why = False, "trirv_cc compile: " + cerr
            elif tr != cr or tout != cout:
                good, why = False, f"tcc=({tr},{tout!r}) cc=({cr},{cout!r})"
            else:
                run += 1
        if not good:
            bad += 1
            path = os.path.join(faildir, "%s.c" % tag)
            with open(path, "w") as fp:
                fp.write(src + "\n")
            print(f"  FAIL [{tag}] {why} -> {os.path.relpath(path, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))}")
    print(f"tcc ABI fuzz：{n} 例（seed={seed}）运行一致 {run} / 拒绝一致 {rej} / "
          f"{bad} FAIL")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
