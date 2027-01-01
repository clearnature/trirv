# TriRV 特权架构规范 v1.0

状态：**v1.0 成文（2027-01-01）**；架构范围完整列出，实现状态逐条标注。
定位：TriRV 三进制 ISA 的特权架构规范。与 [ISA 规范 v1.0](isa/trirv-isa-spec-v1.0.md)、[契约审查](isa/trirv-isa-contract-review.md)、[ADR-01 v2 字长参数](ADR-01-v2-trit40.md)配套。
编制依据：2027-01-01 用户对契约审查 D-01..D-12 的判决；现行 `isa/isa.py`、`vm/c/vm.c`、`vm/vm.py`；RISC-V Privileged Architecture 1.13（仅作标准语义/参考，不表示 TriRV 二进制兼容）。

> **先读这段（v1.0 的边界）**
>
> - **规范一次写全、实现分批**（D-01）：本文件列出完整特权架构范围（M/U/S/H 模式、H 扩展、PMP、AIA、Smepmp、Sstc、Svnapot、Svpbmt、Smstateen、Sscofpmf、Smrnmi、Sdext、Sdtrig、SBI），但 **v1.0 实现范围 = M/U-only**（ADR-24 维持）。S/H/PMP/AIA 等一律标注为**规划中（v2.0 目标）**，不得当作已实现。
> - **CSR 表示沿用现行二进制位布局**（D-02）：`mstatus.MIE=1<<3`、`mstatus.MPIE=1<<4`、`mstatus.MPP=bits[12:11]`、`CAUSE_MTIMER=(1<<63)|7`、`priv∈{0,3}`。**纯 trit CSR 不在 v1.0**，作为 ADR-60 待议（见附录 A）。
> - **实现状态更新（2027-01-01）**：本文件最初为纯文档轮；后续实现批次已修复 **D-07**（CVM/PyVM 保留寄存器码与 TC sf6..8 非法指令陷阱，`tests/vm_illegal_d07.py` 33 PASS）、实现 **D-06 `misa`**（0x301 只读扩展发现，`tests/vm_misa.py` 21 PASS），并完成 **D-05 迁移的私有过渡阶段**：`mtime/mtimecmp` 迁到 `0x1000/0x1001`，`mcycle=0xB00`/`minstret=0xB02` 可写归位、`time=0xC01` 只读（`tests/vm_csr_d05.py` 27 PASS）；ACLINT MTIMER MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS）。D-03/G-06 的 Python 可选包校验与 C 纯 TI/纯 TC 包混合流已实现（`tests/tc_pack12.py` 32 PASS）。2027-01-02 按 ADR-63 实现 40-trit 长指令前缀（opcode 26/class 0）与 FMA 8 条（PyVM/CVM/`isa/asm.py`，`tests/fma_e2e.py` 114 PASS）；C 编译器 `.trvo`/ITAB 对象输入亦支持 FMA；`fflags/fcsr` 浮点 CSR 仍属 TF v2.0。
> - **ADR-64（2027-01-02）**：CSR 地址有效域采用 4320D 信息轨道拓扑——原始编码域 `2×3^7=4374=6×729`，每轴 `6!=720` 个有效信息轨道，轴内偏移 `720..728` 共 `6×9=54` 个 ECC 拓扑冗余（`|(C₃)³⋊C₂|`），有效地址 4320（`729×6−54`）；标准 RISC-V 编号 `0..4095` 保持原号。该 4320 是**原生三进制 ISA 语义层**口径，不是 2b/t 物理层 16-bit 常量；2b/t 硬核/RTL（每 trit 2 bit，`00/01/10` 合法、`11` 非法）仍为规划、未实现，当前 VM 软核走 base-243、不建模 2b/t。汇编器、双 VM 与 C 编译器对象输入已按 ADR-64 校验。
> - **ADR 编号说明**：用户判决中把“纯 trit CSR 待议”称为 ADR-26；但仓库既有 ADR-26 已是「TF40 libm」，本文件统一记作 **ADR-60**（见 [ADR-60](ADR-60-pure-trit-csr.md) 开头编号冲突说明），不改既有 ADR-26。
> - **上一轮对话草案的纯 trit 细节**（`mstatus` trit 字段、`satp/hgatp` 28T+10T+2T、`pmpaddr NAPO3`、`CAUSE_INT_FLAG=2×3^39`、字符 2-trit priv 等）按 D-02 整体降级为 **ADR-60 的候选设计**；它们不是 v1.0 的强制规范。原草案的 7 处补钉也随 ADR-60 复核（附录 A 列出，不阻塞 v1.0）。

---

## 0. 文档约定

| 关键词 | 含义 |
|---|---|
| **必须 / MUST** | 不可违反的硬约束（规范目标；若实现未达，标为实现缺口） |
| **应该 / SHOULD** | 推荐；例外需 ADR |
| **可以 / MAY** | 实现可选 |
| **保留 / RESERVED** | 未定义；读出 0/写忽略或非法由具体条款规定 |
| **未定义 / UNDEFINED** | 实现自由，不得依赖 |

**状态标签**：`已实现`（当前源码有实现）、`未实现/排期`（规范要求/目标，代码未落地）、`待拍板`（需 ADR/用户裁决）、`已裁决（v1.0 必须项）`（本轮判决为必须，但代码尚未落地）、`规划中（v2.0 目标）`（完整架构的一部分，v1.0 不实现）。

**位/域记法**：本文的 `bit n` 指 40-trit CSR 值作为二进制整数时的第 n 位（当前实现已经使用 bit63 作中断标志、bits 11:12 作 MPP，故沿用二进制位号；不是 trit 下标）。`t n` 只在附录 A 的纯 trit 候选中使用。

---

## 1. 规范范围、权威与实现状态

### 1.1 权威顺序

1. **用户裁决 / ADR**：`docs/DECISIONS.md` 与本轮 D-01..D-12；`docs/ADR-01-v2-trit40.md`（XLEN=40 等参数）；ADR-24（实现范围）。
2. **规范文档**：本文件 + `docs/isa/trirv-isa-spec-v1.0.md` + `docs/isa/trirv-isa-contract-review.md`。
3. **实现真源**：`isa/isa.py`、`vm/c/vm.c`、`vm/vm.py`；ISA 测试/锁。
4. **标准参考**：RISC-V Privileged Architecture 1.13、H/AIA 等扩展规范——用于标准语义和 CSR 名称/地址的对照；**不表示 TriRV 与 RISC-V 二进制兼容**。

冲突处理：规范与实现冲突时，先核对用户裁决/ADR，再修实现或修规范；不得静默改变已验证行为（见根 `AGENTS.md` 与 `docs/README.md` 文档规则）。

### 1.2 D-01 的分离原则

- **规范 v1.0**：完整特权架构范围；本文件包含 M/U/S/H 与各计划扩展。
- **实现 v1.0**：`v1.0 implementation profile = M + U only`（ADR-24），当前代码只实现 M/U + Zicsr + PRIV + 基础陷阱/中断 + `mhartid` 等。
- **v2.0 目标**：S 态、H 扩展、PMP、AIA、Smepmp、Sstc、Svnapot、Svpbmt、Smstateen、Sscofpmf、Smrnmi、Sdext、Sdtrig、SBI。它们不阻塞 v1.0 验收，但**不得**标为已实现。

