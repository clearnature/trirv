# W4.1b 堆治理结果（2026-12-23）

状态：**W4.1b 收口确认；字面 ≤30% 达成但实质余量不足（29.81%，0.19 点）——用户 2026-12-24 裁定 W5.2 实质启动线为 ≤28%，未达，转 W4.1c 评估/实现**。基线 HEAD `14675c2`（S26 源码
`cc/cc.c` 22,435 行 / 1,219,823 B / sha16 `da11ffff46764cdb`；S26 堆 16,305,714 /
50,266,112 = 32.44%）。本批最终源码 **22,502 行 / 1,223,085 B / sha16 `460d40a053938c44`**
（+67 行，+3,262 B；W4.1b 实测源码为 `e3f2c4e01c54d462`，Day1 仅同字节/同行改
`atom_hash_clear` 注释后复测 `--tag s29_day1_comment` 14,984,136 = 29.81%，+27 tryte 同百分比），未改 `cc/hir.h`、`cc/hir.c`、HIR 节点/私有编码、产物格式或 13 边界。
相关：[`s29-phase2-heap-eval.md`](s29-phase2-heap-eval.md)、[`w22-remaining-reorder.md`](w22-remaining-reorder.md) §16、
[`w41b_hash_slabs.py`](../../tests/w41b_hash_slabs.py)。

## 一、结论与读数

| 项 | 数值 | 说明 |
|---|---:|---|
| 基线 S26 峰值 | 16,305,714 / 50,266,112 = 32.44% | 距 33% 仅 0.56 点 |
| W4.1b 峰值（最终 `--tag s29f`） | **14,984,109 / 50,266,112 = 29.81%** | 解析 14,767,236 = 29.4%；自编译 531 s |
| 释放量 | **1,321,605 tryte / 2.63 点** | 32.4388% → 29.8096% |
| 距 33% 硬线 | 1,603,708 tryte / 3.19 点 | 33% 线 = 16,587,817 |
| 距 30% 目标线 | 95,725 tryte / **0.19 点** | 30% 线 = 15,079,833.6；达标，余量仍偏紧但非贴线 |
| 自举堆 PASS | 17 / 0 | `tmp/w24/s29f_heap.log`；`selfhost_heap.py --tag s29f` |

**W5.2 启动条件（2026-12-24 更新）**：字面 ≤30% 已达成（29.81%），但 0.19 点余量不够 W5.2
首片；用户裁定实质条件 = **堆 ≤28%**（留 ≥2 点余量）。当前未达，需先按 W4.1c 评估继续腾堆。

**过程读数（诚实留痕）**：W4.1b 初版（commit `4774957`，`--tag s29c`）峰值 15,061,905 =
29.96%；随后为修 unsafe 面锁做等价 `sizeof(*p)` 改写，`--tag s29e` 峰值漂到 15,114,357 =
30.08%（G-ALLOC-CLIFF 形状效应）；再加入“函数/TVO/relabel 完成后、拼接前归还 atom 哈希槽块”
（汇编期首次 `atom_intern` 按当前 NATOM 自动重建），最终 `--tag s29f` 降到 **14,984,109 =
29.81%**。

## 二、落地改动（保 13 边界、无新 HIR 节点）

1. **atom 哈希槽/名字表固定块视图**（块长 3^6 = 729）：
   - `CG.ATOM_H` 改 `int **` 块表（`atom_h_get`/`atom_h_put` 按 `k/729`、`k%729` 索引，
     `atom_rehash`/`atom_hash_clear` 逐块 calloc/free）；`CG.ATOM_NAME` 改 `char ***` 块表
     （`atom_name_cell` 索引，`atom_name_grow` 按 729 槽惰性扩块）。
   - `atom_intern` 哈希增长由 2×/0.7 负载改为 **1.5×/0.8 负载**：自举 atom 表从 52,488 槽
     降到 33,211 槽（约省 17.3 万 tryte；哈希只影响查找、不改变 atom id/输出）；若哈希被
     提前清空后首次调用（如汇编期 `add_label`），按 `CG.NATOM*4/3+1` 重建（NATOM=0 时仍 6561）。
2. **标签序表 `LBL_SEQ_FN/ATOM` 固定块视图**：原 GROW 数组改 729/块惰性扩块
   （`lblseq_grow`）；`newlbl` 在已 intern 时直接返回 `atom_name(id)`，去掉重复 `strdup`
   的标签名串（约 2.3 万个标签名不再双份驻留）。
