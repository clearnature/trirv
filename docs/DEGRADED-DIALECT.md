# 降级方言设计（M3.5 执行表 ⑥；2026-12-14，仅文档）

本页回答 ⑥ L1/L2：**盘点 C 与 C++ 各自进入共享类型和记录缓冲的边界**，并定义
降级前后允许的操作、转换、失败状态与校验位置。本文档**不实现方言、不加新 IR、不改后端**；
所有断言以当前源码为准，锚点行号取自 `f341e77c952b1f6c`（16,444 行）。

## 〇、先给结论

1. **今天没有「共享 Type ADT」**。C++ 前端（`cpp/src/`，Python）经
   `cpp_lower.py` + `cpp_emit.py` 发射 **C 源文本**，`trirv_cc` 再从词法开始重新建类型；
   C 与 C++ 共享的是 **C 文本 + ABI**，不是 `Type*`。蓝图 §2.1 的统一 Typed AST / Type core
   仍是**待建**，不在 M3.5 范围。
2. **记录缓冲只有一份**：`RecBlock` / `REC_SPEC[]` / `hir_verify_*` 都在 `trirv_cc` 内；
   C++ 不直接接触记录，它先降成 C 文本，因此「C++ 进入记录缓冲」的边界等同 C 前端边界。
3. **C++ 子集当前没有浮点类型**：`cpp_types.py` 只有 `TBool / TInt / TChar / TVoid / TClass /
   TPtr / TRef`，`cpp/src/` 全目录 0 处 `double` / `float`。整浮转换是 **C-only 路径**，
   C++ 侧今天既不能表达、也不会发射。
4. 因此本页的「降级方言」有两层含义：
   - **今天**：C++ → C 文本的**发射契约**（B1），加 C → Type → 记录的两段内部契约（B2/B3）；
   - **将来**：蓝图 L2/L3 的共享 Type core + Typed HIR；本页第 7 节给出迁移边界，不实现。

## 一、已实现的边界图

```text
C23 源文本 ──> [预处理/词法] ──> [Parser AST] ──> [B2 TypeCtx 驻留] ──> [fsem 语义走查]
                                                                        │
C++23 源文本 ──> [cpp_lexer/parser/sema · CType ADT]                       │
                    │                                                  ▼
                    └─> [cpp_lower：C 形态决策] ──> [cpp_emit：C 文本] ──┘（B1：重新词法/解析）
                                                                        │
                                                                        ▼
                                                   [Lower：RecBlock 记录 + 帧/槽/搬运槽]
                                                                        │
                                                                        ▼
                                                   [B3 校验：hir_verify_stage 五档]
                                                                        │
                                                                        ▼
                                                   [encode → TRV2 / .trvo]
```

| 边界 | 生产者 → 消费者 | 今天承载的信息 | 丢失/不可表达 |
|---|---|---|---|
| **B1** C++→C 文本 | `cpp_lower.py` / `cpp_emit.py` → `trirv_cc` 词法 | 类型拼写（`type_c`）、mangle 名、struct 定义、显式 cast、`__init_stage` 展开、异常/RAII 展开后的 C 语句 | C++ 类型身份（引用→指针、类→tag）、重载身份（只剩 mangle 名）、`const` 一致性（只靠 cast 约定）、拷贝构造/析构（`trirv_cpp_byvalue_guard.py` 对用户拷贝/析构类按值传参**明确拒绝**，不静默 C 复制） |
| **B2** C 解析→Type | `trirv_cc` Parser → `cc/trirv_type.c` | 全部 `Expr`/`Decl` 的语义 `Type*`（驻留表指针）；标量/指针/数组/函数/结构/联合/枚举/`_BitInt`/复数载体/浮点 | 类型串只是诊断与 `.trvo` 文本编码；语义判定一律走 `type_kind` / `type_*` |
| **B3** Type→记录 | `eval_*` / `gen_stmt` → `RecBlock` | 指令记录（R/I/S/U/J、F 算术/比较/搬运/转换）、标签、RAW、槽位（帧偏移、sret 缓冲、FSPILL 搬运槽、实参块、VMT） | 源码级控制结构（循环/三目已降成标签与分支）；记录阶段不可逆 |
| **B4** 记录→产物 | `rec_encode` → TRV2 / `.trvo` | 9-tryte 指令字、重定位、符号；每字节 0..242 | 调试信息与优化的交互（M4 N-M4-7） |

