# W5.3 / T5 冷缓存并发全量实测（2026-12-25）

状态：**已实测完成**。在隔离 detached worktree（基线 `81d7c11`：T1.4 已推 + `trirv-cxx`
argv[0] 薄别名）上用空缓存跑 `TRV_GATE_FULL=1 sh tools/ci_local.sh`：**308/0 PASS，
1017.2s**（0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS）。此前 S2/T4 全量均为暖缓存
（`selfhost_master` 触发 0 次）；本页补齐冷缓存与共享 master 并发等待的实测缺口。

## 1. 方法（真冷缓存）

- `git worktree add --detach tmp/t5_cold_wt 81d7c11`
- 新建空 `tmp/`、`cc/bin/`、`vm/bin/`；仅补 gitignore/gitlink 运行依赖
  （`tinycc/`、`third_party/{c-testsuite,musl,wasm-testsuite,z3}/`）；不复制任何缓存或构建产物。
- 在 worktree 中运行 `TRV_GATE_FULL=1 sh tools/ci_local.sh`（`run_all_tests.py --jobs 4`；
  `w41_streaming_memory`/`w41d_phase_arena` 为串行尾）。
- 轻量 watcher 记录 `selfhost_l3`/`selfhost_heap`/`w41_streaming_memory` 进程与
  `tmp/selfhost_master/` 状态；主树日志：`tmp/t5_cold_full.log`（全量输出）、
  `tmp/t5_watch.log`（并发时间线）、`tmp/t5_cold_master_result.json`（master 结果副本）。

## 2. 全量结果

| 项 | 读数 |
|---|---:|
| 套件 / 汇总 | **308 / 308 PASS**；FAIL 0、XFAIL 0、XPASS 0、TIMEOUT 0、MISS 0 |
| 全量墙钟 | **1017.2s**（16m57.2s） |
| `cc_deep` 重子例 | 244.37s（2/0） |
| `selfhost_heap` | 485.26s（17/0；峰值 **14,248,737 = 28.3466%**） |
| `selfhost_l3` | 508.05s（PASS；hermetic 默认未跑） |
| `w41_streaming_memory` | 0.18s（18/0） |
| `w41d_phase_arena` | 80.30s（23/0） |
| 共享 master | 仅一个 key `f3fa125cc8c5bd4cc4e30a36`；`variant=lazy`、`fixed=true`、`stage1_sha256 == output_sha256 == 064dc0ce…`、1,284,919 B、`steps=60,252,405,964`、`walls=485.39s`、`vm_wall=481.65s`、`usage=14,248,737` |

**与暖缓存对照**：T1.4 收尾全量（`f68c537`，308 套）为 **308/0，593.9s**（`tmp/t14_full_gate_308.log`）；
本次冷缓存 **+423.3s**。此前按 313 套估算的冷缓存 830–910s **未严格命中**，实测 1017.2s
（较区间上沿 +107.2s）；该估算未覆盖 fresh worktree 的全部冷建/调度成本，按实测入账，不按估算倒推。

## 3. 冷缓存并发证据（共享 master 单次构建）

`tmp/t5_watch.log`（时点为 watcher 自身相对秒；watcher 在门禁启动后挂上，不代表门禁 0s）：

| watcher 时点 | 事件 |
|---|---|
| `356.3s` | `selfhost_l3.py` 与 `selfhost_heap.py` 同秒启动；`MASTER ('f3fa125cc8c5bd4cc4e30a36:res=False:lock=True',)` |
| `841.0s` | heap 进程退出；L3 仍在运行（电池段）；`MASTER ('f3fa125cc8c5bd4cc4e30a36:res=True:lock=True',)` |
| `863.3s` → `865.4s` | `w41_streaming_memory.py` 启动并退出（套件自报 0.18s，命中已缓存 master） |
| `945.1s` | watcher 结束；随后 `w41d_phase_arena` 80.30s 与 runner 汇总完成（全量 1017.2s 以 runner 为准） |

判定：

- 两套在同一秒冷启动，且都持续到 `result.json` 落盘之后：`selfhost_heap` 485.26s 与 master
  `walls=485.39s` 基本重合（等待方覆盖完整锁持有期），`selfhost_l3` 508.05s 多出约 22.7s
  （master 命中后的 L3 电池/检查；差值由两读数相减）。
- `tmp/selfhost_master/` 全程只有 **一个 key 目录**、一个 `lock`；`result.json` 在冷构建完成后才出现，
  `w41_streaming_memory` 随后 0.18s 完成——符合「flock 串行、一次构建、其余进程等待后复用」，
  未出现重复构建、死锁或结果竞态。
- master 固定点与峰值与 S2.1 暖缓存基线一致（`064dc0ce…`、1,284,919 B、14,248,737=28.3466%、
  60,252,405,964 步）；冷缓存不改变结果语义。

## 4. 结论

- **T5 冷缓存并发实测通过**：冷缓存首次进入全量与三套件共享 master 的并发等待路径均实测完成；
  此前「W5.3 待 T5 冷缓存并发实测」缺口关闭。
- 不据此宣称 `M5-pending.md` 全表清零或 SPLIT-CC / M4-1b / Tier 0–2 已完成；这些仍按各自后续
  路线独立验收。隔离 worktree 已移除，证据日志保留在主树 `tmp/`。
