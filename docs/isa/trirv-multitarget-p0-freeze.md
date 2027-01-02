# 多硬件家族 P0 冻结与交接（P0-1/P0-2/P0-3/P0-4）

状态：**P0-1 已按用户 2027-01-02 批复冻结（上一轮微调版 + 4 处一致性修正）；P0-2/3/4 交接完成；G0 拆分为 G0-SW（已放行，P1-0 基线见 [P1-0-baseline.md](P1-0-baseline.md)）与 G0-HW（独立跟进，未通过）**
依据：[ADR-61](../ADR-61-multitarget-family-architecture.md)、[排期](trirv-multitarget-schedule.md)、[ISA 规范 §12](trirv-isa-spec-v1.0.md)、[P1-0 基线](P1-0-baseline.md)。
范围：本文件记录 P0 冻结结果/盘点/交接；`isa/targets` 字段已按批复冻结；P1-0 实测在 `85deff6` 上完成（读数和分类快照另见 P1-0-baseline.md），其后才进入代码修复/重构。

## 1. P0-1 批准结果（2027-01-02 用户批复）

用户批复：**按上一轮微调版批准 P0-1；G0 拆分为 G0-SW / G0-HW；补 4 处一致性修正**。下表为已批准冻结值（非推荐/待签）。

| # | 决策项 | 已批准冻结方案 |
|---|---|---|
| **D1** | TriRV40G PMP 范围 | 40G v1.0 **不包含 PMP**；PMP/Smepmp 归 **TriRV40A/v2.0**。**U-mode 在 40G 上是逻辑 U 态（CSR 权限 + trap 目标），不是物理内存隔离**；不提供物理内存隔离保证。 |
| **D2** | TriRV40G TF 边界 | 40G 必需 TF = **当前已实现 TF 核心 + FMA 8 条**；缺项（`FSGNJ*`、`FMIN/FMAX`、`FCLASS`、`FMV*`、无符号 `FCVT`、`fcsr/fflags/frm`）为 `TF-full`，**归 40A/v2.0（不留“或 P3”）**。 |
| **D3** | TriRV20E / TriRV20-MCU | **20E = `nreg=16` + TI-E + TM + TT + T-PACK + T-LIT + TC + M/U**（D-1 补钉：T-PACK/T-LIT/TC 作为 ISA 扩展加回 20E）；**20-MCU = 基于 20E 的平台 Profile**（20E + 外设/中断/ACLINT/Timer 平台约定）；**20-MCU 不新增指令，不是新 ISA**，其 ISA 集合与 20E 相同；平台约定不进 `extension_modules`。两者 PMP 同 D1 后置 v2.0；无 PMP 下 20-MCU 的 U-mode 为逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证。 |
| **D4** | 80/320V/640V、TB/TV/TF80 | 只冻结名称/字段/规划，全部后置独立项目；80 冻结 `nreg=32`；320V/640V 的 TV 向量寄存器/指令格式另立 ADR；**TB/TV/TF80 在 v1.0 不分配 opcode/字段语义**；**24/25 保留给 TB/TV（v1.0 不分配），26 已分配给长指令前缀（FMA 用 class 0）——D4 不涉及 26**。 |
| **D5** | 首目标与 H1/H2 | 首软件目标 = **TriRV40G 软件基线**（40G 已实现子集 + 收口）；首 FPGA = **40G 已实现子集**；板卡候选 **Tang Mega 138K Dock 标准版（PG484）**；RTL 建议自研最小 TriRV40G（仓库无 RTL）。**H1/H2 精确范围见 §1.2**。 |
| **D6** | 标准 64-bit ACLINT | v1.0 保留 40-trit ACLINT MMIO（已实现）；标准 64-bit ACLINT 归 80/v2.0 或另立平台 ADR；不阻塞 40G。 |
| **D7** | P1 启动时点 | **先执行 P1-0**：在 `85deff6` 上重跑 L3/Tier1 并固化基线；**先有基线再动代码重构**。 |
| **D8** | G0 拆分 | **G0-SW 立即放行 → 跑 P1-0**；**G0-HW 独立跟进**。采购/人力未批前 H1 上板阻塞，但允许 Verilator/Icarus 搭 H1-sim 骨架。 |

### 1.1 4 处一致性修正（已写入冻结结论）

