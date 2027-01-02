# ADR-61：多硬件家族/Profile 的统一目标架构（全局规划）

状态：**提案（待用户批准实施顺序）**；2027-01-01 用户明确原则：**编译器后端必须从架构上支持多硬件家族/Profile，不能先做 40-only 实现再返工**。
日期：2027-01-01
关联：[任务分解与排期](isa/trirv-multitarget-schedule.md)、[ISA 规范 v1.0](isa/trirv-isa-spec-v1.0.md) §12、[特权架构规范 v1.0](trirv-privileged-spec-v1.0.md)、[DECISIONS.md](DECISIONS.md)、[ADR-01 v2](ADR-01-v2-trit40.md)、[ADR-24](DECISIONS.md)（实现范围）。

> 教训（本 ADR 的直接原因）：当前实现把 **TriRV40** 硬编码在 `isa/isa.py`、`vm/c/vm.c`、`vm/py/vm.py`、`cc/cg/*` 与 ABI/帧布局中；7 个 Profile 只有 TriRV40 的部分子集，其他家族没有参数化通道。若继续按“先做 40、以后再说”推进，编译器/VM/ABI/RTL 会在多硬件阶段返工。软件模拟便宜（可先完成全家族/Profile 的目标矩阵验证），但**软件便宜不是架构延迟的理由**；相反，先在软件里把多目标语义与编译器后端矩阵打通，才能避免硬件阶段返工。

## 1. 背景：7 个 Profile 与当前硬编码事实

用户 2027-01-01 给出的目标 Profile 表（详见 ISA 规范 §12）：TriRV20E、TriRV20-MCU、TriRV40G、TriRV40A、TriRV80、TriRV320V、TriRV640V。它们跨 **XLEN（20/40/80/320/640 trit）、寄存器数（16/32）、指令/访存宽度、特权级、扩展集合（TI/TM/TA/TF/TT/T-PACK/T-LIT/TC/Zicsr/Zifencei/PMP/Smepmp/AIA/Sstc/Sv*/TB/TV/TF80 等）**。

当前源码事实（2027-01-01 核对）：

- `isa/isa.py`：`NREG=32`、`XLEN=40`、`MOD_X=3**40`；无 family/profile 参数。
- `vm/c/vm.c`：`#define XLEN 40`、`POW3[46]`、`MOD_X=POW3[40]`；`vm/py/vm.py`：`XLEN/MOD/HALF/NREG/WORD_TRYTES` 从 `isa/targets` 的 `tri_rv40g` 派生（40-等价；`vm/vm.py` 为兼容入口），但编码/特权/扩展仍是 40 蓝本。
- `cc` 后端按 TriRV40/8-tryte 字布局（如 `cc/cg/be_shared.h:349`“int 与指针 = 8 tryte”）；`isa/`、`vm/`、`cc/` 中无 TriRV20/80/320V/640V/TriRV40A/TriRV40G 的实现符号，`tests/` 无这些 family 用例。
- 因此当前 **编译器后端、PyVM、CVM、ABI/帧布局都不支持 7 家族**；这是需要从架构上解决的公共目标，不是某个后续批次的孤立优化。

## 2. 决策（全局架构，不按 40-only 返工）

### D-61-A 四层目标模型（单一真源）

把目前混在常量/代码里的目标信息拆成四个可组合层，均由 `isa/` 的目标表生成/校验（具体文件名/格式在实施阶段确定）：

1. **WidthFamily（宽度家族）**：`XLEN`（trit）、word trytes、寄存器数、`MOD_X/HALF_X`、指令字宽/编码（20 trit 是否所有家族固定，需目标表明确）、立即数/跳转宽度、访存宽度、原子/浮点/向量宽度的语义域。
2. **ProfileSpec（功能 Profile）**：必需扩展集合及版本（例如 TriRV20E 的 TI-E+TM+TT；40G 的 TI/TM/TA/TF/TT/T-PACK/T-LIT/TC/Zicsr/Zifencei；40A 的完整特权/Sv*/PMP/Smepmp/AIA/Sstc/TB；320V/640V 的 TV 等），以及各扩展的实现状态/验证门槛。
3. **Target/ABI 描述**：C 类型宽度/对齐、`sizeof`/`char`/指针/`long long` 模型、栈方向/帧布局/调用约定、syscall ABI、binary_c 与三进制 C 的模式选择（按 Profile/ABI 决定，不隐式选）。
4. **BackendTarget**：编译器后端的指令选择、寄存器分配、帧/常量池/浮点/向量 lowering、链接/对象目标；`trirv_cc` 与 `tri-tcc` 都消费同一 Target 描述，不各自维护第二份。

