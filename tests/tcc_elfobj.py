#!/usr/bin/env python3
"""R6：TriRV ELF64 ET_REL 对象 writer + reader/linker 闭环。

覆盖：-c .o 无 main、ELF 头/section/symtab/rela、跨 TU JAL、data LUI、
`tri-tcc -o prog a.o b.o` 自链接执行。
"""
import os
import struct
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
CFLAGS = ["-nostdlib", "-nostdinc", "-D__TRIRV__=1", "-DNULL=0",
          "-Dsize_t=unsigned", "-Dbool=int", "-I", "cpp/c/port_tcc",
          "-I", "cpp/c", "-I", "tinycc", "-I", ".", "-I", "tinycc/include"]


def run(cmd, timeout=120):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          timeout=timeout)


def elf_sections(path):
    d = open(path, "rb").read()
    assert d[:4] == b"\x7fELF" and d[4] == 2
    shoff = struct.unpack_from("<Q", d, 40)[0]
    n = struct.unpack_from("<H", d, 60)[0]
    si = struct.unpack_from("<H", d, 62)[0]
    secs = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * 64)
            for i in range(n)]
    shstr = d[secs[si][4]:secs[si][4] + secs[si][5]]
    out = {}
    for i, s in enumerate(secs):
        o = s[0]
        nm = shstr[o:shstr.find(b"\0", o)].decode() if o else ""
        out[nm] = s
    return d, out


def reloc_types(d, sec):
    """返回 ELF64 .rela 的 type（r_info 低 32 位）。"""
    data = d[sec[4]:sec[4] + sec[5]]
    return [struct.unpack_from("<QQq", data, i * 24)[1] & 0xffffffff
            for i in range(sec[5] // 24)]


def main():
    d = _bootstrap.run_dir()
    a = os.path.join(d, "lib.c")
    m = os.path.join(d, "main.c")
    open(a, "w").write("int g=7;\nint *gp=&g;\nint f(int x){return x+g;}\n")
    open(m, "w").write("int f(int); extern int *gp;\n"
                       "int main(void){return f(35)+*gp;}\n")
    ao = os.path.join(d, "lib.o")
    mo = os.path.join(d, "main.o")
    trv = os.path.join(d, "prog.trv")
    bad = 0
    for src, out in ((a, ao), (m, mo)):
        r = run([TCC] + CFLAGS + ["-c", src, "-o", out])
        if r.returncode != 0:
            print("FAIL compile", src, r.stderr[-200:])
            bad += 1
    # 跨 TU 数据指针重定位（.rela.data）
    gsrc = os.path.join(d, "g.c")
    psrc = os.path.join(d, "ptr.c")
    msrc = os.path.join(d, "dmain.c")
    open(gsrc, "w").write("int g=7;\n")
    open(psrc, "w").write("extern int g; int *gp=&g;\n")
    open(msrc, "w").write("extern int *gp; int main(void){return *gp;}\n")
    go = os.path.join(d, "g.o"); po = os.path.join(d, "ptr.o")
    dmo = os.path.join(d, "dmain.o"); dtrv = os.path.join(d, "dprog.trv")
    for src, out in ((gsrc, go), (psrc, po), (msrc, dmo)):
        r = run([TCC] + CFLAGS + ["-c", src, "-o", out])
        if r.returncode != 0:
            print("FAIL data-reloc compile", src)
            bad += 1
    if bad == 0:
        _d, psec = elf_sections(po)
        if ".rela.data" not in psec or psec[".rela.data"][5] < 24:
            print("FAIL missing .rela.data")
            bad += 1
        elif 3 not in reloc_types(_d, psec[".rela.data"]):
            print("FAIL .rela.data type != DATA_PTR(3)")
            bad += 1
        r = run([TCC, "-o", dtrv, dmo, po, go])
        if r.returncode != 0:
            print("FAIL data-reloc link", r.stderr[-200:])
            bad += 1
        elif run([VM, "-m", "100000000", dtrv]).returncode != 7:
            print("FAIL data-reloc run")
            bad += 1

    if bad == 0:
        do, sec = elf_sections(ao)
        for nm in (".text", ".rela.text", ".data", ".rela.data", ".symtab",
                   ".strtab", ".shstrtab"):
            if nm not in sec:
                print("FAIL missing ELF section", nm)
                bad += 1
        if ".rela.text" in sec and sec[".rela.text"][5] < 24:
            print("FAIL empty .rela.text")
            bad += 1
        # 跨 TU 引用：lib.o 对 g 用 LUI(field1)，main.o 对 f 用 JAL(field2)。
        for obj, want in ((ao, 1), (mo, 2)):
            od, osec = elf_sections(obj)
            fields = {((t >> 5) & 7)
                      for t in reloc_types(od, osec[".rela.text"])
                      if t & 0x100}
            if want not in fields:
                print("FAIL reloc field", want, "missing in", os.path.basename(obj),
                      "got", sorted(fields))
                bad += 1
        # symtab 至少 null + g + f
        if ".symtab" in sec and sec[".symtab"][5] < 3 * 24:
            print("FAIL short symtab")
            bad += 1
        r = run([TCC, "-o", trv, mo, ao])
        if r.returncode != 0:
            print("FAIL ELF link", r.stderr[-300:])
            bad += 1
        else:
            rr = run([VM, "-m", "100000000", trv], timeout=60)
            if rr.returncode != 49:   # 35+7+7
                print("FAIL ELF run: got", rr.returncode, "want 49")
                bad += 1
    print(f"tri-tcc ELF ET_REL: {'PASS' if bad == 0 else 'FAIL'}")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
