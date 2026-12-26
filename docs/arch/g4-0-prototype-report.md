# G4-0 只读原型与测量报告：SlabPool + token slab / PP sink 阶段 1（scratch）

状态：**scratch 原型与主测量完成（未改主线 `cc/`、`cpp/c/`，未提交/未推送）；A1 剖面未完成（见 §3）**。
日期：2026-12-26/27｜任务：M1（tree=`tree-30c70523519a8ebf`，task-1）｜基线源码：本 worktree 当前 `cc/`（已含 SPLIT-CC）。
依据：[`w53-g4-arena-rfc-draft.md`](w53-g4-arena-rfc-draft.md)、[`architecture-blueprint-2026-12-24.md`](architecture-blueprint-2026-12-24.md) §5/§7、
[`w41d-object-lifecycle.md`](w41d-object-lifecycle.md)、[`w41d-phase-arena-result.md`](w41d-phase-arena-result.md)。
历史参照（本次未改动）：[`w53-g4-0-result.md`](w53-g4-0-result.md)、[`w53-g4-0b-result.md`](w53-g4-0b-result.md)（G4 Arena 已被判 deferred）。

## 0. 结论（go/no-go）

**NO-GO（当前形态不合入主线，G4 维持 deferred）；保留 scratch 原型与实测记录。**

- **通过项**：`diffid` 0 差异（输入集完整 42 例）；自编译固定点 `stage1 ≡ stage2` 成立；`w41_streaming_memory` 18/0；
  `selfhost_heap` 17/0 且堆峰值**配对下降 −43,308 tryte（−0.0862 点）**；C2 61.118e9 < 70e9 帽；scratch 扫描面
  无新增 `unsafe_block_lock` 三类模式；未碰 `cc/hir.h`、`cc/hir.c`、HIR 私有编码、`FBLOCKS` 等 realloc 增长对象。
- **否决理由**：① RFC G4-0 的关键证据 **A1 剖面（`frag_gap` / 洞分布 / ≥64KB 大请求 grew）未完成**（§3），
  无法证明目标收益；② 已完成的堆收益只有 −0.0862 点，远小于历史 T2.3 去留门槛（峰值降幅 ≥0.5 点或
  `frag_gap` 降 ≥10%，且 C2 ≤ +0.3e9）；本原型 C2 增量 **+0.7276e9（+1.20%）**；③ 与仓库既有
  `w53-g4-0b-result.md` 的 T2.3 判定（G4 deferred）一致，本批新读数不推翻该判定。

## 1. Scratch 变体与实现范围（只写 `tmp/g4-0/`）

- 基线树 `tmp/g4-0/bas/` = 当前 `cc/` 原样副本；变体树 `tmp/g4-0/var/` = 基线 + 下述改动（仅 2 个文件）。
- 补丁：`tmp/g4-0/prototype.patch`（+105 / −13 行；unity 行数 23,296 → 23,388，**+92 行**）：
  - `cc/lex/lex_pp.c` +91 行（1,592 → 1,683）；`cc/driver/cc_driver.c` +1 行（612 → 613）。
- 实现内容：
  1. **`SlabPool` 最小层**（`lex_pp.c` 顶部）：单尺寸类固定 slab 复用链 `spare[4]`，`take / put / drain`；
     `put` 超复用上限即 `free`，未实现页切分、相邻合并、`freearenas`（按 RFC 留在 G4-4）。
  2. **token slab 池**：`TOK_SEG_SIZE` 4096 → **729（3^6）**，guest 每 slab 32,805 tryte；`TOK_SEG_MAX` 保持 512
     （总 token 帽随之 2,097,152 → 373,248）；`tok_push` 从池取 slab，`tok_release` 归还复用链而非逐段 `free`；
     driver 在清理 live token 段后调用 `tok_pool_drain()`。
  3. **PP sink 阶段 1（仅 `PP.PP_OUT`）**：`PP_SLAB_BYTES=2187` 固定 slab 链 + 指针表；`PP.PP_OUT` 改为 sink 收集，
     末尾按精确长度 `len+2` 一次分配并拷贝；`#pragma`/`#line` 改写走 sink；逻辑行 `pp_expand` 仍先写入每层
     `pp_process` 复用的局部暂存 `ebuf`（局部 `sub/exp/body` 小缓冲与 `ebuf` 仍走旧 realloc 增长路径，不在本原型范围）；
     `pp_free_state` 排空 PP slab 池。
  - 未改 `cc/hir.h`、`cc/hir.c`、HIR 私有编码；未新增 `fixed_char_buf` / `raw_ptr_cast`；未碰 `FBLOCKS`、
    `SYM.FNS`、`rlx_mark2`、`PP.PMACROS` 等 realloc 增长对象；未新增函数符号对外契约。
