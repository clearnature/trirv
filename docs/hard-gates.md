# 硬门禁总索引（hard-gates）


> **ADR-01 v2 字长修订注记（2026-12-29）**：XLEN 已由 45 trit 冻结为 **40 trit**（tryte/word 9→8、MOD 3^45→3^40、TF40→TF40 重推），冻结参数表与影响面盘点见 `docs/ADR-01-v2-trit40.md`、`docs/trit40-inventory.md`。本文中 45-trit / 9 tryte / 3^45 等表述属 trit-45 时期历史叙述，暂不改写；凡涉及现行参数处一律以 ADR-01 v2 为准。

每个硬门禁归位到它所在的里程碑，这里是总索引。格式统一：**编号、名称、触发条件、验收标准、负责批次**，外加状态和
双向链接（本页 ↔ 所在阶段的文档）。图在 [`docs/arch/`](arch/README.md)，逐条不变量在 [`INVARIANTS.md`](INVARIANTS.md)；
改一处，三处同步（三对应）。

状态取值：**未开始 / 进行中 / 已落地 / 待裁决**。「已落地」的意思是验收标准每一条都有实测记录，不是「代码写了」。

## 门禁使用口径（唯一真值；2026-12-24 用户裁决，当日二次修订：**全量只在里程碑跑**）

**只认仓内文件**：口头 / 记忆里的裁决（包括**无落文的 2026-12-21「极简口径」**）一律无效；以后变更门禁口径，必须随提交改本表与 `.githooks/`（文档与钩子同步改，不允许继续打架）。

| 档 | 何时 | 跑什么 | 入口 |
|---|---|---|---|
| 日常提交 | 每笔 commit | `cc/` 或工具面变动 → `--fast`（定向 + 锁）；纯文档 → 跳过；赶进度 `git commit --no-verify`，代码放本地 / 暂存区 | `.githooks/pre-commit`（可 `--no-verify`） |
| 推送（含 `origin/cpp-frontend`） | 日常推送 / 中间合入 | **不跑全量**（钩子只打提示后放行；编译检查即可） | `.githooks/pre-push` |
| 里程碑收口 | 里程碑验收时手跑 | **全量跑 1 次（当前 311 套，以运行输出为准；默认 `JOBS=16`；`w41_streaming_memory.py`、`w41d_phase_arena.py` 为 EXCLUSIVE 串行尾——是「并行全量 + 串行尾」，不是整体独占串行）** | `TRV_GATE_FULL=1 sh tools/ci_local.sh`（或 `TRV_GATE_FULL=1 git push` 让钩子代跑） |

- **二次修订（2026-12-24，用户裁决）**：原「推 `origin/cpp-frontend` 含 `cc/` 变更 → pre-push 全量」取消。历史实测（2026-12-24）热缓存全量 **299 套 1601.3s**——热缓存只省构建（`_build_cache` 内容哈希），省不了 VM 执行：L3 自编译 573s + 自举堆 551s + W4.1 插桩自编译 499s（各 63.6e9 VM 步 @ ~115 MIPS）；每次推送都付 27 分钟严重拖慢进度。
- **当前实测（2026-12-27，ASan 优化批后）**：`gate_fast` 三档：`--quick` 16s、默认 **148s**、`--full` 同量级；全量套数随提交变化（Tier 0 契约锁入库后为 310 套），以运行输出为准。
- `ADR-58` 的 impact 分流（`tests/gate_impact.py`：纯测试脚本单文件变更 → `--only` 该脚本）保留，属于 pre-commit 档的下沉。
- **Tier 状态如实标注（2026-12-27，L1a-4/5 落地后）**：`--tier 0/1/2` 三层运行器**已建**（`tests/run_all_tests.py`，契约由 `tests/tier0_lock.py` 机检）：
  `Tier 0` = 14 套宿主静态/契约锁（实测 14/0、19.6s）；
  `Tier 1` = **全集 − 9 项显式排除集**（302 套；warm 实测 302/0、109.7s，冷缓存含 `hir_general_c`/`hir_survey_tool` 波动落在 2–5min 带；排除集每项带理由：selfhost_l3/selfhost_heap/w41_streaming/w41d_phase_arena/lsan_audit/cc_deep/cc_deep_heavy/tools/adiff.py/mdiff.py）；
  `Tier 2` = 全集（单真源：与 `TRV_GATE_FULL=1 ci_local.sh` 同一清单 + EXCLUSIVE 串行尾，无第二份枚举）。
  未接 pre-commit（L1a-3 按 D7 暂缓）。`cc_host` 已是现状（`build_host_cc` + M4-1a 矩阵）。
  `tools/gate_fast.sh` 的 `--quick/默认/--full`（实测 16s/148s/146s+）是独立快车道（映射已裁决，见下一条 L1a-3 与 [`arch/gate-tier-mapping.md`](arch/gate-tier-mapping.md)）。
- **L1a-3 三层映射裁决（2026-12-27，详见 [`arch/gate-tier-mapping.md`](arch/gate-tier-mapping.md)）**：
  ① pre-commit **不下沉**为 `--tier 0`——`--fast`（288 套）⊇ Tier 0（14 套）已机检成立，下沉 = 削弱；gate_impact 分流保留。
  ② gate_fast 与 Tier **双入口保留不合并**：gate_fast = 编译器行为快车道（构建 + diffid + heap + 格式门），Tier 0 = 纯静态锁机检层（无构建），判据正交。
  ③ pre-push **维持不挂门禁**（2026-12-24 裁决不变）；可选建议（未实施）：挂 `--tier 1` 作推送前安全网（warm ~110s / 冷 ≤5min）待单独批准。
  ④ CI 不变（ci.yml `--fast` ⊇ Tier 0 天然覆盖）。
- **套数对账（308→310→311）**：`m4-1b-tier0-recon.md` 的 308 口径后新增 `lsan_audit.py`（`faff1bd`，LSan 台账审计）与 `tier0_lock.py`（`169ccf5`，Tier 契约锁）；本批再增 `g1_cache_lock.py`（缓存正确性锁）→ **311**。套数随提交变化，以运行输出为准。
- 全量可审计：全输出落 `tmp/push-full-<时间>.log`，套数 / 秒数可回查（2026-12-19 用户裁决）。

## 状态一览

