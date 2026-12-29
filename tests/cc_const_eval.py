#!/usr/bin/env python3
"""门禁：常量表达式折叠的 guest 列——自举编译器（VM 里的 stage1）求值带算术的 `_Static_assert`。

背景（2026-12-05，M2-1 的 L3 首跑挖出）：tests/corpus/c11_c23/01_static_assert.c 早就有
`_Static_assert(1 + 1 == 2)`，但共享语料只在宿主 trirv_cc 与 tri-tcc 上跑；guest 上的自举编译器
从没被要求求值带 + - * 的常量表达式。const_eval 用 (a+b) % M 回绕，M = 3^40 在 40-trit 字上是 0
——自举编译器一碰就除零（exit 136）。本门禁补上这一列。

oracle = 运行期的 VM：每个表达式同时编成「把每个字面量经不透明函数 id() 传入、在运行期算出来再
打印」的程序，强制真的在 VM 里做这次运算；然后要求
  · 宿主 trirv_cc 的编译期折叠（_Static_assert）与之一致，
  · guest stage1（宿主编译器现编）在 VM 里的编译期折叠与之一致，
  · 把断言取反（!=）时两列都必须以「static assertion failed」失败（求值器没有空转）。
三列任一不一致（含崩溃退出码）即 FAIL。tri-tcc 列不在此：回绕用例是 40-trit 目标模型语义。"""
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
SRC = os.path.join("cc", "cc.c")
LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
PINC = ["-I", "cpp/c/port"]

# 40-trit 平衡三进制（ADR-01 v2，VM 实测校准：3^39+3^39 = -3^39、(3^40-1)/2 + 1 = -(3^40-1)/2、3^40 = 0）
P20, P39, H = 3486784401, 4052555153018976267, 6078832729528464400
CASES = [
    ("add", "1 + 1"),
    ("sub_mul", "10 - 3 * 2"),
    ("neg", "-7 + 2"),
    ("paren", "(2 + 3) * (4 - 1)"),
    ("add_wrap_neg", "%d + %d" % (P39, P39)),
    ("h_plus_one", "%d + 1" % H),
    ("mul_double_h", "%d * 2" % H),
    ("mul_neg_double_h", "-%d * 2" % H),
    ("mul_pow20", "%d * %d" % (P20, P20)),   # 3^40：字模数，回绕为 0
    ("mul_wrap", "%d * 5" % P39),
    ("shift_small", "1 << 4"),
    ("shift_big", "1 << 39"),
    ("shift_back", "(1 << 39) >> 40"),
    ("and", "13 & 7"),
    ("or", "1 | 4"),
    ("xor", "6 ^ 3"),
    ("shift_overflow", "(1 << 39) << 1"),
    ("shift_out", "1 << 40"),
    ("tnot0", "~0"),
    ("tnot2", "~2"),
    ("tnot_neg", "~(-1)"),
    ("div", "7 / 2"),
    ("mod", "7 % 3"),
    ("neg_div", "-7 / 2"),
    ("mul_pow39", "%d * %d" % (P39, P39)),           # 3^78：字域回绕为 0；3^78 < 2^127，宿主 __int128 装得下
    ("shift_big2", "2 << 39"),                        # 最高 trit 为 2：按有符号字读为负
    ("or_big", "(4052555153018976267 << 1) | 1"),
    ("sub_wrap", "-%d - 1" % H),
    ("tnot7", "~7"),
]


def run(cmd, timeout=300, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, **kw)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-300:]) if detail else ""))

    d = _bootstrap.project_tmp("const_eval")
    os.makedirs(d, exist_ok=True)
    rel = lambda p: os.path.relpath(p, ROOT)  # noqa: E731
    cc = rel(build_host_cc())

    # guest stage1：宿主编译器现编一份；运行库 .trvo 同批构建
    libs = []
    for name, path, extra in LIBS:
        trvo = os.path.join(d, name + ".trvo")
        r = run([cc, path, rel(trvo)] + extra)
        check("A 构建 guest %s.trvo" % name, r.returncode == 0, r.stderr[-200:])
        libs += ["-l", rel(trvo)]
    stage1 = os.path.join(d, "stage1_const.trv")
    r = run([cc, SRC, rel(stage1), "-I", "cpp/c/port", "-I", "cc"] + libs)
    check("A 构建 guest stage1（trirv_cc 编译自身）", r.returncode == 0, r.stderr[-300:])

    for name, expr in CASES:
        rt_expr = re.sub(r"\d+", lambda m: "id(%s)" % m.group(0), expr)
        rt = os.path.join(d, "rt_%s.c" % name)
        with open(rt, "w") as f:
            f.write("int printf(const char*,...);\n"
                    "long long id(long long x){ return x; }\n"
                    "int main(void){ printf(\"%%lld\\n\", (long long)(%s)); return 0; }\n" % rt_expr)
        rt_trv = rt[:-2] + ".trv"
        r = run([cc, rel(rt), rel(rt_trv)] + PINC + libs)
        if r.returncode != 0:
            check("A 运行期程序 %s 编译" % name, False, r.stderr[-200:])
            continue
        v = run([VM, "-m", "50000000", rt_trv], timeout=120)
        m = re.search(r"^-?\d+$", (v.stdout or "").strip())
        if v.returncode != 0 or not m:
            check("A 运行期程序 %s 在 VM 里求值" % name, False, (v.stdout or "")[-80:] + (v.stderr or "")[-120:])
            continue
        val = int(m.group(0))
        for form, cond in (("ok", "=="), ("neg", "!=")):
            src = os.path.join(d, "ce_%s_%s.c" % (name, form))
            with open(src, "w") as f:
                f.write('_Static_assert((%s) %s (%d), "%s");\nint main(void){ return 0; }\n'
                        % (expr, cond, val, name))
            out = src[:-2] + "_host.trv"
            rh = run([cc, rel(src), rel(out)] + PINC)
            want = 0 if form == "ok" else 1
            check("宿主 %s：%s（折叠值 %d）" % (name, "编得过" if form == "ok" else "取反必红", val),
                  rh.returncode == want and (form == "ok" or "static assertion failed" in rh.stderr),
                  "rc=%d %s" % (rh.returncode, rh.stderr[-160:]))
            # 断言程序不需要运行库：不挂 .trvo（导入三份运行库本身就要上亿步）
            g = run([VM, "-m", "500000000", rel(stage1), "--", rel(src), rel(src[:-2] + "_guest.trv")] + PINC,
                    timeout=120)
            check("guest %s：%s" % (name, "编得过" if form == "ok" else "取反必红"),
                  g.returncode == want, "rc=%d %s" % (g.returncode, (g.stdout + g.stderr)[-160:]))

    print("常量表达式折叠（宿主 + guest 对运行期 VM）：", "%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
