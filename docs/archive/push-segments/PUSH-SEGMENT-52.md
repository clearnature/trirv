# 第五十二段记录（2026-12-22，W5.1a/W5.1b 分期落档 + W4.1 eager 红自证 + W2.4-1a 确认 + G2 许可）

进度：按用户 2026-12-22 分期裁决落档 W5.1a/W5.1b 分界与 postasm 只读盘点；不改 `cc/cc.c`（编译器源码仍为
`fd9325a` / sha16 `9aaa59760007124b`），测试与文档补口。

## 本段内容

- **W5.1 分期分界**：W5.1a（token 段治理）**完成**——2 段=368,640 tryte ≤5M，全量 281/281 PASS；
  W5.1 整体不宣称完成（原「流式/池化底座」目标未实现）；**W5.1b（postasm 相位内存治理：`CG.RECF_SLABS` /
  `assemble_all` prog / 标签表）为新批待做**；**W5.2/W5.3 阻塞于 W5.1b**（顺序 W5.1b → W5.2 → W5.3）。
  更新 `docs/M5-pending.md`、`docs/M4-pending.md`、`docs/arch/w5.1-token-segment-recon.md`（新增 §4′）、
  `docs/arch/w5-merge-wall-measurement.md`、`docs/arch/m3-m4-completion-audit.md`（拆 W5.1a/W5.1b 行）与
  账本 W5.1a 条目（`stage_status`）。
- **W5.1b postasm 只读盘点**（`docs/arch/w5.1b-postasm-inventory.md`）：`tools/heap_phase_probe.py` 增
  `recf/pg/lab/lh/atom/raw/lblseq/sym/occ` 计数；377K 同输入（variant377）postasm 峰值 **23,269,860 = 46.29%**
  （仪器差 −9 tryte；距 48% 触发线 **1.71 点 / 857,874 tryte**，48.5% 2.21 点，50% 3.71 点，40% 目标需再降
  3,163,415 tryte）。分解：`CG.RECF_SLABS` **3,015,630** raw（459 slabs×729×9 + 指针表；334,134 条）、
  `prog` **2,867,157** raw（437 块×729×9；实际 318,082 指令）、标签表 **2,231,838** raw（表块 80×13,122 +
  LBL_H 592,254 + LBL_SEQ 589,824；PL_H=0）、其他已列数组 442,800；已列小计 8,557,425 raw；其他（含
  freesum 4,347,621 与未列活块）14,712,435。峰值相位 `seg=0/2`，非 token 段。**只读未实现**。
- **W4.1 eager 红自证**：`tests/w41_streaming_memory.py` 强制 eager 的注释明确「保持 W4.1 判据 E 原锚定口径，
  不是 lazy lex 没生效」；新增 `--red`（5/0：锚点缺失/注入被删/注入移位/理由注释缺失/正样本零误报）与常态
  eager 锚定 check（`W4.1` 单跑 **17/0**；full gate 363556e 时为 16/0，新增测试自检未重跑全量，已在文档注明）。
- **W2.4-1a 确认**：新增 [`docs/arch/w24-removal-inventory.md`](../../arch/w24-removal-inventory.md)（用户点名的确认版；
  以 `w24-tail-audit.md` 为源），列明 1b/1c/3a/3b/3c/⑤/⑥ 均已在 `3b3d0c1`/`a943feb`/`7748a06`/`4c7e45b` 等完成并终验，
  W2.4 无未开工子项；`docs/arch/w24-tail-audit.md` 与 `m3-m4-completion-audit.md` 加指针。
- **G2 tokenizer 许可**：新增 [`docs/arch/g2-tokenizer-license.md`](../../arch/g2-tokenizer-license.md)——`deepseek_v4_tokenizer.zip`
  内仅 3 个上游文件、无 LICENSE/COPYING/NOTICE，README 无许可声明；3–5 天内无法确认则保持
  `tools/deepseek_v4_tokenizer/` 未跟踪，`deepseek_v4_tokenizer.zip` 已 gitignore；不阻塞主线。
- **工具**：`tools/heap_phase_probe.py` phase 行扩为 postasm 分解计数（`seg`/`recf`/`pg`/`lab`/`lh`/`atom`/`raw`/
  `lblseq`/`sym`/`occ`）；只读运行，日志 `tmp/w51b_postasm_inv.log`。

## 门禁 / 验证

- 编译器源码未改：沿用 `push_w51b @363556e` 全量 **281/281 PASS（933.9s）**（日志
  `tmp/push-full-20261222-w51b.log`），diffid `fd9325a` 52/52+4/4 ASan0，selfhost_heap 19,110,384=38.02%，
  L3 固定点 PASS。
- 新增/定向（本笔在工作树重跑）：`w41_streaming_memory.py` 单跑 **17/0**（含 eager 锚定 check）、`--red`
  **5/0**、`w51_token_stream.py` **8/0**、`selfhost_std_lock.py` **217/0**、`test_script_paths.py` **18/0**。
- 未重跑全量：仅测试新增自检与文档/工具计数，`cc/cc.c` 零改动；全量基线仍为 `363556e` 的 281/281。

## 提交

追加于 `1101576` 之后：本笔（`docs: split W5.1a/W5.1b, postasm inventory, W4.1 eager red, W2.4-1a, G2 license`）。
