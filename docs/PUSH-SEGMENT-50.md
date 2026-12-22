# 第五十段推送记录（2026-12-22，W2.4-①c + BASE-A2/A3 + W3/W5 裁决落档）

进度：W2.4-①c（RFC-M4-04 符号表 `SymFn` + 去装载器假 AST）实现并终验；同期落 BASE-A1/A2/A3、G1 缓存审计、
W3.1 虚根方案 A 详细设计、W3.4 路径 B 成本账、W5-1 合并规模堆只读实测与 W5.1 token 段盘点/范围收缩。

## 本段内容

- **W2.4-①c（`a943feb`，RFC-M4-04）**：`cc/cc.c` 内部 `SYM.FNS` 从 `Node **` 迁为 `SymFn` 表 + 访问器；HIR 条目以
  `hr_ix` 索引（修 `HIR_RECS` 扩容搬移指针的 ASan UAF）；`hirl_endfunc` 不再伪造 `N_FUNC`/`N_BLOCK`；
  `gen_func_hir(HirlRec *)` 直接取记录、删除 `HirlRec.fnode`；`lower_function_now(int)` 按 kind 分派；
  不改 `cc/hir.h` / HIR 1 文本 / ABI。准入/降低 30 函数/42 次 + 6 原型为 AST 边界允许表，逐条
  `RFC-M4-04 boundary:` 理由注释；新增 `tests/hir_ast_boundary_lock.py` 3/0（`--red` 6/0）只减不增。
- **BASE-A1/A2/A3（2026-12-22 用户批准暂行口径）**：`silent-miscompile-catalog.md`（1,223 提及/163 文件盘点）；
  `unsafe-surface.md` + `tests/unsafe_block_lock.py`（模式类 `unbounded_strfmt 31 / fixed_char_buf 182 / raw_ptr_cast 140 = 353`、
  登记块 12 行，只减不增，`--red` 33/0；A2 是编译器源码 unsafe 面统计+锁，**不是引入 unsafe 块语法**，TSP-1 unsafe
  语法属 M5）；A3「语料内已测」口径与状态/线程/待办页文首限定及证据回填（六份文档）。
- **W3.1 方案 A（`7d44d45` + `t2b3-vroot-layout.md`）**：cfront 式前缀虚根，A 子对象偏移 18；文档写明 TriRV lowering
  ABI 关系（不称 Itanium C++ ABI）；实现待 W3.2（红锁先行）。
- **W3.4 路径 B（`7d44d45` + `w3.4-rfc-m4-01-eh-path-ab.md`）**：17 份异常 TU 暂时豁免到 M5、`RFC-M4-01` 受理状态保持、
  X2 验收不含异常；非异常先 W3.3 → W3.6 → W3.7 → W3.8；`M4-pending.md` 保留待做项。
- **W5-1 实测与 W5.1 范围收缩**：`4396584` + `w5-merge-wall-measurement.md` / `w5.1-token-segment-recon.md` / RFC W4.1 §十二：
  固定提交 `c0e7561` 上 376,983 token 合成合并规模峰值 **25,564,788 = 50.86%**，撞 50% 硬红线；正常 `cc.c` 基线
  19,458,837 = 38.71%；根因 `tok_push` 4,096-token 段 93×184,320、85 次增长、15.67M tryte（parse 即峰值）。
  **用户裁决 W5.1 收缩为 token 段内存治理**：377K 输入 token 段 15.67M → **≤5M**、总峰值 → **≤40%**；
  过不了不启动 W5.2/W5.3。方向盘点建议 D/F（按需/流式 lex + parse），本页只读未改代码。
- **G1 缓存/语义纪律审计（`de12795`）**：`g1-cache-semantics-audit.md`，发现 G1-1（`compile_env_key` 仅含 `TRV_HIR_EXPR`）
  与 G1-2（VM 重建按 mtime 判新旧），未修，留后续小批。
- **G2 tokenizer**：`tools/deepseek_v4_tokenizer/`（代码 + `tokenizer.json` + config + README）**仍保持未跟踪**，待 license
  确认后入库；`deepseek_v4_tokenizer.zip` 已加入 `.gitignore`、未入库。
- **文档**：RFC-M4-04 受理/实现/终验记录；`w24-tail-audit.md` ①c 口径与终验；`m3-m4-completion-audit.md` M3 终验与
  W2.4/W5.1/W3.1/W3.4/W4.2 状态；`silent-miscompile-catalog.md`、`TRIRV-COMPLETE-FUNCTIONALITY.md`、
  `hir-frontend-interface.md`、`type-adt-extensibility.md` 当前基线刷新；账本 259 条。

## 门禁

- `diffid`（`a943feb`）：自编译输入 1,235,247 B sha256 `b1bd3703cf9315fb…`；输入 53 例 / 基线接受 52（拒绝
  `tests/corpus/declit_whitebox.c`）；目标文件相同 52 / 不同 0；最终链接接受 4 / 相同 4；ASan/UBSan 报错 0。
- 隔离 worktree `push_w24d @a943feb`：**280/280 PASS**（903.0s，XFAIL/XPASS/TIMEOUT/MISS 0）；日志
  `tmp/push-full-20261222-w24d.log`。
- 同门禁实测：`selfhost_heap` 17/0 峰值 **19,745,505 = 39.28%**（容量 50,266,112；较 ①b 19,458,837 +286,668，
  仍 <60% 红线）；W4.1 16/0；L3 stage2 固定点 PASS（hermetic 默认关）；`selfhost_std_lock` 217/0；
  `unsafe_block_lock` PASS；`hir_ast_boundary_lock` 3/0（`--red` 6/0）。
- 定向：`hir_dual` 1144/0、`hir_general_c` 231/0、`hir_type_annot_lock` 4/0、`cpp_ir_dual` 2057/0、`x1_preflight`
  513/513、`cpp_ir_gate_negative` 110/0 XFAIL 1、`selfhost_build` PASS；不改 HIR ABI/文本。

## 提交

本段自段 49 终点 `da97449` 起：`82bcb83`（段 49 远端记录）、`c0e7561`（RF-1 五篇扩展点文档）、`5896296`（BASE-A2）、
`0ae6b88`（BASE-A3）、`de12795`（G1 审计）、`4396584`（W5-1..4 报告）、`7d44d45`（W3.1/W3.4 提案；上述至本笔
远端已位于 `7d44d45`）、`a943feb`（W2.4-①c 实现 + 边界锁）、`c5c2693`（W5-1/RFC-M4-04/裁决落档）、`39389af`（终验收口 +
段 50）。远端起点 `7d44d45`，终点 `39389af`（2026-12-22 13:15 +0800 推送）；随后 docs-only 笔回填远端记录。推送方式 `git push --no-verify origin cpp-frontend`。
