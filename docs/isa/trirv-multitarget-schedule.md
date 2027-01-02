# TriRV 多硬件家族/Profile：任务分解与排期（提案）

状态：**排期提案（2027-01-01；人力/硬件资源待确认）**；**2027-01-02 进度：用户已按微调版批准 P0-1，7 Profile 字段已冻结（D-1/D-2 补钉：20E 加回 T-PACK/T-LIT/TC、20-MCU 平台 Profile；20E/20-MCU PMP 后置 v2.0）；P1-5a/b/c 已完成——`strtol`/包遮蔽/golden/unsafe/diffid 收口，Tier1 310 PASS/3 FAIL，L3 仍 75e9；G0-SW 已放行，G0-HW 独立跟进、未通过。**
依据：[ADR-61](../ADR-61-multitarget-family-architecture.md)、[ISA 规范 v1.0 §12](trirv-isa-spec-v1.0.md)、[契约审查](trirv-isa-contract-review.md)。
基线：`780e076`（文档；当前可运行代码同源 `392c69c`，仅 TriRV40 部分实现）。
核心原则：**先做全局目标模型与软件目标矩阵（便宜、可复现）→ 首个目标 RTL/FPGA 功能验证 → 电路图/综合/板测硬件数据**；软件便宜不是延迟多目标架构的理由，硬件遥遥无期也不是把 40 硬编码拖到后期的理由。

## 0. 排期假设（需用户确认）

- **人力假设**：软件线 1 名编译器/VM 主程（全时）+ 0.5 名测试/文档协作；硬件线 1 名 RTL/FPGA 工程师（H0 起投入；需要目标板/工具链/预算）。若只有 1 人，硬件线与 40A/80/320V/640V 顺延，总工期不是简单相加。
- **时间口径**：T0 = 批准后首个工作日；W1–W2 等为相对工作周；工期是**估算区间**，不是承诺。当前最大不确定项是 7 Profile 的精确定义、RTL 来源/FPGA 板卡和人力。
- **第一批目标建议**：软件基线首选 **TriRV40G**（现有代码复用最多），同时评估 **TriRV20E** 作为小面积 FPGA 候选；**40A/80/320V/640V 放在后续批次**，但 target 描述/字段从现在纳入，避免返工。
- **硬门槛**：任何 Profile 只有在软件矩阵（PyVM/CVM/编译器/ABI/ISA）全通过后，才进入 FPGA/硬件数据阶段；任何硬件收益数字必须来自 FPGA/板测/综合，不用宿主 VM 数字冒充。

> **2027-01-02 交接**：P0-1 已按用户批复冻结（微调版 + 4 处一致性修正：40G 不含 PMP、TF-full 归 40A/v2.0、U-mode 为逻辑 U 态、H1 不含 TM 走 trap 模拟；20E/20-MCU 均 nreg=16，20-MCU 为 20E 平台 Profile、不新增指令；24/25 保留、26 属 ADR-63；G0 拆 G0-SW/G0-HW）。P1-0 已在 `85deff6` 完成并分类：L3 rc=1（strtol）、Tier1 301 PASS/12 FAIL、selfhost_std_lock 266/0、diffid rc=2（基线过期+strtol）。P0-2/3/4 与 H0/H1 细节见 [trirv-multitarget-p0-freeze.md](trirv-multitarget-p0-freeze.md)。**G0-SW 已放行；G0-HW 的 RTL/预算/人力/采购仍待跟进。**

## 1. 关键依赖与主线

```
P0 目标冻结/盘点 (W1-2)
  ├─> Software: P1 TargetSpec/ProfileSpec + ISA/VM 参数化 (W2-5)
  │      └─> P2 编译器后端 target 抽象 (W5-9)
  │             ├─> P3 Profile 特性分批实现 (W8-20+)
  │             └─> P4 软件目标矩阵/数据 (W12-22+)
  └─> Hardware: H0 目标板/RTL 来源/测试向量契约 (W1-2)
         └─> H1 首目标 RTL+FPGA 功能验证 (W2-10，需软件基线过关)
                └─> H2 电路图/综合/板测硬件数据 (H1 通过后 4-8 周)
并行：当前 v1.0 正确性闭环（D-05/D-06/D-07/G-06/L3/Tier1）从 W1 起独立推进，是首目标 FPGA 的前置条件之一。
```

