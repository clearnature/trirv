# TriRV 决策记录（ADR）
状态：✅ ADR-01..33 已全部确认（2026-11-23 整批拍板）+ ADR-34..39 增量确认
（评审处置/架构定位/审计处置/内存模型/musl 全量/CI 交叉目标——2026-11-24）；新决策追加记录。

> 分卷说明：ADR-50..54 独立成文——[`ADR-50-M23B-CLOSURE.md`](ADR-50-M23B-CLOSURE.md)、
> [`ADR-51-TYPE-TERMINAL.md`](ADR-51-TYPE-TERMINAL.md)、[`ADR-52-INIT-LEAF-VIEW.md`](ADR-52-INIT-LEAF-VIEW.md)、
> [`ADR-53-MEMORY-SAFETY-STANCE.md`](ADR-53-MEMORY-SAFETY-STANCE.md)（内存安全立场：不重写 Rust / 不内化 guest sanitizer）、
> [`ADR-54-VERIFY-INFRASTRUCTURE.md`](ADR-54-VERIFY-INFRASTRUCTURE.md)（校验基础设施：变更后验证钩子 / 阶段方言 / 规格表）。
> ADR-55 起同样独立成文：[`ADR-55-ALND-DYNAMIC.md`](ADR-55-ALND-DYNAMIC.md)、[`ADR-56-F1-F7-SCOPE.md`](ADR-56-F1-F7-SCOPE.md)、
> [`ADR-57-DEFENSIVE-CODING-RAILS.md`](ADR-57-DEFENSIVE-CODING-RAILS.md)、[`ADR-58-GATE-SCALE-STRATEGY.md`](ADR-58-GATE-SCALE-STRATEGY.md)、
> [`ADR-59-MILESTONE-AND-WORKSTREAMS.md`](ADR-59-MILESTONE-AND-WORKSTREAMS.md)
> （里程碑与工作线两套命名空间：里程碑语义不改写；Rust 只预留接口；LLVM 改列为工作线）。
> [`ADR-60-pure-trit-csr.md`](ADR-60-pure-trit-csr.md)（待议：纯 trit CSR 表示；**编号说明**：用户 2027-01-01 判决原称 ADR-26，但既有 ADR-26 已为「TF40 libm」，暂编 ADR-60；**2027-01-01 用户已接受 ADR-60 编号**，不改既有 ADR-26）。
> [`ADR-61-multitarget-family-architecture.md`](ADR-61-multitarget-family-architecture.md)（提案/待批准：多硬件家族与 Profile 的统一目标架构；编译器/VM/ISA/ABI 目标参数化全局规划）。
> [`ADR-63-long-prefix-fma.md`](ADR-63-long-prefix-fma.md)（2027-01-02 用户裁决：40-trit 长指令前缀 opcode 26 / class 0 标准 4 寄存器 FMA；8 条 FMA 编码一次做全；不接受 FMA-to-dst 或 FMUL+FADD 近似）。
> [`ADR-64-csr-4320-topology.md`](ADR-64-csr-4320-topology.md)（2027-01-02 用户指令：CSR 有效地址域由传统 `2^12=4096` 口径改为 4320D 信息轨道拓扑 4320 = 6 轴×720 = 729×6−54；原始编码域仍 4374，54 个 ECC 拓扑冗余非法；只落 ISA 原生三进制语义层，2b/t 硬核/软核另层另契约）。
> 本文件收录到 ADR-49。

> 格式沿用开源通行的 Architecture Decision Record：一条记录 = 一个不轻易回退的决定
> + 理由 + 参照。**推翻旧决策不删旧记录**，新增一条并注明取代了谁。
> 本文件是「为什么这样定」的唯一权威；`docs/TASKS.md` 只管「还有什么活」。
>
> 状态：⏳ 待确认　✅ 已确认　❌ 已废案（保留供查阅）
>
> 2026-11-23 提出并于同日由用户整批确认 ADR-01..33（✅）。此前散落在各计划文档里的决策
> （ABI 的 D0–D3、ISA 的 D1–D5、TinyCC 的 D-T1..5、LLVM 的 D-L1..5）在此归并，
> 原文位置记在「出处」行。

## A. ISA 与 ABI

### ADR-01 ISA 变更纪律：基础冻结，只做加法扩展 ✅
- **决策**：D1–D5 与 102 条现有指令的编码和语义冻结。新能力只能以扩展加入，不改已有编码。
  每个扩展四件套齐全才算落地：规范条目（ternary-isa-design.md）、ISA 守卫用例、
  双 VM 实现、契约测试。
- **理由**：三套编译器、58 套回归、已发布的 TRV1/TRV2 容器都依赖现有编码；改编码是
  全链路返工，功能上零收益。
- **参照**：RISC-V 基础 ISA 冻结，新能力走扩展批准流程，已批准的规范不回改语义。
- **出处**：isa/isa.py 的 ISA_DECISIONS、ternary-isa-design.md §9（追认为纪律）。

### ADR-02 外部提案 RV-T 的数值规格不采纳 ✅
- **决策**：不采用 21-trit 字与指令、6-trit tryte、imm 8/14 trit、CSR 地址 4 trit。
- **理由**：21 trit 装不下 int64（需 41 trit）；21 与 6 不整除；CSR 4 trit 装不下 RISC-V
  标准编号。逐条对照与提案自身的错误见 TASKS.md §B4。
- **参照**：无（该提案没有参考实现，只有编码表与示意图）。

### ADR-03 压缩跳转 C-J / C-JAL 走 TC 子格式 sf5 ✅
- **决策**：不开 opcode 24。在 opcode 23 内新增子格式 sf5：t5 = 链接标志
  （0 → rd=zero 即 C-J；1 → rd=ra 即 C-JAL），t6–t14 = 9-trit 跳转量（±9841 tryte）。
  超窗回退全宽 JAL。
- **理由**：27 个 opcode 已用 24，只剩 24、25、26；子格式 sf5–sf8 都还空着，应先耗尽
  次级空间。语料里 JAL 占 7.5%，预计 TC 率从 28% 升到 35% 左右。
- **参照**：RISC-V C 扩展把全部压缩指令放在两个主 opcode 之下，靠 funct 字段区分；
  C.J 与 C.JAL。
- **取代**：TASKS.md B1② 的「C-JAL = TC 组 2（opcode 24）」与 B4a。
- **落点**：批次 1。

### ADR-04 3-trit 子格式重编：关闭 ✅
- **决策**：不做。今后的新压缩形态只走剩余子格式槽或新 opcode 组。
- **理由**：会破坏已提交的 TC v2 编码，且与 C-ADDI 双寄存器布局互斥；没有负载数据
  支持重编。
- **参照**：RISC-V 批准 RVC 之后只做加法子扩展（Zcb、Zcd、Zcf、Zcmp、Zcmt），没有重编。
- **取代**：TASKS.md B1③。

### ADR-05 加入 FENCE.I ✅
- **决策**：opcode 10、funct=1。统一内存的 VM 里是空操作；汇编器与两后端识别助记符。
- **理由**：占位成本极低；WASM/JIT 路线和自修改代码需要它作同步点，事后补会占用
  已发布的编码空间。
- **参照**：RISC-V Zifencei（FENCE.I 从基础 ISA 拆出的单指令扩展）。
- **落点**：批次 1。

### ADR-06 CSR 地址分区，保持 RISC-V 编号到 4095 ✅
- **决策**：低区 0–2186 沿用 opcode 16（imm7）。高区 2187–4373 用 opcode 9（SYSTEM）
  的 funct 2–7 编码同样六条 Zicsr 操作，地址 = imm7 + 2187。汇编器按地址自动选区。
  物理 CSR 新增只有 mhartid（AMP 核号）；身份类 CSR（mvendorid 等）读 0 即合规。
- **理由**：现有上限 2186，计数器类 CSR（mcycle 0xB00、cycle 0xC00）编不进；opcode 9 的
  funct 2–8 空闲，零 opcode 成本。
- **参照**：RISC-V CSR 地址 12 bit，编号一经分配不改；mvendorid/marchid/mimpid 允许为 0。
- **落点**：编码与守卫用例在批次 1；mhartid 在批次 4。
- **后续（ADR-64，2027-01-02）**：线编码不变；原始编码域 4374 的有效地址收紧为 4320（6 轴×720），每轴末端 9 个共 54 个 ECC 拓扑冗余非法；标准编号 0..4095 保持。见 [`ADR-64-csr-4320-topology.md`](ADR-64-csr-4320-topology.md)。

### ADR-07 JALR 对齐与移位量：定案，RTL 阶段不再重议 ✅
- **决策**：ISA 语义定为「跳转目标必须是合法指令起点，否则停机或陷入」。TRV2 流制引擎
  已如此；TRV1 槽制引擎的向下取整是历史兼容行为，保留但不扩展。移位量维持 7-trit
  无符号，≥45 时结果为 0 或符号位。
- **理由**：4-tryte 步长不是 3 的幂，三进制硬件无法用掩码对齐；向下取整会把错误目标
  变成「看起来合法」的跳转。
- **参照**：AArch64 的 BLR 遇到不对齐目标产生对齐故障；RISC-V 的 SLLI 移位量越界为
  非法指令。
- **取代**：TASKS.md B4d。
- **落点**：文档登记，批次 2。

### ADR-08 CSR 汇编操作数顺序：不改 ✅
- **决策**：维持现序 `CSRRW rd, rs1, csr`，登记进 RISC-V 差异表。
- **理由**：两种顺序的操作数都是寄存器或编号，无法无歧义地同时接受；改动只会破坏
  现有汇编用例。
- **落点**：文档登记，批次 2。

### ADR-09 syscall ABI 冻结 ✅
- **决策**：
  1. 寄存器约定：a7 = 调用号，a0–a5 = 参数，a0 = 返回值，负值表示 −errno（现行）。
  2. Linux asm-generic 编号照抄，语义照 Linux。
  3. TriRV 扩展区按族登记，只增、不改、不复用：
     5000–5009 8-bit 视图族（read8 5000、write8 5001）；
     5010–5019 AMP 族（coreid 5010、msend 5011、mrecv 5012；5013、5014 预留给 ADR-23）；
     5020–5099 虚拟设备族（未启用）。
  4. 未知调用号返回 −ENOSYS（38）（现行）。
  5. 已发布号的语义不改；要变语义就加新号。
- **理由**：syscall 表就是这个虚拟平台的设备接口，musl 与 AMP 程序都依赖它；事后改号
  等于破坏所有已发布程序。
- **参照**：Linux 系统调用号一经发布不复用；virtio 设备接口版本化并保留 legacy 支持；
  RISC-V psABI 的稳定流程。
- **取代**：TASKS.md B2 的「ABI 冻结政策」建议。
- **落点**：写入 ternary-abi-minimal.md §6，批次 2。

### ADR-10 目标文件格式：TRVO + TRV1/TRV2 为正式格式，不做 ELF ✅
- **决策**：不引入 ELF；ELF 随 LLVM 立项时再议。
- **理由**：ELF 的价值在 binutils 与 GDB 生态，当前没有消费者；TRVO 已支撑 61 单元
  增量链接。
- **出处**：ternary-abi-minimal.md §8 的「阶段 2 切 ELF」作废。

### ADR-11 二进制兼容层后置 ✅
- **决策**：不做二进制翻译层；不提供 int32/uint32 回绕语义（C 方言三值本征，72 位视图
  方案已于 2026-11-22 废案）。需要 32 位回绕的 libc 代码由移植层显式处理。进入硬件
  直通阶段时重议。
- **参照**：Rosetta 2、FEX-Emu、Box64 都是独立后置的翻译层。
- **出处**：TASKS.md B0、B2；TERNARY_COMPAT_PLAN.md §1。

## B. 工具链

### ADR-12 编译器格局：三套并存，角色固定 ✅
- **决策**：
  - tri-tcc = 真 C 前端（musl 多 TU、真实 C 语法）。只输出 TRV1，不做 TC 发射。
  - trirv_cc = 主力（TRVO 链接、TRV1/TRV2、TC 发射）。
  - cc.py = 参考栈，与 PyVM 一起充当教学与对照实现。不扩展 TC、TRV2、AMP、tint；
    特性只补作对照需要的。
- **理由**：tri-tcc 与 trirv_cc 是两个独立实现，互为差分对照，这比把三者做成一样更有
  价值；参考栈必须小才可信。
- **参照**：GCC 与 Clang 并存互验；CPython（参考实现，求简求对）与 PyPy（性能实现）的分工。
- **取代**：TASKS.md「前置缺口」里 py 后端 tint 正向全量一项（关闭）。

### ADR-13 TinyCC 路线 D-T1..D-T5 追认，tri-tcc 的 ABI 口径定案 ✅
- **决策**：D-T1..D-T5（fork riscv64-gen.c 为 tri-gen.c；PTR_SIZE=9；TRVO 与 TRV1 产物；
  isa.py 为真相源；trirv_cc 保留）追认为已确认。tri-tcc 的 ABI 口径以「与 trirv_cc
  实测一致」为准：常量折叠在 45-trit 域、char 取模 243、short 为 2 tryte、
  `& | ^ << >>` 为三值语义、struct 成员 9-tryte 对齐。
- **证据**：2026-11-23 八条探针双工具链结果一致——`100000*100000%1000` = 0；
  `(char)300` = 57；`1<<4` = 81；`12&10` = 9；`struct{char; int*}` 的指针成员偏移 9。
- **理由**：行为笔记 TCC_BEHAVIOR_NOTES.md 把 §1.3、§1.5、§5.1 标为待拍板，实际代码
  已按此实现，只剩文档没关账。
- **落点**：探针固化为契约，批次 2。

### ADR-14 TC 寄存器窗口冻结 ✅
- **决策**：窗口 {t0, t1, t2, s0, s1, a0, a1, a2} 是 ISA 规范的一部分，不随代码生成器
  重拍。TC 命中率列为编译器质量指标，每批次汇报。代码生成器想受益，靠寄存器分配向
  窗口倾斜。
- **理由**：窗口一旦进了编码就是 ABI；LLVM 路线下用分配提示就能适配，不必改 ISA。
- **参照**：LLVM 的 RISC-V 后端为可压缩寄存器提供分配提示（getRegisterAllocHints），
  让更多指令能压成 16 位。
- **出处**：PROJECT_AUDIT_BRIEF.md §9 问题 1。

### ADR-15 撤销「码长省 15%」硬指标 ✅
- **决策**：不设固定压缩率目标。每版本公布 musl 语料实测的 TC 率与字节数。当前
  28.0% / 6.7%。
- **理由**：15-trit 预算下结构性不可达；压缩率是负载相关的统计量，不适合作验收线。
- **参照**：RISC-V 文档给 RVC 的 25–30% 是负载相关的统计值，不作保证。
- **出处**：TC_COMPRESSION_DESIGN.md §8。

