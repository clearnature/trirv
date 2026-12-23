# W4.1b 堆治理结果（2026-12-23）

状态：**已落地并达 W5.2 堆启动门槛（≤30% 精确 29.96%）**。基线 HEAD `14675c2`（S26 源码
`cc/cc.c` 22,435 行 / 1,219,823 B / sha16 `da11ffff46764cdb`；S26 堆 16,305,714 /
50,266,112 = 32.44%）。本批源码 **22,499 行 / 1,222,782 B / sha16 `5ef3701f3f909e58`**
（+64 行，+2,959 B），未改 `cc/hir.h`、`cc/hir.c`、HIR 节点/私有编码、产物格式或 13 边界。
相关：[`s29-phase2-heap-eval.md`](s29-phase2-heap-eval.md)、[`w22-remaining-reorder.md`](w22-remaining-reorder.md) §16、
[`w41b_hash_slabs.py`](../../tests/w41b_hash_slabs.py)。

## 一、结论与读数

| 项 | 数值 | 说明 |
|---|---:|---|
| 基线 S26 峰值 | 16,305,714 / 50,266,112 = 32.44% | 距 33% 仅 0.56 点 |
| W4.1b 峰值（`--tag s29c`） | **15,061,905 / 50,266,112 = 29.96%** | 解析 14,766,201 = 29.4%；自编译 453 s |
| 释放量 | **1,243,809 tryte / 2.47 点** | 32.4388% → 29.9643% |
| 距 33% 硬线 | 1,525,912 tryte / 3.04 点 | 33% 线 = 16,587,817 |
| 距 30% 目标线 | 17,929 tryte / **0.04 点** | 30% 线 = 15,079,833.6；达标但余量很窄 |
| 自举堆 PASS | 17 / 0 | `tmp/w24/s29c_heap.log`；`selfhost_heap.py --tag s29c` |

**W5.2 启动条件**：按用户裁决“堆回到 ≤30% → W5.2 启动”，本批精确值 29.96% 已满足；但距 30%
仅 0.04 点，W5.2 每片须重跑 `selfhost_heap` 并把单批增量压在余量内（33% 硬线仍须守住）。

## 二、落地改动（保 13 边界、无新 HIR 节点）

1. **atom 哈希槽/名字表固定块视图**（块长 3^6 = 729）：
   - `CG.ATOM_H` 改 `int **` 块表（`atom_h_get`/`atom_h_put` 按 `k/729`、`k%729` 索引，
     `atom_rehash`/`atom_hash_clear` 逐块 calloc/free）；`CG.ATOM_NAME` 改 `char ***` 块表
     （`atom_name_cell` 索引，`atom_name_grow` 按 729 槽惰性扩块）。
   - `atom_intern` 哈希增长由 2×/0.7 负载改为 **1.5×/0.8 负载**：自举 atom 表从 52,488 槽
     降到 33,211 槽（约省 17.3 万 tryte；哈希只影响查找、不改变 atom id/输出）。
2. **标签序表 `LBL_SEQ_FN/ATOM` 固定块视图**：原 GROW 数组改 729/块惰性扩块
   （`lblseq_grow`）；`newlbl` 在已 intern 时直接返回 `atom_name(id)`，去掉重复 `strdup`
   的标签名串（约 2.3 万个标签名不再双份驻留）。
3. **RECF 视图惰性 slab + 拼接边拷边释放**：
   - `rec_view_new` 只分配指针表；新增 `rec_view_slab` 在写入时按 `REC_SLAB=729` 惰性分配
     slab（`rec_finalize` 同步走该入口）。
   - `rec_concat_blocks` 逐块拷贝时用 `rec_view_slab` 按需分配、每拷完一个旧块立即
     `free(CG.BLOCKS[b].recs)` 并置 NULL，消除“全部新 slab 先分配、旧块后释放”的拼接
     双重驻留（峰相位实测正是 concat）。
