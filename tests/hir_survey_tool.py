#!/usr/bin/env python3
"""回退阻塞探针工具（tools/hir_fallback_survey.py）的新鲜度锁（Wave 2 W2.2 的前置）。

为什么锁：W2.2 每片开工前的「实测目标值」与每片落地后的「剩余阻塞」都靠这个探针；它的拒绝点登记表
（SITE / EXTRA / ANCHOR）绑着 cc/cc.c 的准入判据族——判据函数里的 return 一增删，函数内序号就漂移，
漂了之后工具照常出数、数是错的。本套件实跑探针，钉四件事：
  A 工具的扫掠面 = 门禁 G-HIR-DUALTRACK（tests/hir_general_c.py）的扫掠面——同一张表，两个读数才是同一个分母；
  B 探针对每个函数的 IR / 回退判定 = 参考编译器（未插桩的同一份源码），不一致文件数必须为 0；
  C 记录到的拒绝点全部登记在案、登记的语句原文与源码相符（锚没漂）、降低族拒绝（准入放行却降不下去）为 0；
  D 防真空：扫掠面上真的记到了足够多的函数、回退函数与不同的拒绝点。
扫掠面取门禁的全表去掉 cc/cc.c：那一份单次编译约 28 秒、本套件要编三遍（实测 85 秒），其余 113 份合计约 1 秒。
代价是只有 cc/cc.c 才踩得到的拒绝点在这里看不见——所以改了准入判据族之后还要手动跑一次全表
`python3 tools/hir_fallback_survey.py --check`（W2.2 每片开工前的例行步骤）。
锚是否漂移（判据 C 的后半）与扫掠面无关：登记表里的每一都对回源码核原文。
--red：五注入必红——删一条登记 / 改一条锚原文 / 塞一条降低族拒绝 / 塞一个裁决不一致文件 / 改扫掠面。
用法：python3 tests/hir_survey_tool.py [--red]
"""
import copy
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _bootstrap  # noqa: F401
import hir_general_c

ROOT = _bootstrap._R
sys.path.insert(0, os.path.join(ROOT, "tools"))
import hir_fallback_survey as T  # noqa: E402

HEAVY = "cc.c"                                         # cc/cc.c：单次编译约 28 秒，不进常态锁
KNOWN_SKIP = 14                                        # 模式 0 就编不了的文件数（c11_c23 的 @reject 负例 9 份等，门禁同样单列）
MIN_FNS, MIN_FALLBACK, MIN_SITES = 1050, 360, 35       # 防真空下限（入库时实测 1,322 / 885 / 50；W2.2-S1 后 1,322 / 671 / 44；W2.2-S2 后 1,322 / 615 / 42；
                                                    # W2.2-S3 后 1,322 / 513 / 42；W2.2-S4 后 1,322 / 413 / 42。留一到两成余量。回退数随覆盖片推进只会降，每片落地后按实测调低；
                                                    # IR 覆盖只进不退由门禁 G-HIR-DUALTRACK 的 FLOOR 管，不在这里）
ROWS = []


def emit(name, ok, detail=""):
    ROWS.append(bool(ok))
    print(("PASS " if ok else "FAIL ") + name + (("：" + str(detail)[:300]) if detail and not ok else ""))


def face(gate):
    """门禁的扫掠面去掉 cc/cc.c：[(组, [源文件绝对路径], 包含路径)]。"""
    return [(g, [f for f in files if os.path.basename(f) != HEAVY], inc) for g, files, inc in gate]


