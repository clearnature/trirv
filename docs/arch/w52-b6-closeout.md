# W5.2-6 / B6 收口与里程碑定向（2026-12-25）

状态：**B6 收口完成并已推送；S0 里程碑全量门禁 308/308 PASS（用时 1562.5 s；0 FAIL/XFAIL/XPASS/TIMEOUT/MISS）**。前序 B4（`59e912f`/`b3cd7eb`）、B5（`5f58f96`/`9a0fdde`）；`origin/cpp-frontend=c063bf0`（S0 推送 24 笔 `05c0d91..c063bf0`），本回填为独立 docs-only 提交（plain push；不触发第二轮全量）。

## B6.1 代码收口（无新增代码改动）

- 审计 `cc/lex_kernel.h`、`cc/diag_kernel.h`、`cc/cc.c`、`cpp/c/cpp_lexer.c`、`cpp/c/cpp_parser.c`、`cpp/c/cpp_sema_build.c`、`cpp/c/tricpp.c`：
  - B4 已删除 C/C++ 重复关键字表、运算符表、内联转义链与 `lex_isxdigit`；B5 已删除 C++ `diag_col_on`/`getenv("TRV_DIAG_COL")` 并将四个 C++ 诊断入口统一到 `diag_emit`。
  - 剩余均是有意保留的适配层（`isid0/isidc/is_kw/lex_escape` 包装、`lex_error/parse_err/P_expect/sema_error` 包装、C 侧 `diag_col_on` 供 `TRV_DIAG_COL`）；未发现可安全删除的旧路径。
  - 未做凑数改动；B6 无源码变更，B5 的 fast/锁/金标/diffid/heap 读数即当前源码读数。

## B6.2 Quirk 登记

- `<<` 先于 `<<=` 的 C++ 冻结快照 quirk 已写入 [`w52-execution-plan.md`](w52-execution-plan.md) 「W5.3 待迁移项」：`LEX_PUNCT_CPP[]` 保留原 `PUNCTS[]` 顺序，实测 `<<=` → `<<` + `=`、`>>=` → `>>` + `=`；`cpp_lexer.c` 顶部旧注释与实现不一致。W5.3 若修正最长前缀须单独裁决、改表+注释并迁移 144 例冻结快照，禁止静默重冻；B4 保持快照不变。

## B6.3 堆增量定性

- 读数链（`selfhost_heap` 17/0）：B3-1 14,106,636（台账基线）→ B4 **14,236,326（+129,690）** → B5 **14,277,951（+41,625）**；B5 距 33% 硬停 4.595 点。
- 源码体量：B4 生效源 +278 行（`lex_kernel.h` 333 行 − 从 cc.c 删约 55 行）≈466 tryte/行；B5 生效源 +73 行（`diag_kernel.h` 68 + cc.c +5）≈570 tryte/行，与历史“源码行→解析峰值”量级一致。
- 机理：`lex_kernel.h`/`diag_kernel.h` 只含静态表与无状态函数，**不新增 malloc/calloc/realloc/free 调用点**（`git diff 5d6152a..HEAD` 已核）；静态表在目标镜像数据段，不进 guest 堆。`selfhost_heap` 探针：B4 parsed=14,218,812 → compiled=14,236,326（写码增量 +17,514）；B5 parsed=14,229,747 → compiled=14,277,951（+48,204）；增量为解析期 token/AST/str_intern 与代码生成记录随源行增长，非泄漏形态（guest `brk` 只增不减，free 不回落是分配器口径；`selfhost_heap` 取峰值）。
- 结论：**正常源体量/AST 增量，无泄漏证据；不做 28% 微调**（按用户纪律记录实测）。

## B6.4 符号与锁定核查

- `selfhost_std_lock` **217→218→219**：`tests/selfhost_std_lock.py` 的 `CORE_SOURCES` 在 B4 加入 `lex_kernel.h`、B5 加入 `diag_kernel.h`，每个新内核源各产生 1 条 `PASS B+C+E+F+H+I ...` 逐文件 lint（见 `tmp/w52_probe/b5_std_lock.log` 第 11/14 行）；断言未删减，B5 运行时账本 292 批（最新 B5）通过；B6 追加 docs census 条目后 293 批（`ledger_violations` 空），B4 218/0、B5 **219/0**。
- `cpp/c/SELFHOST-GAP-MATRIX.md` 已随 B5 重生成：`getenv` 行已从矩阵移除；`cpp_lexer.c` 首个未解析符号 `strcmp (in lex_is_keyword)`，`cpp_parser.c`/`cpp_sema_build.c` 为 `vfprintf (in diag_emitv)`，`tricpp.c` 首个未解析 `fopen (in read_file)`（driver 保留 `TRV_DIAG_COL`/`TRV_CPP_IR` 的 getenv，属预期）。
- B5 门禁读数：`unsafe_block_lock` **31/0（350/353：unbounded 30 / fixed_char_buf 182 / raw_ptr_cast 138）**；`cc_multi_error` 38/0；`lex_escape` 336/0；`cpp_cport_lexer` 144/0；`w52_diag_kernel` 3/0（--red 7/0）；`w52_cpp_loc` 7/0（--red 10/0）；`w52_lex_kernel` 2/0（--red 7/0）；`selfhost_build` PASS；`test_script_paths` 18/0。

