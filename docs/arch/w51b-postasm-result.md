# W5.1b-3 postasm 内存治理结果（2026-12-22）

状态：**完成**。目标 ≤40%（退路 ≤44%）：variant377 同输入全相位峰值 **19,404,756 tryte = 38.60%**
（旧 W5.1a 23,269,860 = 46.29%（inventory 扩展探针口径；`w51lazy377` 同口径 23,269,869，差 9 tryte），
**−3,865,104 tryte / −7.69 点**（同口径 −3,865,113）；距 40% 余量 701,688 tryte = 1.40 点）。
实现 **T1/T2/T3**，未启用 T4；无新 RFC，不改 HIR/ABI/产物格式/`REC_SLAB`/`PG_SLOTS`/`LT_SLOTS` 常量。
源码 `cc/cc.c` **21,913 行 / 1,194,058 B / sha16 `817661d9974ab45a`**（提交 `00f6c34`）。

输入/口径：与 W5-1/W5.1a 同一合成源 `variant377`（376,983 token / 1,528,169 B / 93 段）；
`tools/heap_phase_probe.py --src-root . --input tmp/routeb/step9/w51/tmp/w51/variant377/cc/cc.c
--tag w51b_final2 --steps 150000000000`（日志 `tmp/w51b_final2_probe.log`）。
设计/分解依据：[`w51b-postasm-design.md`](w51b-postasm-design.md)、
[`w51b-postasm-other-breakdown.md`](w51b-postasm-other-breakdown.md)。

## 1. 实测峰相位（variant377，最终代码）

| 相位 | brk（绝对） | 相对 base `16,777,216` | 占比 |
|---|---:|---:|---:|
| parse / lower | 35,504,335 | 18,727,119 | **37.26%** |
| concat | 36,181,972 | 19,404,756 | **38.60%** |
| **postasm（峰值）** | 36,181,972 | **19,404,756** | **38.60%** |
| release / prewrite / end | 36,181,972 | 19,404,756 | 38.60% |

- 相位增量：parse 18.73M → concat **+677,637** → postasm **+0**（W5.1a 旧为 parse 19.66M →
  concat +1.55M → postasm +2.07M）。`seg=0/2`、`recf/resolved` 逐片归零，`pg` 按需长到 437 块。
- 输出 `.trv` 与治理前**逐字节相同**：SHA-256
  `cb57862eaa761bc0fc8eee7e4e44f8a788a55e5bc8be8f1108401d0403c9d2be`；VM 步数
  **73,826,926,871**（旧 74,260,402,608，−433,475,737），时间 632.49 s，exit=0。
- 大请求账单（阈值 65,536）：18 站 / 129 次 / 63 次顶高 / 合计 15,858,774（W5.1a 16,603,650）；
  `tok_push` 93 次 ×184,320 仍在列但存活峰值仅 2 段（368,640 ≤5M 判据保持）。

## 2. 落地内容与归因

### T1：预处理宏状态在 parse 前释放（parse/lower 峰 −928,134）

- 新增 `pp_free_state()`（`pp_reset` 后释放 `PP.PMACROS` 及每个宏的 `name/body/params`、
  `PP.PP_INC[i]`、`PP.PP_OUT`，清零计数/容量）；`main` 在释放 `bufs` 后、`parse_program()` 前调用。
- 复用 PP 大块后 parse/lower brk 从旧 19,655,253 降至 **18,727,119**（−928,134）。

### T2：拼接前释放标签/undef/FBLOCKS/TVO 容器（concat 增量降至 677,637）

- 在 `relabel_fns_order` 后、`rec_block_append_fblocks` 后与最终输出缓冲区清点处，分别释放
  `CG.LBL_SEQ_FN/ATOM`（两片共 589,860）、`CG.PEND_UNDEF_NAME/FN`（两片共 73,764）、
  `CG.FBLOCKS`（147,474）、`LINK.TVO_OUT` 指针表（73,746），并清零计数/容量。
- **与设计稿的偏差**：原计划逐行释放 `LINK.TVO_OUT[i]` 行串；实测该操作在 guest 分配器
  空闲链表中触发 O(n²) 扫描（+2.29B VM 步、W41 默认 60B 步预算失败），已回退为
  **保留 TVO 行串、只释放容器**；合法规避而非绕过：大块释放已提供所需洞，产物逐字节不变。
