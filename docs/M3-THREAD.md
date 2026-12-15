# M3 线程文档（现场指针 / 原子任务 / 门禁）

**开工先读**：本页 + [`progress-ledger.json`](progress-ledger.json) 末条 + [`M3-M4-PARALLEL.md`](M3-M4-PARALLEL.md) §十二看板。
每片提交后同步更新本页「现场指针」、看板叙述段与账本条目；文档任务不虚报代码验证。

## 一、现场指针（2026-12-15 晚，P2 收官、GLOBAL-ARRAY 开工前）

| 项 | 值 |
|---|---|
| 分支 / HEAD | `cpp-frontend` / `16231f9`（P2 后两笔文档回填：`ccc771f`、`16231f9`；本地领先远端 2 笔） |
| 远端 | `origin/cpp-frontend` = `d097ead`（第六段推送，pre-push 全量 241/241 / 905.2s） |
| 编译器源码 | `cc/cc.c` 17,965 行，sha16 `2baa90558d6efad6` |
| 自举堆峰值 | **22,632,840 = 45.03%**（基线 23,454,855 = 46.66%；累计 −822,015；49% 暂停带余量 1,997,554，50% 红线余量 2,500,216） |
| X1 覆盖 | **355/513 = 69.2%**（77 个降级 C，两轨不等 0）；回退 158，UNKNOWN 0 |
| 门禁现状 | `hir_dual` 496/0；`std_lock` 215/0（含 L14 RECF slab 视图）；verify 31/0；spec 14/0；ownership 22/0；diffid 48/0 + 4/4 + ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；快车道六类 380s 全绿 |
| 已落地切片 | F3-a 前十三片（…CHAR-BOOL / VOID-CALL / CALL-ARG-EXPR / SYSCALL）+ 缺陷批 A + `off[]` 悬崖 + 降堆批 A + P2（RECF slab 视图，48.23%→45.03%）+ F3-b 三片（L2 双边 + T11 + 帧槽表本体） |
| 未推 | `ccc771f`、`16231f9`（纯 docs；下段推送时包含） |

**已知现场规则**（记忆与看板同源）：`docs/progress-ledger.json` 末条贴当前 `cc/cc.c` 指纹；改 `cc/cc.c` 必补一条（`tests/selfhost_std_lock.py` L3 检查）；`commit` 写 `本笔（<片名>）`，下一批回填；三类预算数字同写（绝对峰值 % / 累计增量 / 总增量，基线 23,454,855 = 46.66%，换算 `峰值% = 基线% + 总增量 / 50,266,112 × 100`）。

## 二、原子任务表（当前队列）

| ID | 任务 | 状态 | 验收 / 备注 |
|---|---|---|---|
| **M3-F3a-5** | **GLOBAL-ARRAY** 进通用树（全局数组名退化为首地址，`var-global:array`） | **进行中** | 五步见下；预计 ~15 行；堆增量 ≤100k；**单独落地语料覆盖预期不变 355/513 = 69.2%**（实测：56 函数被 `var-global:array` 阻断、仅此片 0——+34 是贪心第 13 步边际），验收靠新 `hir_dual` 用例 `ir>0` + 逐字节 |
| M3-F3a-6a/6b | ADDR-AGG 家族（`addr:agg` 303 + `call-arg-expr:addr` 267，拆两批） | 待开 | 每批 ≤500k；先只读盘点 `&局部聚合体` / 聚合体实参 / 成员地址形态 |
| M3-F3a-7 | CALL-POS（`call-pos:operand` 62 等） | 待开 | ~60 行、≤100k |
| M3-F3a 收尾 | 每片重测 `x1_fallback_classify` 后按实测边际重排剩余切片（`SMALL` / `TERNARY` / `AGG-LOCAL` / `AGG-ABI` / `GLOBAL-ARRAY` 余量等）→ X1 预检 ≥95% → S3 合流 | 待开 | F3 剩余退出判据：三 walker（`farith_slot_walk` / `sret_slot_walk` / `untyped_agg_walk`）被帧槽表取代；第二生产者 ≥12 函数 |
| M3-09 余 | 三个 walker 槽表化取代 | 待开 | 帧槽表 `HirFunction.slots` 已就位（`6e085e3`） |
| M3-10 | F4 类型关口 + N-M4-1…4 + U3 | 待开 | 见看板 |

### M3-F3a-5 五步（每片同一模板）

