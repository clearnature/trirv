# RISC-V ISA 二进制规范参考（TriRV 对标 / 云端智能体对齐）

状态：**外部规范参考文档**（不修改 TriRV ISA 契约）｜ 归档：2027-01-01
权威来源：RISC-V International《The RISC-V Instruction Set Manual, Volume I: Unprivileged Architecture》（Ratified Specifications Library，v20260120）
- 总索引：<https://docs.riscv.org/reference/isa/v20260120/unpriv/unpriv-index.html>
- 模块批准版本表（Colophon）：<https://docs.riscv.org/reference/isa/v20260120/unpriv/colophon.html>
- **RV32/64G Instruction Set Listings（完整 opcode 映射表，二进制核对权威章）**：<https://docs.riscv.org/reference/isa/v20260120/unpriv/rv-32-64g.html>
- RV32I 基础规范：<https://docs.riscv.org/reference/isa/v20260120/unpriv/rv32.html>
- **RVA23 Profile v1.0（2024-10-17 Ratified）**：<https://docs.riscv.org/reference/rva23/v1.0/index.html> ｜ Profiles 正文：<https://docs.riscv.org/reference/rva23/v1.0/rva23-profiles.html>
- **Server Platform Specification v1.0（硬件/固件规则）**：<https://docs.riscv.org/reference/server-platform/v1.0/server_platform_requirements.html>

> TriRV 自身权威口径仍以 `docs/ADR-01-v2-trit40.md`、`docs/isa/ternary-isa-design.md`、`isa/isa.py` 为准。
> 本文只记录对标的 RISC-V 官方规范，供云端智能体/工具链对照，**凡涉及 TriRV 参数一律以 ADR-01 v2 为准；禁止 40/45 跨口径联调**（`docs/support_tiers.md` R3）。

---

## 1. 基础 ISA 与核心标准扩展（已批准版本）

| 模块 | 版本 | 状态 | 用途 |
|---|---|---|---|
| **RV32I / RV64I** | 2.1 | Ratified | 32/64 位通用基础整数（32 个整数寄存器 x0–x31，x0 硬连 0） |
| **RV32E / RV64E** | 2.0 | Ratified | 嵌入式精简：仅 16 个寄存器（x0–x15），无新增指令 |
| **M** | 2.0 | Ratified | 整数乘除法 |
| **A** | 2.1 | Ratified | 原子操作，多核同步（LR/SC + AMO） |
| **F / D / Q** | 2.2 | Ratified | 单 / 双 / 四精度浮点 |
| **C** | 2.0 | Ratified | 16 位压缩指令（独立可选，加入后为 GC/EC） |
| **Zicsr / Zifencei** | 2.0 | Ratified | CSR 访问 / 指令流同步（`FENCE.I`） |

- **G 不是新指令集**：官方缩写 `G = IMAFD + Zicsr + Zifencei`（稳定软件开发目标）；`GC = G + C`。
- **RV64I vs RV32I**：在 RV32I 基础上增加约 12 条 `*W` 后缀指令（`ADDW/SUBW/SLLW/SRLW/SRAW`、`ADDIW`、`SLLIW/SRLIW/SRAIW`、`LWU`、`LD`、`SD` 等），在 64 位寄存器上做 32 位运算并符号扩展到 XLEN。

## 2. E 与 I 的编码兼容性（关键约束）

RV32E/RV64E 是 RV32I/RV64I 的直接子集，**指令编码完全相同**，唯一区别是寄存器堆减半为 16 个：
- 仅 `x0–x15` 可用；任何使用 `x16–x31` 的编码在 E 系列中为**保留**，不可用于自定义扩展。
- 因此 **TriRV 的 32 个 GPR 对标 I 系列而非 E 系列**；E 的参考意义在面积/功耗，不在指令子集。

---

## 3. 二进制编码权威参考（RVG，inst[1:0] = 11）

### 3.1 六类指令格式（32-bit 定长，字段位置全格式固定）

