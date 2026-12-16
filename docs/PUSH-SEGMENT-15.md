# 第十五段推送记录（2026-12-16，AGG-ADDR 局部聚合体声明 + `&局部聚合体`）

本段从第十四段远端头 `d849885` 起，推出第十四段回填笔与 AGG-ADDR（局部聚合体无初值声明 +
`&局部聚合体`，F3-a-24）。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十四段远端头） | `d849885` |
| 代码终点 | `184537b`（AGG-ADDR；`cc/cc.c` 18,251 行 / sha16 `0b0f33c8557e0dee`） |
| 提交数 | 2 笔（`d849885..184537b` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `e66f4e0` | docs: record push segment 14 (241/241 in 877.8s, 251dafb..d849885) |
| `184537b` | feat(f3a): address-of local aggregates and uninitialized aggregate locals in the dual track (AGG-ADDR) |

## 三、本段关键数字

- **AGG-ADDR**（`184537b`）：`hir_expr_tree` 的 `N_ADDR` 放行局部 struct/union 的地址（旧路径
  `addr_of` 对落栈局部只发 `addr_add_off`，`H_FRAME` 发射同形；数组仍回退）；`hir_decl_stmt_ok`
  放行无初值本地 struct/union 声明（旧路径 `gen_stmt N_DECL` 的 `if(!dinit) continue` 不发码）；
  分类器同步，豁免初版误含数组致 UNKNOWN 17 → 收窄到 struct/union 后 0。`hir_dual` +6 例（3 启用 +
  3 回退对照），红 679/3 → 绿 **682/0**；X1 398/513=77.6% → **428/513=83.4%**（+30，无丢失；
  全函数走 IR 9→33）；回退 115→85、UNKNOWN 0；`addr:agg`/`decl:agg` 标签清零。
- **堆**：峰值 **21,443,787 = 42.66%**（Δ −1,413；49% 暂停带余量 3,186,607，50% 红线余量
  3,689,269）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 381s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，869.0s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/aa_push.log`） |
| 远端更新 | `d849885..184537b  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `184537b`；本页回填笔在推送后追加，随下一段推 |
