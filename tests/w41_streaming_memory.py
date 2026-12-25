#!/usr/bin/env python3
"""W4.1 细块视图行为锁（2026-12-21 用户裁决；RFC：docs/rfc/rfc-w41-streaming-memory.md）。

S2.1 起默认吃 `_selfhost_master` 的共享 lazy 自编译 + 宿侧 telemetry（不碰仓库源码、不写 guest 打印）：
  E 判据：降低点之后的 brk 增长 ≤ 3^13 = 1,594,323 tryte（compiled − lowered）。
    锚定降低点而非解析点：W4.1 修的是降低 + 汇编阶段的大块请求（峰值期大表改细块视图），别段的波动不干扰它。
    红绿证据（2026-12-21）：基线 4,168,926（红）→ 实现后 917,541（绿）；只做 prog 细块 1,769,544（仍红，
    所以判据与范围绑定：prog + LABS / PLABS）。
  B 验收：堆峰值 ≤ 45.0% 容量（W4.1 验收线；基线 47.10% → 实现后 40.71%）。
  C 结构：细块视图在位——PG_SLOTS / LT_SLOTS 各定义 1 次且 = 729（3^6），PGW 宏与 lt_at 各定义 1 次。
    （访问入口的逐点锁在 tests/selfhost_std_lock.py L15。）

W5.1/S2.1 口径：
  - 默认路径是 lazy 共享 master（一次 stage1/stage2，与 selfhost_l3 / selfhost_heap 共用结果）：
    判据 E 按同一 3^13 阈值锚定在 lowered→compiled，默认 lazy 的峰值仍由 selfhost_heap 守，
    token 段由 w51_token_stream 守。
  - TRV_W41_EAGER=1 时 opt-in 保留原 W4.1 eager 锚定：在 scratch 源 `LEX.IPOS=0;` 后注入一次
    `lex_more(-1)`（不改仓库源码/默认路径）。强制 eager 是保持 W4.1 判据 E 的原锚定口径（不是 lazy lex 没生效）；
    由 tests/w53_master_lock.py 与 --red 自证。
  - `--red`：只跑探针/telemetry/固定点/堆阈值变异自证（不跑 VM），锚点缺失、注入被删/移位、
    理由注释缺失、telemetry/峰值/固定点篡改都必须报出。

用法：python3 tests/w41_streaming_memory.py [--src-root DIR] [--tag NAME] [--red]
  --src-root DIR  被测源码树根（默认仓库根）；变体树须在仓库内。
  --tag NAME      本套件本地草稿目录后缀（tmp/w41_streaming_<NAME>）。
  --red           只跑探针/telemetry/固定点红自证（不跑 VM）。
"""
import argparse
import os
import re
import shutil
import sys

import _bootstrap  # noqa: F401  —— 临时目录钉在仓库 tmp/sys_tmp（tests/_bootstrap.py）
import _selfhost_master as _master
import _ccsrc
import selfhost_heap as _sh

ROOT = _bootstrap._R
VM = _sh.VM
LIBS = _sh.LIBS
STEPS = _sh.STEPS
DECL = _sh.DECL
MAIN_OPEN = _sh.MAIN_OPEN
END_MARK = _sh.END_MARK
LOWER_MARK = _sh.LOWER_MARK if hasattr(_sh, "LOWER_MARK") else "    for(int i=0;i<SYM.NGLOB;i++) SYM.GLOBS[i].init=NULL;\n"
GROWTH_MAX = 3 ** 13              # 1,594,323 tryte（约 3.2 点；lazy/eager 同阈值）
PEAK_PCT = 45.0                   # W4.1 验收线（%）
EAGER_ANCHOR = _master.EAGER_ANCHOR
EAGER_INJECT = _master.EAGER_INJECT
EAGER_REASON = "强制 eager 是保持 W4.1 判据 E 的原锚定口径（不是 lazy lex 没生效）"


def within_growth(growth):
    return 0 <= growth <= GROWTH_MAX


