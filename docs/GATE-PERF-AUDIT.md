# 门禁性能审计（2026-12-01）

## 1. 结论

**慢的不是 Python，也不是「用 Python 代替 hook」。**
hook 只是 shell 入口（`.githooks/pre-commit` → `tools/ci_local.sh`），
真正耗时的是 106–120 个套件进程里反复执行的 **C 编译、clang 编译、
VM 执行和语料循环**。Python 启动/调度开销约每套 20–100 ms，
100 套合计 <10 s，占比 <1%。

实测（同一机器）：

| 模式 | 套件 | 用时 | 说明 |
|---|---|---|---|
| 串行 full | 120 | **1266.5s** | 原始基线 |
| 串行 `--fast`（hook） | 106 | **1037.8s** | 每次 commit 都跑 |
| `--jobs 4 --fast` | 107 | **406.2s** | 2.5×，已稳定 |
| `--jobs 4` full（+超时重试） | 120 | **874.7s** | 120/120 PASS；strict 独占 ~410s |
| `--jobs 2` full | 120 | **902.6s** | 1 次负载超时；并行收益低于 4 路 |
| **0.1.45：构建缓存 + strict 4 分片** |  |  |  |
| `--jobs 4 --fast` | 107 | **194.7s** | 107/107 快跑全绿 |
| `--jobs 4` full | 120 | **364.2s** | 120/120 PASS；相对串行 **3.5×** |

## 2. 时间花在哪

串行 full（1266.5s）Top：

| 套件 | 用时 | 占比/性质 |
|---|---|---|
| `cpp strict oracle L1-L5` | 347.8s | 27%；57 例 × 4 校验和 × clang/guest 编译 |
| `手算黄金补缺 26 项` | 170.4s | 13%；VM 执行大量黄金程序 |
| `cpp cport 规模基准 2500 行` | 69.0s | 大规模 cport 构建/运行 |
| `浮点 libc 五函数（P4）` | 64.7s | 数学库用例 |
| `cpp cport 诊断码矩阵` | 61.9s | 6 例，但每例 cport 进程/构建 |
| `cpp cport parse` | 61.8s | 90 语料逐进程 |
| `cpp cport 变异模糊 500` | 46.2s | ASAN 500 例 |
| `cpp cport lexer` | 43.2s | 104 语料逐进程 |
| `双引擎随机差分` | 43.5s | 240 对 |
| cport 其余（sema/drive/units/diagcat/types/capacity/reject） | ~150s | 每套独立构建 cport + 逐例进程 |
| L6 语义变异模糊 | 30–60s | 64 例 clang/VM |

**cport 家族合计约 500–550s**，是 fast hook 的最大块；
strict oracle 是 full gate 的最大块（且 slow，fast 已跳过）。

## 3. 根因

1. **hook 每次都跑 106 个套件**：`--fast` 只跳过 `slow=True` 的 14 套，
   不是 smoke/changed-only。每个 commit 都跑完整快跑面。
2. **重复构建**：
   - 约 10 个 cport 套件各自 `gcc cpp/c/*.c` 构建 tricpp；
   - 多个套件各自构建 guest libc/musl/rt `.trvo`；
   - strict oracle 每次重新编译 57×4 变体（clang + guest）；
   - 没有按内容哈希的共享产物缓存。
3. **逐例进程**：cport parse 90 例、lexer 104 例、reject 90 例，
   每例一个新进程；进程启动/解析/构建占大头。
4. **重负载串行**：原 runner 完全串行；8 核机器只用一个核。
5. **超时过紧**：多例 `timeout=60`，负载下 1s 的工作也可能排队 >60s，
   产生 `TimeoutExpired` 假红（不是代码回归）。

## 4. 0.1.45 追加（缓存/分片）

- `tests/_build_cache.py`：cport/tricpp 二进制按 `cpp/c` 全量 .c/.h
  内容 + gcc 版本 + flags 做 SHA-256 键，`tmp/build_cache/` 缓存；
  flock 保证并发只构建一次。
  - 10 个 cport 套件共享；`parse` 冷 3.9s / 热 **0.3s**（原 46–62s）。
  - ASAN cport fuzz 同缓存（flags 入键）。
- strict oracle `--shard k/4`：4 个独立进程，输出/guest libs 目录分片
  隔离；L2 校验和在分片内串行（避免 16 路 clang 过订阅）。
  - strict 从 ~334–410s 降到 **193–269s**。
- 结果：fast **194.7s**，full **364.2s（120/120）**。

## 5. 已落地

- `run_all_tests.py --jobs N`：线程池并行套件；临时文件 per-PID 隔离。
- `ci_local.sh` 默认 `--jobs 4`（`TRV_GATE_JOBS=1` 回退串行）。
- **超时重试**：`FAIL` 且 summary 含 `TimeoutExpired` / `TIMEOUT` 的套件
  串行重试一次；真挂死仍会连续两次失败。
- cport/cc 相关套件单例超时 60/120 → 180/300s。
- per-PID 临时文件（parse/lexer/reject），允许并行。
- 实测：fast 406s，full 875s，均全绿。

