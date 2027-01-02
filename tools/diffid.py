#!/usr/bin/env python3
"""差分恒等（diffid）：同一份输入分别交给基线编译器与候选编译器，产物必须逐字节相同。

产物字节恒等是 M2-3b 起点以来每一批的回归护栏（docs/hard-gates.md G-DIFFID）。
两层：① 目标文件（.trvo）；② 最终链接（.trv，链 guest 运行库单元）。第三列 = 候选的 ASan/UBSan 构建。
ASan 阶段只关注行为安全（UAF/越界/UB）；LeakSanitizer 泄漏另立台账
docs/tech-debt/lsan-leaks-ubuntu.md，由 tests/lsan_audit.py 审计。
gate_fast.sh 仅在调用本工具时局部设 ASAN_OPTIONS=detect_leaks=0；不得全局关闭。

用法：tools/diffid.py <候选宿主二进制> <候选 ASan/UBSan 二进制> [--base <基线二进制>] [--expect N] [--expect-link N]
输入 = 主树 cc/cc.c（自编译）+ tests/corpus/*.c + cpp/c/*.c，基线接受多少就比多少。

基线不依赖 tmp/ 里的任何二进制：默认从提交 BASE_COMMIT 的源码重建，内容寻址缓存在 tmp/build_cache/。
--base 可换别的基线。设了 TRV_DIFFID_LIBS 就用那个目录下的 libc/musl/rt 单元，否则运行库单元由候选现编
（不默认拿 tmp/selfhost_heap 里的旧产物——门禁结果不该取决于 tmp 里有没有 leftover）。

基线史（每次前移先验恒等链不断，再改 BASE_COMMIT）：
  2e3241b   M2-3b N0-b 之后的源码 = 差分恒等的起点（2026-12-07 起）。
  789253c   2026-12-13 前移。原因：2e3241b 的编译器编 da24d54（2026-12-08 20:11）起的源码会段错误——
            冻结的旧基线跟不上后来的源码规模。self 输入从那一笔起在两层里都掉了出去（链接层 1 → 0；
            对象层的总数同期也少 1，但语料那时还在增减，不能只看总数），而汇总行对这些数字不设下限，
            此后每一批「差分恒等通过」都不含「编译器编自己」。
            前移前的核对：2e3241b → 789253c 作为候选，目标文件层成立（43 例逐字节相同、ASan/UBSan 0）；
            链接层在 e8386df（旧基线编得动的最后一笔）的源码上，2e3241b 原二进制 / 2e3241b 重建 / 789253c
            三份编译器产物 sha256 相同。前移后覆盖面：对象层 48、链接层 4（含 self）。
  4347419   2026-12-13 因 DEF-RELAX-01 / DEF-TRAMPO-LO-01 修复再前移。迁移对照：以 4347419 编译器为候选、旧基线 789253c（`--expect-link 0`），对象层 48/48 逐字节相同、ASan/UBSan 0；最终链接接受 4，3 相同、仅 self 不同。已重现旧 789253c 编译 B4.5-a 源码后，Stage1 镜像在 VM 启动即 exit=135；4347419 的 L3 stage1/stage2 固定点与 hermetic 均通过。B4.5-a 候选以 4347419 为基线复测，目标文件 48/48、最终链接 4/4 相同，ASan/UBSan 0。该 self 差异是旧基线已有汇编缺陷被源码触发，不把它记成旧基线与新基线全链 byte-identical。迁移后覆盖面仍为对象层 48、链接层 4。
  a96d2db   2026-12-13 因 DEF-COND-TYPE-01 修复前移。条件表达式结果类型从恒 int 改为两臂整数提升后的常用算术转换，无符号三目先前被当 int：self / arena_unit.c / type_whitebox.c 的目标层出现 SLT→SLTU、DIV→DIVU、tri_ckd_norm_s→tri_ckd_norm_u。迁移对照（旧基线 4347419 为基线、本笔为候选）：对象 45 相同 / 3 不同（即上述三输入）、最终链接 1 相同 / 3 不同、ASan/UBSan 0；差异逐条归因为正确的无符号语义。运行语义由 Arena 三列 16/0（宿主 clang 输出一致）、Type 白盒 16/0、L3 stage1/stage2 电池 29/0 与固定点交叉验证。不做成「旧基线也全链相同」的假全绿；覆盖面仍为对象层 48、链接层 4。
  bc25c21   2026-12-13 因 DEF-FCMP-TYPE-01 修复前移。比较/逻辑运算结果类型恒为 int：tests/corpus/guest_float_consts.c 的 `if (!(d > 0.0))` 不再把整数比较结果当 double，目标层由 SW/FLW/FCVT.F/FEQ 真值序列改为 SLTIU。迁移对照（旧基线 a96d2db 为基线、本笔为候选）：对象 47 相同 / 1 不同（guest_float_consts.c）、最终链接 3 相同 / 1 不同、ASan/UBSan 0；该语料运行值不变（main 返回 0），差异属正确的整型真值化。覆盖面仍为对象层 48、链接层 4。
  304ee8e   2026-12-14 因 DEF-CAST-NARROW-{CAST-NEG,RET,CONST,STATIC}-01 四族修复（M3-04 窄化收敛）前移。
            同一个 (char) 收窄此前在运行期 / 常量折叠 / 静态初值 / return 四条路径给出三种答案；修复后
            常量三路径走 conv_narrow_const（floor mod 243）、运行期改 REMU、return 补窄化且 a0 快路径让路。
            迁移对照（旧基线 bc25c21 为基线、本笔为候选）：对象 43 相同 / 5 不同（self、trirv_type_whitebox、
            cpp_lexer、cpp_parser_expr、cpp_sema_dump）、最终链接 2 相同 / 2 不同、ASan/UBSan 0；
            5 个不同输入逐一核对都含窄化站点（(char) 强转 0–7、char 返回定义 0–2、static char 对象 0–9），
            无窄化站点的 43 例逐字节不变——变化面恰为修复面。正确性由转换矩阵 56/0（目标语义实测）、
            L3 固定点与电池 29/0、Golden 130 交叉验证。不做成「旧基线也全链相同」的假全绿；
            覆盖面仍为对象层 48、链接层 4。
  494443b   2026-12-18 基线重指（不是语义前移）。304ee8e 是历史重写前的提交：重写后在主干上的同内容提交是
            02c01cd（两者 cc/ 目录 diff 为空），02c01cd 之后的改名提交 494443b 才第一次带上 BASE_FILES 现用的
            路径（cc/cc.c 等；02c01cd 里还叫 cc/trirv_cc.c）。2026-12-14 改名时 BASE_FILES 换成了新路径、
            BASE_COMMIT 没跟着动——从那一笔起基线就不能从源码重建，只因内容寻址缓存里留着 12-14 09:32 的
            diffid-base-304ee8e-… 而一直绿。缓存键含宿主编译器版本串：2026-12-18 macOS 26→27.3 升级换了
            Apple clang 版本，缓存未命中，回落 git show 才暴露（gate_fast ③ rc=1）。304ee8e 现已是任何分支
            都不包含的孤儿对象，别的克隆或 gc 之后同样会炸。
            迁移对照（旧基线 = 缓存里的 304ee8e 二进制，升级前的 Apple clang 构建；候选 = 从 494443b 用
            Apple clang 21.0.0 重建）：输入 50 例，基线接受 49（拒绝 tests/corpus/declit_whitebox.c——旧基线
            编不了该语料，登记数 48 不变）、目标文件 49/49 逐字节相同、最终链接 4/4 相同（self 1,119,632 B）、
            ASan/UBSan 0；日志 tmp/envcheck/diffid_migrate/（不入库）。
  92937f5   2026-12-21 因 DEF-LEX-ESCAPE-01（#107，词法层解字面量里的转义序列）修复前移。
            迁移对照（旧基线 494443b 为基线、本笔为候选）：输入 53 例，基线接受 52（仍拒 tests/corpus/declit_whitebox.c），
            目标文件相同 50 / 不同 2（self、cpp/c/tricpp.c），最终链接接受 4：相同 3 / 不同 1（self），ASan/UBSan 0。
            两个不同输入的差异恰为修复面：受影响的字面量是 cc/declit.c:392 的 '\v' '\f'（经 unity 构建进 self）、
            解码助手 lex_escape 自身的 7 个字符字面量、cpp/c/tricpp.c:106 的 "%s\x1f%s\x1f%d\n"——旧词法层把它们读成字母。
            把这些字面量改写成数值（11 / 12、7 8 12 10 13 9 11、"\037"）后，旧基线与新编译器的产物逐字节相同
            （对象 5,825,927 B、链接 1,156,845 B；tricpp.c 41,589 B），新编译器编数值写法 == 编原文。正确性由 lex_escape
            四列锁 336 / 0（含自举列——第一版修复用 &0xff 截断，在 guest 上解错，是这一列钉住的）、L3 stage1 / stage2
            固定点与电池 29 / 0 交叉验证。盘点 040648c 曾预判「输入集里没有这类转义、必须原样成立」，是错的，文档笔更正。
            钩子事实：pre-commit（run_all_tests --fast）与 pre-push 全量都不跑 diffid，diffid 只在手跑的 tools/gate_fast.sh 第 ③ 类里；
            基线只能指向已存在的提交，所以前移在实现笔之后另成一笔（先例 a96d2db → be87132 的顺序；这次没有 bypass 钩子——钩子本来就不跑 diffid；
            若再出现「钩子被 diffid 挡住」的情形，应重新设计流程而不是 bypass）。
            前移后实测：成立——输入 53 例、基线接受 52（仍拒 declit_whitebox.c，登记数 52 不动）、目标文件相同 52 / 不同 0、
            最终链接 4 / 4 相同、ASan/UBSan 0（215 秒；基线从 92937f5 重建，c8e0020d3a29a758）。
            重建顺带暴露本工具的一处潜伏缺陷：build_base() 原来按手写清单 BASE_FILES（外加可选的 declit.c）取文件，hir.c / hir.h / wide.h
            并进 unity 之后清单没跟上，全靠 494443b 的缓存二进制才一直绿（2026-12-18 重指时记下的正是这个教训）；现在由 base_files()
            在基线提交上现算 unity 闭包——对 494443b 与旧的手写清单逐项相同，对 92937f5 得 11 个文件。
  72c1bc1   2026-12-24 因 W4.1d A 轨 A-2（enum-VLA 6：维度恰是一个当前可见的枚举常量 → 定长，C11 6.6p6）前移。
            迁移对照（旧基线 92937f5 为基线、本笔为候选）：输入 53 例，基线接受 52（仍拒 declit_whitebox.c，登记数 52 不动），
            目标文件相同 50 / 不同 2（cpp/c/cpp_ir_expr.c、cpp/c/cpp_ir_stmt.c），最终链接接受 4：相同 4 / 不同 0，ASan/UBSan 0。
            两个不同输入的差异恰为修复面：两文件各有 `IR_MAXARGS` 枚举常量作数组维度（cpp_ir.h:22；ir_call 等 6 函数），
            旧前端把维度里的 TK_ID 判成 VLA → 走 legacy VLA 路径；新前端按定长数组编（6 函数 HIRFN 0→1）。其余 50 例逐字节不变。
            正确性由 tests/hir_enum_vla.py 31/0（--red 两变异 4/0；11 形态 × 宿主/模式 0/IR 三列）、hir_dual 1144/0、
            cpp_ir_dual 2100/0、L3 固定点与电池 29/0 交叉验证；diffid 只看字节差、不判对错，本笔差异面 = 修复面。
            前移后实测：成立——输入 53 例、基线接受 52、目标文件相同 52 / 不同 0、最终链接 4 / 4 相同、ASan/UBSan 0（基线从 72c1bc1 重建）。
  37bc0c9   2027-01-02 因 P1-5a（asm_long_parse 去 strtol）并补做长期未前移的基线重锚。
            旧基线 72c1bc1 自 2026-12-24 起未随 SPLIT-CC / W5.3 / D-03/G-06 / ADR-63/64 前移：以 37bc0c9 作候选、
            72c1bc1 为旧基线实测——输入 42、基线接受 41（仍拒 declit_whitebox.c）、目标文件相同 0 / 不同 41、
            最终链接接受 4 / 相同 0 / 不同 4、ASan/UBSan 0。旧基线差异面来自 102 文件变化（+26826/−26349：
            SPLIT-CC、W5.3、D-03/G-06、ADR-63/64 等）与旧基线过期；不是新回归。修复 strtol 后 self 链接恢复。
            新基线 37bc0c9 自检：输入 42、基线接受 41、目标文件 41/41 相同、最终链接 4/4 相同、ASan/UBSan 0
            （同内容对比只作新回归起点，不当作旧基线已验通过；旧基线差异账见 docs/hard-gates.md G-DIFFID）。
再前移的步骤：① 用旧基线跑一遍，候选 = 新基线提交的编译器，登记接受数下限（旧基线可链接但语义错也可前移）；
② 目标文件层「成立」才改 BASE_COMMIT，并把旧版已知链接差异及数字记进 docs/hard-gates.md G-DIFFID。

退出码（用户 2026-12-13 指令：出错必须 RC ≠ 0，不许只在日志里打印一行而返回 0）：
  0  全部成立：基线接受数 ≥ 登记（--expect，默认见 main()；2026-12-18 X1-T0b-1 前为 48）、最终链接接受数 ≥ 登记（--expect-link，默认 4）、
     目标文件不同 0、最终链接不同 0、ASan/UBSan 报错 0；
  1  产物不同，或 ASan/UBSan 报错；
  2  没跑成 / 口径不全：参数缺失、ASan 二进制没传（这一段没实跑，不得记 0）、任一层接受数不足登记
     （基线坏了或语料缺了——「接受 0、不同 0」不是绿；链接层空转也不是绿）、运行库单元缺失、编译超时、内部异常。
"""
import glob
import hashlib
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import _bootstrap  # noqa: E402
from _build_cache import HOSTCC  # noqa: E402

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

