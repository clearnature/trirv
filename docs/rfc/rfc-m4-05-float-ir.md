# RFC-M4-05：浮点数据面接入 Typed-HIR（FLOAT 34 回退，复用既有 H_FBIN/H_FCMP/H_FUN/H_CONV）

状态：**草案（2026-12-23，S18 开工前提交用户批准；批准前不动 `cc/cc.c`）** ｜ 提交：2026-12-23 ｜
来源线：M4 → M3（S18 FLOAT 提议；C 前端准入/降低/发射接入既有 HIR 浮点节点）｜
相关：S18、[`typed-hir.md`](../arch/typed-hir.md) §四/§五、[`m4-float-dataflow.md`](../arch/m4-float-dataflow.md)、
[`w22-remaining-reorder.md`](../arch/w22-remaining-reorder.md)、[`RFC-M4-04`](RFC-M4-04-符号表与Typed-HIR的AST边界.md)

## 一、输入特征（实测；不改代码）

当前全表 B0（`tmp/w24/b0_w38_survey.json`，2401 函数）：回退 119，其中 **FLOAT 34**（任何事件命中；
32 个准入拒绝 + 2 个函数级闸门 `tests/matrix/float.c:half` / `mix_args` 的 `double` 返回）。
旧 B0 的 FLOAT 22 是 W3.8 前口径；W3.8 新增 `tests/matrix/float.c`（12 形状，含 2 个 double 返回函数）
使 FLOAT +12。按站点（`--sites`）：`hir_decl_stmt_ok#9` 17 个 FLOAT 函数、`hir_expr_tree#15` 11 个、
`hir_expr_tree#8`（F2I/I2F 转换）14、`hir_leaf_ok#2`（`TRV_FLT_MARK` 字面量）6、`hir_expr_tree#67` 1、
`hir_expr_tree#60` 1；`hbase` 的 `rk=TY_DOUBLE`（14）2 个。

最小源例（均已在语料/矩阵中出现）：

```c
/* tests/matrix/float.c */
static double half(double x) { return x / 2.0; }
static int sh_add_eq(void) { double a = 1.5, b = 2.5; return (a + b == 4.0) ? 11 : 0; }
static int sh_mixed_conv(void) { int i = 3; double d = i + 0.5; return (int)(d * 2.0); }
static int sh_neg_zero_cmp(void) {
    double n = -0.0;
    return (n == 0.0) * 10 + (n < 0.0) + (-n == 0.0);
}
/* tests/matrix/bool_conv.c：浮点真值走 FEQ(a,+0.0)，不是 raw != 0 */
static _Bool make_half(void) { return 0.5; }
/* tests/corpus/guest_float_consts.c：大 raw 常量 + 混合 */
double d = 1e300; if (!(d > 0.0)) return 4; if ((int)(100.5 * 2.0) != 201) return 8;
```

统计（FLOAT 34 中 6 个是 `tests/matrix/aggregate_init.c` 的 `_Complex` 分量转 int：
`sh_static_complex_*` 3、`sh_bnd_static_complex_*` 2、`sh_bnd_local_static_complex` 1）：
它们的 `__real__`/`__imag__` 类型视图是 double、载荷实为整数（`expr_has_cx_part`），
**不属 S18 的 TF45 放宽面**，保持旧路径（本 RFC 明确排除，不能按 raw 当 TF45 转换）。
其余 **26 个准入核心函数 + 2 个 double 返回 gate 函数 = 28 个可望经 S18 翻到 IR**；6 个 complex 留回退。

## 二、现有契约为什么表达不了 / 缺在哪

**现有 HIR 已经预留浮点节点，不需要新增 `H_FLOAT_*`**：

- [`cc/hir.h`](../../cc/hir.h:43) `H_CONST` 注释已写「整数、TF45 raw、空指针」，`HirWord` 存 45-trit raw；
  [`cc/hir.c`](../../cc/hir.c:303) `hv_const_ok` 对 `TY_FLOAT/TY_DOUBLE/TY_LDOUBLE` 已按 `hv_word_u45_ok`
  验证 TF45 raw（[`cc/hir.h`](../../cc/hir.h:43) 的 T12）。
- [`cc/hir.h`](../../cc/hir.h:63) `H_FBIN`（浮点二元，sub=HirBinOp、两操作数同为浮点）、
  [`cc/hir.h`](../../cc/hir.h:64) `H_FUN`（浮点一元取负）、[`cc/hir.h`](../../cc/hir.h:66) `H_FCMP`
  （浮点比较，结果恒 int）；[`cc/hir.c`](../../cc/hir.c:89) 已有 `hir_fbin`、`hir_cmp(...,is_float=1,...)`，
  [`cc/hir.c`](../../cc/hir.c:453) T3 检查 `H_FBIN/H_FCMP` 两操作数同为浮点。
