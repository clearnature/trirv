#!/usr/bin/env python3
"""门禁构建缓存：按源码内容哈希复用 tricpp/cport 二进制。

背景（GATE-PERF-AUDIT）：10 个 cport 套件各自 `gcc cpp/c/*.c` 构建
tricpp，串行/并行都重复同一工作。缓存键 = cpp/c 全量 .c/.h 内容 +
gcc 版本 + 额外 flags；命中直接返回路径，未命中加 flock 构建一次。

产物在仓库 tmp/build_cache/（项目规则：不放系统 /tmp）。
"""
import glob
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys

try:
    import fcntl
except ImportError:            # Windows：无 flock；并发构建靠原子 os.replace 兜底
    fcntl = None

import _bootstrap  # noqa: F401  临时目录钉在仓库 tmp/（tests/test_script_paths.py 的静态判据：建临时文件的模块必须已钉）

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")
CCSRC = os.path.join(ROOT, "cc", "cc.c")

# 仓库自带的标准头：编译器源码 #include <stdckdint.h>（cc/arena.c，ADR-45 v2 放行）。三列各有一个
# 入口指向同一份实现 cpp/c/port/stdckdint.h（三列同源）：
#   trirv_cc 自举  -I cpp/c/port        tri-tcc  -I cpp/c/port_tcc        宿主构建  -I cpp/c/port_host
# 宿主构建点（build_host_cc、L3 stage0、锁的第 1 列、Arena 单元第 1 列 …）统一引用 HOST_STDCKDINT_INC。
# 它的作用是确定性，不是补缺：没有入口时，工具链自带 <stdckdint.h> 的宿主会静默改用它（Apple clang 21 自带
# 一个走 __builtin_*_overflow 的，gnu11 档位也可用——2026-12-06 实测 -H），没有的宿主才报 file not found。
# 不能 -I cpp/c/port：那会把 guest 的 <stdio.h> <string.h> 排到 SDK 前面。
PORT_HOST_DIR = os.path.join(CSRC, "port_host")
HOST_STDCKDINT_INC = ["-I", PORT_HOST_DIR]


def source_tree(entry):
    """入口文件所在源码树的根：从入口所在目录逐级上溯到第一个带 cc/ 子目录的祖先（主树 = 仓库根；
    变体树同构——tmp/ 下只抄了 cc/ 的目录也算）。上到文件系统根都没有就当仓库根。"""
    d = os.path.dirname(os.path.abspath(entry))
    while True:
        if os.path.isdir(os.path.join(d, "cc")):
            return d
        parent = os.path.dirname(d)
        if parent == d:
            return ROOT
        d = parent


def port_host_dir(entry):
    """入口那一列的 <stdckdint.h> 转发头目录：入口的源码树里有 cpp/c/port_host/stdckdint.h 就用树里的
    （变体树本地化——不必再改本模块的 PORT_HOST_DIR），没有才退回仓库的 PORT_HOST_DIR。"""
    local = os.path.join(source_tree(entry), "cpp", "c", "port_host")
    return local if os.path.isfile(os.path.join(local, "stdckdint.h")) else PORT_HOST_DIR


def _escapes(rel):
    return rel == os.pardir or rel.startswith(os.pardir + os.sep)


def dep_relpath(p, entry):
    """依赖落位时的相对路径（正斜杠，保证不带 ../）：
    入口同目录的依赖按入口目录算（cc.c 与 arena.c 等并排，引号 include 才找得到）；其余按入口所在源码树的根算
    （转发头 → cpp/c/port_host/stdckdint.h）；树里都没有的按仓库根算。三级都带 ../ 就报错——落位路径带 ../ 会逃出
    scratch（2026-12-21 变体测量实测在仓库之外建过目录）。"""
    rel = os.path.relpath(p, os.path.dirname(entry))
    for base in (source_tree(entry), ROOT):
        if _escapes(rel):
            rel = os.path.relpath(p, base)
    if _escapes(rel):
        raise SystemExit("依赖不在任何可落位的源码树里（落位路径会带 ../）：%s" % p)
    return rel.replace(os.sep, "/")


