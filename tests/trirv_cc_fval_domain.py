#!/usr/bin/env python3
"""LOCK-FVAL-DOMAIN-01（M3.5 解封 B3-3b）：freg 值域设施地基。

## 它锁什么

B3-1/B3-2/B3-3a 分别落地了 F 算术/F 访存发射原语与 TF45 编码地基。
本笔锁住"值域设施"这一真缺口（ADR-56 :113 的 freg 分配 + 值搬运）：

1. **混合编号空间**：整数寄存器物理号 0..31（REGTAB/TPOOL 零改动），
   freg 虚拟号 64..95 = 64 + 物理 freg 0..31。同为 int，5 与 69 不再
   同形——整数号混入 freg 槽会被 trv_fidx 判据当场拒绝。
2. **8 槽 freg 分配器**：facq/frel/fin_fp，与 tri-gen 浮点槽位同口径；
   满池 return -1 不产记录，释放后可复用。
3. **三类值域严格发射包装**：算术/搬运/FCVT，只接 fval 虚拟号；
   FCVT 的混合方向（W: rd 整数/rs1 freg；F: rd freg/rs1 整数）由
   ITAB funct 判定，逆向混用即拒。

## 边界纪律

调用面封闭：包装只被 fval_selftest 调用；不动 load_mem/store_mem 类型分派
（保 float_guard 同类型 9-tryte 载体豁免面）；不进 eval/eval_bin/lex；
不解 fsem 算术拦截（属 D4/U1，须与端到端对拍同批做才有判据）。
期望值由 isa/trirv_isa.py:encode 独立复算，不照抄 C 表。

## 红自证手法

源码文本变异 → 证明真生效 → 重编译 → 跑自检探针必须红。
五变异：虚拟号基数改错、满池拒否删除、算术混用拒否删除、
FCVT 方向判定反转、固化期望值改错 1。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
sys.path.insert(0, os.path.join(ROOT, "isa"))
import trirv_isa as isa  # noqa: E402

# 与 C 侧 fval_selftest 期望表逐条对应；期望值由 isa.encode 独立复算。
# (opname, rd, rs1, rs2, imm)  —— 按三类表的实际字段填。
CASES = [
    ("FADD", 0, 1, 2, 0), ("FSUB", 7, 31, 15, 0),
    ("FMUL", 31, 0, 7, 0), ("FDIV", 15, 8, 24, 0),
    ("FLW", 0, 5, 0, 0), ("FLW", 31, 27, 0, 100),
    ("FSW", 0, 10, 15, -40), ("FSW", 0, 31, 0, 0),
    ("FCVT.W", 5, 3, 0, 0), ("FCVT.W.T", 10, 20, 0, 0),
    ("FCVT.F", 7, 13, 0, 0),
    # B4-a：F 比较固化组（rd 整数 / rs1,rs2 为物理 freg），与 C 侧 C[] 表对应
    ("FEQ", 0, 0, 1, 0), ("FLT", 5, 31, 0, 0), ("FLE", 31, 8, 24, 0),
]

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
    """取函数**定义**（跳过前向声明）到配平右花括号。
    U2 前置声明把 emit_*_v 的声明放在定义之前，旧做法用「下一个 \\nstatic」截断
    会把声明段当函数体，fidx 校验判据假红——与 eval_bin 锁的 fn_block 同类坑。"""
    i = text.find(signature)
    if i < 0:
        return ""
    while i >= 0:
        semi = text.find(";", i)
        brace = text.find("{", i)
        if brace >= 0 and (semi < 0 or brace < semi):
            break
        i = text.find(signature, i + len(signature))
    if i < 0:
        return ""
    j = text.find("{", i)
    if j < 0:
        return ""
    depth, k = 0, j
    while k < len(text):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[i:k + 1]
        k += 1
    return text[i:]


def audit(cc):
    """源码文本断言：不编译。"""
    check("1 混合编号判定存在", "#define TRV_FVAL_BASE 64" in cc
          and "trv_is_fval" in cc and "trv_fidx" in cc and "trv_fval" in cc)
    check("1 fidx 判据用区间（不是宽松解析）",
          "v>=TRV_FVAL_BASE && v<TRV_FVAL_BASE+32" in cc)
    check("1 fval 上下界判定", "i>=0&&i<32" in cc)
    check("2 8 槽 freg 池", "#define TRV_FVAL_CAP  8" in cc
          and "CG.FDN>=TRV_FVAL_CAP" in cc)
    for fn in ("facq", "frel", "fin_fp"):
        check("2 分配器 %s 定义存在" % fn,
              ("static int %s(" % fn in cc) or ("static void %s(" % fn in cc))
    for fn in ("emit_farith_v", "emit_flw_v", "emit_fsw_v", "emit_fcvt_v"):
        check("3 值域包装 %s 定义存在" % fn, "static int %s(" % fn in cc)
        body = func_body(cc, "static int %s(" % fn)
        check("3 %s 经 fidx 校验（非裸编号）" % fn, "trv_fidx(" in body)
    check("3 算术混用即拒", "if(d<0||a<0||b<0) return -1;" in cc)
    check("3 FCVT 方向由 funct 判定", "d->fu==5||d->fu==8" in cc and "d->fu!=7" in cc)
    check("3 FCVT rs2=0 字段打包", "rec_cpack(0,0,0)" in cc)
    check("3 无移位运算（自举 E 锁）",
          "<<" not in re.sub(r'/\*.*?\*/', '', func_body(cc, "static int emit_fcvt_v("), flags=re.S))
    # U2 契约演进：包装调用面从「仅自检」解封到 eval_bin（同类型四则的 raw↔freg
    # 闭环）。不是放宽计数，而是升级为结构性判据：裸原语仍封在定义/自检/包装内；
    # eval_bin 只接包装不接裸原语；其余生产面（eval/lex/fsem/load_mem）仍零调用。
    eb = func_body(cc, "static int eval_bin(")
    check("4 eval_bin 只接值域包装、裸 F 原语仍禁",
          all(k in eb for k in ("facq(", "emit_farith_v(", "emit_flw_v(", "emit_fsw_v("))
          and not any(k in eb for k in ("emit_frr(", "emit_flw(", "emit_fsw(")))
    # U3 契约演进：FCVT 经 emit_fcvt_raw 包装层接进生产面（eval_cast/eval_bin/
    # gen_init_at/初始化路径），包装内部才调裸原语 emit_fcvt_v。不是放宽计数，而是
    # 升级为结构性判据：裸原语只许在 emit_fcvt_raw 包装体与 fval_selftest 自检体内，
    # 全部生产面一律只接 emit_fcvt_raw、不得直接调裸 emit_fcvt_v（封闭链外扩一层，
    # 与 U2 算术包装同一口径）。
    raw_body = func_body(cc, "static int emit_fcvt_raw(")
    slf_body = func_body(cc, "static int fval_selftest(void){")
    nr, ns = raw_body.count("emit_fcvt_v("), slf_body.count("emit_fcvt_v(")
    check("4 emit_fcvt_v 裸调用只在包装体+自检体", nr == 2 and ns == 2,
          "raw=%d selftest=%d" % (nr, ns))
    check("4 fin_fp 调用面封闭（定义+自检）", cc.count("fin_fp(") <= 5,
          "实测 %d" % cc.count("fin_fp("))
    for fn in ("static int eval(", "static void lex(", "static int fsem(",
               "static void load_mem("):
        body = func_body(cc, fn)
        check("4 %s 未接值域包装" % fn,
              not any(k in body for k in ("facq(", "emit_farith_v(", "emit_fcvt_v(",
                                          "emit_flw_v(", "emit_fsw_v(")))
    # U3 新接生产面只许经包装层 emit_fcvt_raw，不得直接调任何裸 F 原语。
    for fn in ("static int eval_bin(", "static int eval_cast(",
               "static void gen_init_at(", "static void gen_init_list_node("):
        body = func_body(cc, fn)
        check("4 %s 未接裸 F 原语" % fn,
              not any(k in body for k in ("emit_fcvt_v(", "emit_frr(", "emit_flw(", "emit_fsw(")))
    check("5 TRV_FVAL_SELFTEST 入口在 main", "TRV_FVAL_SELFTEST" in cc)
    sb = func_body(cc, "static int fval_selftest(void){")
    check("5 自检存在", bool(sb))
    return sb


def check_expected(sb):
    """把 C 固化期望值与 isa.encode 独立复算逐位对拍。"""
    # 四类表：A {op,fd,fs1,fs2,want} / M {op,fd,base,imm,want} /
    #          V {op,rd,rs1,want} / C {op,rd,fs1,fs2,want}（B4-a 比较）
    a = re.findall(r'\{"(FADD|FSUB|FMUL|FDIV)",(-?\d+),(-?\d+),(-?\d+),(\d+)u\}', sb)
    m = re.findall(r'\{"(FLW|FSW)",(-?\d+),(-?\d+),(-?\d+),(\d+)u\}', sb)
    v = re.findall(r'\{"(FCVT\.[A-Z.]+)",(-?\d+),(-?\d+),(\d+)u\}', sb)
    c = re.findall(r'\{"(FEQ|FLT|FLE)",(-?\d+),(-?\d+),(-?\d+),(\d+)u\}', sb)
    check("6 固化期望表恰好 14 条（算术4+搬运4+转换3+比较3）",
          len(a) == 4 and len(m) == 4 and len(v) == 3 and len(c) == 3,
          "实测 %d/%d/%d/%d" % (len(a), len(m), len(v), len(c)))
    got = [(n, int(x), int(y), int(z), int(w)) for n, x, y, z, w in a + m]
    got += [(n, int(x), int(y), 0, int(w)) for n, x, y, w in v]   # 转换在比较之前（CASES 顺序）
    got += [(n, int(x), int(y), int(z), int(w)) for n, x, y, z, w in c]
    for k, (name, rd, rs1, rs2, imm) in enumerate(CASES):
        if name.startswith("FLW"):
            want = isa.encode(name, rd=rd, rs1=rs1, imm=imm)
        elif name.startswith("FSW"):
            want = isa.encode(name, rs2=rs2, rs1=rs1, imm=imm)
        elif name.startswith("FCVT"):
            want = isa.encode(name, rd=rd, rs1=rs1)
        elif name in ("FEQ", "FLT", "FLE"):
            want = isa.encode(name, rd=rd, rs1=rs1, rs2=rs2)
        else:
            want = isa.encode(name, rd=rd, rs1=rs1, rs2=rs2)
        check("6 %s 与 isa.encode 逐位一致" % name,
              k < len(got) and got[k][4] == want,
              "C=%s oracle=%d" % (got[k][4] if k < len(got) else None, want))


def probe(ccbin, envkey, expect, tag):
    e = dict(os.environ)
    e.pop("PYTHONPATH", None)
    e[envkey] = "1"
    r = subprocess.run([ccbin], env=e, capture_output=True, text=True)
    out = r.stdout + r.stderr
    check(tag, r.returncode == 0 and expect in out,
          "rc=%d, %s" % (r.returncode, out[-200:]))


def red_selfcheck(base):
    """五变异：证明真生效 → 重编译 → 探针必红。"""
    variants = [
        ("虚拟号基数改错 64→65", "#define TRV_FVAL_BASE 64", "#define TRV_FVAL_BASE 65"),
        ("满池拒否被删", "if(CG.FDN>=TRV_FVAL_CAP) return -1;", "if(0) return -1;"),
        # 变异需命中判据：只删 if 会被底层 emit_frr 的 fd<0 二次拦截（变异生效≠命中判据），
        # 故把 fidx 换算整段退化为裸透传——整数 5 号被当 f5 发出，自检的混用例必红。
        ("算术整数号混入未拒",
         "int d=trv_fidx(fd),a=trv_fidx(fs1),b=trv_fidx(fs2);",
         "int d=fd,a=fs1,b=fs2;"),
        ("FCVT 方向判定反转", "int f2i=(d->fu==5||d->fu==8);", "int f2i=(d->fu==7);"),
        ("固化期望值改错 1", "132348511u", "132348512u"),
    ]
    work = os.path.join(ROOT, "tmp", "fval_domain_red")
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
            check("红 %s：变异体编译失败亦为红" % tag, True, rb.stderr[-200:])
            continue
        e = dict(os.environ)
        e.pop("PYTHONPATH", None)
        e["TRV_FVAL_SELFTEST"] = "1"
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
    # B4-a 契约演进：fval_selftest 43→55（+12 = C 组 3 例×2 断言发射/编码 + 6 逆例），
    # 每例固化值由 check_expected 的 C 组独立 isa.encode 复算，非改数字过锁。
    probe(ccbin, "TRV_FVAL_SELFTEST", "FVAL_SELFTEST 55/55", "5 白盒自检 55/55 rc=0")
    probe(ccbin, "TRV_TF45ENC_SELFTEST", "TF45ENC_SELFTEST 22/22",
          "5 B3-3a TF45 编码自检 22/22 不回归")
    probe(ccbin, "TRV_FMEM_SELFTEST", "FMEM_SELFTEST 26/26",
          "5 B3-2 F 访存自检 26/26 不回归")
    probe(ccbin, "TRV_FCODE_SELFTEST", "FCODE_SELFTEST 18/18",
          "5 B3-1 F 算术自检 18/18 不回归")
    probe(ccbin, "TRV_FREG_SELFTEST", "FREG_SELFTEST 40/40",
          "5 F 寄存器面 40/40 不回归")
    if "--red" in sys.argv:
        red_selfcheck(base=cc)
    print("FVAL_DOMAIN_LOCK %s  %d PASS / %d FAIL" %
          ("OK" if not BAD else "FAIL", OK, BAD))
    raise SystemExit(1 if BAD else 0)


if __name__ == "__main__":
    main()