### ADR-16 长分支弛豫 ✅
- **决策**：装配层自动把超窗的条件分支改写为「反条件分支 + JAL」，两后端与 trirv_asm
  共用同一实现；TRV2 流制下迭代到布局稳定。只有连弛豫都放不下才报错。
- **理由**：流制 B 型窗口是 ±1093 tryte，语料最大跳距 219 槽折合最多 876 tryte；
  大函数必然超窗。
- **参照**：RISC-V 链接器的分支弛豫；Thumb 的长跳转 veneer；x86 的 2 字节跳转扩成
  5 字节跳转。
- **落点**：批次 3。

### ADR-17 TRV2 默认化与 TRV1 退役政策 ✅
- **决策**：四条准入全部满足后，trirv_cc 默认输出 TRV2（TRV_FORMAT=1 回退）：
  ① 长分支弛豫落地；② 调试器支持流制 PC；③ 61 单元 musl 链、busybox、crt 链在 TRV2
  下全过；④ 全部 C 端到端语料的 TRV1 与 TRV2 退出码一致。
  之后 TRV1 容器永久可读，不再为它加功能；tri-tcc 继续产出 TRV1。
- **理由**：双引擎的维护成本只能靠「一个默认、一个只读」收敛；准入条件把引擎漂移
  风险变成可测项。
- **参照**：RISC-V 在应用级 profile 里把 C 扩展列为必选，旧的非压缩代码仍然合法；
  Linux ABI 不破坏旧程序。
- **出处**：PROJECT_AUDIT_BRIEF.md §9 问题 2、8。
- **2026-11-24 执行（3b.2）**：trirv_cc 默认输出 TRV2（TRV_FORMAT=1 显式回退）。
  配套：PyVM StreamProg 容器标记（VM 构造点自动选引擎，对齐 CVM 魔数口径）；
  cc_backend 钉 TRV_FORMAT=1（契约=槽序词+汇编行 1:1）；槽布局取证套件
  （compact/trvo/trv2_equiv 对照臂）显式钉 1。musl/busybox/crt 链即切换后
  全量回归默认口径（准入③的执行时点证据）。

### ADR-18 LLVM 后端：现在不启动，并修正原计划的两处前提 ✅
- **决策**：前置条件是批次 1–3 完成。P-0 spike 必须回答下面的三问后才判 GO/NO-GO。
  原计划 D-L1..D-L5 逐条处置：
  - D-L1（fork + out-of-tree）：确认。
  - D-L2（数据模型）**修正**：用 i128 容器加目标自定义降低。原计划写「i45 原生字」
    不成立——LLVM 的 i45 是 45 bit，而 45 trit ≈ 2^71.3。
  - D-L3（产物）**修正**：先出 TriRV 汇编文本，交给既有装配器产出 TRV2 与 TRVO。
  - D-L4（前端）**修正**：不能用 stock clang。C 方言是三值本征（`1<<4` = 81、
    `12&10` = 9），而 clang 的常量折叠和 InstCombine 按二进制代数化简（`x^x` → 0、
    `x+x` → `x<<1`）。需要给 clang 打小补丁，把三值运算发成内建并跳过折叠。
  - D-L5（trirv_cc 保留为差分对照）：确认。
  - 三问：i128 容器的合法化路径是否可行；clang 补丁面有多大；相对 trirv_cc 的码长收益。
  - GO 条件：三方退出码一致不少于 50 例；musl string 与 stdlib 语料可编译；码长不超过
    trirv_cc 的 1.3 倍。
- **理由**：原计划把数据模型和前端想得过于现成；三值语义与 LLVM 的二进制优化管线
  有结构性冲突，必须先量化。
- **参照**：LLVM 官方的 out-of-tree 目标机制；M68k 后端回归主干（小团队维护的范例）。
- **落点**：批次 10。
- **重审（2026-11-25，批次 9 全收官 + §九 纯三值拍板 + 9.4–9.6′ 浮点面后）**：
  **维持「现在不启动」**，前提三处更新——
  ①D-L2 i128 容器维持（§九 不改 word = 45 trit ≈ 2^71.3 的事实，i45 原生字
  依旧不成立）；
  ②D-L4 维持（C 方言三值本征口径未变，clang 常量折叠/InstCombine 的二进制
  代数化简冲突依旧成立）；
  ③**新增事实**：9.4–9.6′ 证明浮点可全整数面发射（193 例双 VM parity，无
  FPU 依赖）且 ISA 已有 F 扩展直发面——批次 10 问一（10.2）增设子问：
  **浮点 lowering 走 F 扩展直发还是整数面（两条路线均已在仓内实证可行）**。
  同时 GO 条件的对手变强：trirv_cc 码长基线已含 TC 率 35.2% + TRV2 节省
  8.5%，≤1.3× 门槛事实上更难达成——GO/NO-GO 判据本身维持（三方退出码
  ≥50 例 / musl string+stdlib / 码长 ≤1.3×）。

### ADR-19 trirv_cc 结构：不整体重构 ✅
- **决策**：三条规则代替重构：进 AST 或元数据的字符串一律 strdup；新写的可分离的遍
  可以拆文件（如 TRV2 发射）；提交前过 ASan/UBSan 门禁（ADR-29）。
- **理由**：两次悬垂事故都源于字符串生命周期，门禁比重构对症；若 LLVM 路线成立，
  重构的投入会作废。
- **参照**：tcc、chibicc 这类小型编译器都是少文件加严格测试；sanitizer 是 LLVM 等项目
  的常规门禁。
- **出处**：PROJECT_AUDIT_BRIEF.md §9 问题 5。

### ADR-20 关闭 C 后端 fn-ptr 的两个缺口 ✅
- **决策**：支持裸 `(fp)(x)` 调用形态；支持声明带初始化 `int (*fp)(int) = f;`。
- **理由**：两种都是 musl 里常见的真实 C 写法，目前靠回退到 py 后端掩盖。
- **落点**：批次 2。

### ADR-21 wasm 路线：继续路径 A，验收改用官方测试集 ✅
- **决策**：继续自研翻译器。验收改用 WebAssembly 官方 spec testsuite 的通过数跟踪。
  补全顺序：call_indirect、br_table、table → 浮点剩余运算与 convert/trunc → 多参与
  多返回 → i64 → i16。i32 回绕用 Barrett 约减。
- **理由**：前两项决定真实 wasm 模块能不能跑；官方测试集给出与实现无关的完成度刻度。
- **参照**：WebAssembly spec testsuite（Apache-2.0）是 wabt 与 wasmtime 的一致性基线。
- **落点**：批次 9。

## C. 运行时与平台

### ADR-22 AMP 内存模型与执行模式 ✅
- **决策**：VM 级对共享窗和邮箱保证顺序一致。两种执行模式并存：确定性协作轮转是契约的
  规范模式；宿主多线程是可选性能模式，用一把全局粗粒度锁保持顺序一致。两种模式跑
  同一组终态契约。
- **理由**：顺序一致是 RVWMO 允许的实现，向后兼容；粗粒度锁最简单，不会引入竞态类。
- **参照**：QEMU 的确定性执行与多线程 TCG 并存；Zephyr 的 timetravel 测试模式。
- **出处**：PROJECT_AUDIT_BRIEF.md §9 问题 7；TASKS.md B3。

### ADR-23 AMP 推进顺序：先消除轮询，再上真并行 ✅
- **决策**：顺序改为三步：
  ① 新增 5013 mrecvw（阻塞收，mrecv 语义不变）与 5014 mipi（核间中断，按 RISC-V CLINT
  模型：置目标核的中断位，mie 使能，走既有 trap 路径）；
  ② 4 核契约、tri-tcc 的 AMP 用例、mhartid；
  ③ 宿主多线程。
- **理由**：B0 把 TriRV 定位为虚拟硬件平台，中断驱动才像硬件；轮询在真并行下只是空转。
- **参照**：OpenAMP 的 rpmsg 是中断驱动；RISC-V CLINT 的 MSIP；FreeRTOS 用任务通知
  替代轮询。
- **取代**：TASKS.md B3 的三步顺序与 T11b。
- **2026-11-24 批次 4 执行**：①②落地——mrecvw 5013（空匹配挂起：pc 回卷
  重执行 + hub.blocked，msend 先入队后唤醒；全体挂起=死锁诚实停机）、
  mipi 5014（CLINT MSIP 模型：置目标核 irq_mipi，MIE=1 步末陷入
  CAUSE_MSI=(1<<63)|3，MIE=0 挂起待使能）、mhartid（CSR 0xF14 只读=核号，
  高区低区同入口）、4 核契约（挂起核不拖累运行核+死锁收尾）、tri-tcc
  __tri_syscall AMP 用例。契约 amp_e2e 10→22 项双 VM。③宿主多线程未动。
- **落点**：批次 4。

### ADR-24 固件：在现有框架上接真实定时器，特权态止于 M/U ✅
- **决策**：在已有框架（RMS 调度、优先级继承、看门狗、静态内存池）上推进：定时器按
  CLINT 模型接入 VM 的 mtimer 中断作 tick，建 ISR 向量表。特权态止于 M 态与 U 态，
  不做 S 态与 PMP；RVV 向量不立项。固件文档里「浮点、压缩未实现」两条已过时，更正。
- **理由**：S 态和 PMP 只有要跑通用 OS 才需要；嵌入式 RTOS 都在 M 态运行。
- **参照**：Zephyr 与 FreeRTOS 在 RISC-V 上默认跑在 M 态；OpenSBI 只在引导 Linux 这类
  S 态负载时才需要。
- **出处**：trirv-firmware-architecture.md §10、§13.5、§14.5；TASKS.md C3。
- **2026-11-24 批次 5 执行**：①mtime（CSR 0xB01，只读=指令步进钟，读出值=
  已执行步数——确定性等值契约）+mtimecmp（0xB02，deadline：mtime≥cmp 且
  MIE=1 → 步末挂起 MTIP → 既有 mtimer 陷入路径；**触发后解除武装**=诚实
  重装语义，固件须显式写新 deadline；RISC-V 的 mtimecmp 是 CLINT MMIO 无
  CSR 号，TriRV 取相邻空号经 CSR 高区 ADR-06 访问）。②ISR 向量表：mtvec
  低 2 tryte 位=模式位（0=direct 1=vectored——旧实现在写入时被 4 对齐抹掉，
  批次 5 起原样存、派发时拆）；向量模式中断按 cause 低位散转 base+4*cause
  （MTIMER→base+28、MSI→base+12，4 tryte/槽=RISC-V 4 字节向量步距三值对应）；
  异常恒落 base（RISC-V 同款）。契约 fw_tick_e2e 14 项双 VM（套件
  注册入册，回归 57→58 套）。
- **批次 5 附带破案（潜伏 bug）**：CVM computed-goto 引擎六条 CSR 标签硬编码
  基础操作码（L_CSRRW: csr_op(v,OP_CSRRW,…)），.H 高区形态复用同标签 →
  归一化永不触发 → **高区 CSR 单实例静默读 0**（AMP 的 switch 引擎传
  in->op 故仅 AMP 命中；golden §3「旧值 0」期望与故障输出重合=假绿）。
  修复=六标签改传 in->op；mtime/mtimecmp 拦截即因此暴露。教训入册：
  「期望值恰为故障输出重合」的契约对引擎分支不设防——CSR 高区此前只有
  AMP 路径真验证过。
- **2027-01-01 补充（D-01/D-05 判决）**：ADR-24 的“特权态止于 M/U、不做 S/PMP”是**实现范围**决策，**不是**规范范围。
  v1.0 特权架构规范（[`trirv-privileged-spec-v1.0.md`](trirv-privileged-spec-v1.0.md)）列出**完整**特权架构
  （M/U/S/H + H 扩展、PMP、AIA、Smepmp、Sstc、Svnapot、Svpbmt、Smstateen、Sscofpmf、Smrnmi、Sdext、Sdtrig、SBI），
  逐条标注实现状态：**v1.0 实现范围保持 M/U-only**；S/H/PMP/AIA 等为 **v2.0 实现目标**，不阻塞 v1.0。
  D-05 另判决：`mtime/mtimecmp` 必须从 0xB01/0xB02 迁走（推荐 ACLINT MMIO；过渡可私有 CSR 0x1000..0x1115），
  0xB00=`mcycle`、0xB02=`minstret` 归位，补 `time=0xC01`；**2027-01-01 私有过渡已实现**：mtime=0x1000、mtimecmp=0x1001、mcycle/minstret 可写计数器、time 只读（`tests/vm_csr_d05.py` 27 PASS；ACLINT MMIO 已按 40-trit 平台适配实现（`tests/vm_aclint_d05.py` 9 PASS））；`misa=0x301` 为 v1.0 必须项（D-06，已于 2027-01-01 实现：只读扩展发现，`tests/vm_misa.py` 21 PASS）；
  `rs1/rs2>=32` 与 TC sf6..8 的非法指令陷阱为 v1.0 Bug 修复项（D-07，已于 2027-01-01 修复：CVM/PyVM 按格式校验，`tests/vm_illegal_d07.py` 33 PASS）；纯 trit CSR 移到 ADR-60（编号已获用户 2027-01-01 接受；原拟 ADR-26 因冲突未采用）待议（D-02）。
  本轮只落规范/决策文档，代码未改（实现批次待排）。

### ADR-25 musl 覆盖顺序 ✅
- **决策**：stdio → multibyte → time → legacy 与 locale。linux、network、process、signal
  目录不移植（需要 POSIX 进程模型，属 ADR-11 的后置范围）。
- **理由**：按 musl 目录间的依赖排序；stdio 是 busybox 从「能跑」到「好用」的关键。
- **参照**：musl 各目录的依赖顺序；picolibc 与 newlib 的最小 profile 划分。
- **落点**：批次 6–8。

### ADR-26 新立项「TF40 libm」 ✅
- **决策**：按 musl math 的函数清单，把算法改写到三值浮点（exp、log、sin、cos、pow 等；
  sqrt 已有 FSQRT）。排在 musl stdio、multibyte、time 之后。
- **理由**：musl 的 math 源自 FreeBSD msun，针对 IEEE 二进制格式，直接移植会算错。
- **落点**：批次 8 之后。

### ADR-27 Post 代数应用层：暂不立项 ✅
- **决策**：不立项。T-LIT 指令与内建已就绪，出现具体消费方再开。
- **理由**：没有可验证的需求，也没有参照实现。
- **出处**：TASKS.md C4。

## D. 验证与工程

### ADR-28 差分同源盲区的防线 ✅
- **决策**：两条制度化要求。
  ① 多轴差分：每个新引擎、格式、编译器都要与既有轴做随机程序差分。新增「槽制 ↔ 流制」
  双引擎 fuzz 与「TRV1 ↔ TRV2」全语料等价两项。
  ② 手算黄金：每条指令和扩展都要有不靠运行 VM 得出的期望值用例。PyVM 用 Python 大整数
  写成的算术是规范定义。形式化模型列为 LLVM 立项的前置。