## 二、B1：C++ → C 文本的发射契约

**允许的操作（今天实际发射面，均由 `cpp_lower.py` 决定）**

- 类型拼写：`int` / `char` / `void` / `struct <mangled>` / 指针 / 函数指针；`T&` 形参降成
  `T *`，引用返回降成取址；跨类成员经同 `const` 性 cast。
- 名字：方法/函数 mangle（`cpp_mangle.py`）；类 → `struct` tag；命名空间 → `_` 展平。
- 控制流与表达式：C 语句/表达式（if/while/for/switch/return、赋值、二元、三目、调用）；
  构造/析构与异常用 `__init_stage`、`__ex_*` 辅助变量展开成显式语句。
- 值语义：类按值传参/返回走 C 的 struct 形参/返回（sret）；用户拷贝构造/析构类按值传参
  在 B1 **直接拒绝**（不发射）。
- **不发射**：浮点（类型模型没有）、VLA（C++ 子集没有）、位域/`_BitInt`（前端不支持）、
  模板/概念（子集外）。

**转换**：B1 只做**语法形态**转换（引用→指针、this→`struct X *`、成员→cast）；数值转换
不在这里决定——发射的 C 文本里出现的隐式/显式转换由 B2 的 `float_conv_ok` 判据负责。
今天 C++ 侧没有浮点，所以 B1 的数值转换面只有整数族（9-tryte 同宽，无表示损失）。

**失败状态**

| 状态 | 触发 | 产物 |
|---|---|---|
| 前端 `SemaError` | C++ 子集外语法/类型错误 | 无 C 文本、无产物 |
| B1 拒绝（E0 诊断） | 用户拷贝构造/析构类按值传参等不可安全降级的形态 | 无 C 文本 |
| B1 发射了 B2 不接受的形式 | 前端/后端契约漂移 | `trirv_cc` 诊断；按门禁失败处理（不是运行时错） |

**校验位置**：C++ 前端套件 + `trirv_cpp_*` 门禁 + 宿主 strict oracle + `trirv_cc` 编译/运行；
B1 不允许静默跳过（发射失败必须报错）。

## 三、B2：C 解析 → Type ADT

**共享类型语义**（`cc/trirv_type.c`）

- `intern()` 是唯一入口：同构类型在 `TypeCtx` 内驻留成同一 `Type*`；指针即身份。
- 构造子：标量、指针、数组、函数（带签名、形参 `Type*`）、结构/联合（字段 `Type*`）、
  枚举、`_BitInt`、`__tint/__tbool`、复数载体（`struct __trv_complex`）。
- 所有权：类型随 `TypeCtx` 生命周期；AST 节点按函数流式释放（`ast_release`）。
  类型串只允许出现在诊断、`.trvo` 文本编码与 `TRV-TY-EXEMPT` 登记点。

**允许的数值转换（与 I-37 一致）**

- 标量整数 ↔ 浮点：强转、初始化、赋值、复合赋值、`return`、直接/已知签名间接调用的实参、
  三目选中臂；发射 `emit_fcvt_raw`（FCVT.F / FCVT.W.T）。
- 浮点 → `_Bool`：所有路径按真值（`emit_ftruth`，FEQ 与 `+0.0`）。
- 保留拒绝：指针 ↔ 浮点、复数载体数值转换、聚合体复合赋值、`%`/`%=`/`~`/`switch`/下标
  的浮点误用（C 约束）。

**失败状态**：`fsem` 诊断（`cx_errorf`），解析错误保证零产物；毒化表达式不再级联。

**校验位置**：`tests/trirv_cc_type_unit.py`（495 项）、`trirv_cc_b4e_contract.py`（43/0）、
`trirv_cc_float_guard.py`（60/60）、实现标准锁（类型串五棘轮 15/0/8/0/15）。

## 四、B3：Type → 记录缓冲

