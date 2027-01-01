# TriRV 文档总索引与管理规范（`docs/README.md`）

状态：**现行文档管理入口**（2027-01-01 建立；每次整理/归档后更新）
原则：**规范与技术进专题目录；已完成/一次性记录归档；根目录只保留活跃治理、决策、计划和跨领域文档；每个目录有索引，每篇文档有去处。**

> 根 `AGENTS.md` 仍管工程纪律；[`DECISIONS.md`](DECISIONS.md) 管决策；[`TASKS.md`](TASKS.md) 管任务；本文件只管**文档放哪、叫什么、怎么找、何时归档**。

## 一、目录地图

| 位置 | 职责 | 入口/规则 |
|---|---|---|
| [`docs/isa/`](isa/README.md) | ISA 规范、编码/字段、ABI、浮点/压缩等扩展设计、算术/数学对齐、硬件边界、RISC-V 对标 | [isa/README.md](isa/README.md) |
| [`docs/fpga/`](fpga/README.md) | FPGA 原型验证与 ASIC/MPW 硬核参考：4320 CSR 路线 A/B、54×80 仅 ASIC 目标、验证契约、黄金向量、报告（硬核实现前置） | [fpga/README.md](fpga/README.md) |
| [`docs/arch/`](arch/README.md) | 架构图、流水线/数据结构生命周期、HIR/类型/内存安全/门禁设计图（已有目录） | [arch/README.md](arch/README.md) |
| [`docs/rfc/`](rfc/README.md) | 跨里程碑契约变更 RFC（M3/M4 线、ABI 变更） | [rfc/README.md](rfc/README.md) |
| [`docs/reports/`](reports/README.md) | 外部/阶段评审报告（HTML 等） | [reports/README.md](reports/README.md) |
| [`docs/tech-debt/`](tech-debt/README.md) | 技术债/放宽台账（机器可读放行表） | [tech-debt/README.md](tech-debt/README.md)；消费方见 `tests/lsan_audit.py` 等 |
| [`docs/archive/`](archive/README.md) | 已完成、被取代或一次性记录（推送段、交接、已完成审计/快照/ABI） | [archive/README.md](archive/README.md) |
| [`docs/`](.) 根目录 | 活跃治理/决策/计划/跨领域文档 + 特权架构规范（68 份，见 §四） | 仅按 §三 的例外规则新增 |

**已归档但还在被引用的文档**：路径已更新到 `docs/archive/...`（如 `PUSH-SEGMENT-*`、`HANDOFF-*`、`COVERAGE_MATRIX`、`P2-STRICT-COVERAGE`、`P0-1-strlen-audit*`、`P8-AUDIT`、`TCC-RADIX-AUDIT`、`C99-CORPUS-REPORT`、`ternary-abi-minimal`、`GUEST-ABI-PHASE-S-V`）。归档文档是**历史证据**，不是现行契约；现行口径见 `docs/isa/trirv-isa-spec-v1.0.md`、`DECISIONS.md` 与 `isa/isa.py`。

## 二、现行核心入口（先看这些）

| 需要什么 | 看哪里 |
|---|---|
| 动手前的工程/裁决纪律 | [`../AGENTS.md`](../AGENTS.md) |
| 当前任务与进度 | [`TASKS.md`](TASKS.md) |
| 已批准决策与 ADR | [`DECISIONS.md`](DECISIONS.md)、`ADR-*.md` |
| ISA 规范/编码/ABI | [`isa/README.md`](isa/README.md) → `trirv-isa-spec-v1.0.md`、`trirv-isa-contract-review.md` |
| 架构图/数据流/不变量对应 | [`arch/README.md`](arch/README.md)、[`INVARIANTS.md`](INVARIANTS.md) |
| 门禁与支持级 | [`hard-gates.md`](hard-gates.md)、[`support_tiers.md`](support_tiers.md) |
| 契约变更流程 | [`rfc/README.md`](rfc/README.md) |
| 已完成历史记录 | [`archive/README.md`](archive/README.md) |
| 变更后的验证入口 | [`hard-gates.md`](hard-gates.md) + `.github`/`tools/gate_*.sh` + `tests/run_all_tests.py` |

## 三、文档放置、命名与维护规则

### 3.1 放置判据（先问“它回答什么问题”）