def within_peak(usage, capacity):
    return 0 < usage <= capacity * PEAK_PCT / 100.0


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


def eager_probe_problems(text, variant):
    """插桩后文本的 eager 注入口径：lazy 必须无注入；eager 唯一注入且在 lex(src)/parse_program 之间。"""
    probs = []
    if text.count(EAGER_ANCHOR) != 1:
        probs.append("源里 LEX.IPOS=0 锚点不唯一（%d）" % text.count(EAGER_ANCHOR))
    if variant == "eager":
        if text.count(EAGER_INJECT) != 1:
            probs.append("instrumented 文本 eager 注入数=%d（应 1）" % text.count(EAGER_INJECT))
        a = text.find("        lex(src);")
        p = text.find("        parse_program();\n")
        i = text.find(EAGER_INJECT)
        if i < 0 or a < 0 or p < 0 or not (a < i < p):
            probs.append("eager 注入不在 lex(src) 与 parse_program() 之间（i=%d a=%d p=%d）" % (i, a, p))
        if EAGER_ANCHOR + EAGER_INJECT not in text:
            probs.append("eager 注入未紧跟 LEX.IPOS=0 锚点")
    else:
        if text.count(EAGER_INJECT) != 0:
            probs.append("lazy 不应含 eager 注入（%d）" % text.count(EAGER_INJECT))
    return probs


