# ADR：单轨 Typed-HIR 与 `-fno-exceptions`

- 状态：**已接受（2026-12-25，W5.3/T1.4）**
- 决策者：项目用户；执行：本地智能体
- 替代：`TRV_CPP_IR=0` / `--text` C 文本 legacy lowering 与双轨 oracle 契约（X1-T0b 的 mode 0/mode 1 两轨锁）
- 关联：`docs/arch/w53-g3-t14-prematrix.md`、`docs/arch/w53-g3-t1-result.md`、`docs/arch/w53-cpp-lower-unblock.md`

## 1. 决定

TriRV C++ v1 采用 **单轨 Typed-HIR**，并采用 **`-fno-exceptions`**：

1. `tricpp` 只存在一条 lowering 路径：解析 → sema → `cpp_ir_emit`（Typed-HIR 文本）→ `trirv_cc --hir`。
2. 不再保留 C 文本降级路径（`cpp_lower_*.c` 12 文件、`cpp_lower_legacy.h`、`trirv_cpp_legacy_text_run`、`--text`、`TRV_CPP_IR=0`）。
3. 异常处理（`try` / `catch` / `throw`）不在 v1 支持范围。带异常处理的 TU 由生产者确定性拒收：
   `cpp_ir_emit.c` 检查 `S->eh_flag`，报 `X2 默认直出：形状不在本批直出范围（带异常处理的 TU）`，非零退出、不写任何产物；禁止静默编译或回退旧路径。
4. 这是**无历史负担的主动切割**：不背 2,514 行 legacy lowering，不为暂时不需要的异常展开机制保留双路径。未来若需要异常语义，应按新 RFC（`EH-in-HIR`）在 HIR/消费者侧重新设计，并以归档回归包验收。

## 2. 本 ADR 显式豁免的边界 #4

T1.4 预矩阵登记的 (a) 类中，有若干行为断言无法在单轨 HIR v1 下保留为运行值断言。用户在
2026-12-25 明确豁免边界 #4，并要求**以本 ADR 取代旧断言**（不是静默丢测试）：

| 对象 | 数量 | 处置 | 归档/替代断言 |
|---|---:|---|---|
| `cpp/tests` 的 EH 正例 | 17 | 源码移出活跃语料；活跃测试验证确定性拒收 | `tests/archive/eh/*.cpp`（原文件），`cpp_frontend_e2e` / `cpp_cport_e2e` 逐条断言 `带异常处理的 TU`、非零、无产物 |
| `cpp_mode0_golden.py` 内联 EH 合成例 | 6 | 源码与旧手算 exit 归档；活跃测试断言 `带异常处理的 TU` | `tests/archive/eh/mode0_golden_eh.json` |
| EH catch 表上限硬报错 (`cm_chain_17`, `cm_arms_33`) | 2 | −fno-exceptions 下整 TU 先被拒，原专用容量报错不再可达；源码/旧文案归档 | 同上 JSON；活跃测试断言 `带异常处理的 TU` |
| `cpp_cport_capacity::params_65` | 1 | HIR 生产者上限 `IR_MAXPARAMS=32`（`cpp/c/cpp_ir.h`），消费者 `cc/cc.c` 的 `hirl_func_line` 也硬拒 `np > 32`；按边界 #5 不改 `cc/cc.c`，改归档 + 拒收断言 | `tests/archive/capacity/params_65.cpp` + README；活跃 capacity 测试断言 `形参数超限或无名形参`、非零、无产物 |

**修复而非归档的两个形状**（纯 `cpp/c/` 改动，未碰 `cc/cc.h` 族/HIR 私有编码）：

1. `mb_ref_addr_upcast`（`&引用变量`）：`cpp_ir_gate.c` 的 `ir_gate_addr_plain` 放行 `LVK_DEREF`（引用变量
   已按指针值降低），并补 `&*p` 的递归判据；同时 `ir_stmt.c` 的引用返回路径改用新增的
   `ir_gate_ref_value`（引用变量本体按指针值，而非值语境聚合体）。`mb_ref_addr_upcast` 现产 5 函数 / 50 节点，VM exit=2。
