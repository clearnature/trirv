#!/usr/bin/env python3
"""DEF-ENUM-SHADOW-01 红锁（W4.1d A 轨独立缺陷批；2026-12-24）。

缺陷：`enum { N = 4 };` 之后，函数里同名局部变量/形参 `int N = 3;` 并不遮蔽枚举常量——
`parse_primary`（cc/cc.c:3405 附近）与 `named_const`（:2748 附近）查枚举常量只看 SK_ENUMC 一类、
无视内层同名普通标识符。标准依据：枚举常量是普通标识符（C11 6.2.3 p441），内层声明遮蔽外层（6.2.1
p8–9）。基线：`int f(void){ int N = 3; return N; }` VM 两轨都返 4（宿主 3）——静默错编、无诊断。

修复（diffid 中性）：新增 `is_enum_const_visible(name)`——普通标识符命名空间从 SYM.SE 栈顶往下第一个
同名的非标签条目必须是 SK_ENUMC；两处查找先过可见性。`named_const` 属常量折叠/静态初值通道，单跑
`parse_primary` 修不全，必须一起改。

判据（每个形态三列：宿主 clang 退出码 = 手算；模式 0 / IR 两轨 VM 退出码 = 手算；两轨 .trvo 逐字节相同）：
  S1 shadow_local / S2 shadow_param / S3 shadow_plus / S4 shadow_nested_block / S5 outer_after_block /
  S6 shadow_array_dim / S7 enum_not_shadowed（正向：未被遮蔽的枚举常量照常展开）/ S8 mixed_consts
  D 修复点锚点：`is_enum_const_visible` 定义恰一次 + 两处查找都过可见性。
--red：变异① is_enum_const_visible 恒 0（正向形态与遮蔽形态一起错）；变异② 恒 1（遮蔽形态错）。
用法：python3 tests/hir_enum_shadow.py [--red]    环境变量 TRV_HIR_CC 可指定被测编译器
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401
import _ccsrc
from _build_cache import build_host_cc
from _hir_probe import CC_SRC, hcompile, gcompile, make_emit, one_line, rd, red_with_mutations, rel, vm_exit

ROOT = _bootstrap._R
INC = ["-I", "cpp/c/port", "-I", "cc", "-I", "cpp/c"]
HELPER = "static int is_enum_const_visible(const char *name){"

# (tag, 源码, 手算退出码)
SHAPES = [
    ("shadow_local",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    int N = 3;\n    return N;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 3),
    ("shadow_param",
     "enum { N = 4 };\n"
     "int f(int N)\n{\n    return N * 2;\n}\n"
     "int main(void)\n{\n    return f(3);\n}\n", 6),
    ("shadow_plus",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    int N = 3;\n    return N + 10;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 13),
    ("shadow_nested_block",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    int a;\n    {\n        int N = 2;\n        a = N;\n    }\n    return a;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 2),
    ("outer_after_block",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    int a;\n    {\n        int N = 9;\n        a = N;\n    }\n    return a + N;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 13),
    ("shadow_array_dim",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    int N = 3;\n    int a[N];\n    a[0] = 1;\n    return a[0] + N;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 4),
    ("enum_not_shadowed",
     "enum { N = 4 };\n"
     "int f(void)\n{\n    return N;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 4),
    ("mixed_consts",
     "enum { N = 4, M = 5 };\n"
     "int f(void)\n{\n    int N = 1;\n    return N + M;\n}\n"
     "int main(void)\n{\n    return f();\n}\n", 6),
]


def _shape(cc, d, shape):
    tag, src, expect = shape
    stem = os.path.join(d, "s_" + tag)
    csrc = stem + ".c"
    with open(csrc, "w") as fp:
        fp.write(src)
    exe = stem + ".host"
    hr = hcompile([rel(csrc), "-o", exe])
    host = subprocess.run([exe], capture_output=True).returncode if hr.returncode == 0 else None
    herr = "" if hr.returncode == 0 else one_line(hr.stderr, 200)
    exits, trvs, err = [], [], ""
    for mode in (0, 1):
        trv = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, ["-I", "cpp/c/port", rel(csrc), rel(trv)], mode)
        if r.returncode != 0:
            err = "mode%d 编不过: %s" % (mode, one_line(r.stderr, 240))
            break
        exits.append(vm_exit(trv))
        trvs.append(rd(trv) if os.path.exists(trv) else b"")
    same = len(trvs) == 2 and trvs[0] == trvs[1]
    return tag, host, herr, exits, same, err, expect


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    for shape in SHAPES:
        tag, host, herr, exits, same, err, expect = _shape(cc, d, shape)
        emit("S %s 宿主/模式0/IR 三列退出码 = 手算 %d 且两轨逐字节相同" % (tag, expect),
             not err and host == expect and exits == [expect, expect] and same,
             err or herr or "host=%r exits=%r bytes=%s" % (host, exits, "same" if same else "DIFF"))
    s = _ccsrc.read_unity(CC_SRC)
    # A-2 enum-VLA 落地后 is_enum_const_visible 多一处消费（is_vla_decl_ahead 的 is_enum_const_visible(only)）——
    # 助手定义仍恰一次、两处枚举常量查找仍都过可见性；is_vla 那处由 tests/hir_enum_vla.py 的 D 锚点钉。
    n_anchor = s.count("is_enum_const_visible(name)?sym_find_top(name,SK_ENUMC):NULL;")
    emit("D 修复点锚点：可见性助手恰一次 + 两处查找都过可见性",
         s.count(HELPER) == 1 and n_anchor == 2 and "for(i=SYM.NSE-1;i>=0;i--){\n        int k=SYM.SE[i].kind;" in s,
         "helper=%d lookups=%d" % (s.count(HELPER), n_anchor))


MUT_LINE = "        if(k!=SK_TAG&&!strcmp(SYM.SE[i].name,name)) return k==SK_ENUMC;\n"
MUT_TARGET = "cc/fe_c/fe_c.c"
MUT_NEVER = [dict(tag="is_enum_const_visible 恒 0（正向枚举常量也不再展开）", target=MUT_TARGET,
                  subs=[(MUT_LINE, MUT_LINE.replace("return k==SK_ENUMC;", "return 0; /* MUT */"))])]
MUT_ALWAYS = [dict(tag="is_enum_const_visible 恒 1（忽略同名变量遮蔽）", target=MUT_TARGET,
                   subs=[(MUT_LINE, MUT_LINE.replace("return k==SK_ENUMC;", "return 1; /* MUT */"))])]


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT_NEVER, "S", src=CC_SRC, sub="red_enum_shadow_never")
    red_with_mutations(d, emit, run_all, MUT_ALWAYS, "S", src=CC_SRC, sub="red_enum_shadow_always")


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
        print("DEF-ENUM-SHADOW-01 枚举常量遮蔽三列红锁：%d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
    print("RESULT PASS %d / FAIL %d" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