- **理由**：PyVM 与 CVM 同源于一份理解，互相比对查不出共同错误。
- **参照**：RISC-V 的三层——riscv-isa-sim 黄金模型、ACT 合规测试（手写汇编加签名）、
  Sail 形式化模型。
- **出处**：PROJECT_AUDIT_BRIEF.md §9 问题 4。
- **落点**：①的双引擎 fuzz 在批次 2，全语料等价在批次 3；②每批次执行。

### ADR-29 提交门禁 ✅
- **决策**：每批次提交前跑三样：全量回归；用 ASan/UBSan 构建的编译器跑编译器相关套件；
  随机种子 fuzz 抽 3 个种子。
- **理由**：两次悬垂事故只有 ASan 能稳定抓到；固定种子的 fuzz 只覆盖一条路径。
- **参照**：sanitizer 与 fuzzing（libFuzzer、AFL++、OSS-Fuzz）是 LLVM 等项目的常规门禁。
- **落点**：批次 2。

### ADR-30 CI：配置先进仓，托管即生效 ✅
- **决策**：仓库目前没有远端。现在就落 `.github/workflows/ci.yml`（push 跑 `--fast`，
  每晚跑全量加随机种子）和等价的本地脚本。macOS 为主平台，Linux 由 CI 覆盖。
- **参照**：GitHub Actions 是开源项目的默认 CI，配置随仓库走。
- **落点**：批次 2。

### ADR-31 性能主张的口径 ✅
- **决策**：沿用 PERF_REPORT.md 的方法（同机、内部计时、每档 5 次取中位数）。新增固定
  微基准集（fib、qsort、串操作、memcpy），每个版本重跑并更新报告。所有性能主张必须
  出自这套 harness。
- **理由**：现有报告有数据，但没有随版本重跑的固定集，主张无法复核。
- **参照**：CoreMark、Embench 这类固定微基准加公开方法论。
- **落点**：批次 2。

### ADR-32 文档纪律 ✅
- **决策**：每份 docs 文档首部一行状态（草案、进行中、已收官、已过时）。决策一律记入
  本文件。本批校准：ternary-abi-minimal.md §6–§8（syscall 约定写的是 r15 与 r3–r7、
  short 写的是 2 byte、「阶段 2 切 ELF」，均与实现不符）；TCC_BEHAVIOR_NOTES.md 的
  ⚠ 三条关闭；固件文档 §14.5；TASKS.md 的陈旧缺口行（已于 2026-11-23 更正）。
- **参照**：Rust RFC 的状态标注；ADR 惯例。
- **落点**：批次 2。

## E. 路线图

### ADR-33 执行序 ✅
原则：先把门禁立起来，再做影响面最大的动作（切默认格式）；平台化先于前端扩展；
LLVM 放最后并设 GO/NO-GO。每个批次仍按 TDD → 全量回归 → 提交 → 台账与记忆更新。

| 批次 | 内容 | 依据 |
|---|---|---|
| 1 | ISA 小项：C-J/C-JAL sf5、FENCE.I、CSR 高区编码与守卫用例、手算黄金用例审计；重测 TC 密度 | ADR-03、05、06、28② |
| 2 | 质量门禁：ASan/UBSan 与随机种子门禁、CI 文件、双引擎 fuzz 轴、fn-ptr 两缺口、ABI 探针固化、微基准、文档校准 | ADR-07、08、09、13、20、28①、29、30、31、32 |
| 3 | TRV2 默认化：长分支弛豫、全语料 TRV1 ≡ TRV2、调试器流制 PC → 切默认 | ADR-16、17、28① |
| 4 | AMP：mrecvw、mipi、mhartid、4 核契约、tri-tcc 用例 | ADR-06、23 |
| 5 | 固件：真实定时器 tick 与 ISR 向量表 | ADR-24 |
| 6–8 | musl：stdio → multibyte → time | ADR-25 |
| 9 | wasm 补全，官方 spec testsuite 计数 | ADR-21 |
| 10 | LLVM P-0 spike，GO/NO-GO | ADR-18 |
| 之后 | TF40 libm、RTL（按 ADR-07）按需推进 | ADR-26 |

## F. 评审处置追加（2026-11-24，ARCH_PLAN_REVIEW 25 条）

### ADR-36 仓库远端 ✅
- tinycc trirv 分支：已推送 github.com/clearnature/tinycc（3fdd47a8..c77e0661，
  21 提交含三值本征全量）；本地代理 127.0.0.1:10808 已写入两仓 git config。
- trirv 主仓：✅ 已推送 github.com/clearnature/trirv（2026-11-24，190 提交
  rebase 到远端 LICENSE 初始提交之上；pre-commit 钩子与 ci.yml 随仓生效；
  本地代理 127.0.0.1:10808 已持久化）。注意：另存在 trirv-（带连字符）
  仓库属其他会话，勿混用。
- .gitmodules 已登记 tinycc 子模块（此前为无 .gitmodules 的 gitlink）。

### ADR-17 修订：性能准入 ✅（批准 2）
TRV2 默认化准入追加：TRV2 流制引擎相对 TRV1 慢 ≤1.15×（bench/fib 分支
密集口径，run_perf.py 测量）。现值 2.26×——**未达前不切默认**（3b.4
hint 缓存强化为对应任务）。
**2026-11-24 达标**：slot_hint 预测修正（bfb1eff）+ pc→si 直接映射缓存
（bisect 回退）后 fib 1.105×（5 次取最小）——准入四条 + 性能修订全部满足，
3b.2 切默认解锁。

### ADR-28 修订：规范模型提前 ✅（批准 4）
纯 Python 规范函数 + 编码空间全枚举提前至批次 3b.5，与 ADR-35（未定义
角落定死：非法指令统一陷入、TC reg_s≥8 统一回绕或陷入——择一后双 VM
对齐 + 守卫用例）合并执行。

### ADR-37 内存模型声明 ✅（批准 3）
「统一内存」规范化为统一**地址空间**（代码/数据物理分离是 VM 实现细节，
须入 trirv-unified-memory-abi.md——链接布局全局 200 起/栈 4096 依赖
分离前提，批次 3b 落文档）。

## G. 剩余能力边界决策（2026-12-04）

### ADR-41 修订：`_BitInt`/ELF/alignas 状态（2026-12-04）
- **`_BitInt(N)`**：tri-tcc 第二列 N≤64 已实现（`VT_BININT_EXACT` +
  `_BinInt` 运行库）；N>64 明确拒绝。主路线 trirv_cc 仍拒绝；`_TritInt`
  仍独立，不冒充 C23 `_BitInt`。
- **ELF ET_REL**：已实现 TriRV ELF64 对象 writer（完整 symtab/strtab +
  `.rela.text/.rela.rodata/.rela.data`）和本链接器 reader/linker 闭环；
  e_machine=243 仍是 EM_RISCV 占位，custom reloc 在外部 GNU 工具中显示
  Unknown，外部 ELF loader/链接器互操作仍需注册 ABI/loader。内部 `.o`
  多 TU 链接可用，不阻塞自举。
- **`_Alignas`**：已实现原始字节 + lcm（默认成员仍 9 对齐）。

### ADR-42 VLA 向上栈模型（2026-12-04）
- tri-tcc 支持 VLA（C99）；TriRV 栈向上生长，通用 TCC 的
  `vla.loc`（分配后 SP=基址）语义不适用。
- 实现：`vla.loc` 存数组基址（旧 SP），新增 `vla.topslot` 存分配后
  栈顶；嵌套/作用域恢复用 topslot，数组指针用 loc。分配按 9 tryte
  对齐，`sizeof(VLA)` 返回运行时字节数。
- 验收：`tests/tcc_vla.py` 9 项（简单/嵌套/多 VLA/循环/参数/
  二维/跨调用/sizeof+对齐/return+break）。trirv_cc 仍未接入 VLA。

### ADR-43 纯三进制路线：二进制兼容层出主线（2026-12-04）
- **产品路线**：TriRV 原生能力以三进制为唯一核心：45-trit `int`/
  指针、`_TritInt(N)`（3^N）、TF40、`bignum_tri`（base 3^13）。
- **二进制兼容层**：`_BitInt(N)`、二进制位域、二进制 C ABI 互操作
  属于**可选兼容分支**，不是纯三进制主线的发布阻塞项。
  - 不实现 `_BinBig` 作为主线；`_BitInt(65..4096)` 不进入 P0–P8 核心。
  - 位域维持诚实拒绝；不把二进制 bit 布局塞进三进制类型系统。
  - 外部 GNU ELF loader/ld 互操作不作为目标；内部 TRV/TRVOBJ 与
    自有 ELF 对象闭环保留。
- **已存在的第二列能力**：tri-tcc `_BitInt≤64`、ELF64 ET_REL
  writer/reader 保留为可选兼容/验证能力，不要求 trirv_cc 跟随。
- **仍属 C 语言但非二进制语义**：VLA（三进制长度/栈）、`_Complex`
  （TF40 实虚 pair）可保留为 C99 子集特性，按 P3/P5 可选推进，
  不阻塞核心。
- **核心顺序**：P1.4b/P1.5 Type ADT 生产迁移 → P2 trirv_cc 主路线
  → 原生 `_TritInt`/TF40/bignum_tri 加固 → 可选 C 特性/格式。
- **硬红线**：不得把 `_TritInt` 与 `_BitInt` 混同；不得让二进制
  兼容层改变普通 `int`/`& | ^ << >>` 的三值本征语义；不得把十进制
  带回原生表示层。

### ADR-44 路线 B：统一编译器渐进合流（`trirv_cc` + `tricpp`）（2026-12-05）
- **决策**：废除 `tricpp` 与 `trirv_cc` 之间的 C 源码文本（cfront）边界，
  两前端在内存数据结构层面合流，共用规范化 `Type` 驻留表、Typed-HIR
  中端与 45-trit 寄存器后端；编译器自身保持纯 C99。
- **四项拍板**：① 阶段 1 = `Type` ADT 统一 + Typed-HIR 仅 C 侧落地，
  `tricpp` 暂留 cfront；② 差分第三列 = 冻结 `449962d` 的 77 正 / 53 反
  语料产物为 Golden；③ `_BitInt(N>64)`/`_BinBig` 移出主线（依 ADR-43）；
  ④ 虚表用 `create()` 运行期装配，不改 `trirv_cc`。
- **四条工程红线**：禁语法伪装宏；毒化节点替代跨层 `setjmp`；虚表仅用于
  多态扩展点；**自举约束优先于代码优雅**——新代码必过三列编译
  （`gcc -std=c99 -pedantic -Wall -Wextra -Werror` / `trirv_cc` / `tri-tcc`），
  触及子集限制时改写法而非改编译器。
- **串行步骤**：Step 0 基线冻结 → 1 Type 扩容 → 2 Node 挂 `Type*` →
  3 去字符串分派 → 4 C 侧 Typed-HIR → 5 `cpp/c` 接共享 `Type*` →
  6 拆 cfront 边界。每步一个发射恒等闸门。
- **术语纪律**：「二进制」仅指 2^n 值域语义；可执行文件一律称产物/`.trv`。
- **不在本决策内**：TRV1 容器（tri-tcc 产出，32-bit 指令字）的处置；
  C23「完整」口径是否修订 `TRIRV-COMPLETE-FUNCTIONALITY.md`。
- 全文：`docs/ADR-ROUTE-B-CONVERGENCE.md`（含落盘前 10 项事实修正与
  三列可接受 C99 写法规范）。
- **配套总纲**：`docs/ARCH-ROUTE-B-BLUEPRINT.md`——五层架构图、六子系统
  解耦、四项技术标准（STD-TRV-ABI-01 / LANG-02 / SELFHOST-03 / CANON-04）、
  里程碑 M0–M6 依赖图与量化闸门、四层测试金字塔；含落盘前 10 项事实核验
  （系统调用精确 36 个、`trirv_type` 21 个未执行函数清单、11 条三值位运算
  黄金例机器核对 11/11）。

### ADR-45 实现标准修订：`STD-TRV-SELFHOST-03` 升级为 C99 + `_Static_assert`（2026-12-05；已被 ADR-45 v2 取代）
- **决策**：编译器实现语言基线从「纯 C99 严格子集」修订为
  **「C99 严格子集 + `_Static_assert`」**，不升格为 C11——其余 C11/C23/GNU
  特性继续冻结。第 1 列宿主命令改 `-std=c11 -pedantic -pedantic-errors
  -Wall -Wextra -Werror`，仅借 `-std=c11` 放行这一个关键字，其余非基线
  特性由词法锁拦。
- **依据（三列探针实测）**：trirv_cc 与 tri-tcc 都已正确支持 `_Static_assert`
  （真断言过、假断言 `static assertion failed`、非常量与未定义标识符拒绝）；
  断言用的常量求值本就存在，且编译器源码里的断言会先被宿主编译器独立判一次。
- **被排除的候选**：`enum E : T`（trirv_cc 不支持；布局上每个标量成员恒占一槽，
  堆收益为零；子字打包是独立的跨编译器 ABI 变更）；`<stdckdint.h>`（guest 无
  头文件；45-trit 字上尺寸乘法溢出不可达，同类里真正可达的负长度已在 guest
  `malloc` 入口堵住）；`typeof`（纯 C99 宏已把类型与尺寸绑在同一 token 上；
  且 C11 严格模式下宿主拒绝，放行须升 C23）。
- **门禁落地**（`tests/selfhost_std_lock.py` 57 → 76 项）：词法锁只把
  `_Static_assert` 移出禁用表；新增**断言锁**——含 `sizeof`/`offsetof` 的断言
  条件里不得出现 `[0]` 与 `0` 以外的数字字面量（平台绝对数），只许写宿主与
  guest 恒成立的关系；新增**三列自证**——真断言在宿主 `-std=c11`、trirv_cc、
  tri-tcc 三列都编得过，假断言三列都编不过。
- **dogfood**：第一条进编译器源码的断言在 `cc/cc.c`（45-trit 常量值表
  与残数表等长）。已知限制：trirv_cc 的常量求值不认带 `sizeof` 的条件表达式
  （`ARENA_ALIGN % sizeof(void *) == 0` 被拒）——补齐它属于 LANG-02。
- **同步校准**：蓝图 L3 防线的完整表述改为「三列差分 + 链接期硬错误 + 能红
  自证」；Arena 在 M2 的职责定位为生命周期正确性，不以降峰值为前提；M2 峰值
  目标定为 < 65%（硬门禁 80% 不变）。
- **未纳入（待示下）**：`_Generic`（三列均已可用，C11 严格模式宿主也接受——
  放行只需改锁一行）；`bool`/`true`/`false`/`nullptr` 与 `typeof`（C23，第 1
  列须升 `-std=c23`）。

