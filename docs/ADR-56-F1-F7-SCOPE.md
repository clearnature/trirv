# ADR-56：F1–F7 逐项定义与口径收口（M3.5 解封裁决 D1–D4）

- 状态：已裁决、成文（2026-12-11，用户四项拍板）
- 相关：`ADR-50-M23B-CLOSURE.md` 第 5 条；`ROADMAP-TRIRV-SYS-T1-T9.md` T5/T6 与第 76/79 行；`ADR-43`（纯三进制路线）；`ADR-17`（tri-tcc 冻结白名单）
- 机检：本 ADR 只定义口径与验收判据，机检锁随各批次落地（见文末批次映射）

## 上下文：F1–F7 在库里有三种互相冲突的口径

写定义前做全库检索，发现 F1–F7 没有一份权威的逐项文案，只有三处零散且互不相同的说法：

1. `ROADMAP-TRIRV-SYS-T1-T9.md` T5：「把 F1–F7（清除 `float/trirv_float.h` 中宿主 `double`/`math.h` 回退路径）的测试从单点标量扩展到全域网格矩阵」——把七项整体当作浮点回退清理；且第 79 行明文 **F5 = Python oracle 同步**。
2. `cpp/README.md` 第 19 行：「F1–F7 七 bug + G1–G5 修复」——指 C++ 回审的七个 bug，与浮点无关。
3. 历史记忆 `tmp/routeb/step6/land/mem_dry/MEMORY.md` 第 20 行：列出 **八项**根因（2026-12-03 快照）：`tf_add` >44 gap、`tf_divf` 仍 FPU、`tf_sqrt` 仍 FPU、`_Alignas` 原始对齐字节/布局、`_BitInt` TriRV 目标拒绝、三向差分缺统一 runner、`trirv_native` 仍 TU 级 `tri_binary_int`、ELF ET_REL 仅序列化无 reloc/loader。

这正是「格式相同 ≠ 字段语义相同」的陷阱：三个来源都叫「F1–F7」，指向的工作面却不同。若直接挑一份写进文档，会把已销项写成待办、把冻结面写成解封前置。故先由用户裁决口径，再成文。

## 决策：四项裁决（用户 2026-12-11 拍板）

| 门 | 裁决 | 理由落点 |
|---|---|---|
| D1 | **历史八项归并成七项**（不取「float.h 七点」方案） | 以 2026-12-03 根的八项为准，合并同族两项；F5 与 ROADMAP 明文对齐 |
| D2 | **移植 tri-tcc 成熟 F 编码路径**（不从零新建发射逻辑） | 复用既有实现，受 ADR-17 冻结白名单约束；127 例超范围走双列 |
| D3 | **精确有理数预言机为唯一裁判** | 与 ADR-50「算术内核唯一黄金参考」一致；端到端层与算术内核层同裁判 |
| D4 | **按语义五组逐批解除 17 处拦截** | 词法 4 → 类型声明原型 5 → 语义转换传参 3 → 语句/全局/return 3 → 注释 2，每组独立红自证 |

三列差分始终用 `clang -std=c23`（不得回退 `-std=c11`）。双列豁免（127 例 tri-tcc 拒收形态）按 ADR-17 白名单登记、可复检，不得变成永久 XFAIL 藏身处。

## F1–F7 逐项定义（八→七归并 + 当前态考证）

归并规则：`tf_divf` 与 `tf_sqrt` 同属 FPU 回退，合并为 F2；历史记忆的「三向差分缺统一 runner」与 ROADMAP 明文的「F5 = Python oracle 同步」本属一条验证基础设施，合并为 F5。八项减两项合并，得七项，且 F5 编号与 ROADMAP 明文一致。

每项标注 **当前态**——这是 2026-12-11 按「先验真再销项」的实测，不是 2026-12-03 快照的照抄，也不由字面量推断。经下方「验真订正」后，七项均已销项或非解封工作面，**F1–F7 内没有需要解封批次处理的真缺口**；P2 因此为空。

| 项 | 定义 | 历史根因 | 当前态（2026-12-11 实测） | 解封期验收判据 |
|---|---|---|---|---|
| **F1** | `tf_add` 大指数差（>44）的整数精确对阶 | 旧 double fallback 引入额外舍入误差 | **已销项**：`float/trirv_float.h:307-313` 已是整数精确对阶，注释明写「旧 double fallback 反而可能引入额外舍入误差」 | 机检锁钉住「不得回潮 double 对阶」；网格对拍覆盖 >44 gap |
| **F2** | `tf_divf` / `tf_sqrt` 的 FPU 依赖（两项合并） | 除法与开方是否走 `double` | **已销项（验真订正）**：`tf_divf` 全程整数（`:377-414`）；`tf_sqrt:439-440` 的 `sqrt((double))*pow` 只在 `j<0` 次正规防御支触发，而 `double mant` 是分离表示设计（文件头第 4 行），预言机 `f_sqrt` 同支同构用 `math.sqrt`，现有 fuzz 全正规数不覆盖该支，且不在解封 codegen 路径上 | 不列为解封缺口；若彻底去 double 须 C 与预言机两侧同批改整数 `isqrt` 并补次正规用例——另立独立节点 |
| **F3** | `_Alignas` 保留原始对齐字节与布局语义 | `SymAttr.aligned` 仅存 log2+1、parser 存 2^k、struct 硬编码 9 | **已销项**：`SymAttr.aligned` 原始值字段已落地（`cc/trirv_cc.c:2084`），ADR-55 将 ALND 改堆上翻容（原 256 静默丢对齐已修） | 机检锁钉住原始值保留；`trirv_cc_alnd.py` 保持绿 |
| **F4** | `_BitInt` 的 TriRV 目标语义 | 目标拒绝是否与 C23 支持表冲突 | **已按 ADR-43 收敛**：≤64 标量快路径、>64 诚实拒绝是既定决策，不是 bug（`FEATURE-WIDTH-SUPPORT.md:52`、`ADR-ROUTE-B-CONVERGENCE.md:68`） | 不改语义；仅在对拍中确认「拒绝」为诚实诊断而非静默错编 |
| **F5** | Python 精确有理数预言机同步 + 三向差分统一 runner | 预言机期望值禁 double；三向差分缺统一 runner | **部分销项**：预言机 `float/trirv_float.py` 已 540 行（`f_add/f_mul/f_div/f_sqrt/f_cmp` 全在）；三向差分 `tools/three_way_c.py` 与 `trirv_three_way.py` 已登记门禁。缺的是把全域网格矩阵铺到 F1–F7 | 按 T5 建网格矩阵框架；每函数逐 trit 对拍；预言机输出禁 double（机检） |
| **F6** | `trirv_native` TU 级 `tri_binary_int` | 仍以 TU 级二进制整数为载体 | **冻结面，不在本解封工作面**：实现位于 `tinycc/tccgen.c` / `tcc.h` / `C23-SUPPORT.md`，受 ADR-17 冻结白名单约束 | 解封期不改；若 tri-tcc 列因冻结拒收某形态，走 D3 双列豁免 |
| **F7** | ELF ET_REL 的 reloc/loader | 仅序列化、无 reloc/loader（历史标注「可选互操作」） | **冻结面，非解封前置**：实现位于 `tinycc/tccelf.c` / `tri-link.c`，历史即标可选 | 不列为 M3.5 硬前置；如需互操作另立节点 |

**关键结论**：历史八项归并后，F1/F3/F4 已销项（只需机检锁钉住不回潮），F6/F7 在 tri-tcc 冻结面且非解封前置。比「七项全清」的原估窄得多——不得把已销项重写成待办。

### 验真订正（2026-12-11，用户「先验真再销项、只留真缺口」纪律）

初稿把 F2 的 `tf_sqrt:439-440` 判成「真 FPU 回退、P2 去 FPU」，是只看 `sqrt((double))` 字面量的误判。按用户纪律做实测后订正：

1. **`double mant` 是设计，不是回退**：文件头第 4 行明写「mant 走宿主 FPU（恒在 [1,3)），exp3 走整数 ALU」——分离表示的范式就规定 mant 是 host double、exp3 走整数。把 `tf_ratio`/`tf_dec`/`tf_compose`/`tf_norm`/`TFVal.mant` 当作「待清 double 回退」会与预言机 `trirv_float.py:decompose` 的自身设计冲突。
2. **`tf_sqrt` 的 `j<0` 防御支预言机侧同构用 double**：`trirv_float.py:f_sqrt`（`:450`）在 `j<0` 时同样调 `math.sqrt(float(M)) * 3.0**(ee/2)` 再经 `_norm`（其内部又用 double）。两侧同一条支用同一公式，逐 trit 对拍本就一致——不构成「跨 VM 精度漂移」缺口。
3. **该支现有测试不覆盖**：`tests/trirv_float_arith_fuzz.py:rand_raw` 取 `e∈[1,max_exp)`、`m∈[P_NORM,P_MANT)`，全是正规数，不生成 `E=0` 次正规；`j<0` 只在极端指数差下触发，fuzz 3000 对从未命中。且该支不在 M3.5 解封的 codegen 路径上。
4. **处置**：F2 的这条支**不列为解封待办**，销项为「预言机与实现在次正规防御支上共用 double 的既有设计，非确定性缺口」。若要彻底消除 double（超出 M3.5 范畴），须 C 与 Python **两侧同批改**为整数 `isqrt` 统一路径并补次正规用例——另立独立节点，不混入解封批次。

**纪律沉淀**：判「回退/缺口」必须以「当前代码形态 + 是否影响解封/确定性 + 是否有实测覆盖」三项为准，禁止由字面量或历史快照推断。这正是「格式相同 ≠ 字段语义相同」「变异生效 ≠ 变异命中判据」的同一条。

### P3/P4 验真（同方法论，2026-12-11）

| 任务 | 当前代码态（实测） | 判定 |
|---|---|---|
| P3 全域网格矩阵（T5） | 初验时全库无「网格矩阵」测试实现，只有 ROADMAP/ADR 文档提法；现有 `trirv_float_arith_fuzz.py` 是 3000 对随机正规数（`rand_raw`: `e∈[1,max_exp)`、`m∈[P_NORM,P_MANT)`），非网格矩阵 | **真缺口，已落地**：新增 `tests/trirv_float_grid.py`（39 例五类网格：极小/极大指数差 9+9、边界舍入 6、连续累乘 6、符号翻转 9；add/sub/mul/div/sqrt/cmp 逐 trit 对拍；`--red` 变异真生效自检，精确命中 1 例）。范围按「正规数域 + 边界」定，不含 F2 次正规防御支 |
| P4 浮点三列差分（T6） | 浮点套件只有双 VM 差分（`trirv_float_isa_e2e` 39 项）、精确 fuzz 3000 对、host 精确编码；C23 三列差分（`trirv_c23_features_diff` 63 例、`trirv_stdckdint_diff` 三列各 18020 例、`trirv_three_way`）均不涉及浮点 | **真缺口但当前不可做**：`clang vs trirv_cc vs tri-tcc` 浮点三列需 cc 侧先有 F 后端（批次 2 D2），依赖解封；排序挪到批次 2 之后 |

