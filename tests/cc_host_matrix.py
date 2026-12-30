#!/usr/bin/env python3
"""M4-1a 锁（2026-12-24）：host `trirv_cc` 与 VM guest stage1 字节恒等矩阵。

契约：固定 `cc_host = build_host_cc()`（宿主原生编译的 `trirv_cc`）与 VM 中
guest `stage1`（由 `cc_host` 编出 `cc/cc.c`，VM 运行）对固定矩阵：
  - 正例：`.trvo` 产物逐字节相同、退出码同为 0；
  - 负例：双侧诚实拒绝、退出码/诊断相同、不产物分歧。
矩阵覆盖：sizeof 各整数宽度、45-trit 有符号/无符号边界（宿主 `__int128` vs
guest 45-trit `tri_wide`）、`char` 符号、移位/位运算、常量折叠、TF40 浮点
字面量、结构/联合布局、全局/字符串重定位与 `.trvo` 编码、指针/调用/控制流。

本锁只加测试契约，不改 `cc/cc.c` 语义；失败项归因 host/guest 语义差。
`--red`：比较器单字节/rc/诊断变异与矩阵覆盖缺项必被报出。
"""
import os
import subprocess
import sys

import _bootstrap
import cc_deep as D

ROOT = _bootstrap._R
VM = D.VM
INC = D.INC
STEPS = D.STEPS

REQUIRED_CATS = {
    "sizeof", "boundary", "char", "shift", "const-fold", "tf40",
    "layout", "trvo-reloc", "control", "diag-reject",
}

# (tag, category, expect_ok, source)
CASES = [
    ("sizeof-int-types", "sizeof", True, r"""
int main(void){
    int s = 0;
    s += sizeof(char) + sizeof(signed char) + sizeof(unsigned char);
    s += sizeof(short) + sizeof(unsigned short);
    s += sizeof(int) + sizeof(unsigned int);
    s += sizeof(long) + sizeof(unsigned long);
    s += sizeof(long long) + sizeof(unsigned long long);
    s += sizeof(void *) + sizeof(char *) + sizeof(int *);
    s += sizeof(_Bool) + sizeof(float) + sizeof(double);
    return s;
}
"""),
    ("int45-boundary", "boundary", True, r"""
enum { BIG3_44 = %d };
int g_big = BIG3_44 - 1;
unsigned int g_u = 0u - 1u;
int main(void){
    unsigned int u = g_u;
    int big = g_big;
    int neg = -big;
    return (int)((u > (unsigned int)(BIG3_44 - 1)) + (big > 0) + (neg < 0));
}
""" % (3 ** 39)),   # 40-trit：3^39=4052555153018976267 为词域内边界（原 3^44 超域拒编）
    ("char-signedness", "char", True, r"""
int main(void){
    char c = 200;
    signed char s = -100;
    unsigned char u = 240;
    _Bool b = 3;
    return (int)c + (int)s + (int)u + (int)b;
}
"""),
    ("trit-shifts-bitops", "shift", True, r"""
int main(void){
    int a = 1 << 1;
    int b = 1 << 3;
    int c = (7 & 3) | (9 ^ 2);
    int d = ~5;
    unsigned int u = 6u >> 1;
    int s = -9 >> 1;
    return a + b + c + d + (int)u + s;
}
"""),
    ("const-fold-enum", "const-fold", True, r"""
enum { E1 = 3 * 9 + 6, E2 = (E1 << 1) - 7 };
_Static_assert(E1 == 33, "e1");
_Static_assert(E2 == 92, "e2");
int ga[3] = { E1, E2, (7 & 3) | (9 ^ 2) };
int main(void){
    int r = 0;
    switch (E1) { case 33: r = ga[1]; break; default: r = 1; }
    return r;
}
"""),
    ("tf40-float-lits", "tf40", True, r"""
double gd = 1.5;
float gf = -0.25;
int main(void){
    double x = 0.125;
    double y = 3.141592653589793;
    float z = 12.5;
    return (int)((x + gd + y) > 0) + (gf < 0) + (z > 0);
}
"""),
    ("struct-layout", "layout", True, r"""
struct In { char c; int x; };
struct Out { char tag; struct In in; short s; int arr[3]; void *p; };
struct Out go = { 'A', { 'B', 7 }, 9, { 1, 2, 3 }, 0 };
int main(void){
    struct Out o = go;
    return (int)(sizeof(struct In) * 1000 + sizeof(struct Out))
         + o.in.x + o.s + o.arr[2];
}
"""),
    ("union-enum-layout", "layout", True, r"""
union U { int i; char c[4]; };
enum Color { RED = 1, GREEN = 4, BLUE = 13 };
union U gu = { 7 };
int main(void){
    union U u = gu;
    u.i = u.i + (int)GREEN;
    return u.i + (int)BLUE + (int)sizeof(union U);
}
"""),
    ("globals-strings-reloc", "trvo-reloc", True, r"""
char msg[12] = "hello trit";
int two[2][2] = {{1,2},{3,4}};
int *ptab[2] = { &two[0][1], &two[1][0] };
struct Rec { int a; char name[4]; char *p; } gr = { 5, "abc", msg };
int add(int a, int b){ return a + b; }
int (*fptr)(int, int) = add;
int main(void){
    return fptr(*ptab[0], *ptab[1]) + gr.a + gr.name[1] + gr.p[0] + msg[1];
}
"""),
    ("long-long-arith", "boundary", True, r"""
int main(void){
    long long a = 1000000000;
    a = a * 1000;
    long long b = a / 7;
    long long c = (a + b) * 3;
    return (int)(c % 1009) + (int)(a / 1000000000);
}
"""),
    ("arrays-and-control", "control", True, r"""
int fib(int n){ if(n < 2) return n; return fib(n - 1) + fib(n - 2); }
int main(void){
    int a[2][3] = {{1,2,3},{4,5,6}};
    int sum = 0;
    for(int i = 0; i < 2; i++)
        for(int j = 0; j < 3; j++) sum += a[i][j];
    int k = 0, s = 0;
    while(k < 6){ if(k & 1) s += k; else s -= 1; k++; }
    do { s++; } while(s < 0);
    return sum + s + fib(6);
}
"""),
    ("lit-overflow-3p45", "diag-reject", False,
     "int main(void){ return %d; }\n" % (3 ** 45)),
    ("hex-float-reject", "diag-reject", False,
     "int main(void){ double x = 0x1p3; return 0; }\n"),
    ("syntax-missing-expr", "diag-reject", False,
     "int main(void){ int x = ; return x; }\n"),
]


