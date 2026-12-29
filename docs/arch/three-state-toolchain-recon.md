# 三态工具链 + Tier 门禁只读盘点（L1a，2026-12-27）

状态：**只读盘点完成，未改任何代码/测试/工具**；本页是唯一新增文件。基线：当前 worktree
HEAD `8706470`（`perf(diffid): --jobs 并行化`，`git status` 干净）。依据：
[`architecture-blueprint-2026-12-24.md`](architecture-blueprint-2026-12-24.md) §2/§5、
[`hard-gates.md`](../hard-gates.md)「门禁使用口径」、[`m4-1-cc-host-eval.md`](m4-1-cc-host-eval.md)、
[`m4-1a-matrix.md`](m4-1a-matrix.md)、[`m4-1b-tier0-recon.md`](m4-1b-tier0-recon.md)、
[`g1-cache-semantics-audit.md`](g1-cache-semantics-audit.md)、
[`w53-t5-cold-cache-result.md`](w53-t5-cold-cache-result.md) 与仓内现有日志。
**耗时数字均引用已落盘日志/报告，本次未重跑**（除只读审码与只读统计外）。

## 0. 结论摘要

| 面 | 一句话现状 | 证据锚点 |
|---|---|---|
| M1 宿主交叉（`cc_host`） | **宿主原生编译已是现状**，不存在单独的“新造 `cc_host` 编译器”；`build_host_cc()` 用宿主 clang/gcc 编 unity `cc/cc.c` 得 `trirv_cc` | `tests/_build_cache.py:231-368`；`docs/arch/m4-1-cc-host-eval.md` §1 |
| M4-1a 字节恒等矩阵 | **已落地**：`tests/cc_host_matrix.py` 14 输入（11 正例 + 3 负例），本轮全量日志 15 PASS / 0 FAIL、7.44s | 全量日志 `tmp/full-gate-after-t1.log`；本页 §2.1 |
| M2 VM 自举 | 已存在共享自举 master（L3/heap/`w41_streaming_memory` 复用），冷缓存并发实测通过；`TRV_L3_HERMETIC` 默认关 | `tests/_selfhost_master.py`；`docs/arch/w53-t5-cold-cache-result.md` |
| M3 增量缓存 | 已有**内容寻址二进制缓存**（`build_host_cc`/`build_unified_driver`）与 **`.trvo` 内容键缓存**（`ensure_trvo`）；**无内容寻址 `.o` 缓存**；**无 PCH**；无通用套件结果缓存 | `tests/_build_cache.py:231-458`；`tests/run_all_tests.py`；本页 §2.4 |
| Tier 0 | **最小实现已落盘**（`e4b76df`，`TIER0_SCRIPTS` 14 套 + `--tier 0`），报告读数 14/0 PASS、6.4s（wall 6.58s）；未接入 pre-commit，无“漏成员必红”自证 | `tests/run_all_tests.py:493-512,600-601,640-641`；`docs/arch/m4-1b-tier0-recon.md` §4 |
| Tier 1 / Tier 2 | **已建（2026-12-27，L1a-4/5）**：`--tier 1` = 全集 − 9 项显式排除集（302 套，warm 实测 302/0、109.7s，冷缓存落 2–5min 带）；`--tier 2` = 全集（单真源，等价 `TRV_GATE_FULL=1 ci_local.sh` + EXCLUSIVE 串行尾）；排除集每项带理由 | `tests/run_all_tests.py`（`TIER1_SCRIPTS`/`TIER1_EXCLUDED`/`--tier` choices）；`tests/tier0_lock.py`（三层契约 + `--red`） |
| `gate_fast` 快车道 | `--quick` 16s / 默认 304s / `--full` 302s；与 `--tier 0` 是**两套不同入口**，且未写入 hard-gates 三档表 | `tmp/t1_gate_quick.log`、`tmp/t1_gate_default.log`、`tmp/t1_gate_full.log`；`tools/gate_fast.sh` |
| 全量回归 | 当前日志 **309 套 / 898.9s / 309 PASS / 0 FAIL**（另 `tmp/full-gate-lsan.log` 309/935.7s）；hard-gates 正文仍写 299 套 | `tmp/full-gate-after-t1.log:321`；`docs/hard-gates.md:17` |

**最重要的三个发现**：
1. **文档与代码冲突**：`hard-gates.md:21` 与 `ADR-58:85` 仍写“Tier 0/1/2 待建”，但 Tier 0 最小实现
   已在 `e4b76df` 入库；蓝图 §5 仍以“M4-1 `cc_host` 前置、Tier 0 待建”表述。