def eager_rationale_ok(doc_text):
    return EAGER_REASON in (doc_text or "")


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
    ap.add_argument("--red", action="store_true", help="只跑探针/telemetry/固定点/阈值变异自证（不跑 VM）")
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
    # SPLIT-CC：PG/LT 细块视图分散在 cc/cg/be_obj.c / cc/cg/be_asm.c，结构锁按模块清单拼接。
    cc_struct = cc_text
    for relp in ("lex/lex_pp.c", "cg/trirv_isa.h", "cg/be_asm.c", "cg/be_tvo.c", "cg/be_obj.c", "cg/be_float.c", "cg/be_obj_write.c", "driver/be_runtime.c", "driver/cc_driver.c", "cg/be_shared.h", "cg/be_cg_types.h", "cg/be_link_types.h", "cg/be_cg_state.c", "cg/be_cg_record_emit.c", "cg/be_cg_eval.c", "cg/be_cg_hir.c", "hir/hir_loader.h", "hir/hir_loader.c", "hir/hir_gen.c", "opt/opt_pass.c", "opt/peephole.c", "fe_c/fe_c.c"):
        p = os.path.join(os.path.dirname(entry), relp)
        if os.path.isfile(p):
            cc_struct += "\n" + open(p, encoding="utf-8").read()
    miss = chunk_view_static(cc_struct)
    check("C 细块视图在位：PG_SLOTS / LT_SLOTS == 729（3^6）各定义一次、PGW 宏与 lt_at 各定义一次",
          not miss, "; ".join(miss))

    variant = _master.variant_from_env()
    inst_text = _ccsrc.read_unity(entry)                 # 5-4：main/锚点在 driver 模块，按 unity 视图判
    ip = _master.instrument_problems(inst_text, variant)
    text = _master.instrument_source(inst_text, tree, variant)
    eprobs = eager_probe_problems(text, variant)
    check("C master 相位哨兵锚定（variant=%s）：parsed/lowered/compiled 各一次、brk 声明一次；eager 注入口径与理由注释在位" %
          (variant,),
          not ip and not eprobs and eager_rationale_ok(__doc__),
          "; ".join(ip + eprobs) or "理由注释缺失")

    if a.red:
        r_ok = r_bad = 0

        def rcheck(tag, cond, detail=""):
            nonlocal r_ok, r_bad
            if cond:
                r_ok += 1
                print("PASS R %s" % tag)
            else:
                r_bad += 1
                print("FAIL R %s: %s" % (tag, str(detail)[-300:]))

        mut_anchor = inst_text.replace(_master.PARSE_END_MARK, "", 1)
        rcheck("删 parsed 锚点 → instrument 必硬失败",
              bool(_master.instrument_problems(mut_anchor, "lazy")))
        mut_dup = _master.DECL + inst_text.replace(_master.DECL, "", 1)
        rcheck("源码已有 brk 声明 → instrument 必硬失败",
              bool(_master.instrument_problems(mut_dup, "lazy")))
        mut_eager = inst_text.replace(_master.EAGER_ANCHOR, "", 1)
        rcheck("删 eager 注入锚点 → eager instrument 必硬失败",
              bool(_master.instrument_problems(mut_eager, "eager")))
        mt_lazy = _master.instrument_source(inst_text, tree, "lazy")
        mt_eager = _master.instrument_source(inst_text, tree, "eager")
        rcheck("lazy 正样本无 eager 注入 + eager 正样本注入唯一",
              not _master.instrument_problems(inst_text, "lazy")
              and not _master.instrument_problems(inst_text, "eager")
              and mt_lazy.count(EAGER_INJECT) == 0 and mt_eager.count(EAGER_INJECT) == 1
              and EAGER_ANCHOR + EAGER_INJECT in mt_eager)
        mut_del = mt_lazy.replace("brk(-1);", "", 1)
        rcheck("删相位哨兵 brk(-1) → 哨兵计数检查必报",
              not (mut_del.count("brk(-1);") == 1 and mut_del.count("brk(-2);") == 1
                   and mut_del.count("brk(-3);") == 1))
        mut_eedel = mt_eager.replace(EAGER_INJECT, "", 1)
        rcheck("删 scratch eager 注入 → 口径检查必报", bool(eager_probe_problems(mut_eedel, "eager")))
        mut_emove = mt_eager.replace(EAGER_ANCHOR + EAGER_INJECT, EAGER_INJECT + EAGER_ANCHOR, 1)
        rcheck("把 eager 注入移到锚点之前 → 口径检查必报", bool(eager_probe_problems(mut_emove, "eager")))
        rcheck("删理由注释 → 口径检查必报", not eager_rationale_ok(__doc__.replace(EAGER_REASON, "")))
        rcheck("eager opt-in：默认 lazy、TRV_W41_EAGER=1 才 eager",
              _master.variant_from_env({}) == "lazy"
              and _master.variant_from_env({"TRV_W41_EAGER": "0"}) == "lazy"
              and _master.variant_from_env({"TRV_W41_EAGER": "1"}) == "eager")
        valid_tele = {"base": 100, "parsed": 200, "lowered": 300, "compiled": 400,
                      "final": 420, "peak": 450, "halted": 1, "exit": 0}
        rcheck("telemetry 正样本零问题 + 篡改 base/单调/终值/停机/退出码必红",
              not _master.telemetry_problems(valid_tele, 100)
              and bool(_master.telemetry_problems(dict(valid_tele, base=99), 100))
              and bool(_master.telemetry_problems(dict(valid_tele, lowered=500), 100))
              and bool(_master.telemetry_problems(dict(valid_tele, final=600), 100))
              and bool(_master.telemetry_problems(dict(valid_tele, peak=410), 100))
              and bool(_master.telemetry_problems(dict(valid_tele, halted=0), 100))
              and bool(_master.telemetry_problems(dict(valid_tele, exit=1), 100)))
        valid_res = {"fixed": True, "stage1_sha256": "a" * 64, "output_sha256": "a" * 64,
                     "output_size": 9, "telemetry": valid_tele}
        rcheck("固定点正样本 + 篡改 fixed/输出 sha/尺寸/telemetry 必红",
              not _master.result_problems(valid_res)
              and bool(_master.result_problems(dict(valid_res, fixed=False)))
              and bool(_master.result_problems(dict(valid_res, output_sha256="b" * 64)))
              and bool(_master.result_problems(dict(valid_res, output_size=0)))
              and bool(_master.result_problems(dict(valid_res, telemetry=dict(valid_tele, peak=410)))))
        rcheck("堆阈值自证：增长/峰值边界", within_growth(GROWTH_MAX)
              and not within_growth(GROWTH_MAX + 1)
              and within_peak(45, 100) and not within_peak(46, 100))
        print("W4.1 细块视图行为锁 red 自证：%d PASS / %d FAIL" % (r_ok, r_bad))
        return 0 if r_bad == 0 else 1

    d = scratch_dir(tree, a.tag)
    check("D master 插桩恰好三哨兵（parsed/lowered/compiled），brk 声明一处",
          text.count("brk(-1);") == 1 and text.count("brk(-2);") == 1
          and text.count("brk(-3);") == 1 and text.count(DECL) == 1)
    srcdir = os.path.join(d, "src")
    shutil.rmtree(srcdir, ignore_errors=True)
    os.makedirs(srcdir)
    with open(os.path.join(srcdir, "cc.c"), "w", encoding="utf-8") as fp:
        fp.write(text)
    dep_rel = _sh.stage_sources(entry, srcdir)
    top = os.path.realpath(srcdir) + os.sep
    check("A 依赖落位不带 ../、全在 scratch 里（%d 个）" % len(dep_rel),
          all(r.split("/")[0] != ".." and os.path.realpath(os.path.join(srcdir, r)).startswith(top) for r in dep_rel),
          dep_rel)

    heap_base, heap_top = _sh.vm_heap_constants()
    capacity = heap_top - heap_base
    try:
        m = _master.get_master(variant, a.src_root)
    except Exception as ex:
        check("A 共享 master 运行", False, str(ex))
        print("W4.1 细块视图行为锁：%d PASS / %d FAIL" % (ok, bad + 1))
        return 1
    for i, (name, _path, _extra) in enumerate(LIBS):
        check("A 构建 guest %s.trvo" % name,
              i < len(m["libs"]) and os.path.isfile(m["libs"][i]), m.get("libs"))
    check("A 插桩后的编译器被当前编译器编成 guest 产物",
          os.path.isfile(m.get("stage_instr") or ""), m.get("stage_instr"))
    check("A 插桩编译器在 VM 里完成自编译（%.0fs）" % m["vm_wall"],
          m.get("fixed") and os.path.isfile(m.get("stage2") or ""), m.get("fixed"))
    with open(m["stage2"], "rb") as fp:
        head = fp.read(4)
    check("A 自编译产物是 TRV2", head == b"TRV2", head)
    check("A 共享 master 固定点：stage2 ≡ stage1 逐字节",
          m.get("fixed") and m.get("output_sha256") == m.get("stage1_sha256"),
          (m.get("stage1_sha256"), m.get("output_sha256")))

    tele = m["telemetry"]
    probes = {"base": tele["base"], "lowered": tele["lowered"], "compiled": tele["compiled"]}
    check("A 三个探针齐全（base / lowered / compiled）", set(probes) == {"base", "lowered", "compiled"}, probes)
    base, lowered, compiled = probes["base"], probes["lowered"], probes["compiled"]
    parsed, final, peak = tele["parsed"], tele["final"], tele["peak"]
    growth, usage = compiled - lowered, peak - base
    print("  · brk：base=%d parsed=%d lowered=%d compiled=%d final=%d peak=%d；降低后增长 %d tryte（%.2f 点）；峰值 %d / %d = %.2f%%"
          % (base, parsed, lowered, compiled, final, peak, growth, 100.0 * growth / capacity,
             usage, capacity, 100.0 * usage / capacity))
    check("A base 等于 VM 的 heap_base（%d）" % heap_base, base == heap_base, base)
    check("A brk 单调不减：base ≤ parsed ≤ lowered ≤ compiled ≤ final ≤ peak",
          base <= parsed <= lowered <= compiled <= final <= peak, tele)
    check("A 占用为正且在容量之内（容量 %d tryte）" % capacity, 0 < usage < capacity, usage)

    check("E 判据：降低点之后的 brk 增长 ≤ 3^13 = %d tryte（实测 %d；variant=%s）" % (GROWTH_MAX, growth, variant),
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
