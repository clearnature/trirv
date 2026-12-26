#!/usr/bin/env python3
"""A16（2026-12-11）：`REC_SPEC[]` 结构性规格表的一致性锁。

## 这张锁要防什么

层 1 的合法性判定从「散在 `if` 链里的逐 kind 判定」改成了「查 `REC_SPEC[]` 表」。改表驱动带来一个
新的失效模式：**表与校验器变两张皮**——表加了行校验器不认、校验器留着旧 if 而表是死的。
这两种都不会自己报警，只会在某天漏判/误报时暴露。

三条机检口径（对应 `docs/arch/hir-verify-infrastructure.md` §四）：

1. **同源不等于同码**：用例**条数**由 Python 按表独立重算，与 C 侧运行时枚举出的条数对齐。
   两边不一致即红——只可能是「一边在读表、另一边在写死」。
2. **表必须真的改变判定**：把某行的 `ts_mask` 缩到空（测试副本里），该行的合法样本必须被拒，
   自检必须红。这是「层 1 真在读表」的证明，而不是「表只是注释」。
3. **表不许留死行**：删掉某行（测试副本），该 kind 的记录必须被判「不在 REC_SPEC」——
   证明每一行都在判定路径上。

另加静态条款：表结构本身（6 行、kind 唯一、指令行 kind=-1 唯一、`ts_mask` 都不含 `TY_SRC_NONE` 位、
阶段掩码全行一致、三个域码都是 `DOM_*` 已知值）、层 1 函数体内不得再出现逐 kind 的 `kind==REC_KIND_*`
分支（那正是被替换掉的旧写法）。

## 条数规则（C 与 Python 必须用同一套，改规则要同时改两边）

```text
每行 = 1（合法样本）+ 1（ts=NONE）+ [a_dom != DOM_ANY] + [b_dom != DOM_ANY] + [c_dom != DOM_ANY]
指令行额外 + 1（索引越界）
另加 3 条与表无关的边界样本（type_src=4 / kind=5 空洞 / kind 溢出 243）
```
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "cc.c")
DOMS = {"DOM_ANY", "DOM_ZERO", "DOM_ATOM", "DOM_RAW"}
EXTRA_CASES = 3          # 与表无关的三条边界样本


def parse_spec(text):
    """读 REC_SPEC[]：返回 [{nm, kind, ts_mask_expr, a, b, c, st}]，读源码本体不复制第二份表。"""
    i = text.index("static const RecSpec REC_SPEC[] = {")
    j = text.index("};", i)
    body = text[i:j]
    rows = []
    pat = re.compile(r'\{\s*"([A-Za-z_]+)"\s*,\s*([-A-Za-z0-9_]+)\s*,\s*([A-Za-z0-9_]+)\s*,\s*([A-Za-z0-9_]+)\s*,'
                     r'\s*(DOM_[A-Z]+)\s*,\s*(DOM_[A-Z]+)\s*,\s*(DOM_[A-Z]+)\s*,'
                     r'\s*([A-Za-z0-9_]+)\s*,\s*([A-Za-z0-9_]+)\s*\}')
    for m in pat.finditer(body):
        rows.append({
            "nm": m.group(1), "kind": m.group(2), "ts_lo": m.group(3), "ts_hi": m.group(4),
            "a": m.group(5), "b": m.group(6), "c": m.group(7),
            "st_lo": m.group(8), "st_hi": m.group(9),
        })
    return rows


def expected_cases(rows):
    n = 0
    for r in rows:
        n += 2                                     # 合法 + ts=NONE
        n += sum(1 for k in ("a", "b", "c") if r[k] != "DOM_ANY")
        if r["kind"].startswith("-"):
            n += 1                                 # 指令行：索引越界
    return n + EXTRA_CASES


def run(cmd, timeout=240, env=None):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout, env=env)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        ok += bool(cond)
        bad += not bool(cond)
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:280]) if not cond else ""))

    text = _ccsrc.read_unity(CC_SRC)
    rows = parse_spec(text)

    # ---------- A. 表结构 ----------
    check("A 表被解析出来（rows=%d）" % len(rows), len(rows) == 6, rows)
    check("A 行名覆盖五种结构记录 + 指令区间",
          {r["nm"] for r in rows} == {"EMPTY", "LABEL", "RAW", "RAWSYM", "SYM", "INS"},
          sorted(r["nm"] for r in rows))
    kinds = [r["kind"] for r in rows if not r["kind"].startswith("-")]
    check("A 精确 kind 不重复（%s）" % kinds, len(kinds) == len(set(kinds)), kinds)
    check("A 指令行恰好一行且 kind=-1",
          sum(1 for r in rows if r["kind"].startswith("-")) == 1, [r["nm"] for r in rows if r["kind"].startswith("-")])
    check("A 三个域码都是已知 DOM_*",
          all(r[k] in DOMS for r in rows for k in ("a", "b", "c")),
          [(r["nm"], r[k]) for r in rows for k in ("a", "b", "c") if r[k] not in DOMS])
    check("A 阶段区间全行一致（收窄某行 = 让该 kind 在某阶段免检，必须显式讨论）",
          len({(r["st_lo"], r["st_hi"]) for r in rows}) == 1,
          {r["nm"]: (r["st_lo"], r["st_hi"]) for r in rows})
    check("A ts 区间下界一律不是 TY_SRC_NONE（A09 硬指标 none=0 是全局口径，不许某行开例外）",
          all("TY_SRC_NONE" not in (r["ts_lo"], r["ts_hi"]) for r in rows),
          [(r["nm"], r["ts_lo"], r["ts_hi"]) for r in rows])
    check("A 编译器源码不用位标志（表用闭区间：本征方言 & | ^ 逐 trit、<< 是 ×3^k）",
          "ts_mask" not in text and "<< " not in text.split("REC_SPEC")[0][-2000:])

    # ---------- B. 同源不等于同码：条数独立重算 ----------
    exp = expected_cases(rows)
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    env = dict(os.environ)
    env["TRV_HIR_SELFTEST"] = "1"
    r = run([cc], env=env)
    msg = r.stdout + r.stderr
    m = re.search(r"HIR_L1_SELFTEST (\d+)/(\d+) rows=(\d+)", msg)
    check("B 层 1 自检打印条数", bool(m), msg[-260:])
    check("B 自检通过（rc=%d）" % r.returncode, r.returncode == 0, msg[-260:])
    if m:
        got, rows_c = int(m.group(1)), int(m.group(3))
        check("B 表行数与 C 侧枚举一致（py=%d / c=%d）" % (len(rows), rows_c), len(rows) == rows_c)
        check("B 用例条数与表独立重算一致（py=%d / c=%d）——不一致即「一边读表、一边写死」"
              % (exp, got), exp == got, (exp, got))

    # ---------- C. 层 1 里不许再留逐 kind 的旧 if 链 ----------
    i = text.index("static int hir_l1_check(long long r,int idx,RecDiag *dg){")
    j = text.index("\n}\n", i)
    body = text[i:j]
    check("C 层 1 判定走表（出现 hir_spec_of / hir_l1_dom）",
          "hir_spec_of(" in body and "hir_l1_dom(" in body)
    check("C 层 1 不再逐 kind 写死判定（body 内无 kind==REC_KIND_* 分支）",
          "kind==REC_KIND_" not in body, [l.strip() for l in body.split("\n") if "kind==REC_KIND_" in l])

    # ---------- D. 表的每条约束必须双向自证（测试副本变异） ----------
    # 红自证分两种口径，不能混：
    #   · 语义型（缩空允许集合）→ 该行的合法样本被拒 → 自检必须 FAIL；
    #   · 覆盖面型（删行 / 退回固定条数）→ 自检自己仍然全绿（它只测表里还有的行），**这类只能靠
    #     条数重算抓**：C 侧打印的条数偏离 Python 按原表算出的 25 即红。这正是「同源不等于同码」
    #     那条锁存在的理由——只验自检是否 FAIL 会漏掉「悄悄少测一半」。
    if "--red" in sys.argv:
        def mutate(tag, mutated, mode):
            d = os.path.join(_bootstrap.run_dir(), "spec_red")
            shutil.rmtree(d, ignore_errors=True)
            shutil.copytree(os.path.join(ROOT, "cc"), d)
            _ccsrc.write_mutation(d, mutated, CC_SRC, original=text)
            sp = os.path.join(d, "cc.c")
            binp = os.path.join(d, "cc_spec_red")
            rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", d, "-I",
                                 os.path.join(ROOT, "cpp", "c", "port_host"), "-o", binp, sp],
                                capture_output=True, text=True)
            if rb.returncode != 0:
                check("D 变异体构建成功：%s" % tag, False, rb.stderr[-200:])
                return
            rr = subprocess.run([binp], env=env, capture_output=True, text=True)
            out = rr.stdout + rr.stderr
            mm = re.search(r"HIR_L1_SELFTEST (\d+)/(\d+)", out)
            got = int(mm.group(2)) if mm else -1
            if mode == "fail":
                hit = (rr.returncode != 0) or ("HIR_L1_SELFTEST" in out and "FAIL" in out)
                check("D 红自证：%s → 行内合法样本被拒，自检必须红" % tag, hit, out[-260:])
            else:
                check("D 红自证：%s → 覆盖面缩水，条数必须偏离 %d（实得 %d）" % (tag, exp, got),
                      got != exp, out[-260:])

        # ① 语义型：把 LABEL 行允许的 tsrc 缩到空 → 该行合法样本必须被拒
        mutate("LABEL 行 ts 区间缩空",
               text.replace("{ \"LABEL\",  REC_KIND_LABEL,  TS_OK_LO, TS_OK_HI,",
                            "{ \"LABEL\",  REC_KIND_LABEL,  TY_SRC_ADT, TY_SRC_NONE,"), "fail")
        # ② 覆盖面型：删掉 EMPTY 行 → 自检自己仍全绿（只测剩下的行），必须靠条数重算抓
        mutate("删掉 EMPTY 行",
               text.replace('{ "EMPTY",  REC_KIND_EMPTY,  TS_OK_LO, TS_OK_HI, DOM_ZERO, DOM_ZERO, DOM_ZERO, ST_OK_LO, ST_OK_HI },',
                            ''), "count")
        # ③ 覆盖面型：把表驱动枚举退回固定条数 → 条数与表脱钩
        mutate("层 1 自检不再按表枚举（循环跑 0 次）",
               text.replace("for(int i=0;i<hir_spec_n();i++){",
                            "for(int i=0;i<1&&0;i++){", 1), "count")
        # ④ 语义型：把某行 A 域从 ZERO 放宽到 ANY → 「A 越界」用例消失，条数掉 1（也是覆盖面缩水）
        mutate("EMPTY 行 A 域放宽为 ANY",
               text.replace('{ "EMPTY",  REC_KIND_EMPTY,  TS_OK_LO, TS_OK_HI, DOM_ZERO, DOM_ZERO, DOM_ZERO, ST_OK_LO, ST_OK_HI },',
                            '{ "EMPTY",  REC_KIND_EMPTY,  TS_OK_LO, TS_OK_HI, DOM_ANY,  DOM_ZERO, DOM_ZERO, ST_OK_LO, ST_OK_HI },'),
               "count")

    print("HIR_SPEC_LOCK %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
