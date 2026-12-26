# SPLIT-CC SPLIT-5 设计：剩余 `cc/cc.c` 收口（hir_gen / tvo-defer / float / driver）

状态：**已实现并收口（2026-12-26）**：SPLIT-5 四个子片全部落地，`cc/cc.c` 2,791→**235 行**
（`e8379b12cd3f0030`）；golden out `a77de651…` / 自编译 `064dc0ce…` 不变；`diffid` rc=0、
L3 固定点 PASS、`selfhost_heap` 14,338,953=28.5261%、`std_lock` 266/0、`unsafe` 408/408、
全量 308/0（992.1s，含新 master 缓存构建）、C2 26/0（最终读数见 §六）。本片是 SPLIT-CC 的收口片：把 `cc/cc.c` 中剩余
四段（HIR 生成、TVO/defer、浮点/declit 薄封装、runtime+driver）按物理连续区间迁出，使
`cc/cc.c` 成为薄 unity 入口；不改任何语义、产物与 HIR 契约。

基线：`HEAD == origin/cpp-frontend == 45521fb`（Stage B 已推）；`cc/cc.c` **2,791 行**，
sha256_16 `115fb89b85edfb06`（SPLIT-4 后未变）。本设计中的行号均指该基线。

## 一、依据与边界

架构蓝图 §2/§5 与 [`w53-t14-trirv-cxx-splitcc.md`](w53-t14-trirv-cxx-splitcc.md) §二要求
`lex/pp → fe_c/fe_cpp → hir → opt → be_trirv → driver` 六模块。到 SPLIT-4 已完成：
`cc/lex/lex_pp.c`、`cc/fe_c/fe_c.c`、`cc/hir/hir_loader.{c,h}`、`cc/opt/{opt_pass,peephole}.c`、
`cc/cg/{trirv_isa.h,be_asm,be_obj,be_obj_write,be_shared,be_cg_types,be_link_types,be_cg_state,be_cg_record_emit,be_cg_eval,be_cg_hir}`；
`fe_cpp` 在 `cpp/c/`（单轨 Typed-HIR，`cc/` 内无 C++ 前端代码，本片不搬 C++、不引入 C 文本路径）。

SPLIT-5 只做四件事（四个可独立验收子片）：

| 子片 | 目标文件 | 基线行 | 函数 | 行数 | 说明 |
|---|---|---|---:|---:|---|
| 5-1 `hir_gen` | `cc/hir/hir_gen.c` | 206–624 | 12 | 419 | `hirl_*` HIR 树分析 + `gen_func_hir` |
| 5-2 `tvo_defer` | `cc/cg/be_tvo.c` | 630–1274 | 21 | 645 | `tvo_*` 导入/导出/重定位 + `defer_*` + `lower_function_now` + `relabel_fns_order` |
| 5-3 `float` | `cc/cg/be_float.c` | 1282–2044 | 45 | 763 | TF45/TriBn、`#include` declit 薄封装、`emit_f*`、`s_fval/s_ival`、selftests |
| 5-4 `driver` | `cc/driver/be_runtime.c` + `cc/driver/cc_driver.c` + `cc/main.c` | 2049–2289 / 2291–2789 / 新 | 10 + 1 | 241 + 499 + <100 | 字符串/全局布局、AST 栈、`cx_init`、`main`；`cc/main.c` 薄入口 |

**不动**：`cc/hir.h`、`cc/hir.c`（HIR 类型/校验/节点集/私有编码/ABI）；HIR 文本格式与
`hir_verify` 判据；C 前端语义/错误文本/产物字节；`cpp/c` 任何可执行路径；`cc/declit.c` 本体
（仍为 host/guest 共享内核，仅 include 位置随 `be_float.c` 变为 `../declit.c`）；
不新增函数/全局/节点/pass；不夹带 P0 (+5 unbounded) 修复；不执行 `git push --force`。

**每片零新增对账**：`unsafe_block_lock` v2 的 `(category, normalized_line, count)` 362 行清单
diff=0、合计仍 35/198/175=408（仅文件归属变化）；`golden out a77de651…` 与自编译
`064dc0ce…` 不变；`diffid` rc=0；L3 固定点 PASS；heap 漂移有解释（<33%）；`DIAG_ASM` rounds=6
不变；C2 毒化比 ≤1.25×。任何 unexplained drift 即停手。

## 二、基线物理图与保留锚点

`cc/cc.c` 中以下 include 是**位置锚点**，不移动、不改名、不合并头文件（`__anonN` 解析序）：

