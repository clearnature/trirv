#!/usr/bin/env python3
"""W4.1 细块视图的行为锁（2026-12-21 用户裁决；RFC：docs/rfc/rfc-w41-streaming-memory.md）。

在自编译 cc/cc.c 的 VM 运行里量两道判据（与 tests/selfhost_heap.py 同款做法：插桩副本 + 宿主构建 +
VM 自编译；不碰仓库源码）：
  E 判据：降低点之后的 brk 增长 ≤ 3^13 = 1,594,323 tryte（compiled − lowered）。
    锚定降低点而非解析点：W4.1 修的是降低 + 汇编阶段的大块请求（峰值期大表改细块视图），别段的波动不干扰它。
    红绿证据（2026-12-21）：基线 4,168,926（红）→ 实现后 917,541（绿）；只做 prog 细块 1,769,544（仍红，
    所以判据与范围绑定：prog + LABS / PLABS）。
  B 验收：堆峰值 ≤ 45.0% 容量（W4.1 验收线；基线 47.10% → 实现后 40.71%）。
  C 结构：细块视图在位——PG_SLOTS / LT_SLOTS 各定义 1 次且 = 729（3^6），PGW 宏与 lt_at 各定义 1 次。
    （访问入口的逐点锁在 tests/selfhost_std_lock.py L15。）

W5.1 口径（2026-12-22）：默认按需 lex 使「降低点」的 brk 高水位下移（token 段不再预分配），
判据 E 的 3^13 锚定按原 W4.1 eager 基线表达。**强制 eager 是为了保持 W4.1 判据 E 的原锚定口径（不是 lazy lex 没生效）**：
本锁只在插桩 scratch 的 `lex(src); LEX.IPOS=0;` 后注入一次 `lex_more(-1)`（不改仓库源码、不改默认路径），
使「降低点之后增长」继续对 prog/标签细块视图的回归敏感；默认 lazy 路径的堆峰值由 `selfhost_heap` 守，
token 段由 `w51_token_stream` 守。

用法：python3 tests/w41_streaming_memory.py [--src-root DIR] [--tag NAME] [--red]
  --src-root DIR  被测源码树根（默认仓库根）。变体树须在仓库内；草稿落变体树自己的 tmp/。
  --tag NAME      草稿目录后缀：tmp/w41_streaming_<NAME>，多个变体并行时互不干扰。
  --red           只跑探针红自证（不跑 VM）：锚点缺失、注入被删/移位、理由注释缺失都必须报出。
"""
import argparse
import os
import re
import shutil
import sys
import time

import _bootstrap  # noqa: F401  —— 临时目录钉在仓库 tmp/sys_tmp（tests/_bootstrap.py）
import _build_cache as _bc
import selfhost_heap as _sh

ROOT = _bootstrap._R
VM = _sh.VM
LIBS = _sh.LIBS
STEPS = _sh.STEPS
DECL = _sh.DECL
MAIN_OPEN = _sh.MAIN_OPEN
END_MARK = _sh.END_MARK
# 降低完成、汇编之前——与 tools/heap_phase_probe.py 的 lower 锚同句
LOWER_MARK = "    for(int i=0;i<SYM.NGLOB;i++) SYM.GLOBS[i].init=NULL;\n"
GROWTH_MAX = 3 ** 13              # 1,594,323 tryte（约 3.2 点）
PEAK_PCT = 45.0                   # W4.1 验收线（%）
EAGER_ANCHOR = "        LEX.IPOS=0;\n"
EAGER_INJECT = "        lex_more(-1);   /* W4.1 探针 W5.1 eager 基线 */\n"
EAGER_REASON = "强制 eager 是为了保持 W4.1 判据 E 的原锚定口径（不是 lazy lex 没生效）"


def within_growth(growth):
    return 0 <= growth <= GROWTH_MAX


def within_peak(usage, capacity):
    return 0 < usage <= capacity * PEAK_PCT / 100.0


