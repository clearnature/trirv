# P1-0 基线快照（85deff6）

状态：**2027-01-02 P1-0 实测完成（只读基线）；分类快照待后续 P1 修复/重构对照**。
基线提交：`85deff64284ce288d9bcc83abd4b9859cf299b21`（`docs(isa): 产出多硬件家族 P0-2/3/4 交接与 P0-1 待签决策`）。
依据：[P0 冻结文档](trirv-multitarget-p0-freeze.md) §1（2027-01-02 用户批复）、[排期](trirv-multitarget-schedule.md)。
环境：Linux x86_64；宿主 `clang 23.1.8`；所有命令均在上述 `85deff6` 上运行，日志保存在未入库的 `tmp/p1-0/`。
范围：本文件只固化 P1-0 的实测读数与分类，不改写测试/源码事实；P1 重构后的每一步都必须与此快照对照，不能用旧文档读数代替本轮实测。

## 1. 结论摘要

| 项目 | 命令口径 | 结果 | 分类 |
|---|---|---|---|
| **L3** | `timeout 2400 python3 tests/selfhost_l3.py` | **rc=1**；stage1 构建失败：`link error: undefined reference to 'strtol' (in asm_long_parse)`（`tmp/p1-0/L3.log`） | **真 bug（新，85deff6）**；不是历史 `75e9` 步耗尽 |
| **Tier1** | `timeout 1800 python3 tests/run_all_tests.py --tier 1` | **rc=1；313 套：PASS 301 / FAIL 12 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；用时 1424.0s**（`tmp/p1-0/Tier1.log`） | 12 项逐条见 §3；历史 3 项仍红 + 9 项新/资产问题 |
| **selfhost_std_lock** | `timeout 1500 python3 tests/selfhost_std_lock.py` | **rc=0；266 PASS / 0 FAIL**（`tmp/p1-0/selfhost_std_lock.log`） | 绿色基线锁 |
| **diffid** | `ASAN_OPTIONS=detect_leaks=0 python3 tools/diffid.py tmp/p1-0/cc_85deff6 tmp/p1-0/cc_85deff6_asan --jobs 8` | **rc=2**；输入 42、基线接受 41（拒 `tests/corpus/declit_whitebox.c`）、目标文件相同 0/不同 41、最终链接接受 3/相同 0/不同 3、ASan/UBSan 报错 0（`tmp/p1-0/diffid.log`） | **工具基线过期（真问题）**；默认基线仍为 `72c1bc1`，且 self 最终链接被 `strtol` 阻断（见 §4） |
| **Tier1 已修复项** | 与历史文档口径对照 | **0 项** | 历史 3 FAIL 全部仍在；L3 的历史 `75e9` 没有复现为“已修复”，而是被新的 `strtol` 失败提前阻断 |
| **XFAIL 白名单候选** | 历史已知失败 | **3 套**（`arena_unit`、`w53_hir_oracle`、`tcc_selfhost_probe`） | 建议登记 XFAIL 白名单（尚未正式登记，需用户/测试侧确认） |
| **真 bug / 需修复的基线问题** | 本轮新增或暴露 | **9 套 Tier1 + L3 + diffid** | 详见 §2/§3 分类；进入 P1 代码修复/重构前先列账 |

**P1-0 判定**：基线已固化在 `85deff6`；当前不是“全绿基线”，而是**带明确分类账的红基线**。P1 的第一优先级是清理 5 个 `strtol` 根因项与 2 个 `isa` 包遮蔽项，其次处理 golden/diffid/unsafe 棘轮的基线资产，再进入 40-等价重构。

## 2. L3 分类

### 2.1 实测

```text
FAIL [master] master stage1 构建失败: link error: undefined reference to 'strtol' (in asm_long_parse)
```

- 提交 `85deff6` 上 L3 在 stage1 构建阶段即失败，未进入 stage2 固定点比较。
- 源码根因：`cc/cg/trirv_isa.h:531` 的 `asm_long_parse` 调用 `strtol(low,&end,0)`；这是 ADR-63 FMA 对象输入通道新增的宿主库调用。宿主编译器能链接 glibc `strtol`，但 guest 自举链接未提供该符号。
- 与历史口径的区别：历史 L3 rc=1 是 “`步数=75000000000 ... pc=516776 halted=0`” 的 master 自编译步数耗尽；**`85deff6` 不是同一失败**，而是在 stage1 就更早失败。因此不能把历史 `75e9` 记为“已修复”，也不能把本项归类为历史已知。

### 2.2 分类

**真 bug（新回归，必须修）**。影响面：L3、Tier1 的 5 套（见 §3）、diffid 的最终链接 self 层。

## 3. Tier1 失败清单（12 项）

实测：**313 套，PASS 301 / FAIL 12，1424.0s**。以下“已修复”列均为“否”；历史已知 3 项也不等于已修复。