**「预言机禁用 double」歧义澄清**：ROADMAP T5「预言机输出为精确有理数/整数，禁止用 double 作期望值来源」与 `trirv_float.py:decompose` 的 `mant = M / P_NORM`（host double）不矛盾——前者说的是**期望值输出**（`f_add/f_mul/f_div/f_sqrt/f_cmp` 均返回 raw 整数），后者是**内部计算载体**（分离表示设计，文件注释明写「唯一进 FPU 的量」）。不得据后者把 P3 做成「清 oracle 的 double」。

## 与解封批次的关系

F1–F7 是一条独立于 TF45 解封的**确定性线**（M3.5 第五闸门），而 TF45 解封是把现有浮点内核接进 `trirv_cc` 的编译器端到端层。两者在 T5/T6 汇合：算术内核层以 F1–F7 网格对拍为黄金参考，端到端层以三列差分为裁判（D3）。

批次映射（任务 #26–44）：

- 本 ADR 兑现裁决 D1–D4 与任务 P1（#30）：把定义与口径成文。
- P2（#31）经验真订正为：F2 `tf_sqrt` 次正规防御支销项（非解封缺口、预言机同构、测试不覆盖），不入执行队列；F1/F3/F4 的「不回潮」机检锁随网格批次补，不单开工。
- P3（#32）对应 F5 网格铺开：T5 框架，预言机禁 double。
- P4（#33）对应 D3 三列/双列差分门禁：T6 框架。
- 全域网格真正要覆盖的是「正规数域 + 极端指数差边界」，次正规防御支按上文另立独立节点，不混入解封。

### 批次 2-B1 裁决 A（2026-12-11）：类型归语义层，不往记录字塞类型位

B1 原任务措辞「在 `trirv_cc` 记录字里给 TF45 类型表示」经源码验真为**字段语义错位**，予以收敛：

- `type_src`（`TY_SRC_NONE/ADT/TEMP/NA = 0..3`，`cc/trirv_cc.c:7883`）回答的是「记录的**来源归属**」（源码 ADT / 编译器合成 TEMP / 不适用 NA），不是类型种类。它名字里有 type，但语义是来源——又一次「格式相同 ≠ 语义相同」。
- 真正的能力**已在语义层存在**：`TypeKind` 有 `TY_FLOAT/TY_DOUBLE/TY_LDOUBLE`（`cc/trirv_type.h:31`），`is_float_kind` 认三种、与 `is_int_kind` 互斥（`cc/trirv_type.c:83/72`）。float 与同宽 9-tryte 整数载体在 ADT 层本就可区分。
- F 指令靠 **opcode + funct** 区分档位（`ITAB`: 算术 19、比较 21、访存/转换 20，`:319-335`），不靠记录字字段。
- 若强行往 `type_src` 扩位或塞浮点标记，会撞 std_lock A09（`none=0`）/ REC_SPEC 区间 / B1「不碰五棘轮」约束，属无中生有的架构扰动。

**裁决 A 的落地**：B1 不改 `cc/trirv_cc.c`（源码指纹沿用 `33fbd6a16ead6325`），只新增机检锁 `tests/trirv_cc_float_type_sep.py`（16 项）：钉住上述四条契约（类型互斥 / 记录字无浮点位 / F 靠 opcode / tri-tcc 冻结 ADR-17 + 宿主列 c23），`--red` 六条变异全命中。这样把既有区分能力锁死、把真实缺口干净交给 B2（隐式算术转换）。

### 批次 2-B2 验真（2026-12-11）：转换的「判定层已落地、发射层依赖 F 后端」

按「先验真再销项」核对 B2 任务描述「实现 int↔float 隐式转换、替换 5079/5083 拦截」，实测分两层：

| 层 | 当前代码态（实测） | 判定 |
|---|---|---|
| **类型判定**（提升规则） | `type_usual_arith`（`cc/trirv_type.c:872-895`）已完整实现 C23 usual arithmetic conversions：浮点优先 LDOUBLE>DOUBLE>FLOAT、整数按 `int_rank`；被 `expr_type_calc`（`cc/trirv_cc.c:10105`）调用 | **已落地，非缺口**：任务描述里的「隐式提升规则」不需要重写 |
| **语义拦截** | `float_guard`（`cc/trirv_cc.c:1671`）对浮点运算/比较/转换一律 `cx_errorf` 拒绝；5079/5083 只是 `float_conv`/`float_on` 两个包装 | **拦的是全部浮点语义**（含 B3 算术、B5 访存），不是单独的「转换缺口」；按 D4 随能力分组逐批解，不能提前单解 |
| **转换发射** | `eval_cast`（`cc/trirv_cc.c:11362`）是整型值透传（`:3452` 注释明写）；FCVT 仅在 ITAB 表（`:332`），无 AST→FCVT 发射路径；`:1761` 明写「cc 没有 F 后端，VM 的 F 扩展只有 tri-tcc 在用」 | **真缺口，但依赖 B3/B5**：int→float 走 FCVT.F、float→int 走 FCVT.W 的发射要等 F 后端建好才有落点 |

**结论**：B2 按字面「现在改 5079/5083」会重复实现已有规则，或在无 F 后端时解拦截导致静默错编（比现状更糟）。不按字面开工。真实缺口是「转换发射」，它是 F 后端的一部分，与 B3/B5 同源。**用户裁决（2026-12-11）**：选 A——B2 并入 B3/B5 的 F 后端统一推进，不单独立项。

### 批次 2-B3 验真（2026-12-11）：D2「移植 tri-tcc 路径」的架构鸿沟

用户裁决「先开 B3、在 cc/trirv_cc.c 落地 F 算术指令发射」后做只读核查，实测发现 B3 字面描述（「在 `eval_bin` 加 `emit_rr("FADD")`」）不成立，原因不是编码而是**缺整套值域与搬运基础设施**：

| 事实 | 当前代码态（实测） | 含义 |
|---|---|---|
| **F 编码已齐、不是缺口** | ITAB `FADD/FSUB/FMUL/FDIV` 是 `fmt=0`（`:323`），`asm_line` 的 op==19 分支用 `freg_ck` 校验 fd/fs1/fs2（`:12524-12539`），VM 已实现（`:2181-2184`）；`rec` 字段只存 0..31 编号、`rec_text` 对 fmt0 用 `regname` 渲染（`:8926`）——编号空间在机器码层共用，opcode 决定解释为哪个寄存器堆 | 编码层无需新建；`emit_rr("FADD",…)` 传 freg 编号即可。**D2「移植 tri-tcc 编码路径」在编码层无东西可移植** |
| **tri-tcc F 路径与 cc 不同构** | `tri-gen.c:1656 gen_opf` 走 TCC vtop 栈 + `gv2(RC_FLOAT,RC_FLOAT)` + `freg(gv(RC_FLOAT))` 槽位映射 + `o(TRI_ENC_R(...))`；`gen_cvt_itof/ftoi` 同理 | tri-tcc 的「成熟 F 编码路径」深度绑定 TCC 寄存器类/栈模型，无法直接搬进 trirv_cc 的 `eval()`+文本发射架构 |
| **cc 无代码生成期 freg 设施** | `find_freg/FRTAB`（`:420`）只是汇编文本校验层；CG 结构只有整数 `TPOOL/tacq`（`:7683/9523`），eval 全程返回整数寄存器号 | 缺「表达式求值时把浮点值放进 freg」的分配器与值域标记 |
| **float 值当前是整数栈槽 raw 载体** | `load_mem`（`:10189`）对 TY_FLOAT/DOUBLE/LDOUBLE 一律 `LW` 读整数寄存器；`float_guard` 注释（`:1662`）明写「退化成 9-tryte 整数」；浮点字面量词法层直接拒（`:1778`） | 即便发出 FADD，操作数也是整数寄存器里的 raw 载体，VM 按 freg 解释会取错寄存器 → 静默错值 |
| **端到端还缺两环** | 字面量 TF45 raw 编码（tri-gen 用常量池 LUI+FLW，`:869-886`）未实现；`fsem` 算术拦截（`float_on("arithmetic")`，`:5166`）未解 | 浮点程序现在根本编不过；解拦截必须在搬运/编码闭环就绪后（D4「跟随后端能力就绪度」） |

**结论**：B3 的真实缺口是一整套 F 后端基础设施（freg 分配 + 值搬运 + 字面量编码 + 解拦截），**不是一个 `eval_bin` 分支**。按字面开工 = 静默错编，违反「格式相同 ≠ 字段语义相同」。分步路径：①地基（freg 发射原语 + 机器码自检，证明编码与权威 ISA 逐位一致）→ ②eval 接入（freg 值域 + LW/FLW 搬运）→ ③字面量 TF45 编码 → ④按 D4 解算术拦截 + 对拍。核验期间不改源码、指纹仍 `33fbd6a16ead6325`。

### 批次 2-B3-1 地基落地（2026-12-11，用户拍板四步推进）

用户裁决：**按四步推进 B3，地基笔按「freg 发射原语 + 机器码与 ISA 逐位一致自检 + 红自证 + 账本/门禁」独立验收，不把 eval 接入硬塞进地基笔**——每步原子可回滚、零静默错编风险。本笔落地：

- **`emit_frr`（`cc/trirv_cc.c`）**：freg 专用 R 型发射原语。与 `emit_rr` 的差别是**编号空间与失败纪律**：只接 F 算术族（ITAB `op=19`），fd/fs1/fs2 必须 `0..31`，非法一律 `return -1` 且**不产出记录**；绝不用 `regname()` 回退文本（那会把整数编号当 freg 编出静默错值）。字段打包 `rd=fd / rs1=fs1 / rs2=fs2`，标 `TY_SRC_NA`（编译器合成）。**当前唯一调用方是白盒自检**，不碰 `eval()` / `TPOOL` / `fsem` 拦截——调用面封闭由机检锁钉死。
- **`fcode_selftest`（`TRV_FCODE_SELFTEST=1`，main 早期返回、只报不写产物）**：6 组 FADD/FSUB/FMUL/FDIV 边界寄存器号（含 f0/f31/中间值）经 `emit_frr → rec_encode` 编码，与 `isa/trirv_isa.py:encode` 离线逐位生成的固化期望值比对；另 5 组越界 + 1 组非 F opcode（ADD）必须被拒且不产记录。实测 `FCODE_SELFTEST 18/18`。
- **`tests/trirv_cc_freg_emit.py`（21 项）**：源码文本锁 + 白盒探针 + `isa.encode` **独立复算**固化期望值（防期望表自身写错）+ 既有 `FREG_SELFTEST 40/40` 不回归；`--red` 四种变异（字段换位 / 越界上界放宽 / opcode 白名单放进 ADD / 期望值改错 1）全部真生效且探针必红。
- **源码指纹变更**：`33fbd6a16ead6325` → `46fe0ed47720c2ac`（14,457 → 14,529 行）。这是解封线第一笔真正改 `cc/trirv_cc.c` 的源码笔；账本条目自带新指纹 + `heap_peak_tryte` + `ratchet`。

