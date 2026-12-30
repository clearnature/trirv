#!/usr/bin/env python3
"""guest 分配器白盒——realloc 原地扩张 / 收缩 + 尺寸算术的溢出检查（M2-3 第 0 步①）。

被测：cc/libc.c。语料：tests/corpus/libc_whitebox.c（白盒，不用 stdio：每项
失败记一个三进制位，最后用 write(1) 写出「WB_MASK <n>」；VM 的退出码只有 8 位视图，
装不下掩码）。

  列 1 宿主    ：gcc / clang / clang+ASan·UBSan。libc 在宿主上本来编不了：int 与指针
                 不同宽、brk 是系统调用，而且它按「每字 8 个地址单位」推进——宿主上任何
                 整数类型的字长都是 2 的幂，brk 的返回值不可能既等于「旧顶 + 8 × 字数」
                 又是一个能用的指针。所以这一列跑的是测试本地的词法适配副本：int → long、
                 unsigned → unsigned long、分配器四个入口名加前缀（避开宿主的内建 malloc
                 声明与 ASan 的拦截器）、步长一致性锚点表（guest 每字 8 tryte 与宿主 long
                 同宽后表退化为漂移锁，每条锚点必须恰好出现一次），前面接一个把 brk 垫在
                 静态 long 数组上的垫片；main
                 那一行原样。语料按步长参数化，同一份在两处跑。libc 与语料里 int 与指针之间
                 一律写显式强转（2026-12-07 起；此前 libc 的空闲表头与块头 next 槽是 int，
                 沿链走、摘链、挂链都是直接赋值），这一列不放行任何诊断。
  列 2 trirv_cc：语料自己 #include 了 libc，不链 libc.trvo；C VM 运行。
  列 3 tri-tcc ：同上（-nostdlib 口径同 arena_unit，brk 由 syscall_shim 提供）。
  列 4 trirv_cc → PyVM：libc 文本 + 语料正文经 cc_backend.compile_c（与
                 malloc_e2e 同一入口）编译，Python VM 运行——第二个 VM 实现。
                 （纯 Python 参考实现 TRV_CC=py 不认原型声明，连现有 libc 都编不了，
                 不在 libc 的编译矩阵里。）

验收：四列输出都是「WB_MASK 0」；能红自证成立——同一份语料对基线 libc（b5002f5，
realloc 无条件搬家）t04 / t05 / t06 必须失败，六个变异体各必须被抓到
（都走 trirv_cc → C VM：PyVM 慢，主用例跑一次即可）。基线 libc（b5002f5）是
9-tryte 步长算术，对 8-tryte 的 VM 会越界写静态区、把「WB_MASK 」字面量清零——
这本身就是它坏了的证据；所以基线一行允许按末行纯数字回退解析掩码。tri-tcc 未构建
时列 3 显式报 SKIP（不计入 PASS）。
"""
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401（模块路径引导——统一 sys.path）
import cc_backend as cc
import isa as isa
import vm as vm
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
UNIT = "tests/corpus/libc_whitebox.c"
LIBC = "cc/libc.c"
BASELINE_LIBC_PATH = "cc/trirv_libc.c"   # b5002f5 时代的路径
BASELINE_LIBC_COMMIT = "b5002f5"
VM = os.path.join("vm", "bin", "trirv_vm")
TCC = os.path.join("tinycc", "trirv-tcc")
TCC_CFLAGS = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-Dbool=int",
              "-Dtrue=1", "-Dfalse=0", "-D__TRIRV__=1",
              "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include", "-I", "cc"]
TCC_SHIM = "cpp/c/port_tcc/syscall_shim.c"        # 提供 brk；libc 由语料 #include，不再链接
OWNED = ("cc/libc.c", "tests/corpus/libc_whitebox.c")
# tri-tcc 按它自己的类型模型对指针与整数的混处报类型级告警（2026-12-07 实测：libc 与语料里
# 已经没有不带强转的指针↔整数赋值，剩下的只有这一条措辞），列 3 按已知口径放行。
TCC_KNOWN = ("cast between pointer and integer of different size",)
STRICT = ["-std=c23", "-pedantic", "-pedantic-errors", "-Wall", "-Wextra", "-Werror"]
ASAN = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
MAIN_LINE = "int main(void) { return wb_run(); }"
NAMES = ["t00 起点", "t01 无符号最大值", "t02 对齐/需求字数边界", "t03 加/乘溢出边界",
         "t04 堆顶原地扩张", "t05 吞并后继空闲块", "t05b 吞并余量不足 3 字", "t06 吞并后贴顶补差",
         "t07 后继不够回退搬家", "t08 原地切尾收缩", "t09 收缩余量不足 3 字", "t10 非顶块回退搬家",
         "t11 对齐边界序列", "t12 零长/空指针", "t13 混合序列完整性", "t14 整堆复用", "t15 收尾"]