| # | 套件 | 实测读数（证据） | 根因 | 分类 |
|---|---|---|---|---|
| 1 | `hir_ptrarith.py` | **PASS 269 / FAIL 4**（`tmp/p1-0/hir_ptrarith.out`）：B 段 `cc.c pp_lexnorm / pp_tail_funclike / typeof_align_ok` 模式 0/IR 失败，`模式 0=None`、`IR 路径=None` | guest 构建/链接 `cc.c` 时命中 `strtol` 未定义；driver 输出被截断在 HIRFN 统计 | **真 bug（strtol 根因）** |
| 2 | `hir_general_c.py` | **PASS 220 / FAIL 7**（`tmp/p1-0/hir_general_c.out`）：功能 3483/3483；golden 105/108 匹配；`S:cc/cc.c`、`S:cc/main.c` 的 mode1 输出实际 `e4650af7aa0b4712` vs golden `3fb9973f05ac7649`；`S:cc/declit.c` 输入源 sha 实际 `cda7a3627d7bc301` vs golden `595d32f3a87b449d` | golden 自 `26016e2` 后未重冻；其后 `969a1d9`/`99ee02a`/`5560d4c`/`5cd0cae` 改动了 `cc/cc.c` 依赖的源码/后端（含 FMA、CSR 拓扑等），使 `cc.c`/`main.c` 目标输出及 `declit.c` 输入指纹漂移 | **真/基线资产漂移（非功能错误）**；需核对后重冻，不得盲目当功能回归 |
| 3 | `lex_escape.py` | **PASS 240 / FAIL 97**（`tmp/p1-0/lex_escape.out`）：A 段 240/0；B 段（自举列）**0 PASS / 96 FAIL**，另 1 条 guest 编译器构建失败 | guest 编译器由 `cc.c` 编出，`strtol` 未定义导致 B 段 48 格全灭 | **真 bug（strtol 根因）** |
| 4 | `cc_include_dotdot.py` | **PASS 4 / FAIL 3**（`tmp/p1-0/cc_include_dotdot.out`）：3 条 `工具链就绪: 自编译失败：link error: undefined reference to 'strtol' (in asm_long_parse)` | 同 1 | **真 bug（strtol 根因）** |
| 5 | `cc_const_eval.py` | **PASS 119 / FAIL 1**（`tmp/p1-0/cc_const_eval.out`）：`FAIL A 构建 guest stage1（trirv_cc 编译自身）: link error: undefined reference to 'strtol' (in asm_long_parse)` | 同 1 | **真 bug（strtol 根因）** |
| 6 | `arena_unit.py` | **PASS 20 / FAIL 4**（`tmp/p1-0/arena_unit.out`）：列 2/列 3 在毒化关/开两模式下 `t10 poison` 不一致（单测 71 项） | 历史已知失败（毒化开关下的 t10 行为差异）；历史上已归入 Tier1 3 FAIL 之一 | **历史已知（XFAIL 白名单候选，待登记）** |
| 7 | `research_p_trit_e2e.py` | **FAIL（导入期失败，无 PASS/FAIL 计数）**（`tmp/p1-0/research_p_trit.out`）：`ModuleNotFoundError: No module named 'isa.targets'; 'isa' is not a package` | 测试/研究脚本把 `ROOT/isa` 插到 `sys.path` 前，`import isa` 命中 `isa/isa.py` 单文件而非 `isa/` 包；`vm/py/vm.py` 的 `from isa.targets import ...` 失败 | **真 bug（包/路径遮蔽，新）** |
| 8 | `w53_hir_oracle.py` | **PASS 6 / FAIL 14**（`tmp/p1-0/w53_hir_oracle.out`）：`cpp_hir_only_sha.json` 校验 348、匹配 311、不一致 37、缺失 0 | 历史已知 golden 不一致（37 条）；历史上已归入 Tier1 3 FAIL 之一 | **历史已知（XFAIL 白名单候选，待登记）** |
| 9 | `unsafe_block_lock.py` | **PASS 27 / FAIL 4**（`tmp/p1-0/unsafe_block_lock.out`）：实测 `{'unbounded_strfmt': 32, 'fixed_char_buf': 202, 'raw_ptr_cast': 176}` = **410**，基线 **30/198/175 = 403**（零余量棘轮） | 新增来源已定位：`969a1d9`（D-03/G-06）在 `cc/cg/be_obj_write.c` 增加 `(unsigned char*)malloc`（raw_ptr_cast +1）；`5560d4c`（ADR-63 FMA）在 `cc/cg/trirv_isa.h` 增加 `sscanf`×2（unbounded +2）、`char op[32]`×2 + `char ops[5][64]` + `char low[32]`（fixed_char_buf +4） | **真回归（棘轮超限）**；需修复模式或同批重锚并说明；不得静默放过 |
| 10 | `tcc_selfhost_probe.py` | **FAIL**（`tmp/p1-0/Tier1.log`）：`T6b 阻塞类：guest 编译源文件失败（native char/Section 已就位）` | 历史已知 T6b 自举探针阻塞；历史上已归入 Tier1 3 FAIL 之一 | **历史已知（XFAIL 白名单候选，待登记）** |
| 11 | `cc_host_matrix.py` | **FAIL（stage1 构建失败）**（`tmp/p1-0/Tier1.log`）：`stage1 构建失败: link error: undefined reference to 'strtol' ...` | 同 1 | **真 bug（strtol 根因）** |
| 12 | `trit_algebra.py` | **FAIL（导入期失败，无 PASS/FAIL 计数）**（`tmp/p1-0/trit_algebra.out`）：`ImportError: attempted relative import with no known parent package`（`vm/vm.py` → `vm/py/vm.py`） | 同 7：`isa` 单文件遮蔽 + `vm` 以顶层模块方式被加载，包内相对导入失败；上游是 `isa.targets` 不可导入 | **真 bug（包/路径遮蔽，新）** |

### 3.1 分类汇总

- **已修复**：**0**。
- **历史已知（XFAIL 白名单候选）**：3 套 —— `arena_unit.py`（t10 poison）、`w53_hir_oracle.py`（37 条 HIR golden）、`tcc_selfhost_probe.py`（T6b）。三套在 `85deff6` 上仍然失败，与历史 Tier1 的 3 FAIL 套件名一致；但“同名”不等于“已登记 XFAIL”，需正式白名单/责任人/退出条件。
- **真 bug / 需修复**：9 套 ——
  - **`strtol` 未定义**（5 套）：`hir_ptrarith`、`lex_escape`、`cc_include_dotdot`、`cc_const_eval`、`cc_host_matrix`；另影响 L3 和 diffid self 链接。
  - **`isa` 包/路径遮蔽**（2 套）：`research_p_trit_e2e`、`trit_algebra`；根因在测试/研究脚本的 `sys.path` 顺序与 `vm` 顶层导入方式，不是 FMA 功能错误。
  - **golden 资产漂移**（1 套）：`hir_general_c` 3 条；历史 golden `a77de651` 已不适用（见 §5），当前 golden 也未跟上 `85deff6` 的实际输出。
  - **unsafe 棘轮超限**（1 套）：`unsafe_block_lock` 410/403；可修复（改写有界助手/避免裸 cast）或同批重锚，二选一必须留痕。

### 3.2 与历史口径差异

- 历史文档：Tier1 `300 PASS / 3 FAIL`（另有 L3 历史 `75e9`）。本轮 `85deff6` 实测：**301 PASS / 12 FAIL**（313 套）。
- 历史 3 FAIL（`arena_unit`、`w53_hir_oracle`、`tcc_selfhost_probe`）**仍在**；新增 9 套红项来自 `strtol`、`isa` 包遮蔽、golden/unsafe 基线漂移。不得把“历史 3 FAIL”当成全部账，也不得把本轮 12 项中的新项误记成历史已知。
- `85deff6` 上未出现历史 `75e9` 步耗尽读数；因 stage1 构建先被 `strtol` 阻断，不能据此判定历史 L3 已修复或已消失。

## 4. selfhost_std_lock 与 diffid 基线

### 4.1 selfhost_std_lock（绿色）

```text
实现标准锁定（STD-TRV-SELFHOST-03 v2）契约：266 PASS / 0 FAIL
```

