#!/usr/bin/env python3
"""W1.6「一般 C」双轨常态门禁（六波次计划 Wave 1 的收口项，2026-12-20）。

编译器自身源码与语料在 TRV_HIR_EXPR=0（旧路径）/ =1（IR 路径）两轨上的扫掠，按对象文件编译（自举包含路径）：
tests/corpus/**/*.c、tests/matrix/*.c、cc/*.c、cpp/c/*.c（原 128 份；G3 T1.3 起 cpp/c/*.c 排除 12 个 legacy cpp_lower_*.c，当前 120 份、模式 0 可编 105 份、2,373 函数；金标重冻 105 条）。
审核查出的 #103–#106 都只在 IR 路径上出问题，而此前的双轨扫掠只到 tests/corpus（hir_dual）与 77 份降级 C
（x1_preflight），不含编译器自身源码——本门禁补上这个盲区。

每份模式 0 可编的文件必须满足：
  0 崩     IR 路径编译 rc = 0、没有模式 0 没有的诊断行（负退出码 = 崩溃；internal error = rc 1；语料自带的
           #warning 两轨都发，不算）。
  0 错编   两轨 .trvo 逐字节相同。唯一例外是白名单 tests/golden/hir-dualtrack-whitelist.yaml 里「精确到函数」的条目：
           该文件两轨按函数切块（FUNC … ENDFUNC）后，前导段与其余函数必须逐字节相同；点名的函数两轨必须确实不同
           （回到相同 = XPASS，条目必须撤销）；且该函数要有 VM 实跑的值对照（本套件内嵌探针：宿主 / 模式 0 / IR 路径
           退出码一致，并确认它确实走了 IR 路径）。
  HIRFB=0  TRV_HIR_EXPR_STATS=1 下没有「准入放行却降不下去」的函数（回退只该发生在准入层，#106 的契约）。
  覆盖棘轮 IR 路径函数占比 ≥ FLOOR（只进不退；分组占比一并打印，下限按合计计）。
环境分账：模式 0 就编不了的文件不计入判据，单列一张清单打印（不算 PASS；2026-12-20 实测 14 份：@reject 负例、
          静态数据越上限的白盒用例、tri-tcc 专用库与 host-only 文件）。
用法：python3 tests/hir_general_c.py [--red]
  --red：门禁必须被下面四种注入弄红——① 回退 H1 修复（#103：非白名单文件两轨不同）② 重开准入漏洞（#106：HIRFB
         重新出现；2026-12-21 W2.2-S3 起这一注入叠加「字符串字面量降不下去」——扫掠面上原来唯一踩得到这个洞的形态是
         「局部数组实参之后跟字符串字面量」，字符串能降之后单独重开漏洞不再产生 HIRFB；不叠加的漏洞本身由
         tests/hir_fallback.py 的准入层段钉住）③ 关掉 IR 路径（覆盖率跌破下限）④ 假白名单条目（两轨其实相同的文件，
         必须判 XPASS）。
"""
import glob
import os
import re
import subprocess
import sys

import _bootstrap  # noqa: F401
from _build_cache import HOST_STDCKDINT_INC, build_host_cc
from _hir_probe import (CC_SRC, collector, gcompile, hcompile, one_line, rd, red_with_mutations, rel,
                        runtime_objects, run_suite, stats, vm_exit)
from _golden_dual import Golden
from _g3_legacy import is_legacy_lower

