#!/usr/bin/env python3
"""trirv_cc 形参个数与 volatile 形参表契约（DEF-PARAM-01 回归，2026-12-10）。

宿主 gcc 构建 trirv_cc，再用它编译 C 夹具并交给 VM 执行——测的是**生成代码的语义**。

缺陷：三张形参表（`ptypes` / `params` 两张堆表、`padts` 栈数组）原各按 32 分配、写入无边界检查。
第 33 个形参起堆越界 + 栈越界：33–64 个形参报 `internal: spilled local 'p32' has no semantic type`，
40 个出乱码诊断，100 个以上编译器 SIGSEGV / SIGABRT、无诊断。同批修 volatile 形参表 VOLP：原为定长 128、
`if(NVOLP<128){…}` 超限静默丢条（定长表超限纪律）。

期望值由 Python 直接算——都是与目标无关的小整数和，不取宿主值。
  A 形参个数：32 的两侧到 200，求和；
  B 第 33 个之后的形参种类：long / char / 指针 / 数组退化 / 函数指针 / 结构体按值 / volatile / 变参尾；
  C 原型 40 个形参、先调用后定义；
  D volatile 形参 130 个：`TRV_TABLE_DEBUG` 的 `VOLP peak` 必须 ≥ 130（旧表会静默截到 128）；
  E ASan 版编译器编 33 / 100 / 129 / 200 个形参：零报错；
  F 函数式宏形参名表（定长 16）：16 个可用；第 17 个起必须硬报错——非零退出、不产出文件、带诊断
    （定长表超限纪律的机检；2026-12-10 补，此前只手测过）。
"""
import os
import re
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    """默认取当前源码的规范构建；TRV_CC_BIN 可指定别的二进制（红自证、按提交二分时用）。"""
    from _build_cache import build_host_cc
    return os.environ.get("TRV_CC_BIN") or build_host_cc()


def compile_run(binp, name, src, want, env=None):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    if os.path.exists(tf):
        os.remove(tf)
    e = dict(os.environ)
    e.pop("TRV_TABLE_DEBUG", None)
    if env:
        e.update(env)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=300, env=e)
    if c.returncode:
        return False, "compile rc=%d: %s" % (c.returncode, c.stderr.strip()[-120:])
    v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=300)
    if "exit=" not in v.stderr:
        return False, "vm: " + v.stderr.strip()[-100:]
    got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
    return (got == want), ("exit=%d want=%d" % (got, want))