- 命令：`timeout 1500 python3 tests/selfhost_std_lock.py`；rc=0。
- 结论：编译器实现标准锁在 `85deff6` 全绿；这是 P1 期间继续保持的硬基线之一。

### 4.2 diffid（红色，工具基线过期 + strtol 阻断）

1. **默认基线 `72c1bc1` 对照**（`tmp/p1-0/diffid.log`）：
   - 基线：从 `72c1bc1` 重建（`3def1251be2e369d`）。
   - 输入 42 例；基线接受 41（拒绝 `tests/corpus/declit_whitebox.c`）；**目标文件相同 0 / 不同 41**；最终链接接受 3，相同 0 / 不同 3；**ASan/UBSan 报错 0**；rc=2。
   - 原因分类：`BASE_COMMIT=72c1bc1` 停留在 2026-12-24；此后 `tests/corpus` 与 `cpp/c` 的源码/依赖经历了 SPLIT-CC、W5.3 单轨、`969a1d9`（D-03/G-06）、`99ee02a`/`5560d4c`（ADR-63 FMA）、`5cd0cae`（ADR-64 CSR 拓扑）等变化。基线编译器编当前输入的产物自然大面积不同；这是**基线未前移的过期问题**，不能直接当作 85deff6 新回归，也不能声称 diffid 通过。
2. **同内容基线隔离**（`--base tmp/p1-0/cc_85deff6`，`tmp/p1-0/diffid_base85deff6.log`）：
   - 目标文件相同 41 / 不同 0；**最终链接接受 3（self 被拒），相同 3 / 不同 0**；ASan/UBSan 报错 0；rc=2（链接接受 3 < 登记 4）。
   - 这说明：对象层用 `85deff6` 自身作基线可 41/41 相同；**self 最终链接失败独立源于 `strtol` 未定义**（guest 链接找不到 `strtol`），不是 diffid 工具本身坏了。
3. **分类**：**真问题（工具基线过期 + strtol 阻断）**。处理顺序：
   - 先修 `strtol` → 重跑 diffid self 链接，确认链接层能接受 4；
   - 再按 `tools/diffid.py` 模块说明与 `docs/hard-gates.md` G-DIFFID 的前移流程，把 `BASE_COMMIT` 前移到 `85deff6`（或经核对的下一个 40-等价基线）并记录“旧基线差异面”；
   - 在完成前，diffid 不能算绿色门禁；P1 重构期间应先以 `selfhost_std_lock` + 目标测试 + L3/Tier1 重新对照，并尽快恢复 diffid。

## 5. 指纹：`a77de651` / `064dc0ce` 及其他

| 指纹 | 历史含义 | `85deff6` 实测/判定 |
|---|---|---|
| **`a77de651…`** | SPLIT-CC 期间 `S:cc/cc.c` 的 HIR golden `out`（2026-12-26 账本记“保 a77de… 不变”） | **历史指纹，已过时**。`85deff6` 的 `tests/golden/hir_general_c_sha.json` 中 `S:cc/cc.c` 已经是 `3fb9973f05ac7649…`，而本轮实际 mode1 输出为 `e4650af7aa0b4712…`；`S:cc/main.c` 同样实际 `e4650af7…` vs golden `3fb9973f…`。`S:cc/declit.c` 输入源 sha 实际 `cda7a3627d7bc301` vs golden `595d32f3a87b449d`。不能再把 `a77de651` 当作当前基线；需按 §3 第 2 项核对并重冻 golden。 |
| **`064dc0ce…`** | 自举 stage1/stage2 固定点 sha 前缀（历史记录：1,284,919 B；SPLIT-CC 收口时仍为该值） | **`85deff6` 未产出**。L3 在 stage1 构建即被 `strtol` 阻断，无法生成/比较 stage1、stage2 或新固定点；因此本轮不能声称 `064dc0ce` 仍成立，也不能给出新的固定点 sha。修复 `strtol` 后重跑 L3/selfhost 并重新固化固定点 sha 与文件大小。 |
| `selfhost_std_lock` | 实现标准锁 | **266 PASS / 0 FAIL**（`85deff6`，rc=0）；本轮新增/沿用的绿色基线。 |
| Tier1 汇总 | 313 套 | **301 PASS / 12 FAIL**（1424.0s）；失败清单见 §3。 |
| diffid 计数 | 输入 42 / 基线接受 41 / 目标同 0 异 41 / 链接接受 3 同 0 异 3 / ASan 0 | `85deff6` 默认基线 `72c1bc1` 的实测；不是绿色。 |

> 说明：`a77de651` 与 `064dc0ce` 均来自历史账本/文档（`docs/progress-ledger.json` 的 SPLIT-CC 记录），不是本轮 `85deff6` 的新读数；本文件用“历史含义 + 本轮实际”并列，避免把历史指纹误当现行基线。

## 6. P1 进入修复/重构前的建议顺序

1. **修 `strtol`**：`cc/cg/trirv_isa.h` 的 `asm_long_parse` 改为无 libc 依赖的有界十进制解析（只接受 `rm=0..4`；保留非法 rm 诊断），随后重跑 L3、`cc_include_dotdot`、`cc_const_eval`、`cc_host_matrix`、`lex_escape`、`hir_ptrarith`，确认 guest 自举列与 self 链接恢复；再复测 `064dc0ce` 固定点指纹。
2. **修 `isa` 包遮蔽**：清理 `tests/research_p_trit_e2e.py`、`tests/trit_algebra.py`（以及研究脚本）把 `ROOT/isa`/`ROOT/vm` 插到包路径前的导入方式，优先使用 `_bootstrap`/仓库根包导入；重跑两套确认 27 项与 4 项契约。
3. **基线资产**：
   - `hir_general_c`：核对 `cc.c`/`main.c` 的 `e4650af7…` 与 `declit.c` 新输入 sha 均来自已批准代码变更后，按 `TRV_GOLDEN_RECORD=1` 重冻 3 条；保留旧 `a77de651`/`3fb9973f` 历史说明。
   - `unsafe_block_lock`：优先修复新增模式（尤其 `trirv_isa.h` 的 `sscanf`/定长缓冲）；若确认为安全有界新增，则同批重锚 30/198/175 → 32/202/176，并在 `docs/arch/unsafe-surface.md` 说明来源与零余量。
   - 历史 3 FAIL：按用户确认登记 XFAIL 白名单（含责任人、退出条件、到期复核）；在登记前保持红并以“历史已知”列账。
