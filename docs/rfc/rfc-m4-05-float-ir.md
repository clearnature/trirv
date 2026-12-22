# RFC-M4-05：浮点数据面接入 Typed-HIR（S18 FLOAT 28 目标，复用既有 H_FBIN/H_FCMP/H_FUN/H_CONV）

状态：**受理（条件绑定，2026-12-23 用户批复；三处澄清已落 §七，S18 可开工）** ｜ 提交：2026-12-23 ｜
来源线：M4 → M3（S18 FLOAT；C 前端准入/降低/发射接入既有 HIR 浮点节点）｜
相关：S18、[`typed-hir.md`](../arch/typed-hir.md) §四/§五、[`m4-float-dataflow.md`](../arch/m4-float-dataflow.md)、
[`w22-remaining-reorder.md`](../arch/w22-remaining-reorder.md)、[`RFC-M4-04`](RFC-M4-04-符号表与Typed-HIR的AST边界.md)

## 一、输入特征（实测；不改代码）

当前全表 B0（`tmp/w24/b0_w38_survey.json`，2401 函数）：回退 119，其中 **FLOAT 34**（任何事件命中；
32 个准入拒绝 + 2 个函数级闸门 `tests/matrix/float.c:half` / `mix_args` 的 `double` 返回）。
旧 B0 的 FLOAT 22 是 W3.8 前口径；W3.8 新增 `tests/matrix/float.c`（10 形状函数 + 2 个 `double` 返回闸门）
使 FLOAT +12；新增 `tests/matrix/c23.c:sh_bitint_small` 归 OTHER，不归 FLOAT（W3.8 新矩阵共 13 个回退）。
按站点（`--sites`）：`hir_decl_stmt_ok#9` 17 个 FLOAT 函数、`hir_expr_tree#15` 11 个、
`hir_expr_tree#8`（F2I/I2F 转换）14、`hir_leaf_ok#2`（`TRV_FLT_MARK` 字面量）6、`hir_expr_tree#67` 1、
`hir_expr_tree#60` 1；`hbase` 的 `rk=TY_DOUBLE`（14）2 个。

最小源例（均已在语料/矩阵中出现）：

```c
/* tests/matrix/float.c */
static double half(double x) { return x / 2.0; }
static int sh_add_eq(void) { double a = 1.5, b = 2.5; return (a + b == 4.0) ? 11 : 0; }
static int sh_mixed_conv(void) { int i = 3; double d = i + 0.5; return (int)(d * 2.0); }
/* tests/matrix/bool_conv.c：浮点真值走 FEQ(a,+0.0)，不是 raw != 0 */
static _Bool make_half(void) { return 0.5; }
/* tests/corpus/guest_float_consts.c：大 raw 常量 + 混合 */
double d = 1e300; if (!(d > 0.0)) return 4; if ((int)(100.5 * 2.0) != 201) return 8;
```

**FLOAT 34 中 6 个是 `_Complex` 分量转 int，明确排除在 S18 外**（`tests/matrix/aggregate_init.c`：
`sh_static_complex_scalar`、`sh_static_complex_nested`、`sh_static_complex_array`、
`sh_bnd_static_complex_sibling`、`sh_bnd_static_complex_union`、`sh_bnd_local_static_complex`）。
它们的 `__real__`/`__imag__` 类型视图是 double、载荷实为整数（`expr_has_cx_part`），
**不属 S18 的 TF45 放宽面**，保持旧路径；不能按 raw 当 TF45 转换（否则重演 P5 静默错编）。

- **S18 目标 = 28 个函数（34 − 6）：26 个准入核心 + 2 个 `double` 返回闸门**，不叫「FLOAT 全覆盖」：
  `14_c23_keywords.c:main`、`guest_float_consts.c:main`；`aggregate_init.c` 的 4 个非 complex 形状
  （`sh_static_float_negative/int_to_float/float_member/float_cond`）；`bool_conv.c` 5 个
  （`make_half/sh_cast_half/sh_decl_small/sh_param_arg/sh_neg_zero`）；`cmp_expr.c` 4 个
  （`sh_float_generic/float_store/float_arith/logical_int`）；`cond_expr.c:sh_double_arms`；
  `float.c` 12 个（`half/mix_args` + 10 个 `sh_*`）。
