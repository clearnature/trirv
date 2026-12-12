#!/usr/bin/env python3
"""LOCK-FLOAT-LITERAL-01（M3.5 解封 B3-4/U1-0）：浮点常量折叠切断防御锁。

## 它锁什么

U1-0 是解封链的第一笔"防御笔"：浮点字面量此时仍被词法层 float_guard 拦着，
没有任何浮点 N_NUM 能到达 eval_bin，故本笔锁是**源码文本锁 + 变异命中判据**，
不冒充端到端行为锁。它钉死一条防御契约：

  eval_bin 的常量乘法强度削减（加法链展开，历史位置 :10794）在执行前必须先
  判定参与的操作数是否为浮点；只要 nm 或 vr 语义类型为浮点，立即切断优化，
  落到下方通用数值路径（U2 才在该路径接 emit_farith_v 做真正的 F 算术发射）。

理由：nm->numw 是 45-trit **位模式**，浮点常量若被当整数常量展开成加法链，
等于把 TF45 raw 当整数做加法 —— 静默错编。判据必须在 mul_chain_cost 之前。

## 为什么是文本锁

U1-0 阶段浮点字面量进不了 AST（词法 :1780/:1861 仍拒绝），无法编出浮点程序
来观测"是否被误折叠"。故红判据落在源码结构上；等 U1-1 解封字面量后，
端到端对拍由本套件的后续笔（float_guard 契约改写）承接。

## 红自证手法

源码文本变异 → 证明真生效 → **重跑 audit 必须命中对应断言**。
刻意不使用"变异体编译失败亦为红"的偷懒路径：每个变异都必须保持语法可编译，
只是让指向该语义的那条断言变红（变异生效 ≠ 变异命中判据）。
四变异：删整个双判据、删 vr 单判据、判据恒真、删整数加法链路径。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

BAD = 0
OK = 0

# 期望的强度削减浮点判据（实现必须逐字给出这段；变异它即命中断言 3）。
GUARD = ('num_fits_ll(nm)&&!type_is_float_t(expr_type_adt(nm))'
         '&&!type_is_float_t(expr_type_adt(vr))')


def check(tag, cond, detail=""):
    global BAD, OK
    if cond:
        OK += 1
    else:
        BAD += 1
        print("FAIL %s%s" % (tag, ("  << " + str(detail)[-260:]) if detail else ""))


def func_body(text, signature):
    i = text.find(signature)
    if i < 0:
        return ""
    j = text.find("\nstatic ", i + len(signature))
    return text[i:j if j > 0 else len(text)]


def audit(cc, acc=None):
    def ck(tag, cond, detail=""):
        if acc is not None:
            acc.append((tag, bool(cond)))
        else:
            check(tag, cond, detail)

    body = func_body(cc, "static int eval_bin(Node*n,int d0){")
    ck("1 eval_bin 函数体存在", bool(body))
    ck("2 常量乘法强度削减分支存在",
       '!strcmp(op,"*")&&(n->l->k==N_NUM||n->r->k==N_NUM)' in body)
    ck("3 浮点判据存在（nm 与 vr 双判，切断加法链）", GUARD in body,
       "期望片段未出现")
    ip, ic = body.find(GUARD), body.find("mul_chain_cost(c)")
    ck("4 浮点判据在强度削减之前（先判后削）", ip >= 0 and ic > ip,
       "guard@%d mul_chain@%d" % (ip, ic))
    ck("5 判据走唯一类型视图 expr_type_adt",
       "expr_type_adt(nm)" in body and "expr_type_adt(vr)" in body)
    ck("6 整数常量折叠路径保留（不误伤整数）",
       "mul_const_into(d,a" in body and "num_fits_ll(nm)" in body)
    # U2 契约演进：同类型浮点四则已解封进 eval_bin；U1-0 的边界只要求浮点不走
    # **整数常量折叠**（上面 1~6 判据），不再禁止接 F 发射。这里反转断言，防止
    # 把合法解封误判成回退；整数折叠路径仍由第 6 项钉死。
    ck("7 U1-0 边界演进：eval_bin 已接 emit_farith_v（U2 解封，整数折叠仍在第 6 项）",
       "emit_farith_v" in body)
    return body


def probe_int(ccbin):
    """整数侧行为探针：强度削减（a*7 展开加法链）结果必须仍为 21。"""
    d = _bootstrap.run_dir()
    cf = os.path.join(d, "fl_int.c")
    trv = os.path.join(d, "fl_int.trv")
    with open(cf, "w") as f:
        f.write("int main(void){ int a = 3; return a * 7; }")
    e = dict(os.environ)
    e.pop("PYTHONPATH", None)
    r = subprocess.run([ccbin, "-I", "cpp/c/port", os.path.relpath(cf, ROOT),
                        os.path.relpath(trv, ROOT)], cwd=ROOT, env=e,
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0 or not os.path.exists(trv):
        return "整数编译失败 rc=%d %s" % (r.returncode, r.stderr.strip()[:120])
    got = subprocess.run([VM, trv], cwd=ROOT, capture_output=True,
                         text=True, timeout=60).returncode
    return None if got == 21 else "整数 VM exit=%r want=21" % got


def probe(ccbin, envkey, expect, tag):
    e = dict(os.environ)
    e.pop("PYTHONPATH", None)
    e[envkey] = "1"
    r = subprocess.run([ccbin], env=e, capture_output=True, text=True)
    out = r.stdout + r.stderr
    check(tag, r.returncode == 0 and expect in out,
          "rc=%d, %s" % (r.returncode, out[-200:]))


def red_selfcheck(base):
    """四变异：真生效 → 重跑 audit → 必命中对应断言（不靠编译失败偷懒）。"""
    specs = [
        ("删整个浮点双判据", GUARD, "num_fits_ll(nm)", ["3 浮点判据存在"]),
        ("删 vr 单判据", "&&!type_is_float_t(expr_type_adt(vr))", "",
         ["3 浮点判据存在", "5 判据走唯一类型视图"]),
        ("判据恒真（!type_is_float_t→!1）",
         "!type_is_float_t(expr_type_adt(nm))", "!1",
         ["3 浮点判据存在", "5 判据走唯一类型视图"]),
        ("删整数加法链路径（误伤整数）", "mul_const_into(d,a", "MUL_GONE(",
         ["6 整数常量折叠路径保留"]),
    ]
    for tag, old, new, want_fail in specs:
        mutated = base.replace(old, new, 1)
        check("红 %s：变异真生效" % tag, mutated != base)
        if mutated == base:
            continue
        acc = []
        audit(mutated, acc)
        failed = [t for t, ok in acc if not ok]
        hit = any(any(w in t for t in failed) for w in want_fail)
        check("红 %s：命中判据" % tag, hit, "失败项=%r" % failed)


def main():
    cc = open(CC_SRC, encoding="utf-8").read()
    audit(cc)
    ccbin = build_host_cc()
    why = probe_int(ccbin)
    check("整数侧常量折叠行为不回归（3*7=21）", why is None, why or "")
    # B4-a 契约演进：fval_selftest 43→55（+12 = F 比较 C 组 3 例×2 断言 + 6 逆例），
    # 固化值由 trirv_cc_fval_domain.py 的 C 组 isa.encode 独立复算，非改数字过锁。
    probe(ccbin, "TRV_FVAL_SELFTEST", "FVAL_SELFTEST 55/55", "白盒 FVAL 55/55 不回归")
    probe(ccbin, "TRV_TF45ENC_SELFTEST", "TF45ENC_SELFTEST 22/22", "白盒 TF45 22/22 不回归")
    probe(ccbin, "TRV_FMEM_SELFTEST", "FMEM_SELFTEST 26/26", "白盒 FMEM 26/26 不回归")
    probe(ccbin, "TRV_FCODE_SELFTEST", "FCODE_SELFTEST 18/18", "白盒 FCODE 18/18 不回归")
    probe(ccbin, "TRV_FREG_SELFTEST", "FREG_SELFTEST 40/40", "白盒 FREG 40/40 不回归")
    if "--red" in sys.argv:
        red_selfcheck(base=cc)
    print("FLOAT_LITERAL_LOCK %s  %d PASS / %d FAIL" %
          ("OK" if not BAD else "FAIL", OK, BAD))
    raise SystemExit(1 if BAD else 0)


if __name__ == "__main__":
    main()