MUST_FAIL_ON_BASELINE = ("t04", "t05", "t06")   # 2026-12-30 实测：8-tryte 语料下基线还连带红 t03/t13/t14/t15（越界写副产物，不进必红集）
S = isa.to_signed_word

# 宿主垫片：brk 垫在静态 long 数组上（步长 8 = sizeof(long)）。brk(0) 返回当前堆顶的地址；
# brk(addr) 的 addr 是「当前堆顶地址 + 8 × 字数增量」，这里换算回字数。不 include 任何
# 系统头：系统头的 brk/write 声明会与这里、与适配副本里的声明冲突。
HOST_SHIM = r"""long write(long fd, const void *buf, unsigned long n);
void exit(int status);
#define HH_MAX (4UL << 20)
static long HH[HH_MAX];
static unsigned long HH_WORDS;
long brk(long addr)
{
    long *cur = HH + HH_WORDS;
    long d;
    if (addr == 0) return (long)cur;
    d = addr - (long)cur;
    if (d < 0 || d % 8 != 0) {
        (void)!write(2, "shim brk: bad delta\n", 21);
        exit(99);
    }
    if (HH_WORDS + (unsigned long)(d / 8) > HH_MAX) return (long)cur;   /* 堆耗尽：返回旧堆顶 */
    HH_WORDS += (unsigned long)(d / 8);
    return (long)(HH + HH_WORDS);
}
"""

# 基线 libc（b5002f5）没有溢出检查函数：跑红时前置一份不检查的桩，只为让同一份语料编得过
BASELINE_STUBS = """static unsigned tri_umax(void) { unsigned z = 0; return z - 1; }
static int tri_add_ovf(unsigned a, unsigned b, unsigned *out) { *out = a + b; return 0; }
static int tri_mul_ovf(unsigned a, unsigned b, unsigned *out) { *out = a * b; return 0; }
static int tri_align8_ovf(unsigned n, unsigned *out) { *out = (n + 7) / 8 * 8; return 0; }
static int tri_need(int n, int *out) { *out = 2 + (n + 7) / 8; return 0; }
"""

# 变异体：(名称, [(锚点, 替换), ...], 必须抓到的用例)。锚点在 libc 里必须恰好出现一次——
# libc 改了写法这里会先报错，逼着同步。
MUTANTS = [
    ("删掉堆顶扩张分支", [("if (blk + osz == top) {", "if (0) {")], ("t04", "t09", "t11")),
    ("吞并后继后不摘链", [("if (prev == 0) *fh = *((int **)cur + 1); else *((int **)prev + 1) = *((int **)cur + 1);", ";")],
     ("t05", "t05b", "t06")),
    ("吞并后余量不足 3 字仍按 need 写块头", [("} else *blk = have;", "} else *blk = need;")],
     ("t05b", "t13")),       # 2026-12-06 白盒首跑抓到的真 bug：余下 1–2 字没人认领，块链断开
    ("收缩不切尾", [("if (osz - need >= 3) { *blk = need; rest = blk + need; *rest = osz - need;"
                     " *(rest + 1) = 0; free(rest + 2); }", ";")], ("t08",)),
    ("tri_align8_ovf 不查溢出", [("if (n > mx - 7) return 1;", ""), ("if (words > mx / 8) return 1;", "")],
     ("t02",)),
    ("吞并后不贴顶补差", [(" && tri_grow_top(need - have)", "")], ("t06",)),
]

# libc 开头三条系统函数原型里的两条在宿主上另有形状（exit 的形参就是 int），词法替换时原样保留，
# 再按垫片的形状重新声明（同一翻译单元里的重复声明必须类型一致）
HOST_KEEP = {"void exit(int code);": "\x00exit\x00",
             "int write(int fd, const void *buf, int count);": "\x00write\x00"}
