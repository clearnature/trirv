#!/usr/bin/env python3
"""打印 M2-3b 进度账本（docs/progress-ledger.json）：批次、源码指纹、四项类型串棘轮、自举堆峰值。

账本由实现标准锁（tests/trirv_selfhost_std_lock.py，L3）核对：最后一条贴着当前 cc/cc.c 与四项棘轮。
本工具只读、只打印，给跨会话恢复时一眼看清「走到哪一批、离红线多远」。

用法：python3 tools/ledger_show.py            账本路径可用 docs/progress-ledger.json 的相对位置覆盖：
      python3 tools/ledger_show.py <账本.json>"""
import json
import os
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "docs", "progress-ledger.json")
led = json.load(open(path, encoding="utf-8"))
cap = led["heap_capacity_tryte"]
red = led["heap_redline_pct"]
KEYS = ("ty_decl", "bridge", "ty_helper", "ty_strcmp")

print("%s" % led.get("title", ""))
print("%-12s %-9s %-17s %-16s %12s %7s %6s  %s" % ("批次", "提交", "源码指纹", "棘轮 声/桥/助/比", "堆峰值", "占比", "行数", "L3 / 差分"))
for e in led["entries"]:
    r = e["ratchet"]
    peak = e["heap_peak_tryte"]
    print("%-12s %-9s %-17s %-16s %12d %6.2f%% %6s  %s / %s" % (
        e["batch"], e.get("commit", "-"), e["src_sha256_16"], "/".join(str(r.get(k, "?")) for k in KEYS),
        peak, peak * 100.0 / cap, e.get("lines", "-"), e.get("l3", "-"), e.get("diffid", "-")))
last = led["entries"][-1]
room = int(cap * red / 100.0) - last["heap_peak_tryte"]
print("红线 %.1f%% = %d tryte；最新一批 %s 距红线 %s tryte（约 %d 行源码，按每行约 2,400 tryte 折算）" % (
    red, int(cap * red / 100.0), last["batch"], "{:,}".format(room), room // 2400))