4. **diffid 重锚**：`strtol` 修复且 self 链接恢复后，按 G-DIFFID 流程前移基线到 `85deff6`（记录对象/链接/ASan 计数、`72c1bc1` 旧基线差异面），然后才把 diffid 作为 P1 等价重构的字节门禁。
5. **进入 P1 重构**：目标字段已冻结（`isa/targets`），按 `trirv-multitarget-p0-freeze.md` P1-1..P1-5 做 40-等价重构；每一步保留 40 golden、双 VM 差分与 `selfhost_std_lock`，并用本快照对照新老账。

## 7. 复现命令（P1-0）

```bash
# 1) L3（重任务，串行独占）
timeout 2400 python3 tests/selfhost_l3.py

# 2) Tier1
timeout 1800 python3 tests/run_all_tests.py --tier 1

# 3) 实现标准锁
timeout 1500 python3 tests/selfhost_std_lock.py

# 4) diffid（先构建 O2 / ASan 宿主）
clang -std=gnu11 -O2 -I cpp/c/port_host -I cc -o tmp/p1-0/cc_85deff6 cc/cc.c
clang -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wno-deprecated-declarations -I cpp/c/port_host -I cc -o tmp/p1-0/cc_85deff6_asan cc/cc.c
ASAN_OPTIONS=detect_leaks=0 python3 tools/diffid.py tmp/p1-0/cc_85deff6 tmp/p1-0/cc_85deff6_asan --jobs 8

# 5) 目标字段
python3 tests/vm_target_layout.py
python3 tests/vm_misa.py
python3 isa/gen_cvm_targets.py --check
```

> 日志在 `tmp/p1-0/`（不入库）；本文件引用的读数是 `85deff6` 上实跑所得。修复 `strtol` 等之后的读数必须另记，不得覆盖本快照。

## 8. P1-5 后续记录（2027-01-02；不覆盖 §1–§7 的 `85deff6` 快照）

### 8.1 授权决策（D-1/D-2/D-3）

- **D-1**：T-PACK/T-LIT/TC 加回 20E（ISA 扩展，跟 ISA 走）；20E = `nreg=16` + TI-E + TM + TT + T-PACK + T-LIT + TC + M/U；20-MCU 保持基于 20E 的平台 Profile（ISA 相同、不新增指令；平台约定为中断/外设/ACLINT/Timer）。若需要“最小 20E”，另立 `20E-min`。
- **D-2**：20E/20-MCU PMP 后置 v2.0；无 PMP 下 20-MCU 的 U-mode 为逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证。
- **D-3**：3 个历史失败套件暂不登记 XFAIL；先修 `strtol` 再复测。修复后若恢复 → `strtol` 连带；若仍 FAIL 且确认长期缺陷 → XFAIL + 退出条件 + 责任人；若真 bug → 继续 FAIL。**新读数单列，不覆盖 `85deff6` 快照。**

### 8.2 P1-5a：`strtol` 修复（提交 `37bc0c9`）

- `cc/cg/trirv_isa.h` 的 `asm_long_parse` 不再调用 guest 链接单元没有的 `strtol`；改为有界十进制解析（`rm=0..4`，保留 `rne/rtz/rdn/rup/rmm`，拒绝负号/尾随垃圾/越界）。
- 复测：`fma_e2e` 114/0；`cc_include_dotdot` 13/0；`cc_const_eval` 120/0；`cc_host_matrix` 15/0；`lex_escape` 336/0；`hir_ptrarith` 273/0；`selfhost_std_lock` 266/0；`vm_target_layout` 119/0；`vm_misa` 21/0；`gen_cvm_targets --check` OK。
- **L3**（`timeout 2400 python3 tests/selfhost_l3.py`，日志 `tmp/p1-0/L3_after_strtol.log`）：`strtol` 构建错误已消失；stage1 构建后 master VM 运行至 **75e9 步耗尽**（`rc=124`、`实例=1 指令=302380 步数=75000000000 时间=1513.7932s 吞吐=49.54 MIPS exit=0 halted=0 pc=520644`）。这是历史步数耗尽的残余（历史 pc=516776 已变化），**不是 `strtol` 失败，也尚未修复**。

### 8.3 P1-5b：`isa` 包遮蔽修复（同一提交 `37bc0c9`）

- `tests/trit_algebra.py` 不再把 `ROOT/isa`、`ROOT/vm` 插到 `ROOT` 之前；`research/p_trit_lab.py` 不再插入 `ROOT/vm`，保留 `ROOT` 最前、并将 `vm` 先于 `asm` 导入。
- 复测：`tests/trit_algebra.py` **27 PASS / 0 FAIL**；`tests/research_p_trit_e2e.py` **9 PASS / 0 FAIL**（实际 9 项）。

### 8.4 P1-5c：golden 重冻与 unsafe 棘轮

- **golden**：修复 `strtol` 后运行 `TRV_CC_STRICT=1 TRV_GOLDEN_RECORD=1 python3 tests/hir_general_c.py`（`rc=0`），再正常复测 **221 PASS / 0 FAIL**，golden **108/108** 匹配。新旧 golden 逐条比较**仅 3 条变化**：
  - `S:cc/cc.c`：`src` 不变（`e8379b12cd3f0030`）；`out` `3fb9973f…` → `58e179ca…`。
  - `S:cc/main.c`：`src` 不变（`b93d30c5b9176299`）；`out` `3fb9973f…` → `58e179ca…`。
  - `S:cc/declit.c`：`out` 不变（`c2991d0a…`）；`src` `595d32f3…` → `cda7a362…`。
  变化面证据：`26016e2..HEAD` 中 `cc/cc.c` 源码未变；`cc/declit.c` 仅 `bb84242` 的一行注释路径变化；`cc/cg/trirv_isa.h` 增加 123 行（`969a1d9` D-03/G-06、`5560d4c` ADR-63 FMA、`5cd0cae` ADR-64、`37bc0c9` `strtol` 修复），是 `cc.c`/`main.c` 的 unity 依赖。因此变化面 = 已批准源码/依赖变化面，不是未归类回归。
- **unsafe 棘轮**：实测从 2026-12-29 的 30/198/175=403 升至 **32/202/176=410**；来源为 `969a1d9`（`cc/cg/be_obj_write.c` `(unsigned char*)malloc`，+1 raw cast）与 `5560d4c`（`cc/cg/trirv_isa.h` 2×`sscanf("%31s")`、`char op[32]`×2、`char ops[5][64]`、`char low[32]`，+2 unbounded / +4 fixed）；均为有界新增，`37bc0c9` 不新增模式。已在同批重锚到 **32/202/176=410**，并更新 `tests/unsafe_block_lock.py`、`tests/run_all_tests.py` 说明及 `docs/arch/unsafe-surface.md` §2.2；复测 **31 PASS / 0 FAIL**。

