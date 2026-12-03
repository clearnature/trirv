#!/usr/bin/env python3
"""tri-tcc 函数级方言：__attribute__((trirv_native))。

默认 binary-int TU 中，native 函数体内的新声明 int 使用原生 45-trit
语义；相邻普通函数保持 binary 语义。ABI 槽位不变，函数指针可互调。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
BIN = os.path.join(ROOT, "cc/trirv_bin.c")
FLAGS = ["-nostdlib", "-nostdinc", "-DNULL=0", "-Dsize_t=unsigned",
         "-Dbool=int", "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
         "-D__TRIRV_BINARY__=1", "-I", "cpp/c/port_tcc", "-I", "cpp/c",
         "-I", "tinycc", "-I", ".", "-I", "tinycc/include"]

CASES = [
    ("直接调用", '''
__attribute__((trirv_native)) int nat(void) { int x = 1; return x << 1; }
int bin(void) { int x = 1; return x << 1; }
int main(void) { return nat() * 10 + bin(); }
''', 32),
    ("原型属性传播", '''
__attribute__((trirv_native)) int nat(void);
int nat(void) { int x = 1; return x << 1; }
int bin(void) { int x = 1; return x << 1; }
int main(void) { return nat() * 10 + bin(); }
''', 32),
    ("函数指针互调", '''
__attribute__((trirv_native)) int nat(void) { int x = 1; return x << 1; }
int bin(void) { int x = 1; return x << 1; }
int main(void) {
    int (*p)(void) = nat;
    int (*q)(void) = bin;
    return p() * 10 + q();
}
''', 32),
    ("模式不泄漏", '''
__attribute__((trirv_native)) int nat(void) { int x = 2; return x * 3; }
int bin1(void) { int x = 1; return x << 1; }
int bin2(void) { int x = 1; return x << 1; }
int main(void) { return nat() * 100 + bin1() * 10 + bin2(); }
''', 110),
]


def multi_tu_test(d):
    """native 定义与 binary 调用者分属不同 TRVOBJ。"""
    a = os.path.join(d, "nat_tu.c")
    m = os.path.join(d, "main_tu.c")
    ao = os.path.join(d, "nat_tu.trvo")
    mo = os.path.join(d, "main_tu.trvo")
    bo = os.path.join(d, "bin_tu.trvo")
    out = os.path.join(d, "native_multi.trv")
    open(a, "w").write(
        "__attribute__((trirv_native)) int nat(void) { int x = 1; return x << 1; }\n")
    open(m, "w").write(
        "int nat(void); int bin(void) { int x = 1; return x << 1; }\n"
        "int main(void) { return nat() * 10 + bin(); }\n")
    env = dict(os.environ, TRV_BINARY_INT="1")
    for src, obj in ((a, ao), (m, mo), (BIN, bo)):
        r = subprocess.run([TCC] + FLAGS + ["-c", os.path.relpath(src, ROOT),
                                           "-o", os.path.relpath(obj, ROOT)],
                           cwd=ROOT, capture_output=True, text=True,
                           timeout=120, env=env)
        if r.returncode != 0:
            return r.returncode, None, r.stderr[-160:]
    r = subprocess.run([TCC, "-o", os.path.relpath(out, ROOT),
                        os.path.relpath(mo, ROOT), os.path.relpath(ao, ROOT),
                        os.path.relpath(bo, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    if r.returncode != 0 or not os.path.exists(out):
        return r.returncode, None, r.stderr[-160:]
    got = subprocess.run([VM, "-m", "100000000", out], cwd=ROOT,
                         capture_output=True, text=True, timeout=30).returncode
    return 0, got, ""


def main():
    d = _bootstrap.run_dir()
    bad = 0
    for tag, src, want in CASES:
        cf = os.path.join(d, tag + ".c")
        trv = os.path.join(d, tag + ".trv")
        open(cf, "w").write(src)
        cmd = [TCC] + FLAGS + [os.path.relpath(cf, ROOT),
                               os.path.relpath(BIN, ROOT),
                               "-o", os.path.relpath(trv, ROOT)]
        env = dict(os.environ, TRV_BINARY_INT="1")
        c = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=120, env=env)
        got = None
        if c.returncode == 0 and os.path.exists(trv):
            got = subprocess.run([VM, "-m", "100000000", trv], cwd=ROOT,
                                 capture_output=True, text=True,
                                 timeout=30).returncode
        ok = got == want
        bad += 0 if ok else 1
        print(f"PASS {tag}: exit={got}" if ok else
              f"FAIL {tag}: got={got} want={want} rc={c.returncode} "
              f"{((c.stdout or '') + (c.stderr or ''))[-160:]}")
    rc, got, err = multi_tu_test(d)
    ok = rc == 0 and got == 32
    bad += 0 if ok else 1
    print(f"PASS multi-TU native: exit={got}" if ok else
          f"FAIL multi-TU native: rc={rc} got={got} {err}")
    print(f"tri-tcc trirv_native: {len(CASES)+1-bad} PASS / {bad} FAIL")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
