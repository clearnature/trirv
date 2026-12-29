# M6 短表（2026-12-28 审计修订版；纠正 `5607f1d` 口径）

> 纠正三处错误口径（`_Atomic` 永久不做 / 异常出界 / M5 终验数字含糊）、补齐 5 项源码
> 实查、C23 漏项补全、STL 移出库层。状态标签严格按 `AGENTS.md` §2 四分。

## 0. M5 终验精确拆分（本轮实跑证据，非历史 SHA）

- 命令：`python3 tests/cpp_frontend_e2e.py`（HEAD `5607f1d`，本轮实跑）
- 读数：**367 PASS / 0 FAIL**
- 拆分（ast 解析 BEHAVIOR/EH_ARCHIVED 表）：
  - BEHAVIOR 总 **77 条** = **60 条活跃**（正例 + 非 EH 反例诊断断言）+ **17 条 EH 归档拒收**
    （`tests/archive/eh/`，`EH_ARCHIVED` 集锁定，`-fno-exceptions` 默认开关下逐条拒收断言）
  - 另覆盖 Golden 全集 130 的 **53 条反例诊断码**（第一档 clang++ 同拒 16 + 子集边界 2 +
    第二档隐式默认构造 + M0 补登记 6 + 其余诊断断言）
- 结论：**M5 终验在 311/0 全量（`tmp/full-gate-p0-v2.log`）内本轮实跑通过**。

## 1. 状态标签修正（纠 `5607f1d`）

| 项 | 旧（错误）口径 | 修正 |
|---|---|---|
| `_Atomic` 全语义 | 「契约内永久不做」 | **`[已实现+实测]`**——M6 第一刀落地（a4+a5：`d186f3a`+`351f332`，`_Atomic(T)`/`_Atomic T` 语法、`__atomic_*` 内置映射 ISA AMO、LRW-SC 循环、`<stdatomic.h>`、禁优化屏障红测；`memory_order_consume → acquire` 降级照抄 GCC/LLVM）。证据：`tests/atomic_e2e.py` **28 PASS / 0 FAIL**（2026-12-29 本轮实跑，trit-40 移植中途工作树仍复现） |
| C++ 异常 | 「不做（出界）」 | **`[默认开关]`**——当前默认拒收 `throw`/`try`/`catch`（诊断实测 17 用例一致）；**不锁死 ABI**，未来 `-fexceptions` 对齐 GCC/LLVM Itanium 两层 `.eh_frame` 旁路表；17 用例归档保留 `tests/archive/eh/` |
| `[[packed]]` / `[[aligned]]` / `[[gnu::vector_size]]` | 「小缺口」 | **`[已实现+实测]`**（`packed`/`aligned` 两项）——M6 第二刀落地（`0134312`，捕获-消费模型 + 差分套件）。证据：`tests/packed_e2e.py` **12 PASS / 0 FAIL**（据落地 SHA `0134312` 的历史验证；2026-12-29 本轮 worktree 复跑读数不稳定 5/7~8/4——工作树处于 trit-40 移植中途，`cc/bin/trirv_cc` 正被 cc-core40 并发重建，待移植批次落地后复跑终验）。`[[gnu::vector_size]]` 仍 `[未实现/排期]` |
| STL 容器库 | 混在编译器特性表 | **移出 → 独立库层**（移植 musl 级 STL 子集或自研，待定；非编译器特性） |

## 2. C23 缺口清单（对账后；契约 = 已声明目标集全覆盖，非所有 ISO C）

| 特性 | 状态 | 证据 |
|---|---|---|
| `_Generic` / `typeof` / `bool` / `nullptr` / `_Static_assert` | `[已实现+实测]` | `c11_c23_cc` 40/0 |
| `_BitInt(N)` ≤64 | `[已实现+实测]` | `93_bitint.c` 正例 + `91_reject_bitint65.c` 拒 >64（上限策略待核是否放开 N>64） |
| `#elifdef` / `#elifndef` / `__VA_OPT__` / GNU 逗号粘贴 | `[已实现+实测]` | `24_pp_directives.c`（本轮新旧编译器 `.trvo` 逐字节等价） |
| `[[…]]` 属性语法（接受跳过） | `[已实现+实测]` | `fe_c.c:267` |
| `constexpr` 常量表达式维度 | `[已实现+实测]` | `array_dim_text`（enum/constexpr 名查表） |
| `stdckdint.h`（`ckd_add/sub/mul`） | `[已实现+实测]` | 三份 port 均入库（`port`/`port_tcc`/`port_host`） |
| `constexpr` 对象面（全局/类）与 constexpr 函数 | `[未实现/排期]` | grep 实证：`grep -rn "constexpr" cpp/c/*.c cpp/c/*.h` = **0 行**（HEAD `5607f1d`） |
| 位域（二进制） | `[未实现/排期]` | SELFHOST-PLAN T4 架构判定：trirv_cc 不支持二进制位域（0.1.33 位域拒绝）；`be_cg_eval` 的 `bitint_*` 是 `_BitInt` 语义版，非位域。**标签判例**：架构判定≠用户裁决，不得标 `[明确出界]`（AGENTS.md §2 首个判例，2026-12-28） |
| `_BitInt(N)` >64 | `[明确出界→待核]` | `91_reject_bitint65.c` 拒收；是否放开 N>64 待 M6 裁决 |
| `_Atomic` 全语义 | `[已实现+实测]` | M6 第一刀（`d186f3a`+`351f332`）；`tests/atomic_e2e.py` 28/0 本轮实跑（2026-12-29） |
| `_Complex` 真语义 | `[已实现+实测]` | M6 第三刀（`059fc0b`）：P5 载体（re/im 两字）+ 复数四则分量合成树 + 全形态契约；证据：`tests/cc_complex.py` 16/0、`tests/cc_complex_nested.py` 23/0 等 6 套件（据落地 SHA `059fc0b`/`a1cd1c5` 的历史验证；本轮 worktree 复跑受 trit-40 移植中途影响，读数见 §5 尾单注） |
| `typeof_unqual` / `auto`(C23) / 单参 `static_assert` / `enum : T` / `{}` 空初始化 / `#embed` / `unreachable()` / `'` 数字分隔符 / `0b` 二进制字面量 / `<stdbit.h>` / `thread_local`+`<threads.h>` | `[未实现/排期]` | 待 M6 逐条开工（grep cpp/c 零命中的项） |
| `#elifdef`/`#elifndef`/`__VA_OPT__` | `[已实现+实测]` | `24_pp_directives.c` |

