# SPLIT-CC SPLIT-4 设计：`fe_c` 段迁出与 `fe_cpp` 历史注释边界整理（2026-12-26）

状态：**已实现并收口（2026-12-26）：全量 308/0（530.0s）、C2 26/0、diffid rc0、L3 固定点 PASS、std_lock 254/0；不改 HIR 格式、校验语义、节点集/私有编码/ABI**。
基线：`HEAD == origin/cpp-frontend == 75de77a`（SPLIT-3 已推送）；`cc/cc.c` **8,316 行**，
sha256_16 `73c586d7566c1c05`。

## 一、依据与边界

架构蓝图 §2/§5 与 [`w53-t14-trirv-cxx-splitcc.md`](w53-t14-trirv-cxx-splitcc.md) §二要求
`lex/pp → fe_c/fe_cpp → hir → opt → be_trirv → driver` 六模块。SPLIT-4 只做：

- `cc/fe_c/fe_c.c`：`cc/cc.c` 的 C 前端物理段（`ext_alloc`/`nnew`、词法 parser 辅助、
  `parse_type_adt`/声明符/表达式/语句/初始化器、语义走查 `fsem`、静态初值编码、
  `parse_program`、静态 hoist；原 `cc/cc.c` 62–5590 逐字迁出，5,529 行 / 源文件 5,560 行）。
- `fe_cpp` 边界整理（**仅注释，无代码/行为改动**）：`cpp/c/cpp_lower.h`、`cpp/c/cpp_ir.h`、
  `cpp_ir_emit.c`、`cpp_ir_stmt.c`、`cpp_ir_expr.c`、`cpp_ir_gate.c` 中引用已退役
  `cpp_lower_*.c` / `lower_tu_run` / legacy C 文本逃生舱的残余注释改为历史口径；保留
  `cpp_lower.h` 历史文件名与共享 core 声明；不引入 C 文本路径。

**不动**：`cc/hir.h`、`cc/hir.c`（HIR 类型/校验/节点集/私有编码/ABI）；HIR 文本格式与
`hir_verify` 判据；C 前端语义、错误文本、产物字节；`cpp/c` 的任何可执行代码路径与
`tricpp.c` 单轨入口；不新增函数、不改默认输出。

## 二、当前物理位置（基线 `75de77a`）

| 当前行号 | 内容 | 处理 |
|---|---|---|
| 62–5590 | C 前端段（`ext_alloc` … `hoist_static_walk`，5,529 行） | 逐字移至 `cc/fe_c/fe_c.c`，原位 include |
| 5591 起 | `cg/be_cg_types.h` / `be_cg_state.c` / `be_cg_record_emit.c` / `be_cg_eval.c` / `be_cg_hir.c` 原位 include | 留在 `cc/cc.c`（SPLIT-2c 布局） |
| 5623 起 | HIR 前置块、`gen_func_hir`、tvo、lower/relabel、`declit`、`main` | 留在 `cc/cc.c`（后续 SPLIT-5） |

`cc/cc.c` 仅保留顶层声明/状态（`SYM`、`symfn_*` 原型）、2c/3 模块 include、HIR 消费与
tvo/declit/main；`fe_c.c` 依赖的 `symfn_name`/`symfn_has_fbody`/`symfn_is_static`/
`symfn_rettype`/`symfn_add_ast` 仍由 `cc.c` 定义，unity 中原型可见。

## 三、原位等价与 standalone lint

- `cc/cc.c` 在原 62 行处 `#define TRV_FE_C_UNITY 1` / `#include "fe_c/fe_c.c"` / `#undef`；
  新文件所有 standalone include/`extern`/诊断 pragma 均在 `#ifndef TRV_FE_C_UNITY` 内，
  unity 预处理 token 流与迁前 **逐字节相同**（`clang -std=c23 -E -P` diff=0 实测）。
- standalone（`selfhost_std_lock` A 列）：条件包含 `../cg/be_shared.h`、`ctx.h`、`../type.c`、
  `TRV_LEX_PP_UNITY` 下的 `../lex/lex_pp.c`，并以 `extern` 声明 `SYM` 与 `symfn_*`；
  `-Wundefined-internal` 在 clang 下由文件前部 pragma 抑制；clang/gcc
  `-std=c23 -pedantic-errors -Wall -Wextra -Werror` 均通过；`fe_c` 目录纳入
  `selfhost_std_lock` 的 `SUBSYSTEM_DIRS`。
- 不新增函数/全局：新文件只承载原函数与类型；不引入新静态状态，保持 `.trvo` 函数/符号
  顺序与 golden out `a77de651…` 不变。