- 账本算术：S18 全翻转后剩余回退 = **119 − 28 = 91**（不是 79；6 complex 仍在回退内）。
  `sh_member_half` 归 AGGINIT、`c23.c:sh_bitint_small` 归 OTHER，均不在 28 个目标内（仍留 S19/S26）。
- S18 **硬排除**：`expr_has_cx_part`（`_Complex` 分量）一律不接；`float.c` 以外的非目标形状不得
  为了「看起来清干净」顺带放宽；每片仍以全表复测为准，不能把 28 当承诺。

## 二、现有契约与缺口：已有 / 需补（澄清 1）

**现有 HIR 已经预留浮点节点，不新增 `H_FLOAT_*`、不改枚举/文本/ABI**：`cc/hir.h` 的
`H_CONST`（TF45 raw）、`H_FBIN`、`H_FUN`、`H_FCMP`、`H_CONV`（I2F/F2I/TRUTH）、`H_SLOT_SPILL`；
`cc/hir.c` 已有 `hir_fbin`/`hir_cmp(...,1,...)`/`hir_conv_classify` 和 T3/T5/T12 检查。

| 节点 / 契约 | 已有（契约 / 校验 / 语义） | S18 必须补（仅 C 前端与发射器；不改节点枚举） | 精度 / 边界 |
|---|---|---|---|
| `H_CONST`（浮点 raw） | `HirWord` 可存 45-trit 值；T12 `hv_const_ok` 对 float/double/ldouble 走 `hv_word_u45_ok`；`hir_const` 已可建 | `hr_lower` 的 `N_NUM` 识别 `TRV_FLT_MARK`，直接把词法层 `numw` 的 TF45 raw 转入 `H_CONST`（不经过整数符号拆解）；负字面量/`-0.0` 由一元 `H_FUN` 翻转符号 trit，绝不把 raw 当整数取负 | TF45 原始编码逐位保留；不经过宿主 double；`+0.0`/`-0.0` raw 不同，`H_CONST` 不丢符号位 |
| `H_FBIN`（浮点二元） | `HirOp` 枚举与 `hir_fbin` 已有；T3 只检查两操作数同为浮点 | 发射器接入 `H_FBIN`（`+ - * /`），镜像 `eval_bin` 的 float 分支：raw→`FLW`→`emit_farith_v`→`FSW`→`LW` 回 `TPOOL[d0]`；保留 `d0`/`FSPILL_OFF` 水位。混合 int/float 由降低插入显式 `H_CONV I2F`，另一侧求值后统一在 `d0+2` 转换 | 运算仅限 legacy 已有 `FADD/FSUB/FMUL/FDIV`（TF45 舍入与越界行为与 legacy 同源，不新增算法）；`sub` 只允许 `ADD/SUB/MUL/DIV`；`%`、位运算、逻辑短路不接 |
| `H_FUN`（浮点一元） | `HirOp` 与 `H_OP_NEG` 已有；无构造器助手、无具体校验 | `hr_lower` 把浮点一元 `-` 落 `H_FUN`；发射器镜像 `emit_fneg_raw` 的符号 trit 翻转（`BGEU/ADD/SUB`），不得用整数 `SUB 0` | 仅 `H_OP_NEG` 浮点语义（保 `-0.0`）；`!`/`~` 不作浮点 `H_FUN` 扩义 |
| `H_FCMP`（浮点比较） | `hir_cmp(...,is_float=1,...)` 与 T3 已有；结果恒 int 是契约 | 发射器接入 `H_FCMP`，六比较逐项镜像 `eval_bin`：`<`→`FLT`、`>`→`FLT` 交换、`<=`→`FLE` 不交换、`>=`→`FLE` 交换、`==`→`FEQ`、`!=`→`FEQ`+`SLTIU`；结果落整数 `TPOOL[d0]` | 六种 `H_CMP_*` 全覆盖；只接浮点或混合 int/float（混合经显式 I2F）；`is_float` 读取不得把 uint/char 当浮点；结果 int 不在发射器再转 bool |
| `H_CONV`（I2F/F2I/TRUTH/NONE） | `hir_conv_classify` 与 `H_CONV_*` 枚举已有；T5 调分类器 | 发射器补 `I2F`/`F2I`（镜像 `emit_fcvt_raw(...,1/0,d0)`，保留临时槽）、浮点 `TRUTH`（镜像 `emit_ftruth`：`FEQ(a,+0.0)` 取反，`-0.0` 为假）；C 前端在混合算术/比较、赋值/声明/实参/返回/`_Bool` 转换、`if` 条件处显式插节点 | 分类器仍为唯一合法性入口；`F2I` 向零截断（镜像 `FCVT.W.T`）；`I2F` 与 legacy 同一 `FCVT.F`；`TRUTH` 只对浮点源走 `emit_ftruth`，整数/指针走既有零比较；`NONE` 宽 float/double 同表示不改值 |
| `H_SLOT_SPILL` / `FSPILL_OFF` | 帧公式与 `facq/frel`、`TRV_FVAL_CAP` 已有；`FSPILL_OFF` 由 `gen_func` 按 `float_slot_node_need` 预留 | 复用现有 `FSPILL_OFF` 与 9-byte 搬运槽，不新增槽类型/第二节；发射器不重复分配 freg 槽，保持 `facq/frel` 配对 | 每函数 `TRV_FVAL_CAP*9`；临时转换最多占用 `d0+2`/两 freg，超池按既有 `freg pool exhausted` 响亮退出，不静默 |
| `H_LOAD`/`H_S_STORE`/`H_S_RETURN`/`H_CALL` | `load_mem/store_mem` 对 float/double/ldouble 按 9-byte `LW/SW`；`quals` 保 volatile；ABI 为 9-tryte raw 字；T6/T7/T9 已有 | 准入/降低放开目标子集内浮点标量的读/写/参数/返回；实参/返回值转换用显式 `H_CONV`（或返回路径 `emit_fcvt_raw/emit_ftruth`）；`hbase` 允许浮点返回；不改变 `abi/abi.json` 与调用约定 | 9 tryte（TF45 raw）一字宽，`LOAD/STORE` 不窄化；`volatile` 逐 `quals`；`ret` 不额外窄化；`sret`/聚合体返回不因 float 改变 |

