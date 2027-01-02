# ISA 规范与技术文档（`docs/isa/`）

状态：现行整理入口（2027-01-01 建立）
职责：放置 **ISA 规范、编码/字段、ABI、浮点/压缩等 ISA 扩展设计、算术/数学对齐、硬件边界、对外 RISC-V 对标参考**。

实现真相源仍是 [`isa/isa.py`](../../isa/isa.py)、[`vm/c/vm.c`](../../vm/c/vm.c)、[`vm/py/vm.py`](../../vm/py/vm.py)（Python 引擎；兼容入口 [`vm/vm.py`](../../vm/vm.py)）、[`float/float.h`](../../float/float.h)；参数裁决仍以 [`../ADR-01-v2-trit40.md`](../ADR-01-v2-trit40.md) 与 [`../DECISIONS.md`](../DECISIONS.md) 为准。本目录的文档不得覆盖实现或已批准裁决；冲突按 `docs/README.md` 的更新规则处理。

## 当前权威与入口

| 文档 | 定位 | 状态 |
|---|---|---|
| [trirv-isa-spec-v1.0.md](trirv-isa-spec-v1.0.md) | TriRV 三进制 ISA 规范 v1.0（核对修订版：opcode、字段、语义、浮点、CSR、ABI） | **现行草案**；与 `isa.py`（119 条编码，含 ADR-63 FMA 长指令 + TC 6 子格式）核对 |
| [trirv-isa-contract-review.md](trirv-isa-contract-review.md) | ISA 草案/特权规范审核的契约审查、源码偏差、D-01..D-12 待决表 | **现行审查记录**；D 项未拍板前不得当作已实现契约 |
| [RISCV-ISA-BINARY-REFERENCE.md](RISCV-ISA-BINARY-REFERENCE.md) | RISC-V 官方 v20260120 外部规范参考、TriRV 对标分类与现状注记 | 外部参考（不修改 TriRV 契约） |
| [ternary-isa-design.md](ternary-isa-design.md) | 早期 ISA 设计记录（含历史 45-trit 叙述；文首有现行规范指针） | **设计/历史记录**；现行以 `trirv-isa-spec-v1.0.md` 为准 |
| [trirv-isa-math-alignment.md](trirv-isa-math-alignment.md) | ISA 与离散数学库（Base/Trit + 八要素展示群）对齐审计（含 ADR-64 的 4320D CSR 语义层对齐） | 审计记录 |
| [../fpga/4320-CSR-REFERENCE.md](../fpga/4320-CSR-REFERENCE.md) | 4320 CSR 地址域 FPGA 原型与 ASIC 硬核参考规范（现成 FPGA 路线 A/B；54×80 仅 ASIC/MPW 目标、非 FPGA 路径；已迁入 `docs/fpga/`） | **参考规范（规划，未实现）** |
| [TC_COMPRESSION_DESIGN.md](TC_COMPRESSION_DESIGN.md) | TC 压缩指令扩展设计（v2，6 子格式） | 设计记录 |
| [TERNARY_FLOAT_PROPOSAL.md](TERNARY_FLOAT_PROPOSAL.md) | TF20/TF40 浮点扩展立项与设计 | 设计/提案记录（现行格式见规范） |
| [TF45-EXACT-ARITH.md](TF45-EXACT-ARITH.md) | TF40 尾数精确算术修复记录 | 技术修复记录 |
| [trirv-unified-memory-abi.md](trirv-unified-memory-abi.md) | 统一内存/栈帧/编译器 C 子集 ABI | **现行 ABI 入口**（注意仍含历史 45-trit 段落，文首有 ADR-01 v2 注记） |
| [trirv-octet-read-abi.md](trirv-octet-read-abi.md) | 二进制读 ABI（octet ↔ 2 tryte，read8/write8） | 现行 ABI |
| [TRIRV-ELF-ABI.md](TRIRV-ELF-ABI.md) | TriRV ELF64 ET_REL 对象 ABI | 现行对象格式 ABI |
| [TRI-FIELD-ABI.md](TRI-FIELD-ABI.md) | TriRV 字段/布局 ABI 表（三进制字段，位域拒绝） | 现行设计定稿（部分待 P5） |
| [TERNARY_COMPAT_PLAN.md](TERNARY_COMPAT_PLAN.md) | 多进制兼容设计与 TDD 计划 | 历史/设计计划 |
| [C-TERNARY-PITFALLS.md](C-TERNARY-PITFALLS.md) | 三值 C 方言位运算警示录 | 技术警示录 |
| [HW-TERNARY-NOTES.md](HW-TERNARY-NOTES.md) | 三值硬件底层边界研究备忘（含 2b/trit 物理层） | 研究备忘（不约束当前批次） |
| [trirv-multitarget-schedule.md](trirv-multitarget-schedule.md) | 多硬件家族/Profile 的任务分解与排期（软件矩阵 + FPGA/硬件线） | 排期（P0-1 已批准；人力/硬件资源待确认） |
| [trirv-multitarget-p0-freeze.md](trirv-multitarget-p0-freeze.md) | 多硬件家族 P0 冻结/交接：P0-1 已批准（微调版 + 4 处一致性修正）、7 Profile 冻结字段表、硬编码清单、v1.0 闭项清单、H0/H1 范围与 G0-SW/G0-HW 判定 | **P0-1 已冻结；G0-SW 已放行；G0-HW 未通过** |
| [P1-0-baseline.md](P1-0-baseline.md) | P1-0 在 `85deff6` 上的实测基线：L3/Tier1 失败分类、selfhost_std_lock、diffid、a77de651/064dc0ce 指纹；§8 为 P1-5a/b/c 后续（`strtol`、包遮蔽、golden、unsafe、diffid 重锚；Tier1 310/3，L3 75e9） | **P1-0 快照 + P1-5c 后续记录** |
| [trirv-target-model.md](trirv-target-model.md) | P1-1 多硬件家族目标模型：WidthFamily/ProfileSpec/TargetABI/BackendTarget 单一真源、校验器、`gen_target_params.py` 生成物（JSON/C 头）与未冻结字段边界 | **P1-1 已落地（2027-01-02）** |

