# ADR-64 —— CSR 地址有效域采用 4320D 信息轨道拓扑（6 轴 × 720，ECC 拓扑冗余 54）

状态：**已执行（2027-01-02，用户指令）**
范围：CSR 地址的**有效性契约**与配套汇编器/VM/C 编译器对象输入校验；**不改** ADR-06 的线上指令编码、`opcode 16/9` 槽位、20-trit 指令宽度、base-243 容器或 2b/t 物理层。
依据：用户 2027-01-02 指令「传统 ISA 用 `2^12=4096` 编码，我们应该用 `4320` 代替」；数学证明在只读库 `/data/work/discrete-mathematics`。本文件同时记录层级边界：**ISA 语义层 / 原生三进制**、**2b/t 物理层硬核**、**VM 软核**不是同一层的契约。

## 1. 背景与问题

- ADR-06 把 CSR 地址编码从 7-trit 扩展到两段：低区 `0..2186`（opcode 16，imm7 直编），高区 `2187..4373`（opcode 9，imm7 = 地址 − 2187）。原始可编码地址总数为 `2×3^7 = 4374`。
- 传统 RISC-V 的 CSR 地址是 12 bit = `4096`。本 ADR 按用户指令，把 TriRV 的**有效 CSR 地址容量**从传统 4096 口径改为 **4320**，并把 4320 的来源固定到离散数学库的证明与用户的六轴/主循环解释。
- 4320 不是 2 的幂，也不是 3 的幂，因此必须区分它是在哪一层、以什么表示出现的；不能把「4320 个有效三进制地址」写成「4320 个 2b/t 位串」或「16-bit 常量」。

## 2. 数学证明实读与 Agda 内核验证

以下文件在只读库 `/data/work/discrete-mathematics` 中实读，并用 Agda 2.9.0（`/opt/agda/2.9.0/bin/agda`）逐个实际编译，结果均为 **exit 0、0 postulate**（仅有 `src/Sovereign/Base/Trit.agda:78` 的既有 `UnreachableClauses` 警告）：

| 模块（相对 `src/`） | 已证事实（内核定理） | Agda 检查 |
|---|---|---|
| `Sovereign/Algebra/Holographic/4320D.agda` | `dim-4320-expanded : 4320 ≡ 2 * 12 * 36 * 5`（:67）；`t6-yao-space = 729 * 6`（:102–103）；`gauge-redundancy-54 = 54`（:105–106）；`dim-4320-729 : 4320 ≡ t6-yao-space ∸ gauge-redundancy-54`（:108–109）；`gauge-is-27x2 : 54 ≡ 27 * 2`（:119–120）；`independent-info-is-4320`（:126–127） | exit 0 |
| `Sovereign/Algebra/Holographic/InfoClosure.agda` | `holographic-4320 : ℕ; holographic-4320 = 4320`（:75）；`info-check : holographic-4320 ≡ 4320`（:77） | exit 0 |
| `Sovereign/Application/Geometry/ProjectiveOrbit.agda` | `total-yao-space = 729 * 6`（:33–34）；`G-cardinality = 54`（:37–38）；`info-dim-4320 = 729 * 6 ∸ 54`（:41–42）；`shao-yong-identity : 729 * 6 ∸ 54 ≡ 4320`（:53–54）；`total-orbits`/`orbit-count-is-4320`（:86–90） | exit 0 |
| `Sovereign/Synthesis/Combinatorics/BurnsideT6.agda` | `yao-4320 : independent-info-from-yao ≡ 4320`（:137）；并证明群 `G=(C₃)³×C₂`（`G-Order = 27 * 2 = 54`）在 `T⁶` 上的**实际 Burnside 轨道划分**为 14 条（1 条 27 点 + 13 条 54 点 = 729 点，`orbit-count-total-verify`、`orbit-sizes-sum-729`、`burnside-consistency`、`group-closure-complete`，:143–207） | exit 0 |
| `Sovereign/Algebra/Analytic/SpecialValues.agda` | `fact-6 : 720 ≡ 720`（:28）；`fact-recurrence-6 : 720 ≡ 6 * 120`（:31–32）；`KakeyaGF3.agda` 亦记 `KK-fact6 = 720`（:500–502） | exit 0 |