2. **Tier 0 只是“有入口”，还不是“有自证/已接线”的门禁**：没有成员漏纳检测，pre-commit 仍走
   `ci_local.sh --fast`；同时 `gate_fast --quick` 与 `--tier 0` 两套 ≤30s 口径并存。
3. **缓存缺口明确**：`.trvo`/二进制是内容寻址，但 `.o` 不做内容寻址缓存（`build_unified_driver`
   的 `.objdir` 每次销毁重编）、全仓无 PCH、`compile_env_key()` 已退化为常量（输出型环境开关不进
   `.trvo` 缓存键），VM 二进制重建仍按 mtime 判新旧。

## 1. 现状总表（按蓝图 §5 验收项）

| # | 项目 | 现状 | 完成度 | 证据 |
|---|---|---|---|---|
| 1 | 宿主 `cc_host` | 宿主交叉为现状能力；无独立 `cc_host` 产物名，规范构建 = `build_host_cc()` 返回 `tmp/build_cache/trirv_cc-<key>` | 能力已有；**不是独立新编译器** | `tests/_build_cache.py:333-368`；`m4-1-cc-host-eval.md` §1 |
| 2 | `cc_host` 与 VM 输出字节一致 | 固定 14 输入矩阵（11 正例 `.trvo` 逐字节 + 3 负例 rc/诊断一致，诊断剥离 VM 脚注）；覆盖 sizeof/45-trit 边界/char 符号/移位/常量折叠/TF40/布局/重定位/控制流 | **有限矩阵已绿**；非全语义证明 | `tests/cc_host_matrix.py`；`m4-1a-matrix.md`；`tmp/full-gate-after-t1.log`（7.44s PASS） |
| 3 | Tier 0 ≤30s | 14 套静态/契约锁，`--tier 0`；报告 6.4s / 14 PASS；成员全部 `slow=False`（只读核对） | **最小入口已落**；未接线、无漏成员自证 | `tests/run_all_tests.py:493-512`；`m4-1b-tier0-recon.md` §4 |
| 4 | Tier 1 2–5min | 无成员表、无 `--tier 1` | **未建** | `tests/run_all_tests.py:600` `choices=(0,)` |
| 5 | Tier 2 独占串行 | 仅 `TRV_GATE_FULL=1 sh tools/ci_local.sh` 全量；默认 `JOBS=16`，仅 `w41_streaming_memory.py`/`w41d_phase_arena.py` 为 EXCLUSIVE 串行尾 | **未建 `--tier 2`；“独占串行”仅指串行尾** | `tools/ci_local.sh:7-16`；`tests/run_all_tests.py:670-692`；`tmp/full-gate-after-t1.log`（JOBS=16，309/0 898.9s） |
| 6 | `gate_fast` 三档 | `--quick` 16s（跳过 diffid/heap/构建）；默认 304s（含 heap，仅 master warm 时）；`--full` 302s（强制 heap）；退出码任一红非 0 | **已实现但独立于 Tier 表** | `tools/gate_fast.sh:1-14,47-54,90-103,126-129`；`tmp/t1_gate_*.log` |
| 7 | 内容寻址 `.o` 缓存 | 无。`build_unified_driver` 逐文件编出 `.objdir/*.o` 后删目录；缓存只落最终二进制 | **缺口** | `tests/_build_cache.py:268-331`（`trirv-unified-<key>.objdir`） |
| 8 | PCH | 无。`cc/ cpp/ tests/ tools/ docs/` 检索 `PCH/pch/precompiled/.gch/.pch` 无相关实现（仅 `capchild` 等误命中） | **缺口** | 只读检索；本页 §2.4 |
| 9 | 结果级缓存 | 无通用套件结果缓存；仅 `tmp/selfhost_master/<key>/result.json` 供 3 个重套件共享 | 部分（自举专用） | `tests/_selfhost_master.py`；`docs/arch/w53-t5-cold-cache-result.md` |
| 10 | 缓存环境键 | `compile_env_key()` 返回常量 `sha256("TRV_CPP_IR=removed\n")`；输出相关开关（`TRV_FORMAT/TRV_COMPACT/TRV_PEEP/TRV_VERIFY/...`）均不在 `.trvo` 键内 | **遗留风险（G1-1）** | `tests/_build_cache.py:244-248`；`docs/arch/g1-cache-semantics-audit.md` §2 |
| 11 | VM 二进制新旧 | `trirv_vm` / `trirv_vm_fast` 仍按 `vm.c`、`float.h` mtime 重建，不是内容哈希 | **遗留风险（G1-2）** | `tests/run_all_tests.py:93-120`；`g1-cache-semantics-audit.md` §2 |