- 扫描面自检（用 `tests/unsafe_block_lock.py` 的扫描器扫 scratch 两树的 `cc/`，仅作差分）：
  bas `unbounded 28 / fixed 153 / raw 137 = 318`；var **同为 28 / 153 / 137 = 318**（该数**不是**全仓 BASE-A2 基线，仅证明本补丁 0 新增）。

## 2. 已完成测量（真实读数）

### 2.1 `selfhost_heap`（配对：同路径长度立树 `tmp/g4-0/bas` vs `tmp/g4-0/var`）

| 项 | 基线 `bas` | 变体 `var` | 差（var − bas） |
|---|---:|---:|---:|
| PASS / FAIL | 17 / 0 | 17 / 0 | — |
| brk 峰值（绝对，tryte） | 31,083,733 | 31,040,425 | **−43,308** |
| 堆占用 `peak − base`（tryte） | 14,306,517 | 14,263,209 | **−43,308** |
| 占容量 50,266,112 | **28.461555%** | **28.375397%** | **−0.086157 点**（−0.3027%） |
| 相位 brk parsed/lowered/compiled/final | 31,083,733 恒定 | 31,040,425 恒定 | 全相位同降 |
| 固定点 `stage1 ≡ stage2` | true | **true** | — |
| 自编译输出 | 1,284,919 B，sha256 `064dc0ce…cfa136` | 1,286,731 B，sha256 `268adf9b…8635c7c` | +1,812 B |
| 自编译 VM 步数 | 60,382,454,407 | 61,113,831,140 | +731,373,733（+1.2112%） |
| VM wall | 1,209.95 s | 1,224.17 s | — |

参考（**非配对**，仅上下文）：主树当前缓存 master（key `4dab69814c526dac2542cf79`）峰值 31,101,607 → 占用 14,324,391 =
28.497114%，固定点 true，输出 1,284,919 B / `064dc0ce…`，它含路径形状差异，不可与 scratch 绝对横比。

### 2.2 `w41_streaming_memory`（lazy 默认口径；与 selfhost_heap 共用 master 缓存）

| 树 | 结果 | lowered→compiled 增长（阈值 1,594,323） | 峰值（≤45%） |
|---|---:|---:|---:|
| `bas` | 18 PASS / 0 FAIL | **0 tryte** | 28.46% |
| `var` | 18 PASS / 0 FAIL | **0 tryte** | **28.38%** |

### 2.3 C2 自编译步数（`tmp/g4-0/c2_measure.py`：宿主构建 stage0，VM 帽 75e9，毒化默认开）

| 树 | 结果 | 步数 | 产物 |
|---|---:|---:|---:|
| `bas` | ok（exit 0、halted=1） | **60,389,846,612** | 1,284,919 B |
| `var` | ok（exit 0、halted=1） | **61,117,421,973** | 1,286,731 B |
| 差 | — | **+727,575,361（+1.2048%）** | 70e9 余量 8,882,578,027（12.69%） |

（按 lead 时限要求，只测得毒化开；毒化关与毒化开销比本轮**未测**。）

### 2.4 `diffid`（候选 = 变体宿主编译器 + 变体 ASan/UBSan 编译器）

- 命令（按 `tools/diffid.py` 头注与 `tools/gate_fast.sh` 的调用惯例，**仅对本次进程**设 `ASAN_OPTIONS=detect_leaks=0`，未全局设置）：
  `ASAN_OPTIONS=detect_leaks=0 python3 tools/diffid.py tmp/g4-0/cc_host_var tmp/g4-0/cc_asan_var --jobs 8`
- 结果：**EXIT 0，差分恒等成立**：输入 **42** 例；基线接受 **41**（拒绝 `tests/corpus/declit_whitebox.c`）；目标文件相同 **41** /
  不同 **0**；最终链接接受 **4**、相同 **4** / 不同 **0**；ASan/UBSan 报错 **0**；自编译输入（最终链接）1,284,919 B
  sha256 `064dc0ce…` 基线 = 候选。