> ADR-24 补充条款（2027-01-01）：v1.0 规范列出完整特权架构；v1.0 实现范围维持 M/U-only；S/H/PMP/AIA 等为 v2.0 实现目标。见 `docs/DECISIONS.md` ADR-24 补充。

### 1.3 特性与实现状态矩阵

| 特性/要求 | v1.0 规范要求 | 当前实现状态（2027-01-01，源码核对） |
|---|---|---|
| M 态 + U 态、Zicsr、PRIV（`MRET/WFI`）、基础异常/中断 | 必须（v1.0 实现范围） | **已实现**：`priv∈{0,3}`；M 态 reset；ECALL/EBREAK/非法指令/U 态 ECALL 陷阱；定时器/MSI 中断 |
| M/U 其他实现细节（`mstatus`/`mip`/`mtvec`/`mepc`/`mcause`/`mtval`） | 必须（见 §5） | **已实现**：当前二进制位布局（D-02） |
| `misa`（CSR 0x301，扩展发现） | **v1.0 必须项（D-06）** | **已实现（2027-01-01）**：只读固定值；MXL=TriRV40；扩展位按实现集合置位；写忽略；`tests/vm_misa.py` 21 PASS |
| `mtime`/`mtimecmp` 迁出 0xB01/0xB02 | **v1.0 必须项（D-05）** | **私有过渡与 ACLINT MMIO 均已实现（2027-01-01）**：私有 CSR mtime=0x1000/mtimecmp=0x1001；ACLINT MMIO MTIME=0x10000000/MTIMECMP=0x10001000（40-trit VM 平台适配）；0xB02 已归还 `minstret`；标准 64-bit ACLINT 宽度未实现 |
| `mcycle=0xB00` / `minstret=0xB02` 归位、`time=0xC01` | v1.0 迁移要求（D-05）；实现可分批 | **已实现（2027-01-01）**：mcycle/minstret 可写计数器（steps+偏移），time 只读；ACLINT MMIO 已按 40-trit 平台适配实现（标准 64-bit 宽度未实现） |
| TC 12-tryte 取指/译码包（**TRV2 可选契约 opt-in**：启用时 4 TC 或 3 TI，不混合；非 4/3 数学必然） | D-03 可选包契约；槽制不适用 | **已实现（2027-01-02）**：Python `isa.pack_stream(..., require_12tryte=True)` 校验可选包；C `TRV_PACK12=1` 输出纯 TI 12-tryte 包（关闭 TC、尾部 NOP 补齐），`TRV_PACK12=1`+`TRV_COMPACT=1` 输出纯 TI/纯 TC 包混合流（包内不混用；`tests/tc_pack12.py` 32 PASS）；默认仍支持混合流；槽制 TC 占 4 tryte 槽、无压缩收益；**D-13=A 已拍板** |
| 保留寄存器码（`rs1/rs2/rd` 32..80）与 TC 子格式 6..8 必须触发 `CAUSE_ILLEGAL_INSTRUCTION` | **v1.0 必须项（D-07，Bug 修复）** | **已实现（2027-01-01）**：CVM/PyVM 按格式检查 R/I/S/B 合法寄存器字段（I 的 rs2、S/B 的 rd、U/J 的 rs1/rs2 为立即数片段；CSR?I 的 rs1 为 uimm；ECALL/EBREAK/FENCE/MRET/WFI 不用 rs1 寄存器）；TC sf6..8 两 VM 均触发非法指令；`tests/vm_illegal_d07.py` 33 PASS |
| 空洞字节/非法 tryte：写规范化、读逐 tryte `%243`（不 trap；审计构建 exit125） | **v1.0 冻结 ADR-40（D-04）** | **已实现**（默认 VM；`TRV_AUDIT_CANONICAL` 构建 exit125） |
| `misaligned` load/store 异常 | **v1.0 维持现行：不报异常（D-08）** | **已实现现行行为**：VM 不检查对齐 |
| 单核 A 扩展 `aq/rl` | **v1.0 明确记录：单核—`aq/rl` 未实现（D-09）** | **未实现**：A 指令编码无 aq/rl 位 |
| 栈方向/对齐 | **v1.0 冻结现行：栈向高地址；不强制 8 对齐（D-10）** | **已实现**：帧 `16+8*…` 向上；仅 VLA 8 对齐 |
| S 态（Supervisor） | 规划中（v2.0 目标） | **未实现** |
| H 扩展（HS/VS/VU、G-stage、虚拟化） | 规划中（v2.0 目标） | **未实现** |
| PMP（含 TriRV NAPO3 提案） | 规划中（v2.0 目标；编码见 ADR-60） | **未实现** |
| AIA（Advanced Interrupt Architecture） | 规划中（v2.0 目标） | **未实现** |
| Smepmp | 规划中（v2.0 目标） | **未实现** |
| Sstc | 规划中（v2.0 目标；地址见 §10） | **未实现** |
| Svnapot / Svpbmt | 规划中（v2.0 目标） | **未实现** |
| Smstateen | 规划中（v2.0 目标） | **未实现** |
| Sscofpmf | 规划中（v2.0 目标） | **未实现** |
| Smrnmi | 规划中（v2.0 目标） | **未实现** |
| Sdext / Sdtrig | 规划中（v2.0 目标） | **未实现** |
| SBI（Supervisor Binary Interface） | 规划中（v2.0 目标） | **未实现**（SBI 是接口规范，不是 ISA 指令） |

---

## 2. 数据宽度、地址与 CSR 表示

### 2.1 TriRV40 基础

- **XLEN = 40 trit**，一个字 = 8 tryte；指令 20 trit、PC / 地址按 **tryte** 编址（见 ISA 规范）。
- 物理地址空间与内存单位是 tryte；load/store 宽度为 5/10/20/40 trit（LB/LH/LW4/LW）；word 为 40 trit。
- 特权架构中的地址、PC、PMP 地址、页表 PPN 等也以 tryte/字为基本单位；具体宽度在相应条款定义。

### 2.2 CSR 值：二进制位布局（D-02）

- CSR 值为 40-trit（模 `3^40`）整数；**控制/状态字段使用二进制位号**（`bit n`），沿用当前实现：`mstatus.MIE=bit3`、`MPIE=bit4`、`MPP=bits[12:11]`、`CAUSE_MTIMER=(1<<63)|7`、`MIP.MTIP=bit7`。
- **v1.0 不采用纯 trit 字段布局**；纯 trit CSR 方案（含 mstatus per-trit 字段、`satp/hgatp` 28T/10T/2T、pmpaddr NAPO3 等）整体作为 ADR-60 待议，见附录 A。
- **已知与 RISC-V 的位布局差异**：当前 TriRV 把 `MPIE` 放在 bit4（RISC-V 1.13 的 `mstatus.MPIE` 在 bit7；bit4 在 RISC-V 是 `UPIE`）；`CAUSE` 中断用 bit63（RISC-V 用 XLEN 最高位）。v1.0 按 D-02 冻结现有布局；v2.0 若补齐 S/U/H 字段，必须单独 ADR 解决位冲突，**不得**暗中改已冻结位。
- 保留位/未实现 CSR：当前实现读 0、写忽略（见 §9）；完整 RISC-V 兼容模式下对不存在 CSR 的非法访问语义在 v2.0 讨论。

