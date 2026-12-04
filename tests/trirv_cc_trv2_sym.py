#!/usr/bin/env python3
"""trirv_cc TRV2 符号地址展开记录契约（TRV2 静默错编根因，2026-12-04）。

缺陷：TRV2 路径曾汇编两次（先按 TRV1 宽窗、结果丢弃；再按 TRV2 窄窗），
而符号地址展开记录（SYM_*/NSYM）跨调用累加。write_trv2 把两次调用的
记录全部按槽位回写，第一次调用的陈旧记录指向旧布局的槽位，覆盖无关
指令。触发条件：程序里有需要长分支弛豫的函数（两次布局不同）且之后有
取符号地址的展开（&全局 / 函数地址 / 字符串）。
HEAD 实测（修复前）：func/长函数×1、×2 两例 TRV2 输出 exit 20/154（期望
77），TRV1 输出正常——默认格式下的静默错编。与自举 stage1 乱码无关
（那是变参原型缺失，见 tests/trirv_cc_varargs.py）。

构造：longfn 含一条跨 >273 槽的条件分支（TRV2 窗内放不下 → 弛豫占 2 槽；
TRV1 窗 1093 放得下 → 1 槽），使其后的全部槽位在两次布局间错位；
紧跟其后的函数在符号展开序列前放一条关键指令。只有函数地址展开进
SYM 记录（数据地址不受流打包影响），故 global/string 两组是不触发的
对照组。TRV1 与 TRV2 两种输出必须给出相同行为。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def gen(nrel, pad, kind):
    """返回 (源码, 期望退出码)。nrel=长函数个数；pad=每个长函数里 if 体内的
    自增语句数；kind=符号种类。"""
    want = 99
    out = ["int G = 22;", "int target(void){ return 11; }", "char MSG[] = \"hello\";"]
    for k in range(nrel):
        out.append("int longfn%d(int x){ if(x){ %s } return x; }"
                   % (k, " ".join(["x=x+1;"] * pad)))
    if kind == "global":
        body = "int a = 77; int *p = &G; return a + *p;"
    elif kind == "func":
        # 只有函数地址展开进 SYM 记录（数据地址不受流打包影响）。
        # 归零用 f-f：三值本征方言里 & 是逐 trit min，f&0 不恒为 0。
        body = "int a = 77; long f = (long)&target; return a + (int)(f - f);"
        want = 77
    else:
        body = "int a = 77; char *q = MSG; return a + q[1] - q[1] + 22 - 22 + 22;"
    out.append("int use_addr(void){ %s }" % body)
    out.append("int main(void){ int s = 0; %s s = s + use_addr(); return s; }"
               % " ".join(["s = s + longfn%d(0);" % k for k in range(nrel)]))
    return "\n".join(out) + "\n", want


def run(cmd, env=None, **kw):
    e = dict(os.environ)
    if env:
        e.update(env)
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=300, env=e, **kw)
    return r.returncode, (r.stdout + r.stderr)


def vm_exit(trv):
    r = subprocess.run([VM, "-m", "20000000", trv], cwd=ROOT, capture_output=True,
                       text=True, timeout=120)
    for tok in (r.stdout + r.stderr).split():
        if tok.startswith("exit="):
            return int(tok[5:]) & 0xff
    return None


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = 0
    cases = []
    for kind in ("global", "func", "string"):
        for nrel in (0, 1, 2, 3):
            cases.append((kind, nrel))
    for i, (kind, nrel) in enumerate(cases):
        src, want = gen(nrel, 400, kind)
        cf = os.path.join(d, "sym_%s_%d.c" % (kind, nrel))
        with open(cf, "w") as fp:
            fp.write(src)
        res = {}
        for fmt in ("1", "2"):
            trv = os.path.join(d, "sym_%s_%d_%s.trv" % (kind, nrel, fmt))
            rc, msg = run([cc, cf, trv], env={"TRV_FORMAT": fmt})
            res[fmt] = None if rc != 0 else vm_exit(trv)
        good = res["1"] == want and res["2"] == want
        ok += good
        bad += not good
        print("%s %-7s 长函数×%d：TRV1 exit=%s TRV2 exit=%s（期望 %d/%d）"
              % ("PASS" if good else "FAIL", kind, nrel, res["1"], res["2"], want, want))
    print("trirv_cc TRV2 符号展开记录契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
