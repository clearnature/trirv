# 多硬件家族 P0 冻结与交接（P0-1/P0-2/P0-3/P0-4）

状态：**P0-2/P0-3/P0-4 盘点产出（2027-01-02）；P0-1 推荐方案待用户签字；G0 未通过**
依据：[ADR-61](../ADR-61-multitarget-family-architecture.md)、[排期](trirv-multitarget-schedule.md)、[ISA 规范 §12](trirv-isa-spec-v1.0.md)。
范围：本文件只做 P0 的冻结提案/盘点/交接，不改 `isa/targets` 已登记字段，不改代码行为，不把推荐方案当作已批准。

## 1. P0-1 待决策事项与推荐方案（需用户签字）

| # | 决策项 | 现状/冲突 | 推荐冻结方案 | 备选/风险 | 阻塞 G0？ |
|---|---|---|---|---|---|
| **D1** | **TriRV40G PMP 范围** | Profile 表列 PMP；当前 A=11 已补齐、PMP 未实现；ADR-24/D-01 的 v1.0 实现范围是 M/U-only，PMP 属 v2.0 目标 | **40G v1.0 不把 PMP 作为必需模块；PMP/Smepmp 归 TriRV40A/v2.0**。40G 定义为 M/U-only 自举/裸机宿主目标；若未来要 40G 使用 PMP，再单独开 ADR | 备选：在 40G 实现最小 M-mode PMP（如 8/16 项）；会扩大 v1.0 范围，需先定义条目数/权限/锁定规则，且与 ADR-24 的“PMP v2.0”冲突 | 是（定义会变） |
| **D2** | **TriRV40G TF 缺项边界** | 已实现 FADD/FSUB/FMUL/FDIV/FSQRT、FLW/FSW、FCVT 常规项、FEQ/FLT/FLE + ADR-63 FMA 8 条；缺 `FSGNJ*/FMIN/FMAX/FCLASS/FMV*`、无符号 `FCVT`、`fcsr/fflags/frm` 等 | **40G v1.0 的“必需 TF”冻结为当前已实现的 TF 核心 + FMA 8 条；缺项清单（FSGNJ*/FMIN/FMAX/FCLASS/FMV*/无符号 FCVT/fcsr/fflags/frm）单列为 `TF-full` 后续批次（归 40A/v2.0 或独立 P3 批次）**。若接受本方案，40G 的完成条件不再要求 TF-full 缺项；在 P0-1 签字前 Profile 状态仍为 `partial`，不得宣称完整 TF/40G | 备选：40G 继续要求完整 TF，由 P3-1 一次性补齐 8 类缺项；范围更大、更晚达到 40G 完整 | 是（定义与宣称边界） |
| **D3** | **TriRV20E 16 GPR/TI-E；TriRV20-MCU nreg** | 20E 规范明确 TI-E 16 GPR；20-MCU 的 nreg 在规范未显式冻结（当前 `nreg=None`）；两者均 20-trit/4 tryte；PMP 未实现 | **20E：`nreg=16`、TI-E（16 GPR）+ TM + TT + M/U；20-MCU：`nreg=16`、TI（16-GPR 变体）+ TM + TT + T-PACK + T-LIT + TC + M/U**。两者 PMP 同 D1 后置到 v2.0（或单列）。20E 作为小面积 FPGA 候选，首批实施顺序在 40G 之后 | 备选：20-MCU 用 32 GPR（面积更大、与 40G 寄存器 ABI 更近但失去 20E 极小面积卖点）；若需 20-MCU PMP，则定义最小 PMP 子集 | 是（nreg/编码/ABI） |
| **D4** | **TriRV80/320V/640V、TB/TV/TF80 边界** | 仅有规划表/目录/状态 `planned`；80 的 nreg=32 继承自 40A 但注释标“待 P0 确认”；TF80/TV/TB 无定义、无代码；opcode 24/25 保留 | **冻结名称/字段/目标场景，但全部后置为独立项目**：80 建议 `nreg=32`（继承 40A）；320V/640V 的向量寄存器/指令格式待独立 ADR；**TB/TV/TF80 在 v1.0 不分配 opcode/字段语义**（24/25 继续保留，使用前另立 ADR）；首批只做 40G + 20E/20-MCU 软件矩阵，40A 随后 | 备选：先做 80 而不是 40G/20E？会丢失现有 40G 软件复用优势，不建议；TB/TV 先定义会拖累首批且缺依据 | 是（范围） |
| **D5** | **首目标与首 FPGA 目标** | 排期建议 40G 软件基线；当前无 RTL/bitstream；Tang Mega 138K Dock 已做板卡参照（用户提供规格，待官方复核） | **首软件目标 = TriRV40G 已实现子集 + 40G 缺口收口；首 FPGA 目标 = 同一 40G 可实现子集**（不先选 20E）；板卡候选 Tang Mega 138K Dock（标准版 PG484）；RTL 来源建议**自研最小 TriRV40G RTL**（仓库无现成 RTL，且无预算/人力承诺） | 备选：20E 作首 FPGA（面积更小但当前软件复用少）；采用外部参考 RTL（需先解决许可证/来源/维护）；换板卡 | 是（首目标/资源） |
| **D6** | **标准 64-bit ACLINT 宽度** | 当前 ACLINT MTIMER MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS）；标准 ACLINT 64-bit 寄存器在 40-trit 上如何表示未定 | **v1.0 保留 40-trit 平台适配的 ACLINT MMIO（已实现），标准 64-bit ACLINT 归 TriRV80/v2.0 或另立平台 ADR**；不阻塞 40G 软件基线 | 备选：在 TriRV40 用 2×40-trit/高低字模拟 64-bit ACLINT，需要定义原子读写/地址布局/驱动 ABI；增加 v1.0 复杂度 | 否（不阻塞 G0），但需冻结边界 |
| **D7** | **是否立即开始 P1（40-等价重构）** | P1-6 第一批已建目录/目标表；P1-1..5 未开始；用户要求先冻结再实现 | **建议在 P0-1 签字、P0-2 清单确认后启动 P1**；先做 P1-1/P1-2/P1-3/P1-4/P1-5，默认 `tri_rv40g` 不变，40 golden 锁；P1-6 第二批（CVM 完整参数化）继续 | 备选：P0 未签字前先做只读盘点/测试骨架（不改共享后端）；若直接改共享代码会冒返工风险 | 否（G0 后） |
| **D8** | **人力/预算/硬件资源** | 排期假设软件 1 FTE + 0.5 测试/文档 + 硬件 1 FTE；当前无预算/人力签字；H 线无 RTL/板卡采购 | **软件线：1 FTE + 0.5 测试/文档（推荐）；硬件线：至少 1 FTE + Tang Mega 138K 标准版板卡 + Gowin 工具链/许可预算**；若硬件资源未批，H1/H2 保持阻塞但软件线按排期独立推进 | 备选：单人模式则 40A/80/320V/640V 与硬件线全部顺延；不得用软件 VM 数字冒充硬件数据 | 是（H0/G0） |

