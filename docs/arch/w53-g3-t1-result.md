# G3 T1 前置解绑结果（Step 2–4；T1.1–T1.3，2026-12-25）

状态：**T1.1–T1.3 本地完成并独立提交（`4aa3443` / `5f73c88` / `b2d06ac` / `9ed24ed`）；已随 T4 全量 314/0（658.9s）推送 `0c91f74..3196924`；T1.4 已按批准执行：12 文件删除、EH/容量归档与全测试单轨迁移见 [`w53-t14-result.md`](w53-t14-result.md) 与 [`adr-no-exceptions-single-hir.md`](adr-no-exceptions-single-hir.md)（本页保留 T1.1–T1.3 阶段记录）**。
口径：零 C2 影响、未改主树 `cc/cc.c` / `cc/hir.h` / `cc/hir.c`、未改 HIR 私有编码。

## T1.1 Step 2 入口收口（`4aa3443`）
- `cpp/c/tricpp.c`：默认路径只调用 `cpp_ir_emit`；`--text` 与 `TRV_CPP_IR=0` 收敛到唯一 legacy 入口 `trirv_cpp_legacy_text_run`（`cpp_lower_tu.c` 包装 `lower_tu_run`，单一 mode0 入口）。
- `cpp_lower.h`：61 个 12 文件 legacy 函数声明迁出至 `cpp/c/cpp_lower_legacy.h`（12 个 `cpp_lower_*.c` 只包含 legacy 头）；`cpp_lower.h` 保留 core/HIR 共享声明；默认路径不包含 legacy 头（仅 `tricpp.c`/legacy 文件包含）。
- 默认路径断言：新增 fast 锁 `tests/w53_g3_entry_lock.py`（**8/0**）——结构断言（默认只返回 cpp_ir_emit、legacy 判定仅 `force_c`/`TRV_CPP_IR=0`、legacy 头隔离）+ 行为断言（默认与 `TRV_CPP_IR=1` 写 `.hir`、不写 `.c`、有 CPPIR；`TRV_CPP_IR=0`/`--text` legacy 兼容保留至 T1.4）。
- 回归：`w53_hir_oracle` **8/0**（348 条独立 golden）；`hir_agginit` 改绑后 59/0；`hir_general_c` 215/0；`diffid` 0。`cpp/c` 默认 HIR 路径行为未变。

## T1.2 Step 3 测试改绑（`82e35cb`）
- `tests/hir_agginit.py`：从 `TARGET_FNS` 移除 3 个 legacy 源文件 / 6 个目标函数（`cpp_lower_eh_stmt.c`: `eh_try,l_eh_stmt`；`cpp_lower_stmt.c`: `l_body_scope,l_stmt,l_stmt1`；`cpp_lower_switch.c`: `l_switch_stmt`），36→**30 solo 目标**；Aggregate-init HIR 形态矩阵与其余 30 目标断言完整保留；实测 **59/0**。
- 其余仍依赖 mode0 的行为测试（`cpp_ir_dual` / `cpp_mode0_golden` / `cpp_cport_*` / `w53_shift_assign` / `w53_driver_p1` / `t2b3_vroot` / `cpp_byvalue_guard` / `selfhost_l2*` 等）**未删除/未改绑**：legacy 入口在 T1.4 前保持兼容，故本轮仍全绿；T1.4 删除前须按 G3 文档 Step5 逐项改绑或批准归档（见 §未完成）。

## T1.3 Step 4 输入面重冻（`b2d06ac` + `9ed24ed`）
- 新增 `tests/_g3_legacy.py` 作为 12 文件 legacy 清单单一真源。
- `tests/hir_general_c.py`：`cpp/c/*.c` 扫掠排除 12 个 legacy 文件；扫掠面 132→**120 文件**、模式 0 可编 117→**105**、函数 2472→**2373**；防真空下限调整 `MIN_FILES/MIN_FNS=100/2250`；`tests/golden/hir_general_c_sha.json` 按规则重冻为 **105 条**（`TRV_GOLDEN_RECORD=1`）；实测 **215 PASS / 0 FAIL**。
  - 注：用户验收口径写 `237/0`；实际脚本每份可编文件 2 条检查（239 − 12×2 = **215**），已按实际 105 文件重冻并绿；无断言丢失。
- `tools/hir_fallback_survey.py`（`9ed24ed`）：扫掠面与门禁同步排除 12 legacy 文件；`hir_survey_tool` 新鲜度锁 20/0（首次 fast 暴露工具扫掠面仍含 legacy，已修）。
- `tools/diffid.py`：输入 glob 排除 12 个 legacy 文件；默认登记数 `expect=41`（输入 42 = self + 5 corpus + 36 cpp/c；拒 `declit_whitebox.c`）/`expect-link=4`；实测 **rc=0**：输入 42 / 基线接受 41 / 目标文件相同 41、不同 0 / 最终链接 4/4 / ASan+UBSan 0（`tmp/shadow/diffid_t13.log`）。
- 状态点：T1.4 删除 12 文件前，`hir_general_c` 105 条 golden、`diffid` 42 输入两处均已确认绿基线；删除后二者输入面无需再变。

## 验收与硬约束
- 改动面：`cpp/c`（legacy 入口/头隔离/12 legacy include）+ tests/tools/golden；**未改** `cc/cc.c`、`cc/hir.h`、`cc/hir.c`、HIR 私有编码；C2/堆/BASE-A2 代码面不变。
- 定向实测：`w53_hir_oracle` 8/0；`w53_g3_entry_lock` 8/0；`hir_agginit` 59/0；`hir_general_c` 215/0；`diffid` rc=0；`hir_survey_tool` 20/0。
- **fast 门禁重跑：291/0 PASS，438.5s（`tmp/shadow/fast_g3_retry.log`）**；首次 290/1 仅 `hir_survey_tool` 扫掠面陈旧，`9ed24ed` 修正后全绿。
- T1.4（删除 `cpp_lower_*.c` 12 文件 / 2,514 行、薄 `tricpp` 别名保留、逐批 commit）**未执行**，等待批准；完整 fast/全量门禁与 push 待 T2/T3 落盘后按 T4 统一执行。
