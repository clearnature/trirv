# W5.3 / S1 收口与里程碑定向核验（2026-12-25）

状态：**S1.0–S1.7（`ee02d7b..5233721`，8 笔）已通过唯一一次全量门禁并推送至 `origin/cpp-frontend`（312/0 PASS，1576.1s，日志 `tmp/push-full-20261225-093158.log`）；本页为推送后的独立 docs-only 回填（plain push，不触发第二轮全量）**。前置设计与决策见 [`w53-pre-design.md`](w53-pre-design.md)。日志目录：`tmp/s17/` 与全量日志。

## 一、提交序列（已推送 `ee02d7b..5233721`）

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

### 全量门禁与推送（2026-12-25）

- 命令：`TRV_GATE_FULL=1 git push origin cpp-frontend`（pre-push 里程碑全量，独占串行）。
- 汇总：**合计 312 套，用时 1576.1s：PASS 312，FAIL 0，XFAIL 0，XPASS 0，TIMEOUT 0，MISS 0**；日志 `tmp/push-full-20261225-093158.log`。
- 推送：`ee02d7b..5233721`（8 笔）至 `origin/cpp-frontend`（remote `5233721`）；随后本 docs-only 回填 plain push（`.githooks/pre-push` 日常放行，不触发第二轮全量）。
- 重套件实测：`cc_deep_heavy` 261.93s、`selfhost_heap` 537.43s（17/0，峰值 14,296,383）、`selfhost_l3` 562.45s、`w41_streaming_memory` 496.97s、`w41d_phase_arena` 80.15s（默认 23/0）、`cpp strict oracle` 126.77s、`hir_general_c` 112.89s。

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

## 六、推送与停点

- 已执行唯一一次全量并推送：`ee02d7b..5233721`（8 笔）至 `origin/cpp-frontend`（pre-push 全量 312/0、1576.1s，日志 `tmp/push-full-20261225-093158.log`）；本页及其 D2 补记为推送后的独立 docs-only 回填提交（plain push，不触发第二轮全量）。
- 全量通过后未再改源码；C2 斜率归因等后续只读分析落在 `tmp/s17_attr/`，不混入本批提交。

## 七、D2 三处记账补记（推送后核实）

### 7.1 S1.2 shift-assign 实际路径（lowering 支持 + 值位置诚实拒收）

- `cpp/c/cpp_ir_expr.c` 的 `ir_bin_op` 新增 `<<`→`SHL`、`>>`→`SHR` 两条移位 lowering；`cpp/c/cpp_ir_gate.c` 的 `g_self_update` 放行局部变量语句位置复合赋值 `+ - * / % << >>`（即 `+= -= *= /= %= <<= >>=`）；`&=`/`|=`/`^=` 未放行（诚实拒收）。
- `tests/w53_shift_assign.py` 锁定：mode0/mode1 `.trv` 逐字节相同、VM 退出码 6（`18 >>= 2` → 2，再 `<<= 1` → 6，按目标三值 `×3^k/÷3^k`）；值位置 `(x >>= 1)` 明确报 `形状不在本批直出范围`、非零退出且不生成 `.hir`。结论：**语句位置已补 lowering 支持，值位置保留诚实拒收**（不是整条路径纯拒收）。

### 7.2 两处计数核实（含前提订正）

- `diffid` 输入 53→54：新增输入是 **`cpp/c/cpp_frontend_core.c`**（S1.3 抽出的共享助手文件；当前 `1 cc/cc.c + 5 tests/corpus + 48 cpp/c = 54`），基线接受数 52→53、对象层 53 相同 / 0 不同；`tests/corpus/declit_whitebox.c` 是此前 53 输入时已存在的唯一拒收项，**不是新增拒收**。
- `selfhost_std_lock` 仍 **219/0**；共享助手文件**不在 `CORE_SOURCES` 扫描清单**：`selfhost_std_lock.py` 范围是 Stage0 种子 `cc/` 核心（`compiler_sources(CC_DIR)` 只遍历 `cc/`；`CORE_SOURCES` 仅列 `cc.c/cc.h/type/arena/hir/wide/declit/lex_kernel/diag_kernel`）。`cpp/c/cpp_frontend_core.c` 属 C++ 前端，不是 guest `trirv_cc` 自举源码，没有“漏加 `CORE_SOURCES`”这一动作；219/0 与该文件无覆盖关系。它当前由 `unsafe_block_lock`（扫描 `cpp/c/*.c`，计入 165/182）、`cpp_ir_dual`/`w53_hir_oracle`/`cpp_cport_*`、`_build_cache` 缓存键、`selfhost_build`/`selfhost_compile`（guest `tricpp.trv` 全量 amalgam）、`diffid`（`cpp/c/*.c` 输入）覆盖。若要把 C++ 前端纳入同款实现标准锁，须另立范围扩展（新增 `cpp/c` 扫描面与断言基线），不在本次 docs 回填内。

### 7.3 `cpp_lower_*.c` 12 文件 / 2,514 行阻塞矩阵

