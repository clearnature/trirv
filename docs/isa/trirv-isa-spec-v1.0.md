# TriRV 三进制 ISA 规范 v1.0（核对修订版）

状态：草案 v1.0（2027-01-01 对照 `isa/isa.py` / `vm/c/vm.c` / `vm/py/vm.py` / `float/float.h` 核对后的修订版）
定位：自定义三进制 ISA，**非 RISC-V 二进制兼容实现**；基础整数语义参考 RV32I v2.1.0，扩展语义按三进制重定义。
单一真源：实现以 [isa.py](../../isa/isa.py) 为准（`W=20`、`XLEN=40`、`NREG=32`、`INST` 119 条编码（含 ADR-63 的 8 条 40-trit 长指令 FMA）、TC 6 子格式）；参数以 [ADR-01-v2-trit40.md](../ADR-01-v2-trit40.md) 为准。
核对方式与偏差证据见 [trirv-isa-contract-review.md](trirv-isa-contract-review.md)。本次只改文档，不改 `vm/`、`isa/`、`cc/` 源码。
> **2027-01-01 D 判决**：D-01..D-12 已记录在契约审查；完整特权架构见 [trirv-privileged-spec-v1.0.md](../trirv-privileged-spec-v1.0.md)（v1.0 实现仍 M/U-only）。

> 本版相对粘贴草稿的主要修订（均为源码实证）：
> 1) 修正 opcode 表：`0=OP`、`1=OP-IMM`、`2=LOAD`、`3=STORE`、`4=BRANCH`、`5=JAL`、`6=JALR`、`7=LUI`、`8=AUIPC`、`9=SYSTEM`、`10=FENCE`；`17` 是 PRIV（不是待核查）；`23` 是 TC。
> 2) 修正 S/B 型立即数布局（低 4 trit 在 t3..t6，高 3 trit 在 t17..t19，不是 2+5）。
> 3) 区分 B/J 立即数在槽制（指令槽偏移）与 TRV2 流制（tryte delta）下的单位；TC 的 3-tryte 步长只适用于 TRV2 流制。
> 4) 修正 `TNEG`（词级 3 补码取负，不是逐 trit `(3-a) mod 3`）、`SRA/SRAI`（向零截断，`sh>=XLEN` 返回 0）、`DIV/REM` 除零（两 VM 停机 exit=136，不是 RISC-V 结果值）。
> 5) 删除未实现的 `LWU`（`isa.INST` 无此指令）；`LW` 是 40-trit 全宽装载、无符号扩展，符号扩展只属 `LB/LH/LW4`。
> 6) 修正 TF 符号编码（实现是 s=0 正 / s=1 负；±0/±Inf/NaN 由 E/M 分类，不是 s=1 保留）；现行格式是 TF20/TF40，`1+7+32` 只是 ADR-03 候选。
> 7) 修正 `mhartid`（已实现，0xF14 只读），补 `misa`（D-06 已实现，0x301 只读扩展发现）、`mtime/mtimecmp` 与 RISC-V `minstret` 的地址冲突（D-05：mtime/mtimecmp 已迁私有过渡区 0x1000/0x1001，0xB00=mcycle、0xB02=minstret、0xC01=time 已归位）；D-02 冻结现行二进制位布局（纯 trit CSR 移 ADR-60/原拟 ADR-26 待议）。
> 8) 明确 `T-PACK`/空洞字节、TC 无效子格式、保留寄存器码、`aq/rl`、`JALR/IALIGN` 等处的实现缺口与待决状态；`TriRV20/80/320V/640V` 与 `TriRV40G/A` 标注为**规划（未实现）**。

---

## 0. 文档约定

| 关键词 | 含义 |
|---|---|
| **必须 / MUST** | 不可违反的硬约束（规范目标） |
| **应该 / SHOULD** | 推荐，例外需 ADR 记录 |
| **可以 / MAY** | 实现可选 |
| **保留 / RESERVED** | 未定义，未来版本可能启用 |
| **未定义 / UNDEFINED** | 实现自由，**不得**依赖其行为 |
| **待拍板** | 草案提出但未获裁决，不得当作现行契约或已实现行为 |

**实现/裁决状态标签**（沿用根目录 AGENTS.md §2）：

- **已实现**：当前仓库代码有对应实现；本文件以源码位置给出证据（不冒充本轮实跑 `✓`）。
- **未实现/排期**：规范目标已写出、代码未落地。
- **待拍板**：存在两个以上方案，需用户/ADR 裁决。
- **默认开关**：实现存在但默认关闭（本规范暂无此类 ISA 项）。
- **明确出界**：已裁决不做，注明出处。

**数值记法**：
- 三进制字面量：`123_3`；十六进制：`0x...`；寄存器：`x0`–`x31`；CSR 地址：原始编码域 `0`–`4373`（低区 `0`–`2186` + 高区 `2187`–`4373`），**有效域 4320 个**（ADR-64：6 轴×720，轴内偏移 `720`–`728` 共 54 个 ECC 拓扑冗余非法；原生三进制语义层，不等同 2b/t 物理层）。
- 基名：`trit`（3 态）、`tryte`（5 trit）、`word`（8 tryte = 40 trit）、`dword`（16 tryte = 80 trit，**规划**）。

---

## 1. 概述与定位

### 1.1 数据宽度家族

| 变体 | XLEN（trit） | tryte 数 | 等效信息量 | 容器层 base-243 | 物理层 2b/trit | 对标二进制 | 当前状态 |
|---|---|---|---|---|---|---|---|
| **TriRV20** | 20 | 4 | 31.70 bit | 4 B（32 bit） | 40 bit（5 B） | 32-bit MCU | **规划（未实现）** |
| **TriRV40**（主线） | **40** | **8** | **63.40 bit** | **8 B（64 bit）** | **80 bit（10 B）** | 64-bit 量级 | **已实现；单一现行宽度** |
| **TriRV80** | 80 | TriRV40A 超集（80-trit satp/PTE 同构扩宽）+ 原生全 64 位覆盖 + TF80 | HPC/全 64-bit·128-bit 对标 | **规划（未实现）**；P0-1 D4 冻结 `nreg=32`；TB/TV/TF80 仅名称/字段/规划、v1.0 不分配 opcode/字段语义；无 80-trit XLEN、无 `TF80`/`TB`；当前 bootstrap `long long` 仅 `bin_mod(64)=2^63` 受限 |
| **TriRV320V** | 320（8×40） | TriRV40A/80 + TV（64 B base-243） | 512-bit 宽 SIMD 对标 | **规划（未实现）**；P0-1 D4：后置独立项目，TV 向量寄存器/指令格式另立 ADR；当前无 TV/向量/320-trit 支持 |
| **TriRV640V** | 640（16×40） | TriRV80 + TV（128 B base-243） | 1024-bit GPU/SIMT 对标 | **规划（未实现）**；P0-1 D4：后置独立项目，TV 向量寄存器/指令格式另立 ADR；当前无 TV/向量/640-trit 支持 |

**关键事实**：`3^40 = 12,157,665,459,056,928,801 ≈ 1.216 × 10^19`，其值域大小是 `2^64` 的 **65.91%**（`3^40/2^64`）。它不是完整 64-bit 覆盖；“完整 64-bit 走 TriRV80”是 ADR-01 v2 补充裁决中的目标路径，**尚未实现**，当前 `long long` 在 bootstrap 期按 `bin_mod(64)=2^63` 受限处理（见 ADR-01 v2 补充裁决）。

### 1.2 三层解耦（必须区分）

| 层 | 内容 | 现状 |
|---|---|---|
| **ISA 语义层** | trit/tryte 定义、3 补码算术域、指令语义、异常/陷阱 | `vm/c/vm.c`、`vm/py/vm.py` 已实现 40-trit 域 |
| **容器层（base-243）** | 1 tryte = 1 字节（0..242 合法）；`243..255` 非法空洞 | VM 当前按 ADR-40：**写路径规范化**；**读路径逐 tryte `%243` 归一化**（不 trap；审计构建 `TRV_AUDIT_CANONICAL` 命中时 exit 125）；见 §6.6、§9.2 |
| **物理层（2b/trit）** | 每 trit 2 bit（`00/01/10` 合法，`11` 非法）；8 trit = 16 bit | **规划/RTL 层**；VM 不建模，无对应陷阱实现 |

`243..255`（容器层）与 `2b=11`（物理层）是两层不同的非法编码；**当前 VM 对 2b/trit 层没有实现任何异常**，草案中“必须触发陷阱”的表述只能作为规范目标（见 §13 F9/F10）。

**ADR-64 的 4320 只在 ISA 语义层（原生三进制 CSR 地址域）定义**：`2×3^7=4374=6×729` 原始编码域中，每轴 `6!=720` 个有效信息轨道、每轴 9 个/共 54 个 ECC 拓扑冗余非法，有效 4320。它**不是** 2b/t 物理层的 16-bit 常量；2b/t 硬核（RTL/ASIC，每 trit 2 bit、`11` 非法）与 2b/t 软核（当前 VM 软核走 base-243，不建模 2b/t）是不同层级/契约，见 [ADR-64](../ADR-64-csr-4320-topology.md)。

> **2b/t 效率口径（避免误读 10%）**：8 trit 的 2b/t 表示是 16 bit，`3^8=6561` 个合法三进制串 / `2^16=65536` 个位串 = **10.01% 位串合法率**（随机 16-bit 串含至少一个 `11` 的概率 89.99%），这不是信息效率。信息效率 = `8×log₂3 / 16 = 79.25%`（每 trit 2 bit 中 1.585 bit 是信息，`11` 占 25% 码域）；40 trit = 80 bit 仍为 79.25%。4320 个 CSR 语义有效状态占 6561 个合法三进制串的 65.84%、占 65536 个 2-bit 串的 6.59%，后者也不是效率（`log₂4320/16=75.48%`）。2b/t 是硬件三值表示契约，不是紧凑压缩编码（若要紧凑二进制，13 bit 可装 3^8 个值，信息效率 97.54%，但那不是 2b/t 物理层）。
>
> **D3=A 补充**：语义地址域是 `7 trit × 2 bank = 4374`（4320 有效+54 ECC 冗余），**不是** 8 trit/6561；8 trit=16 bit 是 2b/t **硬核容器**。ASIC/MPW 54×80 目标可用 15b（1 bank+7×2b/t，32768 串、原域 4374、有效 4320）直驱，或 13b 二进制压缩（8192 串、4320 有效、3872 未用）；**现成 FPGA 原型**走路线 A（稀疏 CSR，LUT/FF，0 BRAM）或路线 B（13b + `4096+512` 双 bank BRAM，约 10.5 块 BRAM36K），**不能**在现成 FPGA 上按 54×80 物理矩阵布线。4320 状态在 16b/15b/13b 中的信息效率分别约 75.48%/80.51%/92.90%，态利用率分别 6.59%/13.18%/52.73%。硬件布局、FPGA 路线与 ASIC 参考见 [4320-CSR-REFERENCE.md](../fpga/4320-CSR-REFERENCE.md)（参考、未实现）；验证入口见 [docs/fpga/README.md](../fpga/README.md)。