## 关联但不在此目录的权威文件

- **冻结参数**：[`../ADR-01-v2-trit40.md`](../ADR-01-v2-trit40.md)（ADR 仍保留在 `docs/` 根；本目录文档中的相对链接指向它）。
- **特权架构规范 v1.0**：[`../trirv-privileged-spec-v1.0.md`](../trirv-privileged-spec-v1.0.md)（按 2027-01-01 指定路径在根；完整架构范围 + 逐条实现状态；v1.0 实现 M/U-only）。
- **纯 trit CSR 待议 ADR**：[`../ADR-60-pure-trit-csr.md`](../ADR-60-pure-trit-csr.md)（D-02；原判决称 ADR-26，编号冲突说明见文内）。
- **多硬件家族/Profile 架构**：[`../ADR-61-multitarget-family-architecture.md`](../ADR-61-multitarget-family-architecture.md)（P0-1 已于 2027-01-02 获批，7 Profile 字段已冻结；ADR-61 §12 配套）。
- **CSR 4320D 拓扑域**：[`../ADR-64-csr-4320-topology.md`](../ADR-64-csr-4320-topology.md)（2027-01-02 已执行；原生三进制 ISA 语义层 4320 = 6 轴×720；2b/t 硬核/软核另层另契约）。
- **4320 CSR FPGA 原型/ASIC 参考**：[`../fpga/README.md`](../fpga/README.md)（验证入口）与 [`../fpga/4320-CSR-REFERENCE.md`](../fpga/4320-CSR-REFERENCE.md)（FPGA 路线 A 稀疏 LUT/FF、路线 B 13b+4096+512；54×80 仅 ASIC/MPW 目标；规划，未实现）。
- **决策索引**：[`../DECISIONS.md`](../DECISIONS.md)（ADR-01..59 的登记与状态；ADR-60 为独立待议文件，见上）。
- **架构/流水线/ABI 边界图**：[`../arch/README.md`](../arch/README.md)。
- **契约变更 RFC**：[`../rfc/README.md`](../rfc/README.md)。
- **已完成/被取代的历史 ISA ABI**：[`../archive/abi/ternary-abi-minimal.md`](../archive/abi/ternary-abi-minimal.md)、[`../archive/abi/GUEST-ABI-PHASE-S-V.md`](../archive/abi/GUEST-ABI-PHASE-S-V.md)（只作历史查阅；不作现行契约）。

