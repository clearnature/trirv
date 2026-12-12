#!/usr/bin/env python3
"""LOCK-FREG-EMIT-01（M3.5 解封 B3-1 地基笔）：freg 发射原语 + F 算术机器码逐位自检。

## 它锁什么

B3 验真结论：F 编码层（ITAB / asm_line freg_ck / VM / rec_encode）本来就是齐的，
真缺口是「代码生成期没有 freg 语义的发射原语」——`emit_rr` 收整数 TPOOL 编号，
对 fmt=0 的 FADD 虽能编出字，但传入整数编号时语义错位（格式相同 ≠ 字段语义相同）。
B3-1 只建地基，不碰 eval/TPOOL/fsem 拦截：

1. **`emit_frr` 原语**：只接 F 算术族（ITAB op=19）、freg 编号必须 0..31、
   非法返回 -1 且**不产出记录**；字段打包 rd=fd / rs1=fs1 / rs2=fs2。
2. **机器码自检**：`TRV_FCODE_SELFTEST=1` 走 rec_encode，把 6 组边界寄存器号
   （FADD/FSUB/FMUL/FDIV × f0/f31/中间值）与权威 `isa/trirv_isa.py:encode` 逐位对拍；
   另有 5 组越界 + 1 组非 F opcode 必须被拒。
3. **调用面封闭**：`emit_frr` 调用点只有 fcode_selftest——地基笔不得偷偷接进
   eval_bin（那需要 B3-2/B3-3 的值域与字面量基础设施，提前接就静默错编）。

## 红自证手法

源码文本变异 → 证明变异真生效（str.replace 前后不同）→ 重编译 → 跑自检探针必须红。
四种变异分别打字段打包、越界校验、opcode 白名单、固化期望值——对应四类最容易
「看起来对、实际编错」的事故。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
import trirv_isa as isa
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")

# 与 C 侧 fcode_selftest 期望表逐条对应；期望值由 isa.encode 独立复算，不照抄 C 表。
CASES = [("FADD", 0, 0, 0), ("FADD", 31, 31, 31), ("FADD", 5, 28, 30),
         ("FSUB", 0, 31, 17), ("FMUL", 15, 7, 23), ("FDIV", 31, 0, 15)]

BAD = 0
OK = 0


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


def audit(cc):
    """源码文本断言：返回 [(tag, bool, detail)]，不编译。"""
    body = func_body(cc, "static int emit_frr(const char*op,int fd,int fs1,int fs2){")
    check("1 emit_frr 定义存在", bool(body))
    if body:
        check("1 只接 F 算术族(op=19)", "d->op!=19" in body)
        check("1 freg 三操作数都在 0..31", "fd<0||fd>31||fs1<0||fs1>31||fs2<0||fs2>31" in body)
        check("1 非法返回 -1", "return -1" in body)
        check("1 字段打包 rd=fd/rs1=fs1", "rec_bpack(fd,fs1)" in body)
        check("1 字段打包 rs2=fs2", "rec_cpack(fs2,0,0)" in body)
        check("1 合成 F 指令标 TY_SRC_NA", "TY_SRC_NA" in body)
        check("1 无文本回退（不会用整数名编 F 指令）", "regname(" not in body)
    ncall = cc.count("emit_frr(")
    # B3-3b 新增 emit_farith_v 值域包装（只接 fval 虚拟号），它是封闭链路的合法一层：
    # 1 定义 + 3 自检调用 + 1 值域包装调用。包装本身仍只在 fval 自检里，不进生产面。
    check("2 emit_frr 调用面封闭（1 定义 + 3 自检 + 1 值域包装）", ncall == 5, "实测 %d" % ncall)
    check("2 emit_farith_v 只经值域包装转调（不裸用整数号）",
          "int d=trv_fidx(fd),a=trv_fidx(fs1),b=trv_fidx(fs2);" in cc
          and "return emit_frr(op,d,a,b);" in cc)
    ev = func_body(cc, "static int eval_bin(")
    # U2 契约演进：同类型浮点四则解封，eval_bin 接 **值域包装** emit_farith_v；
    # 裸原语 emit_frr 仍禁（防整数号直接进 freg 字段的静默错编）。地基口径不降：
    # 只放行 fidx 校验后的包装层，不放行裸原语。
    check("2 eval_bin 只接 emit_farith_v 值域包装、裸 emit_frr 仍禁",
          "emit_frr(" not in ev and "emit_farith_v(" in ev)
    check("3 TRV_FCODE_SELFTEST 入口在 main", "TRV_FCODE_SELFTEST" in cc)
    sb = func_body(cc, "static int fcode_selftest(void){")
    check("3 自检存在", bool(sb))
    return sb


def check_expected(sb):
    """把 C 固化的期望值与 isa.encode 的独立复算逐位对拍。"""
    pairs = re.findall(r'\{"(FADD|FSUB|FMUL|FDIV)",(\d+),(\d+),(\d+),(\d+)u\}', sb)
    check("4 C 期望表恰好 6 条", len(pairs) == 6, "实测 %d" % len(pairs))
    got = {}
    for name, fd, fs1, fs2, want in pairs:
        got[(name, int(fd), int(fs1), int(fs2))] = int(want)
    for name, fd, fs1, fs2 in CASES:
        want = isa.encode(name, rd=fd, rs1=fs1, rs2=fs2)
        check("4 %s f%d,f%d,f%d 与 ISA 逐位一致" % (name, fd, fs1, fs2),
              got.get((name, fd, fs1, fs2)) == want,
              "C=%s ISA=%u" % (got.get((name, fd, fs1, fs2)), want))


def probe(ccbin, envkey, expect, tag):
    e = dict(os.environ)
    e.pop("PYTHONPATH", None)
    e[envkey] = "1"
    r = subprocess.run([ccbin], env=e, capture_output=True, text=True)
    out = r.stdout + r.stderr
    check(tag, r.returncode == 0 and expect in out,
          "rc=%d, %s" % (r.returncode, out[-200:]))


def red_selfcheck(base):
    """四种变异：证明真生效 → 重编译 → 探针必红。"""
    variants = [
        ("字段打包换位 rs1/rs2", "rec_bpack(fd,fs1)", "rec_bpack(fs1,fd)"),
        ("越界上界 31→32", "fd<0||fd>31||fs1<0||fs1>31||fs2<0||fs2>31",
         "fd<0||fd>32||fs1<0||fs1>31||fs2<0||fs2>31"),
        ("opcode 白名单 19→11（放进整数 ADD）", "d->op!=19", "d->op!=11"),
        ("固化期望值被改错 1", '{"FADD",0,0,0,129140182u}', '{"FADD",0,0,0,129140183u}'),
    ]
    work = os.path.join(ROOT, "tmp", "freg_emit_red")
    for tag, old, new in variants:
        mutated = base.replace(old, new, 1)
        check("红 %s：变异真生效" % tag, mutated != base)
        if mutated == base:
            continue
        shutil.rmtree(work, ignore_errors=True)
        shutil.copytree(os.path.join(ROOT, "cc"), work)
        with open(os.path.join(work, "trirv_cc.c"), "w", encoding="utf-8") as f:
            f.write(mutated)
        outbin = os.path.join(work, "cc_red")
        rb = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I",
                             os.path.join(ROOT, "cpp", "c", "port_host"),
                             "-o", outbin, os.path.join(work, "trirv_cc.c")],
                            capture_output=True, text=True)
        if rb.returncode != 0:
            check("红 %s：变异体编译成功" % tag, False, rb.stderr[-200:])
            continue
        e = dict(os.environ)
        e.pop("PYTHONPATH", None)
        e["TRV_FCODE_SELFTEST"] = "1"
        r = subprocess.run([outbin], env=e, capture_output=True, text=True)
        out = r.stdout + r.stderr
        check("红 %s：自检必红" % tag, r.returncode != 0 or "FAIL" in out,
              "rc=%d, %s" % (r.returncode, out[-220:]))
    shutil.rmtree(work, ignore_errors=True)


def main():
    cc = open(CC_SRC, encoding="utf-8").read()
    sb = audit(cc)
    check_expected(sb)
    ccbin = build_host_cc()
    probe(ccbin, "TRV_FCODE_SELFTEST", "FCODE_SELFTEST 18/18",
          "3 白盒自检 18/18 rc=0")
    probe(ccbin, "TRV_FREG_SELFTEST", "FREG_SELFTEST 40/40",
          "3 既有 F 寄存器面 40/40 不回归")
    if "--red" in sys.argv:
        red_selfcheck(cc)
    print("FREG_EMIT_LOCK %s  %d PASS / %d FAIL" %
          ("OK" if not BAD else "FAIL", OK, BAD))
    raise SystemExit(1 if BAD else 0)


if __name__ == "__main__":
    main()