| 编号 | 名称 | 里程碑 | 状态 | 验收记录 |
|---|---|---|---|---|
| G-M3-1 | 优化 Pass 自噬校验 | M3 | **空链插入点 + 前后独立校验已落地（W2.4，2026-12-22）**：`rec_concat_blocks` 后 `hir_pass_gate` 先跑 `HIRV_DG_PASS_PRE`、再进空 `hir_pass_chain`、再跑 `HIRV_DG_PASS_POST`（两遍 S2-CONCAT 层 1+层 2；非 CLOSED 打印 pre/post-check failed 并中止、不写产物；`TRV_VERIFY=strict` 照旧 exit 4）；`tests/hir_pass_gate_lock.py` 7/0（`--red` 8/0，注入假 Pass 把首记录写成 type_src=NONE → post 必拒且无产物）；`cc_hir_verify_lock.py` 34/0；无 Pass 产物恒等：diffid 52/52 + 最终链接 4/4、ASan/UBSan 0，L3 固定点 PASS | `tests/hir_pass_gate_lock.py`；`tests/cc_hir_verify_lock.py` E 组；`docs/arch/m3-optimization-pass.md` |
| G-M3-2 | HIR 校验器层 1 + 层 2 | M3 | **两层 + 阶段分流已落地（A12 + A13 + A15，2026-12-11）**：层 1 五类判据、层 2 三类判据（帧下界 / 标签定义唯一 / 本地标签可解析）+ 尾段整程序校验调用点；**`RecBlock` 五档阶段 + 层 2 按常量分流（1d 达标：`frame=0` 不作违规判据、普通块不跑层 2、S0 块级、S2 给块、S3 校验四类负例各一）**；`TRV_HIR_SELFTEST=1` 自检 9+12+16 项；**A16 已把层 1 改表驱动（`REC_SPEC[]` 6 行 + 用例由表生成 + 条数独立重算）** | `tests/cc_hir_verify_lock.py` E/F 组；`tests/cc_hir_spec_lock.py`；架构页 §二 §四 |
| G-M3-3 | 定长表 | M3 | **已收口**（形参三张表 + VOLP + TRVO 导入形参表 + ALND 四张逐表机检齐；ALND 2026-12-11 由 `if(NALND<256)` 静默丢条改堆上翻容 + 峰值探针） | [`INVARIANTS.md`](INVARIANTS.md) G-1 表；`tests/cc_alnd.py`；ADR-55 |
| G-M3-4 | 叶子字段视图 | M3 | 已落地（`6df1b58`；批 2 `6d34fee` 重过一遍）；位置决策已合成一处（锁 L12） | ADR-52 §七（含验收后的更正）、§八 |
| G-M4-1 | 浮点折叠一致 | M4 | **已转 M3（2026-12-14 裁决；M4 14 项之外）**：验收归属 M3 F1/F4（见 `M3-M4-PARALLEL.md`）；M4 侧浮点数据流/多列证据见 `docs/arch/m4-float-dataflow.md` | ——（M4 不销项；转 M3） |
| G-M4-2 | 调用签名匹配 | M4 | **已转 M3（2026-12-14 裁决；M4 14 项之外）**：T7 `tests/cc_hir_f4_lock.py` 25/0 | 转 M3；W3.8 `tests/matrix/abi_callconv.c` 10 形状补代表 |
| G-M4-3 | `.trvo` 解码一致 | M4 | **已转 M3（2026-12-14 裁决；M4 14 项之外）**：M3 F4；`tests/cc_trvo_link.py` 57/0 + `tests/trvo_e2e.py` 36/0 | 转 M3 |
| G-M4-4 | ABI 边界图 + 校验 | M4 | **已落地（W3.8，2026-12-23；C++ 当前子集）**：独立页 `docs/arch/abi-boundary.md` 五条边界与 STD-TRV-ABI-01/`abi.json` 对齐；`tests/abi_lock.py` 40/0、`tests/cc_hir_f4_lock.py` 25/0、`tests/matrix/abi_callconv.c` 10 形状、`tests/t2b3_vroot.py` 45/0、`tests/debug_info_boundary_lock.py` 6/0；EH 展开 ABI 按 RFC-M4-01 路径 B 在 `M4-pending.md` §待做（M5） | `tests/abi_lock.py`；`tests/matrix/`；`docs/arch/abi-boundary.md` |
| G-M5-1 | 模板实例化后 HIR 合法性 | M5 | 未开始 | —— |
| G-M5-2 | 模板实例化内存上限 | M5 | 未开始 | —— |
| G-M5-3 | 异常安全校验 | M5 | 未开始 | —— |
| G-M5-4 | ODR / 命名修饰唯一 | M5 | 未开始 | —— |
| G-ISA-PORT | ISA 规范 × trirv_cc 移植覆盖对账 | **已收口（2026-12-11）** | **完成**（`LOCK-ITAB-01` + `FIX-REGNAME-01`；`FIX-ISA-PORT-02a` 补 `AUIPC` 1 + A 扩展 9（35→25）、`02b` 补 F 算术 10 + 比较 6（25→9）、`02c` 补 F 访存 4 + 转换 3（9→2）并加**运行时端到端**（23 条 F 在 Python VM 上真跑）、`02d` 加能力闭合锁（VM−ITAB−特判 **恰等于**豁免集）；豁免只剩 PRIV `MRET`/`WFI` 2 条永久项——**锁绿 = 能力补齐**，两个口径合一） | `tests/cc_tpack.py`；`tests/cc_itab_lock.py`（G 02a 字段 / H F 寄存器面 / I 02b / J 02c / K 运行时 / L 闭合）；对账与豁免清单 [`arch/isa-port-audit.md`](arch/isa-port-audit.md) |
| G-M3-5 | 校验不可绕过（变更后验证钩子 + 三条锁） | M3 | **已落地 A14**（入口三参 `hir_verify_stage(对象,期望阶段,DiagSink*)` + `MUTATOR_REGISTRY[]` + 三处接线；5a/b/c 机检 = `tests/cc_hir_verify_lock.py`；A12/A13 已把两层接成真检查，`HIR_UNIMPL` 归零；A15 起登记表/调用点阶段字面量统一为 `HIR_S1_ORD`） | `tests/cc_hir_verify_lock.py`；架构页 §三 |
| G-MEM-1 | 所有权登记与冲突访问检测（伞条目） | 持续（M3 起） | **已落地**（登记表 + `O-1a`/`O-1b` + `O-1c` 三条子门禁全绿；`O-1c` 是报告器，不进 strict） | —— |
| G-MEM-2 | `O-1a` 所有权登记完整性 | 持续 | **已落地**（`tests/cc_ownership_lock.py` A 组，11 组双向对账） | —— |
| G-MEM-3 | `O-1b` 借用不越界 | 持续 | **已落地**（同锁 B 组，静态形态 + ASan 兜底设施核验） | —— |
| G-MEM-4 | `O-1c` 冲突访问检测（HIR 层 3） | M3-3d-2 | **已落地**（`tests/cc_hir_l3.py` 21 项 + 矩阵 12 例；窄口径，开关默认关，**永不 REJECT**） | —— |
| G-PARSE-1 | 同一声明里混写对象/函数声明符按 PARTIAL 处理（DEF-DECL-MIX-01） | 批 3（2026-12-11） | **已落地**（`tests/cc_decl_mix.py`：矩阵 + VM 实跑 + 4 例变异红自证；合法 C 不再被明拒） | 架构页 `arch/m3-pipeline.md`「声明符解析路径」；不变量 I-14 |
| G-PARSE-2 | 文件作用域复合字面量真落地（DEF-GLOB-CL-01） | 批 4（2026-12-11） | **已落地**（`tests/cc_gcl.py` 48/0、`--red` 56/0：七个形态 + c-testsuite 00149/00150 VM 实跑 + 反面形态 + 跨单元 + 变异红自证；结构锁按 `ct=expr_type_adt(init)` 选复合字面量自身 Type*，并保留 B4.5-a 的 `cxinit` 传播） | 架构页 `arch/m3-pipeline.md`「文件作用域复合字面量下降路径」；不变量 I-15 |
| G-FLOAT-PARSE | 浮点字面量：host/guest 同一份精确换算内核（DEF-FPARSE-01） | B4.5-0′（2026-12-13） | **已落地**（`tests/cc_fparse_edge.py` 69/0 + `declit_unit.py` 12/0 + `cc_include_dotdot.py` 13/0；`--red` 19 个变异全命中；基线真红） | 本页「持续：浮点字面量同构锁」；不变量 I-18 |
| G-FLOAT-STATIC-INIT | 静态浮点初值按叶子目标类型求值（DEF-FLOAT-STATIC-INIT-01） | B4.5-a（2026-12-13） | **已落地**（`cc_fstatic_init.py` 142/0、`--red` 8/8；基线 15/123；锁外扫掠 396 无不符；矩阵 109/0；主树 fast 213/213；冷缓存全量 233/233 PASS，strict oracle 自动串行重试后通过） | 本页「持续：静态浮点初值」；不变量 I-31；架构页 `arch/aggregate-init-engine.md` |
| G-INT-LIT-RANGE | 整数字面量在乘加前按 45-trit 字域拒绝（DEF-INT-LIT-01） | M4 前独立缺陷子批（2026-12-13） | **已落地**（`tests/cc_int_lit.py` 28/0、`--red` 32/0；boundary.c 新增 46-trit @reject；模块矩阵 111/0；3^44 与 12^19 可接受，3^45 与 12^20 拒绝） | 不变量 I-32；`tests/matrix/boundary.c`；持续：整数字面量范围 |
| G-COND-TYPE | 条件表达式结果类型为两臂整数提升后的常用算术转换（DEF-COND-TYPE-01） | M4 前独立缺陷子批（2026-12-13） | **已落地**（`tests/cc_cond_type.py` 12/0、`--red` 16/0；基线 6/12；cond_expr 模块 3 正例 + 3 边界，矩阵 123/0） | 不变量 I-33；`tests/matrix/cond_expr.c`；持续：条件表达式结果类型 |
| G-CMP-TYPE | 比较 / 逻辑运算结果类型恒为 int（DEF-FCMP-TYPE-01） | M4 前独立缺陷子批（2026-12-13） | **已落地**（`tests/cc_cmp_type.py` 14/0、`--red` 18/0；基线 4/14；cmp_expr 模块 3 正例 + 3 边界，矩阵 129/0） | 不变量 I-34；`tests/matrix/cmp_expr.c`；持续：比较与逻辑结果类型 |
| G-F2BOOL | 浮点值转 `_Bool` 按非零即真（DEF-F2BOOL-CAST-01） | M4 前独立缺陷子批（2026-12-13） | **已落地**（`tests/cc_f2bool.py` 17/0、`--red` 21/0；基线 6/17；bool_conv 模块 3 正例 + 3 边界，矩阵 135/0） | 不变量 I-35；`tests/matrix/bool_conv.c`；持续：浮点转 Bool |
| G-COMPOUND-AGG | 聚合体左值的复合赋值必须拒绝（DEF-COMPOUND-AGG-01） | M4 前独立缺陷子批（2026-12-13） | **已落地**（`tests/cc_compound_agg.py` 19/0、`--red` 22/0；基线 8/18；boundary.c 增 3 个 @reject，矩阵 135/0；同批收尾修 `_Complex` 载体误拒——`type_is_complex_t` 排除） | 不变量 I-36；`tests/matrix/boundary.c`；持续：复合赋值左值 |
| G-B4E-CONTRACT | 浮点契约：标量整浮转换全路径 + 保留项逐条（B4-e / DEF-FNEG-CONTEXT-01） | B4-e（2026-12-14） | **已落地**（`tests/cc_b4e_contract.py` 43/0、`--red` 6/6；基线红锁 22/43，含已知签名函数指针整数实参的静默错传；`float_guard` 收缩后 60/60；实参/返回/三目转换与 `&&`/`||` 每侧真值；保留项按 C 约束 / 实现边界分列） | [`B4E-CONTRACT.md`](B4E-CONTRACT.md)、不变量 I-37；持续：浮点契约 |
| G-CONV-MATRIX | 转换矩阵：同一转换在运行期 / 常量折叠 / 静态初值三条路径同值 | M3 F1（2026-12-14） | **已落地**（`02c01cd`：基线 49/7 → 默认与 `--baseline` 均 56/0，四条缺陷族登记清空；L3 固定点 PASS；`b5df625` 判据单一实现：`conv_classify` 定义 1 次 + `float_conv_ok` 纯委托由标准锁 L13 机检，产物与基线逐字节相同） | `tests/cc_conv_matrix.py`；不变量 I-38 |
| G-HEAP-BUDGET | Wave 4 并行期堆预算：单线 ≤1.5M（M4-04）/ ≤0.8M（M3-06），50% 硬红线，S3 前 48.5% 暂停带 | Wave 4（2026-12-14） | **进行中**（基线 46.7% = 23,454,531；每条线独立实测入账本；超过预算不合流；**2026-12-17 S3 合流实测 21,499,596 = 42.77%**，≤48.5% 与 ≤49% 暂停带均满足） | `tests/selfhost_heap.py`；不变量 I-39；S3 合流笔 |
| G-NOT-VACUOUS | 防真空：双轨对比 / 变异对照 / 新增覆盖必须先证明「两边都真的执行过」，否则结论不计入验收 | 持续（2026-12-14 用户裁决） | **已落地**（`hir_dual` 87/0 含 43 条启用断言；本轮实例：06b–06e 双轨因 `N_BLOCK` 谓词空转、按假绿处理，`d3ce8a7` 修复后才有效） | `tests/hir_dual.py`；`TRV_HIR_EXPR_STATS`；本页「持续：防真空」 |
| G-SCOPE-TIMING | 作用域时机：依赖作用域信息的谓词 / 钩子 / 判定必须与作用域切换同步，否则按假绿处理 | 持续（2026-12-14 用户裁决） | **已落地**（F2-b 第二片 `ir=0` 实例：钩子在 `N_BLOCK` 之前跑，`findloc` 看不见块作用域局部；`1dbf224` 切 `CUR_SCOPE` 后有效） | `tests/hir_dual.py` 的块内局部用例；本页「持续：作用域时机」 |
| G-ALLOC-CLIFF | 分配悬崖：>64KB 的单次 `malloc`/`calloc`/`realloc` 先评估（请求 vs 最大空闲块、可否分块）；必须整块的由 `heap_phase_probe` 记录首次适配失败事件；禁止依赖「刚好的空洞」 | 持续（2026-12-15 用户裁决） | **已落地**（`tools/heap_phase_probe.py` 增最大空闲块读数与大请求站点表；实例：F3-a 第四片 `write_trv2` 流缓冲请求 917,048 跨过约 913k 的空闲块 → brk +917,073，改 64KB 分块写后 49.93% → 48.11%；HEAD `fc1cfb3` 排查 20 个站点 / 115 次事件 / 66 次 brk 增长；实例二 2026-12-21：#107 的标签表倍增请求 294,912 卡在汇编前最大空闲洞两侧，输入字节数差 28 字节即翻转约 30 万，46.5% → 47.1%） | 本页「持续：分配悬崖」；不变量 I-40；[`arch/f3a-heap-account.md`](arch/f3a-heap-account.md)、[`arch/heap-cliff-case-study.md`](arch/heap-cliff-case-study.md) |
| G-BRK-MONOTONIC | guest `brk` 只增不减：先占后放的优化策略一律无效；降堆必须在「峰值前发生的分配请求」上做——减少请求量或改变请求大小 | 持续（2026-12-15 用户裁决） | **已落地**（`docs/arch/heap-slim-audit.md` §八；A1/A2 两项 A 级尝试实测不降峰值并回滚：24,248,880 / 24,244,803 vs 基线 24,243,282；与 G-ALLOC-CLIFF 的分工见本页「持续：brk 单调」） | 本页「持续：brk 单调」；不变量 I-41；[`arch/heap-slim-audit.md`](arch/heap-slim-audit.md) |
| G-ASM-FIXPOINT | 汇编布局定点与同坐标判距 | M3.5 | 已落地（DEF-RELAX-01） | [架构页](arch/asm-fixpoint.md)、I-29、账本 116 |
| G-TRAMPO-LO | 压缩 TRV2 跳板低段可重写 | M3.5 | 已落地（DEF-TRAMPO-LO-01；T6–T8 + M3） | `cc_trampo.py`、I-30、`ARCH-TRAMPO-PREFLIGHT.md`、账本 117 |
| G-DIFFID | 差分恒等（两层 + ASan/UBSan 列，接受数有下限） | M2-3b 起每批 | **已落地**（`tools/diffid.py`：rc 0/1/2；故障注入 9/9；基线 2026-12-13 由 `2e3241b` → `789253c` → `4347419` → `a96d2db` → `bc25c21`；2026-12-14 因窄化收敛（M3-04）前移到 `304ee8e`（对象 43 同/5 异、链接 2/2、ASan 0；5 个变化输入都含窄化站点，无站点者逐字节不变）；2026-12-18 由孤儿 `304ee8e` 重指到同内容提交 `494443b`（迁移对照 49/49 + 4/4 全同、ASan 0）；2026-12-21 因 DEF-LEX-ESCAPE-01（#107）前移到 `92937f5`（对象 50 同 / 2 异、链接 3 同 / 1 异、ASan 0；两个变化输入的差异恰为修复面；前移后 52/52 + 4/4）；基线文件清单同日起由 `base_files()` 在基线提交上现算；迁移证据见本节末） | 本页「持续：差分恒等」；2026-12-24 因 W4.1d A-2 enum-VLA 前移 92937f5 → `72c1bc1`（旧基线对照：对象 50 同/2 异 = cpp_ir_expr.c、cpp_ir_stmt.c，链接 4/4 同，ASan 0；前移后 52/52 + 4/4 + ASan 0） |
| G-HIR-DUALTRACK | 一般 C 双轨常态门禁：编译器自身源码与语料在 `TRV_HIR_EXPR=0` / `=1` 两轨上 0 崩、0 错编、`HIRFB` 归零、覆盖率棘轮 | 持续（Wave 1 W1.6，2026-12-20 六波次计划） | **已落地**（`tests/hir_general_c.py` 241/0、`--red` 6/0；扫掠 128 份、模式 0 可编 114 份 / 2,273 函数（2026-12-21 W2.2-S4 之后）：两轨逐字节相同 113 + 白名单内差异 1、IR 路径 1,528 = 67.2%、HIRFB 0、棘轮下限 67.1%；快车道 + 全量车道，约 70 秒） | 本页「持续：一般 C 双轨常态门禁」；[审核页](arch/m3-m4-completion-audit.md) §十一 W1.6 |
| G-SCRIPT-PATHS | 测试脚本路径纪律：仓库内的脚本不往仓库外写文件——草稿落仓库 `tmp/`（变体测量落变体树自己的 `tmp/`）、命令行与落位路径不带 `../` | 持续（2026-12-21 用户裁决）；**纪律，不是一票否决点** | **已落地**（`tests/test_script_paths.py`：修前 5 PASS / 11 FAIL → 修后 16 / 0，`--red` 十二注入 12 / 12；快车道 + 全量车道，约 2 秒；一处钉——`tests/_bootstrap.py` 把 `tempfile` 与 `TMPDIR` 钉到 `tmp/sys_tmp/`，187 处不带 `dir=` 的调用点一行没动） | 本页「持续：测试脚本路径纪律」；[案例页 §五](arch/heap-cliff-case-study.md) |

## M3

M3 完成前必须补齐的四样（用户 2026-12-10 裁决）：HIR 校验器层 1 + 层 2（G-M3-2）、定长表改造（G-M3-3）、
叶子字段视图（G-M3-4）、优化 Pass 插入点图（G-M3-1 的前置）。

### G-M3-1 优化 Pass 自噬校验

- **触发条件**：任何优化 Pass 落地或启用；现有的窥孔原型（`TRV_PEEP`）转正；Pass 链从空变成非空。
- **验收标准**：
  1. Pass 前一遍与后一遍记录流校验都是 `TRI_CLOSED`（依赖 G-M3-2）。
  2. 不启用 Pass 时产物逐字节不变：差分恒等 + L3 固定点。
  3. 启用 Pass 后：新编译器自编译产物 == 宿主编译器编同一输入的产物；L3 三阶段固定点成立；语料对拍全绿。
  4. 能红自证：注入一个会弄坏记录流的假 Pass，前 / 后校验必须报出。
- **负责批次**：W2.4（2026-12-22）；前置 = 插入点图（[`arch/m3-optimization-pass.md`](arch/m3-optimization-pass.md)）+ G-M3-2。
- **状态**：空 Pass 链的插入点与前后两道独立校验已落地；首个真实优化 Pass 落地/启用时仍须补本门的第 3 条（自编译产物 / L3 三阶段 / 语料对拍）。不变量 H-6。

### G-M3-2 HIR 校验器层 1 + 层 2

- **触发条件**：M3-3c 开工；其后每次改 Lower 的发射逻辑。
- **验收标准**：
  1. 接口与 [`INVARIANTS.md`](INVARIANTS.md)「HIR 校验器接口」一节逐字一致（签名、三个返回值）。
  1b. 层 1 的类型输入按裁决六执行（丙）：每条记录带四值类型来源标记（NONE / ADT / TEMP / NA），NONE 即拒；
     编码放第 38 个 trit，记录仍 9-tryte。落地要点见 [`arch/m3-pipeline.md`](arch/m3-pipeline.md)
     「四值标记与 TEMP 判定依据」。调用签名校验用的 `type_compatible` /
     `type_struct_same` 已有白盒单测（各 3 正 3 反）。
  1c. 若 DEF-TRVO-PARAM-01 届时未修：账本记「层 1 的调用签名校验暂不覆盖 TRVO 边界」，不阻塞本门禁。
  1d. 层 2 按 `RecBlock` 阶段分流（S0 / **S1a 函数块** / **S1b 普通块** / S2 拼接 / S3 编码，见
      [`arch/hir-verify-infrastructure.md`](arch/hir-verify-infrastructure.md) §二）：**`frame=0` 不得单独作为违规判据**
      （普通块恒 0 是正常态）；对普通块跑层 2、对未封块跑块级校验、对已拼接对象跑块级层 2、对已释放对象跑校验，
      **四类都必须被拒**（A15 落地：`HIR_STAGE_SELFTEST` 四类负例各一 + 锁 F 组）。
      **S1a 内部再分**：`frame>0` 才校帧内偏移，`frame=-1`（已封块无栈帧）跳过偏移校验且不记 PARTIAL，
      `frame=0`（未算出）记 PARTIAL。
      **判据来源**：块归属位 `RecBlock.isfn`（`rec_block_end`→0 / `rec_block_end_keep`→1，平移随结构走），
      **不许拿 `frame` 反推阶段**——`isfn` 缺失时 S1a/S1b 只能靠 `frame==0` 反推，正是本条上半句禁止的写法。
  1e. `REC_SPEC[]` 表进锁（**A16 已落地**）：表每条约束双向自证——违规记录必须被拒、合法记录必须
      `TRI_CLOSED`、**把该条允许集合缩空（测试副本）后必须全拒**（证明层 1 真在读表，而不是留着旧 if）。
      表与校验器不一致即红；层 1 不许出现表里未登记的 kind/tsrc 组合判定。
      **附加口径（A16 实测得出的教训）**：「自检 FAIL」只抓得到语义型错误；**删一行 / 把枚举退回固定
      条数这类覆盖面缩水，自检自己仍然全绿**——所以用例条数必须由锁按同一张表**独立重算**并与 C 侧
      运行时枚举值对齐（当前 25），偏离即红。只验「是否 FAIL」等于漏掉「悄悄少测一半」。
  2. 层 1（记录级）：每条记录有 kind、kind 合法、字段自洽——对自举输入与全量语料 0 条 `TRI_REJECT`。
  3. 层 2（函数级）：标签定义唯一、引用可解析；帧槽下标在帧内——同上。
  4. 校验器不消费 `rec_text`（不变量 H-4）。
  5. 对产物零影响：差分恒等 + L3 固定点。
  6. 能红自证：逐类注入坏记录（坏 kind、越界寄存器号、重复标签、悬空引用、越界帧槽），每类都被报出。
- **负责批次**：M3-3c。用户裁决五定的顺序：六项缺陷批 2 → DEF-TRVO-PARAM-01 → M3-3c → 批 3–4（此前的约束是排在批 2 之前，以裁决五为准）。
  M3-3c 内部顺序按 ADR-54：`A14`（钩子 + 锁，先定接口）→ `A12`（层 1）→ `A13`（层 2）→ `A15`（阶段分流）→ `A16`（规格表）。
- **状态**：设计已定稿，实现未开始。不变量 H-1、H-3、H-4、H-5、H-9。开工前三项已定案（四值 `type_src` / `RecBlock.frame` /
  尾段整程序校验；见 [`arch/m3-pipeline.md`](arch/m3-pipeline.md)「四值标记与 TEMP 判定依据」与待定 2、3）。

### G-M3-5 校验不可绕过（变更后验证钩子）

