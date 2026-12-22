# W5-1～W5-4 合并规模堆只读实测（2026-12-22）

状态：**W5-1～W5-4 只读实测（固定提交 `c0e7561`）+ W5.1 实现后重测（2026-12-22，当前 lazy-lex 编译器）+ W5.1b-3 后重测（2026-12-22）**。**W5.1a 完成（368,640 tryte ≤5M）；W5.1b-3 完成：377K 总峰值 19,404,756 = 38.60% ≤40%（旧 46.29%，−7.69 点；parse/lower 37.26%、concat/postasm 38.60%）**；W5.2/W5.3 已解除阻塞待启动。见 [`w51b-postasm-result.md`](w51b-postasm-result.md)。
口径：`docs/arch/silent-miscompile-catalog.md` §6「语料内已测」；单位 tryte，容量 `50,266,112`（VM 常量现读）。

> **2026-12-22 用户裁决（W5-1 发现入档）**：377K token 实测 **50.86% 撞 50% 硬红线**（此前 ~46% 的估算作废）；
> 根因 `tok_push` 4,096-token 段 93 次 × 184,320 = 15.67M；**W5.1 范围收缩为「token 段内存治理」**——硬门：
> token 段 15.67M → ≤5M、377K 总峰值 ≤40%；过不了不启动 W5.2/W5.3。W5.1 只读盘点见
> [`w5.1-token-segment-recon.md`](w5.1-token-segment-recon.md)，实测在 W2.4-①c 后启动。

## W5-1 合并规模自举堆（固定提交 `c0e7561`）

**输入构造**（同 RFC §九 的 filler 口径：整数算术、无浮点/位运算；不改仓库源码）：
- 基底：`cc/cc.c`（`c0e7561`，1,183,100 B / 261,960 token，`TRV_TABLE_DEBUG=1` 实测）。
- 追加 1,667 个 filler 函数：
  `int w51_fill_NNNN(int a,int b,int c){ int x=a+b; int y=b*c-7; int z=x+y; if(z>100){z=z-a;}else{z=z+b;} return z+x*c-y; }`
- 变体：`tmp/w51/variant377/cc/cc.c`（+同目录 cc 依赖），**1,528,169 B / 41,718 行 / 376,983 token**
  （sha256 `bc503cb40c4d1f9af5aeff11201dae5d37564a392c9fb16e74ddf14ccde04a71`），相对当前 `cc.c` token +43.9%（对齐 RFC
  「合并规模约 377K token」口径；字节/密度差见 W5-3）。

**命令**（在隔离 worktree `tmp/routeb/step9/w51` 内）：
```sh
TRV_L3_STAGE2_STEPS=150000000000 python3 tests/selfhost_heap.py --src-root tmp/w51/variant377 --tag w51_377
python3 tools/heap_phase_probe.py --src-root tmp/w51/variant377 --tag w51_377 --steps 150000000000
```
首轮 60B steps 在 ~503s 处 `halted=0` 中止（两探针同；日志 `tmp/w51/*.steps60b.log`），非崩溃；150B steps 完成
（`selfhost_heap` 613s）。

**结果（`selfhost_heap`，17 PASS / 0 FAIL）**：
- `base=16,777,216`，`parsed=42,342,004`，`compiled=42,342,004`（绝对 brk）。
- **峰值占用 25,564,788 / 50,266,112 = 50.86%**；`parsed` 点占用 = 峰值（之后不再顶高 brk，靠空洞复用完成）。
- 与 RFC §4.5 的旧预测对比：旧基线合并规模 ~58%、两项细块后 ~51.9%–55.5%；本固定提交实测 **50.86%**（比旧预测低约 1–4 点，
  因期间 W4.1 + `3789331` 堆修复与 ①b 源码变化；这一值本身已高于 48% 触发线，说明合并墙仍在）。
- 耗时 613s（VM 按 377K token；首轮 60B 步数不足，记录步数预算也是测量口径一部分）。

**相位探针（`heap_phase_probe`，同输入）**：所有阶段 brk 在 `parse` 即到 42,342,031（delta 25,564,815 = 50.86%），
`lower/concat/preasm/postasm/release/prewrite/end` 均不再顶高 brk；`maxhole/freesum` 如下：