### 2.3 特权级编码

- 当前实现（v1.0）：`priv = 0`（U）或 `3`（M）；reset 为 M（`priv=3`）。`mstatus.MPP` 存 2-bit 编码（U=0、M=3 使用；S=1 为规划值）。
- 规划（v2.0，完整架构）：M=3、S=1、U=0；H 扩展使用虚拟化状态位 `V` 区分 HS（S, V=0）、VS（S, V=1）、VU（U, V=1）；M 态 `V=0`。**当前 v1.0 不定义 H 的编码/实现**，具体编码在 v2.0 ADR 冻结。

---

## 3. 特权级与状态转换

### 3.1 当前 v1.0 实现（M + U）

| 状态/操作 | 行为（当前实现） |
|---|---|
| 复位 | M 态（`priv=3`），CSR 清零，`irq_timer/irq_mipi=0` |
| M → U | `MRET` 且 `mstatus.MPP=0`：`priv←MPP`、`MIE←MPIE`、`MPIE←1`、`MPP←U`；`pc←mepc` |
| M → M | `MRET` 且 `MPP=3`：同上但不降级 |
| U → M（陷阱） | `ECALL`（U 态）、非法指令、`EBREAK`、`mtime`/`MSI` 中断等：进入 M 态，保存 `mepc/mcause/mtval`，更新 `mstatus.MPP/MPIE/MIE` |
| M 态 `ECALL` | **不进入 trap**：直接调用 VM 的 syscall 路径（ABI；见 §5.4） |
| `WFI` | 提示/空操作；中断在步末检查（当前实现无睡眠） |
| `MRET/WFI` 编码 | opcode 17，funct 0/1（ISA 规范 §6.4） |

- 当前无 `SRET`/S 态/虚拟化模式；`MRET` 目标是 `mepc`（按当前槽制/流制校验或对齐）。`mepc` 写入时向 4 对齐（槽制语义）。
- **中断启用门控（当前实现）**：中断派发以 `mstatus.MIE` 为准；`mie` 是存储 CSR，当前派发路径未以其位做门控（实现差异，记为待完善项，不是 v1.0 完整 RISC-V 兼容声明）。
- U 态只能通过 `MRET` 进入；U 态的 `ECALL` 产生 `CAUSE_ECALL_U=11`。U 态无 S 态可委派。

### 3.2 规划中的完整模式（v2.0 目标；本 v1.0 不实现）

- **S 态（Supervisor）**：独立特权级；`sstatus/sie/stvec/scounteren/sscratch/sepc/scause/stval/sip/satp` 等 CSR；`SRET`、S 态陷阱入口、`medeleg/mideleg` 委派；`sfence.vma`/`fence.i` 语义。
- **H 扩展（Hypervisor）**：HS/VS/VU 虚拟化上下文；`hstatus/hedeleg/hideleg/hie/hip/hvip/htval/htinst/hgatp/henvcfg/htimedelta/hcounteren/hgeie/hgeip/hstateen*/hcontext`；`vsstatus/vsie/vstvec/vsscratch/vsepc/vscause/vstval/vsip/vsatp/vstimecmp` 等 VS CSR；两阶段地址转换（G-stage + VS-stage）；`hfence.vvma/hfence.gvma` 等（标准语义按 RISC-V Privileged 1.13 + H v1.0）。
- **S/H 字段编码**：v1.0 不冻结 `satp/hgatp`、PMP 地址、S/H `mstatus` 字段的 TriRV 位布局；按 D-02 须用二进制位布局在 v2.0 ADR 确定（不得退回纯 trit，除非 ADR-60 修订 D-02）。**当前规划版本不改变已冻结的 bit3/4/11-12 语义。**

---

## 4. 陷阱、中断与异常（v1.0 实现 + 规划）

### 4.1 当前 v1.0 异常/中断码

| cause 值 | 名称/触发 | 状态 |
|---|---|---|
| `2` | `CAUSE_ILLEGAL`：未定义 opcode/funct 组合；`rd/rs1/rs2` 合法寄存器字段越界与 TC sf6..8（D-07 已实现） | **已实现** |
| `3` | `CAUSE_BREAKPOINT`：`EBREAK` | **已实现** |
| `11` | `CAUSE_ECALL_U`：U 态 `ECALL` | **已实现** |
| `(1<<63)\|7` | 机器定时器中断（MTIMER） | **已实现**（D-05 私有过渡区 `mtime/mtimecmp` 接线；ACLINT MMIO 已按 40-trit 平台适配实现） |
| `(1<<63)\|3` | 机器软件中断（MSI/`mipi`） | **已实现**（AMP/CLINT MSIP 模型） |

- 未实现/规划：标准 RISC-V 的 instruction/load/store misaligned、access fault、ECALL_S、ECALL_M 等陷阱码；S/H 的 trap cause/delegation；自定义 `CAUSE_ILLEGAL_TRYTE`/`CAUSE_NONCANON_VA`/`CAUSE_ILLEGAL_2BT`（后两者属 v2.0 讨论，见 D-04）。
- **D-04 冻结**：数据读空洞 243..255 按 `ADR-40` 逐 tryte `%243` 归一化，**不 trap**；`TRV_AUDIT_CANONICAL` 审计构建命中时 exit125（诊断停机，不是架构 trap）。非法/空洞取指契约见 ADR-40 D3（当前无 CSR trap 时停机 exit124；完整 trap 机制在 v2.0 完善）。
- **D-08 冻结**：v1.0 不产生 misaligned load/store 异常（VM 不检查对齐）；作为 v2.0 讨论。
- **除零**：`DIV/DIVU/REM/REMU` 除零当前为 VM 诊断停机 `exit_code=136`（不是 RISC-V 的结果值，也不是 `mcause` trap）。

### 4.2 当前 `mtvec`/`mepc`/`mcause`/`mtval` 行为

- `mtvec`：基址按 4 tryte 对齐（`(raw/4)*4`），**bit0 为模式位**（0=direct，1=vectored）；向量模式下中断目标 = base + 4×cause_low（当前 MTIMER→base+28、MSI→base+12）；异常始终落 base。当前实现保留低 2 tryte 位（ADR-24 批次 5）。
- `mepc`：陷阱写入 `from_pc` 并 4 对齐（槽制）；`MRET` 按槽制对齐/流制精确命中规则校验。
- `mcause`：当前保存原文（含 bit63 中断标志）；`mtval`：当前 `take_trap` 接收的 tval（当前实现用 0/原语；具体填充随触发类型）。
- 中断派发位置：VM 步末；`mstatus.MIE` 使能时检查 `irq_timer/irq_mipi`（timer 由 `mtimecmp`/`mip.MTIP` 触发；`mipi` 置 `irq_mipi`）。

