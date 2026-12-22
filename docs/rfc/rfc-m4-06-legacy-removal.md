# RFC-M4-06：W2.4 残余 `expr_type_adt` / `Node*` 的 legacy 退役——阶段性计划

状态：**受理（暂缓删除，2026-12-23 用户裁决；Phase 1/2/3 计划落盘）** ｜ 提交：2026-12-23 ｜
来源线：M3（内部；通知 M4）｜相关：W2.4 尾账、[`w24-tail-audit.md`](../arch/w24-tail-audit.md)、
[`w24-removal-inventory.md`](../arch/w24-removal-inventory.md)、[`RFC-M4-04`](RFC-M4-04-符号表与Typed-HIR的AST边界.md)、
[`w22-remaining-reorder.md`](../arch/w22-remaining-reorder.md)、`tests/hir_backend_purity_lock.py`、
`tests/hir_type_annot_lock.py`、`tests/hir_ast_boundary_lock.py`

## 一、输入特征与现状（实测）

当前树 `HEAD 3d4cb58`，`cc/cc.c` 21,915 行 / sha16 `b28453f47c9c14ab`。W2.4 已完成的 ①b/①c：
HIR 准入门/降低族 `expr_type_adt` 0 次；HIR 发射器族 0 `expr_type_adt` / 0 AST `Node*`；
`SymFn` 表后装载器/容器 0 假 AST；`emitf` 退役；边界允许表 30 函数/42 次 + 6 原型
（`tests/hir_ast_boundary_lock.py` 3/0）。**仍未动的残余只在 legacy / parser 侧**：

| 项 | w24 审计口径（`w24-tail-audit.md`，`3b3d0c1`/`a943feb` 后） | 当前复核（去注释词法计数，2026-12-23） |
|---|---:|---:|
| `expr_type_adt(` 全文件 | 165 次 = HIR 族 0 + legacy/parser 164 + 预标注 `ast_annot_expr` 1 | 165 次（含 3 处前置原型；HIR 族函数体内 0；分布在约 47–49 个 legacy/parser 函数） |
| AST `Node *`（排除 `HirNode*`） | 476 次（含 424 legacy/parser 类 + 边界允许表 30 函数/42 次 + 6 原型） | 去注释字符串词法 473 次（HIR 边界锁定 30 函数/42 次+6 原型不变；HIR 发射器/容器 0） |
| `TRV_HIR_EXPR=0` 逃生舱 | 保留；旧路径仍是 fallback 与双轨比对的 mode 0 | 当前全表 B0 回退 **119**（113 准入 + 6 gate；`w22-remaining-reorder.md`），全部依赖 legacy 发射 |
| HIR 文本 `--hir` / X1 生产者 | 无 AST；C++ 子集；W3.7a 默认直出 | `cpp_ir_dual` 48 文件/267 函数/4674 节点两轨逐字节；`x1_preflight` 513/513 |

输入特征（最小例）：`cc/cc.c` 的 `fsem`（`expr_type_adt` 21 处）、`float_slot_node_need`（14）、
`expr_type_calc`（13）、`eval_store`（11）、`fsem_stmt`（9）、`s_static`（8）等 legacy 函数仍用
`expr_type_adt(Node*)` 从 AST 推导类型；带 `Node *` 的 AST 节点是 C 解析器/legacy 后端的主表示。
这不是 HIR 缺口，而是 **legacy 后端本身尚未退役**。

## 二、为什么现在不能直接删

- **`expr_type_adt` 是 legacy 语义查询，不是 HIR 字段**：W2.4-①b 只把 HIR 准入/降低族迁到
  `ast_annot_stmt` 预标注后的 `ast_node_ty`；legacy `fsem`/`eval_*`/`gen_*`/`s_static` 仍在生成路径前
  用 `expr_type_adt` 做诊断/类型传播，删除会让 119 个回退函数和 `TRV_HIR_EXPR=0` mode 0（双轨 oracle）
  全部失能。`tests/hir_dual.py`、`hir_general_c.py` 的 mode 0 对拍也依赖这条路径。
- **`Node *` 是 parser/legacy 的 AST 载体**：W2.4-①c 只去掉了 `--hir` 装载器的假 AST；C 前端仍要
  解析成 `Node` 再降 HIR（`hr_lower(Node*, HirCtx*)` 的 30 函数/42 次边界就是为此保留）。先删
  parser/legacy `Node*` 等于在没有 Typed-AST 之前重写整个 C 前端/旧后端，超出本 RFC 与当前里程碑范围。
- **当前收益不成立**：删除 legacy 代码不会减少 HIR 路径产物（非浮点/浮点产物由 HIR 发射器决定），
  当前自举堆 15,959,997 = 31.75%（W3.8 实测）不是瓶颈；删错会破坏 fallback、双轨 oracle 与
  大量 11k+ 行的 `cc/cc.c` 自举链。
- **C++ 降级 C 文本路径不是 legacy**：它是 X1/模式 0 的**测试对照 oracle**，不是待删的 C 前端 legacy
  路径；按用户裁决在 **W5.3 之后**再退役，不并入本 RFC 的 Phase 1–3 删除范围。

## 三、阶段性计划（Phase 1/2/3；当前执行 Phase 1）