**结论**：当前真正需要你拍板的是 **D1/D2（40G PMP 与 TF 边界）、D3（20E/20-MCU nreg/PMP）、D4（80+/TB/TV/TF80 后置）、D5（首目标/FPGA 目标与 RTL 来源）、D8（人力/预算/板卡）**。D6 只是边界冻结，D7 是启动时点。**在签字前 P0-1 仍为 blocked，G0 不通过；本文推荐方案不写入实现。**

## 2. 目标字段表（P0-2 产出；当前字段 + 建议冻结值）

### 2.1 七个 Profile 当前字段（来自 `isa/targets/<id>/__init__.py`，不伪造实现状态）

| Profile / id | width_family/xlen | word_trytes | nreg | 当前 extension_modules | privilege | 状态/vm |
|---|---:|---:|---:|---|---|---|
| TriRV20E / `tri_rv20e` | 20 | 4 | 16 | TI-E, TM, TT, M/U, PMP | M,U | planned / false |
| TriRV20-MCU / `tri_rv20_mcu` | 20 | 4 | **None（待冻结）** | TI, TM, TT, T-PACK, T-LIT, TC, M/U, PMP | M,U | planned / false |
| TriRV40G / `tri_rv40g` | 40 | 8 | 32 | TI, TM, TA, TF, TT, T-PACK, T-LIT, TC, Zicsr, Zifencei, M/U, PMP | M,U | partial / true |
| TriRV40A / `tri_rv40a` | 40 | 8 | 32 | TriRV40G + HS/VS/VU/H, SvT26/32/38, 64 PMP, Smepmp, ACLINT, Sstc, AIA, Smstateen, Zicntr/Zihpm, Sscofpmf, Sdext, Sdtrig, SBI, TB | M,U,S,H,VS,VU | planned / false |
| TriRV80 / `tri_rv80` | 80 | 16 | 32 | TriRV40A 超集 + 80-trit satp/PTE + 原生全 64-bit + TF80 + TB | M,U,S,H,VS,VU | planned / false |
| TriRV320V / `tri_rv320v` | 320 | 64 | 32 | TriRV40A/80 + TV（64 B base-243）+ 512-bit SIMD | M,U,S,H,VS,VU | planned / false |
| TriRV640V / `tri_rv640v` | 640 | 128 | 32 | TriRV80 + TV（128 B base-243）+ 1024-bit GPU/SIMT | M,U,S,H,VS,VU | planned / false |

