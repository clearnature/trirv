# W5.3 / S1 收口与里程碑定向核验（2026-12-25）

状态：**S1.0–S1.6 已本地提交（`ee02d7b..d06d8f3`，7 笔）；S1.7 定向核验完成；本页为 S1.7 docs-only 回填；全部本地，未 `git push`**。远端 `origin/cpp-frontend` 仍为 `e5723b4`（S0 收口态）。前置设计与决策见 [`w53-pre-design.md`](w53-pre-design.md)。日志目录：`tmp/s17/`。

## 一、提交序列（本地，未推送）

| 片 | commit | 内容 | fast 门禁 |
|---|---|---|---:|
| S1.0 | `ee02d7b` | A/B 报告归档 + A2 `lex_is_keyword` 19 桶首字符 switch + 共享头进缓存键 | 285/0，433.0s |
| S1.1 | `02ad090` | 17 项 `fixed_char_buf` 复用/删除（182→165；硬上限 182/353 不动） | 285/0，438.5s |
| S1.2 | `a16cf63` | A3 `<<=`/`>>=` 最长前缀修正 + 快照仅迁移 1 条 + IR 移位支持/值位置诚实拒收 | 286/0，406.5s |
| S1.3 | `7916264` | B2-a 32+3 共享助手无损抽到 `cpp/c/cpp_frontend_core.c`（921 行） | 286/0，412.7s |
| S1.4 | `c978f98` | B3 P0 宿主单入口 `tools/trirv_driver.c` 门面 + 边界锁 | 287/0，393.1s |
| S1.5 | `14bc475` | B3 P1 宿主 in-process 合流（`TRV_UNIFIED_INPROCESS`）+ guest 双镜像保留 | 288/0，390.2s |
| S1.6 | `d06d8f3` | B2-b HIR-only oracle 改绑（348 条）+ 宿主 tricpp 薄别名 + 恢复 tag | 289/0，413.5s |

- 恢复 tag：`w53-s15-pre-cfront @ 14bc475`（cfront 退役前回滚点）。
- 全程未触碰 `cc/hir.h` / `cc/hir.c`，未新增 HIR 节点，未改 HIR 私有编码。
- 快照核对：`tests/golden/frontend-frozen.json` 144 条 `lexer_sha256` 中**仅** `shift-assign` 变化（`3f958a40…` → `5804b67e…`），其余 143 条未动（A3 熔断线未触发）。

## 二、S1.7 定向核验读数

| 项 | 读数 | 证据 |
|---|---|---|
| fast 全量（fast 套） | **289/0，413.5s**（含新增 `w53_shift_assign`/`w53_driver_p0`/`w53_driver_p1`/`w53_hir_oracle`） | S1.6 pre-commit 输出 |
| `selfhost_heap` | **17/0，rc=0**：峰值 **14,296,383 / 50,266,112 = 28.441%**（解析完成 14,236,497 → 编译峰值 14,296,383；容量余量 35,969,729 tryte） | `tmp/s17/heap.log` |
| `selfhost_l3` 固定点 | **PASS，rc=0**：stage1 电池 29/0、stage2 电池 29/0、stage2≡stage1 逐字节、样例/电池一致；探针期望值 oracle 23/0（跳过 3 个目标专属形态）；hermetic 默认关未跑 | `tmp/s17/l3.log` |
| C2（`TRV_PA_SELF_COMPILE=1`，毒化关/开） | **PASS，26/0**：毒化关 **63,415,154,160 步** / 毒化开 **63,834,174,470 步**（delta +419,020,310 / +0.661% / **1.00661×** ≤1.25；70e9 帽内余 6,165,825,530 步；两遍产物逐字节相同） | `tmp/s17/c2.log` |
| `diffid`（宿主 gcc + ASan/UBSan 候选） | **成立，rc=0**：输入 54 例；基线接受 53（拒 `declit_whitebox.c`）；目标文件相同 53 / 不同 0；最终链接接受 4、相同 4 / 不同 0；ASan/UBSan 报错 0；自编译输入 1,285,803 B `944c5840dc4d2f30…` | `tmp/s17/diffid.log` |
| `hir_dual` | **765/0** | `tmp/s17/hir_dual.log` |
| `cpp_ir_dual`（双轨锁，含 golden 348 条） | **2438/0** | `tmp/s17/cpp_ir_dual.log` |
| `w53_hir_oracle`（HIR-only，不经 mode0，348 条 golden） | **8/0**（含薄别名 unified 字节相等/--version/usage 检查） | `tmp/s17/hir_oracle.log` |
| S1 专项锁 | `w53_shift_assign` **11/0**、`w53_driver_p0` **15/0**、`w53_driver_p1` **12/0** | `tmp/s17/w53_*.log` |
| `selfhost_std_lock` | **219/0** | `tmp/s17/std_lock.log` |
| `unsafe_block_lock` / `--red` | **31/0 / 33/0**；实测 `unbounded_strfmt` 30/31、`fixed_char_buf` 165/182、`raw_ptr_cast` 138/140，合计 **333/353** | `tmp/s17/unsafe.log` / `unsafe_red.log` |