OUT = _bootstrap.scratch("diffid")               # 进程专属目录：并发的两次 diffid 不互覆 b/n/a.trvo
os.makedirs(OUT, exist_ok=True)                  # scratch() 只建父目录；产物写不出 = 基线「全拒」的假红（2026-12-13 实测）
CACHE = os.path.join(ROOT, "tmp", "build_cache")
BASE_COMMIT = "37bc0c9"                 # 现行基线（基线史见模块说明）；2027-01-02 因 P1-5a strtol + 长期未前移从 72c1bc1 重锚到 37bc0c9；2026-12-24 因 W4.1d A-2 enum-VLA 前移（92937f5 → 72c1bc1）
RUNTIME_UNITS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
                 ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
SAN_MARK = re.compile(r"AddressSanitizer|UndefinedBehaviorSanitizer|LeakSanitizer|runtime error:")


def sha(p):
    return hashlib.sha256(open(p, "rb").read()).hexdigest()[:16]


def git(*args):
    return subprocess.run(["git"] + list(args), cwd=ROOT, capture_output=True, check=True).stdout


def base_files(commit):
    """基线提交上 cc/cc.c 的 unity 闭包：引号 include 递归 + 仓库自带标准头的尖括号 include（cpp/c/port_host 下有同名文件的），
    逐个从提交里读。不再手写清单：2026-12-18 重指到 494443b 时清单就与提交对不上过，只因缓存里有旧二进制才一直绿；
    2026-12-21 前移到 92937f5 时缓存未命中，手写清单里没有后来并进 unity 的 hir.c / hir.h / declit.c / wide.h，重建当场失败。"""
    files, todo = [], ["cc/cc.c"]
    while todo:
        f = todo.pop(0)
        if f in files:
            continue
        r = subprocess.run(["git", "show", "%s:%s" % (commit, f)], cwd=ROOT, capture_output=True)
        if r.returncode:
            if f == "cc/cc.c":
                sys.exit("diffid: 基线提交 %s 里没有 %s" % (commit[:7], f))
            continue                               # 条件编译分支里不存在的 include
        files.append(f)
        text = r.stdout.decode("utf-8", "replace")
        d = os.path.dirname(f)
        incs = re.findall(r'^[ \t]*#[ \t]*include[ \t]*"([^"\n]+)"', text, re.M)
        todo += [os.path.normpath(os.path.join(d, inc)).replace(os.sep, "/") for inc in incs]
        # 尖括号 include 按仓库根下的 cpp/c/port_host 找（宿主列的入口；转发头再经引号 include 到实现）
        todo += ["cpp/c/port_host/" + a for a in re.findall(r'^[ \t]*#[ \t]*include[ \t]*<([^>\n]+)>', text, re.M)]
    return files


