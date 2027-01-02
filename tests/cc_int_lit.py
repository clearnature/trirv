#!/usr/bin/env python3
"""DEF-INT-LIT-01：整数字面量在进入目标字值域前必须拒绝溢出（三进制口径）。

TriRV 的字是 40 trit / 8 tryte；一个 tryte 3^5=243 个值。整字最大无符号值是
40 trit 全 2，即 3^40-1；第一个越界值是 3^40（需要 41 trit）。平台的第二原生进制是
十二进制：12^17 仍在字域内，12^18 已越过 3^40。

C 源里的整数字面量只能写成十进制 / 八进制 / 十六进制 / 二进制文本（C23 6.4.4 的拼写），
这些文本是目标值的**转写**，不是判据；本锁的边界与期望一律按 trit 数、3 的幂与 12 的幂定义。
宿主容器不能代替目标字域：unsigned __int128 只容纳到 3^80，3^81 起本身回绕，
所以每次乘加前都必须按 3^40-1 预检。

ADR-65（D-21b，2027-01-02）在此之上补四段域与后缀口径：ULL 上限 2^63-1；
LL 有符号上限 2^62-1；L/UL 走原生 40-trit 域（3^40-1 合法）；无后缀/其他
字面量仍按 3^40-1 字的字域。越界统一报 literal overflow。

用法：python3 tests/cc_int_lit.py [--red]
环境变量 TRV_INTLIT_CC / TRV_INTLIT_CC_SRC 可指定被测二进制 / 源码。
"""
import hashlib
import os
import shutil
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, unity_deps