**真正缺的是 `cc/cc.c` 的 C 前端准入 / 降低 / 发射镜像**（不是契约缺节点）：

1. 准入：`hir_leaf_ok`（`cc/cc.c:13347`）无条件拒绝 `TRV_FLT_MARK`；`hir_scalar_word`
   （`cc/cc.c:13379`）不含 `TY_FLOAT/TY_DOUBLE/TY_LDOUBLE`；`hir_expr_tree` 的 N_CAST 只放行
   NONE/EXT/TRUNC/TRUTH/PTRINT、拒绝 `I2F/F2I`；N_UN/N_BIN 逻辑拒绝浮点真值；`num_fits_ll` 拒浮点
   字面量作乘法一侧；`hbase`（`cc/cc.c:17020`）返回类型不含浮点；`expr_has_cx_part` 需保持硬排除。
2. 降低：`hr_lower`（`cc/cc.c:16170`）的 `N_NUM` 未区分 `TRV_FLT_MARK`；`N_BIN` 恒落 `hir_bin` 与
   `hir_cmp(...,0,...)`；`N_UN` 没有 `H_FUN`；`N_CAST` 的 I2F/F2I/TRUTH 需要对应 `H_CONV`；
   `N_CALL`/`N_RETURN`/`N_DECL`/`N_ASSIGN` 需显式转换；浮点条件需显式 `H_CONV TRUTH` 或在发射器镜像。
