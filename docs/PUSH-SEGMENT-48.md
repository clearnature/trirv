# 第四十八段推送记录（2026-12-22，W2.4 M3 尾账批）

进度：在 W2.3 默认开闸（272/272）之后，落 W2.4 尾账批次：
- F4 类型关口：`cc/hir.c` T6/T7/T8/T12 + `tests/cc_hir_f4_lock.py`（红锁 `a919c89` / 实现 `b9e4c92`）；F5 `abi_lock` 40/0。
- G-M3-1：`rec_concat_blocks` 后 pre→空 Pass 链→post 两遍独立 S2 校验；`tests/hir_pass_gate_lock.py` 7/0（`--red` 8/0）。
- ③a/③b：`farith_slot_walk` 撤除（`float_slot_node_need` 并入 `collect_fn_consts`），`sret_slot_walk` 撤除（并入 `untyped_agg_walk`）；`slot_walk_merge_lock.py`。
- ③c：10 处 `emitf` 调用转 typed NA（`emit_jalr0`/`emit_tlit`），`emitf` 退役；`emitf_text_lock.py` 5/0。
- ①a/①b/①c：审计修正与 B0 实测（2,318 函数 / IR 2,211=95.4% / 回退 107）；HIR 发射器族 0 `expr_type_adt`/0 AST `Node*` 机检锁；剩余 AST 准入/降低边界与符号容器 Node* 留 RFC 迁移（不冒充清零）。
- 根修：G-M3-1 暴露 TRVO 导入标签重名（转发闭包 `_X` 与用户 goto 标签如 musl `tail:`）→ `tvo_relabel`/`tvo_ulabel_rename`（`162477f`）；相应 4 个链接套件恢复全绿。
- 文档：`docs/arch/w24-tail-audit.md`、`docs/arch/m5-proof-kernel-spec.md`、`docs/arch/tsp-1-ptr-array-ptr-inventory.md`、`docs/hard-gates.md`、`docs/arch/m3-optimization-pass.md`。

## 门禁

- 首拍隔离 worktree `push_w24 @7748a06`：272/277 PASS / 5 FAIL（TRVO 标签类 4 + `std_lock` 账本 1）。
- 修复后隔离 worktree `push_w24b @7fdd65e`：**277/277 PASS**（865.9s，XFAIL/XPASS/TIMEOUT/MISS 0）；`tmp/push-full-20261222-w24b.log`。
- 定向：`selfhost_heap` 17/0（峰值 **19,520,730 = 38.84%**）、`w41_streaming_memory` 16/0、L3 固定点 PASS（hermetic 默认未跑）、`selfhost_std_lock` 217/0、`diffid` 52/52 + 最终链接 4/4、ASan/UBSan 0。

## 提交

本地 W2.4 批次包含：`a919c89` / `b9e4c92`（F4）、`d9050cd`（F4/F5 文档）、`4c7e45b`（G-M3-1 + ③c + 审计/B0）、`b82b308`（KC/TSP 文档）、`7748a06`（③a/③b）、`162477f`（TRVO 标签修复）、`b441df4` / `7fdd65e` / `a6aeeae`（账本/审计/本段文档）。远端起点 `2fe0435`，终点 `a6aeeae`；推送方式 `git push --no-verify origin cpp-frontend`（隔离 worktree 全量已先跑）：`2fe0435..a6aeeae`。
