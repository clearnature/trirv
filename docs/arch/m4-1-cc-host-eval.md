# M4-1 最小 `cc_host` 提前评估（C1，只读，2026-12-24）

状态：**只读评估，未改代码**。输入：`docs/arch/architecture-blueprint-2026-12-24.md` §2/§5、`docs/ADR-58-GATE-SCALE-STRATEGY.md`、`tests/_build_cache.py`、本日 `fast` 运行日志（`tmp/w52_probe/b2_commit.log`）。

## 1. 事实核对：宿主交叉编译已是现状

- `tests/_build_cache.py:build_host_cc()` 已用宿主 `clang/gcc -std=gnu11 -O2 -I cpp/c/port_host` 原生编译 `cc/cc.c`（unity 单 TU）为宿主编译器二进制，输出 `.trvo` 交 VM 执行；`build_mode`/`cc_build_key` 做内容寻址缓存，`sync_cc_bin` 把 `cc/bin/trirv_cc` 绑定到当前源码。`ADR-58` 第 2 步明确写「**已是现状，无需改造**」。
- 因而「新造一个宿主原生交叉编译器」不是缺口；真正未做的是：**宿主构建的 `trirv_cc` 与 VM guest 自举编译器在系统边界矩阵上的逐字节恒等契约**（host 64 位 `sizeof(long)`/字节序/有符号移位/`__int128` vs guest 45-trit 算术），以及把这套路径形式化为 Tier 0 工具链入口。
- 现有证据只覆盖部分等价：`cc_deep` 的 host-build vs stage1-guest-build 恒等（有限形态）、`selfhost_l3` stage1≡stage2（guest 链固定点）、`diffid` baseline vs candidate（两侧都是 host 编译器）。**尚无**宽位宽/符号/端序/边界常量/浮点等系统矩阵同时比较 host 编译器与 guest 编译器产物。

## 2. 目标对表：`cc_host` 本身不是 501s → 30s 的解药

本日 `fast` 实测（281 套 wall **509.8s**，四 worker；套件耗时合计 1,955.8s，平均并发 3.84×）与主要耗时：

| 套件 | 耗时 | 主要成本 |
|---|---:|---|
| `cc_deep.py` | 242.75s | 构 stage1 guest 编译器 + 宿主/VM guest 双侧深源编译（含 40e9 步级 VM 执行） |
| `cc_fcompound.py` | 114.59s | 27 个形态矩阵 × 宿主 gcc 对照 + 多轮 VM 运行 |
| `hir_general_c.py` | 101.90s | 116 输入 / 2,423 函数，两轨编译 + golden/字节比较 |
| `selfhost_std_lock.py` | 100.63s | 宿主静态锁 + 源码/账本/可执行链检查 |
| `cc_decl_mix.py` | 61.54s | 多形态编译/VM 对照 |
| `cpp_mode0_golden.py` | 59.57s | 多基红锁 + 构建/运行 |
| `lex_escape.py`、`cc_big_const_mul.py`、`adr40_fetch_hole.py`、S19–S26 系列等 | 37–49s/套 | 大量 VM 执行与逐例宿主对照 |

结论：这些时间花在 **VM 解释执行、stage1 guest 编译器构建、每套独立重复编译与宿主对照**；宿主编译器调用本身已很快。仅新增/重命名 `cc_host` 不会显著降低这 281 套耗时；Blueprint 的「Tier 0 ≤30s」必须靠 **Tier 0 成员表收窄 + 结果/产物缓存**（或把 VM 执行改成宿主原生执行语义，后者是更大工程且正撞「64 位宿主 vs 45-trit」墙）。

## 3. 最小可行 M4-1 切片（建议，不立即开工）

1. **M4-1a 契约与矩阵**（约 0.5–1.5 天）：不新造编译器；固定 `cc_host = build_host_cc()` 规范产物，新增 `tests/cc_host_matrix.py`，用固定输入矩阵比较「宿主 `trirv_cc` 编译」与「VM 中 guest stage1 编译」的 `.trvo`/退出码/诊断（含 `sizeof` 各整数类型、无符号/有符号边界、`char` 符号、移位、常量折叠、浮点 TF45 字面量、结构布局/大端写码器、`__int128` 宿主差异）；失败项归因为 host/guest 语义差，不先改锁阈值。恒等成立后才有资格谈 Tier 0。
2. **M4-1b Tier 0 运行器**：从 `run_all_tests.py` 拆出 Tier 0 成员表（只选宿主路径可判定的快速锁，不混 VM 深度套件），内容寻址结果缓存；实测目标 ≤30s。此步必须先做时间分解与成员表评审，不能把现有 281 套整包硬改名 Tier 0。
3. **暂不做**：把 VM 目标语义改写成宿主原生执行器（高复杂度、与 W5.2/W5.3 主线争资源）；在 M4-1a 矩阵出现实际差异前，不声称「宿主/guest 已逐字节等价」。

## 4. 对 W5.2 的决策建议

- **不因为 M4-1 暂停 W5.2 主线**（B3–B6 仍在窗口内，且 W5.2 本身是共享词法/诊断层）。
- 采纳 M4-1a 作为 B3 之后可并行的小批（不改 `cc/cc.c` 语义、只加测试/契约），把 host/guest 等价证据补成矩阵；等 W5.2 完成、SPLIT-CC 拆分前再评估 M4-1b Tier 0 成员表。
- 当前 gate 继续沿用：`pre-commit --fast` 281 套、里程碑/pre-push 全量；不为 30s 目标提前做未定义成员表的重构。