1. **D4**：24/25 保留给 TB/TV（v1.0 不分配）；**26 已分配给长指令前缀（FMA 用 class 0），D4 不涉及 26**（与 ADR-63 一致）。
2. **D2**：TF-full 归属**选 40A/v2.0**，不留“或 P3”。
3. **D1**：U-mode 语义写死——**40G 的 U 态是逻辑 U 态（CSR 权限 + trap 目标），不是物理内存隔离**。
4. **H1 的 TM**：**H1 不含 TM 硬件——TM 指令走非法指令 trap，由 M-mode/宿主模拟；H2 再补硬件 TM**。

### 1.2 D5 的 H1/H2 精确范围

**H1 包含**：
- 40-trit TI（整数基础）；
- 最小 M-mode（`mstatus/mtvec/mepc/mcause/mtval/mscratch`）；
- Zicsr 基础；
- USB3.0 / UART（宿主向量比对）；
- 稀疏 FF 或 `9×512` B-SRAM 分 bank（`9×512` 在 Tang Mega 138K 上占 18/340 = **5.29%**，够、不贵）。

**H1 不包含**：TM（乘除）——走非法指令 trap 由 M-mode/宿主模拟，**H2 再补硬件 TM**；A 扩展；U-mode；ACLINT；TF/FMA；AE350 Linux；PCIe 2.0。

**H1 目标**：**“点亮 + 逐条比对 VM 向量”**，不是“能跑完整 40G”。**H2 再补**：TM、A、U-mode、ACLINT、可选 TF/FMA。

### 1.3 D3 的 20E/20-MCU 补钉（D-1 更新）

- **TriRV20E** = `nreg=16` + TI-E + TM + TT + T-PACK + T-LIT + TC + M/U；T-PACK/T-LIT/TC 是 ISA 扩展，跟 ISA 走，加回 20E；PMP 后置 v2.0。
- **TriRV20-MCU** = 基于 20E 的平台 Profile：20E + 外设/中断/ACLINT/Timer 平台约定；**20-MCU 不新增指令，不是新 ISA**，ISA 集合与 20E 相同（含 T-PACK/T-LIT/TC）。平台约定写在 `notes`，不占 `extension_modules`。若需要“最小 20E”，另立 `20E-min`（不是当前 20E 定义）。
- **D-2**：20E/20-MCU v1.0 不含 PMP，PMP 后置 v2.0；无 PMP 下 20-MCU 的 U-mode 是逻辑 U 态（CSR 权限 + trap 目标），不是物理内存隔离。

### 1.4 G0 拆分与 P1-0 状态

- **G0-SW：已放行**。P0-1 已获批、7 Profile 字段已冻结；P1-0 已在 `85deff6` 完成（L3/Tier1/selfhost_std_lock/diffid 读数与分类见 [P1-0-baseline.md](P1-0-baseline.md)）。P1-0 的结果是**带分类账的红基线**（Tier1 301 PASS / 12 FAIL；L3 rc=1；diffid rc=2），不是全绿；P1 修复/重构必须带着这本账进入。
- **G0-HW：未通过，独立跟进**。board/RTL/预算/人力/接口未确认；H1 上板阻塞，但允许先搭 H1-sim（Verilator/Icarus）骨架；H2 未启动。

### 1.5 2027-01-02 后续决策（D-1/D-2/D-3）

- **D-1**：T-PACK/T-LIT/TC 加回 20E（作为 ISA 扩展）；20E 最终形态 = `nreg=16` + TI-E + TM + TT + T-PACK + T-LIT + TC + M/U；20-MCU 保持基于 20E 的平台 Profile（ISA 与 20E 相同，不新增指令；平台约定为中断/外设/ACLINT/Timer）。若用户要“最小 20E”，另立 `20E-min`，不影响当前 20E。
- **D-2**：20E/20-MCU 的 PMP 后置到 v2.0（与 40G 同 D1 判决）；无 PMP 下 20-MCU 的 U-mode 不提供物理内存隔离保证。
- **D-3**：3 个历史失败套件（`arena_unit`、`w53_hir_oracle`、`tcc_selfhost_probe`）**暂不登记 XFAIL**；先修 `strtol` 再复测。修复后：若 3 个恢复 → 记录为“strtol 修复连带”，不需 XFAIL；若仍 FAIL 且确认是长期缺陷 → 才登记 XFAIL + 退出条件 + 责任人；若仍 FAIL 且确认真 bug → 继续 FAIL。新读数单列，不覆盖 `85deff6` 原快照。
- **P1-5c 执行结果（2027-01-02，编译器源码 `37bc0c9`）**：P1-5a `strtol` 与 P1-5b 包遮蔽已修；`hir_general_c` golden 仅 3 条预期变化后重冻并复测 221/0；unsafe 同批重锚 410/410；diffid 基线前移 `72c1bc1 → 37bc0c9`，复测对象 41/41 + 链接 4/4 + ASan 0；Tier1 **313 套 310 PASS / 3 FAIL**（剩余 `arena_unit`、`w53_hir_oracle`、`tcc_selfhost_probe`，按 D-3 未登记 XFAIL）；L3 仍为历史 75e9 步耗尽（pc=520644）。详见 [P1-0-baseline.md](P1-0-baseline.md) §8。

