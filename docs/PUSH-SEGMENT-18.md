# 第十八段推送记录（2026-12-16，INDEX 运行期下标读写）

本段从第十七段远端头 `9908cdf` 起，推出第十七段回填笔与 INDEX（运行期下标读写，F3-a-27）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十七段远端头） | `9908cdf` |
| 代码终点 | `36659b0`（INDEX；`cc/cc.c` 18,358 行 / sha16 `e576ef78abfaeef0`） |
| 提交数 | 2 笔（`9908cdf..36659b0` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `98eebea` | docs: record push segment 17 (241/241 in 868.7s, 69679a6..9908cdf) |
| `36659b0` | feat(f3a): runtime array/pointer indexing reads and writes in the dual track (INDEX) |

## 三、本段关键数字

- **INDEX**（`36659b0`）：`hir_expr_tree` 的 `N_INDEX` 下标接受非常负常量或可降级表达式，基址接受
  落栈局部数组（禁 VLA/static）、全局数组与指针表达式；新增 `hr_index_addr` 统一构造 `H_INDEX`
  （局部数组 `H_FRAME`、全局数组 `H_SYM`、指针基址 `hr_lower`；下标非常量 `hr_lower`）；`hr_lower`
  的 `N_INDEX` 复用；`hir_lvalue_addr` 加 `N_INDEX` 分支；`hir_assign_stmt_ok` 放行 `N_INDEX` 左值
  显式赋值（复合 `p[i] += 1` 共享节点同 SMALL-2 口径仍回退）；`hir_decl_stmt_ok` 无初值分支放行局部
  数组声明；`H_INDEX` 发射基址改 `rwcopy`（常量基址不可就地累加，镜像旧 `addr_of`）。`hir_dual`
  旧 `agg_array_decl_fallback` 改判启用 + 新增 8 例（5 启用 + 3 回退），红 734/5 → 绿 **739/0**；
  X1 438/513=85.4% → **455/513=88.7%**（+17：17 个 `__ex_snap`；无丢失；全函数走 IR 42）；回退
  75→58、UNKNOWN 0；`INDEX-RUNTIME`/`INDEX-WRITE` 切片清零。
- **堆**：峰值 **21,475,593 = 42.72%**（Δ +17,100；49% 暂停带余量 3,154,801，50% 红线余量
  3,657,463）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 390s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，881.9s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/idx_push.log`） |
| 远端更新 | `9908cdf..36659b0  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `36659b0`；本页回填笔在推送后追加，随下一段推 |
