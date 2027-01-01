#!/usr/bin/env python3
"""D-03/G-06：TRV2 可选 12-tryte 包契约（Python 校验 + C 编译器纯/混合纯包）。"""
import os
import struct
import subprocess
import sys
import tempfile

import _bootstrap  # noqa: F401
import isa


def parse_12tryte_packages(stream):
    """解析按 12-tryte 包对齐的流；返回 ([(kind,count)...], error)。
    kind='TI3' 表示 3 条全宽指令，'TC4' 表示 4 条 TC；包内混宽立即报错。"""
    pkgs = []
    i = 0
    while i < len(stream):
        if i + 12 > len(stream):
            return pkgs, "尾部不足 12 tryte（len=%d i=%d）" % (len(stream), i)
        pkg = stream[i:i + 12]
        first_tc = pkg[0] % 27 == 23
        width = 3 if first_tc else 4
        j = 0
        n_ins = 0
        while j < 12:
            w = 3 if pkg[j] % 27 == 23 else 4
            if w != width:
                return pkgs, "包 i=%d 混用宽度 %d/%d" % (i, width, w)
            j += w
            n_ins += 1
        if j != 12:
            return pkgs, "包 i=%d 宽度和=%d" % (i, j)
        if first_tc and n_ins != 4:
            return pkgs, "TC 包指令数=%d" % n_ins
        if (not first_tc) and n_ins != 3:
            return pkgs, "TI 包指令数=%d" % n_ins
        pkgs.append(("TC4" if first_tc else "TI3", n_ins))
        i += 12
    return pkgs, None


def stream_tc_count(stream):
    """顺序解析（不要求包对齐）的 TC 条数与是否恰好到流尾。"""
    i = 0
    tc = 0
    while i < len(stream):
        w = 3 if stream[i] % 27 == 23 else 4
        if w == 3:
            tc += 1
        i += w
    return tc, i == len(stream)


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

    # C 编译器 D-03/G-06 混合纯包：TRV_PACK12=1 + TRV_COMPACT=1。
    # 原 TC 槽可保留为 4-TC 包（12 tryte）；不在 4 连组内的 TC 槽展开成等义
    # 全宽 TI；每包仍必须是 3 TI 或 4 TC（不混用）。用真实 C 程序覆盖
    # ADDI/SW/LW 与 BEQ/BNE/JAL 的 TC→TI 展开路径。
    if os.path.isfile(cc) and os.path.isfile(cvm):
        def compile_case(src, extra, exec_cvm=False):
            fd, cpath = tempfile.mkstemp(prefix="tc_pack12m_", suffix=".c")
            os.close(fd)
            out = cpath[:-2] + ".trv"
            try:
                open(cpath, "w", encoding="utf-8").write(src)
                env = dict(os.environ)
                env.pop("TRV_FORMAT", None)
                env.update(extra)
                r = subprocess.run([cc, cpath, out], env=env,
                                   capture_output=True, text=True, timeout=90)
                data = open(out, "rb").read() if r.returncode == 0 and os.path.exists(out) else b""
                cr = None
                if exec_cvm and r.returncode == 0:
                    cr = subprocess.run([cvm, out, "/dev/null"], capture_output=True,
                                        text=True, timeout=30).returncode
                return r, data, cr
            finally:
                for p in (cpath, out):
                    try:
                        os.unlink(p)
                    except OSError:
                        pass

        def trv2_stream(data):
            if data[:4] != b"TRV2":
                return None, None
            n = struct.unpack_from("<I", data, 8)[0]
            return n, data[16:16 + n]

        cases = [
            ("adds", "int f(int a,int b){ int x=a; x+=1; x+=2; x+=3; x+=4; x+=5; return x+b; }\n"
                     "int main(void){return f(1,2);}\n", 18, True),
            ("mem", "int f(int *p){ int a=p[0]; int b=p[1]; a+=1; b+=2; return a+b; }\n"
                    "int main(void){ int x[2]={3,4}; return f(x); }\n", 10, True),
            ("loop", "int main(void){ int s=0; for(int i=0;i<5;i++) s+=i; return s; }\n", 10, False),
            ("branch", "int f(int a){ int r=0; if(a==0) r=1; else r=2; return r; }\n"
                       "int main(void){return f(0);}\n", 1, False),
        ]
        for name, src, want, expect_mixed in cases:
            r0, d0, _ = compile_case(src, {"TRV_COMPACT": "1"})
            _n0, st0 = trv2_stream(d0)
            tc0, aligned0 = stream_tc_count(st0) if st0 is not None else (0, False)
            check("混合包 %s compact 基线含 TC" % name,
                  r0.returncode == 0 and tc0 > 0 and aligned0,
                  "rc=%d tc=%d aligned=%s" % (r0.returncode, tc0, aligned0))
            r, d, cr = compile_case(src, {"TRV_COMPACT": "1", "TRV_PACK12": "1"},
                                    exec_cvm=True)
            if r.returncode != 0:
                check("混合包 %s 编译" % name, False,
                      (r.stderr or r.stdout).strip()[-120:])
                check("混合包 %s 包内纯/整包" % name, False, "编译失败")
                check("混合包 %s 期望包型" % name, False, "编译失败")
                check("混合包 %s CVM 执行" % name, False, "编译失败")
                continue
            check("混合包 %s 编译" % name, True, "ok")
            n, st = trv2_stream(d)
            pkgs, bad = parse_12tryte_packages(st) if st is not None else ([], "非 TRV2")
            check("混合包 %s 包内纯/整包" % name,
                  bad is None and bool(pkgs) and n == len(st) and len(st) % 12 == 0,
                  bad or "pkgs=%d len=%d n=%s" % (len(pkgs), len(st), n))
            tc4 = sum(1 for k, _ in pkgs if k == "TC4")
            ti3 = sum(1 for k, _ in pkgs if k == "TI3")
            kind_ok = (tc4 > 0 and ti3 > 0) if expect_mixed else (tc4 == 0 and ti3 > 0)
            check("混合包 %s 期望包型" % name, kind_ok, "TC4=%d TI3=%d" % (tc4, ti3))
            check("混合包 %s CVM 执行" % name, cr == want, "rc=%s want=%d" % (cr, want))

    for name, ok, detail in checks:
        print("%-4s %-28s %s" % ("PASS" if ok else "FAIL", name, detail))
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print("TC_PACK12 %s: %d PASS / %d FAIL" %
          ("OK" if failed == 0 else "FAIL", passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