## 2. 目标字段表（P0-2 产出；冻结字段与目标模型字段）

### 2.1 七个 Profile 冻结字段（2027-01-02，来自 `isa/targets`）

| Profile / id | width_family/xlen | word_trytes | nreg | 冻结 extension_modules | privilege | 状态/vm |
|---|---:|---:|---:|---|---|---|
| TriRV20E / `tri_rv20e` | 20 | 4 | 16 | TI-E, TM, TT, T-PACK, T-LIT, TC, M/U（PMP 后置 v2.0） | M,U | planned / false |
| TriRV20-MCU / `tri_rv20_mcu` | 20 | 4 | 16 | TI-E, TM, TT, T-PACK, T-LIT, TC, M/U（与 20E 相同；平台约定在 notes） | M,U | planned / false |
| TriRV40G / `tri_rv40g` | 40 | 8 | 32 | TI, TM, TA, TF（TF-core+FMA 8 条）, TT, T-PACK, T-LIT, TC, Zicsr, Zifencei, M/U（不含 PMP） | M,U | partial / true |
| TriRV40A / `tri_rv40a` | 40 | 8 | 32 | TriRV40G + HS/VS/VU/H, SvT26/32/38, 64 PMP, Smepmp, ACLINT, Sstc, AIA, Smstateen, Zicntr/Zihpm, Sscofpmf, Sdext, Sdtrig, SBI, TB, TF-full | M,U,S,H,VS,VU | planned / false |
| TriRV80 / `tri_rv80` | 80 | 16 | 32 | TriRV40A 超集 + 80-trit satp/PTE + 原生全 64-bit + TF80 + TB（仅规划） | M,U,S,H,VS,VU | planned / false |
| TriRV320V / `tri_rv320v` | 320 | 64 | 32 | TriRV40A/80 + TV（64 B base-243）+ 512-bit SIMD（仅规划） | M,U,S,H,VS,VU | planned / false |
| TriRV640V / `tri_rv640v` | 640 | 128 | 32 | TriRV80 + TV（128 B base-243）+ 1024-bit GPU/SIMT（仅规划） | M,U,S,H,VS,VU | planned / false |

> 注：以上为**已批准冻结值**；`vm/c/cvm_targets.h` 已由 `python3 isa/gen_cvm_targets.py` 重新生成。`TriRV40G` 状态仍为 `partial`（P1-0 软件基线未收口；不能声称完整 40G）。PMP/TF-full 归 40A/v2.0；TB/TV/TF80 仅规划、24/25 保留、26 属 ADR-63。D-1 补钉后 20E/20-MCU 均含 T-PACK/T-LIT/TC；D-2 下两者 PMP 后置 v2.0。

> **P1-1 落地（2027-01-02）**：`isa/targets/spec.py` 已增加 `WidthFamily`/`TargetABI`/`BackendTarget` 类型化视图与校验器；仅 TriRV40G 冻结完整 ABI/后端字段，未获 D-1/D-2/D-4/子 ADR 决定的字段保持 `None`/`pending`；`isa/gen_target_params.py` 生成 `tests/targets/target_params.json` 与 `vm/c/target_params.h`。详见 [trirv-target-model.md](trirv-target-model.md)。

### 2.2 Target 模型字段（ADR-61 D-61-A 落地清单）

