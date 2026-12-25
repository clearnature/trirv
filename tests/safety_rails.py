#!/usr/bin/env python3
"""ADR-57 防御性编码约束门禁：把 MISRA C:2025 / SEI CERT C / NASA JPL 的关键规则
焊成机械可检的物理约束（少而硬，不制造假门禁）。

与既有设施互补、不重复：所有权双向核对归 cc_ownership_lock.py；
零浮点/禁移位/类型串与行数棘轮归 selfhost_std_lock.py；
ASan/UBSan 归 run_all_tests.py --san。本锁只管 ADR-57 §二新增的 R-1/R-2/R-3/R-4/R-7。

--red：每条规则都做「变异真生效 → 命中判据」双验，杜绝假绿。
"""
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401

R = _bootstrap._R
CCSRC = os.path.join(R, "cc/cc.c")
# SPLIT-CC：R-2/R-1/R-3 需覆盖 unity 内已从 cc/cc.c 迁出的连续片段（保持原 cc.c 扫描面的基线 5：
# cc.c 4 + lex/lex_pp.c 的 skip；不引入从未在 cc.c 文本内的 arena.c/type.c/hir.c 等独立文件）。
CC_MODS = [os.path.join(R, "cc", "lex", "lex_pp.c"),
           os.path.join(R, "cc", "cg", "trirv_isa.h"),
           os.path.join(R, "cc", "cg", "be_asm.c"),
           os.path.join(R, "cc", "cg", "be_tvo.c"),
           os.path.join(R, "cc", "cg", "be_obj.c"),
           os.path.join(R, "cc", "cg", "be_float.c"),
           os.path.join(R, "cc", "cg", "be_obj_write.c"),
           os.path.join(R, "cc", "driver", "be_runtime.c"),
           os.path.join(R, "cc", "driver", "cc_driver.c"),
           os.path.join(R, "cc", "cg", "be_shared.h"),
           os.path.join(R, "cc", "cg", "be_cg_types.h"),
           os.path.join(R, "cc", "cg", "be_link_types.h"),
           os.path.join(R, "cc", "cg", "be_cg_state.c"),
           os.path.join(R, "cc", "cg", "be_cg_record_emit.c"),
           os.path.join(R, "cc", "cg", "be_cg_eval.c"),
           os.path.join(R, "cc", "cg", "be_cg_hir.c"),
           os.path.join(R, "cc", "hir", "hir_loader.h"),
           os.path.join(R, "cc", "hir", "hir_loader.c"),
           os.path.join(R, "cc", "hir", "hir_gen.c"),
           os.path.join(R, "cc", "opt", "opt_pass.c"),
           os.path.join(R, "cc", "opt", "peephole.c"),
           os.path.join(R, "cc", "fe_c", "fe_c.c")]


def cc_source():
    return "\n".join(open(p, encoding="utf-8", errors="replace").read()
                      for p in [CCSRC] + CC_MODS if os.path.isfile(p))
PASS = FAIL = 0
_SINK = None


def emit(name, ok, detail=""):
    global PASS, FAIL
    if _SINK is not None:
        _SINK.append((name, ok))
        return
    if ok:
        PASS += 1
        print("PASS %s" % name)
    else:
        FAIL += 1
        print("FAIL %s: %s" % (name, detail[:200]))


def no_comments(src):
    return re.sub(r"/\*.*?\*/", "", src, flags=re.S)


