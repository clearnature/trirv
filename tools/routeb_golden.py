#!/usr/bin/env python3
"""路线 B Golden 基线（ADR-44 决策 2；蓝图 §4.2 M0、§4.1 L2）。

冻结 130 条 .cpp 语料（cpp/tests/*.cpp）的产物：
  - 正例：tricpp（cpp/c）降级 C 文本的 SHA256、trirv_cc 编译后 VM 运行退出码；
  - 反例：tricpp 的拒绝退出码与诊断类别（[SemaError] E0 这一类里的错误类 + 类别码）。
它是只读回归基线：M4（cpp/c 接统一 Type*）与 M5（拆 cfront）的退出闸门要求降级 C 文本
100% 字节恒等、反例诊断码一致。改基线只能重新 freeze，并在提交说明里写明原因。

用法：
  python3 tools/routeb_golden.py freeze [--at 449962d] [--out tests/golden/routeb-<短哈希>.json]
      在 --at 指定提交的 git worktree 里，用该提交自己的 tricpp / trirv_cc / VM 生成。
  python3 tools/routeb_golden.py verify [--golden tests/golden/routeb-449962d.json]
      在当前树上重新生成并逐条比对（门禁 tests/routeb_golden.py 调用）。

管线与路径约定：tricpp <cpp> <out.c> → trirv_cc -I cpp/c/port <out.c> <out.trv>（缺 malloc/free
等符号时再链 libc.trvo）→ C VM + PyVM 取退出码。所有文件走树内相对路径、cwd=树根；
降级 C 文本不嵌路径（实测），冻结树与当前树口径一致。
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import subprocess
import sys

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)                      # trirv_isa / trirv_float（vm/trirv_vm 的依赖）
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "vm"))

DEFAULT_AT = "449962d"
DEFAULT_GOLDEN = os.path.join("tests", "golden", "routeb-449962d.json")
WORK = os.path.join("tmp", "routeb_golden")          # 树内相对路径
CORPUS = os.path.join("cpp", "tests")
CODE_RE = re.compile(r"^\[([A-Za-z]+Error)\]\s*([A-Z]+\d*)\s*:\s*(.*)$")
EXPECTED = {"positive": 77, "negative": 53}


def _run(cmd, cwd, timeout=300, env=None):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def _git(args, cwd=ROOT):
    r = subprocess.run(["git"] + args, cwd=cwd, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        raise SystemExit("git %s 失败: %s" % (" ".join(args), (r.stderr or r.stdout).strip()[-300:]))
    return r.stdout.strip()


def _cvm_exit(stderr):
    return int(stderr.split("exit=")[-1].split()[0]) if "exit=" in stderr else None


def _pyvm_exit(trv_abs):
    import _trvio
    import vm as vm
    with open(trv_abs, "rb") as fp:
        prog, mem, _ = _trvio.load_bytes(fp.read())
    return vm.VM(prog, mem_init=mem).run(max_steps=300000).exit_code


def build_toolchain(tree, out_dir, hostcc, vmcc="clang"):
    """从 tree 的源码构建 tricpp / trirv_cc / VM（冻结用：必须是该提交自己的工具链）。"""
    os.makedirs(out_dir, exist_ok=True)
    cdir = os.path.join(tree, "cpp", "c")
    tc = {"tricpp": os.path.join(out_dir, "tricpp"), "cc": os.path.join(out_dir, "trirv_cc"),
          "vm": os.path.join(out_dir, "trirv_vm")}
    srcs = sorted(os.path.join(cdir, f) for f in os.listdir(cdir) if f.endswith(".c"))
    for name, cmd in (
            ("tricpp", [hostcc, "-std=gnu11", "-O2", "-I", cdir, "-o", tc["tricpp"]] + srcs),
            ("trirv_cc", [hostcc, "-std=gnu11", "-O2", "-o", tc["cc"], os.path.join(tree, "cc", "cc.c")]),
            ("trirv_vm", [vmcc, "-O2", "-I", tree, "-o", tc["vm"],
                          os.path.join(tree, "vm", "vm.c"), "-lm"])):
        r = _run(cmd, tree)
        if r.returncode != 0:
            raise SystemExit("构建 %s 失败: %s" % (name, r.stderr[-400:]))
    return tc


def _negative(rc, stderr, stdout):
    text = (stderr + "\n" + stdout).strip()
    first = text.splitlines()[0].strip() if text else ""
    m = CODE_RE.match(first)
    e = {"kind": "negative", "rc": rc, "message": first[:200], "error": "", "code": ""}
    if m:
        e["error"], e["code"] = m.group(1), m.group(2)
    return e


def collect(tree, tc):
    """在 tree 上逐条生成记录（tree = 仓库根或 worktree 根；tc 的三项是可执行文件绝对路径）。"""
    os.makedirs(os.path.join(tree, WORK), exist_ok=True)
    libc = os.path.join(WORK, "libc.trvo")
    r = _run([tc["cc"], "cc/libc.c", libc], tree)
    if r.returncode != 0:
        raise SystemExit("guest libc 构建失败: %s" % r.stderr[-300:])
    actual = {}
    names = sorted(n for n in os.listdir(os.path.join(tree, CORPUS)) if n.endswith(".cpp"))
    for name in names:
        tag = name[:-4]
        c_rel, trv_rel = os.path.join(WORK, tag + ".c"), os.path.join(WORK, tag + ".trv")
        r = _run([tc["tricpp"], os.path.join(CORPUS, name), c_rel], tree, env=dict(os.environ, TRV_CPP_IR="0"))
        if r.returncode != 0:
            actual[name] = _negative(r.returncode, r.stderr, r.stdout)
            continue
        with open(os.path.join(tree, c_rel), "rb") as fp:
            entry = {"kind": "positive", "lowered_sha256": hashlib.sha256(fp.read()).hexdigest()}
        c = None
        for with_libc in (False, True):
            c = _run([tc["cc"], "-I", "cpp/c/port", c_rel, trv_rel] + (["-l", libc] if with_libc else []), tree)
            if c.returncode == 0:
                break
        if c.returncode != 0:                      # 降级 C 编不过：如实记下，比对时按差异报出
            entry.update({"kind": "cc-reject", "cc_rc": c.returncode, "cc_err": c.stderr.strip()[-300:]})
            actual[name] = entry
            continue
        entry["libc"] = with_libc
        entry["exit"] = _cvm_exit(_run([tc["vm"], trv_rel], tree).stderr)
        entry["pyvm_exit"] = _pyvm_exit(os.path.join(tree, trv_rel))
        actual[name] = entry
    return actual


def _issue(name, field, want, got, level):
    return {"name": name, "field": field, "golden": want, "actual": got, "level": level}


def compare(golden, actual):
    """逐条比对。problem = 必须拦截的差异；note = 只报告（文案漂移、是否链 libc、未冻结的新增语料）。"""
    issues = []
    for name in sorted(golden):
        g, a = golden[name], actual.get(name)
        if a is None:
            issues.append(_issue(name, "missing", g.get("kind"), None, "problem"))
            continue
        if g.get("kind") != a.get("kind"):
            issues.append(_issue(name, "kind", g.get("kind"), a.get("kind"), "problem"))
            continue
        if g["kind"] == "positive":
            for f in ("lowered_sha256", "exit"):
                if g.get(f) != a.get(f):
                    issues.append(_issue(name, f, g.get(f), a.get(f), "problem"))
            if a.get("pyvm_exit") != a.get("exit"):
                issues.append(_issue(name, "pyvm_exit", a.get("exit"), a.get("pyvm_exit"), "problem"))
            if g.get("libc") != a.get("libc"):
                issues.append(_issue(name, "libc", g.get("libc"), a.get("libc"), "note"))
        else:
            for f in ("rc", "error", "code"):
                if g.get(f) != a.get(f):
                    issues.append(_issue(name, f, g.get(f), a.get(f), "problem"))
            if g.get("message") != a.get("message"):
                issues.append(_issue(name, "message", g.get("message"), a.get("message"), "note"))
    for name in sorted(set(actual) - set(golden)):
        issues.append(_issue(name, "new", None, actual[name].get("kind"), "note"))
    return issues


def load_golden(path=DEFAULT_GOLDEN):
    with open(os.path.join(ROOT, path), encoding="utf-8") as fp:
        return json.load(fp)


def golden_counts(doc):
    c = {"positive": 0, "negative": 0}
    for e in doc["entries"].values():
        if e["kind"] in c:
            c[e["kind"]] += 1
    return c


def freeze(at, out_path):
    import _build_cache
    wt = os.path.join(ROOT, "tmp", "routeb_golden_wt")
    if os.path.exists(wt):
        _git(["worktree", "remove", "--force", wt])
    _git(["worktree", "add", "--detach", wt, at])
    try:
        full = _git(["rev-parse", "HEAD"], wt)
        tc = build_toolchain(wt, os.path.join(wt, "tmp", "routeb_golden_bin"), _build_cache.HOSTCC)
        entries = collect(wt, tc)
    finally:
        _git(["worktree", "remove", "--force", wt])
    doc = {
        "schema": 1,
        "frozen_at": full,
        "frozen_on": datetime.date.today().isoformat(),
        "producer": "tools/routeb_golden.py freeze",
        "corpus": "cpp/tests/*.cpp（相对树根路径；降级 C 不嵌路径）",
        "pipeline": "tricpp(cpp/c) → 降级 C → trirv_cc(cc/cc.c, -I cpp/c/port, 缺符号时链 libc.trvo)"
                    " → C VM + PyVM 退出码；反例记 tricpp 的拒绝退出码与诊断类别",
        "counts": {"positive": sum(1 for e in entries.values() if e["kind"] == "positive"),
                   "negative": sum(1 for e in entries.values() if e["kind"] == "negative")},
        "entries": entries,
    }
    out_abs = os.path.join(ROOT, out_path)
    os.makedirs(os.path.dirname(out_abs), exist_ok=True)
    with open(out_abs, "w", encoding="utf-8") as fp:
        json.dump(doc, fp, indent=1, sort_keys=True, ensure_ascii=False)
        fp.write("\n")
    print("Golden 已冻结 @%s → %s：%s" % (full[:7], out_path, doc["counts"]))
    odd = [n for n, e in entries.items() if e["kind"] not in ("positive", "negative")]
    if odd:
        print("注意：以下语料既非正例也非反例（降级 C 编不过）：%s" % odd)
    return doc


def verify(golden_path=DEFAULT_GOLDEN):
    """在当前树上重新生成并比对。返回 (golden_doc, actual, issues)。"""
    import _build_cache
    doc = load_golden(golden_path)
    tc = {"tricpp": _build_cache.build_cport(), "cc": _build_cache.build_host_cc(),
          "vm": os.path.join(ROOT, "vm", "bin", "trirv_vm")}
    if not os.path.exists(tc["vm"]):
        tc["vm"] = build_toolchain(ROOT, os.path.join(ROOT, "tmp", "routeb_golden_bin"),
                                   _build_cache.HOSTCC)["vm"]
    actual = collect(ROOT, tc)
    return doc, actual, compare(doc["entries"], actual)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("freeze")
    f.add_argument("--at", default=DEFAULT_AT)
    f.add_argument("--out", default=DEFAULT_GOLDEN)
    v = sub.add_parser("verify")
    v.add_argument("--golden", default=DEFAULT_GOLDEN)
    args = ap.parse_args()
    if args.cmd == "freeze":
        freeze(args.at, args.out)
        return 0
    doc, actual, issues = verify(args.golden)
    probs = [i for i in issues if i["level"] == "problem"]
    notes = [i for i in issues if i["level"] == "note"]
    print("Golden @%s：%d 条；当前树 %d 条" % (doc["frozen_at"][:7], len(doc["entries"]), len(actual)))
    for i in probs[:40]:
        print("PROBLEM %s %s: golden=%r actual=%r" % (i["name"], i["field"], i["golden"], i["actual"]))
    for i in notes[:20]:
        print("note    %s %s: golden=%r actual=%r" % (i["name"], i["field"], i["golden"], i["actual"]))
    print("Golden 校验：%d problem / %d note" % (len(probs), len(notes)))
    return 0 if not probs else 1


if __name__ == "__main__":
    sys.exit(main())