| 层 | 字段 | 当前是否有真源 | 说明/缺口 |
|---|---|---|---|
| WidthFamily | `xlen_trit`, `word_trytes`, `nreg`, `nreg_field_trits`（寄存器字段宽度；当前 4 trit） | 部分：`isa/targets/spec.py` 有 xlen/word/nreg | 缺寄存器字段/保留码策略、指令字宽、立即数字段宽度、访存宽度、TF 宽度 |
| WidthFamily | `mod_x = 3**xlen`, `half_x`, `signed_encoding`（3 补码） | 派生（`isa.py` 仅 40） | 需按 Profile 派生/生成；当前 `MOD_X`/`HALF_X` 全局 40 |
| ProfileSpec | `extension_modules`, `privilege_modes`, `implementation_status`, `vm_available`, `pending_fields` | 有（ProfileSpec） | P0-1 已冻结 PMP/TF-full/TF80/TB/TV 边界；更细的 scope/条目数待 40A/80 子 ADR |
| ProfileSpec | `instr_width_trits`（当前 20）、`long_instr_width`（40）、`imm7/imm13`、`csr_raw/valid_space`、`freg_count`、`atomic/tf/vector` | 部分为全局常量 | 需决定是否跨家族固定；20/80 宽度家族的指令字/寄存器字段需子 ADR |
| Target/ABI | `char_trytes`（1）、`int_trytes`/`ptr_trytes`（=word_trytes）、`long_long_trytes`、`align_trytes`、`sizeof`/对齐规则 | 散落常数 | 当前编译器按 8 tryte/8 对齐硬编码；需单一 ABI 表 |
| Target/ABI | `stack_growth`（当前向高地址）、`stack_align`（当前不强制 8；VLA 对齐 8）、`frame_base`/`framesize` 公式、`arg_regs`（a0-a7）、`ret_regs`（a0/a1）、`syscall_abi`、`binary_c_mode` | 文档/代码散落 | 需 target 字段驱动；改方向/对齐是 ABI 破坏性变更，须另立 ADR |
| BackendTarget | CLI target/profile 选择、默认 target（已定 TriRV40G）、指令选择/寄存器分配/帧/常量池/浮点/向量 lowering、对象/链接/libc 选择 | 无 | P2 实现；P0 只冻结字段/CLI 计划 |
| 验证 | `golden`（40 逐字节）、`vm_targets/<id>`、`tests/targets/<id>`、双 VM 差分 | 部分 | 当前只有 `tri_rv40g` 可运行；其他 6 个 planned，测试槽位是 README，不是实现 |

## 3. 硬编码清单（P0-2 产出；按类目列主入口）

> 行号基于当前 HEAD；目标是把下列常量改为 TargetSpec/生成器驱动，且 **TriRV40 golden 不漂移**。注释/字符串里的 40/8 仅作标记，不单独列全；主入口如下。

### 3.1 ISA/编码/生成器

| 文件:行 | 当前常量/逻辑 | 目标字段 | 替换/验证计划 |
|---|---|---|---|
| `isa/isa.py:8` | `NREG = 32` | WidthFamily.nreg | 改为 profile 参数；20E/20-MCU 16；保留 40 默认 |
| `isa/isa.py:9` | `XLEN = 40` | xlen_trit | 从 profile 派生；`MOD_X/HALF_X` 同步 |
| `isa/isa.py:10-11` | `MOD_X = 3**XLEN`, `HALF_X` | mod_x/half_x | 派生，不硬写 40 |
| `isa/isa.py:83-87` | `LONG_W=40`, `LONG_OPCODE=26`, class/FMA 字段 | 指令字/长指令宽度/扩展字段 | D4 已冻结：TB/TV/TF80 仅规划、v1.0 不分配 opcode/字段语义；24/25 保留给 TB/TV；26 属 ADR-63，不归 D4；跨家族长指令策略由 P1-1 子 ADR 确认 |
| `isa/isa.py:161-167` | CSR 4320/4374/729 拓扑常量（ADR-64） | CSR 地址域/字段宽度 | 家族若沿用 7-trit 低/高区，保持；20/80 需单独 ADR |
| `isa/isa.py:233` | `TSEXT` 低 5 trit（1 tryte）符号扩展 | xlen/word width | 按 word_trytes 参数化 |
| `isa/isa.py:299-303` | `s/u` 使用 `MOD_X/HALF_X` | mod/half | 派生 |
| `isa/isa.py:369,419` | 寄存器 `< NREG`、`rd/rs1/rs2/rs3 >= NREG` | nreg/保留码 | 由 profile nreg 驱动；16 GPR 的保留码需测试 |
| `isa/isa.py:492` | `C_REGS` 8 个压缩窗口寄存器 | Profile/TC 配置 | D-1：TC 加回 20E（20E/20-MCU 同 ISA）；20E 的 TC 窗口/编码由 P1-1 子 ADR 确认 |
| `isa/isa.py:569,593` | 流宽 TC=3/全宽=4/长指令=8 tryte；12-tryte 包拒绝长指令 | 指令字宽/pack 契约 | D4 已冻结 TB/TV/TF80 不分配 opcode/字段语义；20-trit 家族 20-trit 基础指令/长指令跨家族策略由 P1-1 子 ADR 确认 |
| `isa/gen_isa_h.py` / `tinycc/tri-isa.h` | 固定 119 条指令/固定 20-trit 编码宏 | 生成器 target 参数 | P1-2 以 target 表生成；40 golden 字节锁 |
| `isa/gen_cvm_targets.py:77-87` | 从默认 profile 生成 `CVM_DEFAULT_*`/CSR 地址 | 生成器默认 target | 已为 target 化开端；需支持按 target 生成/校验 |