## 6. 下一步（按收益排序）

1. **分层 hook**（最大收益）：
   - pre-commit：10–20 个 smoke（构建 + cpp e2e + cport e2e + cc 核心
     + tri-tcc ABI/栈/数组 + VM 基础），目标 <60s；
   - pre-push：`--fast --jobs 4`（~400s）；
   - nightly：full + strict（~875s）。
2. **共享构建缓存**：
   - 每个 gate 只构建一次 tricpp/cport 与 guest libs，按源码/flags
     内容哈希缓存，套件经环境变量复用；
   - strict oracle 的 clang/guest 产物按（语料哈希, flags）缓存，
     未变时秒级复用。
3. **strict 内部并行/降采样**：full gate 用 1–2 个校验和乘数，
   nightly 跑 4 个；或按测试并行 57 例（clang 编译互相独立）。
4. **批量进程**：cport parse/lexer/reject 提供 batch/selftest 模式，
   一次进程处理多例，减少 90–104 次进程启动。
5. **重套件分流**：scale/fuzz/golden/float/dual 标记 slow 或仅在
   pre-push/nightly 跑；不要每次 commit 跑 2500 行/500 变异。

## 7. 不是问题的项

- shell vs Python：hook 入口是 shell，Python 只做调度；
  把 runner 改成 shell 不会减少编译器/VM 时间。
- 机器/缓存「有缓存」：0.1.45 前只覆盖 `cc/bin/trirv_cc`、VM 等
  少数 gate 级二进制；cport/guest libs/宿主 cc/strict 变体均未缓存，
  0.1.46 已补齐（见 §8）。
- 磁盘/VM 启动：单套 0.1–1s 量级，无法解释 1000s；主因是编译与循环。

## 8. 0.1.46 追加（步帽 / 内部并行 / 观测缓存）

### 8.1 新挖出的根因

1. **C VM 默认步帽 5000 万步**：黄金套件与双引擎文件差分里的
   「故意陷入/循环到步耗尽」用例，每个都跑满默认上限（~12s/例）。
   golden 163s、dual 48s 几乎全耗在这里；PyVM 侧同用例只用 300–4000 步。
2. **macOS 新 Mach-O 首次 exec 校验**：每个刚链接出的宿主二进制第一次
   执行约 0.4s（无 CPU，amfid 串行校验；并发时涨到 2–4s）。
   strict 每分片约 70 个宿主产物 × 4 分片 = 280 次首执行，
   冷跑地板就是 ~200s——这不是 Python/编译器慢。
3. **内外层并行相乘**：`--jobs 4` × 套件内 4 workers = 16 进程/8 核，
   过订阅反而拖慢长套件；且重套件按注册顺序晚启动，形成长尾。
4. **重复宿主构建**：9 个 cc 契约套件各自 `gcc trirv_cc.c`。
5. **`_bootstrap.run_dir()` 并发竞态**：多线程首次取草稿目录会重复
   `rmtree`，可能删掉别的线程刚写的 `.trv`（M 差分并行时实测 2/700 假分歧）。

### 8.2 落地

| 项 | 做法 | 效果 |
|---|---|---|
| 黄金套件 | `run_cvm` 传 `-m 2000`，与 PyVM 步帽对齐 | 163s → **0.39s** |
| 双引擎 | CVM 文件差分 `-m 4000`；VM 对进程池并行 | 48.5s → **3.2s** |
| 浮点 libc | 每 call 编译 4 路并行；观测缓存（源码+链接库+CC/VM+截断长度） | 74.3s → **0.65s 热 / 22.1s 冷** |
| L6 模糊 | 固定 seed 生成、4 路并行；复用 strict 的 `guest_run/clang_run` 观测缓存 | 51.5s → **1.9s 热 / 19.3s 冷** |
| cport ASAN 模糊 | 每例独立目录，4 路并行 | 51.1s → **16.6s** |
| A 扩展 | 每例独立 `.trv`，4 路并行 | 20–27s → **6.2s** |
| M 差分 | 每例独立 `.trv`，4 路并行 | 15.7s → **6.4s**；700/700 |
| 深度/栈安全 | 11 个独立用例并行 | 13s → **9s** |
| 宿主 trirv_cc | `_build_cache.build_host_cc`：cc 源码+gcc 版本哈希，9 套件共享 | pp 8.3→0.3s、scope 1.9→0.2s |
| strict | `guest_run/clang_run/clang_c_run` 观测缓存；分片数可配 | 单分片 88.7s → **2.2s 热**；4 分片冷 180s → **2.9s 热** |
| 调度 | 重套件先发（稳定排序）；`TRV_SUITE_JOBS` 协调内外层 | fast warm 194.7 → **49.7s** |

缓存键与失效（`TRV_ORACLE_CACHE=0` / `TRV_FLOAT_CACHE=0` 可强制冷跑）：

- strict：生成 C/宿主源码字节 + guest 库字节 + `trirv_cc`/VM/shim 内容
  + `cpp/c/**/*.h`、`cc/**/*.h` + clang `--version` + flags；