| 格式 | bit 31..25 | 24..20 | 19..15 | 14..12 | 11..7 | 6..0 |
|---|---|---|---|---|---|---|
| R | `funct7` | `rs2` | `rs1` | `funct3` | `rd` | `opcode` |
| I | `imm[11:0]` | | `rs1` | `funct3` | `rd` | `opcode` |
| S | `imm[11:5]` | `rs2` | `rs1` | `funct3` | `imm[4:0]` | `opcode` |
| B | `imm[12] imm[10:5]` | `rs2` | `rs1` | `funct3` | `imm[4:1] imm[11]` | `opcode` |
| U | `imm[31:12]` | | | | `rd` | `opcode` |
| J | `imm[20] imm[10:1] imm[11] imm[19:12]` | | | | `rd` | `opcode` |

- 寄存器规格字段在所有格式中位置固定：`rd[11:7]`、`rs1[19:15]`、`rs2[24:20]`。
- 除 CSR 指令的 5-bit `uimm` 外，立即数一律符号扩展，符号位固定在 bit 31。
- IALIGN=32（基础 ISA，4 字节对齐）；加入 C 后 IALIGN=16（2 字节对齐）。

### 3.2 主 opcode 映射（Table 1，inst[6:0]）

| `inst[6:5]` \ `inst[4:2]` | `000` | `001` | `010` | `011` | `100` | `101` | `110` | `111`（>32b） |
|---|---|---|---|---|---|---|---|---|
| `00` | `0000011` LOAD | `0000111` LOAD-FP | `0001011` custom-0 | `0001111` MISC-MEM | `0010011` OP-IMM | `0010111` AUIPC | `0011011` OP-IMM-32 | reserved |
| `01` | `0100011` STORE | `0100111` STORE-FP | `0101011` custom-1 | `0101111` AMO | `0110011` OP | `0110111` LUI | `0111011` OP-32 | reserved |
| `10` | `1000011` MADD | `1000111` MSUB | `1001011` NMSUB | `1001111` NMADD | `1010011` OP-FP | `1010111` OP-V | `1011011` custom-2 | reserved |
| `11` | `1100011` BRANCH | `1100111` JALR | `1101011` reserved | `1101111` JAL | `1110011` SYSTEM | `1110111` OP-VE | `1111011` custom-3 | reserved |

`custom-0..3` 留给自定义扩展；`reserved` 应避免使用。

### 3.3 RV32I 基础指令编码锚点

| 指令 | 格式 | opcode | funct3 | funct7 |
|---|---|---|---|---|
| `LUI` / `AUIPC` | U | `0110111` / `0010111` | — | — |
| `JAL` / `JALR` | J / I | `1101111` / `1100111` | — / `000` | — |
| `BEQ/BNE/BLT/BGE/BLTU/BGEU` | B | `1100011` | `000/001/100/101/110/111` | — |
| `LB/LH/LW/LBU/LHU` | I | `0000011` | `000/001/010/100/101` | — |
| `SB/SH/SW` | S | `0100011` | `000/001/010` | — |
| `ADDI/SLTI/SLTIU/XORI/ORI/ANDI` | I | `0010011` | `000/010/011/100/110/111` | — |
| `SLLI/SRLI/SRAI` | I | `0010011` | `001/101/101` | `0000000/0000000/0100000` |
| `ADD/SUB/SLL/SLT/SLTU/XOR/SRL/SRA/OR/AND` | R | `0110011` | `000/000/001/010/011/100/101/101/110/111` | `0000000` 或 SUB/SRA `0100000` |
| `FENCE`（MISC-MEM） | I | `0001111` | `000` | `fm/pred/succ` |
| `ECALL` / `EBREAK`（SYSTEM） | I | `1110011` | `000` | `imm=0` / `imm=1` |

### 3.4 标准扩展编码锚点

- **Zicsr**：`SYSTEM`（`1110011`），`funct3 = 001/010/011`（CSRRW/CSRRS/CSRRC）、`101/110/111`（CSRRWI/CSRRSI/CSRRCI），`csr[31:20]`。
- **Zifencei**：`MISC-MEM`（`0001111`），`funct3 = 001`，`FENCE.I`。
- **M**：`OP`（`0110011`）`funct7 = 0000001` → `MUL/MULH/MULHSU/MULHU`（funct3 `000..011`）、`DIV/DIVU/REM/REMU`（funct3 `100..111`）；RV64 `*W` 走 `OP-32`（`0111011`）。
- **A**：`AMO`（`0101111`），`funct3 = 010/011`（LR/SC，含 `aq/rl` 位），其余 funct3 为 AMO 原子运算；`rs2=00000` 为 `.W`，否则 `.D`。
- **F/D/Q**：`LOAD-FP`（`0000111`）、`STORE-FP`（`0100111`）、`OP-FP`（`1010011`）、`MADD/MSUB/NMSUB/NMADD`（`1000011/1000111/1001011/1001111`）；`fmt` 在 funct3/rs3 字段区分 S/D/Q。
- **C**：16-bit 定长压缩格式，3 个 2-bit quadrant（`00`/`01`/`10`，`11` 为 32-bit）；共 45 条压缩指令，与 32-bit 指令一一对应。

