#!/usr/bin/env python3
"""合并编译的宿主 oracle：一批 C 用例按类型前置并成少数几个宿主程序，一次编译、一次运行、逐行打印读数。

为什么合并：macOS 对每个新编出来的可执行文件，首次启动要先做一次安全评估（2026-12-10 实测约 0.5 s；
编译本身 0.1 s、运行 0.05 s）。一例一程序时，宿主 oracle 就是套件的全部耗时（529 例 346 s）。
同一份类型前置的用例放进同一个翻译单元，每个单元只评估一次。

用例（Case）：
  prelude  类型定义等前置文本
  gdecl    文件作用域对象的声明（全局态用；其余为空串），对象名各例不同
  body     main 里一个独立块中的语句；读数一律经 volatile 指针 q
  expr     读数表达式（标量，顶层不带逗号）
base     加在读数上的偏移（套件各自定：+1 或 +128），单程序写法是 `return (expr) + base;`，
         进程退出码 = (int)(expr + base) 的低 8 位；这里在块里 `EMIT((expr) + base)` 打印同一个数。

某例不是合法 C 时整个单元编不过：先用 -fsyntax-only 逐例挑出来（不产出可执行文件，不触发评估），
合法的照常并编，非法的记 None，由调用方按「用例无效」或「负例」处理。

合法性检查不喂 -w：clang 有一些「默认按错误报」的诊断（数组设计器用在非数组上、下标不是常量表达式），
喂了 -w 会被当成警告吞掉，非法程序就混进了 oracle。

host_status(cases, workdir, jobs=4, base=1) → 与 cases 等长的列表：退出码 0..255 或 None。
"""
import hashlib
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

CC = ["clang", "-std=c11", "-O0", "-w"]                 # 编译 oracle：合法用例的警告不要
CC_CHECK = ["clang", "-std=c11", "-O0", "-fsyntax-only"]  # 查合法性：不带 -w
CANARY = "int pre[4] = { 5, 6, 7, 8 };"      # 与单程序写法里全局对象之后的那一行相同


class Case:
    __slots__ = ("prelude", "gdecl", "body", "expr")

    def __init__(self, prelude, gdecl, body, expr):
        self.prelude, self.gdecl, self.body, self.expr = prelude, gdecl, body, expr


def _syntax_ok(src, workdir, name):
    cf = os.path.join(workdir, name + ".c")
    with open(cf, "w", encoding="utf-8") as f:
        f.write(src)
    return subprocess.run(CC_CHECK + [cf], capture_output=True, timeout=120).returncode == 0


def _alone(case, base):
    """单例程序（只在挑非法用例时做语法检查用）。"""
    return ("#include <stdio.h>\n" + case.prelude + case.gdecl + "\n" + CANARY
            + "\nint main(void){ " + case.body + " return (int)((" + case.expr + ") + " + str(base) + ") & 255; }\n")


def _tu(cases, base):
    out = ["#include <stdio.h>", '#define EMIT(x) printf("%d\\n", (int)(x) & 255)', cases[0].prelude]
    for c in cases:
        if c.gdecl:
            out.append(c.gdecl)
    out.append(CANARY)
    out.append("int main(void){")
    for c in cases:
        out.append("  { " + c.body + " EMIT((" + c.expr + ") + " + str(base) + "); }")
    out.append("  return 0;")
    out.append("}")
    return "\n".join(out) + "\n"


def _group(cases, idxs, workdir, base):
    """同一份类型前置的一组：→ {下标: 读数或 None}。"""
    res = {}
    valid = list(idxs)
    name = "oracle_" + hashlib.sha1(cases[idxs[0]].prelude.encode("utf-8")).hexdigest()[:12]   # 组名取自本组的前置
    if not _syntax_ok(_tu([cases[i] for i in valid], base), workdir, name):
        valid = []
        for k, i in enumerate(idxs):
            if _syntax_ok(_alone(cases[i], base), workdir, "%s_alone%d" % (name, k)):
                valid.append(i)
            else:
                res[i] = None
    if not valid:
        return res
    cf = os.path.join(workdir, name + ".c")
    exe = os.path.join(workdir, name)
    with open(cf, "w", encoding="utf-8") as f:
        f.write(_tu([cases[i] for i in valid], base))
    if os.path.exists(exe):
        os.remove(exe)
    r = subprocess.run(CC + ["-o", exe, cf], capture_output=True, timeout=300)
    if r.returncode:
        raise RuntimeError("宿主 oracle 并编失败（单例都能编过）：%s" % r.stderr.decode("utf-8", "replace")[-300:])
    vals = subprocess.run([exe], capture_output=True, timeout=120).stdout.split()
    if len(vals) != len(valid):
        raise RuntimeError("宿主 oracle 读数行数 %d ≠ 用例数 %d（%s）" % (len(vals), len(valid), name))
    for i, v in zip(valid, vals):
        res[i] = int(v)
    return res


def host_status(cases, workdir, jobs=4, base=1):
    """cases: [Case] → [退出码或 None]。按类型前置分组，组间并行。"""
    groups = {}
    for i, c in enumerate(cases):
        groups.setdefault(c.prelude, []).append(i)
    if not groups:
        return []
    with ThreadPoolExecutor(max_workers=max(1, min(jobs, len(groups)))) as ex:
        parts = list(ex.map(lambda idxs: _group(cases, idxs, workdir, base), groups.values()))
    out = [None] * len(cases)
    for part in parts:
        for i, v in part.items():
            out[i] = v
    return out
