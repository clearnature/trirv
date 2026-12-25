# M4-1b Tier 0 时间分解与成员表预审（只读，2026-12-25）

状态：**预审完成；最小 `--tier 0` 入口已落地（Tier 1/2 仍未建，成员表需继续评审）**。依据：`m4-1-cc-host-eval.md` §3
（Tier 0 前必须先做时间分解与成员表评审）、`m4-1a-matrix.md`、`docs/hard-gates.md`
（Tier 0/1/2 运行器待建，工具层留给 `gate_impact.py` + `run_all_tests.py` 扩展）。
输入数据：`tmp/t5_cold_full.log`（隔离 worktree @`81d7c11`，308 套，冷缓存，全量 1017.2s）。

## 1. 全量套件耗时分布（同一次实测，按套件自报时间）

- 308 套逐套时间合计 **3091.0s**；全文墙钟 **1017.2s**（`--jobs 4` + EXCLUSIVE 尾）。
- 分位/累计（套件数 / 该阈值内套件自报时间之和）：

| 阈值 | 套件数 | 累计套件时间 |
|---|---:|---:|
| ≤0.5s | 149 | 27.9s |
| ≤1s | 177 | 48.0s |
| ≤2s | 199 | 79.7s |
| ≤5s | 239 | 219.8s |
| ≤10s | 259 | 354.6s |
| ≤30s | 284 | 785.7s |

- 最长 20 个套件（全部是 VM/自举/多形态矩阵，不适合 Tier 0）：
  `selfhost_l3` 508.05s、`selfhost_heap` 485.26s、`cc_deep_heavy` 244.37s、
  `hir_general_c` 95.44s、`selfhost_std_lock` 91.19s、`w41d_phase_arena` 80.30s（默认非 C2）、
  `Mini-Selfhost` 62.50s、`B4-d` 50.96s、W2.2-S19–S26 各 ~50s、声明符文法 49.62s、
  TF45 大常量 46.25s、`cc_fparse_edge` 45.49s、大常量乘法 40.86s、`DEF-HIR-LOOPIDX` 37.88s、
  `DEF-HIR-ARRDECAY` 35.96s。

## 2. 只读抽样：静态/宿主机契约锁的时间量级

以下为逐套单跑（当前主树、缓存态；用于判断量级，不是 Tier 0 成员表定稿）：

| 套件 | 时间 | rc |
|---|---:|---:|
| `gate_impact.py` | 0.02s | 0 |
| `cc_hir_spec_lock.py` | 0.10s | 0 |
| `cc_hir_verify_lock.py` | 3.57s | 0 |
| `cc_hir_f4_lock.py` | 0.76s | 0 |
| `hir_backend_purity_lock.py` | 0.05s | 0 |
| `slot_walk_merge_lock.py` | 0.05s | 0 |
| `unsafe_block_lock.py` | 0.10s | 0 |
| `hir_ast_boundary_lock.py` | 0.14s | 0 |
| `musl_boundary_lock.py` | 0.07s | 0 |
| `cc_ownership_lock.py` | 0.52s | 0 |
| `test_script_paths.py` | 1.37s | 0 |
| `w53_g3_entry_lock.py` | 0.16s | 0 |
| `emitf_text_lock.py` | 0.08s | 0 |
| `hir_pass_gate_lock.py` | 5.72s | 0 |
| **14 套顺序合计** | **12.72s** | 全 0 |

结论：**≤30s 的宿主机静态锁池真实存在**（14 套抽样 12.72s；登记表内其余 ≤0.5s 套件还需
按「是否走 VM、是否依赖构建/缓存」逐套筛选），无需等待新的 `cc_host`（M4-1a 已把
`build_host_cc()` 的 host/guest 字节恒等固定为 14/14）。

## 3. 建议的最小切片（待实施/待批准）

1. **成员表先评审（已落首版 14 项）**：在 `tests/run_all_tests.py` 的 `SUITES` 旁增加显式 `TIER0` 名单（或独立
   `tests/tier_members.py` 单一真源）；入表判据：不调用 `vm/bin/trirv_vm` 的宿主机静态/契约锁，
   或将 `cc_host` 缓存调用限制在只读编译；禁止纳入 L3/heap/cc_deep/golden 全量/多形态 VM 矩阵。
   优先从上表 14 套 + 其它 ≤0.5s 纯静态锁选 20–30 套，逐套标注 `host-only` 依据与实测时间。
2. **运行器**：扩 `run_all_tests.py --tier 0|1|2`（Tier 0 只跑成员表；Tier 1 中等；Tier 2 全量
   沿用现有 `EXCLUSIVE` 规则）；内容寻址缓存结果需按源码/脚本/锁文件指纹绑定，不按墙钟。
3. **验收**：冷缓存单次 `--tier 0` 实测 wall **≤30s**、0 FAIL/TIMEOUT；`--tier 2` 与现有
   308 套全量等价（只换入口不换成员/口径）；Tier 0 成员漏纳入一项需由门禁自证抓出。
4. **前置未决**：`SPLIT-1b` 的 `unsafe_block_lock` 扫描器/BASE-A2 口径问题（见
   `split-cc-lex-pp-boundary.md` §六）不影响 Tier 0 设计，但影响后续 `cc/cc.c` 重组；不改
   `cc/cc.c`、不新增 `cc_host` 编译器、不提前宣称 Tier 1/2 已建成。

## 4. 已落最小实现（2026-12-25）

- `tests/run_all_tests.py` 新增 `TIER0_SCRIPTS`（14 项：`gate_impact`/`cc_hir_spec_lock`/
  `cc_hir_verify_lock`/`cc_hir_f4_lock`/`hir_backend_purity_lock`/`slot_walk_merge_lock`/
  `unsafe_block_lock`/`hir_ast_boundary_lock`/`musl_boundary_lock`/`cc_ownership_lock`/
  `test_script_paths`/`w53_g3_entry_lock`/`emitf_text_lock`/`hir_pass_gate_lock`）及
  `--tier 0` 过滤；import 时校验全部成员已在 `SUITES` 注册。
- 实测：`python3 tests/run_all_tests.py --tier 0 --jobs 4` → **14/0 PASS，6.4s**（wall 6.58s，≤30s）；
  `--list` 仍 308、`--list --fast` 286、`--list --tier 0` 14；`test_script_paths.py` 18/0。
- 未做：Tier 1/2 成员表与 `--tier 1/2`、内容寻址结果缓存、Tier 0 成员全覆盖自证（需后续评审）；
  上表 14 项为最小可用首版。
