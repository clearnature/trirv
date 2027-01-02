#!/usr/bin/env python3
"""W4.1d Phase Arena 锁（B-3 毒化开关 / B-4 P_WRITE_TEMP / B-5 P_LABEL；2026-12-24）。

对象级生命周期与 reset 点的依据：docs/arch/w41d-object-lifecycle.md。三段：

A 结构锁（读被测 cc.c / arena.c，秒级）
  · P_LABEL：static Arena PA_LABEL 恰一次；lt_at 按 LT_SLOTS 逐块 arena_alloc 且带 LT_MAXC 硬上限；
    arena_reset(&PA_LABEL) 恰一次，位置在 main 内、reloc_resolve(1) 之后、write_trv2 之前
    （find_label→lt_at 是最后一个读者；提前 reset = use-after-reset）。
  · P_WRITE_TEMP：chk / stream 从 PA_WRITE 取；stream 不再提前 free；arena_reset(&PA_WRITE) 在 write_trv2 返回之后。
  · 排除对象未被池化：FBLOCKS（rec_block_end_keep realloc）/ token 段（tok_push malloc + tok_release 逐段 free）/
    rlx_mark2（realloc）/ PP_OUT（pp_putc realloc）/ PMACROS（pp_new_macro realloc）体内没有 arena_ 调用。
  · 不新增函数符号（PA_* 只是池对象）；毒化默认开（2026-12-24 用户裁决），显式关只在 TRV_ARENA_POISON=0 /
    --no-arena-poison；--arena-poison 接受但幂等。

B 行为锁（VM；被测的是「被测 cc.c 编成的 guest 编译器」）
  探针源（生成）：300 个函数 × 8 个 if/else ≈ 5,400 标签（8 个标签块 + 两表快照）+ 函数地址表初值
  （reloc_resolve(1) 回填）+ 约 3.6 万槽（流缓冲多次刷新）。guest 编译器以「毒化开（默认）/ --no-arena-poison 关」
  各编译一遍：都 exit 0、产物逐字节相同；毒化开销（开/关步数比）≤ 1.25×（DEF-W41D-PA-02）；
  产物在 VM 上运行的退出码 = 宿主 clang 实测。

C1 真实单元（默认跑，秒级；--red 不跑）：三个运行库对象（cc/libc.c、cc/musl.c、cpp/c/port/port_rt.c）由
  guest 编译器以毒化开/关各编一遍：两遍逐字节相同，且与宿主编译器编出的同名对象相同。
C2 全量自编译（选跑，TRV_PA_SELF_COMPILE=1）：guest 编译器以毒化开/关各编译一遍 cc/cc.c，产物逐字节相同、
  exit 0——「毒化 0 崩溃 + diffid 0」在真实自编译上的直接证据。单遍 76.8e9 步、7–12 分钟（2026-12-24），
  超出门禁单套 600s，所以不进默认门禁；未跑时 RESULT 行如实标注。

--red 变异自证（②⑤ 的变异源码进 guest 编译器，不是只当交叉编译器；①③④⑥ 只跑结构段）：
  ① lt_at 退回 malloc → A 红；② P_LABEL reset 挪到 reloc_resolve(1) 之前 → B 红（毒化下标签表被刷，函数地址回填错）；
  ③ chk 退回 malloc → A 红；④ write_trv2 里 free(stream) 回潮 → A 红；
  ⑤ arena.c 毒化刷到块尾（DEF-W41D-PA-02 回潮）→ B 红（毒化开/关步数比 9×）；
  ⑥ arena.c 毒化默认关回潮 → A 红。
  已知盲区：小于块长的池对象越界写落在 arena 块余量里，毒化与崩溃都抓不到（2026-12-24 实测：
  stream 块 65,536→4,096 而刷新阈值不变，VM 上产物照常逐字节相同）。
用法：python3 tests/w41d_phase_arena.py [--red]
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap  # noqa: F401
from _build_cache import build_host_cc, unity_deps
from _hir_probe import CC_SRC, build_from, collector, make_emit, one_line, rd, rel

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
ARENA = os.path.join(ROOT, "cc", "arena.c")
CC_MODS = (os.path.join(ROOT, "cc", "lex", "lex_pp.c"),
           os.path.join(ROOT, "cc", "cg", "trirv_isa.h"),
           os.path.join(ROOT, "cc", "cg", "be_asm.c"),
           os.path.join(ROOT, "cc", "cg", "be_tvo.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj.c"),
           os.path.join(ROOT, "cc", "cg", "be_float.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj_write.c"),
           os.path.join(ROOT, "cc", "driver", "be_runtime.c"),
           os.path.join(ROOT, "cc", "driver", "cc_driver.c"),
           os.path.join(ROOT, "cc", "cg", "be_shared.h"),
           os.path.join(ROOT, "cc", "cg", "be_cg_types.h"),
           os.path.join(ROOT, "cc", "cg", "be_link_types.h"),
           os.path.join(ROOT, "cc", "cg", "be_cg_state.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_record_emit.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_eval.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_hir.c"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.h"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.c"),
           os.path.join(ROOT, "cc", "hir", "hir_gen.c"),
           os.path.join(ROOT, "cc", "opt", "opt_pass.c"),
           os.path.join(ROOT, "cc", "opt", "peephole.c"),
           os.path.join(ROOT, "cc", "fe_c", "fe_c.c"))
STEPS = os.environ.get("TRV_L3_STAGE2_STEPS", "90000000000")   # D-20：同 selfhost_l3（D-19c 实测 76.028e9，主默认 90e9）
LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
NF = 300                      # 探针函数个数（每个 8 个 if/else → 约 5,400 标签、约 3.6 万槽）
C2_SKIPPED = False            # 默认跑法下 C2（全量自编译）未跑：RESULT 行如实标注，不计 PASS


def run(cmd, timeout=1800):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, errors="replace", timeout=timeout)


def body(s, name):
    m = re.search(r"^[A-Za-z_][\w \t\*]*?\b%s[ \t]*\([^;{]*\)\s*\{" % re.escape(name), s, re.M)
    if not m:
        return ""
    i = s.find("{", m.end() - 1)
    depth = 0
    for j in range(i, len(s)):
        if s[j] == "{":
            depth += 1
        elif s[j] == "}":
            depth -= 1
            if depth == 0:
                return s[i:j + 1]
    return ""


def struct_checks(emit, cc_path, arena_path=None):
    base = os.path.dirname(cc_path)
    s = rd(cc_path).decode("utf-8")
    for relp in ("lex/lex_pp.c", "cg/trirv_isa.h", "cg/be_asm.c", "cg/be_tvo.c", "cg/be_obj.c", "cg/be_float.c", "cg/be_obj_write.c", "driver/be_runtime.c", "driver/cc_driver.c", "cg/be_shared.h", "cg/be_cg_types.h", "cg/be_link_types.h", "cg/be_cg_state.c", "cg/be_cg_record_emit.c", "cg/be_cg_eval.c", "cg/be_cg_hir.c", "hir/hir_loader.h", "hir/hir_loader.c", "hir/hir_gen.c", "opt/opt_pass.c", "opt/peephole.c", "fe_c/fe_c.c"):
        q = os.path.join(base, relp)
        if os.path.isfile(q):
            s += "\n" + rd(q).decode("utf-8")
    a = rd(arena_path or ARENA).decode("utf-8")

    def once(x):
        return s.count(x) == 1

    emit("A P_LABEL：static Arena PA_LABEL 恰一次，lt_at 按 LT_SLOTS 逐块 arena_alloc 且带 LT_MAXC 硬上限",
         once("static Arena PA_LABEL;") and once("LT_BLK[t][LT_N[t]]=arena_alloc(&PA_LABEL,sizeof(Label)*LT_SLOTS);")
         and "c>=LT_MAXC" in body(s, "lt_at") and "malloc(" not in body(s, "lt_at"))
    mb = body(s, "main")
    i_asm = mb.find("prog=assemble_all(&n);")
    i_rel = mb.find("reloc_resolve(1);", i_asm)
    i_rst = mb.find("arena_reset(&PA_LABEL);")
    i_wr = mb.find("int rc=write_trv2(argv[2],prog,n);")
    emit("A P_LABEL reset 点：恰一次，在 main 内、reloc_resolve(1) 之后、write_trv2 之前",
         once("arena_reset(&PA_LABEL);") and bool(mb) and 0 <= i_asm < i_rel < i_rst < i_wr)
    i_w = mb.find("arena_reset(&PA_WRITE);")
    emit("A P_WRITE_TEMP：chk/stream 从 PA_WRITE 取，stream 不再提前 free，write_trv2 返回后 reset",
         once("static Arena PA_WRITE;") and once("long long *chk=arena_alloc(&PA_WRITE,sizeof(long long)*(size_t)nchk);")
         and once("unsigned char *stream=arena_alloc(&PA_WRITE,32768);") and "free(stream);" not in s
         and once("arena_reset(&PA_WRITE);") and i_w > i_wr)
    ex = ((body(s, "rec_block_end_keep"), "realloc(CG.FBLOCKS"), (body(s, "tok_push"), "malloc((size_t)TOK_SEG_SIZE*sizeof(Token))"),
          (body(s, "tok_release"), "free(LEX.SEG[i].tok)"), (body(s, "rlx_mark2"), "realloc(ASM.RLX_IDX"),
          (body(s, "pp_putc"), "realloc("), (body(s, "pp_new_macro"), "realloc(PP.PMACROS"))
    emit("A 排除对象未被池化：FBLOCKS realloc / token 段 malloc+逐段 free / rlx_mark2 realloc / PP_OUT realloc / PMACROS realloc",
         all(needle in b for b, needle in ex) and not any("arena_" in b for b, _ in ex))
    emit("A 不新增函数符号（PA_* 只作池对象）",
         not re.findall(r"^[A-Za-z_][\w \t\*]*\bpa_[a-z_]+[ \t]*\(", s, re.M))
    emit("A 毒化默认开（用户裁决）：arena.c 模式变量初值 1 + setter；cc.c 只认显式关（TRV_ARENA_POISON=0 / --no-arena-poison），--arena-poison 幂等",
         a.count("static int arena_poison_mode = 1;") == 1 and a.count("void arena_poison_enable(int on)") == 1
         and s.count("arena_poison_enable(0)") == 2 and s.count("arena_poison_enable(1)") == 0
         and "if(ap&&ap[0]=='0'&&ap[1]==0) arena_poison_enable(0);" in s
         and 'hirl_flag_strip(&argc, argv, "--no-arena-poison")' in s
         and 'hirl_flag_strip(&argc, argv, "--arena-poison")' in s)


def probe_source():
    """生成的探针源：函数在前，函数地址表（reloc_resolve(1) 回填）在后，main 经表间接调用求和。"""
    out = ["/* W4.1d Phase Arena 行为锁探针（生成，勿手改） */"]
    for i in range(NF):
        out.append("static int f%d(int x){ int y=x; int k;" % i)
        for k in range(8):
            out.append("    k=y%%%d; if(k){ y+=%d; } else { y-=%d; }" % (k + 2, 2, (k + 1)))
        out.append("    return y*3+%d; }" % (i % 7))
    out.append("int (*tab[%d])(int) = {%s};" % (NF, ", ".join("f%d" % i for i in range(NF))))
    out.append("int main(void){ int i; int s=0; for(i=0;i<%d;i++) s+=tab[i](i); return s%%251; }" % NF)
    return "\n".join(out) + "\n"


def build_stage(cc, d, cc_src, cc_inc):
    """cc（宿主编译器）把 cc_src 编成 guest 编译器 stage0，并建三个运行库对象。返回 (stage, libs, 错误)。"""
    libs = []
    for name, path, extra in LIBS:
        trvo = os.path.join(d, "lib_" + name + ".trvo")
        r = run([cc] + extra + [path, rel(trvo)], timeout=300)
        if r.returncode != 0:
            return None, libs, "%s: %s" % (name, one_line(r.stderr, 200))
        libs += ["-l", rel(trvo)]
    stage = os.path.join(d, "stage0.trv")
    r = run([cc, cc_src, rel(stage)] + list(cc_inc) + libs, timeout=600)
    if r.returncode != 0:
        return None, libs, "stage0: %s" % one_line(r.stderr, 200)
    return rel(stage), libs, ""


def guest_compile(stage, libs, src, out, poison, timeout=1800, extra=()):
    """guest 编译器在 VM 上编译 src → out；返回 (成功, 诊断尾部, VM 步数)。extra = 额外的 -I。"""
    args = ([VM, "-m", STEPS, stage, "--", src, out, "-I", "cpp/c/port", "-I", os.path.dirname(src)]
            + list(extra) + libs)
    if not poison:
        args.append("--no-arena-poison")      # 默认开；关 = --no-arena-poison（guest 无环境变量）
    v = run(args, timeout=timeout)
    err = v.stderr or ""
    ok = (v.returncode == 0 and "halted=1" in err
          and re.search(r"exit=0\b", err) is not None)
    m = re.search(r"步数=(\d+)", err)
    return ok and os.path.exists(os.path.join(ROOT, out)), err[-240:], int(m.group(1)) if m else 0


def run_all(cc, d, emit, full=True, cc_src="cc/cc.c", cc_inc=("-I", "cpp/c/port", "-I", "cc"), cc_path=None):
    os.makedirs(d, exist_ok=True)
    struct_checks(emit, cc_path or os.path.join(ROOT, cc_src))
    stage, libs, err = build_stage(cc, d, cc_src, cc_inc)
    emit("B guest 编译器（被测 cc.c 编成的 stage0）与三个运行库对象构建成功", stage is not None, err)
    if stage is None:
        return
    src = os.path.join(d, "pa_probe.c")
    with open(src, "w") as fp:
        fp.write(probe_source())
    exe = os.path.join(d, "pa_probe.host")
    r = run(["clang", "-std=c11", "-O0", rel(src), "-o", rel(exe)], timeout=300)
    hexit = subprocess.run([exe], capture_output=True).returncode if r.returncode == 0 else None
    emit("B 探针源宿主编译运行（退出码 = 三列期望）", r.returncode == 0 and hexit is not None, one_line(r.stderr, 200))
    blobs, exits, steps = {}, {}, {}
    for poison in (False, True):
        out = rel(os.path.join(d, "pa_probe_%d.trv" % poison))
        if os.path.exists(os.path.join(ROOT, out)):
            os.remove(os.path.join(ROOT, out))
        ok, why, st = guest_compile(stage, libs, rel(src), out, poison)
        emit("B guest 编译器在 VM 上编译探针源（毒化%s）：exit 0、有产物" % ("开" if poison else "关"), ok, why)
        blobs[poison] = rd(os.path.join(ROOT, out)) if ok else b""
        steps[poison] = st
        if ok:
            v = run([VM, out], timeout=600)
            m = re.search(r"exit=(-?\d+)", v.stderr or "")
            exits[poison] = int(m.group(1)) if m else None
    # DEF-W41D-PA-02：毒化只刷标记之后真正分配过的区段。初版刷到块尾，探针源毒化开销 9.0×
    # （3.72e9 → 33.35e9 步），整份 cc/cc.c 的毒化自编译跑不完；修后实测 1.04×。
    # 阈值 1.25×：1.5× 在 76.79e9 的基线上下就是 115e9，会先撞 90e9 / 100e9 帽，锁来不及判。
    emit("B 毒化开销：探针源毒化开 / 关步数比 ≤ 1.25（DEF-W41D-PA-02）",
         steps[False] > 0 and steps[True] <= steps[False] * 5 // 4,
         "关=%d 开=%d" % (steps[False], steps[True]))
    emit("B 探针产物：毒化开 / 关两遍逐字节相同", bool(blobs.get(False)) and blobs.get(False) == blobs.get(True),
         "产物不同或缺失（%d vs %d 字节）" % (len(blobs.get(False, b"")), len(blobs.get(True, b""))))
    for poison in (False, True):
        emit("B 探针产物在 VM 上运行（毒化%s编译）：退出码 = 宿主 %r" % ("开" if poison else "关", hexit),
             poison in exits and exits[poison] == hexit, "VM exit=%r" % exits.get(poison))
    if not full:
        return
    # C1（默认跑，秒级）：真实单元源码。三个运行库对象由 guest 编译器以毒化关 / 开各编一遍，两遍逐字节相同，
    # 且与宿主编译器编出的同名对象逐字节相同（同 W1.6「两轨 .trvo 逐字节相同」的口径）。
    for name, path, extra in LIBS:
        got = {}
        for poison in (False, True):
            out = rel(os.path.join(d, "c1_%s_%d.trvo" % (name, poison)))
            if os.path.exists(os.path.join(ROOT, out)):
                os.remove(os.path.join(ROOT, out))
            ok, why, _st = guest_compile(stage, [], path, out, poison, extra=extra)
            emit("C1 guest 编译器编 %s（毒化%s）：exit 0、有产物" % (path, "开" if poison else "关"), ok, why)
            got[poison] = rd(os.path.join(ROOT, out)) if ok else b""
        host = rd(os.path.join(d, "lib_" + name + ".trvo"))
        emit("C1 %s：毒化开 / 关 / 宿主三份逐字节相同" % path,
             bool(got.get(False)) and got.get(False) == got.get(True) == host,
             "产物不同或缺失（%d vs %d vs %d 字节）" % (len(got.get(False, b"")), len(got.get(True, b"")), len(host)))
    # C2（选跑）：整份 cc/cc.c 的毒化开 / 关自编译。2026-12-24 实测单遍 76.8e9 步、7–12 分钟，两遍串行
    # 远超门禁单套 600s，所以不进默认门禁：TRV_PA_SELF_COMPILE=1 才跑（步数帽随 TRV_L3_STAGE2_STEPS）。
    # 默认门禁因此**不**覆盖「全量自编译 + 毒化」——落地验收的 C2 读数登记在
    # docs/arch/w41d-phase-arena-result.md §3，改了 reset 点 / 池对象后须手跑一次。
    if os.environ.get("TRV_PA_SELF_COMPILE") != "1":
        print("SKIP C2 全量自编译（cc/cc.c 毒化开 / 关各一遍，约 2×10 分钟）：默认不跑，TRV_PA_SELF_COMPILE=1 才跑")
        global C2_SKIPPED
        C2_SKIPPED = True
        return
    blobs = {}
    for poison in (False, True):
        out = rel(os.path.join(d, "self_%d.trv" % poison))
        if os.path.exists(os.path.join(ROOT, out)):
            os.remove(os.path.join(ROOT, out))
        ok, why, st = guest_compile(stage, libs, "cc/cc.c", out, poison)
        emit("C2 guest 编译器自编译 cc/cc.c（毒化%s）：exit 0、有产物（%s 步）" % ("开" if poison else "关", format(st, ",")),
             ok, why)
        blobs[poison] = rd(os.path.join(ROOT, out)) if ok else b""
    emit("C2 自编译产物：毒化开 / 关逐字节相同（毒化 0 崩溃 + diffid 0）",
         bool(blobs.get(False)) and blobs.get(False) == blobs.get(True),
         "产物不同或缺失（%d vs %d 字节）" % (len(blobs.get(False, b"")), len(blobs.get(True, b""))))


REL = "        reloc_resolve(1);            /* 函数地址初值：标签地址此刻才最终确定（M2-3a B4） */\n"
RST = "        arena_reset(&PA_LABEL);"
MUTS = [
    dict(tag="① lt_at 退回 malloc（绕过 P_LABEL 池）", sec="A", file="cc/cg/be_asm.c",
         subs=[("LT_BLK[t][LT_N[t]]=arena_alloc(&PA_LABEL,sizeof(Label)*LT_SLOTS);",
                "LT_BLK[t][LT_N[t]]=malloc(sizeof(Label)*LT_SLOTS);")]),
    dict(tag="② P_LABEL reset 挪到 reloc_resolve(1) 之前（use-after-reset：毒化下必红）", sec="B", file="cc/driver/cc_driver.c",
         subs=[(REL + RST, RST + "\n" + REL + "        ;")]),
    # ③/④ 是结构段变异（只跑 A）。P_WRITE_TEMP 没有可被 B 段抓到的行为变异：2026-12-24 实测
    # 「stream 块 65,536→4,096 而刷新阈值不变」在 VM 上抓不到——越界写落在 arena 块的余量与其后的空闲堆里，
    # 产物照常逐字节相同。小于块长的池对象越界，毒化与崩溃都抓不到（已知盲区）。
    dict(tag="③ chk 退回 malloc（绕过 PA_WRITE 池）", sec="A", file="cc/cg/be_obj_write.c",
         subs=[("long long *chk=arena_alloc(&PA_WRITE,sizeof(long long)*(size_t)nchk);",
                "long long *chk=malloc(sizeof(long long)*(size_t)nchk);")]),
    dict(tag="④ write_trv2 里 free(stream) 回潮（stream 提前释放）", sec="A", file="cc/cg/be_obj_write.c",
         subs=[("        if(sp) fwrite(stream,1,(size_t)sp,f);\n    }",
                "        if(sp) fwrite(stream,1,(size_t)sp,f);\n        free(stream);\n    }")]),
    dict(tag="⑤ 毒化刷到块尾而非本块水位（DEF-W41D-PA-02 回潮：毒化开销 9×）", sec="B", file="cc/arena.c",
         subs=[("        end = a->cur == m.block ? a->off : m.block->size;\n", "        end = m.block->size;\n")]),
    dict(tag="⑥ 毒化默认关回潮（arena.c 模式变量初值 1→0）", sec="A", file="cc/arena.c",
         subs=[("static int arena_poison_mode = 1;", "static int arena_poison_mode;")]),
]


def red(d, emit):
    """变异自证：变异的是「被测 cc.c / arena.c」，它被宿主编译器编成 guest 编译器后再跑 B 段。"""
    dd = os.path.join(d, "red_src")
    for p in unity_deps(CC_SRC):
        r = os.path.relpath(p, ROOT).replace(os.sep, "/")
        os.makedirs(os.path.dirname(os.path.join(dd, r)), exist_ok=True)
        shutil.copyfile(p, os.path.join(dd, r))
    mut_src = os.path.join(dd, os.path.relpath(CC_SRC, ROOT).replace(os.sep, "/"))
    inc = ("-I", os.path.join(dd, "cpp/c/port_host"), "-I", "cc", "-I", os.path.join(dd, "cc"))
    # guest 侧头文件路径：引号 include（arena.c / type.c / hir.c …）已在 dd/cc 的闭包副本里；尖括号系统头
    # （stdio.h 等）不在 unity 闭包里，须指回仓库的 cpp/c/port。2026-12-24 实测：只给 dd/cpp/c/port 时
    # stage0 建不出来（'stdio.h' file not found）→ 参照与变异体一起红，② 成假红。
    ginc = ["-I", "cpp/c/port", "-I", "cc", "-I", os.path.join(dd, "cc")]
    out_ref = os.path.join(dd, "stage0_ref")
    rc, err = build_from(mut_src, out_ref, inc)
    if rc:
        emit("原样源码用同一命令重编", False, err)
        return
    got = {}
    run_all(rel(out_ref), os.path.join(dd, "run_ref"), collector(got), full=False,
            cc_src=rel(mut_src), cc_inc=ginc, cc_path=mut_src)
    emit("原样源码用同一命令重编：A/B 全绿（变异的红以此为参照）", all(got.get(s, False) for s in "AB"),
         "红段：%s" % " ".join(s for s in "AB" if not got.get(s, False)))
    texts = {}                    # 变异目标文件的原样文本：默认 cc.c；arena.c 的变异由 file 指定
    for M in MUTS:
        path = os.path.join(dd, M.get("file") or os.path.relpath(CC_SRC, ROOT).replace(os.sep, "/"))
        if path not in texts:
            texts[path] = rd(path).decode("utf-8")
        base = texts[path]
        miss = ["锚出现 %d 次：%r" % (base.count(old), old[:44]) for old, _ in M["subs"] if base.count(old) != 1]
        if miss:
            emit(M["tag"], False, "；".join(miss))
            continue
        text_m = base
        for old, new in M["subs"]:
            text_m = text_m.replace(old, new)
        with open(path, "w") as fp:
            fp.write(text_m)
        try:
            got = {}
            if M["sec"] == "A":   # 结构段变异只跑 A（秒级），不必把变异体编成 guest 编译器
                struct_checks(collector(got), mut_src, path if M.get("file") == "cc/arena.c" else None)
            else:
                out_mut = os.path.join(dd, "stage0_" + re.sub(r"\W", "_", M["tag"])[-12:])
                rc, err = build_from(mut_src, out_mut, inc)
                if rc:
                    emit(M["tag"], False, "变异体编译失败（记未命中）：" + err)
                    continue
                if rd(out_mut) == rd(out_ref):
                    emit(M["tag"], False, "变异体产物与原样二进制逐字节相同（死代码，未真正生效）")
                    continue
                run_all(rel(out_mut), os.path.join(dd, "run_" + re.sub(r"\W", "_", M["tag"])[-12:]), collector(got),
                        full=False, cc_src=rel(mut_src), cc_inc=ginc, cc_path=mut_src)
            reds = [s for s in M["sec"] if got.get(s) is False]
            emit(M["tag"], len(reds) == len(M["sec"]),
                 ("红 %s 段" % " ".join(reds)) if reds else "指定段全绿——没抓到")
        finally:                        # 逐个还原（含 continue 的分支）：下一个变异总从原样文本出发
            with open(path, "w") as fp:
                fp.write(base)


def main():
    d = _bootstrap.run_dir()
    rows = []
    emit = make_emit(rows)
    if "--red" in sys.argv:
        print("== 变异自证（被测源码 %s）==" % CC_SRC)
        red(d, emit)
    else:
        run_all(rel(build_host_cc()), d, emit)
        print("W4.1d Phase Arena 锁：%d PASS / %d FAIL" % (sum(rows), len(rows) - sum(rows)))
    tail = "（C2 全量自编译未跑：需 TRV_PA_SELF_COMPILE=1）" if C2_SKIPPED else ""
    print("RESULT PASS %d / FAIL %d%s" % (sum(rows), len(rows) - sum(rows), tail))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