HOST_DECL = {"\x00exit\x00": "void exit(int status);",
             "\x00write\x00": "long write(long fd, const void *buf, unsigned long n);"}
# 步长一致性锚点表：40-trit word 之后 guest 每字 8 tryte，与宿主 long（8 字节）同宽，
# 宿主列不再需要步长改写；表退化成「写法漂移锁」——每条锚点在源里必须恰好出现一次
# （替换为自身），libc 改了算术写法这里先报错。
HOST_STRIDE_LIBC = [
    ("if (n > mx - 7) return 1;", "if (n > mx - 7) return 1;"),
    ("words = (n + 7) / 8;", "words = (n + 7) / 8;"),
    ("if (words > mx / 8) return 1;", "if (words > mx / 8) return 1;"),
    ("*out = words * 8;", "*out = words * 8;"),
    ("if (tri_add_ovf(bytes / 8, 2, &words)) return 1;", "if (tri_add_ovf(bytes / 8, 2, &words)) return 1;"),
    ("if (tri_mul_ovf(words, 8, &add)) return 0;", "if (tri_mul_ovf(words, 8, &add)) return 0;"),
    ("words = (total + 7) / 8;", "words = (total + 7) / 8;"),
]
HOST_STRIDE_CORPUS = [
    ("return 2 + (n + 7) / 8;", "return 2 + (n + 7) / 8;"),
    ("return (words - 2) * 8;", "return (words - 2) * 8;"),
]


def run(cmd, timeout=300):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout)


def owned_warnings(r, accept=()):
    """编译输出里出自被测文件的 warning。"""
    out = []
    for ln in (r.stdout + r.stderr).splitlines():
        if "warning:" in ln and ln.split(":")[0].strip() in OWNED and not any(k in ln for k in accept):
            out.append(ln.strip())
    return out


def cvm_exit(stderr):
    return int(stderr.split("exit=")[-1].split()[0]) if "exit=" in stderr else None


def mask_of(out):
    """「WB_MASK <n>\\n」→ n；不是这个形状返回 None。"""
    m = re.fullmatch(r"WB_MASK (\d+)\n", out)
    return int(m.group(1)) if m else None


def failed_names(mask):
    """三进制掩码 → 失败用例名列表。掩码是逐项 mask = mask * 3 + f 累加出来的：先调用的
    用例在高位，所以最低位是最后一项（t15）。"""
    names = []
    for k in range(len(NAMES)):
        if mask % 3:
            names.append(NAMES[len(NAMES) - 1 - k])
        mask //= 3
    return names


def host_adapt(src, stride_table):
    """测试本地的词法适配副本（宿主列专用）。"""
    for k, v in HOST_KEEP.items():
        src = src.replace(k, v)
    src = re.sub(r"\b(malloc|free|realloc|calloc)\b", r"hh_\1", src)
    src = re.sub(r"\bint\b", "long", src)
    src = re.sub(r"\bunsigned\b", "unsigned long", src)
    for k, v in HOST_DECL.items():
        src = src.replace(k, v)
    for anchor, repl in stride_table:
        if src.count(anchor) != 1:
            raise RuntimeError("宿主步长适配表的锚点出现 %d 次（应为 1）：%r" % (src.count(anchor), anchor))
        src = src.replace(anchor, repl)
    return src


def split_corpus(text):
    """语料 → (main 之前的正文去掉 #include 行, main 之后)。"""
    lines = text.split("\n")
    inc = [i for i, ln in enumerate(lines) if ln.startswith("#include")]
    if len(inc) != 1 or lines.count(MAIN_LINE) != 1:
        raise RuntimeError("语料必须恰有一行 #include 与一行 %r" % MAIN_LINE)
    body = lines[:inc[0]] + lines[inc[0] + 1:]
    mi = body.index(MAIN_LINE)
    return "\n".join(body[:mi]), "\n".join(body[mi + 1:])


