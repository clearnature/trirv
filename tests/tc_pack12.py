#!/usr/bin/env python3
"""D-03/G-06：TRV2 可选 12-tryte 包契约的 Python pack_stream 校验。"""
import os
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import isa


def main():
    checks = []

    def check(name, cond, detail=""):
        checks.append((name, bool(cond), detail))

    e = isa.encode
    ti = e("ADDI", rd=1, rs1=0, imm=1)
    tc = isa.encode_c_word(0, 0, 0)  # sf0 C-ADDI，合法 TC 词

    s3 = isa.pack_stream([ti, ti, ti], require_12tryte=True)
    check("3 TI = 12 tryte 包", len(s3) == 12 and isa.stream_to_words(s3) == [ti, ti, ti],
          "len=%d" % len(s3))
    s4 = isa.pack_stream([tc, tc, tc, tc], require_12tryte=True)
    check("4 TC = 12 tryte 包", len(s4) == 12 and isa.stream_to_words(s4) == [tc, tc, tc, tc],
          "len=%d" % len(s4))
    s2 = isa.pack_stream([ti, ti, ti, tc, tc, tc, tc], require_12tryte=True)
    check("两包混合排列（包内纯）", len(s2) == 24, "len=%d" % len(s2))

    for name, words in (
        ("TI+TC 混合包拒绝", [ti, tc, tc, tc]),
        ("不足 3 TI 拒绝", [ti, ti]),
        ("不足 4 TC 拒绝", [tc, tc, tc]),
        ("尾部残余拒绝", [ti, ti, ti, ti]),
    ):
        try:
            isa.pack_stream(words, require_12tryte=True)
            rejected = False
        except ValueError:
            rejected = True
        check(name, rejected)

    # 默认模式保持混合流（向后兼容）
    s_mix = isa.pack_stream([ti, tc])
    check("默认模式仍允许混合", len(s_mix) == 7 and isa.stream_to_words(s_mix) == [ti, tc],
          "len=%d" % len(s_mix))

    # C 编译器 opt-in：TRV_PACK12=1 必须生成纯 TI、12-tryte 整包流
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    cc = os.path.join(root, "cc", "bin", "trirv_cc")
    cvm = os.path.join(root, "vm", "bin", "trirv_vm")
    if os.path.isfile(cc) and os.path.isfile(cvm):
        fd, src = tempfile.mkstemp(prefix="tc_pack12_", suffix=".c")
        os.close(fd)
        out = src[:-2] + ".trv"
        try:
            open(src, "w", encoding="utf-8").write("int main(void){ return 7; }\n")
            env = dict(os.environ)
            env["TRV_PACK12"] = "1"
            env.pop("TRV_COMPACT", None)
            r = subprocess.run([cc, src, out], env=env, capture_output=True, text=True, timeout=60)
            if r.returncode != 0:
                check("C 编译器 TRV_PACK12 编译", False, (r.stderr or r.stdout).strip()[-120:])
            else:
                check("C 编译器 TRV_PACK12 编译", True, "ok")
                data = open(out, "rb").read()
                ok_hdr = data[:4] == b"TRV2"
                n_trytes = struct.unpack_from("<I", data, 8)[0] if ok_hdr else 0
                stream = data[16:16 + n_trytes] if ok_hdr else b""
                i = 0
                widths = []
                while ok_hdr and i < len(stream):
                    w = 3 if stream[i] % 27 == 23 else 4
                    widths.append(w)
                    i += w
                check("C TRV_PACK12 流为纯 TI", bool(widths) and all(w == 4 for w in widths),
                      "widths=%s" % sorted(set(widths)))
                check("C TRV_PACK12 12-tryte 整包", bool(stream) and len(stream) % 12 == 0,
                      "len=%d" % len(stream))
                rr = subprocess.run([cvm, out, "/dev/null"], capture_output=True, text=True, timeout=30)
                check("C TRV_PACK12 CVM 执行", rr.returncode == 7, "rc=%d" % rr.returncode)
        finally:
            for p in (src, out):
                try:
                    os.unlink(p)
                except OSError:
                    pass
    else:
        check("C 编译器/ CVM 可用", False, "cc/bin/trirv_cc 或 vm/bin/trirv_vm 不存在")

    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("TC_PACK12 %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