def build_base():
    """从 BASE_COMMIT 的源码重建基线宿主编译器；内容寻址（完整提交号 + gcc 版本），已存在直接返回。"""
    commit = git("rev-parse", BASE_COMMIT + "^{commit}").decode().strip()
    ccver = subprocess.run([HOSTCC, "--version"], capture_output=True, text=True).stdout.split("\n")[0]
    key = hashlib.sha256((commit + "\0" + HOSTCC + "\0" + ccver).encode()).hexdigest()[:16]
    exe = os.path.join(CACHE, "diffid-base-%s-%s" % (commit[:7], key))
    if os.path.exists(exe):
        return exe
    src = os.path.join(CACHE, "diffid-base-src-" + commit[:7])
    files = base_files(commit)
    for f in files:
        data = git("show", "%s:%s" % (commit, f))
        os.makedirs(os.path.dirname(os.path.join(src, f)), exist_ok=True)
        with open(os.path.join(src, f), "wb") as fp:
            fp.write(data)
    os.makedirs(CACHE, exist_ok=True)
    tmp = exe + ".tmp.%d" % os.getpid()
    r = subprocess.run([HOSTCC, "-std=gnu11", "-O2", "-I", os.path.join(src, "cpp/c/port_host"),
                        "-I", os.path.join(src, "cc"),
                        "-o", tmp, os.path.join(src, "cc/cc.c")], capture_output=True, text=True, timeout=600)
    if r.returncode:
        sys.exit("diffid: 基线源码 %s 编译失败：%s" % (commit[:7], r.stderr.strip()[-300:]))
    os.replace(tmp, exe)
    print("基线：从 %s 重建（%s）" % (commit[:7], sha(exe)))
    return exe