| 阶段 | 时间窗（用户口径） | 工作 | 退出门槛 |
|---|---|---|---|
| **Phase 1：清空 119 回退** | M5 前段，约 1–1.5 个月 | 按 B0 顺序清理当前 119 个回退函数：S18 FLOAT 28 → S19 AGGINIT 43 → S20 STATIC 14 → S21 STMT 9 → S22 COMPLIT 8 → S23 VOLATILE 4 → S24 VARARG（gate）4 → S25 INCDEC 1 → S26/并入 OTHER 13；另含 6 个函数级 gate（4 vararg 定义 + 2 `double` 返回，随 S24/S18 处理）；S25 mul-lit-chain 已取消（非回退）。每片红锁先行、四道门 + 堆实测 + 账本。 | 全表 `TRV_HIR_EXPR=1` 下回退 119 → 0（含 gate），两轨字节恒等/白名单可审计；`hir_general_c` 等回归全绿 |
| **Phase 2：`TRV_HIR_EXPR=0` 去留裁决** | 约 1–2 周 | 在 Phase 1 后向用户交付只读评估：逃生舱/旧路径删还是留。**用户裁决二选一**：① 删除 → 进入 Phase 3；② 保留 → 冻结 legacy 特性（只修缺陷、只减不增），不进入 Phase 3 删除。 | 用户书面裁决 + 风险评估（自举链、双轨 oracle、门禁影响） |
| **Phase 3：删除 legacy 代码** | M5 中段，约 2–4 周（仅裁决①时） | 删除 legacy `eval_*`/`gen_*`/`s_static` 等旧后端；处理 `expr_type_adt` 164 处与 AST `Node*` 424 类词法计数（边界允许表需重新盘点）；parser→HIR 的 Typed-AST 直接路径；每步 diffid、L3 固定点、`hir_dual`/`hir_general_c`、`cpp_ir_dual`、全量门禁与堆实测；旧测试/门禁同步迁移，不得保留死路径。 | legacy `eval/emit` 调用点 0、`TRV_HIR_EXPR` 开关退役或仅作诊断；全量门禁、L3、堆与 diffid 全绿；无静默回退 |

### 立即措施（不阶段化，持续生效）

1. **冻结 legacy 特性**：Phase 1 期间不向 legacy 路径新增语言特性/新节点；新特性只走 HIR 路径
   （S18 仅接既有浮点节点，不扩 legacy）。
2. **三锁只减不增**：`hir_backend_purity_lock.py`（HIR 发射器 0 AST/0 `expr_type_adt`）、
   `hir_type_annot_lock.py`（HIR 准入/降低 0）、`hir_ast_boundary_lock.py`（30/42+6 允许表）保持；
   新增 `Node*`/`expr_type_adt` 在 HIR 边界出现即回归失败。
3. **不新增 legacy 测试**（新测试只钉 HIR 路径或双轨对拍）；旧测试若必须迁移，按阶段另批并留红锁。
4. **不做**：不为了计数好看把 `expr_type_adt` 改名/包宏；不加第二套类型推导；不在 S18–S26 中混删
   legacy（保持 1 原子任务 = 1 类动作）。

## 四、对 C 侧的影响（受理判据）

| 判据 | 结论 | 证据 |
|---|---|---|
| 1 C 侧产物不变 | 当前不删代码，基底不变；Phase 3 才改产物路径 | W3.8 隔离全量 286/286（826.5s）、diffid 53→52/52+4/4+ASan0、L3 固定点 PASS（`tmp/w38-full.log`、`tmp/w38-diffid.log`）；HIR 三锁全绿 |
| 2 堆不越线 | Phase 1 每片独立实测（S18 硬约束 ≤33%，48% 触线即停）；Phase 3 删除预计降堆但须实测 | 当前 15,959,997 = 31.75%；S18–S26 预算见 `w22-remaining-reorder.md` |
| 3 合自举子集 | Phase 1 每片满足；Phase 3 仍须满足自举子集 | 设计与每批验收按 RFC 通用判据 |
| 4 有生产者也有消费者 | 不适用当前（无新节点/无契约变更）；Phase 3 删除必须生产者/消费者同步 | 现有 HIR 三锁保持 |
| 5 不新增第二套语义 | 满足（不引入新路径） | `expr_type_adt`/`hir_conv_classify` 仍各守原文；Phase 3 前不复制语义 |
| 6 带回归护栏 | 满足（保留三锁；删减阶段另补红锁） | `hir_backend_purity_lock.py`、`hir_type_annot_lock.py`、`hir_ast_boundary_lock.py`、`hir_dual.py` 1144/0、`hir_general_c.py` 231/0、`cpp_ir_dual` 全绿 |

## 五、替代路径

- **方案 A：立即删 legacy/parser 的 164/424**：不可行——119 个回退函数与 mode 0 双轨 oracle 直接失效；
  需先重写 parser/legacy 或等 Phase 1 清零，且会改变 `cc/cc.c` 自举链；不采用。
- **方案 B：只把 `expr_type_adt` 调用迁到 `ast_node_ty`（保留 legacy 发射）**：可在 Phase 1 收口后做
  只读盘点 + 分片迁移，但当前 legacy 的 `fsem`/`eval_*` 不保证都已有 `Node.ty` 预标注；收益仅
  源码清洁/可删 1 个 helper，需大量字节恒等与堆验证，**不提前**；若 Phase 2 选择保留 legacy，再按
  只修缺陷原则评估。
- **方案 C（已采纳）：按 Phase 1 → Phase 2 裁决 →（若删）Phase 3 推进**：当前保留现状 + 三锁 + 冻结
  legacy，先清空 119 回退，再按用户裁决处理开关与 legacy 删除。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 2026-12-23 | 暂缓删除，改为阶段计划（Phase 1/2/3） | 当前删除破坏 119 回退与双轨 oracle；先清回退，再由用户裁决开关去留；C++ 降级 C 文本留作 oracle 至 W5.3 后 | 本 RFC + 文档提交（Phase 1 随 S18 起） |