---

## 2. 编码格式

### 2.1 指令字与执行载体

| 类型 | 逻辑长度 | tryte（TRV2 流） | 说明 |
|---|---|---|---|
| TI / TM / TA / TF / TT / T-LIT / Zicsr / PRIV | 20 trit | 4 tryte | 全宽定长 |
| TC（压缩） | 15 trit | 3 tryte | 仅 TRV2 流制变长；见 §7 |

**PC 按 tryte 编址**。实现有**两种执行载体**（`isa.py` 的 TRV2 注释、`vm/c/vm.c` 的 packed 分支、`vm/py/vm.py` 的 `step()`）：

| 载体 | 指令槽宽 | PC 步长 | B/J 立即数单位 | TC 步长 | JALR 目标 |
|---|---|---|---|---|---|
| **TRV1 槽制**（非 packed） | 20 trit/槽（4 tryte） | 恒 4 tryte | **指令槽偏移**（目标 = `old_pc + 4*imm`） | TC 占 4-tryte 槽（高 5 trit 零填充），步长恒 4 | 目标向下取整到 4 tryte |
| **TRV2 流制**（packed） | 变长 3/4 tryte | 该指令实际宽度（3 或 4 tryte） | **tryte delta**（目标 = `old_pc + imm`；`migrate` 时从槽差换算） | 3 tryte | 目标必须**精确命中指令起点**，否则停机（不向下取整） |

- **长指令前缀（ADR-63，2027-01-02）**：opcode 26 标记 40-trit（8 tryte）长指令，class 0 = FMA。TRV1 槽制占连续 2 个 20-trit 槽、PC 步长 8 tryte（PC 仍 4 tryte 对齐）；TRV2 流制宽 8 tryte。`opcode 24/25` 保持保留。
- 草稿中的“TC 步长 3 tryte”**只适用于 TRV2 流制**；TRV1 槽制下 TC 仍是一槽 4 tryte。`isa.encode_c_word()` 明确把 TC 放入 20-trit 槽并高 5 trit 零填充。
- 草稿的本版曾写“PC 步长 4 tryte（恒定）/ TC 3 tryte”，现按上表分开表述。
- **IALIGN 与 JALR（F6，D-03 已决）**：v1.0 冻结现行——TRV1 槽制 JALR 向下取整到 4 tryte；TRV2 流制要求精确命中指令起点，否则停机。**12-tryte 取指/译码包是 TRV2 的可选契约（opt-in；启用时 4 TC 或 3 TI，不混合），不是 4/3 混合指令的数学必然；槽制不适用**（槽制所有指令统一 4-tryte 槽，TC 同样占 4-tryte 槽，无对齐问题）。方案 A（`IALIGN=1 tryte`、不取整）作为 v2.0 讨论；Python `isa.pack_stream(..., require_12tryte=True)` 已实现可选包校验；C 编译器 `TRV_PACK12=1` 输出纯 TI 12-tryte 包（关闭 TC、尾部 NOP 补齐），`TRV_PACK12=1`+`TRV_COMPACT=1` 输出纯 TI/纯 TC 包混合流（4 TC 或 3 TI 整包、包内不混用；`tests/tc_pack12.py` 32 PASS）。G-06 已实现。

### 2.2 字段布局（t19 最高位 … t0 最低位，共 20 trit）

字段表（与 `isa.py` 的 `F` 字典一致）：

| 字段 | 位置 | 宽度 | 说明 |
|---|---|---|---|
| `opcode` | t2..t0 | 3 trit | 27 个槽位（0..26） |
| `rd` | t6..t3 | 4 trit | 81 码，使用 0..31；32..80 保留 |
| `funct` | t8..t7 | 2 trit | 9 值（不是 RISC-V 的 3-bit `funct3`，但位置角色相似） |
| `rs1` | t12..t9 | 4 trit | 0..31 |
| `rs2` | t16..t13 | 4 trit | 0..31 |
| `funct2` / `imm` | t19..t17 | 3 trit | R 型为 `funct2`；I/S/B 型为立即数高位的一部分；U/J 型全部是立即数 |

| 格式 | 布局（低 t0 → 高 t19） |
|---|---|
| **R** | `op(3)` + `rd(4)` + `funct(2)` + `rs1(4)` + `rs2(4)` + `funct2(3)` = 20 |
| **I** | `op(3)` + `rd(4)` + `funct(2)` + `rs1(4)` + `imm[6:0](7)`（t13..t19） |
| **S / B** | `op(3)` + `imm[3:0](4)`（t3..t6，复用 rd）+ `funct(2)` + `rs1(4)` + `rs2(4)` + `imm[6:4](3)`（t17..t19） |
| **U / J** | `op(3)` + `rd(4)` + `imm[12:0](13)`（t7..t19） |

**勘误**：粘贴草稿写成 S/B `imm_lo(2) + ... + imm_hi(5)`，与实现不符。`isa.py:enc_S` 明确：
`lo_i = imm7 % 3^4 -> t3..t6`，`hi_i = imm7 // 3^4 -> t17..t19`；`decode_one` 用 `hi*81+lo` 还原。B 型**不做 RISC-V 式立即数打乱**，与 S 型同布局（7-trit 立即数整体按低 4 + 高 3 切开）。

字段宽度约束：`rd/rs1/rs2` 字段 4 trit 编码范围 0..80，当前仅 0..31 是合法寄存器；32..80 保留（见 §2.4）。

### 2.3 立即数语义

| 型 | 宽度 | 有符号范围（3 补码） | 单位/用途 |
|---|---|---|---|
| I | 7 trit | [-1093, +1093] | load/store 偏移、ELUI 类立即数；**tryte** |
| S | 7 trit | [-1093, +1093] | store 偏移；**tryte** |
| B | 7 trit | [-1093, +1093] | 分支目标：**槽制下为指令槽偏移**；TRV2 流制下为 tryte delta |
| U | 13 trit | [-797161, +797161] | 高位立即数；`imm_raw × 3^7`（模 3^40） |
| J | 13 trit | [-797161, +797161] | 跳转目标：**槽制下为指令槽偏移**；TRV2 流制下为 tryte delta |

- **I/S 型**：符号扩展到 XLEN（3 补码）；负载/存储地址 = `rs1 + imm`（tryte 地址，按模 3^40 存回寄存器）。
- **B/J 型**：在槽制中立即数是**指令槽数**（`pc = old_pc + 4 × sign_extend(imm)`），不是 tryte 数；TRV2 流制因指令宽度可变，立即数已经改写为 **tryte delta**（`pc = old_pc + sign_extend(imm)`）。迁移函数 `isa.migrate_*` 负责 slot delta → tryte delta 换算。草稿把 B/J 一概写成“以 tryte 为单位”与本实现不符。
- **U 型**：`LUI rd = (imm_raw × 3^7) mod 3^40`；`AUIPC rd = (old_pc + imm_raw × 3^7) mod 3^40`（`imm_raw` 是 13-trit 无符号位模式，不先做符号扩展；见 `vm/c/vm.c:2007-2008`、`vm/py/vm.py` LUI/AUIPC 分支）。
- **JALR**：目标 = `(rs1 + imm)`（tryte 地址）。槽制向下取整到 4 tryte；流制要求目标为指令起点，未命中则停机。汇编器/VM 当前无“IALIGN=1 tryte 完全不取整”的方案 A（见 §2.1、F6）。
- 立即数越界：编码/汇编器（`isa._imm_bits`、`isa.py` 的 `imm7ok/imm13ok`）按 3 补码范围校验并报错，不静默取模（实现口径见设计文档 §11.2）。

### 2.4 非法指令、保留与 x0

**已实现（源码实证）**：
- 未定义 `(opcode, funct[, funct2])` 组合：`decode_one` 返回 `OP_ILLEGAL`，执行时 `take_trap(CAUSE_ILLEGAL=2)`（`vm/c/vm.c:335, 2022`；PyVM 同样 `_take_trap(isa.CAUSE_ILLEGAL)`）。
- opcode 24/25 当前未分配（非法指令）；opcode 26 = 长指令前缀（ADR-63；20-trit 单字不是完整指令，取指器需配对高半字或流读 8 tryte 后 decode_long）。
- `rd` 作为寄存器的 R/I/U/J 型：`rd > 31` → `OP_ILLEGAL`（`vm/c/vm.c:338-342`，ADR-35 补口）；PyVM 同样以 `_RD_NONREG` 豁免 S/B 后检查 `rd >= 32`（`vm/py/vm.py:771-779`）。
- `x0` 硬连 0：C VM 每步末 `v->reg[0]=0`（`vm/c/vm.c:2025`）；PyVM 每步末 `self.regs[0]=0`（`vm/py/vm.py:1135-1136`）。

**与草稿的偏差/缺口（待补实现或待裁决）**：
- **D-07 合法寄存器字段检查（已实现，2027-01-01）**：CVM 与 PyVM 均按指令格式检查合法寄存器字段；R 检查 `rd/rs1/rs2`，I 检查 `rd/rs1`，S/B 检查 `rs1/rs2`，U/J 检查 `rd`；落在 32..80 触发 `CAUSE_ILLEGAL_INSTRUCTION`。I 的 `rs2`、S/B 的 `rd`、U/J 的 `rs1/rs2` 是立即数片段；`CSR?I` 的 `rs1` 是 uimm；`ECALL/EBREAK/FENCE/MRET/WFI` 不使用 rs1 寄存器，均不按寄存器检查（`CSR?I` uimm=40 正例已锁）。回归：`tests/vm_illegal_d07.py`（33 PASS）。
- **TC 无效子格式 6/7/8（已实现，2027-01-01）**：CVM 在 `decode_one` 的 TC 路径、PyVM 在 `step` 的 TC 分支对 `subformat > 5` 触发 `CAUSE_ILLEGAL_INSTRUCTION`；sf 0..5 语义不变。回归：`tests/vm_illegal_d07.py`（33 PASS）。
- 草稿写“opcode 17 待核查（保留）”：实际 opcode 17 = **PRIV**（`MRET/WFI`，`isa.py` INST 表）；已实现。

---

## 3. 寄存器模型

### 3.1 通用寄存器（32 个，`XLEN=40` trit）