- float：每 call 源码 + 链接库内容 + `trirv_cc`/C VM 内容 + Python 版本
  + `G_OUT_BYTES`；
- 值仍逐项对照 oracle/期望，缓存只跳过「相同输入、相同工具链」的重复编译与执行。

### 8.3 0.1.46 实测

| 模式 | 0.1.45 | 0.1.46 热 | 0.1.46 冷（缓存禁用） |
|---|---|---|---|
| `--fast --jobs 4` | 194.7s | **49.7s** | **63.6s**（107/107） |
| `--jobs 4` full | 364.2s | **65.1s** | **283.8s**（120/120） |
| strict 4 分片 | 193–269s | **2.9s** | 180s |
| 浮点 libc | 74.3s | **0.65s** | 22.1s |
| L6 64 例 | 51.5s | **1.9s** | 19.3s |

冷跑仍完整编译/执行全部用例；热跑的正确性由每项结果继续与
oracle/期望逐一比对来保证。

### 8.4 仍可继续

- trirv_cc 批处理模式（一次进程编译多文件）：parse/lexer/reject 与
  浮点套件的进程启动仍占可观测比例；
- strict 冷跑优先做「同一测试的 4 个 L2 校验和 + L5 模式」批编译；
  macOS 冷跑 ~200s 的硬底是每个新 Mach-O 首执行 ~0.4s 的签名校验；
- `tmp/build_cache`、`tmp/oracle_cache`、`tmp/float_cache` 的 LRU/GC
  （当前合计 ~13MB，暂不紧迫）；
- 分层 hook 已落地：pre-commit `--fast`（热 ~45–50s，107 套）、
  pre-push `TRV_GATE_FULL=1`（热 ~59–65s，120 套）；
- CI：`.github/workflows/ci.yml` 已加 actions/cache（按工具链源码
  hash + OS/arch）并在 fast/full 都启用 `--jobs 4`；GitHub 首次冷跑
  仍完整执行，后续运行复用缓存。

### 8.5 0.1.47 R5/R6 实测（147 套）

| 模式 | 结果 | 墙钟 | 说明 |
|---|---|---:|---|
| `--jobs 4` full 热 | **147/147** | **73.4s** | 缓存全热 |
| `--jobs 4` full 冷 | **147/147** | **301.8s** | 移走 build/oracle/float/three_way 缓存 + `TRV_ORACLE_CACHE=0 TRV_FLOAT_CACHE=0`；user 653.4s / sys 219.5s |
| C 三向差分冷 | **10/10** | **238.8s** | clang/tri-tcc/nc_v29/parallel1_r56 四列，冷态重建 guest 运行库 |
| strict oracle L1–L5 冷 | **PASS** | **235.6s** | 4 分片，0 未分类差异 |

R5/R6 新增 `_BitInt(N≤64)` 与 ELF64 ET_REL 套件；冷跑仍完整编译/
执行全部用例。自举链 `parallel1_r56 ≡ parallel2_r56 ≡ parallel3_r56`
= 828,116 B / `ecc0be61…`（seed `nc_v29` 753,441 B / `89c7b374…`）。

### 8.6 0.1.48 VLA 实测（148 套）

| 模式 | 结果 | 墙钟 | 说明 |
|---|---|---:|---|
| `--jobs 4` full 热 | **148/148** | **78.8s** | 缓存全热 |
| `--jobs 4` full 冷 | **148/148** | **339.1s** | 移走 build/oracle/float/three_way 缓存 + `TRV_ORACLE_CACHE=0 TRV_FLOAT_CACHE=0`；user 699.9s / sys 243.5s |
| C 三向差分冷 | **10/10** | **267.5s** | clang/tri-tcc/nc_v30/parallel1_vla |
| c-testsuite | **196 PASS / 24 分类 / 0 unexpected** | — | 00207 VLA 由 honest_reject 转 PASS |

tri-tcc VLA 新增 `trirv_tcc_vla.py` 9 项；自举链 seed `nc_v30`
754,118 B / `b5b327e6…`，`parallel2_vla ≡ parallel3_vla ≡
parallel4_vla` = 828,793 B / `2867bd60…`。

### 8.7 P1 Type ADT 生产接入（152 套）

- 新增 `trirv_cc_type_unit.py`：独立 `Type` ADT/declarator 单元；
- 新增 `trirv_cc_type_fuzz.py`：随机 struct/数组/`__tint2` 布局，
  Python oracle；seed=0/80 结构 PASS；
- 新增 `trirv_cc_type_decl.py`：typedef 数组/指针/结构体/多声明符 6 项；
- 新增 `trirv_cc_type_ast.py`：AST/Global/LocVar/Member Type* 视图一致性；
- 152/152 PASS（full 297.6s；strict 冷）；`trirv_cc` L3 自编译、
  深度/回审全绿；
- `cc/trirv_type.[ch]` 以 unity include 进入 `trirv_cc`，仍单 TU
  自举；标量保留原生快路径，struct/array 布局走 Type ADT。
