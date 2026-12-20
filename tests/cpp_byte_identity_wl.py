#!/usr/bin/env python3
"""X1 字节恒等破口白名单的消费测试（契约：docs/arch/byte-identity-contract.md）。

白名单只收「两轨都对但字节不同」的形态。本测试让它可审计：
  - 格式：受限 YAML 子集（无 PyYAML 依赖）+ 必填字段 + diff_kind 只准三选一；
  - 逐条复核：两轨最终 .trv 必须不同（相同 = 条目已回到逐字节恒等 → XPASS，必须撤销），
    两轨 VM exit 必须都等于 expect_exit（「两轨都对」的那一半证据）；
  - 白名单为空 = 契约是无例外的逐字节恒等（如实报，不造条目）。
用法：python3 tests/cpp_byte_identity_wl.py [--red]
  --red：往白名单里塞一条「其实两轨恒等」的假条目，测试必须判 XPASS（证明消费测试不是空转）。
"""
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc

ROOT = _bootstrap._R
WL = os.path.join(ROOT, "tests", "golden", "byte-identity-whitelist.yaml")
KINDS = ("临时量链长度", "发射序", "地址布局")
FIELDS = ("id", "shape", "diff_kind", "reason", "evidence", "registered_by", "date", "expect_exit", "probe")


def parse_wl(path):
    """受限 YAML 子集 → (version, [entry dict])。遇到不认识的行硬报错（不静默跳过）。"""
    ver, entries, cur = None, [], None
    for n, raw in enumerate(open(path, encoding="utf-8"), 1):
        line = raw.rstrip("\n")
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        m = re.match(r"^(\w+):\s*(.*?)\s*$", line)
        if m and not line.startswith((" ", "-")):
            if m.group(1) == "version":
                ver = m.group(2)
            elif m.group(1) != "entries" or m.group(2) != "[]":
                raise ValueError("第 %d 行：顶层只认 version / entries: []（条目用 '- key: value' 起头）" % n)
            cur = None
            continue
        m = re.match(r"^-\s+(\w+):\s*(.*?)\s*$", line)
        if m:
            cur = {}
            entries.append(cur)
            cur[m.group(1)] = m.group(2)
            continue
        m = re.match(r"^\s+(\w+):\s*(.*?)\s*$", line)
        if m and cur is not None:
            if m.group(1) in cur:
                raise ValueError("第 %d 行：字段 %s 重复" % (n, m.group(1)))
            cur[m.group(1)] = m.group(2)
            continue
        raise ValueError("第 %d 行：不认识的白名单行：%r" % (n, line[:60]))
    if ver is None:
        raise ValueError("缺 version")
    return ver, entries


def run(cmd, env=None):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace",
                          timeout=180, env=env)


def vm_exit(trv):
    v = run([os.path.join(ROOT, "vm", "bin", "trirv_vm"), os.path.relpath(trv, ROOT)])
    m = re.search(r"exit=(\d+)", v.stderr)
    return int(m.group(1)) & 0xFF if m else None


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:240]) if not cond else ""))

    ver, entries = parse_wl(WL)
    check("白名单格式：受限 YAML 子集可解析，version=%s" % ver, ver == "1", "version=%r" % ver)
    if "--red" in sys.argv:
        # 变异：一条「其实两轨恒等」的假条目——消费测试必须判 XPASS
        entries.append(dict(id="BI-RED", shape="两轨恒等的形态冒充破口", diff_kind="发射序",
                            reason="变异自证", evidence="--red", registered_by="selftest", date="2026-12-20",
                            expect_exit="3", probe="int main() { return 3; }\\n"))
    xpass = 0
    if not entries:
        check("白名单为空：契约 = 无例外的逐字节恒等（如实报，不造条目）", True)
    else:
        tricpp = build_cport()
        cc = build_host_cc()
        d = _bootstrap.run_dir()
        os.makedirs(d, exist_ok=True)
        env0 = dict(os.environ)
        env0.pop("TRV_CPP_IR", None)
        env1 = dict(os.environ, TRV_CPP_IR="1")
        for k, e in enumerate(entries):
            missing = [f for f in FIELDS if not e.get(f)]
            check("条目 %s：必填字段齐全" % e.get("id", "#%d" % k), not missing, "缺 %s" % missing)
            if missing:
                continue
            check("条目 %s：diff_kind 三选一" % e["id"], e["diff_kind"] in KINDS, e["diff_kind"])
            stem = os.path.join(d, "wl%d" % k)
            src, c0, h1, t0, t1 = stem + ".cpp", stem + "_0.c", stem + "_1.hir", stem + "_0.trv", stem + "_1.trv"
            open(src, "w").write(e["probe"].replace("\\n", "\n") + "\n")
            for p in (c0, h1, t0, t1):
                if os.path.exists(p):
                    os.remove(p)
            r0 = run([tricpp, os.path.relpath(src, ROOT), os.path.relpath(c0, ROOT)], env=env0)
            r1 = run([tricpp, os.path.relpath(src, ROOT), os.path.relpath(h1, ROOT)], env=env1)
            ok = r0.returncode == 0 and r1.returncode == 0 and os.path.exists(c0) and os.path.exists(h1)
            check("条目 %s：两轨都能编到 .trv" % e["id"], ok,
                  "mode0 rc=%r %s | mode1 rc=%r %s" % (r0.returncode, (r0.stderr or "")[-80:],
                                                      r1.returncode, (r1.stderr or "")[-80:]))
            if not ok:
                continue
            rc0 = run([cc, "-I", "cpp/c/port", os.path.relpath(c0, ROOT), os.path.relpath(t0, ROOT)])
            rc1 = run([cc, "--hir", os.path.relpath(h1, ROOT), os.path.relpath(t1, ROOT)])
            check("条目 %s：trirv_cc 两轨编译成功" % e["id"],
                  rc0.returncode == 0 and rc1.returncode == 0 and os.path.exists(t0) and os.path.exists(t1),
                  (rc0.stderr or rc1.stderr or "")[-120:])
            if not (os.path.exists(t0) and os.path.exists(t1)):
                continue
            same = open(t0, "rb").read() == open(t1, "rb").read()
            if same:
                xpass += 1
            check("条目 %s：两轨仍是字节差（相同 = XPASS，撤销条目）" % e["id"], not same,
                  "XPASS：该形态已逐字节恒等，白名单条目失效，请从白名单删除")
            e0, e1 = vm_exit(t0), vm_exit(t1)
            want = int(e["expect_exit"]) & 0xFF
            check("条目 %s：两轨 VM exit 都 == 手算期望 %d（「两轨都对」的证据）" % (e["id"], want),
                  e0 == want and e1 == want, "mode0=%r mode1=%r" % (e0, e1))
    passed = sum(rows)
    print("byte-identity whitelist: RESULT PASS %d / FAIL %d（条目 %d，XPASS %d）"
          % (passed, len(rows) - passed, len(entries), xpass))
    if "--red" in sys.argv:
        # 变异模式：那条假条目必须被判 XPASS（至少一条 FAIL 才说明消费测试真的在查）
        return 0 if xpass >= 1 else 1
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