def coverage_problems(cases):
    cats = set(c for _, c, _, _ in cases)
    bad = []
    for c in sorted(REQUIRED_CATS - cats):
        bad.append("矩阵缺类别 " + c)
    if not any(ok for _, _, ok, _ in cases):
        bad.append("矩阵无正例")
    if not any(not ok for _, _, ok, _ in cases):
        bad.append("矩阵无负例")
    return bad


def norm_diag(text):
    """去掉 VM 执行脚注（[TriRV C VM] 实例/步数/时间...），保留编译器诊断正文。"""
    lines = []
    for ln in (text or "").replace("\r\n", "\n").splitlines():
        if ln.startswith("[TriRV C VM]"):
            continue
        lines.append(ln)
    return "\n".join(lines).strip()


def compare_case(expect_ok, hrc, grc, hb, gb, hout, gout):
    """返回不一致原因（None=一致）。hb/gb: bytes 或 None（无产物）。"""
    if hrc != grc:
        return "rc 不一致 host=%r guest=%r" % (hrc, grc)
    if (hb is None) != (gb is None):
        return "产物存在性不一致 host=%s guest=%s" % (
            "无" if hb is None else "%dB" % len(hb),
            "无" if gb is None else "%dB" % len(gb))
    if expect_ok:
        if hrc != 0:
            return "正例未编译 rc=%r" % (hrc,)
        if hb is None:
            return "正例无产物"
        if hb != gb:
            off = min(len(hb), len(gb))
            for i, (x, y) in enumerate(zip(hb, gb)):
                if x != y:
                    off = i
                    break
            return "字节不一致 len=%d/%d 首个差异@%d" % (len(hb), len(gb), off)
        return None
    if hrc == 0:
        return "负例被接受 rc=0"
    hn, gn = norm_diag(hout), norm_diag(gout)
    if hn != gn:
        return "诊断不一致 host=%r guest=%r" % (hn[-120:], gn[-120:])
    return None