def unity_deps(entry):
    """entry 经引号 #include 递归纳入的本地源文件 = unity 单 TU 的全部编译依赖。

    cc/cc.c 以 #include "type.c" 单 TU 编译：被包含的模块/头文件改动同样
    改变产物，只看入口文件（的 mtime 或内容）都会漏。条件编译分支里的 include 一并纳入。
    仓库自带的标准头（<stdckdint.h>：转发头目录下有同名文件的尖括号 include）同样跟进——
    转发头再经引号 include 到实现，两头都在闭包里。转发头目录取 port_host_dir(entry)：入口在变体树里、
    树里自带 cpp/c/port_host 时跟树里的那份。"""
    seen = []
    port = port_host_dir(entry)

    def visit(p):
        if p in seen:
            return
        seen.append(p)
        try:
            with open(p, encoding="utf-8", errors="replace") as fp:
                text = fp.read()
        except OSError:
            return
        incs = re.findall(r'^[ \t]*#[ \t]*include[ \t]*"([^"\n]+)"', text, re.M)
        incs += [os.path.join(port, a) for a in re.findall(r'^[ \t]*#[ \t]*include[ \t]*<([^>\n]+)>', text, re.M)
                 if os.path.isfile(os.path.join(port, a))]
        for inc in incs:
            q = os.path.normpath(inc if os.path.isabs(inc) else os.path.join(os.path.dirname(p), inc))
            if os.path.isfile(q):
                visit(q)

    visit(entry)
    return seen


CCDEPS = unity_deps(CCSRC)
CACHE = os.path.join(ROOT, "tmp", "build_cache")
EXE = ".exe" if os.name == "nt" else ""


def _host_cc():
    """宿主编译器口径：TRV_HOSTCC > CC > clang（默认）；clang 缺失时退回 gcc。

    macOS 的 gcc 是 Apple clang 别名，Linux 的 gcc 是真实 GCC；旧口径按
    ``gcc`` 优先会让同一份规则在两个平台跑出不同结果。默认统一到 clang，
    需要 GCC 审计时显式设 TRV_HOSTCC=gcc。
    """
    for var in ("TRV_HOSTCC", "CC"):
        value = os.environ.get(var, "").strip()
        if value:
            return value
    for c in ("clang", "gcc"):
        if shutil.which(c):
            return c
    return "clang"


HOSTCC = _host_cc()


def _lock(lf):
    if fcntl is not None:
        fcntl.flock(lf, fcntl.LOCK_EX)


def _toolline(cmd):
    """进程内 memoize（L1a-8 复核补丁）：HOSTCC --version 在单次进程内不变，
    cc_build_key/unified_build_key/vm_content_key 合计会查询 3–5 次；
    缓存后零重复子进程开销。跨进程仍每次实查（工具链升级即时生效）。"""
    ck = tuple(cmd)
    if ck in _TOOLLINE_MEMO:
        return _TOOLLINE_MEMO[ck]
    try:
        out = subprocess.check_output(cmd, text=True,
                                      stderr=subprocess.DEVNULL,
                                      timeout=30).splitlines()[0]
    except Exception:
        out = "?"
    _TOOLLINE_MEMO[ck] = out
    return out


_TOOLLINE_MEMO = {}


SHARED_SRCS = ["cc/type.c", "cc/type.h", "cc/arena.c",
               "cc/arena.h", "cc/hir.h", "cc/hir.c",
               "cc/lex_kernel.h", "cc/diag_kernel.h"]   # W1b：tricpp 链接共享类型层，进缓存键；RFC-M4-02 起含 hir.c（hir_conv_classify 唯一入口）；W5.3/S1.0 补共享词法/诊断头（漏进缓存键会让 lex_kernel.h 改动命中旧 tricpp）


