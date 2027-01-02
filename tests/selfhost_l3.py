#!/usr/bin/env python3
"""0.1.20 L3 自举冒烟：trirv_cc 编译自身 → VM 上的自举编译器再编译样例。

S2.1 起 stage0/stage1/stage2 取自 `_selfhost_master` 共享自编译 master（与 selfhost_heap /
w41_streaming_memory 共用一次 stage1/stage2 + 宿侧 telemetry；不重复跑 VM 自编译）：

默认口径（门禁可跑）：
  1. 宿主 gcc 构建/命中缓存的 stage0 编译器与三个 guest 运行库；
  2. stage0 编 cc/cc.c → stage1（共享 master 的 stage1.trv）；
  3. VM 跑 stage1 编译样例 + 电池（26 例聚合初值/变参/函数指针 + 2 例字面量超宽拒绝 + 1 例导入变参），
     产物与宿主 trirv_cc 产物**逐字节一致**；
  4. 产物在 VM 上运行，退出码符合预期；
  5. 自举编译器对缺文件/语法错误诚实拒绝。

固定点（默认开启，TRV_L3_STAGE2=0 只跳过 stage2 行为断言；共享 master 仍会产出固定点结果）：
  6. 共享 master 的 stage2 = VM 内 stage1 再编译 cc/cc.c → out.trv；
  7. stage2 与 stage1 逐字节一致；stage2 编译样例与电池仍与宿主一致。
   ——2026-12-04 起 VM 提速后本机 ~10s，纳入门禁默认口径：只有自举编译器
   自己编译自己，才查得出「依赖 guest 运行库能力」的宿主/guest 分叉。

Hermetic 自举（可选，TRV_L3_HERMETIC=1）：
  8. stage1（自举编译器）重建三个运行库 .trvo，与共享 master 宿主产物逐字节比较；
  9. stage1 + 自建运行库 编出 stage2h；stage2h 再重建运行库并编出 stage3h；
 10. stage2h≡stage3h（自建运行库下的固定点）+ 样例/拒绝仍正确。
   ——证明「运行库也由自举编译器重建」；约 2×stage2 时间（本机 ~7 分钟）。
   注：stage0（宿主 gcc）仍是种子编译器；hermetic 指从 stage1 起不再用宿主编译器。

退出码（2026-12-13）：任何一步红都返回 1，包括 stage2 与 stage1 不逐字节一致——此前这一条只打印
一行「容器非逐字节固定点」然后照常返回 0。默认关的两段（stage2 / hermetic）没跑时，输出里明写「未跑」。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC    # 编译器源码里的 <stdckdint.h>：仓库自带，经 port_host 转发头与 guest 两列同源
import _selfhost_master as _master

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

SAMPLE = r'''
static int g = -1;
int add(int a, int b){ return a + b; }
int main(void){
    int s = 0;
    for(int i = 0; i < 4; i++) s = add(s, i);
    if(g < 0) s = s + 10;
    return s;
}
'''

# stage1 电池：全局/局部聚合初值、字符数组、指针数组、函数指针表、循环。
PROBES = [
    ("ret", "int main(void){ return 3; }", 3),
    ("g_arr", "int a[2]={7,9};\nint main(void){ return a[1]; }", 9),
    ("g_arr_empty", "int a[]={7,9};\nint main(void){ return a[1]; }", 9),
    ("g_chr", "char b[4]=\"xyz\";\nint main(void){ return b[1]; }", 121),
    ("g_ptrarr", "char *n[]={\"ab\",\"cd\"};\nint main(void){ return n[1][0]; }", 99),
    ("g_2d", "int m[2][2]={{1,2},{3,4}};\nint main(void){ return m[1][0]; }", 3),
    ("g_struct", "struct S{int a;int b;};\nstruct S s={5,6};\nint main(void){ return s.a; }", 5),
    ("g_scalar", "int g=7;\nint main(void){ return g; }", 7),
    ("l_arr", "int main(void){ int a[2]={7,9}; return a[1]; }", 9),
    ("l_struct", "struct S{int x;int y;};\nint main(void){ struct S s={1,2}; return s.x+s.y; }", 3),
    ("l_chr", "int main(void){ char b[4]=\"xyz\"; return b[2]; }", 122),
    ("chrptr", 'int main(void){ char *s = "abc"; return s[0]; }', 97),
    ("l_int", "int main(void){ int x=5; return x; }", 5),
    ("g_fnptr_tab", "int f(void){ return 4; }\nint main(void){ int (*p)(void)=f; return p(); }", 4),
    ("g_str", 'char *m="hi";\nint main(void){ return m[1]; }', 105),
    ("l_loop", "int main(void){ int s=0; for(int i=0;i<4;i++) s=s+i; return s; }", 6),
    ("local_variadic",
     "#include <stdarg.h>\n"
     "int sum(int n, ...){ va_list ap; int s=0; va_start(ap, n);"
     " for(int i=0;i<n;i++) s=s+va_arg(ap, int); va_end(ap); return s; }\n"
     "int main(void){ int (*p)(int, ...)=sum; return sum(3,1,2,3)+p(2,10,20); }", 36),
    ("static_fold",
     # 三值方言值：1<<3=27、(7&3)|(8^1)=6；27+6-5+65=93
     "int g[4] = {1<<3, (7&3)|(8^1), -5, 'A'};\nint main(void){ return g[0] + g[1] + g[2] + g[3] - 93; }", 0),
    ("const_arith",
     # 编译期常量表达式的 guest 列（2026-12-05，M2-1 的 L3 首跑挖出）：带 + - * 的 _Static_assert /
     # 枚举常量曾让 stage1 除零（const_eval 的 M=3^45 在 45-trit 字上是 0），而共享语料只在宿主
     # 编译器上跑过。7 - 7 - 8 + 9 = 1。
     "enum { E0 = 1 + 2 * 3, E1 = -E0, E2 = ~E0 };\n"
     "_Static_assert(E0 == 7, \"a\");\n_Static_assert(E2 == -8, \"b\");\n"
     "int main(void){ return E0 + E1 + E2 + 9; }", 1),
    ("compound_scalar",
     # 标量复合字面量的 guest 列（2026-12-05）：trirv_cc 对「标量类型 + 列表」互递归到栈溢出
     # （rc=139），共享语料此前没有标量形态。7 + 3 + 4 + 2 + 2 + 6 = 24。
     "struct P{int x,y;};\n"
     "int main(void){ int s=(int){7}; int t[2]={{3},{4}};\n"
     "  struct P p=(struct P){(int){1}+1,{2}}; int *q=&(int){5}; *q+=1;\n"
     "  return s + t[0] + t[1] + p.x + p.y + *q; }", 24),
    ("braces_addr",
     # 花括号里的取地址（2026-12-05）：collect_decls 此前不扫初始化列表 / 复合字面量，
     # 局部变量留在寄存器 → address of register-allocated local。5 + 2 = 7。
     "struct S{int *p; int n;};\n"
     "int main(void){ int g=5; int *q[2]={&g,0}; struct S s=(struct S){&g,2};\n"
     "  return *q[0] + s.n; }", 7),
    ("struct_subobj",
     # 结构体类型的成员/元素由表达式初始化（2026-12-05）：trirv_cc 此前把源地址存进第一个成员
     # （静默错编）。q = 1 2 3、r = 4 5 6、b = {1 2, 1 2}；和 = (1+2+3) + (4+5+6) + b[0].x + b[1].y = 24（clang 实测）。
     "struct P{int x,y;}; struct Q{struct P p; int z;};\n"
     "struct P mk(int a,int b){ struct P t; t.x=a; t.y=b; return t; }\n"
     "int main(void){ struct P a={1,2}; struct Q q={a,3};\n"
     "  struct Q r=(struct Q){(struct P){4,5},6}; struct P b[2]={a, mk(1,2)};\n"
     "  return q.p.x+q.p.y+q.z + r.p.x+r.p.y+r.z + b[0].x + b[1].y; }", 24),
    ("init_partial",
     # 初始化列表的部分花括号 / 扁平填充 / 成员位置的字符串（2026-12-05）：此前 `{{1,2},3}` 空指针
     # 解引用、`{1,2,3}`（成员是嵌套结构体）丢第三项、`{"AB",7}` 把串地址存进首元素。
     # a = 6；q = 6；s.m[0]+s.m[1] = 65+66；s.n = 7 → 150。
     "struct P{int x,y;}; struct Q{struct P p; int z;};\n"
     "struct S{char m[4]; int n;};\n"
     "int main(void){ int a[2][2]={{1,2},3}; struct Q q={1,2,3}; struct S s={\"AB\",7};\n"
     "  return a[0][0]+a[0][1]+a[1][0] + q.p.x+q.p.y+q.z + s.m[0]+s.m[1] + s.n; }", 150),
    # 用了 C23 才成为关键字的特性（bool 等）的探针：宿主 oracle 换 -std=gnu23，其余仍是 gnu11。
    # 首版漏了这一条——oracle 以 gnu11 编 `bool f(int v)`，宿主编译失败报成 exit=None。
    ("bool_norm",
     # _Bool/bool 归一化的 guest 列（2026-12-05，ADR-45 v2 前置）：trirv_cc 此前把 bool 当成宏 → int，
     # 也不认 _Bool。b=5→1（×100）、c=7→1（×10）、f(5)→1、a[1]=5→1（比较为假 +0）→ 111。
     "bool f(int v){ return v; }\n"
     "int main(void){ bool b = 5; bool c = 0; c = 7; _Bool a[3] = {0,5,1};\n"
     "  return b*100 + c*10 + f(5) + (a[1] != 1); }", 111),
    ("int_lit_3_39",
     # 39 trit 的 3 的幂（40-trit 字域内）；C 源是十进制拼写，判据是三进制值
     "int main(void){ long long n=4052555153018976267; return (int)(n%251); }",
     (3 ** 39) % 251),
    ("int_lit_12_17",
     # 十二进制幂 12^17（40-trit 字域内，12^18 已越过 3^40）
     "int main(void){ long long n=2218611106740436992; return (int)(n%251); }",
     (12 ** 17) % 251),
]

PINC = ["-I", "cpp/c/port"]        # 电池用例的 #include <stdarg.h>
# 期望值含三值方言值的探针（1<<3=27 等），宿主二进制上不同值——不进期望值 oracle
HOST_DIVERGENT = {"static_fold"}
HOST_C23 = {"bool_norm"}           # 宿主 oracle 用 -std=gnu23
# 标准宿主 long long 装不下 12^17（2.2e15 可装，但与三值方言无涉——保守保留跳过）；
# 字域上段大字面量的独立判据由 cc_int_lit.py 的 Python 任意精度整数提供。
HOST_ORACLE_SKIP = HOST_DIVERGENT | {"int_lit_12_17"}
LEX_REJECTS = [
    ("int_lit_3_40_overflow", "int main(void){ return 12157665459056928801ULL; }"),
    ("int_lit_12_20_overflow", "int main(void){ return 3833759992447475122176ULL; }"),
]

# stage2 = 在 VM 里用 stage1 编译 cc/cc.c（不是宿主 stage0）。
# 工作量随编译器源码增长；-m 默认 5e7 远远不够。S18（2026-12-23，cc/cc.c 21,915 → 22,122 行）
# 实测默认 60e9 在 stage2 步数耗尽（rc=124，VM 报 60e9 步；不是固定点差异）；75e9 实测固定点 PASS。
# 阈值/余量/分段自举触发线见 docs/arch/l3-step-budget.md（100e9 评审 / 120e9 硬停）。
# D-20（2027-01-02）：D-19c 后实测 stage2 = 76,028,393,314 步（halted=1、固定点 PASS）；
# 主默认由 75e9 上调至 90e9（余量 15.52%，未到 100e9 评审线）。
STAGE2_STEPS = int(os.environ.get("TRV_L3_STAGE2_STEPS", "90000000000"))
# Linux 上 stage2 自编译实测约 20 分钟；900s 会在 hermetic 的 stage2h 误杀（2026-12-26 实测），
# 与 runner 的 selfhost_l3 套件超时 1800s 对齐。可用 TRV_L3_STAGE2_TIMEOUT 覆盖。
STAGE2_TIMEOUT = int(os.environ.get("TRV_L3_STAGE2_TIMEOUT", "1800"))


def run(cmd, timeout=300):
    return subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT, timeout=timeout)


def build_stage0(out):
    cc = os.path.join(out, "trirv_cc_stage0")
    r = run([HOSTCC, "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-o", cc, SRC], timeout=300)
    if r.returncode != 0:
        return None, None, f"stage0 构建失败: {r.stderr[:200]}"
    libs = []
    for name, src, extra in [
            ("libc", "cc/libc.c", []),
            ("musl", "cc/musl.c", []),
            ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]),
    ]:
        lib = os.path.join(out, name + ".trvo")
        r = run([cc, src, lib] + extra, timeout=300)
        if r.returncode != 0:
            return None, None, f"guest {name} 构建失败: {r.stderr[:160]}"
        libs.append(lib)
    return cc, libs, None


def guest_args(libs):
    a = []
    for x in libs:
        a += ["-l", os.path.relpath(x, ROOT)]
    return a + ["-I", "cpp/c/port", "-I", "cc"]


def build_self(cc, libs, out, tag="self"):
    trv = os.path.join(out, tag + ".trv")
    r = run([cc, SRC, trv] + guest_args(libs), timeout=300)
    if r.returncode != 0:
        return None, f"{tag} 构建失败: {r.stderr[:200]}"
    return trv, None


def build_self_guest(stage1_trv, libs, out, tag="self2"):
    """stage2 = VM 里跑 stage1 编译编译器源码（自举第二代）。"""
    trv = os.path.join(out, tag + ".trv")
    if os.path.exists(trv):
        os.remove(trv)
    r = run([VM, "-m", str(STAGE2_STEPS), stage1_trv, "--",
             "cc/cc.c", os.path.relpath(trv, ROOT)] + guest_args(libs),
            timeout=STAGE2_TIMEOUT)
    if r.returncode != 0:
        return None, f"{tag} 构建失败 rc={r.returncode}: {(r.stderr or '')[-200:]}"
    if "halted=1" not in r.stderr:
        return None, f"{tag} 未停机（步数耗尽，非固定点验收）"
    if not os.path.exists(trv):
        return None, f"{tag} 未产出 {trv}"
    return trv, None


def build_libs_guest(stage_trv, out, tag):
    """用自举编译器（VM 内）重建三个运行库 .trvo（hermetic 面）。"""
    libs = []
    for name, src, extra in [
            ("libc", "cc/libc.c", []),
            ("musl", "cc/musl.c", []),
            ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]),
    ]:
        lib = os.path.join(out, f"{name}_{tag}.trvo")
        if os.path.exists(lib):
            os.remove(lib)
        r = run([VM, "-m", str(STAGE2_STEPS), stage_trv, "--",
                 src, os.path.relpath(lib, ROOT)] + extra, timeout=300)
        if r.returncode != 0 or not os.path.exists(lib):
            return None, f"{name}_{tag} 构建失败 rc={r.returncode}: {(r.stdout + r.stderr)[-200:]}"
        libs.append(lib)
    return libs, None


def cmp_libs(a, b, tag):
    for i, (x, y) in enumerate(zip(a, b)):
        if open(x, "rb").read() != open(y, "rb").read():
            return f"{tag} 第 {i} 个运行库不逐字节一致"
    return None


def compile_with(trv, src, dst, steps=50000000, timeout=300):
    rel_src = os.path.relpath(src, ROOT)
    rel_dst = os.path.relpath(dst, ROOT)
    return run([VM, "-m", str(steps), trv, "--", rel_src, rel_dst], timeout=timeout)


def vm_exit(trv, steps=50000000):
    r = run([VM, "-m", str(steps), trv], timeout=300)
    if "exit=" not in r.stderr:
        return None
    return int(r.stderr.split("exit=")[-1].split()[0]) & 0xFF


def main():
    out = _bootstrap.run_dir()
    try:
        m = _master.get_master("lazy")
    except Exception as ex:
        print(f"  FAIL [master] {ex}")
        return 1
    cc = m["host_cc"]
    libs = m["libs"]
    self_trv = m["stage1"]
    self2 = m["stage2"]
    if not (os.path.isfile(cc) and os.path.isfile(self_trv) and os.path.isfile(self2)):
        print("  FAIL [master] 共享 master 产物缺失")
        return 1

    # 样例源/输出都放仓库 tmp/，guest vdisk 只接受相对路径
    sample = _bootstrap.project_tmp("l3", "sample.c")
    os.makedirs(os.path.dirname(sample), exist_ok=True)
    with open(sample, "w") as f:
        f.write(SAMPLE)
    host_out = _bootstrap.project_tmp("l3", "sample_host.trv")
    self_out = _bootstrap.project_tmp("l3", "sample_self.trv")
    for p in (host_out, self_out):
        if os.path.exists(p):
            os.remove(p)

    r = run([cc, sample, host_out], timeout=300)
    if r.returncode != 0:
        print(f"  FAIL [host-sample] {r.stderr[:160]}")
        return 1
    r = compile_with(self_trv, sample, self_out)
    if r.returncode != 0:
        print(f"  FAIL [self-sample] rc={r.returncode} out={r.stdout[-160:]!r}")
        return 1
    if open(host_out, "rb").read() != open(self_out, "rb").read():
        print("  FAIL [self-sample] 产物与宿主不逐字节一致")
        return 1
    ex = vm_exit(self_out)
    if ex != 16:
        print(f"  FAIL [self-sample-run] exit={ex} want=16")
        return 1

    # 反例：缺文件/坏语法必须非零拒绝
    bad = os.path.join(out, "bad.c")
    with open(bad, "w") as f:
        f.write("int main( { return 0; }\n")
    bad_out = os.path.join(out, "bad.trv")
    r = compile_with(self_trv, bad, bad_out)
    if r.returncode == 0:
        print("  FAIL [self-reject] 坏语法被接受")
        return 1

    print("L3 冒烟：stage1 自编译 + 样例逐字节恒等 + 运行 exit16 + 反例拒绝 PASS")

    # stage1 电池（2026-12-04）：单样例只有标量，查不出自举编译器在聚合初值/
    # 变参调用上的静默错编（HEAD 的 stage1 在此电池上 9/16 失败而门禁全绿——
    # 根因是 stdio.h 缺 sprintf + 导入函数不带变参标志，见 cc_varargs.py）。
    # 每例：guest 产物 ≡ 宿主产物（逐字节）且运行退出码符合预期。
    libargs = [x for lib in libs for x in ("-l", os.path.relpath(lib, ROOT))]

    # 期望值 oracle：探针的 want 曾因算术笔误写错（struct_subobj 写成 26、实为 24），到 guest 电池
    # 才报出来、看着像自举错编。宿主 gcc 编译运行一遍，非三值专属的探针必须同值。
    for name, src, want in PROBES:
        if name in HOST_ORACLE_SKIP:
            continue
        psrc = _bootstrap.project_tmp("l3", "oracle_%s.c" % name)
        os.makedirs(os.path.dirname(psrc), exist_ok=True)
        with open(psrc, "w") as f:
            f.write(src + "\n")
        exe = psrc[:-2]
        std = "-std=gnu23" if name in HOST_C23 else "-std=gnu11"
        r = run([HOSTCC, std, "-w", "-o", exe, psrc], timeout=120)
        got = run([exe], timeout=60).returncode & 0xFF if r.returncode == 0 else None
        if got != want:
            print(f"  FAIL [probe-oracle {name}] 宿主运行 exit={got} want={want}（期望值写错，"
                  f"或该探针含三值方言值 / 超出宿主整数宽的字域值——登记进 HOST_ORACLE_SKIP）")
            return 1
    print(f"L3 探针期望值 oracle：{len(PROBES) - len(HOST_ORACLE_SKIP)} 例与宿主 gcc 运行一致 PASS；跳过 {len(HOST_ORACLE_SKIP)} 个目标专属形态")

    def battery(stage_trv, tag):
        pok = pbad = 0
        for name, src, want in PROBES:
            psrc = _bootstrap.project_tmp("l3", "probe_%s.c" % name)
            os.makedirs(os.path.dirname(psrc), exist_ok=True)
            with open(psrc, "w") as f:
                f.write(src + "\n")
            phost = psrc[:-2] + "_host.trv"
            pself = psrc[:-2] + "_%s.trv" % tag
            for p in (phost, pself):
                if os.path.exists(p):
                    os.remove(p)
            if run([cc, psrc, phost] + PINC, timeout=300).returncode != 0:
                pbad += 1
                print(f"  FAIL [probe-host {name}]")
                continue
            r = run([VM, "-m", "50000000", stage_trv, "--",
                     os.path.relpath(psrc, ROOT), os.path.relpath(pself, ROOT)] + PINC,
                    timeout=300)
            if r.returncode != 0 or not os.path.exists(pself):
                pbad += 1
                print(f"  FAIL [probe-{tag} {name}] rc={r.returncode} {r.stderr[-120:]!r}")
                continue
            same = open(phost, "rb").read() == open(pself, "rb").read()
            ex = vm_exit(pself)
            if same and ex == want:
                pok += 1
            else:
                pbad += 1
                print(f"  FAIL [probe-{tag} {name}] 恒等={same} exit={ex} want={want}")
        # DEF-INT-LIT-01：自举编译器也必须在累加器回绕前拒绝超宽字面量，且不留产物。
        for name, src in LEX_REJECTS:
            psrc = _bootstrap.project_tmp("l3", "%s_%s.c" % (tag, name))
            pout = _bootstrap.project_tmp("l3", "%s_%s.trv" % (tag, name))
            os.makedirs(os.path.dirname(psrc), exist_ok=True)
            with open(psrc, "w") as f:
                f.write(src + "\n")
            if os.path.exists(pout):
                os.remove(pout)
            r = compile_with(stage_trv, psrc, pout)
            msg = (r.stderr or "") + (r.stdout or "")
            ok = (r.returncode != 0 and "literal overflow" in msg and not os.path.exists(pout))
            if ok:
                pok += 1
            else:
                pbad += 1
                print(f"  FAIL [probe-{tag} {name}] rc={r.returncode} artifact={os.path.exists(pout)} {msg[-160:]!r}")
        # 导入变参（未给原型）：guest 编译器必须从 TRVO 的 `FUNC name nparams v`
        # 得知变参并布置参数块。这条路径依赖 guest 运行库的真实能力（如极简
        # sscanf），宿主编译器查不出来——曾令 stage1 产物在 stage2 上 exit 2。
        vsrc = _bootstrap.project_tmp("l3", "probe_import_variadic.c")
        with open(vsrc, "w") as f:
            f.write('int printf(const char *fmt, ...);\nchar buf[8];\n'
                    'int main(void){ int n = sprintf(buf, "%s", "char");'
                    ' printf("[%s] %d\\n", buf, n); return n != 4; }\n')
        vhost = vsrc[:-2] + "_host.trv"
        vself = vsrc[:-2] + "_%s.trv" % tag
        for p in (vhost, vself):
            if os.path.exists(p):
                os.remove(p)
        if run([cc, vsrc, vhost] + libargs + PINC, timeout=300).returncode != 0:
            pbad += 1
            print(f"  FAIL [probe-{tag} import_variadic host]")
        else:
            # 链接三个库后导入体要整体重排版，比无库编译多两个数量级的步数
            r = run([VM, "-m", "3000000000", stage_trv, "--",
                     os.path.relpath(vsrc, ROOT), os.path.relpath(vself, ROOT)] + libargs + PINC,
                    timeout=600)
            ok = r.returncode == 0 and os.path.exists(vself)
            if ok:
                rv = run([VM, "-m", "50000000", vself], timeout=120)
                ok = rv.returncode == 0 and "[char] 4" in rv.stdout
                r = rv
            if ok:
                pok += 1
            else:
                pbad += 1
                print(f"  FAIL [probe-{tag} import_variadic] rc={r.returncode} "
                      f"out={r.stdout[-80:]!r} err={r.stderr[-120:]!r}")
        print(f"L3 {tag} 电池：{pok} PASS / {pbad} FAIL")
        return pbad

    if battery(self_trv, "stage1"):
        return 1

    if os.environ.get("TRV_L3_STAGE2", "1") == "1":
        fixed = open(self2, "rb").read() == open(self_trv, "rb").read()
        s2 = _bootstrap.project_tmp("l3", "sample_self2.trv")
        if os.path.exists(s2):
            os.remove(s2)
        r = compile_with(self2, sample, s2)
        if r.returncode != 0:
            print(f"  FAIL [stage2-sample] rc={r.returncode}")
            return 1
        if open(s2, "rb").read() != open(host_out, "rb").read():
            print("  FAIL [stage2-sample] 产物不一致")
            return 1
        if battery(self2, "stage2"):
            return 1
        if fixed:
            print("L3 固定点：stage2 与 stage1 逐字节一致 + 样例/电池一致 PASS（共享 master）")
        else:
            # 2026-12-13：此前这里只打印「容器非逐字节固定点」然后照常返回 0——固定点破了门禁仍绿。
            # 第 7 条是默认口径的一部分，M2-3b 起每批实测逐字节一致，没有豁免的口径。
            print("  FAIL [fixed-point] stage2 与 stage1 不逐字节一致（自编译器编出的自己 ≠ 自己）")
            return 1
    else:
        print("L3 stage2 行为：未跑（TRV_L3_STAGE2=0）——本次结果不含固定点行为结论（共享 master 已校验 stage2≡stage1）")

    if os.environ.get("TRV_L3_HERMETIC") == "1":
        # 8) stage1 自建运行库，与 stage0 产物逐字节比较
        libs1, err = build_libs_guest(self_trv, out, "h1")
        if err:
            print(f"  FAIL [hermetic-libs1] {err}")
            return 1
        err = cmp_libs(libs, libs1, "stage1 自建运行库 vs stage0")
        if err:
            print(f"  FAIL [hermetic-libs1] {err}")
            return 1

        # 9) stage1 + 自建运行库 → stage2h；stage2h 再自建运行库 → stage3h
        self2h, err = build_self_guest(self_trv, libs1, out, "self2h")
        if err:
            print(f"  FAIL [hermetic-stage2h] {err}")
            return 1
        libs2, err = build_libs_guest(self2h, out, "h2")
        if err:
            print(f"  FAIL [hermetic-libs2] {err}")
            return 1
        err = cmp_libs(libs1, libs2, "stage2h 自建运行库 vs stage1")
        if err:
            print(f"  FAIL [hermetic-libs2] {err}")
            return 1
        self3h, err = build_self_guest(self2h, libs2, out, "self3h")
        if err:
            print(f"  FAIL [hermetic-stage3h] {err}")
            return 1

        # 10) 固定点与行为：self2h≡self3h；且 self2h≡stage1（库字节相同时应成立）
        b1 = open(self_trv, "rb").read()
        b2 = open(self2h, "rb").read()
        b3 = open(self3h, "rb").read()
        if b2 != b3:
            print(f"  FAIL [hermetic-fixed] self2h({len(b2)}B) != self3h({len(b3)}B)")
            return 1
        if b2 != b1:
            print(f"  FAIL [hermetic-seed] self2h({len(b2)}B) != stage1({len(b1)}B)")
            return 1

        s2h = _bootstrap.project_tmp("l3", "sample_self2h.trv")
        if os.path.exists(s2h):
            os.remove(s2h)
        r = compile_with(self2h, sample, s2h)
        if r.returncode != 0:
            print(f"  FAIL [hermetic-sample] rc={r.returncode}")
            return 1
        if open(s2h, "rb").read() != open(host_out, "rb").read():
            print("  FAIL [hermetic-sample] 产物不一致")
            return 1
        if vm_exit(s2h) != 16:
            print("  FAIL [hermetic-sample-run] exit != 16")
            return 1
        bad2 = os.path.join(out, "bad2.trv")
        r = compile_with(self2h, bad, bad2)
        if r.returncode == 0:
            print("  FAIL [hermetic-reject] 坏语法被接受")
            return 1

        print(f"L3 hermetic：运行库 stage0≡stage1≡stage2h；"
              f"self2h≡self3h 逐字节一致（{len(b2)} B）+ 样例/拒绝 PASS")
    else:
        print("L3 hermetic：未跑（默认关，TRV_L3_HERMETIC=1 才跑）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