| 寄存器 | ABI 名 | 角色 | 保存方 |
|---|---|---|---|
| `x0` | `zero` | 恒 0（读 0；**写忽略**） | — |
| `x1` | `ra` | 返回地址 | Caller |
| `x2` | `sp` | 栈指针 | Callee |
| `x3` | `gp` | 全局指针 | — |
| `x4` | `tp` | 线程指针 | — |
| `x5`–`x7` | `t0`–`t2` | 临时 | Caller |
| `x8` | `s0`/`fp` | 保存 / 帧指针 | Callee |
| `x9` | `s1` | 保存 | Callee |
| `x10`–`x17` | `a0`–`a7` | 参数 / 返回值 | Caller |
| `x18`–`x27` | `s2`–`s11` | 保存 | Callee |
| `x28`–`x31` | `t3`–`t6` | 临时 | Caller |

- 编号与别名对齐 RISC-V x0–x31（`isa/isa.py`、`vm/py/vm.py` 头注）。
- 寄存器宽度 = XLEN = **40 trit**；`x0` 写忽略已实现（见 §2.4）。
- `rd/rs1/rs2` 的 32..80 保留：规范目标为非法指令；D-07 已于 2027-01-01 由 CVM/PyVM 共同修复（按格式校验，见 §2.4；`tests/vm_illegal_d07.py` 33 PASS）。
- 另有浮点寄存器文件 `f0..f31`（`v->freg[32]`，存 TF40/TF20 raw）；浮点指令的 rd/rs 字段解释为 freg（见 §6.3）。`NREG=32` 对 GPR；浮点寄存器边界检查现状与 GPR 同样未在 C VM 完整覆盖（待契约审查补）。

---

## 4. 算术与语义基础

### 4.1 三进制表示（`{0,1,2}` 非平衡 + 3 补码）

- 域：`Z / 3^n Z`，`n = XLEN`（当前 40）。
- 无符号范围：`[0, 3^n - 1]`；有符号（3 补码）范围：`[-HALF, +HALF]`，`HALF = (3^n - 1)/2`（n=40 时为 `6078832729528464400`）。
- **符号判定**：从 MSB 向下扫描，找第一个 **≠1** 的 trit：`0` → 非负；`2` → 负；全 `1` → `+HALF`（非负）。**没有单一符号位**。
- 取负：`-x ≡ 3^n - x (mod 3^n)`，即 3 补码词级取负；不是逐 trit 取反。
- 性质：`3^n` 为奇数，正负域完全对称；`INT_MIN = -HALF`，`-(-HALF) = +HALF`，**没有 2 补码式 `INT_MIN / -1` 溢出**。

### 4.2 三值逻辑（逐 trit）

对 `a,b ∈ {0,1,2}`：

| 指令/助记 | 语义 | 说明 |
|---|---|---|
| `AND` / `ANDI` | `min(a,b)` | 逐 trit 取小；≡ `TAND`/`TMIN` |
| `OR` / `ORI` | `max(a,b)` | 逐 trit 取大；≡ `TOR`/`TMAX` |
| `XOR` / `XORI` | `(a+b) mod 3` | 逐 trit 模 3 加（不是二进制按位异或） |
| `TMIN` / `TAND` | `min(a,b)` | opcode 11；两助记符同义编码 |
| `TMAX` / `TOR` | `max(a,b)` | opcode 11；两助记符同义编码 |
| `TNOT` | `2 - a` | 逐 trit Kleene 非：`0↔2, 1→1` |
| `TNEG` | **词级算术取负**：`-x mod 3^40` | **不是**逐 trit `(3-a) mod 3`；见下 |
| `TSEXT` | 取 rs1 低 5 trit 按 3 补码符号扩展到 XLEN | 便利指令 |

**勘误**：草稿 §4.2 把 `TNEG` 写成 `(3-a) mod 3` 逐 trit；源码是 `u(-s(reg[rs1]))`（`vm/c/vm.c:1985`），PyVM 同样。逐 trit `2-a` 的是 `TNOT`；草稿里列出的 `TXOR` 不是独立助记符，逐 trit 三值“异或/和”由基指令 `XOR/XORI` 承担。
`AND/OR/XOR` 与 RISC-V 二进制按位语义不同：例如 `5 & 3`（三进制逐 trit min）为 `3`，不是 1。

### 4.3 移位

| 指令 | 语义 | 说明（按当前实现） |
|---|---|---|
| `SLL` / `SLLI` | `x · 3^k mod 3^XLEN` | 左移；`sh>=XLEN` → 0 |
| `SRL` / `SRLI` | `floor(x / 3^k)`（无符号 word） | 逻辑右移；`sh>=XLEN` → 0 |
| `SRA` / `SRAI` | 有符号值 `÷ 3^k`，**向零截断** | `sh>=XLEN` → 0；**不是** floor，也**不是**符号填充 |

- 移位量：R 型取 `rs2 % 3^7 (=2187)`（即低 7 trit）；I 型取 7-trit 无符号立即数。
- 草稿把 `SRA` 写成 floor、`sh>=XLEN` 写“符号填充”，与实现不符（`vm/c/vm.c:sar3` 与 `vm/py/vm.py` 均向零截断、≥XLEN 返回 0）。`shift` 语义仍是“乘/除 3 的幂”，不是二进制 bit shift。
- 注意 `sar3` 与 `div` 使用同一套向零取整语义；`SRL` 对 raw word 做整数除法（floor）。

### 4.4 算术域（mod 3^n）

| 运算 | 语义 |
|---|---|
| `ADD/ADDI`、`SUB` | 模 3^n 加减 |
| `MUL` | 低 XLEN trit：`(a*b) mod 3^n` |
| `MULH` / `MULHSU` / `MULHU` | 有×有 / 有×无 / 无×无 的高 XLEN trit（按完整乘积除以 `3^n` 取高半，负数高半按 floor 口径；实现见 `mulh_hi`/`vm.py`） |
| `DIV` / `DIVU` | 有/无符号整除（向零截断） |
| `REM` / `REMU` | 对应余数（与被除数同号口径） |

- 算术指令**无溢出标志**；`ADD/SUB` 按模 3^n 回绕（无 OF）。
- **除零（重要）**：当前 C/Py VM 在 `DIV/DIVU/REM/REMU` 除数为 0 时**不按 RISC-V 返回 `-1`/被除数**，而是打印 `[div0]` 诊断、置 `exit_code=136`（POSIX 128+SIGFPE 惯例）并停机（`vm/c/vm.c:1860-1875`、`vm/py/vm.py:814-832`，注释 0.1.1b 拍板）。草稿 §4.4/F8 的 RISC-V 对齐规则**未实现**；是否改为 RISC-V 语义是契约变更，需拍板（当前以 halt 136 为准）。

### 4.5 访存宽度（与二进制不同）

| 指令 | 宽度（trit / tryte） | 扩展 | 说明 |
|---|---|---|---|
| `LB` | 5 trit（1 tryte） | 3 补码符号扩展（半阈值 121） | 有符号 char |
| `LH` | 10 trit（2 tryte） | 符号扩展（半阈值 29524） | 有符号半字 |
| `LW4` | 20 trit（4 tryte） | 符号扩展（半阈值 1743392200） | `__tint2` 32-bit 量级档（私有） |
| `LW` | 40 trit（8 tryte） | **无扩展**（全字 raw） | 40-trit 整字 |
| `LBU` | 5 trit | 零扩展 | 无符号 char（plain char 用语） |
| `LHU` | 10 trit | 零扩展 | 无符号半字 |
| `LWU` | — | — | **不存在**（`isa.INST` 无此指令；草稿误列） |
| `SB`/`SH`/`SW4`/`SW` | 1/2/4/8 tryte | 写低对应宽度 | store |

- 宽度单位是 tryte/trit，**不是 8/16/32/64 bit**；`LW4` 是 TriRV 私有的 20-trit 窄访存，`LW` 是完整 XLEN 字。
- **对齐**：当前 VM **不检查** load/store 对齐；`load_word_nl` 直接按 tryte 组装（`vm/c/vm.c:1214` 起），无 `LOAD/STORE_MISALIGNED` 陷阱。草稿把“未对齐 → `CAUSE_LOAD_MISALIGNED/STORE_MISALIGNED`”写成现行规范，**未实现**；`LB/LH` 的对齐约束草案本身也前后矛盾（先列 1/2 B 对齐、后又写可自由对齐）。D-08 裁定：v1.0 维持现行（不报 misaligned 异常）；新增异常作为 v2.0 讨论。
- 内存地址按 tryte 编址；容器层每 tryte 占 1 字节（合法 0..242）；空洞读归一化见 §6.6/§9.2。

---

## 5. 基础整数指令集 TI（43 条）

`TI` = RV32I v2.1.0 的 40 个同名指令（`LUI/AUIPC/JAL/JALR/.../ECALL/EBREAK`）+ `LW4/SW4`（私有窄访存）+ `FENCE.I`（Zifencei） = **43 条编码**。

> 注：TI 的这 43 条与 RISC-V 的**名字/角色**对应不表示语义一一等价；`AND/OR/XOR`、移位、访存宽度、`LW` 等按 §4 重新定义。

### 5.1 指令清单（按实际 opcode，修正草稿）

| opcode | 类别 | 指令（`isa.INST`） | 条数 |
|---|---|---|---|
| `0` | OP | `ADD, SUB, SLL, SLT, SLTU, XOR, SRL, SRA, OR, AND` | 10 |
| `1` | OP-IMM | `ADDI, SLTI, SLTIU, XORI, ORI, ANDI, SLLI, SRLI, SRAI` | 9 |
| `2` | LOAD | `LB, LH, LW, LBU, LHU, LW4` | 6 |
| `3` | STORE | `SB, SH, SW, SW4` | 4 |
| `4` | BRANCH | `BEQ, BNE, BLT, BGE, BLTU, BGEU` | 6 |
| `5` | JAL | `JAL` | 1 |
| `6` | JALR | `JALR` | 1 |
| `7` | LUI | `LUI` | 1 |
| `8` | AUIPC | `AUIPC` | 1 |
| `9` | SYSTEM | `ECALL, EBREAK` + 6 条 Zicsr 高区别名（见 §6.4） | 2 (+6) |
| `10` | FENCE | `FENCE, FENCE.I` | 2 |