### 8.5 P1-5c：diffid 重锚

- **旧基线 `72c1bc1` 复测（post-strtol 候选，`diffid_after_strtol_oldbase.log`）**：`rc=1`；输入 42、基线接受 41（拒 `declit_whitebox.c`）、目标文件相同 0 / 不同 41、最终链接接受 4 / 相同 0 / 不同 4、ASan/UBSan 0。旧基线自 2026-12-24 起未随 102 个文件（+26826/−26349；SPLIT-CC/W5.3/D-03/G-06/ADR-63/64）前移；差异是基线过期，不是新回归。`strtol` 修复后 self 链接已恢复（链接接受 4）。
- **新基线 `37bc0c9` 复测（`diffid_newbase_37bc0c9.log`）**：`rc=0`；输入 42、基线接受 41、目标文件 **41/41 相同**、最终链接 **4/4 相同**、ASan/UBSan **0**；自编译最终链接输入 1,310,472 B、sha256 `9ea1c0dff16b459b…`。已更新 `tools/diffid.py` 的 `BASE_COMMIT = "37bc0c9"` 与 `docs/hard-gates.md` G-DIFFID；同内容对比只作新回归起点，不当作旧基线已验通过。旧基线差异账已记录。

### 8.6 P1-5c：全量 Tier1 复跑（P1-5a/b/c 工作树，编译器源码 `37bc0c9`）

- 命令：`timeout 1800 python3 tests/run_all_tests.py --tier 1`（日志 `tmp/p1-0/Tier1_after_p1_5c.log`）。
- **结果：313 套，PASS 310 / FAIL 3 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0，用时 1427.9s。**
- 从 `85deff6` 的 12 FAIL 降到 **3 FAIL**：`strtol` 相关 5 套、`isa` 包遮蔽 2 套、`hir_general_c` golden 1 套、`unsafe` 棘轮 1 套均已恢复。
- 剩余 3 项（D-3 下暂不登记 XFAIL，继续保持 FAIL）：
  - `arena_unit.py`：20 PASS / 4 FAIL（t10 poison；历史失败，尚非“长期阻塞”类，需继续按真 bug 排查）。
  - `w53_hir_oracle.py`：6 PASS / 14 FAIL（`cpp_hir_only_sha.json` 37/348 不一致；历史失败，需核对 golden/回归，未确认长期缺陷）。
  - `tcc_selfhost_probe.py`：T6b 阻塞类（guest 编译源文件失败；`docs/TCC-BACKEND-PLAN.md`/`TCC-SECOND-COLUMN.md` 已记 T6b 长期语言面阻塞，是 XFAIL 候选，但按 D-3 本轮先记 FAIL，待用户确认是否登记 XFAIL 与退出条件/责任人）。
- 该新读数单列，**不覆盖 §1–§7 的 `85deff6` 原快照**（原快照仍为 301 PASS / 12 FAIL）。

## 9. P1-5d/e/f 执行记录（2027-01-02；memset → golden → L3 100e9）

### 9.1 P1-5d：guest memset 回滚（提交 `33f091d`）

- `cc/musl.c` `memset` 回滚 `a8a124d` 的 word-fill，恢复字节循环；步数前置估算 Δ≈0.69e9（<5e9 闸门，host 代理 1,253,453 次/103,349,740 B + guest 1/1000 回放）。
- 验收：最小复现 `bad=0, b0=7, b8=7, b9=7`；`tests/arena_unit.py` **24 PASS / 0 FAIL**；`selfhost_std_lock` **266 PASS / 0 FAIL**；`unsafe_block_lock` **31 PASS / 0 FAIL**（410/410，无新模式）。

### 9.2 P1-5e：golden 重冻（提交 `92e2dd9`）

- `hir_general_c`：修复后仅 `S:cc/musl.c` 一条变化（`src` 03091b68→530f2f95、`out` c178fab2→d7c9818c），重冻后 **221 PASS / 0 FAIL**（108/108）。
- `w53_hir_oracle`：37 条**未恢复**，但全部为 linked 输出 `out` 变化、无 `src` 变化；37 条全部链接运行库，golden 冻结（`3d1bba6`）后运行库还有 `a8a124d` 的非 memset 改动与 `69ab800` libc 变更，因此按“不恢复但有已解释运行库变化面”重冻；重冻后 **348/348、8 PASS / 0 FAIL**。为可复现重冻补了 `G.save()`。
- 未修改其他未复测 golden；全量 Tier1 待 L3/后续。

### 9.3 P1-5f：L3 重跑（100e9；硬边界 4）

- 修复后基于既有 75e9 撞帽与 Δ≈0.69e9 估算，直接以 100e9 重跑；`_selfhost_master.py` 的 stage2 子进程超时支持 `TRV_L3_STAGE2_TIMEOUT`（默认仍 1800s，本次 3000s）。
- 结果（`tmp/p1-0/L3_after_memset_100e9.log`）：stage1 已产出（`tmp/selfhost_master/66b4edc9246ca108aea5d1af/stage1.trv`，1,310,324 B，sha256 `a6fb71ad…`）；stage2 VM 运行 `stage_instr.trv` 至 **100,000,000,000 步耗尽**：`halted=0`、`pc=521204`、`rc=124`、`time=2025.4640s`、`49.37 MIPS`；`stage2 out.trv` 未产出。
- **PC 采样**（`TRV_PROGRESS_SEC=20`，20e9 步采样窗，20 个样本）：11 个样本落在 520,000–521,999 热点区，9 个样本落在 1,194,624 / 1,191,176 / 499,756 / 1,194,088 / 30,300 / 30,320 / 854,964 / 32,756 / 177,484 等不同区域；PC 跨多区域而非固定单点/单一 tight loop，倾向“慢/持续推进”，但 100e9 未跑完，**不能确认终止性**；需用户决定性能优化/预算评审或更长 PC 采样。
- **PC 函数映射**（`TRV_MAP` 重建 stage_instr，输出 sha 与缓存一致 `9450a9ac…`；PC 为 tryte 地址，映射到 slot=pc/4）：11 个热点样本落在 `type_contains_complex_w` / `type_is_complex_t`（`cc/cg/be_cg_eval.c`，slot 130197 / 130152）；其余样本落在 `strcmp`（298651）、`memset`（298512）、`insert_free`（297773）、`findloc_at`（124901）、`symfn_name`（213716）、`type_base`/`type_same`（7571/7651）、`at`（44310）等。执行跨多函数，热点集中于 `_Complex` 类型判定路径；倾向性能热点而非固定单点死循环，但仍不足确证终止性。
- **完整 100e9 PC 采样**（`TRV_PROGRESS_SEC=20`，全 100e9 步，100 个样本；最终 `pc=520808`、`steps=100000000000`、`halted=0`、`rc=124`、2011.16s）：首样本 `steps=1,209,573,026 pc=1,206,720`，末样本 `steps=99,434,533,271 pc=520,804`；**84 个不同 PC**、跨 20+ 函数。函数分布：`type_contains_complex_w` 41、`type_is_complex_t` 14、`strcmp` 8、`type_struct_info` 5、`type_same` 5、`symfn_name` 4，另有 `sym_find_top`/`global_find`/`fn_is_variadic`/`strlen`/`arena_alloc`/`defer_walk_unknown` 等；每 20 个样本的混合结构相近。热点高度集中于 `_Complex` 类型判定（55/100 样本），但 PC 跨多区域、非固定单点/tight loop；倾向“慢/性能热点”，仍不能证明终止性，需性能优化或预算评审。
- **硬边界 4 触发**：100e9 仍撞帽，按预授权停手汇报；随后用户回复“继续”，再进入 §10（P1-5g）；未 push。