## 2. 逐项证据

### 2.1 M1：宿主 `cc_host` 与 M4-1a 矩阵

- **宿主交叉已是现状**：`tests/_build_cache.py:333` `build_host_cc()` 用
  `HOSTCC -std=gnu11 -O2 ... -o trirv_cc cc/cc.c`（unity 单 TU）；键 `cc_build_key()`（:231-241）
  对 `unity_deps(CCSRC)` 闭包内容 + `SHARED_SRCS` + `HOSTCC` 版本首行 + `host_extra()` 做 sha256 前 20 位。
  `sync_cc_bin()`（:401）按内容把 `cc/bin/trirv_cc` 绑定到规范构建，不看 mtime。
- **M4-1a 矩阵**：`tests/cc_host_matrix.py` 的 `CASES` 为 14 个输入（11 正例 + 3 负例），
  `REQUIRED_CATS` 10 类；比较器：
  - 正例：`rc_host == rc_guest == 0` 且 `.trvo` 逐字节相同（报告首个差异偏移）；
  - 负例：`rc_host == rc_guest != 0`、两侧产物存在性一致、剥离 `[TriRV C VM]` 脚注后诊断逐字相同。
  - 侧别：`D.build_stage0(d)`（`tests/cc_deep.py:43-61`）→ `build_host_cc()` 得宿主 `trirv_cc`，
    并以宿主 `cc` 编出 `stage1.trv`，在 VM 中运行。
  - 证据：落地记录 `m4-1a-matrix.md` §三（15 PASS / 0 FAIL，2.63s；`--red` 8 PASS）；
    当前全量日志 `tmp/full-gate-after-t1.log` 中该套件 **PASS，7.44s**。
- **边界**：矩阵证明的是 14 个固定输入上的字节恒等，不是“宿主/guest 任意输入已等价”；
  矩阵自身带 `--red`（单字节差/rc 差/诊断差/负例被接受/缺类别/VM 脚注归一化）与类别覆盖检查。
  该矩阵会构建并运行 guest `stage1`（VM），按 Tier 0“不调用 guest VM”的成员纪律**不应**纳入 Tier 0，
  现状也确实只在 fast/full 套件中。

### 2.2 Tier 0/1/2

- **Tier 0 成员表**：`tests/run_all_tests.py:493-512` `TIER0_SCRIPTS` 14 项：
  `gate_impact`、`cc_hir_spec_lock`、`cc_hir_verify_lock`、`cc_hir_f4_lock`、
  `hir_backend_purity_lock`、`slot_walk_merge_lock`、`unsafe_block_lock`、
  `hir_ast_boundary_lock`、`musl_boundary_lock`、`cc_ownership_lock`、`test_script_paths`、
  `w53_g3_entry_lock`、`emitf_text_lock`、`hir_pass_gate_lock`。
  import 时只校验“成员都已注册于 `SUITES`”（:509-511），**未机检 `slow=False`**；只读核对 14 项目前均为
  `False`。运行器 `--tier` 的 `choices=(0,)`（:600）；`--tier 0` 过滤（:640-641）。
- **实测/报告读数**：`m4-1b-tier0-recon.md` §4 记为
  `python3 tests/run_all_tests.py --tier 0 --jobs 4` → 14/0 PASS，6.4s（wall 6.58s，≤30s）。
  本次只读核对代码状态，未重跑。
- **未做**（`m4-1b-tier0-recon.md` §4 明列）：Tier 1/2 成员表与 `--tier 1/2`、内容寻址结果缓存、
  Tier 0 成员全覆盖自证；上表 14 项为首版。
- **Tier 1/Tier 2**：无任何 `--tier 1/2` 分支。`EXCLUSIVE = {"w41_streaming_memory.py",
  "w41d_phase_arena.py"}`（`run_all_tests.py:670`）在并行批结束后逐个串行执行（:686-692）。
  **全量并非整体独占串行**：`ci_local.sh:7` 默认 `JOBS=16`，日志 `tmp/full-gate-after-t1.log` 头为
  `JOBS=16`，只有两个 EXCLUSIVE 套件串行尾。
