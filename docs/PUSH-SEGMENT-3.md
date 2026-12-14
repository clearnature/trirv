# 第三段推送记录（2026-12-14，M3-06 与并行第二程）

本段从第二段终点 `0ef4985` 起，把 M3-06 双轨、假绿修正、X1 预检、改名收尾与堆优化一次推出。
**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（第二段远端头） | `0ef4985` |
| 代码/优化终点 | `ddb4fed`（锁维护修正） |
| 本冻结笔 | 本文件所在提交（第 37 笔；只含 docs） |
| 提交数 | 36 笔 + 本笔 = 37 |

## 二、提交清单（`git log --reverse --oneline 0ef4985..ddb4fed`）

| 提交 | 主题 |
|---|---|
| `6a65c6e` | docs: record push segment 2 and the Wave 4 heap budget |
| `667952e` | docs: schedule the trirv_cc.c split as an independent Wave 6 batch |
| `9eadbd4` | refactor(m4): swap the CType implementation onto the shared Type ADT |
| `487ce0b` | refactor(m4): retire the CTY_ names and read the frontend through TypeKind |
| `63b26f3` | docs: merge the rename plan into SPLIT-CC and record file naming rules |
| `14b774d` | gate: give diffid's cpp/c inputs the shared-header include path |
| `add98b2` | docs: record M4-04 and the S2 build window |
| `494443b` | refactor: drop the redundant trirv_ prefix from the compiler core files |
| `0db20cf` | docs: reflect the completed core-file rename |
| `510f5cd` | refactor: finish the prefix removal across source, tools and tests wiring |
| `af6c366` | chore: advance the tinycc pin for the regenerated tri-isa.h (comment only) |
| `4b55d7f` | refactor: remove the project prefix from tests, libraries and remaining paths |
| `8dd506f` | docs: record the terminal naming state and clean stale file paths |
| `cf3cb61` | refactor(m4): retire the CType facade helpers |
| `cec291a` | feat(f2a): land the Typed-HIR constructor layer |
| `c4fb19e` | docs: record the M3-06a and M4-06 merge (parallel board back in flight) |
| `8b35678` | test(m4): measure IR coverage over the Golden positives (X0) |
| `b77924d` | docs: record M4-07 (X0 coverage and the exception RFC draft) |
| `b2941b2` | docs(m4): assess the real cpp/src retirement surface |
| `0ccbcb4` | feat(f2a): open the IR dual track with a byte-identical slice |
| `7ffb304` | docs: record M3-06b dual track and the cpp/src pre-assessment |
| `13276da` | feat(f2a): extend the dual track to arithmetic binary expressions |
| `84a1440` | docs: record the arithmetic dual-track batch (M3-06c first group) |
| `d4ea115` | feat(f2a): dual-track comparisons and unary operators |
| `cecf8b4` | test(m4): freeze the lower oracle on the Golden hashes |
| `d82ab19` | docs: record the comparison/unary group and the frozen lower oracle |
| `81ef826` | feat(f2a): dual-track casts and memory accesses |
| `fc8c9fb` | docs: record the cast/memory dual-track group |
| `d3ce8a7` | fix(f2a): make the dual track actually engage and lock the engagement |
| `2072e34` | test(m4): measure X1 preflight coverage and pin its blocker |
| `dcbba9b` | docs: record the dual-track engagement fix, X1 preflight and the heap decision point |
| `3401871` | docs: add the anti-vacuous gate and the three-number heap budget rule |
| `7521ae2` | docs: publish the re-verified M3-06 dual-track evidence |
| `f8de6ea` | docs: account for the M3-06 heap increment by variant bisection |
| `b9aed10` | perf(f2a): build the HIR selftest only under its macro |
| `ddb4fed` | test: update three locks for the RecDiag rename and the new dual-track helper |

## 三、推送前真全量（两次实跑）

| 轮次 | 结果 |
|---|---|
| 第一轮（`tmp/full_seg3.log`） | **241 套，820.4s：PASS 238 / FAIL 3 / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS**——三处锁维护遗漏（`HirDiag`→`RecDiag` 锚点两处、`hir_cmp_op:op` 未登记） |
| 第二轮（`tmp/full_seg3b.log`，锁修正后） | **241 套，519.7s：PASS 241 / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS** |
| 推送时 pre-push | 由 `.githooks/pre-push` 实跑全量，结果记在本页 §五 |

## 四、本段关键数字

- **M3-06 双轨**：`hir_dual` 87/0（43 用例：36 启用 `ir>0`、7 显式回退 `ir==0`，两轨逐字节相同）；
  假绿修正 `d3ce8a7`（此前 06b–06e 空转，按假绿处理）。
- **堆优化**：峰值 23,276,052 / 50,266,112 = **46.31%**；M3-06 累计增量 **−178,803**（低于 46.66% 基线）；
  F2-b 预算 500k 后预计 ≤47.30%（49% 暂停带、50% 红线不动）。
- **X1 预检**：77 个降级 C、513 个函数，IR 路径覆盖 23（4.5%），0 文件全覆盖；X1 阻塞在 F2-b/F3。
- **新规则**：`G-NOT-VACUOUS`（防真空）与「预算三类数字」入 `hard-gates.md` / I-39。

## 五、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **241 套，517.9s：PASS 241 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0** |
| 远端更新 | `0ef4985..60d83fc  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `60d83fc`（本页回填笔在推送后追加，随下一段推） |

两次真全量（推送前 519.7s、pre-push 517.9s）均 241/241；第一轮暴露的三处锁维护遗漏已在
`ddb4fed` 修正。