- 43 计数 = 10+9+6+4+6+1+1+1+1+2+2（不含 6 条高区 Zicsr 别名，后者计入 Zicsr）。
- **草稿的 opcode 表错误**：把 LOAD 写到 0、MISC-MEM 写到 1……实际 opcode 0 是 OP、1 是 OP-IMM、2 是 LOAD、3 是 STORE、4 是 BRANCH、5 JAL、6 JALR、7 LUI、8 AUIPC、9 SYSTEM、10 FENCE。本表以 `isa.py` 为准。
- 相对 RV32I 的缺项：`FENCE.TSO`、`PAUSE`（草稿称“缺项”正确；当前 `isa.INST` 无这两个名字）。`FENCE`/`FENCE.I` 在统一内存 VM 中均为 NOP（`vm/c/vm.c:2020-2021`、`vm/py/vm.py:1072-1073`）。
- 草稿列表中的 `LWU` 不存在，已删；`LWU` 若未来加入需占 LOAD funct 空位并另行实现，不属于 v1.0 当前契约。

---

## 6. 扩展指令集

### 6.1 TM（乘除，8 条，opcode 13/14/15）

`MUL, MULH, MULHSU, MULHU`（13）、`DIV, DIVU`（14）、`REM, REMU`（15）。
语义见 §4.4；除零按当前 VM 停机 exit 136（不是 RISC-V 结果值）。无 `*W` 指令（单档 40-trit 宽度）。

### 6.2 TA（原子，11 条，opcode 18）

`LRW, SCW, AMOADD, AMOSWAP, AMOAND, AMOOR, AMOXOR, AMOMIN, AMOMAX, AMOMINU, AMOMAXU`（共 11 条）。

- 当前实现为单 40-trit 字宽，无 `.W/.D` 区分；`LRW/SCW` 是 RISC-V `LR.W/SC.W` 角色的三进制命名。
- **已补齐** `AMOMINU/AMOMAXU`（2027-01-01；有符号 min/max 与无符号 min/max 各两条），A 扩展现为完整 11 条；回归 `tests/vm_amo_extra.py` 6 PASS。
- **`aq/rl` 内存序位**：`isa.INST` 的 A 指令只用 `funct/funct2` 选操作（`LRW` funct2=0、`SCW` funct2=1、AMO funct2=0..8），**没有 aq/rl 字段实现**；VM 用共享内存锁/版本号实现单核/AMP 保留语义（`vm/c/vm.c:1447`、`vm/py/vm.py` `lr_valid`），没有 RISC-V A 的 aq/rl 内存序语义。D-09 裁定：v1.0 明确记录“单核——`aq/rl` 未实现”；多核版本再实现（草稿 §6.2 的“必须按 RISC-V A 定义”不作为 v1.0 要求）。

### 6.3 TF（三进制浮点：短指令 23 条 + 长指令 FMA 8 条；opcode 19/20/21/26）

格式（**非 IEEE 754**；取自 `float/float.h` 与 `vm/c/vm.c`）：

| 格式 | `s + e + m` | 指数偏置 | 最大指数域 | 备注 |
|---|---|---|---|---|
| **TF20**（`.S` 档） | `1 + 5 + 14`（20 trit） | 121 | 242 | 尾数 14 trit（约 22.19 bit） |
| **TF40**（默认档） | `1 + 10 + 29`（40 trit） | 29524 | 59048 | 尾数 29 trit（约 45.97 bit） |

- **符号 trit（勘误）**：实现为 `s = 0` 正、`s = 1` 负（`tf_dec`: `v.sign = p.s ? -1 : 1`，`tf_compose`/`tf_from_i128` 只产生 0/1）。`s=2` 不会被写编码产生，但解码按负处理（非规范/未定义行为）；**不是**草稿写的“0 正 / 2 负 / 1 保留用于 ±0, ±Inf, NaN”。
- **特殊值**：`±0` 用 `E=0, M=0`（sign 区分正负）；`±Inf` 用 `E=max_exp, M=0`；`NaN` 用 `E=max_exp, M≠0`（`QNAN=INF_POS+1`）。见 `tf40_init/tf20_init/tf_dec`。
- **尾数**：规格化尾数 M ∈ `[3^(m-1), 3^m)`，首位（1 或 2）**显式存储**（无隐藏位）。这符合草稿这一点。
- 浮点指令：`FADD/FSUB/FMUL/FDIV/FSQRT`（19；无后缀为 TF40，`.S` 为 TF20）、`FLW/FSW`（20；存在 `.S` 编码，但 VM 只做 raw 搬运、两档共用 `load_word`/`store_word` 40-trit 路径，档位由后续算术指令解释；`vm/py/vm.py:1074-1076` 注释）、`FCVT.W`、`FCVT.F`、`FCVT.W.T`（RTZ）、`FEQ/FLT/FLE`（21；`.S` 为 TF20 档）。短指令共 23 条编码。
- **FMA 长指令（ADR-63，2027-01-02 已实现）**：`FMADD/FMSUB/FNMSUB/FNMADD` 的 `.TF20/.TF40` 共 8 条，opcode 26（class 0）40 trit：`op(3)=26 + class(3)=0 + rd/rs1/rs2/rs3(16) + var(2) + rm(2) + prec(1) + reserved(13)`；`var` 0/1/2/3 = FMADD/FMSUB/FNMSUB/FNMADD，`rm` 0..4 = RNE/RTZ/RDN/RUP/RMM，`prec` 0/1 = TF20/TF40；保留字段、保留 var/rm/prec、寄存器字段≥32 均为非法指令。精确 4 寄存器 FMA、单次舍入，语义/边界见 [ADR-63](../ADR-63-long-prefix-fma.md)；C 编译器 `.trvo`/ITAB 对象输入同样支持（fmt=6，双槽）；回归 `tests/fma_e2e.py` 114 PASS（PyVM/CVM 逐位 + C 编译器对象输入）。
- **缺失（未实现/排期）**：`FMIN/FMAX`、`FSGNJ*`、`FCLASS`、`FMV*`、无符号 `FCVT`、`fcsr/fflags/frm` 舍入模式与异常标志。
- 草稿中的 `1+7+32` 是候选 ADR-03（提高尾数精度、缩短指数），**不是当前实现**；现行冻结参数为 `1+10+29`（ADR-01 v2）。

### 6.4 Zicsr（12 条编码）与 PRIV（2 条，opcode 17）

| 类别 | 指令 | 编码 |
|---|---|---|
| Zicsr 低区 | `CSRRW, CSRRS, CSRRC, CSRRWI, CSRRSI, CSRRCI` | opcode **16**，6 条 |
| Zicsr 高区 | `CSRRW.H, CSRRS.H, CSRRC.H, CSRRWI.H, CSRRSI.H, CSRRCI.H` | opcode **9**，funct 2..7；CSR 地址 = imm7 + 2187 |
| PRIV | `MRET, WFI` | opcode **17**，funct 0/1 |
| SYSTEM | `ECALL, EBREAK` | opcode **9**，funct 0/1 |

- **勘误**：草稿 §6.4 把 `MRET/WFI` 写在“opcode 9 funct 0–1”；实际 opcode 9 funct 0/1 是 `ECALL/EBREAK`，`MRET/WFI` 是 **opcode 17**（`isa.py:154`）。草稿 §2.4 的“17 待核查”已由此解决。
- **操作数序**：当前汇编器/VM 为 `CSRRW rd, rs1, csr`（CSR 号在第三个操作数），与 RISC-V `CSRRW rd, csr, rs1` **相反**（`isa/asm.py` CSR 分支、设计文档 §11.2/ADR-08 既有拍板）。F7 保留现状；a v2 若统一需另立 ADR。
- **CSR 地址空间（ADR-64）**：低区 `0..2186`（opcode 16 imm7）；高区 `2187..4373`（opcode 9 funct 2..7，imm = addr − 2187），原始编码域合计 `4374=2×3^7=6×729`。按 4320D 拓扑：6 个结构轴，每轴 `6!=720` 个有效信息轨道（轴内偏移 `0..719`），轴内偏移 `720..728` 共 `6×9=54` 个 ECC 拓扑冗余（`|(C₃)³⋊C₂|`）非法；**有效地址 4320 个**（`6×720=729×6−54`）。该 4320 是原生三进制 ISA 语义层口径，不是 2b/t 物理层位宽/常量；2b/t 硬核（16-bit 串中合法三进制 `3^8=6561`，含 `11` 的 58975 个非法）与 2b/t 软核（当前 VM 不建模 2b/t）见 [ADR-64](../ADR-64-csr-4320-topology.md) 与 §1.2。当前实现 `csr_op` 对高区做归一化，并在双 VM 对 54 个空洞触发 `CAUSE_ILLEGAL`；汇编器/C 编译器对象输入同样拒绝空洞与域外地址。
- 当前实现的 CSR 清单见 §9.1；`misa` 已在 2027-01-01 按 D-06 补齐（0x301，只读扩展发现）。

### 6.5 TT（三值逻辑，7 条，opcode 11）

`TMIN, TMAX, TNOT, TAND, TOR, TNEG, TSEXT`。语义见 §4.2。
- `TSEXT` 取 rs1 低 5 trit 符号扩展到 XLEN；`TNEG` 是词级 3 补码取负。
- `TMIN` 与 `TAND`、`TMAX` 与 `TOR` 语义相同但**独立编码/助记符**（保留两条路径）。
- 草稿里的 `TXOR` 不是独立指令（见 §4.2 勘误）。

### 6.6 T-PACK（2 条，opcode 12）与 T-LIT（3 条，opcode 22）

- `TPACK, TUNPACK`：方案 C 的 5-trit ↔ 1-byte 编码。精确语义（`vm/c/vm.c:1988-1989`，与 [ternary-abi-minimal.md](../archive/abi/ternary-abi-minimal.md) §2 一致）：
  - `TPACK`：取 `rs1` 的低 5 trit 组成 `bn ∈ [0,242]`，输出 `byte = ((bn*256 + 242) / 243) mod 256`（整数除法）。
  - `TUNPACK`：取 `rs1` 的低 8 bit，循环 `b*=3; t_i = b>>8; b&=0xFF` 得 5 个三进制数字并合成 5-trit 值。
  - **值与空洞**：TPACK 的像集有 243 个字节，其中包含 13 个 **≥243** 的字节；补集 13 个空洞字节为 `[1,20,40,60,79,99,119,138,158,178,197,217,237]`（与文档 D1 记录一致）。TUNPACK 对 0..255 全部有定义（256 输入压到 243 值，空洞字节产生重复值），**当前不 trap**。
  - **草稿“非法字节 243..255 必须触发陷阱”与现行实现/ADR-40 冲突**：现行 ADR-40 D1/D2 规定写路径规范化、读路径逐 tryte `%243`（不 trap）；`TRV_AUDIT_CANONICAL` 审计构建才在读到 243..255 时 exit 125。D-04 裁定：v1.0 冻结 ADR-40（写规范化、读逐 tryte `%243`、不 trap；审计构建 exit125）；F9/F10 的 trap 要求移 v2.0 讨论。
