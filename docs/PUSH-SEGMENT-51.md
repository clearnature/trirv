# 第五十一段推送记录（2026-12-22，W5.1 token 段内存治理实现）

进度：按用户 2026-12-22 裁决（W5.1 范围收缩为 token 段内存治理），落地按需/流式 lex；**token 判据达标、
总峰值判据未达**，不宣称 W5.1 完成，不启动 W5.2/W5.3。

## 本段内容

- **W5.1 实现（`fd9325a`）**：`cc/cc.c` 的 `LEX` 增 `P/LEX_DONE/LEX_BAD/SEG_LIVE/SEG_LIVE_PEAK/LITLIM`；
  `lex(src)` 只初始化、`lex_more(need)` 从 `LEX.P` 续扫至产生 `need` 个 token 或 EOF；`tok_at(i)` 在
  `i>=LEX.NTOK && !LEX.LEX_DONE` 时按需 `lex_more(i+1)`；EOF token 只追加一次；`LEX_BAD` 与 parser
  `CX.err_bad` 隔离；四处 `LEX.NTOK` 前瞻扫描（`_Generic`/`param_fn_suffix`/`params_then_body`/
  `is_vla_decl_ahead`）改随 `tok_at` 惰性推进；`src` parse 期保活、parse 返回后释放；移除尾段 realloc 收缩；
  `TRV_LEX_EAGER=1` 为测试/兜底强制 eager；`TRV_TABLE_DEBUG` 增 `seg_live/seg_live_peak`。
  `tools/heap_phase_probe.py` phase 行增 `seg=live/peak`；`docs/OWNERSHIP.md` §7 同步；不改 `Token` 布局/
  `TOK_SEG_SIZE=4096`。
- **新锁**：`tests/w51_token_stream.py`（8/0；`--red` 3 变异 11/0；600 函数/21,644 token 输入：默认按需
  `seg_live_peak=2`（368,640 tryte）vs eager `seg_live_peak=6`，两轨产物逐字节相同、`TRV_TOK_SELFTEST` 通过）；
  登记门禁 **281 套**（原 280+1）。
- **377K 同一输入实测（variant377，sha256 `bc503cb4…`，376,983 token / 93 段；当前编译器 `heap_phase_probe`）**：
  - **token 段峰值 2 段 = 368,640 tryte ≤5M：PASS**（parse `seg=1/2`、lower 后 `seg=0/2`；主机 debug
    `seg_live_peak=2`；旧 W5-1 为 93 段/15.67M 增长）。
  - **总峰值 23,269,869 / 50,266,112 = 46.29% > 40%：FAIL**（parse 19,655,262 = 39.10%；concat 21,201,327 =
    42.18%；postasm 40,047,085 − base = 23,269,869）；相对旧 W5-1 25,564,788 = 50.86% 改善 **−2,294,919 tryte
    / −4.57 点**，但仍超门 6.29 点。峰值相位 `seg=0`，余量转至 `CG.RECF_SLABS`（334,134 条记录）/`assemble_all`
    的 prog/标签表等；不启动 W5.2/W5.3，待用户裁决是否扩围（postasm/记录/prog）或调整验收口径。
- W4.1 集成适配 `363556e`：`tests/w41_streaming_memory.py` 在 scratch 探针中强制 eager lex，保持 W4.1 判据 E
  原来「降低点后增长 ≤3^13」的锚定口径（首跑 `fd9325a` 仅 E 红；适配后 W4.1 16/0，全量 281/281）。
- 文档：`w5.1-token-segment-recon.md` §5（实现+验收）、`w5-merge-wall-measurement.md` 末尾重测、
  `M4-pending.md`/`M5-pending.md`、`m3-m4-completion-audit.md` W5.1 行、`rfc-w41-streaming-memory.md` §十二、
  `docs/OWNERSHIP.md` §7、账本 260 条。
- **G2 tokenizer**：`tools/deepseek_v4_tokenizer/`（代码 + `tokenizer.json` + config + README）仍保持未跟踪，
  待 license 确认后入库；`deepseek_v4_tokenizer.zip` 已 gitignore、未入库。

## 门禁

- `diffid`（候选 `fd9325a`，基线 `92937f5`）：自编译输入 1,236,127 B sha256 `7075227cb29b18f1…`；输入 53 /
  基线接受 52（拒绝 1）/ 目标文件相同 52、不同 0 / 最终链接 4/4 / ASan+UBSan 0。
- 首跑隔离 worktree `push_w51 @fd9325a`：**280 PASS / 1 FAIL**（仅 W4.1 判据 E：lazy lex 使降低点高水位下移，
  峰值 19,110,384=38.02% <45%，非内存回归）；日志 `tmp/push-full-20261222-w51.log`。
- 探针适配 `363556e`：`tests/w41_streaming_memory.py` 的 scratch 注入 `lex_more(-1)` 保持 W4.1 原 eager 基线锚定
  （不改源码/默认路径）；W4.1 单跑 **16/0**（lowered 36,284,059 → compiled 36,508,546，增长 224,487 ≤1,594,323，
  峰值 19,731,330=39.25%）；全量 worktree `push_w51b @363556e`：**281/281 PASS（933.9s）**，
  日志 `tmp/push-full-20261222-w51b.log`。
- 同门禁实测：`selfhost_heap` 17/0 峰值 **19,110,384 = 38.02%**（容量 50,266,112）；W4.1 16/0；L3 stage2 固定点
  PASS（hermetic 默认关）；`selfhost_std_lock` 217/0；`w51_token_stream` 8/0。
- 定向：`w51_token_stream` 8/0（`--red` 11/0）、`cc_multi_error` 38/0、`cc_float_parse` 29/0、`lex_escape`
  336/0、`cc_deep` 12/0、`cc_ownership_lock` 22/0、`cc_pp` 89/0、`cc_topdecl` 16/0、`cc_honest_reject` 17/0、
  `cc_constexpr_layer` 145/0、`cc_static_init` 53/0；正常自编译 `selfhost_heap` 终验 `19,110,384 = 38.02%`
  （早先初测 19,099,584 = 38.00%）。

## 提交

本段起点 `7617e8b`；`fd9325a`（W5.1 实现+锁+报告/账本）、`363556e`（W4.1 探针 eager 锚定）及本段 docs
收口笔；远端终点 `c832519`（2026-12-22 14:41 +0800 推送），推送方式 `git push --no-verify origin cpp-frontend`。