2. `mb_virt_call_recv`（引用返回自由调用作虚调用接收者）：`cpp_ir_gate.c::g_recv` 对
   `NK_FREECALL && ctype_is_ref(sty)` 走 `ir_gate_call`（仍拒绝指针返回的自由调用等既有「接收者形态」负例）。
   `mb_virt_call_recv` 现产 10 函数 / 131 节点，VM exit=20。

两个形状的源码与手算 exit 保留在活跃的 `cpp_hir_golden.py`（原 `cpp_mode0_golden.py`，文件名按最小改动保留）。
`tests/archive/eh/mode0_golden_eh.json` 明确注明「未来若立 EH-in-HIR RFC，直接捡起来当语义回归包」。

## 3. 非 EH RAII / 析构覆盖核对

归档的 `test37_raii`、`test81_implicit_dtor` 同时含 EH。核对结论：**非 EH 覆盖不空**：

- `test58_ctor_dtor_log`（块退出/返回先求值后析构）、`test60_raii_dup`（兄弟块同名 RAII）、
  `test61_block_dtor`（块级析构顺序）、`test77_member_init`（成员构造序/逆序析构与隐式外层析构）
  及 `test73_loop_ctrl`、`test74_nonblock_body`、`test75_switch_raii` 均在活跃语料且无 `try/catch/throw`。
- 为防归档造成直接回归空白，`cpp_hir_golden.py` 增补两条最小非 EH 正例：
  普通块级 RAII 构造/析构序、含成员析构的外层类隐式析构调用（VM exit 与宿主 clang++ 双对拍）。

## 4. 退役范围

- 删除 `cpp/c/cpp_lower_*.c`（12 个文件，2,519 物理行 = 2,514 行历史 legacy + T1.1 增补的 5 行入口包装；预矩阵旧记 2,514 为原文口径）与 `cpp/c/cpp_lower_legacy.h`；
  删除 `cpp/c/cpp_lower_tu.c` 中 `trirv_cpp_legacy_text_run` / `lower_tu_run` 所属 legacy 层。
- `tricpp.c` 删除 `--text` 解析、`force_c`、legacy 分支；`TRV_CPP_IR=0` 或显式 `--text` 时打印确定错误并 exit 2：
  `tricpp: --text / TRV_CPP_IR=0 removed; use default HIR path`
  （不得静默失败或回落其他路径）；`TRV_CPP_IR=1` 与未设等价（默认 HIR）。
- 删除 `tests/_g3_legacy.py` 过滤真源，移除 `tests/hir_general_c.py`、`tools/diffid.py`、
  `tools/hir_fallback_survey.py` 的排除逻辑（12 文件既已不存在，表面数字保持不变：120/105/2373 与 diffid 42/41）。
- `tests/_build_cache.compile_env_key()` 去掉 `TRV_CPP_IR` 模式分支，改为单值键；缓存不再随旧环境切换。
- 归档 (b) 类 14 项纯 legacy 工具/测试/双轨消费件到 `tests/archive/legacy/`，并从 `tests/run_all_tests.py`
  注册清单移除（见 `tests/archive/legacy/README.md`）。依赖其工具的活跃测试同步迁移
  （`cpp_semantics_fuzz.py` 改纯 HIR）或按本 ADR 归档（`oracle_strict.py`、`routeb_golden.py` 等的
  C 文本 Golden 面已被 `w53_hir_oracle` 348 条与新的 HIR golden 接替）。
- `w53_g3_entry_lock.py` 翻转为永久防回流锁：断言仓内无 12 个 legacy `.c`、无 `cpp_lower_legacy.h`、
  无 `trirv_cpp_legacy_text_run`、无 `TRV_CPP_IR=0` 回退分支；旧 flag 明确报错退出；`--red` 注入一条 legacy
  调用/声明必红。

## 5. 不变式

- 单轨 HIR 产物确定性：相同源 → 同一 `.hir` → 同一 `.trv`（`w53_hir_oracle` 348 条 + 新 HIR corpus golden）。
- 负例确定性：53 条 C++ 语料/拒绝表维持原退出码与诊断类别；17 条归档 EH 与 `params_65` 均由生产者显式拒收且无产物。
- 不改 `cc/cc.c`、`cc/hir.h`、`cc/hir.c` 与 HIR 私有编码（边界 #5）；不必须重跑 C2。
- 所有活跃测试不包含 mode0/双轨分支、不设 `TRV_CPP_IR=0`、不产出 `.c`。
