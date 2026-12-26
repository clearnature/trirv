#!/usr/bin/env python3
"""Linux LSan 泄漏台账审计（gate_fast 的 diffid 只测行为安全，泄漏另立台账）。

口径：
  - 用 ASan+UBSan 编译器（build_host_cc(SAN_FLAGS)）跑 diffid 同口径的输入；
  - 强制 ASAN_OPTIONS=detect_leaks=1，清空 LSAN_OPTIONS，确保泄漏检测真的开着；
  - 已知泄漏按 docs/tech-debt/lsan-leaks-ubuntu.md 的机器可读台账放行；
  - 新泄漏、签名变化、台账陈旧、UAF/越界/UB 均判红；
  - --record 打印当前观测到的台账块（用于更新台账，不直接改文件）；
  - --red 注入一条台账外泄漏，验证比较逻辑必红。

注意：本工具输出刻意不打印原始 sanitizer 诊断（run_all_tests 的 FAIL_PAT 会扫
AddressSanitizer/LeakSanitizer/runtime error:），只打印 LSAN_AUDIT 摘要。
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import glob
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _bootstrap  # noqa: E402
from _build_cache import SAN_FLAGS, build_host_cc  # noqa: E402

ROOT = _bootstrap._R
LEDGER = os.path.join(ROOT, "docs", "tech-debt", "lsan-leaks-ubuntu.md")
LEDGER_RE = re.compile(r"```lsan-ledger\n(.*?)\n```", re.S)
SUMMARY_RE = re.compile(
    r"SUMMARY: AddressSanitizer: (\d+) byte\(s\) leaked in (\d+) allocation\(s\)\.")
# 只匹配 UAF/越界/UB；泄漏报告是 "ERROR: LeakSanitizer"，不在此列。
SAN_BAD_RE = re.compile(r"ERROR: AddressSanitizer|runtime error:|UndefinedBehaviorSanitizer")

# diffid 的最终链接层只接受这 4 个输入；其余输入只跑对象层。
LINK_INPUTS = {
    "self",
    "tests/corpus/arena_unit.c",
    "tests/corpus/guest_float_consts.c",
    "tests/corpus/type_whitebox.c",
}
# diffid 基线明确拒绝 declit_whitebox.c（见 tools/diffid.py 基线史）；不纳入泄漏审计。
SKIP_INPUTS = {"tests/corpus/declit_whitebox.c"}
RUNTIME_UNITS = (
    ("libc", "cc/libc.c", []),
    ("musl", "cc/musl.c", []),
    ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]),
)


def audit_inputs():
    """与 tools/diffid.py 同口径的输入 + 一个最小 probe（复现 36B/2 alloc）。"""
    out = [("self", os.path.join(ROOT, "cc", "cc.c"), ["-I", "cpp/c/port", "-I", "cc"])]
    for pat in ("tests/corpus/*.c", "cpp/c/*.c"):
        for f in sorted(glob.glob(os.path.join(ROOT, pat))):
            name = os.path.relpath(f, ROOT)
            if name in SKIP_INPUTS:
                continue
            extra = ["-I", "cpp/c/port"]
            if "/tests/corpus/" in f:
                extra += ["-I", ".", "-I", "cc"]
            elif "/cpp/c/" in f:
                extra += ["-I", "cpp/c", "-I", "cc"]
            out.append((name, f, extra))
    probe = os.path.join(_bootstrap.scratch("lsan_audit"), "probe_min.c")
    os.makedirs(os.path.dirname(probe), exist_ok=True)
    with open(probe, "w", encoding="utf-8") as fp:
        fp.write("int main(void){return 0;}\n")
    out.append(("probe_min", probe, []))
    return out


def asan_env():
    env = dict(os.environ)
    env.pop("LSAN_OPTIONS", None)          # 不让外部 suppression 静音
    env["ASAN_OPTIONS"] = "detect_leaks=1"  # 强制打开泄漏检测
    return env


def run_one(asan_cc, src, extra, out, env):
    if os.path.exists(out):
        os.remove(out)
    r = subprocess.run([asan_cc, src, out] + extra, cwd=ROOT, capture_output=True,
                       text=True, timeout=600, env=env)
    err = r.stderr or ""
    if SAN_BAD_RE.search(err):
        return "sanitizer", None
    m = SUMMARY_RE.search(err)
    if m:
        return "leak", (int(m.group(1)), int(m.group(2)))
    if r.returncode != 0:
        return "compile", None
    return "clean", None


def build_runtime_units(host_cc, outdir):
    libs = []
    for name, path, extra in RUNTIME_UNITS:
        dst = os.path.join(outdir, name + ".trvo")
        if os.path.exists(dst):
            os.remove(dst)
        r = subprocess.run([host_cc, path, dst] + extra, cwd=ROOT, capture_output=True,
                           text=True, timeout=300)
        if r.returncode != 0 or not os.path.exists(dst):
            raise RuntimeError("runtime unit %s build failed" % name)
        libs += ["-l", dst]
    return libs


def observe():
    scratch = _bootstrap.scratch("lsan_audit")
    os.makedirs(scratch, exist_ok=True)
    asan_cc = build_host_cc(SAN_FLAGS)
    host_cc = build_host_cc()
    env = asan_env()
    obs = {}
    bad = []
    inputs = audit_inputs()

    def obj_task(item):
        i, (name, src, extra) = item
        out = os.path.join(scratch, "obj_%d.trvo" % i)
        return name, run_one(asan_cc, src, extra, out, env)

    with ThreadPoolExecutor(max_workers=8) as ex:
        obj_results = list(ex.map(obj_task, enumerate(inputs)))
    for name, (kind, val) in obj_results:
        if kind == "sanitizer":
            bad.append((name, "object", "sanitizer"))
        elif kind == "compile":
            bad.append((name, "object", "compile"))
        elif kind == "leak":
            obs[(name, "object")] = val
    libs = build_runtime_units(host_cc, scratch)
    link_inputs = [(name, src, extra) for name, src, extra in inputs if name in LINK_INPUTS]

    def link_task(item):
        i, (name, src, extra) = item
        out = os.path.join(scratch, "link_%d.trvo" % i)
        return name, run_one(asan_cc, src, extra + libs, out, env)

    with ThreadPoolExecutor(max_workers=4) as ex:
        link_results = list(ex.map(link_task, enumerate(link_inputs)))
    for name, (kind, val) in link_results:
        if kind == "sanitizer":
            bad.append((name, "link", "sanitizer"))
        elif kind == "compile":
            bad.append((name, "link", "compile"))
        elif kind == "leak":
            obs[(name, "link")] = val
    return obs, bad


def load_ledger():
    with open(LEDGER, encoding="utf-8") as fp:
        text = fp.read()
    m = LEDGER_RE.search(text)
    if not m:
        raise RuntimeError("ledger block missing: %s" % LEDGER)
    led = {}
    for line in m.group(1).splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) != 4:
            raise RuntimeError("bad ledger line: %r" % line)
        name, layer, b, a = parts
        led[(name, layer)] = (int(b), int(a))
    return led


def compare(obs, led):
    new = sorted(k for k in obs if k not in led)
    changed = sorted(k for k in obs if k in led and obs[k] != led[k])
    stale = sorted(k for k in led if k not in obs)
    return new, changed, stale


def ledger_block(obs):
    lines = ["```lsan-ledger", "# input layer bytes allocs"]
    for (name, layer), (b, a) in sorted(obs.items()):
        lines.append("%s %s %d %d" % (name, layer, b, a))
    lines.append("```")
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Linux LSan 泄漏台账审计")
    ap.add_argument("--record", action="store_true", help="打印当前观测到的台账块")
    ap.add_argument("--red", action="store_true", help="注入台账外泄漏，验证必红")
    args = ap.parse_args(argv)

    if args.red:
        obs = {("self", "object"): (351267, 16265)}
        led = {("self", "object"): (351267, 16265)}
        obs[("__red_probe__", "object")] = (1, 1)
        new, changed, stale = compare(obs, led)
        if new == [("__red_probe__", "object")] and not changed and not stale:
            print("LSAN_AUDIT --red PASS: injected new leak rejected")
            return 0
        print("LSAN_AUDIT --red FAIL: injected leak was not rejected")
        return 1

    obs, bad = observe()
    if bad:
        print("LSAN_AUDIT FAIL: sanitizer/compile errors: %s"
              % ", ".join("%s/%s/%s" % x for x in bad[:8]))
        return 1
    if args.record:
        print(ledger_block(obs))
        return 0
    try:
        led = load_ledger()
    except Exception as ex:
        print("LSAN_AUDIT FAIL: %s" % ex)
        return 1
    new, changed, stale = compare(obs, led)
    if new or changed or stale:
        print("LSAN_AUDIT FAIL: new=%d changed=%d stale=%d" % (len(new), len(changed), len(stale)))
        for k in new[:8]:
            print("  new %s/%s" % k)
        for k in changed[:8]:
            print("  changed %s/%s" % k)
        for k in stale[:8]:
            print("  stale %s/%s" % k)
        return 1
    print("LSAN_AUDIT PASS: %d known leak signatures, 0 new, 0 changed, 0 stale" % len(obs))
    return 0


if __name__ == "__main__":
    sys.exit(main())
