#!/usr/bin/env python3
"""0.1.31 L1′ 第二列：tri-tcc 构建的 tricpp 全语料对照（交叉验证列）。

口径（第二列不是替代 trirv_cc，而是独立后端语义对照）：
  1. tri-tcc 二进制须新于 tri-gen/tccgen/tccpp/tcc.h/tcctok/tccdefs；
     过期则 `make -C tinycc trirv-tcc` 重建（拒绝旧二进制假绿）。
  2. tri-tcc + cpp/c/port_tcc 适配层 + guest 运行库 → tricpp_tcc.trv。
  3. 自检：--version = tricpp 0.1.9；types 7 PASS / 0 FAIL；
     units 15 PASS / 0 FAIL。
  4. ABI 探针：sizeof(int/long/long long/short/char/ptr) = 9/9/9/9/1/9；
     short ≡ int（short s=70000 不窄化）——方言 ABI §4 char=1，其余=9。
  5. L2（单轨 HIR）：60 活跃正例 .hir SHA-256 == `cpp_corpus_hir_sha.json`；53 反例 [类]+码一致；
     17 EH 正例归档 tests/archive/eh/ 并断言 guest 确定性拒收（ADR adr-no-exceptions-single-hir.md）。
"""
import json
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401
from _frozen_frontend import golden_entries, sha256_file

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
          "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
          "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "cc", "-I", "tinycc/include"]
LIBS = ["cpp/c/port/port_rt.c", "cc/libc.c", "cc/musl.c",
        "cpp/c/port_tcc/syscall_shim.c"]
ABI_WANT = "int=8 long=8 ll=8 short=8 char=1 ptr=8; short-int=1"   # 40-trit：字=8 tryte（tri-gen PTR_SIZE=8）


def run(cmd, timeout=300, cwd=ROOT, env=None):
    return subprocess.run(cmd, capture_output=True, text=True,
                          errors="replace", cwd=cwd, timeout=timeout,
                          env=env)


def tcc_fresh():
    """tri-tcc 新鲜度按**内容哈希**判定（mtime 判据已实证漏检：make 只重链旧 .o
    会抬高二进制 mtime 而对象仍是旧源编译——T-0 实录）。deps 内容哈希与上次重建
    时记录不一致即强制 make 重建并更新指纹。返回 (ok, 说明)。"""
    import hashlib
    deps = ["tri-gen.c", "tri-link.c", "tccgen.c", "tccpp.c", "tcc.h",
            "tcctok.h", "include/tccdefs.h"]
    if not os.path.exists(TCC):
        return False, "tinycc/trirv-tcc 不存在"
    h = hashlib.sha256()
    for d in deps:
        p = os.path.join(ROOT, "tinycc", d)
        if os.path.exists(p):
            h.update(d.encode())
            h.update(open(p, "rb").read())
    h.update(open(TCC, "rb").read())
    digest = h.hexdigest()
    fp = os.path.join(ROOT, "tinycc", ".trirv-tcc.fresh.sha")
    if os.path.exists(fp) and open(fp).read().strip() == digest:
        return True, "fresh"
    r = run(["make", "-C", "tinycc", "trirv-tcc", "-j4"], timeout=300)
    if r.returncode != 0:
        return False, f"重建失败：{(r.stdout + r.stderr).strip()[-200:]}"
    # 重建后再算一次（二进制内容变了）；把新指纹落盘供下次比对
    h2 = hashlib.sha256()
    for d in deps:
        pp = os.path.join(ROOT, "tinycc", d)
        if os.path.exists(pp):
            h2.update(d.encode())
            h2.update(open(pp, "rb").read())
    h2.update(open(TCC, "rb").read())
    with open(fp, "w") as f:
        f.write(h2.hexdigest())
    return True, "rebuilt (hash changed)"

# P0（support_tiers 拍板）：tri-tcc 新鲜度在 import 期强制（内容哈希判据），
# 所有经本模块取 TCC 的套件自动获得「上游源改动必重编」保障，杜绝旧 .o 假绿。
TCC_FRESH_NOTE = tcc_fresh()[1]


def build_tricpp(out):
    """tri-tcc 全量构建 cpp/c + guest 运行库。返回 (trv, err)。"""
    trv = os.path.join(out, "tricpp_tcc.trv")
    if os.path.exists(trv):
        os.remove(trv)
    srcs = sorted(os.path.join("cpp", "c", f)
                  for f in os.listdir(os.path.join(ROOT, "cpp", "c"))
                  if f.endswith(".c")) + ["cc/type.c", "cc/arena.c", "cc/hir.c"]
    r = run([TCC] + CFLAGS + srcs + LIBS
            + ["-o", os.path.relpath(trv, ROOT)], timeout=300)
    if r.returncode != 0:
        return None, f"build rc={r.returncode}: {(r.stdout + r.stderr).strip()[-240:]}"
    if not os.path.exists(trv):
        return None, "产物未生成"
    return trv, None


def guest(trv, args, timeout=120):
    return run([VM, os.path.relpath(trv, ROOT), "--"] + args, timeout=timeout)


def cat_code(text):
    m = re.search(r"\[(SemaError|ParseError|LexError)\](?: ([A-Z]\d):)?", text)
    return (m.group(1), m.group(2)) if m else (None, None)