> 完整逐条编码以官方「RV32/64G Instruction Set Listings」为准：<https://docs.riscv.org/reference/isa/v20260120/unpriv/rv-32-64g.html>

---

## 4. 分层叠加体系：固定地基 + 模块化扩展 + Profile + 平台规范

RISC-V 的设计哲学是「**一个简单固定的基础 ISA + 模块化标准扩展**」，所有上层规范都建立在同一个基础 ISA 上逐层叠加，而非另起炉灶。给云端智能体时必须分清各层职责：

| 层 | 角色 | 内容 | TriRV 对应层 |
|---|---|---|---|
| ① 基础 ISA（地基/承重墙） | 软件永久兼容的锚点 | `RV32I/RV64I` 2.1 或 `RV32E/RV64E` 2.0；定义核心整数指令、寄存器与 U-mode 活动规则 | TriRV **TI**（20-trit 定长、32 GPR、40-trit word，ADR-01 v2） |
| ② 标准扩展（功能模块/原料） | 按需挑选的能力模块 | `M/A/F/D/Q/C/V`、`Zicsr/Zifencei`、`B`、`H`、`Sv*` 等 | `TM/TA/TT/TC` 等扩展 |
| ③ 特权架构（平行基石） | 权限边界与硬件-OS 契约 | M/S/U 三级权限、页表/中断/CSR；U 态 `ecall` 触发陷入请求 S 态服务 | VM 的 CSR / ECALL / 中断 / telemetry |
| ④ Profile（建筑蓝图） | 必选/可选扩展清单，**不是新 ISA** | **RVA23** v1.0：勾选 64 位应用处理器必须具备的扩展集合 | 选 Profile 而非自由拼扩展 |
| ⑤ 服务器平台规范（顶层） | 以 Profile 为 CPU 核的完整系统规范 | RVA23S64 + 启动/固件/SBI/SoC/PCIe/BMC/安全启动 | 系统级契约 |

### 4.1 关键关系

- **「无特权 ISA」≠「没有权限管理」**：它指 U-mode 应用程序使用的指令集（房间内部规则）；权限边界由**平行的特权架构**定义（房间的墙和门锁），U 态通过 `ecall` 请求 S 态服务。特权架构独立于 Profile 存在，但 RVA23 这类 Profile 会包含对特权功能的要求。
- **Profile 只做勾选**：RVA23 不新增指令，只规定某类应用（64 位应用处理器）必须/可选哪些扩展，保证二进制软件生态有稳定基线。
- **服务器/超算无独立「超算 Profile」**：HPC 诉求（大虚拟地址 Sv48/Sv57、向量 V）已被 RVA23 + Server Platform 吸收；特定芯片（如原生 FP64 核心、矩阵扩展 AME/IME/VME）是在基线之上的领域增强。

### 4.2 RVA23 v1.0 与 Server Platform v1.0 要点（官方口径）

- **RVA23U64**：强制基础 `RV64I`（小端）；强制 `M/A/F/D/C/B/Zicsr/Zicntr/Zihpm/Zic64b/Zicbom/Zicboz/Zkt/Zfhmin` 等；**新增强制 `V`（向量扩展）**（RVA22U64 中为可选），用于 AI/ML、密码、压缩等数学密集负载。
- **RVA23S64**：基于特权架构 **1.13**；强制 RVA23U64 全部 + `Zifencei` + `Ss1p13`/`Sv39`/`Svpbmt`/`Svinval` 等；**强制 `Sha`（含 H Hypervisor 扩展）**，支撑虚拟化与企业/云负载。
- **精确边界（易误记点）**：`Sv48` 与 `Sv57` 在 **RVA23S64 中是 expansion options（可发现选项）**，并非 Profile 强制项；而 **Server Platform Specification v1.0 规则 `RVA_010` 强制 `RVA23S64`、`RVA_020` 强制 `Sv48`**（连同 `Sdtrig/Sdext/Zkr/Ssccfg/Ssstrict/Ssaia`）。即大虚拟地址要求由 Profile + 平台规范两层共同承接。
- **Server Platform v1.0 的打包范围**：以 RVA23S64 为 CPU 核心，叠加 Server SoC v1.0、Boot and Runtime Service v1.0（BRS-I）、SBI v3.0、PCIe、BMC、安全启动/可信根等，构成完整服务器系统规范。