### 4.3 完整架构的陷阱/中断语义（v2.0 规划）

- 异常优先级、委派（`medeleg/mideleg` + H 的 `hedeleg/hideleg`）、`mtval` 现场、S/VS 陷阱向量、NMI（Smrnmi）等按 RISC-V Privileged 1.13 及相应扩展实现；v1.0 仅保留当前 M/U 子集。

---

## 5. 机器态与用户态：当前实现细节（v1.0）

### 5.1 当前已实现 CSR 清单（源码核对）

| CSR | 地址 | 当前实现 |
|---|---|---|
| `mstatus` | `0x300` | **二进制位布局**：`MIE=bit3`、`MPIE=bit4`、`MPP=bits[12:11]`；其余位未定义/无完整 S/U/H 语义 |
| `mie` | `0x304` | 可读写存储；当前中断派发以 `mstatus.MIE` 门控（见 §3.1） |
| `mtvec` | `0x305` | 可读写；低 bit0 模式位（0 direct/1 vectored），基址 4 对齐 |
| `mscratch` | `0x340` | 可读写 |
| `mepc` | `0x341` | 可读写；写入 4 对齐 |
| `mcause` | `0x342` | 可读写（陷阱写入） |
| `mtval` | `0x343` | 可读写（陷阱写入） |
| `mip` | `0x344` | 可读写；`MTIP=bit7`（写 `mip.MTIP` 置 `irq_timer` 挂起） |
| `mtime` | `0x1000`（私有过渡） | **D-05 已迁出 0xB01**：只读指令步进钟；另有 ACLINT MMIO `0x10000000`（40-trit 平台适配） |
| `mtimecmp` | `0x1001`（私有过渡） | **D-05 已迁出 0xB02**：deadline；触发后解除武装；另有 ACLINT MMIO `0x10001000`（40-trit 平台适配） |
| `mhartid` | `0xF14` | **已实现**：只读核号（高区访问，`csr_op` 特判） |
| `misa` | `0x301` | **已实现（D-06，2027-01-01）**：只读扩展发现，`isa/misa.py` 计算；写忽略 |
| `mcycle` / `minstret` / `time` | `0xB00` / `0xB02` / `0xC01` | **已实现（D-05）**：mcycle/minstret 可写、time 只读；用户 `cycle`/`instret` 影子只读 |
| `mvendorid/marchid/mimpid` | `0xF11/0xF12/0xF13` | 缺失（身份 CSR 仍为 v2.0/后续批次） |

- CSR 地址空间（ADR-64）：低区 `0..2186`（opcode 16 + imm7）；高区 `2187..4373`（opcode 9 funct 2..7，imm=addr−2187）；原始编码域 `4374=6×729`，有效域 `4320=6×720`（每轴 `6!=720` 个信息轨道；轴内偏移 `720..728`、共 54 个 ECC 拓扑冗余非法；`|(C₃)³⋊C₂|=54`）。标准 RISC-V 12-bit CSR 号（0..4095）全部不落空洞、保持原编号。当前实现 `csr_op` 归一化高区并特判 `mhartid`/`mtime`/`mtimecmp`；落入 54 个空洞的 CSR 指令在双 VM 触发 `CAUSE_ILLEGAL`，汇编器/C 编译器对象输入拒绝编码。该约束只在原生三进制 ISA 语义层；2b/t 硬核/软核表示不在本层，见 ISA 规范 §1.2 与 [ADR-64](ADR-64-csr-4320-topology.md)。
- **未实现 CSR 读写**：当前 `csr_op/csr_write` 对未见 CSR 返回 0/忽略写（不是 ASCII/RISC-V 的非法指令异常）；作为 v1.0 现状记录，完整 RISC-V 严格口径留 v2.0 讨论（D-11/D-12）。
- CSR 汇编操作数序：当前 `CSRRW rd, rs1, csr`（与 RISC-V 相反；见 ISA 规范 §6.4，保留现状）。

### 5.2 `mstatus` 当前实现与规划

**当前冻结（D-02）**：

| 位 | 名称 | 行为 |
|---|---|---|
| bit3 | `MIE` | 机器中断使能；当前 timer/MSI 派发门控 |
| bit4 | `MPIE` | 陷阱前 `MIE` 快照（TriRV 现行位置；与 RISC-V bit7 不同，见 §2.2） |
| bits[12:11] | `MPP` | 陷阱前特权级（0=U、3=M；1=S 规划） |
| bit7（在 `mip`） | `MTIP` | 定时器挂起位（写 1 置 `irq_timer`） |

**规划字段（v2.0；v1.0 不冻结位号）**：`SIE/SPIE/SPP/SUM/MXR/TVM/TW/TSR/FS/XS/UXL/SXL/MPRV/...` 等按 RISC-V 1.13 语义实现；位号必须在 ADR-60/后续 ADR 中与已冻结位协调，禁止未经 ADR 直接改变现有位。

### 5.3 `ECALL` / `EBREAK` / `MRET` / `WFI`

- `ECALL`（SYSTEM opcode 9 funct0）：
  - M 态：**直连 VM syscall**（`syscall_vm`，不写 trap CSRs、不改特权级；`a7` 号、`a0–a5` 参数、`a0` 返回，按 `docs/archive/abi/ternary-abi-minimal.md` 已归档版本与现行 ABI 文档；**该 ABI 约定不是 ISA 特权切换**）。
  - U 态：`take_trap(CAUSE_ECALL_U=11)`，进入 M 态。
- `EBREAK`：`CAUSE_BREAKPOINT=3`，进入 M trap。
- `MRET`：见 §3.1；返回 `mepc`。
- `WFI`：提示；当前空操作，中断在步末处理（不进入低功耗等待）。

### 5.4 系统调用 ABI 备注

- 当前实现将 ECALL 的 M 态路径作为 VM/ABI syscall（Linux 号 + TriRV 5000/5010 扩展族；`a7` 号）；U 态 ECALL 才走特权陷阱。详细 syscall 号/ABI 见现行 ABI 文档与 `docs/archive/abi/` 归档 ABI 记录。
- 特定自举（`P0-1-binary-c-model`）中的“blob@20 / 保留符号 `__tri_syscall` / JAL 进入”是二进制 C 自举的**链接/符号 ABI 特例**，不是本规范定义的通用 syscall 触发机制；本规范以 `ECALL` 为准。

---

## 6. S 态与 H 扩展（规划中，v2.0 目标）

### 6.1 S 态（Supervisor）