ROOT = _bootstrap._R
WL = os.path.join(ROOT, "tests", "golden", "hir-dualtrack-whitelist.yaml")
PINC = ["-I", "cpp/c/port", "-I", "cc"]
FLOOR = 0.671                     # 覆盖率棘轮下限：IR 路径函数占比（2026-12-21 W2.2-S4 实测 1,528 / 2,273 = 67.2%，留 0.1 点舍入余量——多出的 2 个函数是 S4 新增的 fn_fixed_nparams / hir_call_arg_adt；S3 后 1,349 / 2,271 = 59.4%；S2 后 1,153 / 2,271 = 50.8%；S1 后 1,077 / 2,271 = 47.4%；W1.6 首测 690 / 2,270 = 30.4%）
MIN_FILES, MIN_FNS = 100, 2250    # 防真空：扫掠面塌了（路径变了、全编不了）不许静默全绿（G3 T1.3 实 105 份 / 2,373 函数）
FIELDS = ("id", "file", "function", "reason", "evidence", "registered_by", "date")
VERBOSE = [True]                  # --red 的内部跑不重复打印「模式 0 不可编」清单与分组表，只留一行合计


def say(line):
    if VERBOSE[0]:
        print(line)
        sys.stdout.flush()
# stderr 里不算诊断的行：裁决行（HIRFN / HIRFB / HIRSTATS）与产物通告行。
NOT_DIAG = re.compile(r"^(HIRFN \S+ [01]|HIRFB \S+|HIRSTATS .*|\[cc\.c\] exported TRVO )")


def diag_lines(stderr):
    """诊断行 = stderr 去掉裁决行与产物通告行之后的非空行。两轨各取一份做差集：语料自带的 #warning
    两轨都发，不算 IR 路径的问题；只认「IR 路径发出了模式 0 没有的诊断」。"""
    out = []
    for raw in (stderr or "").split("\n"):
        line = raw.strip()
        if line and not NOT_DIAG.match(line):
            out.append(line)
    return out

# 白名单条目的 VM 值探针：函数名 → (驱动源码模板, 宿主期望退出码)。驱动把整份 cc.c include 进来（main 改名），
# 检查都放在驱动的 main 里。不用 << 与 |（本机按 trit 运算）。
PROBE_CC = ("#define main cc_unused_main\n"
            "#include \"@CCSRC@\"\n"
            "#undef main\n"
            "int main(void)\n"
            "{\n"
            "    Node n;\n"
            "    NodeDeclExt dx;\n"
            "    int i, bad = 0;\n"
            "    memset(&n, 0, sizeof n);\n"
            "    memset(&dx, 0, sizeof dx);\n"
            "    n.dx = &dx;\n"
            "    decl_container_init(&n);\n"
            "    /* 四条数组 × 64 槽全部写入再读回：容量算错（比如少一格）时越界会踩进相邻数组，读回就不等 */\n"
            "    for (i = 0; i < 64; i++) {\n"
            "        dx.dnames[i] = (char *)(void *)&dx.dtypes[i];\n"
            "        dx.dtypes[i] = (char *)(void *)&dx.dinit[i];\n"
            "        dx.dinit[i] = (Node *)(void *)&dx.dtypes_adt[i];\n"
            "        dx.dtypes_adt[i] = (Type *)(void *)&dx.dnames[i];\n"
            "    }\n"
            "    for (i = 0; i < 64; i++) {\n"
            "        bad += dx.dnames[i] != (char *)(void *)&dx.dtypes[i];\n"
            "        bad += dx.dtypes[i] != (char *)(void *)&dx.dinit[i];\n"
            "        bad += dx.dinit[i] != (Node *)(void *)&dx.dtypes_adt[i];\n"
            "        bad += dx.dtypes_adt[i] != (Type *)(void *)&dx.dnames[i];\n"
            "    }\n"
            "    bad += dx.ndecls != 0;\n"
            "    decl_container_free(&n);\n"
            "    return bad ? 7 : 0;\n"
            "}\n")
PROBES = {"decl_container_init": (PROBE_CC, 0)}

# --red 的三个编译器变异（锚必须恰一次；修复行带缺陷号注释）。
MISCOMPILE = dict(tag="① 回退 H1 修复（#103：char 系指针加减的下标寄存器退回目标临时）",
                  subs=[("int t=idx;      /* DEF-HIR-LOOPIDX-SUM-01",
                         "int t=d;        /* DEF-HIR-LOOPIDX-SUM-01")])
