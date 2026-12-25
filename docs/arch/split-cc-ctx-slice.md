# SPLIT-CC 前置片：ctx 子系统抽出（`cc/ctx.{c,h}`）结果（2026-12-25）

状态：**本地实现并完成定向验证（未推送；中间片，尚未跑 C2/全量）**。对应 RFC
[`rfc-w53-split-cc.md`](../rfc/rfc-w53-split-cc.md) 与边界盘点
[`split-cc-lex-pp-boundary.md`](split-cc-lex-pp-boundary.md)。基线：`9cde8a3`（本地工作树）。

## 1. 改动

- 新增 `cc/ctx.h` / `cc/ctx.c`：`CompileCtx`、`CX`、`cx_errorf`、`err_gate` 从 `cc/cc.c` 顶部抽出；
  `cc/cc.c` 改为 `#include "ctx.c"`（unity 保持自举单 TU），保留 `cx_init` 与 `cx_init()` 的
  `diag_init`/`CX.diag_buf` 原调用。
- `CX`/`cx_errorf`/`err_gate` 改为外部链接（供后续 `lex/pp` 模块独立编译用）；`ctx.c` 独立编译时
  对 `diag_kernel.h` 的 `diag_init` 未用告警用既有 `#pragma GCC diagnostic` 风格局部抑制。
- 门禁/格式：`tests/selfhost_std_lock.py` `CORE_SOURCES` 加 `ctx.c`/`ctx.h`；
  `tests/unsafe_block_lock.py` `SCAN_CC` 加 `cc/ctx.c`（扫描面 42 文件）；`tools/clang_format_files.txt`
  纳管两个新文件；`tests/golden/hir_general_c_sha.json` 重冻 106 条。
- `cc/cc.c` 22,550→**22,507 行**，`src_sha256_16 = 349d5f50fc56a229`。

## 2. 验收读数

| 项 | 读数 |
|---|---|
| 宿主构建 `cc/cc.c`（gcc） | 通过；自编译输出 **1,284,919 B / 296,942 指令 / sha `064dc0ce…`**（与抽取前一致） |
| `ctx.c` 单文件 lint（gcc/clang `-std=c23 -pedantic -Wall -Wextra -Werror`） | 通过 |
| `diffid` | **rc=0**：输入 42 / 基线接受 41 / 对象相同 41 不同 0 / 链接 4 相同 4 不同 0 / ASan 0；自编译输入 1,284,919 B `064dc0ce…`（基线=候选） |
| `selfhost_heap` | **17/0**；峰值 **14,258,079 = 28.3652%**（base 16,777,216；parsed 31,017,781→lowered 31,017,781→compiled/peak 31,035,295；growth 17,514） |
| `selfhost_l3` | 固定点 PASS（stage2≡stage1 + 样例/电池一致）；stage1 电池 29/0、stage2 电池 29/0、oracle 23/0（跳过 3）；hermetic 默认关未跑 |
| `selfhost_std_lock` | **222 PASS / 0 FAIL**（含 `ctx.c`/`ctx.h` 独立 lint 与账本新条目） |
| `unsafe_block_lock` | **31/0**；模式类 30/164/136 = **330/353**，扫描面 cc 六单元 + 36 cpp/c = 42 文件 |
| `hir_general_c` | 重冻 **106 条**（`S:cc/cc.c` src/out 变；新增 `S:cc/ctx.c`；模式 0/IR 106/106 逐字节同，121 文件/2,380 函数）；重跑校验 **217 PASS / 0 FAIL** |
| `safety_rails` / 其他锁 | **4/0**；`cc_host_matrix` 15/0；`w53_driver_p0` 16/0、`p1` 17/0；`w53_hir_oracle` 8/0；`cc_hir_spec_lock` 14/0、`cc_hir_verify_lock` 34/0、`cc_ownership_lock` 22/0、`test_script_paths` 18/0、`w53_master_lock` 16/0 |
| 定向 C 行为 | `c11_c23_cc` PASS；`cc_fparse_edge` 69/0；`cc_float_guard` 59/59；`cc_compound_lvalue` 27/0；`cc_volatile_agg` 28/0；`cc_c_constructs` PASS |
| 账本 | `src_sha256_16=349d5f50fc56a229`、`lines=22507`、ratchet `15/0/8/0/15`、`heap_peak_tryte=14258079`；新条目写入 `docs/progress-ledger.json` |

### 2.1 峰值/步数变化与一次中间变体（如实记录）

- 首版抽取曾新增 `cx_diag_init` 包装（`ctx.c` 内）：宿主自编译输出变为 1,284,963 B / sha
  `b141d91a…`（指令 296,953），master 峰值 14,289,714（28.4281%）、steps 60,305,206,106；
  随后还原 `cx_init` 的 `diag_init` 原调用并把 `ctx.c` 独立性用局部 pragma 处理，输出回到旧
  `064dc0ce…`（1,284,919 B、296,942 指令），故采用现版本。
- 现版本 master（key `3bfe2be69292712280b953ab`，lazy）：`fixed=true`、stage1/stage2 sha
  `064dc0ce…`、`walls=490.45s`、`vm_wall=486.99s`、steps **60,254,888,314**（较旧基线
  60,252,405,964 **+2,482,350 / +0.0041%**）；峰值较旧基线 14,248,737
  **+9,342 / +0.0186 点**（全部在 parsed 相位；growth 17,514 不变），**28.37% < 33.0% 硬线**。
  虽不是严格 0 增长（源/全局符号形状增量），按实测入账，不写成「堆不升」；若后续要求严格
  0 增长，需在 SPLIT-CC 下一片前先处理。
- **未跑**：C2 全量自编译（中间片极简门禁口径；steps 仅从 master 记录，C2 待里程碑/专项补跑）；
  `selfhost_l3` hermetic（默认关）；308 套全量（里程碑/pre-push 再跑）。`cc/hir.h`、`cc/hir.c`、
  HIR 私有编码、ABI 均未触碰。

## 3. 结论与下一步

- ctx 前置片完成：`lex/pp` 所需 `CompileCtx`/`CX`/`cx_errorf` 已可跨独立编译单元使用；基线指纹已入账。
- 下一步 SPLIT-1b：按 [`split-cc-lex-pp-boundary.md`](split-cc-lex-pp-boundary.md) 整体迁 `lex/pp`
  （1,559 行；先处理 `alias_add`/`weakg_add`/`trv_dec_to_tf45`/`fparse_diag` 可见性与复制源
  `-I` 口径），再按片验收；不把本页读成 SPLIT-CC 完成。