3. **RECF 视图惰性 slab + 拼接边拷边释放**：
   - `rec_view_new` 只分配指针表；新增 `rec_view_slab` 在写入时按 `REC_SLAB=729` 惰性分配
     slab（`rec_finalize` 同步走该入口）。
   - `rec_concat_blocks` 逐块拷贝时用 `rec_view_slab` 按需分配、每拷完一个旧块立即
     `free(CG.BLOCKS[b].recs)` 并置 NULL，消除“全部新 slab 先分配、旧块后释放”的拼接
     双重驻留（峰相位实测正是 concat）。
4. **拼接峰前归还 atom 哈希槽块**：`main` 在 TVO 体 `rec_block_end()` 后、`rec_concat_blocks()`
   前调用 `atom_hash_clear()`；此时所有函数/导入体记录与 `relabel_fns_order` 已完成。**时序核对**：
   拼接期（`rec_concat_blocks`/`hir_pass_gate`/`rec_finalize`）无 `atom_intern`/`atom_lookup` 调用
   （`rec_text` 只走 `atom_name`，不读哈希）；默认路径首次查找在汇编期 `add_label` 的
   `atom_intern`，按 `CG.NATOM?CG.NATOM*4/3+1:6561` 重建（concat 释放的旧记录块空洞内完成）。
   可选 `TRV_PEEP=1` 时 `peephole` 在拼接之后做记录→文本→记录重建，首次 `rec_from_line →
   atom_intern` 也在同一 NATOM 重建路径上（安全，但不属默认汇编期时序）。同批把 5 处
   `sizeof(int*/char*/char**)` 改为等价 `sizeof(*p)` / `sizeof(**p)` 写法，修正新增代码导致的
   BASE-A2 `raw_ptr_cast` 计数上升（见 §三末）。
5. **结构锁**：`tests/w41b_hash_slabs.py`（新增，常态 + `--red` 9 变异，共 10/0）锁 atom/标签序
   块视图、helper、清理点与 `newlbl` 复用；`tests/selfhost_std_lock.py` L14 扩展为
   `rec_view_new` 壳 + `rec_view_slab` 惰性分配 + `rec_concat_blocks` 边拷边释放（含红自证）；
   `tests/run_all_tests.py` 登记新套件（全量清单 295→296）。Day1 起 `w41b_hash_slabs` 追加 3 条
   atom 时序断言/红变异（atom 清空后按 NATOM 重建、`atom_hash_clear` 紧邻 `rec_concat_blocks`、
   拼接体内无任何 `atom_intern`/`atom_lookup`/`atom_h_get`；`--red` 变 10/0），并在 `cc/cc.c`
   调用点以同字节同行注释写明「拼接期无 atom 查找；TRV_PEEP 重建在拼接后；默认汇编期
   add_label 首次 atom_intern 按 NATOM 重建」。

## 三、相位依据、首轮全量失败与否定变体（G-ALLOC-CLIFF）

- **改动前相位（`tmp/w24/s29_w41b_phase.log`，仅 atom/标签序块视图、尚未 streaming/atom
  增长时）**：parse/lower brk 31,715,776（占用 14,938,560），**concat** 32,432,887
  （占用 15,655,671，+716,111），postasm/release 持平 → 峰值在 concat，不在 assembly 期
  标签哈希/快照释放；因此最终把 atom 哈希释放放在 concat 前（§二-4）。
- **否定变体（已撤回）**：在 `rec_concat_blocks` 开头提前释放当前已空的 `CG.REC_SLABS`
  （14 块，约 9.2 万 tryte），`--tag s29d` 实测峰值反升到 **15,118,155 = 30.08%**
  （碎片形状改变使后续分配更多次顶高，净劣于 29.96%）；按实测撤回。更早释放不等于更低峰值。
- **首轮隔离全量（@4774957）1 FAIL 与根修**：`BASE-A2 unsafe 面锁` 实测 `raw_ptr_cast`
  143/140（合计 356/353）——W4.1b 新增 5 处 `sizeof(int*/char*/char**)` 文本命中该模式（并非真强转）。
  改成等价 `sizeof(*CG.ATOM_H)` / `sizeof(*CG.ATOM_NAME)` / `sizeof(**CG.ATOM_NAME)` /
  `sizeof(*CG.LBL_SEQ_FN)` / `sizeof(*CG.LBL_SEQ_ATOM)` 后，`unsafe_block_lock.py --red`
  **33/0**（`raw_ptr_cast` 138/140、合计 351/353）；该等价清理不改变产物（`diffid` 52/52 +
  4/4 + ASan 0）。随后因形状漂移加 §二-4 的峰前 atom 哈希释放，最终才复测 heap 29.81%。

## 四、覆盖率分母与边界（诚实登记）

- W4.1b 新增 8 个实现 helper（`atom_h_get`、`atom_h_put`、`atom_name_cell`、
  `atom_hash_clear`、`atom_table_free`、`atom_name_grow`、`lblseq_grow`、`rec_view_slab`），
  全表函数分母 **2,412 → 2,420（+8 helper，不是语料扩充/新目标）**。