# ② 重开 #106 的洞，并让字符串字面量降不下去：扫掠面上原来唯一踩得到这个洞的形态是「局部数组实参之后跟字符串字面量」
# （W1.6 验收时 HIRFB 0 → 1 就是它）。W2.2-S3 之后字符串能降，单独重开漏洞时扫掠面全绿、注入抓不到（2026-12-21 实测
# 5 / 1）；这里叠加 S3 之前的那个降低条件，让洞在扫掠面上重新可观测。不叠加的洞本身由 hir_fallback.py 的准入层段钉住
# （hir_call_fast_ok 退回提前 return → 准入层段必红）。
HOLE = dict(tag="② 重开准入漏洞（#106：hir_call_fast_ok 退回提前 return）+ 字符串字面量降不下去（S3 之后扫掠面上需要）",
            subs=[("                    if(!type_base(v->adt)||!hir_arr_val_ok(type_base(v->adt))) return 0;\n"
                   "                    continue;",
                   "                    return type_base(v->adt)&&hir_arr_val_ok(type_base(v->adt));"),
                  ("        sym=hir_sym(hc,arena_strdup(&hc->pool,sb),w);", "        sym=NULL;")])
NO_IR = dict(tag="③ 关掉 IR 路径（入口直接回退：覆盖率归零）",
             subs=[("hdid=gen_tree_body_via_hir(f->fx->fbody);", "hdid=0;")])


def sweep_sets():
    """(组名, [源文件绝对路径], 额外编译参数)。四组都带自举包含路径：语料组带上之后模式 0 可编从 37 份 / 51 函数
    扩到 45 份 / 311 函数（arena_unit.c、type_whitebox.c、libc_whitebox.c、three_way_c 等；2026-12-20 实测两轨全同）。"""
    return [
        ("tests/corpus", sorted(glob.glob(os.path.join(ROOT, "tests/corpus/**/*.c"), recursive=True)), PINC),
        ("tests/matrix", sorted(glob.glob(os.path.join(ROOT, "tests/matrix/*.c"))), ["-I", "cpp/c/port"]),
        ("cc/*.c", sorted(glob.glob(os.path.join(ROOT, "cc/*.c"))), PINC),
        ("cpp/c/*.c", sorted(f for f in glob.glob(os.path.join(ROOT, "cpp/c/*.c")) if not is_legacy_lower(f)), PINC + ["-I", "cpp/c"]),
    ]


def load_wl(extra):
    """受限 YAML 子集（同 tests/golden/byte-identity-whitelist.yaml）→ (条目列表, "") 或 (None, 诊断)。
    遇到不认识的行硬报错，不静默跳过。"""
    entries, cur, ver = [], None, None
    try:
        lines = open(WL, encoding="utf-8").read().split("\n")
    except OSError as e:
        return None, "读不到白名单：%s" % e
    for n, raw in enumerate(lines, 1):
        line = raw.rstrip()
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        m = re.match(r"^(\w+):\s*(.*?)\s*$", line)
        if m and not line.startswith((" ", "-")):
            if m.group(1) == "version":
                ver = m.group(2)
            elif m.group(1) != "entries" or m.group(2) != "[]":
                return None, "第 %d 行：顶层只认 version / entries: []" % n
            cur = None
            continue
        m = re.match(r"^-\s+(\w+):\s*(.*?)\s*$", line)
        if m:
            cur = {m.group(1): m.group(2)}
            entries.append(cur)
            continue
        m = re.match(r"^\s+(\w+):\s*(.*?)\s*$", line)
        if m and cur is not None:
            if m.group(1) in cur:
                return None, "第 %d 行：字段 %s 重复" % (n, m.group(1))
            cur[m.group(1)] = m.group(2)
            continue
        return None, "第 %d 行：不认识的白名单行 %r" % (n, line[:60])
    if ver != "1":
        return None, "version 应为 1，实为 %r" % ver
    entries.extend(dict(e) for e in extra)
    return entries, ""


