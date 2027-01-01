# 架构蓝图 2026-12-24：逐函数流式 + Phase Arena + 单一真值 + 三态工具链

状态：**方向定稿；W4.1d 已收口（`a5156f1` heap 27.976% ≤28.00%，`ec887b5` A-7 全量 301/301），W5.2 首片已落地并推送（`701cb39`/`05c0d91`，heap 27.950%）；W5.2 余片按 [`w52-execution-plan.md`](w52-execution-plan.md) 推进**。本页是 2026-12-24 用户综合决策的仓库落点；
里程碑语义不改写（M5 = 前端合流去 cfront、M6 = 语言特性完备化，ADR-59），新专项进工作线。
配套证据：[`w41d-hole-match-recon.md`](w41d-hole-match-recon.md)、
[`memory-table-registry.md`](memory-table-registry.md)、[`heap-phase-probe-trace-design.md`](heap-phase-probe-trace-design.md)。

## 0. 三件拍板（2026-12-24，已定）

| # | 拍板 | 决策 | 边界 |
|---|---|---|---|
| 1 | RFC-M4-07 方案 A（enum-VLA 6） | **有条件重开（修复点待放行）** | 修复点在 **`cc/cc.c` 的 `is_vla_decl_ahead`**（`:4977`，判别行 `:5014`）——6 个函数只是住在 `cpp/c`，解析它们的是 C 前端（§8-3）；红锁 `tests/hir_enum_vla.py` 已写（基线 15 PASS / 16 FAIL）；what-if：6/6 翻转、恰 2 个 diffid 输入变化，须走基线前移 |
| 2 | `_Complex` 7 的 A1/A2 | **A1（显式拒绝）** | `_Complex` 在 HIR 路径本就不支持；A1 = legacy 退役后编译器对 `_Complex` 出诊断并非零退出。`90_reject_complex.c:main` **已是** `hir_default_gate.py` / `hir_agginit.py` 的永久边界探针（保持，不改绑）；`aggregate_init.c` 的 6 个 `_Complex` 函数（`sh_static_complex_*` / `sh_bnd_*_complex_*`）由「legacy 编译通过」改为**显式拒绝断言**，同步改 `hir_agginit.py` 与 `trirv_cc_complex.py` 的预期；**删 legacy 前先 grep 全仓与 libc 头文件确认零真实 `_Complex` 依赖**；吃满 0.963 点（估算，须重测）；**语义边界变化需用户批准（A-4 停点确认）** |
| 3 | B 第一刀 | **`P_WRITE_TEMP + P_LABEL`** | `write_trv2` stream/chk 在 write 后 reset；`lt_at` 块在 `reloc_resolve(1)` 后 reset；**不碰 `rec_block_end_keep`** |

## 1. 两堵硬墙 + 第三堵移植墙

| 墙 | 当前实测 | 撞墙点 | 结论 |
|---|---|---|---|
| **内存墙** | 22,558 行 / high_water 14.24M / 631 tryte/行（含碎片）、398 tryte/行（零碎片） | **~8 万行（现架构）/ ~12.6 万行（零碎片）** 打满 50.27M | 必须 **逐函数真流式 + Phase Arena + 句柄 ID**，把内存复杂度从 O(文件) 降到 O(最大单函数+全局符号) |
| **时间墙** | 113 MIPS / 43.11 行/秒 | 100 万行 **6.44 小时**；1,000 万行 **64.44 小时**（未计模板膨胀） | 必须 **宿主原生交叉 + 三层门禁**；VM 自举只作里程碑证明 |
| **移植墙** | GCC 16 需 C++14、LLVM 23 需 C++17 | 不是 17 份 EH TU，而是模板引擎 + SFINAE + `constexpr` + STL | 不硬造第二个 GCC；走 **GCC 4.7.4 接力链 + 宿主交叉 LLVM** |

## 2. 六项架构变更（确定，不再讨论）

