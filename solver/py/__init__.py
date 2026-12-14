"""solver —— 见证-校验分离求解器包（py 搜索原型侧）。"""

from .graph import Graph, planted_3col, k4, triangle, c6
from .color3 import color3_solve
from .cnf import CNF, parse_dimacs, cnf_solve
from .witness import verify_coloring, verify_cnf

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), "../.."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)
