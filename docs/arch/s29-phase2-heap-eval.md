# RFC-M4-06 Phase 2/3 只读堆释放评估（Day1，2026-12-23）

状态：**只读评估完成；不改产线源码**。基线 `da02523`（`cc/cc.c` 22,435 行 / sha16
`da11ffff46764cdb` / bytes 1,219,823；S26 堆 16,305,714 / 50,266,112 = **32.44%**）。
相关：[`rfc-m4-06-legacy-removal.md`](../rfc/rfc-m4-06-legacy-removal.md)、
[`w22-remaining-reorder.md`](w22-remaining-reorder.md) §15、[`w24-removal-inventory.md`](w24-removal-inventory.md)。

## 一、结论（先写）

1. **基线已临界**：基线峰值 16,305,714 / 50,266,112 = 32.44%，距 33% 硬线
   16,587,817 仅 **282,103 tryte / 0.56 点**（复核口径 16,306,327 为 281,490），**小于单次
   `add_label` 标签表倍增 294,912 tryte（0.59 点）**；W5.2 前必须先腾堆。
2. **Phase 2/3 原始只读潜力 = 1.528 点（768,168 tryte，32.44% → 30.91%）**：在只读变体
   `tmp/s29_phase3_probe2` 中，仅把 **15 个纯 legacy 函数体**替换为等签名存根（`eval_*` 8 个 +
   `gen_stmt_r`/`gen_stmt`/`gen_init_at`/`gen_init_list_node`/`gen_brfalse`/`gen_brtrue`/
   `gen_vla_decl` 7 个），保留 `gen_func` 的 HIR 分派、`fsem`、`s_static`/`s_ival`、parser/类型
   与 HIR 全链路；自编译成功（454 s，TRV2 产物 1,196,112 B vs 基线 1,278,404 B），峰值
   **15,537,546 / 50,266,112 = 30.91%**，释放 **768,168 tryte = 1.528 点**。
   - 按用户阈值数值上 **≥1.5 点且 ≤31%**（距 31% 仅余 44,949 tryte；距 30% 还差 458,700 tryte）。
3. **但不能按当前硬红线直接执行 Phase 2/3**：这 15 个函数正是 `TRV_HIR_EXPR=0` 旧路径与
   **13 个回退边界（`_Complex` 7 + enum-VLA 6）** 唯一的后端实现；删除它们会让 13 边界、
   `hir_dual`/`hir_general_c` 的 mode 0 双轨 oracle 及 legacy fallback 套件失败（触「隔离全量
   任一 FAIL 停」与「维持 13 边界」）。而且完整 Phase 3 还要求 parser→Typed-AST 直读路径
   （残余 165 `expr_type_adt` / 476 AST `Node*`），远非本次变体范围。
   **结论：Phase 2/3 的 1.528 点是「破坏 fallback/oracle 的假想上限」；在 13 边界与双轨门禁
   保留前提下，安全可执行释放 = 0，本轮不执行 Phase 2/3。**
4. **下一步按安全路径转 W4.1b**：对 atom 哈希/名字表与标签序表做细块视图（不改变语义、
   不改 ABI/HIR/产物格式，保留全部 legacy/13 边界），目标从 32.44% 再降到 ≤31%（若收益足够
   则 ≤30%），达标后再启动 W5.2。

## 二、只读测量方法（不碰产线源码）

1. **AST 归属**：`python3 tools/ir_heap_probe.py --json tmp/w24/s29_irprobe.json`（宿主只读探针）：
   当前输入 **145,403 个 AST 节点 / 1,366 个函数**，最大函数 `hr_emit_expr`（3,616 节点）。
   15 个纯 legacy 候选函数合计约 **9,524 节点（6.55%）**；`gen_func`(2,176)、`gen_func_hir`(1,739)、
   `gen_tree_body_via_hir`(112) 与 HIR/解析共享函数保留在变体中。