> 注：上表是**当前源码事实**，不是 P0-1 批准后的定义；D1–D4 的推荐变化见 §1（例如建议 20-MCU nreg=16、40G 去 PMP/TF-full）。

### 2.2 Target 模型字段（ADR-61 D-61-A 落地清单）

| 层 | 字段 | 当前是否有真源 | 说明/缺口 |
|---|---|---|---|
| WidthFamily | `xlen_trit`, `word_trytes`, `nreg`, `nreg_field_trits`（寄存器字段宽度；当前 4 trit） | 部分：`isa/targets/spec.py` 有 xlen/word/nreg | 缺寄存器字段/保留码策略、指令字宽、立即数字段宽度、访存宽度、TF 宽度 |
| WidthFamily | `mod_x = 3**xlen`, `half_x`, `signed_encoding`（3 补码） | 派生（`isa.py` 仅 40） | 需按 Profile 派生/生成；当前 `MOD_X`/`HALF_X` 全局 40 |
| ProfileSpec | `extension_modules`, `privilege_modes`, `implementation_status`, `vm_available`, `pending_fields` | 有（ProfileSpec） | 需增加 PMP/TF-full/TF80/TB/TV 的显式 scope/条目数/状态字段 |
| ProfileSpec | `instr_width_trits`（当前 20）、`long_instr_width`（40）、`imm7/imm13`、`csr_raw/valid_space`、`freg_count`、`atomic/tf/vector` | 部分为全局常量 | 需决定是否跨家族固定；20/80 宽度家族的指令字/寄存器字段需子 ADR |
| Target/ABI | `char_trytes`（1）、`int_trytes`/`ptr_trytes`（=word_trytes）、`long_long_trytes`、`align_trytes`、`sizeof`/对齐规则 | 散落常数 | 当前编译器按 8 tryte/8 对齐硬编码；需单一 ABI 表 |
| Target/ABI | `stack_growth`（当前向高地址）、`stack_align`（当前不强制 8；VLA 对齐 8）、`frame_base`/`framesize` 公式、`arg_regs`（a0-a7）、`ret_regs`（a0/a1）、`syscall_abi`、`binary_c_mode` | 文档/代码散落 | 需 target 字段驱动；改方向/对齐是 ABI 破坏性变更，须另立 ADR |
| BackendTarget | CLI target/profile 选择、默认 target（建议 40G）、指令选择/寄存器分配/帧/常量池/浮点/向量 lowering、对象/链接/libc 选择 | 无 | P2 实现；P0 只冻结字段/CLI 计划 |
| 验证 | `golden`（40 逐字节）、`vm_targets/<id>`、`tests/targets/<id>`、双 VM 差分 | 部分 | 当前只有 `tri_rv40g` 可运行；其他 6 个 planned，测试槽位是 README，不是实现 |

## 3. 硬编码清单（P0-2 产出；按类目列主入口）

> 行号基于当前 HEAD；目标是把下列常量改为 TargetSpec/生成器驱动，且 **TriRV40 golden 不漂移**。注释/字符串里的 40/8 仅作标记，不单独列全；主入口如下。

### 3.1 ISA/编码/生成器

