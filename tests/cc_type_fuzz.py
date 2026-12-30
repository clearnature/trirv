#!/usr/bin/env python3
"""trirv_cc Type ADT 布局模糊测试（纯三进制 ABI）。

随机生成 struct（char/int/__tint2/数组）→ 生成 C 的 sizeof + 成员偏移
校验和 → Python oracle 独立计算 → 编译运行对比。覆盖 Type ADT
生产路径（ty_bytes_w/struct_type_cb）与 ABI：
  - 成员默认 9 对齐；直接 __tint2 成员 4 对齐；
  - 数组按元素大小；char=1、int=9、__tint2=4；
  - struct 尺寸按 max(9, 成员对齐) 圆整；空 struct=0（TriRV 扩展口径）。
"""
import argparse
import os
import random
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")

KINDS = ["char", "int", "__tint2"]


def size_align(ty):
    # 40-trit 布局 = type.c 逐位口径：成员自然 size、放置对齐 tint2=4 / 其余=8、
    # 数组 = 元素 size×n（元素紧排，不逐元素占槽）。
    if ty.endswith("]"):
        base = ty[:ty.rindex("[")]
        n = int(ty[ty.rindex("[") + 1:-1])
        es, aln = size_align(base)
        return es * n, aln
    if ty == "char":
        return 1, 1
    if ty == "__tint2":
        return 4, 4
    return 8, 8


def gen_struct(rng, idx):
    nf = rng.randint(1, 6)
    fields = []
    for j in range(nf):
        k = rng.choice(KINDS)
        if rng.random() < 0.35:
            n = rng.randint(1, 4)
            ty = "%s[%d]" % (k, n)
        else:
            ty = k
        fields.append(("f%d" % j, ty))
    off = 0
    maxaln = 8
    desc = []
    for name, ty in fields:
        sz, ft_aln = size_align(ty)
        place = 4 if ty == "__tint2" else 8     # type.c：放置对齐 tint2=4 档，其余 8
        off = (off + place - 1) // place * place
        desc.append((name, ty, off))
        off += sz
        if ft_aln > maxaln:
            maxaln = ft_aln
    size = ((off + maxaln - 1) // maxaln) * maxaln
    if fields and size < 8:
        size = 8
    return {"name": "S%d" % idx, "fields": desc, "size": size}


def emit(structs):
    lines = []
    for s in structs:
        decls = []
        for nm, ty, _ in s["fields"]:
            if ty.endswith("]"):
                base = ty[:ty.rindex("[")]
                dim = ty[ty.rindex("["):]
                decls.append("%s %s%s;" % (base, nm, dim))
            else:
                decls.append("%s %s;" % (ty, nm))
        lines.append("struct %s { %s };" % (s["name"], " ".join(decls)))
    lines.append("int main(void){ int s=0;")
    for s in structs:
        lines.append("  s = s + (int)sizeof(struct %s);" % s["name"])
        lines.append("  { struct %s v;" % s["name"])
        for nm, _, _ in s["fields"]:
            lines.append(
                "    s = s + (int)((char*)&v.%s - (char*)&v);" % nm)
        lines.append("  }")
    lines.append("  return s % 256;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def oracle(structs):
    v = 0
    for s in structs:
        v += s["size"]
        v += sum(off for _, _, off in s["fields"])
    return v % 256


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--cases", type=int, default=50)
    ap.add_argument("--keep", action="store_true")
    args = ap.parse_args()
    rng = random.Random(args.seed)
    structs = [gen_struct(rng, i) for i in range(args.cases)]
    d = _bootstrap.run_dir()
    src = os.path.join(d, "type_fuzz.c")
    out = os.path.join(d, "type_fuzz.trv")
    open(src, "w").write(emit(structs))
    from _build_cache import build_host_cc
    cc = build_host_cc()
    r = subprocess.run([cc, os.path.relpath(src, ROOT),
                        os.path.relpath(out, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=180)
    if r.returncode != 0 or not os.path.exists(out):
        print("FAIL compile: " + ((r.stdout or "") + (r.stderr or ""))[-500:])
        return 1
    rr = subprocess.run([VM, "-m", "100000000", out], cwd=ROOT,
                        capture_output=True, text=True, timeout=60)
    got = rr.returncode
    want = oracle(structs)
    ok = got == want
    print("type layout fuzz: %d structs seed=%d got=%d want=%d %s" %
          (len(structs), args.seed, got, want, "PASS" if ok else "FAIL"))
    if not ok:
        print("  c-source: " + src)
        print("  trv: " + out)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
