#!/usr/bin/env python3
"""X1-T0b 双轨锁（RFC-M4-02）：TRV_CPP_IR=0（C 文本路径）与 TRV_CPP_IR=1（Typed-HIR 直出路径）
最终 .trv 逐字节相同 + 双向防真空计数 + 负例 + 变异红。

覆盖：
  C  模块集（T0b-1：13 文件 / 61 函数 / 790 节点）+ 合成正例（全局读写、指针局部解引用存储）：
     每个程序 mode 0 = tricpp 写 .c → trirv_cc → .trv；
     mode 1 = tricpp 写 .hir（无 .c）→ trirv_cc --hir → .trv；两轨最终 .trv 逐字节相同，且 mode 1 退出码与 Golden 一致。
     楔子 test48_div_zero 另带 T0a 的细粒度锚点。
  P  防真空（G-NOT-VACUOUS）：mode 1 的 tricpp stderr 打 CPPIR fns=<F> nodes=<N>、trirv_cc --hir 打 HIRCONS fns=<F> nodes=<N>；
     <F>/<N> 钉在 C 前端自己的 HIR 读数上（T0b-1 对拍时逐文件核过：两轨的 HIR 同形，不只是「>0」）；mode 0 无 CPPIR；
     mode 1 目录里有 .hir 且没有 .c。
  S  全语料扫描：cpp/tests 的每一份程序过一遍直出路径，只许三种结局——rc=0 且有 .hir（本批范围内）/
     rc=1 且无产物（越界拒绝）/ rc=2 且无产物（前端诊断：负例程序）；信号、rc>=3、失败却留下产物都是
     生产者的崩溃路径。直出成功的每一份（模块集之外也算）都必须两轨逐字节相同。
  N  负例：
     - 入口互斥：默认 trirv_cc 喂 .hir、trirv_cc --hir 喂 .c 都必须非零失败且无 .trv；
     - 生产者越界（T0b-2 才收的形态）：同一份源码 mode 0 必须能降级（否则负例是假的），mode 1 必须非零失败且不留下
       .c/.hir（禁止静默回退 C 文本）；
     - 消费侧畸形模块文本：截断 / 坏类型 / 坏结构体 / 坏节点引用 / 重复 / 越界 / 孤儿节点 / RETURN 与返回类型不自洽，
       一律拒收且无 .trv。
  M  变异红：在真实模块文本的副本里改常量 / 换比较 / 换实参序 / 换存储形态 / 改语句序 / 改全局初值，
     产物必须不同或编译失败（证明测试不是在比较两份相同输入）。
"""
import glob
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_cport, build_host_cc

ROOT = _bootstrap._R
CPP_DIR = os.path.join("cpp", "tests")
WEDGE = os.path.join(CPP_DIR, "test48_div_zero.cpp")
WEDGE_EXIT = 136      # Golden 冻结点 449962d：test48_div_zero.cpp exit 136

# T0b-1 模块集：(源文件, Golden 退出码, 函数数, HIR 节点数)。Golden 取自 tests/cpp_frontend_e2e.py；
# 函数数 / 节点数 = C 前端自己的 HIR 读数（降级 C → trirv_cc 的节点表），两轨的 CPPIR / HIRCONS 都钉在这上面。
MODULES = [
    ("test01_counter.cpp", 2, 4, 37),
    ("test04_ref.cpp", 99, 4, 29),
    ("test05_refparam.cpp", 25, 4, 42),
    ("test06_const.cpp", 19, 5, 46),
    ("test11_default.cpp", 69, 4, 78),
    ("test13_namespaces.cpp", 44, 7, 76),
    ("test14_externc.cpp", 25, 4, 50),
    ("test20_static.cpp", 9, 4, 75),
    ("test22_nested.cpp", 17, 5, 64),
    ("test50_default_methods.cpp", 69, 5, 97),
    ("test51_operator_more.cpp", 94, 8, 125),
    ("test56_namespace_free.cpp", 26, 6, 63),
]
# 楔子：1 函数 / 8 节点，合计 13 文件 / 61 函数 / 790 节点。
# 合成正例：13 个文件都没碰到、但属于 T0b-1 范围的形态。全局读写是 T0a 的越界负例（当时必须拒绝），
# T0b-1 起转正——转正必须有正例盯着，否则「撤负例」就等于删覆盖（2026-12-18 全语料扫描实测：
# 函数体读写全局会走错分支，13 个文件一个都没碰到）。
SYNTH = [
    ("全局读写", "int g = 5;\nint main() { g = g + 1; return g; }\n", 6, 1, 10),
    ("指针局部 + 解引用存储", "int main() { int x = 0; int* p = &x; *p = 7; return x; }\n", 7, 1, 14),
]