- `LIT0/LIT1/LIT2`：Post 文字运算 `x^a`（a=0,1,2；逐 trit 循环），opcode 22，funct=a；实现见 `vm/c/vm.c`/`vm/py/vm.py`。
- 草稿的 `T-PACK` 条目还须明确：`TPACK` 输出可落到 243..255 而内存 tryte 仅允许 0..242——**两层的边界关系需要额外定义**，不可用一句“非法字节 trap”掩盖（见契约审查 CR-17）。

---

## 7. 压缩指令 TC（opcode 23）

| 项 | 值 |
|---|---|
| 逻辑长度 | 15 trit |
| 流制宽度（TRV2） | 3 tryte（首 tryte `%27 >= 23` 判宽） |
| 槽制形态（TRV1） | 20-trit 槽（高 5 trit 零填充，仍占 4 tryte 槽） |
| opcode | 23 |
| 子格式 | `C-ADDI(0), C-LWs(1), C-SWs(2), C-BEQ(3), C-BNE(4), C-J(5)`（6 个） |
| 寄存器窗口 | `t0,t1,t2,s0,s1,a0,a1,a2`（`isa.C_REGS=(5,6,7,8,9,10,11,12)`） |

- 语义（按 `isa.py` / `vm/py/vm.py:_exec_c` / `vm/c/vm.c` OP_TC）：
  - `C-ADDI`：窗口内双寄存器 ADDI，imm4 为 4-trit 3 补码（±40）。
  - `C-LWs`/`C-SWs`：以 `s0` 为基址的帧相对装载/存储（off7）。
  - `C-BEQ`/`C-BNE`：窗口寄存器与零比较，imm7 分支。
  - `C-J`：sf5，`t5=link`（0=J 不写回，1=JAL 写 x1）；imm9 为 9-trit 3 补码（±9841）；槽制单位槽距，流制单位 tryte delta；链接地址为下一条指令起点（流制 3、槽制 4 tryte）。
- **无效子格式 6/7/8**：D-07 已于 2027-01-01 修复；CVM/PyVM 对 sf 6..8 触发 `CAUSE_ILLEGAL_INSTRUCTION`（`tests/vm_illegal_d07.py` 33 PASS），sf 0..5 行为不变。
- **JALR 与 IALIGN**：TC 与全宽混排时流制步长 3/4 tryte；当前流制 JALR 要求精确命中指令起点（未命中停机），槽制向下取整到 4。D-03 裁定 v1.0 冻结现行；**12-tryte 取指/译码包是 TRV2 的可选契约（opt-in；4 TC 或 3 TI，不混用），不是 4/3 混合指令的数学必然；槽制不适用**；方案 A（IALIGN=1 tryte、不取整）作为 v2.0 讨论（Python `isa.pack_stream(require_12tryte=True)` 已实现可选包校验；C `TRV_PACK12=1` 为纯 TI 包，`TRV_PACK12=1`+`TRV_COMPACT=1` 为纯 TI/纯 TC 包混合流，包内不混用；G-06 已实现）。

### 7.1 TC 12-tryte 对齐包的算术与实现边界（D-03 核对注记）

- **逻辑/流制宽度**：TI = 20 trit = 4 tryte；TC = 15 trit = 3 tryte；`LCM(4,3)=12 tryte=60 trit`；`12 = 3×4 = 4×3`。Nonnegative integer solutions of `4a+3b=12` are only `(3,0)` (3 TI) and `(0,4)` (4 TC)。
- **24 tryte**：`4a+3b=24` 有多组解 `(6,0),(3,4),(0,8)`（3 TI + 4 TC = 12+12=24 tryte）；混合包需 24 tryte 或更宽。
- **P=7/14 的澄清**：`4a+3b=7` 有 `(1,1)`，`4a+3b=14` 有 `(2,2)`——它们是**混合**包且不是 4 与 3 的公共倍数。D-03 的“12-tryte 只能全 TI 或全 TC”依赖“包边界取 4/3 的公共倍数、且同包不混用”的假设；不能把“7 无解”当作唯一性证明。
- **工程契约 ≠ 数学必然**：12-tryte 包是 **TRV2 的可选（opt-in）取指/译码包契约**，目的是固定步长切片/边界对齐；`4a+3b=7`、`24` 有混合解，说明 4/3 变长指令本身不强迫 12。未启用该契约时，TRV2 按每条 3/4 tryte 顺序流支持 TI/TC 混合；启用该契约时才要求每包 4 TC 或 3 TI（不混合）；槽制不适用。
- **槽制实际形态（重要）**：TRV1 槽制里 TC 存为 20-trit 槽（高 5 trit 零填充，`isa.encode_c_word`），**占 4 tryte 槽**。因此 `4×15-trit=3×20-trit` 与“4 条 TC=12 tryte”只适用于**逻辑/TRV2 流制**。**12-tryte 对齐包 = 流制专属**：槽制所有指令统一 4-tryte 槽，不存在 3/4 混合对齐问题，**不需要** 12-tryte 包（“槽制 12-tryte 包”不是规范要求）。跨口径换算仍由 TRV1→TRV2 迁移器负责。
- **槽制 TC 的压缩收益与 D-13（已拍板 A，2027-01-01）**：槽制下 TC 与 TI 同样占 4 tryte（TC 为 15 trit 内容 + 5 trit 零填充），**无压缩收益**。**D-13 选 A**：槽制下 TC 保留（语法兼容，不破坏 `isa.encode_c_word`），规范明确“槽制无压缩，仅语法兼容”；**编译器推荐槽制输出 TI、流制输出 TC**（这是推荐策略，不是 v1.0 强制禁止/改用）。B（禁用 TC）/C（保留但编译器避免）不采用。当前编译器行为未改（本轮纯 docs）。
- **JALR/PC 对齐**：当前槽制 JALR 取整到 4 tryte；流制要求精确命中指令起点（未命中停机）；D-03 最终判决为“冻结现行”。原讨论稿 §四表格“槽制 JALR 取整到 12-tryte 包边界（不是 4 tryte）”与同文 §五/D-03 最终句冲突；**本规范不采用该句**，若要把槽制 JALR/PC 改为 12-tryte 包边界，须另立 ADR/改判并改 VM/编译器/测试。
- **实现状态**：默认 `isa.pack_stream`/`write_trv2` 仍按每条 3/4 tryte 顺序打包（支持混合流）；Python `isa.pack_stream(..., require_12tryte=True)` 已实现可选 12-tryte 包校验（每包必须 3 TI 或 4 TC、混合/残余拒绝）；C 编译器 `TRV_PACK12=1` 已实现 opt-in 纯 TI 模式（关闭 TC、尾部 NOP 补齐到 3 槽/12-tryte 包）；`TRV_PACK12=1`+`TRV_COMPACT=1` 已实现纯 TC 包与纯 TI/纯 TC 包混合流（DP 选 4 连 TC 槽为 4-TC 包，其余 TC 槽展开为等义全宽 TI；包内不混用，`tests/tc_pack12.py` 32 PASS）。G-06 已实现；包边界不改变分支目标语义（目标仍须指令起点；无额外包边界限制，后续 ADR 可扩展）。

---

## 8. 特权架构（当前实现：M + U）

### 8.1 特权级与现行边界

| 级 | 编码 | 说明 |
|---|---|---|
| U | 0 | 用户态 |
| M | 3 | 机器态（复位为 M） |

- 当前实现仅 **M + U**；**没有** S 态、H 虚拟化、页表、PMP、异常委托（`vm/c/vm.c:393` 注释 `0=U, 3=M；复位为 M`；`take_trap` 写入 M，`MRET` 从 `mstatus.MPP` 返回）。ADR-24（`docs/DECISIONS.md`）明确“特权态止于 M 态与 U 态，不做 S 态与 PMP；RVV 向量不立项”。
- 特权架构规范 v1.0 已按 D-01 成文：[`trirv-privileged-spec-v1.0.md`](../trirv-privileged-spec-v1.0.md)。D-01 裁定：规范列出完整特权架构（M/U/S/H、H 扩展、PMP、AIA、Smepmp、Sstc、Svnapot、Svpbmt、Smstateen、Sscofpmf、Smrnmi、Sdext、Sdtrig、SBI），但 **v1.0 实现范围仍为 M/U-only（ADR-24 维持）**；S/H/PMP/AIA 等为 v2.0 目标，当前代码未实现，**不得**写成已实现。

### 8.2 异常、中断与 syscall

- `ECALL`（opcode 9 funct=0）：
  - M 态：直接进入 VM 的 `syscall_vm`（视为宿主的 syscall ABI，**不改变特权级/不写 mepc/mcause**），返回值写 a0；syscall 号按 `ternary-abi-minimal.md` §6 为 `a7`、参数 `a0–a5`、返回值 `a0`。
  - U 态：`take_trap(CAUSE_ECALL_U=11)`，进入 M 态。
- `EBREAK`（opcode 9 funct=1）：`take_trap(CAUSE_BREAKPOINT=3)`。
- `MRET`（opcode 17 funct=0）：按 `mstatus.MPP` 恢复特权级、`MIE<-MPIE`、`MPIE<-1`、`MPP<-U`，`pc<-mepc`（`vm/c/vm.c:mret`）。
- `WFI`（opcode 17 funct=1）：提示/空操作（中断在步末检查）。
- 中断：`mtimer` 与 `mipi/MSI` 通过“机器态中断顶位”表示：当前 `CAUSE_MTIMER=(1<<63)|7`、`CAUSE_MSI=(1<<63)|3`（`isa/isa.py:107-108`、`vm/c/vm.c:79-85`）。这是**二进制位布局**，不是纯 trit 表示；D-02 冻结现行位布局（`CAUSE_INT_FLAG=2×3^39` 等纯 trit 方案移 ADR-60/原称 ADR-26 待议）。
- `take_trap`：保存 `mepc`、`mcause`、`mtval`，`mstatus.MPP` 存旧特权级并进入 M（`vm/c/vm.c:1097` 起）；`mtvec` 支持 direct/vectored（见 `docs/DECISIONS.md` ADR-24 批次 5；以当前代码为准）。
- **无** S 态/委托；无 `CAUSE_ECALL_M`（M 态 ECALL 不进 trap）；无 misaligned 异常；无 illegal-tryte/illegal-2bt 异常。
- **对草稿的纠正**：草稿 §8.1 把 syscall 说成“普通函数调用（blob 在地址 20，JAL 进入）——不是特权切换”。这混淆了 ISA 的 ECALL 与特定自举 ABI：`P0-1-binary-c-model` 中“JAL → 20（blob）/ECALL pc=48”是 **tri-tcc 二进制 C 自举的保留符号/存根约定**（`__tri_syscall` 经保留符号优先解析），不是通用 ISA 的 syscall 定义。ISA 的合法入口是 `ECALL`（M 态直连 VM syscall，U 态 trap）。见契约审查 CR-23。