- **触发条件**：新增 mutator（任何改记录流的函数：变换 / 优化 / 重映射 / 窥孔）；新增校验层；改校验开关语义。
- **验收标准（三条锁逐条编号，实现时按 a/b/c 对齐，不许合并成「三条锁」四个字）**：
  1. **`G-M3-5a`（mutator 必调）**：唯一入口 `hir_verify_stage(对象, 期望阶段, DiagSink*)` 存在；
     `MUTATOR_REGISTRY[]` 名单内每个函数在**返回前**调用它；漏调即 FAIL。
     初始名单：`drop_jump_to_next` 8189、`relabel_fns_order` 11973（S1 块内重写 11998/12003）、
     `peephole` 13053（**默认关闭**，见下「peephole 特别条款」）、`rec_concat_blocks` 13033 之后、`rec_finalize` 13055 之前的 Pass 插入点。
  2. **`G-M3-5b`（唯一入口）**：`hir_verify_record` / `hir_verify_function` **只由** `hir_verify_stage` 调用，
     源码里其他位置出现即 FAIL（形态同 H-4 的 `rec_text` 黑名单：函数名做正则，白名单只有入口自身）。
  3. **`G-M3-5c`（登记完整）**：新增 mutator 必须同时登记到 `MUTATOR_REGISTRY[]`；锁检查反向——
     源码里有「写 `recs[]` / 改 `nrec` / 改块表」形态的函数，若不在名单且未调 hook，即 FAIL。
     这条是防「加了 mutator 忘了登记」，a 条只能防「登记了没调」。
  4. `G-M3-5d`（能红自证）：删一处 hook 调用、在名单外新增一处 `hir_verify_*`、加一个「关校验」开关，三种各被报出。
  5. `G-M3-5e`（零影响）：产物逐字节相同（差分恒等 + L3 固定点）。
  6. 运行时开关只能加严（`TRV_VERIFY=strict`：PARTIAL → REJECT）；不存在「关掉校验」的开关。
- **`peephole` 特别条款（用户 2026-12-10 补 1 要求确认默认态；A14 已按条款接线）**：`peephole` **默认关闭**
  （`cc/cc.c:13053` `if(getenv("TRV_PEEP")) peephole();`，13051 注释「默认关闭。仅在 `TRV_PEEP=1` 时启用供研究」）。
  因此 `A14` **可以先不覆盖它的运行路径**，但锁必须写死一条：**`peephole` 一旦转正（默认开启或进入发布构建），
  必须先接入 `hir_verify_stage`，否则锁红**。今天它的风险是「研究开关」，不是「生产路径」。
- **负责批次**：`A14`（排在 M3-3c 最前，先定接口再写 A12/A13，避免写完返工调用模式）。
- **状态**：**A14 已落地**（2026-12-11）。契约与三条锁机检在 `tests/cc_hir_verify_lock.py`（12 项 + `--red` 17 项）；
  **A12 已把层 1 接成真检查**（五类判据 + 自检 9 项），**A13 已把层 2 接成真检查**（三类判据 + 自检 6 项）——锁 C 组断言 `unimpl==0`（不留 UNIMPL 中间态）；
  阶段判据只读对象状态（`RECF` / `NBLOCKS`），**不接受调用方自报**。不变量 H-10；架构页 §三；ADR-54 决策一。

### G-M3-3 定长表

- **触发条件**：新增定长表；存量表改造。
- **验收标准**：
  1. 每张定长表是「动态扩容」或「硬报错」之一；源码里没有「满了就不写」的形态。
  2. 每张表在 [`arch/m3-fixed-table-lifecycle.md`](arch/m3-fixed-table-lifecycle.md) 有生命周期一行，在
     [`INVARIANTS.md`](INVARIANTS.md) G-1 表有超限行为与机检。
  3. 每张表有一个超限例的机检（贴界与越界的代表形态在 `tests/matrix/boundary.c`）。
  4. `ALND[256]` 改造落地（DEF-ALND-01，2026-12-11：堆上翻容 + `ALND_PEAK`，`tests/cc_alnd.py`）；
     `.trvo` 导入形参表与导出对称（DEF-TRVO-PARAM-01，已修）。
- **负责批次**：形参三张表 + VOLP——`6e9a685`（已完成）；TRVO 导入形参表（DEF-TRVO-PARAM-01）——已修；
  ALND（DEF-ALND-01）——2026-12-11 完成（ADR-55）。
- **状态**：**已收口**（四张表逐表机检齐）。不变量 G-1、H-2。

### G-M3-4 叶子字段视图

- **触发条件**：动初始化落位引擎（解析 / 脱糖 / 展开三段的任何一段）。
- **验收标准**：
  1. 三个套件全绿，矩阵红项为 0：`cc_init_designator.py`（529）、`cc_init_matrix.py`（632）、
     `cc_zero_contract.py`（19）。
  2. 新增规则在旧编译器上红自证（日志落盘），修后转绿。
  3. 不涉及规则形态的输入产物不变：差分恒等 + 宽口径字节恒等的新拒绝为 0。
  4. [`INVARIANTS.md`](INVARIANTS.md) I-1…I-11 每条有「违反检测方式」；[`arch/aggregate-init-engine.md`](arch/aggregate-init-engine.md) 的三对应表同步。
  5. 模块矩阵 `tests/cc_matrix.py`（`tests/matrix/aggregate_init.c`、`string_init.c` 等）全绿。
- **负责批次**：六项缺陷批 1——`6df1b58`（已完成）；六项缺陷批 2——`6d34fee`（重过一遍，实测见 ADR-52 §八）；
  后续每批动到引擎时重新过一遍。
- **状态**：已落地。批 1 的余项「同一条规则两处代码」在批 2 合成一处（`init_slot_place`；`INVARIANTS.md` I-9…I-11，锁 L12）。
  设计器路径深度：硬上限 41、超限硬报错、不扩容量（用户裁决四定案）；诊断 `designator nesting depth exceeds 41`。

## M4

M4 的图与不变量是骨架（[`arch/m4-skeleton.md`](arch/m4-skeleton.md)、[`M4-pending.md`](M4-pending.md)）。
下面四条的验收标准随对应特性落地时细化，细化前不得标「已落地」。

### G-M4-1 浮点折叠一致

- **触发条件**：TF40 浮点接入后，任何编译期浮点求值（常量折叠、字面量转换）。
- **验收标准**：编译期折叠出的浮点结果与 guest 运行期算出的逐位相同；多列差分（宿主 clang / tri-tcc / trirv_cc）一致；
  期望值按本目标编码现算，不拿宿主值当期望。
- **负责批次**：2026-12-14 裁决转 M3 F1/F4（与 N-M4-1…4 同批；M4 14 项之外，见 `M3-M4-PARALLEL.md`）。
- **状态**：**已转 M3**。不变量 N-M4-1（转 M3）；M4 侧浮点数据流/舍入/调用约定图见
  [`arch/m4-float-dataflow.md`](arch/m4-float-dataflow.md)（W3.8）。

### G-M4-2 调用签名匹配

- **触发条件**：改调用约定、改 `N_CALL` 的发射、改 sret 判定。
- **验收标准**：调用点实参的类型与个数与被调函数签名一致（HIR 校验器的调用类检查）；sret 隐藏指针的类型与返回类型一致；
  负例（个数不符、类型不符、sret 指针类型不符）都被报出。
- **负责批次**：2026-12-14 裁决转 M3 F4（M4 14 项之外）；T7/T8 由 `tests/cc_hir_f4_lock.py` 25/0 落地。
- **状态**：**已转 M3**。不变量 N-M4-2、N-M4-4（转 M3）。W3.8 补运行期调用约定代表
  `tests/matrix/abi_callconv.c` 10 形状与 `docs/arch/abi-boundary.md` 边界 2。

### G-M4-3 `.trvo` 解码一致

- **触发条件**：改 TRVO 线格式，或改类型串的编解码。
- **验收标准**：`.trvo` 导入时解码出的类型与导出单元本地的 `Type` 逐字段一致（往返测试：导出 → 导入 → 比较）；
  `cc_trvo_link` 的类型字段各组保持全绿。
- **负责批次**：2026-12-14 裁决转 M3 F4（M4 14 项之外）；`tests/cc_trvo_link.py` 57/0（含 H 组）+ `tests/trvo_e2e.py` 36/0（T9b）。
- **状态**：**已转 M3**。不变量 N-M4-3（转 M3）。

### G-M4-4 ABI 边界图 + 校验

- **触发条件**：动数据模型、调用约定、对象格式或链接规则中的任何一条。
- **验收标准**：ABI 边界图（[`arch/abi-boundary.md`](arch/abi-boundary.md) 独立页）与 STD-TRV-ABI-01 一致；
  图上每条边界有一个校验器或套件守着，并在图上标明是哪个；C 侧机读表 `abi/abi.json` 与
  `tests/abi_lock.py` 三面一致；C++ 当前子集（虚根/虚表/this/聚合体/符号约定）由
  `tests/t2b3_vroot.py` 45/0、`tests/cpp_vcall_agg_ret.py`、`tests/cpp_byvalue_guard.py`、`tests/cpp_mode0_golden.py`、
  `tests/cpp_ir_dual.py` 守着；EH 展开 ABI 按 RFC-M4-01 路径 B 在 `docs/M4-pending.md` §待做（M5）。
- **负责批次**：C 侧收回 M3 F5；C++ 侧 M4（W3.8）。
- **状态**：**已落地（W3.8，2026-12-23；C++ 当前子集）**。图 `docs/arch/abi-boundary.md`；机检
  `tests/abi_lock.py` 40/0、`tests/cc_hir_f4_lock.py` 25/0、`tests/matrix/abi_callconv.c` 10 形状、
  `tests/debug_info_boundary_lock.py` 6/0 等。**不宣称** Itanium C++ 二进制兼容或 EH 展开 ABI 已实现。

## M5

M5 的图与不变量是骨架（[`arch/m5-skeleton.md`](arch/m5-skeleton.md)、[`M5-pending.md`](M5-pending.md)）。
下面四条的验收标准随对应特性落地时细化，细化前不得标「已落地」。

### G-M5-1 模板实例化后 HIR 合法性

- **触发条件**：模板实例化接入 HIR 之后；每次改实例化流水线。
- **验收标准**：每个实例化产物过 HIR 校验器层 1 + 层 2 为 `TRI_CLOSED`；能红自证。
- **负责批次**：M5 模板批。依赖 G-M3-2。
- **状态**：未开始。不变量 N-M5-1。

### G-M5-2 模板实例化内存上限

- **触发条件**：模板实例化落地；改实例化缓存或递归深度策略。
- **验收标准**：实例化有明确的资源上限（深度、数量或堆峰值），超限是诊断 + 非零退出，不静默截断；有超限例的机检。
- **负责批次**：M5 模板批。
- **状态**：未开始。不变量 N-M5-8。

### G-M5-3 异常安全校验

- **触发条件**：异常传播路径落地或改动。
- **验收标准**：栈展开路径上该调的析构都被调用（成员、基类、数组的逆序链）；异常逃逸 = terminate 的行为有测试；
  逃逸路径不泄漏、不重复析构。
- **负责批次**：M5 异常批。
- **状态**：未开始。不变量 N-M5-3、N-M5-4。

### G-M5-4 ODR / 命名修饰唯一

- **触发条件**：命名修饰规则落地或改动；跨单元链接 C++ 符号。
- **验收标准**：不同实体不编成同一个名字（全局唯一）；同一实体在不同单元编成同一个名字（ODR）；
  两个单元各自实例化同一模板后链接不冲突；有冲突例的机检。
- **负责批次**：M5。
- **状态**：未开始。不变量 N-M5-5、N-M5-6。

## 持续：内存安全（G-MEM-1）

设计依据 [`arch/memory-safety-model.md`](arch/memory-safety-model.md)，决策 [`ADR-53`](ADR-53-MEMORY-SAFETY-STANCE.md)。
**这一条守的是两个不同层，验收也分开**：登记表守编译器自身（第 1 层），冲突检测守产物（第 2 层）。

### G-MEM-1 所有权登记与冲突访问检测（伞条目）

- **触发条件**：新增跨函数存活的堆对象或定长表；新增借用持有（缓存指针、跨函数传裸指针）；
  扩展 HIR 校验器层 2；把 `-fsanitize=` 能力对外表述。
- **验收标准**：
  1. 每个跨函数存活的堆对象 / 定长表在 [`OWNERSHIP.md`](OWNERSHIP.md) 有一行，四栏（所有者 / 借用者 /
     生命周期 / 违反检测）齐全；新增对象那一笔同时加行，没有登记的不进主干。
  2. `G-MEM-2` / `G-MEM-3` / `G-MEM-4` 三条子门禁全绿（下面逐条）。
  3. 口径不许混：文档与提交说明里「ASan/UBSan 0」必须写明测的是 `trirv_cc` 自身；
     「guest sanitizer」只能出现在缺口 / 规划语境。反例见 ADR-53「口径更正」表。
- **负责批次**：登记表与 `OWNERSHIP.md` 已建（纯文档）；三条子门禁排在 M3-3c 层 2 之后，独立小批
  （记 M3-3d 候选）；guest sanitizer 评估进 [`M5-pending.md`](M5-pending.md)（销项标准见该页）。

### G-MEM-2 `O-1a` 所有权登记完整性

- **判据（锁）**：`OWNERSHIP.md` 登记的每一组，源码里都要能对上三样——**所有者分配点存在**、
  **释放点存在（或显式登记为「进程级不释放」）**、**使用路径计数 ≥2**（定义 + 至少一处调用）。缺一即 FAIL。
- **双向核对**：文档分组列表必须与锁表 id 列表**完全相等**。少一个（文档加了组、锁没跟上）红；
  多一个（锁在核一组没人读的约束）也红——单向核对等于「加组不影响绿」，那是假绿。
- **按形态锚定，不核行号**：`OWNERSHIP.md` 的行号是人读快照，源码一动就漂；锁核的是
  `arena_destroy(f->fx->ext_arena); free(...)` 这类只此一处的表达式。核行号会让每次改码都必须先改文档。
- **反例形态**（必须能红自证，`--red` 已覆盖）：删掉 `arena_destroy(&f->fx->ext_arena)` 的调用点 → 组 2
  「释放点不存在」→ 红；把第 8 组「从未被调用」的欠账改成「已接进 main」→ 红；从文档删掉一组 → 「A0 分组不一致」→ 红。
- **不覆盖**：进程级对象（`TypeCtx`、`Node` 串）以「进程级不释放」显式登记，不算缺；
  但它**不是**「设计意图」而是欠账时，必须在文档写明「从未被调用」（`type_ctx_free` 就是这种：判据是
  「0 调用点 + 文档写明欠账」，写反了也红）。
- **触发条件**：新增 / 删除跨函数存活的堆对象或定长表；改释放路径。
- **负责批次**：M3-3d-1（2026-12-11）。**状态：已落地**——`tests/cc_ownership_lock.py` A 组 11 组对账。

### G-MEM-3 `O-1b` 借用不越界

- **判据（两半，都要）**：
  1. **静态形态**：借用者不得缓存所有者内指针跨语句存活——`static Token*` **变量**0 处（注意：
     `static Token* cur(void)` 是返回借出的函数，不是缓存，形态相同语义不同）、带 `Token*` 成员的
     结构体白名单只有段表 `TokSeg`、`TOK_SAVE` 宏体只存 `int`；标「只读」的 `hir_*` 入参在函数体内无写
     （六种形态：`->字段=` / `++` / `free` / `memset` / `memcpy` / 去 const 强转）；
     `rec_text` 黑名单（`hir_verify_*` 体内不许出现——H-4 同族）；头文件 `extern` 带 `*` 的必须带 `const`。
     只读入参**集合**必须与锁里名单完全相等：新增只读入参要登记，否则「新写的函数漏检」。
  2. **动态兜底**：ASan UAF（`--san` 全量）在借用越界时能报；锁会核「兜底设施还在」（`gate_fast.sh` 的
     `-fsanitize=address`、`run_all_tests.py` 的 `--san`）——设施被摘掉时锁不能还是绿的。
  **`A10`（ADT 侧表挂 `TypeCtx`）落地时同步**：`RecBlock` 释放只置空侧表项，**不释放 `Type*`**（类型归 `TypeCtx` 自有池）。