# 生产者越界形态（T0b-1 的直出范围之外；T0b-2 收）。每条都必须是 mode 0 能降级的合法程序。
OUT_OF_SCOPE = [
    ("for 循环", "int main() { int s = 0; for (int i = 0; i < 3; i = i + 1) s = s + i; return s; }"),
    ("while 循环", "int main() { int n = 3; while (n > 0) n = n - 1; return n; }"),
    ("switch", "int main() { int a = 2; switch (a) { case 2: return 5; } return 0; }"),
    ("break", "int main() { int n = 0; while (1) { n = n + 1; if (n > 2) break; } return n; }"),
    ("三目", "int main() { int a = 1; return a > 0 ? 7 : 8; }"),
    ("逻辑与", "int main() { int a = 1; return a && 0; }"),
    ("逻辑或", "int main() { int a = 1; return a || 0; }"),
    ("后置 ++", "int main() { int a = 1; a++; return a; }"),
    ("前置 --", "int main() { int a = 1; --a; return a; }"),
    ("复合赋值", "int main() { int a = 1; a += 2; return a; }"),
    ("char 字面量", "int main() { char c = 'x'; return c; }"),
    ("bool 字面量", "int main() { bool b = true; return b; }"),
    ("强制转换", "int main() { int a = 300; char c = static_cast<char>(a); return c; }"),
    ("new/delete", "class B { public: int x; B(int v) : x(v) {} }; "
                   "int main() { B* p = new B(5); int v = p->x; delete p; return v; }"),
    ("析构函数", "class S { public: int x; ~S() {} }; int main() { S s; s.x = 1; return s.x; }"),
    ("try/catch", "int main() { try { return 1; } catch (...) { return 2; } }"),
    ("虚函数", "class B { public: virtual int f() { return 1; } }; int main() { B b; return b.f(); }"),
    ("继承", "class B { public: int x; }; class D : public B { public: int y; }; "
             "int main() { D d; d.y = 2; return d.y; }"),
]


def run(cmd, env=None, cwd=ROOT, timeout=180):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                          errors="replace", timeout=timeout, env=env)


def vm_exit(trv):
    v = run([os.path.join(ROOT, "vm", "bin", "trirv_vm"), os.path.relpath(trv, ROOT)])
    m = re.search(r"exit=(\d+)", v.stderr)
    return int(m.group(1)) & 0xFF if m else None


def find_line(ls, pred, what):
    """锚点必须存在：缺了就抛，不许静默跳过（否则负例/变异会变成空转）。"""
    for i, line in enumerate(ls):
        if pred(line):
            return i
    raise LookupError("锚点缺失：" + what)


def set_tok(line, i, val):
    p = line.split()
    p[i] = str(val)
    return " ".join(p)