---

## 9. CSR 与异常

### 9.1 当前实现的 CSR（按源码）

| CSR | 地址 | 状态/说明 |
|---|---|---|
| `mstatus` | `0x300` | 已实现；**二进制位布局**：`MIE=1<<3`、`MPIE=1<<4`、`MPP` 在 bits 11–12（`isa.py:102-104`、`vm/c/vm.c:76-78`） |
| `misa` | `0x301` | **已实现（D-06，2027-01-01）**：只读固定值；MXL bits[63:62]=1（TriRV40），扩展位按实现集合置位（`isa/misa.py`；写忽略） |
| `mie` | `0x304` | 已实现 |
| `mtvec` | `0x305` | 已实现 |
| `mscratch` | `0x340` | 已实现 |
| `mepc` | `0x341` | 已实现 |
| `mcause` | `0x342` | 已实现 |
| `mtval` | `0x343` | 已实现 |
| `mip` | `0x344` | 已实现（`MIP_MTIP=1<<7` 挂起定时器） |
| `mcycle` | `0xB00`（2816） | **已实现（D-05）**：可写标准计数器（读=`steps`+写入偏移；写设置偏移） |
| `minstret` | `0xB02`（2818） | **已实现（D-05）**：可写标准计数器（读=`steps`+写入偏移；写设置偏移） |
| `time` | `0xC01`（3073） | **已实现（D-05，只读）**：读=VM 步进钟；写忽略 |
| `cycle` | `0xC00`（3072） | **已实现（D-05，只读影子）**：读=`mcycle` 值；写忽略 |
| `instret` | `0xC02`（3074） | **已实现（D-05，只读影子）**：读=`minstret` 值；写忽略 |
| `mtime` | `0x1000`（4096，私有过渡） | **D-05 已迁出 0xB01**：只读指令步进钟；另有 ACLINT MMIO `0x10000000`（40-trit 平台适配） |
| `mtimecmp` | `0x1001`（4097，私有过渡） | **D-05 已迁出 0xB02**：deadline；触发后解除武装；另有 ACLINT MMIO `0x10001000`（40-trit 平台适配） |
| `mhartid` | `0xF14` | **已实现**：只读核号（高区访问，`csr_op` 特判）；草稿“缺失 mhartid”错误 |

- **缺失（当前未实现）**：`mvendorid`、`marchid`、`mimpid`、`stimecmp`、`vstimecmp`、`menvcfg/henvcfg`、`fflags/frm/fcsr` 等。草稿 §9.1 把 `mhartid` 列入缺失应更正；`misa` 已按 D-06 补齐（`tests/vm_misa.py` 21 PASS）；`mcycle/minstret` 已按 D-05 实现可写计数器、`time` 只读（`tests/vm_csr_d05.py` 27 PASS）。
- **`0xB02` 冲突（已按 D-05 迁移）**：RISC-V 标准 `mcycle=0xB00`、`minstret=0xB02`、`time=0xC01`；代码已把 `mtime/mtimecmp` 迁到私有过渡区 `0x1000/0x1001`，`0xB02` 归还 `minstret`；`tests/vm_csr_d05.py` 27 PASS、`tests/vm_aclint_d05.py` 9 PASS。ACLINT MTIMER MMIO 已按 VM 平台 40-trit 适配实现（`isa/platform.py`：MTIME=0x10000000、MTIMECMP=0x10001000；`tests/vm_aclint_d05.py` 9 PASS）；标准 64-bit ACLINT 宽度未实现。
- 草稿 §9.1 的“`CSR 地址空间 2×2187=4374 > 4096` 可容纳全部标准 CSR”在 ADR-64 后修正为：原始编码域 4374，减去 54 个 ECC 拓扑冗余后 **4320 个有效地址**；标准 RISC-V 编号 `0..4095` 全部不落空洞，保持原编号。但“可容纳”不等于“已实现”或“不冲突”（编号与标准语义仍须对齐）。
- **纯 trit CSR 切换（审核意见选项 A）**：D-02 裁定 v1.0 **维持现行二进制位布局**（`1<<3`、`(1<<63)|7`、`priv∈{0,3}`）；纯 trit CSR（含 `CAUSE_INT_FLAG=2×3^39`、2-trit priv 等）作为 ADR-60（原拟 ADR-26，编号冲突见该文件）待议；**未改 `vm.c`**（本轮纯 docs）。

### 9.2 异常码（`mcause`）

当前已实现/使用的值（`vm/c/vm.c:79-85`、`isa/isa.py:105-108`）：

| 值 | 含义 | 说明 |
|---|---|---|
| `2` | `CAUSE_ILLEGAL` | 非法 opcode/funct（以及 rd>31 等已实现检查） |
| `3` | `CAUSE_BREAKPOINT` | `EBREAK` |
| `11` | `CAUSE_ECALL_U` | U 态 `ECALL`（M 态直连 syscall，不产生此 trap） |
| `(1<<63)\|7` | 机器定时器中断 | `mtimer`，高位置 1（当前用二进制 bit63） |
| `(1<<63)\|3` | 机器软件中断 | `MSI`（AMP/mipi），高位置 1 |

- **草稿 §9.2 列出的 `CAUSE_ILLEGAL_TRYTE`、`CAUSE_ILLEGAL_2BT`、`CAUSE_LOAD_MISALIGNED`、`CAUSE_STORE_MISALIGNED`、`CAUSE_ECALL_M` 当前均未实现**；仅能作为规范目标/待补（D-04/D-07）。
- 读内存空洞（243..255）按 ADR-40 D2 逐 tryte `%243` 归一化，不是 trap；审计构建 `TRV_AUDIT_CANONICAL` 的 exit 125 是诊断停机，不是架构陷阱。D-04 裁定：v1.0 冻结 ADR-40；F9/F10 的“必须陷阱”作为 v2.0 讨论，不改现行 ABI。
- `DIV/REM` 除零是**VM 诊断停机（exit_code=136）**，不是 `mcause` 异常（§4.4）。

---

## 10. ABI（当前实现）

- **寄存器/调用约定**：见 §3.1；参数 `a0–a7`（栈传参规则见 [trirv-unified-memory-abi.md](trirv-unified-memory-abi.md) / `cc/cg` 帧布局）；返回值 `a0`（两返回值 `a0/a1`）。
- **栈方向**：当前编译器**栈向高地址生长**：prologue 先保存 `s0/ra`，`s0 = 旧 sp + 16`，然后 `sp += framesize`（`cc/cg/be_cg_hir.c:4109-4142`）；`framesize = 16 + ns*8 + spill + fspill + call_bytes`。草稿 §10 的“栈帧向下生长”与实现相反。
- **对齐**：草稿“`sp` 必须 8 tryte 对齐”**当前实现并不保证**。`framesize = 16 + ns*8 + spill + fspill + call_bytes`（`cc/cg/be_cg_hir.c:4130`）；其中 `spill` 是各 spilled 局部的 `type_size` 之和（`be_cg_hir.c:4074-4081`，可为 1 等非 8 倍数），因此帧大小可能不是 8 的倍数（实测 ASM 中可见 `ADDI sp, sp, 258`）。只有 VLA 运行时分配显式按 8 tryte 对齐（`cc/cg/be_cg_eval.c:2693`）。D-10 裁定：v1.0 冻结现行（栈向高地址；不强制 8 对齐；仅 VLA 显式 8 对齐）；改方向/对齐会破坏栈帧代码，作为 v2.0 讨论。
- **系统调用**：`ECALL`；M 态直连 `syscall_vm`；编号 `a7`、参数 `a0–a5`、返回 `a0`（Linux 号 + TriRV 5000/5010 扩展族，见 `docs/archive/abi/ternary-abi-minimal.md` §6）。
- **二进制互操作 ABI**（当前/既有记录）：`_BinChar` 2 tryte；`_BinInt(32)` 8 tryte；bootstrap 期 `_BinInt(63/64)` 按 `mod 2^63` 受限（ADR-01 v2 补充裁决）；完整 64 位走 TriRV80 是**规划**（未实现）；详见 [P0-1-binary-c-model.md](../P0-1-binary-c-model.md) 与 [trirv-octet-read-abi.md](trirv-octet-read-abi.md)。
- 草稿 §10 的“`_BinChar`/`_BinInt`”记录本身可保留，但“TriRV40 单字覆盖 uint64 的 65.91%”须按 §1.1 精确理解（值域容量比，不是精度/位覆盖）；“完整 64 位走 TriRV80”非现行实现。

---

## 11. 编码空间分配（当前冻结表，修正草稿）

| opcode | 类别 | 状态/实现 |
|---|---|---|
| `0` | OP | TI（10 条） |
| `1` | OP-IMM | TI（9 条） |
| `2` | LOAD | TI（6 条，含 LW4） |
| `3` | STORE | TI（4 条，含 SW4） |
| `4` | BRANCH | TI（6 条） |
| `5` | JAL | TI |
| `6` | JALR | TI |
| `7` | LUI | TI |
| `8` | AUIPC | TI |
| `9` | SYSTEM + Zicsr 高区 | ECALL/EBREAK + 6 条 `.H` 别名 |
| `10` | FENCE | FENCE, FENCE.I |
| `11` | T-LOGIC（TT） | 7 条私有 |
| `12` | T-PACK | 2 条私有 |
| `13` | M-EXT | MUL/MULH/MULHSU/MULHU |
| `14` | DIV-EXT | DIV/DIVU |
| `15` | REM-EXT | REM/REMU |
| `16` | ZICSR 低区 | 6 条 Zicsr |
| **`17`** | **PRIV** | **MRET/WFI（已实现；草稿“待核查”为误）** |
| `18` | ATOMIC | 11 条 |
| `19` | F-ARITH | 10 条编码（TF40 与 TF20 两档） |
| `20` | F-MEM/转换 | 7 条编码（FLW/FSW/FCVT） |
| `21` | F-CMP | 6 条编码 |
| `22` | T-LIT | 3 条私有 |
| `23` | TC（压缩） | 6 子格式；流制 3 tryte |
| `24`–`25` | 预留 | 当前未分配；TB/TV 保留 |
| `26` | LONG（长指令前缀） | ADR-63：class 0 = FMA 8 条（40 trit / 8 tryte，已实现）；class 1 大立即数/绝对地址冻结（语义未实现）；class 2–8 保留 |

