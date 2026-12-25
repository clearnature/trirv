#!/usr/bin/env python3
"""G3 T1.3：legacy cpp_lower_*.c 清单（12 文件，2,514 行）——输入面/删除前置单一真源。"""
import os

LEGACY_CPP_LOWER = (
    "cpp_lower_call.c", "cpp_lower_ctor.c", "cpp_lower_eh.c", "cpp_lower_eh_stmt.c",
    "cpp_lower_emit.c", "cpp_lower_expr.c", "cpp_lower_globals.c", "cpp_lower_meta.c",
    "cpp_lower_stmt.c", "cpp_lower_switch.c", "cpp_lower_tu.c", "cpp_lower_vtbl.c",
)


def is_legacy_lower(path):
    return os.path.basename(path) in LEGACY_CPP_LOWER