- 目标：完整 RISC-V Supervisor 语义（Privileged 1.13）：S 态 CSR、陷阱入口/返回、`SRET`、异常/中断委派、`sfence.vma`、地址转换。
- 必须覆盖的 CSR/机制包括（不限于）：`sstatus`（0x100）、`sie`（0x104）、`stvec`（0x105）、`scounteren`（0x106）、`senvcfg`（0x10A）、`sstateen0..3`（0x10C–0x10F）、`scountinhibit`（0x120）、`sscratch`（0x140）、`sepc`（0x141）、`scause`（0x142）、`stval`（0x143）、`sip`（0x144）、`stimecmp`（0x14D）/`stimecmph`（0x15D）、`satp`（0x180）、`scontext`（0x5A8）等；标准语义按 RISC-V 1.13。
- **v1.0 状态**：未实现；编码细节（`satp` 的 PPN/ASID/MODE 宽度、页表几何、PTE 格式等）在 v2.0 ADR 用二进制位布局按 D-02 确定，不采用附录 A 的纯 trit 方案（除非 ADR-60 修订 D-02）。

### 6.2 H 扩展（Hypervisor）

- 目标：RISC-V H 扩展 v1.0 语义：HS/VS/VU、两阶段转换（G-stage + VS-stage）、`hgatp`、虚拟中断/异常、`vs*` CSR、`hfence.*` 等。
- 关键 CSR 范围（标准地址）：`hstatus` 0x600、`hedeleg` 0x602、`hideleg` 0x603、`hie` 0x604、`htimedelta` 0x605、`hcounteren` 0x606、`hgeie` 0x607、`henvcfg` 0x60A、`hstateen0..3` 0x60C–0x60F、`htval` 0x643、`hip` 0x644、`hvip` 0x645、`htinst` 0x64A、`hgatp` 0x680、`hcontext` 0x6A8、`hgeip` 0xE12；VS：`vsstatus` 0x200、`vsie` 0x204、`vstvec` 0x205、`vsscratch` 0x240、`vsepc` 0x241、`vscause` 0x242、`vstval` 0x243、`vsip` 0x244、`vstimecmp` 0x24D、`vsatp` 0x280 等（标准核对来源：RISC-V Privileged CSRs v20260120）。
- **v1.0 状态**：未实现；v2.0 实现；`hgatp`/`vsatp` 的位宽与页表结构由 v2.0 ADR 按 D-02 确定（纯 trit 版本见附录 A，待 ADR-60）。

### 6.3 模式/转换规则

- M 态永不虚拟化；H 扩展下 HS 是虚拟化扩展的 S 态，VS/VU 使用 `V=1`（具体 `priv`/`V` 编码在 v2.0 ADR）。
- 陷阱委派：`medeleg/mideleg`（M→S）、`hedeleg/hideleg`（HS→VS）；当前未实现（M/U 无委派）。
- `MRET/SRET/HFENCE` 等指令当前仅 `MRET/WFI` 已实现；`SRET`、`HFENCE.*` 规划中。

---

## 7. PMP 与地址转换（规划中，v2.0 目标）

### 7.1 PMP

- **v1.0 规范要求（规划目标）**：实现 RISC-V PMP 语义（PMP entries、`pmpcfg*`（0x3A0–0x3AF）、`pmpaddr*`（0x3B0–0x3EF）），对 S/U 访问执行权限检查；机器态访问行为按标准。
- **TriRV 专属编码提案（不作为 v1.0 冻结）**：上一轮草案的 **NAPO3**（`pmpaddr[39:36]=k=log₃(size)`，`pmpaddr[35:0]` 基址低 `k` trit 必须为 0；`pmpcfg.L` 三态：0 未锁 / 1 锁 / 2 M-only 自定义规则）属纯 trit 编码方向；**D-02 不写入 v1.0 规范**，移入 ADR-60/附录 A 复核。v1.0 只要求：PMP 实现必须具备与 RISC-V PMP 等效的权限/锁定/粒度语义；编码细节由 ADR 决定。
- **v1.0 状态**：未实现；PMP 不阻塞 v1.0（ADR-24/补充条款）。

### 7.2 地址转换（Sv* 与 VM 的 G-stage）

- 规划：Sv 系列（与 TriRV 40-trit/尝试地址适配的页表机制）、`satp`/`hgatp`；Sv39/Sv48/Sv57 对应的 TriRV 名称与页表几何（页大小、PTE 大小/格式、ASID/VMID、A/D 位、SUM/MXR、Svpbmt/Svnapot）在 v2.0 ADR 确定。
- 上一轮草案的 `satp = 28T PPN + 10T ASID + 2T MODE`、`hgatp` 同构、`SvT38`（3^38 tryte 虚拟地址 ≈1.17 EiB）、`SvB39`、`hgatp` 3 页根表等属纯 trit/特定编码方案，**不在 v1.0 冻结**；作为 ADR-60 输入保留（附录 A）。
- **v1.0 状态**：未实现；当前无 S/H，无页表/MMU。

---

## 8. 规划中的其他扩展（v2.0 目标）

| 扩展 | v1.0 规范要求/范围 | 当前实现 | 说明 |
|---|---|---|---|
| **AIA**（Advanced Interrupt Architecture） | IMSIC/APLIC 相关标准语义；标准 AIA CSR/MMIO 接口（如 `miselect/mireg*`、`mtopi/mtofi`、S/VS 对应；具体实现按 RISC-V AIA 规范） | 未实现 | 仅规划；不改变现有 timer/MSI 约定直至实现 |
| **Smepmp** | PMP 增强（`mseccfg`/`mseccfgh`，MML/MMWP/RLB 等） | 未实现 | 与 PMP 同批；v1.0 不实现 |
| **Sstc** | 监督态定时器比较：`stimecmp`（0x14D）、`stimecmph`（0x15D）、`vstimecmp`（0x24D）、`vstimecmph`（0x25D）；`menvcfg.STCE`/`henvcfg.STCE` | 未实现 | 标准 CSR 号已核对（v20260120）；S 态依赖 |
| **Svnapot** | PTE NAPOT 支持（标准语义） | 未实现 | 依赖 Sv* |
| **Svpbmt** | 页表 PBMT 位（标准语义） | 未实现 | 依赖 Sv* |
| **Smstateen** | `mstateen0..3`（0x30C–0x30F 等）、`hstateen*`/`sstateen*` 的扩展状态使能 | 未实现 | 规划 |
| **Sscofpmf** | 计数器溢出与模式过滤（`scountovf`、`mhpmevent*` OF 位等） | 未实现 | 规划 |
| **Smrnmi** | 可恢复 NMI：`mnscratch`（0x740）、`mnepc`（0x741）、`mncause`（0x742）、`mnstatus`（0x744）等 | 未实现 | 规划 |
| **Sdext / Sdtrig** | 外部调试与触发器（`tselect`/`tdata1..3`/`tinfo`/`tcontrol` 等，按 RISC-V Debug/Sdtrig 规范） | 未实现 | 规划 |
| **SBI** | Supervisor Binary Interface（SBI v3.0 语义；非 ISA 指令，作为运行接口规划） | 未实现 | v2.0 目标；不属于 ISA 编码规范 |

> 上述「规划中」扩展的**标准 CSR 地址/字段**以对应 RISC-V 规范为准；本 v1.0 不重复抄录全部位域，也不把纯 trit 布局写入。实现这些扩展时须先出 ADR（含 TriRV40 位宽适配），再改 `isa.py`/`csr_defs.py`/`priv_defs.py` 与测试（本轮纯 docs，未改）。