| 相位 | brk（绝对） | 较堆底 delta | maxhole | freesum |
|---|---:|---:|---:|---:|
| base | 16,777,216 | 0 | 0 | 0 |
| parse | 42,342,031 | 25,564,815（50.86%） | 4,609,404 | 8,312,247 |
| lower | 42,342,031 | 25,564,815 | 4,609,404 | 10,821,555 |
| concat | 42,342,031 | 25,564,815 | 4,017,294 | 10,901,079 |
| postasm | 42,342,031 | 25,564,815 | 1,547,433 | 6,773,760 |
| end | 42,342,031 | 25,564,815 | 1,547,433 | 11,041,344 |

大请求站点（阈值 65,536 tryte）：**17 个站点 / 127 次事件 / 99 次顶高 brk / 合计 23,016,105 tryte**。主要来源：
`tok_push`（93 次 × 184,320，85 次增长，合计 **15,668,730**；每段 4,096 token 的固定段请求在合并规模下反复放不进洞）、
`pp_putc`（6 次，最大 2,097,152，增长合计 2,424,897）、`main`（1,753,030，生长 1,753,056）、`pp_readfile`（1,528,171）、
`atom_rehash`（472,392）、`atom_intern` / `newlbl`（各 294,912）等。**下一步候选把 `tok_push` 的 token 段请求变小或复用**，
而不是先动 AST 节点池（与 W4.1 RFC C4 的旧判断相比，合并规模下的主导项已提前变成 token 段）。

## W5-2 C++ 降级 C 管线堆基线（`c0e7561`，只读）

**主机进程 RSS（`time -l`，单位 bytes；与 guest tryte 非同口径，只作宿主侧基线）**：
- `tricpp`（`build_cport`，`-std=gnu11 -O2`）对 77 条 Golden 正例 `.cpp` 逐个降级 C：0 失败；RSS min **1,720,320** /
  median **1,851,392** / mean **1,846,498** / max **2,179,072**（`test45_integration.cpp`）；输出降级 C 合计 117,043 B。
- 同一批 77 份降级 C 经 `trirv_cc`（`TRV_HIR_EXPR=1`，host `-O2`）编 `.trvo`：0 失败；RSS min **2,244,608** /
  median **2,441,216** / mean **2,463,983** / max **2,883,584**（`test45_integration.cpp`，同一最大输入）；输出 .trvo 合计 394,990 B。
- 数据：隔离 worktree `tmp/w51/w52/w52.json`（草稿，不入库；77×2 行逐文件读数）。

**Guest 自举堆基线（最大一份降级 C：`test45_integration.c`，7,174 B；`heap_phase_probe --input`）**：
- phase brk：base 16,777,216 → parse 17,559,901 → lower 18,062,767 → concat/postasm 18,240,517 → end **18,306,073**；
  峰值 delta **1,528,857 = 3.04%** 容量；5 个大请求站点/5 事件/4 次增长（合计 489,546 tryte）。
- 限制：单份最大 TU 不是 C++ 整语料聚合；仓库没有 `tricpp` 的 guest 自举堆套件（RFC §十已登记），RSS 与 guest tryte
  不可混比。

## W5-3 字节门槛 / 相位敏感性（基于 W5-1 + 固定提交基线）

- 固定提交正常 `cc.c`（261,960 token / 1,183,100 B）门禁基线：`selfhost_heap` 峰值 **19,458,837 = 38.71%**（`push_w24c`）；
  ①c 后最新常规基线（`push_w24d @a943feb`）为 **19,745,505 = 39.28%**（+286,668），本页 W5-1 数字仍按固定提交 `c0e7561` 口径。
  同提交基线相位探针（`heap_phase_probe --src-root . --tag w51_base`）：`parse` 即 brk **36,236,098**（delta 19,458,882 =
  38.71%，与 `selfhost_heap` 差 45 tryte 仪器口径）、后续所有相位同 brk；maxhole 369,693 / freesum 5,692,104（parse）；
  15 个大请求站点 / 94 事件 / 71 次增长 / 17,230,707 tryte（`tok_push` 64 次 ×184,320、58 次增长、10,691,604）。