def runtime_units(cc):
    """链接层的运行库单元参数表：TRV_DIFFID_LIBS 指定目录就用现成的，否则候选编译器现编。"""
    libd = os.environ.get("TRV_DIFFID_LIBS")
    if libd:
        pre = [os.path.join(libd, name + ".trvo") for name, _, _ in RUNTIME_UNITS]
        if not all(os.path.exists(p) for p in pre):
            raise RuntimeError("TRV_DIFFID_LIBS=%s 下缺运行库单元（要 libc/musl/rt 三个 .trvo）" % libd)
        return sum([["-l", p] for p in pre], [])
    out = []
    for name, path, extra in RUNTIME_UNITS:
        dst = os.path.join(OUT, "unit_" + name + ".trvo")
        if os.path.exists(dst):
            os.remove(dst)
        r = run(cc, os.path.join(ROOT, path), dst, extra)
        if r.returncode or not os.path.exists(dst):
            raise RuntimeError("运行库单元 %s 候选编译器编不了：%s" % (name, (r.stderr or "").strip()[-200:]))
        out += ["-l", dst]
    return out


def run(cc, src, out, extra):
    if os.path.exists(out):
        os.remove(out)
    return subprocess.run([cc, src, out] + extra, cwd=ROOT, capture_output=True, text=True, timeout=600)


