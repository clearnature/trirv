# M3 / M4 蓝图完成审核（2026-12-23，HEAD `3d4cb58`，只读复核 + 既有门禁证据）

**结论先写**：**M4 收官按 2026-12-20 用户口径（C23 目标集 + C++ 前端当前子集统一）成立；M3 蓝图退出闸门按
「HIR 默认启用 + HIR 后端纯度」口径成立。** 两者都是**语料内已测**，不宣称完整 C23/C++ 语言。
旧审核页 [`m3-m4-completion-audit.md`](m3-m4-completion-audit.md) §四 中「G-M3-1 未开 / 退出闸门不成立」是
2026-12-20 快照，已被 W2.3/W2.4/W3.8 后续提交覆盖；本页为 2026-12-23 对照蓝图 §4.2 的现行审核。

## 0. 证据基线

| 项 | 实测 |
|---|---|
| 树 / 编译器源码 | `HEAD 3d4cb58`；`cc/cc.c` 21,915 行 / sha16 `b28453f47c9c14ab`（W3.8 未改） |
| 隔离全量 | `tmp/routeb/step9/w38 @ c62bfc6`：**286/286 PASS，826.5s**（0 FAIL/XFAIL/XPASS/TIMEOUT/MISS），日志 `tmp/w38-full.log` |
| 自举堆 / L3 / W4.1 | `selfhost_heap` 17/0 峰值 **15,959,997 = 31.75%**；L3 固定点 PASS；`w41_streaming_memory` 17/0 |
| diffid | 输入 53 / 基线接受 52 / 目标对象 52 同 0 异 / 最终链接 4/4 / ASan/UBSan 0（`tmp/w38-diffid.log`） |
| 覆盖率三口径 | (a) C++ 整文件直出 **60/77 = 77.9%**（去异常 60/60）；(b) C 前端 IR 对降级 C **513/513**；(c) 一般 C 全扫掠当前 **2282/2401 = 95.0%**、回退 119（`tmp/w24/b0_w38_survey.json`；W3.8 新矩阵加入后分母从 2341 增至 2401） |

## 1. M4 蓝图对照（蓝图 §4.2 M4 行 + 用户 2026-12-20 完整口径）

| 交付物 / 退出闸门 | 现状与证据 | 判定 |
|---|---|---|
| `cpp/c` 统一 `Type*`（`CType`→`Type`） | `CType` 为 `Type` 别名；census `CTY_*` C 0 / `->kind` 等 D 0（`tools/cpp_ctype_census.py` 实测 C 0 D 0；A 188 / B 112 / E 401） | 成立 |
| `cpp/src` 正式退役 | W3.6 冻结对照；W3.7b `7ab0e54` 删除 `cpp/src` 7 模块 6,292 行 + `transpiler.py` 58 行；归档标签 `archive/pre-w4-python-oracle @ b3723f7` 保留 | 成立 |
| 130 条 `.cpp` 语料降级 C 与 M0 Golden 100% 字节恒等 | `routeb_golden.py` 当前树 130 条 = 77 正 + 53 反，20 PASS / 0 FAIL；`cpp_cport_e2e` 76/0 + 54；W3.8 全量 PASS | 成立 |
| L1 / L2 自译全绿 | `selfhost_build` PASS（L1 `tricpp.trv` 7/0）；L2 77 正例字节恒等 / 53 反例类码一致 / 0 FAIL / 130；L1′ tri-tcc 77/53+ABI；全量 PASS | 成立 |
| IR 直出/X2 与 W4 | W3.7a 默认 X2 直出（`TRV_CPP_IR=0` / `--text` 逃生舱，`x2_default_direct.py` 31/0）；W3.7b 删旧 Python；`cpp_ir_dual` 48 文件/267 函数/4674 节点、两轨逐字节；`cpp_mode0_golden` 793/0 | 成立 |
| C23 完整（用户口径 = 目标集） | `c11_c23_cc.py` **40 PASS / 0 FAIL / 0 XFAIL**；`c23_features_diff.py` 63 例 178 PASS / 0 FAIL；`cc_matrix.py` 167/0；[`m4-c23.md`](m4-c23.md) 列出未实现/非目标（`_Decimal*`、`_Atomic`、`#embed`、`_BitInt>64`、`_Imaginary`、hex float） | 目标集成立；不宣称完整 C23 语言 |
| M4 未完成清单 | W3.8 `c62bfc6` 仍归 M4 的 **14/14** 销项（四表零）；2026-12-14 转 M3 的 11 行不计；`M4-pending` §待做（M5）登记 **17 份 EH TU**、不算 M4 销项 | 成立（M4 当前子集） |
| M4 边界/残余 | 17 份 EH TU 按 RFC-M4-01 路径 B 延迟 M5（EH 展开 ABI 未定义）；`M4-THREAD.md` / `cpp-coverage-matrix.md` 仍列 T2-b-4（dynamic_cast 右值源）：**T2-b-4 未做，已登记为当前子集外开放项（M5/M6 追踪，不进 W3.8 的 14/14、M4 当前子集不含）**；#83 等非语料开放缺陷也不属 14/14 | 边界已明示；不宣称完整 C++ |

