#!/usr/bin/env python3
"""F1 转换矩阵红锁：转换判据的单一语义（M3 回补 F1，先红后绿）。

一个转换（源类型 × 目标类型 × 上下文）在三条路径上必须得到同一个值：
  运行期（强转 / 初始化 / 赋值 / 实参 / return / 三目臂 / 真值上下文）
  常量折叠（enum 初值、_Static_assert）
  静态初值（static 存储期）

目标语义（本机 VM 实测，b00bf84）：char 是 1 tryte（5 trit），收窄 = 模 243，值域 0..242
（`(char)242` 得 242、`(char)243` 得 0、`char c = -130` 得 113）。int / long long 对
小整数恒等；_Bool 按非零（浮点按不等于 ±0.0）。宿主 C 的 char 是 8 位，不能当 oracle。

基线实测红集（2026-12-14，`--baseline` 记录）——同一个 `(char)` 收窄在五条路径上给出
三种答案，正是 F1 要收敛的五份拷贝：
  DEF-CAST-NARROW-CAST-NEG-01   运行期强转：正值模 243（300→57），负值却模 256（-130→126）
  DEF-CAST-NARROW-RET-01        return 路径整体模 256（300→44、-130→126）
  DEF-CAST-NARROW-CONST-01      常量折叠路径模 256（enum 300→44、-130→126；_Static_assert 失败）
  DEF-CAST-NARROW-STATIC-01     静态初值的 _Bool 收窄未应用（`static int s = (_Bool)5` 得 5）

正确路径（蓝本）：初始化 / 赋值 / 实参 / 静态 char 收窄都已是模 243。

模式：
  默认        要求全绿（M3-04 修复后）
  --baseline  允许且只允许登记的缺陷红；同时把「登记了却变绿」（XPASS）判红，
              强制修缺陷的提交同批清登记。

用法：python3 tests/trirv_cc_conv_matrix.py [--baseline]
环境变量 TRV_CONVMAT_CC 指定被测二进制。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

CASES = []


def add(tag, src, want, defect=""):
    CASES.append((tag, src, want, defect))


# ---- 运行期：强转 ----
add("R-cast-char-300", "int main(void){ return (char)300; }", 57)
add("R-cast-char-242", "int main(void){ return (char)242; }", 242)
add("R-cast-char-243", "int main(void){ return (char)243; }", 0)
add("R-cast-char-neg130", "int main(void){ return (char)-130; }", 113,
    "DEF-CAST-NARROW-CAST-NEG-01")
add("R-cast-int-from-char", "int main(void){ char c=57; return (int)c; }", 57)
add("R-cast-int-from-double", "int main(void){ return (int)7.0; }", 7)
add("R-cast-int-negdouble", "int main(void){ return (int)(-7.5); }", 249)
add("R-cast-bool-double-half", "int main(void){ return (_Bool)0.5; }", 1)
add("R-cast-bool-negzero", "int main(void){ return (_Bool)(-0.0); }", 0)
add("R-cast-bool-char0", "int main(void){ return (_Bool)(char)0; }", 0)
add("R-cast-double-from-int", "int main(void){ return (int)(double)7; }", 7)

# ---- 运行期：声明初始化 ----
add("I-init-char-300", "int main(void){ char c = 300; return c; }", 57)
add("I-init-char-neg130", "int main(void){ char c = -130; return c; }", 113)
add("I-init-int-from-char", "int main(void){ char c=57; int v = c; return v; }", 57)
add("I-init-int-from-double", "int main(void){ int v = 7.5; return v; }", 7)
add("I-init-bool-double", "int main(void){ _Bool b = 0.5; return b; }", 1)
add("I-init-bool-negzero", "int main(void){ _Bool b = -0.0; return b; }", 0)
add("I-init-char-from-bool", "int main(void){ _Bool b=1; char c = b; return c; }", 1)
add("I-init-double-from-char", "int main(void){ char c=57; double d = c; return (int)d; }", 57)

# ---- 运行期：赋值 ----
add("N-assign-char-300", "int main(void){ char c; c = 300; return c; }", 57)
add("N-assign-char-neg130", "int main(void){ char c; c = -130; return c; }", 113)
add("N-assign-int-from-char", "int main(void){ char c=57; int v; v = c; return v; }", 57)
add("N-assign-int-from-double", "int main(void){ int v; v = 7.5; return v; }", 7)
add("N-assign-bool-double", "int main(void){ _Bool b; b = 0.5; return b; }", 1)
add("N-assign-char-from-bool", "int main(void){ _Bool b=1; char c; c = b; return c; }", 1)

# ---- 运行期：实参与 return ----
add("A-arg-int-from-char",
    "static int f(int v){ return v; } int main(void){ char c=57; return f(c); }", 57)
add("A-arg-char-narrow",
    "static char f(char c){ return c; } int main(void){ return f(300); }", 57)
add("A-arg-char-neg130",
    "static char f(char c){ return c; } int main(void){ return f(-130); }", 113)
add("A-arg-int-from-double",
    "static int f(int v){ return v; } int main(void){ return f(7.5); }", 7)
add("A-arg-bool-double",
    "static int f(_Bool b){ return b; } int main(void){ return f(0.5); }", 1)
add("A-ret-int-from-double",
    "static int f(void){ return 7.5; } int main(void){ return f(); }", 7)
add("A-ret-char-narrow",
    "static char f(void){ return 300; } int main(void){ return f(); }", 57,
    "DEF-CAST-NARROW-RET-01")
add("A-ret-char-neg130",
    "static char f(void){ return -130; } int main(void){ return f(); }", 113,
    "DEF-CAST-NARROW-RET-01")
add("A-ret-bool-double",
    "static _Bool f(void){ return 0.5; } int main(void){ return f(); }", 1)

# ---- 运行期：三目臂与真值上下文 ----
add("T-tern-char-int",
    "int main(void){ int c=1; char a=57; return c ? a : 3; }", 57)
add("T-tern-int-char",
    "int main(void){ int c=1; char a=57; return (int)(c ? 3 : a); }", 3)
add("T-tern-double-int",
    "int main(void){ int c=1; return (int)(c ? 7.5 : 2.5); }", 7)
add("Q-cond-double-half",
    "int main(void){ double d=0.5; if(d) return 1; return 2; }", 1)
add("Q-cond-double-negzero",
    "int main(void){ double d=-0.0; if(d) return 1; return 2; }", 2)
add("Q-cond-char-zero",
    "int main(void){ char c=0; if(c) return 1; return 2; }", 2)
add("Q-cond-bool-negzero",
    "int main(void){ _Bool b = -0.0; return b ? 1 : 2; }", 2)

# ---- 静态初值 ----
add("S-static-char-300", "static int s = (char)300; int main(void){ return s; }", 57)
add("S-static-char-neg130", "static char s = -130; int main(void){ return s; }", 113)
add("S-static-bool-5", "static int s = (_Bool)5; int main(void){ return s; }", 1,
    "DEF-CAST-NARROW-STATIC-01")
add("S-static-int-double", "static int s = 7.5; int main(void){ return s; }", 7)
add("S-static-bool-double", "static int s = (_Bool)0.5; int main(void){ return s; }", 1)
add("S-static-double-from-int",
    "static double s = 57; int main(void){ return (int)s; }", 57)
add("S-static-double-from-char",
    "static double s = (char)300; int main(void){ return (int)s; }", 57)

# ---- 常量折叠 ----
add("K-const-char-242", "enum { E = (char)242 }; int main(void){ return E; }", 242)
add("K-const-char-300", "enum { E = (char)300 }; int main(void){ return E; }", 57,
    "DEF-CAST-NARROW-CONST-01")
add("K-const-char-neg130", "enum { E = (char)-130 }; int main(void){ return E; }", 113,
    "DEF-CAST-NARROW-CONST-01")
add("K-const-bool-5", "enum { E = (_Bool)5 }; int main(void){ return E; }", 1)
add("K-const-bool-0", "enum { E = (_Bool)0 }; int main(void){ return E; }", 0)
add("K-const-char-array",
    "enum { E = (char)300 }; int main(void){ char a[1]; a[0]=(char)E; return a[0]; }", 57)
add("K-assert-char-300",
    "_Static_assert((char)300 == 57, \"narrow\"); int main(void){ return 0; }", 0,
    "DEF-CAST-NARROW-CONST-01")
add("K-assert-bool-5",
    "_Static_assert((_Bool)5 == 1, \"truth\"); int main(void){ return 0; }", 0)


def compile_run(cc, scratch, tag, src):
    cf = os.path.join(scratch, tag + ".c")
    tf = os.path.join(scratch, tag + ".trv")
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


def main():
    cc = os.environ.get("TRV_CONVMAT_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    rows = []
    reds = []      # (tag, defect)
    xpass = []     # 登记了缺陷却变绿

    def check(tag, ok, defect, detail=""):
        rows.append(bool(ok))
        if not ok:
            reds.append((tag, defect))
        elif defect:
            xpass.append((tag, defect))
        print("%s %s%s%s" % ("PASS" if ok else "FAIL", tag,
                             "（登记缺陷：%s）" % defect if defect else "",
                             (": " + " ".join(str(detail).split())[-200:]) if not ok else ""))

    for tag, src, want, defect in CASES:
        got, err = compile_run(cc, scratch, tag, src)
        check(tag, got == want, defect,
              err or "exit=%r want=%d" % (got, want & 0xFF))

    passed = sum(rows)
    unexpected = [t for t, d in reds if not d]
    known = [t for t, d in reds if d]
    print("conversion matrix: PASS %d / FAIL %d（已知红 %d / 未登记 %d / XPASS %d）"
          % (passed, len(rows) - passed, len(known), len(unexpected), len(xpass)))
    if reds:
        fams = sorted({d for _, d in reds if d})
        print("红集缺陷族：%s" % (", ".join(fams) if fams else "（无登记）"))
    if "--baseline" in sys.argv:
        ok = not unexpected and not xpass
        if unexpected:
            print("baseline FAIL：未登记的红 %s" % ", ".join(unexpected[:8]))
        if xpass:
            print("baseline FAIL：登记了缺陷却变绿（同批清登记）%s"
                  % ", ".join(t for t, _ in xpass[:8]))
        if ok:
            print("baseline PASS：红集恰为登记的缺陷族")
        return 0 if ok else 1
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