## B6.5 里程碑定向回归读数

| 项 | 读数 | 来源 |
|---|---|---|
| `selfhost_l3` 固定点 | **PASS（rc=0）**：stage1 电池 29/0、stage2 电池 29/0、stage2≡stage1 逐字节、样例/电池一致；探针期望 oracle 23/0；hermetic 默认关未跑 | `tmp/w52_probe/b6_selfhost_l3.log` |
| C2（`TRV_PA_SELF_COMPILE=1`） | **PASS**：毒化关 60,242,296,038 步 / 毒化开 60,661,127,924 步（delta +418,831,886 / +0.695% / 1.00695× ≤1.25；75e9 帽内余 14.34e9；产物两遍逐字节相同）；W4.1d Phase Arena 锁：26 PASS / 0 FAIL | `tmp/w52_probe/b6_phase_arena_c2.log` |
| `hir_dual` | **765/0**（3.49s，golden 386 条全匹配） | `tmp/w52_probe/b6_hir_dual.log` / B5 fast |
| `cpp_ir_dual` | **2438/0**（golden 348 条全匹配） | `tmp/w52_probe/b6_cpp_ir_dual.log` |
| `hir_general_c` | **237/0**（golden 重冻 116 条匹配；B5 fast PASS 110.92s） | `tmp/w52_probe/b5_golden_record.log` / B5 fast |
| `diffid` | **成立**：53 输入 / 接受 52 / 对象 52 同 0 异 / 链接 4/4 / ASan 0；self 1,283,319 B `f9706c12…` | `tmp/w52_probe/b5_diffid.log` |
| `selfhost_heap` | **17/0**：峰值 **14,277,951 / 50,266,112 = 28.405%** | `tmp/w52_probe/b5_selfhost_heap.log` |
| `selfhost_std_lock` | **219/0** | `tmp/w52_probe/b5_std_lock.log` |
| `unsafe_block_lock` / BASE-A2 | **31/0**，**350/353**（fixed_char_buf 182） | `tmp/w52_probe/b6_unsafe_block_lock.log` |
| `fast`（HEAD 代码同 B5） | **285/0，463.2s**（14 个 slow 排除；full 预计 308） | `tmp/w52_probe/b5_commit.log` |

- S0 全量门禁/推送**已执行并通过**：`TRV_GATE_FULL=1 git push origin cpp-frontend` 由 `.githooks/pre-push` 独占串行跑完 **308/308 PASS**（`合计 308 套，用时 1562.5s：PASS 308，FAIL 0，XFAIL 0，XPASS 0，TIMEOUT 0，MISS 0`；日志 `tmp/push-full-20261225-053036.log`），随后推送 `05c0d91..c063bf0` 到 `origin/cpp-frontend`（remote `c063bf0`）；本页回填再作为独立 docs-only 提交 plain push。对应组 A/B 前置已完成（A1/A2/A3/B1/B2/B3 见另行报告；不扩大推送授权）。
- 本地状态：S0 推送后工作树 clean，`origin/cpp-frontend=c063bf0`；docs 回填提交后与其对齐。


## S0 全量门禁与推送（2026-12-25）

- 命令：`TRV_GATE_FULL=1 git push origin cpp-frontend`（唯一一次里程碑全量；`tmp/w52_probe/b6_push.log`、`tmp/w52_probe/b6_push.rc`=0；全量日志 `tmp/push-full-20261225-053036.log`）。
- 汇总：`合计 308 套，用时 1562.5s：PASS 308，FAIL 0，XFAIL 0，XPASS 0，TIMEOUT 0，MISS 0`。
- 推送范围：`05c0d91..c063bf0`（24 笔；S0 推送后 remote `origin/cpp-frontend=c063bf0`）；随后 docs-only 回填 plain push（pre-push 日常口径放行，不触发第二轮全量）。
- 重套件实测（来自全量日志）：

| 套件 | 用时 | 结果行 |
|---|---:|---|
| `cc_deep_heavy` | 254.29 s | `cc_deep 重子例：2 PASS / 0 FAIL` |
| `selfhost_heap` | 538.39 s | `自举堆峰值测量：17 PASS / 0 FAIL（峰值 14277951 / 容量 5026` |
| `selfhost_l3` | 560.51 s | `L3 hermetic：未跑（默认关，TRV_L3_HERMETIC=1 才跑）` |
| `w41_streaming_memory` | 476.65 s | `W4.1 细块视图行为锁：17 PASS / 0 FAIL` |
| `w41d_phase_arena` | 79.24 s | `RESULT PASS 23 / FAIL 0（C2 全量自编译未跑：需 TRV_PA_SE` |
| `cpp_strict_oracle` | 116.71 s | `strict oracle L1–L5：PASS（4 分片，0 未分类差异）` |
| `hir_general_c` | 109.36 s | `2472/2472` |

- 说明：C2（`TRV_PA_SELF_COMPILE=1`，两遍自编译 60,242,296,038 / 60,661,127,924 步）仍为 B6 定向单独实测（全量门禁默认不跑 C2；见上表），全量中 `w41d_phase_arena` 为默认 23/0。