1. **ISA 规范/编码/ABI/浮点/压缩/算术/硬件边界/对外 RISC-V 对标** → `docs/isa/`。
2. **架构图、流水线、生命周期、不变量↔代码对应** → `docs/arch/`（遵循其 README 的文本格式/三对应约束）。
3. **跨里程碑/跨线契约变更提案** → `docs/rfc/`（RFC 流程与受理判据见其 README）。
4. **外部/阶段评审报告（HTML 等）** → `docs/reports/`；**技术债/放宽台账** → `docs/tech-debt/`。
5. **已完成、被取代或一次性证据** → `docs/archive/<类型>/`（判据见 §3.3）。归档后不再修改结论；如需更正，新建说明并在索引标注。
6. **只有以下活跃内容留在 `docs/` 根**：治理/入口（TASKS/DECISIONS/INVARIANTS/hard-gates/support_tiers/OWNERSHIP/CODING-STYLE）、宪章与总契约（TRIRV-PLATFORM-AND-BOOTSTRAP/TRIRV-COMPLETE-FUNCTIONALITY）、ADR 决策记录、里程碑/计划/线程/pending、跨领域设计/审计/预研。**新增这类之外的内容应优先放对应专题目录。**
7. **FPGA/RTL 真实验证、硬件布局参考与验证报告** → `docs/fpga/`（入口 [fpga/README.md](fpga/README.md)）；它是硬核实现的前置，不得只以软件计算充当验证。

### 3.2 命名与状态

- 文件命名保持现有风格：规范 `trirv-isa-spec-v1.0.md`/`*-DESIGN.md`；决策 `ADR-*.md`；计划 `*-PLAN.md`/`*-pending.md`；审计 `*-AUDIT*.md`；归档保留原名（便于引用检索）。
- 文首写**状态行**（例如“状态：草案/已批准/已实现/进行中/历史记录/已归档”）；实现类结论按 `AGENTS.md` §2 的标签区分“已实现 / 未实现 / 待拍板 / 默认开关 / 明确出界”，不得把提案写成现行实现。
- 单一真源优先：参数/编码以 `isa/isa.py` 与 `ADR-01-v2-trit40.md` 为准；接口/门禁以 `hard-gates.md`/实际代码为准；文档只引用、不复制第二份真相（需要对照时明确写“对照/快照”与日期）。

### 3.3 归档判据

满足任一即应归档到 `docs/archive/`：
- 任务/阶段**已完成并验收**，文档只保留结果与证据（如推送记录、收尾记录、交接）；
- 已被新文档**取代**（如早期 ABI 草案、旧快照/旧矩阵）；
- 一次性**证据/审计/快照**（日期与提交已固定，不再维护为现行口径）。

**不归档**：仍在生效的规范/ADR/计划/门禁/活跃台账；被代码/测试作为现行契约读取的文档（这类移动前必须同步修改读取方并跑测试）。

### 3.4 迁移操作清单（改目录必做）

1. 先 `git mv`（保留历史），目标目录建立同名索引登记；
2. 更新**所有**引用：Markdown 相对链接、`docs/...` 绝对路径、代码/测试中的路径字符串（如 `tests/cc_itab_lock.py` 这类 `os.path.join(ROOT,"docs",...)`）；
3. 更新 `docs/README.md` / 子目录 README 的索引与计数；
4. 跑 `git diff --check`、文档相对链接检查、受影响的读取型测试（如 `tests/cc_itab_lock.py`）；
5. 提交前检查 `git status`；禁止 `git push --force`；文档跨分支推送写清双分支 SHA 对齐。

### 3.5 更新节奏

- 每批整理/归档后在 §五 追加一行记录；每次新增/移动文档，优先更新对应 README 索引，而不是在根目录新建孤立文件。
- 旧文档的 45-trit/旧计数等历史残留：不静默批量替换；在当前权威文档或该文首加“现行指针/历史记录”说明，逐段清理属独立文档批次。

## 四、`docs/` 根目录保留文档（68 份，按职责分组）

### 4.1 治理、流程与总览（10）

[TASKS.md](TASKS.md)（任务台账） · [DECISIONS.md](DECISIONS.md)（ADR 索引/决策记录） · [INVARIANTS.md](INVARIANTS.md)（不变量清单） · [hard-gates.md](hard-gates.md)（硬门禁总索引） · [support_tiers.md](support_tiers.md)（支持级/门禁分层） · [OWNERSHIP.md](OWNERSHIP.md)（所有权登记） · [CODING-STYLE.md](CODING-STYLE.md)（代码风格门禁） · [TRIRV-PLATFORM-AND-BOOTSTRAP.md](TRIRV-PLATFORM-AND-BOOTSTRAP.md)（平台宪章） · [TRIRV-COMPLETE-FUNCTIONALITY.md](TRIRV-COMPLETE-FUNCTIONALITY.md)（完整功能阶段契约） · [FEATURE-WIDTH-SUPPORT.md](FEATURE-WIDTH-SUPPORT.md)（位宽/语言特性支持矩阵）