下一步 B3-2（eval 值域 + LW↔FLW 搬运）才让 `emit_frr` 进入生产调用面；在此之前本原语零端到端影响。

### 批次 2-B3-2 落地（2026-12-11）：F 访存搬运原语 + 混合编号空间自检

开工前只读验真，确认 B3-2 的字面描述（「eval 里做 LW↔FLW 值域切换」）不能整段照做，拆出两处真缺口并只销这两处：

| 缺口 | 实测 | B3-2 落点 |
|---|---|---|
| F 访存没有专用发射原语 | `emit_ldst` 的快路径条件是 `rec_is_load/rec_is_store`，两名单**都没有** FLW/FSW；`emit_ldst("FLW",fd,…)` 走 `rec_from_line` → `find_reg("f0")` 失败 → 静默错编（对照 B3-1 的同类陷阱） | 新增 `emit_flw`/`emit_fsw`：混合编号空间——`rd`/`rs2` 收 freg 编号、`rs1` 收整数地址寄存器编号，分别 0..31；立即数越界 / 非法编号 `return -1` 且不产记录；无 `regname()` 文本回退；接受 op 名（FLW/FLW.S/FSW/FSW.S 四档），`fmt` + `op=20` 即精确白名单 |
| FSW 在 rec_encode 落错分支 | `rec_encode` 的 `fmt==2` 分支只对 `rec_is_store` 名单用 S 型访存编码；FSW 不在名单 → 落到 branch 路径，`rs2/rs1` 串反且立即数当分支偏移丢成 0 | 在 `fmt==2` 分支加 `op=20` 特判，按 `encS(op,imm,b0,b1,fu)` 编码（`rec_bpack(fs,base)` → b0=fs(rs2)、b1=base(rs1)）。FLW 走 `fmt==1` 通用 I 型路径本就正确，不动 |

**边界纪律（不越界到 B3-3/B3-4）**：`load_mem/store_mem` 的类型分派**不改**——`float_guard` 放行「同类型 9-tryte 载体搬运」，guest libc 的 ecvt/fcvt/gcvt 以 `double` 形参 = TF45 raw 整数载体原生编译，一刀切切到 freg 会打破该豁免面，属静默回归。`emit_flw/emit_fsw` 当前调用面封闭，只在白盒自检；把值域切换接进 `eval`/`load_mem` 并让 `emit_frr` 进入生产调用面，是 B3-3（字面量 TF45 编码 + eval 算术发射）的事。本批是第二块地基，零端到端影响。

- **`fmem_selftest`（`TRV_FMEM_SELFTEST=1`，main 早期返回、只报不写产物）**：8 组 FLW/FLW.S/FSW/FSW.S 边界寄存器号（f0/f31/中间值 × 立即数 0/100/−40）经 `emit_flw/emit_fsw → rec_encode` 与 `isa/trirv_isa.py:encode` 离线逐位对拍；另 5 组越界（freg 与 base 各越上下界）必须被拒且不产记录。实测 `FMEM_SELFTEST 26/26`。
- **`tests/trirv_cc_fmem_move.py`**：源码文本锁 + `isa.encode` 独立复算固化期望值（防期望表自身写错）+ 三探针不回归（FMEM 26/26 / FCODE 18/18 / FREG 40/40）+ 调用面封闭断言（不进 eval/load_mem/store_mem）；`--red` 五种变异——字段打包换位、越界上界放宽、**FSW 编码分支删除（核心缺陷回退）**、档位硬编码退化（FLW.S→FLW）、期望值改错 1——全部真生效且探针必红（34/0 → --red 44/0）。ASan/UBSan 编译下三探针零报错。
- **源码指纹变更**：`46fe0ed47720c2ac` → `85da46faeb29ac6e`（14,529 → 14,621 行）。

下一步 B3-3（浮点字面量 TF45 编码 + `eval_bin` 算术发射）才把值域切换接进生产调用面，并与 tri-tcc/VM 列对拍。

### 批次 2-B3-3 第一原子笔（2026-12-11）：浮点字面量 TF45 编码地基

按「先验真再销项」核对 B3-3 字面描述（浮点字面量 TF45 编码 + `eval_bin` 算术发射），实测拆为两块——算术发射需解 `fsem` 拦截（`:5170`）+ 建 freg 分配器 + 值域切换 + FLW/FSW 搬运闭环才能端到端对拍，否则操作数还是整数 raw 载体 → 静默错编（沿用 :113/:135 的判定）。本笔只落地可原子验收的第一块：编码地基；第二块（eval 值域 + 算术发射）为 B3-3b。

| 真缺口 | 实测 | 本笔落点 |
|---|---|---|
| 输入是 binary64 位模式而非十进制文本 | 原型实测：十进制精确值 1/10 编码 `0x…2A1`，binary64 桥（strtod→`0x3FB999999999999A`→编码）得 `0x…2A2`，差 1 ulp。**U1-2 口径修正（回归 ADR-56 D3）**：权威 = **精确有理数**（Fraction 正确舍入）= `0x…2A1`；binary64 路径是 tri-tcc 冻结口径下的**表示层差异**（ADR-17 双列豁免），不是权威 | `trv_tf45_enc_bits(uint64_t u)` 是 binary64→TF45 编码地基（保留供既有自检）；**U1-1 字面量生产路径不走它**，改走 `strtod_tri.c` 同构纯整数三进制走位直接产 raw（详见 U1-1 段） |
| 自举硬约束：源码不得含浮点运算 | trirv_cc.c 会被 trirv_cc 自身编译（std_lock 205/0）；源码一旦出现浮点字面量/算术即触发 `float_guard`，自举即红 | 全程整数：移植 tri-gen 的 32-bit limb bignum（`TriBn`，~100 行），无 `double/frexp/log/pow`；与 `tri_tf45_bin64_exact` 同构 |
| 精确舍入需要大整数 | `__uint128` 装不下 `2^86×3^54`（1e-10 原型触发哨兵）；半上舍入必须用余数长除 | `trv_bn_div_round` 长除 + 半上（`rem×2>=D → q++`）；log3 粗估 + `trv_bin64_cmp_pow3` 精确修正；NaN/±Inf/±0/上下溢全分类 |

- **边界纪律**：调用面封闭——`trv_tf45_enc_bits` 只被 `tf45_selftest` 调用；**不动**词法层 `float_guard`（解拦截属 D4/U1），**不进** `eval_bin`（算术发射属 B3-3b）。零端到端影响。
- **`tf45_selftest`（`TRV_TF45ENC_SELFTEST=1`，main 早期返回）**：22 例 binary64 位模式（±0/±1/1.5/2.5/0.5/0.1/π/e/10/100/1e5/1e−5/123.456/7/9/27/0.75/1e10/1e−10）经编码与 `float/trirv_float.py:TF45.encode` 离线逐位对拍，期望值固化高低 64 位。实测 `TF45ENC_SELFTEST 22/22`；FREG 40/40 / FCODE 18/18 / FMEM 26/26 不回归；ASan/UBSan 零报错。
- **`tests/trirv_cc_tf45_enc.py`**：源码文本锁（位模式输入/无浮点算术/bignum 原语/调用面封闭）+ Python oracle 独立复算固化期望值（防期望表自身写错）+ 四探针不回归 + `--red` 四变异——半上舍入破坏（退化成截断）、阶码偏置改 bias−1、bignum mul3n 少乘一次、固化期望值改错 1——全部真生效且探针必红（48/0 → --red 56/0）。注：归一化进位 `M>=PM` 分支对 binary64 输入不可达（binary64 53 bit 精度略低于 TF45 34 trit≈54 bit，舍入恒落 `[3^33,3^34)`），保留与 tri-gen 同构、防御未来输入，但不作红自证变异（变异生效≠命中判据）。注册进 `run_all_tests.py`。
- **自举双锁纪律（实测踩坑）**：首版 TriBn 直接移植 tri-gen 的 `<< >> | &`，std_lock 的 E 位运算锁当场 204/1 FAIL——三值 guest 上 `<< >>` 是 ×3^k/÷3^k、`& | ^` 逐 trit，宿主全绿、自举静默全错。改为乘除/加法模拟（`trv_pow2u`/`trv_pow2w` 乘法构造 2^n，`w<<bits` → `w×2^bits mod 2^32`，`w>>(32-bits)` → `w/2^(32-bits)`，`q|=1<<i` → `q+=2^i`，位拆解 `u>>63` → `u/2^63`）后位运算锁零命中。本段虽只在 host 自检调用，但锁按词法全扫源码闭包，无豁免。
- **源码指纹变更**：`85da46faeb29ac6e` → `1b116de50525c14a`（14,621 → 14,796 行）。

### 批次 2-B3-3b 落地（2026-12-12）：freg 值域设施地基（调用面封闭）

按「先验真再销项」核对 B3-3b 字面描述（值域切换接 `eval` + `eval_bin` 算术发射 + FCVT 对拍），实测三部分中只有第三部分的基础设施可原子验收，故收敛边界：

| 字面描述的部分 | 验真结论 | 归属 |
|---|---|---|
| 词法层字面量接入（文本经 strtod → `trv_tf45_enc_bits`） | 词法层两处 `float_guard` 拦截（`:1780/:1861`）是 D4 五组的第一组「词法 4」，解开才有生产判据 | B3-4/D4-U1，不越界到本笔 |
| `eval`/`load_mem` 值域切换（LW↔FLW） | 一刀切切 freg 会打破 `float_guard` 放行的同类型 9-tryte 载体豁免面（ecvt/fcvt/gcvt 的 double 形参，`:135` 已判） | 与解拦截同批（U1/U2）才有一致判据 |
| freg 分配 + 值搬运 + FCVT 发射设施 | 真缺口（`:113`）且可建在封闭调用面里、可逐位自检 | **本笔 B3-3b** |