def same(a, b):
    return os.path.exists(a) and os.path.exists(b) and open(a, "rb").read() == open(b, "rb").read()


def run_wave(calls, workers):
    with ThreadPoolExecutor(max_workers=max(1, min(workers, len(calls)))) as ex:
        return list(ex.map(lambda c: run(*c), calls))


def run_input(idx, name, src, extra, base, new, asan, libs, inner):
    """单个输入：对象层 base/new/asan + base 链接并发，随后 new/asan 链接并发；按输入隔离输出。"""
    d = os.path.join(OUT, "in_%03d" % idx)
    os.makedirs(d, exist_ok=True)
    ob, on, oa = (os.path.join(d, x + ".trvo") for x in "bna")
    eb, en, ea = (os.path.join(d, x + ".trv") for x in "bna")
    res = dict(name=name, rej_obj=False, acc=0, obj_same=0, obj_diff=0,
               rej_link=False, link_acc=0, link_same=0, link_diff=0,
               asan_bad=0, msgs=[])
    rb, rn, ra, rb_link = run_wave([
        (base, src, ob, extra),
        (new, src, on, extra),
        (asan, src, oa, extra),
        (base, src, eb, extra + libs),
    ], inner)
    if rb.returncode != 0:
        res["rej_obj"] = True
        return res
    res["acc"] = 1
    if rn.returncode != 0 or not same(ob, on):
        res["obj_diff"] = 1
        res["msgs"].append("**DIFF 目标文件不同 %s %s" % (name, sha(on) if os.path.exists(on) else rn.stderr.strip()[-120:]))
    else:
        res["obj_same"] = 1
    if ra.returncode != 0 or SAN_MARK.search(ra.stderr):
        res["asan_bad"] += 1
        res["msgs"].append("**ASAN %s rc=%d %s" % (name, ra.returncode, ra.stderr.strip().split("\n")[-1][:160]))
    if rb_link.returncode != 0:
        res["rej_link"] = True
        return res
    res["link_acc"] = 1
    rn_link, ra_link = run_wave([
        (new, src, en, extra + libs),
        (asan, src, ea, extra + libs),
    ], inner)
    if rn_link.returncode != 0 or not same(eb, en):
        res["link_diff"] = 1
        res["msgs"].append("**DIFF 可执行产物不同 %s %s" % (name, sha(en) if os.path.exists(en) else rn_link.stderr.strip()[-120:]))
    else:
        res["link_same"] = 1
        if name == "self":
            res["msgs"].append("自编译输入（最终链接）：%d B sha256 %s…（基线 = 候选）"
                               % (os.path.getsize(eb), hashlib.sha256(open(eb, "rb").read()).hexdigest()[:16]))
    if ra_link.returncode != 0 or SAN_MARK.search(ra_link.stderr):
        res["asan_bad"] += 1
        res["msgs"].append("**ASAN(link) %s rc=%d %s" % (name, ra_link.returncode, ra_link.stderr.strip().split("\n")[-1][:160]))
    return res