- 24/25 仍为未实现保留（TB/TV）；26 已按 ADR-63 冻结为长指令前缀（class 0 FMA 已实现）；其余 class 语义未实现。
- 未使用的 funct/funct2 组合落入非法指令（当前 `decode_one` → `OP_ILLEGAL`）；已用的具体组合以 `isa.INST` 为准。
- `funct`/`funct2` 字段命名与 `isa.py` 一致；草稿的 `funct3/funct7` 只是宽度类比（2/3 trit），本表使用实际字段名。

---

## 12. 位宽家族与 Profile（**规划；当前仅 TriRV40 部分实现**）

> 下表登记用户 2027-01-01 给出的 7 个 Profile 规划（**不是当前实现/承诺**）；**2027-01-02 用户已批准 P0-1 并冻结 7 Profile 字段，下表已按批复同步**（40G 去 PMP、TF-core+FMA/TF-full 归 40A、20E/20-MCU nreg=16、20-MCU 为 20E 平台 Profile、80 nreg=32；24/25 保留，26 属 ADR-63）。状态按 `isa/isa.py`、`vm/c/vm.c`、`vm/py/vm.py`、`cc` 源码核对。当前实际实现只有 **TriRV40 的一部分**；**7 个 Profile 中 0 个完成软件+硬件验证**。
> **全局架构规划**：多硬件家族/Profile 的统一目标架构、编译器/VM/ISA/ABI 参数化与分阶段实施门见 [ADR-61](../ADR-61-multitarget-family-architecture.md)（提案/待批准）；本节现状表是 ADR-61 P0 的盘点输入。

| Profile | XLEN | 必需模块（规划） | 目标场景 | 当前状态（2027-01-01 源码核对） |
|---|---|---|---|---|
| **TriRV20E**（可选） | 20 | TI-E（16 GPR）+ TM + TT + T-PACK + T-LIT + TC + M/U（P0-1 D-1；PMP 后置 v2.0） | 极小面积 MCU/协处理器 | **规划（未实现）**；P0-1 D3/D-1 冻结 `nreg=16`、T-PACK/T-LIT/TC 加回 20E；PMP v2.0；当前无实现 |
| **TriRV20-MCU** | 20 | 20E ISA（TI-E + TM + TT + T-PACK + T-LIT + TC + M/U，nreg=16）+ 平台约定（中断/外设/ACLINT/Timer；不新增指令，不是新 ISA） | 32 位对标嵌入式 MCU | **规划（未实现）**；P0-1 D3/D-1：基于 20E 的平台 Profile，ISA 集合与 20E 相同；PMP v2.0；无 PMP 下 U-mode 不提供物理内存隔离保证；当前无实现 |
| **TriRV40G**（当前主线目标） | 40 | TI + TM + TA(11) + TF（TF-core + FMA 8 条）+ TT + T-PACK + T-LIT + TC + Zicsr + Zifencei + M/U | 64 位量级自举/裸机宿主 | **部分实现**；A=11 已补齐；P0-1：40G v1.0 **不含 PMP**（PMP/Smepmp 归 40A/v2.0）；必需 TF = TF-core + FMA 8 条，TF-full 缺项归 40A/v2.0；U-mode 为逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证；P1-0 @85deff6 软件基线未收口（见 [P1-0-baseline.md](P1-0-baseline.md)），不能声称完整 40G |
| **TriRV40A**（服务器/OS 主线） | 40 | TriRV40G + 6 态完整特权（HS/VS/VU/H）+ SvT26/32/38 + 64 PMP/Smepmp + ACLINT/Sstc/AIA + Smstateen + Zicntr/Zihpm/Sscofpmf + Sdext/Sdtrig + SBI + TB + TF-full | 类 Unix OS/虚拟化/服务器 | **规划（未实现）**；P0-1：承接 40G 的 PMP/Smepmp 与 TF-full（FSGNJ*/FMIN/FMAX/FCLASS/FMV*/无符号 FCVT/fcsr/fflags/frm），归 v2.0；当前 M/U-only，无 S/H/PMP/AIA/Sv*/TB/TF-full |
| **TriRV80** | 80 | TriRV40A 超集（80-trit satp/PTE 同构扩宽）+ 原生全 64 位覆盖 + TF80 | HPC/全 64-bit·128-bit 对标 | **规划（未实现）**；P0-1 D4 冻结 `nreg=32`；TB/TV/TF80 仅名称/字段/规划、v1.0 不分配 opcode/字段语义；无 80-trit XLEN、无 `TF80`/`TB`；当前 bootstrap `long long` 仅 `bin_mod(64)=2^63` 受限 |
| **TriRV320V** | 320（8×40） | TriRV40A/80 + TV（64 B base-243） | 512-bit 宽 SIMD 对标 | **规划（未实现）**；P0-1 D4：后置独立项目，TV 向量寄存器/指令格式另立 ADR；当前无 TV/向量/320-trit 支持 |
| **TriRV640V** | 640（16×40） | TriRV80 + TV（128 B base-243） | 1024-bit GPU/SIMT 对标 | **规划（未实现）**；P0-1 D4：后置独立项目，TV 向量寄存器/指令格式另立 ADR；当前无 TV/向量/640-trit 支持 |

**核对注记（必须保留）**：
- **7 家族均未完成“软件模拟 + 虚拟机 + 编译器”全验证**；当前唯一可用实现是 **TriRV40 的已实现子集**（不是完整 40G/40A）。上表是规划，任何 Profile 声明在实现/ADR/验证落地前不得当作承诺。
- **TriRV40G 范围（P0-1 已冻结）**：A=11/FMA/TC 已实现；PMP/Smepmp 与 TF-full（FSGNJ*/FMIN/FMAX/FCLASS/FMV*/无符号 FCVT/fcsr/fflags/frm）归 40A/v2.0，不再作为 40G v1.0 必需项；U-mode 是逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证；P1-0 @85deff6 仍有分类账（L3/Tier1，见 [P1-0-baseline.md](P1-0-baseline.md)），不得宣称完整 40G/验证通过。
- **TriRV20E 的 16 GPR/TI-E**、TriRV20-MCU 平台 Profile、TriRV80+ 的 80/320/640-trit 数据通路、TF80、TV、TB 均无代码；现有 ISA 编码/VM/编译器/ABI 都按 40-trit 写死。20E/20-MCU 均 `nreg=16`，ISA 集合相同（含 T-PACK/T-LIT/TC，D-1）；20-MCU 平台约定为中断/外设/ACLINT/Timer；PMP 后置 v2.0（D-2）；无 PMP 下 20-MCU 的 U-mode 是逻辑 U 态，不是物理内存隔离。
- **P0-1 D4 一致性：opcode 24/25/26**：24/25 保留给 TB/TV（v1.0 不分配）；**26 已分配给长指令前缀（FMA class 0，ADR-63），D4 不涉及 26**；TB/TV/TF80 在 v1.0 不分配 opcode/字段语义（使用前另立 ADR）。
- 本表补入原规范 §12 遗漏的 **TriRV320V**（原表仅写到 TriRV640V；现按 2027-01-01 用户规划表完整登记）。

### 12.1 编译器/VM 后端对 7 家族的支持现状（源码核对）

**结论：不支持 7 家族；只支持 TriRV40（部分指令/扩展）的一个固定目标。** 2027-01-01 P1-6 第一批已按 [ADR-61](../ADR-61-multitarget-family-architecture.md) D-61-F 建立 `isa/targets/`、`vm/core/`、`vm/py/`、`vm/c/`、`vm/targets/` 与 `tests/targets/` 目录；Python 参考引擎在 `vm/py/vm.py`（`vm/vm.py` 兼容入口），CVM 在 `vm/c/vm.c`。当前仅 `tri_rv40g` 可绑定 TriRV40 子集，其余 6 Profile 明确 `planned`；**引擎按 XLEN/NREG 的参数化与 CVM 目标化尚未完成**。这不是 7 家族混放，但也不是 7 家族已支持。

- `isa/isa.py:8-10`：`NREG=32`、`XLEN=40`、`MOD_X=3**40`；无 family/profile 参数。
- `vm/c/vm.c`：`#define XLEN 40`、`POW3[46]`、`MOD_X=POW3[40]`；`vm/py/vm.py` 的数据常量（`XLEN/MOD/HALF/NREG/WORD_TRYTES`）已从 `isa/targets` 的 `tri_rv40g` 派生（40-等价），但指令编码/特权/扩展仍绑定 `isa.py` 的 40-trit 蓝本。
- 编译器后端使用 TriRV40/8-tryte 字布局（`cc/cg/be_shared.h:349`“int 与指针 = 8 tryte”）；`isa/targets/` 与 `vm/targets/` 已登记 7 Profile 名称/入口，但除 `tri_rv40g` 外无执行实现；`tests/targets/` 当前只有目录与状态说明，无各 Profile 的独立执行矩阵。
- 所以当前 **编译器后端、Python VM、C VM 都不具备 7 家族参数化**；把 7 家族做进编译器后端需要独立重构/ADR：
  1. 将 XLEN/word trytes/寄存器数/指令编码（TC、立即数、S/B 布局）与 Profile 特性做成可配置真源（`isa.py`/生成器/测试）；
  2. VM 的算术域、访存宽度、CSR/特权/浮点/向量按 family 分档，保留 TriRV40 现有 golden 不漂移；
  3. 编译器类型尺寸/帧布局/ABI/调用约定/指令选择按 family target 参数化（当前 `be_shared.h` 等按 8-tryte 硬编码）；
  4. 为每个 Profile 建独立契约测试与 cross-VM 差分；未通过前不得宣称支持。
- 按 P0-1（2027-01-02 批复），PMP/TF-full 归 40A/v2.0，不再是 40G v1.0 必需项；40G 收口先清 P1-0 软件基线账（见 [P1-0-baseline.md](P1-0-baseline.md)），再按 40G 已冻结范围推进。

### 12.2 验证状态与硬件数据门槛（数据必须实测）

