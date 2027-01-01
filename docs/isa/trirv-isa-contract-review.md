# TriRV ISA v1.0 / 特权架构规范 v1.0 契约审查（2027-01-01）

**审查范围**
- 输入 1：`TriRV 三进制 ISA 规范 v1.0`（粘贴草稿）
- 输入 2：`审核：特权架构规范 v1.0`（审核意见；**特权架构规范正文未在本仓库/本工作区检出**）
- 实现基线：`isa/isa.py`（INST 119 条编码 + TC 6 子格式，`W=20`、`XLEN=40`、`NREG=32`）、`vm/c/vm.c`、`vm/py/vm.py`、`float/float.h`、`docs/ADR-01-v2-trit40.md`、`docs/DECISIONS.md`、`docs/ADR-40-ternary-hole-fetch-contract.md`
- 操作边界：**只核对与改文档，不改 `isa/`、`vm/`、`cc/`、`cpp/` 源码**；遵守审核意见“成文前不改 `vm.c` / 先文档后代码”。

**结论摘要**
1. 可能的交付物已落盘：修订版规范 [trirv-isa-spec-v1.0.md](trirv-isa-spec-v1.0.md)；本文件为契约审查与待决登记。
2. 粘贴的 ISA 草案与实现有 **20 余处事实性偏差**（opcode 表、S/B 字段、立即数单位、PRIV 编码、LWU、SRA、TNEG、除零、TF 符号、mhartid、栈方向/对齐等）；修订版逐条改正并把“未实现/待拍板”与“现行实现”分开。详见 §1。
3. 特权审核意见中**可在代码侧核实**的事项已核对：`0xB02=minstret` 冲突、`mstatus.MIE=1<<3` 等当前二进制位布局、`priv∈{0,3}`、`mhartid` 其实已实现（0xF14）等，见 §2。`satp/hgatp/pmpaddr/SvT38/SvB39/AIA/Smepmp/Sstc/...` 的正文与实现均不在当前仓库，**无法验证/无法补钉**。
4. **2027-01-01 更新**：D-01..D-12 已由用户判决（§4.1）：D-01 规范完整列出特权架构、实现仍 M/U-only（ADR-24 补充）；D-02 维持二进制位布局、纯 trit CSR 移 ADR-60；D-03 槽制取整到 4 / 流制精确命中 + TRV2 可选 12-tryte 取指/译码包契约（非数学必然；槽制不适用）；D-04 ADR-40 冻结；D-05 必须迁移 mtime/mtimecmp；D-06 必须补 misa；D-07 Bug 修复等。**新增待拍板 D-13**（槽制 TC 处置 A/B/C，§4.2）。
5. 未修改任何源码；判决结果见 §4.1；**D-13 已拍板 A（见 §4.2）**。本轮（2027-01-01 判决后）只落文档，未改源码/生成器。
6. **2027-01-02 ADR-64**：CSR 有效地址域采用 4320D 信息轨道拓扑 4320 = 6 轴×720 = 729×6−54；原始编码域 4374，54 个 ECC 拓扑冗余非法；标准编号 0..4095 保持；只在原生三进制 ISA 语义层实现，2b/t 物理层（硬核/RTL）与当前 VM 软核分层，见 [ADR-64](../ADR-64-csr-4320-topology.md)。

---

## 1. ISA 规范草案：与实现的偏差清单

以下“草稿”指粘贴的 v1.0 草稿；“事实”均给出源码/本轮统计证据；处置列说明修订版怎样处理。

