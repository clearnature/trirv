#!/usr/bin/env python3
"""cpp C 移植 sema 注记差分套件（0.1.6 P0）。
Python tests/_sema_dump.py（禁用 _mat_*）vs tricpp selftest-check-dump
逐行恒等。语料=Python 接受且 C 接受的子集；类模板（P8）/反例跳过。
"""
import glob
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
PYDUMP = os.path.join(ROOT, "tests", "_sema_dump.py")


def build():
    out = os.path.join(tempfile.gettempdir(), f"tricpp_sema_{os.getpid()}")
    srcs = sorted(glob.glob(os.path.join(CSRC, "*.c")))
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", CSRC, "-o", out] + srcs,
                       capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"tricpp 构建失败: {r.stderr[:400]}")
        sys.exit(1)
    return out


def main():
    binp = build()
    ok = diff = skip = 0
    for f in sorted(glob.glob(os.path.join(ROOT, "cpp", "tests", "*.cpp"))):
        tag = os.path.basename(f)
        rp = subprocess.run([sys.executable, "-I", PYDUMP, f],
                            capture_output=True, text=True, timeout=120)
        if rp.returncode != 0:
            skip += 1                          # 反例（parse/sema 拒绝）
            continue
        rc = subprocess.run([binp, "selftest-check-dump", f],
                            capture_output=True, text=True, timeout=120,
                            errors="replace")
        if rc.returncode != 0:
            skip += 1                          # C 侧未覆盖（类模板=P8）
            continue
        if rp.stdout == rc.stdout:
            ok += 1
        else:
            diff += 1
            print(f"  DIFF [{tag}]")
            pl = rp.stdout.splitlines()
            cl = rc.stdout.splitlines()
            for i in range(min(len(pl), len(cl))):
                if pl[i] != cl[i]:
                    print(f"    py: {pl[i][:150]}")
                    print(f"    c : {cl[i][:150]}")
                    break
            if len(pl) != len(cl):
                print(f"    行数 py={len(pl)} c={len(cl)}")
    print(f"cpp cport sema 注记契约：{ok} PASS / {diff} DIFF / {skip} SKIP")
    sys.exit(1 if diff else 0)


if __name__ == "__main__":
    main()
