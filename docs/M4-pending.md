# M4 未完成清单（M4-pending）

> **口径（BASE-A3，2026-12-22）**：本页的覆盖/通过/完成数为**语料内已测**（所列套件与提交），不代表全语言正确；
> 口径与证据表见 [`arch/silent-miscompile-catalog.md`](arch/silent-miscompile-catalog.md) §6。

规则（用户 2026-12-10 裁决）：M4 的图与不变量**增量建**，每建一块就在这里销一项；**清单清零才算 M4 的图建完**。
一项算销掉的条件 = 三对应齐了：图里有位置、[`INVARIANTS.md`](INVARIANTS.md) 有条目（含违反检测方式）、
[`tests/matrix/`](../tests/matrix/README.md) 有对应形状。缺一不算。

**W3.8 状态（2026-12-23）**：仍归 M4 的 **14 项全部销项（14/14）**（证据见 §W3.8 销项证据）；
2026-12-14 裁决转 M3 的 11 行保留指针、不计入 14/14；**17 份 EH TU 按 RFC-M4-01 路径 B 在
§待做（M5）逐份登记**。状态图例：`[x]`＝M4 已销（三对应齐）；`[x]`（转 M3）＝迁出 M4、
验收归属 M3；**上述四表（图 / 不变量 / 硬门禁 / 形态矩阵）不再有未销的 M4 项**；§性能待办与
§浮点转换遗留待办里的 `[ ]` 观察项/未来触发性待办不在 14 项内，照旧单列、不隐没。
骨架在 [`docs/arch/m4-skeleton.md`](arch/m4-skeleton.md)，硬门禁在 [`docs/hard-gates.md`](hard-gates.md) §M4。

**2026-12-17 状态（S3 + X1-T0a）**：X1 三前置（F3 已合并 / `hir_dual` 覆盖 491/513 = 95.7% / 堆 42.81% ≤ 49%）已满足；**X1-T0a 首批已落地并推送**（`4eb4f94`，RFC-M4-02 条件绑定实现批次：生产者 `cpp/c/cpp_ir_emit.c` + 消费者 `cc/cc.c --hir` / `cc/hir.c hir_verify` 最小真实现 T1–T5/T9/T10 + `tests/cpp_ir_dual.py` 19/0；堆 22,162,347 = 44.09%；远端 `2eded27`）；X1 后续 T0b→T2 待开；`RFC-M4-01` 已受理未实现；C 侧 ABI 语义（N-M4-2/3/4）待 M3-10；C++ 侧 ABI 与完整规范 `STD-TRV-ABI-01` 见 [`arch/abi-stability-status.md`](arch/abi-stability-status.md)。

**2026-12-20 状态（完成度审核实测，[`arch/m3-m4-completion-audit.md`](arch/m3-m4-completion-audit.md)）**：W1a–W3 / X0 已合流；蓝图两条量化闸门成立（Golden 130 恒等、L1 / L2 自译全绿）；X1 进行中；X2、W4 未做。**覆盖率一律分三口径写，不单写「100%」**：(a) C++ 直出 IR（`TRV_CPP_IR=1`）77 条正例整文件 **57 / 77 = 74.0%**（去异常 57 / 60）；(b) C 前端 IR 路径消费降级 C **513 / 513**；(c) C 前端 IR 路径消费一般 C **607 / 2,010 = 30.2%**（审核时 606 / 2,006、106 份里 5 异 + 1 段错误，矩阵 #103 / #104；2026-12-20 修复批次 H1 / H3 / H2 之后：105 份逐字节相同、唯一例外是等价差异、0 崩溃，见审核页 §十）。本清单 25 行里 11 行已转 M3，**仍归 M4 的 14 行 0 销项**。W4 口径（用户裁决）：先解耦 12 个门禁套件对 Python 前端的活对照，真删目录排在 X2 之后。T2-b-3 与新特性推进暂停。

**2026-12-14 用户裁决（M3 回补迁移）**：原列在 M4 的 `N-M4-1`、`N-M4-2`、`N-M4-3`、`N-M4-4`、`G-M4-1`、`G-M4-2`、`G-M4-3` 以及 `G-M4-4` 的 C 侧部分，随 M3 Typed 地基回补（F1–F5）收回 M3 销项；两条窄化缺陷 `DEF-CAST-NARROW-CONST-01` / `DEF-CAST-NARROW-STATIC-01` 并入 F1。总排期与并行纪律见 [`M3-M4-PARALLEL.md`](M3-M4-PARALLEL.md)。

