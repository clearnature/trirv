#!/usr/bin/env python3
"""Arena 基础库单元测试——三列编译 + 运行（M0 交付物：Arena/CompileCtx 基础库）。

被测：cc/arena.c + cc/arena.h（蓝图 §二 ctx/ 子系统的地基：全局持久池 +
函数级临时池，函数结束即重置）。测试源：tests/corpus/arena_unit.c（白盒，
输出不含任何与目标相关的数值，期望值按 ARENA_ALIGN 现算）。

  列 1 宿主标准：gcc / clang 以 -std=c23 -pedantic -pedantic-errors -Wall -Wextra -Werror
                 （实现基线 C23 精选工程子集，ADR-45 v2；放行哪些特性由实现标准锁的禁用表决定）
                 编译并运行；clang 另加 ASan/UBSan 运行（蓝图「基础库三列编译零警告 +
                 宿主 ASan」）。
  列 2 主路线  ：trirv_cc -I cpp/c/port 编译（链接 guest stdio/libc/musl），C VM 运行。
  列 3 第二列  ：tri-tcc（-nostdlib 口径同 cc_binread），C VM 运行。

验收：全部运行的输出与列 1 gcc 逐字节相同且 0 FAIL；ASan/UBSan 零报告；三列编译
stderr 无 warning。tri-tcc 未构建时列 3 显式报 SKIP（不计入 PASS）。

W4.1d B-3（2026-12-24）毒化开关：**默认开**（用户裁决；DEF-W41D-PA-02 修后开销 ~1.04×）。每个可执行文件在
「开（默认，无参数）/ 关（argv 带 --no-poison）」两种模式下各跑一遍（guest 无环境变量，三列统一经 argv），
同一模式下三列输出必须逐字节相同，且关/开两遍的断言结果必须一致（开关只改作废区的内容）。
--red：把毒化字节 -D 成 0x00 重编，五条毒化断言必须恰好转红（证明断言不是空转）。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401（模块路径引导——统一 sys.path）
from _build_cache import HOSTCC, HOST_STDCKDINT_INC    # <stdckdint.h>（cc/arena.c 自用）：仓库自带，经 port_host 转发头与 guest 两列同源

ROOT = _bootstrap._R
UNIT = "tests/corpus/arena_unit.c"
VM = os.path.join("vm", "bin", "trirv_vm")
TCC = os.path.join("tinycc", "trirv-tcc")
TCC_CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
              "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
              "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include", "-I", "cc"]
TCC_LIBS = ["cpp/c/port/port_rt.c", "cc/libc.c", "cc/musl.c",
            "cpp/c/port_tcc/syscall_shim.c"]        # 同 cc_binread（printf 由 port_rt 提供）
OWNED = ("cc/arena.c", "cc/arena.h", "tests/corpus/arena_unit.c")
# tri-tcc 对任何指针↔整数转换都报类型级告警（现有 cpp/c/port/port_rt.c 自己就有）；
# 实测两列 guest 上 size_t 与指针同宽，单测 t00 每次运行核对，列 3 的这一条按已知口径放行。
TCC_KNOWN = ("cast between pointer and integer of different size",)
GUEST_LIBS = (("stdio", "cc/stdio.c"), ("libc", "cc/libc.c"),
              ("musl", "cc/musl.c"))
STRICT = ["-std=c23", "-pedantic", "-pedantic-errors", "-Wall", "-Wextra", "-Werror"]
ASAN = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
MODE = {False: "关", True: "开"}   # W4.1d B-3：每个可执行文件在关/开两种模式下各跑一遍
POISON = {False: ["--no-poison"], True: []}   # 默认开（2026-12-24 用户裁决）；关 = --no-poison


def run(cmd, timeout=300):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout)


def owned_warnings(r, accept=()):
    """编译输出里出自 Arena 自有文件的 warning（链接进来的 guest 库文件的告警不归本套件）。"""
    out = []
    for ln in (r.stdout + r.stderr).splitlines():
        if "warning:" in ln and ln.split(":")[0] in OWNED and not any(k in ln for k in accept):
            out.append(ln.strip())
    return out


def cvm_exit(stderr):
    return int(stderr.split("exit=")[-1].split()[0]) if "exit=" in stderr else None


def first_diff(a, b):
    la, lb = a.split("\n"), b.split("\n")
    for i in range(max(len(la), len(lb))):
        x = la[i] if i < len(la) else "<eof>"
        y = lb[i] if i < len(lb) else "<eof>"
        if x != y:
            return "第 %d 行：%r vs %r" % (i + 1, x, y)
    return ""


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + detail[-500:]) if detail else ""))

    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    out = {}      # 毒化关（--no-poison，开销比基线口径）
    outp = {}     # 毒化开（默认，W4.1d B-3 / 2026-12-24 用户裁决默认开）

    # ---------- 列 1：宿主标准（关/开两种环境各跑一遍） ----------
    for name, cc, extra in (("host", HOSTCC, ["-O2"]), ("clang", "clang", ["-O2"]),
                            ("clang+ASan/UBSan", "clang", ASAN)):
        exe = os.path.join(d, "arena_" + str(len(out)))
        r = run([cc] + STRICT + extra + ["-I", "cc"] + HOST_STDCKDINT_INC + [UNIT, "-o", exe])
        check("列 1 %s 严格 -std=c23 零诊断编译（实现基线 C23 精选工程子集，ADR-45 v2）" % name,
              r.returncode == 0 and r.stdout == "" and r.stderr == "", r.stdout + r.stderr)
        if r.returncode != 0:
            continue
        for poison, sink in ((False, out), (True, outp)):
            v = run([exe] + POISON[poison])
            sink[name] = v.stdout
            clean = (v.returncode == 0 and v.stderr == ""
                     and not any(ln.startswith("FAIL ") for ln in v.stdout.splitlines()))
            check("列 1 %s 运行（毒化%s）：0 FAIL、stderr 为空" % (name, MODE[poison]), clean,
                  (v.stderr + "\n" + v.stdout)[-400:])
    ref = out.get("host", "")
    refp = outp.get("host", "")
    for name, text in out.items():
        if name != "host":
            check("输出与列 1 host 逐字节相同：%s（毒化关）" % name, text == ref, first_diff(ref, text))
    for name, text in outp.items():
        if name != "host":
            check("输出与列 1 host 逐字节相同：%s（毒化开）" % name, text == refp, first_diff(refp, text))
    check("毒化开关不改变任何断言：列 1 host 关/开两遍输出逐字节相同", ref == refp and ref != "",
          first_diff(ref, refp))
    n_pass = sum(1 for ln in ref.splitlines() if ln.startswith("PASS "))
    check("列 1 host 输出以汇总行收尾（%d PASS）" % n_pass,
          ref.endswith("Arena unit: %d PASS / 0 FAIL\n" % n_pass), ref[-200:])

    # ---------- --red 自证：毒化断言必须能红（字节改成 0x00，五条毒化断言恰好转红） ----------
    if "--red" in sys.argv:
        red = os.path.join(d, "arena_red")
        r = run([HOSTCC] + STRICT + ["-O2", "-DARENA_POISON_BYTE=0x00", "-I", "cc"]
                + HOST_STDCKDINT_INC + [UNIT, "-o", red])
        fails = []
        if r.returncode == 0:
            v = run([red])
            fails = [ln for ln in v.stdout.splitlines() if ln.startswith("FAIL ")]
        want = ["FAIL t10 poison: in-block voided region follows the switch",
                "FAIL t10 poison: blocks after the mark are voided whole",
                "FAIL t10 poison: reset voids the retained first block",
                "FAIL t11 poison: nested rewind to the inner mark leaves the outer region intact",
                "FAIL t11 poison: rewind to the outer mark voids inner allocations, their reuse and blocks opened since"]
        check("--red 毒化字节改成 0x00：恰好五条毒化断言转红（t10 三条 + t11 嵌套两条）", sorted(fails) == sorted(want),
              "rc=%d fails=%r" % (r.returncode, fails))

    # ---------- 列 2：trirv_cc ----------
    from _build_cache import build_host_cc
    cc = os.path.relpath(build_host_cc(), ROOT)
    libs = []
    for nm, src in GUEST_LIBS:
        trvo = os.path.join(os.path.relpath(d, ROOT), nm + ".trvo")
        r = run([cc, src, trvo])
        check("列 2 trirv_cc 构建 guest %s" % nm, r.returncode == 0, r.stderr)
        libs += ["-l", trvo]
    trv = os.path.join(os.path.relpath(d, ROOT), "arena_cc.trv")
    r = run([cc, "-I", "cpp/c/port", "-I", "cc", UNIT, trv] + libs)
    check("列 2 trirv_cc 编译 Arena 模块与单测（自有文件零警告）",
          r.returncode == 0 and not owned_warnings(r), r.stderr + "\n".join(owned_warnings(r)))
    if r.returncode == 0:
        for poison in (False, True):
            v = run([VM, trv] + POISON[poison])
            e = cvm_exit(v.stderr)
            check("列 2 trirv_cc → C VM（毒化%s）：exit 0 且输出与列 1 相同" % MODE[poison],
                  e == 0 and v.stdout == (refp if poison else ref),
                  "exit=%s %s" % (e, first_diff(refp if poison else ref, v.stdout) or v.stderr[-200:]))

    # ---------- 列 3：tri-tcc ----------
    if not os.path.exists(os.path.join(ROOT, TCC)):
        print("SKIP 列 3 tri-tcc：%s 未构建（不计入 PASS）" % TCC)
    else:
        trv3 = os.path.join(os.path.relpath(d, ROOT), "arena_tcc.trv")
        r = run([TCC] + TCC_CFLAGS + [UNIT] + TCC_LIBS + ["-o", trv3], timeout=600)
        warn = owned_warnings(r, TCC_KNOWN)
        check("列 3 tri-tcc 编译 Arena 模块与单测（自有文件零警告，指针↔整数类型级告警按已知口径放行）",
              r.returncode == 0 and not warn, (r.stdout + r.stderr)[-400:] + "\n".join(warn))
        if r.returncode == 0:
            for poison in (False, True):
                v = run([VM, trv3] + POISON[poison])
                e = cvm_exit(v.stderr)
                check("列 3 tri-tcc → C VM（毒化%s）：exit 0 且输出与列 1 相同" % MODE[poison],
                      e == 0 and v.stdout == (refp if poison else ref),
                      "exit=%s %s" % (e, first_diff(refp if poison else ref, v.stdout) or v.stderr[-200:]))

    print("Arena 单元（三列编译 + 运行）：%d PASS / %d FAIL（单测 %d 项）" % (ok, bad, n_pass))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
