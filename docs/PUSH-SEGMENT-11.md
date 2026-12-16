# 第十一段推送记录（2026-12-16，SMALL-2 成员显式自赋值）

本段从第十段远端头 `ab4a7a5` 起，推出 SMALL-2（成员显式自赋值）与第十段回填笔。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十段远端头） | `ab4a7a5` |
| 代码终点 | `6ac8c86`（SMALL-2；`cc/cc.c` 18,157 行 / sha16 `93ed4b7324b241ab`） |
| 提交数 | 2 笔（`ab4a7a5..6ac8c86` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `f3fd8f4` | docs: record push segment 10 (241/241 in 875.0s, c5ae625..ab4a7a5) |
| `6ac8c86` | feat(f3a): explicit member self-assignment in the dual track (SMALL-2) |

## 三、本段关键数字

- **SMALL-2**（`6ac8c86`）：只读确认旧路径显式 `p->x = p->x + 1` 两次求址（汇编 dump）、
  复合 `p->x += 1` 共享 N_MEMBER 节点走帧槽单次求址 → **选 A 细化**：显式自赋值放行、复合仍回退；
  `hir_dual` +3 例，红 593/2 → 绿 **595/0**；X1 389/513 = 75.8% → **390/513 = 76.0%**（+1：test01
  `_ZN7Counter9incrementEv`）；回退 124→123、UNKNOWN 0；堆 **21,393,702 = 42.56%**（Δ +1,314）；
  快车道 402s。**SMALL 子片 1/2/3/4 全部落地**。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，910.7s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/s2_push.log`） |
| 远端更新 | `ab4a7a5..6ac8c86  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `6ac8c86`；本页回填笔在推送后追加，随下一段推 |