### ADR-46 M2 执行计划、四项架构条目落点与遗留议题终局定案（2026-12-05）
- **三项议题拍板**：① `_Generic` **不进**实现基线，ADR-45 冻结不重开（`typeof` 与
  `bool`/`nullptr` 须升 `-std=c23`，同样继续禁用）——**已被同日的 ADR-45 v2 取代**（见下一条：
  `_Generic`/`typeof`/`bool`/`nullptr` 进基线，第 1 列升 `-std=c23`）；② Arena 接 `TypeCtx` 的堆净增
  （76.0% → 78.4%）确认接受，并写成 M2 工程约束——Arena 负责**内存生命周期所有权与
  UAF 防护**，不负责压低 brk 峰值，严禁默认假定「用 Arena 就会省堆」，所有布局改动
  必须过 `tests/selfhost_heap.py` 三探针实测；③ M2 从 **M2-1（`Node` 低频字段
  外移）** 启动：距 80% 硬门禁仅余约 8 KB 源码当量，先把 `Node` 从 42 字（378 tryte）
  压到约 25 字（约 220 tryte）。
- **M2 四个子阶段**（顺序推进，每步本地独立提交）：M2-1 `Node` 瘦身（先 L3、再堆三探针、
  再全量）；M2-2 `CompileCtx` + 毒化节点替代 `exit(1)` + 修宏 `#参数` 静默丢弃；
  M2-3 AST 挂 `Type*`、清零字符串分派、并入 `DataLayout` 分离；M2-4 目标语言加固
  （`<stdckdint.h>`、`enum E : T` 只做语法与类型检查，不改 9-tryte 槽位 ABI）+ 总验收。
  总闸门：全量门禁全绿、L3 `stage2 ≡ stage1`、实现标准锁 76/76、自举堆峰值 < 65%。
- **2026-12-06 更正（M2-2/S1 落地）**：宏 `#参数` 并非「静默丢弃」——实测 9 个形状全部响亮失败；
  S1 已实现 `#` 字符串化与 `##` 粘接，并把注释删除提前到宏处理之前（照出并修掉 `#if` 表达式夹注释
  时静默走假分支的既有错编）。实现记录见 `ARCH-ROUTE-B-BLUEPRINT.md`「M2-2 进度」。
- **2026-12-06 更正（M2-2/S3 落地）**：文件级可变 `static` 实测 **228 个**（不是「约 82」——那是按声明数
  估的，多变量声明被低估）：225 个迁入 6 个单层模块状态（`ASM` / `LEX` / `PP` / `SYM` / `CG` / `LINK`，
  模块数由 C 类型定义顺序决定），2 个下放为函数局部，1 个（`TYPE_CTX`）进 `CompileCtx`，另 3 个只读表
  补 `const`。用户同日四条指令钉为 S3 的约束：① **单层模块实例 + `CompileCtx` 指针聚合，严禁
  `CX.cg->X` 双层解引用**（约 1,800 处引用 × 2 个成员访问节点 ≈ 745K tryte）；② 迁移前先做三筛（死变量
  删、单函数伪全局下放、只读常量补 `const`），不盲目全搬；③ `PP_N` 一名两主必须拆开，非零初值显式写进
  `cx_init()`、不得依赖零初始化静默归零；④ **端态探针 ≤ 65.0% 才分批落地；65.0%–66.5% 须暂停写入仓库、
  报端态实测与三探针分桶由用户拍板**（不自行放宽目标线）。端态实测 64.4%，五批落地。
- **2026-12-06 M2-2/S4 落地（错误恢复：毒化节点 + 局部同步，零 setjmp）**。用户四条硬指令：① 禁
  `setjmp` / `longjmp` 跨层恢复，走毒化节点 + 局部同步（语句级跳到 `;` 或 `}`，顶层跳到声明边界）；不分配额外
  诊断缓冲——`cx_errorf` 按原格式直接打印并计数，到 `err_cap = 20` 打印上限提示后中止；整套净增代码 ≤ 80–120 行、
  端态堆峰值 ≤ 65.0% 才落盘。② 独立毒化节点 `N_ERR`（严禁复用 `N_NUM 0`）：`expr_type_adt` 返回 `kTypeError`，
  `eval_r` 遇之静默失败，出错的语句 / 声明整条丢弃且不做浮点语义走查。③ 首条诊断逐字节兼容（含
  `TRV-TEMP-FLOAT-GUARD`），前端出过错即不进代码生成、rc=1——现有负例门禁零修改通过。④ 顺带修
  `int *q = (int){7};`，并新增独立的多错误恢复回归门禁。
  落地事实：前端诊断点 92 处改走 `cx_errorf`（`exit(1)` 146 → 56），净增 44 行，自举堆峰值 64.5%
  （32,405,724 / 50,266,112），全量门禁 177/177；门禁 `tests/cc_multi_error.py` 38 项。
  两条落地时的取舍：**保留致命退出**的有资源上限 / oom / 文件打开 / 后端与链接，以及代码生成期才会走到的 5 处
  （`ty_bytes` / `global_add` / `require_lvalue` / `collect_decls` / `goto_check`）；`eval_r` 的 17 处是 `exit(2)`
  能力闸，不转。**指针对象初始化式检查的范围**：只拦非常量的整数表达式（标量复合字面量、`int *p = a;`、
  `(long)&a`）；整数常量直接作地址（`int *p = 500;`）照收——那是裸地址扩展（clang 报错），既有契约
  `tests/ptr_e2e.py` 的 5 个用例依赖它。**用户 2026-12-06 拍板：维持现状、暂不收紧**——待引入警告分级
  （如 `-Wint-conversion`）或统一治理低层测试写法时，再升级为诊断或要求显式强转 `(int *)500`。实现记录见
  `ARCH-ROUTE-B-BLUEPRINT.md`「M2-2 进度」。
- **M2 起算基线（2026-12-05 M1 收官后实测）**：`cc/cc.c` 9,193 行；`exit(1)`
  137 处（另 58 处其它退出码）；文件级可变 `static` 约 82 个；`const char *ty` 形参
  60 处；`eval_r` 约 750 行；自举堆峰值 78.4%（容量 50,266,112 tryte）。
- **两条三进制架构防呆**：TriRV 栈向高地址增长、三进制 `&` 无位掩码语义——动态栈帧
  对齐必须除法取整；`TypeCtx` 驻留表是线性链表 + 结构比较（O(N)），哈希索引
  （约 40 行）为低优先级可选项，不占 M2 堆预算。
- **四项架构条目落点（全部批准）**：`DataLayout` 分离 → M2-3；HIR 校验器 → M3 硬性
  退出闸门；Guest 越界检查 → 只做 C VM 侧堆块头访存校验模式，严禁编译器插桩；
  行号表 + RSP 远程调试 → Stub 放 VM / `debugger/dbg.py`（自定义 45-trit /
  72-bit 容器寄存器描述 XML），行号与帧变量段发射排在 M2-1 释放堆余量之后。
- **遗留议题终局定案（销项）**：TRV1 保持现状，Route B 期间不改动 `tri-tcc`，保护
  `nc_v30 → 2867bd60…` 固定点零扰动，M6 之后再独立评估；C23 维持「已声明目标集
  全覆盖」契约（31/32，缺口 TF40 排在 M3 之后，M5 前不扩充 `_Atomic` 全内存序等
  新特性）；`__int128` 宿主例外保留在册两行（只减不增），仅在适配无 `__int128` 的
  Stage0 宿主时替换为可移植多肢 helper。

### ADR-45 修订 v2：`STD-TRV-SELFHOST-03` 升级为 C23 精选工程子集（2026-12-05 用户拍板，2026-12-06 落地）
- **决策**：编译器实现语言基线从「C99 严格子集 + `_Static_assert`」升级为 **「C23 精选工程子集」**
  （立足 GCC 16 / Clang 23，不再迁就 C99 种子编译器），取代 ADR-46 ①「`_Generic` 不进实现基线、
  ADR-45 冻结不重开」的定案。原则 **「先验证、后自用」**：每个放行项先在 clang `-std=c23` /
  trirv_cc / tri-tcc 三列验证，再进编译器源码。
- **第 1 列**改 `-std=c23 -pedantic -pedantic-errors -Wall -Wextra -Werror`（宿主库依赖仍只放行
  `strdup`；`__int128` 在册两行只减不增）。
- **放行**：`_Static_assert`、`typeof` / `typeof_unqual`、`_Generic`、原生 `bool` / `true` / `false` /
  `nullptr`，以及 `<stdckdint.h>`（2026-12-06 三列验证后放行，见下「步骤 2」）。
- **依据（三列实测）**：`tests/c23_features_diff.py`（clang `-std=c23` / trirv_cc / tri-tcc，
  63 例 176 项）——trirv_cc 在 `edbb1f5` 把 `_Bool`/`bool` 落到语言层（1-tryte 对象、存取即归一到
  0/1，ABI 与 tri-tcc 一致）；`typeof` / `typeof_unqual` / `_Generic` / `nullptr` 三列行为一致；
  假断言（含 `false` 关键字写的）三列必红。
- **三条红线**：① **E 类位运算锁**（禁二元 `&` `|` `^` 及其复合赋值；一元取地址含 `(T *)&x` 放行）
  ——本征方言里这三个运算逐 trit 取 min / max / XOR；② **F 类中立断言锁**（含 `sizeof` / `offsetof`
  的断言除 `0` 与 `[0]` 外不得有数字字面量）；③ **先验证后自用 + 禁区**：`auto` 类型推导、扩增
  `__int128`，以及 **H. 过渡期浮点锁**；`constexpr` / `_BitInt` / `#embed` / `[[属性]]` / GNU 扩展等
  仍由词法/语法锁封锁。
- **H. 过渡期浮点锁（编译器源码 `cc/`，TF40 接通前）**：**编译器自身源码的过渡期自举约束，与目标语言
  能力（`STD-TRV-LANG-02`）无关**——目标语言的浮点是既定核心能力，从未禁用：VM 已有硬件 F 扩展指令
  （`FADD`/`FSUB`/`FMUL`/`FDIV`/`FLW`/`FSW`，`tri-tcc` 已在用），排期 M3（Typed-HIR）之后、M5 之前
  由 trirv_cc 接入 `TF40`。依据（2026-12-06 实测）：浮点字面量在 trirv_cc 解析期已响亮报错；但不带
  字面量的 `float` / `double` 变量与强制转换（`double a = 1, b = 2; a / b`、`(double)1 / 2`）在宿主
  `-std=c23` 与 guest 自举下都编得过，在 VM 里静默按 9-tryte 整数算术执行（`a / b * 10`：宿主 5、
  guest 0）——同一份源码宿主全绿、自举后静默全错，它是 TF40 接通前拦截这类静默错编进入编译器源码的
  唯一机械屏障。**解除条件**：M3 之后 `TF40` 硬件 F 扩展指令接入 trirv_cc、并通过 tri-tcc / VM 浮点
  对拍后，走 ADR 修订删除 H 锁。
- **配套（2026-12-06 用户拍板；同日修订见下「步骤 3 修订」）**：trirv_cc **目标语言侧**的临时浮点拦截——
  初版是「独立的 `float` / `double` / `long double` 声明与强制转换」解析期报错；用户随后拍板**改为语义层**：
  触发条件是「出现浮点值计算或跨类型数值转换」，不是「出现浮点类型名」——同类型 9-tryte 载体搬运（声明、
  原型、指针、`sizeof`、`va_arg`、同类型赋值/传参/返回）放行，浮点字面量 / 算术 / 比较 / 真值 / 整浮转换
  编译期硬拒；保留 P5 `_Complex` 豁免（`_Complex float` / `_Complex double` / `__real__` / `__imag__`）；所有
  拦截点与放行分支标 `TRV-TEMP-FLOAT-GUARD`，TF40 落地后一次性拆除。排在 `<stdckdint.h>` 之后、M2-2 之前。
- **tri-tcc 双轨**：编译器本体不改（ADR-17 冻结）。共享头（`cc/arena.h`、`cc/type.h`、
  `tests/corpus/type_whitebox.c`）带垫片：`#if !defined(__STDC_VERSION__) || __STDC_VERSION__ <
  202311L` 时补 `bool _Bool` / `true 1` / `false 0` / `nullptr ((void *)0)`（全套 `#ifndef`，命令行
  `-D` 优先）。**实测更正**：tri-tcc 默认模式报 `__STDC_VERSION__ = 199901L`，但原生就认这四个词
  （`-nostdinc`、不加 `-D`、连 `-std=c11` 也编得过）——垫片对它只是无害冗余；**真正承重的是宿主产物
  构建**：`tests/_build_cache.py` 用 `-std=gnu11`，没有垫片 `bool` 编不过（`use of undeclared identifier
  'bool'`）。单测套件 tri-tcc 列仍带 `-Dbool=int`（现无源码使用 `bool`，三列输出不变）——首次在编译器
  源码里自用 `bool` 时须同步删去该 `-D`，让三列都是 `_Bool`（1 tryte）。
- **门禁落地**（`tests/selfhost_std_lock.py`，76 → 128 项）：第 1 列切 `-std=c23`；词法锁移出
  放行词、新增 `auto`（含 C99 存储类写法）与 `unreachable`/`char8_t`/`_Decimal*`；新增 **I. `_Generic`
  限定符锁**（关联类型带 const / volatile / restrict——trirv_cc 不追踪限定符，只写无限定的关联类型）；
  新增 H 锁（浮点字面量 + 浮点类型关键字，成员访问与整数后缀不误报）；放行项零误报与逐条能红自证；
  `_Static_assert` 三列自证加 `false` 关键字假断言；新增 **J. 放行特性三列自证**（同一份样本宿主 c23 /
  trirv_cc（VM 运行 exit 0）/ tri-tcc 都编得过）与垫片自证（宿主 gnu11：无垫片必红、有垫片必绿）。
  单测套件（`arena_unit` / `cc_type_unit`）的「列 1 宿主标准」同步切 `-std=c23`。
- **仍不纳入**：`enum E : T`（布局上每个标量成员恒占一槽，堆收益为零；子字打包是独立的跨编译器 ABI
  变更）；`ARENA_NEW` 用 `typeof` 封装（纯 C99 宏已把类型与尺寸绑在同一 token 上）；`typeof` 版
  `SWAP` / `MIN` / `MAX` / `ARENA_CLONE`——现无调用点，出现第一个调用点时直接写成单次求值版。
- **实测（落地树）**：锁 128/128（步骤 2 后 142/142）；Arena 单测 16/0、Type ADT 三列同源 16/0（456 项）、覆盖率门禁 8/0；
  L3 oracle 23/23 + 电池 25/25 + 25/25 + 固定点；自举堆峰值 30,698,964 / 50,266,112 = 61.1%
  （垫片只多 18 tryte：guest 是 C23 模式，`#if` 块整段跳过）。