本笔落地的设施：
- **混合编号空间**：整数寄存器物理号 `0..31`（REGTAB/TPOOL 零改动）；freg 虚拟号 `64..95 = 64 + 物理 freg 0..31`。两类同是 `int` 但不同号——整数 5 与 f5 分别是 5 与 69，混入即被 `trv_fidx` 区间判据拒绝。物理号只在发射包装内部换算，绝不出值域层。这条把「格式相同 ≠ 字段语义相同」从纪律落成机器判据。
- **8 槽 freg 分配器**：`facq/frel/fin_fp`（`TRV_FVAL_CAP=8`，与 tri-gen 浮点槽位同口径），满池 `return -1` 不产记录、释放后可复用。
- **三类值域严格发射包装**：`emit_farith_v`（算术）/`emit_flw_v`/`emit_fsw_v`（搬运）/`emit_fcvt_v`（转换）。FCVT 本身混合编号：`FCVT.W/.W.T` 的 rd 是整数、rs1 是 freg；`FCVT.F` 反之；方向由 ITAB funct（5/8=f2i、7=i2f）判定，逆方向即拒。底层复用 B3-1/B3-2 的 `emit_frr/emit_flw/emit_fsw`，但包装只接 fval 虚拟号。
- **`fval_selftest`（`TRV_FVAL_SELFTEST=1`，main 早期返回）**：43 项——编号判定边界 6、算术 4×2、搬运 4×2、FCVT 3×2、整数号混入/越界/非 F opcode 11 项全拒且不产记录、分配器 8 槽边界与释放复用 5 项。11 组机器码期望值由 `isa/trirv_isa.py:encode` 离线独立复算，不照抄 C 表。实测 43/43；TF45ENC 22/22 / FMEM 26/26 / FCODE 18/18 / FREG 40/40 不回归；ASan/UBSan 零报错。
- **`tests/trirv_cc_fval_domain.py`**：源码文本锁（混合编号判据/8 槽池/三类包装/调用面封闭不进 eval/eval_bin/lex/fsem/load_mem）+ ISA oracle 独立复算 11 组期望值 + 五探针不回归 + `--red` 五变异——虚拟号基数 64→65、满池拒否删除、算术整数号混入（fidx 换算退化为裸透传，避免被底层 `emit_frr` 的 `fd<0` 二次拦截而「变异生效≠命中判据」）、FCVT 方向判定反转、固化期望值改错 1——全部真生效且探针必红（50/0 → --red 60/0）。注册进 `run_all_tests.py`。

**边界纪律**：调用面封闭——`facq/emit_*_v` 只被 `fval_selftest` 调用；不动 `load_mem/store_mem` 类型分派（保 float_guard 载体豁免面）；不解 `fsem` 算术拦截、不接 `eval_bin`（属 B3-4/D4，须与端到端对拍同批）。零端到端影响。

**源码指纹变更**：`1b116de50525c14a` → `425de17b4a5cdd29`（14,796 → 14,932 行）。

### B3-4 / D4-U1-0：浮点常量折叠切断防御笔（2026-12-12，账本 102）

B3-4 按「从死到活」拆六笔串行（U1-0 → U1-1 → U1-2 → U2 → U3 → U4），U1-0 是第一笔防御笔：此时浮点字面量仍被词法层 `float_guard` 拦着，没有任何浮点 N_NUM 能到达 `eval_bin`，故本笔锁是**源码文本锁 + 变异命中判据**，不冒充端到端行为锁。

- **真缺口**：`eval_bin` 的常量乘法强度削减（`cc/trirv_cc.c:10794`，加法链展开避开 70ns 硬件乘法）位于 `expr_type_adt` 类型计算之前。`nm->numw` 是 45-trit **位模式**，浮点常量若被当整数常量展开成加法链，等于把 TF45 raw 当整数做加法——静默错编（同「格式相同 ≠ 字段语义相同」）。
- **实现**：强度削减的内层条件前加 `!type_is_float_t(expr_type_adt(nm)) && !type_is_float_t(expr_type_adt(vr))`，浮点操作数一律落到下方通用数值路径（U2 才在该路径接 `emit_farith_v` 做真正的 F 算术发射）。判据走唯一类型视图 `expr_type_adt`，位于 `mul_chain_cost` 之前。整数路径（`num_fits_ll`/`mul_const_into`）逐字节不变。
- **`tests/trirv_cc_float_literal.py`**：源码文本锁（eval_bin 体、双判据存在、判据先于强度削减、走 expr_type_adt、整数路径保留、U1-0 边界未接 emit_farith_v）+ 整数行为探针（`3*7=21` 走加法链仍正确）+ 五白盒自检不回归 + `--red` 四变异（删整个双判据、删 vr 单判据、判据恒真 `!1`、删整数加法链路径）全部真生效且**命中对应断言**（刻意不用「变异体编译失败亦为红」的偷懒路径）。绿 13/0、`--red` 21/0。注册进 `run_all_tests.py`。
- **源码指纹**：`425de17b4a5cdd29` → `e8233532fb11dfe3`（14,932 → 14,935 行）。

下一步 U1-1（绿色闭环笔）：解封词法两处 `float_guard`，字面量带浮点标记 + TF45 raw 入 AST，补 `expr_type_calc`/`fsem` 的 N_NUM 浮点分支（**权威路径为三进制原生走位，见下段**；早期"host/guest strtod 双轨 + binary64 位模式"口径已被用户判定为架构错误并撤销）。

### B3-4 / D4-U1-1：三进制原生浮点字面量解析与词法解封（2026-12-12，账本 103）

- **架构纠错**：初版把字面量做成「十进制文本 → binary64 位模式 → `trv_tf45_enc_bits` → TF45 raw」并用 `struct.pack('<d')` 当裁判。用户判定：binary64 是二进制执行层的 IEEE 表示，**三进制原生架构不存在该层**，违反 ADR-56 D3「精确有理数预言机为唯一裁判」。半成品全数回滚，改走方案 2。
- **权威路径**：字面量文本 → `libc-musl/musl_tri/strtod_tri.c` 同构的纯整数三进制走位（字符累加 → base-10^N → ×3 归一化 → 3^34 尾数 → 半升：2r ≥ den）→ **直接产出 TF45 raw**。全程整数，无 binary64、无浮点类型关键字（ADR-50 零浮点锁），两列同构、双轨分歧从根消解。**十进制只是 C 源码输入文本的记数法（输入兼容层），不落任何数值中间表示进编译器内部**。
  【2026-12-13 订正两处：① 原文这里写「ties-to-even/sticky」是错的，规则一直是 `float/trirv_float.py` 的半升（当时两份实现的注释也都写着 2r ≥ den）；② 「同构的两份实现」这一形态已被 B4.5-0′ 推翻——两份转写同错而门禁全绿，现为编译器与 libc `#include` 同一份内核 `cc/trirv_declit.c`，见 B4.5-0′ 段与不变量 I-18。】
- **裁判**：`Fraction` 精确有理数 oracle（与 `tests/trirv_float_libc_e2e.py:oracle_strtod` 同构），**严禁** `struct.pack('<d')` / IEEE 754 概念进前端。
- **真缺口修复**：解封词法两处后，`int x = 1.5`（整浮转换属 U3）一度静默错编（VM exit=57/59）。根因：`LEX.FLOAT_SEEN` 原只在 `parse_type` 见浮点**类型名**时置位，字面量未置位导致 `fsem` 整条语义检查（`:5314`/`:7026` 守卫）被跳过。两处解封点补 `LEX.FLOAT_SEEN=1` 后恢复：`int x = 1.5` 报 conversion、`1.5 + 2` 报 arithmetic，`double x = 1.5`/同类型搬运仍编过（U1-1 边界内）。
- **三缺口落点**：词法两处 `float_guard` 解封（十进制 → `TK_NUM` + 浮点标记 `"F"` + TF45 raw 入 `numw`；hex `0x1p3` 暂拒留 U3）；`expr_type_calc` N_NUM 识别浮点标记返回 `TY_DOUBLE`；`fsem` N_NUM 返回浮点性。**不接** `eval_bin` 算术、不解 `fsem` 算术拦截（U2）、不解转换拦截（U3）。
- **契约演进（非改数字过锁）**：`float_guard` NEG_LIT 10 项 needle 从 literal 迁到 conversion（hex 仍词法拒）、D1 断言改 hex 仍拒 + 十进制泄漏印证迁移、D4 sites 6→5；`c11_c23` `14_c23_keywords.c` 因 `auto x = 1.5` 解封由 xfail 转 positive（XFAIL 归零）；`multi_error` 三处浮点字面量错误载体改宽串前缀 L/u/U 与 parse_primary（保留词法多错误/首条/err_cap 意图）。
- **锁**：`tests/trirv_cc_float_parse.py` 绿 14/0、`--red` 六变异全命中判据；C 侧 `tfparse_selftest` 16 组 Fraction oracle 逐位一致；端到端 15 组字面量 VM 对拍（TF45 raw 9 tryte 逐位）。修复后原三套契约红全转绿：float_guard 136/136、c11_c23 40/0、multi_error 38/0；std_lock 205/0。
- **源码指纹**：`e8233532fb11dfe3` → `26c3b8c33968451c`（14,935 → 15,081 行）。

### B3-4 / D4-U1-2：三列逐位对拍与 XFAIL/XPASS 归零（2026-12-12，账本 104）

- **三列分工**：trirv_cc 走三进制原生走位（U1-1，字面量 raw 落整数栈槽）；tri-tcc 走 ADR-17 冻结口径（host `strtod`→binary64→`tri_tf45_raw`，真实 F 后端）；VM 列实跑两列产物逐 tryte 比对。
- **实测边界**（`tests/trirv_cc_float_threeway.py`，Fraction 精确有理数独立裁判，禁 `struct.pack('<d')`）：
  - **一致组**（二进制精确值 `1.5/.5/2.5/.75/1.0` + π）：三列 raw 逐位严格一致（6/6）。实测 π 的 binary64 舍入与精确有理数舍入在 TF45 34-trit 尾数下同值，1 ulp 差被精度吸收。
  - **差异组**（十进制非精确值 `0.1/1e-5`）：trirv_cc = Fraction oracle（`0.1` 最低 tryte 170），tri-tcc = Fraction**+1**（最低 tryte 171，即 `0x…2A1`→`0x…2A2`），差恰 +1（2/2）。按 **ADR-17 双列豁免**显式登记为「表示层差异」，**不藏成 XFAIL**；锁硬断言差异恒为 +1，任一列漂移即红。
