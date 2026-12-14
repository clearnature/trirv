#!/usr/bin/env python3
"""fuzzmut —— trirv_cc 变异模糊：对正例语料做随机破坏，检查被测编译器的错误面。

每个种子（基线编译器能单独编过的 .c，库文件补一个空 main）做 N 个变异体，逐个喂给被测编译器，按问题归类：
  signal             被测编译器被信号杀死（SIGSEGV / SIGABRT …）
  timeout            超时（--timeout，默认 8 s）
  output_on_error    出错（rc≠0）却留下了产物
  odd_rc             退出码不是 0 / 1 / 2
  base_ok_new_reject 基线编过、被测拒绝（能力回退）
  base_reject_new_ok 基线拒绝、被测编过（多收）
  first_diag         两边都拒绝但首条诊断不同
  base_crash         基线自己被信号杀死（只记录，不算被测的问题）
硬性问题 = signal / timeout / output_on_error / odd_rc / base_ok_new_reject / base_reject_new_ok / first_diag。
变异种类：del(删 1–12 字符) ins(插入一个记号) trunc(截断) dupline(重复一行) delline(删一行)
          swap(相邻字符对换) idchar(改一个标识符字符) cutparen(删一个括号/花括号) kmut(叠加 2–3 种)

用法：python3 tools/fuzzmut.py --out <仓库 tmp/ 下的目录> [--new <被测编译器>] [--base <基线编译器>]
         [--n 40] [--seed 1] [--maxseeds 400] [--maxbytes 6000] [--kinds del,ins,…] [--limit 400]
         [--timeout 8] [--jobs 1] [--base-pre-s4]
  --new   省略时用 cc/cc.c 的宿主构建（tests/_build_cache.build_host_cc）
  --base  省略时用被测编译器自己当基线（只剩 signal / timeout / output_on_error / odd_rc 这些绝对检查）
  --base-pre-s4  基线是 M2-2/S4 之前的编译器时打开：把「基线在文件尾越界读 / 数字当名字误诊」造成的
          首条诊断差异单列为 base_artifact，不算硬性问题
只用于宿主构建的 trirv_cc（参数是「输入 输出」，不是 -o）。样本与产物只放仓库 tmp/ 下。
退出码：0=没有硬性问题；1=出现硬性问题（样本保存在 --out，每类至多 --limit 个）。
"""
import argparse
import glob
import os
import random
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HARD = ("signal", "timeout", "output_on_error", "odd_rc", "base_ok_new_reject", "base_reject_new_ok", "first_diag")
TOK = [";", "{", "}", "(", ")", ",", "=", "*", ":", "1.5", "#error x\n", ".", "[", "]", "struct", "int", "return",
       "x", "1e9", "L\"a\"", "..", "@", "case", "default", "if", "else", "for", "while", "do", "switch", "[0]", ".x",
       "= 1", "(int){7}", "_Alignas(", "[[packed]]", "#if", "#endif", "#define", "typedef", "sizeof", "->", "++", "?",
       "\\", "\"abc", "'a", "0x", "...", ":", "::", "&&", "|", "&", "auto", "constexpr", "static", "extern", "union",
       "enum", "void", "char", "double", "float", "goto", "break", "continue"]
PATS = ["tests/corpus/c11_c23/*.c", "tests/corpus/*.c", "tests/corpus/three_way_c/*.c", "libc-musl/musl_tri/*.c",
        "cpp/c/port/*.c", "cpp/c/port_host/*.c", "cpp/tests/*.c", "solver/c/*.c", "*.c"]
INC = ["-I", os.path.join(ROOT, "cpp/c/port"), "-I", os.path.join(ROOT, "cpp/c/port_host"), "-I", os.path.join(ROOT, "cc")]
MAIN = "\nint main(void){ return 0; }\n"


def m_del(s):
    if not s:
        return s
    i = random.randrange(len(s))
    return s[:i] + s[i + random.randint(1, 12):]


def m_ins(s):
    i = random.randrange(len(s) + 1)
    return s[:i] + random.choice(TOK) + s[i:]


def m_trunc(s):
    i = random.randrange(len(s) + 1)
    return s[:i]


def m_dupline(s):
    L = s.split("\n")
    i = random.randrange(len(L))
    L.insert(i, L[i])
    return "\n".join(L)


def m_delline(s):
    L = s.split("\n")
    i = random.randrange(len(L))
    del L[i]
    return "\n".join(L)


def m_swap(s):
    if len(s) < 2:
        return s
    i = random.randrange(len(s) - 1)
    return s[:i] + s[i + 1] + s[i] + s[i + 2:]


