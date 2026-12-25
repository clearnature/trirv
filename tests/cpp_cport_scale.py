#!/usr/bin/env python3
"""cpp cport 规模基准套件（单轨 HIR）。

合成大 TU（500 类 + 2000 函数 ≈ 2500 行）：tricpp 默认直出 HIR 产物 SHA-256
命中 HIR golden `tests/golden/cpp_scale_hir_sha.json`；tricpp 墙钟 < 5s。"""
import hashlib
import json
import os
import subprocess
import sys
import time

import _bootstrap
from _build_cache import build_cport

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GOLDEN = os.path.join(ROOT, "tests", "golden", "cpp_scale_hir_sha.json")


def gen(ncls, nfn):
    out = []
    for i in range(ncls):
        out.append(f"class C{i} {{ int a{i}; public: C{i}(int x):a{i}(x){{}} "
                   f"int g{i}(){{return a{i};}} }};")
    for i in range(nfn):
        out.append(f"int f{i}(int x){{ return x + {i}; }}")
    out.append("int main(){ C0 c(1); return c.g0(); }")
    return "\n".join(out) + "\n"


def sha256_file(path):
    with open(path, "rb") as fp:
        return hashlib.sha256(fp.read()).hexdigest()


def main():
    out = build_cport()
    tmp = _bootstrap.run_dir()
    os.makedirs(tmp, exist_ok=True)
    env = {k: v for k, v in os.environ.items() if k != "TRV_CPP_IR"}
    # 预热：macOS 对新二进制首次执行做扫描（0.5–25s 环境噪声），
    # 性能口径必须测稳定态。
    warm_h = os.path.join(tmp, "warm.hir")
    subprocess.run([out, os.path.join(ROOT, "cpp", "tests", "test01_counter.cpp"), warm_h],
                   capture_output=True, text=True, timeout=300, env=env)
    src = gen(500, 2000)
    cf = os.path.join(tmp, "big.cpp")
    open(cf, "w").write(src)
    hf = os.path.join(tmp, "big.hir")
    if os.path.exists(hf):
        os.remove(hf)
    t0 = time.time()
    c = subprocess.run([out, cf, hf], capture_output=True, text=True,
                       timeout=180, errors="replace", env=env)
    dt = time.time() - t0
    want = json.load(open(GOLDEN, encoding="utf-8")).get("scale")
    ok = (c.returncode == 0 and want is not None and os.path.exists(hf)
          and sha256_file(hf) == want and dt < 5.0)
    if not ok:
        got = sha256_file(hf) if os.path.exists(hf) else "-"
        print(f"  FAIL scale rc={c.returncode} time={dt:.2f}s sha={got[:16]} want={str(want)[:16]}")
        return 1
    print(f"scale: 500 classes/2000 funcs HIR match golden, tricpp {dt:.2f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