- **归零复核**：`c11_c23/expectations.json` 无 `trirv_cc` xfail 残留（U1-1 已将 `14_c23_keywords.c` 转正）；`float_guard` 无 expectedFailure 装饰。全量 fast XFAIL/XPASS 均 0。
- **口径修正（回归既有裁决，非改数字过锁）**：上表（:149）原写「权威=strtod→binary64 位模式」，按 D3「精确有理数唯一裁判」改为「权威=精确有理数 `0x…2A1`，binary64 路径是 tri-tcc 表示层差异」。`trv_tf45_enc_bits` 地基保留但明确不进字面量生产路径。
- **锁**：`tests/trirv_cc_float_threeway.py` 绿 17/0、`--red` 11/0（五变异真生效且命中判据 + 基线非恒红断言）。注册进 `run_all_tests.py`。

### B3-4 / D4-U2：同类型浮点四则接 F 后端生产面（2026-12-12，账本 105）

- **权威口径**：`eval_bin` 左右操作数都 `type_is_float_t`、op ∈ `+ - * /`、且表达式不含复数分量子树时，必须走 `facq()` → `FLW` → `emit_farith_v(FADD/FSUB/FMUL/FDIV)` → `FSW` → `LW` 闭环，结果落 `TPOOL[d0]`；freg 虚拟号 64..95 在 `in_tpool` 入口显式排除，绝不进整数 TPOOL。比较 / 真值 / 整浮转换仍属 U3/U4，复数分量属既有整数载荷 ABI，均不接 F 算术。
- **帧布局**：`gen_func` 先 `farith_slot_walk` 遍历 AST（与 `sret_slot_walk` 同构切换 `CUR_SCOPE`），只有含同类型浮点四则的函数预留 `TRV_FVAL_CAP`×9 tryte 搬运槽；整数函数帧逐字节不变。
- **裁判纠错（有实证非改数字过锁）**：期望必须是 **TF45 raw 精确算术**（解码 raw → 精确有理数运算 → 重编码），不是「精确十进制结果再编码」。1.5=3/2 在三进制无限，字面量已舍入，二者差 ±1 ulp；独立纯整数复算与 VM 实测 4/4 一致，原错裁判 3/4 差 1。这与 U1-2 的 ADR-17 表示层差异同类。
- **真回归修复**：复数 `__real__`/`__imag__` 分量以整数载荷存储（既有 ABI），按类型误收 F 算术致复数正例 exit 0；`expr_has_cx_part` 整棵子树排除后恢复（complex 10/0、type_matrix 57/0）。
- **契约演进（非过锁改数字）**：F 地基四锁「调用面封闭」升为「只解封到值域包装、裸原语仍禁」；`float_guard` 同类型四则负例转出、D1 载体换为仍拦的比较式；`fval_domain.func_body` 跳过前向声明（同 `fn_block` 坑）。
- **锁**：`tests/trirv_cc_float_arith.py` 绿 13/0、`--red` 13/0。另 `docs/ADR-57-DEFENSIVE-CODING-RAILS.md` + `tests/trirv_safety_rails.py`（MISRA/CERT/JPL 规则物理化）绿 4/0、`--red` 7/0。

### B3-4 / D4-U3：混合类型与 FCVT 整浮转换（2026-12-12，账本 106）

- **权威口径**：整浮转换经 `emit_fcvt_raw` 包装层按 ITAB funct 严格判向——f2i = `FCVT.W.T`（funct 8，向零截断 = C cast，**不是** funct 5 `llround`），i2f = `FCVT.F`（funct 7，整数位精确）；结果落整数寄存器（浮点值 = TF45 raw），维持 TPOOL 不变量。放行面：`N_CAST` 全宽整数↔浮点强转、标量初始化、聚合/数组初始化、复合字面量、一侧 float 一侧 int 的四则混合。窄化整数目标（char/_Bool/__tbool/__tint2/_BitInt）、指针↔浮点、比较、真值、一元负、复合赋值、实参、返回、函数指针实参仍拒属 U4。
- **三条初始化路径**：声明初始化走 N_INITLIST/N_NUM/通用三条快路径，逐一接入 FCVT 才闭合——只改一条会让 `int a=1.0`（N_NUM，VM exit 119）或 `double d=i`（通用，exit 0）静默错编。
- **真回归修复（收缩令终稿）**：`__real__ z` 分量经 `is_cx_member_node` 纯结构判据排除；复数载体（`double _Complex z={2,3}`、`struct S{double _Complex z;}` 的 `{4,5}` 载荷）在展开入口经 `type_has_complex()` 一次性识别，整体跳过 U3 的 i2f/f2i、回退到 U2 的整数载荷搬运——不在叶子上按 `st.adt` 逐个判（展开后叶子已是标量 double、看不到复数来源）。判据只查目标本身+直接成员一层，不递归嵌套：匿名 struct 40 层嵌套的 `anon_adt` 形成类型环，递归版曾让 init_matrix mx455 编译卡死（基线 0.47s → 递归版 300s+），一层版恢复 0.47s；深层复数载体留后续笔。复数 10/0、type_matrix 57/0 不回归。
- **契约演进（非过锁改数字）**：`float_guard` 十进制字面量 + 纯转换/混合负例转 PASS（102/102），十进制字面量正例 VM 实测值（1.5→1、.5→0、1e5→160…）入 U3 锁；D1 失效载体 `(double)1/2*10`（U3 后变异体也算对）换成仍静默错编的 `a % 3`。
- **锁**：`tests/trirv_cc_float_convert.py` 绿 34/0、`--red` 4/0；复用 U2 的 TF45 raw helper（D3 精确有理数口径）。

### B3-4 / D4-U4-a：窄化整浮转换（2026-12-12，账本 107）

- **权威口径**：窄化整数目标（char/_Bool/__tbool/__tint2/_BitInt）的「转换+窄化」组合放行——源浮点先在 `eval_narrow_src` helper 经 `emit_fcvt_raw(v,0,d0)`（FCVT.W.T 向零截断）转成全宽整数，再交回 eval_cast 五支原有窄化运算（char/tbool `REM 243`、bool `SLTU` 归一、bitint `bitint_canon` 位宽还原、tint2 `REMU 3^20 + sx20`）；窄化整数源→浮点走 i2f。复数分量（`__real__/__imag__` 整数载荷）在 helper 内经 `expr_has_cx_part` + `is_narrow_int_type` 排除，不误当 TF45 raw。
- **开工前置**：`docs/U4-PREFLIGHT.md` §1 画出五支返回时机图（全部在 U3 FCVT 判据 10884 前 return，是 U3 收缩令主动保底不是遗漏）；§2 给出 type_has_complex 环检测方案（U4-b 用）。
- **契约演进（非过锁改数字）**：`float_guard` 的 `(char)a`/`(_Bool)a` 两条 XPASS 转出负例表（100/100），端到端对拍进 U3 锁 U4A_CASES；`float_conv_ok` 删窄化无条件拒绝，改由 helper 内形态判据承载。`farith_slot_walk` 补 N_DECL 声明初值浮点差异判据（`__tbool b=a` 变量初值不再漏分搬运槽）。
- **锁**：`tests/trirv_cc_float_convert.py` U4A 组 18 例绿（总 60/0、`--red` 6/6）；`tests/trirv_cc_float_narrow_threeway.py` 三列对拍 20 例 + 3 结构/豁免断言绿（23/0、`--red` 2/2），_BitInt 两条按 ADR-17 登记 tri-tcc `__bin_from_native` 缺失豁免，不藏 XFAIL。

### B3-4 / D4-U4-b：复数载体 ABI 对齐 + type_has_complex 环检测（2026-12-12，账本 108）

- **权威口径**：复数载体（re/im 整数载荷）在嵌套 struct / 匿名 struct 内也被 `type_has_complex` 识别，整体跳过 U3 FCVT、回退 U2 整数载荷搬运——`__real__/__imag__` 分量退出码 = re+im+整数。一层查（U3）漏报嵌套复数导致叶子 double 走 FCVT 又无 raw-move 槽 → `internal: F conversion without raw-move slot`（rc=2）；递归查扩到嵌套后闭合。
- **A+B 环检测（docs/U4-PREFLIGHT.md §2）**：visited 指针集判环（intern 驻留、指针即身份，命中只停该分支兄弟继续）+ 深度上限兜底 + 栈上 `seen[32]` 不进堆峰值；复数命中优先于环判（先验真）。
- **开工实证订正（§2.5）**：depth 原拟 32 实测让 mx455（40 层同构匿名 struct）编译 **167s**——每层 `anon_adt[g-1]=an->adt` 是新分配 Type 指针，指针判环判不住同构环、分支指数展开（16→0.5s / 20→1.0s / 24→1.6s / 32→167s）。改为 **depth=16**（覆盖 ≤4 层嵌套复数留 4× 余量，mx455 回 0.5s）。将来 >16 层须换结构指纹判环，不再简单调数字。
- **性能锁去假绿**：mx455 锁从"只看 returncode（180s 内编过即绿）"改为真计时 `<5s`（12s subprocess timeout 兜底）；删 depth 上限 → TIMEOUT>12s 真红、恢复 → 0.008s 真绿。
- **锁**：`tests/trirv_cc_complex_nested.py` 21 形态 trirv_cc+VM 两列对拍 + 7 结构判据 + 豁免实证 + mx455 性能锁 = 31/0（`--red` 4/4）；tri-tcc `_Complex is not yet supported` 按 ADR-17 登记豁免不藏 XFAIL。M4-pending DEEP-CX-ABI 销项。

### B4 / B4-0：赋值语句整浮转换两个真 bug（2026-12-12，账本 109）

- **裁决前提订正**（`docs/B4-FCMP-PREFLIGHT.md` §0.2b）：用户裁决书列「标量 f2i 负数 → 208」为真 bug，开工验真推翻——VM `tf_to_i128_trunc` 符号位显式取反正确，声明初始化 `gen_init_at` 早已接 FCVT（`1.0-4.9` → -3 实测正确）；208 是关全部 guard 后一元负裸发射整数 SUB 的静默错编污染（B4-c 范围）。B4 升格独立批次，B4-0 优先于 U4-a' 窄化。
- **bug A（诊断层）**：`fsem` N_ASSIGN 转换判据目标节点 `f?n->l:n->r` 用左（目标）选反，f=0 时 from/to 都选中浮点 n->r → `i=a` 误报 `double -> double`。修为 `f?n->r:n->l`（与 N_IF 互补写法一致）。
- **bug B（代码生成层）**：`eval_store` 变量快路径裸 ADDI 直拷 TF45 raw、通用路径存前无转换——只修 A 则 `i=a` 得 vm=65/95/32/176 静默错编（XPASS 死罪）。三处接 `emit_fcvt_raw`：变量快路径类型不匹配跳过、通用路径 rsafe 右值接 FCVT、N_NUM 快路径字符常量/整数字面量赋浮点接 i2f（`a='c'` 曾 vm=0，修后 99）；`farith_slot_walk` 补 N_ASSIGN 整浮差异预留搬运槽。
- **adt 可靠性白名单**：三目 `cond?a:b`（N_IF）、复合字面量 `(double){a}` 的 `expr_type_adt` 误报 int，复数分量 `__real__ z` 是「视图 double、载荷整数」——曾误转回归 va_arg/compound/cx_writeback 三正例（对比 HEAD 基线证实），rsafe 白名单（N_VAR/N_BIN/N_NUM/N_CALL/N_DEREF/N_INDEX/N_MEMBER/N_UN/N_CAST）+ 排除复数分量左值后闭合。
- **契约演进（非过锁改数字）**：`float_guard` 9 条隐式赋值负例（i=a/char=a/u=a/bo=a/a='c'/arr[0]=1/x[0]=a/s.v=1/s.t=a）据逐条 printf/return-code 实测值正确转出（91/91），端到端对拍进 `trirv_cc_f2i_contract.py`。
- **锁**：`tests/trirv_cc_f2i_contract.py` 16/0（`--red` 3/3）：6 结构判据 + 10 端到端 **printf stdout 逐值对拍**（不用 return code 避 `exit=a0&0xFF` 截断假象），负值用减法 `1.0-4.9` 构造避开 B4-c 一元负；字面量 `-3.9` 留 B4-c。fast 门禁 EXIT=0、堆峰值 41.4%；B4 全部子笔完成前不推远端。