---

## 5. 给云端智能体的对标配方

- **对比基准推荐**：**RV64GC**（RV64I + M + A + F + D + C + Zicsr + Zifencei）；若对标完整应用处理器/服务器栈，再向上叠加 **RVA23** 与 **Server Platform v1.0**。
  - RV64I 对标 TriRV 40-trit 数据字量级；M/A/F/D 覆盖整数乘除、原子与浮点，体现「G」通用性；C 用于评估代码密度。
  - RV32E/RV64E 对 TriRV 参考意义有限：TriRV 为 32 个 GPR，对标 I 而非 E。
- **逐条语义映射时须带的口径**：
  - TriRV 为 20-trit 定长指令、32 GPR、**119 条指令编码 / 25 个主 opcode**（`isa/isa.py` 2027-01-01 核对；与 RV 的 32-bit 定长/7-bit opcode 体系不同，不是二进制兼容）；
  - 寄存器数 32 对齐 RV I 系列；地址按 tryte 编址，word = 8 tryte / 40 trit（ADR-01 v2）；
  - 三值本征 `& | ^ ~ << >>` 与 RISC-V 二进制位运算**语义不同**（TriRV `1<<1=3`），对比 VM 实现时须显式区分方言与二进制 C 兼容模式；
  - 不得用 45-trit 文档/产物与现行 40-trit 口径联调。
- 若需完整 RV32I 指令清单（约 40–50 条）做逐条映射，直接取开头权威来源中「RV32/64G Instruction Set Listings」（第 35.1 章）的「RV32I Base Instruction Set」表。

---

## 6. TriRV 现状对拍（2027-01-01 注记）

> 本节只做指针与一句话提示；完整对照与逐项证据以 [trirv-isa-spec-v1.0.md](trirv-isa-spec-v1.0.md) 和 [trirv-isa-contract-review.md](trirv-isa-contract-review.md) 为准。

- **当前实现只有 TriRV40**（20-trit 指令、32 个 40-trit GPR、`INST` 119 条编码（含 8 条 ADR-63 FMA 长指令）+ TC 6 子格式）；`TriRV20/80/320V/640V` 与 `TriRV40G/A` 中的未实现项是规划，不是现行契约。
- **与 RISC-V 名字/角色对应但语义须校正**：RV32I 40 个同名指令；`AND/OR/XOR` 是逐 trit min/max/(a+b) mod 3；移位是 ×3^k/÷3^k；访存宽度是 5/10/20/40 trit（无 `LWU`）；浮点是 TF20/TF40（非 IEEE 754）。
- **TriRV 私有**：TT 三值逻辑 7 条、T-PACK 2 条、T-LIT 3 条、`LW4/SW4`、TC 压缩、TF20/TF40、CSR 高区与 `mtime/mtimecmp` 私有 CSR。
- **当前特权范围**：仅 M + U（`priv` 0/3），无 S 态、H 扩展、PMP、页表；ADR-24 明文“不做 S 态与 PMP；RVV 向量不立项”。不要把 RVA23/Server Platform 或“特权规范 v1.0 审核意见”中的 S/H/PMP 属性写成现行 TriRV 承诺。
- **当前实现/待拍板**：`misa`（0x301）已于 2027-01-01 实现（D-06，只读扩展发现）；`mtime/mtimecmp` 已迁到私有过渡区 `0x1000/0x1001`，`0xB00=mcycle`/`0xB02=minstret`/`0xC01=time` 只读归位（D-05 私有过渡；ACLINT MMIO 已按 40-trit 平台适配实现，标准 64-bit 宽度未实现）；TC+JALR 的 IALIGN 方案、空洞字节 trap 策略、纯 trit CSR 切换均未拍板（见契约审查 D-01..D-12）。
