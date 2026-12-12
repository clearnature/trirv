#!/usr/bin/env python3
"""门禁改动面精准映射判据（ADR-58 §落地）。

只认一种可安全收窄的场景：变更文件全部落在 tests/ 下、且都是**同一个非共享测试脚本**。
其余一律回退 pre-commit 现有三档（代码/工具面 fast、纯文档跳过）。

为什么只做这一种：
  - 测试脚本互不依赖，改一个不影响其他脚本被测行为；
  - cc/trirv_cc.c 与 trirv_type.c 是 unity 单 TU（cc/trirv_cc.c:23-24），
    按源码文件名细分会漏检 → 禁止；
  - 共享基础设施 tests/_*.py、run_all_tests.py 影响所有套件 → 禁止收窄。

门禁接线在 .githooks/pre-commit：调用本脚本的 classify() 决定 exec 哪条 ci_local 分支。
--red 对判据做变异，验证每条规则都能抓回退（不是恒真假绿）。
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOOK = os.path.join(ROOT, ".githooks", "pre-commit")

# 共享基础设施：改这些影响所有套件，绝不收窄
SHARED_NAMES = {"run_all_tests.py"}


def classify(changed):
    """changed: 变更文件路径列表（相对仓库根）。返回 (action, detail)。

    action ∈ {"skip", "only_one_test", "fallback"}
      skip          — 纯文档，pre-commit 原样跳过
      only_one_test — 安全收窄，detail = 唯一测试脚本路径
      fallback      — 走原三档，由 hook 自行判代码/工具/文档
    """
    files = [p for p in changed if p]
    if not files:
        return ("skip", "无变更")

    # 纯文档（与原 hook 同口径）
    if all(p.startswith("docs/") or p.endswith(".md") or p.startswith(".workbuddy/")
           for p in files):
        return ("skip", "纯文档")

    # 唯一可收窄情形：全部是 tests/ 下的同一个非共享 .py 文件
    tests = [p for p in files if p.startswith("tests/") and p.endswith(".py")]
    if len(tests) != len(files):
        return ("fallback", "含非 tests 脚本变更")
    for p in tests:
        base = os.path.basename(p)
        shared = base.startswith("_") or base in SHARED_NAMES
        if shared or "/" in p[len("tests/"):]:  # tests/ 下的子目录（matrix/corpus）视为共享面
            return ("fallback", "含共享测试基础设施 %s" % p)
    if len(set(tests)) != 1:
        return ("fallback", "多脚本变更不收窄")
    return ("only_one_test", tests[0])


def suite_name(script_path):
    """从 tests/xxx.py 提取 run_all_tests.py 注册用的脚本名。"""
    return os.path.basename(script_path)


# ---------------- 门禁本体 ----------------

def audit_text(text):
    """源码判据：hook 必须接线 classify、且保留 fallback 不收窄。"""
    checks = []

    def emit(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    emit("1 hook 调用 trirv_gate_impact.classify",
         "trirv_gate_impact" in text and "classify" in text)
    emit("2 hook 保留代码面 fast 回退分支",
         "ci_local.sh" in text and "--fast" in text)
    emit("3 hook 保留纯文档跳过分支",
         "纯文档" in text)
    return checks


def run_checks():
    acc = []

    def emit(name, ok, detail=""):
        acc.append((name, bool(ok), detail))

    # --- 安全收窄正例 ---
    emit("S1 单测试脚本 → only_one_test",
         classify(["tests/trirv_cc_float_arith.py"]) ==
         ("only_one_test", "tests/trirv_cc_float_arith.py"))
    emit("S2 单脚本含路径前缀仍能提取脚本名",
         suite_name("tests/trirv_cc_float_arith.py") == "trirv_cc_float_arith.py")

    # --- 必须回退的反例（假绿防线）---
    emit("F1 源码改动 → fallback（unity 单 TU 不可按模块细分）",
         classify(["cc/trirv_type.c"])[0] == "fallback")
    emit("F2 trirv_cc.c 改动 → fallback",
         classify(["cc/trirv_cc.c"])[0] == "fallback")
    emit("F3 混合（脚本+源码）→ fallback",
         classify(["tests/trirv_cc_float_arith.py", "vm/trirv_vm.c"])[0] == "fallback")
    emit("F4 共享基础设施 _bootstrap.py → fallback",
         classify(["tests/_bootstrap.py"])[0] == "fallback")
    emit("F5 run_all_tests.py → fallback",
         classify(["tests/run_all_tests.py"])[0] == "fallback")
    emit("F6 子目录 matrix/corpus → fallback",
         classify(["tests/matrix/string_init.c"])[0] == "fallback")
    emit("F7 多脚本变更 → fallback",
         classify(["tests/trirv_cc_float_arith.py", "tests/trirv_cc_float_parse.py"])[0]
         == "fallback")
    emit("F8 工具面 → fallback",
         classify(["tools/ci_local.sh"])[0] == "fallback")
    emit("F9 空变更 → skip", classify([])[0] == "skip")
    emit("F10 纯文档 → skip", classify(["docs/ADR-58.md"])[0] == "skip")

    # --- hook 接线判据 ---
    hook = open(HOOK, encoding="utf-8", errors="replace").read() if os.path.exists(HOOK) else ""
    for name, ok, detail in audit_text(hook):
        emit(name, ok, detail)

    return acc


# ---------------- 变异自证 ----------------

def mutation_selfcheck():
    """每条变异必须让至少一个判据转红，且基线未变异时全绿（非恒红）。"""
    baseline = run_checks()
    base_ok = all(ok for _, ok, _ in baseline)

    hook_text = open(HOOK, encoding="utf-8", errors="replace").read() if os.path.exists(HOOK) else ""
    mutants = [
        ("删 hook 接线", hook_text.replace("trirv_gate_impact", "trirv_gate_gone"),
         "1 hook 调用"),
        ("删 fast 回退分支", hook_text.replace("--fast", "--fst"),
         "2 hook 保留"),
    ]
    results = []
    for tag, mutated, want in mutants:
        checks = audit_text(mutated)
        caught = any((not ok) and want in name for name, ok, _ in checks)
        results.append((tag, caught))

    # 判据函数的变异：把共享基础设施当普通脚本放行
    def classify_bad(changed):
        files = [p for p in changed if p]
        tests = [p for p in files if p.startswith("tests/") and p.endswith(".py")]
        if len(tests) == 1:
            return ("only_one_test", tests[0])
        return ("fallback", "")
    verdicts = [
        ("F4 若误放行共享", classify_bad(["tests/_bootstrap.py"])[0] == "only_one_test"),
        ("F5 若误放行 runner", classify_bad(["tests/run_all_tests.py"])[0] == "only_one_test"),
    ]
    for tag, caught in verdicts:
        results.append((tag, caught))
    return base_ok, results


def main():
    if "--classify" in sys.argv:
        # hook 调用模式：stdin 逐行读变更文件，输出两行 action / detail。
        files = [line.strip() for line in sys.stdin if line.strip()]
        action, detail = classify(files)
        sys.stdout.write("%s\n%s\n" % (action, detail))
        return 0
    red = "--red" in sys.argv
    if red:
        base_ok, muts = mutation_selfcheck()
        ok = base_ok and all(c for _, c in muts)
        print("红自证：基线全绿=%s；变异命中 %d/%d" %
              (base_ok, sum(1 for _, c in muts if c), len(muts)))
        for tag, caught in muts:
            print("  %-28s %s" % (tag, "抓到" if caught else "未命中"))
        print("RESULT %s %d/%d" % ("PASS" if ok else "FAIL",
                                   sum(1 for _, c in muts if c), len(muts)))
        return 0 if ok else 1

    acc = run_checks()
    passed = sum(1 for _, ok, _ in acc if ok)
    for name, ok, detail in acc:
        print("%-4s %-52s %s" % ("PASS" if ok else "FAIL", name, detail))
    print("RESULT %d/%d" % (passed, len(acc)))
    return 0 if passed == len(acc) else 1


if __name__ == "__main__":
    sys.exit(main())
