#!/usr/bin/env python3
"""W4.1d A-2 enum-VLA 红锁（RFC-M4-07 方案 A · 最窄规则；2026-12-24）。

现象（S28-0）：`enum { IR_MAXARGS = 64 }; int args[IR_MAXARGS];` 这种「维度恰好是一个枚举常量」的局部
数组，被 C 前端的前瞻 is_vla_decl_ahead（cc/cc.c，函数起于 :4977，判别在 :5014）当成运行期 VLA，
于是走 legacy VLA 路径、被 HIR 准入拒绝而回退。A-2 落地前残余回退 13 = `_Complex` 7 + enum-VLA 6；
W4.1d A1 后 `_Complex` 转解析期显式拒绝，残余回退清零。
同族症状：`int a[N], b[M];` 在基线上直接 `expect ';' got ','`（VLA 入口只收一个声明符）。

修复点事实（对码，订正蓝图 §4.1 #2 的位置笔误）：6 个目标函数**住在** cpp/c，但**解析它们的是
cc/cc.c 的 C 前端**——cpp/c 没有自己的 C parser（`grep -rn "is_vla\\|vla_decl" cpp/c` 为空）。
最窄修复 = 维度恰好是「一个当前可见的枚举常量」才算定长；`N + 1`、被同名变量遮蔽、混有变量、sizeof
一律照旧走 VLA。what-if 实测（宿主编译器）：6/6 翻转、cc.c 自身 1,034 函数 HIRFN 分布逐行不变、
61 个编译单元里恰好 2 个产物变化（cpp_ir_expr.c / cpp_ir_stmt.c）→ diffid 冻结基线须为这 2 个输入前移。

判据：
A 两个目标文件（cpp_ir_expr.c / cpp_ir_stmt.c）：两轨 .trvo 逐字节相同。
B 6 个目标函数 HIRFN=1。
C 形态矩阵 11 格：宿主 clang / 模式 0 / IR 三列退出码 = 手算，两轨逐字节相同，被测函数 HIRFN 如钉
  （7 格定长 = 1；4 格保守边界 = 0：真 VLA、N+1、被同名变量遮蔽、N*k）。
D 源码锚点：修复点恰一次（is_enum_const_visible(only)）。
改前必红：A 的 two_declarators 格（基线编不过）、B 全 0、C 的定长格 HIRFN=0、D 锚点缺失。
--red 变异自证（修复落地后才能跑）：is_enum_const_visible 恒 0 → ABC 红；命中即算常量（忽略遮蔽）→ C 红。
用法：python3 tests/hir_enum_vla.py [--red]      环境变量 TRV_HIR_CC 可指定被测编译器（变体验证用）。
"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
import _ccsrc
from _build_cache import build_host_cc
from _hir_probe import CC_SRC, collector, gcompile, hcompile, make_emit, one_line, rd, red_with_mutations, rel, stats, vm_exit

ROOT = _bootstrap._R
INC = ["-I", "cpp/c/port", "-I", "cc", "-I", "cpp/c"]
TARGET_FNS = {
    "cpp/c/cpp_ir_expr.c": ["ir_call"],
    "cpp/c/cpp_ir_stmt.c": ["ir_ctor_after_new", "ir_hoist_one", "ir_stmt1", "ir_emit_thunks", "ir_emit_ctors"],
}
ANCHOR = "is_enum_const_visible(only)"

# (tag, 源码, 宿主手算退出码, 被测函数, 期望 HIRFN)
SHAPES = [
    ("enum_dim_scalar",
     "enum { N = 64 };\n"
     "int f(void)\n{\n    int a[N];\n\n    a[0] = 1;\n    return a[0];\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 1, "f", 1),
    ("enum_dim_last_elem",
     "enum { N = 64 };\n"
     "int f(void)\n{\n    int a[N];\n    int i;\n\n    for (i = 0; i < N; i++) a[i] = i;\n    return a[N - 1];\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 63, "f", 1),
    ("enum_dim_block_scope",
     "int f(void)\n{\n    enum { K = 5 };\n    int a[K];\n\n    a[0] = 4;\n    return a[0] + K;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 9, "f", 1),
    ("enum_dim_typedef_enum",
     "typedef enum { M = 6 } E;\n"
     "int f(void)\n{\n    int a[M];\n\n    a[M - 1] = 2;\n    return a[M - 1];\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 2, "f", 1),
    ("enum_dim_file_and_local",
     "enum { N = 8 };\n"
     "int g[N];\n"
     "int f(void)\n{\n    int b[N];\n\n    b[0] = g[0] + 3;\n    return b[0];\n}\n"
     "int main(void)\n{\n    g[0] = 4;\n    return f();\n}\n", 7, "f", 1),
    ("enum_dim_two_declarators",
     "enum { N = 3, M = 7 };\n"
     "int f(void)\n{\n    int a[N], b[M];\n\n    a[0] = 1;\n    b[0] = 2;\n    return a[0] + b[0] + N + M;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 13, "f", 1),
    ("enum_dim_char_array",
     "enum { N = 5 };\n"
     "int f(void)\n{\n    char s[N];\n\n    s[0] = 'A';\n    s[N - 1] = 0;\n    return s[0] + s[N - 1];\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 65, "f", 1),
    ("vla_true_runtime",
     "int f(int n)\n{\n    int a[n];\n\n    a[0] = n;\n    return a[0];\n}\n"
     "int main(void)\n{\n    return f(3);\n}\n", 3, "f", 0),
    ("enum_dim_expr_plus_one",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    int a[N + 1];\n\n    a[N] = 6;\n    return a[N];\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 6, "f", 0),
    ("enum_shadowed_by_local",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    int N = 3;\n    int a[N];\n\n    a[0] = 9;\n    return a[0] + N;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 12, "f", 0),
    ("enum_dim_times_var",
     "enum { N = 4 };\n"
     "int f(int k)\n{\n    int a[N * k];\n\n    a[0] = k;\n    return a[0];\n}\n"
     "int main(void)\n{\n    return f(5);\n}\n", 5, "f", 0),
]


def _target(cc, d, path):
    stem = os.path.join(d, "t_" + os.path.basename(path).replace(".c", ""))
    blobs, err, st = [], "", {}
    for mode in (0, 1):
        trvo = "%s_%d.trvo" % (stem, mode)
        r = gcompile(cc, INC + [rel(os.path.join(ROOT, path)), rel(trvo)], mode)
        if r.returncode != 0:
            err = "mode%d 编不过: %s" % (mode, one_line(r.stderr, 260))
            break
        if mode == 1:
            st = stats(r.stderr or "")
        blobs.append(rd(trvo) if os.path.exists(trvo) else b"")
    return path, st, blobs, err


def _shape(cc, d, shape):
    tag, src, expect, pin, want = shape
    stem = os.path.join(d, "s_" + tag)
    csrc = stem + ".c"
    with open(csrc, "w") as fp:
        fp.write(src)
    exe = stem + ".host"
    hr = hcompile([rel(csrc), "-o", exe])
    host = subprocess.run([exe], capture_output=True).returncode if hr.returncode == 0 else None
    herr = "" if hr.returncode == 0 else one_line(hr.stderr, 200)
    trvs, exits, st, err = [], [], {}, ""
    for mode in (0, 1):
        trv = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, ["-I", "cpp/c/port", rel(csrc), rel(trv)], mode)
        if r.returncode != 0:
            err = "mode%d 编不过: %s" % (mode, one_line(r.stderr, 240))
            break
        if mode == 1:
            st = stats(r.stderr or "")
        exits.append(vm_exit(trv))
        trvs.append(rd(trv) if os.path.exists(trv) else b"")
    same = len(trvs) == 2 and trvs[0] == trvs[1]
    return tag, host, herr, exits, st, same, err, expect, pin, want


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        tres = list(ex.map(lambda p: _target(cc, d, p), sorted(TARGET_FNS)))
        sres = list(ex.map(lambda s: _shape(cc, d, s), SHAPES))
    for path, st, blobs, err in tres:
        emit("A %s 两轨 .trvo 逐字节相同" % path, len(blobs) == 2 and blobs[0] == blobs[1] and not err,
             err or "两轨字节不同")
        for fn in TARGET_FNS[path]:
            emit("B %s:%s HIRFN=1（A-2 目标）" % (path, fn), st.get(fn) == 1,
                 "实际 HIRFN=%r%s" % (st.get(fn), (" " + err) if err else ""))
    for tag, host, herr, exits, st, same, err, expect, pin, want in sres:
        emit("C %s 宿主/模式0/IR 三列退出码 = 手算 %d 且两轨逐字节相同" % (tag, expect),
             not err and host == expect and exits == [expect, expect] and same,
             err or herr or "host=%r exits=%r bytes=%s" % (host, exits, "same" if same else "DIFF"))
        emit("C %s 被测函数 %s HIRFN=%d" % (tag, pin, want), st.get(pin) == want,
             "实际 HIRFN=%r%s" % (st.get(pin), (" " + err) if err else ""))
    n = _ccsrc.read_unity(CC_SRC).count(ANCHOR)
    emit("D 修复点锚点恰一次：%s" % ANCHOR, n == 1, "出现 %d 次" % n)


MUT_LINE = "        if(k!=SK_TAG&&!strcmp(SYM.SE[i].name,name)) return k==SK_ENUMC;\n"
MUT_TARGET = "cc/fe_c/fe_c.c"
MUT_ADMIT = [dict(tag="is_enum_const_visible 恒 0（退回 S28：枚举常量维度仍判运行期）", target=MUT_TARGET,
                  subs=[(MUT_LINE, MUT_LINE.replace("return k==SK_ENUMC;", "return 0; /* MUT */"))])]
MUT_SHADOW = [dict(tag="命中即算枚举常量（忽略同名变量遮蔽）", target=MUT_TARGET,
                   subs=[(MUT_LINE, MUT_LINE.replace("return k==SK_ENUMC;", "return 1; /* MUT */"))])]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_ADMIT, "ABC", src=CC_SRC, sub="red_enum_vla_admit")
    red_with_mutations(d, emit, run_all, MUT_SHADOW, "C", src=CC_SRC, sub="red_enum_vla_shadow")


def main():
    d = _bootstrap.run_dir()
    rows = []
    emit = make_emit(rows)
    if "--red" in sys.argv:
        print("== 变异自证（被测源码 %s）==" % CC_SRC)
        red(d, emit)
    else:
        cc = os.environ.get("TRV_HIR_CC") or build_host_cc()
        run_all(rel(cc) if os.path.isabs(cc) else cc, d, emit)
        print("W2.2-S28 / W4.1d A-2 enum-VLA 三列红锁：%d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
    print("RESULT PASS %d / FAIL %d" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