| 文件:行 | 当前常量/逻辑 | 目标字段 | 替换/验证计划 |
|---|---|---|---|
| `isa/isa.py:8` | `NREG = 32` | WidthFamily.nreg | 改为 profile 参数；20E/20-MCU 16；保留 40 默认 |
| `isa/isa.py:9` | `XLEN = 40` | xlen_trit | 从 profile 派生；`MOD_X/HALF_X` 同步 |
| `isa/isa.py:10-11` | `MOD_X = 3**XLEN`, `HALF_X` | mod_x/half_x | 派生，不硬写 40 |
| `isa/isa.py:83-87` | `LONG_W=40`, `LONG_OPCODE=26`, class/FMA 字段 | 指令字/长指令宽度/扩展字段 | 冻结跨家族策略：20-trit 基础指令 + 40-trit 长指令是否所有家族一致（待 D4） |
| `isa/isa.py:161-167` | CSR 4320/4374/729 拓扑常量（ADR-64） | CSR 地址域/字段宽度 | 家族若沿用 7-trit 低/高区，保持；20/80 需单独 ADR |
| `isa/isa.py:233` | `TSEXT` 低 5 trit（1 tryte）符号扩展 | xlen/word width | 按 word_trytes 参数化 |
| `isa/isa.py:299-303` | `s/u` 使用 `MOD_X/HALF_X` | mod/half | 派生 |
| `isa/isa.py:369,419` | 寄存器 `< NREG`、`rd/rs1/rs2/rs3 >= NREG` | nreg/保留码 | 由 profile nreg 驱动；16 GPR 的保留码需测试 |
| `isa/isa.py:492` | `C_REGS` 8 个压缩窗口寄存器 | Profile/TC 配置 | 20E/20-MCU 需确认 TC 窗口/编码（维持或另定） |
| `isa/isa.py:569,593` | 流宽 TC=3/全宽=4/长指令=8 tryte；12-tryte 包拒绝长指令 | 指令字宽/pack 契约 | 跨家族固定策略需冻结；20-trit 家族同样 20-trit 指令（待 D4） |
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

## 4. v1.0 闭项清单（P0-3 产出）

| 项 | 状态（已知证据） | 责任/验收 | 预计/下一步 |
|---|---|---|---|
| **D-05** `mtime/mtimecmp` 迁移、`mcycle/minstret` 归位、`time` 只读 | **已实现**：`tests/vm_csr_d05.py` 27 PASS、`tests/vm_aclint_d05.py` 9 PASS（40-trit ACLINT MMIO） | VM/ISA；后续 40 golden 回归锁 | 无需再开；D6 仅决定标准 64-bit ACLINT 的 v2/80 归属 |
| **D-06 `misa`** | **已实现**：`tests/vm_misa.py` 21 PASS；MXL/扩展位按 ProfileSpec | VM/ISA；Profile 表扩展位一致性 | 无需再开；P1 Profile 生成需接 `isa/misa.py` |
| **D-07 保留寄存器码/TC sf6..8** | **已实现**：`tests/vm_illegal_d07.py` 33 PASS | VM；非 40 target 16 GPR 保留码另测 | 40 关闭；P1 参数化时扩展 |
| **D-03/G-06 12-tryte 包** | **已实现**：`tests/tc_pack12.py` 32 PASS；D-03 槽制 4/流制精确冻结 | VM/编译器/加载器 | 40 关闭 |
| **A 扩展 11 条** | **已实现**：`tests/vm_amo_extra.py` 6 PASS（+ 完整体命令）；`TA(11)` 已补齐 | ISA/VM/编译器 | 40 关闭；20E/20-MCU 是否带 A 见 Profile 表（当前表未列 A，待 P0-1 确认） |
| **FMA 长指令（ADR-63）** | **已实现**：`tests/fma_e2e.py` 114 PASS；C 编译器 `.trvo` 对象输入支持 | ISA/VM/编译器 | 40 关闭；它不替代 TF-full 缺项 |
| **L3/Tier1 残余** | **未闭合（历史读数，需在当前 SHA 重跑确认）**：文档 §12.2 记录 L3 rc=1（75e9 步耗尽，`pc=516776 halted=0`，基线同败）；Tier1 300 PASS/3 FAIL（arena_unit/w53_hir/T6b） | 编译器/VM/测试；P1-5 并行收口 | P1-5（W2–W5）；验收：L3 rc=0 或明确基线同败+修复计划；Tier1 0 FAIL；不得用旧读数当终验 |
| **CVM/PyVM 对齐（v1.0 范围）** | 已有 `vm_target_matrix` 13 PASS、`vm_*` 8 套通过；但 CVM 仍有 40/32 静态断言，非 40 target 未实现 | VM；P1-3/P1-6 二批 | 40 范围内保持双 VM 差分；非 40 在 P1-3 参数化后验收 |
| **40G Profile 缺口（PMP/TF-full）** | PMP 未实现；TF 缺 FSGNJ/FMIN/FMAX/FCLASS/FMV/unsigned FCVT/fcsr 等；FMA/已实现 TF 核心在 | P3-1；取决于 D1/D2 签字 | P0-1 后定：推荐 PMP 与 TF-full 归 40A/v2.0；未签字/未完成软件矩阵前不得宣称完整 40G |
| **20E/20-MCU/80/320V/640V** | 全部 planned；无代码/RTL/矩阵 | 按 P3-2/P3-4/P3-5 独立批次 | 首批只做 40G + 20E/20-MCU 软件矩阵；80+ 独立立项 |

