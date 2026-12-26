#!/usr/bin/env python3
"""汇编定点契约锁（DEF-RELAX-01）：长分支弛豫的判距坐标与目标槽。

缺陷（2026-12-13 实测，基线 4795732）：assemble_all 的计数轮边数边判——跳转的目标取上一轮标签表、
位置取本轮计数。前向 &函数 引用首轮未解析、按 7 槽预占，次轮展开回缩；于是「跟在约 54 处前向
引用之后的前向分支」整批被判成越窗（实测距离 5–61，窗 273），表里记下的目标是虚胖布局里的槽号。
此后分支已在窗内：标记不撤，目标槽也只在再次越窗时才刷新。最终编码成「反条件短跳 + JAL 陈旧槽」：
  目标落在程序外  → TRV2: JAL 越界（响亮错拒）
  目标落在程序内  → 静默错跳（基线退出码 7 / 183 / 199 / 215 …）

修复：两层定点。计数轮只数布局，数到标签位置逐项不再变（labels_settled）才走判定轮
（rlx_decide_pass）：同一份坐标里判越窗、打标记，有新标记回去重数。已标记的行目标槽每次取当前
标签表、形态固定为反条件短跳（窗内照样正确）。定点到上限没收敛、编码布局与计数布局不一致都是硬错误。

判据（期望值不取自任何被测实现）：程序自校验，退出码恒为 28
    s = n + N×(long)g + Σi        循环累加用闭式 n(n−1)/2 验算（循环被跳过 / 多跑都验得出）
    函数地址经参数传入校验（f 内只出现触发用的 N 处 &g）
    main 把返回值归一：自校验通过返回 1 → 28；其余原值返回（另用 G 段核对槽数）
段：
  H  生成器自检（宿主编译运行）
  A  响亮错拒形态：引用 → 循环（基线 TRV2: JAL 越界）
  B  静默错编形态：同上 + main 之后一段从不调用的函数（陈旧目标落进程序内）
  C  引用数扫描
  D  变体：后向引用 / 长循环与长跳 / 多个函数 / 跨过引用的前向分支
  E  真长分支仍被弛豫（判定轮确实在工作）
  G  无误标不变量：跨过引用的短分支、引用之后的小函数，编码开销与没有引用时逐槽相同
  S  结构判据
  --red  变异自证，每条四个前置，缺一记「未命中」（编译失败不算红）：
         锚恰好一次 → 变异体编译成功 → 探针产物/退出码与原样不同 → 指定判据红
     M1 判定轮不跑        → 真长分支没人打标记 → E 红（探针 = 带长回边的程序）
     M3 每一轮都判定      → 布局没定点就判 → G 红（实测被编码布局守卫拦下：编码 190 槽 / 计数 250 槽）
  抓不到的等价变异，如实记账：
     「判定轮不判 JAL」      编码轮对未标记的远调用照样补标并驱动外层重迭代（既有兜底），产物相同、只是更慢；
     「已标记行刷新目标槽 + 固定形态」 定点后的已标记行都是真越窗，刷新不改变产物；
     「不收敛报错」「编码布局守卫」 正常输入触发不到。
  这几处只用 S 段的结构锚锁，不计入变异自证。编码布局守卫的价值由 M3 的实测体现：没有它，
  没定点的布局会带着陈旧的标签表进编码轮——以前就是这样静默错编的。

用法：cc_relax_fixpoint.py [--only=H,A,B,C,D,E,G,S 或 H2,A05…] [--red]
环境变量 TRV_RELAX_CC 指定被测编译器（基线对照用）；TRV_RELAX_CC_SRC 指定被测源码。
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys

import _bootstrap  # noqa: F401
import _ccsrc

R = _bootstrap._R
sys.path.insert(0, os.path.join(R, "tests"))
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, build_host_cc, unity_deps  # noqa: E402

VM = os.path.join(R, "vm/bin/trirv_vm")
CC_SRC = os.environ.get("TRV_RELAX_CC_SRC") or os.path.join(R, "cc/cc.c")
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


def read_source():
    return _ccsrc.read_unity(CC_SRC)
WANT = 28

# ---------------------------------------------------------------- 程序生成
REF = " s=s+(long)g;\n"
FILL = "  if(i<0) s=s*3%10007;\n"                      # 不改变 s 的循环体填充
GDEF = "int g(void){ return 0; }\n"
MAIN = "int main(void){ int r=f(7,(long)g); return r==1 ? 28 : (r==0 ? 1 : r); }\n"
MAIN2 = "int main(void){ int r=f(7,(long)g)+f(-5,(long)g); return r==2 ? 28 : 77; }\n"


def pad(k):
    """main 之后一段从不调用的函数（k 条语句）——让陈旧的跳转目标落进程序内。"""
    return ("int zz_pad(int x){ int i;\n" + " x=x+i;\n" * k + " return x; }\n") if k else ""


def loop_prog(n, tail=0, filler=0, g_first=False):
    """f：N 处 &g → 循环（体长 filler）→ 自校验。g 定义在 f 之后 = 前向引用。"""
    body = "int f(int n,long a){\n long s=n; int i;\n" + REF * n \
        + " for(i=0;i<n;i++){ s=s+i;\n" + FILL * filler + " }\n" \
        + " if(s != n + a*%d + n*(n-1)/2) return 0;\n return 1;\n}\n" % n
    head, gpos = (GDEF, "") if g_first else ("int g(void);\n", GDEF)
    return head + body + gpos + MAIN + pad(tail)


MAIN3 = "int main(void){ int r=f(7,(long)g,0)+f(-5,(long)g,0); return r==2 ? 28 : 77; }\n"


def cross_prog(n, kind):
    """f：一条前向分支跨过 N 处 &g。kind：'none' 无分支（对槽用的孪生）/ 'zero' 与零比较 /
    'reg' 两寄存器比较（第三个形参恒为 0——是运行期的值，编译期折不成与零比较）。"""
    pre, post, sig, main = {
        "none": ("", "", "int n,long a", MAIN2),
        "zero": (" if(n<0) goto skip;\n", "skip:\n", "int n,long a", MAIN2),
        "reg": (" if(n<m) goto skip;\n", "skip:\n", "int n,long a,int m", MAIN3)}[kind]
    body = "int f(" + sig + "){\n long s=n;\n" + pre + REF * n + post \
        + " if(s != n + a*%d*(n>=0)) return 0;\n return 1;\n}\n" % n
    return "int g(void);\n" + body + GDEF + main


def multi_prog(n):
    """N 处引用分摊在 g0..g4 上（每处不同函数），后接循环。"""
    refs = "".join(" s=s+(long)g%d;\n" % (j % 5) for j in range(n))
    defs = "".join("int g%d(void){ return 0; }\n" % j for j in range(5))
    decls = "".join("int g%d(void);\n" % j for j in range(5))
    body = "int f(int n,long a){\n long s=n; int i;\n" + refs \
        + " for(i=0;i<n;i++){ s=s+i; }\n if(s != n + a + n*(n-1)/2) return 0;\n return 1;\n}\n"
    main5 = ("int main(void){ long a=((long)g0+(long)g1+(long)g2+(long)g3+(long)g4)*%d; int r=f(7,a);"
             "\n return r==1 ? 28 : (r==0 ? 1 : r); }\n" % (n // 5))       # 每个函数被取址 n/5 次
    return decls + body + defs + main5


def small_fns(m0, m1):
    """各带一条短前向分支的小函数（没有 & 行）：编码开销是常数。标签按函数编号——汇编标签是
    文件作用域，重名会被 HIR 校验器拒。"""
    out = ""
    for j in range(m0, m1):
        if j % 2:
            out += "int q%d(int x){ if(x<0) goto e%d; x=x+1; e%d: return x; }\n" % (j, j, j)
        else:
            out += "int q%d(int x,int y){ if(x<y) goto e%d; x=x+1; e%d: return x; }\n" % (j, j, j)
    return out


def region_prog(n, m):
    body = "int f(int n,long a){\n long s=n; int i;\n" + REF * n \
        + " for(i=0;i<n;i++){ s=s+i; }\n if(s != n + a*%d + n*(n-1)/2) return 0;\n return 1;\n}\n" % n
    return "int g(void);\n" + body + GDEF + small_fns(0, m) + MAIN


def longjump_prog(n):
    """一条前向长跳（跨过 > 273 槽）之后才是 N 处引用与循环。"""
    body = ("int f(int n,long a){\n long s=n; int i;\n if(n<0) goto big;\n"
            + " if(n<-1000) s=s*3%10007;\n" * 120
            + "big:\n" + REF * n + " for(i=0;i<n;i++){ s=s+i; }\n"
            + " if(s != n + a*%d + n*(n-1)/2) return 0;\n return 1;\n}\n" % n)
    return "int g(void);\n" + body + GDEF + MAIN


def host_oracle(path):
    """宿主编译运行同一份源码，取退出码。"""
    exe = path + ".host"
    subprocess.run([HOSTCC, "-w", "-o", exe, path], check=True, capture_output=True, timeout=300)
    r = subprocess.run([exe], capture_output=True, text=True, timeout=300)
    return r.returncode


# ---------------------------------------------------------------- 运行
def compile_src(cc, src, out, libs=()):
    return subprocess.run([cc, src, out, "-I", "cpp/c/port"] + list(libs), cwd=R,
                          capture_output=True, text=True, timeout=600)


def check(cc, d, tag, src):
    """编译并在 VM 上运行。→ (True/False, 细节)。"""
    c, t = os.path.join(d, tag + ".c"), os.path.join(d, tag + ".trv")
    with open(c, "w", encoding="utf-8") as fp:
        fp.write(src)
    if os.path.exists(t):
        os.remove(t)
    r = compile_src(cc, c, t)
    if r.returncode or not os.path.exists(t):
        return False, "编译失败 " + " ".join((r.stderr or "").split())[-150:]
    v = subprocess.run([VM, "-m", "50000000", t], cwd=R, capture_output=True, text=True, timeout=600)
    if v.returncode != WANT:
        return False, "退出码 %d%s" % (v.returncode, ("  " + " ".join((v.stderr or "").split())[-90:]) if v.stderr else "")
    return True, ""


def slots(cc, d, tag, src):
    """只编译，取指令槽数。→ (槽数, None) 或 (-1, 编译失败信息)。"""
    c, t = os.path.join(d, tag + ".c"), os.path.join(d, tag + ".trv")
    with open(c, "w", encoding="utf-8") as fp:
        fp.write(src)
    if os.path.exists(t):
        os.remove(t)
    r = compile_src(cc, c, t)
    m = re.search(r": (\d+) instructions ->", r.stderr or "")
    if r.returncode or not os.path.exists(t) or not m:
        return -1, "编译失败 " + " ".join((r.stderr or "").split())[-120:]
    return int(m.group(1)), None


# ---------------------------------------------------------------- 段
def sel(only, cid):
    """only 为空 = 整段都跑；否则只跑点名的用例。"""
    return not only or cid in only


def section_h(cc, d, emit, only):
    for i, src in ((1, loop_prog(60)), (2, loop_prog(55, 400)), (3, loop_prog(0, 0, 300)), (4, cross_prog(60, "zero")),
                   (5, cross_prog(150, "reg")), (6, multi_prog(100))):
        if sel(only, "H%d" % i):
            c = os.path.join(d, "host%d.c" % i)
            with open(c, "w", encoding="utf-8") as fp:
                fp.write(src)
            got = host_oracle(c)
            emit("H", "H%d 生成器自检（宿主）：退出码 %d" % (i, WANT), got == WANT, "宿主得 %s" % got)


def section_a(cc, d, emit, only):
    for i, n in enumerate([54, 55, 56, 58, 60, 70, 80, 100, 150, 200, 300], 1):
        if sel(only, "A%02d" % i):
            ok, det = check(cc, d, "a%02d" % i, loop_prog(n))
            emit("A", "A%02d 引用 → 循环 N=%d：编过且自校验通过" % (i, n), ok, det)


def section_b(cc, d, emit, only):
    cases = [(54, 400), (55, 400), (55, 600), (55, 900), (60, 400), (60, 600),
             (60, 900), (80, 600), (80, 900), (100, 600), (100, 900), (150, 900)]
    for i, (n, k) in enumerate(cases, 1):
        if sel(only, "B%02d" % i):
            ok, det = check(cc, d, "b%02d" % i, loop_prog(n, k))
            emit("B", "B%02d 引用 → 循环 N=%d + 尾部 %d 条：自校验通过" % (i, n, k), ok, det)


def section_c(cc, d, emit, only):
    for i, n in enumerate(range(0, 130, 10), 1):
        if sel(only, "C%02d" % i):
            ok, det = check(cc, d, "c%02d" % i, loop_prog(n))
            emit("C", "C%02d 扫描 N=%d：自校验通过" % (i, n), ok, det)


def section_d(cc, d, emit, only):
    cases = [
        ("D01 后向引用（g 先定义）N=60", loop_prog(60, g_first=True)),
        ("D02 后向引用（g 先定义）N=150", loop_prog(150, g_first=True)),
        ("D03 多个函数的引用 N=100", multi_prog(100)),
        ("D04 多个函数的引用 N=200", multi_prog(200)),
        ("D05 跨过引用的前向分支（与零比较）N=60", cross_prog(60, "zero")),
        ("D06 跨过引用的前向分支（与零比较）N=150", cross_prog(150, "zero")),
        ("D07 跨过引用的前向分支（两寄存器）N=60", cross_prog(60, "reg")),
        ("D08 跨过引用的前向分支（两寄存器）N=150", cross_prog(150, "reg")),
        ("D09 长循环 × 引用 N=60 + 体长 100", loop_prog(60, 0, 100)),
        ("D10 长循环 × 引用 N=150 + 体长 300", loop_prog(150, 0, 300)),
        ("D11 前向长跳之后才是引用 N=60 与循环", longjump_prog(60)),
        ("D12 引用 + 循环 + 尾部 + 体长 300", loop_prog(100, 900, 300)),
    ]
    for name, src in cases:
        if sel(only, name.split()[0]):
            ok, det = check(cc, d, name.split()[0].lower(), src)
            emit("D", name + "：自校验通过", ok, det)


def section_e(cc, d, emit, only):
    cases = [(0, 100), (0, 300), (0, 600), (60, 100), (60, 300), (60, 600)]
    for i, (n, k) in enumerate(cases, 1):
        if sel(only, "E%d" % i):
            ok, det = check(cc, d, "e%d" % i, loop_prog(n, 0, k))
            emit("E", "E%d 真长回边（体长 %d）× 引用 N=%d：自校验通过" % (i, k, n), ok, det)


def section_g(cc, d, emit, only):
    """无误标不变量。被弛豫的分支多占 1 槽——跨引用分支的编码开销必须与引用很少时相同。"""
    base = {}
    for kind in ("zero", "reg"):              # 基准取 N=10：引用太少，首轮 7 槽预占也撑不出越窗
        s1, e1 = slots(cc, d, "g_t1_10_%s" % kind, cross_prog(10, kind))
        s2, e2 = slots(cc, d, "g_t2_10", cross_prog(10, "none"))
        base[kind] = (s1 - s2, e1 or e2)
    for i, (kind, n) in enumerate([("zero", 60), ("zero", 150), ("reg", 60), ("reg", 150)], 1):
        if sel(only, "G%d" % i):
            b0, err0 = base[kind]
            s1, e1 = slots(cc, d, "g_t1_%d_%s" % (n, kind), cross_prog(n, kind))
            s2, e2 = slots(cc, d, "g_t2_%d" % n, cross_prog(n, "none"))
            ok = s1 >= 0 and s2 >= 0 and b0 >= 0 and (s1 - s2) == b0
            emit("G", "G%d 跨过 %d 处引用的前向分支（%s）没有被弛豫：开销 %d 槽 = 10 处引用时 %d 槽"
                 % (i, n, "与零比较" if kind == "zero" else "两寄存器", s1 - s2, b0), ok, e1 or e2 or err0)
    ref = {}
    for n in (0,):
        sa, ea = slots(cc, d, "g_r%d_200" % n, region_prog(n, 200))
        sb, eb = slots(cc, d, "g_r%d_100" % n, region_prog(n, 100))
        ref[n] = (sa - sb, ea or eb)
    for i, n in enumerate([60, 100, 150], 5):
        if sel(only, "G%d" % i):
            sa, ea = slots(cc, d, "g_r%d_200" % n, region_prog(n, 200))
            sb, eb = slots(cc, d, "g_r%d_100" % n, region_prog(n, 100))
            ok = sa >= 0 and sb >= 0 and ref[0][0] >= 0 and (sa - sb) == ref[0][0]
            emit("G", "G%d 引用之后 100 个小函数的槽数增量（%d）= 无引用时（%d）" % (i, sa - sb, ref[0][0]), ok, ea or eb or ref[0][1])


def section_s(text, emit, only):
    def once(name, needle, n=1):
        if sel(only, name.split()[0]):
            k = text.count(needle)
            emit("S", name, k == n, "出现 %d 次" % k)
    once("S01 判定轮 rlx_decide_pass 有定义", "static void rlx_decide_pass(void){")
    once("S02 判定轮只有一处调用", "        rlx_decide_pass();")
    once("S03 判定放在布局定点之后（调用之前先查 labels_settled）",
         "        if(!labels_settled()) break;\n        ASM.RELAX_HIT=0;\n        rlx_decide_pass();")
    once("S04 定点判据 = 标签位置逐项相同", "for(int q=0;q<LINK.NLAB;q++) if(lt_at(0,q)->idx!=lt_at(1,q)->idx) return 0;")
    once("S05 计数轮不再编码（旧的边数边判已撤）", "while(idx!=prev && rounds<10){", 0)
    once("S06 已标记的分支固定为反条件短跳、不走 TC 压缩",
         "        if(rp>=0){\n            if(lt>=0) ASM.RLX_LV[rp]=lt;\n            int rev=(d->fu%2)?d->fu-1:d->fu+1;\n            return encS(d->op,2,b1,b0,rev);\n        }")
    once("S07 已标记的 veneer 刷新目标槽", "            if(lt>=0) ASM.RLX_LV[rp]=lt;\n            if(!ASM.RELAX_MODE) return encU(O_JAL,jimm,b0);")
    once("S08 编码轮 veneer 的目标槽每次刷新",
         "                    int lt=rec_label_slot(rec_a(rec),0);\n                    if(lt>=0) ASM.RLX_LV[rlx]=lt;")
    once("S09 定点不收敛是硬错误", "汇编定点不收敛")
    once("S10 编码布局与计数布局不一致是硬错误", "编码布局与计数布局不一致")
    once("S11 编码轮到上限仍在发现越窗是硬错误", "if(!encoded){")
    once("S12 判距对象 = 条件分支 + JAL",
         'return !strcmp(d->n,"JAL")||(d->fmt==2&&d->op!=20&&!rec_is_store(d->n));')
    once("S13 判定轮的坐标 = 进入本轮时的布局（本轮新标记不占槽）",
         "idx += (was>=0&&ASM.RLX_TRAMPO[was]) ? TRV_TRAMPO_SLOTS : 1 + (was>=0);")


SECTIONS = "H,A,B,C,D,E,G,S"
FUNCS = {"H": section_h, "A": section_a, "B": section_b, "C": section_c, "D": section_d, "E": section_e, "G": section_g}


# ---------------------------------------------------------------- --red
def short_probe(exe, d, tag):
    """短探针（跨过 60 处引用的前向分支）：→ (产物 sha256 或 None, 编译退出码)。"""
    src, trv = os.path.join(d, tag + "_cross.c"), os.path.join(d, tag + "_cross.trv")
    with open(src, "w", encoding="utf-8") as fp:
        fp.write(cross_prog(60, "zero"))
    if os.path.exists(trv):
        os.remove(trv)
    r = compile_src(exe, src, trv)
    h = None
    if os.path.exists(trv):
        with open(trv, "rb") as f:
            h = hashlib.sha256(f.read()).hexdigest()
    return h, r.returncode


def long_probe(exe, d, tag):
    """长分支探针（引用 60 处 + 体长 300 的循环：回边真越窗）：→ (产物 sha256 或 None, 编译退出码)。"""
    src, trv = os.path.join(d, tag + "_long.c"), os.path.join(d, tag + "_long.trv")
    with open(src, "w", encoding="utf-8") as fp:
        fp.write(loop_prog(60, 0, 300))
    if os.path.exists(trv):
        os.remove(trv)
    r = compile_src(exe, src, trv)
    h = None
    if os.path.exists(trv):
        with open(trv, "rb") as f:
            h = hashlib.sha256(f.read()).hexdigest()
    return h, r.returncode


MUTATIONS = [
    dict(tag="M1 判定轮不跑（长分支再没人打标记）", probe=long_probe, s=("E1", "E2", "E3", "E4", "E5", "E6"),
         rel="cc/cg/be_obj_write.c",
         subs=[("        rlx_decide_pass();                     /* 布局定点后判越窗；有新标记 → 布局要变 → 回去重数 */",
                "        /* 变异：不判定 */")]),
    dict(tag="M3 每一轮都判定（布局没定点就判）", probe=short_probe, s=("G1", "G2", "G3", "G4"),
         rel="cc/cg/be_asm.c",
         subs=[("    if(LINK.NLAB!=LINK.NPLAB) return 0;\n    for(int q=0;q<LINK.NLAB;q++) if(lt_at(0,q)->idx!=lt_at(1,q)->idx) return 0;",
                "    if(0) return 0;\n    for(int q=0;q<LINK.NLAB;q++) if(0) return 0;")]),
]


def _sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def mutation_selfcheck(texts, d):
    """把被测源码的编译闭包拷进草稿目录，逐条变异。返回 [(名, 抓到没, 细节)]。"""
    dd = os.path.join(d, "mut")
    rel_cc = os.path.relpath(CC_SRC, R).replace(os.sep, "/")
    if rel_cc.startswith(".."):
        return [("变异自证", False, "被测源码不在仓库内——变异自证只对工作树跑")]
    files = [(p, os.path.relpath(p, R).replace(os.sep, "/")) for p in unity_deps(CC_SRC)]
    if any(r.startswith("..") for _, r in files):
        return [("变异自证", False, "编译闭包不全在仓库内")]

    def restore():
        for p, r in files:
            os.makedirs(os.path.dirname(os.path.join(dd, r)), exist_ok=True)
            shutil.copyfile(p, os.path.join(dd, r))

    def build():
        exe = os.path.join(dd, "cc_mut")
        if os.path.exists(exe):
            os.remove(exe)
        r = subprocess.run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC
                           + ["-I", os.path.join(dd, "cc"), "-o", exe, os.path.join(dd, rel_cc)],
                           cwd=R, capture_output=True, text=True, timeout=600)
        return (_sha(exe), exe) if r.returncode == 0 and os.path.exists(exe) else (None, " ".join(r.stderr.split())[-200:])

    def run_ids(exe, ids):
        red, first = 0, ""
        for sec in sorted({i[0] for i in ids}):
            rows = []

            def emit(_s, name, ok, detail=""):
                rows.append((ok, detail))

            FUNCS[sec](exe, dd, emit, {i for i in ids if i[0] == sec})
            bad = [r for r in rows if not r[0]]
            red += len(bad)
            first = first or (bad[0][1] if bad else "")
        return red, first

    restore()
    sha_ref, cc_ref = build()
    if sha_ref is None:
        return [("原样源码用同一命令重编", False, cc_ref)]
    e_ids = ["E1", "E2", "E3", "E4", "E5", "E6"]
    g_ids = ["G1", "G2", "G3", "G4"]
    n_e, f_e = run_ids(cc_ref, e_ids)
    n_g, f_g = run_ids(cc_ref, g_ids)
    ref_probe = {M["tag"]: M["probe"](cc_ref, dd, "ref_" + M["probe"].__name__) for M in MUTATIONS}
    ok_ref = n_e == 0 and n_g == 0 and all(h is not None and rc == 0 for h, rc in ref_probe.values())
    res = [("原样源码用同一命令重编：探针编得出，E / G 指定用例全绿", ok_ref,
           "E 红 %d%s；G 红 %d%s；探针 %s" % (n_e, ("：" + f_e) if f_e else "", n_g, ("：" + f_g) if f_g else "",
                                          [rc for _, rc in ref_probe.values()]))]
    for M in MUTATIONS:
        restore()
        target_rel = M.get("rel", rel_cc)
        target_text = texts.get(target_rel, "")
        miss = ["锚出现 %d 次：%r" % (target_text.count(old), old[:48]) for old, _ in M["subs"] if target_text.count(old) != 1]
        if miss:
            res.append((M["tag"], False, "；".join(miss)))
            continue
        mut = target_text
        for old, nw in M["subs"]:
            mut = mut.replace(old, nw)
        with open(os.path.join(dd, target_rel), "w", encoding="utf-8") as f:
            f.write(mut)
        sha_mut, exe = build()
        if sha_mut is None:
            res.append((M["tag"], False, "变异体编译失败（记未命中）：" + exe))
            continue
        if sha_mut == sha_ref:
            res.append((M["tag"], False, "变异体与原样二进制逐字节相同（死代码，未真正生效）"))
            continue
        got = M["probe"](exe, dd, "mut")
        if got == ref_probe[M["tag"]]:
            res.append((M["tag"], False, "探针产物与退出码都同原样（未真正生效）"))
            continue
        n, first = run_ids(exe, list(M["s"]))
        res.append((M["tag"], n == len(M["s"]),
                    "探针 rc=%d；指定判据红 %d/%d%s" % (got[1], n, len(M["s"]),
                                                   ("：" + first) if first else "——没抓到")))
    restore()
    return res


# ---------------------------------------------------------------- main
def main():
    argv = sys.argv[1:]
    only = set(next((a[7:] for a in argv if a.startswith("--only=")), SECTIONS).split(","))
    d = os.path.dirname(_bootstrap.scratch("relax_fixpoint", "placeholder"))
    os.makedirs(d, exist_ok=True)
    rows = []

    def emit(sec, name, ok, detail=""):
        rows.append((name.split()[0], ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", name, (": " + " ".join(str(detail).split())[:300]) if (detail and not ok) else ""))
        sys.stdout.flush()

    if "--red" in argv:
        cc = os.environ.get("TRV_RELAX_CC") or build_host_cc()
        texts = {}
        for p in [CC_SRC] + CC_MODS:
            if os.path.isfile(p):
                texts[os.path.relpath(p, R).replace(os.sep, "/")] = open(p, encoding="utf-8", errors="replace").read()
        print("== 变异自证（被测源码：%s）==" % ", ".join(sorted(M["rel"] for M in MUTATIONS)))
        res = mutation_selfcheck(texts, d)
        for name, hit, detail in res:
            print("%-4s %s%s" % ("通过" if hit else "不通过", name, (": " + detail) if detail else ""))
        n = sum(1 for _, hit, _ in res if hit)
        print("RESULT PASS %d/%d" % (n, len(res)))
        return 0 if n == len(res) else 1

    cc = os.environ.get("TRV_RELAX_CC") or build_host_cc()
    for sec in "HABCDEGS":
        if any(o == sec or o.startswith(sec) for o in only):
            ids = {o for o in only if o.startswith(sec) and o != sec}
            fn = section_s if sec == "S" else FUNCS[sec]
            if sec == "S":
                section_s(read_source(), emit, ids)
            else:
                fn(cc, d, emit, ids)
    npass, nfail = sum(1 for _, ok in rows if ok), sum(1 for _, ok in rows if not ok)
    ran = {cid for cid, _ in rows}
    missing = [key for key in only if not any(cid == key or cid[0] == key for cid in ran)]
    if missing or (only == set(SECTIONS.split(",")) and len(ran) != 80):
        print("FAIL 用例覆盖不足：实际 %d，未命中 %s" % (len(ran), missing))
        return 2
    print("relax fixpoint：PASS %d / FAIL %d（被测：编译器 %s / 源码 %s）" % (npass, nfail,
          os.environ.get("TRV_RELAX_CC") or "工作树", CC_SRC))
    print("RESULT PASS %d / FAIL %d" % (npass, nfail))
    return 0 if nfail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