另对照 `docs/discrete-projective-geometry.md`（只读库）：
- :26 `3⁶ × 6爻 - 54(ECC拓扑冗余)`；
- :38 `54 | ECC 拓扑冗余 | |(C₃)³ ⋊ C₂| 规范群大小`；
- :44–48 `G=(C₃)³⋊C₂, |G|=54；独立信息维度: 4374 − 54 = 4320`。

**必须诚实区分的证明边界**：
1. 库中证明的是 `4374 = 729×6`、`54 = 27×2`、`4320 = 4374−54`、`4320 = 2×12×36×5`、`720 = 6!` 这些**数值/群论事实**。
2. `BurnsideT6` 的 S5/S6 明确：`G=(C₃)³×C₂` 在 `T⁶` 上实际只有 **14 条轨道**；`4320` 是「独立信息维度」（`yao-4320`，注释明确写「非 Burnside」），**不是** 4320 条 Burnside 轨道。`ProjectiveOrbit` 的 `total-orbits` 只是对 `729×6∸54` 的数值命名，`statement-info-is-orbit` 是待形式化的命题类型；引用时不得把 4320 说成已证的轨道条数。
3. 库中没有单独形式化「6 个结构轴 × 6! 主循环（Master Cycle）」的 Agda 定理（全库与台账 `.math-proof/state/` 检索均未命中）。该句来自用户对 4320 的信息论/晶格更新解释。本 ADR 将其作为**编码约定**采用：每轴 `6! = 720` 个唯一因果序列（全排列）对应轴内偏移 `0..719`，每轴剩余 `729−720=9` 个、共 `6×9=54` 个作为 ECC 拓扑冗余。

## 3. 层级与契约（必须分开）

| 层 | 4320 的位置/表示 | 合法/非法契约 | 当前实现状态 |
|---|---|---|---|
| **ISA 语义层 / 原生三进制**（本 ADR 落点） | CSR 地址语义值；**语义地址域 = 7 trit × 2 bank = `2×3^7 = 4374` 槽**，其中 `4320` 有效、`54` 个 ECC 拓扑空洞（`4374 = 4320 + 54`）。`8 trit / 6561` 不是本层地址域（它是 2b/t 硬核 8-trit 容器，见下行） | 6 轴 × 720 有效；轴内偏移 `720..728`（共 54）非法；标准 RISC-V CSR 号 `0..4095` 不落空洞、保持原编号。线上仍用 ADR-06 的 7-trit 低区/高区拆分，**不**改成单一 8-trit 指令字段 | **已实现**：`isa/isa.py`、`isa/asm.py`、PyVM、CVM、C 编译器对象输入；`tests/csr_4320_e2e.py` |
| **容器层 base-243** | 1 tryte = 5 trit（0..242）；20-trit 指令 = 4 tryte；40-trit 字 = 8 tryte。4320 不是容器层单位，不改变 tryte 打包 | `243..255` 非法空洞沿用 ADR-40：写规范化/读 `%243` 归一化、不 trap（审计构建 exit125） | 已实现，本 ADR 不改 |
| **2b/t 物理层硬核（RTL/ASIC）** | 每 trit 2 bit：`00/01/10` 合法、`11` 非法。两个可选容器：**16b** = 8 trit×2 bit（65536 位串，合法三进制 `3^8=6561`，含 `11` 为 58975）；**15b 直驱** = 1 bank bit + 7×2b/t（32768 位串；语义原域 4374，有效 4320，54 空洞；不接线 28394 个）。**位串合法率**：16b 下 `6561/65536=10.01%`、15b 下 `4374/32768=13.35%`，均非信息效率；信息效率（4320 状态）为 16b `log₂4320/16=75.48%`、15b `log₂4320/15=80.51%`；8-trit 全值域 6561 在 16b 中为 `8·log₂3/16=79.25%`。13b 二进制压缩是另一备选：8192 全串、4320 有效、3872 未用，态利用率 52.73%、信息效率 92.90%。**54×80 硬核矩阵**（见 §4.4）是 **ASIC/MPW 目标**（100% 单元填充），**不是现成 FPGA 路径**；现成 FPGA 原型走路线 A（稀疏 LUT/FF）或路线 B（13b+4096+512 双 bank BRAM） | 物理层需在 2b/t 解码后按本 ADR 做语义域校验；`11` 是物理层非法，与语义层 54 个 CSR 空洞是**两种不同非法**。当前没有硬核/RTL 实现，VM 也不实现 `11` 陷阱 | **未实现/规划**（`trirv-isa-spec-v1.0.md` §1.2 物理层、F9/F10 口径不变；FPGA 原型与 ASIC 参考见 [fpga/README.md](fpga/README.md) 与 [fpga/4320-CSR-REFERENCE.md](fpga/4320-CSR-REFERENCE.md)） |
| **2b/t 软核 / 当前 VM 执行载体** | 当前 C/Python VM 是软核执行载体，走 base-243 容器与原生三进制语义（`vm/c/vm.c`、`vm/py/vm.py`），**不建模 2b/t 位模式**；不把 CSR 地址表示成 2b/t 位串 | 只做 ISA 语义层 4320 校验；不可声称已实现 2b/t 软核或 `11` 陷阱。若未来做 2b/t 软核仿真，须另立物理层契约与测试 | **当前仅语义层**；2b/t 软核未实现 |