**2026-12-22 用户裁决（W3.1/W3.4/W5.1 更新）**：
- **W3.1 虚根 = 方案 A（cfront 式前缀虚根，A 子对象偏移 18）**；详细设计 `docs/arch/t2b3-vroot-layout.md`（红锁先行：test28/31 兼容；偏移 18 写死；与现有 TriRV C++ lowering ABI 对齐说明；不宣称为 Itanium C++ ABI）。
- **W3.2 T2-b-3 虚根完成（2026-12-22）**：方案 A（前缀头 0/9/18）模式 0 + X1 镜像；红锁 `tests/t2b3_vroot.py` 45/0（基线 18/27），`cpp_mode0_golden` 793/0、`cpp_ir_dual` 2062/0、`x1_preflight` 513/513、`selfhost_build`/`l2` PASS；不改 HIR 节点/ABI；T2-b-4 右值源未做；下一步按序 W3.3 → W3.6 → W3.7 → W3.8。见 [`arch/t2b3-vroot-layout.md`](arch/t2b3-vroot-layout.md) §6。
- **W3.3 非异常最后 3 份语料完成（2026-12-22）**：`test23`/`test29`/`test77` 并入 X1 模块集（48 文件 / 267 函数 / 4674 节点，两轨逐字节 + HIRFN 全 1）；整文件直出 **60 / 77 = 77.9%**，非异常 **60 / 60**；`cpp_ir_dual` 2095/0、门禁负例 110/0（`--red` 142/0）、`x1_preflight` 513/513、`selfhost_build`/`l2` PASS；`--hir` 装载器放开 `BIN sub=-2` 单子节点并加 T1 规则。见 [`arch/w3.3-non-eh-corpus-closure.md`](arch/w3.3-non-eh-corpus-closure.md)。下一步 **W3.6**。
- **W3.6 W4 活对照解耦完成（2026-12-22）**：预审 12 套 + 清单外 4 套与 9 工具全部改为 Golden `lowered_sha256` / 冻结快照 / C 前端（`tests/_frozen_frontend.py` + `tests/golden/frontend-frozen.json` 95,024 B）；`git grep transpiler.py` 仅剩说明性历史记录；`selfhost_l2` 77/53、`selfhost_l2_tcc` 77/53、`cpp_frontend_e2e` 260/0、`cpp_cport_e2e` 76/0+54、`oracle_strict` PASS、`audit_cport_fuzz` 500/0；`cpp_audit` 41/0；C 前端修模板递归提前入册与重检查全局作用域（`cpp_sema_tmpl2.c`/`cpp_sema_check.c`/`cpp_sema.h`）；无 `cc/cc.c`/HIR/ABI 改动。见 [`arch/w3.6-live-oracle-decoupling.md`](arch/w3.6-live-oracle-decoupling.md)。下一步 **W3.7**。
- **W3.7a X2 默认直出完成并推送（2026-12-22，`5abf9dc`）**：`tricpp` 默认 Typed-HIR 直出，`TRV_CPP_IR=0`（host）/`--text`（guest）C 文本逃生舱；模式键进 `_build_cache.compile_env_key` + `ensure_trvo` 脏缓存负例；红锁 `tests/x2_default_direct.py` 10/15 红 → 31/0；`cpp_ir_dual` 2095/0、`cpp_ir_gate_negative` 110/0、`cpp_mode0_golden` 793/0、`t2b3_vroot` 45/0、`cpp_frontend_e2e` 263/0、`selfhost_l2`/`l2_tcc` 77/53、`tcc_cpp_fuzz` 40/0、`hir_dual` 1144/0、`std_lock` 217/0、BASE-A2 351/353、`diffid` 52/52+4/4+ASan0；隔离 worktree 全量 **284/284 PASS（925.9s）**，`selfhost_heap` 17/0 **31.75%**、W4.1 17/0、L3 固定点 PASS；`cpp/src`/`transpiler.py` 保留待 W3.7b。见 [`arch/w3.7a-x2-default-direct.md`](arch/w3.7a-x2-default-direct.md)。下一步 **W3.7b**（零引用扫描 + 删目录 + 冻结套件含 `--red` + 全量）。
- **W3.7b 删除 Python 前端完成并推送（2026-12-22，`7ab0e54`）**：`cpp/src/`（7 模块 6,292 行）+ `cpp/transpiler.py`（58 行）物理删除；活跃引用扫描 0（仅历史文档文字/`test08a` 注释词/本地工具假阳性），删后冻结套件全绿（含 `--red` 142/0 ×1、XPASS 假条目自证）、`audit_cport_fuzz` 500/0；隔离 worktree 全量 **284/284 PASS（924.2s）**、`selfhost_heap` 31.75%、W4.1 17/0、L3 固定点 PASS；归档标签 `archive/pre-w4-python-oracle @ b3723f7` 保留；17 份 EH 仍按 RFC-M4-01 路径 B 豁免至 M5。见 [`arch/w3.7b-python-frontend-removal.md`](arch/w3.7b-python-frontend-removal.md)。下一停点后再开 **W3.8**（M4-pending 14 项 + EH 豁免记录 + M4 终验）。
- **W3.8 M4-pending 14 项清零 + M4 终验（2026-12-23，`c62bfc6`）**：仍归 M4 的 14 项三对应齐（图 1–4/不变量 N-M4-5/6/7/G-M4-4/矩阵 3 项），逐项锚点见 §W3.8 销项证据；新增 `tests/matrix/c23.c`/`float.c`/`abi_callconv.c`（`cc_matrix.py` 167/0）、`tests/musl_boundary_lock.py`（8/0，`--red` 5/0）、`tests/debug_info_boundary_lock.py`（6/0，`--red` 4/0）；17 份 EH TU 按 RFC-M4-01 路径 B 在 §待做（M5）逐份登记；M4 终验（隔离全量 286 套、L3 固定点、diffid、四账/账本）见 [`arch/w3.8-m4-pending-closure.md`](arch/w3.8-m4-pending-closure.md)。
- **W3.4 / RFC-M4-01 = 路径 B（延迟到 M5）**：**17 份带异常处理 TU 暂时豁免**（不在 X2 验收内、不删 RFC-M4-01 受理状态）；非异常先推进，顺序 **W3.3 → W3.6 → W3.7 → W3.8**；**M5 阶段实现 RFC-M4-01**。17 份异常 TU 仍保留在本清单「待做（M5）」栏，不隐没、不算销项。
- **W5.1 范围收缩（W5-1 实测 50.86% 撞 50% 硬红线）**：W5.1 实现+实测（2026-12-22）：**W5.1a（token 段治理）完成**——token 段 **2 段=368,640 tryte ≤5M**、全量 281/281；**W5.1b-3（postasm 相位内存治理：`CG.RECF_SLABS` / prog / 标签表）完成**——T1/T2/T3 将 377K 总峰值从 46.29% 降至 **38.60% = 19,404,756 tryte ≤40%**（余量 1.40 点 / 701,688 tryte）；W5.2/W5.3 解除阻塞待启动。见 [`arch/w51b-postasm-result.md`](arch/w51b-postasm-result.md)、[`arch/w5.1-token-segment-recon.md`](arch/w5.1-token-segment-recon.md)、[`arch/w5.1b-postasm-inventory.md`](arch/w5.1b-postasm-inventory.md)。

## 图

