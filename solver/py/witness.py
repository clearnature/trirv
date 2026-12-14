"""witness —— 见证格式与独立校验（py 侧镜像 witness.c 语义）。"""
from .cnf import CNF

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), "../.."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)


def verify_coloring(n, edges, colors):
    """着色见证独立复验：返回 True = 所有边两端异色。"""
    return all(colors[u] != colors[v] for (u, v) in edges)


def verify_cnf(cnf, assign):
    """CNF 见证独立复验：赋值满足全部子句。"""
    return cnf.satisfied(assign)


def color_str(colors):
    return "".join(chr(48 + c) for c in colors)