**5 个数字不混**：`65536 = 2^16`（16b 2b/t 全串）、`6561 = 3^8`（8 trit 合法三进制串）、`4374 = 2×3^7`（语义原域，4320+54）、`4320`（语义有效）、`54 = 6×9`（ECC 拓扑冗余）。结论：4320 是**原生三进制 ISA 语义层的有效 CSR 地址数**；不是 2b/t 物理层的位宽，也不是 2b/t 硬核常量 `16'h...`。2b/t 硬核与 2b/t 软核各有独立契约，本 ADR 不把它们混入 VM 语义。

## 4. 决策

1. **地址域**：ADR-06 的原始 `2×3^7 = 4374 = 6×729` 不变；按 6 个结构轴、每轴 729 个原始编码划分：
   - 轴 0..2：低区 `0..2186`，每轴 729 个连续地址；
   - 轴 3..5：高区 `2187..4373`，每轴 729 个连续地址。
2. **有效判定**：`addr ∈ [0,4374)` 且 `addr % 729 < 720` 为有效；等价地：
   - `axis = addr // 729`（0..5）；
   - `rank = addr % 729`（0..719 有效；720..728 为 ECC 拓扑冗余）。
   - 有效总数 `6×720 = 4320`；无效空洞 `6×9 = 54`（`4374−54`）。
   - 每轴 `rank` 的 `0..719` 对应 `6! = 720` 个唯一因果序列（按全排列字典序编号，这是编码约定）；一次完整晶格更新的主循环长度 = `720×6 = 4320`。
   - **硬件 54×80 线序（ASIC/MPW 参考，非语义层必需、非现成 FPGA 路径）**：把 8 个 trit 记作 `(bank,t6,t5,t4,t3,t2,t1,t0)`，`row = ((bank×3+t6)×3+t1)×3+t0 ∈ [0,53]`，`col = ((t5×3+t4)×3+t3)×3+t2 ∈ [0,80]`；有效 `(row,col)` 恰为 `54×80=4320` 个，`col=80` 精确等价于 `addr % 729 ≥ 720`（54 个 ECC 空洞）。注意不能用 `addr % 81 == 80` 代替：会撞标准 CSR 号（如 `stval=0x143`）。见 [4320-CSR-REFERENCE.md](fpga/4320-CSR-REFERENCE.md) 与 `tests/csr_4320_e2e.py`。