### ADR-45 v2 步骤 2：`<stdckdint.h>` 三列验证放行与 Arena 尺寸计算加固（2026-12-06 落地）
- **交付物**：`cpp/c/port/stdckdint.h`——ISO C23 7.20 `ckd_add` / `ckd_sub` / `ckd_mul` 的自包含可移植实现
  （不依赖 `<limits.h>`、不依赖 `__builtin_*`）。做成可移植头而不是 trirv_cc 内建：tri-tcc 本体冻结
  （ADR-17），内建只能服务一列；可移植头让三列编的是同一份源码。
- **语义**（C23 7.20.1）：把 a、b 当作无限精度整数算出精确结果 E；E 落在 `*result` 类型值域内 → 存入并返回
  false；否则返回 true 并存「按 `*result` 位宽回绕」的值。三个入口对 `result` / `a` / `b` 各求值一次。
- **写法受实测事实约束**（VM 运行期）：guest 的 char 是 1 tryte = 5 trit（有符号 ±121 / 无符号 0..242），
  其余整型 45 trit，有符号值域对称；结果类型的界在运行期从类型自己求（tri-tcc 的常量折叠是 64 位二进制
  模型）；回绕值显式取模落进值域（trirv_cc 表达式里对 char 族的强转不收窄）；类型分派全靠 `_Generic`
  （trirv_cc 不支持宏 `##`）；tri-tcc 把 short 当 int、unsigned short 当 unsigned，关联表里不能重复列。
- **三列入口（三列同源）**：trirv_cc 自举 `-I cpp/c/port`；tri-tcc 经 `cpp/c/port_tcc/stdckdint.h` 转发
  （它自带的头走 `__tcc_*_overflow`，是 64 位二进制模型）；宿主构建经 `cpp/c/port_host/stdckdint.h` 转发
  （`tests/_build_cache.py` 的 `HOST_STDCKDINT_INC`，7 处宿主构建点统一引用）。**两条实测更正**：
  ① 不能写成引号相对路径 `../cpp/c/port/stdckdint.h`——VM 的文件沙箱拒绝带 `..` 的路径，自举列直接
  `file not found`；② 宿主工具链未必缺这个头——Apple clang 21 自带一个走 `__builtin_*_overflow` 的
  （`-std=gnu11` 也可用），没有入口时会**静默**用它自己的；入口的作用是确定性（宿主产物与 guest 两列
  用同一份实现），不是补缺。
- **验证**（门禁 `tests/stdckdint_diff.py`，22 项，约 18 秒）：A 宿主对 `__builtin_*_overflow`
  768,000 例 × 两个档位（`-std=c23 -pedantic` + UBSan；`-std=gnu11` 产物构建档位）0 FAIL；B 模型差分
  三列（clang + UBSan / trirv_cc / tri-tcc）各 18,020 例——10×10 操作数类型对 × 10 结果类型 × 3 运算 ×
  6 组值，另含四类命名边界（正负向溢出、负数 → 无符号、越界数乘零、超宽乘积）——0 FAIL；C 负例：plain
  char / `_Bool` 作结果类型三列编译期拒绝，枚举按兼容整数类型接受（标准只建议诊断，clang 自带头同样如此）；
  D 变异自检：9 个变异体全部被抓（7 个 45-trit 上可检出的由 trirv_cc 哨兵抓，2 个只在补码宿主承重的由
  宿主 oracle 抓）。
- **等价变异（如实登记）**：三条逻辑黑盒差分检不出。「幅值和回绕」只在补码宿主承重——45-trit 上
  2·SMAX = 3^45−1，两个有符号操作数的幅值和永不越出 3^45；「`|SMIN| = SMAX + UMAX % 2`」同理——guest 的
  UMAX 是偶数；「有符号回绕值显式落负」在三列上都是等价变异——最终强转 + 赋值就完成回绕，它存在只为不让
  头文件依赖实现定义的越界转换（C23 6.3.1.3）。
- **自用（Dogfooding）**：`cc/arena.c` 两处 `ckd_add`。`arena_need`：判定与原先的
  「`n > ~(size_t)0 − 常量`」等价，但不再依赖编译器对 `~` 的常量折叠；`arena_take_block`：
  `malloc(块头 + 数据区)` 的申请尺寸回绕检查——**原先没有这道检查**，`chunk` 很大时按回绕后的小尺寸申请、
  `b->size` 却记着巨大值。红 → 绿实证：新测试对旧代码 2 条 FAIL，开 ASan 报
  `heap-buffer-overflow ... in arena_alloc`。arena.c 没有乘法位点，`ckd_sub` / `ckd_mul` 无调用点。
- **顺带钉下的实测事实**（2026-12-06，trirv_cc 与 tri-tcc 逐项一致）：char 族收窄符合 C 语义，一律
  mod 243（`(unsigned char)-121 = 122`、`(unsigned char)-1 = 242`、`(signed char)183 = -60`）；tri-tcc 把
  常量表达式里的 `~(size_t)0` 折成 2^64−1，落到 45-trit 约 7.2×10²⁰——不是 size_t 最大值，Arena 单测 t07
  因此改为运行期求界值；trirv_cc 的 JAL 立即数是 13 trit，同一编译单元内调用点到被调函数超过 797,161
  tryte 报 `JAL 超 imm13`（响亮失败，非静默；门禁程序按叶子分片绕开）。
- **门禁落地**：新增 `stdckdint_diff.py`（套件 174 → 175）；锁套件 128 → 142——新增 **K. `<stdckdint.h>`
  放行自证**：三列样本（溢出 / 回绕 / 乘零）编得过且算得对、plain char 三列必红、依赖闭包含头文件并受
  同一套词法锁（位运算锁覆盖整个闭包，不只 `cc/`）、自用在位、`-H` 证明宿主构建实际包含的是仓库的头；
  `_build_cache.unity_deps` 跟进仓库自带的尖括号 include，内容寻址缓存随头文件失效。Arena 单测 53 → 55。
- **实测（落地树）**：差分 22/22；锁 142/142；Arena 16/0（55 项）；Type ADT 16/0；L3 oracle 23/23 +
  电池 25/25 + 25/25 + 固定点；自举堆峰值 30,886,470 / 50,266,112 = 61.4%（头文件多 0.37 个百分点）。

### ADR-45 v2 步骤 3：trirv_cc 目标语言侧临时浮点拦截扩面（2026-12-06 落地；同日修订，见下一节）

> 本节是初版（解析期拦截）的落地记录，保留作对照。现行口径以「步骤 3 修订」为准：类型名不再触发，
> 触发的是浮点值计算与跨类型数值转换。
- **性质**：目标语言的**临时缺口**拦截，不是能力口径——TF40 排在 M3 之后接入 trirv_cc，接通后走 ADR 修订
  一次性拆除（`grep -n TRV-TEMP-FLOAT-GUARD cc/cc.c` 即得定义与全部调用点；门禁
  `tests/cc_float_guard.py` 随之删除）。与 H 锁是两回事：H 锁管编译器自己的源码（`cc/`），本条管
  被编译的程序。H 锁保留——它跑在快集里、报真实文件与行号，不必等到 L3。
- **改动前实测**（`abc0c5b` 树的 trirv_cc）：浮点字面量已被拦，但不带字面量的浮点程序全部编得过，并在 VM
  里静默按 9-tryte 整数算——`double a = 1, b = 2; a / b`、`(double)1 / 2` 的 `* 10` 宿主 5、guest 0；
  声明（局部 / 全局 / static / extern / const / 数组 / 指针 / 多声明符）、形参、返回类型、强转、复合字面量、
  typedef、结构体与联合体成员、`sizeof(double)`、`_Alignof(double)`、`typeof(double)`、`_Generic` 关联、
  宏展开、`for` 初始化声明、函数指针等 30 种写法无一声响。另有两处字面量形态漏网：`1f` 报
  `expect ';' got 'f'`、`1.` 报 `expect ';' got 'return'`。
- **实现**（`cc/cc.c`，净增 21 行）：唯一出口 `float_guard`，诊断统一为
  `L%d: error: floating-point {type|literal} '…' is not supported yet: trirv_cc has no floating-point backend
  (TRV-TEMP-FLOAT-GUARD; the TF40 backend is scheduled after milestone M3 - see docs/DECISIONS.md ADR-45)`。
  卡点四处：词法层两处（浮点字面量；补齐 `1.` / `1f`——`1L` 是长整型不拦，十六进制的 `f` 是数字位走不到
  这里）+ `parse_type` 两处（`long double`；`double` / `float`）。**选在 `parse_type` 的理由**：它是独立
  浮点类型的唯一入口，声明、形参、返回类型、强转、成员、typedef、`sizeof(类型)`、`_Generic` 关联全经此地，
  一处设卡零漏网；代价是 `sizeof(double)` 这类本无害的写法也被拒（响亮、一致，登记为设计内）。
- **豁免**：P5 `_Complex` 分支不动——`_Complex float` / `_Complex double` / `double _Complex` / `float _Complex` /
  `_Complex long double` 与 `__real__` / `__imag__` 照旧。顺带补齐 `long double _Complex` 拼写：此前落到 `long`
  的整数分支、把 `_Complex` 留在原地报 `expect ';' got …`，现在与 `_Complex long double` 是同一类型（本目标
  浮点同宽）。豁免的边界：`double r = __real__ z;` 被拒（独立 double 声明），要用 `int` 接。
- **验证**：
  - 门禁 `tests/cc_float_guard.py`（67 项，约 9 秒，快集）：A 正例 16——整型程序（含词法邻域：后缀 /
    十六进制 / 二进制 / 八进制 / 数字分隔符）与复数各拼写，编译 + VM 运行；B 负例 43——独立浮点类型 32 种
    写法 + 字面量 11 种形态，必须编译失败、诊断带标记与拼写、**不产出 `.trv`**；C 宿主对照 2——两例在宿主上
    exit 5；D 能红自证 6——把类型卡还原成改动前的放行后 30/32 负例被放行、两例重新「编得过 + VM 静默
    exit 0」；拆掉 `_Complex` 豁免后后缀拼写转红；逐处带标记。
  - 差分恒等：`tests/` `cpp/` `cc/` 下的 116 个 `.c` 新旧编译器对比，原本编得过的 38 个产物**逐字节相同**；
    涉浮点的文件只变诊断文本。
  - 波及面（全量门禁照出后逐项实测，四类）：
    ① 自举链接单元（`cc/cc.c`、`type.c`、Arena、libc、musl、rt）与 guest 头 `cpp/c/port/*.h`
    无任何独立浮点声明，自举不受影响；② `cc/guest_math.c` 含浮点字面量，trirv_cc 本来就编不了
    （tri-tcc 列专用）；③ **guest libc 的浮点接口单元** `libc-musl/musl/{ecvt,fcvt,gcvt}_tri.c` 与
    `ecvt_mono.c` 按设计由 trirv_cc 编译——musl 原型的 `double value` 形参在本目标上就是 TF40 raw
    载体，库体是纯整数代码（`strtod.c` 头注释）。拦截后它们被拒，全量门禁照出两处：
    `float_libc_e2e.py`（浮点 libc 五函数契约，2512 项 FAIL）与 `libc-musl/batch_musl_compile.py`
    （musl 单元批量管线，66 个里 3 个 FAIL）；④ `tests/trvo_e2e.py` 的 T9b（同样链 `ecvt.c`）。
    **一处判断失误如实记录**：落地前我只扫了 `tests/` `cpp/` `cc/` 下的 `.c`，看到 musl 文件带
    `double` 就推断「trirv_cc 本来就编不了、只归 tri-tcc 列」，还写进了文档——那是把
    `guest_math.c`（有字面量）的情况错套过去，没有逐个验证。
- **浮点载体单元的处理（trirv_cc 列）**：源文件不动（tri-tcc 列里 `double` 是真类型）。共用助手
  `tests/_bootstrap.float_transport_copy` / `float_transport_text`：把**代码段**里的 `long double` /
  `double` / `float` 换成同宽的 `long long`，注释与字符串字面量不动（只在注释里提到 double 的
  `strtod.c` 不算），副本落在进程草稿目录。拦截落地前的编译器实测：最终程序逐字节相同（`-l` 拼接，
  ecvt/fcvt/gcvt 调用程序 7587 B；T9b 4175 B）；导出的 `.trvo` 每个被替换形参恰有一行不同
  （`PARAM 0 value 6 double` → `PARAM 0 value 9 long long`），代码行全同。接入三处：批量管线（载体单元
  单独列出，`≈` 行）、浮点 libc 契约套件（它生成的调用程序本来就按 `int raw` 看待这个接口）、T9b。
  护栏：musl wide 套件新增「浮点载体单元恰好 = stdlib/ecvt|fcvt|gcvt」——多一个少一个都要人来看；
  T9b 的四次编译 rc 入检（此前任一编译失败都只是**静默少跑**检查）。TRVO e2e 30 → 35（入册标签原写
  「25 项」已更正）。
- **取舍（已报用户；同日由用户拍板，见下一节「步骤 3 修订」）**：按「独立的 `double` 形参一律拒绝」的口径，
  trirv_cc 在 TF40 接入前不能再原样编译 guest libc 的浮点接口单元，只能靠载体副本绕行。
- 顺带更正 `libc-musl/preprocess_musl.py` 里过时的 SKIP 理由（原文「DECISIONED: no FP on TriRV」，
  ADR-38 已判为过时规则）：守卫保留，理由改为「trirv_cc 在 TF40 接入前无浮点后端」。
- **残留（如实登记）**：P5 豁免内，`_Complex` 的成员参与运算仍是整数语义（`__real__ z / 2`：宿主 0.5、
  guest 0；带字面量的写法已被拦），随 TF40 接入一并解决。
- **门禁落地**：新增 `cc_float_guard.py`（套件 175 → 176）；锁套件 H 节的依据文字改写（142 项不变）；
  musl wide 7 → 8（载体单元登记）；浮点 libc 契约 4928 项不变；`docs/FEATURE-WIDTH-SUPPORT.md` 里
  「`(double)1/2` 得 0」的旧行为已改写。
- **实测（落地树）**：浮点拦截门禁 67/67；差分恒等 38/38；P5 `_Complex` 10/10；复合左值 27/27；C11/C23
  共享语料 trirv_cc 列 39 PASS / 0 FAIL / 1 XFAIL（不变）；锁 142/142；浮点 libc 契约 4928 PASS / 0 FAIL
  （不变）；musl 批量管线 OK 65 / SKIP 1 / FAIL 0；TRVO e2e 35/35；L3 oracle 23 + 电池 25/25 + 25/25 +
  固定点；自举堆峰值 30,918,861 / 50,266,112 = 61.5%（+0.06 个百分点）；**全量 176 套 176 PASS**
  （337.2 s，`--jobs 4`，热缓存；同一编译器源码的上一轮冷缓存 531.8 s 是 174 PASS / 2 FAIL——就是上面
  载体副本接入前转红的那两套）。以上均为 trirv_cc 主线列的数字。