| 基线行 | 内容 | 处理 |
|---|---|---|
| 1–205 | 头、`arena/type/hir/ctx`、`trirv_isa.h`、`lex/lex_pp.c`、`be_shared.h`、`SYM`、`symfn_*` 原型、`fe_c.c`、`be_cg_types.h`、`be_cg_state.c`、`be_cg_record_emit.c`、`be_cg_eval.c`、`be_cg_hir.c`、HIR 前置块、`hir_loader.h`、HIR 状态/访问器、`hir_loader.c` | 留 `cc/cc.c` |
| 206–624 | `hirl_has_any_call` … `gen_func_hir`（12 函数） | 逐字迁 `cc/hir/hir_gen.c`，原位 include |
| 626–628 | `#include "cg/be_asm.c"` | **原位保留**（`be_shared.h`/`be_cg_types.h`/`be_link_types.h` 位置锚定约束） |
| 630–1274 | `tvo_str_rename` … `relabel_fns_order`（21 函数，含 `TvoPRec`） | 逐字迁 `cc/cg/be_tvo.c`，原位 include |
| 1275–1281 | `#include "opt/peephole.c"`、`#include "cg/be_obj.c"` | **原位保留** |
| 1282–2044 | `trv_pow2u` … `fval_selftest`（45 函数，含 `#include "declit.c"`） | 逐字迁 `cc/cg/be_float.c`，原位 include；include 路径改 `../declit.c` |
| 2046–2048 | `#include "cg/be_obj_write.c"` | **原位保留** |
| 2049–2289 | `strings_walk` … `cx_init`（10 函数） | 逐字迁 `cc/driver/be_runtime.c`，原位 include |
| 2291–2789 | `main`（1 函数，499 行） | 逐字迁 `cc/driver/cc_driver.c`，原位 include；`main` 名字与位置不变 |

迁出后 `cc/cc.c` 预计约 **240 行**（头/状态/原型 + 固定 include + 8 个模块 include 包裹），
仍为自举单 TU 入口；`cc/main.c` 为新增的 <100 行薄入口壳（`#include "cc.c"`），不改变现有
`cc/cc.c` 构建/自举/golden 入口（`S:cc/cc.c` 的 `src` 指纹随源更新，`out` 冻结不变）。

## 三、子片设计

### 5-1 `cc/hir/hir_gen.c`

- 源区间：`cc/cc.c:206–624`（注释 + 12 函数：`hirl_has_any_call`、`hirl_has_call`、
  `hirl_max_args`、`hirl_argblk_walk`、`hirl_sret_walk`、`hirl_remap_slots`、
  `hirl_collect_consts`、`hirl_mark_frames`、`hirl_ends_return`、`hirl_slot_type_spilled`、
  `hirl_is_rec`、`gen_func_hir`）。
- 导出/接缝：`gen_func_hir`（由 `lower_function_now` 调用）、`hirl_is_rec`（`be_cg_hir.c`
  已有前向声明，定义随本文件迁出）；其余 `hirl_*` 仅本片内部使用。`gen_func_hir` 保持
  0 个 AST `Node*`（`hir_ast_boundary_lock` 不回归）。
- 原位 include：在 `#include "hir/hir_loader.c"` 之后
  `#define TRV_HIR_GEN_UNITY 1` / `#include "hir/hir_gen.c"` / `#undef`。
- standalone lint：`#ifndef TRV_HIR_GEN_UNITY` 条件包含
  `../cg/be_shared.h`、`../cg/be_cg_types.h`、`../cg/trirv_isa.h`、`hir_loader.h`
  及 `../cg/be_cg_hir.c`（取得 `hr_*`/类型/后端原型面），并补 `is_syscall_name` 等最小
  `extern`（按实测收敛，不全局放宽 `-Wno-...`）。
- 测试同步：`tests/_ccsrc.py` 的 `MODS` 增加 `hir/hir_gen.c`；`selfhost_std_lock` 自动发现
  `cc/hir/` 新文件；`unsafe_block_lock` `SCAN_CC` 增补，计数与 362 行清单 diff=0；
  `docs/arch/unsafe-surface.md` 扫描面清单更新；golden `S:cc/cc.c` 仅 `src` 指纹更新。

### 5-2 `cc/cg/be_tvo.c`

- 源区间：`cc/cc.c:630–1274`（注释 + `TvoPRec` + 21 函数：`tvo_str_rename`、`tvo_export_line`、
  `tvo_relabel`、`tvo_ulabel_gen`、`tvo_ulabel_is_branch`、`tvo_ulabel_rename`、`tvo_getline`、
  `tvo_static_add`、`tvo_static_idx`、`tvo_static_rename`、`tvo_glob_parse`、`tvo_func_flags`、
  `tvo_param_parse`、`tvo_import`、`defer_name_known`、`defer_collect_locals`、
  `defer_walk_unknown`、`defer_scan`、`scan_undef_node`、`lower_function_now`、`relabel_fns_order`）。
