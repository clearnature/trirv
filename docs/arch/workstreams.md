# 工作线（workstreams）：功能维度，与里程碑交叉

**命名空间规则（2026-12-20 用户裁决，[`ADR-59`](../ADR-59-MILESTONE-AND-WORKSTREAMS.md)）**：里程碑是**时间轴**，工作线是
**功能维度**。这次决策新定义的工作项（退可守底座 / 安全 Profile / 证明内核 / Rust 预留 / LLVM）**属于「工作线」，不是
「里程碑」**；原 M5 / M6 里程碑语义不变，蓝图 §4.2 不改写。工作线是跨里程碑并行推进的专项，与主线交叉，不是一对一映射。

状态（2026-12-24 刷新）：**工作线已部分启动；主线 M4 按当前子集收官，M5 仍在前段（W5.2 首片已落地并推送，W5.2 余片进行中；W5.3 未开始）**。
本页登记名字、阶段、落点与各线任务；各线细则在对应小节（开工前先把
[`ADR-59`](../ADR-59-MILESTONE-AND-WORKSTREAMS.md) §八「待收紧」逐条对齐并回填）。
当前：BASE 线 BASE-1 已完成；TSP-1 盘点、KC 阶段 0 规格、RF-1 五篇接口预留文档已落（2026-12-22，
仅文档）；TSP-2/3、KC 内核代码、RF-2/3 未开工；LLVM 线未启动。M3/M4/M5 最新判断见
[`m3-m4-blueprint-audit-2026-12-23.md`](m3-m4-blueprint-audit-2026-12-23.md) 与
[`w22-remaining-reorder.md`](w22-remaining-reorder.md) §15。历史 2026-12-20 的“五条线都没有开工”快照已过时。
改动触发：新增工作线、某线的阶段或落点变了、某线开工 / 收官。

## 〇、2026-12-24 架构方向（W4.1d 修正版）

**方向定稿**（详见 [`architecture-blueprint-2026-12-24.md`](architecture-blueprint-2026-12-24.md)）：
逐函数流式 + Phase Arena（按生命周期分池，非统一物理 arena）+ 句柄 ID；SPLIT-CC 6 模块；
单一真值（legacy 退役、私有编码转正）；三态工具链 + 三层门禁；移植走 GCC 4.7.4 接力链 + 宿主交叉 LLVM。
**三件拍板**：有条件重开 RFC-M4-07 方案 A（修 `cpp/c`，不动 `cc/cc.c` 的 `parse_vla_decl`）；
`_Complex` 7 选 A1 显式拒绝；B 第一刀 `P_WRITE_TEMP + P_LABEL`（不碰 parse 阶段的 `rec_block_end_keep`）。
**W4.1d 修正版**：B 轨 3 天（对象生命周期表 → 复用 `cc/arena.c` 原语/毒化 → `P_WRITE_TEMP` → `P_LABEL` →
`P_PARSE` scratch → 全验收，实测不预设 ≤28%）；A 轨 2 天（`cpp/c` enum-VLA 6 红锁 → 逐符号分类 + oracle 替换 → A-4 停点）；
B 先合、A rebase 后分批删 legacy。当前堆 28.33%，W5.2 仍条件绑定堆实测 ≤28.00%。

## 一、里程碑定义（不变）

决策原文（落档时必须明确写）：

> - M4 = C23 完整 + C++ 前端统一（进行中）
> - M5 = 前端合流去 cfront（原语义不变）
> - M6 = 语言特性完备化（原语义不变）
> （以上为 2026-12-20 裁决原文；2026-12-23 当前进度见下表：M4 已按当前子集收官，M5 主线未开始，M6 未开始。）

里程碑表以蓝图 [`ARCH-ROUTE-B-BLUEPRINT.md`](../ARCH-ROUTE-B-BLUEPRINT.md) §4.2 为准（本页不复制、不改写）。按 §4.2 的口径：