- **`gate_fast.sh` 三档**（`tools/gate_fast.sh`）：
  - `--quick`：跳过构建、diffid、heap，只跑 ①②⑤⑥；日志 `tmp/t1_gate_quick.log` 合计 **16 秒**；
  - 默认：跑 ①②③⑤⑥ + ④heap（仅 `master_warm()` 为真时，否则打印跳过）；
    日志 `tmp/t1_gate_default.log` 合计 **304 秒**；
  - `--full`：①②③④⑤⑥（强制 heap），日志 `tmp/t1_gate_full.log` 合计 **302 秒**；
  - 退出码：任一子项红 `bad=1` → `exit 7`（`gate_fast.sh:126-129`）；diffid 已改为独立退出码
    （`tools/diffid.py`，不再只看汇总行）。

### 2.3 全量 / ci_local / 钩子

- `tools/ci_local.sh:12-16`：`TRV_GATE_FULL=1` → `run_all_tests.py --jobs "$JOBS"`（全量，含 slow）；
  否则 `--fast`（跳过 slow，含 `lsan_audit`）。`JOBS=${TRV_GATE_JOBS:-16}`。
- `.githooks/pre-commit`：单测试脚本变更走 `gate_impact --classify` → `--only <script>`；
  其余代码/工具面回退 `sh tools/ci_local.sh --fast`；纯文档跳过。**未接 `--tier 0`，也未接
  `gate_fast.sh`**。
- `.githooks/pre-push`：默认只提示不跑全量；`TRV_GATE_FULL=1`/`TRV_GATE_FORCE=1` 时手跑全量并写
  `tmp/push-full-<时间>.log`。
- 现有日志读数：
  - `tmp/t1_gate_quick.log`（2026-12-26 23:47）：`== 快车道（quick）合计 16 秒`；
  - `tmp/t1_gate_default.log`（2026-12-27 00:42）：`== 快车道（default）合计 304 秒`；
  - `tmp/t1_gate_full.log`（2026-12-27 00:47）：`== 快车道（full）合计 302 秒`；
  - `tmp/full-gate-after-t1.log`（2026-12-27 01:03）：
    `合计 309 套，用时 898.9s：PASS 309，FAIL 0，XFAIL 0，XPASS 0，TIMEOUT 0，MISS 0`；
  - `tmp/full-gate-lsan.log`：309 套 / 935.7s 全 PASS（另一轮全量，佐证套数）。
- 历史参考：`w53-t5-cold-cache-result.md` 冷缓存全量 308/0、1017.2s；暖缓存对照 308/0、593.9s；
  `w53-closeout.md` 记 312/0、1576.1s（不同时刻套数不同）。**套数随套件增删漂移，硬编码数字会过期**。

### 2.4 内容寻址 `.o` 缓存 / PCH / 增量缓存

**已有**：
1. **宿主/驱动二进制内容寻址**：
   - `build_host_cc()`：键 = unity 闭包内容 + `SHARED_SRCS` + `HOSTCC` + 版本 + flags；
     产物 `tmp/build_cache/trirv_cc-<key>`；命中直接返回（`_build_cache.py:333-368`）。
   - `build_unified_driver()`：键 = `unity_deps(CCSRC)` + `cpp/c/**/*.{c,h}` + `tools/trirv_driver.c`
     + `HOSTCC` + 版本 + flags（`unified_build_key`，:251-266）；产物
     `tmp/build_cache/trirv-unified-<key>`（:268-331）。`build_cport()`/`build_cxx_driver()` 复用同一
     构建结果做薄别名（:175-219）。
2. **`.trvo` 内容键缓存**：`ensure_trvo()`（:417-458）键 = `cc_build_key()` + `compile_env_key()`
   + 源内容 + 所有 `-I` 目录下全部文件内容 + 其余 flags；`<out>.key` 命中即返回。用于运行库单元等。
3. **自举共享 master**：`tests/_selfhost_master.py` 用 `key_of()` 算内容键，
   `tmp/selfhost_master/<key>/result.json` + flock，供 L3/heap/`w41_streaming_memory` 复用。

**缺口**：
1. **无内容寻址 `.o` 缓存**：`build_unified_driver()` 把 `cpp/c/*.c` 逐文件 `-c` 编到
   `trirv-unified-<key>.objdir/*.o`，链接后 `shutil.rmtree(d)`（:282、:329）。同一 key 二次命中
   直接复用最终二进制；但一旦 key 变化（如任一源文件改动），全部 `.o` 重编，无处复用未变单元的 `.o`。
   `build_host_cc()` 是 unity 单 TU，本身不产生可复用 `.o`。