- 导出/接缝：`tvo_import`/`tvo_export_line`（driver/汇编路径）、`lower_function_now`、
  `defer_scan`（`fe_c.c` 已有前置声明）、`relabel_fns_order`（`be_cg_record_emit.c` 的
  `HIRV_DG_RELBL` 与阶段校验调用）；`tvo_*`/`defer_*`/`scan_undef_node`/`TvoPRec` 内部。
- 原位 include：在 `cg/be_asm.c` 之后
  `#define TRV_BE_TVO_UNITY 1` / `#include "cg/be_tvo.c"` / `#undef`。
- standalone lint：`#ifndef TRV_BE_TVO_UNITY` 包含 `../cg/be_shared.h`、`../cg/be_cg_types.h`、
  `../cg/trirv_isa.h`、`../ctx.h`、`../cg/be_standalone.h`（所需 `TRV_BE_VIEW_PROTOS_*` 组）、
  `../hir/hir_loader.h`；为 `HIR_S1_ORD`/`HIRV_DG_RELBL`/`hir_verify_stage` 提供最小局部
  stub（仅 lint 分支），并 extern `HIR_INPUT_MODE`/`symfn_*`/`gen_func_hir` 原型。
- 测试/文档同步：`_ccsrc.MODS` 增加 `cg/be_tvo.c`；`unsafe_block_lock` 的 UB-03 锚点从
  `cc/cc.c` 改到 `cc/cg/be_tvo.c`（`tvo_param_parse`），`docs/arch/unsafe-surface.md` 同步；
  `selfhost_std_lock` L 段 `_cc_mods` 增加该文件以保持类型字符串棘轮计数不变；golden 仅
  `S:cc/cc.c` src 指纹更新。

### 5-3 `cc/cg/be_float.c`

- 源区间：`cc/cc.c:1282–2044`（注释 + 45 函数：`trv_pow2u` … `fval_selftest`，含
  `#include "declit.c"` 及 `trv_dec_to_tf45`/`fparse_diag`/`tfparse_selftest`/
  `fcode_selftest`/`fmem_selftest`/`emit_f*`/`s_fval`/`s_ival`/`emit_ftruth` 等）。
- 导出/接缝：`emit_farith_v`/`emit_flw_v`/`emit_fsw_v`/`emit_fcmp_v`/`emit_fcvt_v`/
  `emit_fcvt_raw`/`emit_fneg_raw`/`emit_fincdec`/`emit_ftruth`/`facq`/`frel`/`fin_fp`/`s_fval`/
  `s_ival`（`be_cg_eval.c`/`be_cg_hir.c`/`fe_c.c` 调用）；`trv_dec_to_tf45`（词法/解析调用）；
  selftest 函数保留原名供环境变量探针调用。`declit.c` 本体不改。
- 原位 include：在 `cg/be_obj.c` 之后
  `#define TRV_BE_FLOAT_UNITY 1` / `#include "cg/be_float.c"` / `#undef`；文件内
  `#include "../declit.c"` 解析到 `cc/declit.c`（unity token 流等价；standalone 亦同）。
- standalone lint：`#ifndef TRV_BE_FLOAT_UNITY` 包含 `../cg/be_shared.h`、`../cg/be_cg_types.h`、
  `../cg/trirv_isa.h`、`../cg/be_standalone.h` 的 EVAL/HIR 原型组、`../type.c`、`../hir.c`，
  并包含 `../declit.c`（或依赖文件内 `../declit.c`），补 `TRV_FLT_MARK`/`TRV_FVAL_*` 等宏
  （按实测最小集合）。
- 测试同步：`_ccsrc.MODS` 增加 `cg/be_float.c`；`cc_fparse_edge.py` 的 `INC_CC` 预期改为
  `../declit.c`（`same` 路径按 `cc/cg` 归属解析），`cc/float` 系列仍经 unity 视图命中；
  `unsafe_block_lock` SCAN_CC 增补，计数 408 与 362 行清单 diff=0；golden 仅 `S:cc/cc.c`
  src 更新；`cc_float_guard`/`cc_fparse_edge`/`cc_ftruth`/`cc_fcmp_emit` 等按模块清单同步。

### 5-4 `cc/driver/be_runtime.c` + `cc/driver/cc_driver.c` + `cc/main.c`

