# W4.1c 分步实现记录（2026-12-24）

状态：**W4.1c-2/3 已落（28.33%）；W4.1c 后续暂停待统一视图裁决**。目标：从 29.81%（14,984,136）压到 **≤28%**（14,074,511）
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

## W4.1c-2/3：atom 名块池 + 3-tryte base-243 索引（P0/P1 合并落地）

- **依赖裁决**：3-tryte 偏移索引必须先把名字移入字符池，故本批把 W4.1c-2（索引）与
  W4.1c-3（名块池）合并实现（0 新 HIR 节点/私编码/不改 `cc/hir.c`）。
- **红锁**：新增 `tests/w41c_atom_names.py`（常态 5/0、`--red` 4 变异；改前 `--red` 0/5 红）；
  `tests/w41b_hash_slabs.py` 更新 atom 名视图锁（helper/3-tryte 块下标），`--red` 10/0；
  套件清单 297→298。
- **实现**（`cc/cc.c` 22,507→**22,558 行 / 1,225,745 B / sha16 `dc706e54ffc2dacb`**，
  +51 行 +2,154 B）：
  - `ATOM_TXT_BLK=8192` 字符块池 + `ATOM_REF_MAX=243^3-1=14,348,906`；
    `atom_name_add` 按块存入并硬限超界；`atom_ref_get`/`atom_ref_put` 3 个 unsigned char
    存 base-243 偏移；`atom_name_of` 按线性偏移取名字；
  - `CG.ATOM_NAME` 从 9-tryte 指针块表改为每项 3-tryte 的 `unsigned char **` 块表；
    `atom_table_free` 逐块释放 `ATOM_TXT`（不再逐名 free）；`atom_intern` 不再 `strdup(s)`；
  - 净函数计数 +3（删 `atom_name_cell`、增 `atom_ref_get`/`atom_ref_put`/`atom_name_add`/
    `atom_name_of`），分母 **2,420→2,423**；`hir_general_c` 2,410/2,423 = **99.5% / 回退 13**
    （旧 `2,399/2,412=99.5%` 口径同增，不是覆盖下降）。
- **heap 实测**（`--tag w41c23`，`tmp/w24/s31_w41c23_heap.log`）：17/0；parsed 14,151,033（28.2%）
  → **峰值 14,240,493 / 50,266,112 = 28.33%**；较 W4.1c-1（14,803,911 = 29.45%）释放
  **563,418 tryte / 1.121 点**；距 ≤28% 还差 **165,982 tryte / 0.33 点**。
- **门禁**：`diffid` exit0 53/52/0 + 链接 4/4 + ASan·UBSan 0（自编译 1,282,419 B
  sha256 `5456ec25748e396b…`；`tmp/w24/s31_w41c23_diffid.log`）；`selfhost_l3` 固定点 PASS
  （`tmp/w24/s31_w41c23_l3.log`）；`hir_dual` 1144/0、`hir_general_c` 237/0、`selfhost_build` PASS；
  `unsafe_block_lock --red` 33/0（351/353）；`w41c_atom_names --red` 5/0、`w41b --red` 10/0、
  `w41red` 5/0、`w51b` 6/0、`cc_relax` 80/0、`selfhost_std_lock` 217/0。隔离全量按 2 步节点
  本轮补跑（298 套，结果见下）。
- **隔离全量 @ddb1548**：**298/298 PASS**，2782.6 s（`tmp/w24/s31_w41c23_full.log`）。
  并发压测下 W4.1 首跑 TIMEOUT（套件本身受并行负载），harness 串行重试 548.98s PASS；
  末表 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS。已推 `origin/cpp-frontend`。

## W4.1c-4 试验与统一视图停点（2026-12-24 Day1–2）

- W4.1c-4（哈希槽 3-tryte 压缩）曾实现并本地测试后，按用户「统一视图」决策**撤回**
  （`cc/cc.c` 回到 `ddb1548` 干净态，无未提交改动）；不落盘、不推送。
- Day1–2 只读盘点：见 [`memory-table-registry.md`](memory-table-registry.md)、
  [`heap-phase-probe-trace-design.md`](heap-phase-probe-trace-design.md)、
  [`hir-private-conventions.md`](hir-private-conventions.md) 原地升级；当前 **28.33%**（距
  ≤28% 差 165,982 tryte / 0.33 点），W4.1c 后续**暂停待裁决**。