def main():
    rows = []

    def check(tag, cond, detail=""):
        rows.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + tag + (("  " + str(detail)[:260]) if not cond else ""))

    tricpp = os.environ.get("TRV_CPP_IR_TRICPP") or build_cport()
    cc = os.environ.get("TRV_CPP_IR_CC") or build_host_cc()
    d = _bootstrap.run_dir()
    os.makedirs(d, exist_ok=True)
    env0 = dict(os.environ)
    env0.pop("TRV_CPP_IR", None)
    env1 = dict(os.environ, TRV_CPP_IR="1")

    def rel(p):
        return os.path.relpath(p, ROOT)

    def rm(*ps):
        for p in ps:
            if os.path.exists(p):
                os.remove(p)

    texts = {}      # 文件名（不含扩展名）→ 模块文本行
    trv1_of = {}    # → mode 1 的 .trv

    # ---- 模式 0：C 文本路径（楔子） ----
    w_c0 = os.path.join(d, "ir0.c")
    w_trv0 = os.path.join(d, "ir0.trv")
    rm(w_c0, w_trv0)
    r = run([tricpp, WEDGE, rel(w_c0)], env=env0)
    check("C mode 0 tricpp 写 C 文本 rc=0 且有 .c", r.returncode == 0 and os.path.exists(w_c0),
          (r.stderr or "")[-200:])
    check("P mode 0 不出现 CPPIR 计数", "CPPIR" not in (r.stderr or ""), (r.stderr or "")[-120:])
    r = run([cc, "-I", "cpp/c/port", rel(w_c0), rel(w_trv0)])
    check("C mode 0 trirv_cc 编译 rc=0 且有 .trv", r.returncode == 0 and os.path.exists(w_trv0),
          (r.stderr or "")[-200:])
    e0 = vm_exit(w_trv0) if os.path.exists(w_trv0) else None
    check("C mode 0 VM exit == Golden（%d）" % WEDGE_EXIT, e0 == WEDGE_EXIT, "got=%r" % e0)

    # ---- 模式 1：IR 直出路径（TRV_CPP_IR=1），楔子 ----
    w_hir = os.path.join(d, "ir1.hir")
    w_c1 = os.path.join(d, "ir1.c")
    w_trv1 = os.path.join(d, "ir1.trv")
    rm(w_hir, w_c1, w_trv1)
    r = run([tricpp, WEDGE, rel(w_hir)], env=env1)
    check("C mode 1 tricpp 写 .hir rc=0 且有 .hir", r.returncode == 0 and os.path.exists(w_hir),
          (r.stderr or "")[-200:])
    check("P mode 1 tricpp 输出 CPPIR fns=1 nodes=8（真的产出了节点）",
          re.search(r"^CPPIR fns=1 nodes=8$", r.stderr or "", re.M) is not None,
          (r.stderr or "")[-160:])
    check("P mode 1 tricpp 不留下 C 文本（.c 不存在）", not os.path.exists(w_c1))
    if os.path.exists(w_hir):
        ht = open(w_hir, encoding="utf-8", errors="replace").read()
        check("P mode 1 .hir 是 HIR 1 文本且带 FUNC/ROOT/ENDFUNC",
              ht.startswith("HIR 1\n") and "FUNC main " in ht and "\nROOT " in ht
              and "\nENDFUNC\n" in ht, ht[:120])
        r = run([cc, "--hir", rel(w_hir), rel(w_trv1)])
        check("C mode 1 trirv_cc --hir 编译 rc=0 且有 .trv", r.returncode == 0 and os.path.exists(w_trv1),
              (r.stderr or "")[-200:])
        check("P mode 1 trirv_cc --hir 输出 HIRCONS fns=1 nodes=8",
              re.search(r"^HIRCONS fns=1 nodes=8$", r.stderr or "", re.M) is not None,
              (r.stderr or "")[-160:])
        if os.path.exists(w_trv1) and os.path.exists(w_trv0):
            same = open(w_trv0, "rb").read() == open(w_trv1, "rb").read()
            check("C 两轨最终 .trv 逐字节相同（C 文本路径 vs IR 直出）", same,
                  "size=%d/%d" % (os.path.getsize(w_trv0), os.path.getsize(w_trv1)))
        e1 = vm_exit(w_trv1) if os.path.exists(w_trv1) else None
        check("C mode 1 VM exit == Golden（%d）" % WEDGE_EXIT, e1 == WEDGE_EXIT, "got=%r" % e1)
    if os.path.exists(w_hir) and os.path.exists(w_trv1):
        texts["test48_div_zero"] = open(w_hir, encoding="utf-8", errors="replace").read().split("\n")
        trv1_of["test48_div_zero"] = w_trv1

    # ---- 模块集：其余 12 个文件，两轨逐文件对拍 ----
    for src, golden, nf, nn in MODULES:
        stem = src[:-4]
        tag = "M " + stem
        srcp = os.path.join(CPP_DIR, src)
        c_rel = os.path.join(d, stem + "_0.c")
        trv0 = os.path.join(d, stem + "_0.trv")
        hir_rel = os.path.join(d, stem + "_1.hir")
        c1_rel = os.path.join(d, stem + "_1.c")
        trv1 = os.path.join(d, stem + "_1.trv")
        rm(c_rel, trv0, hir_rel, c1_rel, trv1)
        r = run([tricpp, srcp, rel(c_rel)], env=env0)
        ok = r.returncode == 0 and os.path.exists(c_rel) and "CPPIR" not in (r.stderr or "")
        if ok:
            r = run([cc, "-I", "cpp/c/port", rel(c_rel), rel(trv0)])
            ok = r.returncode == 0 and os.path.exists(trv0)
        e0 = vm_exit(trv0) if ok else None
        check("%s mode 0：降级 C → .trv，VM exit == Golden（%d），无 CPPIR" % (tag, golden),
              ok and e0 == golden, "rc=%r exit=%r %s" % (r.returncode, e0, (r.stderr or "")[-160:]))
        r = run([tricpp, srcp, rel(hir_rel)], env=env1)
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check("%s P mode 1 生产者：rc=0、有 .hir、无 .c、CPPIR fns=%d nodes=%d" % (tag, nf, nn),
              r.returncode == 0 and os.path.exists(hir_rel) and not os.path.exists(c1_rel)
              and cp is not None and (int(cp.group(1)), int(cp.group(2))) == (nf, nn),
              "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
        hc = None
        if os.path.exists(hir_rel):
            r = run([cc, "--hir", rel(hir_rel), rel(trv1)])
            hc = re.search(r"^HIRCONS fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
            check("%s P mode 1 消费者：rc=0、HIRCONS fns=%d nodes=%d" % (tag, nf, nn),
                  r.returncode == 0 and os.path.exists(trv1) and hc is not None
                  and (int(hc.group(1)), int(hc.group(2))) == (nf, nn),
                  "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
            texts[stem] = open(hir_rel, encoding="utf-8", errors="replace").read().split("\n")
        else:
            check("%s P mode 1 消费者：有 .hir 可读" % tag, False)
        same = (os.path.exists(trv0) and os.path.exists(trv1)
                and open(trv0, "rb").read() == open(trv1, "rb").read())
        check("%s C 两轨最终 .trv 逐字节相同" % tag, same,
              "size=%s/%s" % (os.path.getsize(trv0) if os.path.exists(trv0) else "-",
                              os.path.getsize(trv1) if os.path.exists(trv1) else "-"))
        e1 = vm_exit(trv1) if os.path.exists(trv1) else None
        check("%s C mode 1 VM exit == Golden（%d）" % (tag, golden), e1 == golden, "got=%r" % e1)
        if os.path.exists(trv1):
            trv1_of[stem] = trv1

    # ---- 合成正例：与模块集同一套两轨对拍 ----
    for label, srctext, golden, nf, nn in SYNTH:
        tag = "S " + label
        sp = os.path.join(d, "synth.cpp")
        open(sp, "w").write(srctext)
        c_rel = os.path.join(d, "synth_0.c")
        trv0 = os.path.join(d, "synth_0.trv")
        hir_rel = os.path.join(d, "synth_1.hir")
        c1_rel = os.path.join(d, "synth_1.c")
        trv1 = os.path.join(d, "synth_1.trv")
        rm(c_rel, trv0, hir_rel, c1_rel, trv1)
        r = run([tricpp, rel(sp), rel(c_rel)], env=env0)
        ok = r.returncode == 0 and os.path.exists(c_rel)
        if ok:
            r = run([cc, "-I", "cpp/c/port", rel(c_rel), rel(trv0)])
            ok = r.returncode == 0 and os.path.exists(trv0)
        e0 = vm_exit(trv0) if ok else None
        check("%s mode 0：降级 C → .trv，VM exit == 期望（%d）" % (tag, golden), ok and e0 == golden,
              "rc=%r exit=%r" % (r.returncode, e0))
        r = run([tricpp, rel(sp), rel(hir_rel)], env=env1)
        cp = re.search(r"^CPPIR fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
        check("%s P mode 1 生产者：rc=0、有 .hir、无 .c、CPPIR fns=%d nodes=%d" % (tag, nf, nn),
              r.returncode == 0 and os.path.exists(hir_rel) and not os.path.exists(c1_rel)
              and cp is not None and (int(cp.group(1)), int(cp.group(2))) == (nf, nn),
              "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
        hc = None
        if os.path.exists(hir_rel):
            r = run([cc, "--hir", rel(hir_rel), rel(trv1)])
            hc = re.search(r"^HIRCONS fns=(\d+) nodes=(\d+)$", r.stderr or "", re.M)
            check("%s P mode 1 消费者：rc=0、HIRCONS fns=%d nodes=%d" % (tag, nf, nn),
                  r.returncode == 0 and os.path.exists(trv1) and hc is not None
                  and (int(hc.group(1)), int(hc.group(2))) == (nf, nn),
                  "rc=%r %s" % (r.returncode, (r.stderr or "")[-200:]))
        else:
            check("%s P mode 1 消费者：有 .hir 可读" % tag, False)
        same = (os.path.exists(trv0) and os.path.exists(trv1)
                and open(trv0, "rb").read() == open(trv1, "rb").read())
        check("%s C 两轨最终 .trv 逐字节相同" % tag, same,
              "size=%s/%s" % (os.path.getsize(trv0) if os.path.exists(trv0) else "-",
                              os.path.getsize(trv1) if os.path.exists(trv1) else "-"))
        e1 = vm_exit(trv1) if os.path.exists(trv1) else None
        check("%s C mode 1 VM exit == 期望（%d）" % (tag, golden), e1 == golden, "got=%r" % e1)

    # ---- 全语料扫描：直出路径不许有崩溃路径；成功的必须两轨逐字节相同 ----
    pinned = set(x[0] for x in MODULES) | {"test48_div_zero.cpp"}
    sweep = dict(ok=0, rej=0, diag=0, same=0, nolink=0)
    sweep_bad = []
    sw_hir = os.path.join(d, "sweep.hir")
    sw_c = os.path.join(d, "sweep.c")
    sw_t0 = os.path.join(d, "sweep_0.trv")
    sw_t1 = os.path.join(d, "sweep_1.trv")
    for srcp in sorted(glob.glob(os.path.join(CPP_DIR, "*.cpp"))):
        name = os.path.basename(srcp)
        if name in pinned:
            continue                                   # 模块集已逐文件对拍
        rm(sw_hir, sw_c, sw_t0, sw_t1)
        r = run([tricpp, rel(srcp), rel(sw_hir)], env=env1)
        left = os.path.exists(sw_hir)
        last = (r.stderr.strip().split("\n") or [""])[-1]
        if r.returncode == 0 and left:
            sweep["ok"] += 1
            r0 = run([tricpp, rel(srcp), rel(sw_c)], env=env0)
            rc0 = run([cc, "-I", "cpp/c/port", rel(sw_c), rel(sw_t0)]) if os.path.exists(sw_c) else None
            rc1 = run([cc, "--hir", rel(sw_hir), rel(sw_t1)])
            if rc0 is None or rc0.returncode != 0 or not os.path.exists(sw_t0):
                sweep["nolink"] += 1                   # 降级 C 这一路编不出来（如要链 libc）：本项不比
            elif rc1.returncode != 0 or not os.path.exists(sw_t1) or \
                    open(sw_t0, "rb").read() != open(sw_t1, "rb").read():
                sweep_bad.append((name, "两轨产物不同或 --hir 失败", (rc1.stderr or "")[-100:]))
            else:
                sweep["same"] += 1
        elif r.returncode == 1 and not left and "未写任何产物" in last:
            sweep["rej"] += 1
        elif r.returncode == 2 and not left:
            sweep["diag"] += 1
        else:
            sweep_bad.append((name, "rc=%r 产物=%r" % (r.returncode, left), last[:100]))
        rm(sw_hir, sw_c, sw_t0, sw_t1)
    check("S 全语料扫描：直出路径无崩溃路径，直出成功的两轨逐字节相同（成功 %d：相同 %d / 未比 %d；越界拒绝 %d；"
          "前端诊断 %d）" % (sweep["ok"], sweep["same"], sweep["nolink"], sweep["rej"], sweep["diag"]),
          not sweep_bad, "; ".join("%s：%s %s" % b for b in sweep_bad[:4]))

    # ---- 消费侧：畸形模块文本一律拒收（rc!=0 且无 .trv）；变异的产物必须不同或编译失败 ----
    neg_hir = os.path.join(d, "neg.hir")
    neg_trv = os.path.join(d, "neg.trv")

    def compile_mut(ls):
        open(neg_hir, "w").write("\n".join(ls))
        rm(neg_trv)
        r = run([cc, "--hir", rel(neg_hir), rel(neg_trv)])
        return r, os.path.exists(neg_trv)

    def cons_neg(tag, stem, fn):
        orig = texts.get(stem)
        if orig is None:
            check("N " + tag, False, "基模块 %s 没有产出" % stem)
            return
        try:
            ls = fn(list(orig))
        except (LookupError, IndexError, ValueError) as ex:
            check("N " + tag, False, "构造失败：%s" % ex)
            return
        if ls == orig:
            check("N " + tag, False, "改写没有改变文本（负例是空的）")
            return
        r, made = compile_mut(ls)
        check("N " + tag, r.returncode != 0 and not made, "rc=%r trv=%r %s" % (r.returncode, made, (r.stderr or "")[-140:]))

    def mut_red(tag, stem, fn):
        orig = texts.get(stem)
        ref = trv1_of.get(stem)
        if orig is None or ref is None:
            check("M " + tag, False, "基模块 %s 没有产出" % stem)
            return
        try:
            ls = fn(list(orig))
        except (LookupError, IndexError, ValueError) as ex:
            check("M " + tag, False, "构造失败：%s" % ex)
            return
        if ls == orig:
            check("M " + tag, False, "变异没有改变文本（比较的是相同输入）")
            return
        r, made = compile_mut(ls)
        changed = (r.returncode != 0) or (not made) or (open(neg_trv, "rb").read() != open(ref, "rb").read())
        check("M " + tag, changed, "rc=%r trv=%r（产物与未变异的相同）" % (r.returncode, made))

    B = "test22_nested"      # 畸形负例的基模块：两个结构体、嵌套类、引用、构造语句、带值/不带值 return 都有

    def n_trunc_tail(ls):
        return ls[:-4]                                   # 丢掉末尾的 ROOT / ENDFUNC / END
    cons_neg("截断：丢尾部 ROOT/ENDFUNC/END", B, n_trunc_tail)

    def n_cut_mid(ls):
        i = find_line(ls, lambda l: l.startswith("FUNC "), "FUNC")
        return ls[:i + 12]
    cons_neg("截断：函数中途断掉", B, n_cut_mid)

    def n_root_oob(ls):
        i = find_line(ls, lambda l: l.startswith("ROOT "), "ROOT")
        ls[i] = set_tok(ls[i], 1, 9999)
        return ls
    cons_neg("坏节点引用：ROOT 指向不存在的节点", B, n_root_oob)

    def n_root_value(ls):
        i = find_line(ls, lambda l: l.startswith("ROOT "), "ROOT")
        ls[i] = set_tok(ls[i], 1, 0)
        return ls
    cons_neg("坏节点引用：ROOT 指向值节点", B, n_root_value)

    def n_missing_root(ls):
        del ls[find_line(ls, lambda l: l.startswith("ROOT "), "ROOT")]
        return ls
    cons_neg("缺 ROOT", B, n_missing_root)

    def n_call_self(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CALL " in l, "CALL")
        p = ls[i].split()
        p[-1] = p[1]                                     # 最后一个实参指向 CALL 自己
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏节点引用：CALL 实参自引用", B, n_call_self)

    def n_call_fwd(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CALL " in l, "CALL")
        p = ls[i].split()
        p[-1] = str(int(p[1]) + 3)                       # 指向后出现的节点
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏节点引用：CALL 实参前向引用", B, n_call_fwd)

    def n_slot_oob(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " LOCAL " in l, "LOCAL")
        ls[i] = set_tok(ls[i], 5, 77)
        return ls
    cons_neg("坏节点引用：LOCAL 槽号越界", B, n_slot_oob)

    def n_orphan(ls):
        # 在最后一个函数的 ROOT 前插一个谁也不引用的 CONST（序号顺延，格式合法）
        i = len(ls) - 1 - next(k for k, l in enumerate(reversed(ls)) if l.startswith("ROOT "))
        f = max(k for k, l in enumerate(ls[:i]) if l.startswith("FUNC "))
        nid = sum(1 for l in ls[f:i] if l.startswith("NODE "))
        ls.insert(i, "NODE %d CONST - int -1 7 -1 -1 -1 -" % nid)
        return ls
    cons_neg("孤儿节点：从 ROOT 不可达的 NODE", B, n_orphan)

    def n_dup_func(ls):
        i = find_line(ls, lambda l: l.startswith("FUNC "), "FUNC")
        j = find_line(ls, lambda l: l == "ENDFUNC", "ENDFUNC")
        ls[j + 1:j + 1] = ls[i:j + 1]
        return ls
    cons_neg("重复：同一 FUNC 出现两次", B, n_dup_func)

    def n_dup_node(ls):
        i = find_line(ls, lambda l: l.startswith("NODE 1 "), "NODE 1")
        ls.insert(i, ls[i])
        return ls
    cons_neg("重复：NODE 序号重复", B, n_dup_node)

    def n_dup_glob(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB "), "GLOB")
        ls.insert(i + 1, ls[i])
        return ls
    cons_neg("重复：GLOB 重名", B, n_dup_glob)

    def n_param_dup(ls):
        i = find_line(ls, lambda l: l.startswith("PARAM 1 "), "PARAM 1")
        j = find_line(ls, lambda l: l.startswith("PARAM 0 "), "PARAM 0")
        ls[i] = set_tok(ls[i], 2, ls[j].split()[2])
        return ls
    cons_neg("重复：形参重名", B, n_param_dup)

    def n_param_oob(ls):
        i = find_line(ls, lambda l: l.startswith("PARAM "), "PARAM")
        ls[i] = set_tok(ls[i], 1, 9)
        return ls
    cons_neg("越界：PARAM 下标超出形参数", B, n_param_oob)

    def slot_int(ls):
        return find_line(ls, lambda l: l.startswith("SLOT ") and " int " in l, "int 槽")

    def n_slot_tok(ls):
        i = slot_int(ls)
        ls[i] = ls[i].replace(" int ", " float ", 1)
        return ls
    cons_neg("坏类型：SLOT 的类型 token 不认识", B, n_slot_tok)

    def n_slot_void(ls):
        i = slot_int(ls)
        ls[i] = ls[i].replace(" int ", " void ", 1)
        return ls
    cons_neg("坏类型：SLOT 类型是 void", B, n_slot_void)

    def n_slot_inc(ls):
        i = slot_int(ls)
        ls[i] = ls[i].replace(" int ", " struct(NoSuch) ", 1)
        return ls
    cons_neg("坏类型：SLOT 类型是未完成的结构体", B, n_slot_inc)

    def n_slot_align(ls):
        i = slot_int(ls)
        ls[i] = set_tok(ls[i], 4, 1)
        return ls
    cons_neg("坏类型：SLOT 对齐低于自然对齐", B, n_slot_align)

    def n_ret_inc(ls):
        i = find_line(ls, lambda l: l.startswith("FUNC ") and " int " in l, "int 返回的 FUNC")
        ls[i] = ls[i].replace(" int ", " struct(NoSuch) ", 1)
        return ls
    cons_neg("坏类型：FUNC 返回类型是未完成的结构体", B, n_ret_inc)

    def n_ret_void_val(ls):
        # 第一个带值 return 所在的函数，返回类型改成 void
        j = find_line(ls, lambda l: l.startswith("NODE ") and " RETURN " in l and l.split()[7] != "-1", "带值 RETURN")
        f = max(k for k, l in enumerate(ls[:j]) if l.startswith("FUNC "))
        ls[f] = set_tok(ls[f], 2, "void")
        return ls
    cons_neg("不自洽：void 函数的 RETURN 带值", B, n_ret_void_val)

    def n_ret_bare(ls):
        j = find_line(ls, lambda l: l.startswith("NODE ") and " RETURN " in l and l.split()[7] != "-1", "带值 RETURN")
        ls[j] = set_tok(ls[j], 7, -1)
        return ls
    cons_neg("不自洽：非 void 函数的 RETURN 不带值", B, n_ret_bare)

    def struct_int(ls):
        return find_line(ls, lambda l: l.startswith("STRUCT ") and ":int:" in l, "含 int 字段的 STRUCT")

    def n_struct_inc(ls):
        i = struct_int(ls)
        ls[i] = ls[i].replace(":int:", ":struct(NoSuch):", 1)
        return ls
    cons_neg("坏结构体：字段类型是未声明的结构体", B, n_struct_inc)

    def n_struct_void(ls):
        i = struct_int(ls)
        ls[i] = ls[i].replace(":int:", ":void:", 1)
        return ls
    cons_neg("坏结构体：字段类型是 void", B, n_struct_void)

    def n_struct_off(ls):
        i = struct_int(ls)
        ls[i] = ls[i].replace(":int:0", ":int:5", 1)
        return ls
    cons_neg("坏结构体：字段偏移与自然布局不符", B, n_struct_off)

    def n_member_oob(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " MEMBER " in l, "MEMBER")
        ls[i] = set_tok(ls[i], 5, 500)
        return ls
    cons_neg("坏结构体：MEMBER 偏移越出结构体", B, n_member_oob)

    def n_glob_long(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB ") and " int " in l, "int GLOB")
        p = ls[i].split()
        p[5] += "ff"
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏全局：GLOB 初值数据长于 size", B, n_glob_long)

    def n_glob_arr(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB ") and "array(" in l, "数组 GLOB")
        ls[i] = set_tok(ls[i], 3, int(ls[i].split()[3]) - 2)
        return ls
    cons_neg("坏全局：数组 GLOB 的 size 小于类型尺寸", B, n_glob_arr)

    def n_str_len(ls):
        i = find_line(ls, lambda l: l.startswith("STR "), "STR")
        ls[i] = set_tok(ls[i], 1, 2)
        return ls
    cons_neg("坏字符串：STR 长度与十六进制不符", B, n_str_len)

    def n_str_hex(ls):
        i = find_line(ls, lambda l: l.startswith("STR "), "STR")
        p = ls[i].split()
        p[2] = "zz" + p[2][2:]
        ls[i] = " ".join(p)
        return ls
    cons_neg("坏字符串：STR 含非十六进制", B, n_str_hex)

    def n_unknown(ls):
        ls.insert(2, "WIDGET 3")
        return ls
    cons_neg("未知行类型", B, n_unknown)

    # ---- 负例：入口互斥 ----
    # 1) 默认 trirv_cc 喂 .hir 必须失败（首行 "HIR 1" 是非法 C）
    if os.path.exists(w_hir):
        bad_trv = os.path.join(d, "neg_default_hir.trv")
        rm(bad_trv)
        r = run([cc, "-I", "cpp/c/port", rel(w_hir), rel(bad_trv)])
        check("N 默认模式喂 .hir 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad_trv), "rc=%r" % r.returncode)
    # 2) --hir 喂 .c 必须失败
    bad2 = os.path.join(d, "neg_hir_c.trv")
    rm(bad2)
    if os.path.exists(w_c0):
        r = run([cc, "--hir", rel(w_c0), rel(bad2)])
        check("N --hir 喂 .c 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad2), "rc=%r" % r.returncode)
    # 3) 楔子上的轻量畸形：未知 op / 版本号错 / BIN 结果 void（T0a 既有锚点）
    if os.path.exists(w_hir):
        badhir = os.path.join(d, "malformed.hir")
        bad3 = os.path.join(d, "neg_malformed.trv")
        open(badhir, "w").write("HIR 1\nFUNC main int 0 0 0\nNODE 0 FROBNICATE - int -1 0 -1 -1 -1\nENDFUNC\n")
        rm(bad3)
        r = run([cc, "--hir", rel(badhir), rel(bad3)])
        check("N 未知 op 的 .hir 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
        open(badhir, "w").write("HIR 9\nFUNC main int 0 0 0\nENDFUNC\n")
        rm(bad3)
        r = run([cc, "--hir", rel(badhir), rel(bad3)])
        check("N HIR 版本非 1 必须拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
        vt = open(w_hir, encoding="utf-8", errors="replace").read()
        if "NODE 5 BIN DIV int" not in vt:
            check("N 类型违例锚点存在（NODE 5 BIN DIV int）", False)
        open(badhir, "w").write(vt.replace("NODE 5 BIN DIV int", "NODE 5 BIN DIV void"))
        rm(bad3)
        r = run([cc, "--hir", rel(badhir), rel(bad3)])
        check("N 类型违例 .hir（BIN 结果 void）被 hir_verify/加载层拒绝（rc!=0 且无 .trv）",
              r.returncode != 0 and not os.path.exists(bad3), "rc=%r" % r.returncode)
        mtxt = vt.replace("NODE 5 BIN DIV int", "NODE 5 BIN ADD int")
        if mtxt == vt:
            check("M 楔子变异锚点存在", False)
        else:
            mhir = os.path.join(d, "mutant.hir")
            mtrv = os.path.join(d, "mutant.trv")
            open(mhir, "w").write(mtxt)
            rm(mtrv)
            r = run([cc, "--hir", rel(mhir), rel(mtrv)])
            changed = ((r.returncode != 0) or (not os.path.exists(mtrv))
                       or (open(mtrv, "rb").read() != open(trv1_of["test48_div_zero"], "rb").read()))
            check("M 楔子变异红：.hir 的 BIN DIV→ADD 后产物不同或编译失败（测试非自比）", changed,
                  "rc=%r" % r.returncode)

    # ---- 变异红（模块级）：改真实模块文本，产物必须不同或编译失败 ----
    def m_const(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CONST " in l, "CONST")
        p = ls[i].split()
        p[6] = str(int(p[6]) + 1)
        ls[i] = " ".join(p)
        return ls
    mut_red("常量 +1", "test51_operator_more", m_const)

    def m_call_swap(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " CALL " in l and int(l.split()[11]) >= 2, "≥2 实参的 CALL")
        p = ls[i].split()
        p[-2], p[-1] = p[-1], p[-2]                      # 末两个实参互换
        ls[i] = " ".join(p)
        return ls
    mut_red("CALL 末两个实参互换", "test04_ref", m_call_swap)

    def m_icmp(ls):
        i = find_line(ls, lambda l: l.startswith("NODE ") and " ICMP " in l, "ICMP")
        p = ls[i].split()
        p[3] = "NE" if p[3] == "EQ" else "EQ"
        ls[i] = " ".join(p)
        return ls
    mut_red("ICMP 比较取反", "test51_operator_more", m_icmp)

    def m_store_sub(ls):
        # 靶子须是地址操作数为 LOCAL 的那种（指针局部 / 引用形参）：sub=1 才改变发射分支
        # （地址是 CALL/MEMBER 时发射器按节点种类已经走对，改 sub 不改代码——test04 的那条就不是靶子）
        def is_target(l):
            if not (l.startswith("NODE ") and " STORE 1 " in l):
                return False
            a = l.split()[7]
            return any(x.startswith("NODE %s LOCAL " % a) for x in ls)
        i = find_line(ls, is_target, "地址为 LOCAL 的解引用存储")
        ls[i] = ls[i].replace(" STORE 1 ", " STORE - ", 1)
        return ls
    mut_red("解引用存储改成普通存储（STORE sub 1→-，地址是指针局部）", "test05_refparam", m_store_sub)

    def m_seq_swap(ls):
        # 链根 SEQ(前面的链, 最后一条语句)：两端互换 = 最后一条语句挪到最前
        i = len(ls) - 1 - next(k for k, l in enumerate(reversed(ls)) if l.startswith("ROOT "))
        rid = ls[i].split()[1]
        j = find_line(ls, lambda l: l.startswith("NODE %s SEQ " % rid), "作为链根的 SEQ")
        p = ls[j].split()
        if p[7] == "-1" or p[8] == "-1":
            raise LookupError("链根 SEQ 有一端为空")
        p[7], p[8] = p[8], p[7]
        ls[j] = " ".join(p)
        return ls
    mut_red("语句链 SEQ 两端互换（最后一条语句挪到最前）", "test22_nested", m_seq_swap)

    def m_glob(ls):
        i = find_line(ls, lambda l: l.startswith("GLOB ") and "_tiid " in l, "_tiid 的 GLOB")
        p = ls[i].split()
        p[5] = "01" + p[5][2:]
        ls[i] = " ".join(p)
        return ls
    mut_red("全局 _tiid 初值改一个字节", "test22_nested", m_glob)

    # ---- 生产者越界：mode 0 能降级，mode 1 非零失败且不写 .c/.hir ----
    oos_cpp = os.path.join(d, "oos.cpp")
    oos_c = os.path.join(d, "oos.c")
    oos_hir = os.path.join(d, "oos.hir")
    for label, srctext in OUT_OF_SCOPE:
        open(oos_cpp, "w").write(srctext + "\n")
        rm(oos_c, oos_hir)
        r0 = run([tricpp, rel(oos_cpp), rel(oos_c)], env=env0)
        lowers = r0.returncode == 0 and os.path.exists(oos_c) and os.path.getsize(oos_c) > 0
        rm(oos_c)
        ra = run([tricpp, rel(oos_cpp), rel(oos_c)], env=env1)     # 输出名给 .c：也不许写
        rb = run([tricpp, rel(oos_cpp), rel(oos_hir)], env=env1)   # 输出名给 .hir：失败就不许留
        check("N 越界形态「%s」：mode 0 可降级，mode 1 非零失败且不写 .c/.hir（禁止静默回退）" % label,
              lowers and ra.returncode != 0 and rb.returncode != 0
              and not os.path.exists(oos_c) and not os.path.exists(oos_hir),
              "lower=%r(rc=%d) ir=%d/%d left=%r" % (lowers, r0.returncode, ra.returncode, rb.returncode,
                                                   os.path.exists(oos_c) or os.path.exists(oos_hir)))

    passed = sum(rows)
    print("cpp_ir_dual lock (X1-T0b RFC-M4-02): RESULT PASS %d / FAIL %d" % (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