- `diffid` 较 B6 多 1 个输入与 1 个被接受输入（新增 `cpp/c/cpp_frontend_core.c` 进入 `cpp/c/*.c` 输入面；旧基线拒绝项仍为 `tests/corpus/declit_whitebox.c`）。
- C2 相对 B6（`tmp/w52_probe/b6_phase_arena_c2.log`：60,242,296,038 / 60,661,127,924）分别上升约 +5.27% / +5.23%；未触发硬熔断线，本轮未定位该步数变化原因，登记为后续性能观察项（A2 预估 19 桶为降，本轮未复测变体归因，不把推测写成结论）。

## 三、BASE-A2 / B1 评估（S1.7）

- 实测：`fixed_char_buf` **165/182**、汇总 **333/353**（较硬上限余 17 + 20 = 37 格；B1 实际目标 ≤165 达成，硬上限未抬）。
- 评估结论：**本轮不将 `unsafe_block_lock.py` 的 `BASELINE` 下调到 165/333**，保持 182/353 硬上限与现有锁定口径。理由：① 用户拍板硬上限 182/353 不改；② 当前 `BASELINE` 是防回潮上限，实际水位 333 已由读数锁记录，下调会把后续 W5.3 片锁成净零并需要额外改锁；③ 是否在 W5.3 全收口后把基线收紧到实际值，留用户专项裁决。后续若决定下调，须同步更新 `tests/unsafe_block_lock.py`、`docs/arch/unsafe-surface.md` 并跑 `--red`。

## 四、B2／B3 退场进度与挂账（按允许条款）

已完成（无阻断项）：
- 宿主 `tricpp` 独立 cpp-only 编译**退役**：`build_cport()` 返回 `tricpp-unified-<key>` 薄别名，内容 = `build_unified_driver()`（`cc.c` main 改名 `trirv_cc_main` + `cpp/c/*.c` incl. `tricpp.c` main 改名 `trirv_cpp_main` + `tools/trirv_driver.c`）；argv[0] 基名 `tricpp*` 路由 C++ 模式，`--version`/无参 usage/exit code/产物逐字节不变。`tests/cpp_byvalue_guard.py` 也改走共享别名，不再私建宿主 cpp-only 二进制。
- oracle 改绑过渡：新增 `tests/w53_hir_oracle.py` 以 HIR-only（tricpp 默认 `.hir` → `trirv_cc --hir`，全程不设 `TRV_CPP_IR=0`、不写 `.c`）逐条校验 `tests/golden/cpp_ir_dual_sha.json` 全部 348 条（C 1 + M 47 + S 12 + Y 288）并保留 `G.report` 自证；现有 `cpp_ir_dual` 双轨锁仍保持 2438/0，未删旧锁。
- 恢复点 tag `w53-s15-pre-cfront` 已打。