def _key(extra):
    h = hashlib.sha256()
    files = sorted(glob.glob(os.path.join(CSRC, "**", "*.c"), recursive=True)
                   + glob.glob(os.path.join(CSRC, "**", "*.h"), recursive=True))
    for f in files:
        h.update(os.path.relpath(f, ROOT).encode())
        with open(f, "rb") as fp:
            h.update(fp.read())
    for rel in SHARED_SRCS:
        fp = os.path.join(ROOT, rel)
        if os.path.exists(fp):
            h.update(rel.encode())
            with open(fp, "rb") as fh:
                h.update(fh.read())
    h.update(HOSTCC.encode())
    h.update(_toolline([HOSTCC, "--version"]).encode())
    h.update("\0".join(extra).encode())
    return h.hexdigest()[:20]


def build_cport(extra=None, timeout=600):
    """返回内容寻址的 cport 二进制路径（W5.3/S1.6：宿主 tricpp 退为 unified 单入口驱动的薄别名）。

    独立 cpp-only tricpp 二进制退役；别名内容 = build_unified_driver 的 in-process 单入口，
    argv[0] 基名以 tricpp 开头即路由 C++ 主入口（tools/trirv_driver.c）。guest tricpp.trv 双镜像不受影响。"""
    extra = list(extra or [])
    os.makedirs(CACHE, exist_ok=True)
    unified = build_unified_driver(extra, timeout=timeout)
    key = unified_build_key(extra)
    target = os.path.join(CACHE, "tricpp-unified-" + key) + EXE
    if os.path.exists(target):
        return target
    lock = target + ".lock"
    with open(lock, "w") as lf:
        _lock(lf)
        if os.path.exists(target):
            return target
        tmp = target + f".tmp.{os.getpid()}"
        shutil.copy2(unified, tmp)
        os.replace(tmp, target)
    return target


def build_cxx_driver(extra=None, timeout=600):
    """返回内容寻址的 trirv-cxx 薄别名路径（与 build_cport 同内容，argv[0] 路由 C++ 主入口）。

    不引入第二编译器路径：复制同一 build_unified_driver 产物，仅基名改为 trirv-cxx-unified-<key>，
    tools/trirv_driver.c 按 argv[0] 前缀 trirv-cxx 与 tricpp 等价路由到 C++ 主入口。"""
    extra = list(extra or [])
    os.makedirs(CACHE, exist_ok=True)
    unified = build_unified_driver(extra, timeout=timeout)
    key = unified_build_key(extra)
    target = os.path.join(CACHE, "trirv-cxx-unified-" + key) + EXE
    if os.path.exists(target):
        return target
    lock = target + ".lock"
    with open(lock, "w") as lf:
        _lock(lf)
        if os.path.exists(target):
            return target
        tmp = target + f".tmp.{os.getpid()}"
        shutil.copy2(unified, tmp)
        os.replace(tmp, target)
    return target


def host_extra(extra=None):
    """宿主 trirv_cc 的全部额外构建选项：调用方给的 + 环境变量 TRV_CC_HOST_FLAGS 注入的。

    插桩口径（tools/coverage_gate.py 的覆盖率）靠这个变量给全量门禁里每个宿主 trirv_cc 加选项。
    键（cc_build_key）与命令（build_host_cc）都经它——设了变量两边一起变，.trvo 缓存不跨口径复用；
    不设时逐字节等于原命令。注入的选项排在 -O2 之后，-O0 才盖得过它。
    """
    return list(extra or []) + shlex.split(os.environ.get("TRV_CC_HOST_FLAGS", ""))


def cc_build_key(extra=None):
    """宿主 trirv_cc 的内容寻址键：unity 全部编译依赖的内容 + 宿主编译器 + 额外 flags。"""
    h = hashlib.sha256()
    for dep in CCDEPS:
        h.update(os.path.relpath(dep, ROOT).encode())
        with open(dep, "rb") as fp:
            h.update(fp.read())
    h.update(HOSTCC.encode())
    h.update(_toolline([HOSTCC, "--version"]).encode())
    h.update("\0".join(host_extra(extra)).encode())
    return h.hexdigest()[:20]