## 10. P1-5g：T6b XFAIL 登记（2027-01-02）

- P1-5d/e/f 后复测 `tests/tcc_selfhost_probe.py` 仍失败：`T6b 阻塞类：guest 编译源文件失败（native char/Section 已就位）`；失败原因未变（guest BinInt 预处理常量比较 `#if 199901 >= 201112`）。
- 按 D-5 预授权登记 XFAIL：`tests/run_all_tests.py` 的 `tcc_selfhost_probe.py` 注册 `known_gap` 说明并保留 `slow=True`；`--only tcc_selfhost_probe` 复测为 **XFAIL 1 / 无 FAIL**。
- 退出条件：`tests/tcc_selfhost_probe.py` 通过（guest tri-tcc 编译样例并运行）+ 全量自举固定点；责任人：TCC 第二列 / guest binary-C 线（见 `docs/TCC-BACKEND-PLAN.md` §T6b、`docs/TCC-SECOND-COLUMN.md`）。
- 该 XFAIL 只针对 T6b 长期阻塞；不覆盖 L3 未收敛问题。

## 11. D-14：_Complex 类型判定优化与 L3 100e9 复测（2027-01-02；提交 `05931d8`）

### 11.1 只读分析与优化

- **语义前提**：`_Complex` 当前为真语义支持（M6 第三刀，2026-12-29；见 `cc/fe_c/fe_c.c:632+`、`tests/cc_complex.py` 文件头），不是 W4.1d A1 的“显式拒绝”；因此不采用“编译开始禁用检查”的路径③，也不改变任意 `_Complex` 支持/拒绝语义。
- **宿主调用统计**（`gcc -pg -O0 -fno-builtin` + 临时插桩编译 `cc/cc.c`；产物在 `tmp/`，未入库）：
  - 优化前：`type_contains_complex_w` **596,278,453** 次调用（89,281 direct + 596,189,172 recursive），最大递归深度 9（`d>8` 截止）；`type_is_complex_t` **327,417,109** 次；`type_struct_info` **351,039,492** 次；`strcmp` 总 **388,877,612** 次，其中 `"__trv_complex"` 标签比较 **23,122,833** 次。
  - 纯短路优化后（gprof）：`type_contains_complex_w` recursive **426,323,666** 次；`type_struct_info` 降至 **23,622,818** 次；`type_is_complex_t` 基本不再进入递归路径。
  - 局部记忆表版（临时插桩计数）：`type_contains_complex_w` 总调用 **8,818,720** 次，其中 struct/union 记忆命中 **1,173,917** / miss **879,344**；`type_struct_info`/标签比较降到约 **205 万**次（struct/union 节点访问数）。
- **实现**（`cc/cg/be_cg_eval.c`）：
  1. 只对 `TY_PTR`/`TY_ARRAY`/`TY_STRUCT`/`TY_UNION` 递归，标量字段直接跳过；struct/union 直接比较 `sd->tag` 与 `"__trv_complex"`，不再对每个节点调用 `type_is_complex_t`/`type_struct_info`。逐节点与原实现等价。
  2. 单次顶层查询内的局部记忆表：只记 struct/union 的 `(TypeStruct*, 深度)` 结果（256 槽线性表，顶层入口 `cx_memo_n=0`）；表满只影响速度不影响结果；不使用位运算哈希/掩码（三值 guest 上 `& | ^` 与 `<< >>` 非二进制语义；初版哈希版被 `selfhost_std_lock` 的 E 锁抓红，改为线性表后 **266/0**）。

### 11.2 验证读数（提交 `05931d8`）

- `tests/cc_complex.py` **16 PASS / 0 FAIL**；`tests/cc_complex_nested.py` **23 PASS / 0 FAIL**；`tests/w53_hir_oracle.py` **8 PASS / 0 FAIL**（348/348）。
- `tests/hir_general_c.py`：仅 `S:cc/cc.c`、`S:cc/main.c` 的 `out` 变化（`58e179ca…` → `5eb6bed2…`；`src` 不变），重冻后 **221 PASS / 0 FAIL**。
- `tests/selfhost_std_lock.py` **266 PASS / 0 FAIL**；`tests/unsafe_block_lock.py` **31 PASS / 0 FAIL**（410/410）。
- `tools/diffid.py`（新 O2/ASan 宿主）与 `37bc0c9` 基线：输入 **42**、基线接受 **41**（拒 `tests/corpus/declit_whitebox.c`）、目标文件相同 **41/41**、最终链接接受 **4** 相同 **4/4**、ASan/UBSan 报错 **0**。
- 全量 Tier1（优化后）：`timeout 2400 python3 tests/run_all_tests.py --tier 1` → **313 套 / 312 PASS / 0 FAIL / 1 XFAIL（T6b 自举探针）/ 1339.9s**（`tmp/p1-0/Tier1_after_cxopt.log`）。

### 11.3 L3 100e9 复测（优化后；不再撞帽但固定点失败）

