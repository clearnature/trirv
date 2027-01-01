#!/usr/bin/env python3
"""ARCH-TRAMPO 契约锁：JAL 长跳转跳板（veneer-in-place）。

裁决（2026-12-12 用户长文）：imm13 越界是 TRV2 后端架构瓶颈，不是 B4-c 一家
的困境——所有有固定位宽跳转指令的 ISA 都有 trampoline。本批补后端基础设施，
范围严格限定：

  做：JAL 目标越出 imm13（±797161 tryte）时，汇编阶段检测并原位展开跳板；
      不改 eval/emit_* 任何调用面；无越界零额外代码。
  不做：BEQ/BNE 的 imm12 越界（已有 ADR-16 反条件弛豫，不动）；重写 TC 压缩算法。
      本锁覆盖既有 TRV_COMPACT=1 与 veneer 的交互，但不把 slot/tryte 编址混成同一语义。

开工验真四项（docs/ARCH-TRAMPO-PREFLIGHT.md 落档）：
  1. JALR 存在：op=6 I 型，VM exec `pc = align(rs1+imm)`，packed 流制严格
     命中指令起点（vm/py/vm.py:1022-1034 Python、vm/c/vm.c:1937 C 一致）。
  2. AUIPC 存在但不可用：exec 语义 rd = PC + immraw*3^7——无符号、2187-tryte
     粒度、不可负向（vm/c/vm.c:1939）。跳目标几乎不在 2187 边界且常在
     调用点前方 → 裁决书原案 "AUIPC+JALR" 不可行，改 LUI/ADDI 绝对装载。
  3. 汇编器是「多轮定点计数 + ASM_FINAL 编码 + write_trv2 delta 重写」结构；
     ADR-16 分支弛豫（rlx_mark → 计数占 2 槽 → 编码展开 → RELAX_HIT 外层
     迭代收敛）是成熟先例，跳板挂同一框架。
  4. TRVO 无需新重定位：TRVO 是文本汇编导出（LINE 记录）、导入端重汇编；
     TRV2 内部函数地址常量段（LINK.SYM_S/E/LBL + write_trv2 按 off[] 重编、
     NOP 填充）已是现成的「地址随流重写」机制，跳板前两词直接复用，
     write_trv2 零改动。

跳板占位（5 个发射槽）：LUI t3,hi / 可重写的地址低段 / JALR rd,0(t3) / 剩余 NOP。
在非压缩 TRV2 下，初始低段为零时可省写 ADDI（实际流地址也按 slot×4）；
压缩 TRV2 下低段槽必须预留，即使编码阶段算出零，write_trv2 仍会按真实 tryte 偏移重写。
若省掉该槽，目标 slot 恰为 2187 的倍数时，slot×4 的低段为零但压缩后 off[slot]%2187 可非零，
跳板无法补回地址低段（DEF-TRAMPO-LO-01）。
安全性（验真实证）：
  - 调用点活跃临时在 JAL 前已压 CSAVE 栈槽（cc/cc.c eval N_CALL：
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

--red 变异：M1/M2 摘除跳板判据 → far 强制越界红、near 保持可编；M3 恢复 lo==0 省槽
→ packed 对齐探针错值、非压缩控制仍正确。M3 四前置：锚唯一、编译成功、变异编译器及 `.trv` 不同、指定语义断言红。
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys

import _bootstrap  # noqa: F401
import _ccsrc

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
sys.path.insert(0, os.path.join(R, "isa"))
from _build_cache import (HOSTCC, HOST_STDCKDINT_INC, build_host_cc, ensure_trvo,
                          unity_deps)  # noqa: E402
import isa as isa  # noqa: E402

CCSRC = os.path.join(R, "cc/cc.c")
CC_MODS = [os.path.join(R, "cc/cg/trirv_isa.h"),
           os.path.join(R, "cc/cg/be_asm.c"),
           os.path.join(R, "cc/cg/be_tvo.c"),
           os.path.join(R, "cc/cg/be_obj.c"),
           os.path.join(R, "cc/cg/be_float.c"),
           os.path.join(R, "cc/cg/be_obj_write.c"),
           os.path.join(R, "cc/driver/be_runtime.c"),
           os.path.join(R, "cc/driver/cc_driver.c"),
           os.path.join(R, "cc/cg/be_cg_state.c"),
           os.path.join(R, "cc/cg/be_cg_record_emit.c"),
           os.path.join(R, "cc/cg/be_cg_eval.c"),
           os.path.join(R, "cc/cg/be_cg_hir.c"),
           os.path.join(R, "cc/hir/hir_loader.h"),
           os.path.join(R, "cc/hir/hir_loader.c"),
           os.path.join(R, "cc/hir/hir_gen.c"),
           os.path.join(R, "cc/opt/opt_pass.c"),
           os.path.join(R, "cc/opt/peephole.c"),
           os.path.join(R, "cc/fe_c/fe_c.c")]
CC_LEX = os.path.join(R, "cc/lex/lex_pp.c")
VM = os.path.join(R, "vm/bin/trirv_vm")
IMM13_LIM = 797161
RUNTIME_UNITS = (("libc", "cc/libc.c", None), ("musl", "cc/musl.c", None),
                 ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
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


def gen_low_segment_case(path, nfunc=2187, fill=200000):
    """2187 个远调用目标。返回值各不相同，每个目标固定 5 槽：步长与 2187 互质。
    编译时用 TRV_MAP 断言确有目标槽号是 2187 的倍数，再用 tryte 流确认实际低段非零。"""
    lines = ['int printf(const char *fmt, ...);']
    lines += ["int lo_t%d(int x);" % j for j in range(nfunc)]
    lines += ["int lo_sum(int x){", "    int s=0;"]
    lines += ["    s=s+lo_t%d(x);" % j for j in range(nfunc)]
    lines += ["    return s;", "}", "int lo_fill(int x){"]
    lines += ["    x=x+1;"] * fill
    lines += ["    return x;", "}"]
    for j in range(nfunc):
        rem = 164 + j               # 每个目标有唯一返回偏移；四个 ADDI 均在压缩窗外
        imm = []
        for k in range(4):
            rest_min = 41 * (3 - k)
            v = min(1093, rem - rest_min)
            if v < 41:
                raise AssertionError((j, rem, imm, v))
            imm.append(v)
            rem -= v
        if rem:
            raise AssertionError((j, imm, rem))
        lines.append("int lo_t%d(int x){ x=x+%d; x=x+%d; x=x+%d; x=x+%d; return x; }"
                     % ((j,) + tuple(imm)))
    lines.append('int main(void){ printf("%d\\n",lo_sum(1)); return 0; }')
    with open(path, "w", encoding="utf-8") as fp:
        fp.write("\n".join(lines) + "\n")


def compile_src(cc, src, out, extra_env=None):
    env = dict(os.environ)
    if extra_env:
        for key, value in extra_env.items():
            if value is None:
                env.pop(key, None)
            else:
                env[key] = value
    return subprocess.run([cc, src, out, "-I", "cpp/c/port"] + runtime_libs(),
                          cwd=R, capture_output=True, text=True, timeout=900, env=env)


def compile_with_map(cc, src, out, map_out, extra_env=None):
    """把 TRV_MAP 直接写入本次运行专属的项目 tmp 文件。"""
    env = dict(extra_env or {})
    env["TRV_MAP"] = map_out
    os.makedirs(os.path.dirname(map_out), exist_ok=True)
    if os.path.exists(map_out):
        os.remove(map_out)
    return compile_src(cc, src, out, env)


def audit_low_segment_map(map_path, trv_path, nfunc=2187):
    """目标步长固定 5 槽；证明命中槽 0 mod 2187，实际 packed 地址低段非零。"""
    slots = {}
    with open(map_path, encoding="utf-8") as fp:
        for line in fp:
            p = line.split()
            if len(p) == 2 and p[0].startswith("lo_t"):
                slots[p[0]] = int(p[1])
    missing = ["lo_t%d" % j for j in range(nfunc) if "lo_t%d" % j not in slots]
    if missing:
        return False, "TRV_MAP 缺目标标签 %s" % missing[:3]
    seq = [slots["lo_t%d" % j] for j in range(nfunc)]
    steps = sorted({b - a for a, b in zip(seq, seq[1:])})
    if steps != [5]:
        return False, "目标槽步长 %s（预期固定 5）" % steps
    aligned = [(j, seq[j]) for j in range(nfunc) if seq[j] % 2187 == 0]
    if len(aligned) != 1:
        return False, "目标 slot%%2187==0 数量 %d（预期 1）" % len(aligned)
    j, slot = aligned[0]
    raw = open(trv_path, "rb").read()
    if raw[:4] != b"TRV2":
        return False, "目标镜像不是 TRV2"
    ntryte = struct.unpack_from("<I", raw, 8)[0]
    stream = list(raw[16:16 + ntryte])
    offsets = isa.stream_offsets(stream)
    if slot < 0 or slot >= len(offsets):
        return False, "目标槽 %d 超过 packed 流长度 %d" % (slot, len(offsets))
    actual = offsets[slot]
    if (slot * 4) % 2187 != 0 or actual % 2187 == 0:
        return False, "目标 t%d：slot=%d 实际 tryte=%d（需 slot 低段为零、packed 低段非零）" % (j, slot, actual)
    return True, "t%d slot=%d（slot*4%%2187=0），packed tryte=%d（低段 %d）" % (j, slot, actual, actual % 2187)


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
    # V6: packed TRV2 下，slot*4 的低段为零时仍预留 ADDI 槽，供真实 off[] 重写。
    emit("V6 压缩 veneer lo==0 仍预留可重写 ADDI 槽",
         "if(lo || (ASM.OUT_FMT_TRV2&&tc_compact())){" in text,
         "缺少压缩 TRV2 的低段占位")
    # V7: 发射器只刷新预留词，不用改变槽数来修复低段。
    emit("V7 SYMRAW 重写更新 veneer 低段词",
         "PGW(e0+1)=encI(O_OPIMM,(int)lo,28,0,28);" in w2,
         "write_trv2 低段重写锚")


def host_oracle(path):
    exe = path + ".host"
    subprocess.run([HOSTCC, "-o", exe, path], check=True, capture_output=True, timeout=300)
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

    # DEF-TRAMPO-LO-01：压缩流里 target slot 是 2187 的倍数时，编码阶段 slot*4 的 lo=0，
    # 但 packed tryte 偏移可有非零低段。所有目标各返回不同值，保证错跳不会偶然得到相同结果。
    lo_c = os.path.join(d, "low_segment.c")
    gen_low_segment_case(lo_c)
    lo_want = host_oracle(lo_c)
    lo_trv = os.path.join(d, "low_segment_compact.trv")
    lo_map = _bootstrap.scratch("trampo_map", "low_segment_compact.map")
    if os.path.exists(lo_trv):
        os.remove(lo_trv)
    if os.path.exists(lo_map):
        os.remove(lo_map)
    rc = compile_with_map(cc, lo_c, lo_trv, lo_map, {"TRV_COMPACT": "1"})
    aligned, detail = (False, "未编译")
    if rc.returncode == 0 and os.path.exists(lo_trv) and os.path.exists(lo_map):
        aligned, detail = audit_low_segment_map(lo_map, lo_trv)
    emit("T6 packed 目标槽命中低段边界（slot%2187=0，off%2187!=0）",
         rc.returncode == 0 and aligned, detail or (rc.stderr or "")[-180:])
    if rc.returncode == 0 and os.path.exists(lo_trv):
        rc3, lines3 = run_vm(lo_trv)
        emit("T7 TRV_COMPACT=1 2187 个远调用目标与宿主一致",
             rc3 == 0 and lines3 == [lo_want], (rc3, lo_want, lines3[-3:]))

    plain_trv = os.path.join(d, "low_segment_plain.trv")
    if os.path.exists(plain_trv):
        os.remove(plain_trv)
    rp = compile_src(cc, lo_c, plain_trv, {"TRV_COMPACT": None, "TRV_MAP": None})
    if rp.returncode == 0 and os.path.exists(plain_trv):
        rc4, lines4 = run_vm(plain_trv)
        emit("T8 非压缩 veneer 控制组与宿主一致",
             rc4 == 0 and lines4 == [lo_want], (rc4, lo_want, lines4[-3:]))
    else:
        emit("T8 非压缩 veneer 控制组编译成功", False, (rp.stderr or "")[-180:])


def read_source():
    return _ccsrc.read_unity(CCSRC)


def mutations(cc, d):
    """--red：删除 veneer 判据 → far 编译必须红（TRV2: JAL 超 imm13）。
    变异体必须可编译（改判据不是删结构），且近距正常编译不受影响。"""
    text = read_source()
    results = []
    import re as _re

    def build_mut(tag, old, new):
        md = os.path.join(d, "mut_" + _re.sub(r"\W+", "_", tag))
        shutil.rmtree(md, ignore_errors=True)
        for dep in unity_deps(CCSRC):
            dep_rel = os.path.relpath(dep, R)
            dst = os.path.join(md, dep_rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(dep, dst)
        hits = []
        for dep in unity_deps(CCSRC):
            dep_rel = os.path.relpath(dep, R)
            if open(os.path.join(md, dep_rel), encoding="utf-8", errors="replace").read().count(old) == 1:
                hits.append(dep_rel)
        if len(hits) != 1:
            return None, "锚点在 %d 个文件各出现 1 次" % len(hits)
        mf = os.path.join(md, hits[0])
        mt = open(mf, encoding="utf-8").read()
        with open(mf, "w", encoding="utf-8") as fp:
            fp.write(mt.replace(old, new, 1))
        exe = os.path.join(md, "mut_bin")
        rb = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                            + ["-I", os.path.join(md, "cc"), "-o", exe, os.path.join(md, "cc", "cc.c")],
                            cwd=R, capture_output=True, text=True, timeout=600)
        if rb.returncode or not os.path.exists(exe):
            return None, "变异体编译失败: " + (rb.stderr or "")[-180:]
        return exe, ""

    # M1: 判据常量改大到不可能触发（veneiture 失效，等价于删除生成逻辑）
    for tag, old, new in [
        ("窗常量改大（判据失效）", "#define TRV_TRAMPO_SLOTWIN 199290",
         "#define TRV_TRAMPO_SLOTWIN 999999999"),
        ("TRV2 条件摘除（判据永不触发）", "if(lt>=0&&ASM.OUT_FMT_TRV2&&(jimm>TRV_TRAMPO_SLOTWIN",
         "if(0&&(jimm>TRV_TRAMPO_SLOTWIN"),
    ]:
        exe, err = build_mut(tag, old, new)
        if exe is None:
            results.append((tag, False, err))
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
    # M3：低段槽不得按编码阶段的 lo==0 省略。严格四前置：锚唯一、变异编译成功、变异编译器不同，
    # 同一锁样例的 packed 产物不同且目标地址前置成立，最后断言 VM 结果变异前正确、变异后错误。
    old = "if(lo || (ASM.OUT_FMT_TRV2&&tc_compact())){"
    tag = "M3 压缩 veneer 低段槽恒占（目标 lo 编码为零但 packed lo 非零）"
    if text.count(old) != 1:
        results.append((tag, False, "锚出现 %d 次（应为 1）" % text.count(old)))
        return results
    mut_cc, err = build_mut(tag, old, "if(lo){")
    if mut_cc is None:
        results.append((tag, False, "变异体编译失败（不算红）: " + err))
        return results
    def sha(path):
        h = hashlib.sha256()
        with open(path, "rb") as fp:
            for block in iter(lambda: fp.read(65536), b""):
                h.update(block)
        return h.hexdigest()
    if sha(mut_cc) == sha(cc):
        results.append((tag, False, "变异编译器与原样逐字节相同（变异未生效）"))
        return results

    low_src = os.path.join(d, "low_segment.c")
    gen_low_segment_case(low_src)
    want = host_oracle(low_src)
    ref_trv = os.path.join(d, "low_mut_ref.trv")
    mut_trv = os.path.join(d, "low_mut_variant.trv")
    ref_map = _bootstrap.scratch("trampo_map", "low_mut_ref.map")
    mut_map = _bootstrap.scratch("trampo_map", "low_mut_variant.map")
    cr = compile_with_map(cc, low_src, ref_trv, ref_map, {"TRV_COMPACT": "1"})
    cm = compile_with_map(mut_cc, low_src, mut_trv, mut_map, {"TRV_COMPACT": "1"})
    ar = audit_low_segment_map(ref_map, ref_trv) if cr.returncode == 0 and os.path.exists(ref_map) else (False, "原样 packed 目标布局编不出")
    am = audit_low_segment_map(mut_map, mut_trv) if cm.returncode == 0 and os.path.exists(mut_map) else (False, "变异 packed 目标布局编不出")
    if cr.returncode or cm.returncode or not ar[0] or not am[0]:
        results.append((tag, False, "目标槽前置未成立：原样 %s；变异 %s" % (ar[1], am[1])))
        return results
    if sha(ref_trv) == sha(mut_trv):
        results.append((tag, False, "变异与原样产物逐字节相同（变异未命中）"))
        return results
    rr, rout = run_vm(ref_trv)
    mr, mout = run_vm(mut_trv)
    # 控制组：关闭压缩后，实际低段应仍为 0，旧省槽逻辑不影响结果。
    mut_plain = os.path.join(d, "low_mut_plain.trv")
    rp = compile_src(mut_cc, low_src, mut_plain, {"TRV_COMPACT": None, "TRV_MAP": None})
    prc, pout = run_vm(mut_plain) if rp.returncode == 0 and os.path.exists(mut_plain) else (rp.returncode, [])
    hit = (rr == 0 and rout == [want] and mr == 0 and mout != [want]
           and rp.returncode == 0 and prc == 0 and pout == [want])
    results.append((tag, hit,
                    "目标前置 %s；原样 %s；变异压缩 %s；变异非压缩 %s；目标 oracle=%s"
                    % (am[1], rout[-1:] or rout, mout[-1:] or mout, pout[-1:] or pout, want)))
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

    text = read_source()
    audit_structure(text)
    audit_e2e(cc, d)
    print("RESULT %d/%d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
