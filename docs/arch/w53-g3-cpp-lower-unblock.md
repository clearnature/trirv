# G3 只读：`cpp_lower_*.c` 2,514 行 / 12 文件阻塞矩阵与退役最小解绑清单

日期：2026-12-25｜范围：只读盘点；不改源码、不提交。
口径订正：`cpp_lower_*.c` 属 C++ 前端 `cpp/c/`，**不参与 C 自举 `cc/cc.c` 的 C2 自编译步数**；退役它是 W5.3/W5.3 尾巴与未来统一 guest 镜像减负，不是 C2 斜率的直接杠杆。

## 1. 逐文件阻塞矩阵（2,514 行）

| 文件 | 行数 | 保留角色/入口 | 阻塞路径/门禁（删前须处理） |
|---|---:|---|---|
| `cpp_lower_call.c` | 224 | `l_call/l_args/l_recv_expr/l_this_member/l_this_recv/l_member_obj` C 文本调用/成员 | C 文本 mode0（`TRV_CPP_IR=0`/`--text` → `lower_tu_run`） |
| `cpp_lower_ctor.c` | 302 | `l_emit_ctor_protos/l_emit_ctors/l_emit_dtor` + 辅助 | C 文本 mode0 |
| `cpp_lower_eh.c` | 335 | `l_eh_guard/ckpt/tmp/cond/group/take_decls/l_eh_try_site/...` | C 文本 mode0（EH） |
| `cpp_lower_eh_stmt.c` | 510 | `l_eh_new_cleanup/l_eh_hoist_pre/eh_try/l_eh_stmt` | C 文本 mode0（EH）；`tests/hir_agginit.py` TARGET_FNS 显式引用 `eh_try/l_eh_stmt` |
| `cpp_lower_emit.c` | 27 | `l_obj_as_ref` | C 文本 mode0（被 `cpp_lower_ctor.c`、`cpp_lower_tu.c` 调用） |
| `cpp_lower_expr.c` | 191 | `l_expr/l_expr_core/l_addr_expr/l_upcast_expr` | C 文本 mode0 |
| `cpp_lower_globals.c` | 55 | `l_emit_globals/l_emit_eh_prologue` | C 文本 mode0 |
| `cpp_lower_meta.c` | 57 | `l_alloc_expr/l_slot_decl/l_slot_impl` | C 文本 mode0 |
| `cpp_lower_stmt.c` | 373 | `l_stmt/l_stmt1/l_stmts/l_body_scope/l_scope_dtors/l_exit_dtors/l_live_dtors/l_value_args/l_eh_ret/l_ret_stmt/hoist_pre/...` | C 文本 mode0；`tests/hir_agginit.py` 显式引用 `l_body_scope/l_stmt/l_stmt1` |
| `cpp_lower_switch.c` | 34 | `l_switch_stmt` | C 文本 mode0；`tests/hir_agginit.py` 显式引用 `l_switch_stmt` |
| `cpp_lower_tu.c` | 220 | `lower_tu_run` + `emit_methods/emit_free_funcs/decl_class/build_main` | `cpp/c/tricpp.c` 的 `TRV_CPP_IR=0`/`--text` 主入口；全部 mode0 套件与 guest `--text` 路径 |
| `cpp_lower_vtbl.c` | 186 | `vappend/l_emit_vtbls/l_ctor_vset/l_emit_thunks` | C 文本 mode0（虚表/RTTI/thunk）；HIR 路径用独立 `ir_*` 镜像，不直接调用 |
| **合计** | **2,514** | | |

- `cpp_selftest.c` **不是**这 12 文件的阻塞：它只引 `l_flat/l_type_c/l_render_ret/l_decl_param`，S1.3 已迁入 `cpp_frontend_core.c`；删 12 文件须保留 `cpp_frontend_core.c`。`tests/hir_variadic_def.py` 已改指 `cpp_frontend_core.c`。
- 所有 12 文件被 `cpp/c/*.c` glob 编入宿主 unified 别名与 guest `tricpp.trv`（`tests/_build_cache.py`、`tests/selfhost_build.py`、`tests/selfhost_l2*.py`、`tests/tcc_hermetic.py`、`tools/three_col_module_probe.py` 等）；删文件本身无需改 glob，但需清除 `tricpp.c`/`cpp_lower.h` 引用。
- `tests/hir_agginit.py` 的 `TARGET_FNS` 显式列了 `eh_stmt/stmt/switch` 三文件（因为其以 `.c` 文件为编译目标检查 HIRFN=1）；退役需改该表/目标清单，否则测试会因输入文件缺失红。

## 2. 显式 mode0/`--text`/`lower_tu_run` 使用面（退役时必须逐一改绑或归档）

**测试（走 C 文本/mode0）**
- 双轨/模式门禁：`cpp_ir_dual.py`、`cpp_mode0_golden.py`、`x2_default_direct.py`、`cpp_cross_backend.py`、`cpp_frontend_e2e.py`、`cpp_byte_identity_wl.py`、`t2b3_vroot.py`、`cpp_ir_gate_negative.py`、`tcc_cpp_fuzz.py`
- cport：`cpp_cport_lower.py`（经 `tools/lower_diff.sh` 的 C 文本 golden）、`cpp_cport_e2e.py`、`cpp_cport_cli.py`、`cpp_cport_capacity.py`、`cpp_cport_scale.py`、`cpp_cport_reject.py`、`cpp_cport_lexer.py`、`cpp_cport_parse.py`、`cpp_cport_sema.py`、`cpp_cport_diagcodes.py`、`cpp_cport_types.py`、`cpp_cport_units.py`
- S1 新增：`w53_shift_assign.py`、`w53_driver_p1.py`（mode0 对照臂）、`w53_driver_p0.py`（stub 路径，不依赖 cfront 但需核对）；`w53_hir_oracle.py` 本身仅 mode1，不阻塞（依赖统一二进制仍含编译进来的 cfront，但删文件后只需无未解析引用）
- `cpp_byvalue_guard.py`（当前用 mode0 产 C 再编 VM）
- guest `--text`/自举：`selfhost_l2.py`、`selfhost_l2_tcc.py`、`tcc_hermetic.py`（guest `tricpp.trv --text` 路径）
- `w52_diag_kernel.py`（涉及 `tricpp` C 文本诊断模式；需逐条核）