ROOT = _bootstrap._R
CC_SRC = os.environ.get("TRV_INTLIT_CC_SRC") or os.path.join(ROOT, "cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
MARK = "literal overflow"
WORD = 3 ** 40            # 第一个越界值（41 trit）
MAX_WORD = WORD - 1       # 40 trit 全 2
ULL_MAX = (1 << 63) - 1   # ADR-65 E1 上界（unsigned long long 精确域）
LL_MAX = (1 << 62) - 1    # ADR-65 E0 上界（signed long long 精确域）
MAX_PRECHECK = "if(uv > (litlim-ud)/ub){ ovf=1; }"
# 宿主 unsigned __int128 的容量边界（trit）：3^80 装得下，3^81 起回绕
HOST_TRIT_CAP = 80
# 历史泄漏形态：39 个十进制数字 ≈ 82 trit，宿主编译器累加回绕后小于字域而静默接受
LEAK_TEXT = "9" * 39


def _group3(v):
    s = str(v)
    out = []
    while s:
        out.append(s[-3:])
        s = s[:-3]
    return "'".join(reversed(out))


VALID_RUN = [
    ("3^39（39 trit 的 3 的幂，字域内）", str(3 ** 39), (3 ** 39) % 251, "run"),
    ("3^39 数字分隔符拼写", _group3(3 ** 39), (3 ** 39) % 251, "run"),
    ("12^17（十二进制幂，字域内）", str(12 ** 17), (12 ** 17) % 251, "run"),
    ("40 trit 全 2（无符号上界 3^40-1；有符号读数即 -1）", str(MAX_WORD), MAX_WORD % 251, "urun"),
    ("2^63-1（ULL 精确域上界；E1）", "%dULL" % ULL_MAX, ULL_MAX % 251, "urun"),
    ("2^62-1（LL 有符号精确域上界；E0）", "%dLL" % LL_MAX, LL_MAX % 251, "run"),
]
VALID_COMPILE = [
    ("12^17_ull", "%dULL" % (12 ** 17)),
    ("40_trit_all_2_long", "%dL" % MAX_WORD),
    ("40_trit_all_2_ul", "%dUL" % MAX_WORD),
    ("2^62-1_ll", "%dLL" % LL_MAX),
    ("2^63-1_ull", "%dULL" % ULL_MAX),
]
INVALID = [
    ("3^40（41 trit，首个越界）", str(WORD)),
    ("12^18（十二进制越过 3^40）", str(12 ** 18)),
    ("3^81（宿主 __int128 容量边界外）", str(3 ** 81)),
    ("3^128（137 trit，远超宿主容器）", str(3 ** 128)),
    ("82 trit 的十进制拼写（历史泄漏形态）", LEAK_TEXT),
    ("3^40 的十六进制拼写", "0x%xULL" % WORD),
    ("3^40 的二进制拼写", "0b%sULL" % bin(WORD)[2:]),
    ("3^40 的八进制拼写", "0%sULL" % oct(WORD)[2:]),
    ("3^40-1 的 ULL 后缀（E2 超 uint63）", "%dULL" % MAX_WORD),
    ("2^63-1 的 LL 后缀（E1 有符号边界）", "%dLL" % ULL_MAX),
    ("2^62 的 LL 后缀（E1 有符号精确域外）", "%dLL" % (LL_MAX + 1)),
    ("2^63 的 ULL 后缀（E2 上界外）", "%dULL" % (ULL_MAX + 1)),
]
SUFFIX_TYPES = [
    ("L -> long", "1L", 1),
    ("UL -> unsigned long", "1UL", 2),
    ("LL -> long long", "1LL", 3),
    ("ULL -> unsigned long long", "1ULL", 4),
]


def compile_source(cc, scratch, name, literal, mode):
    src = os.path.join(scratch, name + ".c")
    out = os.path.join(scratch, name + ".trv")
    if os.path.exists(out):
        os.remove(out)
    if mode == "run":
        body = "int main(void){ long long n=%s; return (int)(n %% 251); }\n" % literal
    elif mode == "urun":
        # 40 trit 全 2 在目标有符号语义下是 -1；上界读数必须按无符号类型取
        body = "int main(void){ unsigned long long n=%s; return (int)(n %% 251); }\n" % literal
    elif mode == "compile":
        body = "unsigned long long n=%s; int main(void){ (void)n; return 0; }\n" % literal
    elif mode == "type":
        body = ("int main(void){ return _Generic(%s, long:1, unsigned long:2, "
                "long long:3, unsigned long long:4, default:5); }\n" % literal)
    else:
        body = "int main(void){ volatile unsigned long long n=%s; return (int)(n == 0); }\n" % literal
    with open(src, "w") as f:
        f.write(body)
    r = subprocess.run([cc, os.path.relpath(src, ROOT), os.path.relpath(out, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                       text=True, timeout=180)
    return r.returncode, (r.stderr or "") + (r.stdout or ""), out


def vm_exit(path):
    r = subprocess.run([VM, "-m", "50000000", os.path.relpath(path, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    for line in r.stderr.splitlines():
        if "exit=" in line:
            return int(line.split("exit=")[-1].split()[0]) & 0xFF
    return None


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def build_mutant(src_text, scratch):
    if src_text.count(MAX_PRECHECK) != 1:
        return None, "预乘边界锚命中 %d 次，应为 1" % src_text.count(MAX_PRECHECK)
    mutated = src_text.replace(MAX_PRECHECK, "if(0){ ovf=1; }", 1)
    if mutated == src_text:
        return None, "变异未改变源码"
    root = os.path.join(scratch, "mut")
    mut_src = _ccsrc.build_mutated_tree(root, mutated, original=src_text, entry=CC_SRC)
    exe = os.path.join(root, "cc_intlit_mut")
    build = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", root] + HOST_STDCKDINT_INC
                           + ["-o", exe, mut_src], cwd=ROOT,
                           capture_output=True, text=True, timeout=600)
    if build.returncode != 0 or not os.path.exists(exe):
        return None, "变异编译失败：" + (build.stderr or build.stdout)[-240:]
    return exe, ""


def main():
    cc = os.environ.get("TRV_INTLIT_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    checks = []

    def check(name, ok, detail=""):
        checks.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", name,
                           (": " + str(detail).replace("\n", " ")[-240:]) if not ok else ""))

    check("判据：3^39 与 12^17 在 40-trit 字域内，3^40 与 12^18 越界",
          3 ** 39 < WORD and 12 ** 17 < WORD <= 12 ** 18 and MAX_WORD == WORD - 1)
    check("判据：宿主容器只到 3^%d（3^%d 起回绕，故预检不可省）"
          % (HOST_TRIT_CAP, HOST_TRIT_CAP + 1),
          3 ** HOST_TRIT_CAP <= 2 ** 127 < 3 ** (HOST_TRIT_CAP + 1))
    for name, lit, want, mode in VALID_RUN:
        rc, msg, out = compile_source(cc, scratch, "valid_%d" % len(checks), lit, mode)
        ok = rc == 0 and os.path.exists(out)
        check("合法 %s 编译成功" % name, ok, msg[-240:])
        if ok:
            got = vm_exit(out)
            check("合法 %s VM 值等于 Python 精确判据" % name, got == want,
                  "exit=%r want=%d" % (got, want))
    for name, lit in VALID_COMPILE:
        rc, msg, out = compile_source(cc, scratch, "valid_" + name, lit, "compile")
        check("合法字域值 %s 仍可编译" % name, rc == 0 and os.path.exists(out), msg[-240:])
    for name, lit, want in SUFFIX_TYPES:
        rc, msg, out = compile_source(cc, scratch, "type_%d" % len(checks), lit, "type")
        ok = rc == 0 and os.path.exists(out) and vm_exit(out) == want
        check("后缀矩阵 %s 类型关联=%d" % (name, want), ok,
              "rc=%r exit=%r diag=%s" % (rc, vm_exit(out) if os.path.exists(out) else None,
                                         msg[-180:]))
    for name, lit in INVALID:
        rc, msg, out = compile_source(cc, scratch, "invalid_" + str(len(checks)), lit, "reject")
        check("越界 %s 明确报 literal overflow" % name,
              rc != 0 and MARK in msg, "rc=%d artifact=%s diag=%s" %
              (rc, os.path.exists(out), msg[-180:]))
        check("越界 %s 不产出 .trv" % name, not os.path.exists(out), out)

    if "--red" in sys.argv:
        text = _ccsrc.read_unity(CC_SRC)
        mutant, why = build_mutant(text, scratch)
        check("M1 变异编译器构建成功", mutant is not None, why)
        if mutant:
            ref = os.environ.get("TRV_INTLIT_CC") or build_host_cc()
            check("M1 变异编译器与原样二进制不同", sha(mutant) != sha(ref))
            good_src = str(3 ** 39)
            rr, _, rout = compile_source(ref, scratch, "red_good_ref", good_src, "run")
            mr, _, mout = compile_source(mutant, scratch, "red_good_mut", good_src, "run")
            good_equal = (rr == 0 and mr == 0 and os.path.exists(rout) and os.path.exists(mout)
                          and open(rout, "rb").read() == open(mout, "rb").read()
                          and vm_exit(rout) == vm_exit(mout) == (3 ** 39) % 251)
            check("M1 合法 3^44 在原样/变异体产物与运行值一致", good_equal)
            br, bmsg, bout = compile_source(ref, scratch, "red_bad_ref", LEAK_TEXT, "reject")
            mr, _, mout = compile_source(mutant, scratch, "red_bad_mut", LEAK_TEXT, "reject")
            bad_red = (br != 0 and MARK in bmsg and not os.path.exists(bout)
                       and mr == 0 and os.path.exists(mout) and vm_exit(mout) is not None)
            check("M1 关掉预乘守卫后 82 trit 文本泄漏并能运行", bad_red,
                  "ref_rc=%d mut_rc=%d mut_artifact=%s" % (br, mr, os.path.exists(mout)))

    passed = sum(checks)
    print("integer literal range lock: RESULT PASS %d / FAIL %d" %
          (passed, len(checks) - passed))
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
