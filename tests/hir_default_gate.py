#!/usr/bin/env python3
"""W2.3 默认开闸锁（W4.1d A 轨：TRV_HIR_EXPR=0 逃生舱已撤——IR 路径是唯一代码生成路径）。

判据：
A 默认闸门：未设 TRV_HIR_EXPR 时，可走 IR 的函数必须 HIRFN=1、HIRSTATS ir>0（非空转）；
  =1 与默认逐字节相同；无 HIRFB。
B 逃生舱已撤（W4.1d A 轨）：TRV_HIR_EXPR=0 不再切旧路径——仍走 IR（ir>0、f HIRFN=1），
  产物与默认逐字节相同；=1 与未设一致。
C `_Complex` 边界：M6 第三刀起 `_Complex` 为真语义支持——默认与 TRV_HIR_EXPR=0 两档都
  编译成功、产物存在、含 complex 的函数整函数回落 eval（HIRFN f 0，两轨字节恒等）。
  （W4.1d A1 时代的显式拒绝契约撤销；真语义契约 = tests/cc_complex.py 16 项。）
  注：原浮点成员形态已随 S18 FLOAT 改判、复合字面量探针已随 S22 COMPLIT 改判走 IR。
D 拒绝语义：语法错误输入在默认与 =0 两组均非零退出且不产出文件。
E 缓存键：TRV_HIR_EXPR 已退出 compile_env_key（三态同键；TRV_CPP_IR 仍区分，见 x2_default_direct）。
"""
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401
import _build_cache as _bc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
BASIC = """int f(int a){ int x = a + 1; return x * 2; }
int main(void){ return f(3); }
"""
FALLBACK = """int f(void){ _Complex double z = 0; return (int)sizeof(z); }
int main(void){ return f(); }
"""
BAD = """int main(void){ int x = ; return x; }
"""


def env_for(mode):
    env = {k: v for k, v in os.environ.items() if not k.startswith("TRV_HIR_EXPR")}
    if mode is not None:
        env["TRV_HIR_EXPR"] = mode
    env["TRV_HIR_EXPR_STATS"] = "1"
    return env