阻塞项（**不删文件，保留最小代码**，本轮未执行删除；S1.7 汇总列明）：
- `cpp/c/cpp_lower_*.c` **12 文件 / 2,514 行**（`call/ctor/eh/eh_stmt/emit/expr/globals/meta/stmt/switch/tu/vtbl`）保留：`cpp_selftest.c` 的 `selftest-units` 仍调用已抽出的共享助手，且 mode0 C 文本路径仍被下列门禁/工具实际使用：
  - 测试：`cpp_ir_dual.py`、`cpp_mode0_golden.py`、`x2_default_direct.py`、`cpp_cross_backend.py`、`cpp_frontend_e2e.py`、`cpp_byte_identity_wl.py`、`cpp_cport_lower.py`、`cpp_cport_e2e.py`、`cpp_cport_types/sema/cli/capacity/diagcodes/scale/reject/lexer/parse/units.py`、`t2b3_vroot.py`、`cpp_ir_gate_negative.py`、`tcc_cpp_fuzz.py`、`selfhost_l2.py`、`selfhost_l2_tcc.py`、`tcc_hermetic.py`、`w52_diag_kernel.py`、`cpp_byvalue_guard.py`；
  - 工具：`tools/routeb_golden.py`（冻结工具仍按历史树自己的工具链构建）、`tools/coverage_cport.py`、`tools/audit_cport_fuzz.py`、`tools/audit_cpp_subset.py`、`tools/audit_probe.py`、`tools/cpp_oracle_diff.py`、`tools/cpp_oracle_strict.py`、`tools/oracle_coverage.py`、`tools/lower_freeze.py`、`tools/x1_fallback_classify.py`、`tools/x1_preflight.py`、`tools/ir_coverage.py`。
- `cpp/c/tricpp.c` 独立 `main` 保留（guest 自举 `tricpp.trv` 仍按原双镜像路径用现源编；宿主矩阵仅通过统一驱动 `-Dmain=trirv_cpp_main` 复用）；`lower_tu_run` 与 `cpp_lower_*.c` 的 C 文本生成代码保留。
- guest 单入口合流（B3 P2）**延后**：现源双前端合入一个 guest 镜像粗估超 33% 硬停，按决策等流式/SPLIT-CC 压降后实测 ≤33% 再合；本轮保持 `trirv_cc` 与 `tricpp.trv` 双镜像。
- 旧 oracle 退役/删除（B2 第 4–6 步中涉及删除与调用方迁移的部分）待上述测试/工具改绑或获专项批准后另行执行。

## 五、六条硬熔断线核对

1. **堆**：`selfhost_heap` 实测 14,296,383 = **28.441%**（S1.0 14,271,363 → S1.1 14,296,383 → S1.7 同值）；33% 硬停（16,587,817）未触发，无单跳 ≥1.0 点（+25,020 = +0.05 点）。
2. **C2**：毒化关/开 63,415,154,160 / 63,834,174,470 步，均低于 70e9（开读数余 6.17e9 > 5e9）；开销比 1.00661× ≤ 1.25；`>70e9` 与 `>1.25×` 均未触发（较 B6 的步数上浮已登记见 §二）。
3. **BASE-A2 / fixed_char_buf**：实测 333/353（fixed_char_buf 165/182、unbounded 30/31、raw_cast 138/140），未超上限；基线未抬、未下调。
4. **A3 快照**：144 条中仅 `shift-assign` 1 条变化，无第 2 条。
5. **共享助手**：32+3 清单内搬移至 `cpp_frontend_core.c`，`cpp_ir_dual`/`hir_dual`/`cpp_cport_*` 链通；未发现清单外硬依赖。
6. **P1 in-process**：unified 链接与分派通过，无无法局部隔离的全局状态冲突；guest 双镜像保留。

未触发任何熔断线；未改 `cc/hir.h` / `cc/hir.c`、未新增 HIR 节点。

## 六、停点

- 本地提交：`ee02d7b..d06d8f3`（7 笔代码/测试）+ 本 S1.7 docs-only 回填提交；**未执行 `git push`**，远端 `origin/cpp-frontend=e5723b4`。
- 待用户批准后再决定是否推送；全量门禁由 pre-push 钩子在获准推送时执行，本页不宣称已全量通过或已推送。