**硬约束**：共享代码不得再新增 `40`/`8 tryte`/`32 GPR` 的硬编码常量；所有目标相关值从单一真源解析/生成；TriRV40 作为其中一个 target 保持现有 golden 不漂移。

### D-61-F VM/后端命名与目录隔离（2027-01-01 用户质询后补；必须）

**结论**：多硬件家族/Profile 的 VM、后端、测试与入口必须按 7 个 Profile 的**规范名称建立命名空间和目录隔离**，不得把不同 Profile 的实现/配置隐式塞进同一个目录。但“隔离”指的是 **Profile 专属的适配、配置、入口、测试**分别归属 `vm/targets/<id>/`；**通用执行引擎共享一份**（`vm/core/`），禁止复制 7 套 VM 引擎导致语义漂移。

规范 ID / 目录映射（文档/对话用规范名，目录/CLI 用稳定 ID；首批物理目录名按此表，若另定命名只改映射不改隔离原则）：

| Profile（规范名） | WidthFamily | VM target ID / 目录 |
|---|---|---|
| TriRV20E | 20 | `tri_rv20e` / `vm/targets/tri_rv20e/` |
| TriRV20-MCU | 20 | `tri_rv20_mcu` / `vm/targets/tri_rv20_mcu/` |
| TriRV40G | 40 | `tri_rv40g` / `vm/targets/tri_rv40g/` |
| TriRV40A | 40 | `tri_rv40a` / `vm/targets/tri_rv40a/` |
| TriRV80 | 80 | `tri_rv80` / `vm/targets/tri_rv80/` |
| TriRV320V | 320 | `tri_rv320v` / `vm/targets/tri_rv320v/` |
| TriRV640V | 640 | `tri_rv640v` / `vm/targets/tri_rv640v/` |

`vm/` 的目标布局（P1 第一批已落地目录/目标表/Python 引擎迁移；CVM 源码已独立到 `vm/c/`；参数化待后续）：

```text
isa/targets/<id>/...          # 目标事实单一真源（字段/Profile/ABI，由 isa 生成/校验）
vm/core/...                   # 语言中立目标运行时/对外适配（选择语言实现、检查可用性；当前 Python 入口）
vm/py/...                     # PyVM 参考实现（vm/py/vm.py，TriRV40 参考引擎）
vm/c/...                      # CVM 高性能 C 实现（vm/c/vm.c 等；独立语言目录，TriRV40 蓝本）
vm/targets/<id>/...           # Profile 对外适配/入口（当前 Python 绑定；C 目标入口后续接入）
tests/targets/<id>/...        # 仅该 Profile 的软件矩阵/负例/ABI 测试
```

- **语言轴隔离**：CVM（高性能宿主实现）源码固定在 `vm/c/`；Python 参考实现在 `vm/py/`；`vm/core/` 只做语言中立目标运行时/入口；后续其他语言按 `vm/<lang>/` 独立；不得把 C 源码散落在 `vm/` 根或与 Python 混放。语言实现共享 `isa/targets` 目标事实与同一套 golden/双 VM 差分契约（参考 sov-math 的“多语言实现 + 共享 C ABI/对拍”组织方式，但不把其 GF(3) 数学库当作 TriRV ISA）。
- 语言实现（当前 `vm/py`、`vm/c`）不得新增 `if profile == TriRV40...` 或硬编码的 40-trit/8-tryte/32-GPR；Profile 差异只能通过 TargetSpec/ProfileSpec 与 `vm/targets/<id>`/语言目标适配层注入。
- `vm/vm.py` 现为 **TriRV40 兼容入口**（re-export `vm/py/vm.py`）；CVM 源码为 `vm/c/vm.c`（仍是 TriRV40 蓝本，CVM target 化待后续）。构建产物 `vm/bin/trirv_vm` 是兼容输出路径，不位于 `vm/c/`。
- TRV1 槽制 / TRV2 流制是**封装格式**，归语言实现层（当前 `vm/py`、`vm/c`）；不能把“格式模式”当成“家族目录”。7 个 Profile 才是一级命名/隔离边界。
- **当前状态（2027-01-01，P1-6 第一批后）**：已建立 `isa/targets/<7 id>/`、`vm/targets/<7 id>/`、`vm/core/`、`vm/py/`、`vm/c/`、`tests/targets/<7 id>/`；Python 引擎在 `vm/py/vm.py`（`vm/vm.py` 兼容）；CVM 源码整体在 `vm/c/`；CVM 已接入由 `isa/targets` 生成的 `vm/c/cvm_targets.h` 与 `--target` 目标门禁（仅 TriRV40G 可执行，其余明确拒绝）。仅 `tri_rv40g` 可绑定现有 TriRV40 子集；其余 6 个 Profile 显式 `planned`（调用 `VM(...)` 抛 `ProfileNotImplementedError`）。**不是 7 家族混放，但引擎尚未按 20/80/320/640 参数化，CVM 可执行目标化尚未完成**；这两项仍是 P1 后续。