def run_clean(cmd, timeout):
    env = dict(os.environ)
    env.pop("TRV_DIAG_COL", None)
    env.pop("TRV_CTX", None)
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace",
                          cwd=ROOT, timeout=timeout, env=env)


def compile_pair(cc, stage1, src, d, tag):
    ho = os.path.join(d, tag + ".host.trvo")
    go = os.path.join(d, tag + ".guest.trvo")
    for p in (ho, go):
        if os.path.exists(p):
            os.remove(p)
    relsrc = os.path.relpath(src, ROOT)
    rh = run_clean([cc, relsrc, os.path.relpath(ho, ROOT)] + INC, 300)
    rg = run_clean([VM, "-m", STEPS, os.path.relpath(stage1, ROOT), "--",
                    relsrc, os.path.relpath(go, ROOT)] + INC, 900)
    hb = open(ho, "rb").read() if os.path.exists(ho) else None
    gb = open(go, "rb").read() if os.path.exists(go) else None
    hout = (rh.stdout or "") + (rh.stderr or "")
    gout = (rg.stdout or "") + (rg.stderr or "")
    return rh.returncode, rg.returncode, hb, gb, hout, gout


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS " + tag)
        else:
            bad += 1
            print("FAIL " + tag + (("  " + str(detail)[-400:]) if detail else ""))

    sp = coverage_problems(CASES)
    check("S 矩阵类别完整（sizeof/boundary/char/shift/const-fold/tf40/layout/trvo-reloc/control/diag-reject）",
          not sp, "; ".join(sp))

    if "--red" in sys.argv:
        good = compare_case(True, 0, 0, b"abc", b"abc", "", "")
        check("R 基线比较无差异", good is None, good)
        m1 = compare_case(True, 0, 0, b"abc", b"abd", "", "")
        check("R 单字节差异必被报出", bool(m1) and "字节" in m1, m1)
        m2 = compare_case(True, 0, 1, b"abc", b"abc", "", "")
        check("R rc 差异必被报出", bool(m2) and "rc" in m2, m2)
        m3 = compare_case(False, 1, 1, None, None, "aaa", "bbb")
        check("R 负例诊断差异必被报出", bool(m3) and "诊断" in m3, m3)
        m4 = compare_case(False, 0, 0, None, None, "", "")
        check("R 负例被接受必被报出", bool(m4) and "接受" in m4, m4)
        m5 = coverage_problems([c for c in CASES if c[1] != "tf40"])
        check("R 矩阵缺类别必被报出", any("tf40" in x for x in m5), m5)
        m6 = compare_case(False, 1, 1, None, None, "bad\n",
                          "bad\n\n[TriRV C VM] 实例=1 步数=9 exit=1\n")
        check("R VM 脚注被归一化（同诊断不误报）", m6 is None, m6)
        print("M4_1A_RED %d PASS / %d FAIL" % (ok, bad))
        return 0 if bad == 0 else 1

    d = _bootstrap.run_dir()
    cc, stage1 = D.build_stage0(d)
    for tag, cat, expect_ok, source in CASES:
        src = os.path.join(d, tag + ".c")
        with open(src, "w", encoding="utf-8") as fp:
            fp.write(source)
        hrc, grc, hb, gb, hout, gout = compile_pair(cc, stage1, src, d, tag)
        why = compare_case(expect_ok, hrc, grc, hb, gb, hout, gout)
        if why is None:
            if expect_ok:
                detail = "恒等 %d B" % len(hb)
            else:
                detail = "双侧拒绝 rc=%d 诊断一致" % hrc
            check("B [%s] %s: %s" % (cat, tag, detail), True)
        else:
            check("B [%s] %s" % (cat, tag), False, why)

    print("M4_1A_HOST_GUEST_MATRIX %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
