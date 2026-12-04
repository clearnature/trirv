#!/usr/bin/env python3
"""trirv_cc switch/continue/break × VLA 标记契约（2026-12-05，C++ 第一档探针挖出）。

背景（三个既有缺陷，均由 C++ 第一档 switch 探针暴露，clang/gcc 宿主 oracle 定位）：
  1. switch 只压 LOOPEND 栈、不记 continue 目标与入口块深 → 循环内 switch 里的
     continue 跳到未初始化槽（VM 静默 exit 0）；break 则把 sp 回卷到外层循环入口
     （误释放循环体内 switch 之前声明的 VLA）。
  2. loc_new() 返回指向 LOC 数组的指针，LOC 按 8/16/32… 倍增 realloc；VLA_MARK
     存 LocVar*、N_DECL 里 v 跨 loc_new 继续使用 → 悬空指针（ASan 实证 heap-use-
     after-free）。4 个 VLA 兄弟块即稳定复现：编译失败 / 输出字节随机 / 产物运行
     exit 135。触发条件=TU 内第一个把局部数推过 2^k 边界的函数含 VLA。
  3. 声明与标签语句不是合法单语句体（C 法）：if (c) int x; 曾被静默编过（名字
     泄漏到外层块，tri-tcc 拒绝）；while (c) lab: x; 的 x 变无条件语句。

契约：
  A. 运行正确：宿主编译器跑同一 C 源取 exit（8 位），VM 须一致
  B. 编译确定性：同一源连编 5 次产物逐字节相同
  C. 诚实拒绝：报错 + 不出产物
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fp:
        fp.write(text)
    return path


def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=180, **kw)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(path):
    rc, msg = run([VM, path])
    for ln in msg.splitlines():
        if "exit=" in ln:
            return int(ln.split("exit=")[-1].split()[0]) & 0xFF
    return None


def vla_blocks(n):
    """n 个兄弟块各含一个真 VLA（维度非常量）。"""
    body = "".join("{ int a[n %% %d + 1]; a[0] = %d; s += a[0]; }\n" % ((i % 5) + 2, i % 3)
                   for i in range(n))
    return "int main(void){ int s = 0; int n = 7;\n" + body + "return s % 256; }\n"


# (标签, 源码)——A 组：运行正确
POS = [
    ("for + switch continue", """int main(void) { int s = 0; for (int i = 0; i < 4; i++) {
    switch (i) { case 1: continue; case 3: continue; default: break; } s += 10; } return s; }
"""),
    ("while + switch continue（首次复现形态）", """int main(void) { int s = 0; int i = 0;
    while (i < 4) { switch (i) { case 1: i++; continue; } s += 10; i++; } return s; }
"""),
    ("do-while + switch continue 落到条件判断", """int main(void) { int i = 0; int s = 0;
    do { i++; switch (i) { case 2: continue; case 5: break; default: s += i; break; }
    s += 100; } while (i < 6); return s % 256; }
"""),
    ("嵌套循环：内层 break 只断内层", """int main(void) { int s = 0;
    for (int i = 0; i < 4; i++) { for (int j = 0; j < 10; j++) { if (j == 2) break; s += 1; }
    switch (i) { case 1: case 3: continue; default: break; } s += 10; } return s; }
"""),
    ("嵌套 switch：break 各断各层 + 内层 continue", """int main(void) { int s = 0;
    for (int i = 0; i < 5; i++) { switch (i) {
    case 0: switch (i) { default: s += 1; break; } s += 2; break;
    case 2: switch (i) { case 2: break; default: s += 100; } s += 200; break;
    case 4: switch (i) { case 4: continue; } s += 1000; break;
    default: break; } s += 5000; } return s % 256; }
"""),
    ("三层嵌套：for { switch { case: for { switch { case: continue } } } }",
     """int main(void) { int s = 0;
    for (int i = 0; i < 3; i++) { switch (i) { case 1:
    for (int j = 0; j < 4; j++) { switch (j) { case 2: continue; case 3: break; }
    s += 1; } break; default: break; } s += 10; } return s; }