**关键路径**：`P0 → P1 → P2 → TriRV40 基线软件闭环 → H1 FPGA → H2 硬件数据`。
**并行路径**：P3 的 20E/20-MCU/40A/80/320V/640V 特性与硬件线并行；但 40A/80/V 不阻塞 TriRV40 首块 FPGA 和首个软件交付。

## 2. WBS（任务分解）

### Phase 0：目标冻结与基线盘点（W1–W2）

| ID | 任务 | 产出/验收 | 估算 |
|---|---|---|---|
| **P0-1** | 7 Profile 定义裁决：TriRV40G 的 PMP/TF 边界、TriRV20E/20-MCU 定义、TriRV80/320V/640V 与 TB/TV/TF80 边界、首目标/首 FPGA 目标 | **2027-01-02 已批准并冻结字段**（D1–D8 + 4 处一致性修正；`isa/targets` 已更新）；`misa`/CSR/ABI 约定明确 | 已完成 |
| **P0-2** | 目标描述字段与硬编码盘点：`isa.py`、`vm.c`/`vm.py`、`cc` 后端、ABI/帧布局、测试/生成器；列全 XLEN/word trytes/NREG/MOD/POW3/类型尺寸/栈/调用约定硬编码 | 目标字段清单 + 硬编码清单 + 逐项替换计划；目标矩阵测试清单 | 2–3 d |
| **P0-3** | 当前 v1.0 正确性闭项排期：D-05 `mtime/mtimecmp` 迁移、D-06 `misa`、D-07 保留码/TC sf6..8 Bug、G-06 可选取指/译码包、L3/Tier1 残余、CVM/PyVM 对齐 | 每项责任/验收/预计日期；与 P1/P2 并行 | 2 d |
| **P0-4** | 硬件线 H0：目标 FPGA 板/工具链、RTL 来源（自写/参考实现移植）、接口/内存/调试/测试向量契约、预算 | H0 决策记录；若无 RTL/板卡/预算，H 线明确标为阻塞 | 2–3 d |

**门 G0（W2 末，已拆分）**：**G0-SW**（目标描述字段、7 Profile 定义、首目标、P1-0 基线）已通过，可进入 P1；**G0-HW**（RTL/板卡/预算/人力/接口路径）独立跟进、未通过，不阻塞 G0-SW。

### Phase 1：TargetSpec/ProfileSpec 单一真源、VM 命名/目录隔离与 ISA/VM 等价重构（W2–W5）

| ID | 任务 | 产出/验收 | 估算 |
|---|---|---|---|
| **P1-1** | 建立 WidthFamily/ProfileSpec/Target-ABI/BackendTarget 目标表与校验器/生成器（单一真源） | 一个 target 描述可生成 ISA 表/头/测试参数；非法组合拒绝；文档化 | 4–6 d |
| **P1-2** | `isa.py` 编解码/指令表/立即数/TC 参数化；`tri-isa.h` 生成；保持 TriRV40 输出逐字节不变 | TriRV40 golden 不变；目标表单元测试；无新增硬编码 | 4–6 d |
| **P1-3** | PyVM + CVM 参数化（XLEN/word trytes/NREG/MOD/POW3/访存/异常），默认 TriRV40 行为不变 | 双 VM 对 TriRV40 差分全过；目标参数测试；无 family-specific 分叉 | 5–7 d |
| **P1-4** | 目标矩阵测试骨架：按 WidthFamily×Profile 组织 ISA/VM/ABI/编译器测试；40 golden 基线固定 | 可一键运行目标矩阵；40 回归不变；20/80 等测试槽位可挂接（暂未实现则 SKIP/FAIL clearly） | 2–3 d |
| **P1-5** | （并行）TriRV40 v1.0 基线闭项：D-05/D-06/D-07/G-06、L3/Tier1；按 P0-3 逐项落 | 对应测试/回归通过；L3/Tier1 残余清单收敛到记录 | 5–8 d |
| **P1-6** | **VM 命名与目录隔离**（ADR-61 D-61-F）：建立 `vm/core/` 共享引擎 + `vm/targets/<id>/` 七 Profile 命名空间；`isa/targets/<id>` 单一真源；`vm/vm.py`/`vm/c/vm.c` 作 TriRV40 兼容入口；`tests/targets/<id>/` | 7 个 Profile 目录/ID 与规范名映射齐全；`core` 无 profile 分支/硬编码；兼容入口既有测试通过；空目录可挂接且不伪报实现 | 4–6 d |

**门 G1（W5 末）**：单一真源可生成 TriRV40 等价配置；40 golden/双 VM 回归零漂移；目标矩阵骨架可运行；7 个 Profile 的 VM 目录/ID 隔离落地（未实现的 Profile 目录只挂配置/测试槽，不伪报已实现）。