4. **结构锁**：`tests/w41b_hash_slabs.py`（新增，常态 + `--red` 6 变异，共 7/0）锁 atom/标签序
   块视图、helper、清理点与 `newlbl` 复用；`tests/selfhost_std_lock.py` L14 扩展为
   `rec_view_new` 壳 + `rec_view_slab` 惰性分配 + `rec_concat_blocks` 边拷边释放（含红自证）；
   `tests/run_all_tests.py` 登记新套件（全量清单 295→296）。

## 三、相位依据与否定变体（G-ALLOC-CLIFF）

- **改动前相位（`tmp/w24/s29_w41b_phase.log`，仅 atom/标签序块视图、尚未 streaming/atom
  增长时）**：parse/lower brk 31,715,776（占用 14,938,560），**concat** 32,432,887
  （占用 15,655,671，+716,111），postasm/release 持平 → 峰值在 concat，不在 assembly 期
  标签哈希/快照释放。
- **否定变体（已撤回）**：在 `rec_concat_blocks` 开头提前释放当前已空的 `CG.REC_SLABS`
  （14 块，约 9.2 万 tryte），`--tag s29d` 实测峰值反升到 **15,118,155 = 30.08%**
  （碎片形状改变使后续分配更多次顶高，净劣于 29.96%）；按实测撤回，保留被 `--tag s29c`
  测过的源码指纹 `5ef3701f3f909e58`。这是 G-ALLOC-CLIFF 的又一实例：更早释放不等于更低峰值。

## 四、覆盖率分母与边界（诚实登记）

- W4.1b 新增 8 个实现 helper（`atom_h_get`、`atom_h_put`、`atom_name_cell`、
  `atom_hash_clear`、`atom_table_free`、`atom_name_grow`、`lblseq_grow`、`rec_view_slab`），
  全表函数分母 **2,412 → 2,420（+8 helper，不是语料扩充/新目标）**。
- `tests/hir_general_c.py` 237/0：**2,407 / 2,420 = 99.5% / 回退 13**（仍为 `_Complex` 7 +
  enum-VLA 6；0 新增回退、0 新 gate、0 新 HIR 节点/私有编码/不改 `cc/hir.c`）。
- 本轮不执行 Phase 2/3 删 legacy、不改变 13 边界、不宣称 100%。

## 五、验证记录

| 项 | 结果 |
|---|---|
| `selfhost_heap.py --tag s29c` | **17/0；峰值 15,061,905 = 29.96%**（解析 14,766,201 = 29.4%，自编译 453 s；`tmp/w24/s29c_heap.log`） |
| `tools/diffid.py`（最终源码） | **exit 0**；输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标文件同 52 异 0 / 最终链接接受 4 同 4 异 0 / ASan·UBSan 0；自编译输入 1,280,371 B sha256 `5e77c704508c9263…`（`tmp/w24/s29d_diffid_final.log`） |
| `hir_dual.py` | 1144 PASS / 0 FAIL（0 改判） |
| `hir_general_c.py` | 237 PASS / 0 FAIL（2,407/2,420 = 99.5%，回退 13） |
| `cpp_ir_dual.py` | 2100 PASS / 0 FAIL |
| `w41b_hash_slabs.py --red` | 7 PASS / 0 FAIL（6 变异） |
| `w41_streaming_memory.py --red` | 5 PASS / 0 FAIL |
| `w51b_postasm_reclaim.py` | 6 PASS / 0 FAIL |
| `cc_trvo_link.py` / `cc_relax_fixpoint.py` | 57/0、80/0 |
| `selfhost_l3.py` | PASS：stage1 自编译 + 样例逐字节恒等 + stage2≡stage1 固定点 + 电池 29/0×2（hermetic 未跑；stage2 在 75e9 步预算内完成 <100e9；`tmp/w24/s29d_l3.log`） |
| 隔离全量（`run_all_tests.py`，296 套） | **待回填**（代码/账本提交后运行） |

## 六、下一步

- W5.2/W5.3 堆启动门槛已满足（29.96% ≤ 30%），但余量极窄（距 30% 0.04 点）；W5.2 开工先立
  单批堆预算护栏（每片 `selfhost_heap` 实测，增量不得逼近 33% 线）。
- Phase 2/3 仍按用户裁决不执行；13 边界维持；RFC-M4-07 方案 A 继续暂缓至 Phase 2 裁决后。
