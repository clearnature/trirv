#!/usr/bin/env python3
"""LOCK-ALND-01（DEF-ALND-01 / G-1 / G-M3-3）：局部 static 的 `_Alignas` 侧表
`ALND[256]` 满后**静默丢条**——第 257 个起退回默认对齐，是静默错编。

**修法**（用户裁决二选一里的「扩容」，参照 DEF-PARAM-01 的 VOLP 模式）：
`sym_t.ALND` 从定长数组改成堆上按需翻容，加 `CAPALND` 与 `ALND_PEAK`。
超限检测 + 动态扩容，不静默丢条。每个函数 hoist 后 `SYM.NALND=0`（键是局部
声明 `Node*`，随后 AST 释放会复用地址），但容量与高水位随进程保留。

**验收**：257 / 300 / 513 个 `_Alignas(18) static int` 各自地址仍是 18 的倍数
（Python VM 实跑判定），`TRV_TABLE_DEBUG` 的 `ALND peak` ≥ 声明个数；
变异体（把扩容退回 `if(NALND<256)` 静默丢弃）必须被同一套件抓红。

**红自证纪律**：每个变异体先证明「变异真的生效」（`str.replace` 没命中时的
「无变异也绿」是假自证），再证明判据抓到它。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc, HOST_STDCKDINT_INC

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")

ok = 0
bad = 0


def check(name, cond, detail=""):
    global ok, bad
    if cond:
        ok += 1
    else:
        bad += 1
        print("  FAIL %s%s" % (name, ("  <<< " + str(detail)[-300:]) if detail else ""))


def src_n(n):
    """n 个 `_Alignas(18) static int`，逐个验地址是 18 的倍数。
    用 `(p/18)*18 != p` 判（不用 `%`，与本征方言的三进制取模无关）。
    返回第一个未对齐的下标+1，全对齐返回 0。"""
    L = ["int main(void){"]
    for i in range(n):
        L.append("  _Alignas(18) static int a%d = %d;" % (i, i))
    for i in range(n):
        L.append("  if((&a%d / 18) * 18 != &a%d) return %d;" % (i, i, i + 1))
    L.append("  return 0;")
    L.append("}")
    return "\n".join(L) + "\n"


def compile_run(binp, name, src, env=None):
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(src)
    if os.path.exists(tf):
        os.remove(tf)
    e = dict(os.environ)
    e.pop("TRV_TABLE_DEBUG", None)
    if env:
        e.update(env)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, env=e, timeout=300)
    if c.returncode != 0 or not os.path.exists(tf):
        return None, ("compile rc=%d %s" % (c.returncode, (c.stderr or c.stdout)[-200:]))
    v = _trvio.run_vm(tf)
    return (getattr(v, "exit_code", None), c.stderr)


import _trvio  # noqa: E402  (VM 容器加载；_bootstrap 先导入以便 sys.path 就绪)


def main():
    global ok, bad
    src_text = open(CC_SRC, encoding="utf-8").read()
    binp = build_host_cc()

    # ---------- A 组：静态判据（按形态，不核行号） ----------
    check("A ALND 是堆指针（定长数组已退役）",
          re.search(r"AlignDecl\s*\*ALND\s*;", src_text) is not None)
    check("A 定长数组形态 AlignDecl ALND[ 已不存在",
          re.search(r"AlignDecl\s+ALND\s*\[", src_text) is None)
    check("A 有 CAPALND 容量字段", re.search(r"\bCAPALND\b", src_text) is not None)
    check("A 有 ALND_PEAK 高水位字段", re.search(r"\bALND_PEAK\b", src_text) is not None)
    check("A alnd_add 里超限翻倍（不是静默 return）",
          re.search(r"if\s*\(\s*SYM\.NALND\s*>=\s*SYM\.CAPALND\s*\)\s*\{[^}]*nc\s*=\s*SYM\.CAPALND\s*\?\s*SYM\.CAPALND\s*\*\s*2",
                    src_text, re.S) is not None)
    check("A alnd_add 里没有旧的 NALND<256 静默丢弃",
          re.search(r"if\s*\(\s*SYM\.NALND\s*<\s*256\s*\)", src_text) is None)
    check("A alnd_add 更新 ALND_PEAK",
          re.search(r"if\s*\(\s*SYM\.NALND\s*>\s*SYM\.ALND_PEAK\s*\)", src_text) is not None)
    check("A 表调试输出含 ALND peak",
          re.search(r"ALND peak=%d", src_text) is not None)
    check("A hoist 后仍清尾（键是 Node*，不能跨函数留）",
          re.search(r"SYM\.NALND\s*=\s*0\s*;", src_text) is not None)
    check("A API 签名未被改动（alnd_add/alnd_of 三参两参）",
          re.search(r"static void alnd_add\(Node\s*\*fn\s*,\s*int idx\s*,\s*int align\)", src_text) is not None
          and re.search(r"static int alnd_of\(Node\s*\*fn\s*,\s*int idx\)", src_text) is not None)

    # ---------- B 组：端到端（VM 实跑地址对齐 + 峰值探针） ----------
    for n, cap in [(8, 256), (256, 256), (257, 512), (300, 512), (513, 1024)]:
        got, out = compile_run(binp, "alnd_%d" % n, src_n(n), {"TRV_TABLE_DEBUG": "1"})
        check("B %d 个 _Alignas(18) static 全部 18 对齐（VM exit=%s）" % (n, got),
              got == 0, out if got != 0 else "")
        m = re.search(r"ALND peak=(\d+)", out or "")
        check("B %d 个 → ALND peak=%d（要 ≥ %d）" % (n, int(m.group(1)) if m else -1, n),
              m is not None and int(m.group(1)) >= n, (out or "")[-200:])
        m2 = re.search(r"ALND=\d+/(\d+)", out or "")
        check("B %d 个 → 容量恰为 %d（翻倍序列）" % (n, int(m2.group(1)) if m2 else -1),
              m2 is not None and int(m2.group(1)) == cap, (out or "")[-200:])

    # 不 weaken：降对齐仍必须诚实拒绝（扩容不是放宽约束）
    bad_src = "int main(void){ _Alignas(4) static int a; return 0; }\n"
    got, out = compile_run(binp, "alnd_weaken", bad_src)
    check("B 降对齐请求仍被诚实拒绝（扩容不放宽 C11 约束）", got is None, out)

    # ---------- C 组：变异红自证 ----------
    if "--red" in sys.argv:
        rd = _bootstrap.run_dir()

        def build_mut(tag, mutated):
            d2 = os.path.join(rd, "alnd_red_" + re.sub(r"\W+", "_", tag))
            shutil.rmtree(d2, ignore_errors=True)
            # 整个 cc/ 复制过去：unity 构建会引号 include 同目录文件
            shutil.copytree(os.path.join(ROOT, "cc"), d2)
            sp2 = os.path.join(d2, "trirv_cc.c")
            with open(sp2, "w") as fp:
                fp.write(mutated)
            b2 = os.path.join(d2, "cc")
            rb = subprocess.run(["gcc", "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-o", b2, sp2],
                                capture_output=True, text=True, timeout=300)
            return (b2 if rb.returncode == 0 else None), rb

        def red_case(tag, mutated, n=300, want_bad=0):
            # 先证明变异真的生效，否则「无变异也绿」是假自证
            check("C 变异生效：%s" % tag, mutated != src_text)
            b2, rb = build_mut(tag, mutated)
            if not b2:
                check("C 变异体构建：%s" % tag, False, rb.stderr[-200:])
                return
            got, out = compile_run(b2, "alnd_red_" + re.sub(r"\W+", "_", tag), src_n(n),
                                   {"TRV_TABLE_DEBUG": "1"})
            check("C 红自证：%s → 对齐丢失被 VM 抓出（got=%s）" % (tag, got),
                  got != want_bad, got)

        # 1) 扩容回退成旧静默丢弃：第 257 个起丢对齐
        red_case("扩容退回归定长 256 静默丢弃",
                 src_text.replace("if(SYM.NALND>=SYM.CAPALND){", "if(SYM.NALND>=256){", 1))

        # 2) realloc 失败路径静默吞掉（丢条）——去掉分配的赋值，容量白涨、写入越界或丢条
        # 变异 2：把扩容分支里「真正换指针 + 涨容量」两句摘掉，但保留 nc 的计算——
        # 这样编译仍合法（nc 未用会有 -Wunused 警告，不是错误），写入落到原 256 槽之外。
        mut2 = src_text.replace("        SYM.ALND=nv; SYM.CAPALND=nc;\n", "", 1)
        red_case("realloc 回退为不扩容", mut2)

        # 3) 高水位不更新 → 峰值探针看不见超限（锁的观测面失效）
        check("C 变异生效：去掉 ALND_PEAK 更新",
              re.sub(r"if\(SYM\.NALND>SYM\.ALND_PEAK\) SYM\.ALND_PEAK=SYM\.NALND;",
                     "", src_text, count=1) != src_text)
        mut = re.sub(r"if\(SYM\.NALND>SYM\.ALND_PEAK\) SYM\.ALND_PEAK=SYM\.NALND;",
                     "", src_text, count=1)
        b2, rb = build_mut("no_peak", mut)
        if b2:
            got, out = compile_run(b2, "alnd_no_peak", src_n(300), {"TRV_TABLE_DEBUG": "1"})
            m = re.search(r"ALND peak=(\d+)", out or "")
            check("C 红自证：去掉高水位 → 峰值探针读不到 300（%s）" % (m.group(1) if m else "无字段"),
                  m is None or int(m.group(1)) < 300, (out or "")[-200:])
        else:
            check("C 变异体构建：去掉高水位", False, rb.stderr[-200:])

    print("ALND_LOCK %s  %d PASS / %d FAIL" % ("--red" if "--red" in sys.argv else "", ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
