#!/usr/bin/env python3
"""G-M3-1 优化 Pass 自噬校验锁（M3 退出尾账）。

Pass 链当前为空，但插入点必须先把「前一遍 + 后一遍」两道独立校验落地：
  1. 源码锁：rec_concat_blocks 后到 rec_finalize 前有 hir_pass_chain 与独立
     pre/post 校验调用（两个不同 DiagSink，且 post 在 pass 链之后）；
  2. 行为锁：合法编译正常产生产物（无 Pass 时 gate 零影响）；
  3. 红锁：把暂存的 cc/cc.c 的 pass 链注入成「把 RECF 首记录改成 type_src=NONE 的假 Pass」，
     编译必须非零退出并在 stderr 报 post 校验失败，且不写产物——证明校验真在 Pass 之后运行；
  4. 红锁：若把 post 校验删掉（源变异），源码锁必须报出。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")


def run(cmd, cwd=None, env=None, timeout=300):
    return subprocess.run(cmd, cwd=cwd or ROOT, capture_output=True, text=True,
                          timeout=timeout, env=env)


def source_ok(text):
    bad = []
    if "static void hir_pass_chain(void)" not in text:
        bad.append("缺 hir_pass_chain 运行期链（空链也必须显式存在）")
    if "static int hir_pass_gate(void)" not in text:
        bad.append("缺 hir_pass_gate 独立 pre/post 校验入口")
    if "HIRV_DG_PASS_PRE" not in text or "HIRV_DG_PASS_POST" not in text:
        bad.append("pre/post 必须使用两个独立 DiagSink")
    call = re.search(r"rec_concat_blocks\(\);\s*(?:/\*.*?\*/\s*)?if\s*\(\s*!\s*hir_pass_gate\(\)\s*\)\s*return\s+1\s*;", text, re.S)
    if not call:
        bad.append("rec_concat_blocks 后缺 hir_pass_gate 强制调用")
    # 次序：pre 校验 → hir_pass_chain() → post 校验，不能倒置
    g = re.search(r"static int hir_pass_gate\(void\)\s*\{(.*?)\n\}", text, re.S)
    if not g:
        bad.append("找不到 hir_pass_gate 函数体")
    else:
        body = g.group(1)
        ipre = body.find("HIRV_DG_PASS_PRE")
        ichain = body.find("hir_pass_chain()")
        ipost = body.find("HIRV_DG_PASS_POST")
        if not (ipre >= 0 and ichain > ipre and ipost > ichain):
            bad.append("hir_pass_gate 次序必须为 pre → pass 链 → post（%d/%d/%d）" % (ipre, ichain, ipost))
    return bad


def build_mutated(mut_src, dirname):
    d = os.path.join(_bootstrap.run_dir(), "hir_pass_gate", dirname)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d, exist_ok=True)
    ccdir = os.path.join(d, "cc")
    shutil.copytree(os.path.join(ROOT, "cc"), ccdir)
    with open(os.path.join(ccdir, "cc.c"), "w", encoding="utf-8") as fp:
        fp.write(mut_src)
    exe = os.path.join(d, "trirv_cc_bad")
    cmd = [HOSTCC, "-std=gnu11", "-O2"] + list(HOST_STDCKDINT_INC) + [
        "-I", ccdir, "-o", exe, os.path.join(ccdir, "cc.c")]
    r = run(cmd)
    if r.returncode != 0:
        return None, r.stderr[-500:]
    return exe, ""


def main():
    red = "--red" in sys.argv
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:300]) if not cond else ""))

    src = open(CC_SRC, encoding="utf-8").read()
    probs = source_ok(src)
    check("A 源码锁：rec_concat_blocks 后 pre→空 Pass 链→post 独立校验", not probs, probs)

    cc = build_host_cc()
    d = os.path.join(_bootstrap.run_dir(), "hir_pass_gate")
    os.makedirs(d, exist_ok=True)
    cs = os.path.join(d, "ok.c")
    with open(cs, "w") as fp:
        fp.write("int f(int x){ return x*3+1; }\nint main(void){ return f(2)==7?0:1; }\n")
    out = os.path.join(d, "ok.trv")
    if os.path.exists(out):
        os.remove(out)
    r = run([cc, cs, out])
    check("B 空 Pass 链合法编译 rc=0 且产物存在", r.returncode == 0 and os.path.exists(out),
          (r.stdout + r.stderr)[-300:])

    # 红锁：注入假 Pass（在记录流首记录写 type_src=NONE 的坏字），post 必须拒绝且不写产物
    marker = "static void hir_pass_chain(void){\n"
    i = src.find(marker)
    j = src.find("\n}", i) if i >= 0 else -1
    check("C 红锁前置：源码中可定位 hir_pass_chain 空链", i >= 0 and j > i)
    if i >= 0 and j > i:
        bad_body = ("static void hir_pass_chain(void){\n"
                    "    /* 假 Pass：把首条记录写成 type_src=NONE 的坏字 */\n"
                    "    if(CG.RECF_SLABS && CG.NREC > 0) CG.RECF_SLABS[0][0] = 0;\n}\n")
        mut = src[:i] + bad_body + src[j + 2:]
        exe, err = build_mutated(mut, "badpass")
        check("C 红锁：假 Pass 变异体构建成功", exe is not None, err)
        if exe:
            badout = os.path.join(d, "bad.trv")
            if os.path.exists(badout):
                os.remove(badout)
            rr = run([exe, cs, badout])
            msg = rr.stdout + rr.stderr
            check("C 红锁：假 Pass 弄坏记录流后 post 校验拒绝（rc!=0）", rr.returncode != 0, msg[-400:])
            check("C 红锁：stderr 报 post 校验失败", "pass-chain post-check" in msg or "post-check" in msg, msg[-400:])
            check("C 红锁：被拒后不写产物", not os.path.exists(badout))

    if red:
        # 源变异：删掉 post 调用（只留 pre）→ 源码锁必须报
        m2 = src.replace("int post = hir_verify_stage(NULL, HIR_S2_CONCAT, &HIRV_DG_PASS_POST);", "") \
               .replace("if(post != HIR_CLOSED){", "if(0){")
        check("D 红自证：删 post 校验 → 源码锁必报", bool(source_ok(m2)), source_ok(m2))

    print("G-M3-1 pass gate lock: %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
