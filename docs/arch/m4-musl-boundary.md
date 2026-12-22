# 图 3：musl 兼容层边界（接口盘点 + N-M4-5 不污染核心，W3.8 收官）

状态：**完成（W3.8）**。本页是 [`m4-skeleton.md`](m4-skeleton.md) 图 3 的正式图：列出核心与
musl 兼容层之间**全部接口点**，并把「N-M4-5 兼容层不污染核心」落成机检锁
[`tests/musl_boundary_lock.py`](../../tests/musl_boundary_lock.py)。口径：语料内已测。

## 1. 两边的范围（代码锚点）

- **编译器核心**（不链接/不 include 兼容层内部实现）：`cc/cc.c`（unity 宿主/guest 编译器）、
  `cc/type.c`、`cc/arena.c`、`cc/hir.c`、`cc/declit.c`（共享字面量内核）及头文件
  `cc/type.h`、`cc/arena.h`、`cc/hir.h`、`cc/wide.h`。
- **musl 兼容层 / 运行库单元**：`cc/musl.c`（musl 风格 libc 子集）、`cc/libc.c`（guest 分配器）、
  `cpp/c/port/port_rt.c`（guest 运行时/stdio 壳）与 `libc-musl/musl/*.c`（musl 源级移植，
  含 strtod/ecvt/fcvt/gcvt、bignum、string 等）、`libc-musl/` 预处理/批编译脚本。
- 边界原则：核心只认识 **C 源文本 + 目标 ABI + .trvo 线格式 + 标准 C 接口**；兼容层可以**反向**
  复用核心的纯算法单文件（`cc/declit.c`），反向依赖禁止。

## 2. 接口点全表（MUSL-IF-1 … MUSL-IF-6）

| 编号 | 接口点 | 方向 / 位置 | 守着它的校验 / 套件 |
|---|---|---|---|
| **MUSL-IF-1** | **C 源文本输入**：musl 源码作为普通 C 源进入编译器，核心不按文件名/函数名特判 | 兼容层 → 核心：`cc/cc.c` 词法/解析/语义全管线 | `tests/musl_real_e2e.py`、`tests/musl_wide_e2e.py`、`tests/musl_e2e.py`、`tests/musl_rewrite_e2e.py`、`tests/tri_musl_e2e.py`、`tests/arch_e2e.py` |
| **MUSL-IF-2** | **标准 C 头声明**：`cpp/c/port/{stdio,stdlib,string,stdint,stddef,stdarg,stdbool,stdckdint,ctype}.h` 向核心/guest 提供标准接口名（宿主另用 `cpp/c/port_host`）；不含 musl 内部头 | 兼容层 → 核心：编译命令 `-I cpp/c/port`；核心只 `#include <stdio.h>` 等标准名（及本地 unity `.c/.h`） | `tests/musl_boundary_lock.py` 检查核心 include 不含 `musl/`/`libc-musl`/`port_tcc`/`cpp/c/port`；`tests/arch_e2e.py`、`tests/musl_wide_e2e.py` |
| **MUSL-IF-3** | **目标 ABI（STD-TRV-ABI-01）**：数据模型 / 9-tryte 字 / char 1 tryte / TF45 raw / 三值位运算 / 调用约定 / `abi.json`；兼容层与核心共同遵守 | 双向契约：`abi/abi.json`、`docs/ARCH-ROUTE-B-BLUEPRINT.md` §三 | `tests/abi_lock.py`（表/文本/实测三面）、`tests/cc_type_matrix.py`、`tests/cc_trvo_link.py` |
| **MUSL-IF-4** | **`.trvo` 目标文件 / 链接格式**：FUNC/GLOB/PARAM/STR/LINE 记录与类型串；运行时单元 `cc/libc.c`、`cc/musl.c`、`cpp/c/port/port_rt.c` 经 `.trvo` 链接进程序 | 兼容层 → 核心：`cc/cc.c` 的 TRVO 写出/导入/链接器；`-l <unit.trvo>` | `tests/cc_trvo_link.py` 57/0（含 H 组类型字段/长记录）、`tests/cc_trvo_param.py` 26/0、`tests/trvo_e2e.py` 36/0（T9b double 形参）、`tests/cpp_cross_backend.py` |
| **MUSL-IF-5** | **唯一共享源文件 `cc/declit.c`**：`libc-musl/musl/strtod.c` 反向 `#include "../../cc/declit.c"`（十进制文本 → TF45 raw 的同一份精确内核）；核心不 include 兼容层 | 兼容层 → 核心（单向）：`libc-musl/musl/strtod.c:54`；核心侧 `cc/cc.c:20170` 亦 include 同一文件 | `tests/musl_boundary_lock.py` 检查共享 include 恰为该一条且核心无反向；`tests/cc_include_dotdot.py` 13/0（`..` 沙箱路径）、`tests/cc_fparse_edge.py`、`tests/float_libc_e2e.py` |
| **MUSL-IF-6** | **标准 C 运行库调用面**：自举/guest 编译器调用标准 C API（malloc/free/printf/memcpy/strcmp/fopen 等），由链接进来的 `cc/libc.c`、`cc/musl.c`、`cpp/c/port/port_rt.c` 实现；核心不直接调用 musl 内部符号（`bn_*`/`sd_*`/`ec_*`/`msort_*` 等） | 核心 → 兼容层（仅链接期标准符号）：`tests/selfhost_build.py`、`tests/selfhost_l2_tcc.py`、`tests/cc_fstatic_init.py` 的 UNITS | `tests/musl_boundary_lock.py` 扫描核心去注释/字面量后的标识符，禁止 musl 内部符号名与 musl 标识符；`tests/selfhost_build.py` L1 自举、`tests/selfhost_l2.py`/`selfhost_l2_tcc.py` |