| ID | 草稿表述 | 源码/实现事实 | 修订版处置 |
|---|---|---|---|
| **CR-01** | §5.2 与 §11：opcode `0=LOAD, 1=MISC-MEM, 2=OP-IMM, 3=STORE, 4=OP, 5=LUI, 6=AUIPC, 7=JAL, 8=JALR, 9=SYSTEM, 10=BRANCH` | `isa/isa.py` `OPCODE`/`INST`：`0=OP, 1=OP-IMM, 2=LOAD, 3=STORE, 4=BRANCH, 5=JAL, 6=JALR, 7=LUI, 8=AUIPC, 9=SYSTEM, 10=FENCE`；实际每 opcode 条数：0:10, 1:9, 2:6, 3:4, 4:6, 5/6/7/8:1, 9:8(含 6 个 `.H` 别名+ECALL/EBREAK), 10:2 | 修订版 §5.1/§11 全表改正 |
| **CR-02** | S/B 型布局 `imm_lo(2)+funct3(2)+rs1(4)+rs2(4)+imm_hi(5)` | `isa.py:enc_S`：低段 `imm % 3^4 -> t3..t6`（**4 trit**），高段 `imm // 3^4 -> t17..t19`（**3 trit**）；`decode_one` 用 `hi*81+lo`；B/S 同布局，B 没有 RISC-V 式打乱 | 修订版 §2.2 改正，删去草稿的 2/5 分法 |
| **CR-03** | B/J 立即数“以 tryte 为单位”；J 行又写“指令槽偏移（tryte 数）” | `vm.py:step` 非 packed `sc=4`、`pc=old_pc+sc*imm`（槽偏移）；packed `sc=1`、`imm` 为 tryte delta（`from_stream` 注释）；`isa.migrate_*` 做 slot→tryte delta 换算 | 修订版 §2.3 按两种载体分开写；不把 B/J 一律写成 tryte |
| **CR-04** | §2.1/§7：TC 15 trit=3 tryte、PC 步长 3 tryte（无条件） | `isa.encode_c_word`：槽制 TRV1 把 TC 放 20-trit 槽（高 5 trit 零填充、仍 4 tryte）；`vm.py:step` 非 packed 恒 `pc+=4`；packed 才 `3/4`；`isa.py` TRV2 流注释明确 `c_word_width` 3/4 | 修订版 §2.1 分槽制/流制；TC 的 3 tryte 步长仅流制 |
| **CR-05** | §2.3/F6：`IALIGN=1 tryte`；支持 TC 时 JALR 不取整到 4（方案 A） | 当前槽制 `align_down4`（`vm/c/vm.c:2061`、`vm/py/vm.py:1042`）；流制 `cvm_align_target` 要求精确命中指令起点，否则停机；**没有** IALIGN=1 或“不取整”的方案 A | 修订版标为**待拍板/未实现**（F6、D-03），不冒充现行 |
| **CR-06** | §2.4：opcode `17` 待核查/保留；§6.4：`PRIV` 写“opcode 9 funct 0–1 MRET/WFI” | `isa.py`：`MRET/WFI` = opcode **17** funct 0/1；opcode 9 funct 0/1 = `ECALL/EBREAK`；`PRIV` 已实现 | 修订版 §6.4/§11 改正；删除“17 待核查” |
| **CR-07** | §4.5/§5.2：`LWU`（40-trit 无符号装载） | `isa.INST` **无 `LWU`**（LOAD 只有 LB/LH/LW/LBU/LHU/LW4；funct 0..5） | 修订版删除 LWU，标注“不存在；未来加入需另立实现” |
| **CR-08** | §4.5：`LW` 列了符号扩展阈值 6078…；load 表把 `LW` 当需扩展的窄装载 | `vm/c/vm.c:1972` `LW = load_word(...)`（完整 8 tryte，raw，无扩展）；`LB` 用 `tsext`（5 trit）、`LH` 用 `sx10`（10 trit）、`LW4` 用 `sx20`（20 trit）、`LBU/LHU` 零扩展；`vm/py/vm.py:933-970` 同步 | 修订版 §4.5 改为 LB/LH/LW4 扩展、LW 全字无扩展；符号阈值只标给子字装载 |
| **CR-09** | §4.2 表：`TNEG = (3 - a) mod 3`（逐 trit，0→0, 1↔2） | `vm/c/vm.c:1985` `TNEG: reg[rd]=u(-s(reg[rs1]))`（**词级 3 补码取负**）；`vm/py/vm.py:981-982` 同；逐 trit `2-a` 是 `TNOT` | 修订版 §4.2 明确 `TNEG` 是词级取负；`TNOT=2-a` |
| **CR-10** | §4.2 出现 `TXOR`，像是一条三值逻辑指令 | `isa.INST` 无 `TXOR`；逐 trit 和由基指令 `XOR/XORI` 承担（`OP_XOR`）；`TAND/TOR/TMIN/TMAX` 在 TT 编码 | 修订版 §4.2/§6.5 说明 `TXOR` 不是独立助记符 |
| **CR-11** | §4.3/F5：`SRA` = 有符号 `floor(x/3^k)`；`sh>=XLEN` 时 SRA 结果符号填充 | `vm/c/vm.c:1323-1331` `sar3`：`sh>=XLEN` 返回 0，否则 `divmod_word` 取商（**向零截断**）；`vm/py/vm.py:843-852` 同；`SLL/SRL` `sh>=XLEN`→0 | 修订版 §4.3/F5 改正：SRA 向零截断、≥XLEN 为 0 |
| **CR-12** | §4.4/F8：除零对齐 RISC-V，`DIV=3^n-1`、`REM=被除数`，不抛异常 | `vm/c/vm.c:1860-1875` 与 `vm/py/vm.py:814-832`：所有 DIV/DIVU/REM/REMU 除零 → `[div0]` 诊断、`exit_code=136`、停机（注释 0.1.1b 拍板） | 修订版 §4.4/F8 改为当前 halt 136；RISC-V 语义若需要列为待拍板契约 |
| **CR-13** | §6.3：TF 符号 `0` 正 / `2` 负 / `1` 保留（用于 ±0、±Inf、NaN）；尾数隐含信息 | `float/float.h`：`tf_dec` `v.sign = p.s ? -1 : 1`；`tf_compose`/`tf_from_i128` 只写 `sign<0 ? 1 : 0` × `P_SIGN`；`ZERO_NEG=P_SIGN`、`INF_NEG=P_SIGN+INF_POS`；`NaN` 由 `E=max_exp,M!=0` / `QNAN=INF_POS+1` 编码。即 **0 正、1 负**；s=2 不解码为合法来源（任何非 0 都按负处理） | 修订版 §6.3 改正符号与特殊值编码；标 s=2 非规范 |
| **CR-14** | §6.6/F9/F10：T-PACK 5-trit↔1 byte；“非法字节 243..255 必须触发陷阱” | `vm/c/vm.c:1988-1989` TPACK/TUNPACK 按方案 C 的算术实现；默认 VM **不 trap**；`ADR-40` D1/D2：写规范化、读逐 tryte `%243`（243→0…255→12）；`TRV_AUDIT_CANONICAL` 审计构建命中 243..255 才 exit125（`tests/audit_canonical.py`）；`ternary-abi-minimal.md` D1 亦选择归一化。**另：按 TPACK 公式，其 243 个输出中 13 个落在 ≥243（243..255），补集 13 个空洞字节为 `1,20,40,60,79,99,119,138,158,178,197,217,237`；TUNPACK 对 0..255 全部有定义、不 trap** | 修订版 §6.6 改写为现行/ADR-40；trap 提案标待拍板（D-04），并指出 TPACK 输出与“非法字节”的冲突 |
| **CR-15** | §9.1 缺失列表包含 `mhartid`；`misa` 说必须补 | `mhartid=0xF14` 一直已实现；**2027-01-01 已补 `misa=0x301`**（双 VM 只读写忽略，`tests/vm_misa.py` 21 PASS）；`mcycle`/`minstret`/`mvendorid` 等仍缺 | `mhartid`/`misa` 已闭合；其余计数器/身份 CSR 留后续 |
| **CR-16** | §9.1：`mtime=0xB01`、`mtimecmp=0xB02`（无冲突提示） | **2027-01-01 已按 D-05 迁移私有过渡**：mtime=0x1000、mtimecmp=0x1001；0xB00=mcycle、0xB02=minstret 可写归位、0xC01=time 只读；`tests/vm_csr_d05.py` 27 PASS；ACLINT MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS；标准 64-bit 宽度未实现） | 0xB02 冲突已解除；ACLINT MMIO 已按 40-trit 平台适配实现（标准 64-bit 宽度未实现） |
| **CR-17** | §2.4/§3.2：`rd/rs1/rs2` 32..80 必须触发非法指令 | **2027-01-01 已修（D-07）**：CVM `decode_one` 按格式检查 R/I/S/B 合法寄存器字段；PyVM `step` 同步按格式检查；I 的 rs2、S/B 的 rd、U/J 的 rs1/rs2 仍按立即数片段处理。`tests/vm_illegal_d07.py` 双 VM 33 PASS。 | 已关闭；保留跨 VM 回归锁 |
| **CR-18** | §7：TC 子格式 6 个（0..5）；未提无效子格式；§2.4 称未定义组合必须非法指令 | **2027-01-01 已修（D-07）**：CVM `decode_one` 的 TC 路径与 PyVM `step` 的 TC 分支对 sf 6/7/8 触发 `CAUSE_ILLEGAL_INSTRUCTION`；sf 0..5 行为不变。`tests/vm_illegal_d07.py` 33 PASS。 | 已关闭 |
| **CR-19** | §9.2 列 `CAUSE_ILLEGAL_TRYTE`、`CAUSE_ILLEGAL_2BT`、`CAUSE_LOAD_MISALIGNED`、`CAUSE_STORE_MISALIGNED`、`CAUSE_ECALL_M` 等 | 当前仅实现/使用：`CAUSE_ILLEGAL=2`、`CAUSE_BREAKPOINT=3`、`CAUSE_ECALL_U=11`、`CAUSE_MTIMER=(1<<63)|7`、`CAUSE_MSI=(1<<63)|3`（`vm/c/vm.c:79-85`、`isa/isa.py:105-108`）；无 misalign/hole/2bt trap；M 态 ECALL 直连 `syscall_vm`，无 `CAUSE_ECALL_M` | 修订版 §9.2 只列已实现；其余标“未实现” |
| **CR-20** | §4.5：未对齐访问触发 `LOAD/STORE_MISALIGNED`；§4.5 又写 LB/LH 可自由对齐 | 当前 `load_word_nl`/`load_tryte` 无对齐检查（`vm/c/vm.c:1214-1268` 等）；无 misaligned 异常；草稿自身前后矛盾 | 修订版 §4.5 标未实现/待拍板；不改 VM |
| **CR-21** | §6.2：`aq/rl` 必须按 RISC-V A 扩展定义 | `isa.INST` A 指令只有 funct/funct2 编码（`LRW`/`SCW`/`AMO*`），无 aq/rl 位；VM 用共享锁/version 维护保留，无 RISC-V A 内存序位语义（`vm/c/vm.c:1447-1478`、`vm/py/vm.py:lr_valid`） | 修订版 §6.2 标未实现（D-09） |
| **CR-22** | §8.1：“syscall = 普通函数调用（blob 在地址 20，JAL 进入）——不是特权切换” | ISA 层：`ECALL` 在 M 态调用 `syscall_vm`（VM 直连 syscall ABI，不改 priv；`vm/c/vm.c:2010,2273`），U 态 trap cause 11；`ternary-abi-minimal.md` §6 也记 ECALL/a7 约定。“blob@20/JAL”是 `P0-1-binary-c-model` 的二进制 C 自举保留符号（`__tri_syscall`）特例（`docs/P0-1...:331-338`），不是 ISA syscall 定义 | 修订版 §8.2 改正；该 ABI 特例留给 P0-1/ABI 文档 |
| **CR-23** | §10：“栈帧向下生长，`sp` 必须 8 tryte 对齐” | 当前编译器栈向**高地址**生长：prologue `s0=旧sp+16`、`sp += framesize`（`cc/cg/be_cg_hir.c:4109-4142`；设计文档 §? 亦述栈向上）；`framesize=16+ns*8+spill+fspill+call_bytes`，`spill` 是 `type_size` 之和（可为 1 等非 8 倍数，`be_cg_hir.c:4074-4081`），故 **不保证 sp 8 对齐**；只有 VLA 分配显式 8 对齐（`be_cg_eval.c:2693`） | 修订版 §10 改正方向；对齐问题列为 ABI 实现缺口（D-10） |
| **CR-24** | §12：TriRV20/TriRV80/TriRV320V/TriRV640V 与 TriRV40G/TriRV40A 等 profile 写成规范表 | 仓库只有 TriRV40 实现（且仅已实现子集：A 已补齐 11 条、FMA 已补齐（ADR-63）；F 仍缺符号注入/min-max/class/moves/unsigned FCVT/fcsr 等）；TriRV80 完整 64 位是 ADR-01 v2 S2 立项；无 multi-profile 代码 | 修订版 §12 全部标**规划（未实现）**，并注 TriRV40G 未完整达标 |
| **CR-25** | §9.1：`mstatus` 直接列 `MIE=1<<3`（与草案 §13 的“纯 trit”方向/审核意见 A 冲突） | 现行 `isa.py`：`MSTATUS_MIE=1<<3`、`MPIE=1<<4`、`MPP_SHIFT=11`、`MIP_MTIP=1<<7`；`CAUSE_MTIMER=(1<<63)|7`、MSI=`(1<<63)|3`；`priv` 0/3；这是当前实现 | 修订版 §8/§9 如实写现行；纯 trit 切换标 D-02 待拍板 |
| **CR-26** | §5.1“相对 RV32I 缺 FENCE.TSO/PAUSE” | 正确：`isa.INST` 无 `FENCE.TSO`/`PAUSE`；`FENCE`/`FENCE.I` 在 VM 均 NOP（`vm/c/vm.c:2020-2021`、`vm/py/vm.py:1072-1073`） | 修订版保留此缺项说明（无改动） |
| **CR-27** | §11：opcode 24–26“建议冻结给 TB/TV/长指令前缀”；F12 说成冻结 | 24/25 未分配；26 已由 ADR-63 冻结为长指令前缀（class 0 FMA 已实现）；TB/TV 未实现 | 2027-01-02 ADR-63 冻结 opcode 26 为 40-trit 长指令前缀（class 0 FMA 已实现）；24/25 仍保留，TB/TV 未实现 |
| **CR-28** | §2.1/F13：“必须写进 `misa` 的 `I` 位”作为 IALIGN 开关 | `misa` 无实现；RISC-V `misa` 的位是扩展存在位，不是 IALIGN 字段；TriRV 也无该设计 | 修订版 §2.1/§13 将 IALIGN 与 misa 分开列为待设计（D-03/D-06） |
| **CR-29** | §6.4：Zicsr 操作数序“与 RISC-V 相反” | 正确（`isa/asm.py` 解析 `CSRRW rd, rs1, csr`；设计文档 §11.2/ADR-08 既有决定）；`MRET/WFI` 编码已改正 | 修订版保留 F7 现行语义 |
| **CR-30** | §4.1/F2：3 补码无 `INT_MIN/-1` 溢出 | 正确：3^n 奇、`HALF=(3^n-1)/2`、`HLF` 对称；`-(-HALF)=+HALF` | 修订版保留 F2（仅补 `n=40` 数值） |
| **CR-31** | §4.5/§5.1：`LWU` 与 `LW` 的“符号扩展阈值” | 见 CR-07/CR-08；`LW` 为全字无扩展；`LWU` 不存在 | 修订版改正 |