| 状态 | 项 | 完成条件 |
|---|---|---|
| [x] | 图 1 C23 特性处理阶段分布：逐特性填「落在哪一段」 | 每个已支持的 C23 特性有阶段标注（读代码得出，不是猜的）；其余 C23 关键字 / 属性盘出完整清单。**W3.8 销**：`docs/arch/m4-c23.md` §1/§2 |
| [x] | 图 1：C23 关键字 / 属性的语义不变量（N-M4-6）逐条写 | 每个关键字 / 属性一条：陈述 / 证据 / 检测。**W3.8 销**：`docs/arch/m4-c23.md` §2（14 行陈述/证据/检测） |
| [x] | 图 2 浮点数据流：Lower 段补全 | M3.5 TF45 双轨解封后：F 指令选择、舍入、调用约定画进图。**W3.8 销**：`docs/arch/m4-float-dataflow.md` |
| [x]（转 M3） | 图 2：浮点折叠一致（N-M4-1 / G-M4-1）建多列差分 | 2026-12-14 裁决转 M3 F4/F1；M4 不再销项（M3 侧见 `M3-M4-PARALLEL.md`） |
| [x] | 图 3 musl 边界：盘点接口 | 核心与兼容层之间的全部接口点列全（现在是「C 源文本 + ABI + .trvo」一句概括）。**W3.8 销**：`docs/arch/m4-musl-boundary.md` §2 `MUSL-IF-1..6` |
| [x] | 图 3：musl 不污染核心（N-M4-5）的检测 | 锁里有「`cc/` 不出现 musl 内部符号名」一类检查，或等价的机检。**W3.8 销**：`tests/musl_boundary_lock.py`（`--red` 5/0） |
| [x] | 图 4 ABI 边界：独立成页 | 五条边界各自的代码位置与守着它的校验 / 套件填全；与 STD-TRV-ABI-01 逐条对得上（G-M4-4）。**W3.8 销**：`docs/arch/abi-boundary.md` |
| [x]（转 M3） | 图 4：调用签名匹配（N-M4-2 / G-M4-2） | 2026-12-14 裁决转 M3 F4 T7（M3-10/W2.4-F4 已落，见 `M3-M4-PARALLEL.md`） |
| [x]（转 M3） | 图 4：sret 类型一致（N-M4-4） | 2026-12-14 裁决转 M3 F4 T8（`tests/cc_hir_f4_lock.py` 25/0） |
| [x]（转 M3） | 图 4：`.trvo` 解码一致（N-M4-3 / G-M4-3） | 2026-12-14 裁决转 M3 F4；`tests/cc_trvo_link.py` H 组 + `tests/trvo_e2e.py` T9b |
| [x] | 图 4：调试信息与优化 Pass 的交互（N-M4-7） | 先核清 `debugger/` 与产物的关系，再写约定。**W3.8 销**：`docs/arch/m4-debug-pass.md` + `tests/debug_info_boundary_lock.py` |

## 不变量

| 状态 | 编号 | 陈述（规划） | 检测 |
|---|---|---|---|
| [x]（转 M3） | N-M4-1 | 浮点折叠宿主 / guest 一致 | 2026-12-14 裁决转 M3 F4/F1；M3 侧证据见 `M3-M4-PARALLEL.md`；浮点运行期数据流见 `docs/arch/m4-float-dataflow.md` §2 |
| [x]（转 M3） | N-M4-2 | 调用点实参类型 / 个数与签名一致 | 2026-12-14 裁决转 M3 F4 T7：`tests/cc_hir_f4_lock.py`（T7 负例）25/0 |
| [x]（转 M3） | N-M4-3 | `.trvo` 导入的类型串与本地 Type 解码一致 | 2026-12-14 裁决转 M3 F4：`tests/cc_trvo_link.py` 57/0 H 组 + `tests/trvo_e2e.py` 36/0 T9b + `cc_trvo_param.py` 26/0 |
| [x]（转 M3） | N-M4-4 | sret 隐藏指针类型与返回类型一致 | 2026-12-14 裁决转 M3 F4 T8：`tests/cc_hir_f4_lock.py`（T8 负例）25/0 |
| [x] | N-M4-5 | musl 兼容层不污染核心 | **W3.8 落地**：`tests/musl_boundary_lock.py` 8/0（`--red` 5/0）；`docs/arch/m4-musl-boundary.md` §3 |
| [x] | N-M4-6 | C23 关键字 / 属性语义 | **W3.8 落地**：`docs/arch/m4-c23.md` §2（每项陈述/证据/检测）；`tests/matrix/c23.c` 12 形状；`tests/c11_c23_cc.py` 40/0、`c23_features_diff.py` 63 例 |
| [x] | N-M4-7 | 调试信息与优化 Pass 的交互 | **W3.8 落地**：`tests/debug_info_boundary_lock.py` 6/0（`--red` 4/0）；`docs/arch/m4-debug-pass.md` |

## 硬门禁

| 状态 | 编号 | 名称 |
|---|---|---|
| [x]（转 M3） | G-M4-1 | 浮点折叠一致（**2026-12-14 收回 M3 F1/F4**；验收归属 M3，见 `docs/M3-M4-PARALLEL.md`） |
| [x]（转 M3） | G-M4-2 | 调用签名匹配（**2026-12-14 收回 M3 F4**；`tests/cc_hir_f4_lock.py` T7） |
| [x]（转 M3） | G-M4-3 | `.trvo` 解码一致（**2026-12-14 收回 M3 F4**；`cc_trvo_link` + `trvo_e2e`） |
| [x] | G-M4-4 | ABI 边界图 + 校验（**2026-12-14：C 侧收回 M3 F5；C++ 侧留 M4**）。**W3.8 销（C++ 当前子集）**：`docs/arch/abi-boundary.md` + `tests/abi_lock.py` 40/0 + `tests/cc_hir_f4_lock.py` 25/0 + `tests/matrix/abi_callconv.c` 10 形状 + `tests/t2b3_vroot.py` 45/0 等；EH 展开 ABI 按 RFC-M4-01 路径 B 在 §待做（M5） |

## 形态矩阵

| 状态 | 模块 | 完成条件 |
|---|---|---|
| [x] | 浮点 | **W3.8 建**：`tests/matrix/float.c`（5 正例 + 5 边界，10 形状；`cc_matrix.py` 167/0） |
| [x] | C23 关键字 / 属性 | **W3.8 建**：`tests/matrix/c23.c`（6 正例 + 6 边界，12 形状；宿主 `-std=c23`；索引见 `tests/matrix/README.md`） |
| [x] | ABI / 调用约定 | **W3.8 建**：`tests/matrix/abi_callconv.c`（6 正例 + 4 边界，10 形状） |

