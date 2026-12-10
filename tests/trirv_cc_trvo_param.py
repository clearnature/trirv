#!/usr/bin/env python3
"""TRVO 形参导入上限解除 + 字符串叶子初始化诊断契约（DEF-TRVO-PARAM-01 / DEF-DIAG-STRLEAF-01，2026-12-10）。

A. TRVO 形参导入（DEF-TRVO-PARAM-01）
   形参表自 1af180d 起就是增量扩容，`.trvo` 导入侧却留着 `pi>=32` 的硬报错（37a16c5 定长表
   时代遗留）：编译器能编 200 个形参的函数，同一个单元导成 .trvo 再 -l 导入时被拒。修法 =
   去掉上限，记录按到达顺序先收，ENDFUNC 时核对下标恰为 0..n-1（缺号 / 重号 / 越界 = link error
   硬报错、不留产物），按实际个数建表——坏的 .trvo 不拿不受信的下标去分配。
   旧编译器（b4b5ac6 及之前）在 33 个及以上形参处报「形参数超过 32」→ 红自证。

B. 字符串叶子初始化诊断（DEF-DIAG-STRLEAF-01）
   两条落位路径（运行期 gen_init_at / 静态期 init_encode）此前都静默接受「串 → 非数组目标」
   （把串地址截进标量）和「串比数组长」（静默截容量），缺的只是诊断。本实现只有报错通道：
     A 类 @reject：串 → 标量（char c = "abc"、成员标量、省略花括号的叶子）——clang 默认即错。
     B 类 @limit ：超长（char c[3] = "abcd"）——clang 默认只警告、-pedantic-errors 才是错；
                   本实现无 warning 通道，按严格口径硬报错（比宿主严是设计选择，见 INVARIANTS I-12）。
     C 类 正常   ：串 → 指针（char *p = "abc"）、恰好装下（char g[2][3]={"ab","abc"}）——无诊断。
   局部声明有三条落位路径（标量走 eval、char 数组走逐字符拷贝、列表走 gen_init_at），
   判据在分派前统一过一次，覆盖全部路径；全局/static 的初值在第二道 err_gate 之后编码。

TRV_CC_BIN=<二进制> 可指定别的编译器（红自证、按提交二分时用）；默认取当前源码的规范构建。
"""
import os
import subprocess

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    return os.environ.get("TRV_CC_BIN") or build_host_cc()


def run(cmd, timeout=180):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)


def fn(n):
    """n 个 int 形参的函数定义 / 声明 / 调用实参。返回 (签名, 实参)。"""
    sig = ",".join("int p%d" % i for i in range(n))
    args = ",".join(str(i + 1) for i in range(n))
    return sig, args


