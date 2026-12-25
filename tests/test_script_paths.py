#!/usr/bin/env python3
"""测试脚本路径纪律（用户 2026-12-21 补充约束二）：仓库内的脚本不往仓库外写文件。

背景：2026-12-21 做堆台阶的变体二分时，selfhost_heap.py 按入口所在目录算依赖的相对路径，变体树比 cc/ 深，
<stdckdint.h> 转发头的落位路径带出 ../，在仓库之外建了目录（已清理）。同一次盘点（AST；受控 .py 路径 359 个，
含 6 个根目录符号链接，真身 353 个）：64 个脚本建临时文件、219 处调用、187 处不带 dir=，全落系统临时目录。

验证什么（判据 → 实现点）：
  A 运行期钉：import _bootstrap（或经 _build_cache）的进程，tempfile 的临时目录与子进程环境里的 TMPDIR 都在
    仓库 tmp/ 下；子进程继承；不带 dir= 的 mkdtemp 落在仓库内。        → tests/_bootstrap.py
  B 静态判据（AST；范围 = 仓库全部受控 .py，third_party 除外，根目录符号链接按真身去重）：
    B1 凡创建临时文件 / 目录或取 tempfile 默认临时目录的模块必须已钉。登记的例外只有 cc/cc_backend.py
       （Python 参考后端：**自钉**——import 时把 tempfile.tempdir 与 TMPDIR 钉到仓库 tmp/sys_tmp，用户 2026-12-21 裁决；
       静态判据认不出自钉写法，登记为例外 + 由 A5 子进程实测钉的位置）。
    B2 不出现系统临时目录字面量（/tmp、/var/tmp、/private/tmp、/private/var/folders）与 os.path.expanduser。
       登记的「针」例外只有 selfhost_std_lock L9 白名单里的两条——它们是被检索的字符串，不是路径。
    两张登记表都对数据校验：条目必须仍然命中，否则本套件红（只减不增）。
  C 落位不逃逸（写守卫下：sys.addaudithook 在动作发生之前拦下允许范围之外的任何写——拦下即什么都没建）：
    C0 守卫自证：旧式落位（相对入口目录、带 ../）在仓库之外的写在 mkdir 之前被拦下；
    C1 unity_deps：变体树自带 cpp/c/port_host/stdckdint.h 时转发头取树里的，没有才退回仓库的；主树闭包不变；
    C2 selfhost_heap.stage_sources：落位路径不带 ../、全在 scratch 里；
    C3 hir_fallback_survey.stage：变体根只放改过的文件也不逃逸；
    C4 heap_phase_probe.stage_deps：入口目录的 unity 依赖平铺抄入，不漏不逃。
  D 钩子：.githooks/pre-push 写全量日志前先建 tmp/（隔离 worktree 里 tmp/ 是 gitignore 的，可能不存在）。

用法：python3 tests/test_script_paths.py [--red]
--red = 变异自证（十二注入）：每个变异都必须被对应判据抓到（抓不到即本套件红）。
"""
import argparse
import ast
import os
import re
import shutil
import subprocess
import sys
import time

import _bootstrap

ROOT = _bootstrap._R
TESTS = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(ROOT, "tools")
WORK = _bootstrap.project_tmp("test_script_paths")
DECOY = os.path.join(WORK, "decoy")
TMP_ENV = "TMPDIR" if os.name == "posix" else "TMP"
# 取 tempfile 默认临时目录的表达式。写成 getattr：selfhost_std_lock 的 L9 是文本棘轮，认的是「tempfile 点
# gettempdir 再跟左括号」这个写法——本套件只是去核对它，不该让 L9 为自己加白名单。
GETTEMPDIR = "getattr(tempfile, 'gettempdir')()"
MARK = "test_script_paths 变体标记"

import _build_cache as bc  # noqa: E402
import selfhost_heap as sh  # noqa: E402
sys.path.append(TOOLS)
import heap_phase_probe as hp  # noqa: E402
import hir_fallback_survey as sv  # noqa: E402