## W3.8 销项证据（M4 仍归 14 / 14）

| # | 项 | 图 / 不变量 / 门禁 | 可复现证据（提交与套件） |
|---|---|---|---|
| 1 | 图 1 C23 特性处理阶段分布 | 图 1；本页第 1 行 | `docs/arch/m4-c23.md` §1；`tests/cc_matrix.py` c23 模块 12 形状；`tests/c11_c23_cc.py` 40/0；`tests/c23_features_diff.py` 63 例 |
| 2 | 图 1 C23 关键字 / 属性语义（N-M4-6） | 图 1；N-M4-6 | `docs/arch/m4-c23.md` §2（14 行陈述/证据/检测）；`tests/matrix/c23.c`；`tests/corpus/c11_c23/expectations.json` |
| 3 | 图 2 浮点数据流 Lower 段 | 图 2；N-M4-1（转 M3） | `docs/arch/m4-float-dataflow.md` §1/§2；`tests/matrix/float.c` 10 形状；`cc_float_*` / `cc_fcmp_emit.py` / `cc_ftruth.py` / `cc_fneg.py` / `cc_fcompound.py` / `cc_fstatic_init.py` / `float_grid.py` |
| 4 | 图 3 musl 边界接口盘点 | 图 3；N-M4-5 | `docs/arch/m4-musl-boundary.md` §2（`MUSL-IF-1..6`）；`tests/musl_boundary_lock.py` D1–D5 8/0 |
| 5 | 图 3 musl 不污染核心检测（N-M4-5） | 图 3；N-M4-5 | `docs/arch/m4-musl-boundary.md` §3；`tests/musl_boundary_lock.py` A–D 8/0 + `--red` 5/0 |
| 6 | 图 4 ABI 边界独立成页（G-M4-4） | 图 4；G-M4-4 | `docs/arch/abi-boundary.md` §1–§2；`tests/abi_lock.py` 40/0；`tests/matrix/abi_callconv.c` 10 形状；`tests/cc_hir_f4_lock.py` 25/0；`tests/t2b3_vroot.py` 45/0 |
| 7 | 图 4 调试信息与优化 Pass 交互（N-M4-7） | 图 4；N-M4-7 | `docs/arch/m4-debug-pass.md` §1–§3；`tests/debug_info_boundary_lock.py` 6/0 + `--red` 4/0；`tests/hir_pass_gate_lock.py` 7/0；`debugger/test_dbg.py` 18/0 |
| 8 | N-M4-5 musl 不污染核心 | N-M4-5 | `docs/INVARIANTS.md` §四 N-M4-5；`tests/musl_boundary_lock.py`；`cc/cc.c`/`type.c`/`arena.c`/`hir.c`/`declit.c` 扫描面 |
| 9 | N-M4-6 C23 关键字 / 属性语义 | N-M4-6 | `docs/INVARIANTS.md` §四 N-M4-6；`docs/arch/m4-c23.md` §2；`tests/matrix/c23.c` |
| 10 | N-M4-7 调试信息与优化 Pass 交互 | N-M4-7 | `docs/INVARIANTS.md` §四 N-M4-7；`docs/arch/m4-debug-pass.md`；`tests/debug_info_boundary_lock.py` |
| 11 | G-M4-4 ABI 边界图 + 校验（C++ 当前子集） | G-M4-4 | `docs/hard-gates.md` G-M4-4；`docs/arch/abi-boundary.md` §2；`tests/abi_lock.py` 40/0；`tests/cc_hir_f4_lock.py` 25/0；`tests/t2b3_vroot.py` 45/0；`tests/cpp_vcall_agg_ret.py` / `tests/cpp_byvalue_guard.py` / `tests/cpp_ir_gate_negative.py` |
| 12 | 形态矩阵 浮点 | 形态矩阵 | `tests/matrix/float.c`（5+5）；`tests/matrix/README.md` 索引；`tests/cc_matrix.py` 167/0 |
| 13 | 形态矩阵 C23 关键字 / 属性 | 形态矩阵 | `tests/matrix/c23.c`（6+6）；宿主 `HOST_STD` `-std=c23`；`tests/corpus/c11_c23/` 索引见 README |
| 14 | 形态矩阵 ABI / 调用约定 | 形态矩阵 | `tests/matrix/abi_callconv.c`（6+4）；`tests/cc_matrix.py` 167/0 |

> 上述 14 行的图/不变量/矩阵三对应与 11 行「转 M3」指针均在本页同批刷新；`DEF-CAST-NARROW-STATIC-01`
> 的独立修复注记保留在下方既有缺陷表（M3-04 `02c01cd`，同 `DEF-CAST-NARROW-CONST-01`；2026-12-19
> 审计补齐）。“14 / 14”仅指 2026-12-14 裁决后仍归 M4 的 14 项，不含转 M3 的 11 行、不含 M5 的 EH 17 份。

## 待做（M5）：RFC-M4-01 17 份 EH TU 豁免记录

**裁决（2026-12-22，W3.4/路径 B）**：77 条 C++ 正例语料中 17 份带异常处理（`try`/`catch`/`throw`）的
TU 暂时豁免（不进 X2 验收、不删 RFC-M4-01 受理状态，M5 实现 RFC-M4-01）；本节保留清单、不隐没、
**不算 M4 销项**。`tests/x2_default_direct.py` 钉住：默认 X2 对 `test35_eh.cpp` 明确拒绝且不留产物，
`TRV_CPP_IR=0`（host）/`--text`（guest）C 文本逃生舱可降级（不是静默降级）。

