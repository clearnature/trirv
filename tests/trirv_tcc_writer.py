#!/usr/bin/env python3
"""P4 writer 接口契约：TRV1 与 ELF64 可重定位对象双产物。

同一 TriObjImage 由两个 writer 序列化：
  - .trv：TRV1，C VM 可执行；
  - .o：ELF64 ET_REL，e_machine=243（EM_RISCV 占位），含
    .text/.rodata/.data/.symtab/.strtab/.shstrtab，main 符号；
    .text 字节与 TRV 指令体逐字节一致。
ELF 目前是检查/后续 loader 用对象，不是 VM 直载格式。
"""
import os
import struct
import subprocess
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]
SRC = """
int g = 5;
int *p = &g;
int main(void) { return *p + 7; }
"""


def check(name, got, want):
    ok = got == want
    print(("PASS " if ok else "FAIL ") + f"{name}: {got!r}"
          + ("" if ok else f" want={want!r}"))
    return ok


def main():
    ok = True
    d = _bootstrap.run_dir()
    cf = os.path.join(d, "w.c")
    trv = os.path.join(d, "w.trv")
    elf = os.path.join(d, "w.elf")
    with open(cf, "w") as fp:
        fp.write(SRC)
    for out in (trv, elf):
        r = subprocess.run([TCC] + CFLAGS + [cf, "-o", out],
                           capture_output=True, text=True, cwd=ROOT)
        ok &= check("compile " + os.path.basename(out), r.returncode, 0)
        if r.returncode:
            print(r.stderr[-300:])

    if os.path.exists(trv):
        t = open(trv, "rb").read()
        ok &= check("TRV magic", t[:4], b"TRV1")
        v = subprocess.run([VM, trv], capture_output=True, text=True)
        ok &= check("TRV exit", v.returncode, 12)

    if os.path.exists(elf):
        o = open(elf, "rb").read()
        ok &= check("ELF magic", o[:4], b"\x7fELF")
        ok &= check("ELF class", o[4], 2)
        ok &= check("ELF type", struct.unpack_from("<H", o, 16)[0], 1)
        ok &= check("ELF machine", struct.unpack_from("<H", o, 18)[0], 243)
        shoff = struct.unpack_from("<Q", o, 40)[0]
        n = struct.unpack_from("<H", o, 60)[0]
        si = struct.unpack_from("<H", o, 62)[0]
        ok &= check("ELF shnum", n, 7)
        base = shoff + si * 64
        noff = struct.unpack_from("<Q", o, base + 24)[0]
        nsz = struct.unpack_from("<Q", o, base + 32)[0]
        names = o[noff:noff + nsz]
        secs = {}
        for i in range(n):
            b = shoff + i * 64
            no = struct.unpack_from("<I", o, b)[0]
            nm = names[no:names.find(b"\0", no)].decode() if no else ""
            secs[nm] = (struct.unpack_from("<I", o, b + 4)[0],
                        struct.unpack_from("<Q", o, b + 24)[0],
                        struct.unpack_from("<Q", o, b + 32)[0])
        for nm in (".text", ".rodata", ".data", ".symtab", ".strtab",
                   ".shstrtab"):
            ok &= check("section " + nm, nm in secs, True)
        if ".text" in secs and os.path.exists(trv):
            t = open(trv, "rb").read()
            ninst = struct.unpack_from("<I", t, 8)[0]
            body = t[16:16 + ninst * 4]
            _typ, off, size = secs[".text"]
            ok &= check("ELF .text == TRV inst body", o[off:off + size], body)
        # 符号表：null + main，st_name=1
        _typ, off, size = secs.get(".symtab", (0, 0, 0))
        ok &= check("symtab size", size, 48)
        st_name = struct.unpack_from("<I", o, off + 24)[0]
        st_info = o[off + 28]
        ok &= check("main st_name", st_name, 1)
        ok &= check("main st_info GLOBAL|FUNC", st_info, 0x12)

    print(f"writer 契约：{'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