- [`cc/hir.h`](../../cc/hir.h:108) `H_CONV_I2F` / `H_CONV_F2I` / `H_CONV_TRUTH` 与
  [`cc/hir.c`](../../cc/hir.c:173) `hir_conv_classify` 已覆盖整浮/真值转换；[`cc/hir.c`](../../cc/hir.c:636)
  自检已验 `I2F/F2I/TRUTH` 分类；`H_SLOT_SPILL`（[`cc/hir.h`](../../cc/hir.h:200)）为浮点搬运槽预留。

**真正缺的是 `cc/cc.c` 的 C 前端准入 / 降低 / 发射镜像**（不是契约缺节点）：

1. 准入：`hir_leaf_ok`（`cc/cc.c:13347`）无条件拒绝 `TRV_FLT_MARK = "=LIT"`；`hir_scalar_word`
   （`cc/cc.c:13379`）不含 `TY_FLOAT/TY_DOUBLE/TY_LDOUBLE`，使 `hir_expr_tree#15`、`hir_decl_stmt_ok#9`、
   `hir_call_fast_ok` 返回/形参/实参 拒收浮点；`hir_expr_tree#8` 只放行 NONE/EXT/TRUNC/TRUTH/PTRINT，
   拒绝 `I2F/F2I`；`hir_expr_tree#60/#65` 拒浮点真值/逻辑；`hir_expr_tree#67` 的 `num_fits_ll` 拒浮点字面量
   作乘法一侧；`hbase`（`cc/cc.c:17020`）返回类型不含浮点。
2. 降低：`hr_lower`（`cc/cc.c:16170`）的 `N_NUM` 未区分 `TRV_FLT_MARK`（把 raw 当整数常量类型 sent）；
   `N_BIN` 恒落 `hir_bin` + `hir_cmp(...,0,...)`，没有 `hir_fbin`/`hir_cmp(...,1,...)`；`N_UN` 没有 `H_FUN`；
   `N_CAST` 的 `I2F/F2I` 没有对应的 `H_CONV` 节点；浮点真值未插入 `H_CONV TRUTH` 或镜像 `emit_ftruth`；
   `N_CALL` 实参/返回未按浮点做 FCVT/搬运。
3. 发射：`hr_emit_expr`（`cc/cc.c:15596`）没有 `H_FBIN`/`H_FUN`/`H_FCMP` 分支；`H_CONV` 只实现
   NONE/EXT/TRUNC/TRUTH（`_Bool`/`__tbool`）与 PTRINT，缺 I2F/F2I 与浮点 `TRUTH` 的 FEQ 路径；
   浮点搬运槽需沿用现有 `FSPILL_OFF`（`cc/cc.c:16898`；`float_slot_node_need` 已从 AST 扫描，C 前端
   HIR 路径仍有该 AST 扫描）并复用 `emit_farith_v`/`emit_fcmp_v`/`emit_fcvt_raw`/`emit_fneg_raw`/`emit_ftruth`
   （`cc/cc.c:20374`–`20621`）。

## 三、建议的变更（复用现有节点；不改 `cc/hir.h` / `cc/hir.c` / HIR 文本 / ABI）

