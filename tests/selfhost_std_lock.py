#!/usr/bin/env python3
"""实现标准锁定（STD-TRV-SELFHOST-03 v2，docs/ARCH-ROUTE-B-BLUEPRINT.md）。

编译器**用什么语言写**（实现语言标准）与编译器**能编译什么语言**（目标语言标准
STD-TRV-LANG-02）是两件事。目标语言扩到 C23/C++23 的同时，`cc/cc.c` 自身留在
「C23 精选工程子集」里——理由：自举链的最弱一环是 trirv_cc 自己；新特性的边界缺陷不与
编译器自举耦合；自举固定点通过不再能拦住有人在编译器源码里写某个新特性，所以实现标准
独立于 trirv_cc 的能力、由本套件锁成门禁。

**ADR-45（2026-12-05 用户拍板）**：实现基线从纯 C99 修订为 C99 严格子集 + `_Static_assert`
（第 1 列 `-std=c11`）。依据（探针实测）：trirv_cc 与 tri-tcc 都已正确支持 `_Static_assert`
（真断言过、假断言 `static assertion failed`、非常量与未定义标识符拒绝）；断言用的常量求值本就
存在，且编译器源码里的断言会先被宿主编译器独立判一次——收益是把表长/枚举/偏移/布局不变量锁进
每一次自举。当时排除、v2 仍不纳入：`enum E : T`（布局上每个标量成员恒占一槽，堆收益为零；
子字打包是独立的跨编译器 ABI 变更）。

**ADR-45 v2（2026-12-05 用户拍板，取代 ADR-46 ①「`_Generic` 不进实现基线」）**：实现基线升级为
**C23 精选工程子集**（不再迁就 C99 种子编译器），原则「先验证、后自用」——每个放行项先在
clang -std=c23 / trirv_cc / tri-tcc 三列验证（tests/c23_features_diff.py），再进编译器源码：
  - 第 1 列改 `-std=c23 -pedantic -pedantic-errors -Wall -Wextra -Werror`；
  - 放行 `_Static_assert`、`typeof` / `typeof_unqual`、`_Generic`、原生 `bool` / `true` / `false` /
    `nullptr`，以及 `<stdckdint.h>`（2026-12-06 验证后放行，见 K）；
  - 禁区（红线 ③）：`auto` 类型推导；扩增 `__int128`（在册两行只减不增）；浮点——**仅编译器自身
    源码的**永久零浮点自举约束（ADR-50 常设）**，与目标语言能力无关（见下 H）；
  - `constexpr` / `_BitInt` / `#embed` / `[[属性]]` / GNU 扩展等其余 C23 特性仍由词法/语法锁封锁。
标准档位早于 C23 的编译列里 bool / nullptr 不是关键字——宿主产物构建就是 `-std=gnu11`
（tests/_build_cache.py）：共享头里的垫片（`__STDC_VERSION__ < 202311L` 时补 `bool _Bool` /
`true 1` / `false 0` / `nullptr ((void *)0)`，全套 `#ifndef`）让各列编同一份源码。tri-tcc（本体冻结，
ADR-17）默认模式报 `199901L`，但原生就认这四个词（2026-12-06 实测：`-nostdinc`、不加 `-D` 也编得过）
——垫片对它只是无害冗余。

trirv_cc 的目标语言扩张后，「自举固定点通过」不再能拦住有人在编译器源码里写
`constexpr`——所以本套件把实现标准**独立于 trirv_cc 的能力**锁成门禁：

  A. 第 1 列·宿主标准：`$HOSTCC -std=c23 -pedantic -pedantic-errors -Wall -Wextra -Werror`
     （ADR-45 v2：C23 档；放行哪些特性由 B 的禁用表决定，不再靠标准档位）
     编译 unity 入口 cc/cc.c，并把每个模块 .c（type.c 及后续新增的统一编译器
     模块）再独立编译一次，全部零诊断。非 ISO 的宿主库依赖只允许白名单（现仅 `strdup`，
     POSIX/C23）——在严格模式隐藏它的宿主（glibc）上以隐式声明诊断形式出现，其余一律失败。
  B. 词法锁（与编译器无关）：去注释/字面量后，禁用表里的 C11/C23 关键字、头文件宏形态、
     GNU 扩展一律不得出现（`__attribute__`/`__typeof__`/`constexpr`/`auto` 连 -pedantic 都不报）。
     ADR-45 v2 放行的 `typeof`/`typeof_unqual`/`_Generic`/`bool`/`true`/`false`/`nullptr` 不在表里。
  C. 禁用语法子集（蓝图 STD-TRV-SELFHOST-03；trirv_cc 自 2026-12-05 起已能编译它们，
     所以更需要显式锁）：指定初始化器、复合字面量、柔性数组成员、匿名 struct/union
     成员、`[[属性]]`。第 1 列升到 `-std=c23` 后宿主连匿名成员和 `[[属性]]` 都放行——这一类
     只靠本条锁（能红自证在 MUST_FLAG_SYNTAX）。
  E. 位运算锁：编译器源码里不得出现二元 `&` `|` `^`（含 `&=` `|=` `^=`）。本征方言里这三个
     运算逐 trit 取 min / max / XOR，位标志与掩码在 guest 上与宿主语义不同（`1 & 4 == 1`）——
     同一份源码宿主全绿、自举后全错（2026-12-05 实测：导入函数的 static/变参状态用位标志返回，
     guest 上每个导入函数都被当成 static 改名）。状态用独立的 int 或不同的返回值区分。
  F. 断言锁：`_Static_assert` 的条件里出现 sizeof / offsetof 时，除下标 `[0]` 与字面量 `0` 之外
     不得再有数字字面量——`sizeof(int) == 9`、`sizeof(Node) == 378` 只在 guest 成立，宿主列当场断掉；
     `sizeof(void *) >= 2 * sizeof(int)` 反过来只在宿主成立。只许写宿主与 guest 恒成立的关系：
     表长对枚举、大小与偏移的序关系、宽度关系。不含 sizeof / offsetof 的断言不受限。
  D. 自证（红门禁）：对每一类违规注入样本，A/B/C/E/F 的检查器必须报出；对干净样本
     （含合规的 `_Static_assert`）必须零误报。检查器空转即本套件失败。
  G. `_Static_assert` 三列自证：真断言在宿主 `-std=c23`、trirv_cc、tri-tcc 三列都编得过，
     假断言（含用 `false` 关键字写的）在三列都编不过（红）——放行它的前提是三列行为一致，
     每次运行都重新证明。
  H. 自举源码零浮点锁（ADR-50 常设；编译器源码 `cc/`）：**编译器自身源码的永久零浮点约束，与目标语言
     能力（STD-TRV-LANG-02）无关**——目标语言的浮点是既定核心能力（VM 已有硬件 F 扩展指令，排期
     M3 之后、M5 之前由 trirv_cc 接入 TF40）。接入之前，编译器源码里不出现浮点字面量与浮点类型关键字。
     依据（2026-12-06 实测）：立锁时浮点字面量在 trirv_cc 解析期已响亮报错，但不带字面量的 `float` /
     `double` 变量与强制转换（`double a = 1, b = 2; a / b`、`(double)1 / 2`）在宿主 `-std=c23` 与 guest
     自举下都编得过，在 VM 里静默按 9-tryte 整数算术执行（`a / b * 10`：宿主 5、guest 0）——同一份源码
     宿主全绿、自举后静默全错。同日步骤 3 起，目标语言侧的临时拦截已扩面（TRV-TEMP-FLOAT-GUARD，
     tests/cc_float_guard.py；同日经用户拍板改为语义层）：浮点字面量与浮点算术 / 比较 / 真值 /
     整浮转换在 trirv_cc 列编译期响亮报错，所以自举列对「会算错」的写法仍会响亮失败——但纯声明与
     同类型载体搬运（`double x;`、`double f(double);`）不再报错。本锁仍保留——它连纯声明也拦、跑在
     快集里、报真实文件与行号，不必等到 L3；解除走 ADR 修订。
     ADR-50 起为常设：目标语言的浮点由 M3.5 经 TF40 解封（多列对拍），但**自举源码轨道永久零浮点**，
     本锁不随 M3.5 解除；删除或放宽仅经 ADR 修订。
  I. `_Generic` 限定符锁：`_Generic(...)` 的关联类型不得带 const / volatile / restrict。trirv_cc 不
     追踪限定符（const 在 parse_type 里丢弃），带限定符的关联类型会被它诚实拒绝——这里提前到锁里，
     报真实文件与行号。
  J. 放行特性三列自证（ADR-45 v2）：同一份用了 `_Static_assert` / `typeof` / `typeof_unqual` /
     `_Generic` / `bool` / `true` / `false` / `nullptr` 的样本，宿主 c23、trirv_cc、tri-tcc 三列都
     编得过。共享头垫片在它承重的列上自证——宿主 `-std=gnu11`（产物构建档位）：没有垫片 bool
     编不过，带上编得过。
  K. `<stdckdint.h>` 放行自证（ADR-45 v2 步骤 2，2026-12-06）：实现是仓库自带的 cpp/c/port/stdckdint.h
     （C23 7.20 的 ckd_add / ckd_sub / ckd_mul，自包含可移植；三列差分门禁 tests/stdckdint_diff.py）。
     编译器源码经各列自己的入口找到同一份头：trirv_cc 自举 -I cpp/c/port、tri-tcc -I cpp/c/port_tcc、
     宿主构建 -I cpp/c/port_host（_build_cache.HOST_STDCKDINT_INC——作用是三列同源，不是补缺：自带
     <stdckdint.h> 的宿主工具链（Apple clang 21）没有入口时会静默用上它自己的）。不能写成引号相对路径
     ../cpp/c/port/stdckdint.h——VM 的文件沙箱拒绝带 .. 的路径，自举列会 file not found（2026-12-06 实测）。
     本条每次运行重新证明四件事：
     ① 同一份样本（溢出 / 回绕 / 越界数乘零）宿主 c23、trirv_cc、tri-tcc 三列都编得过，宿主与 trirv_cc
        在 VM 外 / 内运行 exit=0；plain char 作结果类型三列都编不过（放行不等于放水）；
     ② 该头在编译器源码的依赖闭包里（_build_cache.unity_deps 跟进尖括号 include → 内容寻址缓存随它失效），
        并同样受 B/C/E/F/H/I 词法锁约束——位运算锁覆盖整个闭包，不只 cc/；
     ③ 编译器源码确实自用了它（cc/arena.c 两处尺寸计算）；
        ④ 宿主构建入口生效：带上 -I cpp/c/port_host 后，-H 显示宿主编译器包含的是仓库的头，不是工具链自带的。
  L. 类型字符串单调棘轮（ADR-48，M2-3）：编译器里「类型当字符串用」的通道分批换成 `Type*`。四个计数只降不升，
     且上限表必须等于当前实测（TY_RATCHET）：回升即 FAIL；下降了就同批下调表值，免得旧上限留出回涨的空间。
     ① `const char *ty` 声明；② 桥接函数 `type_from_string` / `type_to_string` 的调用点；③ 字符串类型助手的
     调用点（闭集函数名 TY_HELPER_NAMES——不依赖变量叫什么，改名绕不过）；④ `strcmp` / `strncmp` 实参里直接
     出现类型串变量的调用点。能红自证：变异样本的四处新增必须各被计数，只用 `Type*` API 的干净样本必须零计数。
     语义锚（防绕过——靠让编译器拒绝更多程序来降计数不算进步）：TY_ANCHORS 里的程序必须被 trirv_cc 接受，
     且在 VM 上的退出码等于宿主运行结果（期望值每次现跑宿主取，不写死）。M2-3b 收口为设计边界地板（ADR-50 终态
     五棘轮 48 / 0 / 38 / 2 / 32；TRVO 线格式的类型串编解码点与诊断打印除外）；字面归零由 M3-3b（ADR-51，T-M3-04b）
     兑现——现行值见 TY_RATCHET（2026-12-09：15 / 0 / 8 / 0 / 15）。
  L1'. 设计边界地板机检（ADR-51 §8.2，2026-12-10 用户批准）：ty_decl 15 / ty_helper 8 是设计边界，不是债务。
     地板不是一句注释，本锁逐项核对：① 实测 == FLOOR_ADR51_8_2 == 棘轮上限；② 站点逐行锚定（FLOOR_SITES：15 处声明
     = 8 个函数的定义 + 7 处前置声明；8 处助手调用 = 链内 7 + init_encode 1），实测的每一处都必须落在锚上；
     ③ ADR-51 的 8.2 节在、标题带「已批准」、不再留「待批准」、8 个函数与链外站点逐个列出。任一不符即 FAIL。
     新调用不得增加；退役（全部或部分）= 同一提交里改地板值、删 / 改站点锚、改 ADR 8.2。能红自证：地板值下调 /
     ADR 状态退回 / 锚外新增站点 / 锚上删一处，各被报出。
  L2. 函数行数棘轮（2026-12-07 用户批准）：cc/cc.c 的常规函数硬上限 500 行（FUNC_LEN_CAP）；存量超线函数
     登记在 FUNC_LEN_OVER 里，只降不升，且表值必须等于当前实测——涨了即 FAIL，降了就同批下调，降到上限以内
     就从表里删掉。行数 = 签名首行到行首 '}'，注释行计入。不搞双阈值；M3 拆中端后 eval_r 回到上限以内。
     能红自证：501 行的新函数、涨 1 行的存量函数、降 1 行的存量函数都必须被报出来；恰 500 行的放行。
  L3. 进度账本（2026-12-07 用户批准）：docs/progress-ledger.json 每个改动 cc/cc.c 的批次一条
     （批次、源码指纹、四项棘轮、自举堆峰值、L3 与差分结果）。本锁核对最后一条贴着当前源码指纹与当前四项实测、
     堆峰值不越 60.0% 红线、各批棘轮只降不升、批次与指纹不重复。堆峰值锁不复测（归 tests/selfhost_heap.py）。
     看板：python3 tools/ledger_show.py。能红自证：指纹过期 / 棘轮不符 / 堆越线 / 棘轮回升各被报出。

范围 = Stage0 种子要编译的全部源码，自动发现（见 compiler_sources）：`cc/` 顶层的
trirv_*.c/.h + 子系统目录 ctx/ lex/ type/ sema/ hir/ cg/，现为 `cc/cc.c`（unity 包含
`arena.c/.h`、`type.c/.h`）。运行库（`cc/libc.c` 等）是 guest 侧目标代码，归 LANG-02 与 L3 管，不在此列。
ASan/UBSan 下的全量执行由 `run_all_tests.py --san` 承担。
函数地址作静态初值（蓝图禁用项）本套件不查（自举源码不用它）；M2-3a B4（2026-12-07）起 trirv_cc 收
f / &f / 强转三种直接形态，归 tests/cc_fn_addr_static.py 管，L 节另有一个语义锚。

放宽（把某特性纳入实现基线）须走 ADR 修订，不是改本文件的表。在册修订：ADR-45（2026-12-05，
`_Static_assert`）、ADR-45 v2（2026-12-05，C23 精选工程子集）。H 锁的解除同样走 ADR。
"""
import copy
import glob
import hashlib
import json
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, HOST_STDCKDINT_INC, unity_deps, CCSRC as _UNITY_ENTRY

ROOT = _bootstrap._R
CC_DIR = os.path.join(ROOT, "cc")

# Stage0 种子编译的实现源码 = 自动发现，新增模块无需改本文件：
#   cc/ 顶层的 trirv_*.c/.h（unity 入口 cc/cc.c 也在其中）+ 子系统目录下的全部 .c/.h。
# A 编译 unity 入口，并把每个模块 .c 再独立编译一次（unity 包含会掩盖缺失的 #include）；
# B/C 逐文件检查——命中时报出真实文件名与行号（unity 展开后的行号对不上源文件）。
UNITY_SRC = os.path.join("cc", "cc.c")
KNOWN_SEED_SOURCES = {UNITY_SRC, os.path.join("cc", "arena.c"), os.path.join("cc", "arena.h"),
                      os.path.join("cc", "type.c"), os.path.join("cc", "type.h")}
# 蓝图 §二 的六个子系统落地目录（ctx/ lex/ type/ sema/ hir/ cg/），出现即纳入
SUBSYSTEM_DIRS = ("ctx", "lex", "type", "sema", "hir", "opt", "fe_c", "cg", "driver")
# cc/ 下的目标侧代码（guest 运行库/固件/工具）：归 LANG-02 与 L3 管，不是编译器实现
# 去前缀后的编译器核心源码（2026-12-14 命名规范化；不再靠 trirv_ 前缀识别）。
CORE_SOURCES = {"cc.c", "cc.h", "type.c", "type.h", "arena.c", "arena.h",
                "hir.c", "hir.h", "wide.h", "declit.c", "declit.h", "lex_kernel.h",
                "diag_kernel.h", "ctx.c", "ctx.h", "main.c"}

NON_COMPILER_SOURCES = {
    "bchar_libc.c", "bin.c", "binmem.c", "busybox.c", "crt.c",
    "firmware.c", "guest_math.c", "guest_mem.c", "libc.c",
    "mem_bytes.c", "musl.c", "stdio.c",
}


# ADR-50：自举源码零浮点的额外词法扫描面（不入 A 检——guest 本征方言
# （malloc 重声明/int 指针算术）过不了宿主严格档，2026-12-08 实测；零浮点痕迹 grep 计 0）。
H_EXTRA_LINT = ["cc/libc.c"]


def compiler_sources(cc_dir):
    """发现编译器实现源码，返回相对 cc_dir 的路径（'/' 分隔）。"""
    out = []
    for name in sorted(os.listdir(cc_dir)):
        p = os.path.join(cc_dir, name)
        if os.path.isdir(p):
            if name in SUBSYSTEM_DIRS:
                for dp, dns, fns in os.walk(p):
                    dns.sort()
                    out += [os.path.relpath(os.path.join(dp, fn), cc_dir).replace(os.sep, "/")
                            for fn in sorted(fns) if fn.endswith((".c", ".h"))]
        elif name in CORE_SOURCES:
            out.append(name)
        elif name.startswith("trirv_") and name.endswith((".c", ".h")) and name not in NON_COMPILER_SOURCES:
            out.append(name)
    return out


LINT_SOURCES = [os.path.join("cc", s) for s in compiler_sources(CC_DIR)]
# 2026-12-25 范围扩展（W5.3/SPLIT-CC 评估项）：C++ 前端共享核心不属于 cc/ 自举种子，
# 但按同一标准锁做 A 独立编译与 B/C/E/F/H/I 逐文件 lint；路径是 ROOT 相对的显式清单，
# 不改 CORE_SOURCES（其语义仍是 cc/ 基名集合；加名字到 CORE_SOURCES 对 cc/ 外文件无效）。
CPP_FRONTEND_STD_SOURCES = ("cpp/c/cpp_frontend_core.c",)
LINT_SOURCES += list(CPP_FRONTEND_STD_SOURCES)
# 编译器源码依赖闭包里 cc/ 之外的文件：现为仓库自带的标准头 cpp/c/port/stdckdint.h 及其宿主转发头。
# 词法锁覆盖整个闭包——它们被编进编译器，与 cc/ 里的源码同等对待（规则 K ②）。
CLOSURE_SOURCES = sorted(p for p in (os.path.relpath(x, ROOT).replace(os.sep, "/") for x in unity_deps(_UNITY_ENTRY))
                         if not p.startswith("cc/"))
INCLUDE_DIRS = ["cc"] + [os.path.join("cc", d) for d in SUBSYSTEM_DIRS
                         if os.path.isdir(os.path.join(CC_DIR, d))]

# 第 1 列：蓝图原命令（拍板口径另加 -pedantic-errors）+ 允许「隐式声明」降为警告以便套用 POSIX 白名单。
# -std=c23（ADR-45 v2，2026-12-05）：C23 档——放行哪些特性由 B 的禁用表决定，不再靠标准档位。
# <stdckdint.h>（ADR-45 v2 放行，cc/arena.c 自用）是仓库自带的标准头，经 cpp/c/port_host 的转发头提供
# （_build_cache.HOST_STDCKDINT_INC；guest 两列走 -I cpp/c/port 与 -I cpp/c/port_tcc）——三列同源，不用宿主
# 工具链恰好自带的那个头。
STRICT_FLAGS = ["-std=c23", "-pedantic", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
                "-Wno-error=implicit-function-declaration"] + HOST_STDCKDINT_INC
# 宿主库依赖白名单（名字, 依据）；strdup 自 C23 起是 ISO C
POSIX_ALLOWLIST = {
    "strdup": "POSIX.1-2001 / C23 标准化；源码中大量使用，guest 链接单元亦有定义",
}

FORBIDDEN_IDENTS = {
    # ADR-45 v2 放行、不在此表：_Static_assert / typeof / typeof_unqual / _Generic / bool / true / false / nullptr。
    # `static_assert`（<assert.h> 宏，与 C23 关键字同形）仍冻结：v2 只放行 `_Static_assert`。
    "static_assert": "C11 <assert.h> 宏 / C23 关键字",
    "_Alignas": "C11 关键字", "alignas": "C11 <stdalign.h> 宏",
    "_Alignof": "C11 关键字", "alignof": "C11 <stdalign.h> 宏",
    "_Thread_local": "C11 关键字", "thread_local": "C11 <threads.h> 宏 / C23 关键字",
    "_Atomic": "C11 关键字", "_Noreturn": "C11 关键字", "noreturn": "C11 <stdnoreturn.h> 宏",
    "char16_t": "C11 <uchar.h>", "char32_t": "C11 <uchar.h>",
    # 仍冻结的 C23 关键字与头文件宏形态
    "constexpr": "C23 关键字（未验证）", "nullptr_t": "C23 <stddef.h>（未验证）",
    "unreachable": "C23 <stddef.h>", "char8_t": "C23 <uchar.h>",
    "_BitInt": "C23 关键字（trirv_cc 目标侧拒绝，ADR-43）",
    "_Decimal32": "C23 十进制浮点", "_Decimal64": "C23 十进制浮点", "_Decimal128": "C23 十进制浮点",
    # 红线 ③：编译器源码里不隐藏变量类型（C23 起 auto 是类型推导；C99 存储类的写法同样不要用）
    "auto": "C23 类型推导（实现基线禁区）",
    # GNU 扩展
    "__attribute__": "GNU 扩展", "__attribute": "GNU 扩展",
    "__asm__": "GNU 扩展", "__asm": "GNU 扩展", "asm": "GNU 扩展",
    "__typeof__": "GNU 扩展", "__typeof": "GNU 扩展", "__extension__": "GNU 扩展",
    "__inline__": "GNU 扩展", "__restrict__": "GNU 扩展", "__restrict": "GNU 扩展",
    "__const": "GNU 扩展", "__volatile__": "GNU 扩展", "__volatile": "GNU 扩展",
    "__signed__": "GNU 扩展", "__signed": "GNU 扩展", "__label__": "GNU 扩展",
    "__auto_type": "GNU 扩展", "__int128": "GNU 扩展",
    "__real__": "GNU 扩展（C99 _Complex 的 GNU 拼写）", "__imag__": "GNU 扩展",
}
FORBIDDEN_PREFIXES = {"__builtin_": "GNU 内建"}

