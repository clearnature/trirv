# 第十九段推送记录（2026-12-16，PTRINT-CAST 指针↔整数显式强转）

本段从第十八段远端头 `36659b0` 起，推出第十八段回填笔与 PTRINT-CAST（指针↔整数显式强转，F3-a-28）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十八段远端头） | `36659b0` |
| 代码终点 | `e675f68`（PTRINT-CAST；`cc/cc.c` 18,365 行 / sha16 `f5b45e07bfb2f652`） |
| 提交数 | 2 笔（`36659b0..e675f68` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `55ef8e3` | docs: record push segment 18 (241/241 in 881.9s, 9908cdf..36659b0) |
| `e675f68` | feat(f3a): explicit pointer/integer casts in the dual track (PTRINT-CAST) |

## 三、本段关键数字

- **PTRINT-CAST**（`e675f68`）：`hir_expr_tree` 的 `N_CAST` 放行 `H_CONV_PTRINT`（目标指针时源须
  整型字标量、目标整数时源须 `TY_PTR`；`F2I`/`I2F` 仍回退）；`hr_emit_expr` 的 `H_CONV` 对
  `H_CONV_PTRINT` 同 `H_CONV_TRUNC` 返回 `a`（同宽搬运、零指令，镜像旧 `eval_cast` 默认分支）；
  分类器 `cast:ptr-class`/`cast:conv-class` 标签同步。`hir_dual` 旧 `ptr_to_int_cast_fallback`、
  `ptr_cast_from_int_fallback` 改判启用 + 新增 5 例（4 启用 + 1 回退），红 752/5 → 绿 **757/0**；
  X1 455/513=88.7% → **456/513=88.9%**（+1：test31_casts main；无丢失；全函数走 IR 42→43）；回退
  58→57、UNKNOWN 0；`cast:ptr-class` 21→17（余 17 个 `__throw_obj` 仍带 `cast:conv-class`：
  `(int*)__ex_buf` 源为数组，属数组退化族）。
- **堆**：峰值 **21,477,168 = 42.73%**（Δ +1,575；49% 暂停带余量 3,153,226，50% 红线余量
  3,655,888）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 409s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，899.5s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/pc_push.log`；strict oracle 一次超时后串行重试 3.96s 通过） |
| 远端更新 | `36659b0..e675f68  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `e675f68`；本页回填笔在推送后追加，随下一段推 |