def split_object(data):
    """两轨 .trvo（纯文本）按函数切块 → (前导段, {函数名: 块})；块 = FUNC 行到 ENDFUNC 行（含）。"""
    pro, blocks, cur, name = [], {}, None, None
    for line in data.decode("utf-8", "replace").split("\n"):
        if line.startswith("FUNC "):
            name = line.split(" ")[1]
            cur = [line]
        elif cur is not None:
            cur.append(line)
            if line.startswith("ENDFUNC"):
                blocks[name] = "\n".join(cur)
                cur = None
        else:
            pro.append(line)
    return "\n".join(pro), blocks


def scoped_diff(d0, d1, function):
    """两轨差异是否只在点名的函数里 → (是否, 一行明细)。"""
    p0, b0 = split_object(d0)
    p1, b1 = split_object(d1)
    if p0 != p1:
        return False, "前导段（GLOB / STR / LBLBASE）两轨不同"
    others = sorted(n for n in set(b0) | set(b1) if n != function and b0.get(n) != b1.get(n))
    if others:
        return False, "点名的函数之外还有差异：%s" % " ".join(others[:12])
    if function not in b0 or function not in b1:
        return False, "点名的函数 %s 不在两轨对象里（模式 0 %s / IR 路径 %s）" % (
            function, "有" if function in b0 else "无", "有" if function in b1 else "无")
    if b0[function] == b1[function]:
        return False, "XPASS：函数 %s 两轨已相同，条目失效，请撤销" % function
    return True, ""


