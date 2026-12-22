#!/usr/bin/env python3
"""trirv_cc 模块形态矩阵（按模块维护，不按缺陷）。

用户 2026-12-10 裁决（架构治理硬规则 3 的落地约束）：形态矩阵按模块维护，放 tests/matrix/<模块>.c。
一个文件一个模块，三类形态：
  · MATRIX_SHAPES(X) 里的形状（正例 + 边界）：一个形状一个函数，返回值取 0..255。
      期望值 = clang 编译该文件跑出来的读数（宿主 oracle，不手写）；trirv_cc 上每个形状单独编一个程序
      （在文件最前面加一行 #define MATRIX_ONLY <函数名>），VM 退出码与宿主读数逐形状比对。
  · @reject 块：错误形态。宿主与 trirv_cc 都必须拒绝；trirv_cc 的诊断要含 `|` 后的子串，且不产出文件。
  · @limit 块：能力上限。宿主接受、trirv_cc 硬报错（诊断 + 非零退出 + 不产出文件）。
两类都反向核对标签：@reject 被宿主接受、@limit 被宿主拒绝，都算用例本身标错。

这是给人读、给人扩的「代表形态」；逐形态穷举的机器检查在 tests/trirv_cc_*.py 各套件里（索引见 tests/matrix/README.md）。
TRV_CC_BIN=<二进制> 指定别的编译器。
"""
import os
import re
import subprocess
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
MATRIX_DIR = os.path.join(ROOT, "tests", "matrix")
MODULES = ("aggregate_init", "string_init", "declarator", "type_qualifier", "boundary", "asm_layout", "cond_expr", "cmp_expr", "bool_conv", "c23", "float", "abi_callconv")
# 宿主 clang 的标准档位：C23 模块必须用 -std=c23；其余保持既有 c11 口径。
HOST_STD = {"c23": "c23"}

SHAPE_RE = re.compile(r"\bX\((\w+),\s*(\w+)\)")
MARK_RE = re.compile(r"/\* @(reject|limit) ([^|\n]*)\|([^\n]*)\n(.*?)\*/", re.S)

_lock = threading.Lock()
_ok = _bad = 0


def say(line):
    with _lock:
        print(line)


def check(ok, title, detail=""):
    global _ok, _bad
    if ok:
        _ok += 1
    else:
        _bad += 1
        say("  FAIL [%s] %s" % (title, detail))


def build():
    """默认取当前源码的规范构建；TRV_CC_BIN 可指定别的二进制。"""
    from _build_cache import build_host_cc
    return os.environ.get("TRV_CC_BIN") or build_host_cc()


def host_table(src, exe, std="c11"):
    """宿主编译整个模块文件并运行，返回 {形状名: 读数}；编不过或行数不对返回 None 并报 FAIL。"""
    r = subprocess.run(["clang", "-std=" + std, "-O0", "-o", exe, src], capture_output=True, timeout=300)
    if r.returncode:
        say("  FAIL [宿主 oracle] %s 编不过：%s" % (os.path.basename(src), r.stderr.decode("utf-8", "replace")[-300:]))
        return None
    out = subprocess.run([exe], capture_output=True, timeout=120).stdout.decode("utf-8", "replace").split("\n")
    table = {}
    for line in out:
        p = line.split()
        if len(p) == 2 and p[1].lstrip("-").isdigit():
            table[p[0]] = int(p[1]) & 0xFF
    return table


def host_accepts(cf, std="c11"):
    """clang -fsyntax-only 是否接受（合法性检查不喂 -w：默认按错误报的诊断不能被吞）。"""
    r = subprocess.run(["clang", "-std=" + std, "-fsyntax-only", cf], capture_output=True, timeout=120)
    return r.returncode == 0


def guest_shape(binp, text, fn, name, env):
    """trirv_cc 上编一个只跑 name 形状的程序；返回 (VM 退出码 或 None, 说明)。"""
    cf = _bootstrap.scratch("matrix", name + ".c")
    tf = cf[:-2] + ".trv"
    with open(cf, "w", encoding="utf-8") as f:
        f.write("#define MATRIX_ONLY %s\n" % fn + text)
    if os.path.exists(tf):
        os.remove(tf)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, errors="replace", timeout=300, env=env)
    if c.returncode:
        return None, "编译被拒 rc=%d: %s" % (c.returncode, (c.stderr or "").strip()[-160:])
    v = subprocess.run([VM, tf], capture_output=True, text=True, errors="replace", timeout=300)
    e = v.stderr or ""
    if "exit=" not in e:
        return None, "VM 异常: " + e.strip()[-120:]
    return int(e.split("exit=")[-1].split()[0]) & 0xFF, ""