3. 发射：`hr_emit_expr`（`cc/cc.c:15596`）没有 `H_FBIN`/`H_FUN`/`H_FCMP` 分支；`H_CONV` 只实现
   NONE/EXT/TRUNC/TRUTH（bool/tbool）与 PTRINT，缺 I2F/F2I 与浮点 `TRUTH`。

## 三、建议的变更（复用现有节点；不改 `cc/hir.h` / `cc/hir.c` / HIR 文本 / ABI）

1. **节点映射**（新增节点 0 个）：
   - 浮点字面量 → `H_CONST`，`ty=TY_FLOAT/TY_DOUBLE/TY_LDOUBLE`，`HirWord` 取词法 `numw` 的 TF45 raw
     （正 raw；负号由 `H_FUN` 翻转符号 trit，不把 raw 当整数取负）。
   - 算术 `+ - * /` → `H_FBIN`（同类型或混合 int/float）；`%` 仍不接；比较 → `H_FCMP`（六种）；一元 `-`
     → `H_FUN`；混合 int/float 的隐式提升 → 显式 `H_CONV I2F`（整数侧）；`_Bool`/真值 → `H_CONV TRUTH`。
   - 转换 → `H_CONV`：`I2F`、`F2I`（向零截断）、`TRUTH`（浮点走 `emit_ftruth`）、`NONE`（float/double
     同表示）；其它转换保持现有路径。
   - 读/写/调用/返回：浮点槽沿用 9-tryte `LW/SW`（`load_mem/store_mem`，带 `quals` 保 volatile）；
     `H_CALL` 实参与 `H_S_RETURN` 的浮点转换显式化；`hbase` 放行浮点返回；沿用 9-tryte ABI 与
     `abi/abi.json`（不改 ABI）。
   - 条件/逻辑真值：`if/while/for/?:` 条件与 `!`/`&&`/`||` 的浮点侧，优先在降低/准入阶段显式化
     `H_CONV TRUTH` 并让条件类型为 int；若某形态的 legacy 临时水位不能被显式节点逐字节复现，按 §七
     的字节恒等规则处理，不得硬造等价。
2. **准入放宽面（逐条对应现有拒绝点）**：
   - `hir_leaf_ok`：`TRV_FLT_MARK` 且目标类型为浮点时放行；`hir_scalar_word` 接受浮点（或新增局部
     判据，仍由 `expr_has_cx_part` 先排除 `_Complex`）；`hir_expr_tree` 接纳目标子集内浮点读值、
     算术/比较/一元/转换/混合；`hir_call_fast_ok` 与 `hir_decl_stmt_ok`/`hir_assign_stmt_ok`/
     `hir_ret_expr_ok` 接纳浮点标量（遵循 `float_conv_ok`）；浮点字面量作乘数不走 `num_fits_ll`。
   - **硬排除**：`expr_has_cx_part` 为真（上列 6 个 `_Complex` 函数）一律不接，维持旧路径；
     `volatile` 按既有 `TQ` 判据；`%`、位运算、浮点逻辑短路等不在本片，遇到保持旧路径。
3. **降低/发射镜像**（legacy 侧已有发射器，不新写第二套）：

| legacy 路径（现有锚点） | HIR 节点 / 发射消费者 |
|---|---|
| `eval_bin` 同/混合类型浮点 `+ - * /`（`cc/cc.c:11743`）→ `emit_farith_v` | `H_FBIN`（sub=ADD/SUB/MUL/DIV）→ `emit_farith_v` |
| `eval_bin` 浮点比较（`:11779`）→ `emit_fcmp_v` | `H_FCMP` → `emit_fcmp_v`（`<=/>=` 交换、`!=` FEQ+SLTIU） |
| `eval_leaf`/`eval_bin` 一元负（`:11447`）→ `emit_fneg_raw` | `H_FUN`（sub=NEG）→ `emit_fneg_raw`（符号 trit 翻转） |
| `emit_ftruth`（`:20621`）真值/`_Bool`/条件 | `H_CONV TRUTH`（浮点源）→ `emit_ftruth`；整数侧仍既有 SLTU |
| `emit_fcvt_raw`（`:20424`）整浮/向零截断 | `H_CONV I2F/F2I` → `emit_fcvt_raw` |
| `load_mem/store_mem`（`:11076/:11095`）浮点读写 | `H_LOAD`/`H_S_STORE` → 既有 9-byte `LW/SW` |

