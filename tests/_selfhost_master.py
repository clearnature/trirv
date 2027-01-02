#!/usr/bin/env python3
"""W5.3/S2.1：重套件共享自编译 master（一次 stage1/stage2 + 宿侧 telemetry）。

L3 / selfhost_heap / w41_streaming_memory 共用同一份内容寻址结果：
  - host build_host_cc 构建未插桩 stage1（参照固定点）与 libs；
  - scratch stage 源码只插入 3 条无分配相位哨兵 brk(-1/-2/-3)（不写仓库源码），
    宿主 VM 用 TRV_VM_TELEMETRY 环境变量 out-of-band 记录 brk 相位/峰值/终值；
  - 一次 VM 自编译 `cc/cc.c` → out.trv，校验 out == stage1 逐字节、telemetry 自洽。
变体：lazy（默认；W5.1 默认按需 lex）与 eager（TRV_W41_EAGER=1 时保留 W4.1 原锚定）。
缓存：tmp/selfhost_master/<key>/result.json，flock 串行，进程可并行复用。
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

import _bootstrap
import _build_cache as _bc

ROOT = _bootstrap._R
SRC = os.path.join("cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBS = (("libc", "cc/libc.c", []),
        ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
STEPS = os.environ.get("TRV_L3_STAGE2_STEPS", "90000000000")   # D-20：D-19c 实测 76,028,393,314 步，主默认 90e9（余量 15.52%）
DECL = "int brk(int addr);\n"
MAIN_OPEN = "int main(int argc,char**argv){\n"
PARSE_END_MARK = "    /* 能力闸门：未实现特性直接拒绝，交由统一后端回退到 Python 参考实现。\n"
LOWER_MARK = "    for(int i=0;i<SYM.NGLOB;i++) SYM.GLOBS[i].init=NULL;\n"
END_MARK = "        int rc=write_trv2(argv[2],prog,n);\n"
EAGER_ANCHOR = "        LEX.IPOS=0;\n"
EAGER_INJECT = "        lex_more(-1);   /* W4.1 eager opt-in 探针（TRV_W41_EAGER=1） */\n"
TELE_MARKS = (
    ("parsed", PARSE_END_MARK, "before", "    brk(-1);\n"),
    ("lowered", LOWER_MARK, "after", "    brk(-2);\n"),
    ("compiled", END_MARK, "after", "        brk(-3);\n"),
)
INSTRUMENT_VERSION = "s21-master-v1"
MASTER_ROOT = os.path.join(ROOT, "tmp", "selfhost_master")


def run(cmd, env=None, timeout=1800):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def rel(p):
    return os.path.relpath(p, ROOT)


def sha_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def variant_from_env(environ=None):
    env = os.environ if environ is None else environ
    return "eager" if env.get("TRV_W41_EAGER") == "1" else "lazy"


def instrument_source(text, tree_root, variant):
    """在 scratch 源文本上插 3 个无分配相位哨兵（+ eager opt-in）；锚点必须各恰好一次。"""
    for mark in (MAIN_OPEN, PARSE_END_MARK, LOWER_MARK, END_MARK):
        n = text.count(mark)
        if n != 1:
            raise RuntimeError("master 插桩锚点命中 %d 次：%r" % (n, mark.strip()[:48]))
    if DECL in text:
        raise RuntimeError("master 插桩：源码已有 brk 声明")
    if text.count(EAGER_ANCHOR) != 1:
        raise RuntimeError("master eager 锚点不唯一（%d）" % text.count(EAGER_ANCHOR))
    for _name, _mark, _where, ins in TELE_MARKS:
        if ins in text:
            raise RuntimeError("master 插桩：源码已有哨兵 %r" % ins.strip())
    s = text.replace(MAIN_OPEN, DECL + MAIN_OPEN, 1)
    for _name, mark, where, ins in TELE_MARKS:
        if where == "before":
            s = s.replace(mark, ins + mark, 1)
        else:
            s = s.replace(mark, mark + ins, 1)
    if variant == "eager":
        s = s.replace(EAGER_ANCHOR, EAGER_ANCHOR + EAGER_INJECT, 1)
    elif variant != "lazy":
        raise RuntimeError("未知 master variant: %s" % variant)
    return s


def instrument_owner(entry, variant="lazy"):
    """SPLIT-CC：定位包含全部 master 插桩锚点的 unity 模块并返回 (owner_path, 插桩后文本)。
    5-4 后 main/锚点在 cc/driver/cc_driver.c，不再是 cc.c 本体；只在该模块上插桩。"""
    deps = [p for p in _bc.unity_deps(entry) if os.path.normpath(p) != os.path.normpath(entry)]
    for p in [entry] + deps:
        try:
            text = open(p, encoding="utf-8").read()
        except OSError:
            continue
        if all(m in text for m in (MAIN_OPEN, PARSE_END_MARK, LOWER_MARK, END_MARK, EAGER_ANCHOR)):
            return p, instrument_source(text, None, variant)
    raise RuntimeError("找不到含 master 插桩锚点的 unity 模块：%s" % entry)


def _copy_deps(entry, srcdir):
    deps = _bc.unity_deps(entry)
    for p in deps:
        if os.path.normpath(p) == os.path.normpath(entry):
            continue
        r = _bc.dep_relpath(p, entry)
        dst = os.path.join(srcdir, r)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(p, dst)


def _vm_heap_base():
    s = open(os.path.join(ROOT, "vm", "c", "vm.c"), encoding="utf-8", errors="replace").read()
    m = re.search(r"v->heap_base=([^;]+);", s)
    if not m:
        raise RuntimeError("vm.c 找不到 heap_base 初始化")
    expr = re.sub(r"(?<=\d)[uUlL]+\b", "", m.group(1))
    if not re.fullmatch(r"[0-9\s()<<-]+", expr):
        raise RuntimeError("不可解析 heap_base: %r" % expr)
    return eval(expr, {"__builtins__": {}})  # noqa: S307 字符集已限定


def telemetry_problems(tele, heap_base=None):
    """校验 master telemetry 字段与单调/峰值关系；返回问题列表（空=通过）。"""
    bad = []
    for k in ("base", "peak", "final", "parsed", "lowered", "compiled"):
        if not isinstance((tele or {}).get(k), int):
            bad.append("缺/坏字段 %s" % k)
    if bad:
        return bad
    base, peak = tele["base"], tele["peak"]
    parsed, lowered, compiled = tele["parsed"], tele["lowered"], tele["compiled"]
    fin = tele["final"]
    if heap_base is not None and base != heap_base:
        bad.append("base %d != heap_base %d" % (base, heap_base))
    if not (base <= parsed <= lowered <= compiled <= fin <= peak):
        bad.append("非单调或越峰: %r" % tele)
    if "halted" in tele and tele["halted"] != 1:
        bad.append("halted=%r" % (tele["halted"],))
    if "exit" in tele and tele["exit"] != 0:
        bad.append("exit=%r" % (tele["exit"],))
    return bad


def result_problems(m):
    """校验 master 结果的关键不变量（固定点/输出字节/telemetry）；空=通过。"""
    bad = []
    if not isinstance(m, dict):
        return ["结果不是 dict"]
    if not m.get("fixed"):
        bad.append("固定点未成立")
    if not m.get("output_sha256") or m.get("output_sha256") != m.get("stage1_sha256"):
        bad.append("stage2 sha != stage1 sha")
    if not m.get("output_size"):
        bad.append("输出为空")
    bad += telemetry_problems(m.get("telemetry") or {})
    return bad


def instrument_problems(src_text, variant="lazy"):
    """检查 src_text 的 master 插桩锚点/哨兵（不跑 VM）；返回问题列表。"""
    try:
        text = instrument_source(src_text, None, variant)
    except Exception as ex:
        return [str(ex)]
    bad = []
    for _name, mark, where, ins in TELE_MARKS:
        tok = ins.strip()
        if text.count(ins) != 1:
            bad.append("marker %s 命中 %d" % (tok, text.count(ins)))
        i, j = text.find(ins), text.find(mark)
        if i < 0 or j < 0 or (where == "before" and not i < j) or (where == "after" and not i > j):
            bad.append("marker %s 位置错（%s %s）" % (tok, where, mark.strip()[:24]))
    if text.count(DECL) != 1:
        bad.append("brk 声明命中 %d" % text.count(DECL))
    if variant == "eager":
        if text.count(EAGER_INJECT) != 1:
            bad.append("eager 注入命中 %d" % text.count(EAGER_INJECT))
    elif text.count(EAGER_INJECT) != 0:
        bad.append("lazy 不应含 eager 注入")
    return bad


def vm_heap_base():
    return _vm_heap_base()


def _key_rel(p):
    r = os.path.relpath(p, ROOT)
    return r if not r.startswith(os.pardir + os.sep) else p


def key_of(tree, variant):
    tree = os.path.realpath(tree or ROOT)
    entry = os.path.join(tree, SRC)
    if not os.path.isfile(entry):
        raise RuntimeError("源码树无 cc/cc.c：%s" % tree)
    h = hashlib.sha256()
    h.update(INSTRUMENT_VERSION.encode())
    h.update(variant.encode())
    h.update(STEPS.encode())
    h.update(_key_rel(entry).encode())
    for p in sorted(_bc.unity_deps(entry)):
        h.update(_key_rel(p).encode() + b"\0")
        h.update(open(p, "rb").read())
    for _n, src, extra in LIBS:
        h.update(src.encode())
        h.update(repr(extra).encode())
        h.update(open(os.path.join(ROOT, src), "rb").read())
    cc = _bc.build_host_cc()
    h.update(open(cc, "rb").read())
    h.update(open(VM, "rb").read())
    return h.hexdigest()[:24]


def _cache_valid(res, key, variant):
    if not isinstance(res, dict) or res.get("key") != key or res.get("variant") != variant:
        return False
    if result_problems(res):
        return False
    for k in ("host_cc", "stage1", "stage_instr", "stage2"):
        if not res.get(k) or not os.path.isfile(res[k]):
            return False
    for p in res.get("libs") or []:
        if not os.path.isfile(p):
            return False
    try:
        return (sha_file(res["stage1"]) == res["stage1_sha256"]
                and sha_file(res["stage2"]) == res["output_sha256"]
                and os.path.getsize(res["stage2"]) == res["output_size"])
    except OSError:
        return False


def get_master(variant="lazy", src_root=None):
    """返回共享 master 结果 dict；不存在则在 flock 下构建并运行一次。"""
    if variant not in ("lazy", "eager"):
        raise RuntimeError("未知 master variant: %s" % variant)
    tree = os.path.realpath(src_root) if src_root else ROOT
    entry = os.path.join(tree, SRC)
    if not os.path.isfile(entry):
        raise RuntimeError("源码树无 cc/cc.c：%s" % tree)
    key = key_of(tree, variant)
    d = os.path.join(MASTER_ROOT, key)
    os.makedirs(d, exist_ok=True)
    res_path = os.path.join(d, "result.json")
    lock_path = os.path.join(d, "lock")
    with open(lock_path, "w") as lf:
        _bc._lock(lf)
        if os.path.exists(res_path):
            try:
                res = json.load(open(res_path, encoding="utf-8"))
            except Exception:
                res = None
            if _cache_valid(res, key, variant):
                return res
            try:
                os.remove(res_path)
            except OSError:
                pass
        t0 = time.time()
        for stale in ("stage1.trv", "stage_instr.trv", "out.trv", "tele.json"):
            sp = os.path.join(d, stale)
            if os.path.exists(sp):
                os.remove(sp)
        cc = _bc.build_host_cc()
        libs = []
        for name, src, extra in LIBS:
            out = os.path.join(d, name + ".trvo")
            r = run([cc, src, rel(out)] + extra, timeout=300)
            if r.returncode != 0 or not os.path.exists(out):
                raise RuntimeError("master lib %s 构建失败: %s" % (name, r.stderr[-200:]))
            libs.append(out)
        lib_args = [x for p in libs for x in ("-l", rel(p))]
        stage1 = os.path.join(d, "stage1.trv")
        r = run([cc, rel(entry), rel(stage1), "-I", "cpp/c/port",
                 "-I", rel(os.path.dirname(entry))] + lib_args, timeout=300)
        if r.returncode != 0 or not os.path.exists(stage1):
            raise RuntimeError("master stage1 构建失败: %s" % r.stderr[-200:])
        src_text = open(entry, encoding="utf-8").read()
        owner, owner_instr = instrument_owner(entry, variant)
        srcdir = os.path.join(d, "src")
        shutil.rmtree(srcdir, ignore_errors=True)
        os.makedirs(srcdir)
        _copy_deps(entry, srcdir)
        src_path = os.path.join(srcdir, "cc.c")
        open(src_path, "w", encoding="utf-8").write(src_text)
        if os.path.normpath(owner) == os.path.normpath(entry):
            open(src_path, "w", encoding="utf-8").write(owner_instr)
        else:
            rel_owner = _bc.dep_relpath(owner, entry)
            dst = os.path.join(srcdir, rel_owner)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            open(dst, "w", encoding="utf-8").write(owner_instr)
        stage_instr = os.path.join(d, "stage_instr.trv")
        r = run([cc, rel(src_path), rel(stage_instr), "-I", "cpp/c/port",
             "-I", rel(srcdir)] + lib_args, timeout=300)
        if r.returncode != 0 or not os.path.exists(stage_instr):
            raise RuntimeError("master stage_instr 构建失败: %s" % r.stderr[-200:])
        out = os.path.join(d, "out.trv")
        tele_path = os.path.join(d, "tele.json")
        for p in (out, tele_path):
            if os.path.exists(p):
                os.remove(p)
        env = dict(os.environ)
        env["TRV_VM_TELEMETRY"] = rel(tele_path)
        cmd = ([VM, "-m", str(STEPS), rel(stage_instr), "--", rel(entry), rel(out),
                "-I", "cpp/c/port", "-I", rel(os.path.dirname(entry))] + lib_args)
        tv0 = time.time()
        # 100e9 步预算下 stage2 需约 2000s；与 selfhost_l3 的 STAGE2_TIMEOUT 对齐，可由环境变量覆盖。
        rv = run(cmd, env=env, timeout=int(os.environ.get("TRV_L3_STAGE2_TIMEOUT", "1800")))
        wall = round(time.time() - tv0, 2)
        if rv.returncode != 0 or "halted=1" not in (rv.stderr or "") or not os.path.exists(out):
            raise RuntimeError("master VM 运行失败 rc=%s: %s" % (rv.returncode, (rv.stderr or "")[-240:]))
        if not os.path.exists(tele_path):
            raise RuntimeError("master 未产出 telemetry（VM 是否缺 TRV_VM_TELEMETRY 支持？）")
        raw = {}
        for line in open(tele_path, encoding="utf-8"):
            p = line.split()
            if len(p) == 2:
                raw[p[0]] = int(p[1])
        for need in ("base", "peak", "final", "steps", "halted", "exit", "phase1", "phase2", "phase3"):
            if need not in raw:
                raise RuntimeError("master telemetry 缺 %s: %r" % (need, raw))
        tele = {
            "base": raw["base"], "peak": raw["peak"], "final": raw["final"],
            "parsed": raw["phase1"], "lowered": raw["phase2"], "compiled": raw["phase3"],
            "vm_steps": raw["steps"], "halted": raw["halted"], "exit": raw["exit"],
        }
        probs = telemetry_problems(tele, _vm_heap_base())
        if probs:
            raise RuntimeError("master telemetry 非法: %s" % "; ".join(probs))
        s1 = open(stage1, "rb").read()
        s2 = open(out, "rb").read()
        if s1 != s2:
            raise RuntimeError("master 固定点失败：out != stage1 (%d vs %d B)" % (len(s2), len(s1)))
        if s2[:4] != b"TRV2":
            raise RuntimeError("master 输出不是 TRV2")
        res = {
            "key": key, "variant": variant, "tree": rel(tree), "entry": rel(entry),
            "host_cc": cc, "libs": libs, "stage1": stage1, "stage2": out,
            "stage_instr": stage_instr,
            "stage1_sha256": hashlib.sha256(s1).hexdigest(),
            "output_sha256": hashlib.sha256(s2).hexdigest(),
            "output_size": len(s2), "fixed": True,
            "steps": int(rv.stderr.split("步数=")[1].split()[0]) if "步数=" in (rv.stderr or "") else raw["steps"],
            "telemetry": tele,
            "walls": round(time.time() - t0, 2), "vm_wall": wall,
        }
        probs = result_problems(res)
        if probs:
            raise RuntimeError("master 结果非法: %s" % "; ".join(probs))
        tmp = res_path + ".tmp.%d" % os.getpid()
        open(tmp, "w", encoding="utf-8").write(json.dumps(res, indent=1, ensure_ascii=False) + "\n")
        os.replace(tmp, res_path)
        return res
