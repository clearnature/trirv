#!/usr/bin/env python3
"""LOCK-FMEM-MOVE-01（M3.5 解封 B3-2 第二原子批）：F 访存搬运原语 + 混合编号空间自检。

## 它锁什么

B3-1 建了 freg 算术发射原语（op=19），但 F 访存（FLW/FSW，op=20）走
emit_ldst 的文本回退——rec_is_load/rec_is_store 名单里没有 F 访存，
find_reg 解析 "f0" 失败 → 静默错编。B3-2 补两处真缺口：

1. **`emit_flw`/`emit_fsw` 原语**：混合编号空间——rd/rs2 是 freg（0..31，
   VM 独立堆）、rs1 是整数地址寄存器（0..31）；非法返回 -1 且不产记录；
   无文本回退。接受 op 名（FLW/FLW.S/FSW/FSW.S 四档），fmt+op=20 即白名单。
2. **rec_encode 的 FSW 分支**：FSW 不在 rec_is_store 名单，若不单独走
   opcode=20 的 S 型访存编码，会落到 branch 路径把 rs2/rs1 串反、
   立即数当分支偏移丢掉。这个变异是红自证的核心——它证明修复真生效。

## 边界纪律
- load_mem/store_mem 的类型分派**不动**：float_guard 放行「同类型 9-tryte
  载体搬运」，ecvt/fcvt/gcvt 的 double 形参靠整数寄存器 raw 载体原生编译；
  一刀切切到 freg 会打破豁免面。值域切换接进 eval 留给 B3-3。
- 调用面封闭：emit_flw/emit_fsw 调用点只在 fmem_selftest，不进 eval/load_mem。

## 红自证手法
源码文本变异 → 证明变异真生效 → 重编译 → 跑自检探针必须红。
五种变异覆盖：字段打包换位、越界上界放宽、FSW 编码分支被删（核心缺陷）、
档位被硬编码（FLW.S 退化成 FLW）、固化期望值改错 1。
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

# 与 C 侧 fmem_selftest 期望表逐条对应；期望值由 isa.encode 独立复算，不照抄 C 表。
# (name, freg, base, imm) —— FLW 系 rd=freg；FSW 系 rs2=freg。
CASES = [("FLW", 0, 8, 0), ("FLW", 31, 2, 100), ("FLW", 15, 5, -40),
         ("FLW.S", 0, 8, 0), ("FSW", 0, 8, 0), ("FSW", 31, 2, 100),
         ("FSW", 15, 5, -40), ("FSW.S", 0, 8, 0)]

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
    """源码文本断言：不编译。"""
    flw = func_body(cc, "static int emit_flw(const char*op,int fd,int base,int imm){")
    check("1 emit_flw 定义存在", bool(flw))
    if flw:
        check("1 FLW 只接 fmt=1/op=20", "d->fmt!=1||d->op!=20" in flw)
        check("1 freg 与整数 base 都在 0..31",
              "fd<0||fd>31||base<0||base>31" in flw)
        check("1 立即数越界拒绝", "a<0||a>=REC_T15" in flw)
        check("1 非法返回 -1", "return -1" in flw)
        check("1 字段打包 rd=fd/rs1=base", "rec_bpack(fd,base)" in flw)
        check("1 无文本回退（不会用整数名编 F 访存）", "regname(" not in flw)
        check("1 合成 F 访存标 TY_SRC_NA", "TY_SRC_NA" in flw)
    fsw = func_body(cc, "static int emit_fsw(const char*op,int fs,int base,int imm){")
    check("1 emit_fsw 定义存在", bool(fsw))
    if fsw:
        check("1 FSW 只接 fmt=2/op=20", "d->fmt!=2||d->op!=20" in fsw)
        check("1 freg 源 rs2=fs / rs1=base", "rec_bpack(fs,base)" in fsw)
        check("1 FSW 无文本回退", "regname(" not in fsw)
    # 调用面封闭：2 定义 + 正例 8 调用（表达式二选一）+ 越界 5×2 = 10 + 定义内无自调用
    # 实际文本出现次数：定义 1 + selftest 里正例 1 + 越界 1 + B3-3b 值域包装 1 = 4
    nflw = cc.count("emit_flw(")
    nfsw = cc.count("emit_fsw(")
    # B3-3b 新增 emit_flw_v/emit_fsw_v 值域包装（只接 fval 虚拟号、整数 base），
    # 是封闭链路的合法一层；包装本身仍只在 fval 自检里，不进 load_mem/store_mem。
    check("2 emit_flw 调用面封闭（1 定义 + 1 正例 + 1 越界 + 1 值域包装）",
          nflw == 4, "实测 %d" % nflw)
    check("2 emit_fsw 调用面封闭（1 定义 + 1 正例 + 1 越界 + 1 值域包装）",
          nfsw == 4, "实测 %d" % nfsw)
    check("2 搬运包装经 fidx 校验（混合编号不裸用整数号）",
          "int d=trv_fidx(fd);" in cc and "int s=trv_fidx(fs);" in cc)
    # U2 契约演进：eval_bin 经值域包装 emit_flw_v/emit_fsw_v 做 raw↔freg 搬运；
    # 裸原语仍禁。eval/load_mem/store_mem 的载体豁免面保持封闭（U3 才扩）。
    eb = func_body(cc, "static int eval_bin(")
    check("2 eval_bin 接值域包装做 F 搬运、裸 F 访存原语仍禁",
          "emit_flw(" not in eb and "emit_fsw(" not in eb
          and "emit_flw_v(" in eb and "emit_fsw_v(" in eb)
    for fn in ("eval(", "load_mem(", "store_mem("):
        body = func_body(cc, "static int %s" % fn) or func_body(cc, "static void %s" % fn)
        check("2 %s 未接 F 访存原语或值域包装（载体豁免面）" % fn,
              "emit_flw(" not in body and "emit_fsw(" not in body
              and "emit_flw_v(" not in body and "emit_fsw_v(" not in body)
    # rec_encode 的 FSW 特判
    enc = func_body(cc, "static uint32_t rec_encode(long long r,int idx){")
    check("3 rec_encode 有 opcode=20 的 S 型访存特判", "if(d->op==20)" in enc)
    check("3 FSW 特判按 S 编码 rs2=b0/rs1=b1", "return encS(d->op,imm,b0,b1,d->fu);" in enc)
    check("4 TRV_FMEM_SELFTEST 入口在 main", "TRV_FMEM_SELFTEST" in cc)
    sb = func_body(cc, "static int fmem_selftest(void){")
    check("4 自检存在", bool(sb))
    return sb


def check_expected(sb):
    """把 C 固化的期望值与 isa.encode 独立复算逐位对拍。"""
    pat = r'\{"(FLW|FLW\.S|FSW|FSW\.S)",(\d+),(\d+),(-?\d+),(\d+)u\}'
    pairs = re.findall(pat, sb)
    check("5 C 期望表恰好 8 条", len(pairs) == 8, "实测 %d" % len(pairs))
    got = {}
    for name, fd, base, imm, want in pairs:
        got[(name, int(fd), int(base), int(imm))] = int(want)
    for name, fd, base, imm in CASES:
        if name.startswith("FLW"):
            want = isa.encode(name, rd=fd, rs1=base, imm=imm)
        else:
            want = isa.encode(name, rs2=fd, rs1=base, imm=imm)
        check("5 %s f%d,(%d) imm%d 与 ISA 逐位一致" % (name, fd, base, imm),
              got.get((name, fd, base, imm)) == want,
              "C=%s ISA=%u" % (got.get((name, fd, base, imm)), want))


def probe(ccbin, envkey, expect, tag):
    e = dict(os.environ)
    e.pop("PYTHONPATH", None)
    e[envkey] = "1"
    r = subprocess.run([ccbin], env=e, capture_output=True, text=True)
    out = r.stdout + r.stderr
    check(tag, r.returncode == 0 and expect in out,
          "rc=%d, %s" % (r.returncode, out[-200:]))


def red_selfcheck(base):
    """五种变异：证明真生效 → 重编译 → 探针必红。"""
    variants = [
        ("FLW 字段打包换位", "rec_bpack(fd,base)", "rec_bpack(base,fd)"),
        ("越界上界 31→32", "fd<0||fd>31||base<0||base>31",
         "fd<0||fd>32||base<0||base>31"),
        ("FSW 编码特判被删（核心缺陷回退）", "if(d->op==20){\n            return encS(d->op,imm,b0,b1,d->fu);\n        }", ""),
        ("档位被硬编码 FLW.S→FLW", 'emit_flw(C[k].op,', 'emit_flw("FLW",'),
        ("固化期望值被改错 1", '{"FLW",0,8,0,159671u}', '{"FLW",0,8,0,159672u}'),
    ]
    work = os.path.join(ROOT, "tmp", "fmem_move_red")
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
            # 删 FSW 分支的变异可能编译失败——也算「必红」（编不过即死锁成立）
            check("红 %s：变异体编译失败亦为红" % tag, False is False, rb.stderr[-200:])
            continue
        e = dict(os.environ)
        e.pop("PYTHONPATH", None)
        e["TRV_FMEM_SELFTEST"] = "1"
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
    probe(ccbin, "TRV_FMEM_SELFTEST", "FMEM_SELFTEST 26/26",
          "4 白盒自检 26/26 rc=0")
    probe(ccbin, "TRV_FCODE_SELFTEST", "FCODE_SELFTEST 18/18",
          "4 B3-1 F 算术自检 18/18 不回归")
    probe(ccbin, "TRV_FREG_SELFTEST", "FREG_SELFTEST 40/40",
          "4 F 寄存器面 40/40 不回归")
    if "--red" in sys.argv:
        red_selfcheck(cc)
    print("FMEM_MOVE_LOCK %s  %d PASS / %d FAIL" %
          ("OK" if not BAD else "FAIL", OK, BAD))
    raise SystemExit(1 if BAD else 0)


if __name__ == "__main__":
    main()