- **反例形态**（`--red` 已覆盖）：在 `RecBlock` 释放路径里加 `free(side_table[i].type)` → 双释放，ASan 报；
  把某处 `TOK_SAVE_AT` 改成缓存 `Token*` → 静态扫描报；给只读入参加 `((RecBlock*)obj)->nrec=0` → 报。
- **边界（不许高估）**：它抓形态，不抓语义。「写个 helper 把指针洗一遍再写」抓不到——所以是
  静态扫描 + ASan 兜底，不是证明。
- **触发条件**：新增借用持有；新增跨函数指针传递；`A10` 落地；新增「只读」标注的接口。
- **负责批次**：M3-3d-1（2026-12-11）。**状态：已落地**——同锁 B 组（B1–B5）。

### G-MEM-4 `O-1c` 冲突访问检测（HIR 层 3）

- **判据**：按 H-8 的**窄口径**落地：同帧、同 base（`s0`/`sp`）、**同静态偏移**、**同宽度**的
  `store→store` / `store→load`，且中间无调用 / 屏障 / 原子 / 陷阱 / 标签边界。
  跨宽度**只计数**（三进制截断使静态判定易误伤）；宽档未定（`LW4`/`SW4`）跳过。
- **铁律一：永不 `REJECT`**（2026-12-11 用户裁决）。C 允许两个指针指向同一对象，同偏移一写一读只是冗余；
  没有全程序指向分析就永远证明不了「无别名」，REJECT 必定打红合法程序。所以层 3 是
  **优化线索报告器**：返回值在封块点被显式 `(void)` 丢弃，**不参与 `hir_verify_stage` 的 worst**。
  锁的 A 组断言「每个调用点都以 `(void)` 开头」——只查 `bad+=hir_l3` 会被 `bad_hir+=` 这类别名绕过。
- **铁律二：动态地址与 `TEMP` 必须闭嘴**。base 不是 `s0`/`sp` 一律跳过（数组的「基址+下标×9」、
  全局的 `tp`——同一函数内 `tp` 会被重载成不同符号，`0(tp)` 的偏移相同**不代表同一对象**）。
  `TEMP` 是编译器合成节点，偏移语义不可信，跳过。**不看 `type_src` 做判定**，只用它做跳过。
- **扫描点**：封块那一刻（`rec_block_end` / `rec_block_end_keep`）——块内恰是单函数记录流，
  且天然只发生一次；拼接（`append_fblocks`）只平移指针，不重扫。若挂在「每次 mutator 校验」上，
  同一块会被重复计数（实测过 3 倍）。
- **开关**：`TRV_VERIFY_L3`，**默认关闭**，不进 strict。它只管**开不开扫描**；
  **线索明细绑 `TRV_VERIFY_REPORT`** —— 若明细也跟着 `TRV_VERIFY_L3` 打印，线索行会混进编译器诊断流，
  而套件对诊断做逐字节比对（实测把 `cc_multi_error` 的「首条诊断逐字节不变」打红 2 项）。
  统计走 `TRV_VERIFY_REPORT` 的 `l3on/l3ss/l3sl/l3wide/l3skip(tmp/dyn/w)` 七字段。
- **实测（自编译 561,631 条记录）**：`l3ss=62`、`l3sl=3987`、`l3wide=0`、跳过 `TEMP 210 / 动态 20515 / 宽档 0`。
  3987 是「写完立刻读回同槽」的普遍形态（栈槽复用线索），62 条连续两次写同槽是真冗余写候选。
- **验收**：白盒矩阵 12 例（`TRV_HIR_L3_SELFTEST=1`），含合法反例 `*p = *p + 1`（**必须不报**）
  与 `int x; x=1;`（单条写无前驱）；端到端验证开/关产物逐字节一致。
- **触发条件**：扩展 HIR 校验器层 2 之后；改帧布局 / 偏移语义；改屏障与调用发射形态。
- **负责批次**：M3-3d-2（任务 #17）。**状态：已落地**（`hir_l3_scan_block` + `tests/cc_hir_l3.py`）。
  不变量 H-8、O-1c、S-1；架构页 `arch/memory-safety-model.md`。

## 持续：声明符解析（G-PARSE-1）

- **判据**：同一条声明里对象声明符与函数声明符混写（`T *p, f(void), g(int);`、`T *p, f(void){...}`）
  必须能编。文件作用域的函数声明符登记进原型表；块作用域混写只把 `declmix` 计数 +
  不打印诊断（`TRV_VERIFY_REPORT` 可见）。**任何形态不得因「混写」本身报错**——用户裁决按 PARTIAL
  处理，合法 C 不许再被门禁打红。
- **三条硬约束**：① 对象声明符先 `top_obj_commit` 落地，后登记原型；② 返回类型取声明符自己的
  `type_ret(gdi2.fty)`，不取说明符基类型（否则 `*f(void)` 的指针返回被抹掉）；③ 提交后
  `decl_container_init` 重建五个并行数组。
- **反例形态**（红自证，四例全是旧编译器的真实行为）：关掉 `top_fn_decl_ahead` 识别 →
  `expect ';' got '('`；块作用域退回无条 `return` → 已解析的 `a` 被静默丢掉 → `undeclared identifier 'a'`；
  不重建容器 → 写进已释放数组；不接回函数定义路径 → `expect ';' got '{'`。每例先验「变异真生效」。
- **不覆盖**：不做完整 C 声明符文法（函数指针 / 数组函数混排仍走原路径），不做跨声明原型一致性
  （归 `G-M4-2`），不做块作用域原型入表。
- **触发条件**：改 `decl_parse_dcl` / 顶层声明循环 / `proto_register` / 原型表结构。
- **负责批次**：批 3（任务 #18）。**状态：已落地**。不变量 I-14；架构页 `arch/m3-pipeline.md`。

## 持续：文件作用域复合字面量（G-PARSE-2）

- **判据**：C23 6.5.2.5p5（自 C99 起未变）——文件作用域 CL 具**静态存储期**。
  `&(T){...}` 必须建匿名静态对象并记重定位；`T g=(T){...}` 按值走同一条静态展开路。
  合法 C 必须编得过**且产物正确**。用户裁决：**真落地**，不按 PARTIAL——这里「放过但产物随便写」
  等于静默错值（写零），比明拒更糟。**非常量成员（`f()` / 变量）仍必须继续明拒**，不许静默折叠。
- **三条硬约束**：① `gcl_lower_globals()` 插在 TRVO 导入 / static 提升之后、`assign_glob_addrs()` 之前
  （匿名对象与真全局同表布局，`reloc_resolve(0)` 回填实际地址，跨 `.trvo` 导出正确）；
  ② 下降上界取动态 `NGLOB`（嵌套 `&(T){...}` 下一轮继续下降），类型串走 `ty_print` 驻点
  （bridge 棘轮恒 0）；③ `init_encode` 剥 `N_COMPOUND`，取 `expr_type_adt(init)` 作展开类型。
- **反例形态**（变异红自证，每例先验「变异真生效」）：关掉下降 → 旧明拒复现；匿名对象不进全局表 →
  重定位悬空、VM 读到错值；重定位名写错 → VM 值错；不剥按值 CL → `UNSUPPORTED` 明拒。
- **不覆盖**：数组型 CL 作数组初值（`int a[3]=(int[3]){1,2,3};` 在 c99/c11/c23 三档均被宿主拒绝）；
  运行时动态初值；块作用域 CL（帧内 `sret` 路径不变）。
- **标准口径**：宿主参考列一律 `-std=c23 -pedantic-errors`。`-std=c11` 会把 C23 新增写法全拒掉，
  不得作为「是否合法 C」的裁判（本次三列对照判定一致，结论未受影响，但口径必须钉死）。
- **触发条件**：改全局初值编码 / 重定位 / 匿名对象命名 / 主流程初始化顺序。
- **负责批次**：批 4（任务 #19）。**状态：已落地**。不变量 I-15；架构页 `arch/m3-pipeline.md`。

## 持续：ISA 面移植覆盖（G-ISA-PORT）

设计依据与豁免清单：[`arch/isa-port-audit.md`](arch/isa-port-audit.md)。机检：`tests/cc_tpack.py` + 新增对账锁。

**归因（口径已修正，不许再写「锁错了对象」）**：机检只锁了**半个维度**。
L7 锁的是**反向**——旧东西不许回潮（退役宏定义数 = 0、类型串棘轮），判据是「某标识符不许出现」；
缺的是**正向**——新东西必须覆盖，判据是「指令面必须完整（VM 解码集 ⊆ ITAB ∪ 特判 ∪ 豁免）」。
两个判据维度不同。`O_TPACK` 就是证据：L7 拦得住它「回潮成宏」，拦不住「ISA 面缺覆盖」。

### 两把尺子：**锁绿 ≠ 能力补齐**（2026-12-11 定案，防误读）

这个门禁有两个**不能互相替代**的口径，看板必须分开写，否则「锁绿」会被当成「ISA 面完整」：

| 口径 | 判据 | 当前值 | 什么意思 |
|---|---|---|---|
| **锁口径** | 已知缺口已登记（在豁免表里）+ 无新增缺口 + 无死条目 | 缺口 0 / 死条目 0 / 锁绿 | 只说明「缺口账本对得上」，**不说明能编出这些指令** |
| **能力口径** | 豁免表条目数 | **2 条**（PRIV `MRET`/`WFI`，永久豁免；02a 清 10、02b 清 16、02c 清 7） | 只剩用户态永不发射的特权指令——**不再构成能力缺口** |

```text
锁绿 = 已知缺口已登记 + 无新增缺口 + 无死条目
锁绿 ≠ 能力补齐 = 豁免表里有「待补」项时，能力面仍有缺口
豁免表只剩「永久豁免」（结构上不补）时，锁绿 = 能力补齐
```

**当前状态（02d 收口）**：豁免 2 条 = PRIV `MRET`/`WFI`（用户态编译器永不发射，属永久项），
所以 **ISA 面已「锁绿 = 能力补齐」**。机检口径见 `tests/cc_itab_lock.py` L 组：
`VM 解码集 − ITAB − 特判` 必须**恰好等于**豁免集——差额多一条或少一条都红。

**汇报纪律**：写进度时两个数一起写。豁免只剩永久项时写「ISA 对账 缺口 0 / 死条目 0，豁免 2 条（PRIV 永久）」——
此时两个口径合一，可以直说「能力补齐」。
只写「缺口 0」而不写豁免数 = 把账本绿当成能力绿，同「全绿只说明没跑过坏样本」一类错误。

**02a 补出的一条口径：集合对 ≠ 字段对。** 补 ITAB 只解决「VM 有、ITAB 无」的集合差；
A 扩展这类指令的字段语义（`rs1`=地址、`rs2`=源值、`rd`=旧值）与普通 R 型 `op rd, rs1, rs2` **相反**，
套错路径编出的字**仍在 VM 解码集里**（正向锁不会红），但读写的是错地址。
所以 02a 的验收不看集合，看**解码回来的字段**（`tests/cc_itab_lock.py` G 组），
`--red` 里那条「rs1/rs2 换位」变异就是专为证明这条判据存在而写的。

### 通用防御模式：**格式相同 ≠ 字段语义相同**（02a / 02b-0 得出）

「能编过、能跑、产物不报错」**不等于**语义正确。两条指令 `fmt` 相同、字段含义不同时，复用通用编码
路径会产出**VM 照样解码执行、但语义错位**的字——`diffid`（新旧编译器逐字节比对）也抓不到，因为
两边都错、错得一致。

| 实例 | 复用会怎样 | 正确做法 |
|---|---|---|
| A 扩展套通用 R 型 | 通用路径是 `op rd, rs1, rs2`；A 扩展是 `rd=旧值、rs1=地址、rs2=源值` → 地址与源值互换，**读写错地址** | 拆独立分支；语法上把地址写成 `(rs1)`；锁按**解码字段**逐条核对 |
| F 寄存器面复用 `REGTAB` | `FADD x1, x2, x3` 被当合法 → 1/2/3 当 f 号编出，VM 读写的是另一组寄存器 | 独立 `FRTAB` + `freg_ck`；锁断言两表名字不相交、`freg_ck` 不回退整数表 |

**判据：集合对 ≠ 字段对。** `VM 解码集 ⊆ ITAB` 只证明「编得出」，不证明「编得对」。
要锁住语义，必须加字段级断言（每个操作数的**类别**与取值）+ 一条「换位 / 别名 / 回退」变异红自证
——`tests/cc_itab_lock.py` 的 G 组（A 扩展与 F）与 H 组（F 寄存器面）就是这两条判据的落地。

### `LOCK-ITAB-01` 对账锁（正向 + 反向）

- **正向**：VM `IDEFS[]` 的 109 个 `(op,funct,funct2,fmt)` 三元组 ⊆ `ITAB ∪ asm_line 特判集 ∪ 豁免清单`；
  差一条即 FAIL。比对按**四元组**，不看名字拼写；`fmt` 参与判定（`FLW`/`FSW` 的档位编进 `funct`，
  不能靠 `funct2` 区分）。
- **反向**：`ITAB` 里每个条目都必须在 VM 解码表里存在；不存在即「死条目」→ FAIL。当前为 0
  （`SEQ`/`SNE` 已于 2026-12-10 处置）。
  **处置不是「发现即删」，而是「发现 → 四层对照 → 判断 → 处置」**：VM 解码表是**执行能力**的真相源，
  不是**规范**的真相源；规范在 ISA 设计文档 + Python `INST` + tri-tcc。
  ① 规范层任一层认这个名字 → 「规范有、实现缺」→ **补实现**（VM 缺补 VM，前端缺补前端），删 ITAB 只是掩盖；
  ② 四层全不认 → 「ITAB 单方面多出」→ 删 ITAB，并在 [`arch/isa-port-audit.md`](arch/isa-port-audit.md) §5.1 登记证据。
  **「当前 codegen 不用」不能作为删除依据**——它只证明今天用不到，不证明设计上不该有。
- **四层对照入锁**：`tests/cc_itab_lock.py` F 组 5 项——档案项只能 `spec=none`、必须三层确实没有
  （规范层后来补了名字则锁红并提示「应补实现」）、必须已从 ITAB 删净、原三元组必须真不在 VM、
  **新死条目未登记即红**。
- **豁免清单**：`arch/isa-port-audit.md` §2 的 7 行是锁的判据表；**清单只减不增**，新增条目要改表并写
  「为什么现在不补」；表里没有的缺口一律 FAIL。
- **能红自证**：三例——(a) 从 ITAB 删 `LW` → 正向报；(b) 加回 `SEQ` → 反向报；(c) 把一条 VM 三元组加进
  非豁免区 → 正向报。三例都必须在 `tests/` 里有对应用例，不许只手工试一次。
- **实现口径**：锁是 Python（`tests/` 下），从 `vm/c/vm.c` 的 `IDEFS[]` 与 `cc/cc.c` 的 `ITAB[]`
  正则/解析取值——**不复制第二份表**，避免「锁里那张表」与源码不同步（同 G-M3-5c 的理由）。
