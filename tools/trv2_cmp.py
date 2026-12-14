#!/usr/bin/env python3
"""trv2_cmp —— 逐指令比较两个 TRV2 文件（自举差分诊断）。

TRV2 容器：b"TRV2" | u32 ver | u32 n_trytes | u32 n_seg | tryte 流 | 段表。
流内指令变长：首 tryte % 27（opcode）>= 23 → TC 压缩 3 tryte，否则 4 tryte。
每 tryte 5 trit，指令字 = Σ tryte_i * 243^i。

输出：两文件指令数、宽度表差异、逐槽字差异（槽号 / opcode / 首差 tryte）。
"""
import struct
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)


def load(path):
    data = open(path, "rb").read()
    if data[:4] != b"TRV2":
        raise SystemExit(f"{path}: 非 TRV2 ({data[:4]!r})")
    ver, n_trytes, n_seg = struct.unpack_from("<III", data, 4)
    stream = data[16:16 + n_trytes]
    words, widths, offs = [], [], []
    p = 0
    while p < len(stream):
        w = 3 if stream[p] % 27 >= 23 else 4
        if p + w > len(stream):
            break
        v = 0
        q = 1
        for j in range(w):
            v += stream[p + j] * q
            q *= 243
        words.append(v)
        widths.append(w)
        offs.append(p)
        p += w
    return dict(ver=ver, n_trytes=n_trytes, n_seg=n_seg,
                words=words, widths=widths, offs=offs, stream=stream)


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: trv2_cmp.py A.trv B.trv")
    a, b = load(sys.argv[1]), load(sys.argv[2])
    print(f"A {sys.argv[1]}: ver={a['ver']} trytes={a['n_trytes']} "
          f"inst={len(a['words'])} segs={a['n_seg']}")
    print(f"B {sys.argv[2]}: ver={b['ver']} trytes={b['n_trytes']} "
          f"inst={len(b['words'])} segs={b['n_seg']}")
    if len(a["words"]) != len(b["words"]):
        print(f"!! 指令数不同: {len(a['words'])} vs {len(b['words'])}")
    diffs = []
    for i in range(min(len(a["words"]), len(b["words"]))):
        if a["words"][i] != b["words"][i]:
            diffs.append(i)
    print(f"差异槽数: {len(diffs)}")
    prev = None
    for i in diffs:
        gap = "" if prev is None else f" (+{i - prev})"
        wa = a["words"][i]
        wb = b["words"][i]
        print(f"  slot {i}{gap}: opA={wa % 27} w={a['widths'][i]} "
              f"wordA={wa} wordB={wb}  A={a['words'][i]:#x} B={b['words'][i]:#x}")
        prev = i
    # 若差异槽连续成簇，给出簇区间
    if diffs:
        clusters = []
        s = p = diffs[0]
        for i in diffs[1:]:
            if i == p + 1:
                p = i
            else:
                clusters.append((s, p))
                s = p = i
        clusters.append((s, p))
        print("簇: " + ", ".join(f"[{s}..{p}]" for s, p in clusters))


if __name__ == "__main__":
    main()
