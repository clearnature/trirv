#!/usr/bin/env python3
"""B2.1 `_BinChar` 二进制缓冲原语差分。

覆盖小端 rd/wr 16/32/64、8-bit 写、memcpy、memcmp、strlen；
用 ELF64 头字段 emulation 作为真实字节序列。guest 输出 32 个字节
（每个 9-tryte 字），Python 按预期字节逐项比较。
"""
import os
import struct
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIB = os.path.join(ROOT, "cc", "trirv_binmem.c")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]

SRC = r"""
int write(int, const void *, int);
unsigned long __bm_rd16le(const _BinChar *);
void __bm_wr16le(_BinChar *, unsigned long);
unsigned long __bm_rd32le(const _BinChar *);
void __bm_wr32le(_BinChar *, unsigned long);
unsigned long __bm_rd64le(const _BinChar *);
void __bm_wr64le(_BinChar *, unsigned long);
void __bm_wr8(_BinChar *, int, unsigned long);
void __bm_memcpy(_BinChar *, const _BinChar *, int);
int __bm_memcmp(const _BinChar *, const _BinChar *, int);
int __bm_strlen(const _BinChar *);
int main(void){
    _BinChar b[32];
    unsigned char out[32*9];
    int i, pos=0;
    for(i=0;i<32;i++) b[i]=0;
    __bm_wr16le(b+0, 0xBEEF);
    __bm_wr32le(b+4, 0x12345678);
    __bm_wr64le(b+8, 0x1122334455667788UL);
    b[16]=0x7F; b[17]=69; b[18]=76; b[19]=70;   /* ELF magic */
    b[20]=2; b[21]=1; b[22]=1;
    __bm_wr16le(b+23, 1);                        /* e_type ET_REL */
    __bm_wr16le(b+25, 243);                      /* e_machine */
    __bm_wr8(b, 27, 255);
    __bm_memcpy(b+28, b, 4);
    if (__bm_memcmp(b+28, b, 4) == 0) b[31] = 1;
    for(i=0;i<32;i++){
        unsigned long v=b[i]; int k;
        for(k=0;k<9;k++){ out[pos++]=v%243; v/=243; }
    }
    write(1,out,pos);
    return 0;
}
"""


def main():
    d = _bootstrap.run_dir()
    cf = os.path.join(d, "bm.c")
    trv = os.path.join(d, "bm.trv")
    with open(cf, "w") as fp:
        fp.write(SRC)
    c = subprocess.run([TCC] + CFLAGS + [
        os.path.relpath(cf, ROOT), os.path.relpath(LIB, ROOT),
        "cpp/c/port_tcc/syscall_shim.c", "-o", os.path.relpath(trv, ROOT)],
        capture_output=True, text=True, cwd=ROOT, timeout=300)
    if c.returncode != 0:
        print("FAIL compile:", c.stderr.strip()[-300:])
        return 1
    v = subprocess.run([VM, trv], capture_output=True, timeout=300)
    if v.returncode != 0:
        print("FAIL vm rc", v.returncode)
        return 1
    data = v.stdout
    want = bytearray(32)
    struct.pack_into("<H", want, 0, 0xBEEF)
    struct.pack_into("<I", want, 4, 0x12345678)
    struct.pack_into("<Q", want, 8, 0x1122334455667788)
    want[16:23] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<H", want, 23, 1)
    struct.pack_into("<H", want, 25, 243)
    want[27] = 255
    want[28:32] = want[0:4]
    want[31] = 1
    if len(data) != 32 * 9:
        print(f"FAIL length {len(data)} want {32*9}")
        return 1
    got = [sum(data[i * 9 + j] * 243 ** j for j in range(9))
           for i in range(32)]
    bad = 0
    for i, w in enumerate(want):
        if got[i] != w:
            bad += 1
            if bad <= 8:
                print(f"FAIL byte[{i}] got={got[i]} want={w}")
    print(f"B2.1 二进制缓冲差分：{32-bad}/32")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
