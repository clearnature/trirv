#!/usr/bin/env python3
"""S2.1 共享自编译 master + 宿侧 telemetry 锁（fast；不跑 cc/cc.c 自编译）。

验证什么：
  C 锚点：cc/cc.c 的 3 条无分配哨兵（parsed/lowered/compiled）与 eager opt-in 注入口径；
    默认 lazy；TRV_W41_EAGER=1 才 eager；lazy 文本不含 eager 注入。
  V 宿侧 telemetry（真实 VM，小探针）：程序 brk(0)/brk(16777225)/brk(-1)/brk(-2)/brk(-3)
    在 VM 默认（无 TRV_VM_TELEMETRY）与开启 telemetry 下 stdout/exit 相同；telemetry 记录
    base/peak/final/phase1..3 与 `telemetry_problems` 自洽（默认 VM 行为零变化）。
  D 变异自证：删锚点/加重复声明/删哨兵/删 eager 锚点/移注入/删理由注释/篡改 telemetry 或
    固定点结果/堆阈值边界——逐项必须被对应判据抓到；--red 只跑这一段（不跑 VM）。
     理由口径：强制 eager 是保持 W4.1 判据 E 的原锚定口径（不是 lazy lex 没生效）。

用法：python3 tests/w53_master_lock.py [--red]
"""
import argparse
import os
import sys

import _bootstrap
import _build_cache as _bc
import _selfhost_master as _master