**纠正为“正确”的项**（未判错）：`3^40` 数值/65.91% 容量、TF20/TF40 参数、`x0` 硬连零（C/PyVM 都实现）、`CSRRW` 操作数序、`TSEXT` 定义、`DIV/REM` 截断方向（除除零外）、`SLL/SRL/SRA` 的 3 的幂语义（除 SRA floor/符号填充部分）、`3 补码` 无溢出性质、`FENCE.TSO/PAUSE` 缺项、Zicsr 高区地址算术。`misa`/`LWU`/`mhartid` 等按上述修正。

**未逐条核对、不得视为已确认的内容**：
- 草稿 §1.1 的 `TriRV20/80/320V/640V` 容量数值只是算术推导，不代表已实现或已冻结 profile；
- 草稿 §6.3 关于 `TF20` “精度 2^-20.6~2^-22.2 / TF40 2^-44.4~2^-46.0”的区间、以及 `ADR-03 (1+7+32)` 的收益数字是提案推演，本审查只核对到：`TF40` 现行是 `1+10+29`、`TF20` 是 `1+5+14`、符号与特殊值编码如 §6.3；
- 草稿 §2.4 “funct3/funct7 未定义组合必须 trap”对全宽指令基本成立（`decode_one` 无匹配→`OP_ILLEGAL`），但对 **TC 子格式 6..8** 不成立（見 CR-18）；对 `S/B` 的 `rs` 片段不适用（它们是立即数位，不是寄存器号）。