### D-61-B 软件仿真矩阵先行（低成本、可先拿数据）

- 每个 **WidthFamily × Profile** 都必须有 PyVM + CVM 的差分与编译器端到端目标矩阵（至少：ISA 指令/语义、异常/CSR、ABI/帧布局、编译 e2e、golden/回归）。
- 软件矩阵通过是“目标语义稳定”的门槛；它便宜，但不是替代硬件验证。**顺序**：目标定义与软件矩阵 → RTL/FPGA 功能验证 → 硬件电路图/综合/板测数据。
- 各族的 Profile 表必须显式标注“规划/部分实现/已实现/已验证”，不得把 7 家族写成已支持。

### D-61-C 编译器后端参数化（本 ADR 的核心任务）

- `trirv_cc` 与 `tri-tcc` 增加 target/profile 选择（参数名与 CLI 形态待定，例如 `--target=trirv40 --profile=40g`），由 D-61-A 描述驱动：
  - 类型系统：宽度、对齐、`sizeof`、整型/浮点/向量类型、结构体布局；
  - 代码生成：load/store/算术/移位/分支/立即数/调用约定/帧布局/常量池/浮点/向量；
  - 库/启动：按 Profile 选择 libc/abi/syscall/启动 stub；不支持的扩展必须显式报错，不静默降级。
- 先做**不改变现有 TriRV40 输出的参数化重构**，再加家族/Profile；每个阶段用 TriRV40 golden 与双 VM 差分锁回归。

### D-61-D Profile/扩展到实现与验证分层

- 扩展集合（TM/TA/TF/TT/T-PACK/T-LIT/TC/Zicsr/Zifencei/PMP/Smepmp/AIA/Sstc/Sv*/TB/TV/TF80 等）按 Profile 做**编译期 feature gate + 运行时 CSR/misa 发现 + 对应测试**；不允许“编出来但静默不支持”。
- 先补齐 TriRV40G 表的缺口（PMP 范围裁决、TF 缺项；A 扩展 11 条已补齐、D-05 私有过渡与 40-trit ACLINT MMIO 已实现、G-06 可选 12-tryte 包已实现），再谈 40A 的完整特权/虚拟化/TB/TV。
- 20E/20-MCU 需 16 GPR/TI-E/20-trit XLEN；80/320V/640V 需 80/320/640-trit 数据通路、TF80/TV/向量 ABI；均为独立里程碑。

### D-61-E 分阶段实施与验收门（不阻塞当前 TriRV40 修复，但不拖延架构）

| 阶段 | 内容 | 验收门 |
|---|---|---|
| **P0**（本 ADR） | 冻结 7 Profile 目标矩阵、硬编码盘点、目标描述字段清单；不改 40 golden | 本文 + `isa/trirv-isa-spec-v1.0.md` §12 状态表；所有未实现项标规划 |
| **P1** | `TargetSpec/ProfileSpec` 单一真源（含生成器/校验）；PyVM/CVM 参数化；先做 40 等价重构（输出不变） | 40 golden 逐字节不变；新增目标表测试；无新硬编码 |
| **P2** | 编译器后端 target 抽象（类型/ABI/帧/指令选择/库选择）；`trirv_cc`/`tri-tcc` 消费同一描述 | 40 回归全绿；20/80 软件编译/VM 端到端最小矩阵通过；320V/640V 设独立向量扩展阶段 |
| **P3** | Profile 特性实现/验收（TM/TA/TF/TT/T-PACK/T-LIT/TC/Zicsr/Zifencei/PMP/S/H/AIA/Sstc/Sv*/TB/TV 等） | 每个 Profile 独立清单 + 可重复测试；未实现/待拍板显式标注 |
| **P4** | 7 Profile（或首批选定 family）软件矩阵全通过 + 性能/堆/回归数据 | 目标矩阵 0 FAIL；没有静默降级；提供可复现命令与 SHA |
| **P5** | 首个目标 RTL + FPGA 功能验证（同一 ISA 测试向量对拍 PyVM/CVM） | bitstream + 板测记录；功能/结果一致；无硬件数据前不宣称收益 |
| **P6** | 硬件电路图/SoC/ASIC 设计、综合/布局布线/板测；产出面积/Fmax/功耗/吞吐/代码密度/能效 | 可复核的 FPGA/板级实测数据；与基线对比，报告口径齐全后宣传收益（**按用户 2027-01-01 顺序：FPGA 先通过，再电路图/硬件数据**） |

