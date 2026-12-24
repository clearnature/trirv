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
  · 不新增函数符号（PA_* 只是池对象）；毒化开关默认关，只在 --arena-poison / TRV_ARENA_POISON 处打开。

B 行为锁（VM；被测的是「被测 cc.c 编成的 guest 编译器」）
  探针源（生成）：300 个函数 × 8 个 if/else ≈ 5,400 标签（8 个标签块 + 两表快照）+ 函数地址表初值
  （reloc_resolve(1) 回填）+ 约 3.6 万槽（流缓冲多次刷新）。guest 编译器以「毒化关 / --arena-poison 开」
  各编译一遍：都 exit 0、产物逐字节相同；产物在 VM 上运行的退出码 = 宿主 clang 实测。

C 自编译锁（默认跑；--red 不跑）：guest 编译器以毒化开/关各编译一遍 cc/cc.c，产物逐字节相同、exit 0
  ——「毒化 0 崩溃 + diffid 0」在真实自编译上的直接证据。

--red 变异自证（变异源码进 guest 编译器，不是只当交叉编译器）：
  ① lt_at 退回 malloc → A 红；② P_LABEL reset 挪到 reloc_resolve(1) 之前 → B 红（毒化下标签表被刷，函数地址回填错）；
  ③ stream 块 65,536→4,096 而刷新阈值不变 → B 红（缓冲溢出）。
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
STEPS = os.environ.get("TRV_L3_STAGE2_STEPS", "75000000000")
LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
NF = 300                      # 探针函数个数（每个 8 个 if/else → 约 5,400 标签、约 3.6 万槽）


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


def struct_checks(emit, cc_path):
    s = rd(cc_path).decode("utf-8")
    a = rd(ARENA).decode("utf-8")

    def once(x):
        return s.count(x) == 1

    emit("A P_LABEL：static Arena PA_LABEL 恰一次，lt_at 按 LT_SLOTS 逐块 arena_alloc 且带 LT_MAXC 硬上限",
         once("static Arena PA_LABEL;") and once("LT_BLK[t][LT_N[t]]=arena_alloc(&PA_LABEL,sizeof(Label)*LT_SLOTS);")
         and "c>=LT_MAXC" in body(s, "lt_at") and "malloc(" not in body(s, "lt_at"))
    i_asm = s.find("prog=assemble_all(&n);")
    i_rel = s.find("reloc_resolve(1);", i_asm)
    i_rst = s.find("arena_reset(&PA_LABEL);")
    i_wr = s.find("int rc=write_trv2(argv[2],prog,n);")
    i_main = s.find("int main(int argc,char**argv){")
    emit("A P_LABEL reset 点：恰一次，在 main 内、reloc_resolve(1) 之后、write_trv2 之前",
         once("arena_reset(&PA_LABEL);") and 0 <= i_main < i_asm < i_rel < i_rst < i_wr)
    i_w = s.find("arena_reset(&PA_WRITE);")
    emit("A P_WRITE_TEMP：chk/stream 从 PA_WRITE 取，stream 不再提前 free，write_trv2 返回后 reset",
         once("static Arena PA_WRITE;") and once("long long *chk=arena_alloc(&PA_WRITE,sizeof(long long)*(size_t)nchk);")
         and once("unsigned char *stream=arena_alloc(&PA_WRITE,65536);") and "free(stream);" not in s
         and once("arena_reset(&PA_WRITE);") and i_w > i_wr)
    ex = ((body(s, "rec_block_end_keep"), "realloc(CG.FBLOCKS"), (body(s, "tok_push"), "malloc((size_t)TOK_SEG_SIZE*sizeof(Token))"),
          (body(s, "tok_release"), "free(LEX.SEG[i].tok)"), (body(s, "rlx_mark2"), "realloc(ASM.RLX_IDX"),
          (body(s, "pp_putc"), "realloc("), (body(s, "pp_new_macro"), "realloc(PP.PMACROS"))
    emit("A 排除对象未被池化：FBLOCKS realloc / token 段 malloc+逐段 free / rlx_mark2 realloc / PP_OUT realloc / PMACROS realloc",
         all(needle in b for b, needle in ex) and not any("arena_" in b for b, _ in ex))
    emit("A 不新增函数符号（PA_* 只作池对象）",
         not re.findall(r"^[A-Za-z_][\w \t\*]*\bpa_[a-z_]+[ \t]*\(", s, re.M))
    emit("A 毒化开关默认关：arena.c 里模式变量零初始化 + setter；cc.c 只在 --arena-poison / TRV_ARENA_POISON 处打开",
         a.count("static int arena_poison_mode;") == 1 and a.count("void arena_poison_enable(int on)") == 1
         and s.count("arena_poison_enable(1)") == 1
         and 'hirl_flag_strip(&argc, argv, "--arena-poison")||getenv("TRV_ARENA_POISON")' in s)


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


def guest_compile(stage, libs, src, out, poison, timeout=1800):
    """guest 编译器在 VM 上编译 src → out；返回 (成功, 诊断尾部)。"""
    args = [VM, "-m", STEPS, stage, "--", src, out, "-I", "cpp/c/port", "-I", os.path.dirname(src)] + libs
    if poison:
        args.append("--arena-poison")
    v = run(args, timeout=timeout)
    ok = (v.returncode == 0 and "halted=1" in (v.stderr or "")
          and re.search(r"exit=0\b", v.stderr or "") is not None)
    return ok and os.path.exists(os.path.join(ROOT, out)), (v.stderr or "")[-240:]