> **进度（2027-01-01，P1-6 第一批及后续）**：已落地 `isa/targets/`（7 Profile 目标表）、`vm/core/`（目标运行时）、`vm/py/`（PyVM 参考引擎）、`vm/c/`（CVM 独立目录）、`vm/targets/`（7 Profile 入口）、`tests/targets/` 与 TriRV40G 兼容绑定；CVM 路径已同步到构建/测试/文档，并接入 `isa/gen_cvm_targets.py` 生成的 C 目标表与 `--target` 目标门禁；CVM 编译期 `XLEN/NREG/WORD_TRYTES/POW3 表容量` 与 16 个 CSR 地址已从生成头读取（静态断言锁 40/32），字读写/三值运算/乘法/寄存器保存恢复/SYS_CLOCK/argv/mmap 对齐/watch/snoop 等字长偏移改用 `WORD_TRYTES/NREG`；PyVM 数据常量改由 `tri_rv40g` ProfileSpec 派生；新增 `tests/vm_target_matrix.py` 最小 PyVM/CVM 退出对拍（13 PASS）；**D-07 已修复**（`tests/vm_illegal_d07.py` 33 PASS）；**D-06 `misa` 已实现**（`isa/misa.py` + 两 VM 只读扩展发现，`tests/vm_misa.py` 21 PASS）；**D-05 私有过渡已实现**（`mtime/mtimecmp`→`0x1000/0x1001`，`mcycle/minstret` 可写归位、`time` 只读，`tests/vm_csr_d05.py` 27 PASS；ACLINT MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS））；**D-03/G-06 可选 12-tryte 包**：Python 校验、C `TRV_PACK12=1` 纯 TI 包与 `TRV_PACK12=1`+`TRV_COMPACT=1` 纯 TI/纯 TC 混合纯包流已实现（`tests/tc_pack12.py` 32 PASS；包内不混用）；**ADR-63 长指令前缀 + FMA 8 条已实现**（opcode 26/class 0，PyVM/CVM/`isa/asm.py`，`tests/fma_e2e.py` 114 PASS；C 编译器 `.trvo`/ITAB 对象输入支持）。当前只 `tri_rv40g` 可运行 TriRV40 子集，**指令编码/特权/扩展与 CVM 其余执行常量的完整参数化、非 40 Profile 执行矩阵尚未完成**；其余 6 个 Profile 明确 `planned`，调用 `VM(...)` 抛 `ProfileNotImplementedError`。

### Phase 2：编译器后端 target 抽象（W5–W9）

| ID | 任务 | 产出/验收 | 估算 |
|---|---|---|---|
| **P2-1** | 类型/ABI/帧布局目标配置：`sizeof`/对齐/char/指针/浮点/结构体、栈方向/帧、调用约定、syscall/binary_c 模式由目标描述驱动 | 40 输出不变；参数化测试；移除共享路径 8-tryte/40-trit 硬编码 | 5–7 d |
| **P2-2** | `trirv_cc` 后端 target/profile 选择（如 `--target`/`--profile`，CLI 形态 P0 定）；指令选择/load-imm/分支/TC/浮点/调用/链接/对象输出按目标 | 40 回归全过；最小 20/80 目标编译+VM 端到端通过；无静默降级 | 5–7 d |
| **P2-3** | `tri-tcc` 与 `trirv_cc` 共用同一 Target 描述/ABI 契约（边界与迁移/兼容策略按仓库实际）；禁止两套目标事实 | `tri-tcc` 目标回归/ABI 测试；差异有 ADR/记录 | 3–5 d |
| **P2-4** | 编译器目标矩阵：40 golden、20/80 最小用例、Profile 特性负例、ABI/帧布局跨目标 | 目标矩阵可复现；40 基线 0 回归；性能/步数只记录软件口径 | 3–5 d |

**门 G2（W9 末）**：编译器后端由目标描述驱动；TriRV40 全回归通过；至少 1 个非 40 宽度（建议 TriRV20，或 TriRV80 的第一阶段）能在 PyVM/CVM/编译器端到端跑通。

### Phase 3：Profile 特性分批实现（W8–W20+，可与硬件线并行）

