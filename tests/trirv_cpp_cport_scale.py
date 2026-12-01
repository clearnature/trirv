#!/usr/bin/env python3
"""cpp cport 规模基准套件（0.1.11）。
合成大 TU（500 类 + 2000 函数 ≈ 2500 行）：Python 原型与 tricpp
产物逐字节恒等；tricpp 墙钟 < 5s（回归 O(n²)/挂死）。"""
import os
import subprocess
import sys
import tempfile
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
    out = os.path.join(tempfile.gettempdir(), f"tricpp_scale_{os.getpid()}")
    srcs = sorted(os.path.join(CSRC, f) for f in os.listdir(CSRC)
                  if f.endswith(".c"))
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", CSRC, "-o", out]
                       + srcs, capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"tricpp 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    tmp = tempfile.mkdtemp(prefix="scale_")
    # 预热：macOS 对新二进制首次执行做扫描（0.5–25s 环境噪声），
    # 性能口径必须测稳定态。
    warm_c = os.path.join(tmp, "warm.c")
    subprocess.run([out, os.path.join(ROOT, "cpp", "tests",
                                      "test01_counter.cpp"), warm_c],
                   capture_output=True, text=True, timeout=300)
    src = gen(500, 2000)
    cf = os.path.join(tmp, "big.cpp")
    open(cf, "w").write(src)
    pyc = os.path.join(tmp, "py.c")
    cc_c = os.path.join(tmp, "c.c")
    p = subprocess.run([sys.executable, os.path.join(ROOT, "cpp", "transpiler.py"),
                        cf, pyc], capture_output=True, text=True, timeout=180)
    t0 = time.time()
    c = subprocess.run([out, cf, cc_c], capture_output=True, text=True,
                       timeout=180, errors="replace")
    dt = time.time() - t0
    ok = (p.returncode == 0 and c.returncode == 0 and
          open(pyc, "rb").read() == open(cc_c, "rb").read() and dt < 5.0)
    if not ok:
        print(f"  FAIL scale rc py={p.returncode} c={c.returncode} "
              f"time={dt:.2f}s byte={'equal' if open(pyc,'rb').read()==open(cc_c,'rb').read() else 'diff'}")
        sys.exit(1)
    print(f"scale: 500 classes/2000 funcs byte-identical, tricpp {dt:.2f}s")
    sys.exit(0)


if __name__ == "__main__":
    main()