- 合并规模（376,983 token / 1,528,169 B）：**25,564,788 = 50.86%**（parse 即峰值，后续相位同 brk）。
- 两点线性内插（仅作敏感性读法，不冒充分段函数）：斜率 **53.08 tryte/token**；相对基线抬升 **+6,105,951 tryte = +12.15 点**。
  - 45% 对应约 321,505 token（按 cc.c 密度折算约 1.45 MB）；
  - **48% 对应约 349,912 token（约 1.58 MB）**；48.5% 对应约 354,647 token（约 1.60 MB）；50% 对应约 368,850 token（约 1.67 MB）。
  - 合并规模 376,983 token 已越过 48% 线约 27,071 token（高 2.86 点）；**字节门槛（按当前 `cc.c` 4.52 B/token）约 1.58 MB**；
    注意合成 filler 密度 4.05 B/token 低于真实合并源 4.52 B/token，且相位表显示 377K 时峰值已在 parse 点锁定，
    真实合并源若 token/字节构成不同，门槛会随 token 段/洞分布偏移（W5-1 的 17 站点数据给出相位敏感面）。
- 相位敏感性：固定提交上基线与合并规模都一样在 `parse` 点锁定峰值、之后所有相位 brk 不再增长；旧 RFC 7a9f7b3 的
  「parse 35.29% → 汇编后 47.10%」是 W4.1 落地前相位；W4.1 + 期间堆修复后当前瓶颈已提前到解析点。不能把旧曲线斜率
  （43.6 tryte/token）直接套到当前提交：实测两点斜率 53.08，且 `tok_push` 184,320 段请求的 93 次（85 次增长）主导大请求账单。
- 未做：未在 377K 上再跑字节 padding 变体（+bytes 同 token）的独立 VM 实测（要另跑 ~600s）；这是 W5-3 的残余未测，
  不外推为已测。

## W5-4 回写合流墙估算（结论与建议）

- **结论（2026-12-22 用户裁决）**：固定提交 `c0e7561` 上，376,983 token 合并规模自举峰值 **25,564,788 = 50.86%**，
  **撞 50% 硬红线**（此前估算 ~46% 作废）；W4.1 + 期间堆修复把旧预测 56–58% 压到 50.86%，但**没有把合并墙压到 50%
  以下**，离 W5.1 目标 ≤40% 还差 10.86 点。
- **W5.1 范围收缩**：不再是「流式/池化底座」泛目标，而是 **token 段内存治理**——硬门：377K 输入下 token 段
  15.67M → **≤5M**、总峰值 **≤40%**（当前 50.86%）；达标前不启动 W5.2/W5.3。实测账单：`tok_push` 4,096-token 段
  93 次 ×184,320、85 次顶高、合计 **15,668,730** 是最大头；`pp_putc` 2.42M + `main` 1.75M + `pp_readfile` 1.53M
  次之。段变小只是把 93 次拆成 368 次（总量不变），**不单独解决问题**；候选见 W5.1 只读盘点。
- **不宣称**：本页只读；未实现任何优化；未跑全量门禁；实际 M5 合流后真实源（`cc.c + cpp/c/*.c` 约 1.78 MB
  当前字节）与 synthetic filler 的 token/AST 分布不同，需真实合并源重测。
- 跨页：回写 [`rfc-w41-streaming-memory.md`](../rfc/rfc-w41-streaming-memory.md) §十二（后续 W5-1 实测）与
  [`m3-m4-completion-audit.md`](m3-m4-completion-audit.md) 指针；M4/M5 待办页记录 W5.1 范围收缩；口径遵守 §6「语料内已测」。


## W5.1 实现后重测（2026-12-22，当前编译器 + 同 variant377 输入）

**口径**：`tools/heap_phase_probe.py --src-root . --input tmp/routeb/step9/w51/tmp/w51/variant377/cc/cc.c
--tag w51lazy377 --steps 150000000000`（当前 lazy-lex `cc/cc.c` 插桩编译为 guest 编译器，消费 W5-1 同一
376,983 token / 1,528,169 B / 93 段合成源）；所以与上表 W5-1 固定提交 c0e7561 的 25,564,788 同输入可比。
实现见 [`w5.1-token-segment-recon.md`](w5.1-token-segment-recon.md) §5。