def compile_env_key():
    """编译期输出相关环境开关的规范键（G1-1 硬化，L1a-8，2026-12-27）。

    对账口径 = cc/ 与 cpp/c/ 内全部 getenv() 扫描，三列分类：
      ① 改变产物字节或退出码 → 入键（下表 4 项；默认值归一化：未设置 ≡ 显式关闭，
         同一键，避免无谓失效）；
      ② 已退役逃生舱 → 不入键（TRV_CPP_IR：W3.7a 退役；TRV_HIR_EXPR：W4.1d A 轨撤，
         cc/cg/be_cg_hir.c:4214「IR 路径是唯一代码生成路径」）——环境值不再改变输出；
      ③ 纯诊断面（stderr / dump 文件，不改产物不改 rc）→ 不入键：TRV_*_DEBUG、
         TRV_DUMP_*、TRV_ASM_DEBUG、TRV_HIR_EXPR_STATS、TRV_VERIFY_REPORT、
         TRV_TSRC_STAT、TRV_DIAG_COL、TRV_TOP/TRV_MEMB/TRV_CTX/TRV_TABLE_DEBUG/
         TRV_LABEL_DEBUG/TRV_DEFER_DEBUG/TRV_UNRESOLVED/TRV_TOK_SELFTEST/
         TRV_TYPE_ASSERT/TRV_VERIFY_L3/TRV_TRV2_DEBUG。
    此前本函数退化为常量：TRV_PEEP（driver:584 先于 trvo 导出改写 CG 记录，直接改
    .trvo 字节）等开关不进 <out>.key，切开关后命中旧产物 = 假绿通道（G1-1）。
    改键会使既有 <out>.key 失效一次，ensure_trvo 首用即重编——预期行为，非回归。"""
    h = hashlib.sha256()
    for name, eff in _ENV_EFFECTIVE:
        h.update(name.encode())
        h.update(b"=")
        h.update(eff(os.environ.get(name)).encode())
        h.update(b"\n")
    return h.hexdigest()[:16]


# ① 白名单：(名字, 生效值判据)。判据把「未设置」与「显式关闭/非触发值」归一到同一键。
_ENV_EFFECTIVE = (
    # driver:584 —— 任何非空值启用 peephole()；调用点先于 trvo 导出，直接改 .trvo 字节。
    ("TRV_PEEP", lambda v: "1" if v else ""),
    # trirv_isa.h:197 —— 任何非空值置 COMPACT_MODE=1（编码字节层）。
    ("TRV_COMPACT", lambda v: "1" if v else ""),
    # driver:596 —— 仅 "1" 切 TRV1 容器；.trvo 不读它，保守入键对账。
    ("TRV_FORMAT", lambda v: "1" if v == "1" else ""),
    # be_cg_record_emit.c:1094 —— 仅 "strict" 收紧记录期校验（可改退出码）。
    ("TRV_VERIFY", lambda v: "strict" if v == "strict" else ""),
)


# ---------------------------------------------------------------------------
# G1-2（L1a-9，2026-12-27）：VM 重建判据从 mtime 改为内容键。
# mtime 通道是双向坑：头文件改后不触发、拷来的旧产物 mtime 可更新（假绿）；
# 反过来 touch 源码也会无谓重编。内容键覆盖：VM 源码 + float.h + 宿主编译器
# （名字与版本行）+ 构建 flags；mtime 完全不参与判定。哈希为纯进程内计算
# （vm.c + float.h 数百 KB，<10ms），无子进程开销；stamp 写入走 tmp + os.replace
# 原子替换，--jobs 16 并发下不存在半成品 stamp（同键内容幂等）。
VM_FLAGS = ["-O2", "-I", ROOT]
VM_FAST_FLAGS = ["-O2", "-I", ROOT, "-DTRIRV_NOPRUN", "-DTRIRV_LOADFAST", "-DTRIRV_ARITHFAST"]