---

## 2. 特权架构规范 v1.0 审核意见：代码侧可核实项

> **重要前置**：本工作区与主仓库均没有 `docs/trirv-privileged-spec-v1.0.md`，也没有特权规范正文（已检索 `/data/trit`、`/tmp`、`/home/yanli` 无 `CAUSE_INT_FLAG`/`SvB39`/`hgatp` 文本）。因此“7 处补钉”“1 处重大决策”无法对正文落盘；以下只核对审核意见中**可独立验证**的断言与冲突。

> 官方 CSR 号核对来源：[RISC-V Privileged Architecture, Control and Status Registers (CSRs), v20260120](https://docs.riscv.org/reference/isa/v20260120/priv/priv-csrs.html)：`mcycle=0xB00`、`minstret=0xB02`、`mhartid=0xF14`、`misa=0x301`、`stimecmp=0x14D`、`vstimecmp=0x24D`（2027-01-01 抓取核对）。`mtime`/`mtimecmp` 不在标准 CSR 表（`time=0xC01` 是标准 CSR；`mtime`/`mtimecmp` 为 CLINT MMIO）。

| 审核要点 | 核实结果 | 结论/待决 |
|---|---|---|
| **`0xB02` 与 RISC-V `minstret` 冲突** | **2027-01-01 已解除（D-05）**：`mtimecmp` 迁到 0x1001，`0xB02` 现为可写 `minstret`；`mtime` 迁到 0x1000 | 已修复；`tests/vm_csr_d05.py` 27 PASS；ACLINT MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS；标准 64-bit 宽度未实现） |
| **现行 `mstatus.MIE=1<<3`、`CAUSE_MTIMER=(1<<63)|7`、`priv∈{0,3}`** | 已核实：`isa/isa.py:102-108`；`vm/c/vm.c:76-85`；`priv` 注释 `0=U,3=M`（`vm/c/vm.c:393`），`take_trap` 写 M、`mret` 从 MPP 恢复 | 与审核建议的“纯 trit CSR / `CAUSE_INT_FLAG=2×3^39` / priv 2-trit”冲突；**D-02 待用户拍板**；当前按二进制位布局 |
| **`CAUSE_INT_FLAG = 2×3^39` 的数字** | `3^39=4052555153018976267`；`2×3^39=8105110306037952534`；`HALF=(3^40−1)/2=6078832729528464400`；前者 > HALF（按有符号为负） | 算术成立（审核所说“负域”方向一致）；**代码未实现**，不冲突于数学但冲突于现行编码 |
| **`mhartid` 缺失** | 审核意见（及 ISA 草稿 §9.1）将 `mhartid` 列入缺失；实际 **`0xF14` 只读核号已实现**（`vm/c/vm.c:1132-1134`；`tests/amp_e2e.py:217-218,361-366`）；`misa` 等确实缺 | **`mhartid` 缺项说法错误**；审核意见若指正文则需修正；D-06 只需补 `misa` 等 |
| **`misa=0x301`** | RISC-V 标准 `misa` CSR 地址 0x301；当前已实现 | **2027-01-01 已实现**：`isa.CSR["misa"]` + `isa/misa.py`；MXL=TriRV40，扩展位按 ProfileSpec 置位；两 VM 只读、写忽略；`tests/vm_misa.py` 21 PASS |
| **`satp = 28T PPN + 10T ASID + 2T MODE = 40T`** | 28+10+2=40 算术成立；当前代码无 `satp`/S 态；正文不在仓库 | **无法对照**；且 S 态/页表与 ADR-24 冲突（D-01） |
| **`hgatp` 3 页根表 / `729×8+729×1=6561`** | 729×9=6561=3^8 算术成立；无 H 扩展实现，正文缺失 | **无法对照**；D-01 |
| **`SvT38` = 1.17 EiB、`pmpaddr NAPO3 k=log3(size)`、`mstatus.FS` 三态、`mstatus.XS` 四态冲突等** | 当前无 S 态、无 PMP、无页表、无 H；正文缺失 | **无法验证**；7 处补钉（UXL/SXL 拆 t39/t38、XS 三态或 2-trit、pmpcfg.L=2 自定义、NAPO3 base 对齐、satp.MODE=4 定义/保留、misa 位置/编码、hgatp.PPN 3 页对齐）待正文到位后补，D-11 |
| **7 处补钉 + 2 处建议（ADUE、stimecmp=0x14D / vstimecmp=0x24D）** | 当前 `stimecmp/vstimecmp`、`menvcfg/henvcfg`、AIA、Smepmp、Sstc、Sv* 均无实现；`stimecmp`/`vstimecmp` 是标准 RISC-V CSR 号但属 S/H 态 | 需先有特权规范正文与范围裁决（D-01/D-11）；**本版不落 `trirv-privileged-spec-v1.0.md`**（无正文可改） |
| **`CAUSE_ILLEGAL_TRYTE(24)`/`CAUSE_NONCANON_VA(25)` 支持位** | 当前无此异常码；`misa` 已于 2027-01-01 实现（D-06，只读扩展发现） | 异常码待 D-04；规划扩展位（bits 32..42）当前读 0；2b/trit 非法仅 RTL 规划，VM 不建模 |
| **“成文前禁止改 vm.c”“先文档后代码”** | 本次只新增/修改 docs，未改 `vm.c`/`vm.py`/`isa.py`/`cc/`（见 `git diff --stat`） | 已遵守；后续若选 A/补 `misa` 等需另立实现批次 |

**审核意见列出的待办（原样登记；正文缺失，本版未执行）：**

- **7 处补钉**：(1) `mstatus` 的 `UXL/SXL` 拆为 `t39=UXL`、`t38=SXL`（不能用一个 trit 装两者）；(2) `mstatus.XS` 4 态 vs 1 trit 3 态：裁成 Off/Clean/Dirty，或用 2 trit；(3) `pmpcfg.L=2` 明确为 TriRV 自定义三态（非标准 Smepmp）；(4) NAPO3 的 `pmpaddr[35:0]` 低 `k` trit 必须为 0；(5) `satp.MODE=4` 的 SvB39 补全定义或明确保留（MODE=4..8 reserved）；(6) `misa=0x301` 及 MXL/扩展位排布；(7) `hgatp.PPN` 指向 3 页根表首、硬件按 `PPN/PPN+1/PPN+2` 读、不对齐行为定义。
- **3 处联动点**：(1) `vm.c` `priv` 从 0=U/3=M 迁到 2-trit `(V,mode)` 并同步 `mstatus.MPP`；(2) `misa` 扩展发现（完整 trit 分配）；(3) `CAUSE_ILLEGAL_TRYTE(24)` 与 `CAUSE_NONCANON_VA(25)` 的支持/发现位。
- **2 处建议纳入 v1.0**：(1) `menvcfg/henvcfg.ADUE`（Svadu）；(2) `stimecmp=0x14D` / `vstimecmp=0x24D`（标准 CSR 号已核对；当前无 S/H 实现）。
- **审核意见的成文顺序**：补 7 钉 → 拍板纯 trit CSR 切换 → 补 3 联动 → 补 2 建议 → 落 `docs/trirv-privileged-spec-v1.0.md` → 同步 `isa.py`/`csr_defs.py`/`priv_defs.py` → 更新 ADR-01 v2 的 CSR 纯 trit 迁移清单。**本版只核对了可核实项并登记；前四步需正文/用户裁决，未擅自执行。**

**范围冲突（最需要拍板）**：审核意见把特权规范描述为“M/HS/U/VS/VU + H + AIA + Smepmp + Sstc + Svnapot + Svpbmt + Smstateen + Sscofpmf + Smrnmi + Sdext + Sdtrig + SBI”，而现行 [ADR-24](../DECISIONS.md) 明确“特权态止于 M 态与 U 态，不做 S 态与 PMP；RVV 向量不立项”，当前代码也只实现 M/U + 8 个 CSR + mtime/mtimecmp/mhartid。**在没有用户新裁决前，不能把审核意见里的 S/H/PMP/多扩展规范写成现行 TriRV 承诺**。

---

## 3. 本轮明确未做的事（2027-01-01 核对轮） + 判决后落盘

- 核对轮只做核对/登记；未改 `isa/`、`vm/`、`cc/`、`cpp/` 源码；未重构建 VM/编译器；未运行完整门禁套件。
- 核对轮未改 `mstatus`/`CAUSE`/`priv` 编码，未新增 `misa`/`mcycle`/`minstret`/`mtime` 迁移实现（本轮仍是纯 docs）。
- **2027-01-01 判决后已落盘**：按用户 D-01..D-12 编写 [`trirv-privileged-spec-v1.0.md`](../trirv-privileged-spec-v1.0.md)（完整特权架构 + 逐条实现状态），并新增 [`ADR-60-pure-trit-csr.md`](../ADR-60-pure-trit-csr.md)（纯 trit CSR 待议；原拟 ADR-26（因既有 ADR-26 为 TF40 libm，用户接受 ADR-60 编号）说明见该文件）；同步 ADR-24 补充、DECISIONS 索引、ISA 规范 D 判决状态。**仍纯 docs，未改源码/生成器**；`isa.py`/`csr_defs.py`/`priv_defs.py` 的同步属后续实现批次（后两者当前不存在）。

---

## 4. 待拍板决策登记（D 表；2027-01-01 已判决，结果见 §4.1）

| ID | 议题 | 选项/现状 | 建议/影响 |
|---|---|---|---|
| **D-01** | 特权规范范围 | 现行 ADR-24：M/U-only、无 S/PMP/RVV；审核意见描述：M/S/U + H + 页表/PMP + AIA/Sstc/Sv* 等 | 必须先由用户裁决是否推翻 ADR-24。若采纳审核范围，需要独立的特权规范正文 + S/H 实现批次，不能与当前 v1.0 混写 |
| **D-02** | CSR 表示体系 | 现行：`mstatus`/中断/异常用二进制位（`1<<3`、`(1<<63)|7`）、`priv` 0/3；审核建议 **A：纯 trit CSR + `2×3^39` 中断标志 + 2-trit priv**（B：保留二进制位布局） | 审核推荐 A，但这是**破坏性变更**：要重写 `vm.c` CSR 读写、全部 CSR 测试、ADR-01 v2 迁移清单；当前**未拍板**。建议单列 ADR 后再实施（若 A，需完整旧→新字段迁移表） |
| **D-03** | TC + JALR/IALIGN | 现行：槽制 JALR 取整到 4；流制精确命中否则停机；草稿/审核隐含方案 A：`IALIGN=1 tryte`、不取整；备选 B：TC 打包在 12-tryte 包内 | 需用户拍板；若选 A 需修改 `cvm_align_target`/`vm.py`/汇编器与全部 TC/JALR 契约测试；不选则保持现行并修订草案 F6 |
| **D-04** | 空洞字节/非法 tryte 策略 | 现行 ADR-40 D1/D2：写规范化、读逐 tryte `%243`（不 trap），审计构建仅诊断 exit125；草稿 F9/F10 要求 `243..255` 与 `2b=11` **必须陷阱**（`CAUSE_ILLEGAL_TRYTE` 等未实现） | 变更会破坏既有 ABI D1/ADR-40；需单独 ADR 与测试矩阵；注意 TPACK 输出包含 ≥243 值（CR-14），不能只改 trap 句而不定义分层 |
| **D-05** | `mtime/mtimecmp` 地址 | **2027-01-01 私有过渡已实现**：mtime=0x1000、mtimecmp=0x1001；mcycle=0xB00/minstret=0xB02 可写计数器、time=0xC01 只读；`tests/vm_csr_d05.py` 27 PASS；ACLINT MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS；标准 64-bit 宽度未实现） | 冲突已解除；平台基址见 `isa/platform.py` |
| **D-06** | `misa` 与计数器/身份 CSR | **2027-01-01 已实现 `misa=0x301`**（只读扩展发现；`tests/vm_misa.py` 21 PASS）；`mcycle`/`minstret`/`mvendorid` 等仍缺；`mhartid` 已有 | `misa` 已关闭；计数器/身份 CSR 与 D-05 迁移继续后续批次 |
| **D-07** | 非法指令完整性 | **2027-01-01 已实现**：CVM/PyVM 对 R/I/S/B 合法寄存器字段 `>=32` 与 TC sf 6..8 均触发 `CAUSE_ILLEGAL_INSTRUCTION`；I 的 rs2、S/B 的 rd、U/J 的 rs1/rs2 为立即数片段不误判；`tests/vm_illegal_d07.py` 33 PASS | 已关闭（代码+测试落盘） |
| **D-08** | 草稿 §4.5 的 misaligned 异常 | 当前无对齐检查/无 `CAUSE_LOAD_MISALIGNED`/`STORE_MISALIGNED`；草稿自相矛盾 | 决定“无对齐要求”还是新增异常；若新增需 VM + 编译器 + 测试；建议先声明当前无检查，不要写成已实现 |
| **D-09** | A 扩展 `aq/rl` | 当前无 aq/rl 位/语义；仅 LR/SC 预留与共享锁 | 要么加编码位与语义（需 A 扩展契约/测试），要么在规范中明确“不实现 aq/rl，内存序为 VM 模型”；草稿“必须按 RISC-V”目前不成立 |
| **D-10** | `sp` 8-tryte 对齐 / 栈 ABI | 草稿要求 8 对齐；当前 framesize 含 `spill`（可为非 8 倍数），不保证；仅 VLA 8 对齐 | 要么在编译器帧对齐补齐并按 ABI 测试，要么明确无对齐要求；需与 ABI 文档统一 |
| **D-11** | 特权审核 7 补钉 + 2 建议 | 正文缺失；M/S/U/H/PMP/Sv* 与 ADR-24/当前代码冲突 | 请提供 `trirv-privileged-spec-v1.0` 正文（或路径）；待范围裁决后逐条补钉、落盘、再同步 `isa.py/csr_defs.py/priv_defs.py`（按审核意见顺序；本版未做） |
| **D-12** | Profile/TB/TV/长指令/TriRV80 路线 | 均为规划/建议；无代码 | 保留在 §12 路线图中，不写入现行 v1.0 契约；需要时单列 ADR |

### 4.1 D-01..D-12 判决结果（2027-01-01 用户裁决；本表为准）

| ID | 判决 |
|---|---|
| D-01 | v1.0 规范**完整列出**特权架构（M/U/S/H + H + PMP + AIA + Smepmp + Sstc + Svnapot + Svpbmt + Smstateen + Sscofpmf + Smrnmi + Sdext + Sdtrig + SBI），逐条标注实现状态：M/U + Zicsr + PRIV + 基础异常 = 已实现；S/H/PMP/AIA 等 = **规划中（v2.0 目标）**。ADR-24 是实现范围决策，维持 M/U-only；S/H/PMP/AIA 不阻塞 v1.0。|
| D-02 | v1.0 **维持现行二进制位布局**（`mstatus.MIE=1<<3`、`MPIE=1<<4`、`CAUSE_MTIMER=(1<<63)|7`、`priv∈{0,3}`）；**纯 trit CSR 移 ADR-60**（原拟 ADR-26（因既有 ADR-26 为 TF40 libm，用户接受 ADR-60 编号））待议（v2.0 或后续）。|
| D-03 | v1.0 冻结现行：槽制 JALR 取整到 4 / 流制精确命中；**12-tryte 包 = TRV2 可选（opt-in）取指/译码包契约**（启用时 4 TC 或 3 TI，不混合；不是 4/3 数学必然）；槽制不适用（TC 占 4-tryte 槽，无对齐问题）；方案 A 作为 v2.0 讨论。Python `isa.pack_stream(..., require_12tryte=True)` 与 C `TRV_PACK12=1` 纯 TI 包输出已实现；C 另支持 `TRV_PACK12=1`+`TRV_COMPACT=1` 的纯 TI/纯 TC 包混合流（4 TC 或 3 TI、包内不混用；`tests/tc_pack12.py` 32 PASS）；G-06 已实现。算术/槽制 TC caveat 见 ISA 规范 §7.1；原讨论稿“槽制 JALR 取整到 12-tryte 包边界”是口误，D-03 最终句为准。|
| D-04 | v1.0 冻结 ADR-40：写规范化、读逐 tryte `%243`（不 trap；审计构建 exit125）；F9/F10 的 trap 要求移 v2.0。|
| D-05 | **v1.0 必须迁** `mtime/mtimecmp`（0xB01/0xB02）；**2027-01-01 私有过渡已实现**（0x1000/0x1001），`0xB00=mcycle`、`0xB02=minstret` 可写归位、`time=0xC01` 只读；ACLINT MTIMER MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS；标准 64-bit 宽度未实现）。`tests/vm_csr_d05.py` 27 PASS。|
| D-06 | v1.0 **至少补 `misa=0x301`**（扩展发现唯一入口；按 §11 二进制位图）；**2027-01-01 已实现**（`tests/vm_misa.py` 21 PASS）；`mcycle/minstret/vendor id` 等后续批次。|
| D-07 | **v1.0 修 Bug（2027-01-01 已实现）**：C VM/PyVM 对 `rs1/rs2>=32` 与 TC 子格式 6..8 均触发 `CAUSE_ILLEGAL_INSTRUCTION`；双 VM 回归 `tests/vm_illegal_d07.py` 33 PASS。|
| D-08 | v1.0 **维持现行**（不报 misaligned 异常）；v2.0 讨论。|
| D-09 | v1.0 明确记录“**单核——`aq/rl` 未实现**”；多核版本再实现。|
| D-10 | v1.0 冻结现行：栈向**高**地址生长；`sp` 不强制 8 对齐（只 VLA 显式 8 对齐；改方向会破坏栈帧代码）。|
| D-11 | 特权审核 7 补钉 + 2 建议 v1.0 **冻结现行、v2.0 讨论**；原纯 trit 版本按 D-02 移 ADR-60（附录 A），不写入 v1.0 强制条款。|
| D-12 | Profile/TB/TV/长指令/TriRV80 路线保留为规划（不写入现行 v1.0 契约）；需要时单列 ADR。|

> 判决后的新落盘：`docs/trirv-privileged-spec-v1.0.md`、`docs/ADR-60-pure-trit-csr.md`；本轮未改源码。

### 4.2 D-13 判决（2027-01-01；槽制 TC 处置；已拍板 A）

| ID | 议题 | 选项 | 建议/状态 |
|---|---|---|---|
| **D-13** | 槽制下 TC 的压缩收益/处置 | **已拍板 A**：槽制下 TC 保留（语法兼容），规范明确“槽制无压缩，仅语法兼容”；编译器推荐槽制输出 TI、流制输出 TC。B（槽制禁用 TC）/C（保留但编译器避免）不采用。 | 事实：槽制 TC 占 4-tryte 槽（15 trit 内容 + 5 trit 填充），与 TI 同宽，**无压缩收益**；选 A 不破坏 `encode_c_word` 兼容。本轮仅文档，未改编译器/源码。|

> D-13 已拍板 A：槽制 TC 保留、无压缩收益；编译器推荐槽制 TI/流制 TC。B/C 不采用；本轮只落文档，编译器行为未改。

---

## 5. 下一步

- **D-13 已拍板 A**：槽制下 TC 保留（语法兼容），规范明确无压缩收益；编译器推荐槽制 TI/流制 TC；B/C 不采用。后续实现批次按 A 落 `isa.py`/生成器/测试（本轮纯 docs）。
- **代码实现批次**：D-07 Bug、D-06 `misa` 与 D-05 私有过渡迁移已于 2027-01-01 修复/实现；D-05 的 ACLINT MMIO 已按 40-trit 平台适配实现 → D-03 纯 TC/混合 12-tryte 包规则（Python 校验 + C 纯 TI 包/纯包混合流已落）→ 生成器/文档同步；S/H/PMP/AIA 等留 v2.0。
- **规范同步**：实现前先更新 `isa/isa.py` 真源与测试，再同步 `isa/gen_isa_h.py` 与 `tri-isa.h`；`csr_defs.py`/`priv_defs.py` 当前不存在，若建立则同批登记。
- **非阻塞记录**：文档漂移清理（`ternary-isa-design.md` 旧 45-trit 残留、`ADR-01-v2` 计数）已在 2027-01-01 做过关键修正，余下为历史叙述清理，不阻塞 D-13/代码批次。

---

## 6. 本轮文档变更与证据索引

**已落盘**
- 新增 [trirv-isa-spec-v1.0.md](trirv-isa-spec-v1.0.md)（§1–§13 + 附录 A/B；每条实现结论有源码位置或命令口径）。
- 新增本文件 [trirv-isa-contract-review.md](trirv-isa-contract-review.md)。
- 更新 [ternary-isa-design.md](ternary-isa-design.md)：加现行规范指针；修正 §6 分配现状（23=TC、24–26 预留、111 条指令；后由 ADR-63 增 FMA 8 条→119、26=长指令）与 §11 的 99→109 计数（其余 45-trit 历史段落由文首 ADR-01 v2 注记覆盖，逐段清理留待后续文档批次）。
- 更新 [ADR-01-v2-trit40.md](../ADR-01-v2-trit40.md)：在硬边界“102 条 opcode”处加勘误指向 111 条编码/24 个主 opcode（不改裁决内容）。
- 纳入并更新 [RISCV-ISA-BINARY-REFERENCE.md](RISCV-ISA-BINARY-REFERENCE.md)：把主仓库未跟踪的外规参考文档复制到本 worktree，修正“102 opcode”为 111 条编码/24 个主 opcode（后由 ADR-63 增 FMA→119），并在末尾补“§6 TriRV 现状对拍（2027-01-01 注记）”指向现行规范与待决项（主仓库的原未跟踪文件在同步/提交阶段另行对齐，不在本 worktree 直接改写）。

**本轮实际运行/核对的命令口径（文档证据）**
- `python3 - <<'PY'` 导入 `isa` 统计：`len(INST)=109`、`C_SUBFORMATS=6`、各 opcode 计数（0:10, 1:9, 2:6, 3:4, 4:6, 5/6/7/8:1, 9:8, 10:2, 11:7, 12:2, 13:4, 14:2, 15:2, 16:6, 17:2, 18:9, 19:10, 20:7, 21:6, 22:3）。
- `grep`/`sed` 核对 `vm/c/vm.c`、`vm/py/vm.py`、`float/float.h`、`cc/cg/be_cg_hir.c`、`cc/cg/be_cg_eval.c`、`docs/DECISIONS.md`、`docs/ADR-40-ternary-hole-fetch-contract.md`、`docs/archive/abi/ternary-abi-minimal.md`、`docs/P0-1-binary-c-model.md` 的相关行（见 §1、§2 表内行号）。
- 用 `isa.py` 的 TPACK/TUNPACK 公式复算：TPACK 像集 243 个字节（13 个 ≥243），补集空洞 `[1,20,40,60,79,99,119,138,158,178,197,217,237]`；TUNPACK 对 0..255 均有定义、无 trap。
- `CAUSE_INT_FLAG` 算术核对：`2×3^39=8105110306037952534` > `HALF=6078832729528464400`。
- **未运行**完整测试套件/VM 编译；未改代码，`git diff` 仅文档（见提交/差异统计）。

---

**一句话（2027-01-01 判决后）**：ISA 规范已按实现核对/修正；D-01..D-12 已判决并落盘（完整特权规范 + M/U-only 实现范围、二进制 CSR 布局、槽制 4/流制精确命中 + TRV2 可选 12-tryte 包契约、ADR-40 冻结、mtime 迁移、`misa`、D-07 Bug、单核 `aq/rl`、栈 ABI 等）；**D-13 已拍板 A（槽制 TC 保留、无压缩、编译器推荐槽制 TI/流制 TC）**。D-07 已实现并通过双 VM 回归；D-06 与 D-05 私有过渡已实现；ACLINT MMIO 与其余代码项仍按后续批次推进。
