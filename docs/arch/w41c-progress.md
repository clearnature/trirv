# W4.1c 分步实现记录（2026-12-24）

状态：**进行中（主路径）**。目标：从 29.81%（14,984,136）压到 **≤28%**（14,074,511）
（需再释放 909,625 tryte / 1.81 点）。W4.1c 每步：红锁先 → 实现 → 实测 heap 入账 →
diffid 0 → L3 固定点 → 定向锁（hir_dual/hir_general_c/std_lock/BASE-A2/unsafe/selfhost_build）；
隔离全量每 2–3 步跑一次。Phase 2/3 不单独执行（0.96 点且阻断），留待 W5.3 后清理批。

## W4.1c-1：OFF_CHK 16→32 + 标签哈希负载 0.7→0.75（P1，已落地）

- **红锁**：新增 `tests/w41c_offchk_lh.py`（常态 4/0，`--red` 3 变异全部必报；改前跑
  `--red` 为 0/4 红）；登记进 `tests/run_all_tests.py`（套件 296→297）。
- **实现**（`cc/cc.c` 22,502→**22,507 行 / 1,223,591 B / sha16 `5206cb3e519a4846`**，
  +5 行 +506 B；0 新函数/0 新 HIR 节点/0 私编码/不改 `cc/hir.c`）：
  - `#define OFF_CHK 16` → `#define OFF_CHK 32`；`write_trv2` 的 chk 请求 166,815→~83.4k，
    落进 postasm `maxhole` 118,422，消掉 end 的 brk 增长；
  - `lh_build` 负载阈值 `cap*7 < n*10` (0.7)→`cap*3 < n*4` (0.75)，`lh_put` 同阈值；
    NLAB=23,150 保持 32,768 槽（不再扩到 65,536 槽）；注释说明 1.5×/0.8 同款无抖动。
- **heap 实测**（`tests/selfhost_heap.py --tag w41c1`，`tmp/w24/s30_w41c1_heap.log`）：
  17/0 PASS；base 16,777,216 / parsed 31,544,227 / compiled 31,581,127 →
  parsed 14,767,011 = 29.4% → **峰值 14,803,911 / 50,266,112 = 29.45%**
  （相对 Day1 基线 14,984,136 释放 **180,225 tryte / 0.359 点**；距 ≤28% 还差
  **729,400 tryte / 1.45 点**）。
- **门禁**：`diffid` exit0 输入 53 / 接受 52 / 目标同 52 异 0 / 链接 4 同 4 异 0 / ASan·UBSan 0
  （自编译输入 1,280,455 B sha256 `bf4c3acc0972d469…`；`tmp/w24/s30_w41c1_diffid.log`）；
  `selfhost_l3.py` 固定点 PASS（电池 29/0×2 + stage2≡stage1；`tmp/w24/s30_w41c1_l3.log`）；
  `hir_dual` 1144/0、`hir_general_c` 237/0、`selfhost_build` PASS；
  `unsafe_block_lock --red` 33/0（`raw_ptr_cast` 138/140、合计 351/353）；
  `w41b_hash_slabs --red` 10/0、`w41_streaming_memory --red` 5/0、`w51b_postasm_reclaim` 6/0、
  `cc_relax_fixpoint` 80/0、`selfhost_std_lock` 217/0。**隔离全量**：按每 2–3 步计划，留待
  W4.1c-2/3 组合后的工作树统一跑（暂未声称）。

## 决策留痕

- 累计从 29.81% → 29.45%；剩余到 ≤28% 的 1.45 点由 W4.1c-2/3/#4 继续：
  3-tryte 索引 + atom 名块池（预计 1.2–1.4 点）+ token 段备选（0.18 点）；若仍不够再评估
  `src` 流式/记录压缩。