- **五档阶段**（`cc/trirv_cc.c:8455`）：`HIR_S0_OPEN`、`HIR_S1_FN`、`HIR_S1_ORD`、
  `HIR_S2_CONCAT`、`HIR_S3_DONE`；`S3_DONE` **不校验**（对象已释放，校验即 UAF）。
- **`REC_SPEC[]`**：结构记录/指令区间的字段规格，层 1 校验按表驱动；保留 kind 5..7 是空洞。
- **槽位**：帧偏移（`LocVar.off`）、sret 隐藏缓冲（`SRET_BASE`）、FSPILL 搬运槽
  （`FSPILL_OFF`，由 `farith_slot_walk` 置位）、实参暂存块（`ARG_OFF/ARG_SZ`）、
  VMT/VOLP 侧表（按函数清尾）。
- **控制流**：标签表（`atom` 标签）、条件/无条件分支、`JAL`/`JALR`、长跳转 veneer
  （`ARCH-TRAMPO`）、弛豫定点（`DEF-RELAX-01`）。
- **所有权与生命周期**：每函数一个 `RecBlock`，按序 concat 成扁平 `RECF`；流式释放
  （Parse→Lower→Emit→`ast_release`）；`hir_verify_stage` 只由 mutator 在返回前调用。
- **校验位置**：`hir_verify_stage(对象, 期望阶段, DiagSink*)` 唯一入口（G-M3-5a/b/c）；
  层 1 记录结构、层 2 函数帧/标签、层 3 冲突访问（窄口径报告器，永不 REJECT）。

## 五、三个走查

### 5.1 整浮转换

| 步骤 | C 路径 | C++ 路径（今天） |
|---|---|---|
| 源码 | `double d = 1;` | **不可表达**（`cpp_types` 无浮点构造子；`cpp/src` 0 处 double/float） |
| B1 | —— | —— |
| B2 | `fsem_init` → `float_conv_ok`（标量、非复数）→ 放行 | —— |
| B3 | `gen_init_at` → `emit_fcvt_raw(r, 1, TDN)` → `FCVT.F` 记录 + FSPILL 槽 | —— |
| 失败样例 | `double *p; double d = p;` → `conversion` 诊断、零产物；`struct S s; double d = s;` 同 | —— |
| 校验 | I-37 / `trirv_cc_b4e_contract.py` T06–T09/T14–T21；`float_convert` 58/0 | 前端套件只覆盖整数族 |

结论：整浮转换的契约完全落在 B2/B3；B1 若将来引入 C++ 浮点，必须只发射 C 侧已接受的
标量转换拼写，不得自带一套转换语义。

### 5.2 结构体 sret

| 步骤 | C 路径 | C++ 路径 |
|---|---|---|
| 源码 | `struct S f(void);` / 调用 `f()` | 类按值返回（mangled 函数返回 `struct X`） |
| B1 | —— | `cpp_lower` 发射 C 函数定义/原型（mangle 名）；用户拷贝构造/析构类按值传参在 B1 拒绝 |
| B2 | `call_fn_type` → `call_ret_adt` → `struct_of` 为真；`sret_target` 定 `FUNC_SRET` | 同上（与 C 同一路） |
| B3 | 隐藏参数 `a0` = 调用方帧内缓冲；`abase=1`，实参窗口后移；`N_RETURN` 用 `copy_words` 写回；`sret_slot_walk` 预留缓冲；类型不符的实参在 `eval_call` 被转换/拒绝 | 同上 |
| 失败样例 | 返回标量却被调用方按聚合体取（签名不一致）→ 语义/`call_arity_check` 诊断；函数指针签名未知时按变参布置（ABI 守卫） | 前端类型检查；B1 不发射不安全拷贝 |
| 校验 | `trirv_cc_fnptr_agg_ret.py`（94 PASS / 0 FAIL）、矩阵、HIR 层 2（帧/标签） | `trirv_cpp_vcall_agg_ret.py`、by-value guard、strict oracle |

待建（不在本页实现）：**调用签名匹配的 HIR 负例**（G-M4-2 / N-M4-2）与 **sret 类型一致的
直接机检**（N-M4-4）——它们排在 M4，不阻塞 ⑥/⑦。

