#!/usr/bin/env python3
"""W5.3/S1.4 B3 P0：宿主单入口门面边界锁（trirv_driver.c 路由/透传/退出码/兼容名）。

S 结构 + B 路由（stub 后端）：显式 --lang 剥离、--lang 优先于后缀/--hir 优先、
  输入后缀分派、-l/-I 选项值不误判为输入、argv[0]=tricpp 兼容名、错误用法 rc=2、
  退出码透传、环境变量透传。
B 真实链路：driver --lang=c++ 生成 .hir → driver --hir 编译 .trv（C 后端）→ VM exit；
  driver C 模式直接编译 C 源 → VM exit。
"""
import os
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_cport, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
SRC = os.path.join(ROOT, "tools", "trirv_driver.c")


def run(cmd, env=None, timeout=120):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond else ""))

    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    drv = os.path.join(d, "trirv_driver")
    r = run([HOSTCC, "-std=gnu11", "-O2", SRC, "-o", drv])
    check("B 门面编译成功", r.returncode == 0 and os.path.exists(drv), (r.stderr or "")[-240:])
    if r.returncode != 0:
        print("W53_DRIVER_P0 %d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
        return 1

    # stub backends
    sc = os.path.join(d, "stub_c.sh")
    sp = os.path.join(d, "stub_cpp.sh")
    for path, tag in ((sc, "C"), (sp, "CPP")):
        with open(path, "w", encoding="utf-8") as fp:
            fp.write("#!/bin/sh\nprintf '%s:%%s\\n' \"$*\"\nexit ${STUB_RC:-0}\n" % tag)
        os.chmod(path, 0o755)
    env = dict(os.environ, TRV_DRIVER_C_BIN=sc, TRV_DRIVER_CPP_BIN=sp)

    def out(args, e=None, name=None):
        cmd = [os.path.join(d, name) if name else drv] + args
        x = run(cmd, env=e or env)
        return x.returncode, (x.stdout or "").strip(), (x.stderr or "").strip()

    rc, so, se = out(["--lang=c", "a.c", "o.trv"])
    check("B --lang=c 选 C 后端且剥离 --lang", rc == 0 and so == "C:a.c o.trv", (rc, so, se))
    rc, so, se = out(["--lang=c++", "a.cpp", "o.hir"])
    check("B --lang=c++ 选 C++ 后端且剥离 --lang", rc == 0 and so == "CPP:a.cpp o.hir", (rc, so, se))
    rc, so, se = out(["a.cpp", "o.hir"])
    check("B 后缀 .cpp 自动选 C++ 后端", rc == 0 and so == "CPP:a.cpp o.hir", (rc, so, se))
    rc, so, se = out(["-I", "dir/with.cpp", "a.c", "o.trv"])
    check("B -I 选项值不误判为输入（按 a.c 选 C）", rc == 0 and so == "C:-I dir/with.cpp a.c o.trv", (rc, so, se))
    rc, so, se = out(["--hir", "a.cpp", "o.trv"])
    check("B --hir 优先走 C 后端", rc == 0 and so == "C:--hir a.cpp o.trv", (rc, so, se))
    rc, so, se = out(["a.xyz", "o.trv"])
    check("B 未知后缀明确报错 rc=2", rc == 2 and "cannot infer language" in se, (rc, so, se))
    rc, so, se = out(["--lang=bogus", "a.c", "o.trv"])
    check("B 非法 --lang 报错 rc=2", rc == 2 and "unknown language" in se, (rc, so, se))
    rc, so, se = out(["a.c", "o.trv"], dict(env, STUB_RC="7"))
    check("B 子进程退出码透传（7）", rc == 7, rc)
    rc, so, se = out(["--lang=c", "a.cpp", "o.trv"])
    check("B 显式 --lang=c 覆盖后缀", rc == 0 and so == "C:a.cpp o.trv", (rc, so, se))

    # alias argv[0] tricpp
    alias = os.path.join(d, "tricpp")
    shutil.copyfile(drv, alias)
    os.chmod(alias, 0o755)
    rc, so, se = out(["--version"], env, name="tricpp")
    check("B argv[0]=tricpp 走 C++ 兼容名（--version 透传）", rc == 0 and so == "CPP:--version", (rc, so, se))
    alias_cxx = os.path.join(d, "trirv-cxx")
    shutil.copyfile(drv, alias_cxx)
    os.chmod(alias_cxx, 0o755)
    rc, so, se = out(["--version"], env, name="trirv-cxx")
    check("B argv[0]=trirv-cxx 走 C++ 新名（--version 透传）", rc == 0 and so == "CPP:--version", (rc, so, se))

    # real chain
    cpp = os.path.join(d, "p0.cpp")
    open(cpp, "w", encoding="utf-8").write("int main() { return 5; }\n")
    cs = os.path.join(d, "p0.c")
    open(cs, "w", encoding="utf-8").write("int main() { return 7; }\n")
    cc = build_host_cc()
    cp = build_cport()
    env2 = dict(os.environ, TRV_DRIVER_C_BIN=cc, TRV_DRIVER_CPP_BIN=cp)
    env2.pop("TRV_CPP_IR", None)
    hir = os.path.join(d, "p0.hir")
    trv = os.path.join(d, "p0.trv")
    r1 = run([drv, "--lang=c++", cpp, hir], env=env2)
    check("B 真实链 C++→.hir（默认直出）", r1.returncode == 0 and os.path.exists(hir)
          and "CPPIR" in (r1.stderr or ""), (r1.returncode, (r1.stderr or "")[-200:]))
    r2 = run([drv, "--hir", hir, trv], env=env2)
    check("B 真实链 --hir→.trv（C 后端）", r2.returncode == 0 and os.path.exists(trv), (r2.stderr or "")[-200:])
    v = run([VM, trv]) if os.path.exists(trv) else None
    e = int((v.stderr or "").split("exit=")[-1].split()[0]) & 255 if v and "exit=" in (v.stderr or "") else None
    check("B 真实链 VM exit==5", e == 5, e)
    trv2 = os.path.join(d, "p0c.trv")
    r3 = run([drv, cs, trv2], env=env2)
    v2 = run([VM, trv2]) if os.path.exists(trv2) else None
    e2 = int((v2.stderr or "").split("exit=")[-1].split()[0]) & 255 if v2 and "exit=" in (v2.stderr or "") else None
    check("B 真实链 C 模式 .c→.trv VM exit==7", r3.returncode == 0 and e2 == 7, (r3.returncode, e2, (r3.stderr or "")[-160:]))

    print("W53_DRIVER_P0 %d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