| # | 文件（`cpp/tests/`） | 语料类别（异常面） | 当前路径 / 检测 |
|---|---|---|---|
| 1 | `test35_eh.cpp` | throw/catch 基础 | 默认 X2 拒绝（`x2_default_direct.py`）；`--text`/`=0` C 文本可降级 |
| 2 | `test36_multicatch.cpp` | 多 catch / rethrow / `catch(...)` / 函数级上浮 | 同上（Golden 正例；X1 越界拒收） |
| 3 | `test36c_terminate.cpp` | main 未捕获 = terminate | 同上（Golden exit 134；C 文本列） |
| 4 | `test37_raii.cpp` | RAII + 块级析构（与异常交互） | 同上（Golden 正例；X1 越界拒收） |
| 5 | `test38_exinherit.cpp` | 异常 × 继承 | 同上 |
| 6 | `test45_integration.cpp` | 综合（含 try/catch，EH 轨拒收） | 同上（`cpp_ir_dual` 明确不纳入 X1 模块集） |
| 7 | `test47e_eh_eightint.cpp` | 8 int 槽异常对象边界 | 同上 |
| 8 | `test54_eh_rethrow.cpp` | catch 内再抛 `__ex_new` | 同上 |
| 9 | `test76_try_loop_ctrl.cpp` | try 块内 continue/break；switch 臂 try/catch | 同上 |
| 10 | `test78_ctor_unwind_base.cpp` | 构造/基类展开 | 同上（Golden 正例；C 文本列） |
| 11 | `test79_ctor_unwind_member.cpp` | 构造/成员展开 | 同上 |
| 12 | `test80_ctor_body_throw.cpp` | 构造体内抛出（不执行 `~T()` 体） | 同上 |
| 13 | `test81_implicit_dtor.cpp` | 隐式析构（展开路径） | 同上 |
| 14 | `test82_dtor_call_unwind.cpp` | 成员/基类析构调用展开 | 同上 |
| 15 | `test83_dtor_throw_normal.cpp` | 析构抛异常 = terminate | 同上（Golden exit 134；C 文本列） |
| 16 | `test84_dtor_throw_member.cpp` | 成员析构抛异常 = terminate | 同上（Golden exit 134；C 文本列） |
| 17 | `test85_dtor_throw_unwind.cpp` | 展开中析构再抛 = terminate | 同上（Golden exit 134；C 文本列） |

> 同族的负例/边界（`test35b_rethrow.cpp`、`test36b_rethrow_scope.cpp`、`test46d_try_nocatch.cpp`、
> `test47b_eh_nineint.cpp`）在 `tests/golden/routeb-449962d.json` 负例集，由 `cpp_frontend_e2e` /
> Golden 继续钉住；它们不是正例 TU 豁免表成员。17 份清单由 77 正例源码中 `try|catch|throw|rethrow`
> 扫描复得（W3.8 实测 17 / 77），本表逐份列出，M5 按 RFC-M4-01 实现后逐项转正。

## 内存安全（M4 口径，不在本清单销项）

M4 **不内化 guest sanitizer**（决策见 [`ADR-53`](ADR-53-MEMORY-SAFETY-STANCE.md)；M3 已定同样口径）。
C23 特性变多会带来新的语义陷阱，替代覆盖按这个顺序加，不加运行时：

1. 形态矩阵扩面（`tests/matrix/` 每个新特性 ≥ 3 正例 + 3 边界例）；
2. 定向探针（宿主 selftest 全绿不算数，必须 guest 自编译验证——DEF-SEG-01 的教训）；
3. 继续用宿主 ASan/UBSan 检测 `trirv_cc` 自身（`--san` 全量），口径写明「不是 guest sanitizer」。

「guest sanitizer 可行性评估」不在 M4，挂在 [`M5-pending.md`](M5-pending.md)。

## 性能待办（记档，不预建缓存）

**`type_compatible` 的结构化回退**（[`../cc/type.c`](../cc/type.c) `:805`）：

```text
现状：先 a == b 指针快路径（驻留保证同构只分配一次），不同才递归结构比较。
      12 处 intern(...) 覆盖全部构造器；跨上下文的回退（TRVO 导入、incomplete、TY_OPAQUE 按 tag）
      是语义必需，不是驻留缺陷。
结论：不返工、不建类型等价缓存。
      缓存会掩盖驻留缺陷（缓存命中率高 = 驻留漏了也会被掩盖），且跨上下文 key 不可靠。
待办：若将来 TRVO 导入成为热点，先量（perf 计数：指针命中率 / 递归深度 / 调用次数），
      再决定是否建缓存；不许在无数据时预建。
```

| 状态 | 项 | 触发条件 |
|---|---|---|
| [ ] | `type_compatible` 热点测量（指针命中率 / 递归深度） | TRVO 导入批次出现可测性能回归时 |
| [ ] | 若测量显示回退占主，评估「按 `sdef` 身份 + tag 的二分索引」 | 上一条测出结论之后 |

## 浮点转换遗留待办（B3-4/U3 收缩令留下）