def m_idchar(s):
    idx = [i for i, c in enumerate(s) if c.isalpha() or c == "_"]
    if not idx:
        return s
    i = random.choice(idx)
    return s[:i] + random.choice(["_", "q", "0", "9", "#", "$", " ", "\\", "%", "~"]) + s[i + 1:]


def m_cutparen(s):
    idx = [i for i, c in enumerate(s) if c in "(){}[]"]
    if not idx:
        return s
    i = random.choice(idx)
    return s[:i] + s[i + 1:]


MUT = {"del": m_del, "ins": m_ins, "trunc": m_trunc, "dupline": m_dupline, "delline": m_delline, "swap": m_swap,
       "idchar": m_idchar, "cutparen": m_cutparen}


def mutate(s, kind):
    if kind == "kmut":
        for _ in range(random.randint(2, 3)):
            s = random.choice(list(MUT.values()))(s)
        return s
    return MUT[kind](s)


def main():
    ap = argparse.ArgumentParser(description="trirv_cc 变异模糊（见文件头）")
    ap.add_argument("--new", help="被测编译器（宿主构建的 trirv_cc）；省略 = cc/cc.c 的宿主构建")
    ap.add_argument("--base", help="基线编译器；省略 = 被测编译器自己")
    ap.add_argument("--out", required=True, help="输出目录，必须在仓库 tmp/ 下")
    ap.add_argument("--n", type=int, default=40, help="每个种子的变异数")
    ap.add_argument("--seed", type=int, default=1, help="随机种子")
    ap.add_argument("--maxseeds", type=int, default=400)
    ap.add_argument("--maxbytes", type=int, default=6000, help="种子文件大小上限")
    ap.add_argument("--kinds", default="del,ins,trunc,dupline,delline,swap,idchar,cutparen,kmut")
    ap.add_argument("--limit", type=int, default=400, help="每类问题的样本保存上限")
    ap.add_argument("--timeout", type=float, default=8, help="单次编译超时（秒）")
    ap.add_argument("--jobs", type=int, default=1, help="并发编译的线程数（结果与 --jobs 1 逐个相同）")
    ap.add_argument("--base-pre-s4", action="store_true", help="基线是 S4 之前的编译器：已知的基线缺陷单列，不算硬性问题")
    a = ap.parse_args()

    new = os.path.abspath(a.new) if a.new else None
    if new is None:
        sys.path.insert(0, os.path.join(ROOT, "tests"))
        from _build_cache import build_host_cc
        new = os.path.abspath(build_host_cc())
    base = os.path.abspath(a.base) if a.base else new
    outdir = os.path.abspath(a.out)
    tmp_root = os.path.join(ROOT, "tmp")
    if not outdir.startswith(tmp_root + os.sep):
        raise SystemExit("--out 必须在仓库 tmp/ 下（现在是 %s）" % outdir)
    os.makedirs(outdir, exist_ok=True)
    KINDS = a.kinds.split(",")
    for k in KINDS:
        if k not in MUT and k != "kmut":
            raise SystemExit("不认识的变异种类：%s" % k)
    random.seed(a.seed)

    def run(cc, src, out):
        """编一次 → (rc（"TIMEOUT" 或整数）, 诊断行列表, 产物字节数或 None, 用时)。"""
        if os.path.exists(out):
            os.remove(out)
        t0 = time.time()
        try:
            r = subprocess.run([cc, src, out] + INC, capture_output=True, text=True, errors="replace",
                               timeout=a.timeout, cwd=ROOT)
        except subprocess.TimeoutExpired:
            return "TIMEOUT", [], None, time.time() - t0
        diags = [l for l in r.stderr.split("\n") if l and not l.startswith("[trirv_cc")]
        size = os.path.getsize(out) if os.path.exists(out) else None
        return r.returncode, diags, size, time.time() - t0

    seeds = sorted({p for pat in PATS for p in glob.glob(os.path.join(ROOT, pat))})
    seeds = [s for s in seeds if os.path.getsize(s) < a.maxbytes][:a.maxseeds]
    # 只用基线能单独编过的文件做种子（正例）；库文件没有 main：补一个空 main
    seedtext, keep = {}, []
    sq, so = os.path.join(outdir, "seed_src.c"), os.path.join(outdir, "seed.trv")
    for s in seeds:
        t = open(s, encoding="utf-8", errors="replace").read()
        open(sq, "w", encoding="utf-8", errors="replace").write(t)
        if run(base, sq, so)[0] == 0:
            keep.append(s)
            seedtext[s] = t
        else:
            open(sq, "w", encoding="utf-8", errors="replace").write(t + MAIN)
            if run(base, sq, so)[0] == 0:
                keep.append(s)
                seedtext[s] = t + MAIN
    seeds = keep
    print("种子：%d 个（基线单独编过）" % len(seeds))

    stats, issues = {}, {}

    def note(kind, src, msg):
        stats[kind] = stats.get(kind, 0) + 1
        if stats[kind] <= a.limit:
            dst = os.path.join(outdir, "%s_%04d.c" % (kind, stats[kind]))
            try:
                os.replace(src, dst)
            except OSError:
                pass
            issues.setdefault(kind, []).append((dst, msg))

    def first(d):
        return d[0] if d else ""

    def work(it):
        """一个变异体 (序号, 文本)：写样本、喂被测编译器；需要对照时再喂基线。RNG 只在主线程用。"""
        idx, text = it
        src = os.path.join(outdir, "cur_%d.c" % idx)
        open(src, "w", encoding="utf-8", errors="replace").write(text)
        rc, diags, size, _ = run(new, src, os.path.join(outdir, "cur_%d_new.trv" % idx))
        # 与原脚本同序：被测编译器正常返回（编过或拒绝）时才跑基线；超时 / 被信号杀死不跑
        b = run(base, src, os.path.join(outdir, "cur_%d_base.trv" % idx)) if isinstance(rc, int) and rc >= 0 else None
        return rc, diags, size, b

    n_ok = n_rej = 0
    t_start = time.time()
    pool = ThreadPoolExecutor(max_workers=max(1, a.jobs))
    try:
        for seed in seeds:
            text = seedtext[seed]
            items = []                                    # (序号, 变异序号, 种类, 变异后文本)
            for j in range(a.n):
                kind = random.choice(KINDS)
                s = mutate(text, kind)
                if s != text:
                    items.append((len(items), j, kind, s))
            # 变异体在主线程按原顺序生成（RNG 可复现），编译可以并发；归类按提交顺序做
            for (idx, j, kind, _), (rc, diags, size, b) in zip(items, pool.map(work, [(i[0], i[3]) for i in items])):
                tag = "%s#%d %s" % (os.path.basename(seed), j, kind)
                src = os.path.join(outdir, "cur_%d.c" % idx)
                if rc == "TIMEOUT":
                    note("timeout", src, tag)
                    continue
                if isinstance(rc, int) and rc < 0:
                    note("signal", src, "%s rc=%s %s" % (tag, rc, " | ".join(diags[-3:])))
                    continue
                brc, bdiags = b[0], b[1]
                if rc != 0:
                    n_rej += 1
                    if size is not None:
                        note("output_on_error", src, "%s rc=%s" % (tag, rc))
                        continue
                    if rc != 1 and rc != 2:
                        note("odd_rc", src, "%s rc=%s %s" % (tag, rc, first(diags)))
                    # 首条诊断与基线对照
                    if brc == 0:
                        note("base_ok_new_reject", src, "%s %s" % (tag, first(diags)))
                    elif isinstance(brc, int) and brc < 0:
                        note("base_crash", src, "%s %s" % (tag, first(diags)))          # 基线自己崩：新诊断即改进
                    elif brc != "TIMEOUT" and first(bdiags) != first(diags):
                        fo, fn = first(bdiags), first(diags)
                        if a.base_pre_s4 and (fo.startswith("L0:") or "expected identifier, got '" in fn):
                            note("base_artifact", src, "%s\n    base: %s\n    new:  %s" % (tag, fo, fn))
                            # 基线文件尾越界读（L0 / 名字 '?'），或名字位是数字（基线：空名字的误诊）——新诊断为准
                        else:
                            note("first_diag", src, "%s\n    base: %s\n    new:  %s" % (tag, fo, fn))
                else:
                    n_ok += 1
                    if isinstance(brc, int) and brc != 0:
                        note("base_reject_new_ok", src, tag)
                if os.path.exists(src):
                    os.remove(src)
            print("  %-40s 累计 ok=%d rej=%d 问题=%s" % (os.path.basename(seed), n_ok, n_rej,
                  {k: v for k, v in stats.items()}), flush=True)
    finally:
        pool.shutdown(wait=True)
    for f in glob.glob(os.path.join(outdir, "cur_*")):
        os.remove(f)
    print("种子 %d 个，变异体 编过 %d / 拒绝 %d；用时 %.0fs" % (len(seeds), n_ok, n_rej, time.time() - t_start))
    for k, v in stats.items():
        print("%s: %d" % (k, v))
        for item in issues[k][:6]:
            print("   ", item[0].replace(outdir + "/", ""), item[1][:200].replace("\n", "\n     "))
    hard = sum(stats.get(k, 0) for k in HARD)
    print("硬性问题合计 %d（编译器 = trirv_cc %s）" % (hard, os.path.basename(new)))
    return 1 if hard else 0


if __name__ == "__main__":
    sys.exit(main())