- **旧分母并记**：`2,399 / 2,412 = 99.5%` → `2,407 / 2,420 = 99.5%`——**分子分母同增，覆盖率
  99.5% 不变，不是“覆盖降了”**；回退 13（`_Complex` 7 + enum-VLA 6）不变。
- `tests/hir_general_c.py` 237/0：**2,407 / 2,420 = 99.5% / 回退 13**（0 新增回退、0 新 gate、
  0 新 HIR 节点/私有编码/不改 `cc/hir.c`）。
- **atom 哈希 1.5×/0.8 边界核算**：阈值 `(N+1)*10 > cap*8` 触发时扩为 `cap*3/2`；扩容后新负载
  `< 0.8/1.5 = 0.533`，不会立刻再次触发（无边界抖动）。自举序列 6561→9841→14761→22141→33211，
  NATOM=26,372 时负载 79.4%，距阈值 196 个 atom；若按 1.5× 继续则下一级 49,816（仍远小于旧
  2× 路径的自举峰值表 52,488）。
- 本轮不执行 Phase 2/3 删 legacy、不改变 13 边界、不宣称 100%。

## 五、验证记录

| 项 | 结果 |
|---|---|
| `selfhost_heap.py --tag s29f` | **17/0；峰值 14,984,109 = 29.81%**（解析 14,767,236 = 29.4%，自编译 531 s；`tmp/w24/s29f_heap.log`）；Day1 注释后 `--tag s29_day1_comment` 17/0 峰值 **14,984,136 = 29.81%**（+27 tryte；`tmp/w24/s29_day1_comment_heap.log`） |
| `tools/diffid.py`（最终源码） | **exit 0**；输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标文件同 52 异 0 / 最终链接接受 4 同 4 异 0 / ASan·UBSan 0；自编译输入 1,280,467 B sha256 `2b9798265eb5ce64…`（`tmp/w24/s29f_diffid.log`；Day1 注释后复跑 `tmp/w24/s29_day1_diffid.log` 仍全绿） |
| `hir_dual.py` | 1144 PASS / 0 FAIL（0 改判） |
| `hir_general_c.py` | 237 PASS / 0 FAIL（2,407/2,420 = 99.5%，回退 13） |
| `cpp_ir_dual.py` | 2100 PASS / 0 FAIL |
| `unsafe_block_lock.py --red` | 33 PASS / 0 FAIL（raw_ptr_cast 138/140、合计 351/353） |
| `w41b_hash_slabs.py --red` | 10 PASS / 0 FAIL（新增 3 条 atom 时序/重建断言变异；含拼接期无 atom 查找） |
| `w41_streaming_memory.py --red` | 5 PASS / 0 FAIL |
| `w51b_postasm_reclaim.py` | 6 PASS / 0 FAIL |
| `cc_trvo_link.py` / `cc_relax_fixpoint.py` | 57/0、80/0 |
| `selfhost_l3.py` | PASS：stage1 自编译 + 样例逐字节恒等 + stage2≡stage1 固定点 + 电池 29/0×2（hermetic 未跑；stage2 在 75e9 步预算内完成 <100e9；`tmp/w24/s29f_l3.log`）；Day1 注释后复跑 PASS（`tmp/w24/s29_day1_l3.log`） |
| 隔离全量（`run_all_tests.py`，296 套） | **PASS**：`tmp/routeb/step10/s29b @ ffc3be3`（`--jobs 4`）**296/296 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，1085.6 s**（`tmp/w24/s29_full_final.log`）；首跑 @4774957 唯一 1 FAIL（BASE-A2）已根修并复跑全绿；worktree 内 L3 599.21 s / 自举堆 577.91 s（峰值 14,984,082 = 29.81%，与直接 `--tag s29f` 差 27 tryte 同百分比）/ W4.1 570.15 s |

## 六、下一步（2026-12-24 更新）

- W4.1b 收口成立，但 W5.2 实质门槛 **≤28%** 未达；按 Day1 双路径只读评估
  （[`s29-day1-phase23-eval.md`](s29-day1-phase23-eval.md)、[`s29-day1-w41c-eval.md`](s29-day1-w41c-eval.md)）：
  Phase2/3 仅 −0.96 点且被 13 边界/oracle 阻断，不执行；**首选 W4.1c 分步实现**
  （OFF_CHK32+标签哈希0.75 已测 −0.36 点；待做 atom 名块池/3-tryte 索引/token 段等，
  组合估 1.76–1.96 点，逐片 `selfhost_heap` 实测后再定 W5.2）。
- Phase 2/3 仍不执行；13 边界维持；RFC-M4-07 方案 A 继续暂缓。
