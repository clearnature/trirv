#!/usr/bin/env python3
"""selfhost_tcc_column —— L1′ 第二列验收（tri-tcc 构建 tricpp）。

0.1.31 起第二列不再只是探针：本工具直接复用门禁套件
tests/trirv_selfhost_l2_tcc.py，执行
  1. tri-tcc 新鲜度检查/重建（后端源改动拒绝旧二进制）
  2. tri-tcc + cpp/c/port_tcc + guest 运行库 → tricpp_tcc.trv
  3. --version / selftest-types / selftest-units
  4. ABI 尺寸探针：int/long/llong/short=9、char=1、ptr=9；short≡int
  5. L2 全语料：57 正例字节恒等 + 33 反例类码一致

语义背景与剩余边界见 docs/TCC-SECOND-COLUMN.md 与
docs/TCC-BACKEND-PLAN.md。
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))

from trirv_selfhost_l2_tcc import main  # noqa: E402

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

if __name__ == "__main__":
    sys.exit(main())
