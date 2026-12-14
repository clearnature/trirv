#!/usr/bin/env python3
"""trirv_cc 深表达式 × 调用 + VLA 维度表达式 契约（2026-12-05，嵌套复合赋值契约的副产物）。

三个既有缺陷（HEAD 即错，均静默错编）：
  1. 非叶子函数里调用点处活跃临时 ≥8 个时，TPOOL[7]==a0 本身是活跃临时：
     调用后"恢复活跃临时"把 a0 里的返回值冲掉。
     `v[0]+(v[1]+…+(v[7]+f()))` 宿主 136、trirv_cc 44。
  2. 各预遍历（has_any_call/has_call/max_args/call_argblk_walk/sret_slot_walk）
     都不走局部 VLA 的维度表达式：维度里含调用的函数被当成叶子——ra 不存、
     形参留在 a 系被调用冲掉。`int g(int n){ int v[n + f(1)]; … }` n 变成 f 的返回值。
  3. VLA 判定只看 `[` 后第一个 token 是否数字：`int v[2 * n]` 被当成定长数组，
     随后在定长路径报 expect ']'（诚实但错拒合法 C）。

契约：
  A. 运行正确：宿主 gcc 跑同一 C 源取 exit（8 位），VM 须一致
  B. 诚实拒绝：报错 + 不出产物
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
    r = subprocess.run([VM, path], cwd=ROOT, capture_output=True, text=True, timeout=180)
    for ln in r.stderr.splitlines():
        if "exit=" in ln:
            return int(ln.split("exit=")[-1].split()[0]) & 0xFF
    return None


def nested_add(depth, as_arg):
    """右嵌套加法链：每个左操作数是数组元素（必占临时），内层是调用。"""
    e = "f()"
    for i in reversed(range(depth)):
        e = "v[%d] + (%s)" % (i, e) if i < depth - 1 else "v[%d] + %s" % (i, e)
    init = "".join("v[%d] = %d; " % (i, i + 1) for i in range(depth))
    pre = "int f(void) { return 100; }\nint g(int x) { return x; }\n"
    tail = "return g(r); }" if as_arg else "return r; }"
    return pre + "int main(void) { int v[%d]; %s int r = %s; %s\n" % (depth, init, e, tail)


def vla_form(where, fm):
    if where == "local":
        return ("int f(int x) { return x; }\n"
                "int main(void) { int n = 3; int v[%s]; v[0] = 1; return v[0] + n; }\n" % fm)
    return ("int f(int x) { return x; }\n"
            "int g(int n) { int v[%s]; v[0] = 1; return v[0] + n; }\n"
            "int main(void) { return g(3); }\n" % fm)


VLA_FORMS = ["n + 1", "1 + n", "n * 2", "2 * n", "(n + 1)", "n + 1 * 2", "n % 5 + 1", "n",
             "n - 1", "n / 2", "f(n)", "n + f(1)", "n ? n : 1", "(n + 1) * 2", "n + 1 + 1"]

# (标签, 源码)——A 组·VLA 维度面（exit 口径）
VLA_CASES = [
    ("循环内 `int a[2 * i + 1]`",
     "int main(void) { int s = 0; for (int i = 1; i <= 3; i++) { int a[2 * i + 1]; a[2 * i] = i; s += a[2 * i]; } return s; }\n"),
    ("`S a[2 * n]`（结构体数组）",
     "typedef struct { int x; int y; } S;\n"
     "int main(void) { int n = 2; S a[2 * n]; a[3].y = 5; return a[3].y; }\n"),
    ("`char b[n * 3]`",
     "int main(void) { int n = 2; char b[n * 3]; b[5] = 'q'; return b[5]; }\n"),
    ("维度含调用：形参已落位",
     "int f(int x) { return x; }\n"
     "int g(int n, int m) { int v[n + f(m)]; v[0] = 1; v[n + m] = 7; return v[0] + v[n + m] + n + m; }\n"
     "int main(void) { return g(3, 1); }\n"),
    ("维度含调用：局部",
     "int f(int x) { return x; }\n"
     "int main(void) { int n = 3; int v[n + f(1)]; v[0] = 1; return v[0] + n; }\n"),
    ("维度含调用：循环体内（每轮重求，ra 经调用后仍有效）",
     "int f(int x) { return x + 1; }\n"
     "int g(int n) { int s = 0; for (int i = 0; i < 3; i++) { int v[n + f(i)]; v[i] = i * 2; s += v[i]; } return s; }\n"
     "int main(void) { return g(2); }\n"),
    ("定长数组不受影响：`a[4]` / `a[2][3]`",
     "int main(void) { int a[4]; int m[2][3]; a[3] = 9; m[1][2] = 7; return a[3] + m[1][2]; }\n"),
]

# 三值目标模型：sizeof(int)=9 tryte，故 `int a[sizeof(int)]` 有 9 个元素（宿主为 4）。
TERNARY_ONLY = [
    ("`int a[sizeof(int)]` 仍按运行期维度接受（期望 9）",
     "int main(void) { int a[sizeof(int)]; return sizeof(a) / sizeof(a[0]); }\n", 9),
]

# (标签, 源码, stderr 必含)——B 组：诚实拒绝
NEG = [
    ("数组维度字面量 0（定长路径）", "int main(void){ int n = 1; int v[0]; return n; }\n",
     "array size 0 outside"),
    # 2026-12-05：数组维度接受常量表达式后，-2 作为常量求值被上限检查拒绝（消息随之更准确；
    # 旧文案 "must be a positive" 出自只认数字字面量的年代）。契约不变：拒绝 + 无产物 + 有诊断。
    ("数组维度字面量负数", "int main(void){ int n = 1; int v[-2]; return n; }\n",
     "array size -2 outside"),
    ("VLA 初始化式", "int main(void){ int n = 2; int v[n] = {1, 2}; return v[0]; }\n", "VLA initializer"),
    ("本地空维度无初始化器", "int main(void){ int n = 2; int v[]; return n; }\n", "本地空数组需带初始化器"),
]


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    sub = os.path.join(d, "dv")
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
            print("FAIL %s: %s" % (tag, detail[:400]))

    def build(name, src):
        s = put(os.path.join(sub, name + ".c"), src)
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        rc, msg = run([cc, s, trv] + inc)
        return s, trv, rc, msg

    def host_exit(src, name):
        s = put(os.path.join(sub, name + "_host.c"), src)
        exe = s[:-2]
        if os.path.exists(exe):
            os.remove(exe)
        rc, msg = run([HOSTCC, "-std=gnu11", "-O0", "-w", "-o", exe, s])
        if rc != 0:
            return None, msg
        rc, _ = run([exe])
        return rc & 0xFF, ""

    def compare(tag, name, src):
        want, hmsg = host_exit(src, name)
        if want is None:
            check(tag, False, "宿主 oracle 编译失败 %s" % hmsg.strip()[-200:])
            return None
        s, trv, rc, msg = build(name, src)
        if rc != 0:
            check(tag, False, "compile rc=%r %s" % (rc, msg.strip()[-200:]))
            return None
        got = vm_exit(trv)
        check(tag, got == want, "vm exit=%r host=%r" % (got, want))
        return got

    # ---------- A1. 活跃临时 ≥8 × 调用 ----------
    for depth in range(6, 15):
        compare("右嵌套加法 depth=%d（调用点活跃临时 %d 个）" % (depth, depth),
                "n%d" % depth, nested_add(depth, False))
    for depth in (8, 12, 14):
        compare("右嵌套加法作实参 depth=%d" % depth, "a%d" % depth, nested_add(depth, True))
    nest = "".join("g[f(%d)] += (" % i for i in range(7)) + "g[f(7)] += 100" + ")" * 7
    compare("8 层嵌套复合赋值 `g[f(0)] += (… += (g[f(7)] += 100))`", "cmpd8",
            "int g[16]; int n = 0;\nint f(int i) { n++; return i; }\n"
            "int main(void){ int s = 0;\n  s += %s;\n  return g[7] + n; }\n" % nest)

    # 临时池耗尽：诚实拒绝、不出产物
    s, trv, rc, msg = build("over", nested_add(15, False))
    check("右嵌套加法 depth=15：临时池耗尽诚实拒绝",
          rc != 0 and "expression nesting needs more than" in msg and not os.path.exists(trv),
          "rc=%r artifact=%s msg=%r" % (rc, os.path.exists(trv), msg.strip()[-200:]))

    # ---------- A2. VLA 维度表达式 ----------
    for fi, fm in enumerate(VLA_FORMS):
        for where in ("local", "param"):
            compare("VLA 维度 `%s`（%s）" % (fm, where), "v_%s_%d" % (where, fi),
                    vla_form(where, fm))
    for i, (tag, src) in enumerate(VLA_CASES):
        compare(tag, "c%d" % (i + 1), src)

    # ---------- A3. 三值目标模型（cc 固定期望） ----------
    for i, (tag, src, want) in enumerate(TERNARY_ONLY):
        s, trv, rc, msg = build("t%d" % (i + 1), src)
        got = vm_exit(trv) if rc == 0 else None
        check(tag, rc == 0 and got == want, "rc=%r vm=%r want=%r %s" % (rc, got, want, msg.strip()[-160:]))

    # ---------- B. 诚实拒绝 ----------
    for i, (tag, src, needle) in enumerate(NEG):
        s, trv, rc, msg = build("n%d" % (i + 1), src)
        check(tag, rc != 0 and needle in msg and not os.path.exists(trv),
              "rc=%r artifact=%s msg=%r" % (rc, os.path.exists(trv), msg.strip()[-200:]))

    print("trirv_cc 深表达式×调用 + VLA 维度契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