def run_all(cc, d, emit, full=True, cc_src="cc/cc.c", cc_inc=("-I", "cpp/c/port"), cc_path=None):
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
    blobs, exits = {}, {}
    for poison in (False, True):
        out = rel(os.path.join(d, "pa_probe_%d.trv" % poison))
        if os.path.exists(os.path.join(ROOT, out)):
            os.remove(os.path.join(ROOT, out))
        ok, why = guest_compile(stage, libs, rel(src), out, poison)
        emit("B guest 编译器在 VM 上编译探针源（毒化%s）：exit 0、有产物" % ("开" if poison else "关"), ok, why)
        blobs[poison] = rd(os.path.join(ROOT, out)) if ok else b""
        if ok:
            v = run([VM, out], timeout=600)
            m = re.search(r"exit=(-?\d+)", v.stderr or "")
            exits[poison] = int(m.group(1)) if m else None
    emit("B 探针产物：毒化开 / 关两遍逐字节相同", bool(blobs.get(False)) and blobs.get(False) == blobs.get(True),
         "产物不同或缺失（%d vs %d 字节）" % (len(blobs.get(False, b"")), len(blobs.get(True, b""))))
    for poison in (False, True):
        emit("B 探针产物在 VM 上运行（毒化%s编译）：退出码 = 宿主 %r" % ("开" if poison else "关", hexit),
             poison in exits and exits[poison] == hexit, "VM exit=%r" % exits.get(poison))
    if not full:
        return
    blobs = {}
    for poison in (False, True):
        out = rel(os.path.join(d, "self_%d.trv" % poison))
        if os.path.exists(os.path.join(ROOT, out)):
            os.remove(os.path.join(ROOT, out))
        ok, why = guest_compile(stage, libs, "cc/cc.c", out, poison)
        emit("C guest 编译器自编译 cc/cc.c（毒化%s）：exit 0、有产物" % ("开" if poison else "关"), ok, why)
        blobs[poison] = rd(os.path.join(ROOT, out)) if ok else b""
    emit("C 自编译产物：毒化开 / 关逐字节相同（毒化 0 崩溃 + diffid 0）",
         bool(blobs.get(False)) and blobs.get(False) == blobs.get(True),
         "产物不同或缺失（%d vs %d 字节）" % (len(blobs.get(False, b"")), len(blobs.get(True, b""))))


REL = "        reloc_resolve(1);            /* 函数地址初值：标签地址此刻才最终确定（M2-3a B4） */\n"
RST = "        arena_reset(&PA_LABEL);"
MUTS = [
    dict(tag="① lt_at 退回 malloc（绕过 P_LABEL 池）", sec="A",
         subs=[("LT_BLK[t][LT_N[t]]=arena_alloc(&PA_LABEL,sizeof(Label)*LT_SLOTS);",
                "LT_BLK[t][LT_N[t]]=malloc(sizeof(Label)*LT_SLOTS);")]),
    dict(tag="② P_LABEL reset 挪到 reloc_resolve(1) 之前（use-after-reset：毒化下必红）", sec="B",
         subs=[(REL + RST, RST + "\n" + REL + "        ;")]),
    dict(tag="③ stream 块 65,536→4,096 而刷新阈值不变（缓冲溢出）", sec="B",
         subs=[("unsigned char *stream=arena_alloc(&PA_WRITE,65536);",
                "unsigned char *stream=arena_alloc(&PA_WRITE,4096);")]),
]


def red(d, emit):
    """变异自证：变异的是「被测 cc.c」，它被宿主编译器编成 guest 编译器后再跑 B 段。"""
    dd = os.path.join(d, "red_src")
    for p in unity_deps(CC_SRC):
        r = os.path.relpath(p, ROOT).replace(os.sep, "/")
        os.makedirs(os.path.dirname(os.path.join(dd, r)), exist_ok=True)
        shutil.copyfile(p, os.path.join(dd, r))
    mut_src = os.path.join(dd, os.path.relpath(CC_SRC, ROOT).replace(os.sep, "/"))
    text = rd(mut_src).decode("utf-8")
    inc = ("-I", os.path.join(dd, "cpp/c/port_host"), "-I", "cc")
    ginc = ["-I", os.path.join(rel(dd), "cpp/c/port")]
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
    for M in MUTS:
        miss = ["锚出现 %d 次：%r" % (text.count(old), old[:44]) for old, _ in M["subs"] if text.count(old) != 1]
        if miss:
            emit(M["tag"], False, "；".join(miss))
            continue
        text_m = text
        for old, new in M["subs"]:
            text_m = text_m.replace(old, new)
        with open(mut_src, "w") as fp:
            fp.write(text_m)
        out_mut = os.path.join(dd, "stage0_" + re.sub(r"\W", "_", M["tag"])[-12:])
        rc, err = build_from(mut_src, out_mut, inc)
        if rc:
            emit(M["tag"], False, "变异体编译失败（记未命中）：" + err)
            continue
        if rd(out_mut) == rd(out_ref):
            emit(M["tag"], False, "变异体产物与原样二进制逐字节相同（死代码，未真正生效）")
            continue
        got = {}
        run_all(rel(out_mut), os.path.join(dd, "run_" + re.sub(r"\W", "_", M["tag"])[-12:]), collector(got),
                full=False, cc_src=rel(mut_src), cc_inc=ginc, cc_path=mut_src)
        reds = [s for s in M["sec"] if got.get(s) is False]
        emit(M["tag"], len(reds) == len(M["sec"]),
             ("红 %s 段" % " ".join(reds)) if reds else "指定段全绿——没抓到")
    with open(mut_src, "w") as fp:
        fp.write(text)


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
    print("RESULT PASS %d / FAIL %d" % (sum(rows), len(rows) - sum(rows)))
    return 0 if rows and all(rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