def vm_content_key(src, hdr, fast=False):
    """VM 二进制的内容键：参与构建的源/头内容 + 宿主编译器 + flags（fast 变体带 3 个宏）。
    src/hdr 可传任意路径（测试用临时树）；缺失文件以路径+占位符参与（保持键稳定）。"""
    h = hashlib.sha256()
    for p in (src, hdr):
        h.update(os.path.relpath(p, ROOT).encode() if os.path.isabs(p) else p.encode())
        h.update(b"\0")
        try:
            with open(p, "rb") as fp:
                h.update(fp.read())
        except OSError:
            h.update(b"<missing>")
    h.update(HOSTCC.encode())
    h.update(_toolline([HOSTCC, "--version"]).encode())
    h.update("\0".join(VM_FAST_FLAGS if fast else VM_FLAGS).encode())
    return h.hexdigest()[:20]


def stamp_read(stamp_path):
    """读 stamp 内容（缺失/不可读 → None）。"""
    try:
        with open(stamp_path, encoding="utf-8") as fp:
            return fp.read().strip()
    except OSError:
        return None


def stamp_write(stamp_path, key):
    """原子写 stamp：tmp 文件 + os.replace，同键内容幂等；并发者互不看见半成品。"""
    d = os.path.dirname(os.path.abspath(stamp_path))
    os.makedirs(d, exist_ok=True)
    tmp = stamp_path + ".tmp.%d" % os.getpid()
    with open(tmp, "w", encoding="utf-8") as fp:
        fp.write(key)
    os.replace(tmp, stamp_path)


def vm_rebuild_needed(binp, stamp_path, key):
    """G1-2 判据：产物缺失或 stamp 缺失/不匹配 → 重建；mtime 完全不参与。"""
    return (not os.path.exists(binp)) or stamp_read(stamp_path) != key


def unified_build_key(extra=None):
    """宿主 in-process 单入口驱动（W5.3/S1.5）的内容寻址键：cc.c 闭包 + cpp/c 全量 + driver + 宿主 cc。"""
    h = hashlib.sha256()
    files = list(unity_deps(CCSRC)) + sorted(
        glob.glob(os.path.join(CSRC, "**", "*.c"), recursive=True)
        + glob.glob(os.path.join(CSRC, "**", "*.h"), recursive=True))
    files.append(os.path.join(ROOT, "tools", "trirv_driver.c"))
    for f in files:
        h.update(os.path.relpath(f, ROOT).encode())
        with open(f, "rb") as fp:
            h.update(fp.read())
    h.update(HOSTCC.encode())
    h.update(_toolline([HOSTCC, "--version"]).encode())
    h.update("\0".join(extra or []).encode())
    return h.hexdigest()[:20]