- 命令：`TRV_L3_STAGE2_STEPS=100000000000 TRV_L3_STAGE2_TIMEOUT=3000 timeout 4200 python3 tests/selfhost_l3.py`。
- stage1：`tmp/selfhost_master/013b7b8f964aea633d7ff80b/stage1.trv`，**1,311,007 B**，sha256 `54ad4e6bb2f39f1974ca34b5e4959f5362decb8a2b8dc8953907506ae02ddeb8`。
- stage2：**在 100e9 内完成**（telemetry `steps=75,994,159,850`、`halted=1`、`exit=0`、`peak=final=30,179,896`；约 23 分钟），产出 `out.trv` **1,310,975 B**，sha256 `27ee8713c96560ed5bbbe60052e6c8f47e3fc3ee52ee572b8f629753c28b18ad`。
- **主固定点失败**：`out != stage1`（1,310,975 vs 1,311,007 B；sha 不同），因此 `tests/selfhost_l3.py` 仍 rc=1、L3 **未绿**、不登记 XFAIL；默认 75e9 未修改（当前 stage2 实测 75,994,159,850 步，仍高于 75e9 约 0.99e9）。
- **差异定位**（`tools/trv2_cmp.py` + `TRV_MAP`，stage1 302,469 指令 vs out 302,461，净少 8 条）：
  - `hv_word_u40_ok`：stage1 比 out 多 6 条指令（其源码含 `12157665459056928800ULL`，即 3^40−1）；
  - `hirl_num`：stage1 与 out 净差 −2 条（4 删 + 2 增；其源码含 `9223372036854775807LL`，即 2^63−1）；
  - `rlx_mark2`/`pp_subst` 中调用 `memmove` 的长跳低段随布局平移（2 槽等长替换）；其余大量字差异为地址/长跳目标平移，不是独立源码语义差异。
- **既有性对拍**（排除本次优化引入，`tmp/p1-0/` 产物未入库）：
  - 小例 `c_max_u40.c`（仅 `12157665459056928800ULL`）：宿主 `37bc0c9`/当前宿主均 **32 指令**（sha `ac2d1c41…`）；优化前旧 guest（`tmp/selfhost_master/66b4edc9…/stage1.trv`，`3fe4132` 源码、无 D-14）与当前 guest 均 **13 指令**（sha `1fd0e7a6…`）。
  - 小例 `c_max_s64.c`（仅 `9223372036854775807LL`）：宿主 **36 指令**（sha `1f11a37c…`）；旧 guest 与当前 guest 均 **32 指令**（sha `5747fa45…`）。
  - 合并小例 `const_diff.c`：当前宿主与 `37bc0c9` 宿主均 **109 指令**（sha `505c2638…`）；旧 guest 与当前 guest 均 **86 指令**（sha `7774c88b…`）。
  - 结论：宿/guest 在边界大常数物化上的代码生成分歧在 D-14 优化前已存在，**不是本次 `_Complex` 优化引入**；L3 固定点失败是既有阻塞被优化后 stage2 首次跑完而暴露。
- **处置**：D-14 优化目标（把 `_Complex` 热点降到 stage2 可在 100e9 内完成）达到；但 L3 因既有 host/guest 固定点分歧仍未通过，默认 75e9 预算未改、不登记 XFAIL，按停手纪律汇报，待用户裁决固定点处置与是否 push `05931d8`。

## 12. D-19c/D-20：host/guest 自举一致性修复与预算上调（2027-01-02）

### 12.1 D-19a/D-21a 与决策

- D-19a 只读盘点：`cc/` 24 条 `>=2^62` 字面量中仅 3 条 guest 活跃（`cc/hir.c:298`、`cc/hir.c:301`、`cc/hir/hir_loader.c:72`），其余 21 条在宿主专用 `#ifdef` 分支；`cpp/c/` 11 条、`float/float.h` 1 处 `<<127` 属其他闭包。
- 关键纠正：TriRV guest 中 `&` 是逐 trit（`1&4=1` 非 0）、`>>` 是 ÷3^k（`243>>1=81` 非 121），原 hi/lo 位运算降维方案在目标端不成立；`x/3<3^39` 可用（`f_div` host/guest 同 sha）。
- `hirl_num` 的 `2^63−1` 差异是常量物化序列（stage1 10 条 vs out 8 条，均精确得到该值），不是解析/返回值分支；该常量仅用于十进制溢出守卫。
- D-19b：选 A（改源）+ 硬边界 8 例外（仅 `cc/hir.c` + `cc/hir/hir_loader.c`，仅大常数比较改写，不改 HIR 编码/节点/语义）。D-21b：ADR-65 签署（四段域 E0–E3；`report error`；stage0 S1；2-limb 备选；兼容 `algebraic_anchors` 的 `long 3^40−1 == -1`）。ADR-65 见 [ADR-65-ull-literal-domain-and-bootstrap-width.md](../ADR-65-ull-literal-domain-and-bootstrap-width.md)；D-19a 报告见 [d19a-hostguest-constant-inventory.md](../arch/d19a-hostguest-constant-inventory.md)。

### 12.2 D-19c 实现（`cc/hir.c` / `cc/hir/hir_loader.c`）

- `cc/hir.c` `hv_word_u40_ok`：`w->lo <= 3^40−1` → `w->hi == 0 && w->lo / 3 < 4052555153018976267ULL`（`3^39 < 2^62`；公共域除法比较）。
- `cc/hir/hir_loader.c` `hirl_num`：`v > (2^63−1−d)/10` → `v > 922337203685477580LL || (v == 922337203685477580LL && d > 7)`（精确等价；阈值常量 `<2^62`；**保持原 2^63−1 阈值，不混 D-21b 的 2^62−1 上界**）。
- 未改 `cc/hir.c:301`（观察无分歧）；未改 `cpp/c/cpp_ir_gate.c:468,483`。
- 验证：安全探针 host/guest 同 sha——`f_div` 31/31、`g_s64_div` 33/33、`g_s64_safe` 27/27、`h_div_safe` 50/50、`h_mod_safe` 29/29、`f_ll` 32/32、`f_s40` 32/32；`cc_hir_verify_lock` 34/0、`hir_dual` 765/0、`cpp_ir_dual` 1061/0、`cpp_ir_gate_negative` 105/0。
- D-19c 复查说明：原探针 `f_u40`/`f_s64`/`c_max_s64` 自身含边界大字面量，按 D-19c 决策不再作为同 sha 验收项（属 D-21 实现范围）；已改用安全探针。
- golden 重冻：`tests/hir_general_c.py` 仅 3 条预期漂移（`S:cc/cc.c` 输出 `5eb6bed2…`→`b867f0b9…`；`S:cc/main.c` 输出同→`b867f0b9…`；`S:cc/hir.c` 输入源 `ef01ce22…`→`dfeef0da…`、输出 `8d320397…`→`f159802c…`）；重冻后 `hir_general_c` **221 PASS / 0 FAIL**。