# ---------------------------------------------------------------- 登记表（对数据校验，只减不增）
CREATORS = {"mkdtemp", "mkstemp", "mktemp", "NamedTemporaryFile", "TemporaryDirectory",
            "SpooledTemporaryFile", "TemporaryFile"}
PIN_MODULES = {"_bootstrap", "_build_cache"}
OUTSIDE = re.compile(r"^/(private/)?(var/)?tmp(/|$)|^/private/var/folders")
PIN_EXEMPT = {
    "cc/cc_backend.py": "Python 参考后端：自钉——运行期把 tempfile.tempdir 与 TMPDIR 钉到仓库 tmp/sys_tmp（用户 2026-12-21 裁决）；静态判据认不出自钉写法，登记为例外并由 A5 子进程实测",
}
# 登记针：selfhost_std_lock L9 白名单里被检索的两个串——是数据、不是路径。拆开拼：本文件里若直接写出以 /tmp
# 开头的字面量，B2 会扫到自己。
NEEDLE_ALLOW = {("tests/selfhost_std_lock.py", "/" + "tmp/" + n) for n in ("map.dump", "labs.dump")}

ok = bad = 0
QUIET = False


def check(tag, cond, detail=""):
    if QUIET:                      # 变异自证期间只取真假：不计入读数、不打印
        return bool(cond)
    global ok, bad
    if cond:
        ok += 1
        if not QUIET:
            print("PASS %s" % tag)
    else:
        bad += 1
        if not QUIET:
            print("FAIL %s%s" % (tag, (": " + str(detail)[-600:]) if detail != "" else ""))
    return bool(cond)


# ---------------------------------------------------------------- B. 静态判据
def scan_text(text, path):
    """一个脚本的静态事实：临时文件调用 (行号, 名字)、是否已钉、系统临时目录字面量 (行号, 值)、expanduser 行号。
    语法错记成一条 expanduser 违例（受控脚本必须能解析）。"""
    try:
        tree = ast.parse(text, filename=path)
    except SyntaxError as e:
        return dict(uses=[], pinned=True, outside=[], expand=["语法错 %s" % e.msg])
    uses, outside, expand, pinned = [], [], [], False
    for n in ast.walk(tree):
        if isinstance(n, ast.Import):
            pinned = pinned or any(a.name in PIN_MODULES for a in n.names)
        elif isinstance(n, ast.ImportFrom):
            pinned = pinned or n.module in PIN_MODULES
            if n.module == "tempfile":
                uses += [(n.lineno, a.name) for a in n.names if a.name in CREATORS]
        elif isinstance(n, ast.Call):
            f = n.func
            name = f.id if isinstance(f, ast.Name) else (f.attr if isinstance(f, ast.Attribute) else None)
            if name in CREATORS or name == "gettempdir":
                uses.append((n.lineno, name))
            if name == "expanduser":
                expand.append("第 %d 行" % n.lineno)
        elif isinstance(n, ast.Constant) and isinstance(n.value, str) and OUTSIDE.match(n.value):
            outside.append((n.lineno, n.value))
    return dict(uses=uses, pinned=pinned, outside=outside, expand=expand)


def violations(rel, fact, needles):
    """B1/B2 对一个脚本的违例。needles = 本次扫描已见到的登记针（供 B2 例外与「针必须仍命中」判定）。"""
    out = []
    if fact["uses"] and not fact["pinned"] and rel not in PIN_EXEMPT:
        out.append("B1 %s:%d 建临时文件却未钉（缺 import _bootstrap / _build_cache）：%s"
                   % (rel, fact["uses"][0][0], fact["uses"][0][1]))
    if rel in PIN_EXEMPT and not fact["uses"]:
        out.append("B1 %s 登记为例外、却已没有临时文件调用——请删除条目" % rel)
    for ln, val in fact["outside"]:
        if (rel, val) in NEEDLE_ALLOW:
            needles.add((rel, val))
        else:
            out.append("B2 %s:%d 系统临时目录字面量 %r" % (rel, ln, val))
    for where in fact["expand"]:
        out.append("B2 %s %s os.path.expanduser（路径不接受家目录展开；受控脚本必须能解析）" % (rel, where))
    return out