3. **汇编器/编译器**：`isa/asm.py` 与 C 编译器对象输入（`cc/cg/be_asm.c`）对：
   - 原始域外（`<0` 或 `≥4374`）——报错；
   - ECC 拓扑冗余区（轴内偏移 `720..728`）——报错；
   - 其余有效地址——仍沿用 ADR-06 自动选区（`<2187` 低区 opcode 16；`≥2187` 高区 opcode 9，`imm = addr−2187`）。
4. **VM**：PyVM/CVM 对原始域内但落在 54 个空洞的 CSR 指令触发 `CAUSE_ILLEGAL`（`mtval=0`，行为一致）；有效但未实现的 CSR 仍保持 v1.0 口径：读 0、写忽略。
5. **2b/t 边界**：本 ADR 不修改 2b/t 物理层；不新增 `11` 陷阱；不把 `4320` 写成 16-bit 常量。硬核/RTL 若将来实现 2b/t，须在 `11` 物理层检查之后、或等价地在解码出的原生三进制地址上，执行同一 4320 拓扑校验。
6. **标准编号兼容**：标准 RISC-V CSR 号 `0..4095` 中已核对/已实现的地址（含 `mstatus=0x300`、`misa=0x301`、`mcycle=0xB00`、`minstret=0xB02`、`cycle=0xC00`、`time=0xC01`、`mhartid=0xF14`、`mtime=0x1000`、`mtimecmp=0x1001` 等）全部落在 4320 有效域；保持编号不变。54 个空洞为每轴末端 9 个原始编码（十六进制区间：`0x2D0–0x2D8`、`0x5A9–0x5B1`、`0x882–0x88A`、`0xB5B–0xB63`、`0xE34–0xE3C`、`0x110D–0x1115`）。

## 5. 与 ADR-06 的关系

- ADR-06 的线编码和自动选区保持不变；ADR-64 只收紧**地址有效性**并定义 4320 有效域。
- ADR-06 原文「高区 2187–4373、合计 4374」在 ADR-64 后应读作「原始编码域 4374；有效域 4320；54 个 ECC 空洞非法」。
- 该变更不新增指令编码、不改 `INST=119`、不改 `opcode 16/9`、不改 TRV1/TRV2 容器或 base-243 打包。

## 6. 实现与验证锚

- `isa/isa.py`：`CSR_AXIS_SPAN/CSR_AXIS_COUNT/CSR_VALID_PER_AXIS/CSR_ECC_PER_AXIS/CSR_ECC_REDUNDANCY/CSR_RAW_SPACE/CSR_SPACE`；`csr_topology()`、`csr_topology_ok()`。
- `isa/asm.py`：CSR 地址解析后的拓扑校验与错误文本。
- `vm/py/vm.py`、`vm/c/vm.c`：CSR 指令解码后拓扑校验；低/高区均检查；非法落入 `CAUSE_ILLEGAL`；CVM `csr_op` 增加 `oldpc` 供陷阱使用。
- `cc/cg/trirv_isa.h`、`cc/cg/be_asm.c`、`cc/cg/be_obj_write.c`：C 编译器 `.trvo` 对象输入同样的拓扑校验；非法 CSR 地址在最终编码轮计数并以 `rc=3` 硬失败（不再只打印后按 NOP 放过）。
- `tests/csr_4320_e2e.py`：4320 分解、6! 与 6 轴映射、54 空洞、汇编器全量拒绝、C 编译器对象输入、双 VM 有效/非法执行、以及 2b/t 物理层计数的层级分离检查。

验证命令与结果见交付记录（`tests/run_all_tests.py --only csr --no-strict`、`tests/tri_isa_guard.py`、`isa/test_isa_completeness.py`、`tests/cc_itab_lock.py`、`tests/selfhost_std_lock.py` 等）。