### ADR-45 v2 步骤 3 修订：浮点拦截改语义层——同类型载体搬运放行（2026-12-06 用户拍板，同日落地）

- **决策（用户）**：批准维持 guest libc 浮点接口单元「只搬运不算术（9-tryte 载体副本）」的可编性，不在预处理 /
  解析期一刀切封杀纯声明与同类型搬运；临时诊断的触发条件**从「出现浮点类型名」收紧为「出现浮点值计算或跨类型
  数值转换」**。取代同日初版的「独立的 `float` / `double` / `long double` 声明解析期统一报错」。架构依据（用户给出）：
  float 与 double 均占 1 机器字（9 tryte）——纯搬运（参数传递、返回值转发、`va_arg(ap, double)`、同类型赋值）是
  9-tryte 原样拷贝，不存在语义失真；一刀切会让 `#include <stdlib.h>` / `<math.h>` 类程序在解析头文件时失败，并切断
  guest libc 与 tri-tcc 编出的浮点单元之间的 `.trvo` ABI 衔接。
- **精确边界**：
  - **放行**：同类型载体搬运与声明——`double f(double)` 原型、`double *`、`sizeof`、`va_arg(ap, double)`、
    `double a = b;`（b 同为 double）；本目标 float / double / long double 同宽，三者互赋也是恒等搬运；P5
    `_Complex float` / `_Complex double` 及 `__real__` / `__imag__`（既有 P5 套件零回归）。
  - **编译期硬拒绝**：浮点字面量（`1.5`、`0.0f`；词法层，自 2026-12-05 起）；浮点算术、一元负号与关系 / 相等比较
    （`+ - * / += -= *= /= < > <= >= == !=`）；整数↔浮点数值转换——显式强转 `(double)1`、`(int)d`，以及隐式转换
    `double a = 1;`。
- **实现**（`cc/cc.c`，+308 / −25 行，约半数是注释；全部标 `TRV-TEMP-FLOAT-GUARD`）：
  - 词法层字面量两处不变，统一出口 `float_guard(line, kind, name, namelen, extra)`，诊断种类 `literal` /
    `arithmetic` / `comparison` / `truth` / `negation` / `operation` / `conversion` / `argument`，如
    `L3: error: floating-point arithmetic '/' on 'double' is not supported yet: … (TRV-TEMP-FLOAT-GUARD; …)`。
  - `parse_type` 的两处卡点改为放行（`long double` 是独立类型串 `TY_LDOUBLE`，尺寸 9），并置位 `FLOAT_SEEN`。
  - **语义层 `fsem` 一族**（定义在 `parse_block` 之前）：每条语句解析完的那一刻走查一遍（`parse_block` 循环逐条
    调用；嵌套块各自负责自己那条，switch 体与外层同作用域、由 switch 语句自己走）；全局初值在 `global_add` 之后
    查；`return` 对照正在解析的函数返回类型。表达式走查返回三值：1 = 浮点值，0 = 非浮点，−1 = P5 复数分量（豁免，
    与任何类型相容）。赋值 / 初始化 / 实参 / `return` / 三目两臂做整浮对照；二元运算里浮点操作数参与算术与比较即报；
    真值位置（`if` / `while` / `for` / `do` / 三目条件、`!`、`&&` / `||`、`switch`、数组下标）浮点操作数即报；
    复合赋值按「`a = a op b` 且左操作数共用同一节点」结构化识别，诊断写 `'+='` 而不是 `'+'`。
  - **原型形参类型表 `PROTPT`**（逐原型指向形参类型数组；此前原型只记名字、形参数、返回类型、变参、static）——
    实参对照要它；`fn_param_type_now` / `fn_ret_type_now` 以「本文件已解析的定义优先，其次原型」为口径。
  - **省时开关 `FLOAT_SEEN`**：本文件没出现过浮点类型名（`double` / `float` / `long double` / `_Complex` 任一拼写，
    `parse_type` 置位）就整体不走查——编译器自身与绝大多数程序分文不付（自身源码产物逐字节不变，见下）。
  - **P5 豁免两层**：分量 `__real__ z` / `__imag__ z`（含 `__real__ *p`）记为 −1；整个 `struct __trv_complex` 的初始化
    （`double _Complex z = {2, 3};`）只走查表达式、不做成员对照——re/im 以整数初值写是既有用法。初版把后者当成
    「结构体成员逐个对照」，四个后缀拼写正例被误拒，门禁照出后修正。
  - **经函数指针的调用**：裸写 `fp(a)` 在解析期与调用函数无法从语法上区分，按名字的可见声明判定——局部 / 形参同名
    对象 → 经指针；本文件的定义或原型 → 函数；全局对象 → 函数指针；都不是 → 未声明的外部函数，按未知签名放行。
    函数指针的签名不进类型系统（一律 `int*`），所以经指针传浮点实参一律拒绝（`floating-point argument 'indirect call'`）。
  - **顺带修正 `expr_type_adt` 的变量查表顺序**：此前是「gen 期局部表 → 全局 → 解析期局部表」，解析阶段 gen 期局部表
    是空的，块内同名局部变量会被全局抢先命中（`double g;` 加函数内 `int g; g++;` 会被语义层误判成浮点自增）。改为解析期
    局部表先于全局；gen 期该表恒空，代码生成不受影响（差分恒等实证）。
- **载体副本全部撤销**：`tests/_bootstrap.float_transport_text` / `float_transport_copy` 删除（`_blank_noncode` 保留）；
  `libc-musl/batch_musl_compile.py` 直接编译 tri 重写单元（登记表 `FLOAT_INTERFACE`，`≈` 行改为「原生编译」）；
  `tests/trvo_e2e.py` T9b、`tests/float_libc_e2e.py` 改链原文件。**调用程序按真接口重写**：此前它们声明
  `int raw` 形参、把整数直接传给库里的 `double` 形参——那是跨单元看不见的 int→double 隐式转换，正是语义层要拒的
  写法；现在写 `double v; *(int *)&v = raw; f(v);`（与库内 `raw = *(int *)&value;` 同一惯用法；`int` 是 45 trit）。
  四个 musl 单元文件头加逐字标记 `/* TRV-TEMP-FLOAT-GUARD: lift when TF40 lands post-M3 */`。
- **已知边界（如实登记）**：形参类型未知的调用照常放行——`()` 原型、变参尾部（`printf("%d", d)` 编得过）、隐式声明、
  没原型而定义在后面的函数；跨单元的整浮错配编译器看不见。经函数指针的调用，浮点结果按 int 处理。聚合初始化的
  花括号省略写法只走查表达式、不做整浮对照。**真值判断是从比较规则延伸的**（用户表里没有单列 `if (d)`、`!d`），
  理由是浮点真值即与 0.0 比较；如不需要可单独收回。K&R 形参声明本就不支持（`int` 版同样报错），与浮点无关。
  P5 豁免内 `__real__ z / 2` 仍是整数语义，随 TF40 接入解决。
- **验证**（编译器 = trirv_cc）：
  - 门禁 `tests/cc_float_guard.py` 重写为 135 项（约 31 秒）：A 正例 33——纯整数程序 5、同类型载体搬运 13
    （函数传递与返回、`va_arg` 第 1 / 第 2 个、数组 / 成员 / 全局、三种浮点类型互赋、typedef + 只给原型的调用、
    指针运算与 `(void)`、libc 载体惯用法、结构体按值返回、同类型复合字面量与三目、`double r = __real__ z`）、
    guest libc 四个浮点接口单元原生编出 `.trvo`（形参记录就是 `double`：1 / 1 / 1 / 3 条）、P5 `_Complex` 11；
    B 负例 86——字面量 11 + 算术 / 比较 / 真值 / 转换 75，必须编译失败、诊断带标记与种类、不产出 `.trv`；
    C 宿主对照 4（被拦下的程序在宿主上的真实答案）；D 能红自证 12——关掉语义检查后 75 个语义负例全部泄漏、
    字面量 11/11 仍被拒、用户点名的三例重新编得过（两例静默算错 exit 0、宿主 5；`double a, b; a / b` 是两个
    未初始化的 0 相除，落除零陷阱 exit 136），载体正例 13/13 照常通过；拆掉 `_Complex` 后缀豁免后 2 例转红；
    拆掉 P5 分量豁免后 11/11 复数正例转红；标记齐全（`float_guard` 6 处、放行分支 2 处、四个单元文件）。
  - 独立探针（`tmp/routeb/step5/carrier_probe.py`，10 个自检程序）：9-tryte 载体经函数传递、`va_arg`、数组 /
    成员 / 全局后位型逐 trit 保持，VM exit 0，10/10。
  - 差分恒等：旧编译器（`7174984`）编得过的 38 个扫掠语料文件，产物逐字节相同 38 个；**编译器自身源码**（带
    guest libc / musl / rt 三个库）新旧产物逐字节相同（643,369 B，sha256 一致）；新放行的 4 个文件与步骤 3 之前的
    编译器（当时 double 按 9-tryte 整数静默编）`.trvo` 逐字节相同 4/4；语料里没有被语义层新拒的文件。
  - 同构对照：旧编译器走 long long 载体、新编译器原生 double（两边 main 的操作序列相同，只差类型名），T9b 最终程序
    逐字节相同（4195 B，sha256 一致），`.trvo` 只差 `PARAM` 类型串一行——原生放行没有改变任何代码生成。
  - 走查开销：`FLOAT_SEEN` 关时为零；强制打开（编译器自身源码前置一行 `typedef double`，逐语句走查）宿主
    编译 0.491 → 0.522 s（**+6%**），产物仍逐字节相同（643,369 B）——走查对代码生成没有副作用。
  - 套件：浮点拦截门禁 135/135；浮点 libc 契约 4928 PASS / 0 FAIL；TRVO e2e 35 → 36（形参记录 = double、整数直传
    double 形参被拒，两条入检）；musl wide 8 → 10（登记行 = 原生编译、源码实测的浮点单元集合 = 登记表）；P5
    `_Complex` 10/10；C11/C23 共享语料 39 PASS / 0 FAIL / 1 XFAIL（不变）；锁 142/142；L3 oracle 23 + 电池 25/25 +
    25/25 + 固定点；**自举堆峰值 31,901,274 / 50,266,112 = 63.5%**（S2 时 61.9%，+1.6 个百分点；65% 目标线内余量
    约 77 万 tryte）；**全量 176 套 176 PASS**（554.8 s，冷缓存，`--jobs 4`）。
- **门禁写作中被「能红自证」抓出的两处夹具错误**（如实记录）：① `double c = 1;` 与公共前缀里已有的 `char c` 重名——
  真编译器上浮点诊断先报、碰巧通过，关掉语义检查的变异体上却因「重名」被拒，等于这个负例没有证明拦截在起作用；
  ② 变异体上 `double a, b; a / b` 的预期写成「静默 exit 0」，实测是除零陷阱 136。两处都已改。

### ADR-47 M2-3 第 0 步：自举堆峰值治理——guest 分配器原地 `realloc`（①）与最终汇编的释放次序（②）（2026-12-06；已落地）

- **决策（用户，2026-12-06）**：M2-3 第 0 步走方案 2（`cc/libc.c` 原地 `realloc` + 代码生成期碎片治理），方案 1
  （A + C，端态 64.6%）只作保底熔断；验收线 = 自举堆峰值与越线文本都 **< 60%**，配分配器白盒单测。执行时收窄为
  **单变量**：只落地原地 `realloc` + 白盒（含文档），量出两份账单后停下汇报，不改 AST 节点生命周期。
- **实现（`cc/libc.c`，+105 / −12 行；该文件不能 `#include`、不能定义宏）**：
  - 尺寸算术改走文件内自包含的检查函数：`tri_umax` / `tri_add_ovf` / `tri_mul_ovf` / `tri_align9_ovf` /
    `tri_need` / `tri_grow_top`，全部 `static`。类型用 `unsigned`（本目标与 `size_t` 同型）；最大值在运行期求
    （`z = 0; return z - 1;`），不写 `(size_t)-1` 这类常量表达式——tri-tcc 的常量折叠是 64 位二进制模型。
    guest 上 `n` 是有符号 45-trit 且已拒负值，其实到不了溢出，纯防御；对一切合法 `n` 结果与旧式逐位相同。
  - `realloc` 能原地就原地：收缩原地切尾（余量 ≥ 3 字才切，交 `free` 与后继合并）；扩张先吞并物理后继空闲块
    （摘链必须先找到前驱），不够且贴顶就推进 `brk`，推进后用 `brk(0)` 复查；都不行才「新分配 + 逐字拷贝 +
    释放」。判定顺序负长度 → 空指针 → 零长度，`realloc(0, 0)` 与 `malloc(0)` 同义。
- **白盒门禁 `tests/libc_realloc_wb.py` + `tests/corpus/libc_whitebox.c`**（19 项，四列：宿主 gcc /
  clang / clang+ASan·UBSan（libc 在宿主上本来编不了，此列用步长适配副本）、trirv_cc → C VM、tri-tcc → C VM、
  trirv_cc → PyVM）：四列 19 PASS / 0 FAIL；对基线 libc 跑红 11 项；6 个变异体全部被抓。**白盒抓出一个真缺陷**：
  吞并后继后余量不足 3 字时块头仍按 `need` 写，留下无主字、破坏块链（伪随机序列 t13 第 108 步首现）——改为写合并后的
  字数，并加用例 t05b 与对应变异体。
- **验证（编译器 = trirv_cc；detached worktree，冷缓存）**：全量 **178 套 178 PASS / 0 FAIL**（714.5 s）；
  实现标准锁 142/142；L3 固定点（stage2 ≡ stage1）；分配器相关：白盒 19/0、malloc/free 16/16、guest ABI 子集 11/0、
  musl libc + busybox 51/0、Arena 单元 16/0。
- **账单一（仓库自带堆三探针，不带标签）**：

  | 文本 | 基线 libc（搬家 `realloc`） | 原地 `realloc` |
  |---|---|---|
  | 端态：解析完成点 | 27,639,504 | **26,981,766（53.7%）** |
  | 端态：峰值 | 32,405,724（64.5%） | **33,191,631（66.0%）** |
  | 越线文本（M2-2/S4 的 a 批） | 35,903,772（71.4%） | **33,275,574（66.2%）** |

  在用峰值 26,899,740（53.5%）；解析完成点的 brk 与在用相等——词法期「一个 8.25M 的记号数组占 24.75M brk」的
  浪费清零，131,072 记号的倍增台阶消失。**判据未达**：峰值反而比基线高 0.8M；基线的 64.5% 是布局运气（同一份
  编译器源码换上带标签的探针 libc 也是 66.0%）。