def sum_prog(n):
    """n 个 int 形参，实参 = 1..n，返回它们的和。"""
    ps = ", ".join("int p%d" % i for i in range(n))
    args = ", ".join(str(i + 1) for i in range(n))
    body = " + ".join("p%d" % i for i in range(n))
    return ("int f(%s){ return %s; }\nint main(void){ return f(%s); }\n" % (ps, body, args),
            (n * (n + 1) // 2) & 0xFF)


def mixed_prog(n, kinds):
    """n 个形参按 kinds 轮转种类；第 i 个实参贡献 i+1，返回总和。"""
    pre = ["int inc(int x){ return x; }", "struct P { int x; int y; };",
           "int a[256]; struct P s[256];"]
    ps, args, terms = [], [], []
    for i in range(n):
        k = kinds[i % len(kinds)]
        v = i + 1
        if k == "int":
            ps.append("int p%d" % i); args.append(str(v)); terms.append("p%d" % i)
        elif k == "long":
            ps.append("long p%d" % i); args.append(str(v)); terms.append("p%d" % i)
        elif k == "char":
            ps.append("char p%d" % i); args.append(str(v)); terms.append("p%d" % i)
        elif k == "ptr":
            ps.append("int *p%d" % i); args.append("&a[%d]" % i); terms.append("*p%d" % i)
        elif k == "arr":
            ps.append("int p%d[2]" % i); args.append("&a[%d]" % i); terms.append("p%d[0]" % i)
        elif k == "fnptr":
            ps.append("int (*p%d)(int)" % i); args.append("inc"); terms.append("p%d(%d)" % (i, v))
        elif k == "struct":
            ps.append("struct P p%d" % i); args.append("s[%d]" % i); terms.append("p%d.x" % i)
        elif k == "volatile":
            ps.append("volatile int p%d" % i); args.append(str(v)); terms.append("p%d" % i)
    fill = "".join(" a[%d] = %d; s[%d].x = %d; s[%d].y = 0;" % (i, i + 1, i, i + 1, i) for i in range(n))
    return ("\n".join(pre) + "\nint f(%s){ return %s; }\n"
            "int main(void){%s return f(%s); }\n" % (", ".join(ps), " + ".join(terms), fill, ", ".join(args)),
            (n * (n + 1) // 2) & 0xFF)


def cases():
    out = []
    for n in (8, 16, 32, 33, 40, 64, 65, 100, 129, 130, 200):
        src, want = sum_prog(n)
        out.append(("sum_%d_params" % n, src, want, None))
    src, want = mixed_prog(40, ["int", "long", "char", "ptr", "arr", "fnptr", "struct", "volatile"])
    out.append(("mixed_kinds_40", src, want, None))
    src, want = mixed_prog(48, ["struct"])
    out.append(("struct_by_value_48", src, want, None))
    src, want = mixed_prog(36, ["fnptr"])
    out.append(("fnptr_36", src, want, None))
    src, want = mixed_prog(35, ["arr"])
    out.append(("array_decay_35", src, want, None))
    src, want = mixed_prog(34, ["volatile"])
    out.append(("volatile_34", src, want, None))
    # C：原型 40 个形参，先调用后定义
    ps = ", ".join("int p%d" % i for i in range(40))
    args = ", ".join(str(i + 1) for i in range(40))
    out.append(("proto_40_call_before_def",
                "int g(%s);\nint main(void){ return g(%s); }\nint g(%s){ return %s; }\n"
                % (ps, args, ps, " + ".join("p%d" % i for i in range(40))), (40 * 41 // 2) & 0xFF, None))
    # 变参尾：33 个具名形参 + ...
    ps = ", ".join("int p%d" % i for i in range(33))
    out.append(("variadic_after_33_named",
                "int f(%s, ...){ return %s; }\nint main(void){ return f(%s); }\n"
                % (ps, " + ".join("p%d" % i for i in range(33)), ", ".join(str(i + 1) for i in range(33))),
                (33 * 34 // 2) & 0xFF, None))
    # D：volatile 形参 130 个——语义 + 表的高水位
    ps = ", ".join("volatile int p%d" % i for i in range(130))
    args = ", ".join(str(i + 1) for i in range(130))
    out.append(("volatile_130_sum",
                "int f(%s){ return %s; }\nint main(void){ return f(%s); }\n"
                % (ps, " + ".join("p%d" % i for i in range(130)), args), (130 * 131 // 2) & 0xFF, None))
    out.append(("volatile_130_volp_peak", "int f(%s){ return 0; }\nint main(void){ return 0; }\n" % ps, 0,
                {"TRV_TABLE_DEBUG": "1", "want_peak": 130}))
    # F：函数式宏形参名表（定长 16）——16 个可用，第 17 个起硬报错
    for n in (16, 17):
        # 程序里不写 `& 255`：TriRV 的 & 是逐 trit 取 min（10 & 255 = 9），截到 8 位靠进程退出码
        src = ("#define M(%s) (%s)\nint main(void){ return M(%s); }\n"
               % (", ".join("a%d" % i for i in range(n)), " + ".join("a%d" % i for i in range(n)),
                  ", ".join(str(i + 1) for i in range(n))))
        if n == 16:
            out.append(("macro_params_%d_ok" % n, src, (n * (n + 1) // 2) & 0xFF, None))
        else:
            out.append(("macro_params_%d_hard_error" % n, src, 0, {"want_reject": "too many macro parameters"}))
    return out


def known_cc_driver_leak(err):
    """B2 已分类的纯 LSan 泄漏精确签名：cc_driver.c:335/336 的 sizes/bufs，36B/2 allocations。

    （2026-12-27 ASan 提速批：trvo_export 从 main 抽出，main 下移 120 行，
    同一分配点栈帧由 :215/216 移到 :335/336；泄漏本体 12B+24B=36B/2 不变。）

    注：LSan suppression 只匹配函数/文件/模块名；本泄漏分配栈唯一用户帧是 main，
    `leak:main` 会把 main 下所有泄漏一起静音（实测），因此这里保留泄漏检测，
    只按完整 stderr 签名放行这一处；其他泄漏、UAF/越界、UBSan 仍红。
    """
    return (
        "ERROR: LeakSanitizer: detected memory leaks" in err
        and "SUMMARY: AddressSanitizer: 36 byte(s) leaked in 2 allocation(s)." in err
        and "cc/driver/cc_driver.c:335" in err
        and "cc/driver/cc_driver.c:336" in err
        and "ERROR: AddressSanitizer" not in err
        and "runtime error" not in err
    )


def asan_sweep(binp):
    """ASan 版编译器编 33 / 100 / 129 / 200 个形参：退出码 0、无 ASan / UBSan 报告。返回 (是否全过, 说明)。"""
    bad = []
    for n in (33, 100, 129, 200):
        src, _ = sum_prog(n)
        d = _bootstrap.run_dir()
        cf = os.path.join(d, "asan_%d.c" % n)
        tf = os.path.join(d, "asan_%d.trv" % n)
        with open(cf, "w") as f:
            f.write(src)
        if os.path.exists(tf):
            os.remove(tf)
        c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=600)
        err = c.stderr
        # B2：cc_driver.c:335/336 的 sizes/bufs 退出期泄漏（36B / 2 allocations）是已分类的纯 LSan 泄漏。
        # 本批为保持 S:cc/cc.c out a77de651… 不补 free()，这里只放行这一精确签名；
        # 其他泄漏、UAF/越界（AddressSanitizer）或 UBSan runtime error 仍判失败。
        known_leak = known_cc_driver_leak(err)
        if ((c.returncode != 0 and not known_leak)
                or "runtime error" in err
                or ("AddressSanitizer" in err and not known_leak)
                or not os.path.exists(tf)):
            bad.append("%d 形参 rc=%d %s" % (n, c.returncode, err.strip().splitlines()[-1][:80] if err.strip() else ""))
    return (not bad), "; ".join(bad)


def main():
    binp = build()
    ok = 0
    cs = cases()
    for name, src, want, env in cs:
        peak = (env or {}).pop("want_peak", None)
        rej = (env or {}).pop("want_reject", None)
        if rej is not None:                     # 必须硬报错：非零退出 + 不产出文件 + 带诊断
            d = _bootstrap.run_dir()
            cf = os.path.join(d, name + ".c")
            tf = os.path.join(d, name + ".trv")
            with open(cf, "w") as f:
                f.write(src)
            if os.path.exists(tf):
                os.remove(tf)
            c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=300)
            good = c.returncode != 0 and not os.path.exists(tf) and rej in (c.stderr or "")
            msg = ("rc=%d 产物存在=%s 诊断含「%s」=%s" % (c.returncode, os.path.exists(tf), rej, rej in (c.stderr or "")))
        elif peak is not None:
            d = _bootstrap.run_dir()
            cf = os.path.join(d, name + ".c")
            tf = os.path.join(d, name + ".trv")
            with open(cf, "w") as f:
                f.write(src)
            if os.path.exists(tf):
                os.remove(tf)
            e = dict(os.environ)
            e.update(env)
            c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=300, env=e)
            m = re.search(r"VOLP peak=(\d+)", c.stderr)
            good = c.returncode == 0 and m is not None and int(m.group(1)) >= peak
            msg = ("VOLP peak=%s（要 ≥ %d）" % (m.group(1) if m else "无此字段", peak))
        else:
            good, msg = compile_run(binp, name, src, want, env)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    from _build_cache import SAN_FLAGS, build_host_cc
    good, msg = asan_sweep(os.environ.get("TRV_CC_ASAN_BIN") or build_host_cc(SAN_FLAGS))   # 同上，可用环境变量指定
    if good:
        ok += 1
    else:
        print(f"  FAIL [asan_sweep] {msg}")
    total = len(cs) + 1
    print(f"形参个数与 volatile 形参表契约：{ok} PASS / {total - ok} FAIL")
    return 0 if ok == total else 1


if __name__ == "__main__":
    sys.exit(main())