| 状态 | 项 | 前提 | 排期 |
|---|---|---|---|
| [x] | DEEP-CX-ABI：嵌套 struct 内复数成员的载体内存布局 ABI 对齐 ✅ U4-b 销项（`424c3059` / 账本 108 / `cc_complex_nested.py` 31/0 `--red` 4/4；递归+visited+depth=16、21 形态两列对拍、mx455 真计时 <5s） | 已解决：环检测 A+B（§2）+ depth 32→16 实证订正（§2.5） | U4-b 已销（2026-12-12）；>16 层须换结构指纹判环 |
| [x] | B4-0：赋值语句整浮转换两个真 bug ✅（账本 109 / `d79b9931` / `cc_f2i_contract.py` 16/0 `--red` 3/3；bug A fsem 判据反转 + bug B eval_store 三处发射 + walker 槽判据；float_guard 9 条据实证转出 91/91） | 已解决：验真修正 f2i 本身正确（208 是一元负污染属 B4-c） | B4-0 已销（2026-12-12）；字面量 `-3.9` 留 B4-c，U4-a' 窄化推迟到 B4 后 |
| [x] | B4-a：F 比较发射地基 + eval_bin 值上下文比较接生产 ✅（账本 110 / `fd19f077` / `cc_fcmp_emit.py` 39/0 `--red` 6/6；emit_fcmp_v 值域包装 + 订正 `<=`/`>=` 交换方向 + 26 对抗值 printf 对拍；float_convert/float_guard 比较负例据实证转出、fval_domain 11→14 固化表 selftest 43→55） | 已解决：VM tf_cmp 本就正确纯发射缺口；前置方案方向写反已订正落档 §2.1 | B4-a 已销（2026-12-12）；真值上下文字 B4-b、一元负/`-0.0` 字 B4-c、复合赋值字 B4-d |
| [x] | B4-b：浮点真值上下文放行 + 条件比较假绿修复 ✅（账本 111 / `7f6b29cd` / `cc_ftruth.py` 34/0 `--red` 6/6；gen_brfalse/gen_brtrue 复用 B4-a 比较结果；裸真值 SLTU(raw!=0) 因 FEQ 版 JAL 超 imm13；float_guard 6 条真值负例据实证转出） | 已解决：`if(-3<-2)` 假绿；FEQ 版超 imm13 实证订正为等价口径，FEQ 与 -0.0 留 B4-c | B4-b 已销（2026-12-12）；一元负/`-0.0` 字 B4-c 须同笔恢复 FEQ+搬运槽、复合赋值字 B4-d |
| [x] | ARCH-TRAMPO：TRV2 JAL 长跳转跳板（veneer-in-place）✅（账本 112 / `f8d63af7` / `cc_trampo.py` 10/0 `--red` 2/2；槽窗 199290 判据 + LUI/ADDI t3 + JALR rd 5 槽展开 + SYMRAW 随流重写；far 800096 tryte 强制越界 VM=宿主 oracle、near 44851 槽零膨胀；AUIPC 验真不可用弃用、实现坑四项实录 ARCH-TRAMPO-PREFLIGHT §2） | 已解决：imm13 架构瓶颈（用户裁决拆独立批）；整数口径被拒（浮点语义泄露=技术债且更占空间） | ARCH-TRAMPO 已销（2026-12-12）；B4-c 恢复原计划（FEQ+搬运槽+一元负+-0.0，RED 锁 /tmp/b4c_fneg_red.py 3/21） |
| [x] | B4-c：一元负 `-a` + emit_ftruth 升级 FEQ(a,+0.0) + -0.0 精确语义 ✅（账本 113 / `f2343538` / `cc_fneg.py` 24/0 `--red` 3/3；emit_fneg_raw 符号 trit 翻转 raw±P_SIGN、emit_ftruth FEQ+FCVT.F(ZERO)+搬运槽恢复、fsem 双通道放行含复数排除、N_UN 类型传播、fsem_init 类型判据改 adt、float_guard 一元负 2 条据实证转出） | 已解决：imm13 由 ARCH-TRAMPO 兜底；实现坑四项（双临时槽/类型传播/adt 判据/复数排除）实证修复 | B4-c 已销（2026-12-12）；复合赋值字 B4-d、窄化 U4-a'、收官 B4-e |
| [x] | B4-d：浮点复合赋值 `+= -= *= /=` 与 `++/--` ✅（账本 114 / `8a80404d` / `cc_fcompound.py` 116/0 `--red` 9/9；fsem 复合赋值与 ++/-- 放行、emit_fincdec + float_incdec 公共体、fast_int_ok 让路、浮点 → _Bool 取真值；XPASS 扫掠收紧放行判据（两操作数都是算术标量；两轮探针量到 14 个形态，R04–R13 十个代表入永久拒）；float_guard 8 条据实证转出 + 3 条指针 / 聚合体复合永久拒 71/71；差分恒等回归一次（walker 捷径让整数 += 多占 F 槽，5 个目标文件变不同）已修，tools/gate_fast.sh 补退出码硬判） | 已解决：复合赋值与 ++/-- 此前被 float_guard 整体拦截；XPASS——只按运算符放行时 10 个指针 / 聚合体形态从拒绝变成静默算错 | B4-d 已销（2026-12-13）；独立缺陷子批 → B4-e → U4-a′
| [x] | DEF-FLOAT-STATIC-INIT-01：静态存储期浮点初值原来除正浮点字面量外错编（负值、整数→TF45、强转→整数、聚合体叶子与 -0.0） | 基线 `4795732` 15/123；修后 `cc_fstatic_init.py` 142/0、`--red` 8/8；锁外 396 形态无不符；P5 `_Complex` 静态/自动整数载荷一致；聚合初始化矩阵 28 正例 + 16 边界（共 109/0）；主树 fast 213/213；冷缓存全量 233/233 PASS（strict oracle 首次超时后串行重试通过）；自举与差分见账本 118 | 已销（B4.5-a；I-31 / G-FLOAT-STATIC-INIT），静态算术/比较折叠仍归 N-M4-1 |
| [x] | DEF-FCMP-TYPE-01：比较 / `&&` 结果节点的 `expr_type_adt` 是操作数类型，存进整型变量 / 强转 / 参与算术时被当 TF45 raw 再转一次（`int r=(a==b)` 得 0、`(a==b)+7` 得 492406760823；`if` / `while` 条件与直接打印正确） | 基线红锁 4/14（C1–C9、C11 真红）；修后 `cc_cmp_type.py` 14/0、`--red` 18/0；cmp_expr 模块矩阵 123/0；L3 见账本 121 | 已修（I-34 / G-CMP-TYPE）：`N_BIN` 对比较/逻辑一律返回 int，不再走常用算术转换 |
| [x] | DEF-FNEG-CONTEXT-01：一元负作赋值语句右值（`x=-a;`）、二元操作数（`b+(-a)`、`b*(-a)`）、`return -a;` 被错拒，诊断误写 `double -> double` / `arithmetic`（`double x=-a;`、`(-a)<b`、`x += -a` 正确；只是错拒，无静默错编） | 基线红锁 4/22（T01–T04）；修后 `cc_b4e_contract.py` 43/0、`--red` 6/6；L3 与差分见账本 124 | 已修（I-37 / G-B4E-CONTRACT）：`fsem` 的 `N_UN` 返回 `float_neg_ok`；并入 B4-e 契约清零（M3.5 执行表 ⑤ E1） |
| [x] | B4-e：浮点契约清零——实参 / 返回值 / 三目混合臂的标量整浮转换、`&&`/`||` 混合操作数、已知签名函数指针实参；保留项逐条分类（C 约束 vs 实现边界） | `cc_b4e_contract.py` 43/0（T 22 + R 10 + 锚点 8 + 宿主类别 3）、`--red` 6/6；`float_guard` 60/60；实参与返回均发射 `emit_fcvt_raw`，`&&`/`||` 每侧真值；账本 124 | 已修（I-37 / G-B4E-CONTRACT）；第一段推送清单见 E3 冻结记录 |
| [x] | DEF-CAST-NARROW-CONST-01：常量折叠路径的强转收窄不齐（ADR-51 登记，未销项；2026-12-13 在当前 HEAD 复核仍现）——`enum { E = (char)300 };` 折叠得 300（目标 char 为 1 tryte，应为 57），`_Static_assert((char)300 == 57,…)` 被报 `static assertion failed` | 实跑：`tmp/routeb/m3audit/nc_const.c`，trirv_cc rc=1、无产物；`const_eval` 的 `N_CAST` 只处理 `_Bool` | U4-a′ 窄化批（M3.5 执行表 ⑧ U1/U2）：先建窄化组合矩阵再修，不重复申报已支持项。**已修（M3-04 `02c01cd`）：窄化收敛到 conv_narrow_const / mod_floor_imm / return 补窄化；转换矩阵 56/0；L3 固定点 PASS** |
| [x] | DEF-CAST-NARROW-STATIC-01：静态初值路径的强转收窄不齐（ADR-51 登记，未销项；2026-12-13 在当前 HEAD 复核仍现）——`static int s = (_Bool)5;` 得 5（应为 1）；`s_static` 只处理 char / `__tbool` / `__tint2` | 实跑：`tmp/routeb/m3audit/nc_static.c`，trirv_cc rc=0、VM `exit=5` | **已修（并入 F1 / M3-04 `02c01cd`，同 DEF-CAST-NARROW-CONST-01 一批）**：静态初值 `_Bool`/`char` 收窄走 `conv_narrow_const` 单一入口（`s_static` 撤自有窄化表）；验证同上（转换矩阵 56/0、L3 固定点 PASS）。2026-12-19 审计复核：本行原有 `[x]` 缺独立修复结论，本笔补齐（文档级，不改码） |
| [x] | DEF-CAST-NARROW-CAST-NEG-01：运行期强转的收窄对负值走 256、正值走 243——`(char)-130` 得 126（应为 113），`(char)300` 得 57（正确）。同一个运算符两种模数 | `tests/cc_conv_matrix.py` 基线 R-cast-char-neg130；初始化 / 赋值 / 实参路径已是模 243 | **已修（M3-04 `02c01cd`）：窄化收敛到 conv_narrow_const / mod_floor_imm / return 补窄化；转换矩阵 56/0；L3 固定点 PASS** |
| [x] | DEF-CAST-NARROW-RET-01：return 路径的收窄整体走 256——`static char f(void){ return 300; }` 得 44（应为 57）、`return -130` 得 126（应为 113） | 同锁基线 A-ret-char-narrow / A-ret-char-neg130 | **已修（M3-04 `02c01cd`）：窄化收敛到 conv_narrow_const / mod_floor_imm / return 补窄化；转换矩阵 56/0；L3 固定点 PASS** |
| [ ] | OBS-COMPLEX-TRUTH-01：`_Complex` 参与 `&&` / `\|\|` / 真值上下文未按 C 语义（两个分量都为 0 才为假），当前按结构体地址判真——`_Complex double c = {0,0}; c && 1` 编过且判真（B4-e 对账 X5 实测）。属 P5 载体模型范围，B4-e 不修 | 实跑：`tmp/routeb/b4e/probe/X5.c`，trirv_cc rc=0、产物存在 | P5 复数批（M5 预留）；修前须先定复数真值与数值转换语义 |
| [x] | DEF-F2BOOL-CAST-01：`(_Bool)0.5` 与 `_Bool b=0.5;` 得 0（强转与初始化路径向零截断；赋值语句 `b=0.5` 已在 B4-d 修） | 基线红锁 6/17（B1–B3、B6–B12、B16 红，含实参/返回的两条拒收）；修后 `cc_f2bool.py` 17/0、`--red` 21/0；bool_conv 模块矩阵 129/0；L3 见账本 122 | 已修（I-35 / G-F2BOOL）：强转/声明/数组/成员/实参/返回统一 `emit_ftruth`，并放行实参与返回的浮点→Bool 真值转换 |
| [x] | DEF-COMPOUND-AGG-01：`struct S s; s *= 1;` 被接受且不改值（聚合体左值配整数右值，C 约束违规；浮点右值一半已在 B4-d 拒掉） | 基线红锁 8/18（10 个聚合体负例全部 rc=0 且产物）；修后 `cc_compound_agg.py` 19/0、`--red` 22/0（含 `_Complex` 复合赋值正例）；boundary.c 增 3 个 @reject，矩阵 135/0；L3 见账本 123 | 已修（I-36 / G-COMPOUND-AGG）：解析层复合展开处按左值类型拒绝聚合体，不受 FLOAT_SEEN 门控；合法标量/成员/指针/结构体普通赋值回归 |
| [x] | B4.5-0′：浮点字面量内核的架构级重写（DEF-FPARSE-01）✅（账本 115 / `4a6a341a` / `cc_fparse_edge.py` 69/0 `--red` 12/12 + `declit_unit.py` 12/0 `--red` 6/6；一份源码 `cc/declit.c` 两处包含、精确有理数、半升、窗口快速路径只出不等于精确路径就落回；自举两环实测产物与宿主逐字节相同） | 已解决：此前编译器侧与 libc 侧是两份各自转写的实现、测试 oracle 又是它们的转写——三处同错而门禁全绿（恰 20 位有效数字小 10 倍、进位写反、大指数 VM 触顶） | B4.5-0′ 已销（2026-12-13）；设计见 `B3-4-D4-UNBLOCK-PLAN.md` §9，门禁 G-FLOAT-PARSE，不变量 I-18 |
| [x] | DEF-INCDOT-01：带 `..` 的 include 在自举下解析不了 ✅（同批修：`cc_include_dotdot.py` 13/0 `--red` 命中；预处理器在原始路径打不开时按词法规范化重试，开头的 `..` 保留、访问面不变） | 已解决：libc 侧 `#include "../../cc/declit.c"` 靠 `..` 找文件，宿主由操作系统解析能成，VM 沙箱按设计拒绝——同一个编译器源码宿主能编、guest 不能编，自举编译器重建不了自己的 libc。B4.5-0′ 自己引入、同批的自举探针查出 | 已销（2026-12-13） |
| [x] | DEF-RELAX-01：弛豫判距混用两轮坐标，短分支错拒或静默错跳 | 基线 `4795732` 专锁 22/58 → 80/0；I-29、G-ASM-FIXPOINT、账本 116 | 已按布局定点分离计数与判定；[架构页](arch/asm-fixpoint.md) |
| [x] | DEF-TRAMPO-LO-01：`TRV_COMPACT=1` 下目标 slot 为 2187 的倍数时，编码阶段按 slot*4 得到 lo=0、旧版省掉 ADDI；实际 packed `off[slot]%2187` 非零却无槽可写回，错跳 | `tests/cc_trampo.py` T6–T8：对齐目标 slot=225261（2187×103）、实际 tryte=698857（余 1204）；宿主 oracle 2751246，修前压缩 VM 无 stdout（rc=0），非压缩控制正确。修后锁 15/0、`--red` 3/3 | 已修：压缩 veneer 恒占低段 ADDI 槽，I-30、G-TRAMPO-LO；账本 117 |
| [ ] | OBS-RELAX-TEXT-01：RAW 文本长分支可能按两槽计数但仅发射一槽 | 读码观察，未构造复现，不与 C 路径混记 | 手写 TRVO / 文本路专项复核 |
| [x] | DEF-COND-TYPE-01：条件表达式结果类型恒报 int，`_Generic(c?x:y)` 读错支、`(c?a:b)+1.0` 把 TF45 raw 当整数换算 | 基线红锁 6/12（G1–G5 关联与 V3 算术真红）；修后 `cc_cond_type.py` 12/0、`--red` 16/0；cond_expr 模块矩阵 117/0；L3 见账本 120 | 已修（I-33 / G-COND-TYPE）：整数提升 → 指针/数组 → 复数 → 常用算术转换；声明初始化/赋值/return 的 rsafe 闭环保留为回归 |
| [x] | DEF-INT-LIT-01：超长整数字面量静默编过（三进制口径：≥81 trit 的文本在宿主容器回绕；≥46 trit 在 guest 容器回绕）——词法累加器缺乘加前字域预检 | 基线红锁 10/24（82 trit 十进制拼写、超宽十六/八进制静默产出镜像）；修后 `cc_int_lit.py` 28/0、`--red` 32/0；boundary.c 46-trit @reject，模块矩阵 111/0；L3 guest 探针（3^44、12^19 合法，3^45、12^20 拒绝）见账本 119 | 已修（I-32 / G-INT-LIT-RANGE）；字域上界 45 trit 全 2 = 3^45-1，首个越界 3^45；12^19 在内、12^20 越界；宿主 unsigned __int128 只到 3^80 |
| [ ] | OBS-TCC-STRTOD-PROTO-01：tri-tcc 列里按 `cpp/c/port_tcc/stdlib.h` 的原型 `double strtod(...)` 调用，而定义是 `int strtod(...)`（TF45 raw 载体）——tri-tcc 做 int→double **数值转换**，26 例 × 10 格读数有 164 格与判据不同；调用方声明成 `int strtod(...)` 则与 trirv_cc 列全等。trirv_cc 是同宽载体透传，不受影响 | B4.5-0′ 探针实测（`tmp/routeb/b45/selfhost/tcc/matrix.py` 与 `matrix3.py`）；HEAD 的定义同为 `int strtod`，但旧 strtod 在 VM 上步数耗尽跑不完，未在 HEAD 上单独实测 | tri-tcc 是冻结列（ADR-17），只记不修；将来若给 tri-tcc 列加 strtod 端到端，调用方原型必须与定义一致 |