### 4.2 ADR 决策记录（19）

[ADR-01-v2-trit40.md](ADR-01-v2-trit40.md) · [ADR-34-review-disposition.md](ADR-34-review-disposition.md) · [ADR-35-encoding-space.md](ADR-35-encoding-space.md) · [ADR-38-musl-full-port.md](ADR-38-musl-full-port.md) · [ADR-39-audit-disposition.md](ADR-39-audit-disposition.md) · [ADR-40-ternary-hole-fetch-contract.md](ADR-40-ternary-hole-fetch-contract.md) · [ADR-50-M23B-CLOSURE.md](ADR-50-M23B-CLOSURE.md) · [ADR-51-TYPE-TERMINAL.md](ADR-51-TYPE-TERMINAL.md) · [ADR-52-INIT-LEAF-VIEW.md](ADR-52-INIT-LEAF-VIEW.md) · [ADR-53-MEMORY-SAFETY-STANCE.md](ADR-53-MEMORY-SAFETY-STANCE.md) · [ADR-54-VERIFY-INFRASTRUCTURE.md](ADR-54-VERIFY-INFRASTRUCTURE.md) · [ADR-55-ALND-DYNAMIC.md](ADR-55-ALND-DYNAMIC.md) · [ADR-56-F1-F7-SCOPE.md](ADR-56-F1-F7-SCOPE.md) · [ADR-57-DEFENSIVE-CODING-RAILS.md](ADR-57-DEFENSIVE-CODING-RAILS.md) · [ADR-58-GATE-SCALE-STRATEGY.md](ADR-58-GATE-SCALE-STRATEGY.md) · [ADR-59-MILESTONE-AND-WORKSTREAMS.md](ADR-59-MILESTONE-AND-WORKSTREAMS.md) · [ADR-ROUTE-B-CONVERGENCE.md](ADR-ROUTE-B-CONVERGENCE.md) · [ADR-60-pure-trit-csr.md](ADR-60-pure-trit-csr.md)（待议；原拟 ADR-26，编号冲突见文内） · [ADR-61-multitarget-family-architecture.md](ADR-61-multitarget-family-architecture.md)（多硬件家族/Profile 统一目标架构；提案/待批准）

> 注：ADR 仍保留在 `docs/` 根（历史决策记录体例）；`ADR-01-v2-trit40.md` 是 ISA 参数冻结来源，`docs/isa/` 内文档均有相对链接指向它。

### 4.3 里程碑、计划、线程与 pending（21）

[M3-M4-PARALLEL.md](M3-M4-PARALLEL.md) · [M3-THREAD.md](M3-THREAD.md) · [M3.5-EXECUTION.md](M3.5-EXECUTION.md) · [M4-THREAD.md](M4-THREAD.md) · [M4-pending.md](M4-pending.md) · [M4-TYPE-MAP-FEASIBILITY.md](M4-TYPE-MAP-FEASIBILITY.md) · [M4-W4-PREASSESS.md](M4-W4-PREASSESS.md) · [M5-pending.md](M5-pending.md) · [M6-pending.md](M6-pending.md) · [ROADMAP-TRIRV-SYS-T1-T9.md](ROADMAP-TRIRV-SYS-T1-T9.md) · [T1_TDD_PLAN.md](T1_TDD_PLAN.md) · [U4-PREFLIGHT.md](U4-PREFLIGHT.md) · [VIRTUAL-VTABLE-PREFLIGHT.md](VIRTUAL-VTABLE-PREFLIGHT.md) · [B3-4-D4-UNBLOCK-PLAN.md](B3-4-D4-UNBLOCK-PLAN.md) · [B4-FCMP-PREFLIGHT.md](B4-FCMP-PREFLIGHT.md) · [B4E-CONTRACT.md](B4E-CONTRACT.md) · [SPLIT-CC-PLAN.md](SPLIT-CC-PLAN.md) · [LLVM_BACKEND_PLAN.md](LLVM_BACKEND_PLAN.md) · [TINYCC_PORT_PLAN.md](TINYCC_PORT_PLAN.md) · [TCC-BACKEND-PLAN.md](TCC-BACKEND-PLAN.md) · [TCC-SECOND-COLUMN.md](TCC-SECOND-COLUMN.md)