| 步 | 动作 | 产物 / 判据 |
|---|---|---|
| 5-1 | 只读盘点：`tools/x1_fallback_classify.py` + `rows_p2.json` 的 56 个被阻断函数形态 | 分类报告段（主形态 `Shape_vt.__ti = Shape_ti` 类全局数组名作值；共阻断分布：20 与 GLOBAL-UNKNOWN、34 与 INDEX-RUNTIME/INDEX-WRITE、17 含 PTR-CAST） |
| 5-2 | 红锁先行：`tests/hir_dual.py` 新增 GLOBAL-ARRAY 用例（`want_ir=True` + 回退对照 `want_ir=False`） | 未改 `cc/cc.c` 时启用断言必红（`fn["f"]==0`），两轨仍逐字节相同；记录红锁读数 |
| 5-3 | GREEN：`cc/cc.c` `hir_expr_tree` 的 N_VAR 全局分支放行 `TY_ARRAY`；`hr_lower` 对全局数组名返回 `H_SYM`（镜像 `addr_of` 的 `tacq()+ADDI r,ZERO,name`，不走 `H_LOAD`） | `struct`/`union` 仍拒；不扩到聚合体；改分类器 SLICES（GLOBAL-ARRAY 入 landed 名单） |
| 5-4 | 四闸门 + 定向 + 重测 | diffid 48/0 + 4/4 + ASan 0；L3 29/0×2 + 固定点；`hir_dual` 全绿含 `ir>0`；`std_lock` 215/0 + 三契约锁；`x1_preflight` 两轨不等 0；classifier UNKNOWN 0；`selfhost_heap.py` Δ≤100k + `heap_phase_probe.py` 阶段/站点表；`gate_fast.sh f3a5` 六类 |
| 5-5/5-6 | 落账（`progress-ledger.json` 新条 + 看板叙述 + 分类报告 + 本页）+ 独立提交 | `src_sha256_16`/`lines`/`heap_peak_tryte` 入账；不混其他批 |

## 三、门禁（每片必带）

| 门 | 判据 | 失败处置 |
|---|---|---|
| diffid | 48/0 + 4/4 + ASan/UBSan 0 | 立即回滚 |
| L3 | stage1/2 各 29/0 + 固定点 PASS | 立即回滚 |
| `hir_dual` | 全绿 + 逐例 `ir>0` 启用断言 + mode 0 的 `ir==0` 防真空 | 立即回滚 |
| `std_lock` | 215/0（含 L14）；verify/spec/ownership 31/14/22 | 修锁不回滚（除非结构性破） |
| 堆 | 片后 ≤48.5%；每片增量预算：GLOBAL-ARRAY/CALL-POS ≤100k、ADDR-AGG 每批 ≤500k；49% 暂停带 / 50% 红线不动；`heap_phase_probe.py` 与 `selfhost_heap.py` 同批跑、读数入账 | 超预算停手评估；撞带按 G-ALLOC-CLIFF 排查 |
| 快车道 | `sh tools/gate_fast.sh <tag>` 六类全绿（类型/VMT/diffid/堆/契约锁/格式） | 红即停 |
| 全量 | 只在推送前（pre-push 钩子按变更面分流）或同步点 | — |

**持续生效的规则**：G-NOT-VACUOUS（双轨两侧各走各的路；变异必真红）；G-SCOPE-TIMING（谓词/钩子与 `CG.CUR_SCOPE` 同步，单语句块由 `hir_body_stmt` 解包）；G-ALLOC-CLIFF（>64KB 单次请求先评估、记录 `margin_min`/`grew_n`、不依赖刚好的空洞）；G-BRK-MONOTONIC（guest `brk` 只增不减，先占后放无效，降堆只在峰值前请求上做）；预算三类数字不得混用。

## 四、更新规则

1. 每片提交前：更新本页「现场指针」、看板 M3-08 行与该片叙述段、账本末条、`docs/arch/x1-fallback-classify.md`（重测段）。
2. 每片之后：重跑 `tools/x1_fallback_classify.py`，按实测边际决定下一片（不沿用旧贪心顺序）。
3. 结构性决定（新规则/新不变量）→ `docs/hard-gates.md` / `docs/INVARIANTS.md` 同批入册。
4. 论文级/跨线复盘 → `docs/arch/parallel-retro-s3.md`（S3）与 `docs/PUSH-SEGMENT-*.md`（推送边界）。
5. 提交信息正文按 `docs/TRIRV-PLATFORM-AND-BOOTSTRAP.md` §0.1 惯例；本地提交用 `--no-verify`，推送由 pre-push 跑全量。