1. **节点映射**（值节点 0 个新增）：
   - 浮点字面量：`H_CONST`，`ty=TY_FLOAT/TY_DOUBLE/TY_LDOUBLE`，`u.w` = 非负 45-trit TF45 raw
     （`neg=0, hi=0`；`numw` 由 `TRV_FLT_MARK` 标出的 `N_NUM` 直接取；HIR 内不保留 `=LIT` 字符串）。
   - 算术 `+ - * /`：`H_FBIN`（sub=ADD/SUB/MUL/DIV；`%` 不安全，仍拒）；同类型直接；混合 int/float 时
     在降低侧保留显式 `H_CONV I2F` 语义，并由发射器镜像 `eval_bin` 的求值/转换顺序（两操作数先求值，
     再对整数侧 `emit_fcvt_raw(...,1,d0+2)`），逐字节对拍；禁止复制第二套转换语义。
   - 比较：`H_FCMP`（sub=HirCmpOp；结果 `ty=int`）；混合 int/float 同法插入 I2F；发射镜像
     `emit_fcmp_v`：`<`→FLT、`>`→FLT 交换、`<=`→FLE 不交换、`>=`→FLE 交换、`==`→FEQ、`!=`→FEQ+SLTIU。
   - 一元 `-`：`H_FUN` sub=`H_OP_NEG`（镜像 `emit_fneg_raw` 的符号 trit 翻转，保 `-0.0`；不得用整数 `SUB 0`）。
   - 真值/逻辑：`if/while/for/?:` 条件及 `!`/`&&`/`||` 的浮点侧以 `H_CONV TRUTH` 显式化（`ty=TY_INT/_Bool`）；
     `H_CONV TRUTH` 从浮点源移交给 `emit_ftruth`（FEQ(a,+0.0) 取反，`-0.0` 为假）；`H_S_IF/H_S_LOOP/
     H_S_BRANCH` 的 T9 仍见整数条件。`H_BIN` 的 `&&`/`||` 发射分支对真值子节点镜像 `eval_bin` 的
     短路序列（不改节点形状；若需避免重复 SLTU，发射器识别 `H_CONV TRUTH` 子节点直接发 `emit_ftruth`）。
   - 整浮/真值转换：`H_CONV`（`I2F`→`FCVT.F`；`F2I`→`FCVT.W.T` 向零截断；`TRUTH`→`emit_ftruth`；
     `NONE` 用于 float/double 同表示不改值）；全部复用 `hir_conv_classify` 与既有 `emit_fcvt_raw`。
   - 读/写/调用/返回：`H_LOAD`/`H_S_STORE` 的 float 槽沿用 9-tryte `LW/SW`（带 `quals` 保存 volatile）；
     标量 float 实参/形参/返回按 9-tryte TF45 raw 字走既有 ABI（`abi/abi.json`）；`hbase` 对
     `TY_FLOAT/TY_DOUBLE/TY_LDOUBLE` 返回放行，`H_S_RETURN` 走既有 a0 通道（无窄化）。
2. **准入放宽面（逐条对应现有拒绝点）**：
   - `hir_leaf_ok`：`TRV_FLT_MARK` 且目标类型为浮点时返回 1；`hir_expr_tree` 的 N_VAR/N_DEREF/N_INDEX/
     N_MEMBER 读值与 N_BIN/N_UN/N_CAST/N_IF 接纳浮点标量；`hir_call_fast_ok` 的返回/形参/实参接受浮点标量；
     `hir_decl_stmt_ok`/`hir_assign_stmt_ok` 接受浮点标量声明与赋值（含初始化转换，遵循 `float_conv_ok`）；
     `hir_ret_expr_ok` 接受浮点返回；`hir_expr_tree#67` 对浮点字面量乘数不套 `num_fits_ll`（走通用 FMUL）。
   - **硬排除**：`expr_has_cx_part` 为真（`_Complex` 的 re/im 分量）一律不放行，维持原回退；不改变
     `_Complex` P5 载体语义；`volatile` 按既有 `TQ` 判据处理（仅允许既有 volatile 规则可覆盖的形状）。
3. **降低/发射镜像**（legacy 侧都是现有发射器，不新写第二套）：

| legacy 路径（现有锚点） | HIR 节点 / 发射消费者 |
|---|---|
| `eval_bin` 同类型浮点 `+ - * /`（`cc/cc.c:11743`）→ `emit_farith_v` | `H_FBIN`（sub=ADD/SUB/MUL/DIV）→ `emit_farith_v` |
| `eval_bin` 浮点比较（`:11779`）→ `emit_fcmp_v` | `H_FCMP` → `emit_fcmp_v`（`<=/>=` 交换、`!=` FEQ+SLTIU） |
| `eval_leaf`/`eval_bin` 一元负（`:11447`）→ `emit_fneg_raw` | `H_FUN`（sub=NEG）→ `emit_fneg_raw`（符号 trit 翻转） |
| `emit_ftruth`（`:20621`）真值/`!`/逻辑侧 | `H_CONV TRUTH`（浮点源）→ `emit_ftruth`；`!` 走 `H_UN LNOT` |
| `emit_fcvt_raw`（`:20424`）整浮/向零截断 | `H_CONV I2F/F2I` → `emit_fcvt_raw` |