### 4.4 架构、设计、审计与技术备忘（17）

[ARCH-ROUTE-B-BLUEPRINT.md](ARCH-ROUTE-B-BLUEPRINT.md) · [ARCH-TRAMPO-PREFLIGHT.md](ARCH-TRAMPO-PREFLIGHT.md) · [ARCH_PLAN_REVIEW-2026-11-24.md](ARCH_PLAN_REVIEW-2026-11-24.md) · [SELFHOST-ARCH-TDD-FUZZ.md](SELFHOST-ARCH-TDD-FUZZ.md) · [trirv-firmware-architecture.md](trirv-firmware-architecture.md) · [GATE-PERF-AUDIT.md](GATE-PERF-AUDIT.md) · [PROJECT_AUDIT_BRIEF.md](PROJECT_AUDIT_BRIEF.md) · [DEGRADED-DIALECT.md](DEGRADED-DIALECT.md) · [EXCEPTION-DESIGN.md](EXCEPTION-DESIGN.md) · [WASM_ROUTE_A.md](WASM_ROUTE_A.md) · [WITNESS.md](WITNESS.md) · [MERSENNE-PRIMES.md](MERSENNE-PRIMES.md) · [Z3-INTEGRATION.md](Z3-INTEGRATION.md) · [TCC_BEHAVIOR_NOTES.md](TCC_BEHAVIOR_NOTES.md) · [P0-1-binary-c-model.md](P0-1-binary-c-model.md) · [PERF_REPORT.md](PERF_REPORT.md) · [trit40-inventory.md](trit40-inventory.md)

### 4.5 特权架构规范（1）

[trirv-privileged-spec-v1.0.md](trirv-privileged-spec-v1.0.md)（按 2027-01-01 指定路径落根；完整特权架构 + 逐条实现状态；后续整理可迁入 `docs/isa/`）

> 这 68 份是**活跃/保留根**文档，不是永久清单；任务完成后按 §3.3 归档，并同步本节与 `docs/archive/README.md`。

## 五、整理记录

| 日期 | 动作 | 结果/说明 |
|---|---|---|
| 2027-01-01 | 建立 `docs/isa/` 与 `docs/archive/`；新增/补全目录 README；迁移/归档与引用更新 | 根 markdown 142 → 65（+本 README 共 66）；`docs/isa/` 15 份 ISA 文档（+目录 README）；`docs/archive/` 62 份（51 push-segments + 2 handoffs + 5 audits + 2 snapshots + 2 abi；+目录 README）；补齐 `reports/README.md`、`tech-debt/README.md` 并在 `arch/README.md`、`rfc/README.md` 加总索引指针；仓库内 Markdown 相对链接与 `docs/...` 路径引用同步更新；`tests/cc_itab_lock.py` 的 ISA 文档读取路径改为 `docs/isa/ternary-isa-design.md`；归档/迁移后文档链接检查无新增断链（仅保留迁移前已知的 11 条，其中 4 条为代码段位宽记号假阳性）。 |
| 2027-01-01 | D-01..D-12 判决落盘：新增特权规范与 ADR-60；ADR-24 补充 | 新增 `trirv-privileged-spec-v1.0.md`（根，按指定路径）与 `ADR-60-pure-trit-csr.md`；根 markdown 65→67（+README 共 68）；更新 `isa/trirv-isa-spec-v1.0.md`、`isa/trirv-isa-contract-review.md`（D 判决表）、`DECISIONS.md`（ADR-24 补充/ADR-60 索引）；**未改源码/生成器**。 |
| 2027-01-01 | 新增 ADR-61：多硬件家族/Profile 统一目标架构（全局规划） | §12 登记 7 Profile 现状与后端支持缺口；新增 `ADR-61-multitarget-family-architecture.md`（提案/待批准）；根 markdown 67→68；仅文档，未改源码。 |

## 六、快速命令

```bash
# 看全局文档树（最多三层）
find docs -maxdepth 3 -type f | sort

# 只看 ISA/归档入口
sed -n '1,80p' docs/isa/README.md
sed -n '1,80p' docs/archive/README.md

# 找会读取 docs 路径的测试/脚本（迁移/归档前先跑一遍）
grep -rn 'docs/' tests tools cc cpp vm isa 2>/dev/null | head -50
```
