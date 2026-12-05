#!/usr/bin/env python3
"""路线 B Golden 回归门禁（M0 退出闸门：Golden 校验 130/130）。

冻结物 tests/golden/routeb-449962d.json 由 `tools/routeb_golden.py freeze` 在 449962d 的
git worktree 里、用该提交自己的 tricpp / trirv_cc / VM 生成（ADR-44 决策 2）。本套件在
当前树上重新生成并逐条比对：
  - 77 正例：降级 C 文本 SHA256 100% 一致；C VM 与 PyVM 退出码一致且等于 Golden
  - 53 反例：tricpp 的拒绝退出码与诊断类别（错误类 + 类别码）100% 一致
  - 语料集与 Golden 集一致（缺失即 FAIL；未冻结的新增语料只报告）
另与 tests/trirv_cpp_frontend_e2e.py 的期望表交叉核对（两条独立基线必须自洽），并对
compare() 做自证：每种差异都必须被报出；文案漂移、是否链 libc、新增语料只能记 note。
它是 M4（cpp/c 接统一 Type*）与 M5（拆 cfront）的闸门：降级 C 文本必须 100% 字节恒等。
"""
import copy
import os
import re
import subprocess
import sys
import time

import _bootstrap  # noqa: F401

ROOT = _bootstrap._R
sys.path.insert(0, os.path.join(ROOT, "tools"))
import routeb_golden as g  # noqa: E402