def main():
    base_opt = None
    jobs = None
    expect, expect_link = 41, 4                 # G3 T1.3 重冻：输入 42 例（self + 5 语料 + 36 非 legacy cpp/c），基线接受 41（拒 declit_whitebox.c）；原登记 52→41（legacy 12 文件移出，预期 T1.4 删除后仍成立）
    #                                           # 历史：2026-12-13 基线 4347419 实测 48：self + 4 个语料 + 43 个 cpp/c；
    #                                           # 2026-12-18 X1-T0b-1 抬到 51：cpp/c 新增 cpp_ir_expr.c / cpp_ir_stmt.c，且三个
    #                                           # cpp_ir_*.c 改用现行基线编得了的写法——输入集变了，下限跟着走，不给静默缩水留余量；
    #                                           # 2026-12-18 X1-T0b-2 抬到 52：cpp/c 新增 cpp_ir_gate.c，同口径）
    #                                           # 链接层 self + 3 个能链运行库单元的语料。数字与 docs/hard-gates.md G-DIFFID 同步
    rest = []
    i = 0
    while i < len(sys.argv):
        a = sys.argv[i]
        if a == "--base":
            base_opt, i = sys.argv[i + 1], i + 2
            continue
        if a == "--expect":
            expect, i = int(sys.argv[i + 1]), i + 2
            continue
        if a == "--expect-link":
            expect_link, i = int(sys.argv[i + 1]), i + 2
            continue
        if a == "--jobs":
            try:
                jobs = int(sys.argv[i + 1])
            except (IndexError, ValueError):
                print("差分恒等：没跑成——--jobs 需要 1..32 的整数", file=sys.stderr)
                return 2
            i += 2
            continue
        if i:
            rest.append(a)
        i += 1
    if jobs is None:
        try:
            jobs = int(os.environ.get("TRV_DIFFID_JOBS", "8"))
        except ValueError:
            print("差分恒等：没跑成——TRV_DIFFID_JOBS 不是整数", file=sys.stderr)
            return 2
    if jobs < 1 or jobs > 32:
        print("差分恒等：没跑成——--jobs 必须在 1..32（当前 %d）" % jobs, file=sys.stderr)
        return 2
    if len(rest) < 2:
        print("差分恒等：没跑成——用法 diffid.py <候选宿主二进制> <候选 ASan/UBSan 二进制> [--base B] [--expect N] "
              "[--expect-link N] [--jobs N]；ASan/UBSan 二进制必传，不传这一段就没实跑，不得记 0", file=sys.stderr)
        return 2
    new, asan, base = rest[0], rest[1], (base_opt or build_base())
    for p in (base, new, asan):
        if not os.path.exists(p):
            print("差分恒等：没跑成——二进制不存在：%s" % p, file=sys.stderr)
            return 2
    self_src = os.environ.get("TRV_DIFFID_SELF") or os.path.join(ROOT, "cc", "cc.c")
    inputs = [("self", self_src, ["-I", "cpp/c/port", "-I", "cc"])]
    for pat in ("tests/corpus/*.c", "cpp/c/*.c"):
        for f in sorted(glob.glob(os.path.join(ROOT, pat))):
            # tests/corpus 的白盒语料 `#include "arena.c"` 这类要仓库根与 cc/ 在搜索路径上
            extra = ["-I", "cpp/c/port"] + (["-I", ".", "-I", "cc"] if "/tests/corpus/" in f else
                                            (["-I", "cpp/c", "-I", "cc"] if "/cpp/c/" in f else []))
            inputs.append((os.path.relpath(f, ROOT), f, extra))
    st = dict(acc=0, obj_same=0, obj_diff=0, link_acc=0, link_same=0, link_diff=0, asan_bad=0)
    rej_obj, rej_link = [], []
    try:
        libs = runtime_units(new)
        with ThreadPoolExecutor(max_workers=jobs) as ex:
            inner = 4 if jobs > 1 else 1
            results = list(ex.map(
                lambda item: run_input(item[0], item[1][0], item[1][1], item[1][2], base, new, asan, libs, inner),
                enumerate(inputs)))
        for res in results:
            if res["rej_obj"]:
                rej_obj.append(res["name"])
            if res["rej_link"]:
                rej_link.append(res["name"])
            st["acc"] += res["acc"]
            st["obj_same"] += res["obj_same"]
            st["obj_diff"] += res["obj_diff"]
            st["link_acc"] += res["link_acc"]
            st["link_same"] += res["link_same"]
            st["link_diff"] += res["link_diff"]
            st["asan_bad"] += res["asan_bad"]
            for m in res["msgs"]:
                print(m)
    except Exception as e:                       # 超时、运行库单元缺失、任何内部异常：没跑成
        print("差分恒等：没跑成——%s: %s" % (type(e).__name__, str(e)[:300]), file=sys.stderr)
        return 2
    summary = ("输入 %d 例；基线接受 %d（拒绝 %d）；目标文件相同 %d / 不同 %d；最终链接接受 %d，相同 %d / 不同 %d；"
               "ASan/UBSan 报错 %d" % (len(inputs), st["acc"], len(rej_obj), st["obj_same"], st["obj_diff"],
                                    st["link_acc"], st["link_same"], st["link_diff"], st["asan_bad"]))
    print("基线拒绝（目标文件层）：%s" % (" ".join(rej_obj) or "无"))
    print("基线拒绝（最终链接层）：%d 例%s" % (len(rej_link), "（含 self）" if "self" in rej_link else ""))
    if st["acc"] < expect or st["link_acc"] < expect_link:
        why = []
        if st["acc"] < expect:
            why.append("目标文件层基线只接受 %d 例，少于登记的 %d（基线二进制坏了，或语料缺了；「接受 0、不同 0」不是绿）"
                       % (st["acc"], expect))
        if st["link_acc"] < expect_link:
            why.append("最终链接层基线只接受 %d 例，少于登记的 %d（链接层空转不是绿：基线编不了现行源码时先按模块说明前移基线）"
                       % (st["link_acc"], expect_link))
        print("差分恒等：没跑成——" + "；".join(why) + "。" + summary)
        return 2
    if st["obj_diff"] or st["link_diff"] or st["asan_bad"]:
        print("差分恒等：不成立。" + summary)
        return 1
    print("差分恒等：成立。" + summary)
    return 0


if __name__ == "__main__":
    sys.exit(main())