- 对照：不设该环境变量的第一遍为 EXIT 1，但 **45 条全部是 LeakSanitizer 泄漏汇总**
  （`AddressSanitizer: … byte(s) leaked in … allocation(s)`），无 UAF/越界/UB 报告，目标文件与链接层同样 41/0、4/0
  （日志 `tmp/g4-0/logs/diffid_var_asan_lsan_default.log`）；沿仓库既定口径，泄漏另由 LSan 台账管理。

### 2.5 宿主自编译交叉核对（非套件，快速语义旁证）

用当前 `build_host_cc()` 基线与变体宿主编译器分别编译主树 `cc/cc.c`：
- 两者均退出 0，产物均为 **6,472,466 B**，`cmp` 逐字节相同（`fns=1061 globs=116 strs=3634`）；
  变体宿主耗时 1m19.6s，基线 1m31.4s（并行噪声，仅记录）。

### 2.6 回归/约束核对

- `unsafe_block_lock` 扫描面（只扫 scratch 两树 `cc/`，差分）：见 §1，**0 新增**。
- 主树 `cc/`、`cpp/c/`：本任务未写入（工作区中 `tools/diffid.py` / `tools/gate_fast.sh` 的改动来自其它并行任务，不是本 M1 产物）。

## 3. A1 剖面（frag_gap / 洞分布 / ≥64KB 大请求 grew）：**未完成**

- 原因与现状：
  - 仓库自带 `tools/heap_phase_probe.py`、`tools/w51b_block_profile.py` 仍按 SPLIT-CC 前单文件锚点工作：
    注入 TOP `#include <stdarg.h>` 现命中 12 次、`main` 等锚点在 `cc/driver/cc_driver.c` 而非 `cc/cc.c`，直接跑必失败
    （实测 `anchor base count=0`）。
  - 已在 scratch 复制并适配为 unity 插桩工具：`tmp/g4-0/heap_phase_probe_split.py`、`tmp/g4-0/block_profile_split.py`，
    并合并成一次性工具 `tmp/g4-0/a1_profile_split.py`（大请求 `≥65536` 记录 + postasm `[A1] HOLES` 洞桶/总洞字节）；
    均已通过低步数 dry-run 建 stage 成功。
  - 本环境 VM 自编译一次约 **1,210 s**（见 §2.1 wall），适配工具首轮子进程 1,200 s 超时被杀；提高超时后
    `a1_profile_split.py` 在 bas/var 两树约 23:58 启动，单轮仍需约 20 分钟，超过约 10 分钟收口时限，
    在运行约 6.5 分钟时停止；**本报告落盘时未完成**（日志 `tmp/g4-0/logs/base_a1.log` / `var_a1.log` 为空，无读数）。
- 因此本报告**没有**本原型自己的 `frag_gap`、洞数、≥64KB `grew_sum` 读数；未用历史变体读数冒充，也未伪造。
- 证据目录：`tmp/g4-0/bas/tmp/heap_phase_g4a1/`、`tmp/g4-0/var/tmp/heap_phase_g4a1/`（被截止的适配运行；另有首轮
  超时的 `tmp/g4-0/bas/tmp/heap_phase_g4base/`、`w51b_block_profile_g4base/`），若任务继续可回收/重跑；
  工具 `tmp/g4-0/a1_profile_split.py`。

## 4. 风险与限制

1. **C2 代价**：+0.728e9 换 −0.086 点堆峰值，性价比与历史 G4-0b 结论一致；新增行必须继续计入 70e9 帽与斜率。
2. **A1 证据缺口**：无 `frag_gap`/洞/大请求 grew 的配对数据，不能判断大请求 grew 是否真正下降（历史教训：eager 口径
   ≥64KB grew 降幅可能主要来自门槛迁移，不能当总收益）。
3. **token 帽收紧**：`TOK_SEG_MAX*TOK_SEG_SIZE` = 373,248 token；本轮自编译未越帽，但若输入 token 数超过即硬报错；
   生产化前应评估是否调 `TOK_SEG_MAX`（显式常量变更、同步锁）。
4. **测试/锁同步未做**：`tok_selftest` 仍按 4096 硬编码；`selfhost_std_lock`（行数/账本/C23 子集）与
   `w41d_phase_arena` 未在 scratch 变体上重跑；`DIAG_ASM rounds` 未测（历史常规观察项）。
