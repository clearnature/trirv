#!/usr/bin/env python3
"""UNKNOWN 卫生 + (char) 窄化三列红锁。

背景（W2.2-S10 后五片半诊断发现）：
  · `cpp/c/port/string.h` 缺 `strdup` 原型（`cpp/c/port_tcc/string.h` 与 `port_rt.c` 都有）：
    `cc/*.c` / `cpp/c/*.c` 里大量调 `strdup` 的函数被 `hir_call_fast_ok#8` 的 `is_known_fn` 拒收
    （UNKNOWN 类 108 个函数里 98 个体内直接有 `strdup`）。补 `char *strdup(const char *)` 原型后
    探针实测 +79（IR 1,841 → 1,920 = 83.7%）。
  · 新翻转的 `cpp/c/cpp_lexer.c::cpp_lex` 暴露既有 IR 隐藏缺陷：legacy `eval_cast` 对目标是
    `TY_CHAR` 的显式强转无条件 `mod_floor_imm(d,243)`（即使源已是 char 系窄类型）；HIR 路径按
    `hir_conv_classify` 把 char→char / uchar→char / bool→char 判成 `H_CONV_NONE`，发射器直接
    透传、少一条 `REMU 243`——值在 0..242 时退出码碰巧相同，两轨字节不同。`(char)ptr` 的
    PTRINT 路径同样漏 mod。修法：`hr_lower` 的 N_CAST 对目标 `TY_CHAR` 把 NONE/PTRINT 改判
    `H_CONV_TRUNC`（发射器已有 mod 分支），X1 `ir_conv_kind` 镜像；不改语义分类表。

本锁：4 个窄源类型（char / unsigned char / signed char / _Bool）× 3 形态（return / 局部初始化 /
算术后） = 12 格 + short / int 对照 2 格 + `strdup` 原型格 1 格。每格宿主 clang / 模式 0 / IR
三列退出码 + 两轨 `.trv` 逐字节相同 + HIRFN 防真空；HEAD 上 13 FAIL，落地全绿；--red 变异必红。
用法：python3 tests/hir_char_cast.py [--red]
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

import _bootstrap  # noqa: F401
from _hir_probe import (gcompile, hcompile, red_with_mutations, rel, run_suite, runtime_objects, stats, vm_exit)

# (名, 类型, 形参值, return 期望, init 期望, arith 期望)
TYPES = [
    ("char", "char", 65, 65, 65, 66),
    ("uchar", "unsigned char", 65, 65, 65, 66),
    ("schar", "signed char", 65, 65, 65, 66),
    ("bool", "_Bool", 1, 1, 1, 2),
]
CONTROLS = [
    ("short", "short", 65, 65),
    ("int", "int", 65, 65),
]
SHAPES = []
for tag, ty, val, er, ei, ea in TYPES:
    SHAPES.append(("ret_" + tag, ty, val, "return (char)x;", er))
    SHAPES.append(("init_" + tag, ty, val, "char c = (char)x; return c;", ei))
    SHAPES.append(("arith_" + tag, ty, val, "int r = ((char)x) + 1; return r;", ea))
for tag, ty, val, er in CONTROLS:
    SHAPES.append(("ret_" + tag, ty, val, "return (char)x;", er))


def make_src(ty, body, val):
    return "int f(%s x)\n{\n    %s\n}\nint main(void)\n{\n    return f(%d);\n}\n" % (ty, body, val)


STRDUP_SRC = (
    "#include <string.h>\n"
    "int f(const char *s)\n{\n    char *p = strdup(s);\n    return p[0];\n}\n"
    "int main(void)\n{\n    return f(\"A\");\n}\n"
)


def cell(cc, d, shape, rts):
    """一格：宿主 / 模式 0 / IR 三列编译实跑 + 两轨字节比对 → (tag, host, exits, built, bytes_same, pinned, detail)。"""
    tag, ty, val, body, expect = shape
    stem = os.path.join(d, "s_" + tag)
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(make_src(ty, body, val))
    hr = hcompile([rel(src), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    exits, fn, built, blobs = {}, {}, True, {}
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, [rel(src), rel(exe)], mode)
        built = built and r.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
        blobs[mode] = open(exe, "rb").read() if os.path.exists(exe) else None
    built = built and exits[0] is not None and exits[1] is not None
    same = blobs.get(0) is not None and blobs.get(0) == blobs.get(1)
    return tag, host, exits, built, same, fn.get("f") == 1, "HIRFN f=%r" % fn.get("f")


def cell_strdup(cc, d, rts):
    tag = "strdup_proto"
    stem = os.path.join(d, "s_" + tag)
    src, hs = stem + ".c", stem + ".host"
    with open(src, "w") as fp:
        fp.write(STRDUP_SRC)
    hr = hcompile([rel(src), "-o", hs])
    host = subprocess.run([hs], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    gflags = ["-I", "cpp/c/port"] + sum([["-l", rts[n]] for n in ("libc", "musl", "rt") if rts and n in rts], [])
    exits, fn, built, blobs = {}, {}, True, {}
    for mode in (0, 1):
        exe = "%s_%d.trv" % (stem, mode)
        r = gcompile(cc, gflags + [rel(src), rel(exe)], mode)
        built = built and r.returncode == 0
        if mode == 1:
            fn = stats(r.stderr or "")
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
        blobs[mode] = open(exe, "rb").read() if os.path.exists(exe) else None
    built = built and exits[0] is not None and exits[1] is not None
    same = blobs.get(0) is not None and blobs.get(0) == blobs.get(1)
    return tag, host, exits, built, same, fn.get("f") == 1, "HIRFN f=%r" % fn.get("f")


MUT = [
    dict(tag="撤掉 (char) 目标 NONE/PTRINT 改判 TRUNC（回退隐藏缺陷）",
         subs=[("        if(nt&&type_kind(nt)==TY_CHAR&&(kind==H_CONV_NONE||kind==H_CONV_PTRINT)) kind=H_CONV_TRUNC;\n",
                "")]),
]


def run_all(cc, d, emit):
    os.makedirs(d, exist_ok=True)
    rts, err = runtime_objects(cc, d)
    emit("0 三个运行库对象（模式 0）编译成功", rts is not None, err)
    jobs = [(s, False) for s in SHAPES] + [(None, True)]
    n = {"A": [0, 0], "B": [0, 0]}

    def jd(name, ok, detail=""):
        emit(name, ok, detail, quiet=True)
        return bool(ok)

    def one(job):
        s, isdup = job
        if isdup:
            return cell_strdup(cc, d, rts)
        return cell(cc, d, s, rts)

    with ThreadPoolExecutor(max_workers=4) as pool:
        for (job, res) in zip(jobs, pool.map(one, jobs)):
            tag, host, exits, built, same, pinned, detail = res
            expect = 65 if tag == "strdup_proto" else (job[0][4] if job[0] else 0)
            oks = []
            oks.append(jd("A %s 宿主 clang 编译并运行，退出码 = 手算期望 %d" % (tag, expect), host == expect,
                          "宿主=%r 期望=%r" % (host, expect)))
            oks.append(jd("A %s 两轨各编出可执行产物并在 VM 里跑完" % tag, built,
                          "模式 0=%r IR=%r" % (exits.get(0), exits.get(1))))
            oks.append(jd("A %s 模式 0 = 宿主" % tag, exits.get(0) == host,
                          "模式 0=%r 宿主=%r" % (exits.get(0), host)))
            oks.append(jd("A %s IR 路径 = 模式 0" % tag, exits.get(1) == exits.get(0),
                          "IR=%r 模式 0=%r" % (exits.get(1), exits.get(0))))
            oks.append(jd("A %s IR 路径 = 宿主" % tag, exits.get(1) == host,
                          "IR=%r 宿主=%r" % (exits.get(1), host)))
            oks.append(jd("A %s 两轨最终产物逐字节相同" % tag, same, "两轨字节不同"))
            pin = jd("B %s 被测函数确实走 IR 路径" % tag, pinned, detail)
            n["A"][0] += sum(oks)
            n["A"][1] += len(oks) - sum(oks)
            n["B"][0] += pin
            n["B"][1] += 1 - pin
    print("  · %d 格（窄类型 char/uchar/schar/_Bool × 3 形态 + short/int 对照 + strdup 原型）；A 段 %d PASS / %d FAIL，B 段 %d PASS / %d FAIL" % (
        len(jobs), n["A"][0], n["A"][1], n["B"][0], n["B"][1]))


def red(d, emit):
    red_with_mutations(d, emit, run_all, MUT, "A", sub="red_char")


if __name__ == "__main__":
    raise SystemExit(run_suite("W2.2-S10.5 UNKNOWN 卫生 + (char) 窄化三列锁", run_all, red))