`hr_lower` 的 `N_NUM/N_BIN/N_UN/N_CAST/N_CALL/N_RETURN/N_DECL/N_ASSIGN` 对浮点分派到
`hir_const/hir_fbin/hir_cmp(...,1,...)/hir_conv`；`hr_emit_expr` 增加 `H_FBIN/H_FUN/H_FCMP` 与
`H_CONV I2F/F2I/TRUTH` 分支，调用现有 `emit_farith_v/emit_fcmp_v/emit_fcvt_raw/emit_fneg_raw/emit_ftruth`。
不新写一套舍入/比较/转换算法；`H_SLOT_SPILL/FSPILL_OFF` 沿用帧公式，不改 ABI。

**字节恒等注意（澄清 3）**：legacy `eval_bin` 先求值两操作数、再做混合侧 `emit_fcvt_raw(...,1,d0+2)`
（整数侧在左/右决定转换落在 `ra`/`rb`，临时水位固定 `d0+2`），之后才 `FLW/FLW`；比较的交换/取反
与 `!=` 的 `SLTIU` 次序同样固定。`&&`/`||` 的 float 侧在 legacy 里按当前 `CG.TDN` 调 `emit_ftruth`，
条件分支按入口 `base=CG.TDN` 调；`eval_cast` 的 `_Bool` 与 `N_DECL` 初始化各有自己的 `d0` 捕获点。
降低/发射必须逐形态对齐这些求值次序与临时水位；每个形态的目标是 **mode 0 与 IR 路径 `.trv` 逐字节相同**。
若某形态 legacy 序与 IR 路径序无法在不改 legacy 的前提下调和，不允许制造「语义等价」的假一致：
登记到 `tests/golden/byte-identity-whitelist.yaml`（按 `docs/arch/byte-identity-contract.md` 的
`shape/diff_kind/reason/evidence/probe` 字段，归 (c)「两轨都对但字节不同」），或该形态保留旧路径回退；
两者都必须在 `tests/hir_float.py` 与 M5 记录中可见，白名单条目另由 `tests/cpp_byte_identity_wl.py` 复核。
4. **X1 文本边界**：`cpp/c` 当前 C++ 子集无浮点，HIR 1 文本格式不变（`hirl_boot` 不扩
   FBIN/FUN/FCMP token，不在 S18）；`HIRCONS`/`HIRFN` 计数口径不变。

## 四、对 C 侧的影响（受理判据）

| 判据 | 结论 | 证据 / 验收 |
|---|---|---|
| 1 C 侧产物不变 | 设计只改 C 前端浮点准入/降低/发射，不改非浮点节点序列；实现批验收 | Golden `routeb_golden` 130（77 正+53 反）、浮点语料（`tests/matrix/float.c`、`guest_float_consts.c`、`cc_float_*`、`float_*`、`bool_conv`/`cmp_expr`/`cond_expr`）双轨逐字节 + diffid 53/52/52/4/ASan0、L3 固定点、`hir_dual` 1144/0、`hir_general_c` 231/0、`cpp_ir_dual`、`cpp_mode0_golden`、`x1_preflight` 513/513 |
| 2 堆不越线 | 当前 15,959,997 = 31.75%；估算 S18 净增 180–260 行 × 1,940 ≈ +0.35–0.50M，预计 32.4–32.8% **≤33%**；48% 触线即停 | 实现批 `selfhost_heap.py` + `heap_phase_probe.py` 逐片实测；按用户硬约束 ≤33% |
| 3 合自举子集 | 设计满足 | 纯 ISO C、无 VLA、无二元位运算、不引外部符号、函数 ≤500 行；复用现有助手 |
| 4 有生产者也有消费者 | 同批满足（0 新节点） | 生产者=`hr_lower` 构造 `H_CONST/H_FBIN/H_FUN/H_FCMP/H_CONV`；消费者=`hr_emit_expr` 发射；`hir_verify` T3/T5/T12 已存在；X1 文本不变 |
| 5 不新增第二套语义 | 设计满足 | 端点用 `hir_conv_classify`/`float_conv_ok`/`expr_has_cx_part`；发射复用 `emit_farith_v/fcmp_v/fcvt_raw/fneg_raw/ftruth`；不复制转换/舍入表 |
| 6 带回归护栏 | 实现批必做（红锁先行） | 新增 `tests/hir_float.py`（28 个目标函数 + 6 complex 排除钉 + 混合/真值/比较/`-0.0`/负字面量/调用/返回 + HIRFN 防真空 + 改前必红 + `--red` 变异必红）；连同既有浮点三列对拍 |