### 12.3 L3 100e9 复测结果（通过）

- 命令：`TRV_L3_STAGE2_STEPS=100000000000 TRV_L3_STAGE2_TIMEOUT=3000 timeout 4200 python3 tests/selfhost_l3.py`；master key `725a128ad2edd9e60ad5d92a`。
- 结果（`tmp/p1-0/L3_after_d19c_100e9.log`）：**rc=0**；`stage1 = out = 1,311,067 B`，sha256 `d8a6f0a66f08a9d1666339a0b6f41291045d4bcfda6bea127509531c4039b1d9`；telemetry `steps=76,028,393,314`、`halted=1`、`exit=0`、`peak=final=30,180,016`；result `walls=1380.08s`、`vm_wall=1369.71s`。
- 输出：`L3 冒烟 … PASS`；`L3 stage1 电池 29 PASS / 0 FAIL`；`L3 stage2 电池 29 PASS / 0 FAIL`；`L3 固定点：stage2 与 stage1 逐字节一致 + 样例/电池一致 PASS（共享 master）`；`L3 hermetic：未跑（默认关）`。按 D-17 澄清，此“master 固定点”实指 host/guest 自举一致性，默认无 stage3。
- D-20 预算：主默认 `75e9 → 90e9`，同步 `tests/selfhost_l3.py`、`tests/_selfhost_master.py`、`tests/selfhost_heap.py`、`tests/w41d_phase_arena.py`、`tools/heap_phase_probe.py`；实测 76,028,393,314 步，余量 13,971,606,686 步（15.52%）；`tools/w51b_block_profile.py` 固定 2× 主默认 → `180e9`；`STAGE2_TIMEOUT` 默认仍 1800s；未到 100e9 评审线。
- 全量 Tier1（D-19c + D-20 工作树）：首跑仅 `hir_general_c` 3 条 golden 漂移（见 §12.2），重冻后复跑 **313 套 / 312 PASS / 0 FAIL / 1 XFAIL（T6b）/ 1215.1s**（`tmp/p1-0/Tier1_after_d19c_refreeze.log`）。

## 13. D-21：ADR-65 字面量四段域与后缀 report error 落地（2027-01-02）

### 13.1 实现范围

- [cc/lex/lex_pp.c](../cc/lex/lex_pp.c)：整数字面量后缀处加入 ADR-65 四段域校验（`ULL` 上限 `2^63−1`、`LL` 有符号上限 `2^62−1`；`L`/`UL` 原生 40-trit 域，无后缀保持 3^40−1 字域；E3 仍由原 40-trit 预乘守卫拒绝）。实现用 `/8`、`/4` 与 `< 2^60` 阈值比较，常量均 `<2^62`，不使用位运算；保持 host/guest 同口径。
- [tests/cc_int_lit.py](../tests/cc_int_lit.py)：按 ADR-65 更新/扩展：新增合法 `L`/`UL` 3^40−1、`2^62−1LL`、`2^63−1ULL` 与对应非法 `3^40−1ULL`、`2^63−1LL`、`2^62LL`、`2^63ULL`；加入 `1L/1UL/1LL/1ULL` 的 `_Generic` 类型矩阵。
- [cpp/c/cpp_ir_gate.c](../cpp/c/cpp_ir_gate.c)：两处 `6078832729528464400LL` → `6078832729528464400L`（用户批准；值不变，走原生 40-trit `long` 域；否则该 C++ 文件在 C 扫掠面被新 LL 域拒绝）。
- 本批**未改动** A 组其余文件（`cc/fe_c/fe_c.c`、`cc/cg/be_cg_eval.c`、`cc/cg/be_cg_hir.c`、`cc/hir/hir_gen.c`、`cc/hir.c`、`cc/hir/hir_loader.c`）及 HIR 编码/节点；`tcc`/tinycc 与其他 C++ 文件不在本批。字面量拒绝前置在词法层，故 HIR 路径未增加新域检查。

### 13.2 验证读数

- `tests/cc_int_lit.py`：**47 PASS / 0 FAIL**
- `tests/selfhost_std_lock.py`：**266 PASS / 0 FAIL**
- `tests/cc_case_const.py` **12/12**、`tests/algebraic_anchors.py` **9 C + 3 TF40 / 0 bad**（`long 3^40−1 == -1` 保持合法）、`tests/cc_const_eval.py` **120/0**、`tests/cc_array_size.py` **17/17**、`tests/cc_cond_type.py` **12/0**、`tests/cc_cmp_type.py` **14/0**
- `tests/cpp_ir_gate_negative.py` **105/0**、`tests/cpp_ir_dual.py` **1061/0**
- `tests/hir_general_c.py`：仅 3 条预期 golden 漂移（`S:cc/cc.c`/`S:cc/main.c` 编译器自身产物，`S:cpp/c/cpp_ir_gate.c` 输入源 sha），重冻后 **221 PASS / 0 FAIL**；golden 变化见 §12.2 同流程
- 全量 Tier1：**313 套 / 312 PASS / 0 FAIL / 1 XFAIL（T6b）/ 1321.0s**（`tmp/p1-0/Tier1_after_d21.log`）

### 13.3 默认 90e9 L3 复测

- 命令：`timeout 4200 python3 tests/selfhost_l3.py`（默认 `STAGE2_STEPS=90000000000`，`STAGE2_TIMEOUT=1800`）；master key `5be897479946b80852cc74ef`。
- 结果（`tmp/p1-0/L3_after_d21_default90e9.log`）：**rc=0**；`stage1 = out = 1,311,842 B`，sha256 `cd5523ae7ab5bb6b1f3acad20f6eac78de14a805b64da775fa30ab37afa44575`；telemetry `steps=76,090,862,791`、`halted=1`、`exit=0`、`peak=final=30,184,248`；result `walls=1377.49s`、`vm_wall=1367.16s`。
- 输出：`L3 冒烟 … PASS`；stage1 电池 **29/0**；stage2 电池 **29/0**；`L3 固定点 … PASS`（按 D-17 澄清，为 host/guest 自举一致性；默认无 stage3，hermetic 未跑）。
- 相对 90e9 余量 `13,909,137,209` 步（**15.45%**）；未到 100e9 评审线；D-20 默认 90e9 本次已实际跑通（补齐 §12.3「未重跑默认 90e9」的记录）。