def unit_with_include(libc_path):
    """语料副本：#include 指向给定的 libc 文本（跑红用）。"""
    text = open(os.path.join(ROOT, UNIT), encoding="utf-8").read()
    lines = text.split("\n")
    k = [i for i, ln in enumerate(lines) if ln.startswith("#include")]
    assert len(k) == 1
    lines[k[0]] = '#include "%s"' % libc_path
    return "\n".join(lines)


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + detail[-600:]) if detail else ""))

    d = _bootstrap.scratch("libc_realloc_wb")
    os.makedirs(d, exist_ok=True)
    corpus = open(os.path.join(ROOT, UNIT), encoding="utf-8").read()
    libc = open(os.path.join(ROOT, LIBC), encoding="utf-8").read()
    pre, post = split_corpus(corpus)
    if post.strip():
        check("语料 main 之后没有别的定义", False, post[-200:])
    body = pre                                 # 列 1 / 列 4 用的正文（不含 #include）
    full = libc + "\n" + body + "\n" + MAIN_LINE

    # ---------- 列 1：宿主标准 ----------
    tu = os.path.join(d, "libc_wb_host.c")
    try:
        host_tu = (HOST_SHIM + host_adapt(libc, HOST_STRIDE_LIBC) + "\n"
                   + host_adapt(body, HOST_STRIDE_CORPUS) + "\n" + MAIN_LINE + "\n")
    except RuntimeError as ex:
        check("列 1 宿主适配副本生成（步长适配表的锚点各恰好一次）", False, str(ex))
        host_tu = ""
    if host_tu:
        with open(tu, "w", encoding="utf-8") as fp:
            fp.write(host_tu)
        for name, hcc, extra in (("host", HOSTCC, ["-O2"]), ("clang", "clang", ["-O2"]),
                                 ("clang+ASan/UBSan", "clang", ASAN)):
            exe = os.path.join(d, "libc_wb_" + name.replace("/", "_").replace("+", "_"))
            r = run([hcc] + STRICT + extra + [tu, "-o", exe])
            check("列 1 宿主 %s 严格 -std=c23 零诊断编译（不放行任何告警；测试本地适配副本）" % name,
                  r.returncode == 0 and r.stdout == "" and r.stderr == "", r.stdout + r.stderr)
            if r.returncode != 0:
                continue
            v = run([exe])
            mask = mask_of(v.stdout)
            check("列 1 宿主 %s 运行：掩码 0、stderr 为空" % name,
                  v.returncode == 0 and mask == 0 and v.stderr == "",
                  "rc=%s 掩码=%s 失败项=%s stdout=%r stderr=%r" % (
                      v.returncode, mask, failed_names(mask or 0), v.stdout[-80:], v.stderr[-500:]))

    # ---------- 列 2：trirv_cc ----------
    hostcc = os.path.relpath(build_host_cc(), ROOT)
    trv = os.path.join(d, "libc_wb_cc.trv")
    r = run([hostcc, "-I", "cc", UNIT, trv])
    check("列 2 trirv_cc 编译 libc + 白盒（被测文件零警告）",
          r.returncode == 0 and not owned_warnings(r), r.stderr + "\n".join(owned_warnings(r)))
    if r.returncode == 0:
        v = run([VM, trv])
        e = cvm_exit(v.stderr)
        mask = mask_of(v.stdout)
        check("列 2 trirv_cc → C VM：掩码 0", e == 0 and mask == 0,
              "exit=%s 掩码=%s 失败项=%s %s" % (e, mask, failed_names(mask or 0), v.stderr[-300:]))

    # ---------- 列 3：tri-tcc ----------
    if not os.path.exists(os.path.join(ROOT, TCC)):
        print("SKIP 列 3 tri-tcc：%s 未构建（不计入 PASS）" % TCC)
    else:
        trv3 = os.path.join(d, "libc_wb_tcc.trv")
        r = run([TCC] + TCC_CFLAGS + [UNIT, TCC_SHIM, "-o", trv3], timeout=600)
        warn = owned_warnings(r, TCC_KNOWN)
        check("列 3 tri-tcc 编译 libc + 白盒（被测文件零警告，指针↔整数类型级告警按已知口径放行）",
              r.returncode == 0 and not warn, "\n".join(warn) or (r.stdout + r.stderr)[-400:])
        if r.returncode == 0:
            v = run([VM, trv3])
            e = cvm_exit(v.stderr)
            mask = mask_of(v.stdout)
            check("列 3 tri-tcc → C VM：掩码 0", e == 0 and mask == 0,
                  "exit=%s 掩码=%s 失败项=%s %s" % (e, mask, failed_names(mask or 0), v.stderr[-300:]))

    # ---------- 列 4：trirv_cc → PyVM ----------
    try:
        prog, _labels, _txt, strs = cc.compile_c(full)
        cpu = vm.VM(prog, mem_init=dict(strs or {}))
        cpu.run(max_steps=50000000)
        e = S(cpu.regs[10])
        out = bytes(cpu.output).decode("ascii", "replace")
        mask = mask_of(out)
        check("列 4 trirv_cc → PyVM：掩码 0", e == 0 and mask == 0,
              "exit=%s 掩码=%s 失败项=%s 输出=%r" % (e, mask, failed_names(mask or 0), out[-80:]))
    except Exception as ex:  # noqa: BLE001
        check("列 4 trirv_cc → PyVM：掩码 0", False, repr(ex)[-500:])

    # ---------- 能红自证（trirv_cc → C VM）----------
    base = subprocess.run(["git", "show", BASELINE_LIBC_COMMIT + ":" + BASELINE_LIBC_PATH], cwd=ROOT,
                          capture_output=True, text=True)
    if base.returncode != 0:
        check("能红自证：取到基线 libc（%s）" % BASELINE_LIBC_COMMIT, False, base.stderr[-200:])
        print("guest 分配器白盒（realloc 原地扩张/收缩，四列）：%d PASS / %d FAIL" % (ok, bad))
        return 0 if bad == 0 else 1
    base_libc = base.stdout

    def variant_mask(tag, vlibc):
        """同一份语料对一份 libc 文本在 trirv_cc → C VM 上跑一遍 → (掩码, 错误文本)。"""
        vpath = os.path.join(d, "libc_%s.c" % tag)
        with open(vpath, "w", encoding="utf-8") as fp:
            fp.write(vlibc)
        upath = os.path.join(d, "unit_%s.c" % tag)
        with open(upath, "w", encoding="utf-8") as fp:
            fp.write(unit_with_include(vpath))
        vtrv = os.path.join(d, "variant_%s.trv" % tag)
        r = run([hostcc, "-I", "cc", upath, vtrv])
        if r.returncode != 0:
            return None, "trirv_cc 编译失败：" + r.stderr[-300:]
        v = run([VM, vtrv])
        if cvm_exit(v.stderr) is None:
            return None, "VM 无退出码：" + v.stderr[-300:]
        m = mask_of(v.stdout)
        if m is None:
            # 基线 libc 的堆越界写会清掉输出前缀字面量；掩码数字本身在末行仍然完整。
            m2 = re.fullmatch(r"(\d+)\n", v.stdout)
            m = int(m2.group(1)) if m2 else None
        return m, "" if m is not None else "输出不是「WB_MASK <n>」：%r %s" % (v.stdout[-80:], v.stderr[-200:])

    m1, err = variant_mask("baseline", BASELINE_STUBS + base_libc)
    check("能红自证：基线 libc（%s，realloc 无条件搬家）编得过并跑完" % BASELINE_LIBC_COMMIT,
          isinstance(m1, int), err)
    if isinstance(m1, int):
        f1 = [x.split()[0] for x in failed_names(m1)]
        print("  · 基线失败项（trirv_cc → C VM）：%s" % f1)
        check("能红自证：基线 libc 上 %s 必须失败" % "/".join(MUST_FAIL_ON_BASELINE),
              all(t in f1 for t in MUST_FAIL_ON_BASELINE), "实际失败项 %s" % f1)
    for k, (mname, edits, must) in enumerate(MUTANTS):
        counts = [libc.count(a) for a, _ in edits]
        if counts != [1] * len(edits):
            check("变异体「%s」：锚点在 libc 里各恰好一次" % mname, False, "锚点出现次数 %s" % counts)
            continue
        vlibc = libc
        for anchor, repl in edits:
            vlibc = vlibc.replace(anchor, repl)
        m1, err = variant_mask("mut%d" % k, vlibc)
        if isinstance(m1, int):
            f1 = [x.split()[0] for x in failed_names(m1)]
            caught = all(t in f1 for t in must)
            detail = "失败项 %s" % (f1,)
        else:                                # 没跑到汇报就停机（踩坏堆 / 诊断退出）：同样算抓到
            caught, detail = True, "程序没跑到汇报：%s" % err
        check("变异体「%s」被抓到（trirv_cc → C VM，至少 %s）" % (mname, "/".join(must)), caught, detail)

    print("guest 分配器白盒（realloc 原地扩张/收缩，四列）：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