**P0-3 结论**：v1.0 的 D-05/D-06/D-07/G-06/A=11/FMA 已落；当前剩余 correctness 尾项是 **L3/Tier1**（需重跑/收敛）；40G 的 **PMP/TF-full** 不是已实现项，由 P0-1 划界后进入 P3-1。

## 5. P0-4 H0 决策记录（候选板卡/RTL/测试向量；未资源确认）

| 项 | 现状/决策候选 | 状态 |
|---|---|---|
| 目标 FPGA 板卡 | **Sipeed Tang Mega 138K Dock 标准版（GW5AST-LV138PG484）**；资源/映射见 [BOARD-TANG-MEGA-138K.md](../fpga/BOARD-TANG-MEGA-138K.md)（用户提供规格，采购前以官方 datasheet/IDE 支持复核） | 候选；未采购/未上板 |
| 工具链 | Gowin EDA（Linux；标准版 PG484 据称教育版可用，Pro FPG676 需 Standard License 申请）；前端 Verilator/Icarus Verilog；开源 nextpnr/Apicula 对 Arora V 支持仍在演进 | 待用户确认授权/安装 |
| RTL 来源 | 仓库**无 RTL/Verilog/SystemVerilog/VHDL/bitstream**；候选：**自研最小 TriRV40G 可实现子集 RTL**（优先），或移植外部参考实现（需先核许可证/来源/维护） | **未决/阻塞** |
| 首 FPGA 目标 | 建议 **TriRV40G 已实现子集**（与软件 40G 基线同源；不先选 20E） | 待 P0-1 D5 签字 |
| 测试向量契约 | 最小可跑：PyVM/CVM 同一 ISA/编译测试（`tests/vm_target_matrix.py`、`tests/targets/tri_rv40g/`、40 golden/汇编测试）；建议统一输出：`program image (TRV1/TRV2)` + `PC/寄存器/退出码/内存 write trace`；逐条差分；软件 golden 先锁定 | 契约草案已有，尚未冻结/硬件未实现 |
| 时钟/复位/内存/IO/调试/预算 | 时钟/复位/内存/IO/debug 接口、板卡采购预算、硬件 1 FTE 均**未确认** | **阻塞 H0/G0 通过** |
| 存储映射参考 | base-243 64-bit 满配 4320 项在 Tang Mega 138K 上 18 块 18Kb B-SRAM（4096+512 或 9×512；5.29%）；稀疏 CSR 0 B-SRAM；13b 索引 + 4096+512/9×512；2b/t 80-bit 另算 | 参考 [BOARD-TANG-MEGA-138K.md](../fpga/BOARD-TANG-MEGA-138K.md)；未综合实测 |
| 结论 | **H0 板卡候选明确，但 RTL 来源/人力/预算/接口未落地 → H 线阻塞，G0 不通过；不得在无 RTL/板卡前写硬件排期或收益** | 阻塞 |

## 6. 门 G0 当前判定

| G0 条件 | 状态 |
|---|---|
| 目标描述字段表 | 已有当前 ProfileSpec 字段表 + 缺口清单（§2）；待 D1–D4 签字后冻结新增字段 |
| 7 Profile 定义 | **未冻结**：P0-1 D1–D4 待用户签字（推荐方案见 §1） |
| 首目标/首 FPGA 目标 | 推荐 40G 软件基线 + 40G 子集 FPGA；待 D5 签字 |
| RTL/板卡资源路径 | 板卡候选明确；RTL/预算/人力未确认；H0 阻塞（§5） |
| v1.0 闭项清单 | 已列（§4）；L3/Tier1 残余需 P1-5 重跑收口 |

**G0 = 未通过**。可继续的安全工作：P0-2/P0-3/P0-4 文档维护、P1 的只读设计/测试骨架（不改共享后端、不改目标表实现）；任何共享后端/CLI/ABI/Profile 字段修改须待 P0-1 签字。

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