def tracked_scripts():
    """仓库全部受控 .py（third_party 子模块除外；根目录符号链接按真身去重）。git 不可用时退回目录遍历。"""
    r = subprocess.run(["git", "ls-files", "-z", "--", "*.py"], cwd=ROOT, capture_output=True)
    if r.returncode == 0:
        names = [x.decode("utf-8", "surrogateescape") for x in r.stdout.split(b"\0") if x]
    else:
        names = []
        for dp, dns, fns in os.walk(ROOT):
            dns[:] = [d for d in dns if d not in (".git", "tmp", "third_party", "__pycache__")]
            names += [os.path.relpath(os.path.join(dp, f), ROOT) for f in fns if f.endswith(".py")]
    out, seen = [], set()
    for n in sorted(names):
        if n.startswith("third_party/"):
            continue
        rp = os.path.realpath(os.path.join(ROOT, n))
        if rp in seen or not os.path.isfile(rp):
            continue
        seen.add(rp)
        out.append(os.path.relpath(rp, ROOT).replace(os.sep, "/"))
    return out


def check_static(tag, rel, text, needles):
    """对一份脚本文本跑 B1/B2；返回是否无违例。"""
    v = violations(rel, scan_text(text, rel), needles)
    return check(tag, not v, " | ".join(v[:8]))


def needles_stale(needles):
    """登记针里本次扫描没见到的（白名单那一条已被删——登记表陈了）。"""
    return sorted(NEEDLE_ALLOW - needles)


def run_static():
    files = tracked_scripts()
    bads, needles, users, calls = [], set(), 0, 0
    for rel in files:
        with open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace") as fp:
            fact = scan_text(fp.read(), rel)
        users += bool(fact["uses"])
        calls += len(fact["uses"])
        bads += violations(rel, fact, needles)
    check("B1/B2 受控脚本 %d 个：建临时文件的 %d 个 / %d 处调用全部已钉，无系统临时目录字面量、无 expanduser"
          % (len(files), users, calls), not bads, " | ".join(bads[:12]))
    stale = needles_stale(needles)
    check("B2 登记针 %d 条全部仍然命中（selfhost_std_lock L9 白名单的被检索串）" % len(NEEDLE_ALLOW),
          not stale, stale)


# ---------------------------------------------------------------- A. 运行期钉
def decoy_env():
    """子进程环境：临时目录环境变量指向仓库内的一个诱饵目录——没钉住的进程会报出诱饵（不会去碰系统临时目录）。"""
    env = dict(os.environ)
    for k in ("TMPDIR", "TMP", "TEMP"):
        env[k] = DECOY
    return env


def child(code):
    r = subprocess.run([sys.executable, "-c", code], cwd=TESTS, capture_output=True, text=True,
                       env=decoy_env(), timeout=300)
    return r.returncode, (r.stdout or "").split("\n"), (r.stderr or "")[-300:]


def check_pinned(tag, import_line):
    """import_line 之后取 tempfile 的默认临时目录与环境变量：两者都必须恰是 SYS_TMP（不是诱饵、不是系统临时目录）。"""
    want = getattr(_bootstrap, "SYS_TMP", None)
    if want is None:
        return check(tag, False, "_bootstrap 没有 SYS_TMP（临时目录未钉）")
    rc, out, err = child("%s\nimport os, tempfile\nprint(%s)\nprint(os.environ.get(%r) or '')\n"
                         % (import_line, GETTEMPDIR, TMP_ENV))
    got = [os.path.realpath(x) for x in out[:2]] if rc == 0 and len(out) >= 2 else []
    good = rc == 0 and got == [os.path.realpath(want)] * 2
    return check(tag, good, (rc, out[:2], err) if not good else "")