- **账单二（带标签整堆走查，探针不入库；探针比真实配置重约 0.1 个百分点——同口径下新 libc 66.1%、基线 libc 66.0%）**：
  - **解析点之后只有 3 笔 brk 扩展**：`prog` 第一份 2.81M + `prog` 第二份 2.81M + `stream` 0.61M。
    `assemble_all` 的外层弛豫循环跑 2 遍，每遍都 `calloc` 一个新 `prog`（上一份先 `free`）；且
    `progcap = idx + CG.NOUT + 64` 是 **2.04 倍超额**（容量 312,867 槽，只写 153,283 槽）。第二份本可落进第一份
    腾出的 3.06M 空洞，但标签哈希表（每轮从空重建，32,768 槽 = 294,930）先取走它前端，剩 2.76M，差 5.3 万 tryte。
    `w`、`off`（各 1.38M）落进了第一份 `prog` 的空洞。
  - **解析点的 8.25M 整块空洞在第一笔大请求前被吃到只剩 2%**：输出行池 2.50M + `CG.OUT` 2.36M + 标签串 0.69M +
    标签哈希 0.59M + 文本缓冲 0.50M + GROW 表 0.48M + `PLABS` 0.29M + 零碎。
  - **标签串泄漏**：弛豫循环每轮给全部标签重新 `strdup`，旧轮的不释放——16,149 个标签 × 6 轮 = 96,894 个串
    （2.66M），只有最后两轮的还有人引用。
  - **终态空闲 14.7M / 7,697 块**。单独隔开两个空闲块的 6,207 个存活块里约 5,500 个是类型名字符串；即便把全部
    ≤ 600 tryte 的存活块当作不存在，AST 区仍被 Arena 块（每块 38,880，约每 1.2M 一个，从不释放）切成十几个
    0.8–1.7M 的洞。
  - **代码生成期新建且未释放的 Node = 94 个（21,150 tryte）**；「让生成期 Node 不占堆」的模拟净收益 **0**
    （最大空洞 242K → 242K）。
- **候选杠杆（都不动 AST 节点生命周期；前两档实测、第三档模拟）**：标签串释放 → **64.8%**；再加 `prog` 精确容量
  （`idx + 64`，既有 exit(3) 溢出检查兜底）+ 外层再迭代复用缓冲 → **61.9%**（只剩 `prog`、`w`、`off` 三笔各
  1.38M 顶高；此刻空闲 16.06M 碎成 8,117 块、最大洞 641K）；再加「汇编完成后先释放 `CG.OUT` 与输出行池，再分配
  `w` / `off` / `stream`」→ **56.4%**（在同一份堆布局上按首次适配逐笔放置，三笔全部落进空洞；未实测）。前两档的
  编译器改动对同一输入的产物与未改编译器逐字节相同（宿主构建的 trirv_cc，667,799 B）。
- **① 收尾时的状态（裁决前）**：端态 66.0% 落在 ADR-46 ④ 的 65.0–66.5% 暂停带，改动停在本地分支
  `m2-3-step0-realloc` 上并报请裁决；裁决与落地见下方 ②。
- **探针写作中被自己抓出的问题（如实记录）**：① 位点标签最初没带时代号，生成期新建的 Node 被算成解析期存活，
  我据此报过「生成期未释放 Node = 0」——错数，实为 94 个；② 走查在 `malloc` 内部触发，在途请求的块恒为「无位点」，
  需另记调用点；③ 堆驱动 `selfhost_heap.py` 在「插桩编译器被编成 guest 产物」失败后仍会去跑上一次留下的
  `stage1_heap.trv` 并照常打印峰值——探针必须先删陈旧产物、再核对 rc 与 PASS 数。

**② 第 0 步②：最终汇编的释放次序（2026-12-06，用户拍板选 1；已落地）**

- **决策**：正式放弃「改造 2（改动 AST `Node` 生命周期）」——模拟净收益为 0（见上）；保留并合入 ① 的原地 `realloc`；
  采纳三档不碰 AST 生命周期的杠杆，在 `m2-3-step0-realloc` 上分两步实测，两份文本都压进 **< 60.0%** 后合并推送。
- **阶段 A（`cc/cc.c`，+35 / −10 行）**：
  - 标签串：定点循环每轮进入下一轮快照前，`free` 上一份 `PLABS` 的名字。此刻上一轮快照没有任何读者——`LABS` 每轮
    完整重建（`add_label` 每次都 `strdup` 新串），`PL_H` / `LBL_H` 只存下标且每轮重建，`ASM.UNDEF_LBLS` 是字符数组副本。
  - `prog`：`progcap` 由 `idx + CG.NOUT + 64` 改为 `idx + 64`；外层再迭代时容量够用就复用并清零，不够才释放后重分配。
    `&sym` 行写前加越界检查（`exit(3)`）——一行最多展开十几个槽，原先只有写后检查，精确容量下拦不住越界写。
  - 顺带更正两处过时注释（`×81 tryte≈10.6M`、`约 10MB` → `Token` 63 tryte、8.26M tryte）。
- **阶段 B（`cc/cc.c`，+27 / −2 行）**：`out_pool` 每开一块就登记进 `CG.OUTPOOL_ALL`（旧块的行仍被 `CG.OUT`
  引用，此前换块后不可达也不可释放）；新增 `cg_out_release()`，`main` 在 `assemble_all` 返回之后、`write_trv2` 分配
  `w` / `off` / `stream` 之前调用，释放全部行池块、记账数组与 `CG.OUT`。非 TRVO 路径此后没有 `CG.OUT` / 行池读者
  （`write_trv2` 只读映像；TRV1 出口只读字符串段与全局数据；TRVO 导出不汇编、走另一分支）。三个新字段零初值，不动 `cx_init()`。
- **实测（仓库自带堆三探针，不带标签；编译器 = trirv_cc）**：

  | 文本 | ① 原地 `realloc` | ② 阶段 A | ② 阶段 A + B |
  |---|---|---|---|
  | 端态：解析完成点 | 26,981,766 | 26,998,956 | 27,047,646（53.8%） |
  | 端态：峰值 | 33,191,631（66.0%） | 31,117,986（61.9%） | **28,423,323（56.5%）** |
  | 越线文本（a 批套同一份改动） | 33,275,574（66.2%） | 31,191,966（62.1%） | **28,485,675（56.7%）** |

  每份都是 16 PASS / 0 FAIL。解析完成点随源码文本微动（三份文本的记号数不同）。峰值只比解析完成点高 1.38M
  （① 之后是 6.2M）；差值与一笔 1.38M 的大缓冲（`prog` / `w` / `off`）相当——是哪一笔没有带标签复核。带探针的预估
  （61.9% / 56.4%）与真实配置的实测（61.9% / 56.5%）一致。在用峰值 53.5% 是 ① 之后量的，② 之后没有重测。
- **产物恒等**：宿主构建的 trirv_cc，基线（`cpp-frontend` @ `6d20af8`）与改编译器对 44 个输入（`cc/cc.c`、
  `tests/corpus/*.c`、`cpp/c/*.c`；基线另拒 3 个）的目标文件逐字节相同；自编译输入 667,799 B、sha256 `f45ce664…`，
  阶段 A、阶段 A + B 各测一遍；clang ASan / UBSan 零报错。实现标准锁 142/142；L3 固定点（stage2 ≡ stage1，电池
  25/25 × 2）两个阶段各一遍 PASS。
- **冷缓存全量**（无任何缓存的 worktree，最终代码文本）：178 套 178 PASS / 0 FAIL / 0 TIMEOUT（715.0 s，`--jobs 4`；严格 oracle 476.4 s、堆探针 264.4 s、L3 334.8 s；在 `cd15977` 上跑）。如实记录：此前有一轮与两次提交钩子并行的全量，严格 oracle 首次尝试超过 600 s 上限（600.02 s），由门禁自带的「TIMEOUT 串行重试一次」通过（合计 883.3 s）——是我并行跑门禁争 CPU 造成的，数字不干净，以单独跑的这一轮为准。
- **状态：已落地**。本条两笔代码提交 `0c629a7`（阶段 A）与 `cd15977`（阶段 B），连同 ① 的 `44fa665` / `8028346`，已并入 `cpp-frontend` 并推送。`cc/cc.c` 10,408 → 10,443 行；不增 `exit(1)`
  （新增 1 处 `exit(3)`）。
- **没有做的**：①②都只动了「最终汇编的大缓冲找不找得到整块」，整文件驻留的内存模型没有变（解析完成点 27.0M =
  53.8%，`cpp/c` 合流前仍要面对）；堆套件的硬线仍是 80%（蓝图 §九-5），没有加 60% 或 65% 的门禁——比 ADR-46 ④ 的
  65% 更严的硬线要用户另定。

### ADR-48 代码质量审计的裁决：事实口径、静默错编处置、校准后的执行顺序与 M3 / M5 补丁（2026-12-06 用户拍板）

- **背景**：2026-12-06 晚对 `cc/cc.c`（`6d20af8`）做了一次只读审计——函数级度量、127 例常用 C 构造探针
  （只编译）、运行期语义探针、对照 TinyCC 与「数据表示 / 内存所有权与生命周期 / 状态隔离边界 / 可量化的资源红线」
  四根支柱。度量：372 个函数，`eval_r` 859 行（复杂度近似 422），10 个函数复杂度 > 100，文件级可变 `static` 9 个，
  函数体内 `exit()` 118 处，没有任何告警种类。覆盖面：127 例里 trirv_cc 收 93、tri-tcc 收 119；只有 tri-tcc 收的
  27 例里，标准构造的真缺口约 15 项。根因四条：类型是字符串、声明符靠字面模式匹配、`parse_expr` 之上没有逗号
  表达式层、预处理器没有内建 `__LINE__` / `__FILE__`。审计同时报出一项现行静默错编与三个结构性盲区（代码生成
  与最终汇编之间没有 IR；整文件驻留的内存模型封顶编译器体积；没有任何退出闸门用外部真实代码度量 C 的完整性）。
- **一、事实口径（全部接受，以 `6d20af8` 源码实测为准）**：
  - 实现标准锁 `std_lock` 142/142 锁的是 **C23 精选工程子集**（ADR-45 v2），不是纯 C99 子集；文件级可变 `static`
    在 S3 从 228 个降到 **9 个**（`CX`、模块实例 `ASM` / `LEX` / `PP` / `SYM` / `CG` / `LINK`、`GBASE`、`SCRATCH`）。
    蓝图基线段原写「文件级可变 `static` 0 个」，已更正。
  - **VLA**：`trirv_cc` 已支持一维 / 二维局部 VLA、运行期 `sizeof` 与 N 维运行期 VMT 形参（P3）；「跳过 VLA」是口误。
  - **分配器白盒** `tests/libc_realloc_wb.py` 是 19 项；纯 Python 参考后端不支持原型声明、编不了
    `libc.c`，第 4 列是 `trirv_cc → PyVM`。
  - **堆红线**：65% 是人工治理线（ADR-46；65.0–66.5% 为暂停带），自动门禁是 80%。
  - **`STD-TRV-LANG-02` 的两项永久偏离**：「完整 C23 支持」此后一律明示——① 整数表示是平衡三进制，不是二进制
    补码；② 浮点是 45-trit 三进制 `TF40`，不是 IEC 60559 / IEEE 754。`trirv_cc` 接入 `TF40` 之前的目标侧浮点
    拦截（`TRV-TEMP-FLOAT-GUARD`）是过渡期限制，不属于永久偏离。
- **二、静默错编**：`struct V (*f)(int) = mk; struct V v = f(2);`——直接调用结果正确；经函数指针（局部变量 / 形参 /
  结构体成员三种形态）返回错值且没有任何诊断（`mk(2)` 应得 9，实得 3）。机制：间接调用的返回类型在调用点不可知，
  按值返回聚合体的隐式返回缓冲区（`sret`）没有建立。这违反 `STD-TRV-LANG-02`「零静默错编」，按「先止血、后根治、
  同步排查 C++ 前端」三步处置：
  1. **止血**（第 0 步② 之后立即做）：`eval_r` 的间接调用路径上，调用目标是函数指针且调用上下文预期聚合体
     （`struct` / `union`）按值返回时，不再静默按标量寄存器取回，立即 `cx_errorf` 诚实报错（暂不支持经函数指针
     按值返回聚合体）；三种形态进负例回归门禁。
  2. **根治**（并入 M2-3a）：递归下降声明符文法上线、函数指针携带完整返回类型与参数签名 `Type*` 之后，在间接
     调用点自动建立隐式返回缓冲区并移除拦截；该用例从负例门禁转为正例门禁。
  3. **同步核查 `cpp/` 前端**：虚函数调用（虚表间接调用）与成员函数指针按值返回类对象 / 结构体，是否同样缺
     隐式返回缓冲区——避免 C++ 侧暗藏同类静默错编。
- **三、执行顺序（校准后）**：① M2-3 第 0 步②——解除堆暂停带（端态与越线文本都 < 60.0%）并合并推送（已落地，
  ADR-47 ②）；② 止血静默错编 + 外部符合性门禁入库——127 例探针整理进 `tests/`，`c-testsuite` 语料纳入仓库，
  消除干净 clone 自动跳过外部符合性测试的盲区；③ M2-3a / M2-3b；④ M3 与 M5 的蓝图补丁随本次入册。
- **四、M2-3a / M2-3b 的硬约束**：
  - **`std_lock` 单调棘轮**：登记 `const char *ty` 声明数（现 72 处）与类型串 `strcmp` 次数的上限（以棘轮落地时的
    实测值为准），按批次只降不升，M2-3b 收口时归零；配套语义回归用例（函数指针返回结构体等）防止绕过。
  - **M2-3a 三件套**：(1) AST 表达式与声明节点挂权威 `Type*`，同时清掉 `array_elem()` 每次调用泄漏字符串、
    `pointee()` 共享 `static` 缓冲区不可重入两处隐患；(2) 用递归下降声明符文法取代字面匹配 `( * 名 )`，一次解决
    `int (*tab[2])(int)`、局部 `int (*d)[2]`、函数类型 `typedef`、`[static 3]` 等声明符缺口，函数指针保留完整
    签名；(3) 带作用域的符号表与常量表达式层（逗号运算符、`case` 常量表达式、`__LINE__` / `__FILE__` / `__func__`、
    `(int[]){…}` 复合字面量尺寸计算）。
  - **M2-3a 退出闸门**：127 例探针里约 15 项真缺口清零。
- **五、M3 / M5 蓝图补丁**：
  - **M3 增加「结构化指令缓冲」**：M3 不能只停在「拆 `eval_r` 且汇编输出逐字节一致」，必须以内存态结构化指令
    缓冲 + 整数编号标签表，取代 2.5M 汇编文本行池、2.36M 指针数组与每轮的字符串标签重解析，从根源消灭汇编
    文本往返与标签串重复分配。
  - **M5 前置「流式编译评估」**：现行整文件驻留模型下，自举源码 619 KB 在解析点在用 18.65M（约 30 tryte / 源码
    字节）；线性外推 `cpp/c`（378 KB）合流后约 1 MB 源码，仅解析点就约 43M（86%），必然撞穿 50.27M 的堆上限。
    「按顶层声明 / 函数流式编译与即时回收（Parse-Lower-Emit-Free）」列为 M3 末期强制技术验证项：必须先把每字节
    源码的峰值驻留压下来，再启动 M5 前端合流。