| 里程碑 | 蓝图 §4.2 的定义 | 当前进度（2026-12-23 刷新） |
|---|---|---|
| **M4** | **C23 完整 + C++ 前端统一**（决策原文）。蓝图 §4.2 的 M4 行只列当时剩余的工作：C++ 前端类型统一（`CType` → 统一 `Type*`）；`cpp/src` 正式退役；并行期增设 IR 直出试验轨（X1） | **已按当前子集收官（2026-12-23）**：C23 目标集 40 PASS / 0 FAIL / 0 XFAIL；M4-pending 14/14 清零；X2 默认直出、`cpp/src` 7 模块 + `transpiler.py` 已删；Golden/L1/L2/L3/diffid 成立；17 份 EH TU 按 RFC-M4-01 延至 M5；T2-b-4 等开放项与完整 C++23/C23 不在此声明内 |
| **M5** | 前端合流去 cfront：`tricpp` 直接发射共享 Typed-HIR，删除 C 文本生成管线；接入写侧规范审计。前置 = 流式编译评估通过（ADR-48） | **未结束，主线未开始**：已完成 M5 前段准备——W5.1a/b 内存治理（token 段 368,640 tryte ≤5M；377K 总峰值 38.60% ≤40%）、S18–S28 回退清理 119→13（99.5%）、BASE-1 与 TSP-1/KC-0/RF-1 文档；**W5.2/W5.3 未启动**、RFC-M4-01 17 EH TU 未实现、RFC-M4-06 Phase 1 余 13（Phase 2/3 只读评估完成，被 13 边界/mode 0 oracle 阻断）；W4.1b 堆治理落地：29.81%；W4.1c-1 `caa4442`（OFF_CHK32+标签哈希0.75）+ W4.1c-2/3 `ddb1548`（atom 名块池+3-tryte 索引）已落 → **14,240,493 / 50,266,112 = 28.33%**（距 ≤28% 还差 165,982/0.33 点；隔离全量 298/298 PASS）；Day1–2（2026-12-24）统一视图只读盘点完成（`memory-table-registry.md` + probe trace 设计 + 私有编码原地升级）；**2026-12-24 架构蓝图定稿**（`architecture-blueprint-2026-12-24.md`）：W4.1d 修正版 B 轨 `P_WRITE_TEMP+P_LABEL` + A 轨 `cpp/c` enum-VLA/legacy 逐符号分类，B 先合、A rebase；W4.1c 后续暂停待 W4.1d；Phase2/3 只读 −0.96 点且阻断→不删（留 W5.3/Phase2 后）；S28 enum-VLA 有条件重开方案 A（修 `cpp/c`，不动 `cc/cc.c`） |
| **M6** | 语言特性完备化：C++23 现代特性（蓝图 M6 行里的「C23 目标集」是「已提前做到」的备注与「XFAIL 归零」闸门——已满足，不是待办） | 未开始：概念约束、协程未做（函数 / 类模板、实参推导已在 `cpp/c` 子集内实现）；Layer 1 语言接入契约层入口 = W5.3 完成并获用户放行 |

**C23 的位置（2026-12-20 用户更正后核对）**：C23 支持早已实现——2026-12-05 `c410127` 落地主线（31 PASS / 0 FAIL / 1 XFAIL，
唯一 XFAIL 是浮点缺口，随 TF45 补上），当前实测 40 PASS / 0 FAIL / 0 XFAIL；M3 / M4 是为了支持 C++23 才做的架构变更（ADR-44
路线 B）。蓝图 M4 行没写 C23，是因为成文时它已在同一天落地、记在 M6 行作「已提前做到」的备注。历史与实测见 ADR-59 §六。

## 二、工作线（新增，功能维度）

