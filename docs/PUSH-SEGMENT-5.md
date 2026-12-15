# 第五段推送记录（2026-12-15，F3-a 十三片 / F3-b 三片 / 降堆批 / S3 复盘）

本段从第四段远端头 `e168f4f` 起，把 F3-a 剩余九片、F3-b 三片、缺陷批 A（双轨开关假绿修正）、
`off[]` 悬崖拆除、降堆批 A 与 S3 跨线复盘一次推出。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第四段远端头） | `e168f4f` |
| 代码终点 | `6e085e3`（F3-b 第三片：帧槽表本体） |
| 本冻结笔 | 本文件所在提交（只含 docs） |
| 提交数 | 18 笔 + 本笔 = 19 |

## 二、提交清单（`git log --reverse --oneline e168f4f..6e085e3`）

| 提交 | 主题 |
|---|---|
| `7beb95b` | docs: backfill the segment-4 push record; add the X1 fallback classification |
| `f3a75aa` | fix(f3a): make the dual-track switch actually switch; align the for-loop bytes |
| `ac7037a` | feat(f3a): pointer scalars in the dual track; pointer arithmetic falls back |
| `f6f9536` | fix(f3a): shrink the TRV2 offset table so the off[] cliff is gone |
| `908b4ee` | feat(f3a): void-returning functions in the dual track |
| `c7b6a99` | feat(f3a): member lvalues and dot-member reads in the dual track |
| `8de5538` | feat(f3a): global scalar lvalues in the dual track |
| `4a286b1` | feat(f3a): one-literal multiplication in the dual track |
| `41ab772` | perf: raise the label hash load factor to 0.7 (heap 48.66% -> 47.47%) |
| `140dbbe` | feat(f3a): char and _Bool scalars in the dual track |
| `a7030e2` | test: add TY_PTR to the classifier's member-lvalue type list |
| `dc0577c` | feat(f3a): void-returning calls through the fast argument path |
| `1609496` | feat(f3a): general call arguments and address-of local/member in the dual track |
| `ec40b92` | feat(f3a): syscalls through the IR slow path |
| `b2cf072` | feat(f3b): tighten the layer-2 frame bounds and add the width endpoint |
| `c150480` | feat(f3b): T11 slot range/type check before HIR emission |
| `6e085e3` | feat(f3b): build a typed HirFunction slot table per IR function |
| `c95f845` | docs: record the S3 cross-line gate and answer the four parallel-retro questions |

## 三、本段关键数字

- **双轨**：`hir_dual` 203 → **496 / 0**（逐例断言 mode 0 的 `ir==0`，G-NOT-VACUOUS）。
- **X1 覆盖**：54/513 = 10.5% → **355/513 = 69.2%**（77 个降级 C，两轨不等 0）。
- **堆**：峰值 **24,243,282 / 50,266,112 = 48.23%**（49% 暂停带余量约 387k，50% 红线余量约 890k）。
  - `off[]` 悬崖：请求 2,069,271 → 129,978（检查点表，余量 2.87M，输出逐字节不变）。
  - 降堆批 A：标签哈希负载因子 0.5→0.7，**−589,356 tryte**（48.66% → 47.47%）。
- **缺陷批 A**：双轨开关 `hx&&*hx` 把 `"0"` 当真 → 一直是 IR 对 IR（假绿）；修开关后 4 个 `for`
  用例暴露空 cont 标签缺位 → 对齐；双轨锁加「mode 0 的 ir=0」防真空断言。
- **⑦ HIR L2**：帧区间双边 `[s0-18, s0+frame-18)` + 宽度端点（自举 90,318 条 + 语料 6,150 条零越界）；
  T11 槽号/类型/落栈自检（5 例，两变异红）；`HirFunction.slots` 帧槽表本体。
- **S3 跨线门禁**：快车道 406s 六类全绿、std_lock 213/0、Golden 20/0、l2_tcc 130 全过、
  census C 0 / D 0、L3 固定点 PASS、`hir_dual` 496/0、X1 355/513 = 69.2%。

## 四、推送结果（推送后回填）

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，908.9s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/full_seg5.log`） |
| 远端更新 | `e168f4f..3169470  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `3169470`；本页回填笔在推送后追加，随下一段推 |

本段只跑这一次全量：`.githooks/pre-push` 按变更面分流（代码面 → 全量）。
