#!/usr/bin/env python3
"""TRV1 分段比较：code / rodata / data / 段表。

用法：
  python3 tools/selfhost_diff.py A.trv B.trv [--max-diffs N]

输出：
  - header n_inst、code 字节是否一致、差异字节数
  - 每个段的 addr/len/hash/差异字节数
  - 可选：前 N 个差异偏移（hexdump 上下文）
"""
import argparse
import hashlib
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
    if data[:4] != b"TRV1":
        raise SystemExit(f"{path}: not TRV1")
    n_inst, n_seg = struct.unpack_from("<II", data, 8)
    code = data[16:16 + 4 * n_inst]
    off = 16 + 4 * n_inst
    segs = []
    for _ in range(n_seg):
        addr, ln = struct.unpack_from("<II", data, off)
        off += 8
        segs.append((addr, data[off:off + ln]))
        off += ln
    return n_inst, code, segs, len(data)


def sha(b):
    return hashlib.sha256(b).hexdigest()[:16]


def diff_count(a, b):
    n = min(len(a), len(b))
    d = sum(1 for i in range(n) if a[i] != b[i])
    return d + abs(len(a) - len(b))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--max-diffs", type=int, default=8)
    args = ap.parse_args()

    na, ca, sa, la = load(args.a)
    nb, cb, sb, lb = load(args.b)
    print(f"A {args.a}: size={la} n_inst={na} segments={len(sa)}")
    print(f"B {args.b}: size={lb} n_inst={nb} segments={len(sb)}")
    print(f"code: equal={ca == cb} diff_bytes={diff_count(ca, cb)} "
          f"shaA={sha(ca)} shaB={sha(cb)}")
    if ca != cb and args.max_diffs:
        shown = 0
        for i, (x, y) in enumerate(zip(ca, cb)):
            if x != y:
                print(f"  code[{i:#x}] {x:02x} != {y:02x}")
                shown += 1
                if shown >= args.max_diffs:
                    break
    for i in range(max(len(sa), len(sb))):
        if i >= len(sa) or i >= len(sb):
            print(f"seg{i}: only in {'B' if i >= len(sa) else 'A'}")
            continue
        aa, da = sa[i]
        ab, db = sb[i]
        print(f"seg{i}: addr {aa}/{ab} len {len(da)}/{len(db)} "
              f"equal={da == db} diff_bytes={diff_count(da, db)} "
              f"shaA={sha(da)} shaB={sha(db)}")
        if da != db and args.max_diffs:
            shown = 0
            for k, (x, y) in enumerate(zip(da, db)):
                if x != y:
                    print(f"  data[{k:#x}] {x:02x} != {y:02x}")
                    shown += 1
                    if shown >= args.max_diffs:
                        break
    return 0


if __name__ == "__main__":
    sys.exit(main())