---

## 9. CSR 清单与地址（v1.0 现状 + 冻结/v1.0 必须项）

### 9.1 v1.0 必须/冻结项（摘要）

- **已冻结位布局**（D-02）：`mstatus.MIE=bit3`、`MPIE=bit4`、`MPP=bits[12:11]`；`mip.MTIP=bit7`；`CAUSE` 中断 bit63。
- **v1.0 必须新增/迁移**（D-05 私有过渡/D-06/D-07 已落地；其余待代码批次）：
  - `misa = 0x301`（D-06，只读扩展发现；编码见 §11；**已于 2027-01-01 实现**）；
  - `mtime/mtimecmp` 迁出 `0xB01/0xB02`（D-05，目标见 §10；**2027-01-01 私有过渡已实现**，ACLINT MMIO 已按 40-trit 平台适配实现）；
  - `mcycle=0xB00`、`minstret=0xB02` 地址归位并支持写入；`time=0xC01` 标准只读（D-05；**2027-01-01 已实现**）；
  - `rs1/rs2>=32` 与 TC sf6..8 的非法指令陷阱（D-07，已于 2027-01-01 修复；见 §12）；
  - TC 12-tryte 取指/译码包（**TRV2 可选契约 opt-in**；D-03；见 §12）；槽制不适用；槽制 TC 处置已拍板 A（D-13：保留、无压缩收益，编译器推荐槽制 TI/流制 TC）。
- **当前已实现 CSR**：§5.1 表；未列出的标准 CSR 视为未实现（当前读 0/写忽略，非非法指令；完整兼容模式留 v2.0 讨论）。

### 9.2 规划 CSR 地址（标准参考，供 v2.0 实现登记；当前均未实现）

| 组 | 标准 CSR（地址） | v1.0 状态 |
|---|---|---|
| S 态陷阱/状态 | `sstatus(0x100)`, `sie(0x104)`, `stvec(0x105)`, `scounteren(0x106)`, `senvcfg(0x10A)`, `sstateen0..3(0x10C..0x10F)`, `scountinhibit(0x120)`, `sscratch(0x140)`, `sepc(0x141)`, `scause(0x142)`, `stval(0x143)`, `sip(0x144)`, `stimecmp(0x14D)`, `stimecmph(0x15D)`, `satp(0x180)`, `scontext(0x5A8)` | 规划 |
| H 扩展 | `hstatus(0x600)`, `hedeleg(0x602)`, `hideleg(0x603)`, `hie(0x604)`, `htimedelta(0x605)`, `hcounteren(0x606)`, `hgeie(0x607)`, `henvcfg(0x60A)`, `hstateen0..3(0x60C..0x60F)`, `htval(0x643)`, `hip(0x644)`, `hvip(0x645)`, `htinst(0x64A)`, `hgatp(0x680)`, `hcontext(0x6A8)`, `hgeip(0xE12)`；VS `vsstatus(0x200)`, `vsie(0x204)`, `vstvec(0x205)`, `vsscratch(0x240)`, `vsepc(0x241)`, `vscause(0x242)`, `vstval(0x243)`, `vsip(0x244)`, `vstimecmp(0x24D)`, `vsatp(0x280)` | 规划 |
| M 态扩展 | `misa(0x301)`（**v1.0 必须**）、`medeleg(0x302)`、`mideleg(0x303)`、`mcounteren(0x306)`、`menvcfg(0x30A)`、`mstateen0..3(0x30C..0x30F)`、`mcountinhibit(0x320)`、`mhpmevent3..(0x323..)`、`mcycle(0xB00)`、`minstret(0xB02)`、`mhpmevent*`/`mhpmcounter*`、`mseccfg(0x747)`、`pmpcfg0..(0x3A0..)`、`pmpaddr0..(0x3B0..)`、`mnscratch(0x740)`/`mnepc(0x741)`/`mncause(0x742)`/`mnstatus(0x744)`、`mvendorid(0xF11)`/`marchid(0xF12)`/`mimpid(0xF13)`/`mconfigptr(0xF15)` | 规划（`misa` 除外：v1.0 必须项） |
| 非特权计数器/浮点 | `fflags(0x001)`, `frm(0x002)`, `fcsr(0x003)`, `cycle(0xC00)`, `time(0xC01)`, `instret(0xC02)`, `hpmcounter*` | `time` v1.0 要求；`cycle`/`instret` 已实现只读影子（D-05）；`fflags/frm/fcsr` 浮点 CSR 仍规划（TF v2.0；ADR-63 FMA 不写这些 CSR） |
| 调试 | `tselect/tdata1..3/mcontext(0x7A0..)`、`dcsr/dpc/dscratch0..1(0x7B0..)` | 规划（Sdtrig/Sdext） |

> 地址来源：RISC-V Privileged Architecture Control and Status Registers v20260120（S/M/H/VS 表）；TriRV 现有 CSR 寻址原始编码域为 0..4373（6 轴×729），ADR-64 有效域为 4320（54 个 ECC 拓扑空洞非法）；0x1000..0x1115 为 D-05 允许的私有过渡区（不列入标准 CSR 表）。

---

## 10. 定时器/计数器与 `mtime/mtimecmp` 迁移（D-05）

### 10.1 当前状态与冲突

- 当前实现（2027-01-01）：`mtime`/`mtimecmp` 已迁出 `0xB01/0xB02`，私有过渡 CSR 位于 `0x1000/0x1001`；另有 ACLINT MMIO `MTIME=0x10000000`、`MTIMECMP=0x10001000`（40-trit VM 平台适配，见 `isa/platform.py`）；`mtime >= mtimecmp` 且 `mstatus.MIE=1` 时步末挂 `irq_timer`，触发后解除武装。
- **冲突**：RISC-V 标准中 `0xB02 = minstret`（`0xB00 = mcycle`）；`mtime/mtimecmp` 不是标准 CSR（`mtime/mtimecmp` 在 RISC-V 是 CLINT/ACLINT MMIO；`time` CSR 是 `0xC01`）。因此 `mtimecmp=0xB02` 与标准 `minstret` 冲突（审核发现，已核对）。
- **D-05 判决（已落地）**：v1.0 必须迁出 `0xB01/0xB02`；2027-01-01 已完成私有 CSR 过渡区 `0x1000/0x1001`、标准计数器/时间归位，以及 ACLINT MTIMER MMIO 的 40-trit VM 平台适配（`tests/vm_aclint_d05.py` 9 PASS）；标准 64-bit ACLINT 宽度仍未实现，不得把私有过渡当作最终 ACLINT 实现。

### 10.2 v1.0 迁移目标

1. **推荐（v1.0 目标）**：`mtime`/`mtimecmp` 移出 CSR 空间，改用 **ACLINT MTIMER 兼容 MMIO**：
   - `mtime`：只读平台定时器计数器（按标准 ACLINT/CLINT 语义，平台基址由 BSP/设备树声明）；
   - `mtimecmp`：每 hart 比较值（读写；触发后由软件显式重装；推荐平台地址遵循 ACLINT MTIMER 布局；具体基址由平台声明，不写死为通用规范常量）。