def sweep(cc, d, emit, entries, G):
    """逐文件两轨编译。判据行以 S（扫掠）/ W（白名单）/ P（覆盖率棘轮）开头；分组全表直接打印。"""
    by_file = {}
    for e in entries:
        by_file.setdefault(e.get("file", ""), []).append(e)
    d0p, d1p = os.path.join(d, "sweep", "track0.trvo"), os.path.join(d, "sweep", "track1.trvo")
    tot = dict(files=0, ok=0, skip=0, same=0, wldiff=0, fn=0, ir=0, fb=0)
    seen = set()
    for name, files, extra in sweep_sets():
        s = dict(files=0, ok=0, skip=0, same=0, wldiff=0, fn=0, ir=0, fb=0)
        for src in files:
            s["files"] += 1
            rsrc = rel(src)
            for p in (d0p, d1p):
                if os.path.exists(p):
                    os.remove(p)
            r0 = gcompile(cc, extra + [rsrc, rel(d0p)], 0)
            if r0.returncode != 0 or not os.path.exists(d0p):
                s["skip"] += 1
                d0l = diag_lines(r0.stderr)
                say("     模式 0 不可编（不计入判据）：%s：%s" % (rsrc, one_line(d0l[0] if d0l else "（无输出）", 90)))
                continue
            s["ok"] += 1
            seen.add(rsrc)
            r1 = gcompile(cc, extra + [rsrc, rel(d1p)], 1)
            err1 = r1.stderr or ""
            fb = re.findall(r"^HIRFB (\S+)$", err1, re.M)
            fn = stats(err1)
            base = set(diag_lines(r0.stderr))
            new = [x for x in diag_lines(err1) if x not in base]
            emit("S %s IR 路径编译干净（不崩、无模式 0 没有的诊断、无 HIRFB）" % rsrc,
                 r1.returncode == 0 and os.path.exists(d1p) and not new and not fb,
                 "rc=%d%s%s%s" % (r1.returncode, "（负值 = 崩溃）" if r1.returncode < 0 else "",
                                  ("；HIRFB " + " ".join(fb)) if fb else "",
                                  ("；多出诊断 " + one_line(new[0], 200)) if new else ""), quiet=True)
            s["fb"] += len(fb)
            s["fn"] += len(fn)
            s["ir"] += sum(1 for v in fn.values() if v == 1)
            if not os.path.exists(d1p):
                continue
            d0, d1 = rd(d0p), rd(d1p)
            gok, gwhy = G.check("S:" + rsrc, rd(src), d1, r1.returncode)
            if not gok:
                emit("G S:%s 产物 == 冻结 golden" % rsrc, False, gwhy)
            wl = by_file.get(rsrc, [])
            if d0 == d1:
                s["same"] += 1
                for e in wl:
                    emit("W 条目 %s：文件 %s 两轨仍字节不同（相同 = XPASS，撤销条目）" % (e.get("id", "?"), rsrc), False,
                         "XPASS：两轨已逐字节相同，白名单条目失效")
                if not wl:
                    emit("S %s 两轨逐字节相同" % rsrc, True, quiet=True)
            elif not wl:
                _, b0 = split_object(d0)
                _, b1 = split_object(d1)
                names = sorted(n for n in set(b0) | set(b1) if b0.get(n) != b1.get(n))
                emit("S %s 两轨逐字节相同" % rsrc, False, "非白名单文件两轨不同：差异函数 %s" % " ".join(names[:12]))
            else:
                for e in wl:
                    ok, detail = scoped_diff(d0, d1, e.get("function", ""))
                    s["wldiff"] += ok
                    emit("W 条目 %s：两轨差异只在 %s 的函数 %s 里（其余函数与前导段逐字节相同）"
                         % (e.get("id", "?"), rsrc, e.get("function", "?")), ok, detail)
        say("   %-13s 文件 %3d | 模式0可编 %3d（不可编 %2d）| 两轨逐字节相同 %3d | 白名单内差异 %d | "
            "函数 %4d：IR 路径 %4d (%5.1f%%)，HIRFB %d"
            % (name, s["files"], s["ok"], s["skip"], s["same"], s["wldiff"], s["fn"], s["ir"],
               100.0 * s["ir"] / max(s["fn"], 1), s["fb"]))
        for k in tot:
            tot[k] += s[k]
    print("%s合计：文件 %d，模式0可编 %d（不可编 %d），两轨逐字节相同 %d，白名单内差异 %d；函数 %d：IR 路径 %d (%.1f%%)，HIRFB %d"
          % ("   " if VERBOSE[0] else "   [内部跑] ", tot["files"], tot["ok"], tot["skip"], tot["same"], tot["wldiff"],
             tot["fn"], tot["ir"], 100.0 * tot["ir"] / max(tot["fn"], 1), tot["fb"]))
    sys.stdout.flush()
    emit("S 扫掠面非空：模式 0 可编文件 ≥ %d（实 %d）、函数 ≥ %d（实 %d）" % (MIN_FILES, tot["ok"], MIN_FNS, tot["fn"]),
         tot["ok"] >= MIN_FILES and tot["fn"] >= MIN_FNS)
    ratio = tot["ir"] / float(max(tot["fn"], 1))
    emit("P 覆盖率棘轮：IR 路径函数占比 %.1f%% ≥ 下限 %.1f%%（%d / %d）"
         % (100.0 * ratio, 100.0 * FLOOR, tot["ir"], tot["fn"]), ratio >= FLOOR,
         "跌破下限：走 IR 路径的函数变少了（准入收紧或回退变多）。确属有意收紧时，经确认后下调 FLOOR 并写明原因")
    return seen