`hr_lower` 的 `N_NUM/N_BIN/N_UN/N_CAST/N_CALL/N_RETURN/N_DECL/N_ASSIGN` 对浮点分派到
`hir_const/hir_fbin/hir_cmp(...,1,...)/hir_conv`；`hr_emit_expr` 增加 `H_FBIN/H_FUN/H_FCMP` 与
`H_CONV I2F/F2I/TRUTH` 分支，调用现有 `emit_farith_v/emit_fcmp_v/emit_fcvt_raw/emit_fneg_raw/emit_ftruth`；
不新写一套舍入/比较/转换算法；`H_SLOT_SPILL/FSPILL_OFF` 沿用现有帧公式，不改 ABI。
**字节恒等注意**：legacy `eval_bin` 先求值两操作数、再做混合侧 `emit_fcvt_raw`（d0+2），
`&&`/`||` 按每侧类型调用 `emit_ftruth`；降低/发射必须保持相同的求值次序与临时水位（实现批用
`tests/hir_float.py` 逐形态字节对拍锁定，特别是混合算术/比较/参数/三目/逻辑）。
4. **X1 文本边界**：`cpp/c` 当前 C++ 子集无浮点，HIR 1 文本格式不变（`hirl_boot` 不扩 FBIN/FUN/FCMP token，
   不在 S18）；`HIRCONS`/`HIRFN` 计数口径不变。

## 四、对 C 侧的影响（受理判据）

| 判据 | 结论 | 证据 |
|---|---|---|
| 1 C 侧产物不变 | **未测（实现批验收条件）** | 设计只改 C 前端浮点准入/降低/发射，不改非浮点节点序列；实现批须过 **Golden 130（routeb_golden 130=77 正+53 反）**、浮点语料（`tests/matrix/float.c`、`tests/corpus/guest_float_consts.c`、`cc_float_*`、`float_*`、`bool_conv`/`cmp_expr`/`cond_expr`）双轨逐字节相同 + diffid（输入 53 / 接受 52 / 目标 52 同 0 异 / 链接 4/4 / ASan/UBSan 0）、L3 固定点、`hir_dual` 1144/0、`hir_general_c` 231/0、`cpp_ir_dual`/`cpp_mode0_golden` 全绿、`x1_preflight` 513/513 |
| 2 堆不越线 | **未测；估算 +180–260 行 × 1,940 tryte ≈ +0.35–0.50M tryte**（当前 15,959,997 = 31.75%，估算后约 32.4–32.8%，低于 48%） | 行数估算含准入/降低/发射与搬运槽镜像；实现批以 `selfhost_heap.py` + `heap_phase_probe.py` 实测，触线即停 |
| 3 合自举子集 | 设计满足 | 纯 ISO C、无 VLA、无二元位运算、不引外部符号、函数 ≤500 行；复用现有助手 |
| 4 有生产者也有消费者 | 同批满足（0 新节点） | 生产者=`hr_lower` 构造 `H_CONST/H_FBIN/H_FUN/H_FCMP/H_CONV`；消费者=`hr_emit_expr` 发射；`hir_verify` T3/T5/T12 已存在；X1 文本不变 |
| 5 不新增第二套语义 | 设计满足 | 端点用 `hir_conv_classify`/`float_conv_ok`/`expr_has_cx_part`；发射复用 `emit_farith_v/fcmp_v/fcvt_raw/fneg_raw/ftruth`；不复制转换/舍入表 |
| 6 带回归护栏 | 实现批必做（红锁先行） | 新增 `tests/hir_float.py`（FLOAT 34 形状代表 + 混合/真值/比较/-0.0/负字面量/调用/返回/复杂边界 + HIRFN 防真空 + `--red` 变异必红），并连同 `tests/matrix/float.c`、`cc_float_*`、`float_*` 三列对拍 |

## 五、替代路径

- **新增 `H_FLOAT_CONST/H_FLOAT_BINOP/H_FLOAT_CMP/H_FLOAT_CVT` 节点**：不采用。`cc/hir.h` 已有
  H_CONST/H_FBIN/H_FUN/H_FCMP/H_CONV/H_SLOT_SPILL；新节点会重复语义、扩大枚举并触发 40+ 节点表
  （RFC-M4-03 已报警示），且 `hir_verify` T3/T12 已存在，收益为零。
- **只做纯浮点、不碰混合/真值/调用**：可缩成小片，但 FLOAT 34 的 core 矩阵（`sh_mixed_conv`、
  `sh_mix_call_args`、`bool_conv`、`sh_neg_zero_cmp`）仍回退，无法证明 S18 收口；不推荐。
- **保持 legacy 回退（现状）**：零风险，但 FLOAT 34 与多类阻塞继续占用回退面，S18 不存在；不接受。
- **把 `_Complex` 分量也当 TF45 走 FCVT**：会重演 P5 静默错编（分量是整数载荷）；明确排除，留旧路径。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 待用户 | 受理 / 打回 / 撤回 | S18 开工前置（暂不动 `cc/cc.c`） | —— |