- **状态**：**已落地**（2026-12-10 合并批；2026-12-11 补 F 组四层对照）。`tests/cc_itab_lock.py` 26 项 + `--red` 三种注入红自证；
  豁免表在测试里逐条带依据编号，并与 [`arch/isa-port-audit.md`](arch/isa-port-audit.md) §2 对账（编号缺一即红）。
  负责批次：与 `FIX-REGNAME-01` 合并（第 1 位）。

### `FIX-REGNAME-01` 寄存器面失败即报

- **内容**：`REGTAB` 补 `x1` `x2` `x3` `x4`；非法寄存器名改走 `reg_ck` 集中校验——**编码前**判 `<0` 返回，
  不再把 -1 递给 `encR`/`encI` 走 `putf` 越界（`exit(1)`），改为编码轮末 `rc=3`、聚合报前 4 条、报文点名。
- **实测（2026-12-10）**：`LINE ADDI x1, x0, 5` → `rc=0`、产物里 `ADDI rd=1 imm=5`；
  `ADD bogus1,...` + `ADD x0,bogus2,...` → `rc=3`、两条都报、无产物；
  **旧编译器红自证**：x1 不可编、非法名 `rc=1` 且报文是 `putf overflow x=-1 w=4 lo=3`、只报第一条。
- **一个口径更正**：旧报告说「`putf` 越界后继续编出脏字」不成立——那分支是 `exit(1)`。
  真实缺陷是「合法名被拒 + 报文不可读 + 不聚合」，修正后一并解决。
- **不设 ignore 开关**（与未知助记符不同）：放行非法寄存器名只会产出脏字，没有兼容价值。
- **状态**：**已落地**（同上合并批）。

### `FIX-ISA-PORT-02` 覆盖面补齐

- **内容**：`AUIPC` 1、A 扩展 9、F 扩展 13 名 / 23 三元组（两档编码同时补，F 算术/访存/比较双档 +
  `FCVT` 三名单档）。PRIV 2 条**永久豁免**，不补。
- **理由与顺序**：补了只有手写 `.s`/`.trvo` 吃得到（`trirv_cc` 无浮点后端），所以排在锁与失败语义之后；
  F 族逐条测成本高，一次补齐比拆四批便宜。
- **状态**：未开始。负责批次：第 2 位（在 `LOCK-ITAB-01 + FIX-REGNAME-01` 之后、`A12` 之前）。

## 持续：浮点字面量同构锁（G-FLOAT-PARSE）

**编号** G-FLOAT-PARSE · **名称** 浮点字面量：host/guest 同一份精确换算内核 · **里程碑** TF40 解封批次 4 / B4.5-0′
（DEF-FPARSE-01）· **状态** **已落地**（2026-12-13；验收记录见下）。

- **触发条件**：任何改动 `cc/declit.c`、两处接入点（`cc/cc.c` 的字面量解封与
  `libc-musl/musl/strtod.c`）、舍入或归一化规则、窗口路径的批次；以及任何新增「十进制文本 → TF40」的路径。
- **验收标准**（每条都要有实测记录）：
  1. **一份源码两处包含**：编译器与 libc `#include` 的是同一个 `cc/declit.c`，中间没有第二份实现，
     没有任何分支绕开它。
  2. **十进制幂只以精确整数参与**：全程无 binary64 / IEEE 754 / 宿主 `strtod` / `struct.pack` 中间商
     （ADR-56 D3、ADR-50 零浮点锁）。
  3. **舍入半升**：按 `float/float.py`（2r ≥ den）。**不是 ties-to-even**——文档曾写错，2026-12-13 订正。
  4. **快速路径不得静默给出不同的值**：窗口路径给出的每个数都等于精确路径的数；判定不了必须落回精确路径；
     丢误差界、缩小窗口都必须被变异抓住；开窗与关窗两版产物逐字节相同。
  5. **变异四前置**：锚恰好一次 → 变异体编译成功 → 产物与原样逐字节不同 → 指定判据红。
     「变异体编译失败」不算红。
  6. **判据独立**：期望值取自只做数学的 `tests/_tf40_dec.py`，不取自任何被测实现；测试期望先过判据再入锁。
  7. **自举**：自举编译器在 VM 上编浮点字面量、重建 libc 的 strtod 单元，产物与宿主编译器逐字节相同。
- **违反检测方式**：`tests/cc_fparse_edge.py`（同构锁 + `--red`）、`tests/declit_unit.py`（内核白盒 +
  `--red`）、`tests/cc_include_dotdot.py`（第 7 条 + `--red`）；三套已注册进全量。
- **负责批次**：B4.5-0′ 落地；此后每批默认携带（全量里跑）。
- **验收记录（2026-12-13）**：

  | 标准 | 实测 |
  |---|---|
  | 1、2 | 同构锁 S 段：两处接入的是同一份内核，编译器侧无 binary64 与浮点，十进制幂以精确整数参与 |
  | 3 | `TRV_DL_TIE_UP 0`（平局向零）变异被 E 段抓住；内核注释与 INVARIANTS I-18 均写明半升 |
  | 4 | W 段：开窗/关窗逐字节相同、`\|E10\| ≥ 13000` 必走窗口、落回只发生在贴舍入平局邻域；R10（丢 limb 不计误差）、R11（窗口 4→3）被抓住 |
  | 5 | 同构锁 `--red` 12 个变异全命中、单元 `--red` 6 个全命中、include 锁 `--red` 1 个命中；每个都先验「编译成功 + 产物逐字节不同」 |
  | 6 | 判据模块自检抓出初版 7 条错误期望（`3^33 − 0.4`、`3.5e14086`、`1e'3`、`-0`、双重舍入等） |
  | 7 | 自举①：28 个字面量 189,832,190 步、产物与宿主逐字节相同；自举②：strtod 单元 592,894,233 步、逐字节相同 |
  | 整体 | 工作树：同构锁 69/0、单元 12/0、include 锁 13/0；基线（`789253c`）同构锁 12 PASS / 45 FAIL（rc=1）、include 锁 4 PASS / 9 FAIL |

- **双向链接**：不变量 [I-18](INVARIANTS.md)；设计 [`B3-4-D4-UNBLOCK-PLAN.md` §9](B3-4-D4-UNBLOCK-PLAN.md)。

## 持续：汇编布局定点（G-ASM-FIXPOINT）

- **触发**：改 `assemble_all`、`rlx_*`、标签与符号展开、判距、跳板或发射占槽。负责批次：M3.5 独立缺陷子批 DEF-RELAX-01。
- **验收**：`tests/cc_relax_fixpoint.py` 80 项全绿，`--red` 原样重编与两项有效变异均通过；模块矩阵 `asm_layout.c` 7 形态与宿主一致，`cc_trampo.py` 近远调用通过；同源差分及 L3 按[宪章 §4.2](TRIRV-PLATFORM-AND-BOOTSTRAP.md)分别留证。
- **反例与边界**：`4795732` 为 22 绿 / 58 红。M1 使长分支 E 组 6 项红，M3 使 G 组指定 4 项红；不判 JAL 的变异在所测样例产物相同，不能算命中。仅结构检查的路径及待补范围见[架构页](arch/asm-fixpoint.md)。

## 持续：压缩 TRV2 跳板低段（G-TRAMPO-LO）

- **触发**：改 TRV2 veneer 编码、SYMRAW 地址重写或压缩流指令宽度累计。
- **不变量**：当 `TRV_COMPACT` 开启时，即使 slot*4 的编码低段为零，也必须给 `write_trv2` 保留低段指令槽；发射后按真实 `off[slot]` 更新 LUI/ADDI，不改变 5 槽窗口和 JALR 目标。
- **验收**：`tests/cc_trampo.py` 15/0，T6 以 `TRV_MAP` 验证 slot=2187×N 且 packed 低段非零，T7 压缩结果与独立宿主 oracle 一致，T8 非压缩控制组一致；`--red` M3 变异要求变异编译器和 `.trv` 均不同、压缩行为红、非压缩控制绿。目标与 packed 地址见 I-30 和 `ARCH-TRAMPO-PREFLIGHT.md`。本笔公共回归：diffid 48/48 + 4/4、ASan/UBSan 0、L3/hermetic PASS、堆 42.3%、全量 fast 212/212 PASS（1022.6 秒）。
- **不通过**：编译器/VM 错误退出之外，成功 halt 但 stdout 缺失或结果不一致也为红；不能只以成功编译验收。

## 持续：静态浮点初值（G-FLOAT-STATIC-INIT）

- **触发**：改 `init_encode`、静态叶子目标类型分派、整数↔TF40 常量换算、char/tbool/tint2 窄化，或文件作用域 / 提升 static 初值编码。
- **不变量**：每个叶子以目标 `Type*` 解释；纯整数仍走原 `s_static` 路径；float 目标编码 TF40 raw，含浮点字面量的整数目标经 `s_ival` 换算。若根对象 `type_has_complex` 命中 P5 `_Complex`，整个静态初始化树（含同级叶子）保留整数载荷，与运行期 `gen_init_at` / `IN_CX_INIT` 一致；`__real__` / `__imag__` 虽有 double 类型视图但不是 TF40 raw。编译期整数↔TF40 与 `tf_from_i128` / `tf_to_i128_trunc` 同算法。不可折叠浮点运算、比较、调用、浮点 constexpr 初值及越界转换必须响亮拒绝，不能静默落回整数折叠。浮点算术折叠归 N-M4-1。
- **验收**：`tests/cc_fstatic_init.py` 142/0、`--red` 8/8；期望由 `tests/_tf40_dec.py` 精确判据生成。基线 `4795732` 为 15 通过 / 123 失败；锁外 396 形态无判据不符。`cc_float_guard.py` 71/71、`cc_compound_lvalue.py` 27/0、GCL 48/0（`--red` 56/0）；`tests/matrix/aggregate_init.c` 静态浮点 4 正例 + 3 边界，另有 P5 `_Complex` 3 正例 + 3 边界；全模块矩阵 109/0。主树与提交钩子 fast 均 213/213；冷缓存全量 233/233 PASS，strict oracle 首次超时后串行重试通过；静态数据按模块级编译成败核验。
- **数据边界**：声明初始化、局部 / 文件 static 与聚合体叶子均测；普通浮点形态静态=运行期=判据三方对拍。不把宿主 binary64 作为目标 TF40 预言机。P5 含复数聚合体另锁静态 / 自动逐 tryte 相同；其中同级 double 的既有 raw 载荷语义不以 Clang 数值结果作 oracle。
- **定位**：I-31 与 [`arch/aggregate-init-engine.md`](arch/aggregate-init-engine.md)「静态浮点初值」；M4 缺陷 `DEF-FLOAT-STATIC-INIT-01` 已销。

## 持续：整数字面量范围（G-INT-LIT-RANGE）

- **触发**：改词法数值累加、基数切换、数字分隔符扫描，或改字域定义（45 trit / 9 tryte / 3^45-1）。
- **不变量**：每次 `value * base + digit` 前按 3^45-1 预检；C 源的十进制 / 八进制 / 十六进制 / 二进制前缀只是拼写，判据是 trit 数。首个越界值 3^45（46 trit）；十二进制 12^19 在内、12^20 越界；宿主 unsigned __int128 只到 3^80，故预检在 host 与 guest 都不可省。越界后标记保持到 token 结束。
- **验收**：`tests/cc_int_lit.py` 28/0、`--red` 32/0；期望值用 Python 任意精度整数（`3^44 % 251`、`12^19 % 251`、45 trit 全 2 的 unsigned 读数）。`tests/matrix/boundary.c` 的 46-trit `@reject` 经模块矩阵 111/0 核验；自举编译器另有 L3 guest 探针（3^44、12^19 合法并按判据运行，3^45、12^20 拒绝且不产物）。
- **数据边界**：45 trit 全 2 有符号读数是 -1、无符号读数是 3^45-1，测试按类型分读；宿主容器容量 3^80 由锁内判据自检。不得以宿主整数宽度或十进制 / 二进制位数代替 trit 判据。
- **定位**：I-32；`tests/matrix/boundary.c`；账本 119。

## 持续：条件表达式结果类型（G-COND-TYPE）

- **触发**：改 `expr_type_calc` 的 `N_IF` 分支、整数提升、指针/数组退化或常用算术转换。
- **不变量**：两臂先整数提升（bool / char 系 / short / enum → int），数组退化为指针，任一侧指针取指针，P5 复数保留载体，其余按 `type_usual_arith`；不得恒为 int。该类型被 `_Generic`、混合算术的整浮换算与转换判据读取。
- **验收**：`tests/cc_cond_type.py` 12/0、`--red` 16/0；基线 6/12（五类 `_Generic` 关联 + 算术上下文 V3 真红；声明初始化 / 赋值 / return 由 rsafe 既有闭环，作回归）。`tests/matrix/cond_expr.c` 3 正例 + 3 边界，模块矩阵 117/0；自举 L3 见账本 120。
- **数据边界**：`_Generic` 期望按 C 语义（通常算术转换）给定；值恒等用逐 tryte 比对，不拿宿主 double 当 TF40 判据；结构体两臂按值拷贝单独回归。
- **定位**：I-33；`tests/matrix/cond_expr.c`；账本 120。

## 持续：比较与逻辑结果类型（G-CMP-TYPE）

- **触发**：改 `expr_type_calc` 的 `N_BIN` 分派、比较/逻辑运算符集合或整浮转换判据。
- **不变量**：`< > <= >= == != && ||` 的结果类型恒为 int（C23 6.5.8/6.5.9/6.5.13/6.5.14），与操作数类型无关；结果按整型参与存储、算术与转换。
- **验收**：`tests/cc_cmp_type.py` 14/0、`--red` 18/0；基线 4/14（C1–C9、C11 真红；C10 与 if/整数/char 回归）。`tests/matrix/cmp_expr.c` 3 正例 + 3 边界，模块矩阵 123/0；L3 见账本 121。
- **数据边界**：浮点比较仍由 `emit_fcmp_v` 的 VM `tf_cmp` 决定真假，本条只定结果类型；long long 比较的结果类型由 long long 改为 int 属标准语义。
- **定位**：I-34；`tests/matrix/cmp_expr.c`；账本 121。

## 持续：浮点转 Bool（G-F2BOOL）

- **触发**：改 `eval_cast` 的 `_Bool` 分支、声明 / 实参 / 返回的浮点转换判据、`emit_ftruth` 或静态初值的 bool 分支。
- **不变量**：浮点 → `_Bool` 在所有路径按「非零即真」：±0.0 假，0.5 / 1e-10 / -0.5 真；用 `emit_ftruth`（FEQ +0.0），不用 f2i 截断，也不用 `raw != 0`（-0.0 raw 非零）。实参 / 返回的该转换在语义层放行（真值不是数值整浮转换）。
- **验收**：`tests/cc_f2bool.py` 17/0、`--red` 21/0；基线 6/17（B1–B3、B6–B12、B16 红）。`tests/matrix/bool_conv.c` 3 正例 + 3 边界，模块矩阵 129/0；L3 见账本 122。
- **数据边界**：整数 → `_Bool` 仍按非零归一（B4-d 起）；浮点赋值语句已由 B4-d 走 `emit_ftruth`，作为回归保留。
- **定位**：I-35；`tests/matrix/bool_conv.c`；账本 122。

## 持续：复合赋值左值（G-COMPOUND-AGG）

