# SPLIT-CC SPLIT-3 设计：`hir` 装载器与 `opt` 空 pass / peephole 边界（2026-12-26）

状态：**已实现并收口（2026-12-26）：全量 308/0（531.3s）、C2 26/0、diffid rc0、L3 固定点 PASS；不改 HIR 格式、校验语义、节点集/私有编码/ABI**。
基线：`HEAD == origin/cpp-frontend == 515eb33`（SPLIT-2c 最终收口已推送）；`cc/cc.c`
**9,295 行**，sha256_16 `edcf997a23b914e3`；`cc/cg/` 已含 2c 全部代码生成模块。

## 一、依据与边界

架构蓝图 §2/§5 与 [`w53-t14-trirv-cxx-splitcc.md`](w53-t14-trirv-cxx-splitcc.md) §二要求
`lex/pp → fe_c/fe_cpp → hir → opt → be_trirv → driver` 六模块。SPLIT-3 只做 `hir` 装载器
与 `opt` 插入点的物理边界：

- `cc/hir/hir_loader.c`：`--hir` 模块文本装载/校验/符号表登记（`hirl_*` 34 函数）。
- `cc/hir/hir_loader.h`：装载器共享记录类型 `HirlStr` / `HirlStructEnt` / `HirlRec`
  （无 AST `Node*` 字段）。
- `cc/opt/opt_pass.c`：G-M3-1 优化 Pass 插入点（空链 `hir_pass_chain`）与前后独立校验
  `hir_pass_gate`（2 函数）。
- `cc/opt/peephole.c`：基本块内 ADDI 复制链传播 `parse_mov` / `peephole`（2 函数）。

**不动**：`cc/hir.h`、`cc/hir.c`（HIR 类型/校验/节点集/私有编码/ABI）；`gen_func_hir` 及其
辅助（`cc.c` 中 6643–7063 原段）留在 `cc/cc.c`，不在本片移动；`HIR` 文本格式与
`hir_verify` 判据零改动；`--hir` 入口与退出码零改动；不新增函数、不改默认输出。

## 二、当前物理位置（基线 `515eb33`）

| 当前行号 | 内容 | 处理 |
|---|---|---|
| 5629–5647 | `HirlStr` / `HirlStructEnt` / `struct HirlRec`（18 行） | 移至 `cc/hir/hir_loader.h`，原位 include |
| 5743–6641 | `hirl_flag_strip` … `hirl_strings_layout`（899 行 / 34 函数，0 AST `Node*` / 0 `expr_type_adt`） | 逐字移至 `cc/hir/hir_loader.c`，原位 include |
| 6643–7063 | `gen_func_hir` 辅助与 `gen_func_hir`（421 行） | 留 `cc/cc.c`（SPLIT-3 不动） |
| `cc/cg/be_cg_record_emit.c:1144–1166` | G-M3-1 注释 + `hir_pass_chain` / `hir_pass_gate`（23 行 / 2 函数） | 逐字移至 `cc/opt/opt_pass.c`，原位 include |
| `cc/cc.c:7711–7783` | peephole 注释 + `parse_mov` / `peephole`（70 行 / 2 函数） | 逐字移至 `cc/opt/peephole.c`，原位 include |

保留在 `cc/cc.c` 的 HIR 前置块（5605–5742：`HIR_INPUT_MODE`/`HIR_STR_BASE`/`HIR_TOTAL_NODES`、
`HIR_RECS`/`HIR_STRS`/`HIR_STRUCTS` 全局与 `symfn_*` 访问器）因 `symfn_ast`/`symfn_add_ast`
仍持有 `Node*`，不进入 `cc/hir/`；`hir_loader.c` 在 standalone 分支以 `extern` 声明使用。

## 三、原位等价与 standalone lint

- 每个新文件都以 `#define TRV_*_UNITY 1` / `#include ...` / `#undef` 在原位置单次 include；
  新文件内所有 standalone include/`extern`/诊断 pragma 均在 `#ifndef TRV_*_UNITY` 内，
  unity 预处理 token 流与迁前 **逐字节相同**（`clang -std=c23 -E -P` diff=0 实测）。
- `hir_loader.h` 在 `#ifndef TRV_HIR_LOADER_UNITY` 下才 `#include "hir.h"`；unity 中
  `hir.h` 已由 `cc.c` 顶部 `hir.c` 引入，不改变匿名 typedef/解析顺序。
- `cc/hir/` 源码不含 `Node*` / `expr_type_adt`（`hir_ast_boundary_lock` / `hir_backend_purity_lock`
  正/红通过）；`hirl_endfunc`/`gen_func_hir`/`HirlRec` 去 AST 锁保持。
- standalone（`selfhost_std_lock` A 列）：`hir_loader.c` 条件包含 `type.c` + `hir.c` 与
  `ctx.h`，`opt_pass.c`/`peephole.c` 用最小 `extern` 声明（`RecDiag` 局部定义仅用于 lint）；
  clang/gcc `-std=c23 -pedantic-errors -Wall -Wextra -Werror` 均通过；`opt` 目录纳入
  `selfhost_std_lock` 的 `SUBSYSTEM_DIRS`。
- 不新增函数/全局：新文件只承载原函数与类型；不引入新静态状态，保持 `cc.c` 的
  `.trvo` 函数/符号顺序与 golden out `a77de651…` 不变。