### 5.3 VLA

| 步骤 | C 路径 | C++ 路径（今天） |
|---|---|---|
| 源码 | 局部 1D/2D VLA、N 维 runtime VMT 形参（P3 边界） | **不支持**（C++ 子集无 VLA，B1 不发射） |
| B2 | 解析期捕获维度表达式 `dvla_dims`；形参 VMT 侧表登记（`SYM.VMT`） | —— |
| B3 | `gen_vla_decl`：运行时按 `size/stride` 抬高 `sp`，`s0` 统一恢复；`nd<1||nd>8` 硬报错；VMT 形参在函数下降完按 fn 清尾 | —— |
| 失败样例 | 维度 >8 → `UNSUPPORTED: VLA with %d dimensions`；非整数维度 → 语义诊断 | —— |
| 校验 | `trirv_cc_vmt_param.py` 36/0；P3 套件；矩阵 | —— |

若将来 C++ 子集引入 VLA，唯一合法路径是 B1 发射 C 的 VLA 拼写，并遵守同一 8 维上限与
`gen_vla_decl` 的栈恢复契约；不允许前端自造另一套栈分配。

## 六、允许 / 禁止 / 失败状态总表

| 边界 | 允许 | 禁止（今天） | 失败状态 | 校验 |
|---|---|---|---|---|
| B1 | 整数族/类/指针/引用/函数指针的 C 拼写、mangle、显式 cast、`__init_stage` 展开 | 浮点、VLA、位域/`_BitInt`、模板、用户拷贝/析构类按值传参 | 前端 E0 诊断；不得静默发射 | cpp 门禁 + strict oracle + `trirv_cc` 接受性 |
| B2 | 标量整浮转换（I-37 全路径）、`_Bool` 真值、布局/限定符 | 指针↔浮点、复数数值转换、聚合体复合赋值、C 约束违规 | `fsem` 诊断、零产物 | type unit、b4e lock、float_guard、std lock |
| B3 | 记录结构/帧槽/分支/标签/搬运槽 | 未登记 mutator、S3 后校验、槽越界（⑦ 要补的机检） | `hir_verify_*` 报错；`FSPILL_OFF=-1` 内部错误 | G-M3-2/5、ownership lock、HIR L3 |

## 七、待建与迁移边界（不属于 ⑥）

1. **共享 Type core / Typed AST（蓝图 L2）**：今天的 B1 文本往返会丢失 C++ 类型身份；
   若将来合流，`cpp_types` 的构造子必须与 `cc/trirv_type.c` 的 ADT 一一映射，B1 文本边界
   才能退役。在此之前，**B1 的 C 接受性就是契约**，不得假设共享类型存在。
2. **Typed HIR（蓝图 L3）**：今天的记录是 Lower 后的指令流，不是显式类型三地址码；
   ⑦ HIR L2 只加**帧槽越界与访问宽度**检查，不引入新 IR。
3. **降级方言的失败状态**要保持在「显式诊断 + 零产物」，不允许用运行时兜底掩盖 B1/B2 的
   契约漂移。

## 八、关联

- 执行表：[`M3.5-EXECUTION.md`](M3.5-EXECUTION.md) ⑥（L1/L2）。
- 管线与层间契约：[`ARCH-ROUTE-B-BLUEPRINT.md`](ARCH-ROUTE-B-BLUEPRINT.md) §2.1。
- 类型与转换：[`INVARIANTS.md`](INVARIANTS.md) I-37、[`B4E-CONTRACT.md`](B4E-CONTRACT.md)。
- 记录校验：G-M3-2 / G-M3-5（[`hard-gates.md`](hard-gates.md)）、[`arch/m3-pipeline.md`](arch/m3-pipeline.md)。
- C++ 侧：[`../cpp/src/cpp_types.py`](../cpp/src/cpp_types.py)（类型 ADT）、
  [`../cpp/src/cpp_lower.py`](../cpp/src/cpp_lower.py)（C 形态决策）、
  [`../cpp/src/cpp_emit.py`](../cpp/src/cpp_emit.py)（C 文本装配）。
