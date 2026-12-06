#!/usr/bin/env python3
"""Type ADT 单元测试——三列编译 + 运行（M1：白盒单测在宿主与 guest VM 双端全绿）。

被测：cc/trirv_type.c（经 unity 并入 cc/trirv_cc.c 的类型内核）。测试源：
tests/corpus/trirv_type_whitebox.c（单 TU：语料自己 #include 被测模块；P1 的原 84 项 + M1
对准未覆盖行补的白盒：NULL/越界守卫、跨上下文的 type_compatible 全矩阵、限定符运算、
type_to_string 各类型分支、type_from_string 的数组/_BitInt/错误分支、decl 解析器的限定符/
嵌套声明符/错误路径、结构体布局、驻留引擎、常用算术转换）。

  列 1 宿主标准：gcc / clang 以 -std=c23 -pedantic -pedantic-errors -Wall -Wextra -Werror
                 （实现基线 C23 精选工程子集，ADR-45 v2；放行哪些特性由实现标准锁的禁用表决定）
                 编译并运行；clang 另加 ASan/UBSan。
  列 2 主路线  ：trirv_cc 编译（链接 guest libc/musl/rt，同 L3 自举的链接面），C VM 运行。
  列 3 第二列  ：tri-tcc（-nostdlib 口径同 trirv_arena_unit），C VM 运行。

验收：全部运行的输出与列 1 gcc 逐字节相同、0 FAIL、ASan/UBSan 零报告；三列编译 stderr
无出自自有文件的 warning。tri-tcc 未构建时列 3 显式报 SKIP（不计入 PASS）。

三列同源的写法约束（踩过的坑）：不用 __LINE__（写作时 trirv_cc 不支持；M2-3a B5 起支持，这里保持不动）、不用宏的 #参数字符串化
（trirv_cc 把它丢掉）、输出只用 %d/%s、不对限定符集合做 & | （三值目标上是逐 trit min/max
——trirv_type.c 的声明符解析器自己就因此丢过 const，2026-12-05 修）。覆盖率数字另见
tests/trirv_type_coverage.py。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401（模块路径引导——统一 sys.path）

ROOT = _bootstrap._R
UNIT = "tests/corpus/trirv_type_whitebox.c"
VM = os.path.join("vm", "bin", "trirv_vm")
TCC = os.path.join("tinycc", "trirv-tcc")
TCC_CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
              "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
              "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include", "-I", "cc"]
TCC_LIBS = ["cpp/c/port/tri_port_rt.c", "cc/trirv_libc.c", "cc/trirv_musl.c",
            "cpp/c/port_tcc/syscall_shim.c"]
OWNED = ("cc/trirv_type.c", "cc/trirv_type.h", UNIT)
TCC_KNOWN = ("cast between pointer and integer of different size",)
# 链接面与 L3 自举相同：libc + musl + rt（printf、strdup 都在 rt；不再链 stdio——与 rt 的 puts 重名）。
GUEST_LIBS = (("libc", "cc/trirv_libc.c", []), ("musl", "cc/trirv_musl.c", []),
              ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"]))
# -Wno-deprecated-declarations：macOS SDK 把 sprintf 标成 deprecated（告警出自系统头的声明，不是自有文件）。
STRICT = ["-std=c23", "-pedantic", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
          "-Wno-deprecated-declarations"]
ASAN = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]


def run(cmd, timeout=300):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout)


def owned_warnings(r, accept=()):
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
    out = {}

    # ---------- 列 1：宿主标准 ----------
    for name, cc, extra in (("gcc", "gcc", ["-O2"]), ("clang", "clang", ["-O2"]),
                            ("clang+ASan/UBSan", "clang", ASAN)):
        exe = os.path.join(d, "typeunit_" + str(len(out)))
        r = run([cc] + STRICT + extra + ["-I", "cc", UNIT, "-o", exe])
        check("列 1 %s 严格 -std=c23 零诊断编译（实现基线 C23 精选工程子集，ADR-45 v2）" % name,
              r.returncode == 0 and r.stdout == "" and r.stderr == "", r.stdout + r.stderr)
        if r.returncode != 0:
            continue
        v = run([exe])
        out[name] = v.stdout
        clean = (v.returncode == 0 and v.stderr == ""
                 and not any(ln.startswith("FAIL ") for ln in v.stdout.splitlines()))
        check("列 1 %s 运行：0 FAIL、stderr 为空" % name, clean,
              (v.stderr + "\n" + v.stdout)[-400:])
    ref = out.get("gcc", "")
    for name, text in out.items():
        if name != "gcc":
            check("输出与列 1 gcc 逐字节相同：%s" % name, text == ref, first_diff(ref, text))
    n_ck = 0
    for ln in ref.splitlines():
        if ln.startswith("checks: "):
            n_ck = int(ln.split()[1])
    check("列 1 gcc 输出以汇总行收尾（%d 项检查）" % n_ck, n_ck >= 270 and ref.endswith("type unit: PASS\n"), ref[-200:])

    # ---------- 列 2：trirv_cc ----------
    from _build_cache import build_host_cc
    cc = os.path.relpath(build_host_cc(), ROOT)
    libs = []
    for nm, src, extra in GUEST_LIBS:
        trvo = os.path.join(os.path.relpath(d, ROOT), nm + ".trvo")
        r = run([cc, src, trvo] + extra)
        check("列 2 trirv_cc 构建 guest %s" % nm, r.returncode == 0, r.stderr)
        libs += ["-l", trvo]
    trv = os.path.join(os.path.relpath(d, ROOT), "typeunit_cc.trv")
    r = run([cc, "-I", "cpp/c/port", "-I", "cc", UNIT, trv] + libs)
    check("列 2 trirv_cc 编译 Type 模块与单测（自有文件零警告）",
          r.returncode == 0 and not owned_warnings(r), r.stderr + "\n".join(owned_warnings(r)))
    if r.returncode == 0:
        v = run([VM, trv])
        e = cvm_exit(v.stderr)
        check("列 2 trirv_cc → C VM：exit 0 且输出与列 1 相同",
              e == 0 and v.stdout == ref, "exit=%s %s" % (e, first_diff(ref, v.stdout) or v.stderr[-200:]))

    # ---------- 列 3：tri-tcc ----------
    if not os.path.exists(os.path.join(ROOT, TCC)):
        print("SKIP 列 3 tri-tcc：%s 未构建（不计入 PASS）" % TCC)
    else:
        trv3 = os.path.join(os.path.relpath(d, ROOT), "typeunit_tcc.trv")
        r = run([TCC] + TCC_CFLAGS + [UNIT] + TCC_LIBS + ["-o", trv3], timeout=600)
        warn = owned_warnings(r, TCC_KNOWN)
        check("列 3 tri-tcc 编译 Type 模块与单测（自有文件零警告，指针↔整数类型级告警按已知口径放行）",
              r.returncode == 0 and not warn, (r.stdout + r.stderr)[-400:] + "\n".join(warn))
        if r.returncode == 0:
            v = run([VM, trv3])
            e = cvm_exit(v.stderr)
            check("列 3 tri-tcc → C VM：exit 0 且输出与列 1 相同",
                  e == 0 and v.stdout == ref,
                  "exit=%s %s" % (e, first_diff(ref, v.stdout) or v.stderr[-200:]))

    print("Type ADT 单元（三列同源）：%d PASS / %d FAIL（%d 项检查）" % (ok, bad, n_ck))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
