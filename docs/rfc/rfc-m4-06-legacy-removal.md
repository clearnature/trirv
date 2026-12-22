# RFC-M4-06：W2.4 残余 `expr_type_adt` / `Node*` 的 legacy 退役评估（只读 RFC）

状态：**草案（2026-12-23，只读评估；不建议现阶段删，待用户裁决）** ｜ 提交：2026-12-23 ｜
来源线：M3（内部；通知 M4）｜相关：W2.4 尾账、[`w24-tail-audit.md`](../arch/w24-tail-audit.md)、
[`w24-removal-inventory.md`](../arch/w24-removal-inventory.md)、[`RFC-M4-04`](RFC-M4-04-符号表与Typed-HIR的AST边界.md)、
[`w22-remaining-reorder.md`](../arch/w22-remaining-reorder.md)、`tests/hir_backend_purity_lock.py`、
`tests/hir_type_annot_lock.py`、`tests/hir_ast_boundary_lock.py`

## 一、输入特征与现状（实测）

当前树 `HEAD 3d4cb58`，`cc/cc.c` 21,915 行 / sha16 `b28453f47c9c14ab`。W2.4 已完成的 ①b/①c：
HIR 准入门/降低族 `expr_type_adt` 0 次；HIR 发射器族 0 `expr_type_adt` / 0 AST `Node*；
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

## 二、现有契约为什么不能直接删

- **`expr_type_adt` 是 legacy 语义查询，不是 HIR 字段**：W2.4-①b 只把 HIR 准入/降低族迁到
  `ast_annot_stmt` 预标注后的 `ast_node_ty`；legacy `fsem`/`eval_*`/`gen_*`/`s_static` 仍在生成路径前
  用 `expr_type_adt` 做诊断/类型传播，删除会让 119 个回退函数和 `TRV_HIR_EXPR=0` mode 0（双轨 oracle）
  全部失能。`tests/hir_dual.py`、`hir_general_c.py` 的 mode 0 对拍也依赖这条路径。
- **`Node *` 是 parser/legacy 的 AST 载体**：W2.4-①c 只去掉了 `--hir` 装载器的假 AST；C 前端仍要
  解析成 `Node` 再降 HIR（`hr_lower(Node*, HirCtx*)` 的 30 函数/42 次边界就是为此保留）。先删
  parser/legacy `Node*` 等于在没有 Typed-AST 之前重写整个 C 前端/旧后端，超出本 RFC 与当前里程碑范围。
- **当前收益不成立**：删除 legacy 代码不会减少 HIR 路径产物（非浮点/浮点产物由 HIR 发射器决定），
  且当前自举堆 15,959,997 = 31.75%（W3.8 实测）不是瓶颈；删错会破坏 fallback、双轨 oracle 与
  大量 11k+ 行的 `cc/cc.c` 自举链。

## 三、建议的变更（本 RFC 结论：暂不删，保留边界棘轮）

1. **本 RFC 不批准删除任何 legacy/parser `expr_type_adt` 或 `Node*`**：当前保留为
   **暂缓项**（用户 M5 计划中的 P2 并行项）；不新建类型节点、不改 parser/legacy 结构。
2. **只减不增继续生效**：`hir_backend_purity_lock.py`（HIR 发射器 0）、`hir_type_annot_lock.py`
   （HIR 准入/降低 0 `expr_type_adt`）、`hir_ast_boundary_lock.py`（30/42+6 允许表，新增必红）
   三锁保持；任何新 `Node*`/`expr_type_adt` 在 HIR 边界出现都按回归失败处理。
3. **重新评估触发条件（门槛式，不设日历）**：
   - W2.2 当前 119 回退清零（S18–S25/后续片完成）且 `TRV_HIR_EXPR=0` 逃生舱是否保留有用户裁决；
   - M5 前端合流（W5.2/W5.3）决定 `tricpp`/C 前端是否共用 typed 前端后；
   - 达到门槛后另立实现 RFC：评估将 legacy `fsem`/`eval_*`/`gen_*` 的 `expr_type_adt` 改为
     `ast_node_ty`（仍保留只读 AST 边界）或随 legacy 后端整体退役；每步必须 diffid、L3 固定点、
     `hir_dual`/`hir_general_c`、`cpp_ir_dual`、全量门禁与堆实测。
4. **不做**：不为了计数好看把 `expr_type_adt` 改名/包宏；不加第二套类型推导；不在 S18–S25 中混删
   legacy（保持 1 原子任务 = 1 类动作）。

## 四、对 C 侧的影响（受理判据）

| 判据 | 结论 | 证据 |
|---|---|---|
| 1 C 侧产物不变 | 本 RFC 不改代码；当前基线成立 | W3.8 隔离全量 286/286（826.5s）、diffid 53→52/52+4/4+ASan0、L3 固定点 PASS（`tmp/w38-full.log`、`tmp/w38-diffid.log`）；HIR 三锁全绿 |
| 2 堆不越线 | 0 增量（不改代码） | 当前 15,959,997 = 31.75%；S18–S25 预算另见 `w22-remaining-reorder.md` |
| 3 合自举子集 | 不适用（不改代码） | — |
| 4 有生产者也有消费者 | 不适用（无新节点/无契约变更） | 现有 HIR 三锁保持 |
| 5 不新增第二套语义 | 满足（不引入新路径） | `expr_type_adt`/`hir_conv_classify` 仍各守原文；不复制语义 |
| 6 带回归护栏 | 满足（保留三锁；删减阶段另补红锁） | `hir_backend_purity_lock.py`、`hir_type_annot_lock.py`、`hir_ast_boundary_lock.py`、`hir_dual.py` 1144/0、`hir_general_c.py` 231/0、`cpp_ir_dual` 全绿 |

## 五、替代路径

- **方案 A：立即删 legacy/parser 的 164/424**：不可行——119 个回退函数与 mode 0 双轨 oracle 直接失效；
  需先重写 parser/legacy 或等 W2.2 清零，且会改变 `cc/cc.c` 自举链；不推荐。
- **方案 B：只把 `expr_type_adt` 调用迁到 `ast_node_ty`（保留 legacy 发射）**：可在 W2.2 收口后做
  只读盘点 + 分片迁移，但当前 legacy 的 `fsem`/`eval_*` 不保证都已有 `Node.ty` 预标注；收益仅
  源码清洁/可删 1 个 helper，需大量字节恒等与堆验证，暂缓。
- **方案 C（推荐）：保留现状 + 三锁只减不增；在 W2.2 119→0 且 `TRV_HIR_EXPR=0` 去留裁决后再立
  实现 RFC 决定「legacy 迁移或退役」**：零当前风险，不给 S18–S25 增加阻塞。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 待用户 | 暂缓（推荐）/ 另立实现批 | 当前删除不可行、收益不足；门槛条件见 §三.3 | —— |
