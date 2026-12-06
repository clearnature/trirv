#!/usr/bin/env python3
"""trirv_cc 常用 C 构造覆盖面门禁（ADR-48，2026-12-06）——127 例逐个编译，基线冻结、只进不退。

来源：2026-12-06 的只读审计（127 个常用 C 构造，trirv_cc 收 93 / tri-tcc 收 119）。此前没有任何门禁用
成套的常用构造度量 C 的覆盖面，缺口只能靠人工审计发现。本门禁把它钉成客观量化基线：

  - 每个片段自包含、只编译不运行（trirv_cc = 宿主 gcc 构建的当前源码，编成最终可执行产物；
    tri-tcc 为第二列，只编译）。
  - 基线冻结在 tests/corpus/c_constructs.json（每例的 cc / tcc 收拒 + 分类）。
  - 只进不退：基线里收的构造现在拒了 = 回归（FAIL）；基线里拒、现在收了 = 进展，必须先入册
    （`--update` 只会写下进展，有回归时拒绝更新），缺口清单因此只降不升。
  - 分类：ok / gap_m2_3a（M2-3a 要清零的标准构造真缺口）/ m2_4 / by_design / obsolete_c23 /
    extension / invalid_case。末行报告「M2-3a 真缺口剩 N / 12」，N = 0 即 M2-3a 的退出闸门达成。

用法：python3 tests/trirv_cc_c_constructs.py [--update] [--only 子串]
"""
import argparse
import json
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
DATA = os.environ.get("TRV_C_CONSTRUCTS_DATA") or os.path.join(ROOT, "tests", "corpus", "c_constructs.json")
TCC = os.path.join(ROOT, "tinycc", "trirv-tcc")
TCC_FLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int", "-Dtrue=1", "-Dfalse=1",
             "-D__TRIRV__=1", "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include", "-I", "cc"]
ORDER = ["gap_m2_3a", "m2_4", "by_design", "obsolete_c23", "extension", "invalid_case"]
LABEL = {"gap_m2_3a": "M2-3a 真缺口", "m2_4": "M2-4 目标语言加固", "by_design": "按设计不做",
         "obsolete_c23": "C23 已废除", "extension": "GNU / 编译器扩展", "invalid_case": "片段本身不是合法 C"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true", help="把新收的构造写回基线（有回归时拒绝）")
    ap.add_argument("--only", default=None, help="只跑名字含该子串的片段")
    args = ap.parse_args()
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    cases = json.load(open(DATA, encoding="utf-8"))
    d = _bootstrap.run_dir()
    have_tcc = os.path.exists(TCC)
    regress, gains, bad_cls = [], [], []
    for c in cases:
        if args.only and args.only not in c["name"]:
            continue
        src = os.path.join(d, c["name"] + ".c")
        with open(src, "w", encoding="utf-8") as fp:
            fp.write(c["code"] + "\n")
        trv = src[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        a = subprocess.run([cc, src, trv, "-I", "cpp/c/port"], cwd=ROOT, capture_output=True, text=True, timeout=120)
        c["now_cc"] = a.returncode == 0
        c["now_err"] = next((ln.strip()[:110] for ln in (a.stderr or "").split("\n")
                             if ln.strip() and "warning" not in ln.lower() and "[trirv_cc.c] compiled" not in ln), "") \
            if not c["now_cc"] else ""
        if have_tcc:
            b = subprocess.run([TCC, "-c", src, "-o", src[:-2] + ".o"] + TCC_FLAGS, cwd=ROOT,
                               capture_output=True, text=True, timeout=120)
            c["now_tcc"] = b.returncode == 0
        if c["cls"] == "ok" and c.get("cc") is False:
            bad_cls.append("%s（分类 ok 但基线里是拒的）" % c["name"])
        if c.get("cc") is True and not c["now_cc"]:
            regress.append(c)
        elif c.get("cc") is False and c["now_cc"]:
            gains.append(c)
        if have_tcc and c.get("tcc") is True and not c["now_tcc"]:
            regress.append(c)

    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:400]))

    acc = sum(1 for c in cases if c.get("now_cc"))
    gaps = [c for c in cases if c["cls"] == "gap_m2_3a" and not c.get("now_cc", False)]
    check("基线自洽（分类 ok 的片段基线里都收）", not bad_cls, "; ".join(bad_cls))
    check("trirv_cc 无回归（基线里收的构造现在仍收）", not regress,
          "; ".join("%s：%s" % (c["name"], c.get("now_err", "")) for c in regress))
    if args.update:
        check("更新基线前无回归", not regress, "; ".join(c["name"] for c in regress))
        if not regress:
            for c in cases:
                if c.get("cc") is not True and c.get("now_cc"):
                    c["cc"] = True
                if c.get("cc") is None:
                    c["cc"] = bool(c.get("now_cc"))
                if c.get("tcc") is None and have_tcc:
                    c["tcc"] = bool(c.get("now_tcc"))
            keep = [{k: v for k, v in c.items() if k in ("name", "cat", "code", "cls", "cc", "tcc")} for c in cases]
            with open(DATA, "w", encoding="utf-8") as fp:
                json.dump(keep, fp, ensure_ascii=False, indent=1)
                fp.write("\n")
            gains = []
    check("新收的构造已入册（--update 写回基线，缺口只降不升）", not gains,
          "; ".join(c["name"] for c in gains))
    if not have_tcc:
        print("SKIP tri-tcc 列：%s 不存在（本门禁的主体是 trirv_cc）" % os.path.relpath(TCC, ROOT))
    print("trirv_cc 收 %d / %d%s" % (acc, len(cases), "" if not have_tcc else
                                    "；tri-tcc 收 %d" % sum(1 for c in cases if c.get("now_tcc"))))
    for k in ORDER:
        cs = [c for c in cases if c["cls"] == k]
        left = [c["name"] for c in cs if not c.get("now_cc", False)]
        print("  %-16s %2d 例，trirv_cc 仍拒 %2d%s" % (LABEL[k], len(cs), len(left),
                                                     "" if not left else "：" + " ".join(left)))
    print("trirv_cc 常用 C 构造覆盖面（基线冻结、只进不退）：M2-3a 真缺口剩 %d / 12；%d PASS / %d FAIL"
          % (len(gaps), ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