def build_unified_driver(extra=None, timeout=600):
    """宿主 in-process 单入口驱动（TRV_UNIFIED_INPROCESS）：cc.c(main 改名) + cpp/c 全量(tricpp main 改名) + driver。
    仅宿主单入口使用；guest 自举仍走独立 trirv_cc / tricpp.trv 双镜像（B3 决策）。"""
    extra = list(extra or [])
    key = unified_build_key(extra)
    os.makedirs(CACHE, exist_ok=True)
    target = os.path.join(CACHE, "trirv-unified-" + key) + EXE
    if os.path.exists(target):
        return target
    lock = target + ".lock"
    with open(lock, "w") as lf:
        _lock(lf)
        if os.path.exists(target):
            return target
        d = target + ".objdir"
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        cc_obj = os.path.join(d, "cc.o")
        cmd = ([HOSTCC, "-std=gnu11", "-O2"] + extra + ["-Dmain=trirv_cc_main"]
               + HOST_STDCKDINT_INC + ["-I", os.path.join(ROOT, "cc"), "-I", CSRC,
                                       "-I", os.path.join(CSRC, "port_host"),
                                       "-c", CCSRC, "-o", cc_obj])
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        if r.returncode != 0:
            print("unified cc 构建失败: " + (r.stderr or "")[-500:])
            sys.exit(1)
        objs = [cc_obj]
        for src in sorted(glob.glob(os.path.join(CSRC, "*.c"))):
            name = os.path.basename(src)
            obj = os.path.join(d, name + ".o")
            cmd = [HOSTCC, "-std=gnu11", "-O2"] + extra
            if name == "tricpp.c":
                cmd += ["-Dmain=trirv_cpp_main"]
            cmd += ["-I", CSRC, "-I", os.path.join(ROOT, "cc"),
                    "-I", os.path.join(CSRC, "port_host"),
                    "-c", src, "-o", obj]
            rr = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
            if rr.returncode != 0:
                print("unified %s 构建失败: %s" % (name, (rr.stderr or "")[-400:]))
                sys.exit(1)
            objs.append(obj)
        drv_obj = os.path.join(d, "trirv_driver.o")
        cmd = ([HOSTCC, "-std=gnu11", "-O2"] + extra
               + ["-DTRV_UNIFIED_INPROCESS",
                  "-c", os.path.join(ROOT, "tools", "trirv_driver.c"), "-o", drv_obj])
        rr = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        if rr.returncode != 0:
            print("unified driver 构建失败: " + (rr.stderr or "")[-400:])
            sys.exit(1)
        objs.append(drv_obj)
        tmp = target + ".tmp.%d" % os.getpid()
        rr = subprocess.run([HOSTCC, "-o", tmp] + objs + extra,
                            capture_output=True, text=True, timeout=timeout)
        if rr.returncode != 0:
            try:
                os.remove(tmp)
            except OSError:
                pass
            print("unified link 失败: " + (rr.stderr or "")[-500:])
            sys.exit(1)
        os.replace(tmp, target)
        shutil.rmtree(d, ignore_errors=True)
    return target


def build_host_cc(extra=None, timeout=300):
    """返回内容寻址的宿主 gcc trirv_cc 二进制（不存在则构建）。

    trirv_cc 是单文件 20 万行量级，gcc -O2 约 1.4s；十几个 cc 契约套件
    每次各自重建，缓存后全门禁只编一次。
    """
    key = cc_build_key(extra)            # 键里已含注入选项（见 host_extra）
    os.makedirs(CACHE, exist_ok=True)
    target = os.path.join(CACHE, "trirv_cc-" + key) + EXE
    if os.path.exists(target):
        return target
    lock = target + ".lock"
    with open(lock, "w") as lf:
        _lock(lf)
        if os.path.exists(target):
            return target
        base = target[:-len(EXE)] if EXE else target
        tmp = base + f".tmp.{os.getpid()}" + EXE
        cmd = ([HOSTCC, "-std=gnu11", "-O2"] + host_extra(extra) + HOST_STDCKDINT_INC
               + ["-I", os.path.join(ROOT, "cc"), "-o", tmp, CCSRC])
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        if r.returncode != 0:
            try:
                os.remove(tmp)
            except OSError:
                pass
            print(f"trirv_cc 构建失败: {r.stderr[:300]}")
            sys.exit(1)
        os.replace(tmp, target)
    return target


# ---------------------------------------------------------------- 制品一致性（蓝图 §4.3-1）
CC_BIN = os.path.join(ROOT, "cc", "bin", "trirv_cc") + EXE
SAN_FLAGS = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]


def build_mode(path):
    """产物对应的规范构建模式：'missing' / 'asan' / 'o2'——按内容识别，不看 mtime。"""
    if not os.path.exists(path):
        return "missing"
    with open(path, "rb") as fp:
        return "asan" if b"__asan_init" in fp.read() else "o2"


def canonical_cc(mode):
    """给定模式的规范构建产物（内容寻址缓存；源码一变键就变）。"""
    return build_host_cc(SAN_FLAGS if mode == "asan" else None)


