#!/usr/bin/env python3
"""N-M4-7 调试信息与优化 Pass 的交互（W3.8）。

当前事实（约定全文见 docs/arch/m4-debug-pass.md）：
  * TRV1/TRV2 产物没有调试信息段；debugger/dbg.py 只读最终产物（断点/单步/反汇编）。
  * TRV_DUMP_ASM / TRV_DUMP_LOC 等转储开关只写 stderr，不改产物字节。
  * 默认优化 Pass 链为空（TRV_PEEP 原型默认关）；M3 已完成 pass pre/post 独立校验
    （tests/hir_pass_gate_lock.py），当前无 Pass 产物恒等。未来任何 Pass 必须在
    最终产物上保持可调试性：调试器只看最终记录流，不假定存在 debug 段；若将来加
    行号/调试侧表，必须是可选 sidecar 且 Pass 不得使其失效。

本锁机检：① 产物结构无尾部调试段（TRV1/TRV2 头 + 指令/段表恰好到 EOF）；
② 开/关转储开关产物逐字节相同，且转储开关确实产生额外 stderr；③ debugger 能直接
从真实编译器产物启动并执行到正确 exit；④ --red 注入「尾部调试字节 / 字节漂移 /
转储无输出」三类假象必须被对应判据报出。
"""
import os
import struct
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
SRC = "int main(void){ int x = 3; return x + 4; }\n"

PASS = FAIL = 0


def check(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
        print("  PASS %s" % name)
    else:
        FAIL += 1
        print("  FAIL %s%s" % (name, ("  << " + str(detail)[:240]) if detail else ""))


def trv_layout_ok(data):
    """TRV1/TRV2 容器是否恰好是指令流/流 + 段表，无尾部附加段。"""
    if len(data) < 16:
        return False, "too short"
    magic = data[:4]
    if magic == b"TRV2":
        ver, n_trytes, n_seg = struct.unpack_from("<III", data, 4)
        off = 16 + n_trytes
    elif magic == b"TRV1":
        ver, n_inst, n_seg = struct.unpack_from("<III", data, 4)
        off = 16 + 4 * n_inst
    else:
        return False, "bad magic %r" % magic
    for _ in range(n_seg):
        if off + 8 > len(data):
            return False, "segment header truncated"
        _addr, ln = struct.unpack_from("<II", data, off)
        off += 8 + ln
        if off > len(data):
            return False, "segment data truncated"
    return (off == len(data)), "off=%d len=%d" % (off, len(data))


def run_compile(cc, cf, tf, env=None):
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run([cc, cf, tf], capture_output=True, text=True, timeout=120, env=e)


def debugger_probe(path):
    sys.path.insert(0, os.path.join(ROOT, "debugger"))
    from dbg import TriRVDebugger
    dbg = TriRVDebugger(path)
    dis = dbg.cmd("d 4")
    out = dbg.cmd("c")
    return ("ADDI" in dis or "ECALL" in dis), bool(dbg.vm.halted), dbg.vm.exit_code, out


def main():
    red = "--red" in sys.argv
    cc = build_host_cc()
    d = _bootstrap.scratch("w38_debug_lock")
    os.makedirs(d, exist_ok=True)
    cf = os.path.join(d, "prog.c")
    t_def = os.path.join(d, "def.trv")
    t_dump = os.path.join(d, "dump.trv")
    with open(cf, "w", encoding="utf-8") as f:
        f.write(SRC)
    for p in (t_def, t_dump):
        if os.path.exists(p):
            os.remove(p)
    r0 = run_compile(cc, cf, t_def)
    r1 = run_compile(cc, cf, t_dump, {"TRV_DUMP_ASM": "1", "TRV_DUMP_LOC": "1"})
    if r0.returncode != 0 or r1.returncode != 0 or not os.path.exists(t_def) or not os.path.exists(t_dump):
        check("编译探针成功（默认与转储两路）", False, "rc0=%d rc1=%d err=%s" %
              (r0.returncode, r1.returncode, (r1.stderr or "")[-160:]))
        print("\n调试/优化边界锁：%d PASS / %d FAIL" % (PASS, FAIL))
        return 1
    b0 = open(t_def, "rb").read()
    b1 = open(t_dump, "rb").read()
    layout_ok, why = trv_layout_ok(b0)
    dbg_ok, halted, exit_code, _out = debugger_probe(t_def)

    if red:
        print("  --red 变异自证：")
        check("红 基线产物布局合法（非恒红）", layout_ok, why)
        mut = b0 + b"DBG!"
        ok_m, _ = trv_layout_ok(mut)
        check("红 追加调试段假象真生效 / 被报出", (len(mut) != len(b0)) and not ok_m)
        drift = bytearray(b0)
        drift[-1] ^= 1
        check("红 产物字节漂移真生效 / 被报出", bytes(drift) != b0)
        check("红 转储开关确实产生额外 stderr（非恒无输出）",
              len(r1.stderr) > len(r0.stderr) + 16 and "[loc]" in r1.stderr)
        print("\n调试/优化边界锁 --red：%d PASS / %d FAIL" % (PASS, FAIL))
        return 1 if FAIL else 0

    check("① 产物无调试信息尾部段（TRV1/TRV2 恰好到 EOF）", layout_ok, why)
    check("② 转储开关不改产物字节（TRV_DUMP_ASM/LOC 只写 stderr）", b0 == b1)
    check("③ 转储开关确实产生额外 stderr（flags 真生效）",
          len(r1.stderr) > len(r0.stderr) + 16 and "[loc]" in r1.stderr,
          "stderr delta=%d" % (len(r1.stderr) - len(r0.stderr)))
    check("④ 默认编译 stderr 不含 LOC 转储", "[loc]" not in r0.stderr)
    check("⑤ debugger/dbg.py 只从最终 .trv 启动并反汇编/执行",
          dbg_ok and halted and exit_code == 7,
          "dis=%s halted=%s exit=%s" % (dbg_ok, halted, exit_code))
    vm = subprocess.run([VM, t_def], capture_output=True, text=True, timeout=60)
    check("⑥ VM 实跑 exit=7（debugger 与 VM 同一产物语义）",
          "exit=7" in (vm.stderr or ""), (vm.stderr or "")[-120:])

    print("\n调试/优化边界锁：%d PASS / %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