- `cc/driver/be_runtime.c`：`cc/cc.c:2049–2289`（10 函数：`strings_walk`、`strings_collect`、
  `strings_layout`、`put_u32`、`ast_push`、`ast_depth_ok`、`ast_release`、`ast_release_flush`、
  `ast_deep_check`、`cx_init`）。
- `cc/driver/cc_driver.c`：`cc/cc.c:2291–2789`（`main`，1 函数，499 行）；保持函数名、参数、
  顺序与退出码路径不变，不拆 `main`（避免 `main` 行数/顺序变化改变产物或 golden）。
- `cc/main.c`：新增 <100 行薄入口壳（仅 `#include "cc.c"` + 说明注释）；作为蓝图要求的
  driver 入口薄壳，不替换现有 `cc/cc.c` 自举/golden 入口；可选验证 `cc/main.c` 与 `cc/cc.c`
  编译产物逐字节相同。
- 原位 include：`cg/be_obj_write.c` 之后依次
  `#define TRV_BE_DRIVER_UNITY 1` / `#include "driver/be_runtime.c"` / `#undef`、
  `#define TRV_CC_DRIVER_UNITY 1` / `#include "driver/cc_driver.c"` / `#undef`。
- standalone lint：`be_runtime.c` 包含 `../cg/be_shared.h`、`../cg/be_cg_types.h`、
  `../cg/be_standalone.h`（STATE/EVAL 组）、`../lex/lex_pp.c`（或最小 extern）与 `../type.c`；
  `cc_driver.c` 包含所需头/原型面（可条件包含 `../cg/be_cg_hir.c` 等已有模块或最小 extern，
  不改变 unity 分支）。`cc/main.c` 纳入 `CORE_SOURCES` 后独立编译只验证薄壳。
- 测试/文档同步：`_ccsrc.MODS` 增加 `cg/be_float.c` 之后的两个 driver 文件（按实际顺序）；
  `selfhost_std_lock` `SUBSYSTEM_DIRS` 增 `"driver"`、`CORE_SOURCES` 增 `"main.c"`，L 段
  `_cc_mods` 增 driver 文件；`unsafe_block_lock` SCAN_CC 增补；`tools/coverage_gate.py`、
  `tools/field_audit.py`、`safety_rails`、`cc_float_guard`、`cc_ownership_lock`、
  `w41*`/`w51b` 等模块清单同步；`docs/arch/unsafe-surface.md` 扫描面/计数更新。

## 四、验收门

每片（独立 commit，零新增对账）：
1. `clang -std=c23 -E -P` unity 源文本迁前/迁后 **diff=0**；`hir_general_c` **217/0**
   （仅 `S:cc/cc.c` src 指纹更新，out `a77de651…` 不变）；`hir_dual 765/0`、`cpp_ir_dual 1061/0`。
2. `selfhost_std_lock` 全绿（含新模块独立编译、D 发现、L 账本 freshness）；`unsafe_block_lock`
   31/0 + `--red` 46/0（408/408，362 行清单 diff=0）；`safety_rails` 正红；
   `hir_ast_boundary_lock` / `hir_backend_purity_lock` / `hir_pass_gate_lock` 通过。
3. `diffid` rc=0；`selfhost_l3` 固定点 PASS；`selfhost_heap` <33% 且漂移有解释；
   `heap_phase_probe` 行号对账通过；`DIAG_ASM` rounds=6。
4. 相关定向套件：`cc_fparse_edge`、`cc_ftruth`、`cc_fcmp_emit`、`cc_f2bool`、`cc_float_guard`、
   `cc_float_parse`、`cc_float_threeway`、`cc_tf45_enc`、`cc_trampo`、`cc_relax_fixpoint`、
   `cc_gcl`、`cc_hir_verify_lock`、`w41d_phase_arena` 等按模块清单同步并通过。
5. 边界：不改 `cc/hir.h`/`cc/hir.c`/HIR 私有编码/ABI；不夹带 P0；不 force push。

最终收口（5-4 后）：
- `TRV_GATE_FULL=1 sh tools/ci_local.sh` → **308/0**；
- `TRV_PA_SELF_COMPILE=1 python3 tests/w41d_phase_arena.py` → C2 **26/0**，毒化比 ≤1.25×，
  两次自编译 `.trv` 逐字节相同；
- 记录 `cc/cc.c` 最终行数/sha、所有不变量最终值（golden out、自编译 sha、unsafe 408、
  diffid、L3 steps、heap 峰值、std_lock 计数、C2 步数/比）与 SPLIT-CC 全周期统计；