- **触发**：改复合赋值的解析展开、`fsem` 的算术类型判据或聚合体左值代码生成。
- **不变量**：`E1 op= E2` 的左操作数必须是可修改的算术类型（指针仅 `+=` / `-=`，C23 6.5.16.2）；结构体 / 联合体（含 `*p` 解引用）一律拒绝，诊断含 `compound assignment`，零产物。判据在解析层展开处，总是执行，不受 `FLOAT_SEEN` 门控。
- **验收**：`tests/cc_compound_agg.py` 18/0、`--red` 21/0；基线 8/18（10 个聚合体负例全部被接受并产物）。`tests/matrix/boundary.c` 3 个聚合体 @reject，模块矩阵 135/0；L3 见账本 123。
- **数据边界**：合法标量 / 成员 / 数组成员 / 指针 `+=` / `-=` / 结构体普通赋值 / 浮点复合赋值均作正例回归；指针其它 `op=` 的收紧不在本条。
- **定位**：I-36；`tests/matrix/boundary.c`；账本 123。

## 持续：差分恒等（G-DIFFID）

**编号** G-DIFFID · **名称** 候选编译器与基线编译器的产物逐字节相同 · **里程碑** M2-3b 起每批 ·
**状态** **已落地**（退出码与接受数下限 2026-12-13 加；此前只打印）。

- **触发条件**：任何改动 `cc/cc.c` 及其 `#include` 的模块（`arena.c`、`type.c`、`declit.c`）、
  对象格式、链接规则的批次；基线前移。
- **验收标准**：`python3 tools/diffid.py <候选宿主二进制> <候选 ASan/UBSan 二进制>` 退出码 0，且
  - 目标文件层：基线接受数 ≥ 登记（51；2026-12-18 X1-T0b-1 由 48 抬到 51）、与基线不同 0；
  - 最终链接层：基线接受数 ≥ 登记（4，含 self）、不同 0；
  - ASan/UBSan 列实跑（二进制必传），报错 0；
  - **任一层接受数低于登记 = 退出码 2（没跑成）**。「接受 0、不同 0」与「链接层空转」都不是绿。
- **退出码**：0 成立 / 1 产物不同或 ASan 报错 / 2 没跑成（参数缺失、二进制不存在、接受数不足、运行库单元缺失、超时）。
- **基线**：`tools/diffid.py` 的 `BASE_COMMIT`（现 `92937f5`），从提交源码重建、内容寻址缓存，不依赖 `tmp/` 里的
  任何二进制。前移规则：先用旧基线跑一遍、候选 = 新基线提交的编译器，目标文件层「成立」才改 `BASE_COMMIT`，
  同时记录旧基线的接受数、产物差异及其处置依据。
- **违反检测方式**：`tools/gate_fast.sh` 第 ③ 类直接看退出码（不再按汇总行 grep）；`tools/diffid.py`
  自带九项故障注入，脚本留档 `tmp/routeb/b45/diffid/inject.sh`（不入库，数字见下）。
- **登记数字的由来（2026-12-13 更正）**：此前登记「基线接受 43」= 43 个 `cpp/c/*.c`，**不含「编译器编自己」**。
  `2e3241b` 的基线编译器编 `da24d54`（2026-12-08 20:11）起的源码会段错误，self 输入自那一笔起在两层里都掉了出去
  （链接层 1 → 0），而汇总行对这些数字不设下限——此后每一批「差分恒等通过」都没覆盖 self。同日把基线前移到
  `789253c` 并给两层设接受数下限，覆盖面恢复为对象层 48、链接层 4。
- **二次前移（2026-12-13，`789253c` → `4347419`）**：DEF-RELAX-01 / DEF-TRAMPO-LO-01 修复后，重现 `789253c` 编译 B4.5-a 源码可生成 221,917 指令 Stage1 镜像，但 Guest 启动 exit=135。前移对照以 `4347419` 编译器为候选：目标文件层 48/48 相同、ASan/UBSan 0；最终链接接受 4，其中 3 相同、仅 self 不同。故保留旧 self 差异并前移；不是把它当作候选已通过。之后候选 B4.5-a 对基线 `4347419` 实测 diffid 成立：目标 48/48、链接 4/4、ASan/UBSan 0（self 936,270 B）。日志：`tmp/routeb/b45a/logs/diffid_advance_789_to_434.log`、`base789_repro` 探针、`merged_diffid_base434.log`。
- **三次前移（2026-12-13，`4347419` → `a96d2db`，DEF-COND-TYPE-01）**：条件表达式结果类型从恒 int 改为两臂整数提升后的常用算术转换，无符号三目不再被当 int。迁移对照（旧基线 `4347419` 为基线、`a96d2db` 为候选）：目标文件 45 相同 / 3 不同（`self`、`tests/corpus/arena_unit.c`、`tests/corpus/type_whitebox.c`），最终链接 1 相同 / 3 不同，ASan/UBSan 0。差异逐条归因：这三个输入里的 `size_t` 三目现在按无符号出码——`SLT`→`SLTU`、`DIV`→`DIVU`、`tri_ckd_norm_s`→`tri_ckd_norm_u`；归因副本 `tmp/routeb/condtype_diag/a_B.trvo` / `a_C.trvo`。运行语义交叉证据：Arena 三列 16/0（宿主 clang 输出与 trirv_cc→VM 一致）、Type 白盒 16/0、L3 stage1/stage2 电池 29/0 与固定点 PASS。不是「旧基线也全链相同」的假全绿；前移后覆盖面仍为对象层 48、链接层 4。
- **四次前移（2026-12-13，`a96d2db` → `bc25c21`，DEF-FCMP-TYPE-01）**：比较/逻辑结果类型恒为 int。迁移对照（旧基线 `a96d2db`）：目标文件 47 相同 / 1 不同（`tests/corpus/guest_float_consts.c`），最终链接 3 相同 / 1 不同，ASan/UBSan 0。差异归因：`if (!(d > 0.0))` 的 `!` 操作数原被视图成 double，发 `SW/FLW/FCVT.F/FEQ` 真值序列；现在比较为 int，直接 `SLTIU`。运行值不变（该语料 main 返回 0）；归因副本 `tmp/routeb/condtype_diag/g_B.trvo` / `g_C.trvo`。新基线上 diffid 复跑为目标 48/48、链接 4/4、ASan/UBSan 0。
- **基线重指（2026-12-18，`304ee8e` → `494443b`，不是语义前移）**：`304ee8e` 是历史重写前的提交，重写后主干上的同内容
  提交是 `02c01cd`（`cc/` 目录 diff 为空），其后的改名提交 `494443b` 才第一次带上 `BASE_FILES` 现用的路径。2026-12-14 改名时
  `BASE_FILES` 换成新路径、`BASE_COMMIT` 没动，基线自那时起不能从源码重建，只靠内容寻址缓存里 12-14 的二进制保持绿；
  缓存键含宿主编译器版本串，macOS 26→27.3 升级换了 Apple clang 版本后缓存未命中，`git show` 路径不存在而崩
  （`gate_fast` ③ rc=1）。迁移对照（旧基线 = 缓存里的 `304ee8e` 二进制，升级前的 Apple clang 构建；候选 = 从
  `494443b` 用 Apple clang 21.0.0 重建）：输入 50 例，基线接受 49（拒绝 `tests/corpus/declit_whitebox.c`，旧基线编不了该语料，
  登记 48 不变）、目标文件 49/49 逐字节相同、最终链接 4/4 相同（self 1,119,632 B）、ASan/UBSan 0；日志
  `tmp/envcheck/diffid_migrate/`（不入库）。教训：改 `BASE_FILES` 的路径必须同笔核对 `BASE_COMMIT` 的树里确有这些路径——
  缓存命中掩盖不了别的克隆，也掩盖不了下一次换编译器。
- **登记数 48 → 51（2026-12-18，X1-T0b-1）**：输入集 = `self` + `tests/corpus/*.c` + `cpp/c/*.c`。本批 `cpp/c` 新增 `cpp_ir_expr.c`、`cpp_ir_stmt.c`，输入 50 → 52；三个 `cpp_ir_*.c` 起初被基线拒绝（`cpp_ir_emit.c` 用了 port 里没有的 `<setjmp.h>`；另两个的「数组后跟带初值标量」声明基线解析不了），接受数 49 → 48 只是恰好压着旧登记。修法在源码一侧：去 setjmp（改毒化标志）、拆开声明，三个文件现行基线都编得了，接受 51 / 52（仍只拒 `declit_whitebox.c`），目标文件 51/51、最终链接 4/4、ASan/UBSan 0。输入集变大就把下限一并抬到实测值——登记数低于实测，等于给「新文件悄悄退出差分覆盖」留余量。
- **登记数 51 → 52（2026-12-18，X1-T0b-2）**：`cpp/c` 新增 `cpp_ir_gate.c`（生产者的准入门禁：C 前端 HIR 路径准入选件的镜像，只判定不建节点），输入 52 → 53；基线 `494443b` 编得了它，接受 52 / 53（仍只拒 `declit_whitebox.c`），目标文件 52/52、最终链接 4/4、ASan/UBSan 0。数字与 `tools/diffid.py` 的登记数同步；T0b-2 的装载器形态检查（`hirl_shape_ok`）在 `cc/cc.c`，只影响 `--hir` 入口，不在差分输入集里。
- **前移（2026-12-21，`494443b` → `92937f5`，DEF-LEX-ESCAPE-01 / #107）**：词法层的两个字面量分支共用解码助手后，`self`（`cc/declit.c:392` 的 `'\v' '\f'` 经 unity 构建进来，加助手自身的 7 个字符字面量）与 `cpp/c/tricpp.c`（`"%s\x1f…"`）的产物字节变了。迁移对照（旧基线 `494443b`）：输入 53、基线接受 52、目标文件相同 50 / 不同 2、最终链接相同 3 / 不同 1（`self`）、ASan/UBSan 0；把这些字面量改写成数值后旧基线与新编译器逐字节相同（对象 5,825,927 B、链接 1,156,845 B；`tricpp.c` 41,589 B）——变化面恰为修复面。正确性由 `lex_escape` 四列锁（含自举列）、L3 固定点与电池 29 / 0 交叉验证。前移后 diffid 成立：对象 52 / 52、最终链接 4 / 4、ASan/UBSan 0（新基线仍编不了 `tests/corpus/declit_whitebox.c`，登记数 52 不动）。**同批根修**：基线源码的文件清单原来是手写的 `BASE_FILES`，`hir.c` / `hir.h` / `wide.h` 并进 unity 后没跟上，全靠 `494443b` 的缓存二进制才一直绿（2026-12-18 重指时记下的教训原样重演）；现在由 `base_files()` 在基线提交上现算 unity 闭包（对 `494443b` 与旧清单逐项相同）。**钩子事实**：pre-commit（`run_all_tests --fast`）与 pre-push 全量都不跑 diffid，diffid 只在手跑的 `tools/gate_fast.sh` 第 ③ 类里——所以语义修复的实现笔可以带钩子正常提交，基线（只能指向已存在的提交）在实现笔之后另成一笔（`85de545`）；若再出现「钩子被 diffid 挡住」的情形，应重新设计流程而不是 bypass。
  `--hir` 配 `.trvo` 输出自本批显式拒绝（直出路径只带 `Type*`，不建类型串通道；`.trvo` 导出要写类型串）。
- **验收记录（历史，2026-12-13，基线 `789253c`，候选 = B4.5-0′ 工作树）**：

  | 项 | 实测 |
  |---|---|
  | 正常路径 | 成立，rc=0：输入 49；目标文件接受 48 / 相同 48 / 不同 0；最终链接接受 4 / 相同 4 / 不同 0；ASan/UBSan 0；self 链接产物 920,825 B |
  | 基线前移的连续性 | `2e3241b` → `789253c`：目标文件 43 例逐字节相同、ASan 0；`e8386df` 源码的链接产物三份编译器 sha 相同 |
  | 故障注入 9 项 | 基线全拒 / 缺 ASan 参数 / 二进制不存在 → rc=2；ASan 真报错（注入堆越界写）→ rc=1（52 次）；目标文件不同 → rc=1（48 处）；仅可执行产物不同 → rc=1（4 处）；窥孔打开 → rc=1；旧基线下 self 掉出 → rc=2；登记数高于实测 → rc=2 |

- **同批一并堵的 L3 静默绿**：`tests/selfhost_l3.py` 此前在 stage2 与 stage1 不逐字节一致时只打印一行
  「容器非逐字节固定点」然后返回 0。现为 `FAIL [fixed-point]`、rc=1；默认关的两段没跑时输出里明写「未跑」。
  对照实测：同一注入（stage2 产物多一个尾字节、编译行为不变）下，HEAD 旧脚本 rc=0，现行脚本 rc=1。
  现行树 L3 默认固定点成立（stage1 25/0、stage2 25/0、逐字节一致），hermetic 成立（self2h≡self3h，920,825 B）。



- **测试不得依赖别的套件留下的产物**（2026-12-13）：运行库单元用 `_build_cache.ensure_trvo` 按内容键现编，不直接拿
  `tmp/selfhost_heap/*.trvo` 这类 leftover。反例：`cc_trampo.py` 与 `cc_fcompound.py` 在主树里一直绿
  （堆探针留下的产物在），B4.5-0′ 的第一次冷缓存全量才红（231 套 229 / 2）——主树门禁查不出这类依赖，
  **新套件落地后的第一次冷缓存全量是必跑项**，不以主树的 fast 全量代替。`tools/diffid.py` 同理不默认读 `tmp/selfhost_heap/`。
- **HIR 校验器逐层扩展**：层 1（记录级）→ 层 2（函数级）→ 后续层随特性加；每加一层都要能红自证，并回写
  [`INVARIANTS.md`](INVARIANTS.md) 的「HIR 校验器接口」一节。
- **定长表纪律**：任何里程碑新增的定长表都过 G-M3-3 的四条验收标准。
- **形态矩阵常态化**：每个新特性落地，所属模块的矩阵（[`tests/matrix/`](../tests/matrix/README.md)）扩展至少 3 个正例 + 3 个边界例。
- **M5 预留不进生产路径**：`type.c` 的 24 个 C++ 预留函数不得被 `cc/cc.c` 调用（锁 L11）；覆盖率按生产 / 预留两列报
  （[`INVARIANTS.md`](INVARIANTS.md) §六）。
- **新增内存对象先登记**：跨函数存活的堆对象 / 定长表在 [`OWNERSHIP.md`](OWNERSHIP.md) 加行是提交的一部分（G-MEM-1 第 1 条）。
- **能力表述分层**：「宿主 sanitizer 检测 `trirv_cc` 自身」与「`trirv_cc` 给 guest 提供 sanitizer」不许混写；
  后者在 M3 / M4 是缺口，只有 M5 前评估通过后才谈落地（G-MEM-1 第 3 条）。
- **防御性编码物理约束（ADR-57）**：MISRA C:2025 / CERT C / NASA JPL 的规则只在能被机械检查时才焊成门禁——
  R-1 禁 `setjmp`/`longjmp`、R-2 `goto` 目标标签棘轮 ≤5、R-3 CERT MEM01-C `free` 后同一语句不得再用指针、
  R-4 构建告警棘轮 ≤2，由 [`tests/safety_rails.py`](../tests/safety_rails.py) 机检（`--red` 变异自证）。
  R-6/R-7 因纯文本正则会假红，**不造假门禁**，待 clang-tidy 类型信息标定后另批接入。新增规则先问「能不能机检且不假红」，
  不能就写进 ADR 的不收录段，不堆规则清单。
- **改动面精准映射（ADR-58）**：pre-commit 只在「变更 = `tests/` 下单个非共享脚本」时收窄到 `--only` 单套件
  （`gate_impact.py` 判据，绿 15/0、`--red` 4/0）。**严禁按 `cc/` 源码模块细分**——`cc.c` unity include
  `type.c`，按模块切会漏检；共享 `_*.py`、`run_all_tests.py`、多脚本变更一律回退三档。
  JIT/AOT 与容器化不接入：当前瓶颈是编译与 Mach-O 首执行校验，不在 VM 解释速度，项目亦无 Docker 层。