def guest_rejects(binp, code, name, needle, env):
    """trirv_cc 必须拒绝：非零退出 + 诊断含子串 + 不产出文件。返回 None（合格）或说明。"""
    cf = _bootstrap.scratch("matrix", name + ".c")
    tf = cf[:-2] + ".trv"
    with open(cf, "w", encoding="utf-8") as f:
        f.write(code)
    if os.path.exists(tf):
        os.remove(tf)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, errors="replace", timeout=300, env=env)
    err = (c.stderr or "") + (c.stdout or "")
    if c.returncode == 0:
        return "trirv_cc 接受了（应拒绝）"
    if needle and needle not in err:
        return "诊断里没有 %r：%s" % (needle, err.strip()[-140:])
    if os.path.exists(tf):
        return "拒绝了但仍产出文件 %s" % os.path.basename(tf)
    return None


def main():
    binp = build()
    env = dict(os.environ)
    env["TRV_CC_STRICT"] = env.get("TRV_CC_STRICT", "1")
    texts = {}
    for m in MODULES:
        path = os.path.join(MATRIX_DIR, m + ".c")
        with open(path, encoding="utf-8") as f:
            texts[m] = f.read()
    # 宿主：每个模块编一次、跑一次（macOS 对新可执行文件首次启动有安全评估，别一形状一个程序）
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        tables = dict(zip(MODULES, ex.map(lambda m: host_table(
            os.path.join(MATRIX_DIR, m + ".c"),
            _bootstrap.scratch("matrix", "host_" + m),
            HOST_STD.get(m, "c11")), MODULES)))
    jobs = []                                     # (模块, 形状名, 函数名)
    for m in MODULES:
        tab = tables[m]
        shapes = SHAPE_RE.findall(texts[m])
        if tab is not None and (len(shapes) < 3 or len(tab) != len(shapes)):
            check(False, "%s｜形状清单" % m, "文件里 %d 个形状，宿主读数 %d 行（至少 3 正例 + 3 边界）" % (len(shapes), len(tab)))
        for name, fn in shapes:
            jobs.append((m, name, fn))
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        got = list(ex.map(lambda j: guest_shape(binp, texts[j[0]], j[2], "%s_%s" % j[:2], env), jobs))
    for (m, name, fn), (g, why) in zip(jobs, got):
        tab = tables[m]
        want = tab.get(name) if tab else None
        check(want is not None and g == want, "%s｜%s" % (m, name),
              "" if (want is not None and g == want) else "宿主 %s / VM %s" % (want, why if why else g))
    marks = []                                    # (模块, 类别, 标题, 子串, 代码)
    for m in MODULES:
        for kind, title, needle, code in MARK_RE.findall(texts[m]):
            marks.append((m, kind, title.strip(), needle.strip(), code))
    for m, kind, title, needle, code in marks:
        cf = _bootstrap.scratch("matrix", "%s_%s" % (kind, re.sub(r"\W+", "_", title))[:60] + ".c")
        with open(cf, "w", encoding="utf-8") as f:
            f.write(code)
        acc = host_accepts(cf, HOST_STD.get(m, "c11"))
        label = "错误形态" if kind == "reject" else "能力上限"
        check(acc == (kind == "limit"), "%s｜%s｜%s｜标签" % (m, label, title),
              "" if acc == (kind == "limit") else "标签不对：宿主%s，而它是 @%s" % ("也接受" if acc else "也拒绝", kind))
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        res = list(ex.map(lambda k: guest_rejects(binp, k[4], "%s_%s" % (k[0], re.sub(r"\W+", "_", k[2])[:40]), k[3], env), marks))
    for (m, kind, title, needle, code), why in zip(marks, res):
        check(why is None, "%s｜%s｜%s｜trirv_cc 拒绝" % (m, "错误形态" if kind == "reject" else "能力上限", title), why or "")
    n_reject = sum(1 for k in marks if k[1] == "reject")
    n_limit = len(marks) - n_reject
    per = "；".join("%s %d" % (m, len(SHAPE_RE.findall(texts[m]))) for m in MODULES)
    print("trirv_cc 模块形态矩阵：%d PASS / %d FAIL（%d 项 = 形状 %d：%s；错误形态 %d 与能力上限 %d 各核「标签 + trirv_cc 拒绝」）"
          % (_ok, _bad, _ok + _bad, len(jobs), per, n_reject, n_limit))
    return 0 if _bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