> **说明**：`cc/musl.c`、`cc/libc.c`、`cpp/c/port/port_rt.c` 是**运行库单元**（guest 运行时），
> 不属于编译器核心源码；它们与 `libc-musl/musl/*.c` 一起构成兼容层。核心的 `CC_*`/unity 闭包
> 由 `cc/cc.c` 的 `#include "arena.c"`/`"type.c"`/`"hir.c"`/`"declit.c"` 确定（见
> `tools/diffid.py` 的 `base_files()` 同口径）。

## 3. N-M4-5：兼容层不污染核心

- **陈述**：编译器核心源文件中不得出现 musl 内部符号、musl 专有分支或对兼容层路径的 include；
  兼容层只能经上表六个接口点与核心说话。
- **违反检测**：[`tests/musl_boundary_lock.py`](../../tests/musl_boundary_lock.py)（W3.8）：
  - A 行：核心 9 文件（5 源 + 4 头）的 `#include` 不含 `libc-musl`/`musl/`/`port_tcc`/`cpp/c/port`；
  - B 行：去注释/字符串/字符字面量后，核心标识符集合与 musl 内部符号名单（`bn_*`、`sd_*`、
    `ec_*`、`ct_init`、`msort_*`、`w_*`、`ecvt/fcvt/gcvt`、`strsignal/strlcpy`、`__triv_errno`）
    交集为空，且无 `musl` 标识符；
  - C 行：`libc-musl/musl/strtod.c` 是唯一反向 include 核心的文件，include 恰为
    `../../cc/declit.c`；
  - D 行：接口锚点文件与本文档六个 `MUSL-IF-1..6` 标记齐全；`abi/abi.json` 的 `spec` 为
    `STD-TRV-ABI-01`。
  - `--red` 三类变异（注入核心 include / 注入 `bn_from_int` / 删共享 include）先证真生效，
    再必须被对应判据报出；基线未变异必须全绿。
- **对应**：`docs/INVARIANTS.md` N-M4-5；`docs/M4-pending.md` 图 3 两行（接口盘点 + 检测）
  以本页 + 锁为销项证据。
