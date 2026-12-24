#!/usr/bin/env python3
"""0.1.21 深度/栈安全契约。

旧根因（0.1.21 语料差分挖出）：
  - guest 栈仅 256 KiB，自举编译器 400 层括号即踩进堆区，静默破坏
    TOKS/AST（乱码 token、duplicate main、空产物）；
  - 字符串字面量词法器 `malloc(1024)` 无界写入，>1KB 字面量堆溢出；
  - 解析深度帽 20000 只按宿主 8MB 栈校准，且不约束左深链（迭代解析、
    递归生成），超深 AST 在 guest 上无界递归。

本套件锁定：
  1) 20KB 字符串字面量 stage0/stage1 逐字节恒等（旧实现堆溢出）
  2) 1500 项链式表达式：fast 侧只锁 host 编译成功；guest stage1 逐字节
     恒等是唯一重子例（单次 ~190s），移入 slow/full `tests/cc_deep_heavy.py`，
     不是删除（T1，2026-12-24）
  3) 400 层括号 stage0/stage1 恒等（旧栈必红）
  4) 10000 链 / 10000 括号：双侧诚实拒绝（同一「too deep」消息，
     exit≠135——不是栈溢出踩堆）
  5) 无限递归：C VM 与 PyVM 均 exit 135 停机（栈溢出陷阱）
  6) 1500 层块：仍被接受并正确运行（帽不误伤合法嵌套）
  7) 帽边界：AST_DEPTH_MAX=4320（12×2×3×12×5，三进制口径）——
     链 4315 接受/4321 拒绝、括号 4318 接受/4320 拒绝
"""
import os
import subprocess
import sys

import _bootstrap
import _trvio

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
INC = ["-I", "cpp/c/port", "-I", "cpp/c", "-I", "cc"]
STEPS = "40000000000"


def run(cmd, timeout=600):
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace",
                          cwd=ROOT, timeout=timeout)