| # | 变更 | 核心 | 首批落点 |
|---|---|---|---|
| **1** | **逐函数真流式 + Phase Arena + 句柄 ID** | 内存复杂度 O(文件) → O(最大单函数+全局符号) | W4.1d：`P_WRITE_TEMP`/`P_LABEL`；后续 `P_PARSE`/`P_HIR` 按对象生命周期扩 |
| **2** | **SPLIT-CC 6 模块** | `lex/pp` · `fe_c/fe_cpp` · `hir` · `opt` · `be_trirv` · `driver`；`cc/main.c` <100 行 | Week 5–10，每模块 `diffid` 0 差异 |
| **3** | **单一真值** | legacy 退役 + 私有编码转正 + 语义单点查询 | W4.1d A 轨：逐符号分类 + 冻结 oracle；A1/A2 后分批删 |
| **4** | **三态工具链** | M1 宿主原生交叉（主力）+ M2 VM 自举（里程碑）+ M3 增量缓存 | Week 5–12 并行 |
| **5** | **三层门禁** | Tier 0 ≤30 秒（宿主，**待建：前置 M4-1 `cc_host`**）+ Tier 1 2–5 分钟 + Tier 2 独占串行（里程碑/夜间）；现行三档以 `docs/hard-gates.md`「门禁使用口径」为唯一真值 | B-1 先修 W4.1 并发 TIMEOUT |
| **6** | **移植规范 + 自举阶梯** | `_Complex` 真语义 + 17 EH TU + GNU 扩展 + 调试信息 + sysroot + GCC 4.7.4 接力 | Month 4–12 |

## 3. 四根支柱与明确不做

```text
逐函数流式 + Phase Arena 毒化 + 纯净 Typed-HIR + 宿主交叉三态工具链
```

**明确不做**：GCC 3.0 GGC · LLVM C++ 模板全套 · 硬造第二个 GCC · VM 日常开发 ·
单一全量门禁 · 全 TU 驻留 · 裸指针 IR · 双路径并存 · 私有编码魔法值扩散。

## 4. W4.1d 修正版（Week 1–2）

### 4.1 已接受的 6 处阻断修正

| # | 原稿错误 | 修正 |
|---|---|---|
| 1 | `rec_block_end_keep` 当 postasm | 它在 **parse 阶段**（`cc/cc.c:8611`），`FBLOCKS` 活到 concat；归 **P_HIR/P_LONG**，第一刀不碰；请求时刻 `maxhole=70,614`（不是 125,001） |
| 2 | enum-VLA 6 的位置 | 6 个函数**住在** `cpp/c`（`cpp_ir_expr.c:1152`、`cpp_ir_stmt.c:333/367/729/1232/1769/1812`；`IR_MAXARGS` 是 `cpp_ir.h:22` 枚举常量），但**修复点在 `cc/cc.c`**（`is_vla_decl_ahead`；`cpp/c` 没有自己的 C parser。初稿把修复点写成了 `cpp/c`，§8-3 订正） |
| 3 | A-1 `lh 0.75→0.70` 当独立收益 | 单独 −8,190，但 **B+A0 比 B +1,485**；移出 legacy 轨，B 后重测，不降就弃 |
| 4 | 按行数整体删 `Node*` 473 / `expr_type_adt` 165 | 混有 C 前端 AST/HIR 边界合法代码；改为**逐符号分类**（legacy-only / HIR 边界 / 共享）+ `hir_dual` 先改绑冻结 oracle 再删 |
| 5 | `lt_at` 在 `assemble_all` 后 reset；token 段进 bump arena；`write_trv2` 当 P_POSTASM | `reloc_resolve(1)` 仍用 `find_label→lt_at`，reset 点在 **reloc 之后**；token 段 `tok_release` 逐段 free，**不进 bump arena**；stream/chk 是 **P_WRITE**；`rlx_mark2` 是 realloc 增长，先精确容量或单独区域 |
| 6 | 目标数值当事实 | 请求时刻 `maxhole=70,614`；**27,450 是测量偏差**；4.46M Top-N 口径 = 未归因 4.46M 的 ≥90%；**B-6 ≤28% 不预设**（已测 B=28.17%、B2=28.07%、B3=28.05%）；A-6 ≤26.5% 是估算必须重测 |

### 4.2 轨道 B · `wt-arena`（约 3.5 天 = B-1…B-7 各约 0.5 天）

基线 `ee313b7`（代码仍 `ddb1548`，22,558 行，sha16 `dc706e54ffc2dacb`，`selfhost_heap=14,240,493=28.33%`）。
`BASE-A2` = `unbounded_strfmt` 31 / `fixed_char_buf` 182 / `raw_ptr_cast` 138，合计 351（锁上限 31/182/140 = 353），**只减不增**
（新代码不得引入新的指针强转文本）。对象级生命周期表见 [`w41d-object-lifecycle.md`](w41d-object-lifecycle.md)。