## 五、替代路径（不采用）

- **新增 `H_FLOAT_CONST/H_FLOAT_BINOP/H_FLOAT_CMP/H_FLOAT_CVT` 节点**：不采用。既有
  `H_CONST/H_FBIN/H_FUN/H_FCMP/H_CONV/H_SLOT_SPILL` 已覆盖；新节点重复语义、扩枚举并触发 40+ 节点表，
  且 `hir_verify` T3/T5/T12 已存在，收益为零。
- **只做纯浮点、不碰混合/真值/调用**：可缩成小片，但 FLOAT 目标（`sh_mixed_conv`、`sh_mix_call_args`、
  `bool_conv`、`sh_neg_zero_cmp`）仍回退，无法证明 S18 收口；不采用。
- **保持 legacy 回退**：零风险但 S18 不存在；不接受。
- **把 `_Complex` 分量也当 TF45 走 FCVT**：重演 P5 静默错编（载荷是整数）；明确排除，留旧路径。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 2026-12-23 | 受理（条件绑定）；要求先补三处澄清（§七） | 复用既有节点、0 新节点；先澄清逐节点支持/边界、6 个 complex 与 28 口径、混合求值序/白名单 | 本 RFC + 文档提交（随后 S18 实现） |

## 七、用户批复条件与三处澄清（2026-12-23）

1. **逐节点「已有 / 需补」表**：§二 已逐项列出 `H_CONST`（TF45 raw 编码路径）、`H_FBIN`（sub 范围与
   TF45 精度/边界）、`H_FUN`（仅 `H_OP_NEG`）、`H_FCMP`（六种比较）、`H_CONV`（`I2F/F2I/TRUTH/NONE`）、
   `H_SLOT_SPILL`（既有 9-byte 搬运槽与 `TRV_FVAL_CAP`）、`H_LOAD/H_S_STORE/H_S_RETURN/H_CALL`（9-tryte
   ABI/volatile）各自已有契约与 S18 只补 C 前端/发射器镜像的界限；不新增 `H_FLOAT_*` 节点。
2. **`_Complex` 排除与 28 口径**：§一 已逐个列出 6 个排除函数（`sh_static_complex_scalar`、
   `sh_static_complex_nested`、`sh_static_complex_array`、`sh_bnd_static_complex_sibling`、
   `sh_bnd_static_complex_union`、`sh_bnd_local_static_complex`）；**S18 FLOAT 目标 = 28（34−6）**，
   不得写「FLOAT 全覆盖」；S18 后理论剩余回退 **119−28=91**（以全表复测为准）。
3. **混合/求值序/字节恒等验收**：§三 第 3 条定义逐形态 legacy `eval` 发射序与 IR 路径序的对齐要求；
   目标为双轨 `.trv` 逐字节相同。若某形态两种求值序在同一对拍中产生不可调和的字节差，**禁止在 IR 路径
   硬造「等价」**；该形态登记 `tests/golden/byte-identity-whitelist.yaml`（形态、差异类型、理由、证据、
   探针；归 (c)）或保留旧路径回退，并在 `tests/hir_float.py` 与记录中列明；白名单由
   `tests/cpp_byte_identity_wl.py` 复核，条目回到逐字节相同即 XPASS 撤销。