def instrument(src):
    """插桩后的源码：三个探针各恰好命中一次，否则退出（锚点失效 = 测量失效）。"""
    s = src
    for mark in (MAIN_OPEN, LOWER_MARK, END_MARK):
        if s.count(mark) != 1:
            raise SystemExit("插桩锚点失效：%r 命中 %d 处" % (mark.strip()[:48], s.count(mark)))
    if DECL in s:
        raise SystemExit("插桩锚点失效：源码里已有 brk 声明")
    s = s.replace(MAIN_OPEN, DECL + MAIN_OPEN + '    fprintf(stderr,"TRVHEAP base %d\\n",brk(0));\n')
    s = s.replace(LOWER_MARK, LOWER_MARK + '    fprintf(stderr,"TRVHEAP lowered %d\\n",brk(0));\n')
    s = s.replace(END_MARK, END_MARK + '        fprintf(stderr,"TRVHEAP compiled %d\\n",brk(0));\n')
    # W5.1 隔离：强制 eager 是为了保持 W4.1 判据 E 的原锚定口径（不是 lazy lex 没生效）；
    # scratch 中先 eager 再进入 parse；默认路径不受此注入影响（见 w51_token_stream）。
    if s.count(EAGER_ANCHOR) != 1:
        raise SystemExit("W4.1 eager 锚点失效（LEX.IPOS=0 命中 %d）" % s.count(EAGER_ANCHOR))
    s = s.replace(EAGER_ANCHOR, EAGER_ANCHOR + EAGER_INJECT, 1)
    return s


def eager_probe_problems(src, text):
    """红自证/常态共用的探针口径检查：必须唯一注入在 lex(src) 与 parse_program() 之间。"""
    probs = []
    if src.count(EAGER_ANCHOR) != 1:
        probs.append("源里 LEX.IPOS=0 锚点不唯一（%d）" % src.count(EAGER_ANCHOR))
    if text.count(EAGER_INJECT) != 1:
        probs.append("instrumented 文本 eager 注入数=%d（应 1）" % text.count(EAGER_INJECT))
    i = text.find(EAGER_INJECT)
    a = text.find("        lex(src);")
    p = text.find("        parse_program();\n")
    if i < 0 or a < 0 or p < 0 or not (a < i < p):
        probs.append("eager 注入不在 lex(src) 与 parse_program() 之间（i=%d a=%d p=%d）" % (i, a, p))
    if EAGER_ANCHOR + EAGER_INJECT not in text:
        probs.append("eager 注入未紧跟 LEX.IPOS=0 锚点")
    return probs


def eager_rationale_ok(doc_text):
    return EAGER_REASON in (doc_text or "")


def chunk_view_static(cc_text):
    """细块视图的结构判据（空表 = 在位）。返回缺项说明列表。"""
    miss = []
    for nm, want in (("PG_SLOTS", "729"), ("LT_SLOTS", "729")):
        if re.findall(r"^#define\s+%s\s+(\d+)\s*(?:$|/\*)" % nm, cc_text, re.M) != [want]:
            miss.append("#define %s %s 不在位" % (nm, want))
    if len(re.findall(r"^#define\s+PGW\s*\(\s*i\s*\)\s*\(?PG_BLK\[\(unsigned\)\(i\)/PG_SLOTS\]\[\(unsigned\)\(i\)%PG_SLOTS\]\)?\s*$",
                      cc_text, re.M)) != 1:
        miss.append("PGW 宏（PG_BLK 两层下标）不在位")
    if len(re.findall(r"^static Label\s*\*\s*lt_at\(int t,int i\)\s*\{", cc_text, re.M)) != 1:
        miss.append("lt_at 定义不在位")
    return miss


def scratch_dir(tree, tag):
    d = os.path.join(tree, "tmp", "w41_streaming" + (("_" + tag) if tag else ""))
    os.makedirs(d, exist_ok=True)
    return d