**M4 判断**：蓝图两条量化闸门（Golden 恒等、L1/L2 自译）与用户 2026-12-20 的「C23 目标集 + C++ 前端统一」均成立；
W3.7a/W3.7b/W3.8 的 284/284、284/284、286/286 全量、31.75% 堆与 diffid 52/52+4/4+ASan0 支持「M4 收官」。
**不等于** EH 展开、完整 C++23 或全语言正确。

## 2. M3 蓝图对照（蓝图 §4.2 M3 行 + Typed 层回补闸门）

| 交付物 / 退出闸门 | 现状与证据 | 判定 |
|---|---|---|
| Lowered-IR 结构化语句树 / 常量折叠 / 控制流降级 | `cc/hir.h` + `cc/hir.c` 构造层与 T1–T12 校验；`hir.c` 自检 4/0；F3-a 33 片 + ABI-1a + F3-b 三片；`hir_dual` 1144/0；`hir_general_c` 231/0；双轨默认启用 | 成立 |
| 结构化指令缓冲取代汇编行池 / `CG.OUT` | W2.4-③c `emitf` 调用点与定义归零（`emitf_text_lock.py` 5/0）；记录缓冲 + typed 发射；`CG.OUT` 代码引用 0（`cc/cc.c` 只剩历史注释/无关 `TVO_OUT`）；RAW/SYM 仍走 `rec_text` 文本 tail（未单独量文本堆归零） | 基本成立；文本 tail 与「堆占用归零」无独立读数 |
| 退出闸门①：启用后全量 C 测试集与 L3 固定点逐字节一致 | W2.3 已默认开 HIR（`hir_default_gate.py` 13/0；`TRV_HIR_EXPR=0` 才回退）；隔离全量 **286/286 PASS 826.5s**；L3 固定点 PASS（stage1≡stage2，hermetic 默认关未跑） | **成立**（覆盖 HIR 路径/回退路径语料内） |
| 退出闸门②：自编译不经汇编文本（行池 / `CG.OUT` 堆归零） | 同「结构化指令缓冲」行；`emitf` 退役、typed record 为主；文本 RAW/SYM 与诊断输出仍 `rec_text`；无单独行池/CG.OUT 堆读数 | 基本成立（see 上行边界） |
| 退出闸门③：流式编译评估有实测数 | W4.1 细块视图 17/0；W5.1a token 段 2 段 = 368,640 ≤5M；W5.1b-3 377K 总峰值 **19,404,756 = 38.60% ≤40%**；当前普通自举峰值 **15,959,997 = 31.75%** | 成立 |
| Typed 回补：转换判据唯一入口 / 矩阵零静默错值 | `hir_conv_classify` / F1 收敛；`cc_conv_matrix.py` 56/0（自举/模式 0/IR 三列；W3.8 全量 PASS） | 成立 |
| Typed 回补：后端无 `Node` / `expr_type_adt` | HIR 发射器族 **0 AST `Node*` / 0 `expr_type_adt`**（`hir_backend_purity_lock.py`）；①b 预标注后 HIR 准入/降低族 0；①c `SymFn` 后装载器/容器 0 假 AST；C AST→HIR 边界允许表 **30 函数/42 次 + 6 原型**（逐条理由，`hir_ast_boundary_lock.py` 3/0） | HIR 后端/容器成立；legacy/parser 残余另列 |
| Typed 回补：第二生产者 | X1 生产者 `cpp/c` → HIR 文本；`x1_preflight` 513/513；`cpp_ir_dual` 2095/0（48 文件/267 函数/4674 节点，两轨逐字节）；W3.7a 默认直出 | 成立 |
| Typed 回补：HIR 类型关口 | F4 T6/T7/T8/T12 落地；`cc_hir_f4_lock.py` 25/0；`cc_hir_verify_lock.py` 34/0；T11 帧槽校验在 `cc/cc.c` | 成立 |
| Typed 回补：C 侧 ABI 表 | `abi/abi.json` + `tests/abi_lock.py` 40/0（T/R/J 三面锁）；F5 验收已记账 | 成立 |
| 残余（不在 M3 蓝图退出闸门内） | `W2.4` 保留的 legacy/parser：`expr_type_adt` 约 164(+1 预标注) 处、AST `Node*` 约 424 类别词法计数（w24 盘点；当前去注释口径总 `expr_type_adt(` 165 含 3 原型）；`FMT-01` 待开、`SPLIT-CC` 待 Wave 6；`M3-M4-PARALLEL.md` 看板 M3-06/M3-07/M3-10 等行仍是旧快照 | 已登记，转 RFC-M4-06 / 后续批，不隐没 |

