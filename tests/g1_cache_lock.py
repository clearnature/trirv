#!/usr/bin/env python3
"""G1 缓存正确性锁（L1a-8 / L1a-9，2026-12-27）。

E 组（G1-1）：compile_env_key 白名单——影响编译输出的环境开关必须改变键；
  未设置 ≡ 显式关闭（默认值归一化，同一键）。
F 组（G1-2）：VM 重建判据 = 内容键（源+头+宿主编译器+flags）——
  mtime 保持不变但内容改 1 字节 → 必判重建；mtime 变化但内容不变 → 必判保留。
--red：注入「旧实现」（常量键 / mtime 判据）验证上述契约能抓回退。
"""
import hashlib
import os
import sys
import tempfile
from contextlib import contextmanager

import _bootstrap
import _build_cache as bc


SWITCHES = {
    "TRV_PEEP": "1",
    "TRV_COMPACT": "1",
    "TRV_FORMAT": "1",
    "TRV_VERIFY": "strict",
}
INERT = {
    "TRV_PEEP": "",
    "TRV_COMPACT": "",
    "TRV_FORMAT": "0",
    "TRV_VERIFY": "",
}


@contextmanager
def _with_env(over):
    saved = dict(os.environ)
    for k, v in over.items():
        if v is None:
            os.environ.pop(k, None)
        else:
            os.environ[k] = v
    try:
        yield
    finally:
        os.environ.clear()
        os.environ.update(saved)


def old_env_key():
    """被退役的旧实现：常量键（G1-1 修复前的 compile_env_key）。"""
    return hashlib.sha256(b"TRV_CPP_IR=removed\n").hexdigest()[:16]


def old_vm_stale(binp, src, hdr):
    """被退役的旧实现：mtime 判据（G1-2 修复前的 vm_stale）。"""
    if not os.path.exists(binp):
        return True
    if os.path.getmtime(binp) < os.path.getmtime(src):
        return True
    return os.path.exists(hdr) and os.path.getmtime(binp) < os.path.getmtime(hdr)