### B4 / B4-a：F 比较发射地基 + 值上下文比较接生产（2026-12-12，账本 110）

- **验真订正**（`docs/B4-FCMP-PREFLIGHT.md` §2.1）：前置方案原稿把 `<=` 写成「FLE 交换」、`>=` 写成「FLE 不交换」，方向反了——不对称值 `-3<=-2` / `-2<=-3` 可证伪。以 VM `tf_cmp(a,b,op)` 的「第一操作数 op 第二操作数」为准：`<`→FLT(a,b)、`>`→FLT(b,a) 交换、`<=`→FLE(a,b) 不交换、`>=`→FLE(b,a) 交换、`==`→FEQ(a,b)、`!=`→FEQ+SLTIU 取反。另验真 `emit_frr` 硬编码 `d->op==19` 不可复用，新包装器按 ITAB 直接 `rec_pack`。
- **实现**：① `is_float_cmp_op` helper（fsem 前向声明）；② `emit_fcmp_v` 值域包装（op 白名单 FEQ/FLT/FLE 且 op=21 f2=1 排 `.S` 档、rd 整数 0..31 不 trv_fidx、fs 经 trv_fidx，混号 return -1 不产记录——「格式相同≠字段语义相同」同型陷阱）；③ `fval_selftest` 加 C 组 3 例（edge 机器码 `isa.encode` 逐位固化）+ 6 逆例；④ `eval_bin` 比较块（FLW 借两个 freg、混合先 FCVT.F、`emit_fcmp_v` 落整数 TPOOL[d0]）；⑤ `fsem` 比较放行 return 0（结果落整数）+ `farith_slot_walk` 预留搬运槽。VM 侧 `tf_cmp` 已是真浮点全序比较，无需改 VM。
- **契约演进（非过锁改数字）**：`float_convert` 比较负例 1 条、`float_guard` 比较负例 7 条（`_neg_cmp` 六算子 + 与 int 混合）据实证转出；`fval_domain` 固化表 11→14 条（加 C 组独立 `isa.encode` 复算）、selftest 43→55（+12 = C 组 3×2 + 逆例 6）。端到端对拍移交 `trirv_cc_fcmp_emit.py`。
- **锁**：`tests/trirv_cc_fcmp_emit.py` 39/0（`--red` 6/6）：13 结构判据 + 26 对抗值 **printf stdout 逐值对拍**（负负序、异指数 1e-10 双向、a/b 不对称钉死交换方向、mixed；oracle 用 `trirv_float.f_cmp` 非 double；负字面量属 B4-c 故用减法构造）。防御性判据靠 selftest 逆例转红而非端到端。fast 门禁 EXIT=0（352s）、堆峰值 41.7%；B4 全完成前不推远端。

### B4 / B4-b：浮点真值上下文 + 条件比较假绿修复（2026-12-12，账本 111）

- **验真（前置 §2.2）**：`if(a<b)` 此前编译通过但静默走 `gen_brfalse` 的整数 `SLT/SUB`，`if(1.0-4.0 < 1.0-3.0)`（-3<-2 应为真）实测 vm=0——比拦截更危险的假绿。B4-a 只修 `eval_bin` 值上下文；本笔让 `gen_brfalse`/`gen_brtrue` 的 rel 分支复用 `eval(c)` 的 `emit_fcmp_v` 结果（0/1），按极性 `BEQ/BNE`，整数路径原样保留。
- **裸真值与 imm13 收口**：TF45 raw=0 唯一对应 +0.0，`-0.0` 当前不可构造，故 `bool(a)=(raw!=0)` 与 `(a!=0.0)` 同值；原拟 FEQ+双 FLW 版使 `arena_strdup→strlen` 的 JAL 达 798912（插桩）/798384（生产）tryte，超 imm13 上限 797161（HEAD 编译器+HEAD 源码 200875 指令可编，HEAD 编译器+B4-b 源码即超窗，排除编译器版本因素）。本笔 `emit_ftruth` 收缩为一条整数 `SLTU`，不借 freg/不占搬运槽；FEQ 版与 `farith_slot_walk` 槽留 B4-c 与 `-0.0` 同笔升级，不能靠改数字过锁。
- **放行面**：`fsem` 的 `N_UN !`、`N_BIN &&/||`、`N_IF` 条件与 `fsem_stmt` 的 if/while/for/do 按已接通能力逐形态放行；`switch(浮点)` / 浮点数组下标是 C 约束违规，保持永久拒绝。
- **契约演进（非过锁改数字）**：`float_guard` 6 条裸真值负例（if/while/for/do-while/三目/`!`）据实证转出，`float_convert` truth reject 据实证转出；26 条端到端对拍移交 `trirv_cc_ftruth.py`。
- **锁**：`tests/trirv_cc_ftruth.py` 34/0（`--red` 6/6）：8 结构判据 + 26 对抗值 **printf stdout 逐值对拍**（负值/异指数/`<=`/`>=`/`==`/`!=` 条件假绿，0.0/非0/负值裸真值，`!`/`&&`/`||`/三目/循环；oracle=`trirv_float.f_cmp`，负字面量属 B4-c 故用减法构造）。裸真值两组变异 e2e_red=0 是语义等价实证，按结构判据判红。fast 门禁 EXIT=0（345s）、堆峰值 41.7%；B4 全完成前不推远端。

### B4 / B4-c：一元负 + FEQ 真值升级 + -0.0 精确语义（2026-12-12，账本 113）

- **验真口径**（`docs/B4-FCMP-PREFLIGHT.md` §2.3/§2.4）：TF45 raw = s·3^44 + rest（rest<3^44），精确取负 = 翻转符号 trit：raw<P_SIGN 加 P_SIGN、否则减 P_SIGN；整数 `-raw` 与 `FSUB(0,a)` 都错（后者把 +0 变 +0，得不到 -0）。`-0.0` 唯一 raw = P_SIGN = 984770902183611232881。
- **imm13 前史**：GREEN 首测 FEQ+搬运槽+一元负使插桩自举 JAL 799136 > 797161（差 1975，B4-b 余量仅 317）→ 上报后用户裁决拆 ARCH-TRAMPO 独立批补后端跳板；本笔恢复原计划不再收缩。
- **实现**：① `emit_fneg_raw`——load_imm128 装 P_SIGN、`BGEU v,t,neg / ADD d,v,t / JAL / SUB d,v,t` 双临时槽（单槽被 load_imm128 多段装载自覆写实证）；② `emit_ftruth` 升级 FEQ(a,+0.0)——+0.0 由 FCVT.F(ZERO) 直接产出（比 B4-b 原拟双 FLW 少一次搬运），FEQ 取反得真值，-0.0 正确为假，恢复 `farith_slot_walk` 真值/`!`/一元负搬运槽；③ fsem 双通道放行 N_UN `-`（外层条件 + float_neg_ok，复数分量排除）；④ expr_type_calc 的 N_UN `-` 传播操作数浮点类型（恒 int 曾令 `(int)(-a)` 走整→整直通 raw 未 f2i）；⑤ fsem_init 类型判据改 expr_type_adt（fsem 返回值是放行协议恒 0，`double b=-a` 曾被误判 i2f）；⑥ eval_leaf/eval_bin/gen_brfalse/brtrue 全部接通。
- **契约演进（非过锁改数字）**：float_guard 一元负 2 条负例据实证转出（76/76，`~` 对浮点 C 违规仍拒）；ftruth 锁 S3/S4/S7 判据升级 FEQ 口径；-0.0 端到端 16 例由 fneg 锁承担。
- **锁**：`tests/trirv_cc_fneg.py` 24/0（`--red` 3/3）：P1/P2 前置对拍 + S1–S6 结构判据 + E00–E15 端到端 16 例（-3.9/取负链/双重负/负值比较/异指数/-0.0 真值 ?:/!!/==/if/&&/||）；变异（取负恒等 5 红/fsem 双通道摘负 16 红/真值退回 SLTU 8 红）。ftruth 主锁 34/0 `--red` 6/6 同笔升级。B4 全完成前不推远端。

### ARCH-TRAMPO：JAL 长跳转跳板基础设施（2026-12-12，账本 112）

