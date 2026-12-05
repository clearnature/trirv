#!/usr/bin/env python3
"""制品一致性门禁（蓝图 §4.3-1）：cc/bin/trirv_cc 与当前源码哈希绑定。

cc/bin/trirv_cc 是规范路径上的宿主编译器产物，38 个门禁套件与 tools/audit_cc.py、
tools/gate_diff.sh 直接调用它。此前的保证只有 runner 的一条 mtime 规则
（cc/trirv_cc.c 比产物新才重建），漏洞是实测过的：
  - unity 里 #include 的 trirv_type.c/.h 改动不触发重建；
  - 从别处拷来的旧产物 mtime 可以更新；
  - runner 用 clang、缓存套件用 build_host_cc()（gcc），同一轮门禁里不同套件
    测的不是同一份编译器（实测两份产物 295,960 B vs 308,040 B）。

现制度——内容绑定：规范路径产物必须与「当前 unity 全部编译依赖的规范构建」逐字节
一致，不一致就用规范构建替换（runner 启动时先做，本套件独立运行时也做）。
构建键 = 依赖文件内容 + 宿主编译器 + flags（cc_build_key），不依赖任何 mtime。
ASan 构建按内容识别（__asan_init），换成 ASan 规范构建——nightly 的 ASan 覆盖不被冲掉。

自证（红门禁）：mtime 更新的陈旧产物必须被替换；只改被 include 的头文件（且把它的
mtime 拨回过去）必须换键；模式识别分得清 asan / o2 / missing。
"""
import hashlib
import os
import subprocess
import sys

import _bootstrap  # noqa: F401
import _build_cache as bc

ROOT = _bootstrap._R
CC_BIN = bc.CC_BIN