| ID | 任务 | 验收 |
|---|---|---|
| B-0 | 建 worktree `feat/w41d-phase-arena` @ `ee313b7`，核对基线 | 只读确认 |
| B-1 | W4.1 测试调度独占/串行（`w41_streaming_memory.py` 等） | 298 套 0 TIMEOUT（并发压测下首跑 TIMEOUT 已有先例） |
| B-2 | 对象级生命周期表 `docs/arch/w41d-object-lifecycle.md` ≤150 行：allocation site / owner / first-last use / reset 点 / 是否早释放 / 是否 realloc 增长；分类 `P_WRITE_TEMP`/`P_LABEL`/`P_RLX`/`P_PARSE_TEMP`/`P_HIR_LONG`；27,450 标测量偏差；Top-N 口径明确 | 报告落盘 |
| B-3 | Arena 原语：**复用 `cc/arena.c`**——已核实 `cc/cc.c:23` 是 `#include "arena.c"`，原语（`void*` 返回、块链 + 复用链、`arena_reset` 留首块）**已在自举单元内**，不新写第二套；只补毒化开关（`arena_poison_enable` setter + 编译器 `--arena-poison`；guest 无环境变量，宿主列另认 `TRV_ARENA_POISON`）；先在固定大小、无早释放、无 realloc 的对象上验证 | `arena_unit` 三列关/开两种模式 + `--red` |
| B-4 | 第一刀 `P_WRITE_TEMP`：`write_trv2` stream/chk，**write 后 reset**；不碰 `rec_block_end_keep` | `diffid` 0 + 毒化通过 |
| B-5 | 第二刀 `P_LABEL`：`lt_at` 块，**`reloc_resolve(1)` 后 reset**（不是 `assemble_all` 后） | `diffid` 0 + 毒化通过 |
| B-6 | `P_PARSE` 只收 PP/宏 scratch；明确排除 token 段（逐段 free）、AST（函数级 Arena）、FBLOCKS（realloc→concat）、`rlx_mark2`（realloc）；**自主追加 `P_HIR` 时同样禁止碰 FBLOCKS 及一切 realloc 增长对象**（`PP_OUT`/`PMACROS`/`SYM.FNS`） | `diffid` 0 + 毒化通过 |
| B-7 | 全验收：毒化 + `diffid` + `L3` + `hir_dual` 1144/0 + `cpp_ir_dual` 2100/0 + `std_lock` 217/0 + `BASE-A2` 31/182/138（合计 351；上限 353，只减不增）+ `selfhost_heap` 实测 + `L3` <100e9 + 全量由里程碑手跑唯一一次（`TRV_GATE_FULL=1 sh tools/ci_local.sh`；日常推送不跑；口径见 `docs/hard-gates.md`「门禁使用口径」2026-12-24 二次修订） | **实测为准，不预设达标**（B 轨堆收益上限估计 ≈ 0.105 点，见生命周期表 §5） |

**B 停手红线**：`diffid` 差异 / 毒化崩溃 / `BASE-A2` 越线 / 堆 >33% 或反升高于 28.33% /
`L3` 失败 / 新 HIR 节点 / 放宽 `cc/hir.c` / `cc/cc.c` 净增 >300 行 / 自主追加池时碰 `FBLOCKS` 或任何 realloc 增长对象。

### 4.3 轨道 A · `wt-legacy`（约 1–1.5 天 + 停点）

| ID | 任务 | 验收 |
|---|---|---|
| A-0 | 建 worktree `feat/rfc-m406-legacy-retire` @ `ee313b7` | 只读确认 |
| A-1 | **移出**：`lh 0.75→0.70` B 后重测，不降就弃 | — |
| A-2 | enum-VLA 6：红锁已写（基线 15/16 红）；修复 = `cc/cc.c` `is_vla_decl_ahead` 最窄规则（维度恰为一个当前可见的枚举常量）+ 可见性助手，同批修 DEF-ENUM-SHADOW-01；**须放行改 `cc/cc.c` + 迁移 2 个 diffid 输入基线**（A-4 停点裁决项） | 改前红 ✓ + 改后绿（what-if 30/1）+ 审计（恰 2 输入） |
| A-3 | 逐符号分类 + oracle 替换设计 `docs/arch/w41d-legacy-plan.md` ≤150 行：legacy-only / HIR 边界 / 共享；`diffid`/`hir_dual` 活旧路径 → 冻结 golden SHA + 对象契约；删除顺序；`_Complex` 7 的 A1/A2 对比 | 报告落盘 |
| A-4 | **停点**：等用户确认重开方案 A + 等 B 合入；**严禁删 `eval_*`/`gen_*` 主体** | — |