| 工作线 | 内容 | 阶段 | 落点 | 状态 |
|---|---|---|---|---|
| **BASE 线** | 退可守底座（静默降级清单 + unsafe 块 + 措辞修正） | BASE-1 | M5 前段 | 已完成 2026-12-22：A1 [`silent-miscompile-catalog.md`](silent-miscompile-catalog.md)、A2 [`unsafe-surface.md`](unsafe-surface.md)+`tests/unsafe_block_lock.py`、A3 「语料内已测」口径与证据回填；后续维护按锁 |
| **TSP 线** | TriRV Safe Profile（安全 Profile） | TSP-1 / TSP-2 / TSP-3 | M5 / M6 / M6 | 进行中：TSP-1 盘点已落 [`tsp-1-ptr-array-ptr-inventory.md`](tsp-1-ptr-array-ptr-inventory.md)（2026-12-22，`b82b308`）；TSP-2/3 未开工 |
| **KC 线** | 证明内核（mini-CIC + 三进制原生归约） | KC-1 探索 / KC-2 最小可行 | M5 / M6 | 进行中：KC 阶段 0 规格已落 [`m5-proof-kernel-spec.md`](m5-proof-kernel-spec.md)（2026-12-22，`b82b308`）；仓内无内核代码，KC-2 未开工 |
| **RF 线** | Rust 预留（接口文档化 + 契约冻结 + 前端探索） | RF-1 / RF-2 / RF-3 | M5 / M6 / M7+ | 进行中：RF-1 五篇文档已落（2026-12-22，只文档化扩展点；见 §四 RF 线）；RF-2/3 未开工 |
| **LLVM 线** | LLVM 调研 / 移植 | LLVM-1 调研 / LLVM-2 子集尝试 / LLVM-3 移植 | M5 / M6 / M7+ | 未启动（ADR-18：现在不启动） |

决策原文：

> - BASE 线：退可守底座 → M5 前段
> - TSP 线：安全 Profile → M5-M6-M7
> - KC 线：证明内核 → M5-M6
> - RF 线：Rust 预留 → M5-M6-M7+
> - LLVM 线：LLVM 调研/移植 → M5-M7+

## 三、交叉关系

| | M5（前端合流） | M6（语言特性完备化） | M7+ |
|---|---|---|---|
| **BASE 线** | 前段做 | — | — |
| **TSP 线** | 阶段 1 | 阶段 2/3 | — |
| **KC 线** | 探索 | 最小可行 | — |
| **RF 线** | 接口预留 | 契约冻结 | 前端探索 |
| **LLVM 线** | 调研 | 子集尝试 | 移植 |

> M5 期做「前端合流主线 + BASE 线 + TSP 阶段 1 + KC 探索 + RF 接口预留 + LLVM 调研」
> M6 期做「语言特性完备化主线 + TSP 阶段 2/3 + KC 最小可行 + RF 契约冻结 + LLVM 子集」

**工作线与里程碑是交叉关系——不是一对一映射。** 主线（前端合流 / 语言特性完备化）与工作线（并行推进的专项）分开记进度：
M5、M6 的进度只按蓝图 §4.2 的对应行量，工作线的进度按各自阶段量。

## 四、各线任务

### BASE 线：退可守底座（BASE-1 @ M5 前段）

内容（决策原文）：静默降级清单 + unsafe 块 + 措辞修正。

- 2026-12-22 已落：A1 [`silent-miscompile-catalog.md`](silent-miscompile-catalog.md)；A2 [`unsafe-surface.md`](unsafe-surface.md) + `tests/unsafe_block_lock.py`（模式类 31/182/140、登记块 12 行，只减不增）；A3 §6「语料内已测」口径与证据回填（审计/线程/待办文首加限定）。
- 仓内现状：「退可守底座」「unsafe 块」在落档前的仓内文档里 0 命中——是新术语；A2 按编译器源码 unsafe 面口径落档（`unsafe 块` 非新语法）。

### TSP 线：TriRV Safe Profile

| 阶段 | 落点 | 内容 |
|---|---|---|
| TSP-1 | M5 | 阶段 1 |
| TSP-2 | M6 | 阶段 2（含对借用检查的借鉴——那是给 TriRV 自己的 Safe Profile 用的，**不是、也不得被当成 Rust 前端**） |
| TSP-3 | M6 | 阶段 3（成本账过才做；决策一列在 M7+，待收紧） |

分层（决策一的架构图）：L1 词法锁 ✅ │ L2 类型锁 ⏳ │ L3 运行时锁 ⏳——TSP 层 ← M5–M6 建。
「TriRV Safe Profile / TSP」在落档前的仓内文档里 0 命中；三层锁各自所指的仓内实物在开工时对表
（仓内已有的是实现标准词法锁 `tests/selfhost_std_lock.py`）。
2026-12-22：阶段 1 盘点已落 [`tsp-1-ptr-array-ptr-inventory.md`](tsp-1-ptr-array-ptr-inventory.md)（`b82b308`，只读）；TSP-2/3 未开工。

