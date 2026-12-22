# W2.4-1a 移除项盘点（2026-12-22）

状态：**已落盘确认版**。用户 2026-12-22 决策点名的 `docs/arch/w24-removal-inventory.md` 此前未单列文件；
本页以既有 W2.4 尾账盘点 [`w24-tail-audit.md`](w24-tail-audit.md) 为源，给出移除项基线、落盘证据与当前状态，
避免把已完成的 1b/1c/3a/3b/3c/⑤/⑥ 误当待做重开（编号对照：用户表的 1b=①b、1c=①c、3a/3b/3c=③a/③b/③c、
5=⑤ G-M3-1、6=⑥ M3 终验）。

## 1. 基线盘点（`7748a06` 后、①②前；全 `cc/cc.c`）

| 移除项 | 基线计数 | 当前计数 / 去向 | 结论 |
|---|---:|---|---|
| `expr_type_adt(` HIR 准入/降低族（`hir_*`/`hr_*`/`hirl_*`） | 16 函数 / 61 次 | **0 次**（①b 后改只读 `ast_node_ty`） | 已撤（`3b3d0c1` + `efd6dfa` + `e09a60e`） |
| `expr_type_adt(` 全文件 / legacy+parser | 225 次 | 165 次 = legacy/parser 164 + 预标注 `ast_annot_expr` 1 | 残留为 legacy/parser（只减不增；见 §3） |
| HIR 发射器族 AST `Node*`（`hr_emit_const`..`hr_lower` 前） | 0 | 0（`hir_backend_purity_lock.py`） | 已锁 |
| HIR 装载/容器假 AST：`hirl_endfunc` 的 `N_FUNC`/`N_BLOCK`、`HirlRec.fnode`、`gen_func_hir(Node*)` | 3 处容器形状 | 0；`SymFn` 表 + `hr_ix`，`gen_func_hir(HirlRec*)` | 已撤（`a943feb`，RFC-M4-04） |
| C AST→HIR 边界允许表（`Node*`） | 31 函数 / 44 次 + 6 原型（含 loader） | 准入/降低 **30 函数/42 次 + 6 原型**（逐条 `RFC-M4-04 boundary:` 理由） | 有意保留边界，只减不增（`hir_ast_boundary_lock.py`） |
| 两个独立 slot walker：`farith_slot_walk`/`sret_slot_walk` | 2 个函数 | 0（并入 `collect_fn_consts` / `untyped_agg_walk`） | 已撤（`7748a06`；`slot_walk_merge_lock.py`） |
| `emitf` 文本发射调用点 | 10 处 / 函数 | 0（typed `emit_jalr0`/`emit_tlit`；`emitf` 退役） | 已撤（`4c7e45b`；`emitf_text_lock.py`） |
| `G-M3-1` Pass 链 | 无 | `rec_concat_blocks` 后 pre→空链→post 两遍独立 S2 校验 | 已落（`4c7e45b`；`hir_pass_gate_lock.py`） |

## 2. 用户表各项的落盘证据（截至 2026-12-22）

| 项 | 状态 | 提交 / 验收 |
|---|---|---|
| W2.4-1a 盘点 | **已落** | 原始 [`w24-tail-audit.md`](w24-tail-audit.md)（`a6aeeae` 系列文档）；本页为确认版 |
| W2.4-1b 撤 `expr_type_adt` 残留（HIR 族） | **已完成** | `3b3d0c1`（①b 预标注迁移）、`efd6dfa`、`e09a60e`；`hir_type_annot_lock.py` 4/0（`--red` 6/0）；`hir_dual` 1144/0、`hir_general_c` 231/0 |
| W2.4-1c 撤 `Node*`（容器/装载器） | **已完成** | `a943feb`（RFC-M4-04）；`hir_ast_boundary_lock.py` 3/0（`--red` 6/0）；`HirlRec`/`hirl_endfunc`/`gen_func_hir` 0 AST `Node*` |
| W2.4-3a/3b slot walker | **已完成** | `7748a06`；`slot_walk_merge_lock.py`；`farith_slot_walk`/`sret_slot_walk` 不存在 |
| W2.4-3c `emitf` | **已完成** | `4c7e45b`；`emitf_text_lock.py` 5/0；10 调用点转 typed NA |
| W2.4-5 `G-M3-1` | **已完成** | `4c7e45b`；`hir_pass_gate_lock.py` 7/0（`--red` 8/0）；pre/post 独立 S2 校验 |
| W2.4-6 M3 终验 | **已完成** | 隔离 worktree `push_w24d @a943feb` 280/280 PASS；后续 W5.1a 后 `push_w51b @363556e` 281/281 PASS；L3 固定点 PASS、diffid 52/52+4/4 ASan0 |
| F4 / F5 | **已完成** | `a919c89` / `b9e4c92`（T6/T7/T8/T12 + `cc_hir_f4_lock.py` 25/0）；`abi_lock.py` 40/0 |

## 3. 仍保留的「只减不增」残余（不属于尚无进展的 1b/1c）

- **legacy/parser `expr_type_adt` 164 次（49 函数）+ 预标注 1 次**：按设计保留；`TRV_HIR_EXPR=0`
  逃生舱与 107 个回退函数依赖 legacy 路径；不能在不完成 W2.2/legacy 退役的情况下硬删。
- **AST `Node*` 424 次（含结构/原型）+ 边界允许表 30 函数/42 次 + 6 原型**：由
  `hir_ast_boundary_lock.py` 只减不增；要从根上清零需 legacy 退役或新 RFC。
- **HIR 装载/容器 0 AST `Node*`**：已由 `hir_backend_purity_lock.py` + `hir_ast_boundary_lock.py` 钉住。

**核对结论**：按当前仓库实现，用户表列出的 W2.4 后续项（1b/1c/3a/3b/3c/5/6）均已在前批落地并终验，
`docs/arch/w24-removal-inventory.md` 已补出；W2.4 无未开工子项。若用户指的是进一步撤掉 legacy/parser
的 164 次 `expr_type_adt` 或 424 次 AST `Node*`，那属于 legacy 退役/F4 后新边界，需要另立 RFC 与用户裁决，
不能按原 1b/1c 的口径直接删。
