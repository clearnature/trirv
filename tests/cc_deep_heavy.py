#!/usr/bin/env python3
"""cc_deep 重子例（slow/full）：1500 项链式表达式 guest stage1 字节恒等。

T1（2026-12-24）把 `tests/cc_deep.py` 中唯一重子例（单个 guest `stage1`
在 VM 里编译 `chain1500.c`，约 190s）移到本脚本并在 `run_all_tests.py`
登记为 slow=True；fast 仍保留 `chain-1500` 的 host 编译检查（`cc_deep.py`
`chain_host_only`），不是静默删除覆盖。

本套件锁定：
  S `cc_deep.py` 保留 fast 侧 host `chain-1500` 检查并注明移交本脚本（--red
    删该检查必被报出）；
  B host `trirv_cc` 与 guest `stage1` 编译 `chain1500.c` 的 `.trvo` 逐字节
    恒等且产物非空。
"""
import os
import sys

import _bootstrap
import cc_deep as D


def split_integrity_problems(text=None):
    if text is None:
        path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cc_deep.py")
        text = open(path, encoding="utf-8").read()
    bad = []
    for needle, why in (
        ('lambda: chain_host_only(cc, chain, "chain-1500", d, results),',
         "fast 侧缺 chain-1500 host 编译检查"),
        ("（guest 恒等归 slow cc_deep_heavy）", "fast 侧未注明 guest 恒等移交 slow"),
    ):
        if needle not in text:
            bad.append(why)
    if "lambda: ident(cc, stage1, chain," in text:
        bad.append("fast 侧仍保留 guest chain-1500 重子例")
    return bad


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ccd = os.path.join(here, "cc_deep.py")
    text = open(ccd, encoding="utf-8").read()
    ok = badn = 0

    def check(tag, cond, detail=""):
        nonlocal ok, badn
        if cond:
            ok += 1
            print("PASS " + tag)
        else:
            badn += 1
            print("FAIL " + tag + (("  " + str(detail)[-400:]) if detail else ""))

    sp = split_integrity_problems(text)
    check("S cc_deep fast 保留 host chain-1500 且注明移交 slow", not sp, "; ".join(sp))

    if "--red" in sys.argv:
        m1 = text.replace('lambda: chain_host_only(cc, chain, "chain-1500", d, results),', "", 1)
        p1 = split_integrity_problems(m1)
        check("R 删 fast host chain-1500 必被报出",
              any("host" in x for x in p1), p1)
        m2 = text.replace("（guest 恒等归 slow cc_deep_heavy）", "", 1)
        p2 = split_integrity_problems(m2)
        check("R 删 slow 移交注明必被报出",
              any("移交" in x for x in p2), p2)
        print("CC_DEEP_HEAVY_LOCK %d PASS / %d FAIL" % (ok, badn))
        return 0 if badn == 0 else 1

    d = _bootstrap.run_dir()
    cc, stage1 = D.build_stage0(d)
    chain = os.path.join(d, "chain1500.c")
    with open(chain, "w", encoding="utf-8") as fp:
        fp.write("int main(void){ return " + "+".join(["1"] * 1500) + "; }\n")
    results = []
    D.ident(cc, stage1, chain, "chain-1500", d, results)
    good, msg = results[0]
    if good:
        out = os.path.join(d, "chain-1500_guest.trvo")
        size = os.path.getsize(out) if os.path.exists(out) else 0
        if size <= 0:
            good, msg = False, "chain-1500: guest 产物为空"
        else:
            msg = f"{msg}（guest 产物非空）"
    check("B " + msg, good)

    print("cc_deep 重子例：%d PASS / %d FAIL" % (ok, badn))
    return 0 if badn == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
