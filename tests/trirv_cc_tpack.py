#!/usr/bin/env python3
"""ITAB 补收 T 扩展四条（TPACK/TUNPACK/TSEXT/TNEG）+ 未知助记符不再静默 NOP（2026-12-10）。

背景：ISA 与两条 VM 早已实现这四条（`vm/trirv_vm.c:246-249` 的 {op,funct,funct2} 表、
`isa/trirv_isa.py:146` 的助记符表、Python 汇编器 `isa/trirv_asm.py:167` 都收），
唯独 C 编译器的 ITAB（`cc/trirv_cc.c:279`）漏名：行报 `unknown mnemonic` 后
`asm_line` 返回 0，槽位留零字当 NOP —— 静默穿透，与当年 TNOT 缺表把 `~` 编成原值
是同一类故障（见 ITAB 处的坑实录）。本批补表 + 单操作数 R 型编码分支，并把未知助记符
从"打印一行继续"改为编码轮末尾硬失败（`TRV_ASM_UNKNOWN=ignore` 可显式放行）。

测试手法：C 没有内联汇编，故用 `-l <lib.trvo>` 导入**手写 LINE 记录**注入这四条指令，
再从产物里按 ISA 解码核对名字/寄存器，并在 C VM 与 Python VM 双端跑同一份字节。

覆盖：
  A. 四条指令：编码可解码（名字 + rd/rs1）、双 VM 语义一致
     - TPACK/TUNPACK 往返：入参 200（5 trit 全域内）→ 恒等回 200
     - TNEG：5 → -5（exit 251）
     - TSEXT：242（低 tryte 全 2）→ -1（exit 255）
  B. 未知助记符：默认硬失败 rc=3 且不留产物；TRV_ASM_UNKNOWN=ignore 放行（rc=0 有产物）
  C. 回归：同文件把坏行删掉即正常编出（排除"整条导入路径坏了"的假阳性）

TRV_CC_BIN=<二进制> 可指定别的编译器（红自证用）；默认取当前源码的规范构建。
"""
import os
import subprocess

import _bootstrap
import _trvio
import trirv_isa as isa
import trirv_vm as vm
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

LIB = """TRVO 1
FUNC tf_pack 1
PARAM 0 v 3 int
LINE ADDI x13, a0, 0
LINE TPACK x14, x13
LINE TUNPACK x15, x14
LINE ADDI a0, x15, 0
LINE JALR zero, 0(ra)
ENDFUNC
FUNC tf_neg 1
PARAM 0 v 3 int
LINE TNEG a0, a0
LINE JALR zero, 0(ra)
ENDFUNC
FUNC tf_sext 1
PARAM 0 v 3 int
LINE TSEXT a0, a0
LINE JALR zero, 0(ra)
ENDFUNC
END
"""

# 期望在产物里解码到的 (助记符, rd, rs1)
EXPECT_DECODE = {("TPACK", 14, 13), ("TUNPACK", 15, 14), ("TNEG", 10, 10), ("TSEXT", 10, 10)}


def build():
    return os.environ.get("TRV_CC_BIN") or build_host_cc()


def run(cmd, timeout=240, env=None):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          timeout=timeout, env=env)


def cvm_exit(path):
    r = run([VM, path], timeout=120)
    for tok in (r.stdout + r.stderr).split():
        if tok.startswith("exit="):
            return int(tok[5:])
    return None


def pyvm_exit(path):
    prog, mem = _trvio.load_bytes(open(path, "rb").read())[:2]
    return vm.VM(prog, mem_init=mem).run(max_steps=5000).exit_code


