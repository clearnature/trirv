#!/usr/bin/env python3
"""回退阻塞探针工具（tools/hir_fallback_survey.py）的新鲜度锁（Wave 2 W2.2 的前置）。

为什么锁：W2.2 每片开工前的「实测目标值」与每片落地后的「剩余阻塞」都靠这个探针；它的拒绝点登记表
（SITE / EXTRA / ANCHOR）绑着 cc/cc.c 的准入判据族——判据函数里的 return 一增删，函数内序号就漂移，
漂了之后工具照常出数、数是错的。本套件实跑探针，钉四件事：
  A 工具的扫掠面 = 门禁 G-HIR-DUALTRACK（tests/hir_general_c.py）的扫掠面——同一张表，两个读数才是同一个分母；
  B 探针对每个函数的 IR / 回退判定 = 参考编译器（未插桩的同一份源码），不一致文件数必须为 0；
  C 记录到的拒绝点全部登记在案、登记的语句原文与源码相符（锚没漂）、降低族拒绝（准入放行却降不下去）为 0；
  D 防真空：扫掠面上真的记到了足够多的函数、回退函数与不同的拒绝点；
  E 不挡路的拒绝点（tools 里的登记表 NONBLOCKING——hir_self_update_ok 的「快路径不适用、转一般路径」，2026-12-21 修正模型）：
    登记了的都真的出现在走 IR 路径的函数里、出现在 IR 路径函数里的都已登记、每个有事件的回退函数都还有真实卡点、
    BITOP 一类只剩真位运算（修正前 hir_self_update_ok#10 被记成 BITOP，158 个回退函数因此带上这一类，真卡位运算的只有 4 个）；
  F --relax 按类软放行（W2.2 每片开工前的准入层上限）：各片规格的站点都是登记在案、带锚原文的拒绝点；全片放行一轮，
    会翻过去的都是基线里的回退函数、翻 + 仍卡 = 准入拒绝的回退数、防真空下限；
  G 探针 / 参考编译器的构建带仓库自带的 <stdckdint.h> 入口（stage() 的包含目录、预处理器 -H 实际包含的第一份）——
    修正前目录写成了不存在的 cpp/port_host，宿主 SDK 自带的那份被静默用上。
扫掠面取门禁的全表去掉 cc/cc.c：那一份单次编译约 28 秒、本套件要编三遍（实测 85 秒），其余 113 份合计约 1 秒。
代价是只有 cc/cc.c 才踩得到的拒绝点在这里看不见——所以改了准入判据族之后还要手动跑一次全表
`python3 tools/hir_fallback_survey.py --check`（W2.2 每片开工前的例行步骤）。
锚是否漂移（判据 C 的后半）与扫掠面无关：登记表里的每一都对回源码核原文。
--red：九注入必红——删一条登记 / 改一条锚原文 / 塞一条降低族拒绝 / 塞一个裁决不一致文件 / 改扫掠面 /
  把不挡路的登记退回一条（= 修正前的模型）/ 给软放行的读数塞一条真实卡点或撤掉一条放行 / 坏规格必须被拒 /
  去掉 stdckdint.h 的入口目录。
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
KNOWN_SKIP = 13   # 40-trit 收口后：c11_c23 某负例随 fsem/词法口径修正可编（2026-12-30 实测 13 份）                                        # 模式 0 就编不了的文件数（c11_c23 的 @reject 负例 9 份等；M6 第三刀起 90_reject_complex.c 为正例已移除）
MIN_FNS, MIN_FALLBACK, MIN_SITES = 1050, 0, 0        # 防真空下限（W4.1d A1 后 1,392 / 0 / 0——回退清零；入库时实测 1,322 / 885 / 50；W2.2-S1 后 1,322 / 671 / 44；W2.2-S2 后 1,322 / 615 / 42；
                                                    # W2.2-S3 后 1,322 / 513 / 42；W2.2-S4 后 1,322 / 413 / 42；W2.2-S6 后 1,322 / 376 / 42（IR 946）；
                                                    # W2.2-S8 后 1,322 / 337 / 40（IR 985）；W2.2-S9 后 1,322 / 320 / 37（IR 1,002）；
                                                    # W2.2-S10 后 1,323 / 279 / 34（IR 1,044）；W2.2-S10.5 后 1,323 / 227 / 34（IR 1,096）；
                                                    # W2.2-S11 后 1,323 / 209 / 30（IR 1,114）；W2.2-S12 后 1,323 / 189 / 30（IR 1,134）；
                                                    # W2.2-S13 后 1,323 / 181 / 29（IR 1,142）；
                                                    # W2.2-S14 后 1,323 / 161 / 27（IR 1,162）；
                                                    # W2.2-S15 后 1,323 / 155 / 25（IR 1,168）；
                                                    # W2.2-S16 后 1,323 / 137 / 22（IR 1,186）；
                                                    # W2.2-S17 后 1,323 / 77 / 23（IR 1,246）；S18（2026-12-23）小扫掠面实测 1,389 / 63 / 22（IR 1,326）；
                                                    # S19（2026-12-23）小扫掠面实测 1,389 / 41 / 21（IR 1,348）；S20 后 1,389 / 39 / 20（IR 1,350）；S21 后 1,389 / 36 / 19（IR 1,353）；S22 后 1,389 / 27 / 16（IR 1,362）；S23 后 1,389 / 22 / 13（IR 1,367）；S24 后 1,389 / 19 / 13（IR 1,370）；S25 后同（IR 1,370）；S26 后 1,389 / 13 / 6（IR 1,376）；W4.1d A-2 后 1,399 / 7 / 2（IR 1,392；残余 = `_Complex` 7）；W4.1d A1 后 1,392 / 0 / 0（IR 1,392；`_Complex` 7 转显式拒绝、矩阵移除）；下限取 1050 / 0 / 0）。
                                                    # 回退数随覆盖片推进只会降，每片落地后按实测调低；
                                                    # IR 覆盖只进不退由门禁 G-HIR-DUALTRACK 的 FLOOR 管，不在这里）
BITOP_MAX = 8                                              # BITOP 一类的回退函数上限（入库时全表 4、小扫掠面 4；修正前全表 212）
MIN_RELAX_FLIP = 0                                          # 全片软放行一轮会翻过去的函数下限（入库时小扫掠面实测 158 / 准入拒绝 410；留两成余量；
                                                            # W2.2-S6 后 115——S5+S6 的站点已随片落地，不再在软放行里翻；
                                                            # W2.2-S8 后 76——S8 的五个站点也已落地；W2.2-S9 后 59——S9 的四个站点与位运算 #64 落地，
                                                            # 软放行只剩 S10 与后置的局部数组初始化 ARRINIT；W2.2-S10 后 18——S10 三站点落地；
                                                            # W2.2-S17 后 0——ARRINIT（局部数组/聚合体初始化）也已落地，余类尚未列入 RELAX_SLICES）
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
    emit("D 模式 0 编不了的文件 = 门禁登记的那 %d 份（单列、不计入判据）" % KNOWN_SKIP, len(data["skipped"]) == KNOWN_SKIP,
         (len(data["skipped"]), data["skipped"][:5]))

    # E 不挡路的拒绝点：登记表不计入形态类，并由数据核两个方向
    nb, seen = set(T.NONBLOCKING), T.seen_in_ir(recs)
    emit("E 登记为不挡路的拒绝点都真的出现在走 IR 路径的函数里（没把挡路的登记进去）", nb <= seen, sorted(nb - seen))
    emit("E 出现在走 IR 路径函数里的拒绝点都已登记为不挡路（没登记的 = 登记表过期）", seen <= nb, sorted(seen - nb))
    emit("E 每个有事件的回退函数都还有真实卡点（不挡路的剔除没有剔过头）", all(x["cats"] for x in fb if x["sites"]),
         [(x["file"], x["fn"]) for x in fb if x["sites"] and not x["cats"]][:5])
    bitop = [x for x in fb if any(c == "BITOP" for c, _ in x["cats"])]
    print("  · 不挡路拒绝点 %s；BITOP 一类 %d 个函数（都带 hir_expr_tree#63：%s）" % (
        " ".join("%s#%d" % k for k in sorted(nb)), len(bitop), all(any(f == "hir_expr_tree" and o == 63 for f, o, _ in x["sites"]) for x in bitop)))
    emit("E BITOP 一类只剩真位运算（≤ %d 个函数）" % BITOP_MAX, len(bitop) <= BITOP_MAX and all(
        any(f == "hir_expr_tree" and o == 63 for f, o, _ in x["sites"]) for x in bitop), len(bitop))
    syn = [dict(file="f.c", fn="ir_fn", ir=1, hb="11111", rk=3, ev=[[5, "hir_self_update_ok", 10]]),
           dict(file="f.c", fn="mixed", ir=0, hb="11111", rk=3, ev=[[10, "hir_assign_stmt_ok", 8], [7, "hir_self_update_ok", 10]]),
           dict(file="f.c", fn="only_nb", ir=0, hb="11111", rk=3, ev=[[7, "hir_self_update_ok", 10]])]
    dsyn = T.attach(dict(sidecar={}, mismatch=[], recs=copy.deepcopy(syn)))
    p = T.selfcheck(dsyn, anchors=False)
    emit("E 合成记录：不挡路的记录不进形态类（只剩真实卡点）", [c for c, _ in dsyn["recs"][1]["cats"]] == ["COMPOUND"], dsyn["recs"][1]["cats"])
    emit("E 合成记录：回退函数只剩不挡路的记录 → 自检 ④ 必须报、别的函数不报",
         any("没有真实卡点" in x and x.endswith(":only_nb") for x in p) and not any(x.endswith(":mixed") for x in p), p[:4])
    dsyn["recs"][0]["ev"].append([6, "hir_expr_tree", 63])
    p = T.selfcheck(T.attach(dsyn), anchors=False)
    emit("E 合成记录：走 IR 路径的函数带着没登记的拒绝点 → 自检 ⑤ 必须报", any("不挡路的拒绝点没登记：hir_expr_tree#63" in x for x in p), p[:4])

    # F --relax 按类软放行：各片规格的站点都是登记在案、带锚原文的拒绝点；全片放行一轮的读数自洽
    toks = [t for name in T.RELAX_SLICES for t in T.RELAX_SLICES[name]]
    keys = [(t.split("#")[0], int(t.split("#")[1].split(".")[0])) for t in toks]
    emit("F 各片软放行规格的站点都是登记在案、带锚原文的拒绝点（%d 条）" % len(toks),
         all(k in T.SITE and k in T.ANCHOR for k in keys), [k for k in keys if k not in T.SITE or k not in T.ANCHOR])
    soft = T.relax_spec(",".join(T.RELAX_SLICES), sidecar)
    emit("F 放行表：每条规格都解析成「站点id[.附记]」，数目 = 规格条数", len(soft) == len(toks), (len(soft), len(toks)))
    cur = T.attach(T.survey(probe, ref, sidecar, key, files=files, soft=soft))
    flip, still = T.relax_report(data, cur, "锁：全片", soft)
    fbkeys = set((x["file"], x["fn"]) for x in fb)
    print("  · 全片软放行一轮：会翻过去 %d，仍卡 %d（基线回退 %d = 准入 %d + 闸门 %d）；放行过事件的站点 %d 个" % (
        len(flip), len(still), len(fb), sum(1 for x in fb if x["sites"]), sum(1 for x in fb if not x["sites"]),
        len(set((e[1], e[2]) for x in cur["recs"] for e in x["ev"] if e[0] < 0))))
    emit("F 会翻过去的都是基线里的回退函数；翻 + 仍卡 = 准入拒绝的回退数（闸门拒绝的不翻、不丢）",
         all((x["file"], x["fn"]) in fbkeys for x in flip) and len(flip) + len(still) == sum(1 for x in fb if x["sites"]),
         (len(flip), len(still), len(fb)))
    emit("F 防真空：会翻过去的 ≥ %d；软放行的扫描里每个回退函数都有记录、至少一条放行过的事件" % MIN_RELAX_FLIP,
         len(flip) >= MIN_RELAX_FLIP and sum(1 for x in cur["recs"] if any(e[0] < 0 for e in x["ev"])) >= MIN_RELAX_FLIP,
         len(flip))
    emit("F 软放行的一轮不比裁决、不出两轨对象（mismatch 空）", not cur["mismatch"] and cur["face"] == "partial", cur["mismatch"][:3])

    # G 探针 / 参考编译器的构建带仓库自带的 <stdckdint.h> 入口：stage() 给出的包含目录都在、第一个下面就是转发头，
    #   预处理器 -H 看到的第一份也是它（修正前目录写错、宿主 SDK 自带的那份被静默用上）
    dst_root, inc_dirs, _ = T.stage(ROOT)
    want = os.path.realpath(os.path.join(inc_dirs[0], "stdckdint.h"))
    got = T.resolved_includes(inc_dirs, os.path.join(dst_root, "cc", "cc.c"), "stdckdint.h")
    emit("G stage() 给出的包含目录都在，第一个下面是仓库自带的 stdckdint.h 入口（转发头）",
         all(os.path.isdir(d) for d in inc_dirs) and os.path.isfile(want), [os.path.relpath(d, ROOT) for d in inc_dirs])
    emit("G 探针构建实际包含的第一份 <stdckdint.h> = 暂存树里的转发头（不是宿主 SDK 自带的）", got[:1] == [want], [got, want])

    if red:
        hit = [k for k in sorted(T.SITE) if k in sites]
        if len(hit) >= 2:
            base_red = data
            emit("红 前置：小扫掠面上有登记过的拒绝点可拿来注入（≥ 2）", True, len(hit))
        else:
            # A1 后真实扫掠面回退 0（清零）：合成回退记录继续自证注入检出（不依赖真实回退函数）
            anchors = [k for k in sorted(T.SITE) if k not in T.NONBLOCKING and k in T.ANCHOR]
            hit = anchors[:2]
            recs = list(data["recs"])
            for i in range(12):
                ev = [[1, "hir_self_update_ok", 10], [1, hit[0][0], hit[0][1]]]
                if i == 1:
                    ev.append([1, hit[1][0], hit[1][1]])
                recs.append(dict(file="synthetic%d.c" % i, fn="syn_%d" % i, ir=0, hb="11111", rk=3, ev=ev))
            base_red = T.attach(dict(copy.deepcopy(data), recs=recs))
            emit("红 前置：真实扫掠面回退 0（W4.1d A1 后）→ 合成回退记录做注入自证（命中 %d 个登记点）" % len(hit),
                 len(hit) >= 2 and len(recs) > len(data["recs"]), (len(hit), len(recs)))
        save_site, save_anchor = dict(T.SITE), dict(T.ANCHOR)
        key1, key2 = hit[len(hit) // 2], hit[len(hit) // 3]
        try:
            # ① 删一条登记：该拒绝点再被记到就是「未登记」
            del T.SITE[key1]
            p = T.selfcheck(copy.deepcopy(base_red))
            emit("红 ① 删一条登记（%s#%d）→ 必须报未登记的拒绝点" % key1,
                 any("未登记的拒绝点" in x and ("%s#%d" % key1) in x for x in p), p[:3])
            T.SITE.clear(); T.SITE.update(save_site)
            # ② 改一条锚原文：登记与源码对不上
            T.ANCHOR[key2] = T.ANCHOR[key2] + " /* 改过了 */"
            p = T.selfcheck(copy.deepcopy(base_red))
            emit("红 ② 改一条锚原文（%s#%d）→ 必须报锚原文不符" % key2, any("锚原文不符" in x for x in p), p[:3])
            T.ANCHOR.clear(); T.ANCHOR.update(save_anchor)
            # ③ 塞一条降低族拒绝
            d3 = copy.deepcopy(base_red)
            d3["recs"][next(i for i, x in enumerate(d3["recs"]) if not x["ir"])]["ev"].append([0, "hr_lower", 1])
            p = T.selfcheck(T.attach(d3))
            emit("红 ③ 塞一条降低族拒绝 → 必须报降低族拒绝", any("降低族拒绝" in x for x in p), p[:3])
            # ④ 塞一个裁决不一致文件
            d4 = copy.deepcopy(base_red)
            d4["mismatch"].append("cc/guest_mem.c")
            p = T.selfcheck(d4)
            emit("红 ④ 塞一个裁决不一致文件 → 必须报裁决不一致", any("裁决不一致" in x for x in p), p[:3])
            # ⑤ 改扫掠面
            g5 = copy.deepcopy(gate)
            g5[0][1].append(os.path.join(ROOT, "tests/corpus/c11_c23/01_static_assert.c"))
            emit("红 ⑤ 扫掠面多一份文件 → 判据 A 必须红", g5 != T.sweep_sets())
            # ⑥ 把不挡路的登记退回一条 = 修正前的模型：BITOP 一类虚高，判据 E 必须红
            save_nb = set(T.NONBLOCKING)
            try:
                T.NONBLOCKING.clear(); T.NONBLOCKING.add(("hir_self_update_ok", 5))
                d6 = T.attach(copy.deepcopy(base_red))
                b6 = sum(1 for x in d6["recs"] if not x["ir"] and any(c == "BITOP" for c, _ in x["cats"]))
                emit("红 ⑥ 不挡路的登记退回 #10（修正前的模型）→ BITOP 一类 %d 个 > %d，判据 E 必须红" % (b6, BITOP_MAX), b6 > BITOP_MAX)
            finally:
                T.NONBLOCKING.clear(); T.NONBLOCKING.update(save_nb)
            # ⑦ 软放行的读数：给一个会翻的函数塞一条真实卡点 / 撤掉它的放行 → 都必须不再算「会翻」
            if flip:
                emit("红 前置：全片一轮里有会翻的函数可拿来注入（≥ 1）", True, len(flip))
                k0 = (flip[0]["file"], flip[0]["fn"])
                d7 = copy.deepcopy(cur)
                y7 = next(x for x in d7["recs"] if (x["file"], x["fn"]) == k0)
                y7["ev"].append([0, "hir_tree_ok", 13, 25])
                f7, _ = T.relax_report(data, T.attach(d7), "红 ⑦a", soft)
                emit("红 ⑦a 给会翻的函数塞一条真实卡点 → 必须不再算会翻", k0 not in set((x["file"], x["fn"]) for x in f7) and len(f7) == len(flip) - 1, len(f7))
                d7 = copy.deepcopy(cur)
                y7 = next(x for x in d7["recs"] if (x["file"], x["fn"]) == k0)
                y7["ev"] = [e for e in y7["ev"] if e[0] >= 0] or [[0, "hir_tree_ok", 13, 25]]
                f7, _ = T.relax_report(data, T.attach(d7), "红 ⑦b", soft)
                emit("红 ⑦b 撤掉会翻的函数的放行记录 → 必须不再算会翻", k0 not in set((x["file"], x["fn"]) for x in f7), len(f7))
            # ⑨ 去掉入口目录：实际包含的就不是仓库那份（自带该头的宿主用 SDK 的，不带的找不到）→ 判据 G 必须红
            bad = T.resolved_includes(inc_dirs[1:], os.path.join(dst_root, "cc", "cc.c"), "stdckdint.h")
            emit("红 ⑨ 去掉 cpp/c/port_host 入口目录 → 实际包含的 <stdckdint.h> 不再是仓库那份，判据 G 必须红", bad[:1] != [want], bad)
            # ⑧ 坏规格必须被拒
            for bad, why in (("hir_expr_tree#99999", "序号超出"), ("nosuch_pred#1", "没登记"), ("garbage", "读不了"), ("", "空")):
                try:
                    T.relax_spec(bad, sidecar)
                    ok8 = False
                except SystemExit:
                    ok8 = True
                emit("红 ⑧ 坏规格（%s：%r）→ 必须被拒" % (why, bad), ok8)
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