2. **只读变体**：在仓库 `tmp/` 下复制 `cc/` 为 `tmp/s29_phase3_probe2/`（不改主树），按函数
   花括号范围只替换上述 15 个函数体为等签名存根（`int` 返回 0、`void` 空体）；源码
   22,435→20,797 行（−1,638 行），1,219,823→1,129,650 B（−90,173 B）。未改 `cc/hir.h`、
   `cc/hir.c`、ABI、产物格式；未动主树。
3. **实测**：`python3 tests/selfhost_heap.py --src-root tmp/s29_phase3_probe2 --tag p3probe2`
   （日志 `tmp/w24/s29_p3probe2_heap.log`）：三探针齐全，base 16,777,216、parsed 32,005,549、
   compiled 32,314,762 → 占用 15,537,546 = 30.91%，17/0 PASS，EXIT=0；自编译 454 s。
   同口径基线记录（`tmp/w24/s26_heap.log`）：峰值 16,305,714 = 32.44%。

## 三、数值对账与红线核对

| 项 | 数值 | 判断 |
|---|---:|---|
| 基线峰值 | 16,305,714 / 50,266,112 = 32.44% | 临界 |
| 33% 硬线 / 余量 | 16,587,817 / 282,103（0.56 点；复核 281,490） | 小于 `add_label` 294,912 |
| 只读变体峰值 | 15,537,546 / 50,266,112 = **30.91%** | 自编译成功、TRV2 1,196,112 B |
| 释放量 | **768,168 tryte = 1.528 点** | 数值过 ≥1.5；距 31% 仅 44,949 |
| 到 30% 目标还差 | 458,700 tryte（0.913 点） | W4.1b 目标（若能） |
| AST 候选节点 | 9,524 / 145,403 = 6.55% | 纯 legacy 15 函数 |
| 13 边界 / mode 0 | 仍依赖这 15 个函数 | **生产删除阻断** |

## 四、为什么生产 Phase 2/3 仍不可做

- `tests/hir_default_gate.py` 固定绑定 `90_reject_complex.c:main` 的 `_Complex` 回退；7 个
  `_Complex` 与 6 个 enum-VLA 函数按维持 13 边界需继续 `HIRFN=0` 并产出旧路径结果。
- `hir_dual` 1144/0、`hir_general_c` 237/0 等双轨锁以 `TRV_HIR_EXPR=0` 旧路径作 mode 0
  oracle；删掉 `eval_*`/`gen_stmt*` 会令这些套件与全量门禁大面积失败（违反硬红线）。
- 完整 Phase 3 还要清除 legacy/parser 的 165 `expr_type_adt`、476 AST `Node*` 与
  `s_static`/`s_ival`/`fsem` 等共享路径（parser 也需重写为 Typed-AST 直读路径），
  不属本轮只读变体能覆盖的删减面。
- 因此：**若未来用户解除 13 边界/双轨 oracle 约束并批准重写 parser，1.528 点可作上限参考；
  当前按硬红线不执行 Phase 2/3。**

## 五、决策与下一步

- **决定**：本轮**不删除 legacy**；Phase 2/3 仅记录只读评估（原始 1.528 点、生产阻断）。
- **转入 W4.1b（安全路径）**：atom 哈希/名字表与标签序表（`LBL_SEQ_FN/ATOM`）的固定块视图，
  目标把 32.44% 压到 **≤31%**（最好 ≤30%），保持 13 边界、`TRV_HIR_EXPR=0`、产物逐字节不变；
  达标后再启动 W5.2。若 W4.1b 后仍 >31%，按自治规则继续寻找下一细块（不得突破 33% 红线）。
- **W4.1b 结果（2026-12-23）**：已落地 atom/标签序细块 + `newlbl` 复用 atom 名 + RECF 拼接期
  惰性 slab/边拷边释放 + atom 哈希 1.5×/0.8 负载；峰值 **14,984,109 / 50,266,112 = 29.81%**
  （较 S26 32.44% 释放 1,321,605 tryte / 2.63 点；≤30% 达标，距 30% 余 0.19 点）。详见
  [`s29-w41b-heap-result.md`](s29-w41b-heap-result.md)。