### KC 线：证明内核

| 阶段 | 落点 | 内容 |
|---|---|---|
| KC-1 | M5 | 探索：mini-CIC 类型论基底（Pi / Sigma / 归纳 / 直谓宇宙 / `let` / 字面量 `{0,1,2}`）+ 三进制原生归约 |
| KC-2 | M6 | 最小可行 |

设计、五阶段路线（0 规格 → 1 极小可行 kernel → 2 三进制原语 → 3 编译期 pass → 4 可计算见证）、明确不做与落笔时核对过的
仓内事实，见 [`../M5-pending.md`](../M5-pending.md) 的「极简证明内核」一节与蓝图 §4.2.1。**仓内没有内核代码**；
主线（T2 虚表 / RTTI → X2 → W4 → M4 收官）优先，阶段 0（规格）排在 M4 之后。KC 线阶段与五阶段路线的对应在开工时对齐。
2026-12-22：阶段 0 规格已落 [`m5-proof-kernel-spec.md`](m5-proof-kernel-spec.md)（`b82b308`，81 行）；仓内仍无内核代码。

### RF 线：Rust 预留（接口文档化 + 契约冻结 + 前端探索）

**Rust 预留 = 文档化扩展点 + 契约冻结——不写 Rust 代码，不加 Rust 类型 / 节点 / 语法。**

| 阶段 | 落点 | 内容 | 状态 |
|---|---|---|---|
| RF-1 接口预留 | M5 | 五篇文档（下表）；**只文档化扩展点**——不加任何 Rust 类型 / 节点 / 语法 | **已落（2026-12-22）**：五篇文档见下表；无 Rust 代码/类型/节点；契约冻结仍归 RF-2 |
| RF-2 契约冻结 | M6 | 契约表（下）；**契约冻结不是实现** | 未开工 |
| RF-3 前端探索 | M7+ | Rust 前端：mrustc 移植，或自研子集（5–10 万行 C）；降级产物走 `--hir` 接入 | 未开工 |

**Rust 预留位置（4 个点）**——现状取自 `1ba5d33`：

| 预留位置 | 现状 | 对应 |
|---|---|---|
| Type ADT 扩展槽 | `cc/type.h` 的 `TypeKind` 33 个取值（`TY_VOID` … `TY_OPAQUE`）；既有约定 = 新种类接在末尾、既有数值不变；没有预留区间。`TY_REF` / `TY_GENERIC` / `TY_TRAIT`、生命周期标注槽位是**示意名，未加入** | 预留 1 |
| HIR 节点扩展槽 | `cc/hir.h` 41 个节点枚举名（`HirOp` 20 含 `H_NONE` + `HirStmtOp` 21）；新节点走 RFC 流程（`docs/rfc/README.md` 下一个空号，现登记到 RFC-M4-04 草案） | 预留 2 |
| ABI 扩展条款 | STD-TRV-ABI-01 现有条款不变；胖指针 / enum 布局 / `dyn Trait` / panic 出口 M7+ 才加 | 预留 3 |
| `--hir` 接入点 | `trirv_cc --hir` 读 HIR 1 文本格式（RFC-M4-02 输入边界）——独立前端的降级产物从这里接进共享后端 | 预留 4 |

**RF-1 的五篇文档（2026-12-22 已落；每篇写明「不做 / 要做（文档）」，均为只文档化）**

