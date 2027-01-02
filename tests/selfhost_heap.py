#!/usr/bin/env python3
"""自举堆峰值测量（M0；S2.1 起改吃 `_selfhost_master` 共享自编译 + 宿侧 telemetry）。

测什么：guest 里的编译器自编译一份 cc/cc.c，堆用到多高。探针来自共享 master 的
宿侧 out-of-band telemetry（不向 guest 打印/分配）：
  base      VM 的 heap_base（1<<24）
  parsed    解析完成、进入代码生成之前（brk(-1) 相位哨兵）
  lowered   降低完成、汇编之前（brk(-2) 相位哨兵）
  compiled  TRV2 写出之后（brk(-3) 相位哨兵）
  peak      VM 侧跟踪的 brk 高水位；final 退出时的 brk
guest libc 的 brk 只增不减：free 不把内存还给系统，所以终点的 brk 就是峰值。
占用 = peak − base；容量 = VM 的 mmap_ptr − heap_base，从 vm/c/vm.c 的常量现读。
注意「67.0M」是最高的 brk 地址，不是容量——堆起点在 1<<24，容量是 50,266,112 tryte。

用法：python3 tests/selfhost_heap.py [--src-root DIR] [--tag NAME]
  --src-root DIR  被测源码树根（默认仓库根）。测变体（what-if 改过的 cc/）用：插桩的是变体的 cc.c、VM 里编译的
                  也是它——变体的自编译。变体树须在仓库内（规则：不在仓库外写文件、路径不带 ../）。
  --tag NAME      本套件本地落位草稿目录后缀（tmp/selfhost_heap_<NAME>）；共享 master 缓存按内容寻址。

怎么测：共享 master 把编译器源码复制到 tmp/selfhost_master/<key>/src，插入三条无分配相位哨兵
brk(-1/-2/-3)（不写仓库源码），宿主 `build_host_cc` 编成 guest 产物，再在 VM 里编译真实的
cc/cc.c；宿侧 VM 以 TRV_VM_TELEMETRY 输出 base/parsed/lowered/compiled/peak/final。

余量闸门：蓝图 §九-5 的口径是堆峰值 < 80%。2026-12-05 省堆三刀（声明符数组/字面量缓冲按实际
用量、稀疏弛豫表、输出行池 + 词法驻留）后实测 74.6%，闸门启用为回归护栏（此前为 False：测量先行，
达标后再置 True）。余量约 25% ≈ 125 KB 源码当量——编译器源码净增到越线时本套件会红。
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time

import _bootstrap
import _build_cache as _bc
import _selfhost_master as _master

ROOT = _bootstrap._R
SRC = os.path.join("cc", "cc.c")
VM = os.path.join("vm", "bin", "trirv_vm")
LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
STEPS = os.environ.get("TRV_L3_STAGE2_STEPS", "90000000000")   # D-20：同 selfhost_l3（D-19c 实测 76.028e9，主默认 90e9）
ENFORCE_BUDGET = True
BUDGET = 0.80
DECL = "int brk(int addr);\n"
MAIN_OPEN = "int main(int argc,char**argv){\n"
PARSE_END_MARK = "    /* 能力闸门：未实现特性直接拒绝，交由统一后端回退到 Python 参考实现。\n"
# 成功编译的真实终点：TRV2（默认格式）写出语句之后。main 末尾那条带「%d strings」的 compiled
# 打印属于 TRV1 回退分支，默认不走——探针挂在那里不会执行（2026-12-05 实测踩过）。
END_MARK = "        int rc=write_trv2(argv[2],prog,n);\n"


def run(cmd, timeout=900):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout)


def _c_int(expr):
    """算 vm/c/vm.c 里的整数字面量表达式（只允许数字、括号、左移、减号）。"""
    e = re.sub(r"(?<=\d)[uUlL]+\b", "", expr)
    if not re.fullmatch(r"[0-9\s()<<-]+", e):
        raise SystemExit("不认识的常量表达式: %r" % expr)
    return eval(e, {"__builtins__": {}})          # noqa: S307——字符集已限定


def vm_heap_constants():
    src = open(os.path.join(ROOT, "vm", "c", "vm.c"), encoding="utf-8", errors="replace").read()
    memsz = _c_int(re.search(r"#define\s+MEMSZ\s+\(([^)]*)\)", src).group(1))
    # 初始化语句（heap_base / mmap_ptr 另有运行期读写点，锚定到这一整句）
    m = re.search(r"v->heap_base=([^;]+);v->brk_ptr=v->heap_base;v->mmap_ptr=([^;]+);", src)
    if not m:
        raise SystemExit("vm/c/vm.c 里没找到堆常量的初始化语句（锚点失效=测量失效）")
    base = _c_int(m.group(1))
    top = _c_int(m.group(2).replace("MEMSZ", str(memsz)))
    return base, top


def instrument(src_text):
    """返回插桩后的源码；三个锚点各恰好命中一次，否则算失败（锚点失效=测量失效）。"""
    s = src_text
    for mark in (MAIN_OPEN, PARSE_END_MARK, END_MARK):
        if s.count(mark) != 1:
            raise SystemExit("插桩锚点失效：%r 命中 %d 处" % (mark.strip()[:48], s.count(mark)))
    if DECL in s:
        raise SystemExit("插桩锚点失效：源码里已有 brk 声明")
    s = s.replace(MAIN_OPEN, DECL + MAIN_OPEN + '    fprintf(stderr,"TRVHEAP base %d\\n",brk(0));\n')
    s = s.replace(PARSE_END_MARK, '    fprintf(stderr,"TRVHEAP parsed %d\\n",brk(0));\n' + PARSE_END_MARK)
    s = s.replace(END_MARK, END_MARK + '        fprintf(stderr,"TRVHEAP compiled %d\\n",brk(0));\n')
    return s


def within_budget(usage, capacity, budget=BUDGET):
    return 0 < usage < capacity * budget


def stage_sources(entry, srcdir):
    """把 entry 的 unity 依赖（entry 自己除外）落位到 srcdir，返回它们的相对路径表（正斜杠，保证不带 ../）：
    入口同目录的依赖与它并排（cc.c 靠引号 include 找 arena.c 等），其余按源码树根的相对路径（转发头 →
    cpp/c/port{,_host}/stdckdint.h）。调用方先清空 srcdir、把插桩后的入口写进 srcdir/cc.c。
    落位路径带 ../ 会逃出 scratch——2026-12-21 变体树比 cc/ 深时转发头的落位在仓库之外建过目录（tests/test_script_paths.py）。"""
    deps = [p for p in _bc.unity_deps(entry) if os.path.normpath(p) != os.path.normpath(entry)]
    dep_rel = [_bc.dep_relpath(p, entry) for p in deps]
    for src, rel in zip(deps, dep_rel):
        dst = os.path.join(srcdir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
    return dep_rel


def scratch_dir(tree, tag):
    """测量草稿目录 <源码树根>/tmp/selfhost_heap（带 tag 时加后缀）。主树默认就是 tmp/selfhost_heap——门禁口径不变。"""
    d = os.path.join(tree, "tmp", "selfhost_heap" + (("_" + tag) if tag else ""))
    os.makedirs(d, exist_ok=True)
    return d


def main(argv=None):
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-400:]) if detail else ""))

    ap = argparse.ArgumentParser(description="自举堆峰值测量")
    ap.add_argument("--src-root", default=None, help="被测源码树根（默认仓库根）；变体树须在仓库内")
    ap.add_argument("--tag", default="", help="草稿目录后缀：tmp/selfhost_heap_<TAG>，多个变体并行时互不干扰")
    a = ap.parse_args(argv)
    tree = os.path.realpath(a.src_root) if a.src_root else ROOT
    entry = os.path.join(tree, SRC)
    if not os.path.isfile(entry):
        raise SystemExit("源码根下没有 cc/cc.c：%s" % tree)
    src = os.path.relpath(entry, ROOT)                # VM 以仓库根为工作目录编译它（与宿主构建同口径：相对路径）
    if os.path.isabs(src) or src == os.pardir or src.startswith(os.pardir + os.sep):
        raise SystemExit("源码树不在仓库内（命令行里的路径会带 ../）：%s" % tree)

    heap_base, heap_top = vm_heap_constants()
    capacity = heap_top - heap_base
    d = scratch_dir(tree, a.tag)

    # 插桩副本（不碰仓库源码）：与共享 master 同一份源码哨兵；本套件仍独立落位一次，
    # 保留 test_script_paths 的 stage_sources 契约与 unity 闭包断言。
    srcdir = os.path.join(d, "src")
    shutil.rmtree(srcdir, ignore_errors=True)
    os.makedirs(srcdir)
    with open(entry, encoding="utf-8") as fp:
        cc_text = fp.read()
    owner, text = _master.instrument_owner(entry, "lazy")
    owner_raw = open(owner, encoding="utf-8").read()
    ip = _master.instrument_problems(owner_raw, "lazy")
    check("D master 插桩恰好三哨兵（parsed/lowered/compiled）+ brk 声明一处",
          not ip and text.count("brk(-1);") == 1 and text.count("brk(-2);") == 1
          and text.count("brk(-3);") == 1 and text.count(DECL) == 1,
          ip or (text.count("brk(-1);"), text.count("brk(-2);"), text.count("brk(-3);"), text.count(DECL)))
    dep_rel = stage_sources(entry, srcdir)
    with open(os.path.join(srcdir, "cc.c"), "w", encoding="utf-8") as fp:
        fp.write(cc_text)
    if os.path.normpath(owner) == os.path.normpath(entry):
        with open(os.path.join(srcdir, "cc.c"), "w", encoding="utf-8") as fp:
            fp.write(text)
    else:
        rel_owner = _bc.dep_relpath(owner, entry)
        dst = os.path.join(srcdir, rel_owner)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "w", encoding="utf-8") as fp:
            fp.write(text)
    top = os.path.realpath(srcdir) + os.sep
    check("A 依赖落位不带 ../、全在 scratch 里（%d 个）" % len(dep_rel),
          all(r.split("/")[0] != ".." and os.path.realpath(os.path.join(srcdir, r)).startswith(top) for r in dep_rel),
          dep_rel)
    check("A unity 依赖闭包含 Arena 与类型内核：%s" % " ".join(sorted(dep_rel)),
          {"arena.c", "arena.h", "type.c", "type.h"} <= set(dep_rel), dep_rel)

    try:
        m = _master.get_master("lazy", a.src_root)
    except Exception as ex:
        check("A 共享 master 自编译运行", False, str(ex))
        print("自举堆峰值测量：%d PASS / %d FAIL（测量未成立）" % (ok, bad))
        return 1

    for i, (name, _path, _extra) in enumerate(LIBS):
        check("A 构建 guest %s.trvo" % name,
              i < len(m["libs"]) and os.path.isfile(m["libs"][i]), m.get("libs"))
    check("A 插桩后的编译器被当前编译器编成 guest 产物",
          os.path.isfile(m.get("stage_instr") or ""), m.get("stage_instr"))
    check("A 插桩编译器在 VM 里完成自编译（%.0fs）" % m["vm_wall"],
          m.get("fixed") and os.path.isfile(m.get("stage2") or ""), m.get("fixed"))
    with open(m["stage2"], "rb") as fp:
        head = fp.read(4)
    check("A 自编译产物是 TRV2", head == b"TRV2", head)

    tele = m["telemetry"]
    probes = {"base": tele["base"], "parsed": tele["parsed"], "compiled": tele["compiled"]}
    check("A 三个探针齐全（base / parsed / compiled）", set(probes) == {"base", "parsed", "compiled"}, probes)
    base, parsed, compiled = probes["base"], probes["parsed"], probes["compiled"]
    lowered, final, peak = tele["lowered"], tele["final"], tele["peak"]
    print("  · brk：base=%d  parsed=%d  lowered=%d  compiled=%d  final=%d  peak=%d"
          % (base, parsed, lowered, compiled, final, peak))
    check("A base 等于 VM 的 heap_base（%d）" % heap_base, base == heap_base, base)
    check("A brk 单调不减：base ≤ parsed ≤ lowered ≤ compiled ≤ final ≤ peak",
          base <= parsed <= lowered <= compiled <= final <= peak, tele)
    usage, mid = peak - base, parsed - base
    check("A 占用为正且在容量之内（容量 %d tryte）" % capacity, 0 < usage < capacity, usage)
    print("  · 堆占用：解析完成 %d tryte（%.1f%%）→ 编译完成/峰值 %d tryte（%.1f%%），余量 %d tryte（%.1f%%）"
          % (mid, 100.0 * mid / capacity, usage, 100.0 * usage / capacity,
             capacity - usage, 100.0 * (capacity - usage) / capacity))

    if ENFORCE_BUDGET:
        check("B 堆峰值 < %.0f%% 容量（蓝图 §九-5）" % (100 * BUDGET), within_budget(usage, capacity))
    else:
        print("  · 闸门未启用（ENFORCE_BUDGET=%s）：按 %.0f%% 口径当前%s；Arena 接入 trirv_cc（M2）后置 True"
              % (ENFORCE_BUDGET, 100 * BUDGET, "达标" if within_budget(usage, capacity) else "未达标"))

    # 分类逻辑自证：闸门启用时必须能红
    check("D 预算判定：79% 达标", within_budget(int(capacity * 0.79), capacity))
    check("D 预算判定：81% 超标", not within_budget(int(capacity * 0.81), capacity))
    check("D 预算判定：占满或为 0 都不算达标",
          not within_budget(capacity, capacity) and not within_budget(0, capacity))
    print("自举堆峰值测量：%d PASS / %d FAIL（峰值 %d / 容量 %d tryte = %.1f%%）"
          % (ok, bad, usage, capacity, 100.0 * usage / capacity))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