A-4 后：A-5 rebase B 并重测 A-1；A-6 只删 legacy-only，`hir_dual`/`cpp_ir_dual` 先改绑冻结 oracle，每批重测堆；A-7 A1 显式拒绝 + 末批全量。

### 4.4 合入顺序

```text
B 完成 → 汇报 → 用户确认 → 合入 origin/cpp-frontend（推送）
A-4 停点 → 用户确认「重开方案 A + A1」
A-5 rebase → A-6 分批删 → A-7 全量 → 推送
```

**Week 2 末**：堆实测（不预设）+ 单一真值 + 13 回退清除（A1）+ 298/298 全绿。

## 5. 中期（Week 3–12）

| 阶段 | 内容 | 硬验收 |
|---|---|---|
| **W5.2 首片**（Week 3–4） | 统一词法/预处理/诊断层；首片 ≤50 行 `cc/cc.c`；`SourceLoc` 行列表示 | **条件绑定：W4.1d 堆实测 ≤28.00% 才启**；每片 `diffid` 0 + 堆实测；撞 33% 停 |
| **SPLIT-CC**（Week 5–10） | `lex/pp` → `be_trirv` → `hir` → `fe_c/fe_cpp` → `opt` → `driver`；`cc/main.c` <100 行（6 模块估算合计 21,500 行，比 22,558 少约 1,058 行 ≈ legacy 退役规模，估算） | 每模块 `diffid` 0 + `L3` + dual 锁 + `std_lock` + `BASE-A2` + 堆不升 + 全量 |
| **逐函数真流式 + IR 句柄化**（Week 9–12）**【deferred，见下方 2026-12-27 状态更新】** | 解析一个函数→降低→发射→reset；`P_LONG` 只留全局声明/类型/字符串/导出符号；裸指针→整数 ID；`-emit-hir` 无损往返 | 50 万行 TU（**合成/常规头文件级**）峰值 ≤35%；`--arena-poison` 0 崩溃；`diffid` 0。真实 GCC/LLVM 宏展开级 TU 的「可编」是 **Week 52** 口径（见 §6） |
| **三态工具链 + Tier 门禁**（Week 5–12 并行） | 宿主 `cc_host`（M4-1：难点是 64 位宿主 `sizeof(long)` / 字节序 / 有符号移位与 VM 三进制算术的逐字节对齐，不是把 C 源编过）、Tier 0 ≤30s、Tier 1 2–5min、Tier 2 独占串行、内容寻址 `.o` 缓存/PCH | `cc_host` 与 VM **输出字节一致（含跨位宽/符号边界用例）**；三层运行器已建：Tier 0 = 14 套（19.6s，契约+`--red`）、Tier 1 = 全集−9 排除集 302 套（warm 109.7s，冷缓存落 2–5min 带）、Tier 2 = 全集（单真源 = ci_local 全量 + EXCLUSIVE 串行尾）；`cc_host` 已是现状（`build_host_cc` + M4-1a 矩阵）；`.o` 缓存/PCH 先剖面后决策（L1a-6/7） |

> **执行口径（2026-12-24 用户裁决）**：W5.2/W5.3 的历史「堆 ≤48% / ≤48.5%」验收线已撤销；统一按本页 §5/§7「每片 `diffid` 0 + 堆实测、撞 33% 硬停」执行；W5.2 出口仍以双语全量回归为准。执行片序与阶段 A–D 见 [`w52-execution-plan.md`](w52-execution-plan.md)。

> **2026-12-27 状态更新**：Tier 0 最小实现 `e4b76df`（14 套 / 6.4s，未接 pre-commit、无漏成员自证）；`gate_fast --quick/默认/--full` 实测 16s/304s/302s；全量 309/0、898.9s（`JOBS=16`）。Tier 1/2 与内容寻址 `.o` 缓存/PCH 仍未建，见 [`three-state-toolchain-recon.md`](three-state-toolchain-recon.md)。
> **同日二次更新（ASan 提速批）**：`cc_driver.c` TRVO 导出单遍索引落地（`eaccf0e`），`gate_fast` 默认 **304s → 148s**，本表「Tier 1 2–5min」目标以 `--quick` + 默认档双轨达成；全量 310/0、672.3s（`lsan_audit` 606→41s）。见 [`asan-optimization-plan.md`](asan-optimization-plan.md) §8。

