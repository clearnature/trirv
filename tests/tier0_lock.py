#!/usr/bin/env python3
"""Tier 成员表契约锁（L1a-2 + L1a-4/L1a-5）。

锁定 `run_all_tests.py` 的 `TIER0_SCRIPTS` / `TIER1_SCRIPTS` / `TIER1_EXCLUDED`
与 `SUITES` 的关系：
  - Tier 0：成员已注册、`slow=False`、脚本存在、无重复、`--tier 0` 覆盖；
  - 三层：TIER0 ⊆ TIER1 ⊆ 全集；TIER1 ∩ 排除集 = ∅；排除集 ∪ TIER1 = 全集（无孤儿）；
  - 排除集每项带理由（自举/master 依赖/EXCLUSIVE/长尾），不得静默吞套件。

`--red` 对成员表做变异，验证上述契约能抓回退。本锁不运行成员套件；
成员本身的回归由 `--tier 0/1/2` 运行器负责。
"""
import sys

import run_all_tests as rt


def main():
    if "--red" in sys.argv:
        base_suites = list(rt.SUITES)
        base_tier0 = list(rt.TIER0_SCRIPTS)
        base_tier1 = list(rt.TIER1_SCRIPTS)
        base_excl = [s for s, _ in rt.TIER1_EXCLUDED]
        first = base_tier0[0]
        t1_only = next(s for s in base_tier1 if s not in base_tier0)
        excl_first = base_excl[0]
        cases = [
            ("未注册成员", base_tier0 + ["__tier0_missing__.py"], base_tier1, base_suites,
             "未注册成员 __tier0_missing__.py"),
            ("slow 成员", base_tier0, base_tier1,
             [tuple([s[0], s[1], True if s[0] == first else s[2], s[3]]) for s in base_suites],
             "slow 成员 %s" % first),
            ("漏注册成员", base_tier0, base_tier1,
             [s for s in base_suites if s[0] != first],
             "未注册成员 %s" % first),
            ("重复成员", base_tier0 + [first], base_tier1, base_suites,
             "重复成员 %s" % first),
            ("T1 丢非 T0 成员", base_tier0, [s for s in base_tier1 if s != t1_only],
             base_suites, "孤儿: ['%s']" % t1_only),
            ("T1 吞排除集成员", base_tier0, base_tier1 + [excl_first], base_suites,
             "TIER1 与排除集相交: ['%s']" % excl_first),
        ]
        good = not rt.tier0_problems(base_tier0, base_suites)
        good = good and not rt.tier_problems(base_tier0, base_tier1, base_excl, base_suites)
        ok = good
        print("%-4s %-24s %s" % ("PASS" if good else "FAIL", "基线契约",
                                 "当前成员表" if good else "基线本身已坏"))
        for tag, t0, t1, suites, needle in cases:
            probs = rt.tier_problems(t0, t1, base_excl, suites)
            caught = any(needle in p for p in probs)
            ok = ok and caught
            print("%-4s %-24s %s" % ("PASS" if caught else "FAIL", tag,
                                      probs[0] if probs else "未命中 %s" % needle))
        print("TIER_LOCK --red %s: 基线=%s，变异 %d/%d" %
              ("OK" if ok else "FAIL", "全绿" if good else "红",
               sum(1 for _ in cases), len(cases)))
        return 0 if ok else 1

    probs = rt.tier_problems()
    selected = {s[0] for s in rt.SUITES if s[1] is not None and s[0] in set(rt.TIER0_SCRIPTS)}
    checks = [
        ("成员表契约", not probs, "; ".join(probs) if probs else "三层结构与成员表一致"),
        ("--tier 0 覆盖", selected == set(rt.TIER0_SCRIPTS),
         "选中 %d / 表 %d" % (len(selected), len(set(rt.TIER0_SCRIPTS)))),
        ("成员数 14", len(rt.TIER0_SCRIPTS) == 14, "当前 %d" % len(rt.TIER0_SCRIPTS)),
        ("TIER0 ⊆ TIER1", set(rt.TIER0_SCRIPTS) <= set(rt.TIER1_SCRIPTS),
         "T1 %d 项 ⊇ T0 %d 项" % (len(rt.TIER1_SCRIPTS), len(set(rt.TIER0_SCRIPTS)))),
        ("TIER1 ∩ 排除集 = ∅", not (set(rt.TIER1_SCRIPTS) & {s for s, _ in rt.TIER1_EXCLUDED}),
         "排除集 %d 项（每项带理由）" % len(rt.TIER1_EXCLUDED)),
        ("TIER1 ∪ 排除集 = 全集", set(rt.TIER1_SCRIPTS) | {s for s, _ in rt.TIER1_EXCLUDED}
         == {s for s, n, slow, gap in rt.SUITES if n},
         "无孤儿套件"),
    ]
    ok = all(c for _, c, _ in checks)
    for name, good, detail in checks:
        print("%-4s %-24s %s" % ("PASS" if good else "FAIL", name, detail))
    print("TIER_LOCK %s: %d PASS / %d FAIL" %
          ("OK" if ok else "FAIL", sum(1 for _, c, _ in checks if c),
           sum(1 for _, c, _ in checks if not c)))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