def run_runtime():
    os.makedirs(DECOY, exist_ok=True)
    check_pinned("A1 import _bootstrap 后 tempfile 与 %s 都钉在仓库 tmp/（环境里的诱饵不作数）" % TMP_ENV,
                 "import _bootstrap")
    check_pinned("A2 只 import _build_cache（不直接 import _bootstrap）同样已钉", "import _build_cache")
    want = getattr(_bootstrap, "SYS_TMP", None)
    rc, out, err = child("import os, subprocess, sys\nimport _bootstrap\n"
                         "p = subprocess.run([sys.executable, '-c', %r], capture_output=True, text=True)\n"
                         "print(os.path.realpath(p.stdout.strip()))\n" % ("import tempfile\nprint(%s)\n" % GETTEMPDIR))
    inside = rc == 0 and len(out) >= 1 and out[0] == os.path.realpath(want or "")
    check("A3 子进程继承：%s 传下去，孙进程的 tempfile 也落在仓库内" % TMP_ENV, inside,
          (rc, out[:1], err) if not inside else "")
    rc, out, err = child("import shutil, tempfile\nimport _bootstrap\n"
                         "d = tempfile.mkdtemp(prefix='tsp_')\nprint(d)\nshutil.rmtree(d)\n")
    made = os.path.realpath(out[0]) if rc == 0 and len(out) >= 1 else ""
    good = (bool(made) and want is not None and os.path.dirname(made) == os.path.realpath(want)
            and made.startswith(os.path.realpath(ROOT) + os.sep) and not os.path.exists(made))
    check("A4 不带 dir= 的 mkdtemp 落在仓库的 sys_tmp 里（不是诱饵、且已清掉）", good,
          (rc, out[:1], err) if not good else made)
    rc, out, err = child("import os, sys\nsys.path.insert(0, %r)\nimport cc_backend, tempfile\nprint(%s)\n"
                         % (os.path.join(ROOT, "cc"), GETTEMPDIR))
    got = os.path.realpath(out[0]) if rc == 0 and len(out) >= 1 and out[0].strip() else ""
    ok5 = bool(got) and want is not None and got == os.path.realpath(want)
    check("A5 cc/cc_backend.py 单独 import 也自钉：tempfile 默认目录落在仓库 sys_tmp（诱饵不作数）", ok5,
          (rc, out[:1], err) if not ok5 else got)
    # A6：tmp/sys_tmp 自动清理（run_all_tests.sweep_sys_tmp，用户 2026-12-21 裁决）只删超龄条目、留新鲜条目
    import run_all_tests as _rat
    d = os.path.join(ROOT, "tmp", "sys_tmp_sweeptest_%d" % os.getpid())
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    now = time.time()
    old, new = os.path.join(d, "old.txt"), os.path.join(d, "new.txt")
    with open(old, "w") as fh:
        fh.write("old")
    with open(new, "w") as fh:
        fh.write("new")
    os.utime(old, (now - 90000, now - 90000))
    rm, fr, left = _rat.sweep_sys_tmp(d, 86400, now=now)
    ok6 = rm == 1 and left == 1 and fr == 3 and not os.path.exists(old) and os.path.exists(new)
    check("A6 tmp/sys_tmp 自动清理（sweep_sys_tmp）：只删超 24h 的条目、留新鲜条目", ok6, (rm, fr, left))
    shutil.rmtree(d, ignore_errors=True)


# ---------------------------------------------------------------- C. 写守卫
class Escape(RuntimeError):
    """写守卫拦下了一次允许范围之外的写（在动作发生之前）。"""


