#!/usr/bin/env python3
"""trirv_cc 预处理器 #include 契约（第一批 1.1）。

找不到的 #include 必须硬报错并以非零码退出：
    <file>:<line>: fatal error: '<name>' file not found
不得静默跳过后靠隐式声明继续编译。检索顺序：
    双引号 = 当前文件目录 → -I 列表；尖括号 = -I 列表。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fp:
        fp.write(text)
    return path


def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=180, **kw)
    return r.returncode, (r.stdout + r.stderr)


def compile_run(cc, src, extra=None):
    """编译并运行；返回 (compile_rc, msg, vm_exit|None)。"""
    trv = src[:-2] + ".trv"
    rc, msg = run([cc, src, trv] + list(extra or []))
    if rc != 0:
        return rc, msg, None
    rc2, _ = run([VM, trv])
    return 0, msg, (rc2 & 0xff if rc2 >= 0 else None)


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    inc1 = os.path.join(d, "inc1")
    inc2 = os.path.join(d, "inc2")
    sub = os.path.join(d, "sub")
    put(os.path.join(sub, "local.h"), "#define LOCAL_V 5\n")
    put(os.path.join(sub, "dup.h"), "#define DUP_V 8\n")
    put(os.path.join(inc1, "dup.h"), "#define DUP_V 9\n")
    put(os.path.join(inc1, "pathed.h"), "#define PATHED_V 6\n")
    put(os.path.join(inc1, "angled.h"), "#define ANGLED_V 7\n")
    put(os.path.join(inc1, "a.h"), '#include "deep.h"\n#define A_V 1\n')
    put(os.path.join(inc2, "deep.h"), "#define DEEP_V 1\n")
    I1 = ["-I", os.path.relpath(inc1, ROOT)]
    I12 = ["-I", os.path.relpath(inc1, ROOT), "-I", os.path.relpath(inc2, ROOT)]

    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:240]))

    # 1. 双引号缺失 → 硬报错，带 file:line
    s = put(os.path.join(sub, "c1.c"), '#include "nonexistent.h"\nint main(void){return 3;}\n')
    rc, msg, _ = compile_run(cc, s)
    want = "%s:1: fatal error: 'nonexistent.h' file not found" % s
    check("缺失双引号 include 硬报错", rc != 0 and want in msg,
          "rc=%r msg=%r want~%r" % (rc, msg.strip()[:200], want))
    check("缺失 include 不出产物", not os.path.exists(s[:-2] + ".trv"),
          "产物不应生成")
    # 2. 尖括号缺失 → 硬报错
    s = put(os.path.join(sub, "c2.c"), "#include <nonexistent.h>\nint main(void){return 3;}\n")
    rc, msg, _ = compile_run(cc, s)
    check("缺失尖括号 include 硬报错",
          rc != 0 and "'nonexistent.h' file not found" in msg, "rc=%r msg=%r" % (rc, msg[:200]))
    # 3. 双引号：当前文件目录
    s = put(os.path.join(sub, "c3.c"), '#include "local.h"\nint main(void){return LOCAL_V;}\n')
    rc, msg, ex = compile_run(cc, s)
    check("双引号检索当前文件目录", rc == 0 and ex == 5, "rc=%r exit=%r %s" % (rc, ex, msg[:160]))
    # 4. 双引号：回退 -I 列表
    s = put(os.path.join(sub, "c4.c"), '#include "pathed.h"\nint main(void){return PATHED_V;}\n')
    rc, msg, ex = compile_run(cc, s, I1)
    check("双引号回退 -I 列表", rc == 0 and ex == 6, "rc=%r exit=%r %s" % (rc, ex, msg[:160]))
    # 5. 尖括号：-I 列表
    s = put(os.path.join(sub, "c5.c"), "#include <angled.h>\nint main(void){return ANGLED_V;}\n")
    rc, msg, ex = compile_run(cc, s, I1)
    check("尖括号检索 -I 列表", rc == 0 and ex == 7, "rc=%r exit=%r %s" % (rc, ex, msg[:160]))
    # 6. 尖括号不检索当前文件目录
    s = put(os.path.join(sub, "c6.c"), "#include <local.h>\nint main(void){return 1;}\n")
    rc, msg, _ = compile_run(cc, s)
    check("尖括号不检索当前文件目录",
          rc != 0 and "'local.h' file not found" in msg, "rc=%r msg=%r" % (rc, msg[:160]))
    # 7. 当前文件目录优先于 -I
    s = put(os.path.join(sub, "c7.c"), '#include "dup.h"\nint main(void){return DUP_V;}\n')
    rc, msg, ex = compile_run(cc, s, I1)
    check("当前文件目录优先于 -I", rc == 0 and ex == 8, "rc=%r exit=%r %s" % (rc, ex, msg[:160]))
    # 8. 嵌套 include 内的依赖经 -I 解析
    s = put(os.path.join(sub, "c8.c"), '#include <a.h>\nint main(void){return A_V+DEEP_V;}\n')
    rc, msg, ex = compile_run(cc, s, I12)
    check("嵌套 include 经 -I 解析", rc == 0 and ex == 2, "rc=%r exit=%r %s" % (rc, ex, msg[:200]))
    # 9. 嵌套 include 递归一层后的 file:line 属于父文件
    s = put(os.path.join(sub, "c9.h"), "#define C9 1\n")
    s = put(os.path.join(sub, "c9.c"),
            '#include "c9.h"\n\n#include "missing_after_nested.h"\nint main(void){return C9;}\n')
    rc, msg, _ = compile_run(cc, s)
    want = "%s:3: fatal error: 'missing_after_nested.h' file not found" % s
    check("嵌套返回后 file:line 回到父文件", rc != 0 and want in msg,
          "rc=%r msg=%r" % (rc, msg.strip()[:200]))
    # 10. 续行不吞行号
    s = put(os.path.join(sub, "c10.c"),
            '#define X \\\n    1\n#define Y 2\n\n#include "nope.h"\nint main(void){return X;}\n')
    rc, msg, _ = compile_run(cc, s)
    want = "%s:5: fatal error: 'nope.h' file not found" % s
    check("续行后行号正确", rc != 0 and want in msg, "rc=%r msg=%r" % (rc, msg.strip()[:200]))
    # 11. 非活动分支里的 include 不要求存在
    s = put(os.path.join(sub, "c11.c"),
            '#if 0\n#include "never_exists.h"\n#endif\nint main(void){return 4;}\n')
    rc, msg, ex = compile_run(cc, s)
    check("非活动 #if 分支不要求 include", rc == 0 and ex == 4, "rc=%r exit=%r %s" % (rc, ex, msg[:160]))
    # 12. 自举矩阵场景：trirv_cc.c 以 unity include 内联各模块（现为 trirv_arena.c + trirv_type.c），
    #     源码离开 cc/ 目录且未给 -I cc 时必须报 include 缺失（而非静默出产物）。
    #     最先缺的是入口文件里第一个引号 include 的本地模块——从源码现取，不写死模块名。
    os.makedirs(os.path.join(d, "moved"), exist_ok=True)
    m = os.path.join(d, "moved", "trirv_cc.c")
    shutil.copyfile(os.path.join(ROOT, "cc", "trirv_cc.c"), m)
    first_inc = None
    for ln in open(m, encoding="utf-8", errors="replace"):
        mm = re.match(r'\s*#\s*include\s*"([^"]+)"', ln)
        if mm and os.path.isfile(os.path.join(ROOT, "cc", mm.group(1))):
            first_inc = mm.group(1)
            break
    rc, msg, _ = compile_run(cc, m, ["-I", "cpp/c/port", "-I", "cpp/c"])
    check("缺 -I cc 时首个被并入的模块报缺失（%s）" % first_inc,
          first_inc is not None and rc != 0
          and "fatal error: '%s' file not found" % first_inc in msg,
          "rc=%r msg=%r" % (rc, msg.strip()[:200]))
    rc, msg, _ = compile_run(cc, m, ["-I", "cc", "-I", "cpp/c/port", "-I", "cpp/c"])
    check("给 -I cc 后进入链接阶段",
          rc != 0 and "link error" in msg and "file not found" not in msg,
          "rc=%r msg=%r" % (rc, msg.strip()[:200]))

    print("trirv_cc include 契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
