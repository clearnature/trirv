#!/usr/bin/env python3
"""cpp cport 规模基准套件（0.1.11；W3.6 冻结口径）。
合成大 TU（500 类 + 2000 函数 ≈ 2500 行）：tricpp 产物 SHA-256 命中
冻结快照；tricpp 墙钟 < 5s（回归 O(n²)/挂死）。"""
import os
import subprocess
import sys
import tempfile

from _build_cache import build_cport
from _frozen_frontend import sha256_file, snapshot
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")


def gen(ncls, nfn):
    out = []
    for i in range(ncls):
        out.append(f"class C{i} {{ int a{i}; public: C{i}(int x):a{i}(x){{}} "
                   f"int g{i}(){{return a{i};}} }};")
    for i in range(nfn):
        out.append(f"int f{i}(int x){{ return x + {i}; }}")
    out.append("int main(){ C0 c(1); return c.g0(); }")
    return "\n".join(out) + "\n"


def main():
    out = build_cport()
    tmp = tempfile.mkdtemp(prefix="scale_")
    # 预热：macOS 对新二进制首次执行做扫描（0.5–25s 环境噪声），
    # 性能口径必须测稳定态。
    warm_c = os.path.join(tmp, "warm.c")
    subprocess.run([out, os.path.join(ROOT, "cpp", "tests",
                                      "test01_counter.cpp"), warm_c],
                   capture_output=True, text=True, timeout=300,
                   env=dict(os.environ, TRV_CPP_IR="0"))
    src = gen(500, 2000)
    cf = os.path.join(tmp, "big.cpp")
    open(cf, "w").write(src)
    cc_c = os.path.join(tmp, "c.c")
    t0 = time.time()
    c = subprocess.run([out, cf, cc_c], capture_output=True, text=True,
                       timeout=180, errors="replace",
                       env=dict(os.environ, TRV_CPP_IR="0"))
    dt = time.time() - t0
    want = snapshot().get("scale_sha256")
    ok = (c.returncode == 0 and want is not None and
          os.path.exists(cc_c) and sha256_file(cc_c) == want and dt < 5.0)
    if not ok:
        got = sha256_file(cc_c) if os.path.exists(cc_c) else "-"
        print(f"  FAIL scale rc={c.returncode} time={dt:.2f}s "
              f"sha={got[:16]} want={str(want)[:16]}")
        sys.exit(1)
    print(f"scale: 500 classes/2000 funcs match frozen, tricpp {dt:.2f}s")
    sys.exit(0)


if __name__ == "__main__":
    main()