def bind_artifact(bin_path, canonical_path):
    """让 bin_path 与规范构建逐字节一致（内容绑定）。

    返回 'fresh'（已一致）或 'synced'（已被规范构建替换）。不看 mtime：mtime 更新的
    陈旧产物、从别处拷来的产物一律按内容判定。先写临时文件再 rename，并行中的其它
    进程不会读到半个文件。"""
    if os.path.exists(bin_path):
        with open(bin_path, "rb") as a, open(canonical_path, "rb") as b:
            if a.read() == b.read():
                return "fresh"
    os.makedirs(os.path.dirname(bin_path), exist_ok=True)
    tmp = bin_path + f".tmp.{os.getpid()}"
    shutil.copyfile(canonical_path, tmp)
    shutil.copymode(canonical_path, tmp)
    os.replace(tmp, bin_path)
    return "synced"


def sync_cc_bin(mode=None):
    """门禁入口：规范路径产物 cc/bin/trirv_cc 与当前源码的规范构建绑定。返回 (动作, 模式)。

    cc/bin/trirv_cc 被 38 个门禁套件与 tools/audit_cc.py、tools/gate_diff.sh 直接调用。
    此前的保证只有 runner 的一条 mtime 规则，漏掉三类情况：unity 里 #include 的
    type.c/.h 改动不触发重建；拷来的旧产物 mtime 可以更新；runner 用 clang、
    缓存套件用 build_host_cc()，同一轮门禁里不同套件测的不是同一份编译器。
    现按「内容 = 当前依赖的规范构建」判定，不一致就替换。模式不指定时按现有产物识别
    （ASan 构建换成 ASan 规范构建，nightly 的 ASan 覆盖不被冲掉）。"""
    if mode is None:
        mode = build_mode(CC_BIN)
        if mode == "missing":
            mode = "o2"
    return bind_artifact(CC_BIN, canonical_cc(mode)), mode


def ensure_trvo(out, src, extra=None, cc=None, timeout=300):
    """cc/bin/trirv_cc 把一个 guest 库源编成 .trvo，按内容键决定是否重编。

    键 = 编译器规范构建键（cc_build_key）+ 源文件内容 + extra 里每个 -I 目录下的全部文件
    内容 + 其余 flags；键存 <out>.key。编译器升级、库源或其头文件改动都会重编。此前各
    套件只按「源文件 mtime」判新旧：编译器换了仍复用旧 .trvo（TRVO 格式变更
    73f49a1 之后实测 12 条 cpp 语料因旧格式 libc.trvo 假红）。返回 (动作, 编译结果)：
    动作 'hit' 时结果为 None。"""
    cc = cc or CC_BIN
    extra = list(extra or [])
    sync_cc_bin()
    h = hashlib.sha256()
    h.update(cc_build_key().encode())
    h.update(compile_env_key().encode())
    with open(src, "rb") as fp:
        h.update(fp.read())
    for i, a in enumerate(extra):
        if a == "-I" and i + 1 < len(extra):
            d = extra[i + 1]
            if not os.path.isabs(d):
                d = os.path.join(ROOT, d)
            for f in sorted(glob.glob(os.path.join(d, "**", "*"), recursive=True)):
                if os.path.isfile(f):
                    h.update(os.path.relpath(f, ROOT).encode())
                    with open(f, "rb") as fp:
                        h.update(fp.read())
        else:
            h.update(a.encode())
    key = h.hexdigest()[:20]
    kf = out + ".key"
    if os.path.exists(out):
        try:
            with open(kf, encoding="utf-8") as fp:
                if fp.read().strip() == key:
                    return "hit", None
        except OSError:
            pass
    r = subprocess.run([cc, src, out] + extra, capture_output=True, text=True, timeout=timeout)
    if r.returncode == 0:
        os.makedirs(os.path.dirname(os.path.abspath(kf)) or ".", exist_ok=True)
        with open(kf, "w", encoding="utf-8") as fp:
            fp.write(key + "\n")
    return ("rebuilt" if r.returncode == 0 else "failed"), r
