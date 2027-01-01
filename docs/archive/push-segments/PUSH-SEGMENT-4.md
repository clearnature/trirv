# 第四段推送记录（2026-12-15，F2-b / F3-a 语句 IR 与分配悬崖规则）

本段从第三段远端头 `1b37e98` 起，把 F2-b 三片、F3-a 四片、49.9% 台阶修复、RFC-M4-01 闭环与
G-ALLOC-CLIFF 一次推出。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第三段远端头） | `1b37e98`（第三段代码终点 `60d83fc` + 回填笔） |
| 代码终点 | `fc1cfb3`（F3-a 第四片 + `write_trv2` 分块流写） |
| 本冻结笔 | 本文件所在提交（只含 docs 与 tools） |
| 提交数 | 13 笔 + 本笔 = 14 |

## 二、提交清单（`git log --reverse --oneline 1b37e98..fc1cfb3`）

| 提交 | 主题 |
|---|---|
| `95efa97` | docs(m4): submit RFC-M4-01, record the M3 rejection, and pin the X1 contract |
| `484e9b5` | docs: record the first RFC exercise, W4a and the X1 contract |
| `4462984` | feat(f2b): dual-track a parameter assignment and its return |
| `e4fbacd` | docs: record the F2-b first slice |
| `1dbf224` | feat(f2b): dual-track local declarations and multi-statement bodies |
| `a2670b1` | docs: close the first RFC loop and add G-SCOPE-TIMING |
| `e8ea0ad` | feat(f2b): dual-track scalar calls through the fast argument path |
| `a6557b4` | feat(f3a): dual-track if statements and conditional branch lowering |
| `616fa9a` | docs: mark RFC-M4-01 accepted and X1 gated on F3 |
| `24b528f` | feat(f3a): dual-track while/do-while with break and continue |
| `349a5f1` | feat(f3a): general scalar statement tree, consolidate the per-slice predicates |
| `9dc7c87` | test: register the two F3-a-3 read-only parameter names |
| `fc1cfb3` | feat(f3a): dual-track switch and for; chunk the TRV2 stream buffer |

## 三、本段关键数字

- **双轨**：`hir_dual` 95 → 105 → 125 → 139 → 159 → 183 → **203 / 0**（每片带按函数启用断言，
  两轨产物逐字节相同）。
- **堆三类数字**：峰值 **24,182,982 / 50,266,112 = 48.11%**；对 F3-a-3 增量 +254,043；对 M3-06 前
  基线 23,454,855 累计 **+728,127**；49% 暂停带余量约 446k，50% 红线余量约 950k。
- **49.9% 台阶修复**：`write_trv2` 整条流缓冲请求 917,048 跨过 `off[]` 之后约 913k 的空闲块 →
  brk +917,073；改 64KB 分块写（输出字节不变）后 49.93% → 48.11%。报告
  [`arch/f3a-heap-account.md`](../../arch/f3a-heap-account.md)。
- **回归**：diffid 48/0 + 4/4，ASan/UBSan 0；Golden 20/0；L3 固定点 PASS；std_lock 213/0；
  主树六类快车道 358 秒全绿（`fc1cfb3`）。
- **X1 预检**：54 / 513 = 10.5%（switch/for 只多 1 个函数）。
- **新规则**：`G-SCOPE-TIMING`（作用域时机）、`G-ALLOC-CLIFF`（分配悬崖，不变量 I-40）；
  `tools/heap_phase_probe.py` 固化为每片必跑。
- **RFC 机制**：`RFC-M4-01` 提交 → 打回 → 补材料重提 → 受理（实现待 F3 后同批落地）。

## 四、推送结果（推送后回填）

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，830.5s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/full_seg4.log`） |
| 远端更新 | `1b37e98..e168f4f  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `e168f4f`；本页回填笔在推送后追加，随下一段推 |

本段只跑这一次全量：`.githooks/pre-push` 按变更面分流（代码面 → 全量），推送前另跑过快锁预检
（实现标准锁 213/0；契约三锁 `cc_hir_spec_lock` 14/0、`cc_hir_verify_lock` 29/0、`cc_ownership_lock` 22/0）。
按仓库「推送是唯一该跑全量的场合」的裁决，没有额外再跑一遍。