2. **无 PCH**：全仓未发现 precompiled header 机制；`cc/cc.c` 为 unity 单 TU，`cpp/c` 多文件驱动
   每次按 key 全量编译。是否需要 PCH 属**待核实**（需先测实际编译耗时占比，不能先假定收益）。
3. **无通用套件结果缓存**：除自举 master 外，`run_all_tests.py` 不缓存套件结果；`--jobs` 并发
   每个套件仍实际执行。`m4-1b` 将“内容寻址结果缓存”列为未做。
4. **环境键缺口（G1-1 仍在）**：`compile_env_key()` 现为一个常量（`TRV_CPP_IR` 已退役），
   而编译器源码仍读取会影响产物的开关：`TRV_PEEP`、`TRV_FORMAT`、`TRV_COMPACT`、`TRV_MAP`、
   `TRV_VERIFY`、`TRV_UNRESOLVED`、`TRV_ASM_UNKNOWN` 等（`cc/driver/cc_driver.c`、
   `cc/cg/trirv_isa.h`、`cc/cg/be_obj_write.c`、`cc/cg/be_cg_record_emit.c` 等）。
   `ensure_trvo` 键不区分这些开关，若调用环境带这些变量可能命中旧 `.trvo`。
   本次**未逐一重审** 25 处 `ensure_trvo` 调用点（只读统计）；`g1-cache-semantics-audit.md` §2 记录
   正常门禁环境未观察到复用错缓存，风险仍成立。
5. **VM 二进制按 mtime（G1-2 仍在）**：`run_all_tests.py:93-120` 对 `trirv_vm`、`trirv_vm_fast`
   只比较 `vm.c`/`float.h` mtime；未用内容哈希，与 `trirv_cc` 内容绑定不对称。

## 3. 与蓝图 / hard-gates 口径冲突清单

| # | 文档表述 | 仓库现状 | 证据 | 建议 |
|---|---|---|---|---|
| C1 | `hard-gates.md:21`：Tier 0=待建（前置 M4-1 `cc_host`），Tier 1/2 成员表与 `--tier` 运行器待建 | Tier 0 最小实现已在 `e4b76df` 入库：14 套 + `--tier 0`，报告 6.4s；Tier 1/2 确实未建 | `tests/run_all_tests.py:493-512`；`m4-1b-tier0-recon.md` §4 | docs-only 同步：改为“Tier 0 最小首版已落（未接线/无自证）；Tier 1/2 待建” |
| C2 | `docs/ADR-58-GATE-SCALE-STRATEGY.md:85`：Tier 0/1/2 运行器与成员表待建 | 同上 | 同上 | 与 C1 同批同步 |
| C3 | 蓝图 §5 行 106：Tier 0 内容可机检（**待建，前置 M4-1 `cc_host`**） | 宿主交叉能力早已存在（`build_host_cc`）；M4-1a 矩阵已落；Tier 0 最小入口已落 | `m4-1-cc-host-eval.md` §1；`m4-1a-matrix.md`；`m4-1b-tier0-recon.md` §4 | 同步蓝图状态，以免按“缺 `cc_host`”重复排期 |
| C4 | `hard-gates.md:17`：全量 **299 套**；命令说明写 `--jobs 4` | 当前全量日志 309 套；`ci_local.sh` 默认 `JOBS=16`，日志 `JOBS=16` | `tmp/full-gate-after-t1.log`；`tools/ci_local.sh:7` | 套数/并发不在文档硬编码，或每次同步；明确 `--jobs 4` 只是旧示例还是要求 |
| C5 | `hard-gates.md:17` 称“独占串行全量” | 当前全量为 16 路并行，仅 2 个 EXCLUSIVE 套件串行尾；真正的 `--tier 2` 运行器未建 | `run_all_tests.py:670-692`；`tmp/full-gate-after-t1.log` 头 `JOBS=16` | 口径改为“并行全量 + EXCLUSIVE 串行尾”，或建 `--tier 2` 时再定义独占串行 |
| C6 | 官方三档表（hard-gates）只列 pre-commit / pre-push / 里程碑全量，未提 `tools/gate_fast.sh` 三档 | 存在独立的 `gate_fast.sh --quick/默认/--full`（16s/304s/302s），未接任何钩子 | `tools/gate_fast.sh`；`tmp/t1_gate_*.log` | 明确 `gate_fast` 与 `Tier 0/1/2` 的关系，避免“两套快车道”口径漂移 |
| C7 | `m4-1b-tier0-recon.md` 记 308 套、`w53-closeout.md` 记 312 套、hard-gates 记 299 套、当前日志 309 套 | 套数随提交变动；文档数字已多次过期 | 各文档与日志 | 文档统一引用“最近日志 + 套数由运行输出为准”，避免把套数当常量 |