def abi_probe(out, trv):
    """ABI 尺寸 + short≡int 探针（tri-tcc 自编自跑）。"""
    src = os.path.join(out, "abi_probe.c")
    trv_abi = os.path.join(out, "abi_probe.trv")
    with open(src, "w") as fp:
        fp.write('#include <stdio.h>\n'
                 'int main(void) {\n'
                 '    short s = 70000;\n'
                 '    printf("int=%d long=%d ll=%d short=%d char=%d ptr=%d; "\n'
                 '           "short-int=%d\\n",\n'
                 '           (int)sizeof(int), (int)sizeof(long),\n'
                 '           (int)sizeof(long long), (int)sizeof(short),\n'
                 '           (int)sizeof(char), (int)sizeof(void *),\n'
                 '           s == 70000);\n'
                 '    return 0;\n'
                 '}\n')
    r = run([TCC] + CFLAGS + [os.path.relpath(src, ROOT)] + LIBS
            + ["-o", os.path.relpath(trv_abi, ROOT)], timeout=300)
    if r.returncode != 0:
        return f"ABI 探针构建失败 rc={r.returncode}: {(r.stdout + r.stderr).strip()[-200:]}"
    g = run([VM, os.path.relpath(trv_abi, ROOT)], timeout=120)
    line = [ln for ln in (g.stdout or "").splitlines() if "int=" in ln]
    got = line[-1].strip() if line else "(无输出)"
    if g.returncode != 0 or got != ABI_WANT:
        return f"ABI 不符：got={got!r} want={ABI_WANT!r} rc={g.returncode}"
    return None


def main(verbose=True):
    out = _bootstrap.project_tmp("selfhost_l2_tcc")
    os.makedirs(out, exist_ok=True)

    ok, why = tcc_fresh()
    if verbose:
        print(f"  · tri-tcc：{why}")
    if not ok:
        print(f"  FAIL [tri-tcc] {why}")
        return 1

    trv, err = build_tricpp(out)
    if err:
        print(f"  FAIL [build] {err}")
        return 1
    if verbose:
        print(f"  · tricpp_tcc.trv：{os.path.getsize(trv)} B")

    checks = [("--version", "tricpp 0.1.9"),
              ("selftest-types", "types 自检：7 PASS / 0 FAIL"),
              ("selftest-units", "units: 15 PASS / 0 FAIL")]
    for arg, want in checks:
        g = guest(trv, [arg])
        if g.returncode != 0 or want not in (g.stdout + g.stderr):
            got = [ln for ln in (g.stdout + g.stderr).splitlines() if ln.strip()]
            print(f"  FAIL [{arg}] rc={g.returncode} "
                  f"tail={got[-1][:120] if got else '(无输出)'}")
            return 1

    err = abi_probe(out, trv)
    if err:
        print(f"  FAIL [abi] {err}")
        return 1

    tests = sorted(f for f in os.listdir(os.path.join(ROOT, "cpp", "tests"))
                   if f.endswith(".cpp"))
    entries = golden_entries()
    hir_golden = json.load(open(os.path.join(ROOT, "tests", "golden",
                                             "cpp_corpus_hir_sha.json"), encoding="utf-8"))
    gc = os.path.join(out, "guest.hir")
    gc_rel = os.path.relpath(gc, ROOT)
    pos = neg = eh = 0
    bad = []
    for fn in tests:
        src = os.path.join("cpp", "tests", fn)
        if os.path.exists(gc):
            os.remove(gc)
        e = entries.get(fn)
        if e is None:
            bad.append((fn, "Golden 缺条目"))
            continue
        g = guest(trv, [src, gc_rel])
        if e.get("kind") == "positive":
            if g.returncode != 0 or not os.path.exists(gc):
                bad.append((fn, f"guest reject rc={g.returncode} tail={(g.stdout + g.stderr)[-120:]}"))
                continue
            if sha256_file(gc) != hir_golden.get(fn):
                bad.append((fn, "HIR byte diff"))
                continue
            pos += 1
        else:
            want_cls, want_code = e.get("error"), e.get("code")
            gc_cat, gc_code = cat_code(g.stdout + g.stderr)
            if g.returncode == 0:
                bad.append((fn, "guest accepted"))
            elif gc_cat != want_cls or (want_cls == "SemaError" and gc_code != want_code):
                bad.append((fn, f"class/code golden={want_cls}:{want_code} guest={gc_cat}:{gc_code}"))
            else:
                neg += 1

    eh_dir = os.path.join(ROOT, "tests", "archive", "eh")
    for fn in sorted(f for f in os.listdir(eh_dir) if f.endswith(".cpp")):
        src = os.path.join("tests", "archive", "eh", fn)
        gc2 = os.path.join(out, "guest_eh.hir")
        gc2_rel = os.path.relpath(gc2, ROOT)
        if os.path.exists(gc2):
            os.remove(gc2)
        g = guest(trv, [src, gc2_rel])
        if g.returncode != 0 and not os.path.exists(gc2):
            eh += 1
        else:
            bad.append((fn, f"EH archive not rejected rc={g.returncode} out={os.path.exists(gc2)}"))

    for fn, why in bad[:10]:
        print(f"  FAIL [{fn}] {why}")
    print(f"L1′ 第二列 tri-tcc（单轨 HIR）：{pos} 正例 HIR 恒等 / {neg} 反例类码一致 / "
          f"{eh} EH 归档拒收 / {len(bad)} FAIL / {len(tests)} 活跃 + 17 归档；ABI {ABI_WANT}")
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