- **落地结果（2026-12-06 晚；本地提交 `03bb00b` / `9f9a9a6` / `7904207`，未推送——推送须用户另行授权）**：
  - **止血**（`03bb00b`）：`cc/cc.c` 在每条语句解析完时按「目标是聚合体、源是经函数指针的调用」识别并
    `cx_errorf` 报错，覆盖初始化（含数组的聚合体元素初始化表、花括号省略的聚合体成员）、赋值、`return`、做实参、
    成员访问，以及函数指针的局部 / 形参 / 结构体成员 / 全局 / `typedef` 五种形态。顺带修解析器一处登记遗漏：
    `type (*name)(params)` 这条提前返回的声明路径不登记解析期可见性表，解析期按名字查不到这个局部变量——
    浮点拦截用同一个判据，此前对「局部函数指针调用」同样漏判。门禁 `tests/cc_fnptr_agg_ret.py`：
    正例 13 / 负例 18 / 有意保守拒绝 1，对基线 `9541501` 跑红 19 项（18 个静默接受、1 个报错文案不同）。
    止血本身新增 1 处 `const char *ty` 声明（初始化表对位需要类型串）：`std_lock` 棘轮落地时按实测值登记
    基线，现为 73 处。
  - **C++ 前端核查——同一个静默错编确实存在**：虚函数按值返回类对象、经基类指针调用，前端降级成
    `v = (*(struct B_v **)b)->mk(b, 2);`；期望值取 clang++，栈对象应得 9 实得 1、`new` 出来的对象应得 24
    实得 8，没有任何诊断；现有语料里没有这类用例，门禁一直没碰到。止血后这两个程序被诚实拒绝；门禁
    `tests/cpp_vcall_agg_ret.py`（8 项，对基线跑红 2 项）。成员函数指针与普通函数指针在 C++ 子集里
    解析期就拒绝，不涉及。M2-3a 根治之后这段降级代码不用改。
  - **有意保守拒绝**（合法 C，写成显式花括号即可）：花括号省略时聚合体成员位置上的裸函数指针调用——它既
    可能整体初始化该成员，也可能只填第一个标量成员；函数指针的返回类型未知，分不出来。
  - **止血查不到的三处**（如实登记，留给 M2-3a）：① 被调函数没见过原型、定义在后面时的「做实参」语境；
    ② 花括号省略的初始化表里、某个被省略花括号的聚合体成员之后的项；③ 调用结果被丢弃（`f(2);`）——上下文
    不要聚合体，不报错；而被调方仍把第一个实参当返回缓冲区地址写进去（实测 `f((int)&t);` 之后 `t` 被整体
    改写，新旧编译器都接受、都不报）。
  - **127 例构造覆盖面入库**（`9f9a9a6`）：`tests/cc_c_constructs.py` + `tests/corpus/c_constructs.json`，
    基线冻结、只进不退（基线里收的现在拒了 = 回归；新收的必须 `--update` 入册，有回归时拒绝更新）。基线
    （trirv_cc @ `03bb00b`）收 **94 / 127**、tri-tcc 收 119 / 127——比审计口径的 93 多 1：审计探针里
    `implicit_void_ptr_conv` 调了 `malloc`，最终链接缺 libc，测的不是构造本身，改用静态缓冲后是收的。
    **M2-3a 要清零的真缺口是 12 项**（上面「约 15 项」是审计口径的粗数）：逗号运算符 ×2、文件作用域函数地址
    初值、混排声明符里指向数组的指针、函数指针数组、函数类型 `typedef`、`[static 3]`、`[const 3]`、
    `(int[]){…}`、`__LINE__` / `__FILE__`、`__func__`、`case` 常量表达式；`enum E : T` 1 项归 M2-4；按设计
    不做 10、C23 已废除 3、GNU / 编译器扩展 6、片段本身不是合法 C 1。
  - **c-testsuite 入库**（`7904207`）：gitlink 子模块 `third_party/c-testsuite`（上游
    `github.com/c-testsuite/c-testsuite` @ `5c727565`，`.gitmodules` 带上游 URL，与 musl / wasm-testsuite / z3
    同一做法；测试用例的许可见各自 `.otag`，用例文件不进主仓）。`tests/c99_corpus.py` 缺语料改为
    **FAIL** 并提示 `git submodule update --init third_party/c-testsuite`，只有显式 `TRV_SKIP_EXTERNAL=1` 才跳过
    且打印醒目 SKIP（用户选定）。入库机制是用户跳过该问之后按仓库现有惯例定的，推送前可改。实测：语料在
    196 PASS / 24 分类 / 0 unexpected；干净检出（子模块未初始化）上门禁 rc=1 并打印提示，按提示初始化后
    220 例就位。
  - **验证**（编译器 = trirv_cc）：止血前后差分恒等（基线接受的 44 个输入全部仍被接受、目标文件逐字节相同）；
    clang ASan / UBSan 零报错；实现标准锁 142/142；L3 固定点 PASS；自举堆峰值 28,604,790（56.9%；第 0 步②
    之后是 56.5%）；无缓存 worktree（干净检出 + 子模块初始化）单独跑的冷缓存全量 **181 套 181 PASS / 0 FAIL /
    0 TIMEOUT / 0 RETRY**（736.0 s；严格 oracle 506.9 s、堆探针 265.6 s、L3 351.6 s；在 `7904207` 上跑）。

### ADR-49 M2-3a 收官：B0–B5 落地、B6–B8 顺延进 M2-3b（2026-12-07 用户拍板）

- **背景**：ADR-48 给 M2-3a 定了三件套（AST 挂 `Type*`、递归下降声明符文法、带作用域的符号表与常量表达式层）和
  退出闸门（127 例里的 12 项真缺口清零）。2026-12-07 批准的计划拆成 B0–B8 九批 + M2-3b 五批（C1–C5），堆预算是
  落地线 60%、60–65% 暂停带；B2 落完时峰值 59.2%，距线 0.8 个百分点，此后每批都先量堆。
- **裁决（用户，2026-12-07）**：
  1. **在 B5 正式收官 M2-3a**：退出闸门已达成（127 例 94 → 106，`gap_m2_3a` 12 项全部清零）。
  2. **B6（节点挂 `Type*`）、B7（带作用域符号表）、B8（`DataLayout` 分离）顺延，编入 M2-3b 统筹执行**——先删
     字符串类型分发路径腾出记号与堆空间，再挂 `Node.ty`，全程保持堆峰值 ≤ 60.0%。
  3. **死守 ≤ 60.0% 堆红线，不写过渡性补丁**：备选的「只给需要的表达式节点挂侧负载」与计划外的省堆批次都不做。
     依据是 M2-3b 清理 `const char *ty`、字符串类型助手与桥接路径时，源码体积与词法记号数同步回落，对冲 `Node.ty`
     的增量；M3 用结构化指令缓冲取代汇编文本池（约 4.86M tryte）之后余量更宽。
  4. **授权推送**：A 组验证（冷缓存全量、主树堆三探针 / L3 / 棘轮 / C++ Golden 与 strict oracle）与 B 组入册
     （ADR、蓝图）全部通过后，B0–B5 连同收官文档提交一并推送 `origin/cpp-frontend`。
- **落地结果（B0–B5；编译器 = trirv_cc，宿主 gcc 构建）**：
  - **B0 棘轮入锁**（`c1e4ec1`）：`tests/selfhost_std_lock.py` L 节登记四个只降不升的上限——`const char *ty`
    声明、`type_from_string` / `type_to_string` 桥接调用点、字符串类型助手调用点（闭集 21 个函数名）、类型串
    `strcmp` / `strncmp`——表值必须等于实测（回升即 FAIL、下降须同批下调），配能红自证与语义锚。
  - **B1 递归下降声明符文法**（`a6b3305`）：C11 6.7.6，函数指针带完整签名的语义类型（`Type*`），布局类型串不变、
    产物逐字节不变。新门禁 `tests/cc_declarator.py` 114 项（对基线 71 / 43）。127 例 94 → 97。堆 56.9% → 58.4%。
  - **B2 经函数指针按值返回聚合体根治**（`485fec3`）：调用点按被调的函数类型建立返回缓冲区，与直接调用同一套；
    ADR-48 的止血撤除，换成代码生成期的「无签名」护栏；止血查不到的三处（做实参语境、省略花括号后的项、
    结果丢弃）随根治一并关闭。`cc_fnptr_agg_ret.py` 94 项（原正例 13 / 止血负例转正 19 / 残留三处等 5 / 强转 4 /
    无签名负例 6）；`cpp_vcall_agg_ret.py` 现 14 项，原来的两个负例转正例（C++ 前端与降级 C 一行没改）。
    堆 59.2%。
  - **B3 常量表达式层**（`43b3d59`）：逗号表达式、常量表达式里的三目与字面量打头的维度算式、`case` 常量表达式、
    复合字面量空第一维；随同修掉三条原有的静默错码（char 数组花括号串初始化、串初始化数组元素数多一、复合字面量
    在表达式里覆写外层临时）。新门禁 `tests/cc_constexpr_layer.py` 139 项。堆 59.6%。
  - **B4 函数地址作静态初值**（`cbc86ef`）：记指向函数名的重定位，汇编后按标签地址回填；TRVO 线格式不变。
    新门禁 `tests/cc_fn_addr_static.py` 56 项（含跨单元）。堆 59.7%。
  - **B5 预定义名**（`cf7b796`）：`__LINE__` / `__FILE__` / `__func__`。`cc_pp.py` 72 → 89。堆 59.8%。
  - **汇总**：`cc/cc.c` 10,542 → **11,218 行**；`exit(1)` 56 处不增；自举堆峰值 28,604,790（56.9%）→
    **30,074,877（59.8%）**；棘轮 73 / 31 / 205 / 37（B0 登记时是 73 / 32 / 206 / 37，B1 把桥接与字符串类型助手各降 1，此后四批没有回升）；
    实现标准锁 142 → 164 项；
    全量门禁 181 → **184 套**。
- **收官门禁实测（@ `cf7b796`）**：冷缓存全量 **184 套 730.1 s，PASS 184 / FAIL 0**（干净 worktree、无缓存、单独跑）；
  主树堆三探针 base 16,777,216 → 解析完成 28,618,659（56.9%）→ 峰值 **30,074,877（59.8%）**，16 PASS / 0 FAIL；
  L3 固定点 PASS（stage1 电池 25 / 0，stage2 电池 25 / 0，stage2 与 stage1 逐字节一致）；`std_lock` 164 PASS / 0 FAIL，
  棘轮四项实测 73 / 31 / 205 / 37（等于表值）；C++ 侧 Golden 130 条（77 正 + 53 反）20 PASS / 0 FAIL——降级 C SHA256
  77/77 字节恒等、VM 退出码 77/77、反例 53/53，降级 C 未受影响；strict oracle L1–L5 PASS（4 分片，
  0 未分类差异：L1 75 same / 1 target / 1 UB；L2 70 same / 1 UB / 6 skip；L3 73 same / 2 model / 1 fail / 1 UB；
  L4 44 agree / 9 subset；L5 75 same / 1 UB）。
- **B6–B8 顺延的依据（只测不落）**：B5 之后距 60% 落地线（30,159,667）只剩 84,790 tryte，按 B3–B5 的涨幅
  （约 2,000–2,400 tryte / 行）折合约 35 行源码，B7、B8 的净增代码都会越线。B6 端态探针（在 detached worktree 的
  `cf7b796` 副本上做，探针源码 sha256 `60a0dd270e82a261`；改动只有一处——`struct Node` 末尾多一个 `Type *ty` 字段；
  没有写进主树）：
  解析完成点 28,618,659 → 29,271,492，**峰值 30,074,877 → 30,728,349 = 61.1%**（+653,472 tryte、+1.3 个百分点）。
  比计划里的估算（59,122 个节点 × 9 tryte = 532,098）大：自举输入创建的节点数已约 72,600。一个字段就越线，
  B6 按原样不可落。
  供 M2-3b 做预算的两笔账（实测 + 盘点）：源码每净增 1 行，峰值约涨 2,400 tryte（B2→B5 净增 136 行，峰值
  +340,182）；字符串类型助手的 21 个函数体合计约 167 行，`type.c` 里的类型串编解码约 250 行按既定口径留给
  TRVO 与诊断。删路径实际能回收多少，以 M2-3b 每批的端态探针为准。
- **如实登记（B0–B5 留下的口径与遗留）**：
  - 逗号出现在被求值的常量表达式里（`static int a[(1, 8)];`、`case (1, 3):`）不是 ISO C，trirv_cc 按 GNU 折叠
    扩展收（宿主 clang 同）；静态初值里的逗号 trirv_cc 诚实拒绝（宿主收）。
  - 函数地址参与算术（`f + 1`）作静态初值：trirv_cc 拒绝，宿主当扩展收。函数地址只支持 `f` / `&f` / 强转的直接形态。
  - `sizeof(0, 数组名)`：宿主 clang 按退化后的指针算、GCC 按数组算，互不一致，不列入对拍。
  - 块作用域 `static` 数组的运行期维度走 VLA 通道被接受（ISO C 不允许，既有口径）；重复的 `case` 值不查；
    `#undef __LINE__` 不建模；`__func__` 在函数体外 trirv_cc 报错（宿主收成空串），它是字符串字面量节点
    （`&__func__` 按 `char **` 算）；没有 GNU 的 `__FUNCTION__` / `__PRETTY_FUNCTION__`。
  - 仍留给 M2-3b 的三件：AST 节点没有 `Type*`（强转的函数指针类型暂借 `N_CAST` 节点的 `n->cx->fty`）；
    `array_elem()` 每次调用泄漏字符串、`pointee()` 共享 `static` 缓冲区两处隐患未清；棘轮四项没有归零。
  - 蓝图禁用项「自举源码不用函数地址作静态初值」没有放宽。
- **方法上的两条经验（写进后续批次的纪律）**：
  - 堆贴近落地线时每批先在 detached worktree 上做端态探针（实现与新门禁都在副本里写完、L3 与堆探针也在副本里跑），
    ≤ 60% 才把改动逐字节移植回主树（核对 sha256 相同），主树上重跑各项门禁——B4、B5 照此办理。
  - 改了「既有能力」之后要扫一遍别的门禁里以「必须拒绝」形式存在的旧护栏：B3、B4 第一次提交时钩子各被拦一次
    （`cc_case_const.py`、`cc_static_init.py`）。