## 4. 风险

1. **口径漂移风险（高，文档层）**：Tier 0 已落但三处文档仍写待建，且全量套数/并发/“独占串行”描述与
   实际不符；下一位执行者可能重复立项或按错误并发/套数验收。
2. **Tier 0 漏成员风险（中）**：`TIER0_SCRIPTS` 只校验“已注册”，不校验 `slow=False`、不校验
   成员是否走 VM、没有任何“新增静态锁未入表即红”的机制；无全成员覆盖自证（m4-1b 已列未做）。
   同时未接 pre-commit，日常门禁实际不跑 Tier 0 成员表（而是 `ci_local --fast`），Tier 0 存在感仅手跑。
3. **双快车道（中）**：`gate_fast --quick`（16s，含 `cc_type_unit`/`type_coverage`/`cc_vmt_param` +
   3 锁）与 `--tier 0`（14 套静态锁，6.4s）成员、实现、目标重叠但不相同；两者目标都标 ≤30s，
   容易各自演化、互相覆盖不全。
4. **缓存正确性风险（中）**：`ensure_trvo` 对输出型环境开关不敏感（G1-1），且当前
   `compile_env_key()` 为常量；若用户/测试环境设置 `TRV_FORMAT/TRV_COMPACT/TRV_PEEP/TRV_VERIFY`
   等再走 `ensure_trvo`，可能复用不同口径的旧 `.trvo`。本次未重扫全部调用点，属**待核实**范围。
5. **VM 陈旧风险（低）**：`trirv_vm`/`trirv_vm_fast` mtime 判定可被伪造或被旧 mtime 误导（G1-2）。
6. **构建缓存粒度风险（低-中）**：`.o` 不缓存、无 PCH；`cpp/c` 驱动任一源变动全量重编。当前未见
   由此引发超时或假红的直接证据（本次未测），但属于蓝图 §5 明列缺口，需实测收益后再决定投入。
7. **Tier 1 缺位（中）**：蓝图要求 Tier 1 2–5 分钟，但当前只有 ≤30s 的 Tier 0 最小版与 ~900s 的
   全量；中档回归只能跑 `gate_fast`（约 5 分钟）或全量，二者都不是正式 Tier 1。
8. **全量成本与并发**：全量 898.9s 仍主要被 VM 自举/重套件占据（m4-1b 的最长 20 套全为 VM/自举/矩阵），
   靠调并发或内容缓存难以降到 2–5 分钟；Tier 1 必须靠成员表筛选而非全量压缩。

## 5. 建议原子任务拆分（仅建议，本次未实施）

> 原则：只读盘点不夹带改动；下列任务均需另行授权/评审，每项独立可验收。