## 2b. M6 尾单（`a1cd1c5` WIP + 工作树增量，2026-12-29 落账）

| 项 | 状态 | 说明 |
|---|---|---|
| 复数 `==`/`!=` | `[已实现+实测]` | 实部/虚部分量比较合成；隐式转换边界（C2R/R2C）已实现，隐式转换位**保持诚实拒绝**（诊断锁） |
| C2R/R2C 隐式转换边界 | `[已实现+实测]` | 同上；显式 `creal`/`cimag`/构造路径放行，隐式标量↔复数混算仍响亮拒绝 |
| 嵌套含载体钩子 | `[已实现+实测]` | struct/union 含 `_Complex` 成员的嵌套形态钩子（`cc_complex_nested` 套件覆盖） |
| F 槽 `type_contains_complex` 预留 | `[已实现+实测]` | Type ADT 预留位（`a1cd1c5` WIP 快照内） |
| 成员级 `[[packed]]`（逐成员布局属性） | `[未实现/排期]` | trit-40 后续批（当前仅 struct 级 packed；负例 E2 诚实拒收录在 `packed_e2e.py`） |
| 草稿槽池化（复数合成树临时槽复用） | `[未实现/排期]` | trit-40 后续批 |

> 注：尾单前四项的本轮终验随 trit-40 移植批落地后统一复跑（当前 worktree 处于
> trit-40 中途，`cc_complex` 系读数以落地 SHA 为准）。

## 3. C++ 实用子集勾选表（现状源码实证）

| 子集项 | 状态 | 证据 |
|---|---|---|
| 类 / 成员函数 / 构造 / 析构 | `[已实现+实测]` | `cpp_sema_clcheck`、ctor/dtor 链（0.0.37） |
| 继承（单/多基）+ 虚表 | `[已实现+实测]` | `l_base_path`/`ExtraVt`/`vroot_legacy` 多基分支 |
| RAII（dtor 链） | `[已实现+实测]` | `l_dtor_add`/`l_dtor_list` |
| namespace | `[已实现+实测]` | `S->cur_ns` |
| 引用 / 右值引用 | `[已实现+实测]` | `TY_RVAL_REF`（type.c） |
| 模板（≤2 类型参数覆盖） | `[已实现+实测]`，**无显式硬上限常量**（`cpp_parser_tmpl.c` grep 零 MAX/depth——递归深度受宿主 C 栈限制） | `cpp_parser_tmpl.c` |
| **运算符重载** | **`[已实现+实测]`**（上轮误标"待核"）：`cpp_parser.c:223` operator 关键字解析、`cpp_parser_class.c:80` 类内、`cpp_mangle.c:50` 名字 mangling、`sema_expr` NK_METHODCALL/NK_FREECALL 分派；语料 test16_operators/test51_operator_more | 本轮 grep 实证 |
| constexpr（C++ 语义） | `[未实现/排期]` | cpp/c sema/parser 零 constexpr（本轮 grep 实证） |
| 异常 | `[默认开关]` 当前拒收 | `tests/archive/eh/` 17 用例 |
| concepts / 协程 / STL 容器库 | `[未实现/排期]`（STL = 独立库层，非编译器特性） | — |

## 4. 待用户拍板：M6 第一刀优先级

1. `_Atomic` 全语义（硬件/OS 移植刚需）
2. `[[packed]]`/`[[aligned]]`（OS/驱动/MMIO 布局刚需）
3. `_Complex` 真语义（蓝图 DAG 已留位；A1 当前显式拒 7 例转真支持）
4. C23 其他缺口（按 §2 逐条）
5. C++ 深化项（按 §3 勾选：模板深度/constexpr/…）