def main(argv=None):
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-400:]) if detail else ""))

    ap = argparse.ArgumentParser(description="W4.1 细块视图行为锁（判据 E + 峰值验收 + 结构）")
    ap.add_argument("--src-root", default=None, help="被测源码树根（默认仓库根）；变体树须在仓库内")
    ap.add_argument("--tag", default="", help="草稿目录后缀：tmp/w41_streaming_<TAG>")
    ap.add_argument("--red", action="store_true", help="只跑 eager 探针红自证（不跑 VM）")
    a = ap.parse_args(argv)
    tree = os.path.realpath(a.src_root) if a.src_root else ROOT
    entry = os.path.join(tree, "cc", "cc.c")
    if not os.path.isfile(entry):
        raise SystemExit("源码根下没有 cc/cc.c：%s" % tree)
    src = os.path.relpath(entry, ROOT)
    if os.path.isabs(src) or src == os.pardir or src.startswith(os.pardir + os.sep):
        raise SystemExit("源码树不在仓库内（命令行里的路径会带 ../）：%s" % tree)

    with open(entry, encoding="utf-8") as fp:
        cc_text = fp.read()
    miss = chunk_view_static(cc_text)
    check("C 细块视图在位：PG_SLOTS / LT_SLOTS == 729（3^6）各定义一次、PGW 宏与 lt_at 各定义一次",
          not miss, "; ".join(miss))

    text = instrument(cc_text)
    eprobs = eager_probe_problems(cc_text, text)
    check("C W5.1 eager 探针锚定：注入唯一且在 lex(src)/parse_program 之间、理由注释在位（强制 eager 为原锚定口径，不是 lazy 未生效）",
          not eprobs and eager_rationale_ok(__doc__), "; ".join(eprobs) or "理由注释缺失")

    if a.red:
        r_ok = r_bad = 0
        def rcheck(tag, cond, detail=""):
            nonlocal r_ok, r_bad
            if cond:
                r_ok += 1; print("PASS R %s" % tag)
            else:
                r_bad += 1; print("FAIL R %s: %s" % (tag, str(detail)[-300:]))
        mut_anchor = cc_text.replace(EAGER_ANCHOR, "", 1)
        caught = False
        try:
            instrument(mut_anchor)
        except SystemExit:
            caught = True
        rcheck("删 LEX.IPOS=0 锚点 → instrument 必硬失败", caught)
        mut_del = text.replace(EAGER_INJECT, "", 1)
        p_del = eager_probe_problems(cc_text, mut_del)
        rcheck("删 scratch eager 注入 → 注入检查必报", any("注入数" in x or "不在" in x for x in p_del), p_del)
        mut_move = text.replace(EAGER_INJECT, "", 1).replace("        lex(src);", EAGER_INJECT + "        lex(src);", 1)
        p_move = eager_probe_problems(cc_text, mut_move)
        rcheck("把 eager 注入移到 lex(src) 之前 → 注入检查必报", any("不在" in x for x in p_move), p_move)
        rcheck("删理由注释 → 口径检查必报", not eager_rationale_ok(__doc__.replace(EAGER_REASON, "")))
        rcheck("正样本零误报（原样通过）", not eprobs and eager_rationale_ok(__doc__), eprobs)
        print("W4.1 eager red 自证：%d PASS / %d FAIL" % (r_ok, r_bad))
        return 0 if r_bad == 0 else 1

    heap_base, heap_top = _sh.vm_heap_constants()
    capacity = heap_top - heap_base
    d = scratch_dir(tree, a.tag)
    srcdir = os.path.join(d, "src")
    shutil.rmtree(srcdir, ignore_errors=True)
    os.makedirs(srcdir)
    check("D 插桩恰好三处（base / lowered / compiled），brk 声明一处",
          text.count("TRVHEAP") == 3 and text.count(DECL) == 1 and text.count(MAIN_OPEN) == 1,
          (text.count("TRVHEAP"), text.count(DECL)))
    with open(os.path.join(srcdir, "cc.c"), "w", encoding="utf-8") as fp:
        fp.write(text)
    dep_rel = _sh.stage_sources(entry, srcdir)
    top = os.path.realpath(srcdir) + os.sep
    check("A 依赖落位不带 ../、全在 scratch 里（%d 个）" % len(dep_rel),
          all(r.split("/")[0] != ".." and os.path.realpath(os.path.join(srcdir, r)).startswith(top) for r in dep_rel),
          dep_rel)

    cc = os.path.relpath(_bc.build_host_cc(), ROOT)
    libs = []
    for name, path, extra in LIBS:
        trvo = os.path.join(os.path.relpath(d, ROOT), name + ".trvo")
        r = _sh.run([cc, path, trvo] + extra, timeout=300)
        check("A 构建 guest %s.trvo" % name, r.returncode == 0, r.stderr[-200:])
        libs += ["-l", trvo]

    stage = os.path.join(os.path.relpath(d, ROOT), "stage1_w41.trv")
    r = _sh.run([cc, os.path.relpath(os.path.join(srcdir, "cc.c"), ROOT), stage, "-I", "cpp/c/port"] + libs)
    check("A 插桩后的编译器被当前编译器编成 guest 产物", r.returncode == 0, r.stderr[-300:])

    out = os.path.join(os.path.relpath(d, ROOT), "w41.trv")
    if os.path.exists(os.path.join(ROOT, out)):
        os.remove(os.path.join(ROOT, out))
    t0 = time.time()
    v = _sh.run([VM, "-m", STEPS, stage, "--", src, out, "-I", "cpp/c/port", "-I", os.path.dirname(src)] + libs)
    dt = time.time() - t0
    check("A 插桩编译器在 VM 里完成自编译（%.0fs）" % dt,
          v.returncode == 0 and "halted=1" in v.stderr and os.path.exists(os.path.join(ROOT, out)),
          (v.stderr or "")[-200:])
    with open(os.path.join(ROOT, out), "rb") as fp:
        head = fp.read(4)
    check("A 自编译产物是 TRV2", head == b"TRV2", head)

    vtext = (v.stdout or "") + "\n" + (v.stderr or "")
    probes = {k: int(m) for k, m in re.findall(r"TRVHEAP (base|lowered|compiled) (-?\d+)", vtext)}
    check("A 三个探针齐全（base / lowered / compiled）", set(probes) == {"base", "lowered", "compiled"}, probes)
    if set(probes) != {"base", "lowered", "compiled"}:
        print("W4.1 细块视图行为锁：%d PASS / %d FAIL（测量未成立）" % (ok, bad))
        return 1
    base, lowered, compiled = probes["base"], probes["lowered"], probes["compiled"]
    growth, usage = compiled - lowered, compiled - base
    print("  · brk：base=%d  lowered=%d  compiled=%d；降低后增长 %d tryte（%.2f 点）；峰值 %d / %d = %.2f%%"
          % (base, lowered, compiled, growth, 100.0 * growth / capacity, usage, capacity, 100.0 * usage / capacity))
    check("A base 等于 VM 的 heap_base（%d）" % heap_base, base == heap_base, base)
    check("A brk 单调不减：base ≤ lowered ≤ compiled", base <= lowered <= compiled, probes)
    check("A 占用为正且在容量之内（容量 %d tryte）" % capacity, 0 < usage < capacity, usage)

    check("E 判据：降低点之后的 brk 增长 ≤ 3^13 = %d tryte（实测 %d）" % (GROWTH_MAX, growth),
          within_growth(growth))
    check("B 验收：堆峰值 ≤ %.1f%% 容量（实测 %.2f%%）" % (PEAK_PCT, 100.0 * usage / capacity),
          within_peak(usage, capacity))
    check("D 判据判定自证：%d 达标 / %d 不达标；%.1f%% 达标 / %.1f%% 不达标" % (
        GROWTH_MAX, GROWTH_MAX + 1, PEAK_PCT, PEAK_PCT + 0.1),
          within_growth(GROWTH_MAX) and not within_growth(GROWTH_MAX + 1)
          and within_peak(capacity * PEAK_PCT // 100, capacity) and not within_peak(capacity * 46 // 100, capacity))
    print("W4.1 细块视图行为锁：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