## 四、验收门（本片）

- 等价：`clang -E -P` unity 源码逐字节相同；`hir_general_c` 217/0（仅 `S:cc/cc.c` src
  `edcf997a…→73c586d7…`，out `a77de651…` 不变）；`hir_dual 765/0`、`cpp_ir_dual 1061/0`。
- 自举/锁：`selfhost_std_lock` 全绿（含新模块独立编译与账本 freshness）；`unsafe_block_lock`
  31/0 + `--red` 46/0，362 行清单 diff=0、总数仍 408；`hir_ast_boundary_lock` /
  `hir_backend_purity_lock` / `hir_pass_gate_lock` / `safety_rails` 正红均通过。
- 结构锁：`cc_itab_lock`、`cc_relax_fixpoint`、`cc_trampo`、`w41d_phase_arena`、
  `w41_streaming_memory`、`w41b_hash_slabs`、`w41c_offchk_lh`、`w41c_atom_names`、
  `w51b_postasm_reclaim`、`field_audit`、`test_script_paths` 等按模块清单同步。
- 自举/堆：`diffid` rc0、`selfhost_heap` 实测（<33%）、`selfhost_l3` 固定点；`DIAG_ASM`
  rounds=6 不变；改 `cc/cc.c` 按 RFC 口径补 C2（`TRV_PA_SELF_COMPILE=1`）与里程碑全量。
- 不改 `cc/hir.h`/`cc/hir.c`/HIR 私有编码/ABI；不夹带 P0；不引入新节点/新 pass 行为。

## 五、实施与门禁实测（2026-12-26）

- **等价**：`clang -std=c23 -E -P` unity 源码迁前/迁后 diff=0；`hir_general_c` **217/0**
  （仅 `S:cc/cc.c` src `edcf997a…→73c586d7566c1c05`，out `a77de651…` 逐字节不变）；
  `hir_dual` 765/0、`cpp_ir_dual` 1061/0。
- **自举/差分/堆**：`selfhost_std_lock` **252/0**（含 `hir_loader.c`/`opt_pass.c`/`peephole.c`
  独立编译、D 范围发现、L 账本 freshness）；`unsafe_block_lock` 31/0 + `--red` 46/0
  （35/198/175=408，362 行清单 diff=0）；`diffid` rc=0（输入 42 / 接受 41 / 目标 41 同 0 异；
  链接 4/4/0；ASan/UBSan 0；自编译 1,284,919 B / `064dc0ce…`）；`selfhost_l3` 固定点 PASS
  （master key `b9b42037157d94ac1441ed05`，steps 60,377,815,440，walls 468.29s；
  stage1/stage2 29/0 + oracle 23/0）；`selfhost_heap` 17/0：峰值 **14,338,566 = 28.5253%**
  （parsed=lowered=31,080,754；compiled=final=peak=31,115,782；降低后增长 35,028 tryte，
  较 2c-4 −49,806）；`heap_phase_probe`：parse brk 31,081,447、ext 135,648→142,668（+7,020）、
  postasm maxhole 80,586、大请求 11 站点/90 事件/brk grew 40/11,134,305、行号对账全过。
- **结构/锚点锁**：`hir_ast_boundary_lock` 3/0 + `--red` 6/0；`hir_backend_purity_lock` PASS +
  `--red`；`hir_pass_gate_lock` 7/0 + `--red` 8/0；`safety_rails` 4/0 + `--red` 7/0；
  `cc_hir_verify` 34/0、`cc_hir_spec` 14/0、`cc_hir_l3` 23/0、`emitf` 5/0、`slot_walk` PASS、
  `hir_type_annot` 4/0、`cc_itab` 84/0、`cc_relax` 80/0、`cc_trampo` 15/0、`w41b` 1/0、
  `w41c_off` 1/0、`w41c_atom` 1/0、`w51b` 6/0、`w41d` 23/0 + `--red` 7/0、
  `w41_streaming` 18/0、`hir_survey_tool` 20/0、`test_script_paths` 18/0、
  `cc_float_parse` 29/0、`cc_float_threeway` 17/0、`hir_selftest` 4/0、
  `selfhost_compile` 37 行/0 RED、`tcc_case_biglit` 11/11、`cc_const_eval` 120/0、
  `lex_escape` 336/0、`cc_include_dotdot` 13/0、`hir_incdec_member` 17/0；
  clang-format 通过。
- **全量门禁**：`TRV_GATE_FULL=1 sh tools/ci_local.sh` → **308/0，531.3s**
  （PASS 308 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；日志 `tmp/full_gate_split3.log`）。
- **C2**：`TRV_PA_SELF_COMPILE=1 python3 tests/w41d_phase_arena.py` → **26 PASS / 0 FAIL**
  （毒化关 59,956,451,121 步、毒化开 60,375,660,266 步、开销比 1.006991894、
  两次自编译 `.trv` 逐字节相同；日志 `tmp/split3_c2.log`）。
- **边界**：未改 `cc/hir.h`、`cc/hir.c`、HIR 文本格式/校验语义/节点集/私有编码/ABI；
  未夹带 P0；`cc/cc.c` 8,316 行 `73c586d7566c1c05`，`be_cg_record_emit.c` 2,244 行。