## 维护规则

1. **规范/实现一致性**：改 ISA 编码或语义时，先改 `isa/isa.py`（单一真源）并跑 ISA 守卫，再同步本目录的规范文档与 `tinycc/tri-isa.h`（由生成器导出）；文档不得单方面创造新指令或新语义。
2. **状态标签**：每条实现结论用「已实现（附源码位置）/未实现/待拍板/默认开关/明确出界」标注（见根 `AGENTS.md` §2）；未实跑的不要写终验 ✓。
3. **参数口径**：XLEN=40、MOD=3^40、TF40=1+10+29 等以 `ADR-01-v2-trit40.md` 与 `isa/isa.py` 为准；发现旧文残留 45-trit/9-tryte 时先在该文加指针或修订，不要新建平行规范。
4. **新增文档**：放进本目录后必须在上表登记；跨目录引用用 Markdown 相对链接（不要写失效的旧路径）；若文档被取代或任务结束，移到 [`../archive/`](../archive/README.md) 并在总索引记录。
5. **契约审查**：涉及 ISA/特权范围的提案（如纯 trit CSR、TC+JALR IALIGN、空洞字节 trap）必须先有 ADR/用户裁决；审查记录进 `trirv-isa-contract-review.md` 的 D 表，不得直接改 `vm.c` 或把提案写成现行规范。

## D-01..D-12 判决摘要（2027-01-01；已判决，非待决）

- **D-01**：v1.0 特权规范列出完整架构（M/U/S/H + H + PMP + AIA + ...）；v1.0 实现仍 M/U-only（ADR-24 维持）。完整见 [`../trirv-privileged-spec-v1.0.md`](../trirv-privileged-spec-v1.0.md)。
- **D-02**：v1.0 维持二进制位布局；纯 trit CSR 待议 → [`../ADR-60-pure-trit-csr.md`](../ADR-60-pure-trit-csr.md)（原称 ADR-26，编号冲突见文内）。
- **D-03**：TC/JALR 冻结现行（槽制 JALR 取整 4 / 流制精确命中）；**12-tryte 包为 TRV2 可选（opt-in）取指/译码包契约**（启用时 4 TC 或 3 TI，不混合；非 4/3 数学必然）；槽制不适用；Python `pack_stream(..., require_12tryte=True)` 已实现可选包校验（`tests/tc_pack12.py` 32 PASS）；C `TRV_PACK12=1` 输出纯 TI 包，`TRV_PACK12=1`+`TRV_COMPACT=1` 输出纯 TI/纯 TC 包混合流（均 12-tryte 整包、包内不混用；G-06 已实现）。
- **D-13（已拍板 A）**：槽制 TC 保留（语法兼容），但无压缩收益（4-tryte 槽 + 5-trit 填充）；编译器推荐槽制输出 TI、流制输出 TC。
- **D-04**：冻结 ADR-40（无 trap；审计 exit125）；F9/F10 移 v2.0。
- **D-05**：`mtime/mtimecmp` 已迁私有过渡区 `0x1000/0x1001`，`mcycle/minstret` 可写归位、`time` 只读（`tests/vm_csr_d05.py` 27 PASS）；ACLINT MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS）。**D-06** `misa=0x301` 已于 2027-01-01 实现（`tests/vm_misa.py` 21 PASS）；**D-07** 保留码/TC sf6..8 非法陷阱也已修复（`tests/vm_illegal_d07.py` 33 PASS）。
- **D-08/D-09/D-10**：无 misaligned 异常、单核 `aq/rl` 未实现、栈向高地址且不强制 8 对齐——均冻结现行。
- 完整判决表：[trirv-isa-contract-review.md](trirv-isa-contract-review.md) §4.1；实现缺口清单：[../trirv-privileged-spec-v1.0.md](../trirv-privileged-spec-v1.0.md) §12。