def audit(src, counts=None):
    nc = no_comments(src)

    # R-1 JPL：禁 setjmp/longjmp（控制流必须线性可分析）。零容忍。
    calls = re.findall(r"(?<![A-Za-z0-9_])(?:setjmp|longjmp)\s*\(", nc)
    emit("R-1 禁 setjmp/longjmp 调用（JPL 控制流线性）", not calls, str(calls[:5]))

    # R-2 JPL：只统计 goto **目标**标签的定义（case/default 不算，避免口径偏宽假红）。
    # 基线 5（预处理错误清理路径，ADR-57 登记豁免），只降不升。
    tgts = set(re.findall(r"\bgoto\s+([A-Za-z_]\w*)\s*;", nc))
    defs = re.findall(r"(?m)^\s*([A-Za-z_]\w*)\s*:\s*$", nc)
    labels = [d for d in defs if d in tgts]
    emit("R-2 goto 目标标签棘轮 ≤ 5（JPL，基线 5 处登记豁免）", len(labels) <= 5,
         "实测 %d" % len(labels))

    # R-3 CERT MEM01-C：free(p) 后同一语句内不得再用 p（UAF 最典型的机检形态）。
    # 严格口径基线 0 → 零容忍。跨语句的局部变量 free 后立即 return 不算违例（不假红）。
    bad = []
    for m in re.finditer(r"\bfree\s*\(\s*([A-Za-z_]\w*(?:\[[^\]]+\])?)\s*\)", nc):
        p = m.group(1)
        # m.end() 停在 ')' 之后，紧接的分号要跳过，否则 split(';') 得到空串 → 变异打不中（假绿教训）
        rest = nc[m.end():m.end() + 120].lstrip("; \t").split(";", 1)[0]
        if "return" in rest:
            continue
        # 尾部词边界不可省：否则 prog 会命中 progcap 前缀（实测假红）
        if re.search(r"(?<![=\w])" + re.escape(p) + r"(?!\w)(?!\s*=)", rest):
            bad.append((p, rest[:60]))
    emit("R-3 CERT MEM01-C：free 后同一语句不得再用指针（基线 0）", not bad, str(bad[:5]))

    # R-4 MISRA Rule 1.2：构建告警棘轮 ≤ 2（当前 2 处 C23 扩展告警存量）。
    # 清零后按 ADR-57 §四升级为 -Werror 恒 0 断言。
    if counts is not None:
        emit("R-4 构建告警棘轮 ≤ 2（MISRA 1.2，升级 -Werror 前的机检）",
             counts <= 2, "实测 warning %d" % counts)

    # R-7（JPL Rule 1）不在此硬断言：纯文本正则会把「普通指针解引用后算术」(*out)+=
    # 误判成函数指针算术——宁可少一条，不造假门禁。需 clang-tidy 类型信息后另批接入。


def warning_count():
    """用与构建一致的 gnu11 严格档做语法检查，统计告警行（不看错误：错误另有门禁）。"""
    r = subprocess.run(["cc", "-std=gnu11", "-O1", "-fsyntax-only", "-I", os.path.join(R, "cc"), CCSRC],
                       cwd=R, capture_output=True, text=True, timeout=180)
    return len([l for l in r.stderr.splitlines() if "warning:" in l])


def red_selfcheck(base):
    specs = [
        ("注入 longjmp", "static int in_tpool", "longjmp(env,1); static int in_tpool",
         "R-1 禁 setjmp/longjmp"),
        ("新增 goto 目标+标签", "static int in_tpool",
         "goto newlbl;\nnewlbl:\nstatic int in_tpool", "R-2 goto 目标标签棘轮"),
        ("注入 free 后使用", "static int in_tpool",
         "free(p); fprintf(stderr,\"%s\",p); static int in_tpool", "R-3 CERT MEM01-C"),
    ]
    for tag, old, new, want in specs:
        mut = base.replace(old, new, 1)
        emit("红 %s：变异真生效" % tag, mut != base)
        if mut == base:
            continue
        acc = []
        global _SINK
        _SINK = acc
        audit(mut, counts=0)       # 隔离 R-4，只验本条
        _SINK = None
        emit("红 %s：命中判据（%s）" % (tag, want),
             any(want in n and not ok for n, ok in acc))
    acc = []
    _SINK = acc
    audit(base, counts=0)
    _SINK = None
    emit("红 基线未变异时判据全绿（非恒红）", all(ok for _, ok in acc))


def main():
    global _SINK
    base = cc_source()
    if "--red" in sys.argv:
        red_selfcheck(base)
        print("\n--red 变异自证：%d PASS / %d FAIL" % (PASS, FAIL))
        return 1 if FAIL else 0
    audit(base, warning_count())
    print("\n%d PASS / %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