## 持续：防真空（G-NOT-VACUOUS，2026-12-14 用户裁决）

**任何「新旧双轨对比 / 补丁对照 / 新增覆盖」类断言，必须先证明对比的两条路径都真实执行过；
未证明的对比，结论不计入验收。** 三条：

1. **双轨**：新路径与旧路径都有执行计数。本批口径：`TRV_HIR_EXPR_STATS` 输出 `ir` 与
   `total`，覆盖形态必须 `ir>0`，显式回退形态必须 `ir==0`（`tests/hir_dual.py` 同时断言
   产物逐字节相同与启用状态）。
2. **变异**：变异体必须与工作树逐字节不同，且编译后产物不同（沿用既有变异自证口径；
   「编译失败」不算红、「锚打重」不算命中）。
3. **新增覆盖**：新增用例必须命中新增代码——用计数器或探针证明，不得以「文件存在 /
   用例数量增加」代替。

**第三例（2026-12-15，DEF-HIR-SWITCH-01）**：**开关本身也要能被断言**。双轨开关写成
`hx&&*hx`（取首字符判真）时，`TRV_HIR_EXPR=0` 的首字符 '0' 非零 → 旧路径根本没被选中，
「两轨逐字节相同」成了 IR 对 IR 的自比；`diffid` 又不设该变量（跑旧路径），于是两层门禁一起静默绿。
修法：开关只认 "1"，并让 `hir_dual` 逐例断言「mode 0 的文件级 `ir == 0`」——旧路径没真的在跑，
就不许说「两轨相同」。**任何「对比两条路径」的锁，都要能证明两条路径各自真的走过。**

**补充（2026-12-17 用户裁决）：`--red` 变异锚点失效是假绿的另一种形态。** 每次 `--red` 运行必须核三件：
① 变异生效（变异体与工作树逐字节不同；`replace` 静默无变化 = 未生效，`--red` 应立即 FAIL，不许静默 PASS）；
② 变异命中判据（门禁必须红，且红因是**该变异语义**而非别的检查兜住）；
③ 只关一道守卫不算生效——`cc_hir_verify_lock.py` 的 D 组层 1「关掉 NONE 漏标检查」变异长期 41/1 FAIL：
关 `if(ts==TY_SRC_NONE)` 后 `ts=0` 仍被 `ts<sp->ts_lo`（`TS_OK_LO=TY_SRC_ADT=1`）兜住，变异语义上未生效 →
D 组假绿潜伏；修法 = 同时关两道守卫（NONE 分支 + `TS_OK_LO` 下界），变异后层 1 自检 19/25 FAIL、`--red` 50/0。

**本轮实例（必须记住）**：M3-06b–06e 的「双轨逐字节恒等」全部是假绿——函数体在 AST 上恒为
`N_BLOCK`，谓词要求 `N_RETURN`，`hsimple` 恒假，两轨都在跑旧路径。修复提交 `d3ce8a7`
（`hir_body_stmt` 解包单语句块）后 IR 才第一次启用（算术样例 `ir=7/8`），`hir_dual` 从
44/0 扩到 87/0。**任何早于 `d3ce8a7` 的双轨结论一律作废。**

## 持续：作用域时机（G-SCOPE-TIMING，2026-12-14 用户裁决）

**任何依赖作用域信息的谓词 / 钩子 / 判定，必须与作用域切换同步；不同步的判定按假绿处理。**
四条：

1. **谓词执行时**，`CG.CUR_SCOPE` 必须与谓词假设的作用域一致；谓词内部临时切换的，必须在
   发码期间保持同一作用域，结束后还原。
2. **需要块作用域时**，块必须先被 enter——钩子挂在 `gen_func` 里就必须自己镜像 `gen_stmt`
   对 `N_BLOCK` / `N_SWITCH` / `N_FOR` 的 `CUR_SCOPE=n->scope` 切换，不能假定调用方已切。
3. **单语句块包装**（如 `{ return x; }`）必须先被 `hir_body_stmt` 解包，否则谓词永远看不见
   内层语句。
4. **验证**：启用断言必须覆盖「块内局部变量」形态；只测函数级形参 / 全局会让 `ir=0` 的
   假绿溜过去。新增覆盖形态时同批加用例。

**两轮实例（同类缺陷，必须一起记住）**：
- M3-06b–06e：函数体在 AST 上恒为 `N_BLOCK`，谓词要求 `N_RETURN`，`hsimple` 恒假——两轨都在
  跑旧路径；`d3ce8a7` 解包单语句块后才第一次启用。
- F2-b 第二片：`hir_decl_body` / `hir_expr_tree` 在钩子里调用 `findloc`，而 `findloc` 走
  `CG.CUR_SCOPE`；钩子执行时尚未进入函数体块，局部变量不可见，`HIRSTATS ir=0` 而字节恒等
  成立——旧路对旧路。`1dbf224` 在求值/发码期间切 `CUR_SCOPE` 到函数体块作用域并还原后，
  `ir=2/5` 真实启用。**块作用域处理仍是系统性弱点**：`switch` 的 case 体、`for` 头声明、
  `do-while` 体在后续语句 IR 批次里要按同一规则复查。

## 持续：预算三类数字不得混用（2026-12-14 用户裁决）

堆预算必须同时写清三类数字，只写一个即视为口径不全：

| 类别 | 含义 | 用途 |
|---|---|---|
| **绝对峰值 %** | `峰值 tryte / 容量 50,266,112 × 100` | 硬红线（50%）、暂停带（49%） |
| **累计增量 tryte** | 相对 M3-06 之前基线 23,454,855（46.66%）的增量 | 单批预算（M3-06 ≤600k） |
| **总增量 tryte** | 跨批累计（M3-06 + F2-b） | 阶段预算（F2-b 后 ≤48.85%） |

换算必须写算式：`峰值% = 基线% + 总增量 / 50,266,112 × 100`。

**算术纠正记录**：2026-12-14 用户曾把「绝对峰值 ≤46%」与「增量 ≤600k」混为一谈；实测
M3-06 之前基线已是 46.66%，绝对 ≤46% 不可达。最终口径：M3-06 增量 ≤600k（峰值 ≤47.85%），
F2-b 增量 ≤500k（峰值 ≤48.85%），49% 暂停带与 50% 硬红线不变。

## 持续：分配悬崖（G-ALLOC-CLIFF，2026-12-15 用户裁决）

**自举堆峰值 = brk 高水位；guest 分配器是地址升序首次适配、`free` 不回退 brk。一次请求只要比
最大空闲块大一点点，brk 就被整块顶高一整个请求。** 读数上升 ≠ 改动多吃堆——先看是不是撞了悬崖。
四条：

1. **先评估再写**：任何单次 `malloc` / `calloc` / `realloc` 请求可能超过 64KB（65,536 tryte）的代码，
   新增或改动前必须回答两项——会不会跨过当时最大的空闲块；能不能改成分块写入 / 复用现有缓冲 /
   流式输出。两项评估不写入账本条目的批次不得合入。
2. **必须整块分配的**（例如 `write_trv2` 的 `off[]`）：`tools/heap_phase_probe.py` 的大请求站点表
   必须有该站点的读数——`margin_min`（最大空闲块 − 请求）与 `grew_n`（首次适配失败、brk 被顶高的
   次数）；`grew_n>0` 的大请求按悬崖事件入账。
3. **禁止依赖「刚好的空洞」**做无评估的大块分配：请求恰好放得进当前空闲块不是稳定状态，源码增减
   几百行就可能越界。峰值余量按阶段表与实测入账，不按「对象数 × 对象大小」估。
4. **每片必跑**：`python3 tools/heap_phase_probe.py` 与 `tests/selfhost_heap.py` 同批跑、读数一起
   入账——阶段表看峰值落在哪一段，站点表看有没有新的 `grew_n>0` 或 `margin_min` 跌破 0。

**实例（F3-a 第四片）**：`write_trv2` 把整条指令流先填进 `stream = malloc(off[n])` 再一次写出。
源码净多 131 行后请求从 908,736 变成 917,048（+0.9%），而 `off[]` 分配之后剩下的最大空闲块约
913k——首次适配失败，brk 一次性 +917,073，峰值 47.60% → 49.93%。压缩源码（−16k）、合并 switch
助手（−9k）、禁用 `for` 谓词都压不下去，分阶段只读堆账才定位到这一处。修复：64KB 分块 `fwrite`
（输出字节不变），回到 48.11%。同批被实测**否定**的三个归因：AST/HIR 双存、`TypeCtx` intern 重复、
IR 节点未池化——堆探针不设 `TRV_HIR_EXPR`，运行期 HIR 零分配；parse / lower / concat / assemble
四段合计只 +253k。报告：[`arch/f3a-heap-account.md`](arch/f3a-heap-account.md)。

**实例二（#107，2026-12-21）**：词法层的解码助手净增 35 行，峰值 23,371,407 → 23,676,183 = 46.5% → 47.1%（+30 万）。
助手改名不被调用的变体照样 +304,191；同一份代码少 3 行注释（−473 字节）回到 +9,846——开关不是行数而是**输入源码的字节数**
（测到的 9 个输入里 ≥ 1,130,232 字节的 5 个全抬、≤ 1,130,204 字节的 4 个全不抬，差 28 字节即翻转）。相位探针：汇编开始时
最大空闲洞分成两簇（38.5–39.8 万对 24.5–24.7 万），正好卡在 `add_label` 标签表倍增到 294,912 的那一级请求两侧。完整读数、
方法与「单批堆增量越线先做变体二分加相位探针、按行均值只能当量级、并注释规避没有工程意义」的读法见
[`arch/heap-cliff-case-study.md`](arch/heap-cliff-case-study.md)。

**实例三（W4.1 细块视图，2026-12-21）**：峰值 47.10% 里 5,937,048 tryte（11.81 点）是降低 + 汇编期放不进碎洞的大请求——
降低点 8,961,327 空闲碎成约 1,600 个洞（最大 246,510），`prog` 2,399,364、LABS / PLABS 各 589,824、标签哈希槽表 294,912–589,824
全部顶高 brk。修法 = 固定块长 3^6 = 729（prog 每块 6,561 tryte、标签表每块 13,122 tryte）逐块分配、访问入口唯一（`selfhost_std_lock`
L15）：`prog` 细块原型 42.40%，加标签表细块 **40.71%（−6.39 点）**；实现后实测 **40.87%**、降低后增长 **4,168,926 → 996,489**
（新判据 E ≤ 3^13 = 1,594,323，`tests/w41_streaming_memory.py` 行为锁）。块越粗收益越小（531,441 tryte 的块反而 +0.58 点）、
「整块预留」是错的工具（+0.70 点，比不做还差）、token 段粒度 / 关回收 / `main` 缓冲都不是出路——读数与压测表见
[`rfc/rfc-w41-streaming-memory.md`](rfc/rfc-w41-streaming-memory.md)；`uint32_t` 在 guest 是 9 tryte（prog = 266,596 槽 × 9）。

**S2.1 共享 master 改锚（2026-12-25）**：`tests/w41_streaming_memory.py` 默认改吃 `tests/_selfhost_master.py`
的共享 lazy 自编译（与 `selfhost_l3` / `selfhost_heap` 共用一次 stage1/stage2 + 宿侧 `TRV_VM_TELEMETRY`
telemetry）；判据 E 仍 ≤ 3^13、B 峰值验收仍 ≤ 45%。`TRV_W41_EAGER=1` 为 opt-in，保留原 eager 锚定口径
（强制 eager 是保持 W4.1 判据 E 原锚定，不是 lazy 未生效）。判据/阈值未放宽，实现与影子校准见
[`arch/w53-s2-closeout.md`](arch/w53-s2-closeout.md)。**注意**：eager 实测峰值 37.8841%（19,042,848）超过 33% 硬停，仅属 `TRV_W41_EAGER=1` 显式 opt-in 观测模式，**不参与生产/全量门禁**；生产默认 lazy 为 28.3466%。后续 G4-0 / SPLIT-CC / 任何前端重构验收除 heap、C2、diffid 外还必须记录 `DIAG_ASM rounds`（S1.1 悬崖 6→8 教训；无法解释增多按熔断 #6 停手）。

**HEAD（`fc1cfb3`）排查**（阈值 64KB；20 个站点、115 次事件、66 次触发 brk 增长；全表见
`arch/f3a-heap-account.md` §七）：

- 峰值在 `assemble_all` 返回时就已到顶（24,182,748，与官方探针 24,182,982 差 234 来自插桩行）；
  assemble 段的 4,423,005 全部是三个大请求：`prog` 2,063,619 + 标签哈希 `lh_build` 1,474,614 +
  `add_label` 884,772。
- `cg_out_release` 之后最大空闲块 2,976,174；`off[]` 请求 2,063,034（每条指令 9 tryte），余量
  913k，是**现存最大的悬崖**——越界即 brk +2.06M（+4.1%，直接穿过 50% 红线）。排独立小批
  （抽稀成检查点表或分块），不与覆盖片混。
- `stream`（65,536）余量 847k，安全。`.trvo` 导出路径不产出自举探针，**未测**。

## 持续：brk 单调（G-BRK-MONOTONIC，2026-12-15 用户裁决）

**guest `brk` 只增不减，先占后放的优化策略一律无效。降堆必须在「峰值前发生的分配请求」上做——减少
请求量或改变请求大小。** 三条推论：

1. **先分配、之后释放的优化一律不降峰值**（把大块拆小再 free、拷完立刻 free、峰值后收缩容量、
   峰值过后 `free` 大对象）：峰值只由**到达峰值之前**发生的分配请求决定；释放只增加空闲块，
   不改变历史最高 brk。
2. **读数口径**：判断堆改动是否有效看 `tests/selfhost_heap.py` 的 brk 高水位与
   `tools/heap_phase_probe.py` 的阶段表（`brk` / `maxhole` / `freesum`），**不看**存活对象总量或
   释放后的空闲合计。
3. **与 G-ALLOC-CLIFF 的分工**：G-ALLOC-CLIFF 管「一次请求是否跨过当前最大空闲块」——请求本身可以
   通过分块 / 减小尺寸避免抬高 brk；G-BRK-MONOTONIC 管「请求发生之后的释放不省高水位」。两条合起来：
   要在峰值前减小请求，并优先用能放进现有空洞的尺寸。

**实例（A1/A2，2026-12-15 晚）**：A1 把 `LABS`/`PLABS` 定稿后收缩到实际条数（24,248,880）、
A2 在 `rec_concat_blocks` 里边拷边释放 slab（24,244,803），对基线 24,243,282 都无下降，两项均
回滚。审计实测抬高 brk 的是峰值前的两次大请求：`rec_concat_blocks` 的 RECF 单块 2,208,843 与
`assemble_all` 的 `prog` 2,117,412。结论与后续 P2 决策见
[`arch/heap-slim-audit.md`](arch/heap-slim-audit.md) §六–§九。

## 持续：一般 C 双轨常态门禁（G-HIR-DUALTRACK，Wave 1 W1.6，2026-12-20）

**编译器自身源码与语料在 `TRV_HIR_EXPR=0`（旧路径）/ `=1`（IR 路径）两轨上按对象文件编译，必须 0 崩、0 错编
（两轨 `.trvo` 逐字节相同）、`HIRFB` 归零、IR 路径函数占比不跌破棘轮下限。** 起因：2026-12-20 审核查出的 #103–#106
都只在 IR 路径上出问题，而此前的双轨扫掠只到 `tests/corpus`（`hir_dual`）与 77 份降级 C（`x1_preflight`），不含编译器
自身源码（[审核页](arch/m3-m4-completion-audit.md) §五、§十）。套件 `tests/hir_general_c.py`。