class Guard:
    """允许范围之外的写在发生之前抛 Escape。审计钩子只能加不能删，所以守卫对象常驻、靠 enabled 开关生效。"""
    WRITE_FLAGS = os.O_WRONLY | os.O_RDWR | os.O_APPEND | os.O_CREAT | os.O_TRUNC
    ONE = ("os.mkdir", "os.remove", "os.rmdir", "os.chmod", "os.chown", "os.utime", "os.truncate",
           "shutil.rmtree", "tempfile.mkdtemp", "tempfile.mkstemp")

    def __init__(self, allowed):
        self.allowed = os.path.realpath(allowed)
        self.enabled = False
        self.trips = []
        sys.addaudithook(self._hook)

    def _outside(self, p):
        if isinstance(p, bytes):
            p = os.fsdecode(p)
        if not isinstance(p, str) or p == "":
            return None
        if not os.path.isabs(p):
            p = os.path.join(os.getcwd(), p)
        rp = os.path.realpath(p)
        return None if rp == self.allowed or rp.startswith(self.allowed + os.sep) else rp

    def _hook(self, event, args):
        if not self.enabled:
            return
        outs = []
        if event == "open":
            path, mode, flags = args
            writing = ((mode is not None and any(c in mode for c in "wax+"))
                       or (mode is None and bool(flags & self.WRITE_FLAGS)))
            if writing:
                outs.append(self._outside(path))
        elif event in self.ONE:
            outs.append(self._outside(args[0]))
        elif event in ("os.rename", "os.link", "os.symlink"):
            outs += [self._outside(args[0]), self._outside(args[1])]
        elif event in ("shutil.copyfile", "shutil.copytree"):
            outs.append(self._outside(args[1]))
        hit = [x for x in outs if x]
        if hit:
            self.trips.append((event, hit[0]))
            raise Escape("%s → %s（允许范围 %s）" % (event, hit[0], self.allowed))

    def __enter__(self):
        self.enabled = True
        return self

    def __exit__(self, *exc):
        self.enabled = False
        return False


GUARD = Guard(ROOT)