| 文件 | 行数 | 保留函数/角色 | 文件特有直接阻塞 |
|---|---:|---|---|
| `cpp_lower_call.c` | 224 | `l_call/l_args/l_recv_expr/l_this_member/l_this_recv/l_member_obj` 等 C 文本调用/接收者 lowering | mode0/`--text`（`lower_tu_run`→`l_expr`→`l_call`） |
| `cpp_lower_ctor.c` | 302 | `l_emit_ctor_protos/l_emit_ctors/l_emit_dtor` 及辅助 | mode0/`--text` C 文本 ctor/dtor 发射 |
| `cpp_lower_eh.c` | 335 | `l_eh_guard/ckpt/tmp/cond/group/take_decls/...` C 文本 EH 辅助 | mode0/`--text` EH 路径 |
| `cpp_lower_eh_stmt.c` | 510 | `l_eh_new_cleanup/l_eh_hoist_pre/eh_try/l_eh_stmt` | mode0/`--text` EH；`tests/hir_agginit.py` TARGET_FNS 显式列本文件 `eh_try/l_eh_stmt` |
| `cpp_lower_emit.c` | 27 | `l_obj_as_ref`（对象值参→指针形） | mode0/`--text`（`cpp_lower_ctor.c:30`、`cpp_lower_tu.c:24` 调用） |
| `cpp_lower_expr.c` | 191 | `l_expr/l_expr_core/l_addr_expr/l_upcast_expr` | mode0/`--text` 表达式 lowering |
| `cpp_lower_globals.c` | 55 | `l_emit_globals/l_emit_eh_prologue` | mode0/`--text` 全局/EH prologue 发射 |
| `cpp_lower_meta.c` | 57 | `l_alloc_expr/l_slot_decl/l_slot_impl` | mode0/`--text` 类/slot 辅助 |
| `cpp_lower_stmt.c` | 373 | `l_stmt/l_stmt1/l_stmts/l_body_scope/l_scope_dtors/l_exit_dtors/l_live_dtors/l_value_args/l_eh_ret/l_ret_stmt/hoist_pre/...` | mode0/`--text`；`tests/hir_agginit.py` TARGET_FNS 显式列 `l_body_scope/l_stmt/l_stmt1` |
| `cpp_lower_switch.c` | 34 | `l_switch_stmt` | mode0/`--text`；`tests/hir_agginit.py` TARGET_FNS 显式列 `l_switch_stmt` |
| `cpp_lower_tu.c` | 220 | `lower_tu_run` + `emit_methods/emit_free_funcs/decl_class/build_main` | `tricpp.c` 的 `TRV_CPP_IR=0`/`--text` 主入口；全部 mode0/`--text` 套件与 guest `--text` 路径 |
| `cpp_lower_vtbl.c` | 186 | `vappend/l_emit_vtbls/l_ctor_vset/l_emit_thunks` | mode0/`--text` 虚表/RTTI/thunk C 文本发射（HIR 侧另有 `ir_*` 镜像，不直接调用） |

- **共同阻塞（12 文件）**：`cpp_lower_tu.c::lower_tu_run` 通过 `cpp/c/tricpp.c` 的 `TRV_CPP_IR=0`/`--text` 入口走 C 文本路径；宿主统一驱动别名与 guest `tricpp.trv` 都按 `cpp/c/*.c` glob 编入这些文件。`cpp_selftest.c` 的 `selftest-units` 仅引用已抽到 `cpp_frontend_core.c` 的共享助手（`l_flat/l_type_c/l_render_ret/l_decl_param`），**不再直接阻塞这 12 个文件**（它阻塞的是核心文件必须保留）。
- **显式 mode0/`--text`/`lower_tu_run` 测试与工具（本轮检索）**：`tests/cpp_ir_dual.py`、`cpp_mode0_golden.py`、`x2_default_direct.py`、`cpp_cross_backend.py`、`cpp_frontend_e2e.py`、`cpp_byte_identity_wl.py`、`t2b3_vroot.py`、`cpp_ir_gate_negative.py`、`tcc_cpp_fuzz.py`、`cpp_byvalue_guard.py`、`cpp_cport_capacity.py`、`cpp_cport_cli.py`、`cpp_cport_e2e.py`、`cpp_cport_scale.py`、`selfhost_l2.py`、`selfhost_l2_tcc.py`、`tcc_hermetic.py`、`w53_shift_assign.py`、`w53_driver_p1.py`；工具 `tools/audit_cport_fuzz.py`、`audit_cpp_subset.py`、`coverage_cport.py`、`cpp_oracle_diff.py`、`cpp_oracle_strict.py`、`ir_coverage.py`、`lower_freeze.py`、`oracle_coverage.py`、`routeb_golden.py`、`x1_fallback_classify.py`、`x1_preflight.py`；`tests/cpp_cport_lower.py` 经 `tools/lower_diff.sh` 走 C 文本 golden；`selfhost_l2*`/`tcc_hermetic` 的 guest `--text` 路径同样依赖。