2. **过渡允许**：在 MMIO 实现完成前，可暂放 **私有 CSR 区 `0x1000..0x1115`**（D-05 允许），但必须：单列 ADR/迁移说明、不得与标准 CSR 冲突、不得长期保留为 v1.0 最终态。
3. **标准计数器归位/补齐**：
   - `mcycle = 0xB00`、`minstret = 0xB02`：地址归位；实现可分批；
   - `cycle = 0xC00`、`time = 0xC01`（只读）、`instret = 0xC02`：`time` 为 v1.0 要求补（D-05）；其余按后续批次；
   - `misa = 0x301`（D-06，另见 §11）。
4. 迁移后必须更新：`isa/isa.py`、`vm/c/vm.c`、`vm/vm.py`、固件/BSP、所有固件/中断测试、`docs/isa` 规范与 ABI 文档、`docs/progress-ledger.json`（若涉及）。**本轮未改代码**。

### 10.3 迁移清单（ADR-24 补充/实现批次用）

| 旧项 | 地址 | v1.0 动作 | 目标 |
|---|---|---|---|
| `mtime` | `0x1000`（私有过渡） | **D-05 已迁出 0xB01**：只读指令步进钟；ACLINT MMIO `0x10000000`（40-trit 平台适配） |
| `mtimecmp` | `0x1001`（私有过渡） | **D-05 已迁出 0xB02**：deadline；触发后解除武装；ACLINT MMIO `0x10001000`（40-trit 平台适配） |
| `mcycle` | `0xB00` | **已实现可写计数器**（steps+偏移） | 标准 machine cycle counter；完整标准语义后续 |
| `minstret` | `0xB02` | **已实现可写计数器**（steps+偏移） | 标准 machine instret counter；完整标准语义后续 |
| `time` | `0xC01` | **已实现只读过渡**（读=步进钟、写忽略） | 平台时间（与 `mtime` 同源可） |
| `misa` | `0x301` | 新增（D-06） | 见 §11 |
| `mie` 门控 | `0x304` | v1.0 现状：派发以 `mstatus.MIE` 为准 | v2.0 评估按标准 `mie` 位门控 |
| `MSTATUS_MPIE` | bit4 | 冻结现行（D-02） | v2.0 若按 RISC-V bit7 统一须 ADR 迁移 |
| `CAUSE` 中断位 | bit63 | 冻结现行（D-02） | 纯 trit `2×3^39` 等见 ADR-60/附录 A |

---

## 11. `misa`（D-06，v1.0 必须项）

- **位置**：CSR `0x301`（标准 RISC-V 地址）。
- **状态**：v1.0 要求实现；**已实现（2027-01-01）**：两 VM 只读固定值（写忽略），`tests/vm_misa.py` 21 PASS；值由 `isa/misa.py` 从 ProfileSpec 计算（当前 `tri_rv40g` = `0x40000000fc101125`）。
- **表示**（D-02 二进制位布局，不使用纯 trit 字段）：
  - `MXL`：bits **[63:62]**；编码 `0 = TriRV20`、`1 = TriRV40`、`2 = TriRV80`、`3 = 保留`（当前 TriRV40 取 `1`）。
  - 扩展位（bits 0..25，沿用 RISC-V 字母位号；TriRV 映射）：`A`(bit0)=TA、`C`(bit2)=TC、`F`(bit5)=TF20/TF40、`H`(bit7)=H 扩展（规划）、`I`(bit8)=TI、`M`(bit12)=TM、`S`(bit18)=S 态（规划）、`U`(bit20)=U 态（已实现）；其余标准字母位当前 0。
  - TriRV 私有位（bits 26..31，RISC-V 保留区，TriRV 用于发现）：`bit26`=TT（T-LOGIC 7 条）、`bit27`=T-PACK（TPACK/TUNPACK）、`bit28`=T-LIT、`bit29`=TLW4（LW4/SW4）、`bit30`=Zicsr、`bit31`=Zifencei。
  - 规划扩展发现位（bits 32..42；实现后置 1，当前读 0）：`bit32`=AIA、`bit33`=Smepmp、`bit34`=Sstc、`bit35`=Svnapot、`bit36`=Svpbmt、`bit37`=Smstateen、`bit38`=Sscofpmf、`bit39`=Smrnmi、`bit40`=Sdext、`bit41`=Sdtrig、`bit42`=SBI。
  - 其余 bits 读 0；不设置未实现位。`MXL` 与扩展位必须反映实现支持的静态集合。
- **边界**：`TriRV40` 的 CSR 值是 40-trit 整数（模 3^40）；上述位组合均在 3^40 内。纯 trit `misa` 方案（原草案 `t[39:28]=MXL` + `t[27:0]=扩展位`）按 D-02 **不采用**（见附录 A）。
- **实现清单（2027-01-01 已落）**：`isa/isa.py` 的 `CSR["misa"]`/编码；`isa/misa.py` 从 ProfileSpec 计算位值；`vm/c/vm.c` 的 `csr_op` 特判（只读，写忽略）；`vm/py/vm.py` 的 `_csr_read/_csr_write` 特判；CVM 生成头 `CVM_MISA_VALUE`；测试 `tests/vm_misa.py`。

---

## 12. v1.0 实现缺口与必须项（本轮只登记，不改源码）

