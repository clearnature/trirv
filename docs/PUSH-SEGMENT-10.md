# 第十段推送记录（2026-12-16，SMALL-4 间接调用）

本段从第九段远端头 `c5ae625` 起，推出 SMALL-4（`(*target)(...)` 间接调用）与第九段回填笔。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第九段远端头） | `c5ae625` |
| 代码终点 | `ab4a7a5`（SMALL-4；`cc/cc.c` 18,152 行 / sha16 `845bfc7d8b74b335`） |
| 提交数 | 2 笔（`c5ae625..ab4a7a5` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `1c9e672` | docs: record push segment 9 (241/241 in 904.5s, 871614e..c5ae625) |
| `ab4a7a5` | feat(f3a): indirect calls through (*target)(...) in the dual track (SMALL-4) |

## 三、本段关键数字

- **SMALL-4**（`ab4a7a5`）：`hir_call_fast_ok` 放行 `(*target)`（目标无嵌套调用且 `hir_expr_tree`
  可降级）；`hr_lower` 按 `call_target_reg` 解引用跳过规则降目标并给 `H_CALL` 置 `sub=1`；
  `H_CALL` 慢路径镜像 `eval_call` 间接分支（`need_block` 恒真、`t6=arg_stage`、目标在实参装载后
  求值、`tr==T6` 先挪走重建、JALR）；`hir_dual` +3 例，红 587/2 → 绿 **589/0**；
  X1 388/513 = 75.6% → **389/513 = 75.8%**（+1：test24 `_ZN5Shape8describeEv`）；回退 125→124、
  UNKNOWN 0；堆 **21,392,388 = 42.56%**（Δ +8,775，18 站点不变）；快车道 411s。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，875.0s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/s4_push.log`） |
| 远端更新 | `c5ae625..ab4a7a5  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `ab4a7a5`；本页回填笔在推送后追加，随下一段推 |