- `cpp_lower.h`/`cpp_ir_*` 仅改注释：golden 中 `S:cpp/c/cpp_ir_{emit,expr,gate,stmt}.c`
  的 src 指纹随源文件变化更新，out 全部不变；`w53_g3_entry_lock` 单轨入口锁保持。

## 四、验收门（本片）

- 等价：`clang -E -P` unity 源码 diff=0；`hir_general_c` 217/0（仅 `S:cc/cc.c` 与 4 个
  `cpp_ir_*.c` src 指纹更新，out 不变）；`hir_dual 765/0`、`cpp_ir_dual 1061/0`；
  `w53_g3_entry_lock 10/0`。
- 自举/锁：`selfhost_std_lock` 全绿；`unsafe_block_lock` 31/0 + `--red` 46/0（60 文件，
  35/198/175=408，362 行清单 diff=0）；`safety_rails` 正红；各锚点模块清单同步。
- 自举/堆：`diffid` rc0、`selfhost_heap`（<33%）、`selfhost_l3` 固定点、`heap_phase_probe`；
  改 `cc/cc.c` 按 RFC 口径补 C2（`TRV_PA_SELF_COMPILE=1`）与全量 308。
- 不改 `cc/hir.h`/`cc/hir.c`/HIR 私有编码/ABI；不夹带 P0；不引入 C 文本路径。

## 五、实施与门禁实测（2026-12-26）

- **等价**：`clang -std=c23 -E -P` unity 源码迁前/迁后 diff=0；`hir_general_c` **217/0**
  （`S:cc/cc.c` src `73c586d7…→115fb89b85edfb06`，`S:cpp/c/cpp_ir_{emit,expr,gate,stmt}.c`
  4 条 src 随注释清理更新，out 全部不变，`a77de651…` 保持）；`w53_g3_entry_lock` 10/0。
- **自举/差分/堆**：`selfhost_std_lock` **254/0**（含 `fe_c.c` 独立编译、D 范围发现、
  L 账本 freshness）；`unsafe_block_lock` 31/0 + `--red` 46/0（60 文件，
  35/198/175=408，362 行清单 diff=0；UB 锚点随迁到 `fe_c.c`/`be_cg_hir.c`/`lex_pp.c`）；
  `diffid` rc=0（输入 42 / 接受 41 / 目标 41 同 0 异；链接 4/4/0；ASan/UBSan 0；
  自编译 1,284,919 B / `064dc0ce…`）；`selfhost_l3` 固定点 PASS（master key
  `52f1ace4381485fee92b4096`，steps 60,380,218,312，walls 470.24s；stage1/stage2 29/0 +
  oracle 23/0）；`selfhost_heap` 17/0：峰值 **14,338,926 = 28.5260%**
  （parsed=lowered=31,081,114；compiled=final=peak=31,116,142；降低后增长 35,028 tryte，
  较 SPLIT-3 +360）；`heap_phase_probe`：parse brk 31,079,683、ext 135,648→142,668（+7,020）、
  postasm maxhole 80,613、大请求 11 站点/91 事件/brk grew 42/10,889,946、行号对账全过。
- **结构/锚点锁**：`w53_g3_entry_lock` 10/0；`cc_gcl` 48/0、`cc_init_2dstr` 12/0、
  `cc_fstatic_init` 142/0、`cc_float_guard` 59/59、`cc_ownership_lock` 22/0、
  `hir_enum_shadow` 9/0、`hir_enum_vla` 31/0（后 5 套改为 `_ccsrc` unity 视图/变异落
  `cc/fe_c/fe_c.c`）；`cc_itab_lock` 84/0、`w41d_phase_arena` 23/0、`emitf_text_lock` 5/0、
  `safety_rails` 4/0、`test_script_paths` 18/0；`clang-format` 通过。
- **全量门禁**：`TRV_GATE_FULL=1 sh tools/ci_local.sh` → **308/0，530.0s**
  （PASS 308 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；日志 `tmp/full_gate_split4.log`）。
- **C2**：`TRV_PA_SELF_COMPILE=1 python3 tests/w41d_phase_arena.py` → **26 PASS / 0 FAIL**（毒化关 59,966,315,045 步、毒化开 60,385,524,190 步、开销比 1.006990744、两次自编译 `.trv` 逐字节相同；日志 `tmp/split4_c2.log`）。
- **边界**：未改 `cc/hir.h`、`cc/hir.c`、HIR 文本格式/校验语义/节点集/私有编码/ABI；
  未夹带 P0；`cc/cc.c` 2,791 行 `115fb89b85edfb06`，`cc/fe_c/fe_c.c` 5,560 行。