### 3.2 VM

| 文件:行 | 当前常量/逻辑 | 目标字段 | 替换/验证计划 |
|---|---|---|---|
| `vm/c/vm.c:41-47` | `XLEN/NREG/WORD_TRYTES` 来自生成头，但 `_Static_assert` 锁 40/32 | WidthFamily | 去掉仅 40 断言；按 target 生成/静态断言合法组合 |
| `vm/c/vm.c:114-120` | `POW3[XLEN+6]`、`MOD_X/HALF_X` | xlen/mod | 已用 XLEN 派生，保留；查 `POW3` 容量与 80/320 的溢出策略 |
| `vm/c/vm.c:98` | `NCSR 900` | CSR 表/地址 | 按 target 生成/校验，避免非 40 越界 |
| `vm/c/vm.c:383-435,461,764` | 寄存器检查/`reg[NREG]` | nreg/保留码 | 16 GPR target 需测试；非 40 分支不得静默钳制 |
| `vm/c/vm.c:1461,1472` | 移位 `sh>=XLEN` | xlen | 已用 XLEN；80/320 需测试大宽度/模 |
| `vm/c/vm.c:1619,1861-1870` | LR 区间、上下文保存按 `XLEN/5`、`NREG`、`WORD_TRYTES` | word_trytes/nreg | 已 partly 参数化；16 GPR/20-trit 需测试 |
| `vm/c/vm.c:2050-2170` | TF/TC/FMA/系统调用等执行分支的 40-trit 语义 | 扩展/宽度/target | 按 Profile feature gate；非 40 未实现必须显式拒绝 |
| `vm/py/vm.py:30-36` | `_PROFILE = _get_profile("tri_rv40g")`；`NREG` 默认 32 | 默认 target | 去掉默认 profile 硬编码；由入口注入；VM 目标矩阵按 profile |
| `vm/py/vm.py:819,888+` | 取指用 `isa.MOD_W`；算术用 `MOD`；FMA/TF/TC 固定逻辑 | 指令字/扩展/宽度 | 参数化；20/80 测试 |
| `vm/targets/<id>` / `vm/core` | 仅 `tri_rv40g` 可运行；其余 6 个 `planned` | 目标运行时 | 保持不伪报；P1-3 参数化后逐个点亮 |

### 3.3 编译器 / ABI / 运行时