- **裁决背景**：B4-c GREEN 验真时按用户要求恢复 `FEQ(a,+0.0)`+搬运槽并接入 `emit_fneg_raw`，插桩自举 `arena_strdup→strlen` 的 JAL 达 799136 tryte，超 imm13 上限 797161（差 1975）。用户裁决：imm13 越界是 TRV2 后端架构瓶颈（B4-b 时余量仅 317），拒绝整数口径（浮点语义泄露整数路径是技术债且两条比较比一条 FEQ 更占空间），拆 ARCH-TRAMPO 独立批前置——TRV2 有 JAL+imm13 而无 trampoline 是后端缺失基础设施，未来 B4-d/U4-a'/M4 C23/M5 C++23 都会撞墙。
- **前置验真四项**（`docs/ARCH-TRAMPO-PREFLIGHT.md` §1）：① JALR 存在（op=6 I 型，VM packed 流制严格命中指令起点）；② AUIPC 存在但不可用——exec 语义 `rd = PC + immraw*3^7` 无符号、2187-tryte 粒度、不可负向，裁决书原案 "AUIPC+JALR" 不可行，改 LUI/ADDI 绝对装载；③ 汇编器多遍（多轮定点计数 + ASM_FINAL 编码 + RELAX_HIT 外层迭代 + write_trv2 delta 重写），ADR-16 分支弛豫是成熟先例；④ TRVO 文本导出导入端重汇编，TRV2 内部 LINK.SYM 段随流重写机制直接复用，无新增重定位。
- **实现（veneer-in-place）**：越窗 JAL（槽距 >`TRV_TRAMPO_SLOTWIN 199290`=797161/4，密度保守）原位展开 `LUI t3,hi / ADDI t3,t3,lo / JALR rd,0(t3) / NOP` 固定 5 槽；LUI 槽经 SYMRAW 表（槽号+标签槽）随流重写；JALR rd 沿用原 rd（JALR ra 链接=下一条，与原 JAL ra 逐位一致——Python VM 语义实验+端到端实证）；t3 caller-clobbered 且调用点活跃临时已压 CSAVE。计数/编码/发射三层口径：计数 `idx+=5`、编码按 RLX_TRAMPO 分派、write_trv2 只做 SYMRAW 重写零决策。无越界零额外代码（near 44851 槽不变）。
- **实现坑实录（全部实证修复）**：① 编码轮前向引用 lt=-1 需 prev_label fallback；② SYMRAW 表复位须在每轮外层开头（跨轮累积曾把正确 LUI 覆盖回旧值）；③ write_trv2 的 off[] 已是 tryte 偏移，`*4` 多乘使跳板落点偏 4 tryte（跳过 FP 建立→栈溢出实证）；④ 计数轮前向标签 lt=-1 使 _start 的 JAL main 永不标记（漏标→main 头被踩烂），JAL 块计数轮补 prev fallback。
- **锁**：`tests/trirv_cc_trampo.py` 10/0（`--red` 2/2）：V1–V5 结构判据（判据窗常量+判据引用、SYMRAW+JALR 展开、RELAX_HIT 复用、TC ±2460 先行、write_trv2 零决策）+ T1–T5 端到端（far 20 万语句 JAL≈800096 tryte 强制越界编译成功且 VM=宿主 gcc 现跑 oracle；near 4 万语句窗内指令数不变零膨胀且 VM=宿主）；变异（窗常量改大 / TRV2 条件摘除）far 真红 `TRV2: JAL 超 imm13` 而 near 仍编译。堆峰值 41.7% 以内；B4 全部完成前不推远端。

### B4 / B4-d：浮点复合赋值 `+= -= *= /=` 与 `++/--` + 放行判据收紧（2026-12-13，账本 114）

- **开工验真**（`docs/B4-FCMP-PREFLIGHT.md §3`）：解析层把 `a += b` 展开成 `N_ASSIGN{l=a, r=Bin(op,a,b)}`（l 与 Bin 的左操作数是同一节点），复合赋值的 F 路径 = B4-a 的 `eval_bin` F 算术 + B4-0 的赋值通用路径；非平凡左值走「地址只求一次」帧槽路径。`++/--` 的整数路径步长是 ADDI 1，对 TF45 raw 是错编（raw(1.0)=492382671561522338679）。
- **实现**：① `fsem` 的 `N_ASSIGN` 复合赋值放行恰 `+ - * /`（`%=` 永久拒）且两操作数都是算术标量（`type_is_arith_scalar`，C 6.5.16.2）；`N_PREINC/N_POSTINC` 放行并返回浮点性（此前恒返回 0，`b=a++`、`return x++` 被外层错拒）；② `emit_fincdec`（FLW 旧值 → FADD/FSUB ±1.0 → FSW）+ `float_incdec` 公共体（局部寄存器 / 帧槽 / 全局与函数内 static / 经地址访问的左值地址只求一次；后缀返回旧值、前缀返回新值；结果落进入时的池基址）；③ `eval_store` 变量快路径三条整数捷径（`x±小常量`→ADDI、`x*小常量`→加法链、`x=x±y`）加 `fast_int_ok` 判据——左值或右操作数是浮点标量即让路（HEAD 实测 `i=i+1.0` 把 raw 当整数）；④ 赋值通用路径整浮转换的目标是 `_Bool` 时走 `emit_ftruth`（C 6.3.1.2 非零即真，不是向零截断）；⑤ `farith_slot_walk` 补浮点 `++/--` 的搬运槽判据（带浮点类型条件；复合赋值不另设捷径，见下）。
- **XPASS 实录（用户停机条件之一；诊断非假绿，本笔内修）**：首版 GREEN 只按运算符放行。锁外 45 个形态的扫掠（`tmp/routeb/b4d/xpass_sweep.py`，对拍宿主 gcc）量到指针 / 数组 / 字符串 / 聚合体 / 函数指针作某一侧操作数配浮点的 5 个形态在基线上被整体拦截拒绝，在工作树上编译通过并静默算成垃圾值；类型边界探针 17 个形态（`tmp/routeb/b4d/xp2.py`，日志 `b4d_xpass_types_before.log` / `_after.log`）再量到 9 个——合计 14 个（`p += 1.0`、`a += p`、`s /= 2.0`、`*pp += 1.0`、`fp += 1.0` …）。收紧判据后全部拒绝，锁里登记 10 个代表形态入永久拒绝（R04–R13）；更新后的锁跑收紧前的二进制恰这 10 条红（106/10），修后扫掠 55 条 0 不符、类型边界探针 9 条全拒且枚举 / `unsigned char` / `long` 左值仍算对。
- **差分恒等回归一次（快车道抓到）**：`farith_slot_walk` 给复合赋值加的搬运槽捷径只按运算符置位、没带浮点类型条件，每个含整数 `+=` 的函数都多占一个 F 槽、帧布局变化——`cpp/c` 下 5 个 C++ 前端降级文件的目标文件与基线逐字节不同（38 同 / 5 异；HEAD `5da4258` 二进制对同一基线仍 43 / 0）。删掉捷径：同类型浮点由递归进 `N_BIN` 的算术判据覆盖、整浮混合由 B4-0 的赋值判据覆盖；锁的 S4 改为「`++/--` 判据带浮点类型、不得有只按运算符置位的复合赋值捷径」。顺带发现快车道脚本只在构建失败时才返回非 0（`diffid.py` 有差异时退出码仍是 0，这次若不是读汇总行就会被静默放过）——`tools/gate_fast.sh` 补「四类任一红即退出 7 + 差分汇总行硬判」，输出格式不变。
- **变异自证两次订正**：`--red` 首跑 7/9。一条变异的锚 `v=(type_kind(lvty)==TY_BOOL)?` 是另一行 `int cv=(…` 的尾部子串，`replace(count=1)` 打到了那一行，两条变异成了同一条——锁加「锚恰一处 / 变异体两两不同」自检。另一条是真未命中：`_Bool` 局部变量恒走帧槽，字面量快路径上那一处不可达（变异体与工作树产物逐字节相同），删该分支，浮点 → `_Bool` 只有赋值通用路径一处。
- **契约演进（非过锁改数字）**：`float_guard` 复合赋值 4 条与 `++/--` 4 条负例据实证转出（76 → 68），再补 3 条指针 / 聚合体 / 指针右值的复合赋值永久拒（71/71）。`%`、`%=`、`~` 对浮点仍拒。
- **B4-d 当时量证到但未修的 HEAD 既有缺陷**（独立缺陷子批；证据 `tmp/routeb/m35/logs/b4d_observed.log` 两列对拍，基线与 B4-d 工作树相同）：DEF-FLOAT-STATIC-INIT-01（静态存储期浮点初值除「正的浮点字面量」外全错：负值 `double g=-3.0` 得 0、整数常量 `double g=3` 与 `g=3+4` 得 0、折叠表达式 `1.0-4.0` 得垃圾、`-0.0` 丢符号；`tmp/routeb/m35/logs/def1_probe.log` 28 个形态两列对拍）、DEF-FCMP-TYPE-01（比较与 `&&` 的结果节点类型算成操作数类型，`int r=(a==b)` 得 0）、DEF-FNEG-CONTEXT-01（`x=-a;`、`b+(-a)`、`return -a;` 被错拒且诊断误写 `double -> double`）、DEF-F2BOOL-CAST-01（`(_Bool)0.5` 与 `_Bool b=0.5;` 得 0）、DEF-COMPOUND-AGG-01（`struct S s; s *= 1;` 接受且不改值）。DEF-FASTPATH-FLT-01（`i=i+1.0` 把 raw 当整数）本笔同路修掉。
- **读数纪律**：宿主是 binary64、TF45 是三进制，1.5 / 2.5 / 0.5 是循环小数——`a=1.5; a+=-2.0` 宿主 −5、TF45 −4 是表示差异不是编译器缺陷，读数只用离截断边界足够远的值。观察比较结果不存整型变量（DEF-FCMP-TYPE-01）。B4-d 当时的扫掠仅用正浮点字面量；静态负值、整数源、窄化和聚合体叶子现由 B4.5-a 的 I-31 与 142 项锁覆盖，不再以“只用正字面量”作为当前限制。
- **锁**：`tests/trirv_cc_fcompound.py` 116/0（`--red` 9/9）：11 结构判据 + 91 端到端 printf stdout 对拍 + 永久拒绝 14。旧编译器（HEAD `5da4258`）基线 21 绿 / 95 红。快车道 rc=0（退出码加固后，352 秒）：差分恒等 43 同 / 0 不同、ASan/UBSan 0，堆峰值 42.1%；fast 全量 209 套 949.3s：PASS 208 / FAIL 1（仅实现标准锁——账本 114 写入前末条指纹不贴当前源码，写后单独复跑）/ XFAIL 0 / XPASS 0；本地提交不推。

### B4.5-0′：浮点字面量内核的架构级重写（DEF-FPARSE-01）+ DEF-INCDOT-01（2026-12-13，账本 115）