| ID | 项目 | 当前缺口（2027-01-01 源码核对） | v1.0 要求/影响 |
|---|---|---|---|
| **G-01** | `misa` | **已修复（2027-01-01）**：`0x301` 只读扩展发现，双 VM 一致 | D-06 已关闭；`tests/vm_misa.py` 21 PASS |
| **G-02** | `mtime/mtimecmp` 迁移 | **私有过渡已实现（2027-01-01）**：0x1000/0x1001；ACLINT MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS）；标准 64-bit 宽度未实现 | D-05：`0xB01/0xB02` 已释放；平台基址见 `isa/platform.py` |
| **G-03** | 标准计数器/时间 | **已实现（2027-01-01）**：mcycle/minstret 可写、time/cycle/instret 只读；ACLINT MMIO 已按 40-trit 平台适配实现（标准 64-bit 宽度未实现） | D-05：MMIO 平台化后续 |
| **G-04** | 保留寄存器码 | **已修复（2027-01-01）**：CVM/PyVM 按格式检查合法寄存器字段，`rs1/rs2/rd` 越界触发非法指令；立即数片段不误判 | D-07：已关闭；`tests/vm_illegal_d07.py` 33 PASS |
| **G-05** | TC 子格式 6..8 | **已修复（2027-01-01）**：C/Py VM 对 sf6..8 触发非法指令陷阱 | D-07：已关闭；`tests/vm_illegal_d07.py` 33 PASS |
| **G-06** | TC 12-tryte 包（TRV2 可选契约） | **已实现（2027-01-02）**：Python `isa.pack_stream(..., require_12tryte=True)` 校验可选包；C `TRV_PACK12=1` 输出纯 TI 12-tryte 包，`TRV_PACK12=1`+`TRV_COMPACT=1` 输出纯 TC 包与纯 TI/纯 TC 包混合流（包内不混用；`tests/tc_pack12.py` 32 PASS）；槽制 TC 占 4-tryte 槽 | D-03：TRV2 可选取指/译码包契约；槽制不适用；**D-13=A 已拍板** |
| **G-07** | `mstatus` S/U/H 字段、`MPIE` 位差异 | 只有 M 的 bit3/4/11-12；MPIE=bit4 与 RISC-V bit7 不同 | D-02：v1.0 冻结现行；v2.0 位布局须 ADR 协调 |
| **G-08** | 中断门控 | `mie` 不参与当前派发门控（以 `mstatus.MIE` 为准） | 记录为现状；v2.0 按 RISC-V `mie` 完整对齐 |
| **G-09** | `misaligned` | 不产生异常 | D-08：v1.0 维持现行；v2.0 讨论 |
| **G-10** | `aq/rl` | A 扩展无 aq/rl 编码；单核 | D-09：v1.0 明确记录“单核—aq/rl 未实现”；多核 v2.0 |
| **G-11** | 栈 ABI | 栈向高地址；`sp` 不强制 8 对齐（仅 VLA 显式 8） | D-10：v1.0 冻结现行；改方向/对齐会破坏栈帧代码 |
| **G-12** | 空洞/非法 tryte | ADR-40 规范化读（不 trap）；审计构建 exit125 | D-04：v1.0 冻结 ADR-40；F9/F10 trap 要求移 v2.0 |
| **G-13** | 完整 S/H/PMP/AIA/... | 均未实现 | D-01：规范列出完整架构；实现=v2.0 目标，不阻塞 v1.0 |

**迁移/实现顺序建议（后续代码批次）**：G-04/G-05 Bug 与 G-01 `misa` 已于 2027-01-01 修复/实现；G-02/G-03 已落私有 CSR 过渡与 ACLINT MMIO 平台适配 → G-06 TC 包（Python 校验、C 纯 TI 包与纯 TI/纯 TC 混合纯包流已落） → 文档/生成物同步（`isa.py`/`csr_defs.py`/`priv_defs.py` 若建立）；S/H/PMP/AIA 等按 v2.0 立项另行推进。

---

## 13. v2.0 待议与 ADR-60（纯 trit CSR 待议）

按 D-02、D-11/D-12：

- **ADR-60（待议）**：是否引入纯 trit CSR 表示（`mstatus` trit 字段、`satp/hgatp` 28T+10T+2T、`pmpaddr` NAPO3、`CAUSE_INT_FLAG=2×3^39`、2-trit priv、`misa` trit 字段等）；若引入，必须给出完整旧→新字段迁移清单、破坏性影响、测试/固件迁移方案。v1.0 不采用，维持二进制位布局。
- **v2.0 讨论项**：TC + JALR 的 IALIGN=1 tryte 方案 A；空洞/2b 非法编码 trap（F9/F10）；misaligned 异常；多核 `aq/rl`/内存一致性模型；`misa`/S/H 字段与三进制位布局优化；旧草案 7 处补钉（附录 A）若随 ADR-60 重启则重新评审。
- **旧草案附录（非规范）**：见附录 A；其中数字（`satp`/`SvT38` 等）只作为候选设计记录，不是 v1.0 实现或承诺。

---

## 14. 参考

- TriRV [ISA 规范 v1.0](isa/trirv-isa-spec-v1.0.md)、[契约审查](isa/trirv-isa-contract-review.md)、[对外 RISC-V 参考](isa/RISCV-ISA-BINARY-REFERENCE.md)。
- [ADR-01 v2 字长参数](ADR-01-v2-trit40.md)、[决策记录](DECISIONS.md)（ADR-24 及其 2027-01-01 补充、ADR-60）、[ADR-40 空洞/取指契约](ADR-40-ternary-hole-fetch-contract.md)。
- RISC-V Privileged Architecture 1.13 / RISC-V Control and Status Registers v20260120（[CSR 清单](https://docs.riscv.org/reference/isa/v20260120/priv/priv-csrs.html)）；H/AIA/Smepmp/Sstc/Sv* 等对应官方规范（语义参考，非二进制兼容承诺）。
- 现行实现证据：`isa/isa.py`、`vm/c/vm.c`、`vm/vm.py`；`tests/amp_e2e.py`、`tests/` 相关。

---

## 附录 A：原纯 trit CSR 草案与 7 处补钉（**非 v1.0 规范；ADR-60 待议输入**）

以下来自上一轮对话草案（未随本仓库落盘）与审核意见；按 **D-02** 它们不进入 v1.0 强制条款，列出只为后续 ADR-60 可追溯，**当前实现不得依赖**：

1. **CSR 纯 trit 字段方向**（原草案）：
   - `mstatus` 每字段 1 trit；`FS` 1 trit 三态（Off/Clean/Dirty）；`pmpaddr` NAPO3：`pmpaddr[39:36]=k=log₃(size)`，低 `k` trit 必须为 0；`pmpcfg.L` 三态：0 未锁 / 1 锁 / 2 M-only 自定义规则（非标准 Smepmp）。
   - `satp = 28T PPN + 10T ASID + 2T MODE = 40T`；`hgatp` 同构；`satp.MODE` 2 trit（4=SvB39 待定义/保留，4..8 reserved）；`hgatp.PPN` 指向 3 页根表，硬件读 PPN/PPN+1/PPN+2（对齐约束）；`729×8 + 729×1 = 6561`、根表 2187 项 = 3^7。
   - `CAUSE_INT_FLAG = 2×3^39`；`priv` 2-trit `(V, mode)` 6 态；`misa` 原方案 `t[39:28]=MXL`、`t[27:0]=扩展位`。
2. **7 处补钉（若 ADR-60 重启则复核）**：
   - `mstatus` UXL/SXL 拆 `t39=UXL`、`t38=SXL`；
   - `XS` 4 态 vs 1 trit 3 态：裁 3 态或 2 trit；
   - `pmpcfg.L=2` 明确为 TriRV 自定义三态（非标准 Smepmp）；
   - NAPO3 `pmpaddr[35:0]` 低 `k` trit 必须 0；
   - `satp.MODE=4`（SvB39）补全或保留；
   - `misa` 位置/编码（v1.0 已按二进制布局另定，见 §11）；
   - `hgatp.PPN` 3 页对齐并定义不对齐行为。
3. **审核确认的正确项**：`0xB02 = minstret` 冲突（D-05 已采纳迁移）；`misa=0x301`、`stimecmp=0x14D`、`vstimecmp=0x24D` 无冲突（v1.0 地址按标准保留，S/H 实现后使用）。
4. **v2.0 附带的 RISC-V 兼容性提示**：`mhartid=0xF14` 已实现（不是缺失）；`mtime/mtimecmp` 必须迁出；`mstatus.MPIE` 当前 bit4 与 RISC-V bit7 的差异必须在 ADR-60/后续 ADR 迁移或明确保留；v1.0 不改变现有位。