def compile_mode(cc, d, tag, src, mode, ext=".trvo"):
    cf = os.path.join(d, tag + ".c")
    tf = os.path.join(d, tag + "_%s%s" % ("default" if mode is None else mode, ext))
    with open(cf, "w", encoding="utf-8") as fp:
        fp.write(src)
    if os.path.exists(tf):
        os.remove(tf)
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True, text=True,
                       env=env_for(mode), timeout=180)
    st = r.stderr or ""
    m = re.search(r"^HIRSTATS ir=(\d+) total=(\d+)$", st, re.M)
    ir = int(m.group(1)) if m else -1
    fn = {a: int(b) for a, b in re.findall(r"^HIRFN (\S+) (\d+)$", st, re.M)}
    fb = re.findall(r"^HIRFB (\S+)$", st, re.M)
    data = open(tf, "rb").read() if os.path.exists(tf) else None
    return r.returncode, data, ir, fn, fb, st


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-300:]) if detail else ""))

    cc = os.environ.get("W23_CC") or _bc.build_host_cc()
    d = _bootstrap.run_dir()

    # A/B: 默认 / =0 / =1 三态 + 双轨字节等同 + 非空转
    r_def, b_def, ir_def, fn_def, fb_def, e_def = compile_mode(cc, d, "basic", BASIC, None)
    r_0, b_0, ir_0, fn_0, fb_0, e_0 = compile_mode(cc, d, "basic", BASIC, "0")
    r_1, b_1, ir_1, fn_1, fb_1, e_1 = compile_mode(cc, d, "basic", BASIC, "1")
    check("A 默认模式编译成功", r_def == 0 and b_def is not None, e_def[-180:])
    check("A 默认模式走 IR 路径：HIRSTATS ir>0 且 f HIRFN=1",
          ir_def > 0 and fn_def.get("f") == 1, (ir_def, fn_def))
    check("A 默认模式无 HIRFB（准入/降低不静默失败）", fb_def == [], fb_def)
    check("B 逃生舱已撤：TRV_HIR_EXPR=0 仍走 IR（ir>0 且 f HIRFN=1，与默认同）",
          r_0 == 0 and ir_0 > 0 and fn_0.get("f") == 1 and ir_0 == ir_def and fn_0 == fn_def,
          (r_0, ir_0, fn_0, ir_def, fn_def))
    check("B 显式 =1 仍走 IR：ir>0 且 f HIRFN=1",
          r_1 == 0 and ir_1 > 0 and fn_1.get("f") == 1, (r_1, ir_1, fn_1))
    check("A 默认与 =0 产物逐字节相同（逃生舱已撤：两档同走 IR）", b_def is not None and b_def == b_0)
    check("B 默认与 =1 产物逐字节相同", b_def is not None and b_def == b_1)
    r_run, b_run, _, _, _, e_run = compile_mode(cc, d, "basic_run", BASIC, None, ".trv")
    out_run = os.path.join(d, "basic_run_default.trv")
    v = subprocess.run([VM, os.path.relpath(out_run, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    m = re.search(r"exit=(-?\d+)", v.stderr or "")
    check("A 默认产物 VM 运行 exit=8",
          r_run == 0 and b_run is not None and m is not None and int(m.group(1)) == 8,
          (r_run, e_run[-120:], v.stderr[-120:]))

    # C: `_Complex`（M6 第三刀）默认与 =0 都编译成功、产物存在、含 complex 的 f 整函数回落
    r_fd, b_fd, ir_fd, fn_fd, fb_fd, e_fd = compile_mode(cc, d, "fallback", FALLBACK, None)
    r_f0, b_f0, ir_f0, fn_f0, fb_f0, e_f0 = compile_mode(cc, d, "fallback", FALLBACK, "0")
    check("C `_Complex` 默认与 =0 均编译成功且产物存在",
          r_fd == 0 and r_f0 == 0 and b_fd is not None and b_f0 is not None,
          (r_fd, r_f0, b_fd is not None, b_f0 is not None, e_fd[-140:], e_f0[-140:]))
    check("C `_Complex` 两轨字节恒等（f 回落 eval 不分叉）",
          b_fd is not None and b_fd == b_f0, (len(b_fd or b""), len(b_f0 or b"")))
    check("C `_Complex` 所在函数 HIRFN=0（回落单轨）",
          "HIRFN f 0" in e_fd and "HIRFN f 0" in e_f0,
          (e_fd or "")[-120:])
    # （产物运行语义由 tests/cc_complex.py 16 项覆盖——TRVO 导入产物与 TRV2 产物
    #   运行口径不同，不在本锁重复。）

    # D: 语法错误拒绝语义不被默认切换改变
    r_bd, b_bd, ir_bd, fn_bd, fb_bd, e_bd = compile_mode(cc, d, "bad", BAD, None)
    r_b0, b_b0, ir_b0, fn_b0, fb_b0, e_b0 = compile_mode(cc, d, "bad", BAD, "0")
    check("D 坏输入默认与 =0 均非零且不产出文件",
          r_bd != 0 and r_b0 != 0 and b_bd is None and b_b0 is None,
          (r_bd, r_b0, b_bd is None, b_b0 is None))

    # E: 内容缓存键含 TRV_HIR_EXPR 模式
    fn_key = getattr(_bc, "compile_env_key", None)
    saved = os.environ.get("TRV_HIR_EXPR")
    try:
        os.environ.pop("TRV_HIR_EXPR", None)
        k_unset = fn_key() if fn_key else None
        os.environ["TRV_HIR_EXPR"] = "0"
        k_0 = fn_key() if fn_key else None
        os.environ["TRV_HIR_EXPR"] = "1"
        k_1 = fn_key() if fn_key else None
    finally:
        if saved is None:
            os.environ.pop("TRV_HIR_EXPR", None)
        else:
            os.environ["TRV_HIR_EXPR"] = saved
    check("E 缓存键不再区分已撤的 TRV_HIR_EXPR（三态同键）",
          bool(fn_key and k_unset and k_0 and k_1 and k_unset == k_0 == k_1),
          (fn_key is not None, k_unset, k_0, k_1))

    print("W2.3 默认开闸锁：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