- **升级的由来**：U1-1 把编译器侧做成「与 `strtod_tri.c` 同构」的另一份实现，锁钉的是「同构」这个形态。VM 实测把它证伪——两份实现各有各的错，三份 Fraction「oracle」又是编译器侧的转写，跟着一起错，门禁全绿：编译器侧 uint64 累加器第 20 位回绕、10^772 起装不下、进位写反；libc 侧恰 20 位有效数字的输入小 10 倍、超过累加上限后平局舍错、100 位的 π 与 20 位的 π 差 1 ulp、大指数慢到 VM 触顶。
- **用户裁决**：B4.5-0 升级为架构级重写；舍入按 `float/trirv_float.py` 半升；任何一项不达标 B4.5-0 不算完成、B4.5-a 不开工。
- **设计**（[`B3-4-D4-UNBLOCK-PLAN.md` §9](B3-4-D4-UNBLOCK-PLAN.md)、不变量 I-18、门禁 G-FLOAT-PARSE）：`cc/trirv_declit.c` 一份源码两处包含（编译器与 libc 各自 `#include`）；精确有理数，十进制幂只以精确整数参与；七层每层可单独测；任意长度精确；窗口快速路径（层 5′）只出不等于精确路径就落回，不产生近似值。
- **「大数不是纯三进制逻辑，怎么在 VM 上自举」**：limb 底 2^32 只是运算用的进制——中间值恒 < 2^64 < 3^45，只用 `× / % + −` 与比较，借位靠比较判断，无移位、位运算、浮点、库调用。同一份源码在宿主（真 64 位）与 guest（45-trit 字）上算出同一个结果。实测：自举编译器在 VM 上编 28 个浮点字面量（含进大数档的 1529 位一例）189,832,190 步、产物与宿主编译器逐字节相同；重建 libc 的 strtod 单元 592,894,233 步、逐字节相同。
- **自举断点 DEF-INCDOT-01（本笔自己引入，同批修）**：libc 侧的 `#include "../../cc/trirv_declit.c"` 靠 `..` 找文件。宿主上由操作系统解析 `..`，能成；VM 沙箱按设计拒绝带 `..` 的路径，自举编译器第一次在 VM 上重建 libc 就断在这里——同一个编译器源码，宿主能编、guest 不能编，只有自举才查得出（这条沙箱口径备忘里早有，是没照做）。修复：预处理器在原始路径打不开时按词法规范化重试（消 `X/..` 与 `./`，开头的 `..` 保留，访问面不变）。修复过程中两个真 bug（连续 `..` 只第一个生效、抵消后多出斜线）由直调用例抓出。
- **判据与读数纪律**：期望值取自只做数学的 `tests/_tf45_dec.py`，四套测试共用。初版 7 条测试期望本身是错的（17 个 9、`3^33 − 0.4`、`3.5e14086`、`1e'3`、`-0`、双重舍入的 `1.5e-3` 等），全由判据自检抓出。「与宿主等价」只用于满足该性质的字面量；十进制恰在某个 binary64 中点附近的只能对判据。
- **实现纪律上的三处自查**：① 白盒钩子里的 `strchr(p,'|')` 让 `ty_strchr` 棘轮从 15 回升到 16——改手写扫描，豁免表不新增；② tri-tcc 把结构体赋值降级成 `memmove` 库调用，而自举链接单元里没有 memmove——内核入口改成直接初始化，不经结构体赋值；③ 新文件 `cc/trirv_declit.c` 在实现标准锁「模块独立编译」列（逐模块 `-std=c23 -Werror` 单编）报 unused function——入口 `trv_declit` 改为外部链接（本文件唯一对外的符号，其余仍是 static），同构锁 S5a 加钉「入口是外部链接」。
- **tri-tcc 列**：musl 批 59/67 + 冒烟执行 CVM exit=0（HEAD 旧 strtod 同为 59/67，排除清单相同；批脚本自 2026-11-24 `d95ede3` 起在冒烟步 `NameError` 崩掉、rc=1，冒烟从未真跑——本批补回 `MAIN_SRC`）；内核直调 8 个字面量 × 23 个读数、strtod 26 例 × 10 格两列全等。（探针初版按 `double strtod()` 声明、定义却是 `int strtod()`，tri-tcc 做了 int→double 数值转换而得 164 处不同——是探针的错，不是错编。）
- **锁**：`tests/trirv_cc_fparse_edge.py` 69/0（`--red` 12 个变异全命中；基线 `789253c` 12 PASS / 45 FAIL，rc=1）；`tests/trirv_declit_unit.py` 12/0（`--red` 6/6）；`tests/trirv_cc_include_dotdot.py` 13/0（`--red` 命中；基线 4 PASS / 9 FAIL）。既有三套换共享判据：`float_parse` 29/0、`float_threeway` 17/0、`float_libc_e2e` 4966/0。
- **门禁实测**（最终树整链 `tmp/routeb/b45/final_chain.log`）：实现标准锁 207/0；快车道 rc=0（395 秒）——类型单元 16/0（495 项）、覆盖率 8/0、VMT 36/0、差分恒等成立（目标文件 48 / 0、最终链接 4 / 4、self 920,825 B、ASan/UBSan 0）、堆 16/0 峰值 21,236,760 = 42.2%；L3 默认固定点成立（stage1 25/0、stage2 25/0、逐字节一致）、hermetic 成立（self2h≡self3h，920,825 B）；musl 批 trirv_cc 列 65 / 66；tri-tcc 列 59 / 67。
- **同批落地的门禁加固**（用户第 4 条「静默绿堵死」，独立提交）：`tools/diffid.py` 入库、基线前移、两层接受数设下限、九项故障注入；`tests/trirv_selfhost_l3.py` 非固定点改真红。发现与数字见 `docs/hard-gates.md` G-DIFFID。
- **冷缓存全量（无缓存 worktree）**：第一遍 @ `87905c6` 合计 231 套 960.8s，PASS 229 / FAIL 2——红的是 `trirv_cc_trampo.py` 与 `trirv_cc_fcompound.py`：两套直接拿堆探针留下的 `tmp/selfhost_heap/*.trvo`，主树里有 leftover 所以一直绿，冷缓存里先于堆探针跑就红。新套件落地后的第一次冷缓存全量是必跑项，主树的 fast 全量代替不了（已写入 `docs/hard-gates.md` 落地约束）。改用 `_build_cache.ensure_trvo` 按内容键现编（`c974333`）；第二遍 @ `c974333` 合计 231 套 874.7s，PASS 231 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0，全部通过。
- **量证到、本笔不修**：DEF-INT-LIT-01（超长整数字面量静默编过：39 个 9、10^39、41 个 9、≥128 位一切）——独立缺陷子批，先红锁后修。

### B4.5-a：静态浮点初值按叶子目标类型求值（DEF-FLOAT-STATIC-INIT-01；2026-12-13，账本 118）

- **基线与红锁**：`tests/trirv_cc_fstatic_init.py` 142 项，A 普通浮点目标 53（逐 tryte）+ P5 `_Complex` 载荷兼容 4 / B 整数目标←浮点常量 27 / C 静态=运行期 FCVT=十进制判据 32 / D 折叠不了或越界的 16 项响亮拒绝 / E 结构 10 项。基线 `4795732` 为 15 通过 / 123 失败；`--red` 原样重编 + 7 个语义变异 8/8（参考重编也是一项）。期望由 `tests/_tf45_dec.py` 精确有理数判据生成，不从任一编译器反推。
- **实现**：`init_encode` 逐叶子读取目标 `Type*`。普通对象的目标为浮点或子树含浮点字面量时，float 目标走 `s_fval` 产 TF45 raw，整数目标走 `s_ival` 再按目标窄化；纯整数初始化保留原 `s_static` 路径。整数→TF45 与 `tf_from_i128` 同算法，TF45→整数与 `tf_to_i128_trunc` 同向零截断；`_Bool` 按非零即真；负零保号。P5 `_Complex` 则按根对象 `type_has_complex` 将 `cxinit` 传过整个静态初始化树，和运行期 `gen_init_at` / `IN_CX_INIT` 一致：`__real__` / `__imag__` 虽有 double 类型视图但存整数载荷，含复数的整个聚合体沿用此 P5 约定。函数内 `static` 提升后走同一静态编码入口。实现位置与完整数据流见 [`arch/aggregate-init-engine.md`](arch/aggregate-init-engine.md)「静态浮点初值」。
- **明确不做**：常量表达式里的浮点 `+ - * /`、浮点比较、调用和浮点 constexpr 对象折叠；以及有限 TF45 转整数越界。经 `cx_errorf` 拒绝，不回退整数折叠，不静默写入。浮点常量运算折叠归 N-M4-1；运行期 `_Bool` 强转另归 DEF-F2BOOL-CAST-01；三目结果类型 DEF-COND-TYPE-01 单独处理。
- **XPASS 扫掠**：基线与修复编译器逐项比较 6 种目标×66 种初值，共 396 形态；同收同值 141、同拒 18、同收异值 169（新值 169/169 等于判据）、新拒 68（68/68 属规定拒绝）、新收 0、期望不符 0。静态文件级初始化错误是模块级红项，`tests/matrix/aggregate_init.c` 原有静态浮点 4 正例 + 3 边界，再加 P5 `_Complex` 3 正例 + 3 边界，模块 28/16；模块形态矩阵 109/0。含复数聚合体的同级 double 属既有 raw 载荷边界，不让 Clang 数值语义决定期望，另由专锁静态 / 自动逐 tryte 对拍。
- **初次并入汇编缺陷后的验证（P5 载荷兼容补丁前）**：先独立修 DEF-RELAX-01、DEF-TRAMPO-LO-01，再恢复 B4.5-a；避免用已知静默错编的基线解释 B4.5-a 自举失败。官方 G-DIFFID 基线现为 `4347419`，当时候选目标层 48/48、最终链接 4/4、ASan/UBSan 0；L3 与 hermetic 固定点 PASS，堆 21,401,199 tryte（42.6%），musl trirv_cc 列 65/66、FAIL 0；`tools/gate_fast.sh` rc=0（316 秒）。基线迁移及旧版 self 差异见 `docs/hard-gates.md` G-DIFFID。
- **P5 载荷兼容补丁复验**：初次主树 fast 211/213 的两项失败定位并修复；静态专锁 142/0、`--red` 8/8，`float_guard` 71/71，复合左值 27/0，模块矩阵 109/0；diffid 48/48 + 4/4、ASan/UBSan 0；L3 固定点与 hermetic PASS（936,494 B）；堆 21,406,005 tryte（42.6%）；`gate_fast.sh` 319 秒；实现标准锁 207/0。第二轮 fast 212/213 的唯一失败是 GCL 锁仍锚定旧的 `init_encode(ct?ct:adt,...)` 文本；已改为检验 `ct` → `ca` 类型选择及 `cxinit` 传播，GCL 单套 48/0、`--red` 56/0。第三轮主树 full fast 使用修订后的 GCL 锁，213/213 PASS，986.2 秒；FAIL/XFAIL/XPASS/TIMEOUT/MISS 均为 0。提交后冷缓存 detached worktree 全量 233/233 PASS，927.5 秒；strict oracle 首次 598.05 秒超时，运行器串行重试 4.03 秒通过（4 分片、0 未分类差异）。首两轮 211/213 与 212/213 结果保留为历史失败，不覆盖。

## 后果与验收

- 本 ADR 为 F1–F7 的**权威逐项口径**，覆盖 ROADMAP 的笼统提法与 cpp/README 的七 bug 说法；历史文本不改写，以本 ADR 的指针为准。
- 后续任何「F1–F7 全绿」的断言，必须逐项引用本表的当前态判据，不得用一个笼统数字代替。
- 纯文档面，按分流钩子跳过 fast/full；不改 `cc/trirv_cc.c`，无源码指纹变更。