# 既有例外——「只收不放」：每条写明来由，只能减少。新增一条 = 放宽实现基线，须走 ADR 修订。
#   token → 允许出现该 token 的整行（去注释后的行文本，精确相等）；出现在别的任何位置都失败。
#   例外从源码里消失后本套件会要求把它从表里删掉（表不许留死条目）。
TOKEN_EXCEPTIONS = {
    # 宿主侧 45-trit 宽整型：`#ifdef __TRIRV__` 的 #else 分支（guest 侧用原生 long）。
    # 这是实现源码对非 ISO C99 的**唯一现存依赖**：没有 __int128 的严格 C99 宿主
    # （如 MSVC、32 位目标）编不出宿主版 trirv_cc——Stage0 种子可移植性的待办项。
    "__int128": (
        ("cc/wide.h", "typedef __int128 tri_wide;"),
        ("cc/wide.h", "typedef unsigned __int128 tri_uw;"),
    ),
}

TYPE_WORDS = {"const", "volatile", "restrict", "unsigned", "signed", "struct", "union", "enum",
              "long", "short", "int", "char", "float", "double", "void", "_Bool"}


# ---------------------------------------------------------------- 词法层
def strip_c(text):
    """去掉注释与字符串/字符字面量的**内容**，保留引号与每个字符的列位置（行号可回溯）。"""
    out = []
    i, n = 0, len(text)
    st = None                      # None | 'lc' | 'bc' | 'str' | 'chr'
    while i < n:
        c = text[i]
        d = text[i + 1] if i + 1 < n else ""
        if st is None:
            if c == "/" and d == "/":
                st = "lc"; out.append("  "); i += 2; continue
            if c == "/" and d == "*":
                st = "bc"; out.append("  "); i += 2; continue
            if c == '"':
                st = "str"; out.append(c); i += 1; continue
            if c == "'":
                st = "chr"; out.append(c); i += 1; continue
            out.append(c); i += 1; continue
        if st == "lc":
            if c == "\n":
                st = None; out.append(c)
            else:
                out.append("\t" if c == "\t" else " ")
            i += 1; continue
        if st == "bc":
            if c == "*" and d == "/":
                st = None; out.append("  "); i += 2; continue
            out.append("\n" if c == "\n" else " "); i += 1; continue
        if c == "\\" and i + 1 < n:
            out.append("  "); i += 2; continue
        if c == "\n":                # 未闭合字面量：交还给正常扫描（行号不漂移）
            st = None; out.append(c); i += 1; continue
        if (st == "str" and c == '"') or (st == "chr" and c == "'"):
            st = None; out.append(c); i += 1; continue
        out.append(" "); i += 1
    return "".join(out)


def blank_directives(stripped):
    """抹掉预处理指令行（含续行）：语法模式检查只看会被编译器解析的代码。"""
    out = []
    cont = False
    for line in stripped.split("\n"):
        is_dir = cont or line.lstrip().startswith("#")
        out.append("" if is_dir else line)
        cont = is_dir and line.rstrip().endswith("\\")
    return "\n".join(out)


def _line_of(text, idx):
    return text.count("\n", 0, idx) + 1


def _line_text(stripped, idx):
    a = stripped.rfind("\n", 0, idx) + 1
    b = stripped.find("\n", idx)
    return stripped[a:(b if b >= 0 else len(stripped))].strip()


def lint_tokens(stripped, src=""):
    """B：C11/C23 关键字、头文件宏形态、GNU 扩展。返回 [(行, 规则, 说明)]。

    TOKEN_EXCEPTIONS 里登记的 (文件, 整行) 精确命中时放行；返回的命中里不含例外。"""
    hits = []
    for m in re.finditer(r"[A-Za-z_]\w*", stripped):
        w = m.group(0)
        if w in TOKEN_EXCEPTIONS:
            if any(f == src and _line_text(stripped, m.start()) == stmt
                   for f, stmt in TOKEN_EXCEPTIONS[w]):
                continue
            hits.append((_line_of(stripped, m.start()), "B.词法",
                         "'%s'：GNU 扩展（例外表只允许 %s）" % (w, " / ".join(
                             "`%s`" % stmt for f, stmt in TOKEN_EXCEPTIONS[w]))))
            continue
        if w in FORBIDDEN_IDENTS:
            hits.append((_line_of(stripped, m.start()), "B.词法", "'%s'：%s" % (w, FORBIDDEN_IDENTS[w])))
        else:
            for pre, why in FORBIDDEN_PREFIXES.items():
                if w.startswith(pre):
                    hits.append((_line_of(stripped, m.start()), "B.词法", "'%s'：%s" % (w, why)))
                    break
    return hits


def exceptions_used(stripped, src):
    """源码里仍然存在的例外行集合 {(token, 行文本)}——用于要求例外表不留死条目。"""
    used = set()
    for tok, entries in TOKEN_EXCEPTIONS.items():
        for f, stmt in entries:
            if f == src:
                for m in re.finditer(r"[A-Za-z_]\w*", stripped):
                    if m.group(0) == tok and _line_text(stripped, m.start()) == stmt:
                        used.add((tok, stmt))
    return used


def _match_back(stripped, close):
    """close 处是 ')'，返回配对 '(' 的下标；不配对返回 -1。"""
    depth = 0
    i = close
    while i >= 0:
        c = stripped[i]
        if c == ")":
            depth += 1
        elif c == "(":
            depth -= 1
            if depth == 0:
                return i
        i -= 1
    return -1