| ID | 任务 | 依赖/验收 | 估算 |
|---|---|---|---|
| **P3-1** | **TriRV40G 收口（按 P0-1 批准边界）**：40G 不含 PMP（归 40A/v2.0）、必需 TF = TF-core+FMA 8 条（TF-full 归 40A/v2.0）；先清 P1-0 基线账（strtol、isa 包遮蔽、golden、unsafe 棘轮、diffid 基线），再按 40G 软件矩阵收口；D-05/D-06/D-07/G-06 已实现 | 40G Profile 测试清单全过；P1-0 分类账关闭；软件数据（步数/堆/回归）记录 | 6–10 d |
| **P3-2** | **TriRV20E / TriRV20-MCU**：20-trit XLEN、TI-E 16 GPR/编码、TM/TT/T-PACK/T-LIT/TC/M-U；20E = nreg=16 + 上述 ISA；20-MCU = 基于 20E 的平台 Profile（外设/中断/ACLINT/Timer 平台约定，不新增指令，ISA 集合与 20E 相同）；两者 PMP 后置 v2.0；无 PMP 下 20-MCU U-mode 不提供物理内存隔离 | 20E/20-MCU 软件矩阵（PyVM/CVM/编译器）；FPGA 小面积候选评估 | 8–12 d |
| **P3-3** | **TriRV40A**：完整特权（HS/VS/VU/H）、SvT26/32/38、PMP/Smepmp、AIA/Sstc/ACLINT、Smstateen、Sscofpmf、Smrnmi、Sdext/Sdtrig、SBI、TB | 按特权规范子集分批验收；每扩展独立测试/状态标注，不一次性打包 | 8–14 w（拆子批） |
| **P3-4** | **TriRV80**：80-trit XLEN/数据通路/原生全 64 位、TF80、80-trit satp/PTE 同构扩宽、TB 等 | 80 目标软件矩阵；与 40 金样分离 | 8–12 w（独立立项） |
| **P3-5** | **TriRV320V / TriRV640V**：TV 向量扩展/8×40·16×40、向量 ABI、编译器 TV lowering | 独立 ADR + 目标矩阵；不阻塞首批 | 独立立项（估 8–16 w+） |

**门 G3**：每个 Profile 的“必需模块”逐项打勾；无“规范写了但实现/测试没有”的静默项。

### Phase 4：软件目标矩阵闭环与软件数据（W12–W22+）

| ID | 任务 | 验收 | 估算 |
|---|---|---|---|
| **P4-1** | 对首批 Profile（至少 40G + 20E/20MCU）跑 ISA/VM/编译器/ABI/负例矩阵 | 目标矩阵 0 FAIL；双 VM 差分一致；缺陷清单收敛 | 6–10 d |
| **P4-2** | 软件性能/资源数据：步数、VM 宿主耗时（标注软件口径）、代码大小、堆峰值、回归耗时；不冒充硬件收益 | 可复现命令 + SHA + 表格；与基线对比口径清楚 | 3–5 d |
| **P4-3** | 后续 Profile（40A/80/320V/640V）循环 P3→P4；总矩阵签核 | 每 Profile 独立 sign-off 记录 | 随 P3 |

### Phase 5 / 6：硬件验证与硬件数据（H 线，独立资源）

| ID | 任务 | 依赖/验收 | 估算 |
|---|---|---|---|
| **H0** | 目标 FPGA 板/工具链/预算、RTL 来源、最小可验证目标（建议 TriRV40 可实现子集，或 TriRV20E 评估）、测试向量契约、时钟/复位/内存/IO/调试接口 | P0 决策记录；无资源则 H 线阻塞而非假排期 | W1–W2 |
| **H1** | 首目标 RTL 实现/移植 + testbench + 综合/布局布线/bitstream；与 PyVM/CVM 跑同一 ISA/编译测试；板级自检；**FPGA 验证通过** | 软件基线（TriRV40）已通过；bitstream + 板测记录 + 逐项对拍；不得用仿真替代板测 | W2–W10（依赖 RTL/板卡；自写可能更久） |
| **H1-fix** | FPGA 发现的问题回流到 ISA/VM/编译器或 RTL，各自记录、不得改文档掩盖 | 问题单关闭/回归 | 随 H1 |
| **H2** | FPGA 通过后的硬件电路图/SoC/ASIC/PCB 设计；综合/布局布线/板测；实测 **面积、Fmax、功耗、吞吐、代码密度、能效** | 与基线对比、测量口径、SHA/板号/固件配置齐全；**只有此步之后才可写硬件收益数据** | H1 通过后 4–8 w+（独立硬件资源） |