def sha(path):
    with open(path, "rb") as fp:
        return hashlib.sha256(fp.read()).hexdigest()


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + detail) if detail else ""))

    # ---------- 规范路径产物与当前源码绑定 ----------
    mode = bc.build_mode(CC_BIN)
    act, mode = bc.sync_cc_bin()
    canon = bc.canonical_cc(mode)
    print("  · cc/bin/trirv_cc：%s（模式 %s，%d B，sha256 %s…）"
          % ("已是规范构建" if act == "fresh" else "原产物与规范构建不一致，已替换",
             mode, os.path.getsize(canon), sha(canon)[:16]))
    check("A cc/bin/trirv_cc 与当前源码的规范构建逐字节一致（模式 %s）" % mode,
          os.path.exists(CC_BIN) and sha(CC_BIN) == sha(canon))
    check("A 绑定是幂等的（再同步一次不再替换）", bc.sync_cc_bin()[0] == "fresh")
    with open(CC_BIN, "rb") as fp:
        is_asan = b"__asan_init" in fp.read()
    check("A 模式与产物内容自洽（ASan 构建不得被换成普通构建）", is_asan == (mode == "asan"))

    # 绑定的产物必须真能用，且与缓存里的规范构建产物逐字节同输出（不链 libc：只比编译产物）
    tmp = _bootstrap.run_dir()
    src = os.path.join(tmp, "bind_probe.c")
    with open(src, "w") as fp:
        fp.write("static int f(int n){ int i, s = 0; for (i = 0; i < n; i++) s += i * 3; return s; }\n"
                 "int g[4] = {1, 2, 3, 4};\n"
                 "int main(void){ int *p = g; return (f(7) + p[2] + (int)sizeof g) & 63; }\n")
    outs = []
    for cc in (CC_BIN, canon):
        out = os.path.join(tmp, "bind_%d.trv" % len(outs))
        r = subprocess.run([cc, "-I", os.path.join(ROOT, "cpp", "c", "port"), src, out],
                           capture_output=True, text=True, timeout=120)
        outs.append((r.returncode, sha(out) if r.returncode == 0 and os.path.exists(out) else None))
    check("A 绑定产物可运行且与缓存规范构建输出逐字节相同", outs[0] == outs[1] and outs[0][0] == 0,
          str(outs) + (r.stderr[-200:] if outs[0][0] != 0 else ""))

    # 依赖闭包：unity 的全部编译依赖都进构建键（新增被 include 的模块自动纳入）
    rel = [os.path.relpath(p, ROOT).replace(os.sep, "/") for p in bc.unity_deps(bc.CCSRC)]
    check("A 构建依赖闭包含 unity 入口与被 include 的模块/头文件：%s" % " ".join(rel),
          {"cc/trirv_cc.c", "cc/trirv_type.c", "cc/trirv_type.h",
           "cc/trirv_arena.c", "cc/trirv_arena.h"} <= set(rel)      # M1 ③ 起 Arena 也在 unity 里
          and rel == [os.path.relpath(p, ROOT).replace(os.sep, "/") for p in bc.CCDEPS])

    # ---------- D. 自证 ----------
    # D1 mtime 更新的陈旧产物：按内容判定，必须替换
    stale = os.path.join(tmp, "stale_cc")
    bc.bind_artifact(stale, canon)
    with open(stale, "ab") as fp:
        fp.write(b"stale")                      # 内容不同
    future = os.stat(canon).st_mtime + 3600
    os.utime(stale, (future, future))           # mtime 比任何源码都新
    with open(stale, "rb") as fp:
        was_different = fp.read() != open(canon, "rb").read()
    act1 = bc.bind_artifact(stale, canon)
    check("D 能红：mtime 更新的陈旧产物被替换（旧 mtime 规则会放行）",
          was_different and act1 == "synced" and sha(stale) == sha(canon))
    check("D 替换后产物保留可执行位", os.access(stale, os.X_OK))
    check("D 已一致的产物不动（fresh）", bc.bind_artifact(stale, canon) == "fresh")
    missing = os.path.join(tmp, "not_there_cc")
    check("D 产物缺失时由规范构建补齐", bc.bind_artifact(missing, canon) == "synced"
          and sha(missing) == sha(canon))

    # D2 只改被 include 的头文件（入口与中间 .c 不动，头文件 mtime 拨回 1970）：构建键必须变
    mini = os.path.join(tmp, "mini_cc")
    os.makedirs(os.path.join(mini, "cache"), exist_ok=True)
    paths = {"m.c": '#include "m_inc.c"\nint main(void){ return V; }\n',
             "m_inc.c": '#include "m_inc.h"\n', "m_inc.h": "#define V 3\n"}
    for name, text in paths.items():
        with open(os.path.join(mini, name), "w") as fp:
            fp.write(text)
    saved = (bc.CCSRC, bc.CCDEPS, bc.CACHE)
    try:
        bc.CCSRC = os.path.join(mini, "m.c")
        bc.CCDEPS = bc.unity_deps(bc.CCSRC)
        bc.CACHE = os.path.join(mini, "cache")
        deps = [os.path.basename(p) for p in bc.CCDEPS]
        a = bc.build_host_cc()
        ea = subprocess.run([a], capture_output=True).returncode
        with open(os.path.join(mini, "m_inc.h"), "w") as fp:
            fp.write("#define V 5\n")
        os.utime(os.path.join(mini, "m_inc.h"), (1, 1))
        b = bc.build_host_cc()
        eb = subprocess.run([b], capture_output=True).returncode
        c = bc.build_host_cc()
    finally:
        bc.CCSRC, bc.CCDEPS, bc.CACHE = saved
    check("D 依赖闭包递归（入口 → .c → .h）：%s" % " → ".join(deps),
          deps == ["m.c", "m_inc.c", "m_inc.h"])
    check("D 能红：只改被 include 的头文件即换键重建（退出码 3 → 5）",
          a != b and (ea, eb) == (3, 5), "a==b" if a == b else "exit %s→%s" % (ea, eb))
    check("D 内容不变则键稳定（缓存命中同一产物）", c == b)

    # D3 模式识别
    for name, data, want in (("asan", b"x__asan_inity", "asan"), ("o2", b"plain", "o2")):
        p = os.path.join(tmp, "mode_" + name)
        with open(p, "wb") as fp:
            fp.write(data)
        check("D 模式识别：%s" % name, bc.build_mode(p) == want)
    check("D 模式识别：missing", bc.build_mode(os.path.join(tmp, "nope")) == "missing")
    check("D ASan 与 O2 是两个不同的规范构建（ASan 覆盖不被 O2 冲掉）",
          bc.cc_build_key(bc.SAN_FLAGS) != bc.cc_build_key())

    print("制品一致性（cc/bin/trirv_cc 内容绑定）契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