| 项 | 实测 | 结论 |
|---|---:|---|
| token 段存活峰值 | **2 段 = 368,640 tryte**（`seg=1/2` parse、`seg=0/2` lower 后；主机 `seg_live_peak=2`） | **≤5M，过**（旧 93 段 / 15.67M 增长） |
| 解析点 / 降低点 brk delta | 19,655,262 = **39.10%**（两相位同值） | <40%（余 0.90 点） |
| concat 后 brk delta | 21,201,327 = **42.18%** | 超 40% |
| **postasm 峰值 brk delta** | **23,269,869 = 46.29%** | **FAIL ≤40%（超 6.29 点）** |
| 相对 W5-1 旧峰值 | 50.86% → 46.29%（−2,294,919 tryte / −4.57 点） | 改善，未过门 |

- 大请求合计 16,603,650 tryte（旧 23,016,105）；`tok_push` 仍列最大站点（93×184,320、48 次 grew、8,848,224），
  但 postasm 峰值相位 `seg=0`；未达 40% 的余量不在 token 段驻留，而归 `CG.RECF_SLABS`（334,134 条记录）/
  `assemble_all` 的 prog/标签表等（W4.1 未覆盖的 postasm 增量为：parse 19.65M → concat 21.20M → postasm 23.27M）。
- **结论（2026-12-22 分期裁决）**：W5.1a token 段判据过（2 段=368,640 tryte ≤5M）**并确认完成**；总峰值 46.29% 仍未达 W5 合流
  阻塞目标（距 48% 触发线仅 1.71 点）；**W5.1 整体不宣称完成**，原「流式/池化底座」未实现；**W5.1b（postasm 相位内存治理：
  `CG.RECF_SLABS` / `prog` / 标签表）为新批待做**，W5.2/W5.3 阻塞于 W5.1b。
- W5.1b 只读前置：postasm 相位分解（`CG.RECF_SLABS` / `prog` / 标签表 / 其他）见 [`w5.1b-postasm-inventory.md`](w5.1b-postasm-inventory.md)。
- 终验：隔离 worktree `push_w51b @363556e` 全量 **281/281 PASS（933.9s）**、正常自编译 `selfhost_heap` 17/0 峰值
  **19,110,384 = 38.02%**、L3 固定点 PASS、`selfhost_std_lock` 217/0；W4.1 探针适配后 16/0（后续加 eager `--red` 5/0 与锚定自检，单跑 17/0，见 recon §5）。

## W5.1b-3 postasm 内存治理后重测（2026-12-22）

**口径**：同输入 variant377（376,983 token / 1,528,169 B / 93 段）；
`tools/heap_phase_probe.py --src-root . --input tmp/routeb/step9/w51/tmp/w51/variant377/cc/cc.c
--tag w51b_final2 --steps 150000000000`；源码 `cc/cc.c` 21,913 行 / 1,194,058 B / sha16 `817661d9974ab45a`；
实现见 [`w51b-postasm-result.md`](w51b-postasm-result.md) / [`w51b-postasm-design.md`](w51b-postasm-design.md)。

| 相位 | 旧 W5.1a brk delta | **W5.1b-3 brk delta** | 变化 |
|---|---:|---:|---:|
| parse / lower | 19,655,253 / 39.10% | **18,727,119 / 37.26%** | −928,134 |
| concat | 21,201,318 / 42.18% | **19,404,756 / 38.60%** | −1,796,562 |
| **postasm 峰值** | **23,269,860 / 46.29%** | **19,404,756 / 38.60%** | **−3,865,104 / −7.69 点（≤40% PASS，余量 701,688 / 1.40 点）** |

- 输出 `.trv` SHA-256 `cb57862eaa761bc0fc8eee7e4e44f8a788a55e5bc8be8f1108401d0403c9d2be` 与治理前逐字节相同；
  VM 步数 73,826,926,871（较旧 74,260,402,608 −433,475,737），exit=0。
- 归因：T1 PP 宏状态在 parse 前释放（parse/lower −928k）；T2 `LBL_SEQ`/`PEND_UNDEF`/`FBLOCKS`/`TVO_OUT` 数组释放
  使 concat 增量由 1.55M 降至 678k；T3 记录 slab 编码逐片回收 + `pg_alloc` 增量分配使 postasm 增量为 **0**。
  T2 实测校正：TVO 行串逐行 free 会触发 guest 分配器空闲链表 O(n²)（+2.29B 步），改为释放两个 294,930 的
  `LBL_SEQ` 块 + 两个 36,882 的 undef 数组；TVO 行串保留（仍被空闲表外的活块统计）。