def main():
    if "--red" in sys.argv:
        ok = True
        # M1：常量键实现 → 切开关必变键 的契约被破坏，必须被抓到
        with _with_env({}):
            base = bc.compile_env_key()
        with _with_env({"TRV_PEEP": "1"}):
            newk = bc.compile_env_key()
            mut = old_env_key()
        with _with_env({}):
            mut0 = old_env_key()
        # 契约：切开关必变键。旧常量实现下 mut1 == mut0（违反）；新实现 newk != base（满足）。
        caught = (newk != base) and (mut == mut0)
        print("%-4s M1 常量键（旧实现）切开关不变 → 契约抓到" % ("PASS" if caught else "FAIL"))
        ok = ok and caught
        # M2/M3：mtime 判据（旧实现）
        with tempfile.TemporaryDirectory(dir=_bootstrap._R) as d:
            src = os.path.join(d, "vm.c")
            hdr = os.path.join(d, "float.h")
            binp = os.path.join(d, "trirv_vm")
            stamp = os.path.join(d, "trirv_vm.stamp")
            open(src, "wb").write(b"int vm_old;\n")
            open(hdr, "wb").write(b"#pragma once\n")
            open(binp, "wb").write(b"fake-bin\n")
            key1 = bc.vm_content_key(src, hdr)
            bc.stamp_write(stamp, key1)
            st = os.stat(src)
            open(src, "wb").write(b"int vm_new;\n")     # 内容变
            os.utime(src, ns=(st.st_atime_ns, st.st_mtime_ns))  # mtime 保持不变
            # 旧判据在同 mtime 内容变化下漏判（不重建）→ 契约抓到
            m2_caught = old_vm_stale(binp, src, hdr) != bc.vm_rebuild_needed(binp, stamp, bc.vm_content_key(src, hdr))
            print("%-4s M2 mtime 判据同 mtime 改内容漏判 → 契约抓到" % ("PASS" if m2_caught else "FAIL"))
            ok = ok and m2_caught
            # M3：内容不变（与 stamp 对齐），mtime 变化——新判据必判保留，旧判据会无谓重建
            os.utime(src, ns=(st.st_atime_ns + 60_000_000, st.st_mtime_ns + 60_000_000))
            open(src, "wb").write(b"int vm_old;\n")     # 还原内容，mtime 已变化
            bc.stamp_write(stamp, key1)                 # stamp 对齐还原后的内容键
            m3_caught = (not bc.vm_rebuild_needed(binp, stamp, key1)) and old_vm_stale(binp, src, hdr)
            print("%-4s M3 mtime 判据同内容改 mtime 无谓重建 → 契约抓到" % ("PASS" if m3_caught else "FAIL"))
            ok = ok and m3_caught
        print("G1_CACHE_LOCK --red %s" % ("OK" if ok else "FAIL"))
        return 0 if ok else 1

    ok = True
    # E1：切任一输出开关 → 键必变
    with _with_env({}):
        base = bc.compile_env_key()
    for name, val in SWITCHES.items():
        with _with_env({name: val}):
            k = bc.compile_env_key()
        good = k != base
        ok = ok and good
        print("%-4s %-16s=%-8s 切开关键变（%s… → %s…）" % ("PASS" if good else "FAIL", name, val, base[:8], k[:8]))
    # E2：默认值归一化——未设置 ≡ 显式关闭/非触发值 → 同一键
    for name, val in INERT.items():
        with _with_env({name: val}):
            k = bc.compile_env_key()
        good = k == base
        ok = ok and good
        print("%-4s %-16s=%-8r 归一同键（命中缓存不失效）" % ("PASS" if good else "FAIL", name, val))
    # E3：TRV_HIR_EXPR / TRV_CPP_IR 已退役 → 不入键（三态同键）
    for name, val in (("TRV_HIR_EXPR", "0"), ("TRV_CPP_IR", "0")):
        with _with_env({name: val}):
            k = bc.compile_env_key()
        good = k == base
        ok = ok and good
        print("%-4s %-12s=%-3s 退役开关同键（单轨 HIR）" % ("PASS" if good else "FAIL", name, val))
    # F 组：VM 内容键判据
    with tempfile.TemporaryDirectory(dir=_bootstrap._R) as d:
        src = os.path.join(d, "vm.c")
        hdr = os.path.join(d, "float.h")
        binp = os.path.join(d, "trirv_vm")
        stamp = os.path.join(d, "trirv_vm.stamp")
        open(src, "wb").write(b"int vm_a;\n")
        open(hdr, "wb").write(b"#pragma once\n")
        key = bc.vm_content_key(src, hdr)
        open(binp, "wb").write(b"fake\n")
        bc.stamp_write(stamp, key)
        c1 = not bc.vm_rebuild_needed(binp, stamp, key)
        print("%-4s F1 内容同 + stamp 匹配 → 保留（不重建）" % ("PASS" if c1 else "FAIL"))
        ok = ok and c1
        st = os.stat(src)
        open(src, "wb").write(b"int vm_b;\n")            # 内容变 1 字节
        os.utime(src, ns=(st.st_atime_ns, st.st_mtime_ns))  # mtime 保持不变
        c2 = bc.vm_rebuild_needed(binp, stamp, bc.vm_content_key(src, hdr))
        print("%-4s F2 同 mtime 改内容 → 必判重建" % ("PASS" if c2 else "FAIL"))
        ok = ok and c2
        open(src, "wb").write(b"int vm_b;\n")       # F2 场景重建：内容变、mtime 不变
        os.utime(src, ns=(st.st_atime_ns, st.st_mtime_ns))
        bc.stamp_write(stamp, bc.vm_content_key(src, hdr))
        os.utime(src, ns=(st.st_atime_ns + 60_000_000, st.st_mtime_ns + 60_000_000))
        open(src, "wb").write(b"int vm_a;\n")            # 内容还原，mtime 已变化
        bc.stamp_write(stamp, key)                       # stamp 对齐还原后的内容键
        c3 = not bc.vm_rebuild_needed(binp, stamp, key)
        print("%-4s F3 同内容改 mtime → 必判保留" % ("PASS" if c3 else "FAIL"))
        ok = ok and c3
        c4 = bc.vm_rebuild_needed(binp, os.path.join(d, "nope.stamp"), key)
        print("%-4s F4 stamp 缺失 → 必判重建" % ("PASS" if c4 else "FAIL"))
        ok = ok and c4
        c5 = bc.vm_rebuild_needed(os.path.join(d, "no.bin"), stamp, key)
        print("%-4s F5 产物缺失 → 必判重建" % ("PASS" if c5 else "FAIL"))
        ok = ok and c5
    print("G1_CACHE_LOCK %s" % ("OK" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
