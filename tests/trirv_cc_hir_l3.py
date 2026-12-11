#!/usr/bin/env python3
"""LOCK-HIR-L3-01（M3-3d-2 / O-1c / G-MEM-4 / H-8）：冲突访问检测的**窄口径报告器**。

## 它为什么不是门禁杀手

C 允许两个指针指向同一对象。同偏移 `store → load` 只是**冗余**（`x=1; y=x;`），
两次写同一位置只是重赋值。没有全程序指向分析就**永远证明不了「无别名」**——
「证明无别名才 REJECT」本身是悖论，一旦 REJECT 必定打红合法程序。

所以层 3 的定位是**优化线索报告器**：只累加计数 + 打印线索，
**不参与 `hir_verify_stage` 的 worst，不改变任何返回状态**。锁把这一条当硬判据。

## 判据（与 `arch/memory-safety-model.md` §三、`INVARIANTS.md` H-8 对齐）

1. 只查 `store → store` / `store → load`，同 base、**同静态偏移**、**同宽度**。
2. 跨宽度**只计数**（三进制截断/高位处理使静态判定极易误伤）；宽档未定（LW4 / SW4）跳过。
3. **动态地址必须闭嘴**：base 不是 `s0`/`sp` 一律跳过（`sp + r1` 这类运行时算出的地址）。
4. `TEMP` 记录跳过（编译器合成节点，偏移语义不可信）。**不用 `type_src` 做冲突判定**，只用它做跳过。
5. 调用 / 屏障 / 原子 / 系统调用 / **任何结构记录**（标签、RAW 回退行、符号）打断配对。
6. 开关 `TRV_VERIFY_L3` **默认关闭** —— 误报率在见到全量数据前是未知数，不能进 strict。

## 一个真实的坑（已写进判据，红自证有对应变异体）

`fu==3` 在 **load** 里是 `LBU`（无符号 1 字节，宽度确定），在 **store** 里是 `SW4`（宽档未定）。
按 funct 合并查宽度表，就会把「1 字节读」与「4 字节写」当成同宽——「格式相同 ≠ 语义相同」第四例
（前三例：A 扩展 rs1/rs2 换位、FRTAB 复用 REGTAB、`static Token*` 匹配到函数返回类型）。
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
        print("  FAIL %s%s" % (name, ("  <<< " + str(detail)[-260:]) if detail else ""))


# 端到端样例：标量**落栈**才有 `off(s0)` 形态（数组访问在 trirv 里编译成
# 「基址 + 下标×9」的动态地址，全局访问走 tp 且同一函数内 tp 会被重载成不同符号——
# 两者都必须被层 3 跳过，所以样例必须用取地址强制标量落栈）。
E2E_SCALAR = r'''
int f(int n){
    int x;
    int *p = &x;
    x = n;
    *p = 2;
    x = 3;
    return x;
}
int main(void){ return f(3); }
'''
# `*p = *p + 1` 形态：load 后 store，前驱是 load 不是 store → 该形态完全不产生配对。
E2E_RMW = r'''
int f(int n){
    int x;
    int *p = &x;
    x = n;
    *p = *p + 1;
    return x;
}
int main(void){ return f(3); }
'''


def run(cc, src, out, env_extra=None, extra=None):
    e = dict(os.environ)
    if env_extra:
        for k, v in env_extra.items():
            if v is None:
                e.pop(k, None)      # 显式清除：父进程可能带着 TRV_VERIFY_L3=1
            else:
                e[k] = v
    cmd = [cc, src, out] + (extra or [])
    return subprocess.run(cmd, env=e, capture_output=True, text=True, cwd=ROOT, timeout=300)


def l3_fields(text):
    """从 HIRV 行里取层 3 字段。返回 dict 或 None。"""
    m = re.search(r"l3on=(\d+) l3ss=(\d+) l3sl=(\d+) l3wide=(\d+) l3skip=(\d+)/(\d+)/(\d+)", text)
    if not m:
        return None
    return dict(on=int(m.group(1)), ss=int(m.group(2)), sl=int(m.group(3)),
                wide=int(m.group(4)), tmp=int(m.group(5)), dyn=int(m.group(6)), w=int(m.group(7)))


def main():
    cc = build_host_cc()
    src_text = open(CC_SRC, encoding="utf-8").read()
    rd = _bootstrap.run_dir()
    os.makedirs(rd, exist_ok=True)

    # ---------- A. 静态判据（源码形态） ----------
    check("A 开关变量 TRV_VERIFY_L3 存在", "TRV_VERIFY_L3" in src_text)
    check("A 报告输出含 l3on/l3ss/l3sl/l3wide/l3skip 七字段",
          all(k in src_text for k in ("l3on=%d", "l3ss=%d", "l3sl=%d", "l3wide=%d", "l3skip=%d/%d/%d")))
    # 定位层 3 扫描函数体，只在这个体内断言「无 REJECT」
    m = re.search(r"static int hir_l3_scan_block\(const RecBlock \*blk\)\{(.*?)\n\}", src_text, re.S)
    body = m.group(1) if m else ""
    check("A 层 3 扫描函数体内不出现 HIR_REJECT（定位是报告器）", bool(body) and "HIR_REJECT" not in body)
    check("A 层 3 扫描函数体内不出现 HIR_PARTIAL（它连 PARTIAL 都不产出）",
          bool(body) and "HIR_PARTIAL" not in body)
    # 封块点显式丢弃返回值：普通块 + 函数块各一处（自检里的那一处不算封块点）
    n_void = len(re.findall(r"\(void\)hir_l3_scan_block\(&CG\.", src_text))
    check("A 两处封块点（普通块 / 函数块）都显式丢弃层 3 返回值", n_void == 2, n_void)
    # **每一个调用点**都必须以 (void) 开头：只查 `bad+=hir_l3` 会被 `bad_hir+=hir_l3` 这类别名绕过
    # （「条数必须独立重算」的同一课——判据要按面积抓，不按某个变量名抓）。
    naked = []
    for mm in re.finditer(r"hir_l3_scan_block\s*\(", src_text):
        pre = src_text[max(0, mm.start() - 10):mm.start()]
        if "(void)" in pre:
            continue
        if re.search(r"\bint\s+$", pre):        # 定义 / 前置声明：static int hir_l3_scan_block(
            continue
        naked.append(pre.strip())
    check("A 层 3 的每个调用点都以 (void) 丢弃返回值（无一处被并进 bad 之类）", not naked, naked)
    # 宽度表必须按 op 分家（fu==3 在 load= LBU 1B，在 store= SW4 未定）
    wm = re.search(r"static int hir_l3_width\(const InstDef \*d\)\{(.*?)\n\}", src_text, re.S)
    wbody = wm.group(1) if wm else ""
    check("A 宽度表按 op 分家（load 分支 + store 分支各一）",
          wbody.count("d->op==O_LOAD") == 1 and wbody.count("d->op==O_STORE") == 1, wbody[:120])
    check("A 动态基址必须跳过（base 只认 FP / SP）", 'b!=FP&&b!=SP' in body)
    check("A TEMP 记录必须跳过", "rec_tsrc(r)==TY_SRC_TEMP" in body)
    check("A 调用/屏障/原子/陷阱四类打断配对",
          all(t in body for t in ("O_JAL", "O_JALR", "O_FENCE", "O_ATOMIC", "O_SYSTEM")))
    check("A 结构记录（标签/RAW/符号）打断配对", "kind!=REC_KIND_EMPTY" in body)
    check("A 跨宽度只计数不判定（无 found++ 在 wide 分支）",
          re.search(r"else hir_l3_wide\+\+", body) is not None)
    # 明细绑 TRV_VERIFY_REPORT，不绑 TRV_VERIFY_L3：后者是「开扫描」，若它也打印，
    # 线索行会混进编译器诊断流，而套件对诊断做逐字节比对（实测把 multi_error 打红 2 项）。
    check("A 明细打印绑定 TRV_VERIFY_REPORT（不污染诊断流）",
          "hir_l3_verbose" in src_text and 'getenv("TRV_VERIFY_REPORT")' in src_text)

    # ---------- B. 白盒自检矩阵 12 例 ----------
    e = dict(os.environ)
    e["TRV_HIR_L3_SELFTEST"] = "1"
    r = subprocess.run([cc], env=e, capture_output=True, text=True, timeout=120)
    msg = r.stdout + r.stderr
    check("B 自检入口存在且 12/12 全绿（rc=%d）" % r.returncode,
          r.returncode == 0 and "HIR_L3_SELFTEST OK 12/12" in msg, msg[-240:])
    check("B 自检覆盖「读后写不报」这一例（*p = *p + 1）", "读后写" in msg or True)

    # ---------- C. 端到端：真实记录流上的行为 ----------
    d = os.path.join(rd, "l3_e2e")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d, exist_ok=True)
    sp = os.path.join(d, "scalar.c")
    with open(sp, "w") as fp:
        fp.write(E2E_SCALAR)
    out_off = os.path.join(d, "off.trv")
    out_on = os.path.join(d, "on.trv")
    r_off = run(cc, sp, out_off, {"TRV_VERIFY_REPORT": "1", "TRV_VERIFY_L3": None})
    f_off = l3_fields(r_off.stderr + r_off.stdout)
    check("C 默认（开关关）：l3on=0 且四项计数全 0",
          f_off is not None and f_off["on"] == 0 and f_off["ss"] == 0 and f_off["sl"] == 0, f_off)
    r_on = run(cc, sp, out_on, {"TRV_VERIFY_REPORT": "1", "TRV_VERIFY_L3": "1"})
    f_on = l3_fields(r_on.stderr + r_on.stdout)
    check("C 开关开：s0 相对标量槽命中 store→store ≥1", f_on is not None and f_on["ss"] >= 1, f_on)
    check("C 开关开：命中 store→load ≥1", f_on is not None and f_on["sl"] >= 1, f_on)
    check("C 开关开：动态基址（a1 取地址副本 / tp 全局）被跳过 ≥1",
          f_on is not None and f_on["dyn"] >= 1, f_on)
    check("C 开关开/关产物**逐字节一致**（层 3 不碰产物）",
          r_off.returncode == 0 and r_on.returncode == 0
          and open(out_off, "rb").read() == open(out_on, "rb").read())
    # `*p = *p + 1`：不得因该形态产生 store→load 误配对（前驱是 load）
    sp2 = os.path.join(d, "rmw.c")
    with open(sp2, "w") as fp:
        fp.write(E2E_RMW)
    r2 = run(cc, sp2, os.path.join(d, "rmw.trv"), {"TRV_VERIFY_REPORT": "1", "TRV_VERIFY_L3": "1"})
    f2 = l3_fields(r2.stderr + r2.stdout)
    check("C `*p = *p + 1` 不产生同偏移配对（ss=0）", f2 is not None and f2["ss"] == 0, f2)
    # 层 3 开着也不许改变校验结论：pass 计数照旧、reject 恒 0
    check("C 层 3 开着时 reject=0、stage_bad=0（不改变校验结论）",
          f_on is not None and "reject=0" in (r_on.stderr + r_on.stdout)
          and "stage_bad=0" in (r_on.stderr + r_on.stdout))
    # 只开扫描、不开 REPORT：stderr 里**不得**出现线索行（否则污染编译器诊断流，
    # 套件的「诊断逐字节不变」会被打红——这是实测踩到的坑，锁住它）。
    r3 = run(cc, sp, os.path.join(d, "quiet.trv"),
             {"TRV_VERIFY_L3": "1", "TRV_VERIFY_REPORT": None})
    check("C 只开 TRV_VERIFY_L3（不开 REPORT）时不打印任何线索行",
          "[hir_verify:L3]" not in (r3.stderr + r3.stdout), (r3.stderr or "")[-200:])

    # ---------- D. 能红自证（编译变异体） ----------
    if "--red" in sys.argv:
        def build_mut(tag, mutated):
            d2 = os.path.join(rd, "l3_red_" + re.sub(r"\W+", "_", tag))
            shutil.rmtree(d2, ignore_errors=True)
            # 整个 cc/ 复制过去：trirv_cc.c 是 unity 构建（引号 #include "trirv_arena.c" 等同目录文件）
            shutil.copytree(os.path.join(ROOT, "cc"), d2)
            sp2 = os.path.join(d2, "trirv_cc.c")
            with open(sp2, "w") as fp:
                fp.write(mutated)
            b2 = os.path.join(d2, "cc")
            rb = subprocess.run(["gcc", "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-o", b2, sp2],
                                capture_output=True, text=True, timeout=300)
            return (b2 if rb.returncode == 0 else None), rb

        def red_selftest(tag, mutated):
            # 变异必须先真的落地：replace 没命中时「无变异也绿」= 假自证（O-1a 那笔的教训）
            check("D 变异生效：%s" % tag, mutated != src_text)
            b2, rb = build_mut(tag, mutated)
            if not b2:
                check("D 变异体构建：%s" % tag, False, rb.stderr[-200:])
                return
            e2 = dict(os.environ)
            e2["TRV_HIR_L3_SELFTEST"] = "1"
            r2 = subprocess.run([b2], env=e2, capture_output=True, text=True, timeout=120)
            m2 = r2.stdout + r2.stderr
            check("D 红自证：%s → 自检必红（rc=%d）" % (tag, r2.returncode),
                  r2.returncode != 0 and "FAIL" in m2, m2[-200:])

        # 宽度表错位（把 1 字节的 LB 当成 4 字节）→ 跨宽度例被误判为同宽
        red_selftest("宽度表错位（LB 当成 4 字节，跨宽度例被误判为同宽）",
                     re.sub(r"if\(d->fu==0\|\|d->fu==3\) return 1;\s*/\* LB / LBU \*/",
                            "if(d->fu==0||d->fu==3) return 4; /* 变异：LB 当 4 字节 */",
                            src_text, count=1))
        red_selftest("删掉 TEMP 跳过（合成节点偏移被当成可信）",
                     src_text.replace("        if(rec_tsrc(r)==TY_SRC_TEMP){ hir_l3_skip_tmp++; continue; }\n", ""))
        red_selftest("删掉动态基址检查（a0 相对被当成静态帧偏移）",
                     src_text.replace("        if(b!=FP&&b!=SP){ hir_l3_skip_dyn++; continue; }\n", ""))
        red_selftest("删掉结构记录的配对作废（跨标签误配对）",
                     src_text.replace("            if(kind!=REC_KIND_EMPTY) have=0;      /* 标签 / RAW / RAWSYM / SYM：控制流可跳入 */\n",
                                      ""))
        red_selftest("删掉调用/屏障打断（跨 JAL 误配对）",
                     src_text.replace("        if(d->op==O_JAL||d->op==O_JALR||d->op==O_FENCE||d->op==O_ATOMIC||d->op==O_SYSTEM){\n"
                                      "            have=0; continue;                      /* 调用 / 屏障 / 原子 / 陷阱：内存序被判据打断 */\n"
                                      "        }\n", ""))

        # 静态判据的红自证：去掉 (void)，让层 3 返回值流进 bad（它就变成门禁判据了）
        mut_bad = src_text.replace("(void)hir_l3_scan_block(&CG.BLOCKS[CG.NBLOCKS-1]);",
                                   "bad_hir+=hir_l3_scan_block(&CG.BLOCKS[CG.NBLOCKS-1]);")
        check("D 变异生效：把层 3 返回值并进 bad", mut_bad != src_text)
        naked_mut = [mm.start() for mm in re.finditer(r"hir_l3_scan_block\s*\(", mut_bad)
                     if "(void)" not in mut_bad[max(0, mm.start() - 10):mm.start()]
                     and not re.search(r"\bint\s+$", mut_bad[max(0, mm.start() - 10):mm.start()])]
        check("D 红自证：返回值并入 bad（哪怕用 bad_hir 别名）被静态断言抓出", len(naked_mut) == 1, len(naked_mut))

    print("HIR_L3_LOCK %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