def main():
    red = "--red" in sys.argv
    T.VERBOSE[0] = False
    gate = hir_general_c.sweep_sets()
    emit("A 工具的扫掠面 = 门禁 G-HIR-DUALTRACK 的扫掠面（四组、文件列表、包含路径）", gate == T.sweep_sets(),
         "工具 %d 组对门禁 %d 组，或文件 / 包含路径不同" % (len(T.sweep_sets()), len(gate)))
    files = face(gate)
    nfiles = sum(len(f[1]) for f in files)
    emit("A 小扫掠面 = 门禁全表去掉 cc/cc.c（4 个组、文件 ≥ 110）", len(files) == 4 and nfiles >= 110, (len(files), nfiles))
    probe, ref, sidecar, key = T.build_pair(ROOT)
    data = T.attach(T.survey(probe, ref, sidecar, key, files=files))
    recs = data["recs"]
    problems = T.selfcheck(data)
    emit("B 探针判定 = 参考编译器（未插桩的同一份源码；裁决不一致文件 0）", not data["mismatch"], data["mismatch"][:5])
    emit("C 拒绝点全部登记、锚原文与源码相符、降低族拒绝 0", not problems, "；".join(problems[:6]))
    fb = [x for x in recs if not x["ir"]]
    sites = set((f, o) for x in fb for f, o, _ in x["sites"])
    ir = len(recs) - len(fb)
    print("  · 小扫掠面 %d 份：函数 %d，IR 路径 %d，回退 %d，回退里记到的不同拒绝点 %d；登记表 SITE %d 条；源码指纹 %s" % (
        nfiles, len(recs), ir, len(fb), len(sites), len(T.SITE), key))
    emit("D 防真空：函数 ≥ %d、回退 ≥ %d、不同拒绝点 ≥ %d" % (MIN_FNS, MIN_FALLBACK, MIN_SITES),
         len(recs) >= MIN_FNS and len(fb) >= MIN_FALLBACK and len(sites) >= MIN_SITES,
         (len(recs), len(fb), len(sites)))
    emit("D 模式 0 编不了的文件 = 门禁登记的那 14 份（单列、不计入判据）", len(data["skipped"]) == KNOWN_SKIP,
         (len(data["skipped"]), data["skipped"][:5]))

    if red:
        hit = [k for k in sorted(T.SITE) if k in sites]
        emit("红 前置：小扫掠面上有登记过的拒绝点可拿来注入（≥ 2）", len(hit) >= 2, len(hit))
        if len(hit) < 2:
            return finish()
        save_site, save_anchor = dict(T.SITE), dict(T.ANCHOR)
        key1, key2 = hit[len(hit) // 2], hit[len(hit) // 3]
        try:
            # ① 删一条登记：该拒绝点再被记到就是「未登记」
            del T.SITE[key1]
            p = T.selfcheck(copy.deepcopy(data))
            emit("红 ① 删一条登记（%s#%d）→ 必须报未登记的拒绝点" % key1,
                 any("未登记的拒绝点" in x and ("%s#%d" % key1) in x for x in p), p[:3])
            T.SITE.clear(); T.SITE.update(save_site)
            # ② 改一条锚原文：登记与源码对不上
            T.ANCHOR[key2] = T.ANCHOR[key2] + " /* 改过了 */"
            p = T.selfcheck(copy.deepcopy(data))
            emit("红 ② 改一条锚原文（%s#%d）→ 必须报锚原文不符" % key2, any("锚原文不符" in x for x in p), p[:3])
            T.ANCHOR.clear(); T.ANCHOR.update(save_anchor)
            # ③ 塞一条降低族拒绝
            d3 = copy.deepcopy(data)
            d3["recs"][next(i for i, x in enumerate(d3["recs"]) if not x["ir"])]["ev"].append([0, "hr_lower", 1])
            p = T.selfcheck(T.attach(d3))
            emit("红 ③ 塞一条降低族拒绝 → 必须报降低族拒绝", any("降低族拒绝" in x for x in p), p[:3])
            # ④ 塞一个裁决不一致文件
            d4 = copy.deepcopy(data)
            d4["mismatch"].append("cc/guest_mem.c")
            p = T.selfcheck(d4)
            emit("红 ④ 塞一个裁决不一致文件 → 必须报裁决不一致", any("裁决不一致" in x for x in p), p[:3])
            # ⑤ 改扫掠面
            g5 = copy.deepcopy(gate)
            g5[0][1].append(os.path.join(ROOT, "tests/corpus/c11_c23/01_static_assert.c"))
            emit("红 ⑤ 扫掠面多一份文件 → 判据 A 必须红", g5 != T.sweep_sets())
        finally:
            T.SITE.clear(); T.SITE.update(save_site)
            T.ANCHOR.clear(); T.ANCHOR.update(save_anchor)
    return finish()


def finish():
    bad = ROWS.count(False)
    print("回退阻塞探针工具新鲜度锁：%d PASS / %d FAIL" % (ROWS.count(True), bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