> 详细 WBS、双线排期（软件/架构线 + 硬件/FPGA 线）、里程碑与首周动作见 [`isa/trirv-multitarget-schedule.md`](isa/trirv-multitarget-schedule.md)。

## 3. 明确拒绝的替代方案

- **拒绝“先 40-only 做完，之后再补多家族”**：编译器/VM/ABI/RTL 都会返工，且违背 7 家族目标；软件模拟成本低正是提前验证架构的理由。
- **拒绝“只给编译器加几个 `#ifdef`，VM/ISA 继续硬编码”**：会造成双份目标事实、编译产物与 VM/硬件漂移。
- **拒绝“在规范里把规划写成已实现”**：所有族/Profile 必须按实现状态标注，验收以可复现测试与硬件数据为准。

## 4. 决策状态（2027-01-02 更新：P0-1 已批准）

1. **首批实施顺序（已批准）**：首软件目标 = TriRV40G 软件基线；首 FPGA = 40G 已实现子集；20E/20-MCU 随后；40A/80/320V/640V 后置独立项目（P0-1 D5）。
2. **编码/字段细节（仍部分待子 ADR）**：跨家族是否固定 20-trit 基础指令、16 GPR 的寄存器字段/编码、TriRV80+ 的 `satp/PTE` 扩宽规则、320V/640V 的 TV 向量寄存器/指令格式，仍需子 ADR 确认后再写实现；P0-1 D-1 已冻结 20E = nreg=16 + TI-E+TM+TT+T-PACK+T-LIT+TC+M/U、20-MCU 为 20E 平台 Profile；D-2 已冻结 20E/20-MCU PMP 后置 v2.0。
3. **参数化命名/CLI（部分已落地，继续沿用）**：CVM 已有 `--target`；保留 TriRV40 作为默认 target（40G）；D-61-F 的 7 Profile 目录 ID 命名与 `vm/core` + `vm/targets/<id>` 布局已按本 ADR 建立，后续不得另起第二份目标真源。
4. **FPGA 目标板/工具链与 RTL 来源（G0-HW，未通过）**：板卡候选 Tang Mega 138K Dock 标准版（PG484）；RTL 建议自研最小 TriRV40G；预算/人力/采购未确认；H1-sim 可先用 Verilator/Icarus 搭骨架。
5. **P1（已批准并已启动）**：P1-0 已在 `85deff6` 固化分类基线（L3/Tier1 红基线）；G0-SW 已放行，当前处于 P1-5 基线清理阶段（先修 `strtol`/包遮蔽，再重锚 golden/diffid），之后进入 P1-1；不继续堆叠新的 40-only ISA/ABI 假设。

## 5. 后果

- 正面：多家族/Profile 从第一天有共同目标描述与测试矩阵，避免编译器/VM/ABI/RTL 后期返工；软件仿真先验证便宜的目标语义，硬件路径按 FPGA→电路图数据推进。
- 代价：P1/P2 有一次架构性重构成本；需要新增目标表测试、生成器与跨目标 golden；不得破坏 TriRV40 既有回归。
- 风险：P0-1 已冻结 40G/20E/20-MCU 主要边界（含 D-1：20E 加回 T-PACK/T-LIT/TC、D-2：PMP 后置、D4：TB/TV/TF80 后置）；40A/80 的编码/特权/向量寄存器与 `satp/PTE` 细节仍需子 ADR，不能边想边写进共享后端。

## 6. 与现有状态的关系

- 当前 TriRV40 已实现子集是唯一可运行目标，但**不是 7 家族支持**；`isa/trirv-isa-spec-v1.0.md` §12 已逐条标注规划/部分实现。
- 当前 `/data/trit/trirv/vm` 的共享执行实现只有一套 TriRV40 VM（Python `vm/py/vm.py` + C `vm/c/vm.c`，均支持 TRV1/TRV2 封装）；D-61-F 的 7 Profile 目录/目标表/入口已建立（P1-6 第一批），但只有 `tri_rv40g` 可绑定；没有 7 家族混放，但引擎参数化尚未完成。
- 本 ADR 是**全局原则与分阶段计划**；P0-1 已获批准，`isa/targets` 字段已冻结；P1-0 基线已完成（见 [P1-0-baseline.md](isa/P1-0-baseline.md)），P1 正按 P1-5a/P1-5b/P1-5c 顺序清理基线账后再进入目标表/40-等价重构。
