# 第十四段推送记录（2026-12-16，FOR-CONT `for` 体内 `continue`）

本段从第十三段远端头 `251dafb` 起，推出第十三段回填笔与 FOR-CONT（`for` 体内 `continue`，F3-a-23）。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第十三段远端头） | `251dafb` |
| 代码终点 | `d849885`（FOR-CONT；`cc/cc.c` 18,242 行 / sha16 `822dfa6a2c5e9474`） |
| 提交数 | 2 笔（`251dafb..d849885` + 本回填笔 1 笔） |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `25c1264` | docs: record push segment 13 (241/241 in 868.1s, 9d6cbea..251dafb) |
| `d849885` | feat(f3a): for-loops with continue in the dual track (FOR-CONT) |

## 三、本段关键数字

- **FOR-CONT**（`d849885`）：撤 `hir_has_own_cont` 限制（`fc1cfb3` 因 for 降级成 while 无 cont 标签而
  排除带本层 continue 的 for；`f3a75aa` 的 DEF-FOR-ALIGN-01 后 IR for 形态与旧路径 `gen_stmt N_FOR`
  同序：start、cont、end，step 在 cont 之后，该限制已过时）。只读探针（临时编译器副本撤限制）在
  五形态（纯 continue / 块内 continue / break+continue 混用 / 嵌套 while 的 continue / switch 内
  continue）两轨逐字节相同；删除 `hir_has_own_cont` 与 `hir_tree_ok` 的 N_FOR 禁用条件，分类器同步
  删 `for:own-continue` 标签。`hir_dual` 旧 `for_continue_fallback` 改判启用 + 新增 4 例，红 659/5 →
  绿 **664/0**；X1 397/513=77.4% → **398/513=77.6%**（+1：test71 `main`）；回退 116→115、UNKNOWN 0；
  `for:own-continue` 标签清空。
- **堆**：峰值 **21,445,200 = 42.66%**（Δ −21,672；49% 暂停带余量 3,185,194，50% 红线余量
  3,687,856）；`heap_phase_probe` 19 站点不变、事件 113 次；自举 16/0。
- **四道门**：diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；
  `std_lock` 215/0（含 L14）；verify 31/0、spec 14/0、ownership 22/0；快车道 387s 六类全绿。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，877.8s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/fc_push.log`） |
| 远端更新 | `251dafb..d849885  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `d849885`；本页回填笔在推送后追加，随下一段推 |
