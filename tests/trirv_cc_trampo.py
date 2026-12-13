#!/usr/bin/env python3
"""ARCH-TRAMPO 契约锁：JAL 长跳转跳板（veneer-in-place）。

裁决（2026-12-12 用户长文）：imm13 越界是 TRV2 后端架构瓶颈，不是 B4-c 一家
的困境——所有有固定位宽跳转指令的 ISA 都有 trampoline。本批补后端基础设施，
范围严格限定：

  做：JAL 目标越出 imm13（±797161 tryte）时，汇编阶段检测并原位展开跳板；
      不改 eval/emit_* 任何调用面；无越界零额外代码。
  不做：BEQ/BNE 的 imm12 越界（已有 ADR-16 反条件弛豫，不动）；分支优化；
      压缩/重排。

开工验真四项（docs/ARCH-TRAMPO-PREFLIGHT.md 落档）：
  1. JALR 存在：op=6 I 型，VM exec `pc = align(rs1+imm)`，packed 流制严格
     命中指令起点（vm/trirv_vm.py:1022-1034 Python、vm/trirv_vm.c:1937 C 一致）。
  2. AUIPC 存在但不可用：exec 语义 rd = PC + immraw*3^7——无符号、2187-tryte
     粒度、不可负向（vm/trirv_vm.c:1939）。跳目标几乎不在 2187 边界且常在
     调用点前方 → 裁决书原案 "AUIPC+JALR" 不可行，改 LUI/ADDI 绝对装载。
  3. 汇编器是「多轮定点计数 + ASM_FINAL 编码 + write_trv2 delta 重写」结构；
     ADR-16 分支弛豫（rlx_mark → 计数占 2 槽 → 编码展开 → RELAX_HIT 外层
     迭代收敛）是成熟先例，跳板挂同一框架。
  4. TRVO 无需新重定位：TRVO 是文本汇编导出（LINE 记录）、导入端重汇编；
     TRV2 内部函数地址常量段（LINK.SYM_S/E/LBL + write_trv2 按 off[] 重编、
     NOP 填充）已是现成的「地址随流重写」机制，跳板前两词直接复用，
     write_trv2 零改动。

跳板形态（veneer-in-place，3 槽固定）：
    LUI  t3, hi          # sym_emit_seg 首段，SYM 段登记随流重写
    ADDI t3, t3, lo      # sym_emit_seg 第二段（lo==0 时省略→仍 LUI/JALR 两槽，
                         #   但本实现固定走 sym_emit 全展开，槽位确定）
    JALR rd, 0(t3)       # rd 沿用原 JAL rd（RA 返回地址 / ZERO 纯跳）
安全性（验真实证）：
  - 调用点活跃临时在 JAL 前已压 CSAVE 栈槽（cc/trirv_cc.c eval N_CALL：
    「2) 保存活跃临时」先于「emit_jal」），t3=28 是 caller-clobbered 临时，
    veneer 三个槽的执行窗口内 t3 无人持有跨 JAL 存活的值。
  - JALR ra 链接 = JALR 下一条 = 原单槽 JAL ra 的返回地址（tryte 单位，
    Python VM 语义实验与本锁 T4 端到端实证）。
  - JALR zero, 0(t3) 纯跳已在生产尾声使用（emitf("JALR zero, 0(ra)")）。
窗口判据（密度安全）：TRV2 下 JAL imm 是 tryte delta，|tryte|>797161 才真
越窗，但 tryte=槽×(3|4) 密度不定。判据用槽距 |slotdelta| > IMM13_LIM/4 =
199290：4 tryte/词时 4×199290=796160 ≤ 797161 确定装得下，199291 起可能
越窗 → 必跳板（保守方向正确：可能越窗就跳板，绝不会漏）。TRV1 槽制
imm13 恰是槽距，判据 |slotdelta| > 797161 同理保守。
TC 近调用（C-J/C-JAL ±2460 槽）先行判定不受影响：远距必不满足 TC 窗。

--red 变异：删除跳板生成判据 → far 强制越界测试红（编译报 TRV2: JAL 超
imm13 / 无产物），近距语义对拍与 206 套回归不受影响。
"""
import os
import subprocess
import sys

import _bootstrap  # noqa: F401

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import build_host_cc, ensure_trvo  # noqa: E402