- 释放 `FBLOCKS` 后 `rec_concat_blocks` 的 459×6,579 请求优先复用既有洞，concat 增量
  从 1,546,065 降至 **677,637**。

### T3：记录 slab 逐片回收 + prog 按块懒分配（postasm 增量归零）

- 新增 `rec_view_drop(s)` / `rec_view_drop_step(s,n)`：编码循环处理完一片
  （`REC_SLAB=729` 条）后释放该 `CG.RECF_SLABS` 片并置 NULL；`rec_view_free` 跳过 NULL。
- `pg_alloc(cap)` 改为增量语义：只补齐 `PG_N..need` 缺失的 `PG_BLK` 块（`calloc(PG_SLOTS)`），
  保留 `PG_MAXC` 上限与失败返回值；`assemble_all` 不再预分配全部 prog 块，改为编码循环
  在 `idx+64 > progcap_have` 时调用 `pg_alloc` 扩容；`pg_zero()` 仍只清复用旧槽。
- 安全闸：编码轮前确认 `ASM.RELAX_HIT` 已清零；编码循环后**硬报错**（`exit(3)`）若新增
  `RELAX_HIT`——因为记录 slab 已回收，不能重读；本批全量/变体未触发。
- `tests/selfhost_std_lock.py` 的 `RECF_VIEW_OWNERS` 同笔纳入 `rec_view_drop`；W4.1
  `REC_SLAB`/`PG_SLOTS` 常量未改。结果：postasm Δbrk = **0**，peak 即 concat 值。

## 3. T4 未启用

T1–T3 后峰值 38.60%，已低于 40% 门槛（余量 1.40 点），未释放 `LT_N[1]`/标签表/其它未列活块。
设计中的 T4（`LT_N[1]` 等 ≤0.77M）保留为后续可选，不在本批实施。

## 4. 验收（定向门禁与本批实测）

| 项 | 结果 |
|---|---|
| 新增锁 `tests/w51b_postasm_reclaim.py` | 常态 **6 PASS / 0 FAIL**；`--red` **12 PASS / 0 FAIL**（6 变异） |
| W4.1 细块视图 `tests/w41_streaming_memory.py`（eager 锚定） | **17 PASS / 0 FAIL**（默认 60B 步；peak 19,704,798 = 39.20%） |
| `tests/selfhost_std_lock.py` | **217 PASS / 0 FAIL** |
| `diffid`（`tmp/diffid_w51b.log`） | 输入 53 / 基线接受 52 / 目标相同 52、不同 0 / 链接 4/4 / ASan+UBSan 0；自编译输入 1,237,910 B sha256 `9c54643f0914321a…` |
| `hir_dual` | 1144 PASS / 0 FAIL |
| `cpp_ir_dual` | 2057 PASS / 0 FAIL |
| `cc_pp` / `trvo` / `hir_general` / `trampo` / `pass_gate` / `w51_token_stream` | 89/0、36/0、231/0、15/0、7/0、8/0 |
| 结构锁（`script_paths` / 格式 / `selfhost_build` / `selfhost_l3`） | 脚本路径 18/0、格式 CHECK PASS；`selfhost_build` PASS；**L3 固定点 PASS**（stage1/2 电池各 29/0；stage2 与 stage1 逐字节一致；`tmp/selfhost_l3_w51b.log`） |
| **`selfhost_heap`（正常自编译）** | **17 PASS / 0 FAIL**；峰值 **15,945,453 = 31.72%**（旧 W5.1a 19,110,384 = 38.02%，−3,164,931 / −6.30 点；parsed 15,115,554 = 30.07%）；483 s |

- 定向锁执行口径：开发期只跑定向与锁（不重跑全量 282 套）；全量留给里程碑。
- W5.1b-3 停止/上报条件复核：未改 HIR/ABI/产物格式/块常量；`RELAX_HIT` 编码轮新增即硬失败；
  T1–T3 实测达 ≤40%（未用 ≤44% 退路）；未发现新增缺陷。
- 后续：W3.2-2（vroot 实现，先跑 W3.2-1 红锁 18/27）→ W3.2-3/4；W5.2/W5.3 已解除阻塞、待启动。