"""),
    ("VLA 在 switch 之前 + break：switch 之后 VLA 仍有效", """int f(int n) {
    int s = 0; for (int i = 0; i < 4; i++) { int a[n];
    for (int j = 0; j < n; j++) a[j] = i * 10 + j;
    switch (i) { case 1: break; default: s += 1; break; }
    for (int j = 0; j < n; j++) s += a[j]; } return s % 256; }
int main(void) { return f(5); }
"""),
    ("VLA + continue：每轮回收后重分配", """int f(int n) {
    int s = 0; for (int i = 0; i < 6; i++) { int a[n];
    for (int j = 0; j < n; j++) a[j] = j;
    switch (i) { case 1: case 3: continue; default: break; }
    for (int j = 0; j < n; j++) s += a[j]; } return s; }
int main(void) { return f(5); }
"""),
    ("嵌套 VLA 块 + continue", """int f(int n) { int s = 0;
    for (int i = 0; i < 5; i++) { int a[n]; a[0] = i; { int b[n + 1]; b[0] = i * 2;
    switch (i % 2) { case 1: continue; } s += a[0] + b[0]; } } return s % 256; }
int main(void) { return f(4); }
"""),
    ("100 层嵌套块内 break（标记栈动态化）",
     "int main(void){ int s = 0; for (int i = 0; i < 6; i++) { " + "{ " * 100
     + " if (i == 3) break; s += i; " + "} " * 100 + " s += 100; } return s % 256; }\n"),
    ("60 层嵌套 switch 内 continue",
     "int main(void){ int s = 0; for (int i = 0; i < 4; i++) { "
     + "".join("switch (i) { case %d: " % k for k in range(60))
     + "continue; default: break; " + "} " * 60 + " s += 100; } return s % 256; }\n"),
]

# (标签, 源码, stderr 必含)——C 组：诚实拒绝
NEG = [
    ("switch 内 continue，外层无循环", "int main(void){ int i = 0; switch (i) { case 0: continue; } return 0; }\n",
     "continue outside loop"),
    ("嵌套 switch 内 continue，外层无循环",
     "int main(void){ switch (1) { case 1: switch (2) { case 2: continue; } } return 0; }\n",
     "continue outside loop"),
    ("循环外的 break", "int main(void){ break; return 0; }\n", "break outside loop"),
    ("声明作 if 体", "int main(void){ int a = 1; if (a) int x; return 0; }\n",
     "declaration is not a statement"),
    ("声明作 else 体", "int main(void){ int a = 1; if (a) a = 2; else int x; return 0; }\n",
     "declaration is not a statement"),
    ("声明作 while 体", "int main(void){ int a = 1; while (a) int x; return 0; }\n",
     "declaration is not a statement"),
    ("声明作 for 体", "int main(void){ int a = 1; for (;;) int x; return 0; }\n",
     "declaration is not a statement"),
    ("声明作 do 体", "int main(void){ int a = 0; do int x; while (a); return 0; }\n",
     "declaration is not a statement"),
    ("标签语句作单语句体", "int main(void){ int a = 0; if (a) lab: a = 5; return a; }\n",
     "label is not allowed"),
    ("VLA 所在函数作用域数 >255（标记槽定长）",
     "int main(void){ int s = 0; int n = 7;\n" + "".join(
         "{ int a[n %% %d + 1]; a[0] = %d; s += a[0]; }\n" % ((i % 5) + 2, i % 3)
         for i in range(260)) + "return s % 256; }\n", "too many scopes"),
]


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    sub = os.path.join(d, "sw")
    os.makedirs(sub, exist_ok=True)
    inc = ["-I", "cpp/c/port"]
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:300]))

    def build(name, src):
        s = put(os.path.join(sub, name + ".c"), src)
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        rc, msg = run([cc, s, trv] + inc)
        return s, trv, rc, msg

    def host_exit(src, name):
        """宿主编译器跑同一源取 exit（8 位 POSIX 口径）。"""
        s = put(os.path.join(sub, name + "_host.c"), src)
        exe = s[:-2]
        rc, msg = run([HOSTCC, "-std=gnu11", "-O1", "-w", "-o", exe, s])
        if rc != 0:
            return None, msg
        rc, _ = run([exe])
        return rc & 0xFF, ""

    # ---------- A. 运行正确（宿主 oracle） ----------
    for i, (tag, src) in enumerate(POS):
        name = "a%d" % (i + 1)
        want, hmsg = host_exit(src, name)
        if want is None:
            check(tag, False, "宿主 oracle 编译失败 %s" % hmsg.strip()[-160:])
            continue
        s, trv, rc, msg = build(name, src)
        if rc != 0:
            check(tag, False, "compile rc=%r %s" % (rc, msg.strip()[-200:]))
            continue
        got = vm_exit(trv)
        check(tag, got == want, "vm exit=%r host=%r" % (got, want))

    # ---------- B. 编译确定性 + 正确性（VLA 标记悬空修复） ----------
    for i, n in enumerate((4, 5, 6, 40, 200)):
        name = "b%d" % (i + 1)
        src = vla_blocks(n)
        want, hmsg = host_exit(src, name)
        digests = set()
        exits = set()
        fail = None
        for t in range(5):
            s, trv, rc, msg = build("%s_%d" % (name, t), src)
            if rc != 0:
                fail = "第 %d 次编译失败 rc=%r %s" % (t + 1, rc, msg.strip()[-200:])
                break
            with open(trv, "rb") as fp:
                digests.add(fp.read())
            exits.add(vm_exit(trv))
        if fail:
            check("VLA×%d 兄弟块：连编 5 次" % n, False, fail)
            continue
        check("VLA×%d 兄弟块：连编 5 次产物逐字节相同" % n, len(digests) == 1,
              "distinct=%d" % len(digests))
        check("VLA×%d 兄弟块：运行 exit==宿主" % n,
              want is not None and exits == {want}, "vm=%r host=%r" % (sorted(exits), want))

    # 边界之后才出现 VLA：CAPLOC 已被前一个大函数撑大，本就不触发——守住不回归
    filler = "".join("int g%d(void){ int a=1,b=2,c=3,d=4,e=5,f=6,g=7,h=8; return a+b+c+d+e+f+g+h; }\n" % k
                     for k in range(4))
    src = filler + "int main(void){ int s = 0; int n = 7;\n" + "".join(
        "{ int a[n %% %d + 1]; a[0] = %d; s += a[0]; }\n" % ((i % 5) + 2, i % 3)
        for i in range(12)) + "return s % 256; }\n"
    want, _ = host_exit(src, "b6")
    s, trv, rc, msg = build("b6", src)
    check("VLA 函数排在若干函数之后：编译并运行正确", rc == 0 and vm_exit(trv) == want,
          "rc=%r vm=%r host=%r" % (rc, vm_exit(trv) if rc == 0 else None, want))

    # ---------- C. 诚实拒绝 ----------
    for i, (tag, src, needle) in enumerate(NEG):
        name = "c%d" % (i + 1)
        s, trv, rc, msg = build(name, src)
        check(tag, rc != 0 and needle in msg and not os.path.exists(trv),
              "rc=%r artifact=%s msg=%r" % (rc, os.path.exists(trv), msg.strip()[-200:]))

    # C23：标签后直接跟声明（块内）合法，不受单语句体规则影响
    src = "int main(void){ int a = 1; int r = 0; switch (a) { case 1: int z; z = 7; r = z; break; default: break; } return r; }\n"
    s, trv, rc, msg = build("c_ok", src)
    check("case 标签后跟声明（C23 labeled declaration）仍接受", rc == 0 and vm_exit(trv) == 7,
          "rc=%r vm=%r" % (rc, vm_exit(trv) if rc == 0 else None))

    print("trirv_cc switch/continue × VLA 标记契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