| ID | 任务 | 依赖 | 建议写面 | 验收标准 |
|---|---|---|---|---|
| L1a-1 | **文档口径同步（docs-only）**：更新 `hard-gates.md`、`ADR-58`、蓝图 §5 的 Tier 状态；全量套数/并发/“独占串行”表述与实际一致；界定 `gate_fast` 与 Tier 的关系 | 本报告 | `docs/hard-gates.md`、`docs/ADR-58-...md`、`docs/arch/architecture-blueprint-...md`（或后续更新版） | 文档与 `run_all_tests.py`/`ci_local.sh`/`gate_fast.sh` 当前行为逐条对齐；无代码改动；引用当前日志 |
| L1a-2 | **Tier 0 契约自证**：补一条机检/红锁：`TIER0_SCRIPTS` 每项已注册且 `slow=False`；注入“漏纳一个成员”或“把 slow 套件塞入表”必红；明确成员不得走 guest VM 的检测口径（如静态扫描或人工登记+测试） | L1a-1 可选 | `tests/run_all_tests.py`、`tests/tier0_lock.py`、`tests/run_all_tests.py` 注册表 | 正常 14/14 PASS；`--red` 至少覆盖：未注册成员、slow 成员、漏成员；冷缓存 `--tier 0` 实测 ≤30s、0 FAIL/TIMEOUT |
| L1a-3 | **决定 Tier 0 接线**：评审是否把 pre-commit 的 `--fast` 在合适变更面下沉为 `--tier 0`（或明确不接），并同步 hard-gates/钩子 | L1a-2 | `.githooks/pre-commit`、`docs/hard-gates.md` | 决策落文；若接入，单文档/单测试脚本等场景仍保持原有分流；不引入假绿 |
| L1a-4 | **Tier 1 成员表与 `--tier 1`**：按已测套件耗时筛出 2–5 分钟中等回归集（不含最深 VM 自举/矩阵或择一），单源成员表；新增 `--tier 1` | L1a-2 的成员机制 | `tests/run_all_tests.py`、`tests/tier_members.py`（若采用）、docs | `--tier 1` 实测 wall 2–5min、0 FAIL/TIMEOUT；不改变 `--fast`/全量既有集合与语义；套件数/命中可审计 |
| L1a-5 | **Tier 2 运行器与口径**：新增 `--tier 2`（等价全量 + EXCLUSIVE 串行尾或明确的独占串行策略）；修正“独占串行全量”文案；提供 `--tier 2` 与 `TRV_GATE_FULL=1 ci_local.sh` 等价性证据 | L1a-4 | `tests/run_all_tests.py`、`tools/ci_local.sh`、`docs/hard-gates.md` | `--tier 2` 成员集 == 全量；0 FAIL/TIMEOUT；实测记录日志；并发度与文案一致 |
| L1a-6 | **内容寻址 `.o` 缓存（先测量后实施）**：先剖面 `build_unified_driver` 各 `cpp/c` `.o` 编译耗时与 key 失效率；若收益成立，给 `tmp/build_cache/` 增按（源内容闭包 + flags + HOSTCC 版本）寻址的 `.o` 缓存并对齐锁/清理策略 | 需先做耗时实测 | `tests/_build_cache.py`、相关测试 | 缓存命中/未命中产物逐字节相同；冷/热实测对比有记录；不跨 flags/编译器复用；`test_script_paths` 与锁绿 |
| L1a-7 | **PCH 评估（仅评估，不预设实施）**：量化头文件/编译耗时占比；若 PCH 无明确收益则记录“不实施”结论 | 可与 L1a-6 合并测量 | docs 报告 | 以实测数据定论；不因蓝图列出而硬造 PCH |
| L1a-8 | **环境键硬化（G1-1）**：把输出型环境开关纳入 `.trvo` 缓存键，或在 `ensure_trvo` 显式拒绝未知输出开关；补 `--red` 键区分测试 | 无（独立小批） | `tests/_build_cache.py`、相关测试 | 设置任一输出型开关时键必不同；`--red` 命中；现有门禁不回归 |
| L1a-9 | **VM 内容绑定（G1-2）**：`trirv_vm`/`trirv_vm_fast` 重建改为按 `vm.c`/`float.h` 内容哈希（复用内容绑定模式），不只看 mtime | 无（独立小批） | `tests/run_all_tests.py` | 伪造 mtime/旧产物场景被识别并重建；内容相同不重建；套件无回归 |

**建议优先级**：L1a-1（口径同步，docs-only，最低成本）→ L1a-2（Tier 0 自证）→ L1a-4/L1a-5（Tier 1/2
设计与运行器）→ L1a-8/L1a-9（缓存正确性）→ L1a-6/7（先测收益再决定 `.o` 缓存/PCH）。

## 6. 本次未核实 / 边界

## 7. 落地补记（2026-12-27，本报告建议的执行情况）

- **L1a-1 文档口径同步**：已落（`b7d9ab1`）。
- **L1a-2 Tier 0 契约自证**：已落（`169ccf5`，`tests/tier0_lock.py`；本批扩展为三层契约）。
- **L1a-8 环境键硬化（G1-1）**：已落——`compile_env_key()` 白名单化（TRV_PEEP/TRV_COMPACT/TRV_FORMAT/TRV_VERIFY 入键，默认归一；退役开关与诊断面不入键并对账留痕），`tests/g1_cache_lock.py` E 组 + `--red`。
- **L1a-9 VM 内容绑定（G1-2）**：已落——`trirv_vm`/`trirv_vm_fast` 重建判据改内容键（源+头+宿主编译器+flags），stamp 原子写、二进制原子落位；`tests/g1_cache_lock.py` F 组 + `--red`。
  `audit_canonical` 空洞读疑点同源确认：其 `patch_first_data_byte` 为非原子 `open("wb")` 截断写——并发读空洞症状相符，原子写实践已就位，暂不单独立项。
- **L1a-4/L1a-5 Tier 1/2**：已落（见 §0 表更新）；`--tier 2` 与 ci_local 全量单真源，清单逐行一致。
- **L1a-6/7**：先剖面后决策（未实施，维持原建议）。
- **L1a-3**：按 D7 暂缓，待三层映射统一设计。

