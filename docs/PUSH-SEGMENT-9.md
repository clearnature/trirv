# 第九段推送记录（2026-12-16，CALL-POS / SMALL-3）

本段从第八段远端头 `871614e` 起，推出 CALL-POS（表达式位置的调用）与 SMALL-3（语句位置 `++`/`--`）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第八段远端头） | `871614e` |
| 代码终点 | `c5ae625`（SMALL-3；`cc/cc.c` 18,126 行 / sha16 `8aa04631847b041e`） |
| 提交数 | 3 笔（`871614e..c5ae625` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `3677ec5` | docs: record push segment 8 (241/241 in 868.9s, 3336f21..871614e) |
| `1b5f984` | feat(f3a): calls in expression positions in the dual track (CALL-POS) |
| `c5ae625` | feat(f3a): statement-position ++/-- in the dual track (SMALL-3) |

## 三、本段关键数字

- **CALL-POS**（`1b5f984`）：`hir_expr_tree` 对 `N_CALL` 转 `hir_call_fast_ok`；`H_CALL` 慢路径按
  `CG.HIR_CALL_DEPTH` 镜像 `NodeCallExt.argblk`；`hir_dual` 改判 6 个旧回退 + 新增 5 例，红 554/11 →
  绿 **565/0**；X1 377/513 = 73.5% → **385/513 = 75.0%**（+8，预测 +10 偏离 −2 在 ±5 内）；
  回退 136→128、UNKNOWN 0；堆 22,027,266 = 43.80%（+5,598）；快车道 389s。
- **SMALL-3**（`c5ae625`）：语句位置的 `++`/`--` 进双轨（整型局部/成员/全局；值位置与指针 `++` 仍
  回退）；`hir_dual` +5 例，红 576/4 → 绿 **580/0**；X1 385/513 = 75.0% → **388/513 = 75.6%**（+3：
  test67 `tick`/`untick`、test69 `main`）；回退 128→125、UNKNOWN 0；堆 **21,383,613 = 42.54%**
  （Δ −643,653，空洞对齐变化；`heap_phase_probe` 18 站点）；快车道 415s。
- **四道门（两片）**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，904.5s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/s3_push.log`） |
| 远端更新 | `871614e..c5ae625  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `c5ae625`；本页回填笔在推送后追加，随下一段推 |
