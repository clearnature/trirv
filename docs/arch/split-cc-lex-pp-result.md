# SPLIT-CC SPLIT-1b 结果：lex/pp 迁入 `cc/lex/lex_pp.c`（2026-12-25）

状态：**本地完成并通过定向验收（未推送；C2/308 全量留里程碑）**。前置：
[`split-cc-lex-pp-boundary.md`](split-cc-lex-pp-boundary.md)、Commit 1（扫描器修复 + v2 基线）
`4b13371`。基线：`e4b76df` 上加本片。

## 1. 改动（零业务语义改写）

- **新模块**：`cc/lex/lex_pp.c` 1,589 行（`// clang-format off` 保留存量逐字搬移，避免
  1,575→3,081 行膨胀；已入 `tools/clang_format_files.txt` 且 `--dry-run --Werror` 通过）。
- **入口**：`cc/cc.c:483-2040` 的 1,558 行 lex/pp 块以 verbatim 迁出；`cc/cc.c` 改为
  `#define TRV_LEX_PP_UNITY 1` → `#include "lex/lex_pp.c"` → `#undef`（unity 保持自举单 TU）。
  - `TRV_LEX_PP_UNITY` 下保持原 `static` 可见性（`alias_add`/`weakg_add`/`trv_dec_to_tf45`/
    `fparse_diag` 声明走 `#ifdef`；独立编译时 extern 以支持 standalone lint）。
  - 独立编译用局部 pragma 抑制未用 static 告警；唯一 `TOK_SEG_FREED` 保持链接以避开
    clang `-Wunused-but-set-global`（无行为影响）。
- **跨段符号**：`trv_dec_to_tf45`/`fparse_diag` 定义仍在 `cc/cc.c`（`declit.c` include 之后）；
  `alias_add`/`weakg_add` 定义仍在原弱别名区；`cc/cc.c` 保留 `alias_follow` 前置声明。
- **构建/扫描口径**（`-I cc` 应对子目录 include）：
  `_build_cache.build_host_cc`、`_selfhost_master` `stage_instr`（并加 `-I rel(srcdir)`）、
  `safety_rails.warning_count`、`tools/diffid.py`（基线构建 + self 输入）、`tools/gate_fast.sh`；
  `tests/unsafe_block_lock.py` `SCAN_CC` 加 `cc/lex/lex_pp.c`（扫描面 43 文件，阈值 42→43）；
  `tests/selfhost_std_lock.py` L 段按 `cc/cc.c + cc/lex/lex_pp.c` 拼接（账本指纹仍贴 `cc/cc.c`），
  `D` 自证把 `lex/lex_pp.c` 纳入自动发现断言。
- **锚点**：`cc_fparse_edge`（模块源码清单拼接；S5c/S8d 原 static 锚保持）+ `cc_float_guard`
  （`build_mutant` 支持跨模块唯一命中，D4 按模块清单统计仍 5 处/2 处）+ `w52_diag_kernel`（ctx
  模块加入）。断言/用例数不变：fparse 69/0、float_guard 59/59、diag 7/0（--red）。
- **闲账**：`tests/golden/hir_general_c_sha.json` 仅 `S:cc/cc.c` src 变
  `349d5f50fc56a229 → e98fbe4ab03b0bcc`（out 同）；106 条 golden、双轨 106/106。
- `cc/cc.c` 22,507 → **20,955 行**（`e98fbe4ab03b0bcc`）；`cc/lex/lex_pp.c` 1,589 行。

## 2. 迁移零新增对账（关键）

- 用 Commit 1 的 v2 扫描器，对「迁前 `4b13371`（未迁）」与「迁后本树」分别生成
  `(category, normalized_line, count)` 清单：
  - 两份各 **362 行 / 合计 408**（`35/198/175`）；
  - `diff` **0 行**（`tmp/inv_pre2.tsv` vs `tmp/inv_post_main.tsv`，`tmp/inv_diff_main.txt` 空）；
  - 证明 **零新增、零漏扫**；路径/行号差异已按 normalized line 去掉，类别计数严格相等。
- 旧 330 / 旧 353 历史基线仍保留在 `docs/arch/unsafe-surface.md` 与
  `docs/tech-debt/base-a2-v2-exposure.md`；不抬高 v2 上限。

## 3. 验收读数（主树当前改动）

| 门禁 | 读数 |
|---|---|
| `unsafe_block_lock` | **31/0**（--red **44/0**）；模式 **35/198/175 = 408**；扫描面 43 文件 |
| `diffid` | **rc=0**：输入 42 / 接受 41 / 对象同 41 异 0 / 链接 4/4 / ASan 0；self `1,284,919 B / 064dc0ce…` |
| `selfhost_l3` | 固定点 **PASS**（stage2≡stage1）；stage1 29/0、stage2 29/0、oracle 23/0；hermetic 默认关未跑 |
| `selfhost_heap` | **17/0**；峰值 **14,280,453 = 28.4097%**（base 16,777,216；parsed 31,022,641→lowered 同→compiled/peak 31,057,669） |
| 与 ctx 切片对比 | 峰值 14,258,079→14,280,453：**+22,374 / +0.0445 点**（parsed +4,860；growth 17,514→35,028）；steps 60,253,873,592（−1,014,722）；fixed sha 仍 `064dc0ce…`；master key `3e32419a…`；仍 <33% |
| `selfhost_std_lock` | **226/0**（lex 自动 lint + 账本本笔） |
| `hir_general_c` | 重冻仅 `S:cc/cc.c` src；**217/0**（106 golden 全匹配、双轨 106/106） |
| `cc_fparse_edge` / `cc_float_guard` / `w52_diag_kernel` | **69/0** / **59/59** / **3/0（--red 7/0）** |
| 其他 | `safety_rails` 4/0；`cc_host_matrix` 15/0；`w53_driver_p0/p1` 16/0、17/0；`w53_hir_oracle` 8/0；`c11_c23_cc` PASS；`test_script_paths` 18/0；`musl_boundary_lock` 8/0；`selfhost_build` PASS；`w41_streaming_memory` 18/0；lex_pp clang/gcc c23 独立编译通过；`clang-format --dry-run --Werror` 通过 |
| 未跑 | **C2**（中间片；留里程碑）、308 全量（push 前/里程碑）、hermetic（默认关） |

## 4. 结论

- SPLIT-1b 完成：lex/pp 已物理独立到 `cc/lex/lex_pp.c`，自举单 TU/输出字节/固定点/堆均过；
  迁移零新增对账 0 diff。未触碰 `cc/hir.h`、`cc/hir.c`、HIR 私有编码/ABI。
- 下一步按 RFC 切片：`SPLIT-2 be_trirv`；先保留本次所有未推提交，待用户确认后推送/里程碑全量。