> **逐函数流式 + IR 句柄化（G4）：deferred，勿遗忘**（2026-12-27 两轮实测裁决）。SPLIT-CC 后按
> [`w53-g4-arena-rfc-draft.md`](w53-g4-arena-rfc-draft.md) 做了两轮只读原型与配对测量
> （[`g4-0-prototype-report.md`](g4-0-prototype-report.md)，scratch 工具与补丁保留在 `tmp/g4-0/`，未入主线）：
> **G4-0b**（历史判定）与 **G4-0**（token slab + PP sink 阶段 1）均 NO-GO——堆峰值仅 −0.0862 点（官方配对）、
> `frag_gap` −2.47%（<10% 门槛）、C2 +0.7276e9（>0.3e9 门槛），T2.3 三项全不达标；A1 剖面确认
> ≥64KB 大请求 −62.34% 里大部分是阈值迁移，不是真实收益，洞结构未变（98.99% 洞 <6,561）。
> **重启条件**：堆 ≥31%（当前 28.2%，距 33% 硬停 4.8 点）或多模式库态。**重启前置**（按序）：
> ① C2 斜率归因做实（主线 ~60.4e9 / 70e9 帽）；② PP sink 阶段 2（`PpSink` pull 模式，消除双份 1.5M 拷贝）；
> ③ 收益主力评估转向 G4-4 freearenas/相邻合并；④ RFC §7 四个未决问题需用户拍板；
> ⑤ 同步 `tok_selftest`/`std_lock` 账本/毒化开关比/全量。A1 配对测量工具已可用
> （`tmp/g4-0/a1_profile_split.py`），重启时直接复核，无需重新摸索。

**Week 12 目标（目标，不是事实）**：`cc/cc.c` 6 模块 / 22.5K 行堆 ≤24% / 50 万行合成 TU ≤35% /
日常门禁 ≤30 秒 / 崩溃复现单函数 / IR 无损双向 / legacy 单一真值。

## 6. 远期（Week 13–52）

| 阶段 | 内容 |
|---|---|
| Month 4–6 · **C 接力关键路径** | 最小 GNU 子集 + sysroot 骨架 + 自举阶梯 **GCC 4.7.4 → 过渡 C++11/14 GCC（8/10/11）→ GCC 16（需 C++14）/ LLVM 23（需 C++17）**；4.7.4 不能直接编后两者；此轨不等 17 EH TU **【2026-12-27 用户裁决：不实施、不排期——编译器尚未开发完成/稳定；本行保留原文仅作历史路线记录】** |
| **TriRV-Binary ABI 规范 + LLVM 23 `lib/Target/TriRV` 骨架**（2026-12-27 战略备选） | **未立项远期备选——勿自动排入当前主线**（先回 trirv_cc C23/C++ 实用子集特性主线；立项时 ABI 规范 docs-only 可先行） |
| Month 4–6 · **tricpp 完备轨**（与上并行，允许顺延到 Month 7） | `_Complex` 真语义（A1 后 7 例转真支持，约 1 月）、17 份 EH TU（RFC-M4-01 路径 B，约 1.5 月）、模板深度/内存（约 3 周）、GNU 扩展（约 1 月）、调试信息（约 1 月）——串行合计约 5.25 月，装不进 3 个月窗口，故分轨 |
| Month 6–8 | sysroot/链接契约、multilib、libc/POSIX 工具交叉（14 周 ≈ 3.2 月） |
| Month 8–12 | LLVM Support/ADT 移植（4 周）；`llc` TriRV Target：**最小冒烟 Target 2 周，完整 ABI + ISel + FrameLowering 另计 2–3 个月**；过渡编译器拉现代 GCC 16 / LLVM 23。**`llc` 陷阱：LLVM IR `shl x, 1` 按 LangRef 是 ×2，必须 lower 成乘 2/加法，严禁映射到 TriRV trit 移位（×3）；三进制移位只能走自定义 intrinsic** |

