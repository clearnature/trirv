# 第二十一段推送记录（2026-12-17，CALL-ARG-GLOBAL 全局标量/指针作实参）

本段从第二十段远端头 `2bb6cac` 起，推出第二十段回填笔与 CALL-ARG-GLOBAL（全局标量/指针作实参，
F3-a-30）。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第二十段远端头） | `2bb6cac` |
| 代码终点 | `7048406`（CALL-ARG-GLOBAL；`cc/cc.c` 18,398 行 / sha16 `7952eb851366f983`） |
| 提交数 | 2 笔（`2bb6cac..7048406` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `fa290d5` | docs: record push segment 20 (241/241 in 886.4s, e675f68..2bb6cac) |
| `7048406` | feat(f3a): global scalar/pointer values as call arguments in the dual track (CALL-ARG-GLOBAL) |

## 三、本段关键数字

- **CALL-ARG-GLOBAL**（`7048406`）：`hir_call_fast_ok` 的 `N_VAR` 实参在局部/全局数组之外放行全局
  标量/指针（`hir_scalar_word` 且非 volatile；IR 慢路径 `H_LOAD(H_SYM)` = `ADDI SCRATCH, ZERO, name` +
  `load_mem`，逐字节镜像旧 `load_glob`）；volatile 全局仍回退；分类器 `call-arg:global` 判定同步。
  `hir_dual` +4 例（3 启用 + 1 volatile 回退），红 787/3 → 绿 **790/0**；X1 483/513=94.2% →
  **485/513=94.5%**（+2：test38_exinherit `_Z7throweri`、`main`；无丢失；全函数走 IR 53→54）；回退
  30→28、UNKNOWN 0；`call-arg:global` 3→1。
- **堆**：峰值 **21,489,705 = 42.75%**（Δ +1,125；49% 暂停带余量 3,140,689，50% 红线余量
  3,643,351）；`heap_phase_probe` 19 站点不变、事件 107 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 375s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，834.0s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/cag_push.log`） |
| 远端更新 | `2bb6cac..7048406  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `7048406`；本页回填笔在推送后追加，随下一段推 |
