# 第八段推送记录（2026-12-16，GLOBAL-UNKNOWN / REC_SLAB 悬崖修复 / SMALL 盘点 / SMALL-1）

本段从第七段远端头 `3336f21` 起，推出 F3-a-15 GLOBAL-UNKNOWN（含 REC_SLAB 2187→729 的
G-ALLOC-CLIFF 修复）、SMALL 切片只读盘点与拆分裁定、以及 SMALL-1（`&&`/`||` 短路）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第七段远端头） | `3336f21` |
| 代码终点 | `871614e`（SMALL-1；`cc/cc.c` 18,006 行 / sha16 `fb1331f54138e2d3`） |
| 提交数 | 4 笔（`3336f21..871614e` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `671bd19` | docs: record push segment 7 (241/241 in 852.4s, d097ead..3336f21) |
| `7380e01` | feat(f3a): function names as values in the dual track; shrink REC_SLAB |
| `7153dd9` | docs: record the SMALL slice inventory, split decision and the REC_SLAB note |
| `871614e` | feat(f3a): short-circuit && and || in the dual track (SMALL-1) |

## 三、本段关键数字

- **F3-a-15 GLOBAL-UNKNOWN**（`7380e01`）：函数名作值 → `H_SYM`；`hir_dual` 红 532/3 → 绿 **535/0**；
  X1 355/513 = 69.2% → **375/513 = 73.1%**（+20，与预测一致）；回退 158 → 138、UNKNOWN 0。
- **G-ALLOC-CLIFF 事件（REC_SLAB 2187→729）**：GLOBAL-UNKNOWN 首次堆实测 22,714,893 = 45.19%
  （+100,863 超 100k 预算）→ 按规则停下；`heap_phase_probe --big 8192` 定位 `rec_view_new` 19,701
  请求撞 19,683 空洞（差 18 tryte=2 块头字）20 次 grew；改 `REC_SLAB=729` 后峰值 **21,987,765 =
  43.74%**（−626,265）；`concat` 后 brk 不再增长。
- **SMALL 盘点**（`7153dd9`）：89 函数 / 17 标签里仅 8 函数 solo、分 5 族独立形态 → 拆 SMALL-1..4；
  `mul-lit-chain` 与设计性回退 `mul_lit_chain_fallback` 冲突，不进队列（独立片 MULLIT 待确认）；
  `member:self` 与 `member_self_fallback` 同名，排 SMALL-4 后先只读确认地址求值语义。
- **SMALL-1**（`871614e`）：`&&`/`||` 短路进双轨（`H_OP_AND`/`H_OP_OR` 既有枚举，不改 `hir.h`）；
  `hir_dual` 红 546/4 → 绿 **550/0**；X1 375/513 = 73.1% → **377/513 = 73.5%**（+2，与预测一致）；
  回退 138 → 136、UNKNOWN 0，`bin-op` 标签清空；堆 **22,021,668 = 43.81%**（Δ +33,903）。
- **四道门（两片）**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 SMALL-1 407s 六类全绿。
- **REC_SLAB=729 记档**：slab 数 113→338、头开销 +4k、`rec_getv` 索引次数增；性能成瓶颈再评估。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，868.9s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/s1_push.log`） |
| 远端更新 | `3336f21..871614e  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `871614e`；本页回填笔在推送后追加，随下一段推 |
