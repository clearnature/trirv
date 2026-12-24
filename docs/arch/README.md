# 架构图目录（`docs/arch/`）

**这里放什么**：回答「谁负责什么、数据怎么流、生命周期归属」的图。
**什么时候改**：阶段 / 模块边界变了，或流水线多了一个环节（更新触发器一；蓝图 §4.3 第 5 条）。
动核心数据结构或算法时改的是 [`docs/INVARIANTS.md`](../INVARIANTS.md)（触发器二），不是这里——但两边要互相对得上（三对应）。

## 格式约束（2026-12-10 用户裁决：架构图用文本格式，不用图片）

只用能 diff 的文本：ASCII art（```text 块）或 Mermaid。图片格式的架构图无法评审、无法与代码同步。
每张图下面跟一张「段 / 环节 ↔ 代码位置 ↔ 不变量 ↔ 违反检测 ↔ 形态矩阵」表；图里标 **待建** 的环节是还没落地的，不许画成已存在。
行号写明取自哪个提交；源码动了要重取。

## 三对应（图 ↔ 不变量 ↔ 代码 ↔ 形态矩阵）

| 对应 | 要求 |
|---|---|
| 图 ↔ 不变量 | 图里每新增一个环节，`INVARIANTS.md` 必须有对应条目；不变量每新增一条，图里必须有位置 |
| 不变量 ↔ 代码 | 每条不变量必须有代码位置（函数 / 表 / 校验器）和违反检测方式（锁 / 套件 / 校验器）；没有的标「待补检测」 |
| 代码 ↔ 形态矩阵 | 每个新特性落地，所属模块的矩阵（[`tests/matrix/`](../../tests/matrix/README.md)）必须扩展对应形状（至少 3 正例 + 3 边界例） |

缺一，该特性不算落地。评审按这三条逐项核对（清单在 `INVARIANTS.md`「评审清单」）。

## 索引

| 文件 | 图 | 里程碑 | 状态 |
|---|---|---|---|
| [`architecture-blueprint-2026-12-24.md`](architecture-blueprint-2026-12-24.md) | **2026-12-24 架构蓝图定稿**：六项变更（逐函数流式+Phase Arena+句柄ID、SPLIT-CC 6 模块、单一真值、三态工具链、三层门禁、移植规范+GCC 4.7.4 接力）+ 两墙/移植墙 + 三件拍板（有条件重开 RFC-M4-07 方案 A、`_Complex` A1、B 第一刀 `P_WRITE_TEMP+P_LABEL`）+ W4.1d 修正版 B/A 轨任务与红线；目标数值标为估算，实测为准 | 跨 M5–M7+ | 已建（2026-12-24）；方向定稿，W4.1d 执行中 |
| [`m3-pipeline.md`](m3-pipeline.md) | 流水线总图（Parse → Lower → HIR → Emit → Free） | M3 | 已建；HIR 校验关口标 **待建**（M3-3c）。图上注明 Free 是函数级的，不在 Emit 之后 |
| [`m3-record-buffer.md`](m3-record-buffer.md) | 记录缓冲与 typed API 数据流（96.4% typed / 0.4% `emitf`，RAW 回退） | M3 | 已建；比例数字取自 M3.5 预检探针（`f4bcfe7` 源码） |
| [`m3-fixed-table-lifecycle.md`](m3-fixed-table-lifecycle.md) | 定长表生命周期（形参三张表 / VOLP / ALND / `.trvo` 导入形参表） | M3 | 已建；`ALND[256]` 未修（DEF-ALND-01），`.trvo` 导入形参表不对称（DEF-TRVO-PARAM-01） |
| [`asm-fixpoint.md`](asm-fixpoint.md) | 汇编标签定点、同坐标判距与最终编码 | M3.5 | DEF-RELAX-01，I-29，G-ASM-FIXPOINT |
| [`m3-optimization-pass.md`](m3-optimization-pass.md) | 优化 Pass 插入点（拼平之后、汇编之前，前后各一道校验） | M3 | 位置已画定；插入点本身与两道校验**待建**，Pass 链现为空 |
| [`aggregate-init-engine.md`](aggregate-init-engine.md) | 初始化落位引擎、匿名组叶子视图、位置决策、字符串初始化两条路径 | M3.5 六项缺陷批 1、2 | 已建；批 2（`6d34fee`）重过：位置决策合成一处 `init_slot_place`，行号按批 2 更新 |
| [`memory-safety-model.md`](memory-safety-model.md) | 三层对象（编译器自身 / 产物 / guest 运行期）+ Rust 机制的 C 对应 + sanitizer 两条线 | 持续（M3 起；M5 前评估） | 已建；`OWNERSHIP.md` 两条锁（`O-1a`/`O-1b`）与层 3 报告器（`O-1c`，永不 REJECT）**已落地**；guest sanitizer 仍**待建** |
| [`hir-verify-infrastructure.md`](hir-verify-infrastructure.md) | 六家机制对照 + `RecBlock` 阶段方言 + 变更后验证钩子（mutator → 唯一入口）+ 规格表 | M3-3c | 已建（`5ea8f62`）；**钩子与三条锁已落地（A14）**；**层 1（A12）/层 2（A13）/阶段方言（A15）已落地**；`REC_SPEC` 表（A16）待建 |
| [`typed-hir.md`](typed-hir.md) | Typed-HIR 最小节点定义：位置、类型规则、节点清单（值 15 种 / 语句 21 种含结构化语句与标签跳转，不建 CFG / 帧槽与模块）、类型关口 T1–T12、C++ 需求映射 | M3 回补 | **v1 已批准**（2026-12-14）；契约头文件 `cc/hir.h` 已定稿（未实现，改经 RFC）；三对应**待落地**；并行纪律见 [`M3-M4-PARALLEL.md`](../M3-M4-PARALLEL.md) |
| [`ir-heap-probe.md`](ir-heap-probe.md) | IR 堆代价探针：自举输入 AST 节点数、最大函数、三种 `HirNode` 布局的流式/整程序代价 | M3-02 | 已建（2026-12-14）；实测 106,826 节点、最大函数 2,779、流式增量 0.30%–0.50%；裁决 V1（10 字） |
| [`ir-coverage-x0.md`](ir-coverage-x0.md) | IR 覆盖率（X0）：77 条 Golden 正例的降级 C 过 C 前端，按 NodeKind 实测 AST 形状并映射到 IR 节点 | M4-07 | 已建（2026-12-14）；14,846 个 AST 节点、28 种全部可映射，异常展开是唯一缺口（RFC-M4-01 草案） |
| [`../ADR-57-DEFENSIVE-CODING-RAILS.md`](../ADR-57-DEFENSIVE-CODING-RAILS.md) | 防御性编码技术清单：MISRA C:2025 / CERT C / NASA JPL 规则中**可机械检查**的子集，焊成门禁物理约束（少而硬，不造假门禁） | 持续（B3-4/U2 起） | 已建；R-1/R-2/R-3/R-4 已机检（`safety_rails.py` 绿 4/0、`--red` 7/0）；R-6/R-7 待 clang-tidy 标定，列入不收录段 |
| [`../ADR-58-GATE-SCALE-STRATEGY.md`](../ADR-58-GATE-SCALE-STRATEGY.md) | 面向 musl/C++ 规模的门禁与执行架构策略：四步规划逐条裁决（分级/并行缓存/交叉编译已落地；JIT/AOT 与容器不适用；impact 细粒度仅测试脚本级安全）；证伪"改 type.c 只跑 10 套"（unity 单 TU）；fast 实测从 107 套 49.7s 退化到 199 套 417.1s | 持续（2026-12-12） | 已建；`tests/gate_impact.py` 绿 15/0、`--red` 4/0；单脚本 --only 实测 0.04s；pre-commit 已接线 |
| [`isa-port-audit.md`](isa-port-audit.md) | ISA 面 × `trirv_cc` 对账（109 VM 三元组 vs ITAB 89 条目 / 88 三元组）+ 剩余 2 条缺口（PRIV 永久豁免）逐条依据 + 归因（锁只锁了反方向） | 持续 | 已建（2026-12-10）；`LOCK-ITAB-01` + `FIX-REGNAME-01` 已落；**02a/02b/02c 已清 33 条（豁免 35→2，只剩 PRIV 永久项）**；`02d` 收口 |
| [`m4-skeleton.md`](m4-skeleton.md) | M4 骨架：C23 阶段分布 / 浮点数据流 / musl 边界 / ABI 边界 | M4 | 骨架；按特性增量补，未完成清单见 [`M4-pending.md`](../M4-pending.md) |
| [`m5-skeleton.md`](m5-skeleton.md) | M5 骨架：模板实例化 / 重载决议 / RAII 与异常 / 命名修饰 / 概念约束 | M5 | 骨架；未完成清单见 [`M5-pending.md`](../M5-pending.md) |
| [`workstreams.md`](workstreams.md) | 工作线（功能维度，跨里程碑）：BASE 退可守底座 / TSP TriRV Safe Profile / KC 证明内核 / RF Rust 预留 / LLVM 调研移植——各线阶段、与里程碑的交叉表、各线任务、明确不做；**里程碑语义不改写**（M5 = 前端合流去 cfront、M6 = 语言特性完备化不变，[`ADR-59`](../ADR-59-MILESTONE-AND-WORKSTREAMS.md)） | 跨 M5–M7+（主线之外） | 已建（2026-12-20，裁决落档）；BASE A1/A2/A3、TSP-1 盘点、KC 阶段 0 规格、RF-1 五篇文档已落（2026-12-22，均只文档/只读锁；无内核/Rust 代码）；其余未开工 |
| [`m3-m4-completion-audit.md`](m3-m4-completion-audit.md) | M3 / M4 完成度审核（只读实测）：三个覆盖率口径（C++ 整文件直出 57/77；C 前端 IR 路径对降级 C 513/513；对一般 C 606/2,006）、M3 / M4 逐闸门完成度、两个新缺陷（矩阵 #103 / #104，排查另核出 #105 / #106）、用户裁决与过时口径纠正、修复批次结果与队列项（§十）、六波次 / 27 原子任务链（§十一） | M3 / M4 | 已建（2026-12-20）；审核未改代码；修复批次 H1 / H3 / H2 已随段 41 推送（[`PUSH-SEGMENT-41.md`](../PUSH-SEGMENT-41.md)）；W1.6 一般 C 双轨常态门禁已落地（[`G-HIR-DUALTRACK`](../hard-gates.md)）；W2.1 回退阻塞盘点、探针工具入库、W2.2 前三片 S1 字标量口径（红锁 `835112d` / 实现 `35fc66f`）、S2 条件位无符号比较（红锁 `c121fbd` / 实现 `a744a32`）与 S3 字符串字面量（红锁 `632c61b` / 实现 `79142dd`）已落地，队列项新增 #107（词法层转义序列——已修：盘点 `040648c` / 红锁 `831c0f1` / 锁修正 `f1619a3` / 实现 `92937f5`，[盘点页](def-107-lex-escape-recon.md)）与 #108（降低器 `H_OP_MOD` 兜底隐患）；插队修复 #109（退化的局部数组名带错类型：红锁 `60f8d1f` / 实现 `e9c5398`）与 W2.2-S4 变参调用（红锁 `22c2577` / 修正 `062c0d4` / 实现 `4b0dbc4`）已落地，#110（两个指针的 `>` 作值时按指针差发射：红锁 `212905f` / 实现 `b1170af`）已修——以上 22 笔已随第四十二段推送（[`PUSH-SEGMENT-42.md`](../PUSH-SEGMENT-42.md)）；#107 与 S5 诊断已随第四十三段推送（[`PUSH-SEGMENT-43.md`](../PUSH-SEGMENT-43.md)） |
| [`m3-hir-fallback-survey.md`](m3-hir-fallback-survey.md) | 一般 C 的 IR 路径回退阻塞盘点（W2.1，只读实测）：与 `G-HIR-DUALTRACK` 同一张表（2,270 函数）的回退 1,580 形态分布（四组分列）、56 个拒绝点排名、两片 what-if 探针实测（字标量口径 +386、条件位无符号比较 +76，新翻转函数两轨字节差异 0）、按收益排序的 10 片切片清单（估行数 / 估堆 / 要点与风险）与每片开工口径、自举路径 `cc/cc.c` 视图、三个变体的自举堆峰值实测 | M3（Wave 2） | 已建（2026-12-21）；盘点部分只读、未改代码；探针已入库 `tools/hir_fallback_survey.py`（常态锁 `tests/hir_survey_tool.py`），入库版复现了盘点读数；**§十一 起是 W2.2 分片落地记录**——S1 字标量口径（红锁 `835112d` / 实现 `35fc66f`：IR 路径 690 → 1,076、翻转 386 = 目标值，回归锁 `tests/hir_word_scalar.py`）、S2 条件位无符号比较（红锁 `c121fbd` / 实现 `a744a32`：再 → 1,153、翻转 76 = 目标值，回归锁 `tests/hir_cond_unsigned.py`）与 S3 字符串字面量（红锁 `632c61b` / 实现 `79142dd`：再 → 1,349 / 2,271 = 59.4%、翻转 196；插队修复 #109（红锁 `60f8d1f` / 实现 `e9c5398`）与 S4 变参调用（红锁 `22c2577` / 修正 `062c0d4` / 实现 `4b0dbc4`：再 → 1,528 / 2,273 = 67.2%、翻转 177）、插队修复 #110（红锁 `212905f` / 实现 `b1170af`）记在同一节——§七原估 +177 标成上限，是估计不是上限；回归锁 `tests/hir_str_literal.py`；#105 / #106 回归锁换失败源）已落地；§十二 = S5 只读诊断与裁决（S5 并进 S6、顺序 S6 → S8 → S9 → S10、W4.1 先于 S6）；§十三 = 探针模型修正（不挡路的拒绝点登记表、`--relax` 按类软放行）、S1–S4 复核、S6–S10 重算（到 82.5%，到 95% 还差 284） |
| [`def-107-lex-escape-recon.md`](def-107-lex-escape-recon.md) | DEF-LEX-ESCAPE-01（矩阵 #107）只读盘点：字面量转义序列在两条编译路径上同错的范围表与修前实测、为什么门禁没报、仓库内影响面、修法 / 红锁 / 门禁设计；文末更正段（diffid 预判有误） | M3（Wave 2 插队） | 已建（2026-12-21）；修复已落地（红锁 `831c0f1` / 锁修正 `f1619a3` / 实现 `92937f5` / 基线前移 `85de545`） |
| [`heap-cliff-case-study.md`](heap-cliff-case-study.md) | 自举堆台阶案例（G-ALLOC-CLIFF 实例二，2026-12-21）：#107 净增 35 行抬约 30 万的归因——变体二分排除逻辑 / 位置 / 行数，字节级二分钉到输入字节数差 28 字节即翻转，相位探针定位到标签表倍增请求 294,912 卡在汇编前最大空闲洞两侧；读法与方法备忘（§五：变体测量的一等选项 `--src-root` / `--tag`）；对 W4.1 的含义 | M3（自举堆） | 已建（2026-12-21） |

| [`m3-m4-blueprint-audit-2026-12-23.md`](m3-m4-blueprint-audit-2026-12-23.md) | M3 / M4 蓝图完成审核（2026-12-23，HEAD `3d4cb58`）：M4 收官用户口径成立（M4-pending 14/14、Golden 130/130、L1/L2、X2/W4、全量 286/286、堆 31.75%、diffid 52/52+4/4+ASan0）；M3 三条退出闸门按默认 HIR + HIR 后端纯度成立；legacy/parser 164/424 残余另列 RFC-M4-06；旧审核页 §四 过时项已标注 | M3 / M4 | 已建（2026-12-23）；只读复核 + 既有门禁证据 |
| [`w22-remaining-reorder.md`](w22-remaining-reorder.md) | W2.2 剩余回退 B0：基线 2401 函数/IR 2282（95.0%）/回退 119–；S18 FLOAT 28（回退 91）、S19 AGGINIT 36（回退 55 / 2351/2406=97.7%）落地记录；§6.1 S20-0 复核 55 互斥去重表；非早退逐函数全事件、贪心边际、S18–S27 队列；MULLIT 取消 | M5 前段（W2.2） | 已建（2026-12-23）；S18/S19 已落地（S19 实现 `4e0910f`），S20-0 盘点停点 |
| [`mul-lit-chain-reassessment.md`](mul-lit-chain-reassessment.md) | W2.2-B0-2：mul-lit-chain 重评（当前树 119 回退 0 个该类；`mul_chain_cost<=12` 只是 legacy/HIR 同条件代码生成策略；`x*100` 实测 HIRFN=1 且两轨 `.trvo` 逐字节相同）；结论 MULLIT 关闭、S25 取消 | M5 前段（W2.2） | 已建（2026-12-23）；只读，≤50 行 |
| [`language-onboarding-contract.md`](language-onboarding-contract.md) | 多语言接入契约层与前端 SDK（Layer 1）：不建超级 IR/LIR、不改 HIR 41 节点；四层接入视角、I1–I5 契约、SDK 模块、HIR 方言标记、BASIC 参考前端、逐语言接入成本与执行顺序（150 行） | M6 / M7 规划（2026-12-23 用户决策） | 已建（2026-12-23，设计文档）；当前无 SDK/参考前端/方言代码，不改 HIR/ABI |
| [`hir-private-conventions.md`](hir-private-conventions.md) | **HIR 私有编码唯一权威表**（2026-12-24 原地升级，不新建第二份）：生产者/消费者/语义边界/断言列；冻结 `H_S_COPY.u.slot=1`、`H_BIN.sub=-1/-2/-9`、`H_S_STORE.sub=6` 等；`cc/hir.h` 单行指向 + `hir_dual`/`cpp_ir_dual` 约束锁；W5.2/W5.3 禁止复用，碰 `cc/hir.h`/`cc/hir.c` 须 RFC | M5/M6 边界 | 已升级（2026-12-24）；不改 HIR 41 节点 |
| [`hir-dialect.md`](hir-dialect.md) | HIR 方言标记契约（M6 规划）：`dialect` 字段、C/C++/Rust/未来方言编号、`hir_verify_dialect_*()` 附加校验、基础 T1–T12 不弱化、41 节点不变与验收锁 | M6 规划 | 已建（2026-12-23，设计文档）；当前 0 代码改动、无新节点 |
| [`l3-step-budget.md`](l3-step-budget.md) | L3 步数预算记录：60e9→75e9（S18 源码 +207 行）、S18 实测 62.34e9 / 余量 12.66e9（16.9%）；S19 实测 60.32e9 / 余量 14.68e9（19.57%，源码 +77 行）、VM 无固定硬上限但 900s 超时约 110e9、未来 100e9 评审线与 120e9 分段自举硬停线 | M5（持续） | 已建（2026-12-23）；当前预算 75e9 |
| [`s20-static-recon.md`](s20-static-recon.md) | S20-0 只读盘点 + S20-1/落地结果（2026-12-23）：互斥 55 表（真 static 7 含 main / enum-VLA 6 / STMT 9 / COMPLIT 9 / VOLATILE 5 / VARARG 4 / INCDEC 1 / OTHER 7 / complex 7）；STATIC 14 逐函数（7 static / 1 complex / 6 enum-VLA）；main 490 行/2,924 AST/3 static；**S20 落地 7/7、0 新节点/sub、回退 48、覆盖 98.00%、堆 32.01%、L3 60.32→61.04e9 步** | M5 前段（W2.2） | 已建（2026-12-23）；S20 已落地（`b440153`）；隔离全量 289/289 PASS（990.3 s） |
| [`s23-volatile-recon.md`](s23-volatile-recon.md) | S23-0 只读盘点（2026-12-23）：VOLATILE 5 目标全部在 `tests/matrix/type_qualifier.c`（`sh_volatile_local`/`sh_volatile_struct`/`addv`/`sh_const_volatile_ptr`/`sh_volatile_agg_read`）；阻塞=`hir_decl_stmt_ok#3/#5` + `hir_assign_stmt_ok#37`（volatile 标量/结构体未准入）；C11 合法形态、0 新节点/sub、不改 `cc/hir.h`/`cc/hir.c`；预期回退 30→25、IR 98.96% | M5 前段（W2.2） | 已建（2026-12-23）；**S23 已落地并全量通过**（红锁 `408def5` / 实现 `4b40ecf`）：5/5、24/0、`--red` 6/0、回退 30→25、IR 99.0%、堆 32.16%、L3 60.75e9 步；隔离全量 292/292 PASS 978.4 s |
| [`s24-vararg-recon.md`](s24-vararg-recon.md) | S24-0 只读盘点 + S24-1/落地结果（2026-12-23）：VARARG 4 变参定义（`cx_errorf`/`printf`/`ir_emit_line`/`lo_printf`）全部卡 `hbase` 变参闸门与 `va_list`/va 内建准入；复用既有 `H_VAARG`/`H_S_VASTART`/`H_S_VAEND`（0 新节点/0 新私有编码/不改 `cc/hir.h`/`cc/hir.c`） | M5 前段（W2.2） | 已建（2026-12-23）；**S24 已落地**（红锁 `a022a16` / 实现 `76a95bd`）：4/4、27/0、`--red` 7/0、全表 2,412 函数 / IR 2,391 = 99.1% / 回退 21、堆 32.35%、L3 61.18e9 步；隔离全量 293/293 PASS 955.0 s |
| [`s25-incdec-recon.md`](s25-incdec-recon.md) | S25-0 只读盘点 + S25-1/落地结果（2026-12-23）：INCDEC 1（`cc/cc.c:hirl_remap_slots` 的 `n->u.slot++`）卡 `hir_incdec_lv_ok#10` 点号成员基址只认 N_VAR；复用既有 `hir_dot_chain_ok`/H_MEMBER/H_INCDEC/H_S_EVAL（0 新节点/0 新私有编码/0 新函数/不改 `cc/hir.h`/`cc/hir.c`） | M5 前段（W2.2） | 已建（2026-12-23）；**S25 已落地**（红锁 `24734d0`+`1f0cadd` / 实现 `3698a4b`）：1/1、17/0、`--red` 4/0、全表 2,412 函数 / IR 2,392 = 99.2% / 回退 20、堆 32.27%、L3 61.19e9 步；隔离全量 294/294 PASS 962.2 s |
| [`s26-other-recon.md`](s26-other-recon.md) | S26-0 只读盘点 + S26-1/落地结果（2026-12-23）：OTHER 7（`33_bool`/`93_bitint`/`sh_bnd_static_negative_zero`/`sh_bitint_small`/`sh_multi_declarators`/`hv_const_ok`×2）全部卡准入/镜像缺口；0 新节点/0 新编码/不改 `cc/hir.h`/`cc/hir.c` | M5 前段（W2.2） | 已建（2026-12-23）；**S26 已落地**（红锁 `8706d0c`+`ae4f1d3` / 实现 `1b9bbd4`）：7/7、45/0、`--red` 10/0、全表 2,412 函数 / IR 2,399 = 99.5% / 回退 13、堆 32.44%、L3 59.20e9 步、1 例 `hir_dual` 改判；S26-5 隔离全量 295/295 PASS（`21c6da4`，869.5 s；首跑 7119c8c 1 FAIL 修正 C++ gate `_Bool` ++）；堆 32.44% 临界（距 33% 仅 0.56 点 < 单次 `add_label` 294,912 tryte，W5.2 前须先腾堆）；分母 2,406→2,412（S24 +6 helper） |
| [`s27-gate-closure.md`](s27-gate-closure.md) | S27 gate 0 只读收口（2026-12-23）：残余 13 = `_Complex` 7 + enum-VLA 6；`gate` 桶 0（S18 清 2 个 double 返回、S24 清 4 个变参定义）；无代码改动、无新增门禁 | M5 前段（W2.2） | 已建（2026-12-23）；只读收口；下一步 S28 enum-VLA 6 按红线评估 |
| [`s28-enum-vla-recon.md`](s28-enum-vla-recon.md) | S28-0 enum-VLA 6 只读盘点到停点（2026-12-23）：6 个 `cpp/c` 函数因 `int args[IR_MAXARGS]` 枚举常量维度被 `is_vla_decl_ahead`/`parse_vla_decl` 误标 VLA；A parser 定长化触 diffid 冻结基线、B VLA-HIR 超低风险/需专项；按红线不改码，出 RFC-M4-07 草案。**用户 2026-12-23 裁决：方案 B 否决、方案 A 暂缓至 RFC-M4-06 Phase 2 后、维持 13 边界** | M5 前段（W2.2） | 已建（2026-12-23）；无实现（停点）；13 残余回退诚实保留 |
| [`s29-phase2-heap-eval.md`](s29-phase2-heap-eval.md) | RFC-M4-06 Phase 2/3 Day1 只读堆释放评估（2026-12-23）：只读变体只存根 15 个纯 legacy 函数，自编译峰值 15,537,546 = 30.91%（释放 1.528 点/768,168 tryte，数值过 ≥1.5）；但 13 边界与 `TRV_HIR_EXPR=0` 双轨 oracle 依赖这些函数，按硬红线不执行 Phase 2/3，转 W4.1b（atom/标签表细块） | M5 前段（W2.2） | 已建（2026-12-23）；只读评估；下一步见 W4.1b 结果 |
| [`s29-w41b-heap-result.md`](s29-w41b-heap-result.md) | W4.1b 堆治理结果（2026-12-23）：atom 哈希/名字表与标签序表固定块视图、`newlbl` 复用 atom 名、RECF 视图惰性 slab + 拼接边拷边释放、atom 哈希增长 1.5×/0.8 负载；自举峰值 **14,984,109 / 50,266,112 = 29.81%**（S26 32.44%，−1,321,605 tryte / −2.63 点；33% 余 3.19 点；距 30% 余 0.19 点）；分母 2,412→2,420（+8 helper，IR 2,407 = 99.5%，回退 13 不变）；diffid 53/52/0 + 链接 4/4 + ASan 0 | M5 前段（W2.2/W5.2 前） | 已落（2026-12-23）；W4.1b 收口确认；字面 ≤30% 达、用户 2026-12-24 裁定实质 ≤28% 未达，转 W4.1c；隔离全量 296/296 PASS（1085.6 s，@ffc3be3） |