def e2e_table():
    s = open(os.path.join(ROOT, "tests", "trirv_cpp_frontend_e2e.py"), encoding="utf-8").read()
    beh = re.findall(r'\("(test[^"]+\.cpp)", (\d+)\)', s[s.index("BEHAVIOR = ["):s.index("# (文件, stderr 必含码)")])
    rej = re.findall(r'\("(test[^"]+\.cpp)", "([^"]+)"\)', s[s.index("REJECT = ["):s.index("os.makedirs(TMP")])
    return dict(beh), dict(rej)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-500:]) if detail else ""))

    def fmt(issues):
        return "; ".join("%s %s golden=%r actual=%r" % (i["name"], i["field"], i["golden"], i["actual"])
                         for i in issues[:6])

    t0 = time.time()
    doc, actual, issues = g.verify()
    dt = time.time() - t0
    probs = [i for i in issues if i["level"] == "problem"]
    notes = [i for i in issues if i["level"] == "note"]
    golden = doc["entries"]

    # ---------- 冻结物自洽 ----------
    counts = g.golden_counts(doc)
    check("A 冻结物自洽：schema=1、130 条 = 77 正 + 53 反（表头计数与逐条重算一致）",
          doc.get("schema") == 1 and len(golden) == 130
          and counts == {"positive": 77, "negative": 53} == doc["counts"], (doc.get("schema"), counts, doc.get("counts")))
    anc = subprocess.run(["git", "merge-base", "--is-ancestor", doc["frozen_at"], "HEAD"],
                         cwd=ROOT, capture_output=True)
    check("A 冻结点 %s 是 HEAD 的祖先" % doc["frozen_at"][:7], anc.returncode == 0)
    check("A 冻结物里的 SHA256 都是 64 位十六进制",
          all(re.fullmatch(r"[0-9a-f]{64}", e["lowered_sha256"]) for e in golden.values() if e["kind"] == "positive"))

    # ---------- 当前树 vs 冻结物 ----------
    pos = {n: e for n, e in golden.items() if e["kind"] == "positive"}
    neg = {n: e for n, e in golden.items() if e["kind"] == "negative"}
    f = lambda fld: [i for i in probs if i["field"] == fld]     # noqa: E731
    check("B 降级 C SHA256 100%% 字节恒等（%d/%d）" % (len(pos) - len(f("lowered_sha256")), len(pos)),
          not f("lowered_sha256"), fmt(f("lowered_sha256")))
    check("B VM 退出码 100%% 一致且双 VM 相符（%d/%d）" % (len(pos) - len(f("exit")) - len(f("pyvm_exit")), len(pos)),
          not f("exit") and not f("pyvm_exit"), fmt(f("exit") + f("pyvm_exit")))
    check("B 反例拒绝退出码与诊断类别 100%% 一致（%d/%d）" % (len(neg) - len(f("rc")) - len(f("error")) - len(f("code")), len(neg)),
          not f("rc") and not f("error") and not f("code"), fmt(f("rc") + f("error") + f("code")))
    check("B 正反例归类一致（没有被放行也没有被误拒的语料）", not f("kind"), fmt(f("kind")))
    check("B 语料集 ⊇ 冻结集（缺失 0）", not f("missing"), fmt(f("missing")))
    print("  · note %d 条（文案漂移 %d / libc %d / 新增语料 %d）；当前树共 %d 条语料；用时 %.1fs"
          % (len(notes), len([i for i in notes if i["field"] == "message"]),
             len([i for i in notes if i["field"] == "libc"]), len([i for i in notes if i["field"] == "new"]),
             len(actual), dt))

    # ---------- 与 e2e 期望表交叉核对 ----------
    beh, rej = e2e_table()
    beh = {k: int(v) for k, v in beh.items()}
    check("C 与 e2e 期望表同一批语料：正例 77、反例 53",
          set(beh) == set(pos) and set(rej) == set(neg), (len(beh), len(rej)))
    check("C Golden 退出码与 e2e 期望退出码逐条相同（77/77）",
          all(beh[n] == e["exit"] for n, e in pos.items()),
          [(n, beh[n], e["exit"]) for n, e in pos.items() if beh[n] != e["exit"]][:5])
    check("C e2e 反例子串都能在 Golden 记录的诊断里找到（53/53）",
          all(rej[n] in (e["code"] + " " + e["message"]) for n, e in neg.items()),
          [n for n, e in neg.items() if rej[n] not in (e["code"] + " " + e["message"])][:5])

    # ---------- D. compare() 自证：每种差异都得报出来 ----------
    def tampered(mutate):
        a = copy.deepcopy(actual)
        mutate(a)
        iss = g.compare(golden, a)
        return [i for i in iss if i["level"] == "problem"], [i for i in iss if i["level"] == "note"]

    p0, n0 = g.compare(golden, copy.deepcopy(actual)), None
    check("D 基线 compare() 对当前树零 problem", not [i for i in p0 if i["level"] == "problem"])

    def m_exit(a):
        e = a["test01_counter.cpp"]                 # 行为真变了：两个 VM 一起变
        e["exit"] = (e["exit"] + 1) & 255
        e["pyvm_exit"] = e["exit"]
    p, _ = tampered(m_exit)
    check("D 能红：一条正例退出码变了", len(p) == 1 and p[0]["field"] == "exit", p[:2])

    def m_sha(a):
        a["test01_counter.cpp"]["lowered_sha256"] = "0" * 64
    p, _ = tampered(m_sha)
    check("D 能红：降级 C 文本变了", len(p) == 1 and p[0]["field"] == "lowered_sha256", p[:2])

    def m_pyvm(a):
        a["test02_vector.cpp"]["pyvm_exit"] = -1
    p, _ = tampered(m_pyvm)
    check("D 能红：双 VM 退出码分歧", len(p) == 1 and p[0]["field"] == "pyvm_exit", p[:2])

    def m_accept(a):
        a["test08a_n8_ref.cpp"] = {"kind": "positive", "lowered_sha256": "0" * 64, "exit": 0, "libc": False}
    p, _ = tampered(m_accept)
    check("D 能红：一条反例被放行", len(p) == 1 and p[0]["field"] == "kind", p[:2])

    def m_code(a):
        a["test08a_n8_ref.cpp"]["code"] = "K2"
    p, _ = tampered(m_code)
    check("D 能红：诊断类别码变了", len(p) == 1 and p[0]["field"] == "code", p[:2])

    def m_missing(a):
        del a["test45_integration.cpp"]
    p, _ = tampered(m_missing)
    check("D 能红：语料缺失", len(p) == 1 and p[0]["field"] == "missing", p[:2])

    def m_msg(a):
        a["test08a_n8_ref.cpp"]["message"] = "改了文案"
    p, n = tampered(m_msg)
    check("D 文案漂移只记 note 不判失败", not p and len(n) == 1 and n[0]["field"] == "message", (p, n))

    def m_new(a):
        a["test99_future.cpp"] = {"kind": "positive", "lowered_sha256": "1" * 64, "exit": 0, "libc": False}
    p, n = tampered(m_new)
    check("D 未冻结的新增语料只记 note 不判失败", not p and len(n) == 1 and n[0]["field"] == "new", (p, n))

    print("Golden 回归（路线 B，冻结点 %s）：当前树 %d 条，%d PASS / %d FAIL"
          % (doc["frozen_at"][:7], len(actual), ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