def old_style_stage(entry, deps, srcdir):
    """修前的落位写法（2026-12-21 之前的 selfhost_heap.py）：相对入口所在目录，不处理 ../。"""
    for p in deps:
        rel = os.path.relpath(p, os.path.dirname(entry))
        dst = os.path.join(srcdir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(p, dst)


def make_variant(name, with_port):
    """变体源码树：抄真实的 cc/ unity 文件（cc.c 与它引号 include 的 .c/.h）；with_port 时再抄两个 stdckdint.h，
    并在转发头末尾加一行标记——用来认出「抄进来的是变体自己那一份」。返回变体入口路径。"""
    root = os.path.join(WORK, name)
    entry0 = os.path.join(ROOT, "cc", "cc.c")
    os.makedirs(os.path.join(root, "cc"))
    for p in bc.unity_deps(entry0):
        rel = os.path.relpath(p, os.path.dirname(entry0))
        if not rel.startswith(os.pardir + os.sep):
            dst = os.path.join(root, "cc", rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(p, dst)
    if with_port:
        for rel in ("cpp/c/port_host/stdckdint.h", "cpp/c/port/stdckdint.h"):
            dst = os.path.join(root, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(os.path.join(ROOT, rel), encoding="utf-8") as fp:
                body = fp.read()
            with open(dst, "w", encoding="utf-8") as fp:
                fp.write(body + "\n/* %s */\n" % MARK)
    return os.path.join(root, "cc", "cc.c")


def tree_of(entry):
    return os.path.dirname(os.path.dirname(entry))


def headers(deps):
    return sorted(os.path.realpath(p) for p in deps if os.path.basename(p) == "stdckdint.h")


def check_unity(tag, entry, local_root):
    """C1：entry 的闭包里，转发头与实现头都取 local_root 下的（local_root=None 表示退回仓库的）；全在仓库内。"""
    if not hasattr(bc, "port_host_dir"):
        return check(tag, False, "_build_cache 没有 port_host_dir（unity_deps 未按入口源码树本地化）")
    deps = bc.unity_deps(entry)
    hs = headers(deps)
    base = local_root if local_root is not None else ROOT
    want = sorted(os.path.realpath(os.path.join(base, rel)) for rel in
                  ("cpp/c/port_host/stdckdint.h", "cpp/c/port/stdckdint.h"))
    got = [os.path.realpath(p) for p in deps]
    good = (hs == want and os.path.realpath(entry) in got
            and os.path.realpath(os.path.join(os.path.dirname(entry), "arena.c")) in got
            and all(p.startswith(os.path.realpath(ROOT) + os.sep) for p in got))
    return check(tag, good, "" if good else (hs, want))


def check_stage(tag, entry, srcdir):
    """C2：stage_sources 落位——相对路径不带 ../、每个副本都在 srcdir 里、转发头与实现头都在表里。"""
    if not hasattr(sh, "stage_sources"):
        return check(tag, False, "selfhost_heap 没有 stage_sources（落位逻辑还在 main() 里，无法单独验证）")
    shutil.rmtree(srcdir, ignore_errors=True)
    try:
        with GUARD:
            rels = sh.stage_sources(entry, srcdir)
    except Escape as e:
        return check(tag, False, "写守卫拦下：%s" % e)
    top = os.path.realpath(srcdir) + os.sep
    bad = [r for r in rels if r.split("/")[0] == ".."
           or not os.path.realpath(os.path.join(srcdir, r)).startswith(top)
           or not os.path.isfile(os.path.join(srcdir, r))]
    need = {"arena.c", "arena.h", "type.c", "type.h",
            "cpp/c/port_host/stdckdint.h", "cpp/c/port/stdckdint.h"}
    good = not bad and need <= set(rels)
    return check(tag, good, "" if good else (bad, sorted(rels)))


def check_survey(tag, src_root, marker):
    """C3：hir_fallback_survey.stage——副本根在仓库内、包含目录就是副本里的；marker=True 时抄进来的转发头带变体标记。"""
    try:
        with GUARD:
            dst_root, incs, _key = sv.stage(src_root)
    except Escape as e:
        return check(tag, False, "写守卫拦下：%s" % e)
    fwd = os.path.join(dst_root, "cpp", "c", "port_host", "stdckdint.h")
    has = os.path.isfile(fwd) and MARK in open(fwd, encoding="utf-8").read()
    good = (os.path.realpath(dst_root).startswith(os.path.realpath(ROOT) + os.sep)
            and os.path.realpath(incs[0]) == os.path.realpath(os.path.dirname(fwd))
            and os.path.isfile(fwd) and has == marker)
    return check(tag, good, "" if good else (dst_root, incs, has))


def check_phase(tag, entry, out_dir):
    """C4：heap_phase_probe.stage_deps——unity 依赖按相对路径落位（保留 cc/lex、cc/cg 子目录），不漏不逃。"""
    if not hasattr(hp, "stage_deps"):
        return check(tag, False, "heap_phase_probe 没有 stage_deps（落位逻辑还在 main() 里，无法单独验证）")
    shutil.rmtree(out_dir, ignore_errors=True)
    os.makedirs(out_dir)
    try:
        with GUARD:
            names = hp.stage_deps(entry, out_dir)
    except Escape as e:
        return check(tag, False, "写守卫拦下：%s" % e)
    want = sorted(bc.dep_relpath(p, entry) for p in bc.unity_deps(entry)
                  if os.path.normpath(p) != os.path.normpath(entry))
    good = sorted(names) == want and all(
        os.path.isfile(os.path.join(out_dir, n)) and not n.startswith("../") and not os.path.isabs(n)
        for n in want)
    return check(tag, good, "" if good else (sorted(names), want))


def build_fixtures():
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(WORK)
    return make_variant("v_full", True), make_variant("nest/a/vtree", False)


def run_staging():
    v_full, v_bare = build_fixtures()
    srcdir = os.path.join(WORK, "src")
    keep_scratch = sv.SCRATCH
    sv.SCRATCH = os.path.join(WORK, "survey")        # 副本落在本套件的草稿里，不污染探针工具自己的 scratch

    # C0 守卫自证：嵌在 tmp/ 下三层的变体树（只有 cc/）+ 修前的落位写法 → 转发头的目的地在仓库之外，必须被拦下
    GUARD.trips = []
    tripped, where = False, ""
    try:
        with GUARD:
            old_style_stage(v_bare, bc.unity_deps(v_bare), srcdir)
    except Escape as e:
        tripped = not os.path.realpath(GUARD.trips[-1][1]).startswith(os.path.realpath(ROOT) + os.sep)
        where = str(e)
    check("C0 写守卫自证：旧式落位（相对入口目录、带 ../）在仓库之外的写被拦下", tripped,
          "" if tripped else "没有拦下")
    if tripped:
        print("  · 拦在：%s" % where[-170:])

    try:
        check_unity("C1 变体树自带转发头：unity_deps 取树里的 cpp/c/port{,_host}/stdckdint.h", v_full, tree_of(v_full))
        check_unity("C1 变体树只有 cc/：转发头退回仓库的那一份", v_bare, None)
        same = [os.path.normpath(p) for p in bc.unity_deps(os.path.join(ROOT, "cc", "cc.c"))] == \
            [os.path.normpath(p) for p in bc.CCDEPS]
        check("C1 主树闭包不变（unity_deps(cc/cc.c) 与 _build_cache.CCDEPS 逐项相同）", same)

        check_stage("C2 selfhost_heap.stage_sources：自带转发头的变体，落位不带 ../、全在 scratch 里", v_full, srcdir)
        check_stage("C2 selfhost_heap.stage_sources：只有 cc/ 的嵌套变体，转发头按仓库根的相对路径落位", v_bare, srcdir)

        check_survey("C3 hir_fallback_survey.stage：只有 cc/ 的嵌套变体，退回仓库的转发头、不逃逸",
                     tree_of(v_bare), False)
        check_survey("C3 hir_fallback_survey.stage：自带转发头的变体，抄进来的是变体自己那一份",
                     tree_of(v_full), True)

        check_phase("C4 heap_phase_probe.stage_deps：unity 依赖按相对路径落位（保留子目录），不漏不逃",
                    v_bare, os.path.join(WORK, "ph"))
    finally:
        sv.SCRATCH = keep_scratch


# ---------------------------------------------------------------- D. 钩子
def hook_tmp_gap(text):
    """(LOG= 行, 首个把输出重定向进 "$LOG" 的行, 其间 mkdir -p …tmp 的行)——0 基行号，找不到为 None。"""
    L = text.split("\n")
    log_i = next((i for i, x in enumerate(L) if re.match(r"\s*LOG=", x)), None)
    red_i = next((i for i, x in enumerate(L) if re.search(r'>\s*"\$LOG"', x)), None)
    mk_i = None
    if log_i is not None and red_i is not None:
        mk_i = next((i for i in range(log_i + 1, red_i) if re.match(r"\s*mkdir\s+-p\b.*\btmp", L[i])), None)
    return log_i, red_i, mk_i


def hook_ok(text):
    return None not in hook_tmp_gap(text)


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as fp:
        return fp.read()


def run_hook():
    gap = hook_tmp_gap(read(".githooks/pre-push"))
    check("D pre-push 钩子：写全量日志（$LOG）之前先 mkdir -p tmp", None not in gap, gap)


# ---------------------------------------------------------------- --red：变异自证
def run_red():
    global QUIET
    caught = total = 0

    def mutant(tag, fn):
        """fn() 返回 True 表示对应判据在变异下仍然 PASS——变异没被抓到。"""
        nonlocal caught, total
        global QUIET
        total += 1
        QUIET = True                      # 变异造成的红是预期，不打进本套件的 PASS / FAIL 读数
        try:
            survived = fn()
        finally:
            QUIET = False
        if survived:
            print("FAIL 变异 %s 没被抓到" % tag)
        else:
            caught += 1
            print("PASS 变异 %s 被抓到" % tag)

    needle = set()
    pin_src = "import tempfile\ndef f():\n    return tempfile.mkdtemp()\n"
    lit_src = "x = " + repr("/" + "tmp/escape.c") + "\nimport _bootstrap\n"
    exp_src = "import os\nimport _bootstrap\np = os.path.expanduser('~')\n"
    other_src = "x = " + repr("/" + "tmp/map.dump") + "\nimport _bootstrap\n"
    mutant("R1 建临时文件却未钉的模块", lambda: check_static("R1", "synthetic/unpinned.py", pin_src, needle))
    mutant("R2 系统临时目录字面量", lambda: check_static("R2", "synthetic/literal.py", lit_src, needle))
    mutant("R3 expanduser", lambda: check_static("R3", "synthetic/home.py", exp_src, needle))
    mutant("R4 登记针换个文件就不算例外", lambda: check_static("R4", "synthetic/other.py", other_src, needle))
    fake = dict(uses=[], pinned=True, outside=[], expand=[])
    PIN_EXEMPT["synthetic/stale.py"] = "变异：已没有临时文件调用的陈条目"
    stale_hit = [v for v in violations("synthetic/stale.py", fake, needle) if "请删除条目" in v]
    del PIN_EXEMPT["synthetic/stale.py"]
    check("R5 登记例外 cc/cc_backend.py 确实仍有临时文件调用（条目不是陈的）",
          scan_text(read("cc/cc_backend.py"), "cc/cc_backend.py")["uses"] != [])
    mutant("R6 登记为例外、却已没有临时文件调用的陈条目", lambda: not stale_hit)
    mutant("R7 没钉住的进程（不 import _bootstrap）报出的是诱饵目录", lambda: check_pinned("R7", "pass"))
    hook = read(".githooks/pre-push").split("\n")
    _a, _b, c = hook_tmp_gap("\n".join(hook))
    nomk = [x for i, x in enumerate(hook) if i != c] if c is not None else hook
    mutant("R8 钩子里删掉 mkdir -p tmp", lambda: hook_ok("\n".join(nomk)))

    v_full, v_bare = build_fixtures()
    srcdir = os.path.join(WORK, "src")
    if hasattr(bc, "port_host_dir"):
        keep = bc.port_host_dir
        bc.port_host_dir = lambda entry: bc.PORT_HOST_DIR                  # 转发头一律取仓库的（不本地化）
        try:
            mutant("R9 unity_deps 不认变体自带的转发头",
                   lambda: check_unity("R9", v_full, tree_of(v_full)))
        finally:
            bc.port_host_dir = keep
    if hasattr(bc, "dep_relpath") and hasattr(sh, "stage_sources"):
        keep = bc.dep_relpath
        bc.dep_relpath = lambda p, entry: os.path.relpath(p, os.path.dirname(entry)).replace(os.sep, "/")   # 修前写法
        try:
            mutant("R10 落位回到修前写法（相对入口目录、带 ../）", lambda: check_stage("R10", v_bare, srcdir))
        finally:
            bc.dep_relpath = keep
    if hasattr(hp, "stage_deps"):
        keep = hp.stage_deps

        def old_phase(entry, out_dir):                    # 修前写法：只抄「相对仓库根以 cc/ 开头」的依赖
            names = []
            for p in bc.unity_deps(entry):
                if os.path.relpath(p, ROOT).startswith("cc/"):
                    shutil.copyfile(p, os.path.join(out_dir, os.path.basename(p)))
                    names.append(os.path.basename(p))
            return sorted(names)
        hp.stage_deps = old_phase
        try:
            mutant("R11 phase 探针只抄仓库 cc/ 前缀的依赖（变体树在 tmp/ 下时漏抄）",
                   lambda: check_phase("R11", v_bare, os.path.join(WORK, "ph")))
        finally:
            hp.stage_deps = keep
    # R12：守卫的允许范围收窄到 scratch——落在 scratch 之外、仓库之内的写也要拦
    narrow = Guard(srcdir)
    os.makedirs(srcdir, exist_ok=True)
    tripped = False
    try:
        with narrow:
            old_style_stage(v_full, [p for p in bc.unity_deps(v_full) if os.path.basename(p) == "stdckdint.h"],
                            srcdir)
    except Escape:
        tripped = True
    mutant("R12 写落在 scratch 之外、仓库之内", lambda: not tripped)
    seen = set(x for x in NEEDLE_ALLOW if not x[1].endswith("labs.dump"))
    mutant("R13 登记针已不在 selfhost_std_lock 里（陈针）", lambda: not needles_stale(seen))
    print("变异自证：%d / %d 被抓到" % (caught, total))
    return caught == total


def main():
    ap = argparse.ArgumentParser(description="测试脚本路径纪律")
    ap.add_argument("--red", action="store_true", help="变异自证：每个变异都必须被对应判据抓到")
    a = ap.parse_args()
    os.makedirs(WORK, exist_ok=True)
    run_static()
    run_runtime()
    run_staging()
    run_hook()
    red_ok = run_red() if a.red else True
    print("测试脚本路径纪律：%d PASS / %d FAIL" % (ok, bad))
    return 0 if (bad == 0 and red_ok) else 1


if __name__ == "__main__":
    sys.exit(main())