**工具（历史/golden/对比）**
`tools/routeb_golden.py`（按历史树自己的工具链构建，删除当前源后需保持其历史树参数可用）、`tools/coverage_cport.py`、`tools/audit_cport_fuzz.py`、`tools/audit_cpp_subset.py`、`tools/audit_probe.py`、`tools/cpp_oracle_diff.py`、`tools/cpp_oracle_strict.py`、`tools/oracle_coverage.py`、`tools/lower_freeze.py`、`tools/x1_fallback_classify.py`、`tools/x1_preflight.py`、`tools/ir_coverage.py`。

## 3. 彻底退役最小解绑清单（按改动量/风险排序）

| 序 | 动作 | 涉及面 | 改动量/风险 |
|---|---|---|---|
| 1 | **先冻结现有 HIR-only oracle 为 C++ 行为真值**：`w53_hir_oracle.py` 已锁 348 条（C+M+S+Y）HIR-only 冻结 golden；把它列为退役期间的替代验收面，保留 `cpp_ir_dual` 直到批准退役（用户已定「不静默删锁」） | 1 测试已存在 | 极小；无需代码 |
| 2 | **`tr icpp.c`/`lower_tu_run` 入口收口**：将 `--text`/`TRV_CPP_IR=0` 分支从 `tricpp.c` 移至可选 legacy 构建（或明确返回「已退役」诊断），删 `cpp_lower.h` 的 12 文件声明；同步宿主 thin alias 命令面文档 | `cpp/c/tricpp.c`、`cpp/c/cpp_lower.h`、统一驱动测试 `w53_driver_p0/p1` | 小-中；会改变 mode0 CLI 行为，需批准 |
| 3 | **只依赖 mode0 对照/诊断的测试改绑**：`w53_shift_assign`/`w53_driver_p1`/`x2_default_direct`/`cpp_byte_identity_wl`/`cpp_frontend_e2e`/`cpp_cross_backend`/`t2b3_vroot`/`cpp_byvalue_guard` —— 改以 HIR golden 或 `w53_hir_oracle` 的冻结产物为真值；mode0 臂标为 legacy skip | 约 8–10 文件 | 中；逐条核对断言不能丢，需保存旧 hash/迁移说明 |
| 4 | **重测试退役/归档**：`cpp_mode0_golden.py`（C 文本产物 golden）与 `cpp_cport_lower.py`/`tools/lower_diff.sh`（C 下层 golden）不再定义新功能；保留冻结产物归档，改为历史回归可选或退出活跃 fast（需用户批准口径） | 2 测试 + 1 shell + golden | 中；涉及删/归档验收面，须明确批准 |
| 5 | **cport/guest `--text` 套件改绑**：`cpp_cport_*` 拆出纯前端（lex/parse/sema/diag/types/units）与 mode0 产物测试；`cpp_cport_e2e/cli/capacity/scale`、`selfhost_l2*`/`tcc_hermetic` 改用 HIR 路径或标 legacy；重生成 `cpp/c/SELFHOST-GAP-MATRIX.md` | 约 12 测试 + 3 工具 | 大；逐个验证，保留 `selfhost_build`/l2 双镜像 |
| 6 | **HIR 目标表清理**：`tests/hir_agginit.py` 去掉 3 个 `cpp_lower_*` 目标（改由 HIR 自身测试覆盖）；`tests/selfhost_std_lock.py` CORE_SOURCES 无需改（不含 cpp/c）；`tests/hir_general_c.py` 的 128 份输入清单删 12 个 cpp_lower 并重冻 `hir_general_c_sha.json`（按规则重冻，不静默）；`tools/diffid.py` 输入 54→42，更新 `--expect` 基线登记；`unsafe_block_lock` 计数随之下降（须记录而非虚报） | 4 处门禁数据 | 中；易漏账，按 `tools/diffid`/golden 规则逐笔 |
| 7 | **删除 12 文件**：按序删 `call/emit/meta/globals/switch/expr/ctor/vtbl/eh/eh_stmt/stmt/tu`（或反向按依赖），每删一批跑 `cpp_ir_dual`（或已获准的 HIR-only 替代）、`w53_hir_oracle`、`cpp_cport_*`、`selfhost_build`、`selfhost_std_lock`、`unsafe_block_lock`；全量仅在里程碑批准后一次 | 12 文件 | 大；按批独立 commit，恢复 tag 保留 `w53-s15-pre-cfront` |

**最小可先做的一步（若用户批「只降 C2 无关债务」）**：先执行序 1–2 的只读冻结与入口诊断收口（不改测试真值、不删文件），把 `--text`/`TRV_CPP_IR=0` 明确标为 legacy；真正删文件仍须先完成序 3–6 的测试/账本改绑。不要在没有替代验收面的情况下直接删 12 文件。