| 文件:行 | 当前常量/逻辑 | 目标字段 | 替换/验证计划 |
|---|---|---|---|
| `cc/cg/be_shared.h:349` | 类型串注释/约定 `int 与指针 = 8 tryte`，结构体按 8 对齐 | TargetABI.int/ptr/align | 改为 target-driven；40 golden 锁 |
| `cc/type.c:584` | `t->size = width<=64 ? 8 : ...`；`t->align=8` | ABI 类型尺寸/对齐 | 改为 `int_trytes/align` 参数；TF/宽类型按 target |
| `cc/cc_backend.py:43` | `WORD_TRYTES = 8` | word_trytes | 从 target 读取/生成 |
| `cc/cc.py:91,603` | `WORD_TRYTES=8`、`WORD=8` | word_trytes/int/ptr | 由 target 表驱动 |
| `cc/cc.py:652,739` | 求值栈/常量“40-trit 字=8 tryte” | xlen/word | 参数化；常量装入按 target 宽度 |
| `cc/cc.py:1226` | `P345 = 3 ** 40` | mod_x | 从 target 计算；禁裸 40 |
| `cc/hir.h:29-33` | 目标字 40 trit 总落在 lo、hi=0 | xlen/word 表示 | 80+ 需双字/hi 支持；先按 target 配置 |
| `cc/arena.h:53-61` | 指针宽 8 tryte/对齐、`ARENA_DEFAULT_CHUNK = 4320 * sizeof(void*)` | ptr/align/分配参数 | 先按 target 参数；注意自举堆预算 |
| `cc/cg/be_cg_hir.c:4129-4141` | `framesize=16+ns*8+spill+fspill+call_bytes`；sp 向高地址增长；`ADDI sp,sp,framesize` | ABI 帧/栈/对齐 | 引入 target ABI 帧公式；20/80 重新推；VLA/对齐单独测试 |
| `cc/cg/be_cg_record_emit.c:1020` | 帧保存区/字宽 9→8 tryte 重推（ra@−16、字宽8、帧顶41） | ABI 帧/字宽 | 形成 target 帧布局表；40 golden 不变 |
| `cc/cg/be_cg_record_emit.c:31,45,744` | 记录/访存注释按 8 tryte/40 trit | 编码/ABI | 查硬编码偏移；由 target 生成/校验 |
| ABI 规则（`docs/isa/trirv-isa-spec-v1.0.md` §10） | `a0–a7` 参数、`a0/a1` 返回、`ECALL` syscall、栈向高、不强制 8 对齐、VLA 8 对齐 | TargetABI | 冻结为 `tri_rv40g` 的 ABI；20/80 另立 ABI 表 |
| `cc/cg/be_cg_hir.c` / `cc/cg/be_shared.h` 等 | 其它出现的 8/40/32 常量（`grep -nE '40|WORD_TRYTES|8 tryte|32'`） | 逐项 target 字段 | P2-1/P2-2 逐项替换；每批加 40 golden 回归 |

### 3.4 测试/门禁中仍默认 40 的入口

| 入口 | 现状 | 目标 |
|---|---|---|
| `tests/vm_target_matrix.py` | 仅最小 TriRV40G 双 VM 对拍（13 PASS） | 扩展到 7 Profile 目标矩阵；未实现 Profile 显式 SKIP/FAIL |
| `tests/targets/<id>/` | 仅状态 README | 每 Profile 独立 ISA/VM/ABI/编译矩阵 |
| `tests/cc_itab_lock.py` / `isa/test_isa_completeness.py` | 锁 119 条/40-trit 编码 | 作为 40G golden；非 40 target 走目标表生成用例 |
| `tests/run_all_tests.py` 系列 | 40 回归为主 | 增加 target 参数化套件；40 零回归 |

## 4. v1.0 闭项清单（P0-3 产出 + P1-0 实测）