**门 G4（FPGA）**：bitstream + 板上运行记录 + 功能对拍通过。
**门 G5（硬件数据）**：可复核的硬件指标表；不满足测量口径不能对外宣称收益。

## 3. 甘特概览（相对周；估算）

| 周次 | 软件/架构线 | 硬件/FPGA线 | 关键门 |
|---|---|---|---|
| **W1–W2** | P0-1/2/3 目标冻结、硬编码盘点、v1.0 闭项启动 | H0 板卡/RTL 来源/测试向量契约 | **G0**（W2） |
| **W2–W5** | P1 目标模型/ISA/VM 40 等价；P1-4 测试骨架；P1-5 v1.0 闭项 | H1 RTL 框架/测试台（资源就绪则并行） | **G1**（W5） |
| **W5–W9** | P2 编译器后端 target 抽象、最小 20/80 端到端；P1-5 收尾 | H1 RTL 实现/综合/FPGA 联调 | **G2**（W9） |
| **W8–W12** | P3-1 40G 收口、P3-2 20E/20-MCU；P4 首批矩阵 | H1 板级功能验证（须 TriRV40 软件基线通过） | **G3-a/FPGA** |
| **W12–W18** | P4-1/2 软件矩阵+数据；P3-3 40A 分批；P3-4 80 起步 | **H2 电路图/综合/板测**（H1 通过后） | **G5 硬件数据** |
| **W18–W28+** | P3-3 完成、P3-4 80、P3-5 320V/640V；全 Profile 矩阵 | H2 迭代/硬件数据报告 | 逐 Profile 门 |

> 说明：表中 W2–W10 的 H 线仅“资源就绪”才成立；若 RTL 自研、板卡/工具链未定，硬件日期整体顺延。**软件线不因硬件延期停摆**；反之 7 家族后端也不因等待硬件而继续硬编码 40-only。

## 4. 首周（W1）可直接执行的动作

1. **用户拍板**：TriRV40G 的 `TA(11)`/PMP 取舍、TriRV20E 16 GPR、80/320V/640V/TB/TV/TF80 的 Profile 边界；选定首目标/首 FPGA 目标；确认人力与是否允许先做 P1 40-等价重构。
2. **Lead/架构**：提交 7 Profile 字段冻结表 + 硬编码清单 + v1.0 闭项清单；更新 ADR-61/目标矩阵测试清单。
3. **编译器/VM**：开始 P1-1 TargetSpec/ProfileSpec 设计和 40-等价重构设计评审；不先改行为。
4. **硬件线**：若已有候选板卡/RTL，启动 H0 资源确认与最小测试向量；没有则明确列为外部阻塞，不写虚假硬件排期。

## 5. 风险与缓解

| 风险 | 影响 | 缓解 |
|---|---|---|
| Profile 细节（P0-1 已冻结 20E/20-MCU/40G 边界；40A/80 子 ADR 待定） | 返工/目标矩阵不确定 | P0-1 已裁决并冻结字段；其余子 ADR 后置，未决不进入实现 |
| TriRV40 现有 L3/Tier1 残余 | 占用基线人力/硬件前置门 | P0-3 单列，P1-5 并行收口；记录“基线同败” |
| 多目标重构破坏 40 输出 | 回归/产品基线失稳 | 40 golden 逐字节锁；分阶段 commit；双 VM 差分 |
| 无 RTL/FPGA/板卡资源 | H1/H2 无法启动 | H0 前置确认；软件线先完成矩阵；硬件数据不造假 |
| 40A/80/320V/640V 体量巨大 | 拖死首批 | 分批立项；不阻塞首批 40G/20E；每 Profile 独立门 |
| 性能口径混淆（VM vs FPGA） | 错误收益结论 | §12.2 门槛：先软件功能性数据，后 FPGA/板测硬件数据；报告带基线/SHA/板号 |

## 6. 排期确认点（需用户回复）

- [x] 首目标：**TriRV40G 为软件基线 + 40G 可实现子集为 FPGA 首验**（2027-01-02 已批准；H1 范围见 P0 文档 §1.2）
- [ ] 人力：软件线 1 FTE + 硬件线 1 FTE 是否可得？若单人/无人力，按顺延表执行。
- [x] **P1-0 已完成、G0-SW 已放行**：先修 P1-0 基线账，再进入 P1 40-等价重构；H0 资源/接口评估随 G0-HW 独立跟进。
- [x] 40A/80/320V/640V 按本排期后置（P0-1 D4/D5）；首批只做 40G 软件基线收口，20E/20-MCU 随后，80+ 独立立项。