def main():
    cc = build()
    d = _bootstrap.run_dir()
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:160]) if not cond else ""))

    # ---------- A. TRVO 形参导入：上限解除 + 语义 + 坏记录 ----------
    for n in (32, 33, 40, 100):
        sig, args = fn(n)
        lp = os.path.join(d, "tp_lib%d.c" % n)
        mp = os.path.join(d, "tp_main%d.c" % n)
        trvo = os.path.join(d, "tp_lib%d.trvo" % n)
        out = os.path.join(d, "tp_out%d.trv" % n)
        with open(lp, "w") as fp:
            fp.write("int big(%s){ return p0+p%d; }\n" % (sig, n - 1))
        with open(mp, "w") as fp:
            fp.write("int big(%s);\nint main(void){ return big(%s); }\n" % (sig, args))
        rexp = run([cc, lp, trvo])
        check("A 导出 %d 形参 .trvo" % n, rexp.returncode == 0 and os.path.exists(trvo),
              rexp.stderr[-160:])
        nparam = 0
        if os.path.exists(trvo):
            with open(trvo) as fp:
                nparam = sum(1 for ln in fp if ln.startswith("PARAM "))
        check("A .trvo 的 PARAM 记录数 = %d（实测 %d）" % (n, nparam), nparam == n)
        rlink = run([cc, mp, out, "-l", trvo])
        check("A 链接导入 %d 形参" % n, rlink.returncode == 0 and os.path.exists(out),
              rlink.stderr[-160:])
        if os.path.exists(out):
            v = run([VM, out], timeout=120)
            got = None
            for tok in (v.stdout + v.stderr).split():
                if tok.startswith("exit="):
                    got = int(tok[5:]) & 0xff
            check("A %d 形参调用结果 = %d（1+%d）" % (n, n + 1, n), got == (n + 1) & 0xff, got)

    # 坏记录：越界下标 / 重号，都必须硬报错 + 不留产物（不静默丢）
    sig, args = fn(40)
    base = os.path.join(d, "tp_lib40.trvo")
    if os.path.exists(base):
        with open(base) as fp:
            lines = fp.read().splitlines()
        for tag, old, new in (
            ("越界", "PARAM 0 ", "PARAM 99 "),
            ("重号", "PARAM 1 ", "PARAM 0 "),
        ):
            badlines = list(lines)
            for i, ln in enumerate(badlines):
                if ln.startswith(old):
                    badlines[i] = ln.replace(old, new, 1)
                    break
            bp = os.path.join(d, "tp_bad_%s.trvo" % ("oob" if tag == "越界" else "dup"))
            bout = bp[:-5] + ".trv"
            with open(bp, "w") as fp:
                fp.write("\n".join(badlines) + "\n")
            mp = os.path.join(d, "tp_main40.c")
            r = run([cc, mp, bout, "-l", bp])
            msg = r.stdout + r.stderr
            check("A 坏记录（%s）硬报错 + 不留产物" % tag,
                  r.returncode != 0 and "下标不合法" in msg and not os.path.exists(bout),
                  msg[-160:])

    # ---------- B. DIAG-STRLEAF 三类诊断 ----------
    # (标签, 源码, 期望 rc, 期望诊断子串或 None, 矩阵标注)
    DIAG = [
        ("A-g-scalar", 'char gc = "abc";\nint main(void){return 0;}\n', 1, "initializing 'char' with a string literal", "@reject"),
        ("A-l-scalar", 'int main(void){ char c = "abc"; return 0;}\n', 1, "initializing 'char' with a string literal", "@reject"),
        ("A-member",   'struct S{int x; char c;};\nint main(void){ struct S s={"abc"}; return 0;}\n', 1, "initializing 'int' with a string literal", "@reject"),
        ("B-g-over",   'char g[3] = "abcd";\nint main(void){return 0;}\n', 1, "initializer-string for char array is too long", "@limit"),
        ("B-l-over",   'int main(void){ char a[3] = "abcd"; return 0;}\n', 1, "initializer-string for char array is too long", "@limit"),
        ("C-g-ptr",    'char *gp = "ok";\nint main(void){return 0;}\n', 0, None, "正常"),
        ("C-l-ptr",    'int main(void){ char *p = "ok"; return p[0];}\n', 0, None, "正常"),
        ("C-edge",     'char g[2][3] = {"ab", "abc"};\nint main(void){return 0;}\n', 0, None, "正常"),
    ]
    for i, (tag, src, want_rc, needle, matrix) in enumerate(DIAG):
        cf = os.path.join(d, "td_%d.c" % i)
        tf = os.path.join(d, "td_%d.trv" % i)
        with open(cf, "w") as fp:
            fp.write(src)
        if os.path.exists(tf):
            os.remove(tf)
        r = run([cc, cf, tf])
        msg = r.stdout + r.stderr
        good = r.returncode == want_rc and (needle is None or needle in msg)
        if want_rc != 0:
            good = good and not os.path.exists(tf)   # 出错不留产物
        check("B %s [%s]" % (tag, matrix), good,
              "rc=%d msg=%s" % (r.returncode, msg.strip()[:120]))

    print("TRVO 形参导入 + 字符串叶子诊断：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