| 项 | 状态/证据 | 责任/验收 | 下一步 |
|---|---|---|---|
| **D-05** `mtime/mtimecmp` 迁移、`mcycle/minstret` 归位、`time` 只读 | **已实现**：`tests/vm_csr_d05.py` 27 PASS、`tests/vm_aclint_d05.py` 9 PASS（40-trit ACLINT MMIO） | VM/ISA；后续 40 golden 回归锁 | 无需再开；D6 仅决定标准 64-bit ACLINT 的 v2/80 归属 |
| **D-06 `misa`** | **已实现**：`tests/vm_misa.py` 21 PASS；MXL/扩展位按 ProfileSpec | VM/ISA；Profile 表扩展位一致性 | 无需再开；P1 Profile 生成需接 `isa/misa.py` |
| **D-07 保留寄存器码/TC sf6..8** | **已实现**：`tests/vm_illegal_d07.py` 33 PASS | VM；非 40 target 16 GPR 保留码另测 | 40 关闭；P1 参数化时扩展 |
| **D-03/G-06 12-tryte 包** | **已实现**：`tests/tc_pack12.py` 32 PASS；D-03 槽制 4/流制精确冻结 | VM/编译器/加载器 | 40 关闭 |
| **A 扩展 11 条** | **已实现**：`tests/vm_amo_extra.py` 6 PASS；`TA(11)` 已补齐 | ISA/VM/编译器 | 40 关闭；20E/20-MCU 的 ISA 集合以 P0-1 D3 为准，不含 TA |
| **FMA 长指令（ADR-63）** | **已实现**：`tests/fma_e2e.py` 114 PASS；C 编译器 `.trvo` 对象输入支持 | ISA/VM/编译器 | 40 关闭；它不替代 TF-full 缺项，也不属于 D4 |
| **L3/Tier1 基线** | **P1-0 @85deff6 实测（2027-01-02）**：L3 rc=1（`strtol` 未定义，非历史 75e9）；Tier1 313 套 **301 PASS / 12 FAIL**（1424.0s）；selfhost_std_lock 266/0；diffid rc=2（基线过期+strtol）；分类见 [P1-0-baseline.md](P1-0-baseline.md) | 编译器/VM/测试；P1 先修基线再重构 | 已修复 0；历史 3 FAIL 仍在；新增 9 套分类（strtol 5、isa 包遮蔽 2、golden 1、unsafe 棘轮 1）；先修 strtol/导入，再重锚 golden/diffid；D-3：暂不 XFAIL，先修 `strtol` 后复测 3 个历史失败 |
| **CVM/PyVM 对齐（v1.0 范围）** | 已有 `vm_target_matrix` 13 PASS、`vm_misa` 21 PASS；P1-0 目标布局 118/0；但 CVM 仍有 40/32 静态断言，非 40 target 未实现 | VM；P1-3/P1-6 二批 | 40 范围内保持双 VM 差分；非 40 在 P1-3 参数化后验收 |
| **40G Profile 缺口（PMP/TF-full）** | **P0-1 已划界**：PMP/Smepmp 与 TF-full 归 40A/v2.0，不再是 40G v1.0 必需项；40G 状态仍 partial 因 P1-0 软件基线未收口 | 40A/v2.0；P3-1 | 不再把 PMP/TF-full 当 40G 阻塞；不得在软件基线未收口前宣称完整 40G/验证通过 |
| **20E/20-MCU/80/320V/640V** | **P0-1 已冻结（D-1/D-2 补钉）**：20E/20-MCU nreg=16、ISA 集合相同且含 T-PACK/T-LIT/TC（20-MCU 平台 Profile 不新增指令）；PMP 后置 v2.0；80 nreg=32；全部后置 | 按 P3-2/P3-4/P3-5 独立批次 | 首批只做 40G 软件基线收口；20E/20-MCU 软件矩阵随后；80+ 独立立项 |

> **D-3 执行口径（2027-01-02）**：P1-5a 修 `strtol` 后先复测 3 个历史失败套件；暂不把它们标为 `known_gap`。新读数单列在 [P1-0-baseline.md](P1-0-baseline.md) 的后续记录，不覆盖 `85deff6` 快照。

**P0-3 结论**：v1.0 的 D-05/D-06/D-07/G-06/A=11/FMA 已落；当前剩余 correctness 尾项是 **P1-0 分类账中的 L3/Tier1 基线项**（根因包括 `strtol`、`isa` 包遮蔽、golden 漂移、unsafe 棘轮、diffid 基线过期）。40G 的 **PMP/TF-full** 已由 P0-1 划归 40A/v2.0，不再算 40G v1.0 必需项。

## 5. P0-4 H0 决策记录（候选板卡/RTL/测试向量；G0-HW 未通过）