**M3 判断**：蓝图三条退出闸门（默认 HIR 全量 + L3 固定点；记录化自编译；流式评估）**按上述口径成立**；
**「后端不出现 Node 与 expr_type_adt」只在 HIR 后端/发射器与装载器成立**，legacy/parser 的
`expr_type_adt` / `Node*` 残余未清零（这是用户新 M5 计划里的 P2 新 RFC 项，不是 M3 已全部清零）。
**不宣称** M3 六子系统拆分、FMT-01、legacy 退役已完成。

## 3. 审核结论与后续挂接

1. **M4 可宣布收官**：W3.7a（X2 默认直出）+ W3.7b（删 `cpp/src`/`transpiler.py`）+ W3.8（M4-pending 14/14）
   全部完成并由隔离全量 286/286、diffid、L3 固定点、堆 31.75% 支撑；保留 17 份 EH TU（RFC-M4-01 → M5）与
   已登记的非语料开放项/边界，不把它们写成已完成。
2. **M3 蓝图退出闸门可宣布成立**（默认 HIR 开启 + HIR 后端纯度 + 全量/L3/流式实测），但边界必须原样保留：
   自编译路径的「不经汇编文本」判据成立（`emitf` 退役、记录化发射为主），**RAW/SYM 仍走 `rec_text` 文本 tail，
   且没有单独的「文本堆占用归零」读数**，因此不能写成「全部文本堆归零 / 全文件 0 `Node*`/`expr_type_adt`」。
   **legacy/parser 的 164/424 残余、W2.4 的 RFC 化清理、FMT-01 / SPLIT-CC 尾项**仍需按新 M5 计划并行处理；
   不得把「HIR 后端 0」写成「全文件 0」。
3. **进入 M5 前段**：B0 只读重排 + `RFC-M4-05`（2026-12-23 已受理，条件绑定；三处澄清落 RFC §七，S18 可开工，
   FLOAT 目标 28 = 34−6 `_Complex`，S18 后余 119−28=91）+ `RFC-M4-06`（受理暂缓删除，改为 Phase 1/2/3 阶段计划）；
   见 [`w22-remaining-reorder.md`](w22-remaining-reorder.md) 与 `docs/rfc/`；W5.2/W5.3 按用户决策排在 W2.2 剩余之后。
4. **过时台账提醒**：旧 [`m3-m4-completion-audit.md`](m3-m4-completion-audit.md) §四 的「G-M3-1 未开 / 三方退出闸门
   不成立」与 `M3-M4-PARALLEL.md` 看板个别 M3-10/M4-08 行仍是 2026-12-20 前快照，后续状态以本页、W2.4 记录、
   W3.7/W3.8 收口页与 `hard-gates.md` 为准。