def vm_probe(cc, d, emit, function, rts):
    """白名单条目的 VM 值探针：驱动带整份 cc.c，宿主 / 模式 0 / IR 路径退出码必须一致，且被测函数确实走 IR 路径。"""
    text, want = PROBES[function]
    src = os.path.join(d, "probe_%s.c" % function)
    with open(src, "w") as fp:
        fp.write(text.replace("@CCSRC@", CC_SRC))
    hbin = os.path.join(d, "probe_%s.host" % function)
    hr = hcompile(["-std=gnu11", "-O2"] + list(HOST_STDCKDINT_INC) + ["-I", "cc", rel(src), "-o", hbin])
    host = subprocess.run([hbin], capture_output=True, text=True).returncode if hr.returncode == 0 else None
    emit("V %s 探针：宿主运行 = %d" % (function, want), host == want, "宿主=%r %s" % (host, one_line(hr.stderr, 240)))
    link = []
    for name in ("libc", "musl", "rt"):
        link += ["-l", rts[name]]
    exits, fn = {}, {}
    for mode in (0, 1):
        exe = os.path.join(d, "probe_%s_%d.trv" % (function, mode))
        r = gcompile(cc, ["-I", "cpp/c/port", "-I", "cc", rel(src), rel(exe)] + link, mode)
        if mode == 1:
            fn = stats(r.stderr or "")
        emit("V %s 探针：模式 %d 编译与链接成功" % (function, mode), r.returncode == 0, one_line(r.stderr, 240), quiet=True)
        exits[mode] = vm_exit(exe) if r.returncode == 0 else None
    emit("V %s 探针：模式 0 = %d" % (function, want), exits[0] == want, "模式 0=%r" % exits[0])
    emit("V %s 探针：被测函数确实走 IR 路径" % function, fn.get(function) == 1, "HIRFN %s=%r" % (function, fn.get(function)))
    emit("V %s 探针：IR 路径 = %d" % (function, want), exits[1] == want, "IR 路径=%r" % exits[1])


def run_all(cc, d, emit, extra_entries=()):
    for sub in ("sweep", "probe"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    entries, err = load_wl(extra_entries)
    emit("W 白名单可解析：version = 1、只认受限 YAML 子集", entries is not None, err)
    entries = entries or []
    for e in entries:
        tag = "W 条目 %s" % e.get("id", "?")
        missing = [f for f in FIELDS if not e.get(f)]
        emit(tag + "：必填字段齐全", not missing, "缺 %s" % missing)
        if missing:
            continue
        emit(tag + "：点名的函数有 VM 值探针", e["function"] in PROBES, "PROBES 里没有 %s" % e["function"])
    G = Golden("hir_general_c_sha.json")     # W4.1d A 轨：冻结 golden（对象层）oracle 改绑
    seen = sweep(cc, d, emit, entries, G)
    for e in entries:
        if not [f for f in FIELDS if not e.get(f)]:
            emit("W 条目 %s：指向的文件在扫掠面里且模式 0 可编" % e.get("id", "?"), e["file"] in seen,
                 "陈旧条目：%s 不在扫掠面，或模式 0 编不了" % e["file"])
    G.report(emit)
    G.save()                                   # 只在 TRV_GOLDEN_RECORD=1 时写文件
    need = sorted(set(e["function"] for e in entries
                      if e.get("function") in PROBES and not [f for f in FIELDS if not e.get(f)]))
    if need:
        pd = os.path.join(d, "probe")
        rts, err = runtime_objects(cc, pd)
        emit("V 三个运行库对象（模式 0）编译成功", rts is not None, err)
        if rts:
            for function in need:
                vm_probe(cc, pd, emit, function, rts)


def red_all(d, emit):
    VERBOSE[0] = False
    red_with_mutations(d, emit, run_all, [MISCOMPILE, HOLE], "S", sub="red_sweep")
    red_with_mutations(d, emit, run_all, [NO_IR], "P", sub="red_ratchet")
    # ④ 不是编译器变异：往白名单里塞一条「两轨其实相同」的假条目，门禁必须判 XPASS
    fake = dict(id="HIR-DUAL-RED", file="cc/guest_mem.c", function="strchr", reason="变异自证：两轨其实相同",
                evidence="--red", registered_by="selftest", date="2026-12-20")
    got = {}
    run_all(build_host_cc(), os.path.join(d, "run_fake"), collector(got), extra_entries=[fake])
    emit("④ 假白名单条目（两轨其实相同的文件）→ 必须判 XPASS", got.get("W") is False, "W 段全绿——没抓到")


if __name__ == "__main__":
    raise SystemExit(run_suite("W1.6「一般 C」双轨常态门禁", run_all, red_all))