| [`w41c-progress.md`](w41c-progress.md) | W4.1c 分步实现记录（2026-12-24）：W4.1c-1 `caa4442` OFF_CHK32+标签哈希0.75 → 29.45%；W4.1c-2/3 `ddb1548` atom 名块池+3-tryte 索引 → **14,240,493=28.33%**（−1.121 点，累计 −1.48 点；距 ≤28% 差 165,982/0.33 点）；隔离全量 @ddb1548 **298/298 PASS（2782.6s）**；W4.1c-4 试验按统一视图裁决撤回 | M5 前段（W2.2，W4.1c） | W4.1c-2/3 已推；W4.1c 后续暂停待统一视图裁决 |
| [`s29-day1-phase23-eval.md`](s29-day1-phase23-eval.md) | Day1 只读评估（2026-12-24）：当前 29.81% 基线上仅存根 15 个纯 legacy 函数得峰值 28.85%（−0.96 点，低于 2 点门槛；旧 32.44% 基线同法 1.53 点）；生产删除仍被 13 边界/双轨 oracle + parser Typed-AST 重写（167 expr_type_adt / 473 Node* / 191 s_static·s_ival·fsem 行）阻断 | M5 前段（W2.2，Day1） | 已建；只读评估；不执行 Phase 2/3，转 W4.1c |
| [`s29-day1-w41c-eval.md`](s29-day1-w41c-eval.md) | Day1 只读评估（2026-12-24）：当前峰值相位 end write_trv2 / parse-lower 14.766M（29.38%）；≤28% 目标需再释放 909,598 tryte / 1.81 点；机会清单=atom 名块池 0.45–0.55M + 3-tryte 索引 ~0.162M + OFF_CHK32 ~0.167M + 标签哈希 0.75 ~0.037M（live 0.295M）+ token 段备选；实测 OFF_CHK32+标签哈希0.75 变体 14,803,263=29.45%（−0.36 点）；TypeCtx 早释放实测仅 0.093 点；组合预估 1.76–1.96 点（待实现实测）；推荐 W4.1c 分步实测 | M5 前段（W2.2，Day1） | 已建；只读评估；W5.2 实质门槛 ≤28% 未达 |

