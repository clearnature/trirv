# 第二十段推送记录（2026-12-16/17，ARRAY-DECAY 数组名退化为首地址）

本段从第十九段远端头 `e675f68` 起，推出第十九段回填笔与 ARRAY-DECAY（数组名退化为首地址，F3-a-29）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十九段远端头） | `e675f68` |
| 代码终点 | `2bb6cac`（ARRAY-DECAY；`cc/cc.c` 18,396 行 / sha16 `b91e310ffecf64a1`） |
| 提交数 | 2 笔（`e675f68..2bb6cac` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `31ffb96` | docs: record push segment 19 (241/241 in 899.5s, 36659b0..e675f68) |
| `2bb6cac` | feat(f3a): array-name decay to first-element address in the dual track (ARRAY-DECAY) |

## 三、本段关键数字

- **ARRAY-DECAY**（`2bb6cac`）：`hir_expr_tree` 的 `N_VAR` 局部分支放行落栈非 VLA/static 且元素字标量
  的数组（值=首地址）；`N_CAST` 放行数组源强转（指针/整型目标，除 bool/char/bitint/tint2）；
  `hir_call_fast_ok` 的 `N_VAR` 实参放行局部/全局数组（元素字标量）；`hr_lower` 的 `N_VAR` 局部数组
  降为 `H_FRAME`（`ty=type_ptr(数组类型)`——T11 槽校验要求；初版写 `type_ptr(elem)` 致 9 文件 T11 失败）；
  `hr_lower` 的 `N_CAST` 对数组源 `H_CONV_ILLEGAL` 补 `H_CONV_NONE`；`hr_lower` 的 `N_CALL` 实参 `N_VAR`
  统一走 `hr_lower`；分类器同步。`hir_dual` 旧 `global_array_cast_fallback`、`addr_array_fallback` 改判
  启用 + 新增 7 例（5 启用 + 2 回退），红 773/5 → 绿 **778/0**；X1 456/513=88.9% → **483/513=94.2%**
  （+27：17 个 `__throw_obj`、9 个 `main`、`_Z5inneri`；无丢失；全函数走 IR 43→53）；回退 57→30、
  UNKNOWN 0；`PTR-CAST`/`TERNARY`/`INDEX-*`/`DEREF-WRITE` 切片清零。
- **堆**：峰值 **21,488,580 = 42.75%**（Δ +11,412；49% 暂停带余量 3,141,814，50% 红线余量
  3,644,476）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 386s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，886.4s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/ad_push.log`） |
| 远端更新 | `e675f68..2bb6cac  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `2bb6cac`；本页回填笔在推送后追加，随下一段推 |