1. **软件/VM/编译器验证（先决）**：历史记录（代码同源 `392c69c`，非本轮重跑）——`tri_tcc_e2e` rc=0、`tcc_abi_e2e` rc=0、binint 31/31、binary_char 12/12、bin_runtime 612/612、tier0 rc=0、L1/L2 rc=0；历史 L3 rc=1（75e9 步耗尽，`pc=516776 halted=0`，基线同败）；Tier1 历史 300 PASS/3 FAIL（arena_unit/w53_hir/T6b）；`cc_itab_lock` 84 PASS/0 FAIL。**2027-01-02 P1-0 @85deff6 本轮实测**：L3 rc=1（`strtol` 未定义，**不是**历史 75e9 步耗尽）；Tier1 313 套 **301 PASS / 12 FAIL**（1424.0s；历史 3 FAIL 仍红 + 新增 9 套：strtol 5、isa 包遮蔽 2、golden 1、unsafe 棘轮 1）；`selfhost_std_lock` 266/0；diffid rc=2（基线 `72c1bc1` 过期 + self 链接被 strtol 阻断）。详见 [P1-0-baseline.md](P1-0-baseline.md)。**因此不能称“编译器验证完成”**：D-05/D-06/D-07 与流制 TC 可选包 G-06 已实现；L3/Tier1 残余仍未闭合，先清 P1-0 分类账再进入 P1 重构。**P1-5c（2027-01-02）后**：`strtol`、`isa` 包遮蔽、`hir_general_c` golden、unsafe 棘轮、diffid 基线均已收口；Tier1 降至 **310 PASS / 3 FAIL**（剩余 `arena_unit`、`w53_hir_oracle`、`tcc_selfhost_probe`，未登记 XFAIL）；L3 仍为历史 **75e9 步耗尽**（pc=520644）；详见 [P1-0-baseline.md](P1-0-baseline.md) §8。
2. **FPGA 验证（用户指定第一步）**：当前仓库 **没有 RTL/Verilog/SystemVerilog/VHDL/FPGA 脚本/bitstream**（已检索 `*.v/*.sv/*.vhd/*.bit/*.xdc/*.qsf/*.sdc`，无实现；只有 VM/编译器软件）。需要先立项 RTL（TriRV40 可实现子集或指定 Profile）→ 综合 → 比特流 → 板上运行同一测试向量/差分结果；FPGA 通过前没有硬件性能结论。
3. **硬件电路图与预期硬件数据（用户指定第二步）**：在 RTL/FPGA 通过后做电路/物理设计（ASIC/PCB/SoC 选型），用综合/布局布线/板测得到 **面积、频率、功耗、吞吐、代码密度、能效** 等数据；当前**没有任何逼真的硬件实测数据，禁止用软件 VM 的 MIPS/步数/估算代替**。
4. **数据报告门槛**：报告收益时必须给：目标 Profile、RTL/FPGA 版本、测试向量、对比基线（RI/RISC-V 或 TriRV 前版）、实测指标与测量口径；没有 FPGA/板测数据前，只能写“软件模拟通过/待硬件验证”，不能写硬件收益成立。

> 结论：**7 家族中当前只有 TriRV40 部分实现；编译器后端不支持 7 家族；没有 FPGA/硬件数据；必须先完成软件闭环，再做 RTL/FPGA 验证，再做电路/硬件数据。**

---

## 13. 冻结条款 v1.0（核对修订；含实现状态）

| # | 条款 | 内容/状态 |
|---|---|---|
| **F1** | 三值逻辑 | `AND=min` / `OR=max` / `XOR=(a+b) mod 3`；`TNOT=2-a`；**`TNEG = 词级 3 补码取负`**（修正草稿）。已实现 |
| **F2** | 算术域 | `mod 3^n`，无溢出标志；3 补码对称，无 `INT_MIN / -1` 溢出。已实现 |
| **F3** | 符号判定 | 从 MSB 找第一个 ≠1 trit。已实现 |
| **F4** | 访存宽度 | `LB/LH/LW4/LW = 5/10/20/40 trit`；**无 `LWU`**；`LW` 为全字无扩展；stores `SB/SH/SW4/SW`。已实现；D-08 保持无对齐异常 |
| **F5** | 移位 | `×3^k` / `÷3^k`；移位量 `mod 2187`；**SRA 向零截断，sh≥XLEN 返回 0**（修正草稿 floor/符号填充）。已实现 |
| **F6** | TC + JALR | D-03：v1.0 冻结现行（槽制取整到 4、流制精确命中）；**12-tryte 包为 TRV2 可选（opt-in）取指/译码包契约（启用时 4 TC 或 3 TI，不混合），非 4/3 数学必然；槽制不适用**；方案 A 为 v2.0；Python pack_stream 可选校验与 C `TRV_PACK12=1` 纯 TI 包、`TRV_PACK12=1`+`TRV_COMPACT=1` 纯 TI/纯 TC 包混合流已实现（`tests/tc_pack12.py` 32 PASS）；G-06 已实现；**D-13 已拍板 A**：槽制 TC 保留、无压缩、编译器推荐槽制 TI/流制 TC |
| **F7** | Zicsr 操作数序 | 当前/冻结为 `CSRRW rd, rs1, csr`（与 RISC-V 相反）；已实现（`isa/asm.py`） |
| **F8** | 除零语义 | 现行/冻结：停机 exit=136（两 VM），非草稿的 RISC-V 结果值；如需改 RISC-V 语义须另立 ADR |
| **F9** | 非法编码处理 | D-04：v1.0 冻结 ADR-40（容器层读逐 tryte `%243` 归一化，不 trap；审计构建 exit125）；`2b/trit=11` 物理层未建模，trap 要求移 v2.0 |
| **F10** | 两种非法编码独立 | v1.0 只有容器层归一化实现；物理层未实现；F9/F10 的 trap 目标移 v2.0（D-04） |
| **F11** | syscall 入口 | ISA 用 `ECALL`：M 态直连 VM syscall、U 态 trap cause 11；草稿的“普通函数调用 blob@20/JAL”是特定自举 ABI 特例，不是 ISA 定义（修正） |
| **F12** | opcode 24/25/26 | 24/25 保留（TB/TV）；26 已冻结为 ADR-63 长指令前缀（class 0 FMA 已实现）；其余 class 未实现 |
| **F13** | `misa` | D-06：v1.0 已实现 `misa=0x301`（只读扩展发现；二进制位布局见 `trirv-privileged-spec-v1.0.md` §11；`tests/vm_misa.py` 21 PASS）；纯 trit 方案移 ADR-60/原称 ADR-26 |
| **F14** | 无 `*W` 指令 | 已实现口径：单档 40-trit 宽度；TriRV80 才谈 dword 运算（规划） |
| **F15** | 数据宽度 | `3^40 ≈ 2^63.4`，值域为 uint64 的 65.91%；**不是**完整 64-bit 精度；完整路径是 TriRV80（规划，未实现） |

---

## 附录 A：与 RISC-V（官方 v20260120 / RV32I 2.1 等）的分类对照

**① 名字/角色一一对应（编码全部不同）**
- RV32I 40 个同名基础整数指令（§5.1）；Zifencei `FENCE.I`；Zicsr 6 条；M 扩展 8 条（RV32M）；PRIV `MRET/WFI`；A 扩展 11 条（LR/SC + 9 AMO，名称角色对应）。
- 语义需按 §4 校正：`AND/OR/XOR` 三值、移位 ×3^k、访存宽度、`LW` 无扩展、`SRA` 截断、除零停机。
- 缺项：`FENCE.TSO`/`PAUSE`；RV64I 的 `*W`/`LD`/`SD`/`LWU` 等；RV64M 的 `*W`；F 的符号注入/min-max/class/moves/无符号转换/fcsr 等；D/Q（非 IEEE TF）；RVA23/B/V/H/Sv*/Zic*/crypto/CFI 等未实现。

**② TriRV 私有**
- TT 7 条（TMIN/TMAX/TNOT/TAND/TOR/TNEG/TSEXT，opcode 11）；T-PACK 2 条（TPACK/TUNPACK，opcode 12）；T-LIT 3 条（LIT0/1/2，opcode 22）；`LW4/SW4` 20-trit 窄访存；TC 压缩（opcode 23，15-trit/6 子格式/8 寄存器窗口）；TF20/TF40 三进制浮点（opcode 19–21）；M/A/F/CSR 高区等自定义 opcode 分配；CSR 高区映射与 `mtime/mtimecmp` 私有 CSR。

**③ 二进制↔三进制转换特有**
- 20-trit 指令/4 tryte、40-trit 字/8 tryte（`3^40` base-243）；tryte=5 trit ↔ 1 byte（0..242 合法）；2b/trit 80-bit=10B（物理层，规划）；3 补码无单一符号位；7/13-trit 立即数；3-trit opcode/4-trit 寄存器字段；PC tryte 编址；槽制 4-tryte 步长 vs 流制 3/4；`JALR` 槽制对齐取整/流制精确；移位 ×3^k；TPACK/TUNPACK 方案 C 与 13 个空洞字节；octet↔2-tryte `read8/write8`；TRV1/TRV2/TRVO 容器；浮点 TF20/TF40 非 IEEE；CSR/中断位仍借用二进制位布局（现状）。

**④ 语义非一一对应的关键项（必须显式说明）**
1. `AND/OR/XOR`（逐 trit vs 按位）；
2. `SLL/SRL/SRA`（3 的幂 vs 2 的幂；SRA 截断；移位量 mod 2187）；
3. 访存宽度（5/10/20/40 trit vs 8/16/32/64 bit；无 LWU；无对齐检查）；
4. 浮点格式（TF20/TF40 vs IEEE 754）；
5. 立即数宽度/单位、PC tryte 编址、`JALR` 取整、除零停机语义。

---

## 附录 B：当前实现快速索引

- 指令编码/解码：`isa/isa.py`（`F`、`OPCODE`、`INST`、`decode`/`encode`、`C_SUBFORMATS`、`is_c_format`）；派生头 `tinycc/tri-isa.h`（由 `isa/gen_isa_h.py` 生成）。
- 汇编器：`isa/asm.py`（CSR 操作数序、立即数范围、标签/弛豫）。
- 参考 VM：`vm/py/vm.py`（Python）与 `vm/c/vm.c`（C；槽制/流制、CSR、trap、浮点）。
- 浮点格式：`float/float.h`（TF40/TF20 常量；`tf_dec`/`tf_compose`）。
- 参数/裁决：`docs/ADR-01-v2-trit40.md`、`docs/DECISIONS.md`、`docs/ADR-40-ternary-hole-fetch-contract.md`、`docs/ADR-06`（`docs/DECISIONS.md` 内）。
- ABI：`docs/archive/abi/ternary-abi-minimal.md`、`docs/isa/trirv-unified-memory-abi.md`、`docs/isa/trirv-octet-read-abi.md`、`docs/P0-1-binary-c-model.md`。
- 契约审查与待决项：`docs/isa/trirv-isa-contract-review.md`。
- RISC-V 外部基准：[RISCV-ISA-BINARY-REFERENCE.md](RISCV-ISA-BINARY-REFERENCE.md)（本 worktree 已纳入；官方 v20260120 快照；§6 为 2027-01-01 TriRV 现状对拍注记）。
