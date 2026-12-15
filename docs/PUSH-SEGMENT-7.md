# 第七段推送记录（2026-12-15/16，线程文档 / M4 状态校准 / F3-a-14 GLOBAL-ARRAY）

本段从第六段远端头 `d097ead` 起，推出第六段回填、P2 后分类重测、M3/M4 线程文档与 M4 状态校准、
以及 F3-a 第十四片 GLOBAL-ARRAY。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第六段远端头） | `d097ead` |
| 代码终点 | `3336f21`（F3-a-14 GLOBAL-ARRAY；`cc/cc.c` 17,969 行 / sha16 `19f9922e5fbad34a`） |
| 提交数 | 4 笔（`d097ead..3336f21`） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `ccc771f` | docs: record push segment 6 (241/241 in 905.2s, 3169470..d097ead) |
| `16231f9` | docs: record the post-P2 X1 classification (158 fallbacks, UNKNOWN 0) |
| `0744f60` | docs: add M3/M4 thread docs and calibrate the M4 status |
| `3336f21` | feat(f3a): global array names decay to their address in the dual track |

## 三、本段关键数字

- **线程文档**：`docs/M3-THREAD.md`（现场指针 / 原子队列 / 门禁）、`docs/M4-THREAD.md`（M4 实测状态 +
  RFC-M4-01 条件绑定同批硬约束 §三之二）；M4 只读报告 `arch/rfc-m4-01-impl-preflight.md` 与
  `arch/m4-pending-audit.md`；看板 M4-08 行读数校准为 355/513 = 69.2%。
- **F3-a-14 GLOBAL-ARRAY**：`hir_expr_tree` 的 N_VAR 全局分支放行 `TY_ARRAY`；`hr_lower` 全局数组名
  返回 `H_SYM`（镜像 `addr_of`，不走 `H_LOAD`）；`hir_dual` 新增 9 例（4 启用 + 2 块作用域/遮蔽 +
  `sizeof` 回退 + 2 回退对照），红 510/4 → 绿 **523/0**；分类器移除 GLOBAL-ARRAY 切片。
- **X1 覆盖**：不变 **355/513 = 69.2%**（两轨不等 0）；分类器 158 回退、UNKNOWN 0，
  `var-global:array` 清空，`GLOBAL-UNKNOWN` 成 20 仅此片。
- **堆**：峰值 **22,614,030 = 44.99%**（片前 22,632,840 = 45.03%，Δ −18,810 噪声级；≤48.5% 与
  ≤100k 增量均达成）；`heap_phase_probe` 19 站点不变。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；`hir_dual` 523/0；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 423s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，852.4s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/f3a14_push.log`） |
| 远端更新 | `d097ead..3336f21  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `3336f21`；本页回填笔在推送后追加，随下一段推 |