## 9. L1a-3 三层映射裁决（2026-12-27，L1 线收口）

决策见 [`gate-tier-mapping.md`](gate-tier-mapping.md)（映射总表 + 机检包含关系 + 四项裁决）：
pre-commit 不下沉（`--fast` 288 套 ⊇ Tier 0 14 套已机检）、gate_fast 与 Tier 双入口保留、
pre-push 维持不挂门禁（可选 `--tier 1` 安全网待单独批准）、CI 不变。钩子零改动。
**L1 线（L1a-1..9）全部收口**；唯一挂起 = pre-push 可选 `--tier 1` 安全网（待用户批准）。

## 8. L1a-6/7 剖面结论与 C2 斜率归因（2026-12-27，只读实测）

### 8.1 L1a-6/7：双双 ROI 为负，裁决「不实施」

剖面（`tmp/l1a67-probe/`，scratch 拷贝 cpp/c + 原版 flags 逐文件计时，含
「改 1 个 `.c`」/「改 1 个公共 `.h`」双维度失效统计）：

| 项 | 实测 | 含义 |
|---|---:|---|
| cpp/c 36 个 `.o` 冷全量 | **3.8s（串行）** | per-`.o` 缓存（L1a-6）收益上限 = 3.8s/次全量重编——rmtree 全量重编本就只要 3.8s，缓存机制复杂度 > 收益 |
| `cc.o<unity>` | 10.61s | 单 TU，不可 per-file 缓存（不属 L1a-6 面） |
| 改 1 个 `.c` | 失效 = **1** 个 `.o`（36 场景全为 1） | per-file 键正确；失效面极小 |
| 改 `cpp_types.h` / `cpp_ast.h` / `cpp_sema.h` | 连坐 **35 / 34 / 24** 个 `.o`（36 中） | 公共头触达 ≈100%——PCH（L1a-7）只省头解析、省不掉主体编译，且头文本仅数 KB |

**裁决：L1a-6 与 L1a-7 均不实施**（ROI 为负，实测定论）；`build_unified_driver` 的
rmtree 全量重编维持现状。L1 线至此收口（L1a-3 按 D7 暂缓）。

### 8.2 C2 斜率归因：无异常台阶，余量 9.43e9

数据点（毒化开、75e9 帽、`tmp/g4-0/c2_measure.py` 同口径）：

| 树 | C2 步数 | 说明 |
|---|---:|---|
| mainline（trvo_export 重构前，= G4-0 bas） | 60,389,846,612 | `fb56933` 前 |
| **mainline 当前（`eaccf0e`/`589e0c4`，trvo_export 重构后）** | **60,573,559,357** | 本轮实测（`tmp/c2_main_post_l1/`） |
| G4-0 var（+92 unity 行 scratch） | 61,117,421,973 | 未入主线 |

- trvo_export 重构 Δ = **+183,712,745 步（+0.304%）**，对应 driver 净 +46 行——与既定
  斜率模型（~4.7e6 步/行）吻合，**无异常台阶**。
- 历史「B6→S1.7 +5.27%」（约 +3.0e9）≈ +640 行等效，与 W5.3 S1.0–S1.7 八笔的实际源码
  增量量级吻合——斜率模型可解释，**不是未定位异常**（观察项可关闭）。
- **余量**：60.57e9 / 70e9 = 86.5%，剩 **9.43e9 ≈ 还能容纳 ~2000 行**编译器源码增长；
  G4 原型的 +0.728e9 亦在斜率模型内——G4 的否决点仍是收益不足，不是 C2 不够。

- 未重跑任何测试或门禁；`--tier 0` 6.4s、`gate_fast` 各档耗时、全量 309/898.9s、M4-1a 2.63s/7.44s
  均引用仓内已有报告/日志。
- 未逐一核对全部 25 处 `ensure_trvo` 调用点是否受输出型环境开关影响（G1-1 风险仍按审计原文）。
- 未测量 `cpp/c` 各 `.o` 编译耗时与 PCH 潜在收益，故对 `.o` 缓存/PCH 只标“缺口/待实测”，不估算收益。
- 未验证 `gate_fast` 三档与 Tier 0/1/2 是否应合并的最终产品口径（留给 L1a-1/L1a-3 评审）。
- 未修改任何代码、测试、工具、脚本、钩子；未 commit/push；唯一新增文件为本报告。