def main():
    cc = build()
    d = _bootstrap.run_dir()
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag +
              (("  " + str(detail)[:160]) if not cond else ""))

    libp = os.path.join(d, "itab_lib.trvo")
    with open(libp, "w") as fp:
        fp.write(LIB)

    # ---------- A. 四条指令：可编、可解码、双 VM 语义一致 ----------
    for name, arg, want in (("tf_pack", 200, 200), ("tf_neg", 5, 251), ("tf_sext", 242, 255)):
        src = os.path.join(d, "itab_%s.c" % name)
        out = os.path.join(d, "itab_%s.trv" % name)
        with open(src, "w") as fp:
            fp.write("int %s(int v);\nint main(void){ return %s(%d); }\n" % (name, name, arg))
        r = run([cc, src, out, "-l", libp])
        check("A 编译 %s" % name, r.returncode == 0 and os.path.exists(out), r.stderr[-160:])
        if not os.path.exists(out):
            continue
        got = cvm_exit(out)
        check("A %s C VM exit = %d（%d → %d）" % (name, want, arg, want), got == want, got)
        pyg = pyvm_exit(out)
        check("A %s Python VM exit 与 C VM 一致（%d/%d）" % (name, got, pyg), pyg == got, pyg)

    # 编码核对：产物里必须出现这四条的规范编码（名字 + rd/rs1 由独立解码器给出）
    packout = os.path.join(d, "itab_tf_pack.trv")
    if os.path.exists(packout):
        prog = _trvio.load_bytes(open(packout, "rb").read())[0]
        seen = set()
        for inst in prog:
            dd = isa.decode(inst)
            if dd["inst"] in ("TPACK", "TUNPACK", "TNEG", "TSEXT"):
                seen.add((dd["inst"], dd["rd"], dd["rs1"]))
        check("A 四条助记符按 ISA 表解码正确（%s）" % sorted(seen),
              EXPECT_DECODE <= seen, sorted(EXPECT_DECODE - seen))

    # ---------- B. 未知助记符：默认硬失败、不留产物；显式放行 ----------
    badp = os.path.join(d, "itab_bad.trvo")
    with open(badp, "w") as fp:
        fp.write("TRVO 1\nFUNC zz 0\nLINE FOOBAR x1, x2\nLINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
    msrc = os.path.join(d, "itab_zz.c")
    with open(msrc, "w") as fp:
        fp.write("int zz(void);\nint main(void){ return zz(); }\n")

    bout = os.path.join(d, "itab_zz.trv")
    if os.path.exists(bout):
        os.remove(bout)
    r = run([cc, msrc, bout, "-l", badp])
    msg = r.stdout + r.stderr
    check("B 未知助记符 rc=3（实测 %d）" % r.returncode, r.returncode == 3, msg[-160:])
    check("B 未知助记符报错文案", "无法识别" in msg or "unknown mnemonic" in msg, msg[-160:])
    check("B 硬失败不留产物", not os.path.exists(bout))

    env = dict(os.environ)
    env["TRV_ASM_UNKNOWN"] = "ignore"
    gout = os.path.join(d, "itab_zz_ignore.trv")
    if os.path.exists(gout):
        os.remove(gout)
    r2 = run([cc, msrc, gout, "-l", badp], env=env)
    check("B 显式放行 rc=0（实测 %d）" % r2.returncode, r2.returncode == 0, (r2.stdout + r2.stderr)[-160:])
    check("B 放行后有产物且按 NOP 跑通", os.path.exists(gout) and cvm_exit(gout) == 0, cvm_exit(gout))

    # ---------- C. 回归：同一文件去掉坏行即可正常编出 ----------
    goodp = os.path.join(d, "itab_good.trvo")
    with open(goodp, "w") as fp:
        fp.write("TRVO 1\nFUNC zz 0\nLINE JALR zero, 0(ra)\nENDFUNC\nEND\n")
    cout = os.path.join(d, "itab_zz_good.trv")
    r3 = run([cc, msrc, cout, "-l", goodp])
    check("C 同路径正常用例不受影响", r3.returncode == 0 and os.path.exists(cout)
          and cvm_exit(cout) is not None, (r3.stdout + r3.stderr)[-160:])

    print("TPACK_TNEG_TSEXT %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
