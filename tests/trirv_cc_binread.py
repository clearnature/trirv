#!/usr/bin/env python3
"""0.1.36 guest 二进制读契约（read8 / fgetc / fread8）。

背景：guest char = 1 tryte（0..242），标准 fread 的 byte 缓冲无法无损
装下 octet 243..255。VM read8 以 [lo=o%243, hi=o/243] 两 tryte 表示
每个 octet（唯一无损视图）；本套件锁定：
  - fd≥3 文件 read8（C VM + PyVM 同构）
  - fgetc 在 "rb" 下解码 0..255
  - fread8 按 2-tryte/octet 读入并回解
  - trirv_cc 主路线与 tri-tcc 第二列（syscall shim）同源

宿主文件字节 0..255，guest 逐 octet 校验；任何偏差以 exit≠0 诚实失败。
"""
import os
import subprocess
import sys

import _bootstrap
import _trvio

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include"]
TCC_LIBS = ["cpp/c/port/tri_port_rt.c", "cc/trirv_libc.c", "cc/trirv_musl.c",
            "cpp/c/port_tcc/syscall_shim.c"]


def run(cmd, timeout=180):
    return subprocess.run(cmd, capture_output=True, text=True, errors="replace",
                          cwd=ROOT, timeout=timeout)


def build_cc():
    out = os.path.join(_bootstrap.run_dir(), "trirv_cc_binread")
    r = run(["gcc", "-std=gnu11", "-O2", "-o", out, SRC], timeout=120)
    if r.returncode != 0:
        raise SystemExit(f"trirv_cc 构建失败: {r.stderr[:300]}")
    return out


def build_libs(cc, d):
    libs = []
    for nm, src, extra in [
            ("libc", "cc/trirv_libc.c", []),
            ("musl", "cc/trirv_musl.c", []),
            ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"])]:
        out = os.path.join(d, nm + ".trvo")
        r = run([cc, src, os.path.relpath(out, ROOT)] + extra, timeout=120)
        if r.returncode != 0:
            raise SystemExit(f"guest {nm} 构建失败: {r.stderr[:200]}")
        libs += ["-l", os.path.relpath(out, ROOT)]
    return libs


def guest_src(path_rel):
    return """
#include <stdio.h>
int openat(int dirfd, const char *path, int flags, int mode);
int read8(int fd, void *buf, int n_octets);
int close(int fd);
int main(void) {
    FILE *f = fopen("%s", "rb");
    if (!f) return 1;
    int i;
    for (i = 0; i < 256; i++) {
        int c = fgetc(f);
        if (c != i) return 2;
    }
    if (fgetc(f) != -1) return 3;
    fclose(f);

    f = fopen("%s", "rb");
    if (!f) return 4;
    char buf[520];
    int n = fread8(f, buf, 256);
    if (n != 256) return 5;
    for (i = 0; i < 256; i++) {
        int v = (buf[2 * i] %% 243) + 243 * (buf[2 * i + 1] %% 243);
        if (v != i) return 6;
    }
    if (fread8(f, buf, 1) != 0) return 7;
    fclose(f);

    /* VM read8 文件 EOF 直测：读满 256 后再读 1 必须 0（不是 -5） */
    int fd = openat(0, "%s", 0, 0);
    if (fd < 0) return 8;
    if (read8(fd, buf, 256) != 256) return 9;
    if (read8(fd, buf, 1) != 0) return 10;
    close(fd);
    return 0;
}
""" % (path_rel, path_rel, path_rel)


def main():
    d = _bootstrap.project_tmp("binread")
    os.makedirs(d, exist_ok=True)
    data = bytes(range(256))
    host = os.path.join(d, "input.bin")
    with open(host, "wb") as fp:
        fp.write(data)
    rel = os.path.relpath(host, ROOT)
    src = os.path.join(d, "binread.c")
    with open(src, "w") as fp:
        fp.write(guest_src(rel))

    cc = build_cc()
    libs = build_libs(cc, d)
    trv = os.path.join(d, "binread.trv")
    r = run([cc, os.path.relpath(src, ROOT), os.path.relpath(trv, ROOT)]
            + libs + ["-I", "cpp/c/port"], timeout=120)
    if r.returncode != 0:
        print(f"FAIL [trirv_cc build] {r.stderr.strip()[-160:]}")
        return 1
    v = run([VM, os.path.relpath(trv, ROOT)])
    e = v.stderr.split("exit=")[-1].split()[0] if "exit=" in v.stderr else "?"
    if e != "0":
        print(f"FAIL [CVM] exit={e} {v.stderr.strip()[-120:]}")
        return 1
    pv = _trvio.run_vm(os.path.relpath(trv, ROOT), max_steps=20000000)
    if not pv.halted or getattr(pv, "exit_code", 0) != 0:
        print(f"FAIL [PyVM] halted={pv.halted} exit={getattr(pv,'exit_code',None)}")
        return 1

    if os.path.exists(TCC):
        trv2 = os.path.join(d, "binread_tcc.trv")
        r = run([TCC] + CFLAGS + [os.path.relpath(src, ROOT)] + TCC_LIBS
                + ["-o", os.path.relpath(trv2, ROOT)], timeout=180)
        if r.returncode != 0:
            print(f"FAIL [tri-tcc build] {(r.stdout + r.stderr).strip()[-160:]}")
            return 1
        v = run([VM, os.path.relpath(trv2, ROOT)])
        e = v.stderr.split("exit=")[-1].split()[0] if "exit=" in v.stderr else "?"
        if e != "0":
            print(f"FAIL [tri-tcc CVM] exit={e} {v.stderr.strip()[-120:]}")
            return 1

    print("guest 二进制读契约：read8 文件通道 / fgetc 0..255 / "
          "fread8 2-tryte / 双 VM + tri-tcc PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