**口径区分**：Week 12 的「50 万行 TU ≤35%」指合成/常规头文件级输入；**Week 52** 的验收是真实 GCC 16 / LLVM 23
源码级 TU（宏展开、模板膨胀后）可编——两者不是同一把尺，不得互相引用。

**战略**：走 **A（C 接力链）+ B（宿主交叉）并行**，不硬造第二个 GCC；`tricpp` 保持精悍可验证。

## 7. 关键路径与红线

```text
W4.1d → W5.2 → SPLIT-CC → 逐函数流式 → 三态工具链 → C/C++ 硬边界 → 自举阶梯
```

**段序状态（2026-12-28）**：W4.1d ✓ → W5.2 ✓ → SPLIT-CC ✓ → **逐函数流式 = deferred**（G4 两轮实测
NO-GO，重启条件与前置见 §5 状态更新；工具与报告已留存）→ 三态工具链 = Tier 0 已落、Tier 1/2 待建
（当前活跃工作面，见 [`three-state-toolchain-recon.md`](three-state-toolchain-recon.md) §5 的 L1a-2..9）。

**硬红线**：`diffid` 任一差异 / `--arena-poison` 毒化崩溃 / `BASE-A2` >140 或 >353 /
堆 >33% 或反升 / `L3` 失败或 ≥100e9 / 新 HIR 节点 / 放宽 `cc/hir.c` / `cc/cc.c` 净增 >300 行/步 /
隔离全量 FAIL / `_Complex` A1/A2 未决前删 `eval_*`/`gen_*` / `hir/` 含 `Node*`/`expr_type_adt` /
`rec_block_end_keep` 进 P_POSTASM / `lt_at` 在 `assemble_all` 后 reset / token 段进 bump arena /
A-1 在 B 前合 / 整体删 473/165 / 无限磨 3,132 tryte / `git add -A`。

## 8. 执行期订正（2026-12-24，W4.1d 进行中；以对码与实测为准，覆盖上文相反表述）

| # | 上文原表述 | 对码 / 实测 | 证据 |
|---|---|---|---|
| 1 | `BASE-A2` 140/353 | 现值 `raw_ptr_cast` 138、合计 **351**；锁上限 140/353 | `tests/unsafe_block_lock.py`（31 PASS） |
| 2 | `TRV_ARENA_POISON=1` | **guest 无环境变量**（`vm/c/vm.c:2379` `envp=NULL`；`port_rt.c:553` `getenv` 恒 NULL）→ 开关 = `arena.c` 的 `arena_poison_enable` setter + 编译器 `--arena-poison`；宿主列另认 env | `tests/arena_unit.py`（21/0，`--red` 3 红）、`tests/w41d_phase_arena.py` |
| 3 | A-2 修 `cpp/c` | 修复点在 `cc/cc.c:5014`（`is_vla_decl_ahead`）；what-if 6/6 翻转、`cc.c` 自身 1,034 函数 HIRFN 分布逐行不变、恰 2 个 diffid 输入变化 | A 轨 `docs/arch/w41d-legacy-plan.md` §2 |
| 4 | （未登记） | **DEF-ENUM-SHADOW-01**：枚举常量被局部变量/形参遮蔽时静默错编（两轨皆错），与 S28 同根因（`parse_primary:3405` / `named_const:2748`）；what-if 修复对 59 个可编单元 0 波及 | 同上 §2 |
| 5 | A-6 是 ≤28% 的主杠杆（−0.963 点） | 调用图分类：legacy-only 仅 **5 函数 / 406 行**，`eval_*` 8 个全部共享；−0.963 点未实测 → **≤28.00% 目前没有已证实的杠杆** | 同上 §0 #2/#4、§1 |
| 6 | `_Complex` A1 = 改绑 1 探针 + 6 例 | `_Complex` 是已交付的 P5 子集：`cc.c` 8 函数 + `type.c`；**14 个套件**引用 → A1 = 撤特性 + 改写 14 套件 | 同上 §3 |
| 7 | B 轨首刀可回收 ≤0.105 点 | 配对实测 ≈0（V0 14,180,922 / V1 14,171,931）；V0 官方布局 postasm 只涨一次 RLX realloc 18,450；B-3 单独即 −59,571（源码体量的堆台阶位移）→ **B-6 未启动** | B 轨 `docs/arch/w41d-object-lifecycle.md` §0/§5.1 |