| [`memory-table-registry.md`](memory-table-registry.md) | Day1–2 统一内存视图只读盘点（2026-12-24）：固定 W4.1b 哈希 **`ffc3be3`**（初版 `4774957`；`f4f62d7` 为文档收口非代码）；逐表列生命周期/分配释放/增长/T_peak 同时 live/空洞窗口；第 6 行 legacy 0.96 同台比较；当前 28.33% 需再释放 165,982/0.33 点；token T_peak=0 非充分；硬卡 28.00% | M5 前段（W4.1c 前，Day1–2） | 已建；只读盘点 |
| [`heap-phase-probe-trace-design.md`](heap-phase-probe-trace-design.md) | `heap_phase_probe` 只读扩展设计（2026-12-24）：Phase Arena 按生命周期分阶段（非统一物理 arena）；`(live_bytes, high_water_bytes, frag_gap)` 三元组 + 轻量 alloc/realloc/free trace + 离线 Python 重放器（实现在 W4.1c 后/W4.1d）；路径×表×phase 归因 | M5 前段（W4.1d 设计） | 已建；只读设计，不改工具/分配器 |

| [`w41d-hole-match-recon.md`](w41d-hole-match-recon.md) | W4.1d-1 精确洞匹配只读诊断（2026-12-24）：73,746 请求瞬间 `maxhole=70,614`（不是更晚的 125,001）；前邻 `SYM.FNS` 73,746 活块、后邻 atom 名块 2,205；官方 165,982 缺口 = parse 76,522 + postasm 89,460；B（FNS/RLX 1.5×）=28.17%、B2（+token2048）=28.07%、B3（+stream32K）=**28.05%**（仍差 25,537）；B4 预分配标签/RLX 块未测；D 不适用、E 暂缓；未改代码 | W4.1d | 已建；停手待裁决 |
| [`s22-complit-recon.md`](s22-complit-recon.md) | S22-0 只读盘点（2026-12-23）：COMPLIT 9 目标（6 corpus + `sh_compound_literal`/`sh_static_param`/`sh_qualified_array_param`）全部卡 `N_COMPOUND` / `N_ADDR`（`hir_decl_stmt_ok#16`、`hir_expr_tree#63/#31`）；C99/C11 合法形态、无设计性回退；拟复用既有 `H_FRAME`+`H_S_STORE sub=2..5` 并登记 2 个私有编码 `H_BIN sub=-9`/`H_S_STORE sub=6`（0 新 HIR 节点、不改 `cc/hir.c`） | M5 前段（W2.2） | 已建（2026-12-23）；**S22 已落地**（红锁 `b017a05` / 实现 `16a5960`）：9/9、36/0、`--red` 6/0、回退 39→30、IR 98.8%、堆 32.27%、L3 60.75e9 步；`sret_compound` 1 例改判；隔离全量 291/291 PASS（943.9 s） |
| [`s21-stmt-recon.md`](s21-stmt-recon.md) | S21-0 只读盘点 + what-if 探针（2026-12-23）：STMT 9 目标（`hir_tree_ok#13`；3 个 `parse_suffixes` TU 副本 + `rl_fc`/`pp_process`/`parse_decl`/`parse_decl_simple_adt`/`struct_def_semi`/`parse_program`）全为 goto/具名标签；复用既有 `H_S_GOTO`/`H_S_TAG`，0 新节点/sub，不改 `cc/hir.c`；临时探针已验证 9/9 翻转、目标 TU 两轨字节相同、8 形态 exit 一致；预期回退 48→39 / IR 98.38% | M5 前段（W2.2） | 已建（2026-12-23）；**S21 已落地**（红锁 `c4a4b82` / 实现 `c874254`）：9/9、28/0、`--red` 6/0、回退 48→39、IR 98.4%、堆 32.14%、L3 61.79e9 步；隔离全量 290/290 PASS（966.1 s） |
| [`s19-agginit-recon.md`](s19-agginit-recon.md) | S19-0 AGGINIT 43 只读盘点：36 solo 真 AGGINIT（既有节点可做、无需新节点/RFC）+ 5 compound literal（另 COMPLIT，归 S22）+ `cc/cc.c:main`（另 STATIC，归 S20）+ 1 `_Complex` 边界；S19-1 逐函数确认 36/36；§七 S19 落地结果（回退 55/2406，73/0，0 新节点） | M5 前段（W2.2） | 已建（2026-12-23）；S19 已落地（红锁 `765fdf0` / 实现 `4e0910f`） |

硬门禁的总索引在 [`docs/hard-gates.md`](../hard-gates.md)；图与门禁互相引用，改一处两处同步。

## 建图口径（M4 / M5）

先最小够用，后按特性增量补，不一次性画重：M4 先搭 C23 阶段分布、ABI 边界、musl 边界的骨架，各关键字 / 属性的生命周期不变量
随对应特性落地逐条补入；M5 先搭模板实例化、重载决议、RAII / 异常，命名修饰与概念约束随对应特性落地补齐。
每建一个骨架同时建它的未完成清单，清单清零才算该里程碑的图建完。
