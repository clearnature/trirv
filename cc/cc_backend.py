"""统一编译后端 —— 默认走 C 编译器，Python 编译器仅作参考实现保留。

背景：cc.py 是栈式代码生成的教学实现，方便但慢（解释执行 Python +
逐条字符串拼接汇编）。cc.c 是寄存器式代码生成的原生实现，编译期开销
是进程启动级别的，与源程序规模基本脱钩。

后端选择：
  默认（不设变量）  -> C 编译器 trirv_cc（源码在同目录，缺失时自动构建）
  TRV_CC=py         -> 回退到 cc.py（差分测试 / 对照基准用）

对外契约与 cc.compile_c 完全一致：
    compile_c(src) -> (prog, labels, asm_text, strings)
      prog    : list[int]  20-trit 指令编码
      labels  : dict[str,int]  标签 -> 指令下标
      asm_text: str        汇编文本（可读，供调试/统计）
      strings : dict[int, bytes]  字符串常量段 {地址: 数据}
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
# 临时目录钉到仓库 tmp/sys_tmp：单独运行时也不往系统临时目录写（用户 2026-12-21 裁决；与 tests/_bootstrap.py 的钉同值）。
_SYS_TMP = os.path.join(os.path.abspath(os.path.join(os.path.dirname(__file__), "..")), "tmp", "sys_tmp")
os.makedirs(_SYS_TMP, exist_ok=True)
tempfile.tempdir = _SYS_TMP
if os.name == "posix":
    os.environ["TMPDIR"] = _SYS_TMP
else:
    os.environ["TMP"] = os.environ["TEMP"] = _SYS_TMP

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

HERE = os.path.dirname(os.path.abspath(__file__))
WORD_TRYTES = 8          # ADR-01 v2：一个字 = 8 tryte = 64-bit base-243（int/指针同宽）
SRC = os.path.join(HERE, "cc.c")
_PORT_HOST = os.path.normpath(os.path.join(HERE, "..", "cpp", "c", "port_host"))


def _unity_deps(entry):
    """cc/cc.c 经引号/转发头 #include 递归纳入的全部依赖（SPLIT-CC 后 cc.c 仍单 TU）。

    旧列表只盯 cc.c/type.c/type.h，SPLIT-1b/2c 把代码迁入 cc/lex、cc/cg 后
    改模块不会触发重建，陈旧二进制掩盖过 include 路径缺口。"""
    seen = []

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
        incs += [os.path.join(_PORT_HOST, a)
                 for a in re.findall(r'^[ \t]*#[ \t]*include[ \t]*<([^>\n]+)>', text, re.M)
                 if os.path.isfile(os.path.join(_PORT_HOST, a))]
        for inc in incs:
            q = os.path.normpath(inc if os.path.isabs(inc) else os.path.join(os.path.dirname(p), inc))
            if os.path.isfile(q):
                visit(q)

    visit(entry)
    return seen


DEPS = _unity_deps(SRC)
BIN = os.path.join(HERE, "trirv_cc")


def _cc_compilers():
    """可用的宿主 C 编译器候选（按优先级）。"""
    for name in (os.environ.get("CC"), "clang", "gcc", "cc"):
        if name and shutil.which(name):
            yield name


def _ensure_binary():
    """确保 C 编译器二进制存在且不旧于源码。"""
    if (os.path.exists(BIN)
            and os.path.getmtime(BIN) >= max(os.path.getmtime(d) for d in DEPS)):
        return BIN
    last = None
    for cc in _cc_compilers():
        # 并发安全（2026-12-08 fast 竞态实录）：直接 -o BIN 会让 gcc 先 unlink
        # 再写；4 路并行门禁里另一个套件恰在窗口内 exec BIN → FileNotFoundError。
        # 先写进程私有临时文件，再 os.replace 原子替换。
        tmp = "%s.tmp%d" % (BIN, os.getpid())
        # cc/lex/lex_pp.c 与 cc/cg/*.c 以引号 include 根头（wide.h/ctx.h/type.c 等）：
        # 需 -I cc；<stdckdint.h> 统一走宿主转发头（与 tests/_build_cache 同口径）。
        cmd = [cc, "-std=gnu11", "-O2", "-I", _PORT_HOST, "-I", HERE,
               "-o", tmp, SRC, "-lm"]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode == 0:
            os.replace(tmp, BIN)
            return BIN
        try:
            os.remove(tmp)
        except OSError:
            pass
        last = r.stderr
    raise RuntimeError(f"无法构建 C 编译器 {BIN}：{last}")


def _parse_trv(path):
    """解析 TRV1：返回 (prog, strings)。"""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"TRV1":
        raise ValueError("不是 TRV1 文件")
    _ver, n_inst, n_seg = struct.unpack_from("<III", data, 4)
    off = 16
    prog = list(struct.unpack_from(f"<{n_inst}I", data, off))
    off += 4 * n_inst
    strings = {}
    for _ in range(n_seg):
        addr, ln = struct.unpack_from("<II", data, off)
        off += 8
        strings[addr] = data[off:off + ln]
        off += ln
    return prog, strings


def _parse_asm(text):
    """汇编文本 -> (labels, 指令条数)。标签行形如 `name:`。"""
    labels, count = {}, 0
    for line in text.splitlines():
        s = line.strip()
        if not s:
            continue
        if s.endswith(":"):
            labels[s[:-1]] = count
        else:
            count += 1
    return labels, count


def _log(backend, src, reason=None):
    """TRV_CC_LOG=<path> 时记录每次编译走的是哪个后端（覆盖率统计用）。"""
    path = os.environ.get("TRV_CC_LOG")
    if not path:
        return
    head = " ".join(src.split())[:120]
    with open(path, "a") as f:
        f.write(f"{backend}\t{(reason or [''])[0]}\t{head}\n")


def compile_c(src):
    """把 C 源码编译为 TriRV 程序。

    默认路径：C 编译器（trirv_cc），且**默认 strict**：C 后端拒绝该源时
    直接抛错，不再静默回退。Python 仅作显式参考实现：
      TRV_CC=py        -> 直接走 Python（差分/对照）
      TRV_CC_STRICT=0  -> 允许回退 Python（仅调试/覆盖率对照，stderr 提示
                        一次原因并写 TRV_CC_LOG）
    其它/未设置       -> strict（默认，P2 主路线）
    """
    global LAST_BACKEND, FALLBACK_REASONS
    mode = os.environ.get("TRV_CC", "c").lower()
    if mode == "py":
        import cc as pycc
        LAST_BACKEND = "py"
        return pycc.compile_c(src)

    try:
        result = _compile_c(src)
        LAST_BACKEND = "c"
        _log("c", src)
        return result
    except Exception as e:                       # noqa: BLE001 - 回退需捕获全部编译失败
        strict_env = os.environ.get("TRV_CC_STRICT")
        strict = mode == "strict" or not (strict_env == "0")
        if strict:
            _log("py", src, reason=str(e).strip().splitlines()[-1:])
            raise
        reason = str(e).strip().splitlines()
        reason = reason[-1] if reason else "未知错误"
        if reason not in FALLBACK_REASONS:       # 每类原因只提示一次
            FALLBACK_REASONS.append(reason)
            print(f"[trirv_cc_backend] C 后端不支持，回退 Python：{reason}",
                  file=sys.stderr)
        import cc as pycc
        LAST_BACKEND = "py"
        _log("py", src, reason=[reason])
        return pycc.compile_c(src)


LAST_BACKEND = "?"
FALLBACK_REASONS = []


def _compile_c(src):
    binary = _ensure_binary()
    tmpdir = tempfile.mkdtemp(prefix="trvcc_")
    cpath = os.path.join(tmpdir, "in.c")
    tpath = os.path.join(tmpdir, "out.trv")
    apath = os.path.join(tmpdir, "out.s")
    try:
        with open(cpath, "w") as f:
            f.write(src)
        # 3b.2：后端契约=槽序词 + 汇编行 1:1 对应——钉 TRV_FORMAT=1（TRV2
        # 打包改变词序与条数，与 _parse_trv/_parse_asm 的槽制口径不兼容）
        env = dict(os.environ, TRV_FORMAT="1")
        r = subprocess.run([binary, cpath, tpath, apath],
                           capture_output=True, text=True, env=env)
        if r.returncode != 0:
            raise ValueError(f"trirv_cc 编译失败: {r.stderr.strip() or r.returncode}")
        prog, strings = _parse_trv(tpath)
        asm_text = ""
        if os.path.exists(apath):
            with open(apath) as f:
                asm_text = f.read()
        labels, n = _parse_asm(asm_text)
        if n != len(prog):
            raise RuntimeError(f"汇编行数 {n} 与机器码条数 {len(prog)} 不一致")
        return prog, labels, asm_text, strings
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


if __name__ == "__main__":
    import sys
    if len(sys.argv) != 3:
        print("用法: python3 cc_backend.py <src.c> <out.trv>")
        sys.exit(1)
    text = open(sys.argv[1]).read()
    prog, _labels, _asm, strings = compile_c(text)
    buf = bytearray(b"TRV1") + struct.pack("<III", 1, len(prog), len(strings))
    for w in prog:
        buf += struct.pack("<I", w & 0xFFFFFFFF)
    for addr, data in strings.items():
        buf += struct.pack("<II", addr, len(data)) + bytes(data)
    open(sys.argv[2], "wb").write(bytes(buf))
    print(f"{len(prog)} instructions, {len(strings)} strings -> {sys.argv[2]}")