def build_stage0(d):
    from _build_cache import build_host_cc
    cc = build_host_cc()
    libs = []
    for nm, src, extra in [
            ("libc", "cc/libc.c", []),
            ("musl", "cc/musl.c", []),
            ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"])]:
        lib = os.path.join(d, nm + ".trvo")
        r = run([cc, src, os.path.relpath(lib, ROOT)] + extra, timeout=120)
        if r.returncode != 0:
            raise SystemExit(f"guest {nm} 构建失败: {r.stderr[-200:]}")
        libs += ["-l", os.path.relpath(lib, ROOT)]
    stage1 = os.path.join(d, "stage1.trv")
    r = run([cc, os.path.relpath(SRC, ROOT), os.path.relpath(stage1, ROOT)]
            + libs + INC, timeout=300)
    if r.returncode != 0:
        raise SystemExit(f"stage1 构建失败: {r.stderr[-300:]}")
    return cc, stage1


def host_build(cc, src, out):
    return run([cc, os.path.relpath(src, ROOT), os.path.relpath(out, ROOT)] + INC,
               timeout=300)


def guest_build(stage1, src, out):
    return run([VM, "-m", STEPS, os.path.relpath(stage1, ROOT), "--",
                os.path.relpath(src, ROOT), os.path.relpath(out, ROOT)] + INC,
               timeout=900)


def ident(cc, stage1, src, tag, d, results):
    a = os.path.join(d, tag + "_host.trvo")
    b = os.path.join(d, tag + "_guest.trvo")
    for p in (a, b):
        if os.path.exists(p):
            os.remove(p)
    ra = host_build(cc, src, a)
    rb = guest_build(stage1, src, b)
    if ra.returncode != 0 or rb.returncode != 0:
        results.append((False, f"{tag}: host rc={ra.returncode} guest rc={rb.returncode} "
                               f"{(ra.stderr + rb.stderr).strip()[-160:]}"))
        return
    ba, bb = open(a, "rb").read(), open(b, "rb").read()
    if ba == bb:
        results.append((True, f"{tag}: 恒等 {len(ba)} B"))
    else:
        results.append((False, f"{tag}: {len(ba)} B vs {len(bb)} B"))


def chain_host_only(cc, src, tag, d, results):
    out = os.path.join(d, tag + "_host.trvo")
    if os.path.exists(out):
        os.remove(out)
    r = host_build(cc, src, out)
    if r.returncode != 0:
        results.append((False, f"{tag}: host rc={r.returncode} {r.stderr[-160:]}"))
        return
    results.append((True, f"{tag}: host 编译 {os.path.getsize(out)} B"
                           f"（guest 恒等归 slow cc_deep_heavy）"))


def reject_both(cc, stage1, src, tag, d, results):
    a = os.path.join(d, tag + "_h.trvo")
    b = os.path.join(d, tag + "_g.trvo")
    ra = host_build(cc, src, a)
    rb = guest_build(stage1, src, b)
    # guest 编译器的 fprintf(stderr) 经 guest fd 2 落到 VM 的 stdout，两路都查
    ha = (ra.stdout or "") + (ra.stderr or "")
    gb = (rb.stdout or "") + (rb.stderr or "")
    ok = (ra.returncode != 0 and rb.returncode != 0
          and "too deep" in ha and "too deep" in gb
          and rb.returncode != 135)
    msg = (f"{tag}: host rc={ra.returncode} guest rc={rb.returncode}"
           if not ok else f"{tag}: 双侧诚实拒绝")
    results.append((ok, msg))


def main():
    from concurrent.futures import ThreadPoolExecutor
    d = _bootstrap.run_dir()
    cc, stage1 = build_stage0(d)
    results = []

    # ---- 源文件（生成开销小，先一次性写好）----
    longstr = os.path.join(d, "longstr.c")
    open(longstr, "w").write(
        'int main(void){ const char *s = "' + "y" * 20000 +
        '"; return s[0] % 256; }\n')
    chain = os.path.join(d, "chain1500.c")
    open(chain, "w").write("int main(void){ return " + "+".join(["1"] * 1500) + "; }\n")
    paren = os.path.join(d, "paren400.c")
    open(paren, "w").write("int main(void){ return " + "(" * 400 + "7" + ")" * 400 + "; }\n")
    bigchain = os.path.join(d, "chain10000.c")
    open(bigchain, "w").write("int main(void){ return " + "+".join(["1"] * 10000) + "; }\n")
    bigparen = os.path.join(d, "paren10000.c")
    open(bigparen, "w").write("int main(void){ return " + "(" * 10000 + "7" + ")" * 10000 + "; }\n")
    cap_ok = os.path.join(d, "cap_chain_4315.c")
    open(cap_ok, "w").write("int main(void){ return " + "+".join(["1"] * 4315) + "; }\n")
    cap_bad = os.path.join(d, "cap_chain_4321.c")
    open(cap_bad, "w").write("int main(void){ return " + "+".join(["1"] * 4321) + "; }\n")
    cap_pok = os.path.join(d, "cap_paren_4318.c")
    open(cap_pok, "w").write("int main(void){ return " + "(" * 4318 + "7" + ")" * 4318 + "; }\n")
    cap_pbad = os.path.join(d, "cap_paren_4320.c")
    open(cap_pbad, "w").write("int main(void){ return " + "(" * 4320 + "7" + ")" * 4320 + "; }\n")
    rec = os.path.join(d, "deepcall.c")
    open(rec, "w").write(
        "int f(int n){ return f(n + 1) + 1; }\n"
        "int main(void){ return f(0); }\n")
    blocks = os.path.join(d, "blocks1500.c")
    open(blocks, "w").write(
        "int main(void){ " + "{ " * 1500 + "return 7;" + " }" * 1500 + " }\n")

    def cap_check(src, out, accept, label):
        r = host_build(cc, src, out)
        if accept:
            ok = r.returncode == 0
            msg = f"{label} 接受 rc={r.returncode}"
        else:
            ok = r.returncode != 0 and "too deep" in (r.stderr or "")
            msg = f"{label} 拒绝 rc={r.returncode}"
        results.append((ok, msg))

    def deepcall_check():
        trv = os.path.join(d, "deepcall.trv")
        r = host_build(cc, rec, trv)
        if r.returncode != 0:
            results.append((False, f"deepcall 编译失败: {r.stderr[-160:]}"))
            return
        v = run([VM, os.path.relpath(trv, ROOT)], timeout=120)
        cvm_ok = v.returncode == 135 and "栈溢出" in (v.stderr or "")
        results.append((cvm_ok, f"C VM 栈陷阱 exit={v.returncode}"
                                + ("" if cvm_ok else f" stderr={v.stderr[-120:]}")))
        pv = _trvio.run_vm(trv, max_steps=10_000_000)
        pvm_ok = pv.halted and (pv.exit_code & 0xFF) == 135
        results.append((pvm_ok, f"PyVM 栈陷阱 exit={pv.exit_code} halted={pv.halted}"))

    def blocks_check():
        trv2 = os.path.join(d, "blocks1500.trv")
        r = host_build(cc, blocks, trv2)
        if r.returncode != 0:
            results.append((False, f"blocks-1500 拒绝: {r.stderr[-160:]}"))
            return
        v = run([VM, os.path.relpath(trv2, ROOT)], timeout=60)
        results.append((v.returncode == 7,
                        f"blocks-1500 运行 exit={v.returncode} want=7"))

    work = [
        lambda: ident(cc, stage1, longstr, "longstr-20k", d, results),
        lambda: chain_host_only(cc, chain, "chain-1500", d, results),
        lambda: ident(cc, stage1, paren, "paren-400", d, results),
        lambda: reject_both(cc, stage1, bigchain, "chain-10000", d, results),
        lambda: reject_both(cc, stage1, bigparen, "paren-10000", d, results),
        lambda: cap_check(cap_ok, os.path.join(d, "cap_chain_4315.trvo"), True,
                          "cap-chain-4315"),
        lambda: cap_check(cap_bad, os.path.join(d, "cap_chain_4321.trvo"), False,
                          "cap-chain-4321"),
        lambda: cap_check(cap_pok, os.path.join(d, "cap_paren_4318.trvo"), True,
                          "cap-paren-4318"),
        lambda: cap_check(cap_pbad, os.path.join(d, "cap_paren_4320.trvo"), False,
                          "cap-paren-4320"),
        deepcall_check,
        blocks_check,
    ]
    with ThreadPoolExecutor(max_workers=_bootstrap.inner_jobs(4)) as ex:
        list(ex.map(lambda f: f(), work))

    okn = sum(1 for good, _ in results if good)
    for good, msg in results:
        print(("  PASS " if good else "  FAIL ") + msg)
    print(f"深度/栈安全契约：{okn} PASS / {len(results)-okn} FAIL")
    return 0 if okn == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