| # | 文档 | 要文档化的东西 |
|---|---|---|
| 预留 1 | [`type-adt-extensibility.md`](type-adt-extensibility.md) | Type ADT 扩展点：新种类怎么加（接在末尾、既有数值不变）；预留的类型种类与生命周期标注槽位将落在哪里 |
| 预留 2 | [`hir-node-extensibility.md`](hir-node-extensibility.md) | HIR 节点扩展点：新节点走 RFC-M4-0x 的流程、校验器各层的改动面 |
| 预留 3 | [`STD-TRV-ABI-01-extensibility.md`](STD-TRV-ABI-01-extensibility.md) | ABI 扩展条款：怎么加、走什么程序（条款本身 M7+ 才加） |
| 预留 4 | [`hir-frontend-interface.md`](hir-frontend-interface.md) | `--hir` 接入点：独立前端怎么把降级产物接进共享后端 |
| 预留 5 | [`rust-frontend-feasibility.md`](rust-frontend-feasibility.md) | `HirModule` 接口文档化（`HirModule` / `HirFunction` / `HirObject` / `HirNode`——仓内没有 `HirExpr` / `HirStmt`）+ 只读调研（≤200 行）：mrustc 移植可行性、Aeneas / Charon 借鉴、自研工作量估算 |

提纲里点名的验收要求（各自的执行时机在提纲里写明）：独立前端锁（如 `tests/rust_ir_dual.py`）、三面锁、三列链接探针、
Golden 130 条降级 C 逐字节不变。

**RF-2 契约表（M6 冻结；只冻结契约，不实现）**：胖指针布局 / enum 布局 / `dyn Trait` / drop 标志 / panic·unwind 出口 /
生命周期边界 / 无 GC 下的生命周期边界。

### LLVM 线：LLVM 调研 / 移植

| 阶段 | 落点 | 内容 | 状态 |
|---|---|---|---|
| LLVM-1 调研 | M5 | ADR-18 的 P-0 spike 三问：i128 容器的合法化路径是否可行、clang 补丁面有多大、相对 trirv_cc 的码长收益 | 未启动 |
| LLVM-2 子集尝试 | M6 | 以 ADR-18 的 GO / NO-GO 判据为准（三方退出码一致 ≥50 例、musl string 与 stdlib 语料可编译、码长 ≤ trirv_cc 的 1.3 倍） | — |
| LLVM-3 移植 | M7+ | — | — |

- **独立路径**：Rust 前端和 LLVM 移植都是独立路径——不互为前置。
- ADR-18（现在不启动）不被取代：M4 收尾期间不启动，LLVM-1 落在 M5（`TASKS.md` 的「LLVM 不推进」旁已加更新注）。

## 五、M7+ 未归线事项

决策一列在 M7+、但没有归入任何工作线的事项：完整 C/C++、UBIOS 裸机、双域硬件隔离、三进制语义绑定
（另有 TSP 阶段 3 的落点待收紧，见 §四 TSP 线）。

## 六、明确不做（M4 / M5 / M6 与永久项）

| 事项 | 期限 |
|---|---|
| 加 Rust 类型（`TY_REF` 等） | M4 / M5 |
| 加 Rust HIR 节点 | M4 / M5 |
| 写 Rust 前端代码 | M4 / M5 |
| 借壳 rustc 前端 | 永久 |
| 借壳 gccrs 前端 | 永久 |
| 硬加 Rust 语法到 `trirv_cc` | 永久 |
| 把 LLVM 适配当 Rust 移植的前置 | 永久 |
| 把 TSP 阶段 2 的借用检查借鉴当成 Rust 前端 | 永久 |
| M4 碰 Rust 接口预留 | M4 |
| M5 往 Type ADT 加 Rust 类型 | M5 |

## 七、与既有文档的对应

| 既有文档 | 对应 |
|---|---|
| 蓝图 §4.2 里程碑表 | 语义不变，不改写；表后有一段指向本页的说明 |
| 蓝图 §4.2.1「M5 探索项：极简证明内核」 | KC 线在 M5 期间的探索段；标题不回改 |
| [`../M5-pending.md`](../M5-pending.md) | 全页是 M5 里程碑（前端合流）的未完成清单；其中「极简证明内核」一节归 KC 线 |
| 蓝图 §2.4 | 完整蓝图架构图与 Rust 预留位置（本页 RF 线的图示） |
| ADR-18 / ADR-53 / `TASKS.md` 的 LLVM 注 | 与本页 LLVM 线、RF 线的关系见 [`ADR-59`](../ADR-59-MILESTONE-AND-WORKSTREAMS.md) §五 |
