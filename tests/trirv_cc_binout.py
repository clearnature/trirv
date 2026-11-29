#!/usr/bin/env python3
"""0.1.20 octet/容器输出契约（20c）。

宿主 gcc 构建 trirv_cc，编出 guest 夹具交给 VM 执行：
  - "wb" + fputc(0..255)：guest char 只有 0..242，必须经 write8 两 tryte 编码
  - "wb" + fwrite：数据段 tryte 0..242 原样落盘
  - "w" 文本模式：原样落盘
  - put_u32 进制拆分（0x12345678 -> 78 56 34 12）
C VM 与 PyVM 双跑，宿主读文件逐字节比对。
"""
import os
import subprocess
import sys

import _bootstrap
import _trvio

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT, **kw)


def build():
    d = _bootstrap.run_dir()
    cc = os.path.join(d, "trirv_cc_binout")
    r = run(["gcc", "-std=gnu11", "-O2", "-o", cc, SRC], timeout=120)
    if r.returncode != 0:
        print(f"trirv_cc 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    libs = []
    for name, src, extra in [
            ("libc", "cc/trirv_libc.c", []),
            ("musl", "cc/trirv_musl.c", []),
            ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"]),
    ]:
        out = os.path.join(d, name + ".trvo")
        r = run([cc, src, out] + extra, timeout=120)
        if r.returncode != 0:
            print(f"guest {name} 构建失败: {r.stderr[:200]}")
            sys.exit(1)
        libs.append(out)
    return cc, libs


def one(cc, libs, name, src, expect):
    d = _bootstrap.run_dir()
    outdir = _bootstrap.project_tmp("binout_probe")
    os.makedirs(outdir, exist_ok=True)
    out = os.path.join(outdir, name + ".bin")
    if os.path.exists(out):
        os.remove(out)
    rel = os.path.relpath(out, ROOT)
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src.replace("@OUT@", rel))
    r = run([cc, cf, tf] + sum([["-l", x] for x in libs], []) +
            ["-I", "cpp/c/port"], timeout=60)
    if r.returncode != 0:
        return False, f"compile: {r.stderr.strip()[:100]}"

    v = run([VM, tf], timeout=60)
    if "exit=" not in v.stderr:
        return False, f"CVM: {v.stderr.strip()[:100]}"
    got = open(out, "rb").read() if os.path.exists(out) else b""
    if got != expect:
        return False, f"CVM bytes {got[:8]!r} != {expect[:8]!r} (len {len(got)})"

    if os.path.exists(out):
        os.remove(out)
    pv = _trvio.run_vm(tf, max_steps=20000000)
    if not pv.halted:
        return False, "PyVM 未停机"
    got = open(out, "rb").read() if os.path.exists(out) else b""
    if got != expect:
        return False, f"PyVM bytes {got[:8]!r} != {expect[:8]!r} (len {len(got)})"
    return True, "ok"


CASES = [
    ("fputc_octets", """
#include <stdio.h>
int main(void){
    FILE *f = fopen("@OUT@", "wb");
    if(!f) return 1;
    for(int i = 0; i < 256; i++) fputc(i, f);
    fclose(f);
    return 0;
}
""", bytes(range(256))),
    ("fwrite_trytes", """
#include <stdio.h>
int main(void){
    FILE *f = fopen("@OUT@", "wb");
    if(!f) return 1;
    char b[1];
    for(int i = 0; i < 243; i++){ b[0] = (char)i; fwrite(b, 1, 1, f); }
    fclose(f);
    return 0;
}
""", bytes(range(243))),
    ("text_mode", """
#include <stdio.h>
int main(void){
    FILE *f = fopen("@OUT@", "w");
    if(!f) return 1;
    fputs("abc", f);
    fclose(f);
    return 0;
}
""", b"abc"),
    ("put_u32_div", """
#include <stdio.h>
static void put32(FILE *f, unsigned v){
    fputc((int)(v % 256u), f);
    fputc((int)((v / 256u) % 256u), f);
    fputc((int)((v / 65536u) % 256u), f);
    fputc((int)((v / 16777216u) % 256u), f);
}
int main(void){
    FILE *f = fopen("@OUT@", "wb");
    if(!f) return 1;
    put32(f, 0x12345678u);
    fclose(f);
    return 0;
}
""", bytes([0x78, 0x56, 0x34, 0x12])),
]


def main():
    cc, libs = build()
    ok = 0
    for name, src, expect in CASES:
        good, msg = one(cc, libs, name, src, expect)
        if good:
            ok += 1
        else:
            print(f"  FAIL [{name}] {msg}")
    # 回归：`-I path` 曾被第三位置参数当成 asm dump 路径，在 cwd 生成
    # 名为 "-I" 的垃圾文件（0.1.20 全量门禁实测）。
    if os.path.exists(os.path.join(ROOT, "-I")):
        print("  FAIL [cli] 生成了名为 '-I' 的 asm 垃圾文件")
        ok -= 1
    print(f"octet 输出契约：{ok} PASS / {len(CASES)-ok} FAIL")
    return 0 if ok == len(CASES) else 1


if __name__ == "__main__":
    sys.exit(main())
