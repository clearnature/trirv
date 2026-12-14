#!/usr/bin/env python3
"""R1 三向差分门禁：clang / tri-tcc / nc_v26 / parallel1_fpfix。"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TOOL = os.path.join(ROOT, "tools/three_way_c.py")


def main():
    r = subprocess.run([sys.executable, TOOL], cwd=ROOT,
                       capture_output=True, text=True, timeout=600)
    print((r.stdout or "") + (r.stderr or ""), end="")
    return 0 if r.returncode == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