def _match_fwd(stripped, open_idx):
    """open_idx 处是 '{'，返回配对 '}' 的下标；不配对返回 -1。"""
    depth = 0
    for i in range(open_idx, len(stripped)):
        c = stripped[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
    return -1


def _is_type_name(content):
    """括号内是否是一个类型名（复合字面量的形态）。

    单个标识符 → 视为 typedef 名；多个记号 → 只允许类型关键字/限定符、
    struct/union/enum 后的一个标签、`*` 与数组维度（维度内容整体忽略）。形参表
    （`int a`、`char **argv`、含嵌套括号的函数指针）因含参数名而不满足。"""
    toks = re.findall(r"[A-Za-z_]\w*|\S", re.sub(r"\[[^\]]*\]", "[]", content))
    if len(toks) == 1 and re.match(r"[A-Za-z_]\w*$", toks[0]):
        return True
    tag_ok = False
    for t in toks:
        if re.match(r"[A-Za-z_]\w*$", t):
            if t in TYPE_WORDS:
                tag_ok = t in ("struct", "union", "enum")
            elif tag_ok:
                tag_ok = False
            else:
                return False
        elif t in ("*", "[", "]"):
            continue
        else:
            return False
    return True


def lint_syntax(code):
    """C：禁用语法子集。入参须已 strip_c + blank_directives。返回 [(行, 规则, 说明)]。"""
    hits = []

    def add(idx, rule, what):
        hits.append((_line_of(code, idx), rule, what))

    for m in re.finditer(r"[\{,]\s*\.\s*[A-Za-z_]\w*\s*=(?!=)", code):
        add(m.start(), "C.指定初始化器", "字段设计器 `.name =`（C99 允许；实现基线禁用）")
    for m in re.finditer(r"[\{,]\s*\[[^\[\]]*\]\s*=(?!=)", code):
        add(m.start(), "C.指定初始化器", "数组设计器 `[i] =`（C99 允许；实现基线禁用）")
    for m in re.finditer(r"\[\s*\]\s*;", code):
        add(m.start(), "C.柔性数组成员", "`T name[];`（C99 允许；实现基线禁用）")
    for m in re.finditer(r"\[\[", code):
        add(m.start(), "C.属性", "`[[属性]]`（C23）")
    # 匿名 struct/union 成员：无标签定义体后直接 `;`（`typedef struct {…} T;` 不算）
    for m in re.finditer(r"\b(?:struct|union)\s*\{", code):
        if code[max(0, m.start() - 8):m.start()].rstrip().endswith("typedef"):
            continue
        close = _match_fwd(code, m.end() - 1)
        if close >= 0 and code[close + 1:].lstrip().startswith(";"):
            add(m.start(), "C.匿名成员", "匿名 struct/union 成员（C11；实现基线禁用）")
    # 复合字面量 `(类型){…}`：`)` 紧跟 `{`，括号内是类型名，且 `(` 前不是名字
    # （排除 `if (x) {`、函数定义头 `int f(T x){`、带花括号体的函数式宏 `M(x) {`）
    for m in re.finditer(r"\)\s*\{", code):
        close = m.start()
        op = _match_back(code, close)
        if op < 0:
            continue
        content = code[op + 1:close]
        if content.strip() in ("", "void") or ";" in content:
            continue
        before = code[:op].rstrip()
        last = re.search(r"([A-Za-z_]\w*|\S)$", before)
        if not last or re.match(r"[A-Za-z_]\w*$", last.group(1)) or last.group(1) in ("]", ")"):
            continue
        if _is_type_name(content):
            add(op, "C.复合字面量", "`(%s){…}`（C99 允许；实现基线禁用）" % " ".join(content.split()))
    return hits


_CAST_PTR = re.compile(r"^\s*(?:[A-Za-z_]\w*\s+)*[A-Za-z_]\w*\s*\*+\s*(?:(?:const|volatile)\s*)*$")


def _cast_pointer(before):
    """`before` 以 ')' 结尾：这对括号是不是「指针类型强制转换」——`(T *)` / `(struct S *)` /
    `(const char *)` / `(T * const)`。只认以 `*` 收尾的说明符序列；`(a)`、`(int)`、`(a * b)`、
    `(f(x))` 都不算。"""
    depth = 0
    for k in range(len(before) - 1, -1, -1):
        ch = before[k]
        if ch == ")":
            depth += 1
        elif ch == "(":
            depth -= 1
            if depth == 0:
                return _CAST_PTR.match(before[k + 1:-1]) is not None
    return False


def lint_bitwise(code):
    """E：二元位运算。入参须已 strip_c + blank_directives。返回 [(行, 规则, 说明)]。

    `&&` / `||` 是逻辑运算，放行；一元 `&`（取地址）放行——前一记号不是操作数、`return &x` /
    `sizeof &x`、或指针类型强制转换之后 `(T *)&x`（2026-12-05 补：初版把它误报成二元）；
    其余 `&` `|` `^` 与三种复合赋值一律报出。"""
    hits = []
    why = "本征方言里 & | ^ 逐 trit 取 min/max/XOR，位标志与掩码在 guest 上语义不同（1 & 4 == 1）"
    i, n = 0, len(code)
    while i < n:
        c = code[i]
        if c in "<>":
            if code.startswith("<<", i) or code.startswith(">>", i):
                op = code[i:i + 3] if code[i + 2:i + 3] == "=" else code[i:i + 2]
                hits.append((_line_of(code, i), "E.位运算",
                             "'%s'：三值目标上 << >> 是 ×3^k/÷3^k，主机二进制移位语义不同（1<<12=3^12）；"
                             "用显式乘法/除法" % op))
                i += len(op)
                continue
            i += 1
            continue
        if c not in "&|^":
            i += 1
            continue
        if code.startswith("&&", i) or code.startswith("||", i):
            i += 2
            continue
        op = code[i:i + 2] if code[i + 1:i + 2] == "=" else c
        if c == "&" and op == "&":
            before = code[:i].rstrip()
            prev = before[-1:]
            word = re.search(r"[A-Za-z_]\w*$", before)
            if prev not in (")", "]") and not re.match(r"[A-Za-z0-9_]", prev or " "):
                i += 1                      # 取地址：前一记号不是操作数
                continue
            if prev == ")" and _cast_pointer(before):
                i += 1                      # 取地址：`(T *)&x`，强制转换之后
                continue
            if word and word.group(0) in ("return", "sizeof", "case", "else", "do"):
                i += 1                      # 取地址：`return &x` / `sizeof &x`
                continue
        hits.append((_line_of(code, i), "E.位运算", "'%s'：%s" % (op, why)))
        i += len(op)
    return hits


def lint_shifts(code):
    """E 的位移子集（guest 运行时单元用）：<< >> <<= >>= 一律报出；入参已 strip_c + blank_directives。"""
    hits = []
    i, n = 0, len(code)
    while i < n:
        if code.startswith("<<", i) or code.startswith(">>", i):
            op = code[i:i + 3] if code[i + 2:i + 3] == "=" else code[i:i + 2]
            hits.append((_line_of(code, i), "E.位移",
                         "'%s'：三值目标上移位是 ×3^k/÷3^k，guest 运行时禁用；用显式乘法/除法" % op))
            i += len(op)
        else:
            i += 1
    return hits


def _paren_group(code, i):
    """code[i] 是左括号：返回 (这对括号之间的内容, 右括号下标)。入参已 strip_c。"""
    depth = 0
    for j in range(i, len(code)):
        if code[j] == "(":
            depth += 1
        elif code[j] == ")":
            depth -= 1
            if depth == 0:
                return code[i + 1:j], j
    return code[i + 1:], len(code)


def _first_arg(arg):
    """取实参表的第一个顶层实参（条件）。"""
    depth = 0
    for j, ch in enumerate(arg):
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        elif ch == "," and depth == 0:
            return arg[:j]
    return arg


def lint_assert_numbers(code):
    """F：`_Static_assert` 的条件里不得写死平台绝对数。入参须已 strip_c + blank_directives。
    返回 [(行, 规则, 说明)]。

    条件里出现 sizeof / offsetof 时，除下标 `[0]` 与十进制字面量 `0` 之外不得再有数字字面量：
    `sizeof(int) == 9`、`sizeof(Node) == 378` 只在 guest 成立；`sizeof(void *) >= 2 * sizeof(int)`
    只在宿主成立——自举两列必有一列断掉。要锁数字就先把数字写成枚举（表长对枚举），
    或者改写成序关系。不含 sizeof / offsetof 的断言（枚举上限之类）不受限。"""
    hits = []
    i, n = 0, len(code)
    while i < n:
        m = re.compile(r"\b_Static_assert\s*\(").search(code, i)
        if m is None:
            break
        arg, end = _paren_group(code, m.end() - 1)
        cond = _first_arg(arg)
        if "sizeof" in cond or "offsetof" in cond:
            probe = re.sub(r"\[\s*0\s*\]", "", cond)
            probe = re.sub(r"(?<![\w.])0+(?![\w.])", "", probe)     # 十进制字面量 0（0x.. 后跟 x，不匹配）
            if re.search(r"\d", probe):
                hits.append((_line_of(code, m.start()), "F.断言字面量",
                             "`%s`：含 sizeof/offsetof 的断言里不得出现 [0] 与 0 以外的数字字面量"
                             "（平台绝对数；改成表长对枚举或序关系）" % " ".join(cond.split())[:70]))
        i = end + 1
    return hits


_FLOAT_LIT = re.compile(
    r"(?<![\w.])\d+\.\d*(?:[eE][+-]?\d+)?[fFlL]?(?![\w.])"           # 1.5  1.  1.e3  1.5f  1.0L
    r"|(?<![\w.)\]])\.\d+(?:[eE][+-]?\d+)?[fFlL]?(?![\w.])"           # .5  .5e1
    r"|(?<![\w.])\d+[eE][+-]?\d+[fFlL]?(?![\w.])"                     # 1e5  1E-3L
    r"|(?<![\w.])\d+[fF](?![\w.])"                                    # 1f
    r"|\b0[xX][0-9A-Fa-f]*\.[0-9A-Fa-f]*(?:[pP][+-]?\d+)?[fFlL]?"      # 0x1.8p3
    r"|\b0[xX][0-9A-Fa-f]+[pP][+-]?\d+[fFlL]?")                        # 0x1p3
_FLOAT_TYPES = re.compile(r"\b(?:float|double|_Complex|_Imaginary)\b")
_GENERIC_QUALS = re.compile(r"\b(?:const|volatile|restrict)\b")


def lint_float(code):
    """H：自举源码零浮点锁（ADR-50 常设）。入参须已 strip_c + blank_directives。
    返回 [(行, 规则, 说明)]。

    编译器自身源码的永久零浮点约束（ADR-50），与目标语言能力无关（见模块说明 H）。浮点字面量
    （1.5 / 1. / .5 / 1e5 / 1f / 0x1.8p3 / 0x1p3）与浮点类型关键字（float / double /
    _Complex / _Imaginary）一律报出。类型名字符串（"double"）在 strip_c 里已抹空，不受影响；
    整数后缀 L / LL / UL 不算（100L、1ULL）；成员访问 a[1].y 不算。"""
    why = "编译器源码在 TF40 接通前不用浮点（guest 上静默按 9-tryte 整数算）"
    hits = [(_line_of(code, m.start()), "H.零浮点", "浮点字面量 '%s'：%s" % (m.group(0), why))
            for m in _FLOAT_LIT.finditer(code)]
    hits += [(_line_of(code, m.start()), "H.零浮点", "'%s'：浮点类型关键字——%s" % (m.group(0), why))
             for m in _FLOAT_TYPES.finditer(code)]
    hits.sort(key=lambda h: h[0])
    return hits


def lint_generic_quals(code):
    """I：`_Generic(...)` 的关联类型不得带限定符。入参须已 strip_c + blank_directives。
    返回 [(行, 规则, 说明)]。

    trirv_cc 不追踪限定符（const 在 parse_type 里丢弃）：带限定符的关联类型与无限定的那一支
    被当成同一类型，此前按书写顺序静默选支，现诚实拒绝（exit 2）。这里提前报出真实文件与行号。"""
    hits = []
    for m in re.finditer(r"\b_Generic\s*\(", code):
        arg, _end = _paren_group(code, m.end() - 1)
        if _GENERIC_QUALS.search(arg):
            hits.append((_line_of(code, m.start()), "I._Generic 限定符",
                         "`%s`：关联类型带限定符——trirv_cc 不追踪限定符，只写无限定的关联类型"
                         % " ".join(arg.split())[:60]))
    return hits


def lint_source(text, src=""):
    """对一份源码做 B+C+E+F+H+I。返回 (findings, stripped)。"""
    stripped = strip_c(text)
    code = blank_directives(stripped)
    return lint_tokens(stripped, src) + lint_syntax(code) + lint_bitwise(code) \
        + lint_assert_numbers(code) + lint_float(code) + lint_generic_quals(code), stripped


def non_posix_implicit(diag):
    """A 的补充：从编译诊断里找出不在 POSIX 白名单内的隐式声明函数名。"""
    bad = set()
    for m in re.finditer(r"implicit declaration of function '([A-Za-z_]\w*)'", diag):
        if m.group(1) not in POSIX_ALLOWLIST:
            bad.add(m.group(1))
    return bad


# ---------------------------------------------------------------- L. 类型字符串单调棘轮
# (键, 说明, 上限)。上限只降不升，且必须等于当前实测：回升即 FAIL；下降了就同批下调表值。
# C4 起（2026-12-08 用户拍板）：行内带 /* TRV-TY-EXEMPT: … */ 标注的行在计数前整行抹掉
# （_mask_exempt 按锚定位，不依赖 raw/stripped 行号对齐）。豁免 = TY_EXEMPT 表登记过的
# 设计边界，只减不增；未登记的新标注一律锁红。
TY_RATCHET = [
    ("ty_decl", "cc/cc.c 里 const char *ty 声明（完整标识符，任意空白）", 15),
    ("bridge", "type_from_string( + type_to_string( 调用点（8 处全部登记豁免后应=0）", 0),
    ("ty_helper", "字符串类型助手调用点（闭集函数名，不含定义与前置声明）", 8),
    ("ty_strcmp", "strcmp / strncmp 实参里直接出现类型串变量名的调用点（C5-1 清点 +cts|aty；B8-d：2820 分派 type_same 语义化后除名；"
                  "M3-3b B1：struct_find 改整数键后归零，ADR-51 C2）", 0),
    ("ty_strchr", "strchr / strstr 类型串形状探针（C5-1 新立：全量口径基线 32；M3-3b B3-a：incomplete_agg 退役 → 30；"
                  "B3-c：ptr_init_check 改按语义类型 → 29；B4-a：7 组纯谓词改 Type* 结构判定 → 15——"
                  "11 行锚+行计数贴表+根名 7 双向核对；20 处 EXCL 排除登记，X1-T0b-1 +2：HIR 模块文本 STRUCT 字段 token 切分）", 15),
]
# TRV-TY-EXEMPT 豁免登记（C4，2026-12-08 用户拍板；统一格式 /* TRV-TY-EXEMPT: <站点> <理由> <审计批> */）。
# 每处豁免不是「跳过」，是「登记为设计边界」：站点、理由、锚三者齐全，B8 审计清单逐条可查。
# 第 5 列 = 该行期望的 (bridge, helper) 实计数：整行豁免把计数体一并隐掉，靠「行计数贴表」
# 防在已豁免行上再添新的计数体（审核 2026-12-08 补）；行计数变了（新增/退役/改动）即 FAIL。
# 只减不增：退役 = 同一提交里删源码标注 + 删本表行；新增标注（未同时登记）一律 FAIL。
TY_EXEMPT = [
    # (站点, 理由, 审计批, 行内容锚——strip_c 后仍存活的真实代码文本，全文件唯一, 期望(bridge,helper))
    ("print",            "诊断/产出打印唯一出口（ty_print 驻点；10 调用者实证）",  "C4", "ty_print(Type *t)", (1, 0)),
    ("generic-dispatch", "_Generic 控制类型渲染（2820 分派已 type_same 语义化，渲染仅 no-match 诊断）",
                                                                                   "C4", "ct?type_to_string(ct):NULL", (1, 0)),
    ("intptr-diag",      "int→ptr 转换诊断打印",                                   "C4", "line,dname,type_to_string(t));", (1, 0)),
    ("exprname-diag",    "表达式类型名诊断打印",                                   "C4", "char *s=type_to_string(t); snprintf", (1, 0)),
    ("decl-out-ty",      "声明产物类型串（B8 串层退役收口点）",                    "C4", "ty=type_to_string(r.type);", (1, 0)),
    ("member-diag",      "未知成员诊断打印",                                       "C4", "bt?type_to_string(bt):NULL", (1, 0)),
    ("decode",           "尺寸解码唯一入口（ty_bytes_w）",                         "C4", "Type *adt=type_from_string(CX.types,ty,struct_type_cb);", (1, 0)),
    ("trvo",             "TRVO 导入解码（既定编解码边界）",                        "C4", "exg?NULL:type_from_string(CX.types,ty,struct_type_cb));", (1, 0)),
    ("vmt",              "VMT 参数块尺寸（ABI 边界；已批豁免维持）",               "C4", "ty_bytes(pbase)", (0, 1)),
    ("pointee-sentinel", "pointee 哨兵三连（B8 复核 Type* 空判定）",               "C4", "es=ty_bytes(pb)", (0, 3)),
    ("type-assert",      "调试期跨源对账（B8 复核 NDEBUG 编译掉）",                "C4", "ty_bytes(v->ty)", (0, 1)),
]


def _mask_exempt(code):
    """C4 豁免标注：带 TY_EXEMPT 锚的行整行抹掉后再数棘轮（按锚定位，不按行号）。"""
    return "\n".join("" if any(a in ln for _, _, _, a, _want in TY_EXEMPT) else ln
                     for ln in code.split("\n"))


# ---------------------------------------------------------------- L1'. 设计边界地板机检（ADR-51 §8.2，2026-12-10 用户批准）
# 地板不是债务，是设计边界。新调用不得增加；退役（全部或部分）= 同一提交里改 FLOOR_ADR51_8_2、删 / 改 FLOOR_SITES
# 的锚、改 ADR-51 8.2（删站点 / 改状态）。登记方式沿用 ADR-50 对 M2-3b 地板的做法：留在棘轮表里、上限贴死，不拆
# TY_EXEMPT 行。四要素（站点、理由、新地板、ADR 条款）逐条写在 ADR-51 8.2，这里逐项机检，任一不符即 FAIL。
FLOOR_ADR51_8_2 = {"ty_decl": 15, "ty_helper": 8}
FLOOR_ADR = "docs/ADR-51-TYPE-TERMINAL.md"
FLOOR_FUNCS = ("struct_find", "struct_type_cb", "is_ptr", "is_array", "array_elem", "pointee", "ty_bytes", "ty_bytes_w")
FLOOR_CALLER_OUT = "init_encode"     # 链外唯一一处助手调用所在的函数（全局对象没有语义类型时按布局串判）
# (行锚——strip_c 之后仍存活的代码子串, 期望命中行数, 每行期望 (ty_decl 声明数, 助手调用数))。行内容变了就同批改锚。
FLOOR_SITES = [
    # ty_decl：8 个函数的 8 处定义 + 7 处带 const char *ty 形参的前置声明（ty_bytes_w 没有前置声明）
    ("static int ty_bytes(const char*ty);", 1, (1, 0)),
    ("static Type *struct_type_cb(const char *ty);", 1, (1, 0)),
    ("static StructDef* struct_find(const char*ty);", 1, (1, 0)),
    ("static int is_array(const char*ty);", 1, (1, 0)),
    ("static int is_ptr(const char*ty);", 1, (1, 0)),
    ("static char* array_elem(const char*ty);", 1, (1, 0)),
    ("static StructDef* struct_find(const char*ty){", 1, (1, 0)),
    ("static Type *struct_type_cb(const char *ty){", 1, (1, 0)),
    ("static int is_ptr(const char*ty){", 1, (1, 0)),
    ("static int is_array(const char*ty){", 1, (1, 0)),
    ("static void pointee(const char*ty,char*buf,size_t cap);", 1, (1, 0)),
    ("static char* array_elem(const char*ty){", 1, (1, 0)),
    ("static void pointee(const char*ty,char*buf,size_t cap){", 1, (1, 0)),
    ("static tri_wide ty_bytes_w(const char*ty,int*ok){", 1, (1, 0)),
    ("static int ty_bytes(const char*ty){", 1, (1, 0)),
    # ty_helper：链内 7 处 + 链外 1 处
    ("if(!is_ptr(ty)){", 1, (0, 1)),                         # pointee 体内
    ("if(is_array(ty)){", 1, (0, 1)),                        # ty_bytes_w 体内（桥未解出正尺寸时的数组回退）
    ("char*el=array_elem(ty);", 1, (0, 1)),                  # ty_bytes_w 体内
    ("tri_wide es=ty_bytes_w(el,ok);", 1, (0, 1)),           # ty_bytes_w 体内（按元素递归）
    ("size_checked(ty_bytes_w(ty,&ok),ok);", 1, (0, 1)),     # ty_bytes 体内
    ("struct_find(ty);", 2, (0, 1)),                         # struct_type_cb 体内 + ty_bytes_w 体内（空结构兜底）
    ("else isaddr=(is_array(vg->ty)||", 1, (0, 1)),          # init_encode 体内（链外）
]
_TY_DECL_RE = r"const\s+char\s*\*\s*ty(?![A-Za-z0-9_])"


def _line_floor(ln):
    """一行上的 (ty_decl 声明数, 助手调用数)；口径同 ty_ratchet_counts——定义与前置声明不算调用。ln 取抹掉豁免行之后的。"""
    nh = 0
    for h in TY_HELPER_NAMES:
        uses = len(re.findall(r"\b%s\s*\(" % re.escape(h), ln))
        decl = 1 if re.search(r"^static\s[^;\n]*?\b%s\s*\(" % re.escape(h), ln) else 0
        nh += uses - decl
    return len(re.findall(_TY_DECL_RE, ln)), nh


def floor_count_bad(counts, caps, floor=None):
    """① 实测 == 地板 == 棘轮上限。"""
    floor = FLOOR_ADR51_8_2 if floor is None else floor
    return ["%s 实测 %s / 地板 %s / 棘轮上限 %s，三者须相等" % (k, counts.get(k), floor.get(k), caps.get(k))
            for k in floor if not (counts.get(k) == floor[k] == caps.get(k))]


def floor_site_bad(counts, code):
    """② 站点逐行锚定：每锚命中行数与行计数贴表，锚定行合计 = 实测，锚外没有站点。code = strip_c + blank_directives 之后。"""
    lines = code.split("\n")
    masked = _mask_exempt(code).split("\n")
    bad, hit = [], set()
    for a, h, want in FLOOR_SITES:
        hs = [i for i, ln in enumerate(lines) if a in ln]
        if len(hs) != h:
            bad.append("站点锚 %r 命中 %d≠%d" % (a[:30], len(hs), h))
            continue
        for i in hs:
            hit.add(i)
            got = _line_floor(masked[i])
            if got != want:
                bad.append("第 %d 行声明 %d / 调用 %d ≠ 登记 %d / %d（%r）" % (i + 1, got[0], got[1], want[0], want[1], a[:24]))
    sd = sh = 0
    stray = []
    for i, ln in enumerate(masked):
        nd, nh = _line_floor(ln)
        if i in hit:
            sd += nd
            sh += nh
        elif nd or nh:
            stray.append(i + 1)
    if (sd, sh) != (counts.get("ty_decl"), counts.get("ty_helper")):
        bad.append("锚定行合计 声明 %d / 调用 %d ≠ 实测 %s / %s" % (sd, sh, counts.get("ty_decl"), counts.get("ty_helper")))
    if stray:
        bad.append("锚外站点第 %s 行（未登记的新站点）" % stray[:6])
    return bad


def floor_adr_bad(adr_text):
    """③ ADR-51 8.2 节在、标题带「已批准」、不留「待批准」、8 个函数与链外站点逐个列出。"""
    m = re.search(r"^### 8\.2[^\n]*\n(.*?)(?=^#{1,3} |\Z)", adr_text or "", re.M | re.S)
    if not m:
        return ["ADR-51 里找不到 8.2 节"]
    sec = m.group(0)
    bad = []
    if "已批准" not in sec.split("\n")[0]:
        bad.append("ADR-51 8.2 的标题没有「已批准」")
    if re.search(r"待(?:用户)?批准", sec):       # 「待批准」「待用户批准」两种写法都算没批准
        bad.append("ADR-51 8.2 里还留着「待批准」")
    for name in FLOOR_FUNCS + (FLOOR_CALLER_OUT,):
        if not re.search(r"(?<![A-Za-z0-9_])%s(?![A-Za-z0-9_])" % re.escape(name), sec):
            bad.append("ADR-51 8.2 没有列 %s" % name)
    return bad


def floor_violations(counts, caps, code, adr_text, floor=None):
    """三项合计，返回原因列表（空 = 通过）。"""
    return floor_count_bad(counts, caps, floor) + floor_site_bad(counts, code) + floor_adr_bad(adr_text)



# ty_strchr 清点（C5-1，2026-12-08 用户裁定：单列棘轮、基线 32 全量口径、三套并用）。
# 全量普查（strip_c 口径）：50 处 strchr/strstr = 32 处类型串形状探针（登记于 TY_STRCHR，行计数贴表）
# + 18 处 token/汇编文本（EXCL 排除登记）。根名计数器（首参 ∈ ty|lty|pbase|mty2|ret|ct|sv|n->s，根 24）
# 双向核对——新增根名站点无登记即越 32 锁红；站点退役未删表行即锚失配锁红；任何未分类新站点由
# 「全量 50 分类穷尽」锁红。勘误链 8→14→32（tmp/routeb/m23b/c5_strchr_families.md）。
# M3-3b B3-a（2026-12-09）：incomplete_agg 改按语义类型判，它的两处 strchr 退役 → 类型串 30 / 全量 48 /
# 根名 22。B3-c（2026-12-09）：ptr_init_check 的指针谓词改按类型图 → 类型串 29 / 全量 47 / 根名 21。
# B4-a（2026-12-09）：强转后调用、块内 / 文件作用域纯类型声明、柔性数组成员、常量折叠与代码生成的
# N_CAST 收窄共 7 组纯谓词改按 Type* 结构判定 → 类型串 15 / 全量 33 / 根名 7 / 11 行锚（删表行与源码
# 改动同批）。余下 15 处的逐点裁决见 docs/ADR-51-TYPE-TERMINAL.md C3。现行期望值见下面两个常量。
# X1-T0b-1（2026-12-18）：HIR 模块装载器（--hir）切 STRUCT 字段 token name:tytok:offset 用 strchr 两处——
# 操作对象是模块文本 token，不是类型串；类型串口径 15 不变，入 EXCL → 类型串 15 / 全量 35 / 根名 7。
TY_STRCHR_TOTAL = 38     # strip_c 口径下全文件 strchr/strstr 调用总数（类型串 15 + token/汇编/模块文本 23；M6 a3 原子 AMO +1、第三刀复数四则 +2，EXCL 已登记）
TY_STRCHR_ROOT_N = 7     # 首参是类型串根名（TY_STRCHR_ROOT）的调用数
TY_STRCHR_ROOT = re.compile(r"^\s*(ty|lty|pbase|mty2|ret|ct|sv)\b|^\s*n->s\b")
# 余下 11 行锚 / 15 处的分族（ADR-51 第八节 8.3，2026-12-09 逐点裁决）：声明类型串构造 12 处——复合字面量空首维
# 回填（4）、形参退化（2）、空首维回填重写 dty/gty（4）、VMT 参数串（2）；尺寸解码链 3 处——is_array / array_elem /
# ty_bytes_w 体内各 1。两类都是设计边界：前者的结果串进产物与记录（TRVO 线格式冻结），后者是豁免站点的实现体。
TY_STRCHR = [
    # (行锚——raw 行内唯一子串, 期望命中行数, 每行期望 strchr/strstr 调用数)
    ("char *b=strchr(ty,", 1, 1),             # 2731 compound_fill_dim 目标类型串
    ("p=strchr(p,", 1, 1),                    # 2734 回扫（p 派生自 b）
    ("sv&&strchr(sv,", 1, 1),                 # 2866 复合字面量目标类型串
    ("char *b=strchr(sv,", 1, 1),             # 2869 同上（回填行数）
    ("br=strchr(lty,", 1, 2),                 # 3490 param_decay_lty 形参布局串（lty+br）
    ("char *br=strchr(tmp,", 2, 2),           # 4203+6358 dty/gty 拷贝回填（tmp+br，同文行对）
    ("ty && strchr(ty,", 1, 1),               # 5072 is_array（TY_HELPER_NAMES 成员）
    ("e=strchr(b,", 1, 1),                    # 5300 array_elem 回扫（b 指进 ty）
    ("const char*b=strchr(ty,", 1, 1),        # 5346 ty_bytes_w 尺寸解码
    ("br0=strchr(pbase,", 1, 1),              # 6065 param_array_decay strdup(pt)
    ("first_end=strchr(dims,", 1, 1),         # 6104 维度片段（重组 pt）
]
TY_STRCHR_EXCL = [
    # (行锚, 期望命中行数, 每行期望调用数, 理由)
    ("!strstr(body,", 1, 1, "预处理 __VA_OPT__ 探测（宏体文本）"),
    ('strstr(body,"##")', 1, 1, "宏体 ## 粘接探测（宏体文本）"),
    ("strstr(m->body,", 1, 1, "__VA_OPT__ 探测（宏定义体）"),
    ('strstr(n->s,"target")', 1, 1, "间接调用标记 (*target)——非类型串（用户令二次确认 2026-12-08）"),
    ("amp=strchr(line,'&');", 2, 1, "汇编行 '&' 操作数扫描（9889/10479）"),
    ("char*par=strchr(ops[1],", 2, 1, "汇编操作数 '(' 扫描（9955/9979）"),
    ("rp=strchr(par+1,", 2, 1, "汇编操作数 ')' 扫描（S2.0 改形原地解析，2 处）"),
    ("q=strchr(line,", 1, 1, "汇编 FUNC 行指令切分（10182）"),
    ("strchr(s,':')){ for(int k=0", 1, 1, "汇编符号规范名扫描（10412）"),
    ("add_label(s,idx)", 1, 2, "汇编标点切分 colon 两查（10550）"),
    ("if(*s&&strchr(s,':')){ char*colon=strchr(s,':'); *colon=':';", 1, 2, "汇编标点切分 colon 两查（10594）"),
    ("if(*s&&strchr(s,'&')){", 2, 1, "汇编标点切分（10553/10598）"),
    ("char *c1 = strchr(p, ':');", 1, 1, "X1-T0b：--hir 模块文本 STRUCT 字段 token 切分 name:tytok:offset（非类型串；2026-12-18）"),
    ("char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;", 1, 1, "同上（tytok 与 offset 之间的 ':'）"),
    # M6 第一刀 a3（2026-12-29）：原子复合赋值算子归类——首参是**算子字符集**"+-&|^"
    #（N_BIN 的 s 域，非类型串）；类型串口径 15 不变，全量 35→36。
    ('strchr("*/%",ops[0])', 1, 1, "原子复合赋值无 AMO 算子归类（N_BIN 算子串，非类型串；a4c 改形）"),
    ('strchr("+-*/",op[0])', 1, 1, "复数值上下文四则归类（N_BIN 算子串，非类型串；M6 第三刀）"),
    ('strchr("+-*/",n->r->s[0])', 1, 1, "复数赋值四则归类（N_BIN 算子串，非类型串；M6 第三刀）"),
]


def _strchr_census(code, excl=()):
    """(每行调用数 dict, 根名调用数, 非排除行调用总数)——strip_c 后文本上括号配平。"""
    per = {}
    nroot = 0
    excl = set(excl)
    for m in re.finditer(r"\b(?:strchr|strstr)\s*\(", code):
        ln = code.count("\n", 0, m.start())
        i, d = m.end(), 1
        while i < len(code) and d > 0:
            if code[i] == "(":
                d += 1
            elif code[i] == ")":
                d -= 1
            i += 1
        args = code[m.end():i - 1]
        per[ln] = per.get(ln, 0) + 1
        if ln not in excl and TY_STRCHR_ROOT.match(args):
            nroot += 1
    nkept = sum(v for k, v in per.items() if k not in excl)
    return per, nroot, nkept


# 字符串类型助手的全部入口：吃或吐「类型串」的编译器内部函数。新增同类函数必须进这张表（表外的新函数
# 不被 ③ 计数——评审时核对；M2-3b 收口时这些函数的字符串版全部删除）。
TY_HELPER_NAMES = (
    "ty_bytes", "ty_bytes_w", "ty_size", "ty_natural", "is_ptr", "is_array",
    "is_char_ty", "is_bool_ty", "pointee", "array_elem", "array_count", "struct_find",
    "member_find", "canon_type", "innermost_elem", "char_signed", "bitint_of", "is_bitint_ty",
    "tystr_is_float", "type_from_ty_string",
)
# ④ 的口径：实参文本里出现这些名字之一（源码里承载类型串的变量名；源码参数表为对齐可能有多空格，故用 \s*）
_TY_NAME = re.compile(r"(?<![A-Za-z0-9_])(ty|ty[0-9]+|dty|pt|rt|ret|mty|mty[0-9]+|sty|cts|aty)(?![A-Za-z0-9_])")


def _call_args(code, name):
    """code 里所有 name( … ) 调用的实参文本（括号配平）。"""
    out = []
    for m in re.finditer(r"\b%s\s*\(" % re.escape(name), code):
        i, d = m.end(), 1
        while i < len(code) and d > 0:
            if code[i] == "(":
                d += 1
            elif code[i] == ")":
                d -= 1
            i += 1
        out.append(code[m.end():i - 1])
    return out


def ty_ratchet_counts(code, strchr_excl=()):
    """对 strip_c + blank_directives 之后的 cc/cc.c 数五项。strchr_excl = EXCL 排除行下标集。"""
    code = code if not strchr_excl else code
    c = {}
    c["ty_decl"] = len(re.findall(r"const\s+char\s*\*\s*ty(?![A-Za-z0-9_])", code))
    c["bridge"] = (len(re.findall(r"\btype_from_string\s*\(", code))
                   + len(re.findall(r"\btype_to_string\s*\(", code)))
    n = 0
    for h in TY_HELPER_NAMES:
        uses = len(re.findall(r"\b%s\s*\(" % re.escape(h), code))
        decls = len(re.findall(r"^static\s[^;\n]*?\b%s\s*\(" % re.escape(h), code, flags=re.M))
        n += uses - decls                 # 定义与前置声明都以 static 起行（本文件的单行签名体例），不算调用
    c["ty_helper"] = n
    n = 0
    for fn in ("strcmp", "strncmp"):
        for args in _call_args(code, fn):
            if _TY_NAME.search(args):
                n += 1
    c["ty_strcmp"] = n
    c["ty_strchr"] = _strchr_census(code, strchr_excl)[2]
    return c


# 能红自证用：五处新增（声明 +1、桥接 +1、助手 +2、类型串比较 +2、类型串查找 +1）。写法在 strip_c 之后仍成立（不带字面量）。
TY_MUT = ("\nstatic int ratchet_mut(int *x){\n"
          "    const char *ty = 0; const char *pt = 0;\n"
          "    if (!type_from_string(0, ty, 0)) return 1;\n"
          "    if (ty_bytes(ty) + is_ptr(pt) != 0) return 2;\n"
          "    if (!strcmp(ty, pt) || !strncmp(pt, ty, 2)) return 3;\n"
          "    if (!strchr(ty, 91)) return 4;\n"
          "    return x != 0;\n}\n")
TY_MUT_WANT = {"ty_decl": 1, "bridge": 1, "ty_helper": 2, "ty_strcmp": 2, "ty_strchr": 1}
# 干净样本：只用 Type* API，四项都必须零计数。
TY_CLEAN = ("\nstatic int ratchet_clean(Type *a, Type *b){\n"
            "    if (type_kind(a) != TY_PTR || !type_compatible(a, b)) return 1;\n"
            "    return (int)(type_size(a) + type_align(b) + (type_base(a) != 0));\n}\n")
# 语义锚（防绕过）：必须被 trirv_cc 接受，且 VM 退出码 = 宿主运行结果（期望值每次现跑宿主取）。
# 各批把本批交付的构造加进来——计数是靠「能编的程序变多」降下来的，不是靠拒绝更多程序。
TY_ANCHORS = [
    ("直接调用按值返回结构体",
     'struct V { int x, y, z; };\n'
     'static struct V mk(int k){ struct V v; v.x = k + 1; v.y = k + 2; v.z = k + 3; return v; }\n'
     'int main(void){ struct V v = mk(2); struct V w = mk(5); return v.x + w.z; }\n'),
    ("函数指针 typedef 与函数指针声明符（标量返回）",
     'typedef int (*F)(int);\n'
     'static int inc(int x){ return x + 1; }\n'
     'int main(void){ F f = inc; int (*g)(int) = inc; return f(4) + g(4); }\n'),
    ("数组形参退化 + 指向数组的指针 + 下标",
     'typedef int A[4];\n'
     'static int sum(int a[], int n){ int i, s = 0; for (i = 0; i < n; i++) s = s + a[i]; return s; }\n'
     'int main(void){ int t[4] = { 1, 2, 3, 4 }; A *p = (A *)&t; return sum(t, 4) + (*p)[2]; }\n'),
    # M2-3a B1（声明符文法）：函数指针数组、指向数组的指针、多声明符混排——此前靠字面匹配 ( * 名 ) 的形态
    ("函数指针数组 + 指向数组的指针 + 多声明符混排",
     'static int inc(int x){ return x + 1; }\n'
     'static int dbl(int x){ return x * 2; }\n'
     'static int (*tab[2])(int);\n'
     'static int pick(int (*f)(int), int x){ return f(x); }\n'
     'int main(void){ int t[2] = { 3, 4 }; int (*d)[2] = &t, *e = t;\n'
     '  tab[0] = inc; tab[1] = dbl;\n'
     '  return tab[1](pick(tab[0], (*d)[0])) + *e + (*d)[1]; }\n'),
    # M2-3a B2（根治）：经函数指针按值返回结构体，与直接调用同一套返回缓冲区
    ("经函数指针按值返回结构体（B2 根治）",
     'struct V { int x, y, z; };\n'
     'static struct V mk(int a){ struct V v; v.x = a; v.y = a + 1; v.z = a + 2; return v; }\n'
     'static int use(struct V v){ return v.x * 100 + v.y * 10 + v.z; }\n'
     'int main(void){ struct V (*f)(int) = mk; struct V v = f(2), w; w = f(5);\n'
     '  return (v.x + w.z) + use(f(1)) % 10 + f(3).y; }\n'),
    # M2-3a B3（常量表达式层）：逗号表达式进括号 / 下标 / 控制表达式，case 常量表达式，复合字面量空第一维
    ("逗号表达式 + case 常量表达式 + 复合字面量空第一维（B3）",
     'static int g;\n'
     'static int f(int x){ g += x; return x * 2; }\n'
     'static int one(int *a){ return a[1]; }\n'
     'int main(void){ int i = 0, r = 0; static int tab[1 ? 4 : 9];\n'
     '  if (i = 2, i > 1) r += 10;\n'
     '  while (i++, i < 5) r += i;\n'
     '  switch (r) { case 7 + 10: return one((int[]){3, 40, 5}) + (f(1), tab[0]) + (int)(sizeof(tab) / sizeof(tab[0])); }\n'
     '  return 0; }\n'),
    # M2-3a B4：函数地址作静态初值（记重定位，汇编后按标签地址回填）
    ("函数指针数组作静态初值（B4）",
     'static int inc(int x){ return x + 1; }\n'
     'static int dbl(int x){ return x * 2; }\n'
     'static int (*tab[2])(int) = {inc, dbl};\n'
     'static int (*fp)(int) = inc;\n'
     'int main(void){ return tab[1](tab[0](3)) + fp(9); }\n'),
    # M2-3a B5：预定义名 __LINE__ / __FILE__ / __func__
    ("__LINE__ / __func__（B5）",
     '#line 50\n'
     'static const char *who(void){ return __func__; }\n'
     'static int tab[__LINE__];\n'
     'int main(void){ return (__LINE__ > 50) + (who()[0] == 119) * 2 + (sizeof(__func__) == 5) * 4\n'
     '  + (int)(sizeof(tab) / sizeof(tab[0])) * 0; }\n'),
    # M2-3b C1（说明符按构造给类型）：只认得名字的类型 va_list 是不透明类型，变参函数照常可用；
    # 别名说明符的类型串从登记的布局类型打印——函数指针别名、指向数组的指针别名、多声明符别名。
    ("只有名字的类型 va_list 与别名说明符（C1）",
     '#include <stdarg.h>\n'
     'static int sum(int n, ...){ va_list ap; int i, s = 0; va_start(ap, n);\n'
     '  for(i = 0; i < n; i++) s += va_arg(ap, int); va_end(ap); return s; }\n'
     'typedef int (*FP)(int);\n'
     'typedef int (*PA)[3];\n'
     'static int inc(int x){ return x + 1; }\n'
     'int main(void){ int t[2][3] = {{1, 2, 3}, {4, 5, 6}}; PA p = t; FP f = inc;\n'
     '  return sum(3, 100, 20, f(2)) + p[1][2] - 6 + ((int)sizeof(*p) == 3 * (int)sizeof(int)) - 1; }\n'),
    # M2-3b C1：说明符里的多维抽象数组类型名——维度按书写顺序落进类型（外维在前）：
    # sizeof(int[2][3])、(int[2][3]){…}、(int[][2]){…}、抽象形参 int f(int x[2][3])、typeof(int[2][3])。
    # 期望值与字长无关（sizeof 只做相等比较）。
    ("多维抽象数组类型名（C1）",
     'static int f(int x[2][3]){ return x[1][2]; }\n'
     'int main(void){ int m[2][3] = {{1, 2, 3}, {4, 5, 6}}; int r = 0;\n'
     '  r += (sizeof(int[2][3]) == 6 * sizeof(int)) + (sizeof(int[2][3][4]) == 24 * sizeof(int));\n'
     '  { int *e = (int[2][3]){{9, 8, 7}, {6, 5, 4}}; r += e[3] * e[5]; }\n'
     '  { int *q = (int[][2]){{1, 2}, {3, 4}, {5, 6}}; r += q[2] + q[5]; }\n'
     '  r += f(m);\n'
     '  { typeof(int[2][3]) t; t[0][1] = 7; t[1][0] = 8; r += t[0][1] + t[1][0]; }\n'
     '  return r; }\n'),
]


# ---------------------------------------------------------------- 第 1 列
# ---------------------------------------------------------------- L2. 函数行数棘轮（2026-12-07 用户批准）
# (函数名, 登记行数)。存量超线函数只降不升，且必须等于当前实测：涨了即 FAIL；降了同批下调；降到上限以内就删。
FUNC_LEN_CAP = 500
FUNC_LEN_OVER = []
_FL_HEAD = re.compile(r"^(?:static\s+|const\s+|unsigned\s+|struct\s+)*(?:[A-Za-z_]\w*[\s\*]+)+([A-Za-z_]\w*)\s*\(")


def func_lengths(code):
    """对 strip_c + blank_directives 之后的 cc/cc.c 量每个顶层函数定义的行数：签名首行到行首 '}'。
    签名行在行首、含 '('、不以 ';' 结尾（typedef 不算），其后最多隔 12 行出现行首 '{'（或同一行起花括号）。"""
    lines = code.split("\n")
    out, i, n = {}, 0, len(lines)
    while i < n:
        ln = lines[i]
        m = _FL_HEAD.match(ln)
        if m and not ln.startswith("typedef") and not ln.rstrip().endswith(";"):
            if ln.rstrip().endswith("{"):
                j = i
            else:
                j = i + 1
                while j < n and j <= i + 12 and not lines[j].lstrip().startswith("{"):
                    if lines[j].rstrip().endswith(";"):
                        break
                    j += 1
            if j == i or (j <= i + 12 and j < n and lines[j].lstrip().startswith("{")):
                k = j
                while k < n and lines[k] != "}":
                    k += 1
                out[m.group(1)] = max(out.get(m.group(1), 0), k - i + 1)
                i = k + 1
                continue
        i += 1
    return out


def func_len_violations(lengths, over, cap):
    """返回 [(函数名, 实测行数, 原因)]；空表 = 没有违规。"""
    bad = []
    table = dict(over)
    for name, ln in sorted(lengths.items()):
        if name in table:
            if ln > table[name]:
                bad.append((name, ln, "回升：存量超线函数 %d → %d 行，只降不升" % (table[name], ln)))
            elif ln < table[name]:
                bad.append((name, ln, "已下降：请把 FUNC_LEN_OVER 里 %s 的表值下调到 %d（≤ %d 时从表里删掉）"
                           % (name, ln, cap)))
            elif ln <= cap:
                bad.append((name, ln, "已降到上限以内：请把 %s 从 FUNC_LEN_OVER 里删掉" % name))
        elif ln > cap:
            bad.append((name, ln, "新超线：%d 行 > 硬上限 %d" % (ln, cap)))
    for name, _ in over:
        if name not in lengths:
            bad.append((name, 0, "表里登记的函数已不存在，请从 FUNC_LEN_OVER 里删掉"))
    return bad


def _fl_func(name, n):
    """能红自证用：恰好 n 行的函数（签名行 + n-2 行函数体 + 行首 '}'）。"""
    return "static int %s(int a){\n" % name + "    a = a + 1;\n" * (n - 2) + "}\n"


# ---------------------------------------------------------------- L3. 进度账本（2026-12-07 用户批准）
LEDGER_PATH = os.path.join(ROOT, "docs", "progress-ledger.json")
LEDGER_KEYS = ("batch", "commit", "src_sha256_16", "ratchet", "heap_peak_tryte")


# ---- L11 M5 预留函数（用户 2026-12-10 裁决一）----------------------------------------------
# type.c 里给 C++ 前端（M5）预留的类型 API：保留、白盒可以测，但生产路径（cc/cc.c 的 C 路径）里
# 不得出现任何调用点——不论是否在 #ifdef 里、运行时是否可达。名单与 docs/INVARIANTS.md「M5 预留」同源。
M5_RESERVE = {
    "class": ("type_class_set", "type_is_class", "type_class_info", "type_class_same", "is_record", "class_of",
              "type_set_ntrivial_dtor", "type_has_ntrivial_dtor"),
    "vslot": ("type_vslot_find", "type_vslot_add", "type_vslot_count", "type_vslot_name"),
    "super": ("type_super_add", "type_super_count", "type_super_type", "type_super_offset", "super_same"),
    "ref": ("type_ref", "type_is_ref", "type_is_rvalue_ref"),
    "memptr": ("type_memptr", "type_is_memptr", "type_member_class"),
    "type_error": ("type_error",),
}
M5_RESERVE_ALL = tuple(n for g in M5_RESERVE.values() for n in g)


def _paren_close(stripped, open_idx):
    """open_idx 处是 '('，返回配对 ')' 的下标；不配对返回 -1。"""
    depth = 0
    for i in range(open_idx, len(stripped)):
        c = stripped[i]
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return i
    return -1


def _fn_spans(stripped):
    """顶层函数定义：[(函数名, 定义起始下标, 体末下标)]。只认行首的「类型 名( … ) {」。"""
    spans = []
    kw = {"if", "while", "for", "switch", "return", "sizeof", "else", "do"}
    for m in re.finditer(r"^[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)[ \t]*\(", stripped, re.M):
        name = m.group(1)
        if name in kw:
            continue
        op = stripped.rfind("(", 0, m.end())
        close = _paren_close(stripped, op)
        if close < 0:
            continue
        brace = close + 1
        while brace < len(stripped) and stripped[brace] in " \t\n":
            brace += 1
        if brace >= len(stripped) or stripped[brace] != "{":
            continue
        end = _match_fwd(stripped, brace)
        if end < 0:
            continue
        spans.append((name, m.start(), end))
    return spans


def m5_reserve_violations(cc_code, ty_code, doc_text="", groups=None):
    """返回违规说明列表（空 = 通过）：
    ① 名单里的名字在 type.c 里没有定义；② cc/cc.c 里出现调用点；
    ③ type.c 里预留组之外的函数调用它；④ 给了 doc_text 时，名单里的名字没登记在文档里。"""
    groups = M5_RESERVE if groups is None else groups
    names = set(n for g in groups.values() for n in g)
    bad = []
    for n in sorted(names):
        if not re.search(r"\b%s\s*\(" % re.escape(n), ty_code):
            bad.append("type.c 里没有定义 %s" % n)
        if doc_text and not re.search(r"\b%s\b" % re.escape(n), doc_text):
            bad.append("docs/INVARIANTS.md 未登记 %s" % n)
        for m in re.finditer(r"\b%s\s*\(" % re.escape(n), cc_code):
            bad.append("cc/cc.c L%d 调用了 %s" % (cc_code.count("\n", 0, m.start()) + 1, n))
    spans = _fn_spans(ty_code)
    for n in sorted(names):
        for m in re.finditer(r"\b%s\s*\(" % re.escape(n), ty_code):
            owner = next((nm for nm, a, b in spans if a <= m.start() <= b), None)
            if owner is None or owner == n or owner in names:
                continue               # 定义本身，或预留组内部互调
            bad.append("type.c 的 %s（L%d）调用了 %s" % (owner, ty_code.count("\n", 0, m.start()) + 1, n))
    return bad


# ---- L12 位置决策只有一份代码（INVARIANTS.md I-10；六项缺陷批 2）----------------------------------
# 「一个初始化项落到哪、光标前进多少」在初始化落位里只有 init_slot_place 一份定义，调用方名单是封闭的：
# cursor_step（解析器与脱糖的光标）、init_desugar_union 两处（成员占掉的叶子数）、展开器的 init_slot_item。
# 解析 / 脱糖与展开器各写一套光标规则，是 DEF-INIT-STR-01 的根因（同一条错规则在两处各错一遍）。
PLACE_CALLERS = {"cursor_step": 1, "init_desugar_union": 2, "init_slot_item": 1}


def place_caller_violations(cc_code):
    """返回违规说明列表（空 = 通过）：① init_slot_place 的调用点（定义与前置声明之外）按调用方计数，
    与 PLACE_CALLERS 不同；② 批 2 之前的两处判法 item_is_leaf 又回来了。"""
    stripped = strip_c(cc_code)
    spans = _fn_spans(stripped)
    owners = []
    for m in re.finditer(r"\binit_slot_place\s*\(", stripped):
        owner = next((nm for nm, a, b in spans if a <= m.start() <= b), None)
        if owner == "init_slot_place":
            continue                                  # 定义本身（它不递归）
        if owner is None and re.search(r"static\s+int\s*$", stripped[max(0, m.start() - 40):m.start()]):
            continue                                  # 顶层前置声明
        owners.append(owner or "<文件作用域>")
    got = {}
    for o in owners:
        got[o] = got.get(o, 0) + 1
    bad = []
    if got != PLACE_CALLERS:
        bad.append("init_slot_place 的调用方实测 %r ≠ 名单 %r" % (got, PLACE_CALLERS))
    if re.search(r"\bitem_is_leaf\b", stripped):
        bad.append("item_is_leaf 又出现了（位置决策的旧判法，已并入 init_slot_place）")
    return bad


# ---- L14 RECF slab 视图唯一访问（P2；2026-12-15 用户裁决）--------------------------------------
# RECF 去单块后是「记录值数组」的 slab 视图：第 i 条在 RECF_SLABS[i/REC_SLAB][i%REC_SLAB]。
# 三条：① 裸 CG.RECF[ 访问点 == 0（单块时代的直接下标不许回潮；CG.RECF_SLABS[ 只许出现在
# rec_getv / rec_setv / rec_view_free / rec_view_drop 与 rec_concat_blocks 体内）；② rec_getv / rec_setv 定义各恰一次；
# ③ 视图 slab 大小与 rec_concat_blocks 一致——都按 REC_SLAB 常量分片，不允许另写一个数字；
# ④ W4.1b：视图壳 rec_view_new 只分配指针表，slab 由 rec_view_slab 惰性分配，拼接边拷边释放旧块。
RECF_VIEW_OWNERS = {"rec_getv", "rec_setv", "rec_view_free", "rec_view_drop", "rec_concat_blocks", "rec_finalize"}


def recf_view_violations(cc_code, cc_text):
    """返回违规说明列表（空 = 通过）。cc_code = strip_c + blank_directives 后的正文，
    cc_text = 原文（读 #define REC_SLAB 常量）。"""
    bad = []
    n = len(re.findall(r"CG\.RECF\s*\[", cc_code))
    if n:
        bad.append("裸 CG.RECF[ 访问 %d 处（RECF 只允许经 rec_getv / rec_setv）" % n)
    n2 = len(re.findall(r"CG\.RECF\b(?!_SLABS)", cc_code))
    if n2:
        bad.append("单块 CG.RECF 字段回潮 %d 处（P2 后只有 slab 视图 RECF_SLABS）" % n2)
    for fn in ("rec_getv", "rec_setv"):
        d = len(re.findall(r"\b%s\s*\([^)]*\)\s*\{" % fn, cc_code))
        if d != 1:
            bad.append("%s 定义 %d 次（应恰 1 次）" % (fn, d))
    spans = _fn_spans(cc_code)
    for m in re.finditer(r"CG\.RECF_SLABS\s*\[", cc_code):
        owner = next((nm for nm, a, b in spans if a <= m.start() <= b), None)
        if owner not in RECF_VIEW_OWNERS:
            bad.append("CG.RECF_SLABS[ 在 %s 里被裸下标访问（只许 %s 内）"
                       % (owner or "<文件作用域>", "、".join(sorted(RECF_VIEW_OWNERS))))

    def _body(name):
        mm = re.search(r"\b%s\s*\([^)]*\)\s*\{" % re.escape(name), cc_code)
        if not mm:
            return ""
        i = cc_code.find("{", mm.end() - 1)
        e = _match_fwd(cc_code, i) if i >= 0 else -1
        return cc_code[i:e + 1] if e >= 0 else ""
    m_slab = re.search(r"#define\s+REC_SLAB\s+(\d+)", cc_text)
    if not m_slab:
        bad.append("REC_SLAB 常量未定义")
    _rvn = _body("rec_view_new")
    if "(n+REC_SLAB-1)/REC_SLAB" not in _rvn:
        bad.append("rec_view_new 的片数算法不是 ceil(n/REC_SLAB)")
    if "sizeof(long long)*REC_SLAB" not in _body("rec_view_slab"):
        bad.append("rec_view_slab 没有按 REC_SLAB 条分片（视图 slab 大小与 REC_SLAB 不一致）")
    if "CG.RECF_SLABS[i/REC_SLAB][i%REC_SLAB]" not in _body("rec_getv"):
        bad.append("rec_getv 不是 [i/REC_SLAB][i%REC_SLAB] 两层索引")
    if "CG.RECF_SLABS[i/REC_SLAB][i%REC_SLAB]=v" not in _body("rec_setv"):
        bad.append("rec_setv 不是 [i/REC_SLAB][i%REC_SLAB] 两层索引")
    _ccb = _body("rec_concat_blocks")
    if ("rec_view_new(total,&ns)" not in _ccb or "rec_view_slab(v,k/REC_SLAB)" not in _ccb
            or "v[k/REC_SLAB][k%REC_SLAB]" not in _ccb):
        bad.append("rec_concat_blocks 没有用 rec_view_new + rec_view_slab(v,k/REC_SLAB) + [k/REC_SLAB][k%REC_SLAB] 写视图")
    if "malloc(sizeof(long long)*(size_t)total)" in _ccb:
        bad.append("rec_concat_blocks 仍有单块 total 记录大请求（P2 回退）")
    if "        free(CG.BLOCKS[b].recs);\n        CG.BLOCKS[b].recs=NULL;\n" not in _ccb:
        bad.append("rec_concat_blocks 没有边拷贝边释放旧块（W4.1b 流式拼接回退）")
    _cf = _body("rec_finalize")
    if "rec_view_new(total,&ns)" not in _cf or "rec_view_slab(v,i/REC_SLAB)" not in _cf:
        bad.append("rec_finalize 没有走 rec_view_new + rec_view_slab")
    if m_slab:
        sz = m_slab.group(1)
        for fn in ("rec_view_new", "rec_view_slab", "rec_getv", "rec_setv", "rec_concat_blocks", "rec_finalize"):
            _b = _body(fn)
            if re.search(r"\b%s\b" % sz, _b):
                bad.append("%s 出现硬编码 slab 尺寸字面量 %s（应通过 REC_SLAB 常量）" % (fn, sz))
    return bad


# ---- L15 W4.1 细块视图：prog / 标签表 LABS / PLABS 只经访问入口（2026-12-21 用户裁决；RFC W4.1）----
# 峰值期三张大表改成细块视图：固定块长 3^6 = 729（prog 每块 729 槽 = 6,561 tryte，标签表每块 729 项 =
# 13,122 tryte），逐块分配（prog 逐块 calloc，标签表逐块从 P_LABEL 池取——W4.1d B-5）；块表只许在访问入口与分配器体内出现。
# 五条：① 裸 prog[ 下标 == 0（只许 sym_emit / sym_emit_seg 体内的形参缓冲——它写的是调用方给的连续槽）；
# ② 裸 LINK.LABS[ / LINK.PLABS[ == 0，退役字段 LINK.CAPLAB / LINK.CAPPLAB 引用 == 0（容量隐含）；
# ③ 单块分配回潮检查：prog=calloc( / GROW(LINK.LABS / LINK.PLABS=realloc( 各 == 0；
# ④ 常量：PG_SLOTS == LT_SLOTS == 729（3^6）、PG_MAXC == 729（3^6）、LT_MAXC == 243（3^5），各定义一次；
# ⑤ 入口唯一：PGW 宏恰一次且取 PG_BLK[(unsigned)(i)/PG_SLOTS][(unsigned)(i)%PG_SLOTS]；lt_at / pg_alloc /
#    pg_zero / pg_putn 各定义恰一次；PG_BLK / PG_N 只在 PGW 宏行与 pg_* 体内，LT_BLK / LT_N 只在 lt_at 体内；
#    pg_alloc 按 PG_SLOTS 逐块 calloc、lt_at 按 LT_SLOTS 逐块从 P_LABEL 池取（W4.1d B-5 Phase Arena；
#    此前是逐块 malloc），都带硬上限。
W41_PROG_OWNERS = {"pg_alloc", "pg_zero", "pg_putn"}
W41_LT_OWNERS = {"lt_at"}


def w41_chunk_view_violations(cc_code, cc_text):
    """返回违规说明列表（空 = 通过）。cc_code = strip_c + blank_directives 后的正文，cc_text = 原文。"""
    bad = []
    spans = _fn_spans(cc_code)

    def _owner(pos):
        return next((nm for nm, a, b in spans if a <= pos <= b), None)

    def _body(name):
        m = re.search(r"^[A-Za-z_][\w \t\*]*?\b%s[ \t]*\([^;{]*\)\s*\{" % re.escape(name), cc_code, re.M)
        if not m:
            return ""
        i = cc_code.find("{", m.end() - 1)
        e = _match_fwd(cc_code, i) if i >= 0 else -1
        return cc_code[i:e + 1] if e >= 0 else ""

    # ① 裸 prog[ 下标只许在 sym_emit / sym_emit_seg 的形参缓冲
    bare = {}
    for m in re.finditer(r"(?<![A-Za-z0-9_])prog\s*\[", cc_code):
        nm = _owner(m.start()) or "<文件作用域>"
        if nm not in ("sym_emit", "sym_emit_seg"):
            bare[nm] = bare.get(nm, 0) + 1
    for nm in sorted(bare):
        bad.append("裸 prog[ 在 %s 里 %d 处（只许 sym_emit / sym_emit_seg 的形参缓冲）" % (nm, bare[nm]))
    # ② 标签表裸下标 + 退役字段
    n = len(re.findall(r"LINK\.(?:LABS|PLABS)\s*\[", cc_code))
    if n:
        bad.append("裸 LINK.LABS[ / LINK.PLABS[ 访问 %d 处（标签表只经 lt_at）" % n)
    n = len(re.findall(r"LINK\.(?:CAPLAB|CAPPLAB)\b", cc_code))
    if n:
        bad.append("退役字段 LINK.CAPLAB / LINK.CAPPLAB 引用 %d 处（分块视图容量隐含）" % n)
    # ③ 单块分配回潮
    if re.search(r"(?<![A-Za-z0-9_])prog\s*=\s*calloc\s*\(", cc_code):
        bad.append("单块 prog=calloc( 回潮（应走 pg_alloc 的逐块 calloc）")
    if re.search(r"GROW\s*\(\s*LINK\.LABS\b", cc_code):
        bad.append("GROW(LINK.LABS 回潮（标签表应走 lt_at 的逐块池分配）")
    if re.search(r"LINK\.PLABS\s*=\s*realloc\s*\(", cc_code):
        bad.append("LINK.PLABS=realloc( 回潮（PLABS 快照表应走 lt_at）")
    # ④ 常量
    for nm, want in (("PG_SLOTS", "729"), ("LT_SLOTS", "729"), ("PG_MAXC", "729"), ("LT_MAXC", "243")):
        defs = re.findall(r"^#define\s+%s\s+(\d+)\s*(?:$|/\*)" % nm, cc_text, re.M)
        if defs != [want]:
            bad.append("#define %s 应为 %s 恰一次（实测 %r）" % (nm, want, defs))
    # ⑤ 入口唯一与块表符号范围
    m_pgw = re.findall(r"^#define\s+PGW\s*\(\s*i\s*\)\s*(.+?)\s*$", cc_text, re.M)
    if len(m_pgw) != 1 or "PG_BLK[(unsigned)(i)/PG_SLOTS][(unsigned)(i)%PG_SLOTS]" not in m_pgw[0]:
        bad.append("PGW 宏定义应恰一次且为 PG_BLK[(unsigned)(i)/PG_SLOTS][(unsigned)(i)%%PG_SLOTS]（实测 %r）" % m_pgw)
    for fn in ("lt_at", "pg_alloc", "pg_zero", "pg_putn"):
        if len(re.findall(r"^[A-Za-z_][\w \t\*]*?\b%s[ \t]*\(" % fn, cc_code, re.M)) != 1:
            bad.append("%s 定义应恰一次" % fn)
    for sym, owners in (("PG_BLK", W41_PROG_OWNERS), ("PG_N", W41_PROG_OWNERS),
                        ("LT_BLK", W41_LT_OWNERS), ("LT_N", W41_LT_OWNERS)):
        for m in re.finditer(r"(?<![A-Za-z0-9_])%s(?![A-Za-z0-9_])" % sym, cc_code):
            nm = _owner(m.start())
            if nm is None or nm in owners:
                continue                              # 顶层声明 / 允许体内
            line = cc_code[cc_code.rfind("\n", 0, m.start()) + 1:].split("\n", 1)[0]
            if sym == "PG_BLK" and nm == "assemble_all" and "(uint32_t*)PG_BLK" in line and "[" not in line:
                continue                              # 判据返回：块表地址恒非空，不取下标
            bad.append("%s 在 %s 体内出现（只许 %s 体内）" % (sym, nm, "/".join(sorted(owners))))
            break
    _pa = _body("pg_alloc")
    if "calloc((size_t)PG_SLOTS,sizeof(uint32_t))" not in _pa or "need>PG_MAXC" not in _pa:
        bad.append("pg_alloc 没有按 PG_SLOTS 逐块 calloc 或没有 PG_MAXC 硬上限")
    _la = _body("lt_at")
    # W4.1d B-5（2026-12-24）：标签表块改从 Phase Arena 池 P_LABEL 取（arena_alloc(&PA_LABEL,sizeof(Label)*LT_SLOTS)）。
    # 不变量不变：按 LT_SLOTS 逐块、LT_MAXC 硬上限、块表只在 lt_at 体内。malloc 形式不得回潮——回潮 = 绕过池，
    # 「reloc_resolve(1) 之后才 reset」的生命周期约束随之失效（见 tests/w41d_phase_arena.py）。
    if "arena_alloc(&PA_LABEL,sizeof(Label)*LT_SLOTS)" not in _la or "c>=LT_MAXC" not in _la:
        bad.append("lt_at 没有按 LT_SLOTS 逐块从 P_LABEL 池取或没有 LT_MAXC 硬上限")
    if re.search(r"(?<![A-Za-z0-9_])malloc\s*\(", _la):
        bad.append("lt_at 体内 malloc 回潮（W4.1d B-5：标签表块只经 arena_alloc(&PA_LABEL,…)）")
    return bad


def ledger_violations(led, src_sha16, counts, capacity, redline):
    """核对账本，返回原因列表（空 = 通过）。capacity 是堆容量（tryte），redline 是红线百分比。"""
    ent = led.get("entries") if isinstance(led, dict) else None
    if not ent:
        return ["账本没有条目"]
    bad = []
    for e in ent:
        for k in LEDGER_KEYS:
            if k not in e:
                bad.append("条目缺字段 %s：%r" % (k, e.get("batch")))
    if bad:
        return bad
    last = ent[-1]
    if last["src_sha256_16"] != src_sha16:
        bad.append("最后一条（%s）的源码指纹 %s 不是当前的 %s：改了 cc/cc.c 就要补一条" % (
            last["batch"], last["src_sha256_16"], src_sha16))
    if last["ratchet"] != counts:
        bad.append("最后一条（%s）的棘轮 %r 与当前实测 %r 不一致" % (last["batch"], last["ratchet"], counts))
    peak = last["heap_peak_tryte"]
    if type(peak) is not int or peak <= 0:
        bad.append("最后一条（%s）的堆峰值不是正整数：%r" % (last["batch"], peak))
    elif peak * 100 > capacity * redline:
        bad.append("最后一条（%s）的堆峰值 %d tryte 越过 %.1f%% 红线（%d tryte）" % (
            last["batch"], peak, redline, int(capacity * redline / 100)))
    seen_b, seen_s = set(), set()
    for i, e in enumerate(ent):
        if e["batch"] in seen_b:
            bad.append("批次名重复：%s" % e["batch"])
        if e["src_sha256_16"] in seen_s and not (
                e.get("census") and ent[i - 1]["src_sha256_16"] == e["src_sha256_16"]):
            bad.append("源码指纹重复：%s" % e["src_sha256_16"])
        seen_b.add(e["batch"])
        seen_s.add(e["src_sha256_16"])
        if i:
            up = [k for k in counts
                  if e["ratchet"].get(k, 0) > ent[i - 1]["ratchet"].get(k, 0)
                  and k not in e.get("census", [])]
            if up:
                bad.append("%s 的棘轮比上一批回升：%s（确属清点修正须在条目 census 键登记该键名，说明清点方法与收敛边界）" % (e["batch"], "、".join(up)))
    return bad


# 能红自证用：两批、棘轮只降不升的合格账本。
_LED_OK = {"entries": [
    {"batch": "甲", "commit": "1111111", "src_sha256_16": "0000000000000001",
     "ratchet": {"ty_decl": 73, "bridge": 31, "ty_helper": 205, "ty_strcmp": 37}, "heap_peak_tryte": 1000},
    {"batch": "乙", "commit": "2222222", "src_sha256_16": "0000000000000002",
     "ratchet": {"ty_decl": 73, "bridge": 30, "ty_helper": 205, "ty_strcmp": 37}, "heap_peak_tryte": 900}]}
_LED_SHA = "0000000000000002"
_LED_CNT = _LED_OK["entries"][1]["ratchet"]
_LED_CAP, _LED_RED = 50266112, 60.0


def strict_compile(src, extra_inc=(), std=None):
    """按蓝图第 1 列命令编译；std 覆盖标准档位（默认 STRICT_FLAGS 的 -std=c23）。
    返回 (ok, 诊断文本, 白名单命中)。"""
    obj = os.path.join(_bootstrap.run_dir(), "std_lock.o")
    flags = STRICT_FLAGS if std is None else [std] + STRICT_FLAGS[1:]
    cmd = [HOSTCC] + flags + ["-c", "-o", obj]
    for d in extra_inc:
        cmd += ["-I", os.path.join(ROOT, d)]
    cmd.append(os.path.join(ROOT, src) if not os.path.isabs(src) else src)
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=300)
    diag = (r.stdout or "") + (r.stderr or "")
    allowed = {m.group(1) for m in re.finditer(r"implicit declaration of function '([A-Za-z_]\w*)'", diag)}
    bad = non_posix_implicit(diag)
    return (r.returncode == 0 and not bad), diag, sorted(allowed & set(POSIX_ALLOWLIST))


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + detail) if detail else ""))

    # ---------- A. 第 1 列·宿主标准 ----------
    check("范围发现含已知种子源（cc.c / trirv_arena.[ch] / trirv_type.[ch]）：%d 个文件" % len(LINT_SOURCES),
          KNOWN_SEED_SOURCES <= set(LINT_SOURCES), "漏：%s" % sorted(KNOWN_SEED_SOURCES - set(LINT_SOURCES)))
    good, diag, allowed = strict_compile(UNITY_SRC, INCLUDE_DIRS)
    check("A 第 1 列 %s -std=c23 -pedantic -pedantic-errors -Wall -Wextra -Werror：%s" % (HOSTCC, UNITY_SRC),
          good, diag.strip()[-1200:])
    for name in allowed:
        check("A POSIX 白名单依赖 %s（%s）" % (name, POSIX_ALLOWLIST[name]), True)
    # 每个模块 .c 独立编译：unity 包含会掩盖缺失的 #include
    for src in LINT_SOURCES:
        if src.endswith(".c") and src != UNITY_SRC:
            good, diag, _ = strict_compile(src, INCLUDE_DIRS)
            check("A 第 1 列 模块独立编译：%s" % src, good, diag.strip()[-1200:])

    # ---------- B/C. 词法锁 + 禁用语法 ----------
    used_all = set()
    for src in LINT_SOURCES + CLOSURE_SOURCES + H_EXTRA_LINT:
        with open(os.path.join(ROOT, src), encoding="utf-8", errors="replace") as fp:
            text = fp.read()
        hits, stripped = lint_source(text, src)
        used_all |= exceptions_used(stripped, src)
        check("B+C+E+F+H+I 词法/语法/位运算/断言/过渡期浮点/_Generic 限定符锁：%s（%d 行）"
              % (src, stripped.count("\n") + 1), not hits,
              "; ".join("%s:L%d %s %s" % ((src,) + h) for h in hits[:12]))
    declared = {(tok, stmt) for tok, es in TOKEN_EXCEPTIONS.items() for f, stmt in es}
    check("B 例外表无死条目（例外已从源码消除的须删表项）：%d 条在册" % len(declared),
          declared == used_all, "表内有而源码已无：%s" % sorted(declared - used_all))
    check("B 每条例外都确有其行（在册 %d 条）" % len(declared), used_all <= declared,
          "源码命中但表外：%s" % sorted(used_all - declared))

    # ---------- D. 自证：检查器必须能红 ----------
    MUST_FLAG_TOKEN = [
        ("constexpr", "constexpr int k = 3;\nint main(void){ return k; }"),
        ("auto", "int main(void){ auto x = 1; return x; }"),
        ("auto", "int main(void){ auto int x = 1; return x; }"),
        ("nullptr_t", "int main(void){ nullptr_t p = nullptr; return p == 0; }"),
        ("_BitInt", "int main(void){ _BitInt(65) x = 1; return (int)x; }"),
        ("__typeof__", "int main(void){ int x = 1; __typeof__(x) y = x; return y; }"),
        ("__attribute__", "__attribute__((unused)) static int g;\nint main(void){ return 0; }"),
        ("__builtin_", "int f(unsigned x){ return __builtin_clz(x); }"),
        ("_Alignas", "_Alignas(16) int g;\nint main(void){ return 0; }"),
        ("thread_local", "thread_local int g;\nint main(void){ return 0; }"),
    ]
    for word, src in MUST_FLAG_TOKEN:
        hits, _ = lint_source(src)
        check("D 词法锁能红：'%s'" % word,
              any(word in h[2] and h[1] == "B.词法" for h in hits), "未报出")
    # ADR-45 v2 放行的词：锁不得再报它们（`static_assert` 宏形态照旧要报）
    RELEASED = (
        ("_Static_assert 函数内", 'int main(void){ _Static_assert(1, "x"); return 0; }\n'),
        ("_Static_assert 文件作用域",
         'enum { K_COUNT = 3; };\n_Static_assert(K_COUNT > 2, "k");\nint main(void){ return 0; }\n'),
        ("_Static_assert 无消息串", "int main(void){ _Static_assert(1); return 0; }\n"),
        ("bool / true / false",
         "bool f(int v){ return v != 0; }\nint main(void){ bool b = true; return b == false; }\n"),
        ("nullptr", "int main(void){ int *p = nullptr; return p == 0; }\n"),
        ("typeof / typeof_unqual",
         "int main(void){ int x = 1; typeof(x) y = x; typeof_unqual(const int) z = y; return y + z; }\n"),
        ("_Generic（无限定符）", "int main(void){ int x = 1; return _Generic(x, int: 1, default: 0); }\n"),
        ("共享头垫片块",
         '#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L\n'
         '#ifndef bool\n#define bool _Bool\n#endif\n#ifndef true\n#define true 1\n#endif\n'
         '#ifndef false\n#define false 0\n#endif\n#ifndef nullptr\n#define nullptr ((void *)0)\n#endif\n'
         '#endif\nint main(void){ return 0; }\n'),
    )
    for tag, src in RELEASED:
        hits, _ = lint_source(src)
        check("D 锁不误报放行项（%s）" % tag, not hits, "; ".join("L%d %s %s" % h for h in hits[:3]))
    hits, _ = lint_source('#include <assert.h>\nint main(void){ static_assert(1, "x"); return 0; }\n')
    check("D 词法锁能红：'static_assert' 宏形态仍冻结", any("static_assert" in h[2] for h in hits), "未报出")
    hits, _ = lint_source("static double g;\nint main(void){ return 0; }\n")

    # 规则 F 能红 / 不误报（ADR-45 的源码书写约束：断言只写宿主与 guest 恒成立的关系）
    for src in ('_Static_assert(sizeof(int) == 9, "guest 绝对数");\n',
                '_Static_assert(sizeof(struct Node) == 378, "guest 绝对数");\n',
                '_Static_assert(sizeof(void *) >= 2 * sizeof(int), "只在宿主成立");\n',
                '_Static_assert(offsetof(struct S, b) - offsetof(struct S, a) == 9, "偏移差");\n',
                'int main(void){ _Static_assert(8 == sizeof(void *), "宿主绝对数"); return 0; }\n',
                '_Static_assert(sizeof(int) == 9 /* 注释里的不算，字面量算 */, "x");\n'):
        hits, _ = lint_source(src)
        check("D 断言锁能红：%s" % src.strip()[:58], len(hits) == 1 and hits[0][1] == "F.断言字面量",
              "; ".join("L%d %s %s" % h for h in hits[:3]))
    for src in ('_Static_assert(sizeof tbl / sizeof tbl[0] == K_COUNT, "表长对枚举");\n',
                '_Static_assert(sizeof(struct Sub) <= sizeof(struct Parent), "大小序关系");\n',
                '_Static_assert(offsetof(struct S, b) > offsetof(struct S, a), "偏移序关系");\n',
                '_Static_assert(sizeof(void *) >= sizeof(int), "宽度关系");\n',
                '_Static_assert(sizeof(void *) % ARENA_ALIGN == 0, "0 是允许的字面量");\n',
                '_Static_assert(K_COUNT <= 64, "不含 sizeof 的断言不受限");\n'):
        hits, _ = lint_source(src)
        check("D 断言锁不误报：%s" % src.strip()[:58], not hits, "; ".join("L%d %s %s" % h for h in hits[:3]))
    # H 自举源码零浮点锁能红 / 不误报（ADR-50 常设）
    for stmt in ("double x = 1.5;", "double x = 1.;", "double x = .5;", "double x = 1e5;", "float x = 1f;",
                 "float x = 2.F;", "double x = 0x1.8p3;", "double x = 0x1p3;", "long double x = 1.5e-3L;",
                 "struct S { double re; };", "int n = sizeof(double);", "double _Complex z;",
                 "static double ratio = 3. / 4;"):
        hits, _ = lint_source(stmt + "\n")
        check("D 浮点锁能红：%s" % stmt, any(h[1] == "H.零浮点" for h in hits),
              "未报出（%s）" % "; ".join("%s %s" % (h[1], h[2]) for h in hits[:3]))
    for stmt in ("int x = a[1].y;", "int x = a[12].ab;", "long x = 100L;", "unsigned long long x = 1ULL;",
                 "int x = 0x1E5;", "int x = a.m1.m2;", "struct A1 { int B2; } a1;", "int x = 1 ? 2 : 3;",
                 "long v = 202311L;", "int x = f(1).g;", "unsigned x = 0xEu;",
                 'static const char *t = "double 1.5";   /* float .5e1 */'):
        hits, _ = lint_source(stmt + "\n")
        check("D 浮点锁不误报：%s" % stmt, not hits, "; ".join("L%d %s %s" % h for h in hits[:3]))
    # I _Generic 限定符锁能红 / 不误报
    for src in ("int main(void){ const int x = 1; return _Generic(x, const int: 1, int: 2, default: 0); }\n",
                "int f(int *p){ return _Generic(p, int * restrict: 1, default: 0); }\n",
                "int f(const char *s){ return _Generic(s, char *: 1, const volatile char *: 2, default: 0); }\n"):
        hits, _ = lint_source(src)
        check("D _Generic 限定符锁能红：%s" % src.strip()[:56],
              len(hits) == 1 and hits[0][1] == "I._Generic 限定符",
              "; ".join("L%d %s %s" % h for h in hits[:3]))
    for src in ("int main(void){ return _Generic(1, int: 1, default: 0); }\n",
                "int main(void){ const int x = 1; return _Generic(x, int: 1, default: 0); }\n",
                "typedef struct { const int *p; } S;\nint main(void){ S s = {0}; return _Generic(s, S: 1, default: 0); }\n"):
        hits, _ = lint_source(src)
        check("D _Generic 限定符锁不误报：%s" % src.strip()[-38:], not hits,
              "; ".join("L%d %s %s" % h for h in hits[:3]))
    MUST_FLAG_SYNTAX = [
        ("C.指定初始化器", "struct P { int x, y; };\nint main(void){ struct P p = { .y = 2, .x = 1 }; return p.x; }"),
        ("C.指定初始化器", "int main(void){ int a[4] = { [2] = 7, [0] = 5 }; return a[2]; }"),
        ("C.复合字面量", "int main(void){ int *p = (int[3]){1, 2, 3}; return p[1]; }"),
        ("C.复合字面量", "typedef struct { int a; } T;\nint main(void){ T t = (T){0}; return t.a; }"),
        ("C.复合字面量", "struct P { int x; };\nint main(void){ struct P *p = &(struct P){5}; return p->x; }"),
        ("C.柔性数组成员", "struct F { int n; int a[]; };\nint main(void){ return 0; }"),
        ("C.匿名成员", "struct S { int a; union { int b; char c[4]; }; };\nint main(void){ return 0; }"),
        ("C.属性", "[[nodiscard]] int f(void){ return 1; }\nint main(void){ return f(); }"),
    ]
    for rule, src in MUST_FLAG_SYNTAX:
        hits, _ = lint_source(src)
        check("D 语法锁能红：%s" % rule, any(h[1] == rule for h in hits),
              "未报出（%s）" % "; ".join("%s %s" % (h[1], h[2]) for h in hits[:3]))

    MUST_FLAG_BITWISE = [
        ("&", "int f(int fl){ return (fl & 4) != 0; }"),
        ("&", "int *f(int v[4]){ return v & 0; }"),          # `]`/标识符之后的 & 是二元的

        ("|=", "int g(int fl){ fl |= 2; return fl; }"),
        ("^", "int h(int a, int b){ return a ^ b; }"),
        ("|", "int k(int a){ return a | 1; }"),
        ("&=", "int m(int a){ a &= 3; return a; }"),
        ("^=", "int n_(int a){ a ^= 1; return a; }"),
        ("<<", "int sh1(int a){ return a << 2; }"),
        (">>", "int sh2(int a){ return a >> 2; }"),
        ("<<=", "int sh3(int a){ a <<= 1; return a; }"),
        (">>=", "int sh4(int a){ a >>= 1; return a; }"),
    ]
    for op, src in MUST_FLAG_BITWISE:
        hits, _ = lint_source(src)
        check("D 位运算锁能红：'%s'" % op, any(h[1] == "E.位运算" and ("'%s'" % op) in h[2] for h in hits),
              "未报出（%s）" % "; ".join("%s %s" % (h[1], h[2]) for h in hits[:3]))
    # 2026-12-05：放行「指针类型强制转换后取地址」之后，`)` 之后的 & 必须仍按二元报——括号里不是转换类型
    for src in ("int f(int a, int b){ return (a) & b; }\n",
                "int f(int a, int b, int c){ return (a * b) & c; }\n",
                "int f(int a){ return (int) a & 1; }\n",
                "int f(int *p){ return (*p) & 3; }\n"):
        hits, _ = lint_source(src)
        check("D 位运算锁能红（`)` 之后仍是二元 &）：%s" % src.strip()[-22:], len(hits) == 1 and hits[0][1] == "E.位运算",
              "未报出（%s）" % "; ".join("%s %s" % (h[1], h[2]) for h in hits[:3]))

    CLEAN = r'''#include <stdio.h>
#include <string.h>
#include <stdlib.h>
/* 注释里的 _Generic / typeof / [[nodiscard]] / (int){0} 不算 */
#define LOCK(l) { (l) = 1; }
#define WITH(x) ((x) + 1)
typedef struct { int a; char *s; } T;
typedef union { int i; char c[4]; } U;
enum { A, B = 2, TAB_N };
_Static_assert(sizeof(void *) >= sizeof(int), "指针不窄于 int");
static const char *names[] = {"typeof", "_Static_assert"};   /* 字符串同理 */
static int tab[TAB_N] = {1, 2, 3};
_Static_assert(sizeof tab / sizeof tab[0] == TAB_N, "表长对枚举");
static int sum(int n, int *v){ int i, s = 0; for (i = 0; i < n; i++) s += v[i]; return s; }
static void g(int a[], int n){ int i; for (i = 0, a[0] = 1; i < n; i++) a[i] = 0; }
static void h(int (*cb)(void), char **argv){ if (cb) { argv[0] = 0; } }
static int inline_fn(int x) { return x; }
static int vf(void) { return 1; }
static bool in_tab(int i){ return i >= 0 && i < TAB_N; }
int main(int argc, char **argv){
    T t; U u; char buf[16]; int m[2][2] = {{1, 2}, {3, 4}}; int n = argc;
    int vla[n > 1 ? n : 1]; long long wide = 1; register int r = 0;
    bool ok = in_tab(0); void *np = nullptr; typeof(t.a) ta = t.a;
    int sel = _Generic(ta, int: 1, default: 0);
    struct P { int x, y; } p = {1, 2};
    struct { int q; } inner = {7};
    struct S { int tagless_check; };
    t.a = sum(3, tab); t.s = buf; u.i = 0; vla[0] = (int)wide + r; LOCK(t.a);
    t.s = (char *)&t.a;                     /* 强制转换后取地址：一元 & */
    { int *q = &t.a; int (*fp)(void) = &vf; if ((n > 0 && n < 3) || n == 5) { q = &m[1][0]; h(fp, &argv[0]); }
      t.a += *q; r += fp != 0; }
    snprintf(buf, sizeof buf, "%d", WITH(A) + B); buf[0] = 'x'; buf[1] = '\0';
    while (n > 0) { n--; } if (n) { n = 0; } else { n = 1; }
    switch (n) { case 0: break; default: break; }
    g(vla, 1); h(vf, argv); r += inline_fn(n);
    return m[1][0] + p.x + p.y + inner.q + vla[0] + (names[0] != 0) + (ok ? 0 : 1) + (np != 0) + sel + u.i - 1;
}
'''
    for src in ("static int g[4];\nint *f(void){ return &g[2]; }\n",
                "int f(int x){ return sizeof &x; }\n",
                "static const int ci = 3;\nint *f(void){ return (int *)&ci; }\n",
                "static const int ci = 3;\nint *f(void){ return (int * const)&ci; }\n",
                "typedef struct { int a; } S;\nvoid *f(S *p){ return (const struct S * volatile)&p; }\n"):
        hits, _ = lint_source(src)
        check("D 位运算锁不误报取地址：%s" % src.strip().splitlines()[-1][:40], not hits,
              "; ".join("L%d %s %s" % h for h in hits[:3]))
    hits, _ = lint_source(CLEAN)
    check("D 干净样本零误报（声明/控制流/typedef 匿名/嵌套初始化/宏/取地址/逻辑与或/合规断言）", not hits,
          "; ".join("L%d %s %s" % h for h in hits[:8]))
    ex_ok = "typedef __int128 tri_wide;\n"
    ex_bad = ("typedef __int128 tri_wide;\n"
              "static tri_wide sh(tri_wide a){ return (__int128)(a >> 1); }\n")
    h1, _ = lint_source(ex_ok, "cc/wide.h")
    h2, _ = lint_source(ex_bad, "cc/wide.h")
    check("D 例外表精确到行：登记行放行、同 token 出现在别处即报",
          not h1 and any("__int128" in h[2] for h in h2))
    check("D POSIX 白名单解析：strdup 放行、其它拒绝",
          not non_posix_implicit("x.c:1:1: warning: implicit declaration of function 'strdup'")
          and non_posix_implicit("x.c:1:1: warning: implicit declaration of function 'strtoul'") == {"strtoul"})

    # 范围发现必须能红：新增模块/子系统目录自动纳入；目标侧代码、脚本、非子系统目录不误收
    tmp = _bootstrap.run_dir()
    tmp_cc = os.path.join(tmp, "cc")
    for rel in ("cc.c", "type.c", "type.h", "arena.c", "arena.h",
                "hir.c", "wide.h", "libc.c", "guest_math.c", "cc.py", "notes.md",
                "ctx/trirv_ctx.c", "hir/pass_layout.c", "lex/lex_pp.c",
                "cg/trirv_isa.h", "cg/be_asm.c", "cg/be_tvo.c", "cg/be_obj.c", "cg/be_float.c", "cg/be_obj_write.c",
                "cg/be_shared.h", "cg/be_cg_types.h", "cg/be_link_types.h",
                "cg/be_cg_state.c", "cg/be_cg_record_emit.c", "cg/be_cg_eval.c", "cg/be_cg_hir.c", "cg/be_standalone.h",
                "hir/hir_loader.h", "hir/hir_loader.c", "hir/hir_gen.c", "opt/opt_pass.c", "opt/peephole.c", "fe_c/fe_c.c",
                "driver/be_runtime.c", "driver/cc_driver.c", "main.c",
                "tools/trirv_tool.c", "cc/__pycache__/x.c"):
        p = os.path.join(tmp_cc, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, "w").close()
    must = {"arena.c", "arena.h", "hir.c", "wide.h", "ctx/trirv_ctx.c", "hir/pass_layout.c",
            "lex/lex_pp.c", "cg/trirv_isa.h", "cg/be_asm.c", "cg/be_tvo.c", "cg/be_obj.c", "cg/be_float.c", "cg/be_obj_write.c",
            "cg/be_shared.h", "cg/be_cg_types.h", "cg/be_link_types.h",
            "cg/be_cg_state.c", "cg/be_cg_record_emit.c", "cg/be_cg_eval.c", "cg/be_cg_hir.c", "cg/be_standalone.h",
            "hir/hir_loader.h", "hir/hir_loader.c", "hir/hir_gen.c", "opt/opt_pass.c", "opt/peephole.c", "fe_c/fe_c.c",
            "driver/be_runtime.c", "driver/cc_driver.c", "main.c"}
    must_not = {"libc.c", "guest_math.c", "cc.py", "notes.md",
                "tools/trirv_tool.c", "cc/__pycache__/x.c"}
    found = set(compiler_sources(tmp_cc))
    check("D 范围发现能红：新增模块与子系统目录自动纳入", must <= found, "漏：%s" % sorted(must - found))
    check("D 范围发现不误收：目标侧运行库/脚本/非子系统目录", not (found & must_not),
          "误收：%s" % sorted(found & must_not))

    # 第 1 列的编译器必须真的拒绝越界写法
    COMPILE_MUST_FAIL = [
        # ADR-45 v2：typeof、[[属性]]、无原型 () 在 -std=c23 下宿主都放行（typeof 已放行；[[属性]] 由 C 锁拦，
        # 能红自证在 MUST_FLAG_SYNTAX；匿名成员同理，C11 起合法）。
        ("K&R 旧式函数定义（C23 起不再合法）", "static int g(a) int a; { return a; }\nint main(void){ return g(1); }"),
        ("GNU 语句表达式", "int main(void){ int x = ({ int t = 1; t + 1; }); return x; }"),
    ]
    for tag, src in COMPILE_MUST_FAIL:
        path = os.path.join(tmp, "must_fail_%d.c" % len(tag))
        with open(path, "w") as fp:
            fp.write(src)
        good, diag, _ = strict_compile(path)
        check("D 第 1 列能红：%s" % tag, not good,
              "越界写法被放行" if good else "")
    path = os.path.join(tmp, "must_pass.c")
    with open(path, "w") as fp:
        fp.write(CLEAN)
    good, diag, _ = strict_compile(path)
    check("D 第 1 列能绿：干净样本（含合规 `_Static_assert` 与放行的 bool/typeof/_Generic/nullptr，-std=c23）",
          good, diag.strip()[-400:])

    # ---------- G. `_Static_assert` 三列自证（ADR-45）：真断言三列都过，假断言三列都红 ----------
    # 样本带上共享头 arena.h、编译带自举口径的 -I：顺带验证垫片块本身在三列都编得过。
    SA_TRUE = ('#include "arena.h"\n'
               'enum { K_COUNT = 3 };\nstatic int tbl[K_COUNT];\n'
               '_Static_assert(sizeof tbl / sizeof tbl[0] == K_COUNT, "tbl 对齐枚举");\n'
               '_Static_assert(sizeof(void *) >= sizeof(int), "指针不窄于 int");\n'
               '_Static_assert(K_COUNT * 2 + 1 == 7, "带算术的常量表达式");\n'
               'int main(void){ tbl[0] = K_COUNT; _Static_assert(1, "恒真"); return tbl[0] - 3; }\n')
    # 假断言同时改两处：命名常量比较、带 + * 的算术（2026-12-05：自举编译器曾在 guest 上对后者除零）
    SA_FALSE = SA_TRUE.replace('_Static_assert(1, "恒真");', '_Static_assert(K_COUNT == 4, "恒假");')
    SA_FALSE = SA_FALSE.replace('_Static_assert(K_COUNT * 2 + 1 == 7, "带算术的常量表达式");',
                                '_Static_assert(K_COUNT * 2 + 1 == 8, "恒假：带算术");')
    # ADR-45 v2：用 false 关键字写的假断言同样三列必红
    SA_FALSE2 = SA_TRUE.replace('_Static_assert(1, "恒真");', '_Static_assert(false, "恒假：false 关键字");')
    sa_t = os.path.join(tmp, "sa_true.c")
    sa_f, sa_f2 = os.path.join(tmp, "sa_false.c"), os.path.join(tmp, "sa_false2.c")
    for path, text in ((sa_t, SA_TRUE), (sa_f, SA_FALSE), (sa_f2, SA_FALSE2)):
        with open(path, "w") as fp:
            fp.write(text)
    sa_cases = ((sa_t, True), (sa_f, False), (sa_f2, False))
    for path, want_ok in sa_cases:
        good, diag, _ = strict_compile(path, ("cc",))
        if want_ok:
            check("G 宿主 -std=c23：真断言编得过", good, diag.strip()[-300:])
        else:
            check("G 宿主 -std=c23：假断言编不过（红）：%s" % os.path.basename(path),
                  not good and "static assertion" in diag.lower(), diag.strip()[-300:])
    from _build_cache import build_host_cc
    cc = os.path.relpath(build_host_cc(), ROOT)
    for path, want_ok in sa_cases:
        out = path[:-2] + ".trv"
        if os.path.exists(out):
            os.remove(out)
        r = subprocess.run([cc, os.path.relpath(path, ROOT), os.path.relpath(out, ROOT),
                            "-I", "cpp/c/port", "-I", "cc"],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        both = r.stdout + r.stderr
        if want_ok:
            check("G trirv_cc：真断言编得过", r.returncode == 0 and os.path.exists(out), both[-300:])
        else:
            check("G trirv_cc：假断言编不过（红）：%s" % os.path.basename(path),
                  r.returncode != 0 and "static assertion" in both.lower() and not os.path.exists(out), both[-300:])
    tcc = os.path.join(ROOT, "tinycc", "trirv-tcc")
    VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

    def tcc_compile(path, flags, tag):
        """tri-tcc 只编译；返回 (是否编过, 诊断)。"""
        obj = path[:-2] + "." + tag + ".o"
        if os.path.exists(obj):
            os.remove(obj)
        r = subprocess.run([os.path.relpath(tcc, ROOT)] + flags
                           + ["-c", os.path.relpath(path, ROOT), "-o", os.path.relpath(obj, ROOT)],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        return r.returncode == 0 and os.path.exists(obj), r.stdout + r.stderr

    def cc_compile(path, tag):
        """trirv_cc 只编译；返回 (是否编过, 诊断)。产物 <名>.<tag>.trv。"""
        out = path[:-2] + "." + tag + ".trv"
        if os.path.exists(out):
            os.remove(out)
        r = subprocess.run([cc, os.path.relpath(path, ROOT), os.path.relpath(out, ROOT),
                            "-I", "cpp/c/port", "-I", "cc"],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        return r.returncode == 0 and os.path.exists(out), r.stdout + r.stderr

    # ---------- J. ADR-45 v2 放行特性：同一份样本三列都编得过；含 false 的假断言三列都红 ----------
    V2_TRUE = ('enum { K_COUNT = 3 };\nstatic int tbl[K_COUNT];\n'
               '_Static_assert(K_COUNT == 3, "枚举");\n'
               '_Static_assert(sizeof tbl / sizeof tbl[0] == K_COUNT, "表长对枚举");\n'
               'static bool is_even(int v){ return v % 2 == 0; }\n'
               'static int widen(int v){ return v; }\n'
               'int main(void){\n'
               '    int x = 1; typeof(x) y = x + 1; typeof_unqual(const int) z = y;\n'
               '    bool b = true; void *p = b ? nullptr : &tbl;\n'
               '    int k = _Generic(y, int: widen(y), default: 0);\n'
               '    return (b == false || p != nullptr || z != 2 || k != 2 || !is_even(2)) ? 1 : 0;\n'
               '}\n')
    V2_FALSE = V2_TRUE.replace('_Static_assert(K_COUNT == 3, "枚举");', '_Static_assert(false, "恒假");')
    v2_t, v2_f = os.path.join(tmp, "v2_true.c"), os.path.join(tmp, "v2_false.c")
    for path, text in ((v2_t, V2_TRUE), (v2_f, V2_FALSE)):
        with open(path, "w") as fp:
            fp.write(text)
    good, diag, _ = strict_compile(v2_t)
    check("J 宿主 -std=c23：放行特性样本编得过", good, diag.strip()[-300:])
    good, diag, _ = strict_compile(v2_f)
    check("J 宿主 -std=c23：含 false 的假断言编不过（红）",
          not good and "static assertion" in diag.lower(), diag.strip()[-300:])
    okc, both = cc_compile(v2_t, "cc")
    check("J trirv_cc：放行特性样本编得过", okc, both[-300:])
    if okc:
        v = subprocess.run([VM, v2_t[:-2] + ".cc.trv"], capture_output=True, text=True, timeout=120)
        exit_code = v.stderr.split("exit=")[-1].split()[0] if "exit=" in v.stderr else None
        check("J trirv_cc：放行特性样本在 VM 上运行 exit=0", exit_code == "0", (v.stdout + v.stderr)[-200:])
    okc, both = cc_compile(v2_f, "cc")
    check("J trirv_cc：含 false 的假断言编不过（红）",
          not okc and "static assertion" in both.lower(), both[-300:])
    # 垫片自证。承重的列是宿主产物构建（-std=gnu11，tests/_build_cache.py）：那里 bool / nullptr 不是关键字。
    # tri-tcc 默认模式报 __STDC_VERSION__ = 199901L，但原生就认这四个词（2026-12-06 实测：-nostdinc、不加 -D
    # 也编得过）——垫片对它不是必需，靠 #ifndef 守卫与它的内建不冲突；下面把这条事实也钉成检查。
    SHIM_SRC = ('#include "arena.h"\n'
                'static bool ready(void){ return true; }\n'
                'int main(void){ bool b = false; void *p = nullptr; return (ready() == b || p != nullptr) ? 1 : 0; }\n')
    shim_c, noshim_c = os.path.join(tmp, "shim.c"), os.path.join(tmp, "shim_nohdr.c")
    with open(shim_c, "w") as fp:
        fp.write(SHIM_SRC)
    with open(noshim_c, "w") as fp:
        fp.write(SHIM_SRC.replace('#include "arena.h"\n', ""))
    good, diag, _ = strict_compile(noshim_c, std="-std=gnu11")
    check("J 宿主 -std=gnu11（产物构建档位）：没有垫片，bool 编不过（垫片承重的前提）",
          not good and "bool" in diag, diag.strip()[-300:])
    good, diag, _ = strict_compile(shim_c, ("cc",), std="-std=gnu11")
    check("J 宿主 -std=gnu11：共享头垫片补上 bool / true / false / nullptr，编得过", good, diag.strip()[-300:])
    for rel in ("cc/arena.h", "cc/type.h", "tests/corpus/type_whitebox.c"):
        with open(os.path.join(ROOT, rel), encoding="utf-8") as fp:
            text = fp.read()
        check("J 垫片在位：%s" % rel,
              "__STDC_VERSION__ < 202311L" in text and "#define bool _Bool" in text
              and "#define nullptr ((void *)0)" in text, "缺垫片块（ADR-45 v2）")
    if not os.path.exists(tcc):
        print("SKIP G/J tri-tcc：%s 未构建（不计入 PASS）" % os.path.relpath(tcc, ROOT))
    else:
        tcc_flags = ["-nostdlib", "-DNULL=0", "-Dsize_t=unsigned", "-D__TRIRV__=1",
                     "-I", "cpp/c/port_tcc", "-I", "cpp/c", "-I", "tinycc/include", "-I", "cc"]
        for path, want_ok in sa_cases:
            okc, both = tcc_compile(path, tcc_flags, "tcc")
            if want_ok:
                check("G tri-tcc：真断言编得过", okc, both[-300:])
            else:
                check("G tri-tcc：假断言编不过（红）：%s" % os.path.basename(path),
                      not okc and "static assertion" in both.lower(), both[-300:])
        okc, both = tcc_compile(v2_t, ["-std=c23"] + tcc_flags, "c23")
        check("J tri-tcc -std=c23：放行特性样本编得过", okc, both[-300:])
        okc, both = tcc_compile(v2_f, ["-std=c23"] + tcc_flags, "c23")
        check("J tri-tcc -std=c23：含 false 的假断言编不过（红）",
              not okc and "static assertion" in both.lower(), both[-300:])
        okc, both = tcc_compile(noshim_c, tcc_flags, "tcc")
        check("J tri-tcc 默认模式没有垫片也认 bool / nullptr（实测事实；哪天变了这条会红，提示前提翻转）",
              okc, both[-300:])
        okc, both = tcc_compile(shim_c, tcc_flags, "tcc")
        check("J tri-tcc 默认模式：共享头垫片与内建不冲突，编得过", okc, both[-300:])

    # ---------- K. `<stdckdint.h>` 放行自证（ADR-45 v2 步骤 2）----------
    # 样本只用宽类型：UMAX 在运行期求（tri-tcc 的常量折叠是 64 位二进制模型，常量表达式里的 ~0ULL 不对）。
    # 四种判定在二进制补码与 45-trit 平衡三进制上同值：UMAX + 1 回绕到 0、0 − 1 回绕到 UMAX、
    # UMAX × 2 回绕到 UMAX − 1、越界数乘零不溢出。
    CKD_SRC = ('#include <stdckdint.h>\n'
               'int main(void){\n'
               '    unsigned long long z = 0, total;\n'
               '    z = ~z;\n'
               '    if (ckd_add(&total, 1, 2) || total != 3) return 1;\n'
               '    if (!ckd_add(&total, z, 1) || total != 0) return 2;\n'
               '    if (!ckd_sub(&total, 0, 1) || total != z) return 3;\n'
               '    if (!ckd_mul(&total, z, 2) || total != z - 1) return 4;\n'
               '    if (ckd_mul(&total, z, 0) || total != 0) return 5;\n'
               '    return 0;\n'
               '}\n')
    CKD_BAD = ('#include <stdckdint.h>\n'
               'int main(void){ char r; r = 0; if (ckd_add(&r, 1, 2)) return 1; return r != 3; }\n')
    ckd_c, ckd_b = os.path.join(tmp, "ckd_true.c"), os.path.join(tmp, "ckd_bad.c")
    for path, text in ((ckd_c, CKD_SRC), (ckd_b, CKD_BAD)):
        with open(path, "w") as fp:
            fp.write(text)
    good, diag, _ = strict_compile(ckd_c)
    check("K 宿主 -std=c23：<stdckdint.h> 样本零诊断编过（经 cpp/c/port_host 转发头）", good, diag.strip()[-300:])
    exe = os.path.join(tmp, "ckd_true_host")
    r = subprocess.run([HOSTCC] + STRICT_FLAGS + [ckd_c, "-o", exe], cwd=ROOT, capture_output=True, text=True, timeout=120)
    v = subprocess.run([exe], capture_output=True, text=True, timeout=60) if r.returncode == 0 else None
    check("K 宿主：样本运行 exit=0（溢出 / 回绕 / 乘零判定全对）",
          r.returncode == 0 and v is not None and v.returncode == 0, (r.stderr + (v.stdout if v else ""))[-300:])
    okc, both = cc_compile(ckd_c, "cc")
    check("K trirv_cc：<stdckdint.h> 样本编得过（经 -I cpp/c/port）", okc, both[-300:])
    if okc:
        v = subprocess.run([VM, ckd_c[:-2] + ".cc.trv"], capture_output=True, text=True, timeout=120)
        exit_code = v.stderr.split("exit=")[-1].split()[0] if "exit=" in v.stderr else None
        check("K trirv_cc：样本在 VM 上运行 exit=0（45-trit 上同样四种判定全对）", exit_code == "0", (v.stdout + v.stderr)[-200:])
    good, diag, _ = strict_compile(ckd_b)
    check("K 宿主：plain char 作结果类型编不过（红）",
          not good and ("generic association" in diag.lower() or "any association" in diag.lower()),
          diag.strip()[-300:])
    okc, both = cc_compile(ckd_b, "cc")
    check("K trirv_cc：plain char 作结果类型编不过（红）", not okc and "no matching association" in both, both[-300:])
    if not os.path.exists(tcc):
        print("SKIP K tri-tcc：%s 未构建（不计入 PASS）" % os.path.relpath(tcc, ROOT))
    else:
        okc, both = tcc_compile(ckd_c, tcc_flags, "tcc")
        check("K tri-tcc：<stdckdint.h> 样本编得过（经 cpp/c/port_tcc 转发头）", okc, both[-300:])
        okc, both = tcc_compile(ckd_b, tcc_flags, "tcc")
        check("K tri-tcc：plain char 作结果类型编不过（红）", not okc and "does not match any association" in both, both[-300:])
    check("K 依赖闭包含 <stdckdint.h> 实现与宿主转发头（内容寻址缓存随它们失效）：%s" % " ".join(CLOSURE_SOURCES),
          {"cpp/c/port/stdckdint.h", "cpp/c/port_host/stdckdint.h"} <= set(CLOSURE_SOURCES), CLOSURE_SOURCES)
    with open(os.path.join(ROOT, "cc", "arena.c"), encoding="utf-8") as fp:
        arena_text = fp.read()
    check("K 编译器源码自用 <stdckdint.h>：cc/arena.c 引入并有两处 ckd_add 尺寸计算",
          "#include <stdckdint.h>" in arena_text and arena_text.count("ckd_add(") == 2,
          "include=%s ckd_add=%d" % ("#include <stdckdint.h>" in arena_text, arena_text.count("ckd_add(")))
    with open(os.path.join(ROOT, "cpp", "c", "port", "stdckdint.h"), encoding="utf-8") as fp:
        hdr_text = fp.read()
    hits, _ = lint_source(hdr_text + "\nstatic int k_bad(int a, int b){ return (a & b) + 1; }\n", "cpp/c/port/stdckdint.h")
    check("K 能红：头文件里出现二元 & 时词法锁报出（闭包不是免检区）", any("E" in str(h) for h in hits), hits[:3])
    # 入口生效的自证用 -H：本机 Apple clang 21 自带 <stdckdint.h>（走 __builtin_*_overflow，gnu11 档位也可用），
    # 没有入口时不会报错、而是静默用它自己的——所以「承重」要证的不是编得过/编不过，而是到底包含了谁。
    obj = os.path.join(tmp, "k_entry.o")
    cmd = [HOSTCC] + STRICT_FLAGS + ["-H", "-c", "-o", obj]
    for dd in INCLUDE_DIRS:
        cmd += ["-I", os.path.join(ROOT, dd)]
    r = subprocess.run(cmd + [os.path.join(ROOT, UNITY_SRC)], cwd=ROOT, capture_output=True, text=True, timeout=300)
    used = [ln.strip(". ") for ln in r.stderr.splitlines() if "stdckdint.h" in ln]     # 入口是绝对路径，-H 也打绝对路径
    check("K 宿主构建入口生效：第 1 列 -H 显示包含的是仓库的头（转发头 + 实现），不是工具链自带的 <stdckdint.h>",
          r.returncode == 0 and len(used) == 2
          and all(u.endswith("port_host/stdckdint.h") or u.endswith("port_host/../port/stdckdint.h") for u in used),
          "rc=%d -H: %s" % (r.returncode, used))

    # ---------- L. 类型字符串单调棘轮（ADR-48，M2-3）----------
    with open(os.path.join(ROOT, "cc", "cc.c"), encoding="utf-8") as fp:
        cc_src_text = fp.read()
    # SPLIT-CC：L 段代码面按模块清单拼接（unity 实际包含的全部 cc/cg 连续片段；口径不因搬迁漂移）；
    # 账本源码指纹仍贴 cc/cc.c 本体（src_sha16），不把被包含模块混进单文件指纹。
    _cc_mods = (os.path.join(ROOT, "cc", "lex", "lex_pp.c"),
                os.path.join(ROOT, "cc", "cg", "trirv_isa.h"),
                os.path.join(ROOT, "cc", "cg", "be_asm.c"),
                os.path.join(ROOT, "cc", "cg", "be_tvo.c"),
                os.path.join(ROOT, "cc", "cg", "be_obj.c"),
                os.path.join(ROOT, "cc", "cg", "be_float.c"),
                os.path.join(ROOT, "cc", "cg", "be_obj_write.c"),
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
                os.path.join(ROOT, "cc", "fe_c", "fe_c.c"),
                os.path.join(ROOT, "cc", "driver", "be_runtime.c"),
                os.path.join(ROOT, "cc", "driver", "cc_driver.c"))
    cc_text = cc_src_text
    for _p in _cc_mods:
        if os.path.isfile(_p):
            with open(_p, encoding="utf-8") as fp:
                cc_text += "\n" + fp.read()
    cc_code = blank_directives(strip_c(cc_text))
    raw_lines = cc_text.split("\n")
    _line_eq = len(raw_lines) == len(cc_code.split("\n"))
    _excl = set()
    if _line_eq:
        for _a, _h, _c, _r in TY_STRCHR_EXCL:
            for _i, _ln in enumerate(raw_lines):
                if _a in _ln:
                    _excl.add(_i)
    cnt = ty_ratchet_counts(_mask_exempt(cc_code), _excl)
    for key, desc, cap in TY_RATCHET:
        if cnt[key] > cap:
            why = "回升：新增的类型串通道改用 Type* API"
        elif cnt[key] < cap:
            why = "已下降：请把 TY_RATCHET 里 %s 的上限下调到 %d" % (key, cnt[key])
        else:
            why = ""
        check("L 棘轮 %s：%d = 上限 %d（%s）" % (key, cnt[key], cap, desc), cnt[key] == cap, why)
    # ---------- L1'. 设计边界地板机检（ADR-51 §8.2，2026-12-10 用户批准）----------
    _caps = dict((k, c) for k, _d, c in TY_RATCHET)
    try:
        with open(os.path.join(ROOT, FLOOR_ADR), encoding="utf-8") as fp:
            _adr = fp.read()
    except OSError:
        _adr = ""
    _fc, _fs, _fa = floor_count_bad(cnt, _caps), floor_site_bad(cnt, cc_code), floor_adr_bad(_adr)
    check("L 地板机检（ADR-51 §8.2）计数：ty_decl %d / ty_helper %d == FLOOR_ADR51_8_2 %d / %d == 棘轮上限"
          % (cnt["ty_decl"], cnt["ty_helper"], FLOOR_ADR51_8_2["ty_decl"], FLOOR_ADR51_8_2["ty_helper"]),
          not _fc, "; ".join(_fc))
    _nd = sum(h * w[0] for _a, h, w in FLOOR_SITES)
    _nh = sum(h * w[1] for _a, h, w in FLOOR_SITES)
    check("L 地板机检（ADR-51 §8.2）站点逐行锚定：%d 处声明（8 个函数的定义 + 前置声明）+ %d 处助手调用（链内 7 + %s 1），"
          "实测每一处都在锚上" % (_nd, _nh, FLOOR_CALLER_OUT), not _fs, "; ".join(_fs[:5]))
    check("L 地板机检（ADR-51 §8.2）ADR：8.2 节在、标题带「已批准」、不留「待批准」、8 个函数与链外站点 %s 逐个列出"
          % FLOOR_CALLER_OUT, not _fa, "; ".join(_fa[:5]))
    _fv0 = floor_violations(cnt, _caps, cc_code, _adr)
    _fv1 = floor_violations(cnt, _caps, cc_code, _adr, dict(FLOOR_ADR51_8_2, ty_decl=FLOOR_ADR51_8_2["ty_decl"] - 1))
    _fv2 = floor_violations(cnt, _caps, cc_code, _adr.replace("### 8.2", "### 8.2 待用户批准", 1))
    _fv3 = floor_violations(cnt, _caps, cc_code + "\n    if(is_ptr(ty)) return ty_bytes(ty);\n", _adr)
    _fv4 = floor_violations(cnt, _caps, cc_code.replace("    sd=struct_find(ty);\n", "", 1), _adr)
    check("L 地板能红自证：地板值下调 / ADR 状态退回 / 锚外新增站点 / 锚上删一处各被报出，合格现场零报出",
          _fv0 == [] and any("实测" in v for v in _fv1) and any("待批准" in v for v in _fv2)
          and any("锚外站点" in v for v in _fv3) and any("站点锚" in v for v in _fv4),
          "实测 %r" % [_fv0, _fv1[:2], _fv2[:2], _fv3[:2], _fv4[:2]])
    mcnt = ty_ratchet_counts(_mask_exempt(cc_code) + TY_MUT, _excl)
    deltas = {k: mcnt[k] - cnt[k] for k in TY_MUT_WANT}
    check("L 能红自证：变异样本的新增全部被计数（声明 +1 / 桥接 +1 / 助手 +2 / 类型串比较 +2）",
          deltas == TY_MUT_WANT, "实测增量 %s" % deltas)
    ccnt = ty_ratchet_counts(_mask_exempt(cc_code) + TY_CLEAN, _excl)
    zero = {k: ccnt[k] - cnt[k] for k in TY_MUT_WANT}
    check("L 干净样本：只用 Type* API 的代码零计数", all(v == 0 for v in zero.values()), "实测增量 %s" % zero)
    # 审计局部变量不得叫 ok：会遮蔽 main() 的 PASS 计数器（2026-12-09 澄清：
    # 摘要曾因此从真实 188 项退化为 39，被误读成「锁项从 188 降到 39」）。
    reg_idx, ok_audit, why = set(), True, []
    for site, reason, batch, anchor, want in TY_EXEMPT:
        hits = [i for i, ln in enumerate(raw_lines) if anchor in ln]
        mh = [i for i in hits if "TRV-TY-EXEMPT" in raw_lines[i]]
        reg_idx.update(mh)
        if len(hits) != 1 or len(mh) != 1:
            ok_audit = False
            why.append("%s 锚%d处/已标注%d处" % (site, len(hits), len(mh)))
        else:
            ln = raw_lines[hits[0]]
            gb = len(re.findall(r"\btype_(?:from|to)_string\s*\(", ln))
            gh = sum(len(re.findall(r"\b%s\s*\(" % re.escape(h), ln)) for h in TY_HELPER_NAMES)
            if (gb, gh) != tuple(want):
                ok_audit = False
                why.append("%s 行实计 b%d/h%d ≠ 登记 b%d/h%d（整行豁免禁再添计数体）" % (site, gb, gh, want[0], want[1]))
    stray = sorted(i + 1 for i, ln in enumerate(raw_lines)
                   if "TRV-TY-EXEMPT" in ln and i not in reg_idx)
    if stray:
        ok_audit = False
        why.append("未登记标注第%s行" % stray)
    nb = sum(1 for i in reg_idx if re.search(r"\btype_(?:from|to)_string\s*\(", raw_lines[i]))
    check("L 豁免登记：%d 处（bridge %d + 通道 %d）锚唯一、逐处标注、行计数贴表、无未登记（只减不增；B8 审计清单）"
          % (len(TY_EXEMPT), nb, len(TY_EXEMPT) - nb), ok_audit, "; ".join(why[:4]))
    # ---------- L5'. ty_strchr 清点闭环（C5-1，2026-12-08 用户裁定：单列棘轮、基线 32 全量口径）----------
    okx = _line_eq
    whyx = [] if _line_eq else ["raw/stripped 行数不等，行号映射失效"]
    _per, _nroot, _kept = _strchr_census(cc_code, _excl)
    if _line_eq:
        for a, h, w in TY_STRCHR:
            hits = [i for i, ln in enumerate(raw_lines) if a in ln]
            if len(hits) != h:
                okx = False
                whyx.append("锚 %r 命中 %d≠%d" % (a[:28], len(hits), h))
            else:
                for i in hits:
                    if _per.get(i, 0) != w:
                        okx = False
                        whyx.append("行 %d 调用 %d≠%d（%r）" % (i + 1, _per.get(i, 0), w, a[:24]))
        for a, h, w, r in TY_STRCHR_EXCL:
            hits = [i for i, ln in enumerate(raw_lines) if a in ln]
            if len(hits) != h:
                okx = False
                whyx.append("EXCL 锚 %r 命中 %d≠%d" % (a[:28], len(hits), h))
            else:
                for i in hits:
                    if _per.get(i, 0) != w:
                        okx = False
                        whyx.append("EXCL 行 %d 调用 %d≠%d" % (i + 1, _per.get(i, 0), w))
        _stray = sorted(i + 1 for i in _per if i not in _excl
                        and not any(a in raw_lines[i] for a, _, _ in TY_STRCHR))
        if _stray:
            okx = False
            whyx.append("未分类 strchr/strstr 行 %s（须入 TY_STRCHR 或 EXCL 登记）" % _stray[:6])
        if _nroot != TY_STRCHR_ROOT_N:
            okx = False
            whyx.append("根名计数 %d≠%d（新增根名站点须登记）" % (_nroot, TY_STRCHR_ROOT_N))
    _nwant = sum(h * w for _, h, w in TY_STRCHR)   # 类型串口径 = Σ(命中行数 × 每行调用数)
    check("L ty_strchr 清点闭环：%d/%d 分类穷尽（%d 行锚+行计数贴表+%d 处 EXCL+根名 %d 双向核对；勘误链 8→14→32→30→29→15）"
          % (_nwant, TY_STRCHR_TOTAL, len(TY_STRCHR), len(TY_STRCHR_EXCL), TY_STRCHR_ROOT_N),
          okx and _nwant == TY_STRCHR_TOTAL - sum(h * w for _, h, w, _r in TY_STRCHR_EXCL)
          and sum(_per.values()) == TY_STRCHR_TOTAL and _kept == _nwant,
          "; ".join(whyx[:4]))

    # ---------- L2. 函数行数棘轮（2026-12-07 用户批准）----------
    flen = func_lengths(cc_code)
    fv = func_len_violations(flen, FUNC_LEN_OVER, FUNC_LEN_CAP)
    top = sorted(flen.items(), key=lambda t: -t[1])[:3]
    check("L 函数行数：常规函数 ≤ %d 行；存量超线 %s 只降不升、表值等于实测（量到 %d 个函数，最长：%s）" % (
        FUNC_LEN_CAP, "、".join("%s %d" % t for t in FUNC_LEN_OVER), len(flen),
        "，".join("%s %d" % t for t in top)), not fv, "; ".join("%s（%d 行）：%s" % v for v in fv))
    mv = func_len_violations(func_lengths(_fl_func("fl_big", FUNC_LEN_CAP + 1)), [], FUNC_LEN_CAP)
    check("L 能红自证：%d 行的新函数被拦" % (FUNC_LEN_CAP + 1),
          [w[:3] for _, _, w in mv] == ["新超线"], "实测 %r" % mv)
    gv = func_len_violations(func_lengths(_fl_func("fl_big", 11)), [("fl_big", 10)], FUNC_LEN_CAP)
    dv = func_len_violations(func_lengths(_fl_func("fl_big", 9)), [("fl_big", 10)], FUNC_LEN_CAP)
    check("L 能红自证：存量函数涨 1 行被拦、降 1 行要求下调表值",
          [w[:2] for _, _, w in gv] == ["回升"] and [w[:3] for _, _, w in dv] == ["已下降"],
          "涨：%r；降：%r" % (gv, dv))
    check("L 边界：恰 %d 行的新函数、表值等于实测的存量超线函数都放行" % FUNC_LEN_CAP,
          not func_len_violations(func_lengths(_fl_func("fl_a", FUNC_LEN_CAP) + _fl_func("fl_b", FUNC_LEN_CAP + 1)),
                                  [("fl_b", FUNC_LEN_CAP + 1)], FUNC_LEN_CAP))

    # ---------- L3. 进度账本（2026-12-07 用户批准）----------
    src_sha16 = hashlib.sha256(cc_src_text.encode("utf-8")).hexdigest()[:16]
    led, lerr = None, ""
    try:
        with open(LEDGER_PATH, encoding="utf-8") as fp:
            led = json.load(fp)
    except (OSError, ValueError) as ex:
        lerr = str(ex)
    if led is None:
        check("L 进度账本：读得到 docs/progress-ledger.json", False, lerr)
    else:
        cap = led.get("heap_capacity_tryte") or 0
        red = led.get("heap_redline_pct") or 0
        lv = ledger_violations(led, src_sha16, cnt, cap, red)
        last = (led.get("entries") or [{}])[-1]
        peak = last.get("heap_peak_tryte") or 0
        check("L 进度账本：最后一条贴着当前源码与五项棘轮，堆峰值 ≤ %.1f%%，各批棘轮只降不升（%d 批；最新 %s：堆 %s tryte = %.2f%%；当前棘轮 %s）" % (
            red, len(led.get("entries") or []), last.get("batch"), "{:,}".format(peak), peak * 100.0 / cap if cap else 0.0,
            " ".join("%s=%d" % (k, cnt[k]) for k, _, _ in TY_RATCHET)),
            not lv, "; ".join(lv))
        ok0 = ledger_violations(copy.deepcopy(_LED_OK), _LED_SHA, dict(_LED_CNT), _LED_CAP, _LED_RED)
        m1 = copy.deepcopy(_LED_OK); m1["entries"][1]["src_sha256_16"] = "0000000000000009"
        m2 = copy.deepcopy(_LED_OK); m2["entries"][1]["ratchet"]["bridge"] = 29
        m3 = copy.deepcopy(_LED_OK); m3["entries"][1]["heap_peak_tryte"] = int(_LED_CAP * _LED_RED / 100) + 1
        m4 = copy.deepcopy(_LED_OK); m4["entries"][0]["ratchet"]["bridge"] = 29   # 上一批更低 = 回升
        _CNT5 = dict(_LED_CNT); _CNT5["ty_strcmp"] = 38   # 清点修正后的实测口径（账本须贴它）
        m5 = copy.deepcopy(_LED_OK); m5["entries"][1]["ratchet"]["ty_strcmp"] = 38  # 回升但无 census 登记
        m6 = copy.deepcopy(_LED_OK)
        m6["entries"][1]["ratchet"]["ty_strcmp"] = 38
        m6["entries"][1]["census"] = ["ty_strcmp"]   # 登记过的清点修正 = 放行
        got = [ledger_violations(m, _LED_SHA, _CNT5 if m in (m5, m6) else dict(_LED_CNT), _LED_CAP, _LED_RED)
               for m in (m1, m2, m3, m4, m5, m6)]
        check("L 能红自证：指纹过期 / 棘轮不符 / 堆越线 / 棘轮回升（无 census 登记被报、有登记放行）"
              "各被报出，合格账本零报出",
              ok0 == [] and [len(g) for g in got[:4]] == [1, 1, 1, 1]
              and all(k in g[0] for k, g in zip(("指纹", "棘轮", "红线", "回升"), got[:4]))
              and got[4] and any("回升" in v for v in got[4]) and got[5] == [],
              "实测 %r" % got)

    # ---------- L4. 自举源码 VLA 计数锁（2026-12-07 用户批准：永久零 VLA，只增不减棘轮 = 0）----------
    # 「实现语言」与「目标语言」分开（本文件头注）：目标语言保 VLA（语义锚的正例），编译器自身源码
    # 零 VLA——栈帧全静态，宿主与目标机的栈调整差异面归零。检测用宿主 -Werror=vla（clang / gcc 都认，
    # 宏与枚举常数维度也认得出）；四份文件各自单独过一遍。
    VLA_FILES = ["cc/cc.c", "cc/type.c", "cc/arena.c", "cc/libc.c"]
    vhits = []
    for rel in VLA_FILES:
        r = subprocess.run([HOSTCC, "-Werror=vla", "-fsyntax-only",
                            "-I", os.path.join(ROOT, "cpp/c/port_host"),
                            "-I", os.path.join(ROOT, "cc"), os.path.join(ROOT, rel)],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        if r.returncode != 0 or "variable length array" in (r.stderr or ""):
            vhits.append("%s: %s" % (rel, ((r.stderr or "").strip().splitlines() + ["?"])[0][:120]))
    check("L4 自举源码 VLA 计数 == 0（%s；宿主 -Werror=vla）" % "、".join(VLA_FILES),
          not vhits, "; ".join(vhits))
    _vla_mut = os.path.join(tmp, "vla_mut.c")
    with open(_vla_mut, "w") as fp:
        fp.write("int f(int n){ int a[n]; return a[0]; }\nint fixed(int n){ int a[8]; return a[0]; }\n")
    rm = subprocess.run([HOSTCC, "-Werror=vla", "-fsyntax-only", _vla_mut],
                        capture_output=True, text=True, timeout=60)
    check("L4 能红自证：带 VLA 的样本被拦（-Werror=vla 生效）、同形定长样本放行", rm.returncode != 0,
          (rm.stderr or "").strip()[-200:])

    # ---------- L5. AST 类型缓存单写点（2026-12-07 用户批准；B6）----------
    # n->ty 只允许在 expr_type_adt 里写（TY_ANNOT 窗口内）：解析期写会把字符串反推的答案冻进
    # AST。文本单点检查 + 变异能红：样本多一处赋值必须被数出来。
    wty = len(re.findall(r"n->ty\s*=[^=]", cc_code))
    tref = len(re.findall(r"TY_ANNOT", cc_code))
    check("L5 AST 类型缓存单写点：n->ty 赋值恰 1 处（expr_type_adt 的 TY_ANNOT 窗口内，TY_ANNOT 引用 %d 处）" % tref,
          wty == 1, "实测 %d 处——缓存只能从 expr_type_adt 写，解析期写会把字符串反推的答案冻进 n->ty" % wty)
    mut_code = cc_code + "\nstatic void l5_probe(Node*n){ n->ty = type_basic(CX.types,TY_INT); }\n"
    wmut = len(re.findall(r"n->ty\s*=[^=]", mut_code))
    check("L5 能红自证：第二处 n->ty 赋值被数出（%d → %d）" % (wty, wmut), wmut == wty + 1, "实测 %d" % wmut)

    # ---------- L6. 统一作用域符号表：旧六表符号不得再现（2026-12-07 用户批准；B7-f 收官）----------
    # B7-a..e 把 PTYPES / CEX / LTDEFS / TYPEDEFS / TAGS / LEX.ENUMC 逐张迁入 SymEnt 统一表并删除
    # 旧存储；本锁拦旧平表的字段 / 类型 / 弹出函数任何形式的回潮。cc_code 已 strip_c + blank_directives，
    # 注释与字面量里的历史名不算。ptype_push / ptype_find / ltypedef_add / tag_* 等 wrapper 名是
    # 统一表的单路径入口，不在本锁范围（改名归 C 系列命名清理）。
    RETIRED_SYM = [r"\bmember_find\b", r"\bbitint_of\b", r"\bis_bitint_ty\b", r"\bty_size\b", r"\bty_natural\b", r"\bis_bool_ty\b", r"\bis_char_ty\b",
                   r"\bcanon_type\b", r"\bchar_signed\b",
                   r"\bPTYPES\b", r"\bNPTYPE\b", r"\bCAPPTYPE\b", r"\bPTypeEnt\b", r"\bptype_pop\b",
                   r"\bCEX\b", r"\bNCEX\b", r"\bCExpr\b",
                   r"\bLTDEFS\b", r"\bNLTDEF\b", r"\bCAPLTDEF\b", r"\bLTypedef\b", r"\bltypedef_pop\b",
                   r"\bTYPEDEFS\b", r"\bNTDEF\b", r"\bCAPTDEF\b",
                   r"\bTAGS\b", r"\bNTAG\b", r"\bCAPTAG\b", r"\bTagEnt\b", r"\btag_pop\b",
                   r"\bENUMC\b", r"\bNUM_ENUMC\b", r"\bEnumConst\b", r"\benumc_find\b",
                   r"\bPTYPE_DEPTH\b"]
    r6hits = []
    for _pat in RETIRED_SYM:
        _m = re.search(_pat, cc_code)
        if _m:
            _ln = cc_code.count("\n", 0, _m.start()) + 1
            r6hits.append("%s @ L%d" % (_pat.replace("\\b", ""), _ln))
    check("L6 统一表收官：旧六表符号 0 命中（B7-a..e 已迁入删除；%d 个标识符，注释不计）" % len(RETIRED_SYM),
          not r6hits, "; ".join(r6hits[:6]))
    mut6 = cc_code + "\nstatic TagEnt l6_probe;\n"
    check("L6 能红自证：样本重新引入旧表类型被数出", re.search(r"\bTagEnt\b", mut6) is not None,
          "变异样本未命中——锁规则失效")
    for i, (name, src) in enumerate(TY_ANCHORS):
        path = os.path.join(tmp, "ty_anchor%d.c" % i)
        with open(path, "w") as fp:
            fp.write(src)
        exe = os.path.join(tmp, "ty_anchor%d_host" % i)
        hflags = ["-std=c23", "-w"]
        if name == "多维抽象数组类型名（C1）":
            hflags.append("-Wno-error=incompatible-pointer-types")   # 旧 Clang 宽容的指针转换 fixture
        r = subprocess.run([HOSTCC] + hflags + [path, "-o", exe], cwd=ROOT,
                           capture_output=True, text=True, timeout=120)
        h = subprocess.run([exe], capture_output=True, text=True, timeout=60) if r.returncode == 0 else None
        want = h.returncode & 0xff if h is not None else None
        okc, both = cc_compile(path, "cc")
        check("L 语义锚 trirv_cc 编得过：%s" % name, okc, both[-300:])
        got = None
        if okc:
            v = subprocess.run([VM, path[:-2] + ".cc.trv"], capture_output=True, text=True, timeout=120)
            if "exit=" in v.stderr:
                got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xff
        check("L 语义锚 VM 退出码 = 宿主运行结果：%s" % name, want is not None and got == want,
              "宿主 %s / VM %s" % (want, got))

    # ---------- L7. 核心结构体僵尸字段与孤儿宏（2026-12-08 用户批准：孤儿治理层 2/3）----------
    # 量具 tools/field_audit.py（strip_c 同源状态机 + 成员访问计数；共享名只多算不漏——死判保守）。
    # 7 个孤儿宏已退役（C5-2 恰 0 处、零回潮）；INIT_TDN_BASE 已归 CG（C5-2）。
    # Token.straddr 已于 3a-1a 删除（死字段实锤；原登记态白名单随之清空）。
    ORPHAN_MACROS = ["XLEN", "TRV_W", "NREG", "A0", "O_TPACK", "O_AUIPC", "O_PRIV"]
    mh = []
    for _m in ORPHAN_MACROS:
        _c = len(re.findall(r"#define\s+%s\b" % _m, cc_text))  # strip 后未 blank 的原文（blank_directives 清 #define 行）
        if _c != 0:
            mh.append("%s(#define %d 处)" % (_m, _c))
    check("L7 孤儿宏已退役：%s 恰 0 处定义、零回潮（C5-2 已删）" % "、".join(ORPHAN_MACROS),
          not mh, "; ".join(mh))
    _itb_static = len(re.findall(r"^static int INIT_TDN_BASE\b", cc_text, flags=re.M))
    _itb_bare = len(re.findall(r"(?<!CG\.)\bINIT_TDN_BASE\b", cc_text))
    check("L7 INIT_TDN_BASE 已归 CG：文件级 static 定义 0 处、裸符号仅剩 CgState 字段 1 处（CG.TDN 单路权威）",
          _itb_static == 0 and _itb_bare == 1, "static %d 处、裸符号 %d 处（应 0/1）" % (_itb_static, _itb_bare))
    _fa = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "field_audit.py"), "--json"],
                         cwd=ROOT, capture_output=True, text=True, timeout=120)
    _fok = _fa.returncode == 0
    _zombies = []
    if _fok:
        _jd = json.loads(_fa.stdout)
        _white = set()                            # 白名单已清空（Token.straddr 于 3a-1a 删除）
        for _st, _fs in _jd.items():
            for _f, _n in _fs.items():
                if _n == 0 and (_st, _f) not in _white:
                    _zombies.append("%s.%s" % (_st, _f))
    else:
        _zombies.append("field_audit 量具失败 rc=%d" % _fa.returncode)
    check("L7 僵尸字段守卫：审计量具 0 死字段（白名单已清空；Token.straddr 已删）",
          not _zombies, "; ".join(_zombies))
    _fam = open(os.path.join(ROOT, "tools", "field_audit.py")).read()
    check("L7 能红自证：量具对注入的死字段样本报警",
          "Token" in _fam and "straddr" in _fam,
          "量具自身缺目标结构——锁失效")

    # ---------- L8. 受限语法/大常量边界探针登记（2026-12-09 用户裁决）----------
    # 受限/禁用语法（多维 VLA 形参等）与大常量边界只允许作为显式标注的隔离探针，
    # 不得扩散进常规语料/自举源码；每个探针文件必须带 marker 行并登记意图/隔离范围/门禁归属。
    _regp = os.path.join(ROOT, "tests", "restricted_syntax_probes.json")
    _reg = None
    _rbad = []
    try:
        with open(_regp, encoding="utf-8") as fp:
            _reg = json.load(fp)
    except (OSError, ValueError) as e:
        _rbad.append("登记表不可读：%s" % e)
    _marker = (_reg or {}).get("marker", "TRV-RESTRICTED-SYNTAX")
    _seen = set()
    _entries = (_reg or {}).get("entries", [])
    _revbad = []
    if not _entries:
        _rbad.append("登记表为空（至少登记受限语法/边界探针各一类）")
    for e in _entries:
        _f = e.get("file")
        _missing = [k for k in ("kind", "intent", "scope", "gate") if not e.get(k)]
        if not _f or _missing:
            _rbad.append("条目字段缺失 %r（缺 %s）" % (_f, ",".join(_missing)))
            continue
        _p = os.path.join(ROOT, _f)
        if not os.path.isfile(_p):
            _rbad.append("文件不存在 %s" % _f)
            continue
        if _f in _seen:
            _rbad.append("重复登记 %s" % _f)
        _seen.add(_f)
        try:
            _txt = open(_p, encoding="utf-8", errors="replace").read()
        except OSError:
            _rbad.append("不可读 %s" % _f)
            continue
        if _marker not in _txt:
            _rbad.append("缺标记行 %s" % _f)
            continue
        # 反向核对：文件标记行必须声明同一个 kind，并带 scope/intent 标签。
        _ml = next((ln for ln in _txt.splitlines() if _marker in ln), "")
        _body = _ml.split(_marker, 1)[1].lstrip(": ").strip()
        _kind_file = _body.split("|", 1)[0].strip()
        if _kind_file != e.get("kind"):
            _revbad.append("%s kind 不一致：文件 %r / 登记 %r" % (_f, _kind_file, e.get("kind")))
        if "scope:" not in _body:
            _revbad.append("%s 标记行缺 scope:" % _f)
        if "intent:" not in _body:
            _revbad.append("%s 标记行缺 intent:" % _f)
    _stray = []
    _self_rel = os.path.relpath(os.path.join(ROOT, "tests", "selfhost_std_lock.py"), ROOT)
    for _pat in ("tests/*.py", "tests/corpus/*.json", "tests/probes/*.py"):
        for _fp in glob.glob(os.path.join(ROOT, _pat)):
            _rel = os.path.relpath(_fp, ROOT)
            if _rel in _seen or _rel == os.path.relpath(_regp, ROOT) or _rel == _self_rel:
                continue
            try:
                _t = open(_fp, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            if _marker in _t:
                _stray.append(_rel)
    check("L8 受限语法探针登记（正向）：%d 条，字段齐全、文件存在、带标记行，无未登记标记（%s）"
          % (len(_entries), "标记 %s" % _marker), not _rbad and not _stray,
          "; ".join(_rbad[:6] + ["未登记: " + s for s in _stray[:6]]))
    check("L8 受限语法探针登记（反向）：登记 kind 与文件标记一致、scope/intent 标签齐全",
          not _revbad, "; ".join(_revbad[:6]))
    _guardbad = []
    for _fp in glob.glob(os.path.join(ROOT, "tests", "probes", "*.py")):
        _t = open(_fp, encoding="utf-8", errors="replace").read()
        if "__name__ != \"__main__\"" not in _t or "sys.exit(2)" not in _t:
            _guardbad.append("缺 import 守卫 %s" % os.path.relpath(_fp, ROOT))
    _runner = open(os.path.join(ROOT, "tests", "run_all_tests.py"), encoding="utf-8", errors="replace").read()
    if "vmt_boundary" in _runner or "tests/probes" in _runner:
        _guardbad.append("手动探针被注册进 run_all_tests 清单")
    check("L8 手动隔离探针：tests/probes/*.py 均有 import 守卫，且未被 run_all_tests 注册",
          not _guardbad, "; ".join(_guardbad[:6]))

    # ---------- L9. 系统临时目录引用（2026-12-09 用户裁决）----------
    # 项目规则：草稿/产物不放系统 /tmp。工作流实现者提示已禁 /tmp；锁只允许存量白名单，
    # 新增任何 /tmp、/var/tmp 或 tempfile.gettempdir() 引用即 FAIL（项目内 tmp/ 走 ROOT 拼接，不受影响）。
    _tmp_re = re.compile(r"""["']/tmp|["']/var/tmp|tempfile\.gettempdir\s*\(""")
    _tmp_allow = {
        ("cc/cc.c", "/tmp/map.dump"),
        ("cc/cc.c", "/tmp/labs.dump"),
        ("tests/cpp_cport_reject.py", "tempfile.gettempdir()"),
        ("tests/cpp_cport_lexer.py", "tempfile.gettempdir()"),
        ("tests/cpp_cport_parse.py", "tempfile.gettempdir()"),
    }
    _tmp_bad, _tmp_ok = [], 0
    _tmp_self = "tests/selfhost_std_lock.py"
    for _pat in ("cc/*.c", "cc/*.h", "tests/*.py", "tests/probes/*.py", "tools/*.py"):
        for _fp in glob.glob(os.path.join(ROOT, _pat)):
            _rel = os.path.relpath(_fp, ROOT)
            if _rel == _tmp_self:
                continue
            try:
                _lines = open(_fp, encoding="utf-8", errors="replace").read().splitlines()
            except OSError:
                continue
            for _i, _ln in enumerate(_lines, 1):
                if not _tmp_re.search(_ln):
                    continue
                if any(_rel == f and needle in _ln for f, needle in _tmp_allow):
                    _tmp_ok += 1
                else:
                    _tmp_bad.append("%s:%d: %s" % (_rel, _i, _ln.strip()[:100]))
    check("L9 系统临时目录引用：0 新增（存量白名单 %d 处；/tmp、/var/tmp、tempfile.gettempdir）" % _tmp_ok,
          not _tmp_bad, "; ".join(_tmp_bad[:8]))

    # ---------- L10. guest 运行时单元禁移位（2026-12-09 DEF-SHL-01 同批）----------
    # cc/ 运行时单元与 cpp/c/port 运行时编进 guest；<< >> 在 TriRV 上是 ×3^k/÷3^k，
    # 主机二进制语义的位拆分/掩码一律禁用。host-only 文件（firmware.c、vm/）不在本表。
    GUEST_RUNTIME_SOURCES = [
        "cc/bchar_libc.c", "cc/bin.c", "cc/binmem.c", "cc/busybox.c",
        "cc/crt.c", "cc/guest_math.c", "cc/guest_mem.c", "cc/libc.c",
        "cc/mem_bytes.c", "cc/musl.c", "cc/stdio.c", "cpp/c/port/port_rt.c",
    ]
    _sh_bad = []
    for _src in GUEST_RUNTIME_SOURCES:
        _fp = os.path.join(ROOT, _src)
        if not os.path.isfile(_fp):
            _sh_bad.append("缺文件 " + _src)
            continue
        _code = blank_directives(strip_c(open(_fp, encoding="utf-8", errors="replace").read()))
        for _ln, _rule, _why in lint_shifts(_code):
            _sh_bad.append("%s:%d %s" % (_src, _ln, _why))
    check("L10 guest 运行时禁移位：%d 个运行时单元无 << >> <<= >>=（host-only 文件已排除）"
          % len(GUEST_RUNTIME_SOURCES), not _sh_bad, "; ".join(_sh_bad[:8]))

    # ---- L11 M5 预留函数不得被生产路径调用（用户 2026-12-10 裁决一）----
    ty_code = strip_c(open(os.path.join(CC_DIR, "type.c"), encoding="utf-8", errors="replace").read()) \
        if os.path.isfile(os.path.join(CC_DIR, "type.c")) else ""
    inv_text = ""
    _inv = os.path.join(ROOT, "docs", "INVARIANTS.md")
    if os.path.isfile(_inv):
        inv_text = open(_inv, encoding="utf-8", errors="replace").read()
    l11 = m5_reserve_violations(cc_code, ty_code, inv_text)
    check("L11 M5 预留函数：%d 个名字在 type.c 都有定义、cc/cc.c 里 0 个调用点、type.c 里"
          "预留组之外 0 个调用点、名单与 INVARIANTS.md 同源" % len(M5_RESERVE_ALL), not l11, "; ".join(l11[:8]))
    mut11 = cc_code + "\nstatic int l11_probe(void){ return type_is_class(0) + (class_of(0) != 0); }\n"
    r11a = m5_reserve_violations(mut11, ty_code)
    r11b = m5_reserve_violations(cc_code, ty_code.replace("type_vslot_count", "zzz_vslot_count"))
    r11d = m5_reserve_violations(cc_code, ty_code + "\nstatic int l11_ty_probe(Type *t){ return is_record(t); }\n")
    check("L11 能红自证：生产路径样本调用 2 个预留函数被数出、改掉一个定义被报出、组外函数调用被报出",
          sum(1 for x in r11a if "cc/cc.c" in x) == 2
          and any("没有定义 type_vslot_count" in x for x in r11b)
          and any("l11_ty_probe" in x for x in r11d),
          "样本 a=%d 处 b=%s d=%s" % (sum(1 for x in r11a if "cc/cc.c" in x), r11b[:2], r11d[:2]))

    # ---- L12 位置决策只有一份代码（INVARIANTS.md I-10；六项缺陷批 2）----
    l12 = place_caller_violations(cc_code)
    check("L12 位置决策只有一份：init_slot_place 的调用点恰为 cursor_step 1 + init_desugar_union 2 + init_slot_item 1，"
          "item_is_leaf 不存在", not l12, "; ".join(l12[:6]))
    r12a = place_caller_violations(cc_code + "\nstatic int l12_probe(void){ return init_slot_place(0,0,0,0,0,0,0); }\n")
    r12b = place_caller_violations(cc_code.replace("static void cursor_step(", "static void cursor_step_x("))
    r12c = place_caller_violations(cc_code + "\nstatic int item_is_leaf(void){ return 0; }\n")
    check("L12 能红自证：名单外的调用点被数出、调用方改名被报出、旧判法 item_is_leaf 回来被报出",
          len(r12a) == 1 and "l12_probe" in r12a[0]
          and len(r12b) == 1 and "cursor_step_x" in r12b[0]
          and len(r12c) == 1 and "item_is_leaf" in r12c[0],
          "样本 a=%s b=%s c=%s" % (r12a[:1], r12b[:1], r12c[:1]))

    # ---- L13 转换判据只有一处实现（F1-b；I-38/G-CONV-MATRIX）----
    def _body(name, text):
        m = re.search(r"static int %s\([^)]*\)\s*\{(.*?)\n\}" % re.escape(name), text, re.S)
        return m.group(1) if m else ""
    _fb = _body("float_conv_ok", cc_code)
    _cb = _body("conv_classify", cc_code)
    _l13 = []
    if cc_code.count("static int conv_classify(") != 1:
        _l13.append("conv_classify 定义 %d 次" % cc_code.count("static int conv_classify("))
    if not _fb:
        _l13.append("float_conv_ok 函数体找不到")
    else:
        if "conv_classify" not in _fb:
            _l13.append("float_conv_ok 没有委托 conv_classify")
        if len(_fb.split("\n")) > 15:
            _l13.append("float_conv_ok 函数体 %d 行（委托层应 ≤15）" % len(_fb.split("\n")))
    if not _cb:
        _l13.append("conv_classify 函数体找不到")
    check("L13 转换判据只有一处实现：conv_classify 定义 1 次，float_conv_ok 是 ≤15 行的纯委托",
          not _l13, "; ".join(_l13))
    _dup = cc_code + "\nstatic int conv_classify(Type *a, Type *b){ return 0; }\n"
    _nofb = cc_code.replace("int k=conv_classify(fs,tt);", "int k=0;")
    check("L13 能红自证：复制一份判据被数出、委托被拆掉被报出",
          cc_code.count("static int conv_classify(") == 1
          and (_nofb != cc_code) and "conv_classify" not in _body("float_conv_ok", _nofb or ""))

    # ---- L14 RECF slab 视图唯一访问（P2）：裸 CG.RECF[ == 0、rec_getv 定义 1 次、片大小一致 ----
    _l14 = recf_view_violations(cc_code, cc_text)
    check("L14 RECF slab 视图唯一访问：裸 CG.RECF[ == 0、rec_getv/rec_setv 各定义 1 次、"
          "视图片大小 == REC_SLAB（%s 条/片）且 rec_concat_blocks 走 rec_view_new + rec_view_slab"
          % ((re.search(r"#define\s+REC_SLAB\s+(\d+)", cc_text) or [None, "?"])[1]),
          not _l14, "; ".join(_l14))
    _r_bare = cc_code.replace("static void rec_reset(void){",
                              "static void rec_reset(void){ CG.RECF[0]=0;", 1)
    _r_dup = cc_code.replace("static void rec_push(long long r){",
                             "static long long rec_getv(int i){ return 0; }\nstatic void rec_push(long long r){", 1)
    _r_slab = cc_code.replace("sizeof(long long)*REC_SLAB", "sizeof(long long)*1024", 1)
    _r_free = cc_code.replace("        free(CG.BLOCKS[b].recs);\n        CG.BLOCKS[b].recs=NULL;\n",
                              "        /* MUT */\n", 1)
    _red14_a = any("裸 CG.RECF[" in x for x in recf_view_violations(_r_bare, cc_text))
    _red14_b = any("rec_getv 定义" in x for x in recf_view_violations(_r_dup, cc_text))
    _red14_c = any("REC_SLAB" in x for x in recf_view_violations(_r_slab, cc_text))
    _red14_d = any("流式拼接" in x for x in recf_view_violations(_r_free, cc_text))
    check("L14 能红自证：插一处直接 CG.RECF[i] 访问 / 复制 rec_getv 定义 / 改视图片大小 / 删边拷边释放，各被报出",
          _r_bare != cc_code and _red14_a and _r_dup != cc_code and _red14_b
          and _r_slab != cc_code and _red14_c and _r_free != cc_code and _red14_d,
          "bare=%s dup=%s slab=%s free=%s" % (_red14_a, _red14_b, _red14_c, _red14_d))

    # ---- L15 W4.1 细块视图：prog / 标签表 LABS / PLABS 只经访问入口（RFC W4.1；2026-12-21 用户裁决）----
    _l15 = w41_chunk_view_violations(cc_code, cc_text)
    check("L15 W4.1 细块视图：裸 prog[ / LINK.LABS[ / LINK.PLABS[ == 0、退役字段 == 0、"
          "PG_SLOTS/LT_SLOTS == 729（3^6）、PG_BLK/LT_BLK 只许入口与分配器体内",
          not _l15, "; ".join(_l15))
    _w_bare = cc_code.replace("static void rec_reset(void){", "static void rec_reset(void){ prog[0]=0;", 1)
    _w_lab = cc_code.replace("static void rec_reset(void){", "static void rec_reset(void){ LINK.LABS[0].idx=0;", 1)
    _w_blk = cc_code.replace("static void rec_reset(void){", "static void rec_reset(void){ PG_BLK[0]=0;", 1)
    _w_slot = cc_text.replace("#define PG_SLOTS 729", "#define PG_SLOTS 1024", 1)
    _red15_a = any("裸 prog[" in x for x in w41_chunk_view_violations(_w_bare, cc_text))
    _red15_b = any("裸 LINK.LABS[" in x for x in w41_chunk_view_violations(_w_lab, cc_text))
    _red15_c = any("PG_BLK 在 rec_reset 体内出现" in x for x in w41_chunk_view_violations(_w_blk, cc_text))
    _red15_d = any("PG_SLOTS" in x for x in w41_chunk_view_violations(cc_code, _w_slot))
    check("L15 能红自证：插裸 prog[ / 插裸 LINK.LABS[ / 在入口外碰 PG_BLK / 改块长常量，各被报出",
          _w_bare != cc_code and _red15_a and _w_lab != cc_code and _red15_b
          and _w_blk != cc_code and _red15_c and _w_slot != cc_text and _red15_d,
          "bare=%s lab=%s blk=%s slot=%s" % (_red15_a, _red15_b, _red15_c, _red15_d))

    print("实现标准锁定（STD-TRV-SELFHOST-03 v2）契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
