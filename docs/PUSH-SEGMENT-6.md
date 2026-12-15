# 第六段推送记录（2026-12-15，只读降堆审计 / A1·A2 回滚 / G-BRK-MONOTONIC / P2 RECF slab 视图）

本段从第五段远端头 `3169470` 起，把只读降堆审计报告、A1/A2 失败实验与三档路径、G-BRK-MONOTONIC
（I-41）入册、P2（RECF 去单块改 slab 视图）与 L14 锁一次推出。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第五段远端头） | `3169470`（第五段冻结笔；代码终点 `6e085e3`） |
| 代码终点 | `5a5e33a`（P2：RECF slab 视图 + L14；`cc/cc.c` 17,965 行 / sha16 `2baa90558d6efad6`） |
| 本冻结笔 | 本文件所在提交（只含 docs） |
| 提交数 | 5 笔 + 本笔 = 6 |

## 二、提交清单（`git log --reverse --oneline 3169470..d097ead`）

| 提交 | 主题 |
|---|---|
| `60785f1` | docs: backfill the segment-5 push result (241/241 in 908.9s, e168f4f..3169470) |
| `2a0e543` | docs: record the read-only heap-slim audit (arena grouping, interning, rec_text) |
| `87a4cd4` | docs: record the two failed A-level heap attempts and the three options |
| `5a5e33a` | perf: turn RECF into a slab view (heap 48.23% -> 45.02%) |
| `d097ead` | docs: record G-BRK-MONOTONIC, I-41 and the P2/P3 decision |

## 三、本段关键数字

- **只读降堆审计**（`docs/arch/heap-slim-audit.md`，插桩副本零生产改动）：三件待查**全部为否**——
  Arena 已分组且有效（长寿池约 174 KB；函数级 870 个 arena 整池销毁）；Type intern 命中 99.84%
  （342 个驻留 / 207,935 命中；`case` 值不创建类型）；`rec_text` 写栈上 `char[512]`、零堆分配。
  峰值来自 assemble 段三项常驻结构：`RECF` 单块 1.96M + 标签表 1.18M + `prog` 0.94M = 4.22M。
- **A1/A2 失败实验（已回滚）**：A1 收缩 `LABS`/`PLABS` 容量 → 24,248,880（+5,598）；A2
  `rec_concat_blocks` 边拷边释放 slab → 24,244,803（+1,521）；对基线 24,243,282 均无下降。
  教训固化为 **G-BRK-MONOTONIC**（`hard-gates.md`「持续：brk 单调」+ 不变量 **I-41**）：guest `brk`
  只增不减，先占后放的优化一律无效，降堆只能在「峰值前发生的分配请求」上做——减少请求量或改变
  请求大小；与 G-ALLOC-CLIFF 的分工写明（请求是否跨过最大空闲块 vs 峰值后释放不省高水位）。
- **P2（独立批）**：`CG.RECF` 单块 → `CG.RECF_SLABS` slab 视图（`rec_view_new` / `rec_view_free`，
  `REC_SLAB` = 2187 条/片）；`rec_getv` / `rec_setv` 两层索引为唯一访问入口；4 处裸 `CG.RECF[i]`
  与三处自检改 slab 视图；`rec_concat_blocks` / `rec_finalize` 不再申请 `total×8` 单块大请求；
  记录编解码 / TRVO 输出 / 诊断零改。
- **P2 堆读数**：峰值 **24,243,282 = 48.23% → 22,632,840 = 45.02%**（**−1,610,442 tryte = −3.20 点**；
  验收线 ≤46.5% 达成；49% 暂停带余量约 2.04M tryte、50% 红线余量约 2.50M）；`selfhost_heap` 16/0
  （243s）。分阶段探针：`concat` 后 brk 35,521,381（`+295k`，此前 `+2.21M`）、大请求站点
  20 → **19**（`rec_concat_blocks` 2,208,843 消失）、`postasm` 40,959,964 → **39,410,092**。
- **标准锁 L14**（`tests/selfhost_std_lock.py`，+2 项）：裸 `CG.RECF[` 访问 == 0、`rec_getv` /
  `rec_setv` 各定义恰 1 次、视图片大小 == `REC_SLAB` 且 `rec_concat_blocks` 走 `rec_view_new`、
  能红自证（插裸访问 / 复制定义 / 改片大小各被报出）。
- **P2 四闸门**：diffid **48/0 + 4/4**、ASan/UBSan 0；L3 **stage1/2 各 29/0 + 固定点 PASS**；
  `hir_dual` **496/0**；`std_lock` **215/0**（含 L14）；verify 锁 31/0、spec 锁 14/0、ownership 22/0；
  快车道六类 **380 秒全绿**（rc=0）。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，905.2s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/p2_push.log`；`cpp strict oracle L1-L5` 一次 TIMEOUT 经串行重试 PASS） |
| 远端更新 | `3169470..d097ead  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `d097ead`；本页回填笔在推送后追加，随下一段推 |

本段只跑这一次全量：`.githooks/pre-push` 按变更面分流（代码面 → 全量）。