5. **PP 阶段 1 边界**：只替换 `PP.PP_OUT`，每逻辑行仍经 `ebuf` 局部 realloc，局部 `sub/exp/body` 未收口；
   未实现页级 `freearenas`/相邻合并（G4-4）；`pp_putc` 原 `realloc` 秒级路径仍在局部缓冲中。
6. **测量环境**：VM 吞吐约 50–60 MIPS（w41 log 1200s/次），与历史 114 MIPS 文档不可直接比 wall；堆/C2 为同环境配对比较。
7. **并发工作区**：同 worktree 有别的任务在改 `tools/`；本轮 diffid 使用当时工作树的 `tools/diffid.py`，其改动非本任务所为。

## 5. 下一步建议

1. 若继续 G4：完成 A1 剖面（单轮 ≥2,400s 超时；或先把两棵树的 profile 作为独占作业跑完），拿到 `frag_gap`/洞桶/
   ≥64KB `grew_sum` 的配对读数后，再按 T2.3（C2 ≤+0.3e9 且 `frag_gap` 降 ≥10% 或峰值降 ≥0.5 点）重新判定。
2. 若 A1 证实大收益：下一刀先压 C2（减少暂存 `ebuf` 与重复 slab 路径、评估只保留 token slab 的独立 RFC），
   再谈 P_FUNC/逐函数流式与 freearenas；否则维持 deferred，不把 scratch 补丁合入主线。
3. 生产化前必须同步：`TOK_SEG_SIZE` 相关测试/锁、`tok_selftest`、`selfhost_std_lock` 账本、C2 毒化开/关比、`DIAG_ASM rounds`、
   全量门禁；并清理/登记任何新增 unsafe 面（当前 scratch 计数为 0 新增）。

## 6. 复现命令与证据文件

```sh
# 变体树（主树未动）
cp -a cc tmp/g4-0/bas/ ; cp -a cc tmp/g4-0/var/   # 随后在 var/cc 上按 §1 手改；审阅补丁 = diff -ru tmp/g4-0/bas/cc tmp/g4-0/var/cc
diff -ru tmp/g4-0/bas/cc tmp/g4-0/var/cc > tmp/g4-0/prototype.patch
# selfhost_heap
python3 tests/selfhost_heap.py --src-root tmp/g4-0/bas --tag g4v
python3 tests/selfhost_heap.py --src-root tmp/g4-0/var --tag g4v
# w41 streaming memory（复用 master）
python3 tests/w41_streaming_memory.py --src-root tmp/g4-0/bas --tag g4v
python3 tests/w41_streaming_memory.py --src-root tmp/g4-0/var --tag g4v
# C2（毒化开）
python3 tmp/g4-0/c2_measure.py --src-root tmp/g4-0/bas --tag g4base
python3 tmp/g4-0/c2_measure.py --src-root tmp/g4-0/var --tag g4var
# diffid（进程局部关闭 LSan，非全局）
ASAN_OPTIONS=detect_leaks=0 python3 tools/diffid.py tmp/g4-0/cc_host_var tmp/g4-0/cc_asan_var --jobs 8
# A1（适配工具；完整跑需 ≥2400s 超时）
python3 tmp/g4-0/a1_profile_split.py --src-root tmp/g4-0/bas --tag g4a1 --big 65536 --steps 75000000000
python3 tmp/g4-0/a1_profile_split.py --src-root tmp/g4-0/var --tag g4a1 --big 65536 --steps 75000000000
```

证据：
- 日志：`tmp/g4-0/logs/{base_heap,var_heap,base_w41_streaming,var_w41_streaming,base_c2,var_c2,diffid_var}.log`、
  `diffid_var_asan_lsan_default.log`、`base_a1.log`/`var_a1.log`（空：未完成）。
- master：`tmp/selfhost_master/0bcc03e8bd87af0b37a64903/result.json`（bas）、
  `tmp/selfhost_master/56af6516bfa8b36677d16b29/result.json`（var）。
- 补丁与工具：`tmp/g4-0/prototype.patch`、`tmp/g4-0/c2_measure.py`、`tmp/g4-0/a1_profile_split.py`、
  `tmp/g4-0/heap_phase_probe_split.py`、`tmp/g4-0/block_profile_split.py`。
- 宿主/ASan 候选二进制：`tmp/g4-0/cc_host_var`、`tmp/g4-0/cc_asan_var`。