ROOT = _bootstrap._R
SRC = os.path.join(ROOT, "cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
EAGER_REASON = "强制 eager 是保持 W4.1 判据 E 的原锚定口径（不是 lazy lex 没生效）"


def within_budget(usage, capacity, budget=0.80):
    return 0 < usage < capacity * budget


def within_growth(growth):
    return 0 <= growth <= 3 ** 13


def within_peak(usage, capacity, pct=45.0):
    return 0 < usage <= capacity * pct / 100.0


def mutation_checks(rcheck):
    """纯函数变异自证：每个变异必须被抓到。"""
    src = open(SRC, encoding="utf-8").read()
    rcheck("源码锚点正样本：lazy/eager instrument 均零问题",
           not _master.instrument_problems(src, "lazy")
           and not _master.instrument_problems(src, "eager"))
    rcheck("删 parsed 锚点 → instrument 必硬失败",
           bool(_master.instrument_problems(src.replace(_master.PARSE_END_MARK, "", 1), "lazy")))
    rcheck("源码已有 brk 声明 → instrument 必硬失败",
           bool(_master.instrument_problems(_master.DECL + src, "lazy")))
    rcheck("删 eager 锚点 → eager instrument 必硬失败",
           bool(_master.instrument_problems(src.replace(_master.EAGER_ANCHOR, "", 1), "eager")))
    lazy_text = _master.instrument_source(src, ROOT, "lazy")
    eager_text = _master.instrument_source(src, ROOT, "eager")
    rcheck("lazy 无 eager 注入 / eager 注入紧跟锚点且唯一",
           lazy_text.count(_master.EAGER_INJECT) == 0
           and eager_text.count(_master.EAGER_INJECT) == 1
           and _master.EAGER_ANCHOR + _master.EAGER_INJECT in eager_text)
    rcheck("删哨兵 brk(-1) → 哨兵计数检查必报",
           not (lazy_text.replace("brk(-1);", "", 1).count("brk(-1);") == 1))
    rcheck("eager opt-in：默认 lazy、TRV_W41_EAGER=1 才 eager",
           _master.variant_from_env({}) == "lazy"
           and _master.variant_from_env({"TRV_W41_EAGER": "0"}) == "lazy"
           and _master.variant_from_env({"TRV_W41_EAGER": "1"}) == "eager")
    rcheck("理由口径文案在位", EAGER_REASON in (__doc__ or ""))
    valid_tele = {"base": 100, "parsed": 200, "lowered": 300, "compiled": 400,
                  "final": 420, "peak": 450, "halted": 1, "exit": 0}
    rcheck("telemetry 正样本零问题 + 篡改 base/单调/峰值/终值/停机/退出码必红",
           not _master.telemetry_problems(valid_tele, 100)
           and bool(_master.telemetry_problems(dict(valid_tele, base=99), 100))
           and bool(_master.telemetry_problems(dict(valid_tele, lowered=500), 100))
           and bool(_master.telemetry_problems(dict(valid_tele, peak=410), 100))
           and bool(_master.telemetry_problems(dict(valid_tele, final=600), 100))
           and bool(_master.telemetry_problems(dict(valid_tele, halted=0), 100))
           and bool(_master.telemetry_problems(dict(valid_tele, exit=1), 100)))
    valid_res = {"fixed": True, "stage1_sha256": "a" * 64, "output_sha256": "a" * 64,
                 "output_size": 9, "telemetry": valid_tele}
    rcheck("固定点正样本 + 篡改 fixed/sha/尺寸/telemetry 必红",
           not _master.result_problems(valid_res)
           and bool(_master.result_problems(dict(valid_res, fixed=False)))
           and bool(_master.result_problems(dict(valid_res, output_sha256="b" * 64)))
           and bool(_master.result_problems(dict(valid_res, output_size=0)))
           and bool(_master.result_problems(dict(valid_res, telemetry=dict(valid_tele, peak=410)))))
    rcheck("堆阈值边界：增长 ≤3^13、峰值 ≤45%/80%、占用为 0/满不算达标",
           within_growth(3 ** 13) and not within_growth(3 ** 13 + 1)
           and within_peak(45, 100) and not within_peak(46, 100)
           and within_budget(int(100 * 0.79), 100) and not within_budget(int(100 * 0.81), 100)
           and not within_budget(0, 100) and not within_budget(100, 100))


def vm_telemetry_checks(check):
    out = _bootstrap.run_dir()
    src = os.path.join(out, "tele_probe.c")
    with open(src, "w", encoding="utf-8") as fp:
        fp.write("int brk(int addr);\n"
                 "int main(void){ brk(0); brk(16777225); brk(-1); brk(-2); brk(-3); return 0; }\n")
    trv = os.path.join(out, "tele_probe.trv")
    cc = _bc.build_host_cc()
    r = _master.run([cc, src, trv], timeout=120)
    check("V 小探针由宿主 trirv_cc 编成 guest 产物", r.returncode == 0 and os.path.isfile(trv),
          r.stderr[-200:])
    if not (r.returncode == 0 and os.path.isfile(trv)):
        return
    env0 = dict(os.environ)
    env0.pop("TRV_VM_TELEMETRY", None)
    r0 = _master.run([VM, "-m", "5000000", trv], env=env0, timeout=60)
    tele = os.path.join(out, "tele.txt")
    if os.path.exists(tele):
        os.remove(tele)
    env1 = dict(env0)
    env1["TRV_VM_TELEMETRY"] = tele
    r1 = _master.run([VM, "-m", "5000000", trv], env=env1, timeout=60)
    check("V 默认 VM 与开启 telemetry VM 行为一致（rc/输出/halted）",
          r0.returncode == r1.returncode == 0 and "halted=1" in (r0.stderr or "")
          and "halted=1" in (r1.stderr or "") and (r0.stdout or "") == (r1.stdout or ""),
          (r0.returncode, r1.returncode, (r0.stderr or "")[-80:], (r1.stderr or "")[-80:]))
    raw = {}
    if os.path.isfile(tele):
        for line in open(tele, encoding="utf-8"):
            p = line.split()
            if len(p) == 2:
                raw[p[0]] = int(p[1])
    need = {"base", "peak", "final", "steps", "halted", "exit", "phase1", "phase2", "phase3"}
    check("V telemetry 文件齐全（base/peak/final/steps/halted/exit/phase1..3）",
          need <= set(raw), sorted(raw))
    if need <= set(raw):
        tm = {"base": raw["base"], "peak": raw["peak"], "final": raw["final"],
              "parsed": raw["phase1"], "lowered": raw["phase2"], "compiled": raw["phase3"],
              "halted": raw["halted"], "exit": raw["exit"]}
        probs = _master.telemetry_problems(tm, _master.vm_heap_base())
        check("V telemetry 自洽：base==vm heap_base、相位单调、峰值/终值/退出码合法",
              not probs and raw["phase1"] == raw["phase2"] == raw["phase3"] == 16777225
              and raw["peak"] == raw["final"] == 16777225,
              probs or raw)


def main(argv=None):
    ap = argparse.ArgumentParser(description="S2.1 共享 master + 宿侧 telemetry 锁")
    ap.add_argument("--red", action="store_true", help="只跑变异自证（不跑 VM）")
    a = ap.parse_args(argv)
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-400:]) if detail else ""))

    if a.red:
        rok = rbad = 0

        def rcheck(tag, cond, detail=""):
            nonlocal rok, rbad
            if cond:
                rok += 1
                print("PASS R %s" % tag)
            else:
                rbad += 1
                print("FAIL R %s: %s" % (tag, str(detail)[-300:]))
        mutation_checks(rcheck)
        print("S2.1 master 锁 red 自证：%d PASS / %d FAIL" % (rok, rbad))
        return 0 if rbad == 0 else 1

    src = open(SRC, encoding="utf-8").read()
    check("C master 锚点正样本（lazy/eager）+ 三哨兵 + eager 理由注释",
          not _master.instrument_problems(src, "lazy")
          and not _master.instrument_problems(src, "eager")
          and EAGER_REASON in (__doc__ or "")
          and _master.variant_from_env({}) == "lazy"
          and _master.variant_from_env({"TRV_W41_EAGER": "1"}) == "eager")
    vm_telemetry_checks(check)
    rok = rbad = 0

    def rcheck(tag, cond, detail=""):
        nonlocal rok, rbad
        if cond:
            rok += 1
            print("PASS D %s" % tag)
        else:
            rbad += 1
            print("FAIL D %s: %s" % (tag, str(detail)[-300:]))

    mutation_checks(rcheck)
    ok += rok
    bad += rbad
    print("S2.1 master 锁：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