- 更新 `docs/arch/README.md`、`docs/arch/split-cc-*.md`、`docs/rfc/rfc-w53-split-cc.md`、
  `docs/progress-ledger.json`，提交并推送，确认 `HEAD == origin/cpp-frontend`。

## 五、不做

- 不修 P0 (+5 unbounded)、不改 `raw_ptr_cast` 正则噪声、不处理 GCC 4.7.4 依赖清单（另单）。
- 不重冻 golden `out`（必须保住 `a77de651…`），不改自编译 `064dc0ce…` 产物。
- 不拆 `main` 函数、不改函数/全局顺序、不把匿名 typedef 提前到公共头（见
  [`split-cc-pitfalls.md`](split-cc-pitfalls.md)）。
- 不把 `fe_cpp` 代码搬入 `cc/`，不新增 C 文本逃生舱，不新增 HIR 节点/pass。

## 六、实施与门禁实测（2026-12-26）

四个子片均独立 commit、原位 unity include、逐片零新增对账（`unsafe_block_lock` v2
35/198/175=408 不变、362 行清单 diff=0）：

| 子片 | 提交 | 目标文件（源行/函数） | 逐片读数 |
|---|---|---|---|
| 5-1 `hir_gen` | `8450b66` | `cc/hir/hir_gen.c`（419 行/12 函数，文件 445 行） | `hir_general_c` 217/0（out `a77de651…`）；heap 14,364,657=28.5772%；L3 master `acfb096b…` steps 60,376,845,381；diffid rc0；std_lock 256/0；结构锁全绿 |
| 5-2 `tvo_defer` | `6f69dad` | `cc/cg/be_tvo.c`（645 行/21 函数，文件 706 行） | `hir_general_c` 217/0；heap 14,322,006=28.4924%；L3 master `8336a0e8…` steps 60,376,503,571；diffid rc0；std_lock 258/0；UB-03 锚点随迁 |
| 5-3 `float` | `ce2d83a` | `cc/cg/be_float.c`（763 行/45 函数，文件 818 行；含 `../declit.c`） | `hir_general_c` 217/0；heap 14,353,524=28.5551%；L3 master `e4746e8a…` steps 60,371,459,793；diffid rc0；std_lock 260/0；`cc_fparse_edge` 默认 69/0（R12 弱变异既有、非本片引入） |
| 5-4 `driver` | `53957a0` + `7a316b3` | `cc/driver/be_runtime.c`（241 行/10 函数，文件 283 行）、`cc/driver/cc_driver.c`（499 行/1 函数，文件 612 行）、`cc/main.c`（5 行薄壳） | `hir_general_c` 219/0（新增 `S:cc/main.c`，out 同 `a77de651…`）；heap 14,338,953=28.5261%；L3 master `76c7df65…` steps 60,387,407,271；diffid rc0；std_lock 266/0；`unsafe` 66 文件 408/408；`cc/main.c` 独立编译产物同 `a77de651…` |

**最终不变量**：`cc/cc.c` 235 行 `e8379b12cd3f0030`；golden `hir_general_c` 219/0（107 条，
out `a77de651e8e4805ed7d2c5dfe4ee4376876c5d5bd8aea9e91dc3771f28ca9c24`）；自编译
1,284,919 B / `064dc0cece6390940a2f07b6e2777e609440600e810e0800075fe07573cfa136`；
`unsafe_block_lock` 66 文件 35/198/175=408（31/0 + `--red` 46/0）；`diffid` rc=0（输入 42 /
接受 41 / 目标 41 同 0 异 / 链接 4/4/0 / ASan 0）；`selfhost_l3` 固定点 PASS；
`selfhost_heap` 14,338,953=28.5261%；`selfhost_std_lock` 266/0；`selfhost_std_lock` D
发现含 `driver/` 与 `main.c`；`cc/main.c` 纳入 `CORE_SOURCES` 与 `clang_format_files.txt`。

**收口门**：全量 308/0（992.1s，`tmp/full_gate_split5_r2.log`；修复提交 `7a316b3` 后重跑，含新 master 缓存 `2f5f3e9134bee66bdc7b53a6`，steps 60,387,407,751、peak 14,338,953）与 C2 26/0（毒化关 59,979,303,321 步 / 开 60,398,512,466 步、比 1.006989230、两次自编译 `.trv` 逐字节相同，`tmp/split5_c2.log`）已实测；未改 `cc/hir.h`、
`cc/hir.c`、HIR 文本格式/校验语义/节点集/私有编码/ABI；未夹带 P0；不 force push。