| 项 | 现状/决策 | 状态 |
|---|---|---|
| 目标 FPGA 板卡 | **Sipeed Tang Mega 138K Dock 标准版（GW5AST-LV138PG484）**；资源/映射见 [BOARD-TANG-MEGA-138K.md](../fpga/BOARD-TANG-MEGA-138K.md)（用户提供规格，采购前以官方 datasheet/IDE 支持复核） | 候选；未采购/未上板 |
| 工具链 | Gowin EDA（Linux；标准版 PG484 据称教育版可用，Pro FPG676 需 Standard License 申请）；H1-sim 允许先用 Verilator/Icarus Verilog；开源 nextpnr/Apicula 对 Arora V 支持仍在演进 | 待用户确认授权/安装 |
| RTL 来源 | 仓库**无 RTL/Verilog/SystemVerilog/VHDL/bitstream**；P0-1 建议**自研最小 TriRV40G 可实现子集 RTL**；外部参考需先核许可证/来源/维护 | **未决；阻塞 G0-HW** |
| 首 FPGA 目标（H1） | **H1 = 40-trit TI + 最小 M-mode + Zicsr 基础 + USB3.0/UART（宿主向量比对）+ 稀疏 FF 或 9×512 B-SRAM 分 bank**；**不含 TM（走 trap 模拟）**、A、U-mode、ACLINT、TF/FMA、AE350 Linux、PCIe 2.0；目标是“点亮 + 逐条比对 VM 向量”，不是完整 40G | **范围已冻结；上板阻塞；H1-sim 骨架允许** |
| H2 | 再补：TM、A、U-mode、ACLINT、可选 TF/FMA；H2 未启动 | 未启动 |
| 测试向量契约 | 最小可跑：PyVM/CVM 同一 ISA/编译测试（`tests/vm_target_matrix.py`、`tests/targets/tri_rv40g/`、40 golden/汇编测试）；建议统一输出：`program image (TRV1/TRV2)` + `PC/寄存器/退出码/内存 write trace`；逐条差分；软件 golden 先锁定 | 草案；H1-sim 可先按此搭骨架 |
| 时钟/复位/内存/IO/调试/预算 | 时钟/复位/内存/IO/debug 接口、板卡采购预算、硬件 1 FTE 均**未确认** | **阻塞 G0-HW** |
| 存储映射参考 | base-243 64-bit 满配 4320 项在 Tang Mega 138K 上 18 块 18Kb B-SRAM（4096+512 或 9×512；18/340 = 5.29%）；稀疏 CSR 0 B-SRAM；2b/t 80-bit 另算 | 参考 [BOARD-TANG-MEGA-138K.md](../fpga/BOARD-TANG-MEGA-138K.md)；未综合实测 |
| 结论 | **G0-HW 未通过**；H1 上板阻塞，但允许先搭 H1-sim 骨架；不得在无 RTL/板卡/综合/板测前写硬件收益或排期承诺 | 阻塞 |

## 6. 门 G0 拆分判定（2027-01-02）

### 6.1 G0-SW：**通过/已放行**

| G0-SW 条件 | 状态/证据 |
|---|---|
| P0-1 已获用户批准 | **是**：2027-01-02 批复（微调版 + 4 处一致性修正），见 §1 |
| 7 Profile 定义/字段冻结 | **是**：`isa/targets` 已更新并重新生成 `vm/c/cvm_targets.h`；`tests/vm_target_layout.py` 118 PASS / 0 FAIL；`tests/vm_misa.py` 21 PASS / 0 FAIL；`isa/gen_cvm_targets.py --check` OK |
| 首目标确定 | **是**：TriRV40G 软件基线；H1/H2 范围见 §1.2/§5 |
| P1-0 基线固化 | **是**：`85deff6` 上重跑 L3/Tier1 + selfhost_std_lock + diffid，读数和分类见 [P1-0-baseline.md](P1-0-baseline.md) |
| 注意 | G0-SW 通过**不等于 v1.0 全绿**：P1-0 是带分类账的红基线；P1-5c 已清 `strtol`/包遮蔽/golden/unsafe/diffid，Tier1 降为 310 PASS/3 FAIL，L3 仍 75e9；历史 3 FAIL 与新账分开 |

### 6.2 G0-HW：**未通过（独立跟进）**

| G0-HW 条件 | 状态 |
|---|---|
| 板卡/工具链/预算/人力 | 未确认/未采购；H1 上板阻塞 |
| RTL 来源 | 仓库无 RTL；自研最小 TriRV40G RTL 未启动 |
| H1-sim 骨架 | **允许先搭**（Verilator/Icarus）；不等于 H1 完成/硬件数据 |
| G0-HW 结论 | **未通过**；与 G0-SW 解耦，软件线可先推进 P1 |

## 7. 复现盘点命令（只读）

```bash
# 7 Profile 当前字段
python3 - <<'PY'
from isa.targets import list_profiles
for p in list_profiles():
    print(p.id, p.as_dict())
PY
# 硬编码主入口
grep -nE '^(XLEN|NREG|MOD_X|HALF_X)|LONG_W|C_REGS' isa/isa.py
grep -nE '#define (XLEN|NREG|WORD_TRYTES)|_Static_assert|POW3\[' vm/c/vm.c | head
grep -nE 'WORD_TRYTES = 8|WORD = 8|P345 = 3 \*\* 40|framesize=' cc/cc.py cc/cc_backend.py cc/cg/be_cg_hir.c
```