```text
DEEP-CX-ABI：嵌套 struct 内复数成员的载体内存布局 ABI 对齐 ✅ 已销项（U4-b，2026-12-12）
  销项实证：src_sha256_16=424c305927a5eded / 账本 108 / tests/cc_complex_nested.py 31/0（--red 4/4）
    type_has_complex 递归化：visited 指针集判环 + depth=16 实证兜底 + 栈上 seen[32]（不进堆峰值）；
    21 形态 trirv_cc+VM 两列对拍（嵌套/匿名/复数数组/union/传参/拷贝/写回/负值）全绿；
    mx455（40 层匿名 struct）真计时 0.008s < 5s（删 depth → TIMEOUT>12s 真红）；
    tri-tcc `_Complex is not yet supported` 按 ADR-17 登记豁免不藏 XFAIL。
  历史现状（已修复）：一层查漏报嵌套复数 → 叶子 double 走 FCVT 无 raw-move 槽 → rc=2
  排期警示：depth 原拟 32 实测 mx455 指数爆炸 167s（同构匿名 struct 每层新 Type 指针使
    visited 判不住环），订正 16（覆盖 ≤4 层留 4× 余量）；将来 >16 层须换结构指纹判环
  关联：账本第 108 条、ADR-56 U4-b 段、INVARIANTS I-22、docs/U4-PREFLIGHT.md §2+§2.5
```

## 批次排期

已并入 [`M3-M4-PARALLEL.md`](M3-M4-PARALLEL.md)（2026-12-14 用户裁决）：M3 回补 F0–F5 与 M4 主线 W1a–W4 错峰并行，原表 `N-M4-1…4`、`G-M4-1/2/3`、`G-M4-4` C 侧由 M3 线销项，其余（`N-M4-5/6/7`、C++ 侧 ABI）仍由 M4 销项。