1. **触发条件**：每一次提交——快车道与全量车道都跑（`tests/run_all_tests.py` 登记，`slow=False`，实测约 68 秒）。
   `--red`（变异自证，实测约 7 分钟）在改套件、改准入判据或改发射逻辑之后手动跑。
2. **扫掠面**：`tests/corpus/**/*.c`、`tests/matrix/*.c`、`cc/*.c`、`cpp/c/*.c`，自举包含路径，按对象文件编译。
   模式 0 就编不了的文件单列打印、不计入判据、不算 PASS（2026-12-20 实测 14 份：`c11_c23` 的 `@reject` 负例 9 份、
   静态数据越上限的 `declit_whitebox.c`、tri-tcc 专用库 `binmem.c` / `mem_bytes.c` / `guest_math.c`、host-only 的
   `firmware.c`）。防真空下限：模式 0 可编文件 ≥ 110、函数 ≥ 2,200。
3. **诊断口径**：只认「IR 路径发出了模式 0 没有的诊断行」——裁决行（`HIRFN` / `HIRFB` / `HIRSTATS`）与产物通告行先剥掉，
   再与模式 0 的诊断行做差集；语料自带的 `#warning` 两轨都发，不算。
4. **白名单**（`tests/golden/hir-dualtrack-whitelist.yaml`，受限 YAML 子集，遇到不认识的行硬报错）：只收「两轨都对但字节不同」
   且差异钉到**单个函数**的形态。条目七字段齐全；该文件两轨按函数切块（`FUNC … ENDFUNC`）后前导段与其余函数必须逐字节
   相同；点名的函数两轨必须确实不同（回到相同 = XPASS，条目撤销）；该函数必须有 VM 实跑的值探针（宿主 / 模式 0 / IR 路径
   退出码一致，并确认它确实走了 IR 路径）。模式 0 自己错、IR 路径错编，都不准登记——那是缺陷。当前 1 条：`HIR-DUAL-01`
   （`cc/cc.c` 的 `decl_container_init`，等价常量物化）。
5. **棘轮**：`FLOOR = 0.671`（2026-12-21 W2.2-S4 实测 1,528 / 2,273 = 67.2%，留 0.1 点舍入余量；同日 S3 后是 `0.593` = 1,349 / 2,271、
   S2 后是 `0.507` = 1,153 / 2,271、S1 后是 `0.473` = 1,077 / 2,271，首测 2026-12-20 是 `0.303` = 690 / 2,270）。W2.2 每片落地时把下限抬到新实测值；
   回退函数的阻塞分布、切片清单与每片的开工口径见 [`arch/m3-hir-fallback-survey.md`](arch/m3-hir-fallback-survey.md)（W2.1）；
   跌破 = 准入收紧或回退变多，确属有意收紧时经确认后下调并在提交说明里写明原因。
6. **变异自证**（`--red`，四注入必红）：① 回退 H1 修复（#103）→ 非白名单文件两轨不同；② 重开准入漏洞（#106）并让字符串
   字面量降不下去 → `HIRFB` 重新出现（2026-12-21 W2.2-S3 起：扫掠面上原来唯一踩得到这个洞的形态是「局部数组实参之后跟
   字符串字面量」，字符串能降之后单独重开漏洞不再产生 `HIRFB`——原注入实测 5 / 1 抓不到；不叠加的洞本身由
   `tests/hir_fallback.py` 的准入层段钉住）；③ 关掉 IR 路径 → 覆盖率跌破下限；④ 假白名单条目（两轨其实相同）→ 必须判 XPASS。

**两个分母要分开写**：修复批次的扫掠（审核页口径 (c) 的 607 / 2,010）对语料组不带包含路径；本门禁给语料组带上自举包含
路径后，`tests/corpus` 模式 0 可编 37 → 45 份、函数 51 → 311（`type_whitebox.c` 150、`arena_unit.c` 58、`libc_whitebox.c` 45 等），
两轨逐字节相同 45 / 45、HIRFB 0。门禁全表读数是 **114 份 / 2,270 函数、IR 路径 690 = 30.4%**（2026-12-21 W2.2-S1、S2 之后
**114 份 / 2,271 函数、IR 路径 1,153 = 50.8%**、S3 之后 **1,349 = 59.4%**、S4 之后 **114 份 / 2,273 函数、1,528 = 67.2%**——多出的 1 个函数是 `cc/cc.c` 里新增的 `hir_lint_t`，S4 的两个查表再添 2 个），
不是 (c) 的分母。

**配套回归锁（W2.2 每片一把，改准入判据之前先落地、改前实跑必红）**：S1 字标量口径 = `tests/hir_word_scalar.py`
（7 种被放宽的类型 + int / 枚举两个对照 × 17 形态 = 135 格；宿主 / 模式 0 / IR 路径三列退出码 + `HIRFN` 准入钉；
改前 699 / 107、改后 806 / 0、`--red` 五变异 7 / 0；快车道 + 全量车道，约 20 秒）；S2 条件位无符号比较 =
`tests/hir_cond_unsigned.py`（4 种无符号类型 + 2 个有符号对照 × 17 形态 = 102 格；改前 548 / 60、改后 608 / 0、`--red` 四变异 6 / 0；
快车道 + 全量车道，约 20 秒）；S3 字符串字面量 = `tests/hir_str_literal.py`（字符串在表达式里的 22 种出现位置；改前 110 / 22、
改后 132 / 0、`--red` 三变异 5 / 0；快车道 + 全量车道，约 5 秒）；S4 变参调用 = `tests/hir_variadic_call.py`（变参调用在调用方函数里的 26 种出现位置；
改前 131 / 26、改后 157 / 0、`--red` 三变异 5 / 0——第一稿里「变参位置不做缺省实参提升」的变异体实测抓不到（落位类型不进发射器），已拿掉；
快车道 + 全量车道，约 5 秒）；插队缺陷 #109（退化的局部数组名带 `ptr(数组)`：指针 ± 整数的缩放 / 被减数在左的指针差 / 以它为地址的存储宽度三个消费点；准入不变、不是分片）= `tests/hir_arrdecay_arith.py`（11 种元素类型 × 15 形态 + 7 对照 = 172 格，对照含 5 个真·指向数组的指针；改前 740 / 292、改后 1,032 / 0、`--red` 四变异 5 / 0——退化类型退回 / T11 放行子句删除 / 指针 ± 整数不缩放 / 指针差不除；约 30 秒）；插队缺陷 #110（两个指针的 `>` 作值时按指针差发射：`hr_emit_ptrarith` 的 `n->op` 守卫；准入不变、不是分片）= `tests/hir_ptr_cmp.py`（5 种被指向类型 × 10 种值位置 + int 专属 1 格 + 34 对照 = 84 格，对照含同一个函数的另两个分支（指针差两个方向、指针 − 整数）与指针的复合赋值 / ++ / --；改前 404 / 100、改后 504 / 0、`--red` 五变异 6 / 0——守卫删除 / 守卫连带排除指针差 / 通用比较表 GT 发成 < / EQ 发成 != / 值位置复合赋值的合成读节点丢对象类型；约 12 秒）；插队缺陷 #107（词法层的转义序列：模式 0 与 IR 路径共用词法层，与 IR 路径无关、不是分片）= `tests/lex_escape.py`（字符串 21 格 + 字符字面量 13 格 + 对照 14 格 = 48 格，四列退出码——宿主 clang / `TRV_HIR_EXPR=0` / `=1` / 自举列（guest 里的编译器编每一格再跑）；修前 256 / 80、第一版修复 315 / 21、修后 336 / 0、`--red` 七变异 11 / 0——前五个变异看宿主三列，后两个「截断改回 &0xff」要求宿主三列仍全绿、自举列必红；约 35 秒）。各片记录见
[`arch/m3-hir-fallback-survey.md`](arch/m3-hir-fallback-survey.md) §十一。

**验收记录（2026-12-20，`cc.c` 未动、堆沿用 23,346,936 = 46.4%）**：默认跑 241 / 0（全表输出：`tests/corpus` 45 份 / 311 函数 /
IR 113 = 36.3%；`tests/matrix` 9 / 148 / 33 = 22.3%；`cc/*.c` 13 / 1,243 / 364 = 29.3%；`cpp/c/*.c` 47 / 568 / 180 = 31.7%）；
`--red` 6 / 0（428 秒：① 两轨逐字节相同 113 → 109、白名单内差异 1 → 0；② `HIRFB` 0 → 1；③ IR 路径 690 → 0、`HIRFB` 690；
④ 假条目判 XPASS）；经测试表入口 `python3 tests/run_all_tests.py --only hir_general_c`：合计 1 套 67.7 秒 PASS 1 / FAIL 0。
首跑 220 / 5 的 5 个红都是诊断判据写宽（不分大小写的 `error|internal|warning` 命中裁决行里的函数名
`type_error` / `lex_error` / `sema_error`，以及语料自带的 `#warning`），改成第 3 条的差集口径后转绿——不是编译器的缺陷。

## 持续：测试脚本路径纪律（G-SCRIPT-PATHS，2026-12-21 用户裁决；纪律，不是一票否决点）

**规则**：仓库内的脚本不往仓库外写文件。草稿一律落在仓库 `tmp/` 下（变体测量的草稿落在变体树自己的 `tmp/` 里）；命令行与落位路径不带 `../`。

**为什么单列**：2026-12-21 做堆台阶的变体二分（[案例页](arch/heap-cliff-case-study.md)）时，`tests/selfhost_heap.py` 按入口所在目录算依赖的
相对路径，变体树比 `cc/` 深，`<stdckdint.h>` 转发头的落位路径带出 `../`，在仓库之外建了目录（已清理）。同一次盘点（AST；受控 `.py`
路径 359 个，含 6 个根目录符号链接，真身 353 个）：64 个脚本建临时文件、219 处调用，其中 **187 处不带 `dir=`——全落系统临时目录**；另有
显式系统路径 `tools/probe_selfhost.py` 三处、`bench/` 三个脚本六处。`selfhost_std_lock` 的 L9 只查 `/tmp`、`/var/tmp`、`gettempdir(` 三种
字面量，拦不住不带 `dir=` 的调用。

**做法：一处钉，不逐处补 `dir=`**。`tests/_bootstrap.py` 在 import 时把 `tempfile.tempdir` 与环境变量 `TMPDIR`（非 POSIX 是 `TMP` / `TEMP`）
钉到仓库 `tmp/sys_tmp/`；`tests/_build_cache.py` 跟着 import，所以凡拉起构建的套件都已钉；子进程（宿主编译器、Python 参考后端、git）经
环境变量继承。187 处调用点一行没动。静态判据只要求「建临时文件的模块必须已钉」——新写的脚本漏了会被抓。

**判据**：`tests/test_script_paths.py`（红锁 `b2757ce`、修复 `9c854c1`；修前 5 PASS / 11 FAIL，修后 16 / 0；2026-12-21 维护项加 A5 / A6 后 **18 / 0**，`--red` 十二注入 12 / 12）：
- **A 运行期钉**：子进程里环境变量先被指向仓库内的一个诱饵目录，`import _bootstrap`（或只 `import _build_cache`）之后 `tempfile` 的默认
  临时目录与 `TMPDIR` 都必须恰是 `tmp/sys_tmp`——不是诱饵、不是系统临时目录；孙进程继承；不带 `dir=` 的 `mkdtemp` 落在 `tmp/sys_tmp` 里。
- **B 静态判据**（AST；范围 = 仓库全部受控 `.py`，`third_party` 除外，根目录符号链接按真身去重）：B1 建临时文件 / 目录或取 `tempfile`
  默认临时目录的模块必须已钉；B2 不出现系统临时目录字面量（`/tmp`、`/var/tmp`、`/private/tmp`、`/private/var/folders`）与
  `os.path.expanduser`。两张登记表都对数据校验、只减不增：例外表 `PIN_EXEMPT`（条目必须仍有临时文件调用）、登记针 `NEEDLE_ALLOW`
  （L9 白名单里被检索的两个串，针必须仍在）。
- **C 落位不逃逸**（写守卫：`sys.addaudithook` 在动作发生之前拦下允许范围之外的写——拦下即什么都没建；守卫自己先用修前的落位写法
  证明确实会拦，拦下的目的地在仓库之外）：`unity_deps` 取变体树自带的转发头、树里没有才退回仓库的，主树闭包不变；
  `selfhost_heap.stage_sources` / `heap_phase_probe.stage_deps` / `hir_fallback_survey.stage` 在「只带 `cc/`、嵌在 `tmp/` 下三层」与
  「自带转发头」两种变体树上都不带 `../`、不逃出 scratch。
- **A5 / A6（2026-12-21 维护项）**：`cc/cc_backend.py` 单独 import 也自钉（子进程测 `tempfile` 默认目录 == `tmp/sys_tmp`，诱饵不作数）；
  `run_all_tests.sweep_sys_tmp` 只删 `tmp/sys_tmp` 里超 24h 的条目、留新鲜条目（合成目录实测）。
- **D 钩子**：`.githooks/pre-push` 写全量日志之前先 `mkdir -p tmp`（干净检出的 worktree 没有 `tmp/`，段 42 因此误报过全量红）。

**变体测量的一等选项**（取代原先的 scratch 包装脚本）：`python3 tests/selfhost_heap.py --src-root <变体树> --tag <名>`、
`python3 tools/heap_phase_probe.py --src-root <变体树> --tag <名>`。变体树只需带 `cc/`、须在仓库内；草稿落它自己的 `tmp/`。实测
（2026-12-21）：同一份源码在主树默认口径与「嵌在 `tmp/` 下三层、只带 `cc/`」的变体树上，自举堆峰值都是 **23,676,183 = 47.1%**；
相位探针在变体树上 19 站点 / 124 事件 / 73 次 brk 增长，行号对账相符。

**登记例外（不在本纪律内，如实列出）**：
- `cc/cc_backend.py`（Python 参考后端）：**已自钉**（2026-12-21 用户裁决）——import 时把 `tempfile.tempdir` 与 `TMPDIR` 钉到仓库
  `tmp/sys_tmp`，单独运行也不再落系统临时目录；静态判据认不出自钉写法，仍登记在 `PIN_EXEMPT` 并注明，行为由 A5 子进程实测。
- `cc/cc.c` 的 `/tmp/map.dump`、`/tmp/labs.dump`：编译器里的调试转储路径，不是测试脚本（L9 白名单存量）。

**边界与读法**：
- 这是纪律不是一票否决点：本套件红了按普通门禁红处理，不触发停手条款。
- `tmp/sys_tmp/` 会积存（系统临时目录有操作系统定期清理，仓库 `tmp/` 没有）：快车道一轮实测从 19 项 / 88 KB 涨到 392 项 / 9.7 MB
  （+373 项、约 9.6 MB）。**已做自动清理**（2026-12-21 用户裁决）：`run_all_tests.py` 每次开跑前 `sweep_sys_tmp()` 删超过 24 小时没动过的
  条目（有删除时打印一行）；手动清：`rm -rf tmp/sys_tmp`（下次 import 自动重建）。
- 沙箱实测（2026-12-21，手跑、不是门禁；`sandbox-exec` 只在 macOS 有）：拒绝写 `/private/var/folders` 与 `/private/tmp`，原先往系统
  临时目录写文件的 8 个套件（ISA 完整性 86 / 0、mbwc 22 / 0、cport lexer 144 恒等、parse 130 / 0、reject 130 / 0、cli 12 / 0、
  amp 22 / 0、本套件 16 / 0）全部 rc=0。
- 修复笔的 pre-commit 快车道：238 套 401.0s：PASS 238 / FAIL 0（套数 237 → 238，新增本套件；日志 `tmp/x1gateneg/w29/commit_fix_hook.log`，gitignore）。