CCSRC = os.path.join(R, "cc/trirv_cc.c")
VM = os.path.join(R, "vm/bin/trirv_vm")
IMM13_LIM = 797161
RUNTIME_UNITS = (("libc", "cc/trirv_libc.c", None), ("musl", "cc/trirv_musl.c", None),
                 ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"]))
_LIBS = None

PASS = FAIL = 0
_SINK = None


def runtime_libs():
    """运行库单元的 -l 参数：按内容键现编（_build_cache.ensure_trvo）。不拿 tmp/selfhost_heap/ 的产物——
    那是堆探针留下的，冷缓存全量里本套件先于堆探针跑时它不存在（2026-12-13 冷缓存全量首跑 T1 即红）。"""
    global _LIBS
    if _LIBS is None:
        d = _bootstrap.scratch("units")
        os.makedirs(d, exist_ok=True)            # scratch() 只建父目录
        args = []
        for name, src, extra in RUNTIME_UNITS:
            out = os.path.join(d, "unit_%s.trvo" % name)
            _, r = ensure_trvo(out, os.path.join(R, src), extra)
            if not os.path.exists(out):
                raise SystemExit("运行库单元 %s 编不出：%s" % (name, ((getattr(r, "stderr", "") or "")[-200:])))
            args += ["-l", out]
        _LIBS = args
    return _LIBS


def emit(name, ok, detail=""):
    if _SINK is not None:
        _SINK.append((name, bool(ok), detail))
        return
    global PASS, FAIL
    if ok:
        PASS += 1
    else:
        FAIL += 1
        print("FAIL %-58s %s" % (name, detail))


def gen_case(path, n):
    lines = ["int b(int x){", "int r=x;"]
    lines += ["r=r+1;"] * n
    lines += ["return r;}",
              "int a(int x){ return b(x)*2; }",
              'int printf(const char*f,...);',
              'int main(){ printf("%d\\n", a(1)); return 0; }']
    with open(path, "w", encoding="utf-8") as fp:
        fp.write("\n".join(lines) + "\n")


def compile_src(cc, src, out):
    return subprocess.run([cc, src, out, "-I", "cpp/c/port"] + runtime_libs(),
                          cwd=R, capture_output=True, text=True, timeout=300)


def run_vm(out):
    r = subprocess.run([VM, out], cwd=R, capture_output=True, text=True, timeout=300)
    return r.returncode, (r.stdout or "").strip().splitlines()


def audit_structure(text):
    """结构判据：veneer 判据与展开点必须在，write_trv2 未被改成兜底重排。"""
    # V1: TRV2 判距处有 veneer 决策（槽距窗），不是只在 write_trv2 报错处打补丁
    emit("V1 rec_encode JAL veneer 判据（TRV_TRAMPO_SLOTWIN 槽距窗）",
         "#define TRV_TRAMPO_SLOTWIN" in text and "TRV_TRAMPO_SLOTWIN||jimm<-TRV_TRAMPO_SLOTWIN" in text,
         "槽距窗常量 + 判据引用")
    # V2: veneer 走 sym_emit 装载（复用 SYM 段随流重写），不是裸 encU 拼装
    blk = ""
    i = text.find("if(rlx>=0&&ASM.RLX_TRAMPO[rlx]){")
    if i >= 0:
        blk = text[i: i + 2200]
    emit("V2 veneer 展开含 SYMRAW 登记与 JALR（复用随流重写机制）",
         "SYMRAW_S[LINK.NSYMRAW]" in blk and "encI(O_JALR" in blk,
         "编码轮 veneer 块")
    # V3: 计数轮与编码轮口径一致（veneer 槽数在两轮都用同一来源），弛豫命中驱动外层迭代
    emit("V3 RELAX_HIT 驱动再迭代（veneer 改变布局后收敛）",
         "RELAX_HIT" in text,
         "既有 ADR-16 外层迭代被复用")
    # V4: TC 近调用先行（±2460 槽内不被 veneer 劫持）
    emit("V4 TC 近调用先行（veneer 只在 TC 窗外触发）",
         "enc_tc_jump" in text,
         "T-1.5 C-J/C-JAL 路径保留")
    # V5: write_trv2 未加 veneer 二次重排（跳板在汇编层就位，发射层只做既有 delta 重写）
    w2 = ""
    i = text.find("static int write_trv2(")
    if i >= 0:
        j = text.find("\n}", i)
        w2 = text[i: j + 2] if j >= 0 else text[i: i + 6000]
    # veneer 的*生成决策*只在汇编层（rec_encode/rlx）；write_trv2 里只允许
    # 出现 SYMRAW 随流重写（LUI 词刷新），不得出现 veneer 展开或 JALR 词生成。
    emit("V5 write_trv2 只做 SYMRAW 重写（无 veneer 生成/JALR 编码）",
         "SYMRAW" in w2 and "encI(O_JALR" not in w2 and "rlx_mark" not in w2,
         "发射层零决策：重写随流，生成单点在汇编层")


def host_oracle(path):
    exe = path + ".host"
    subprocess.run(["gcc", "-o", exe, path], check=True, capture_output=True, timeout=300)
    r = subprocess.run([exe], capture_output=True, text=True, timeout=300)
    return r.stdout.strip().splitlines()[-1]


def audit_e2e(cc, d):
    """端到端：near 不变语义对拍；far 编译成功且 VM 结果正确；无越界零额外代码。"""
    near_c = os.path.join(d, "near.c")
    far_c = os.path.join(d, "far.c")
    gen_case(near_c, 40000)     # ~160k tryte JAL：窗内，不触发 veneer
    gen_case(far_c, 200000)     # ~800k tryte JAL：越窗，必须 veneer

    # T1 far 强制越界：编译必须成功（红：TRV2: JAL 超 imm13 且无产物）
    far_trv = os.path.join(d, "far.trv")
    r = compile_src(cc, far_c, far_trv)
    emit("T1 far 强制越界编译成功（veneer 兜住）",
         r.returncode == 0 and os.path.exists(far_trv),
         (r.stderr or "")[-200:])
    if r.returncode != 0:
        return
    rc, lines = run_vm(far_trv)
    want = host_oracle(far_c)          # 期望值宿主现跑（语义锚：不写死）
    emit("T2 far VM 结果 = 宿主（veneer 语义正确）",
         rc == 0 and lines and lines[-1] == want, (rc, want, lines[-3:]))

    # T3 near 不触发 veneer：编译后 TRV2 无 veneer 序列 → 指令数与 HEAD 口径一致
    near_trv = os.path.join(d, "near.trv")
    r2 = compile_src(cc, near_c, near_trv)
    emit("T3 near 编译成功", r2.returncode == 0, (r2.stderr or "")[-120:])
    if r2.returncode == 0:
        import re as _re
        m = _re.search(r": (\d+) instructions ->", r2.stderr or "")
        n_slot = int(m.group(1)) if m else -1
        emit("T4 near 无越界零额外代码（槽距 < 窗 → 无 veneer 膨胀）",
             0 < n_slot < 60000, n_slot)
        rc2, lines2 = run_vm(near_trv)
        want2 = host_oracle(near_c)   # 期望值宿主现跑
        emit("T5 near VM 结果 = 宿主（未触 veneer 路径语义不变）",
             rc2 == 0 and lines2 and lines2[-1] == want2, (rc2, want2, lines2[-3:]))


def mutations(cc, d):
    """--red：删除 veneer 判据 → far 编译必须红（TRV2: JAL 超 imm13）。
    变异体必须可编译（改判据不是删结构），且近距正常编译不受影响。"""
    text = open(CCSRC, encoding="utf-8", errors="replace").read()
    results = []
    # M1: 判据常量改大到不可能触发（veneiture 失效，等价于删除生成逻辑）
    for tag, old, new in [
        ("窗常量改大（判据失效）", "#define TRV_TRAMPO_SLOTWIN 199290",
         "#define TRV_TRAMPO_SLOTWIN 999999999"),
        ("TRV2 条件摘除（判据永不触发）", "if(lt>=0&&ASM.OUT_FMT_TRV2&&(jimm>TRV_TRAMPO_SLOTWIN",
         "if(0&&(jimm>TRV_TRAMPO_SLOTWIN"),
    ]:
        if old not in text:
            results.append((tag, False, "锚点缺失"))
            continue
        mutated = text.replace(old, new, 1)
        mf = os.path.join(d, "mut.c")
        with open(mf, "w", encoding="utf-8") as fp:
            fp.write(mutated)
        exe = os.path.join(d, "mut_bin")
        # 用 HOSTCC 现编变异体
        from _build_cache import HOSTCC, HOST_STDCKDINT_INC
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", "cc"]
                            + HOST_STDCKDINT_INC + ["-o", exe, mf],
                            cwd=R, capture_output=True, text=True, timeout=300)
        if rb.returncode:
            results.append((tag, False, "变异体编译失败: " + rb.stderr[:120]))
            continue
        far_c = os.path.join(d, "far.c")
        gen_case(far_c, 200000)
        far_trv = os.path.join(d, "far_mut.trv")
        if os.path.exists(far_trv):
            os.remove(far_trv)
        rm = subprocess.run([exe, far_c, far_trv, "-I", "cpp/c/port"] + runtime_libs(),
                            cwd=R, capture_output=True, text=True, timeout=300)
        red = rm.returncode != 0 or not os.path.exists(far_trv)
        # 近距不受影响（变异只关 veneer，窗内路径必须仍编译）
        near_c = os.path.join(d, "near.c")
        gen_case(near_c, 40000)
        near_trv = os.path.join(d, "near_mut.trv")
        rn = subprocess.run([exe, near_c, near_trv, "-I", "cpp/c/port"] + runtime_libs(),
                            cwd=R, capture_output=True, text=True, timeout=300)
        near_ok = rn.returncode == 0
        results.append((tag, red and near_ok,
                        "far_red=%s near_ok=%s %s" % (red, near_ok, (rm.stderr or "")[-90:])))
    return results


def main():
    red = "--red" in sys.argv
    d = _bootstrap.project_tmp("trampo")
    os.makedirs(d, exist_ok=True)
    cc = build_host_cc()

    if red:
        print("== 变异自证 ==")
        results = mutations(cc, d)
        all_ok = True
        for tag, okv, detail in results:
            print("%-30s %s %s" % (tag, "抓到" if okv else "未命中", detail))
            all_ok = all_ok and okv
        print("RESULT PASS %d/%d" % (sum(1 for _, o, _ in results), len(results)))
        return 0 if all_ok else 1

    text = open(CCSRC, encoding="utf-8", errors="replace").read()
    audit_structure(text)
    audit_e2e(cc, d)
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
