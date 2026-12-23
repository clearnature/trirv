# HIR 方言标记契约（HIR Dialects）——M6 规划

状态：**设计基线（2026-12-23 用户裁决的一部分；M6 才实现，当前无代码改动）** ｜
相关：[`language-onboarding-contract.md`](language-onboarding-contract.md)、[`typed-hir.md`](typed-hir.md)、
[`ARCH-ROUTE-B-BLUEPRINT.md`](../ARCH-ROUTE-B-BLUEPRINT.md) §十

## 一、定位：方言是附加约束，不是新 IR

HIR 保持现有 **41 个节点**（`HirOp` 20 含 `H_NONE` + `HirStmtOp` 21 含结构化语句/标签）与既有
`Type*` / `HirWord` / `HirCall` / `HirFunction` 语义不变。不建「超级 IR」、不建 LIR 层、不按语言
复制 HIR 变体（不采用 `C_HirExpr` / `Rust_HirExpr` 这类方案）。

**采用方案 A**：每个 HIR 节点带一个方言标记字段 `dialect`（规划）：

| 标记 | 含义 | 当前/规划 |
|---|---|---|
| `DIALECT_C` | C 语言前端产出的 HIR（默认值） | 当前 `cc/cc.c` 路径在 M6 接线时默认标 C |
| `DIALECT_CPP` | C++ 前端（`cpp/c` / X1 直出）产出的 HIR | 当前 X1 HIR 文本 §M6 补标；M6 前不变 |
| `DIALECT_RUST` | Rust 前端（RF 线/M7+）产出的 HIR | 仅预留；M6 建标记与校验框架，M7+ 才可能使用 |
| 未来语言方言 | 由语言接入契约分配新编号；未知编号 = 硬错 | M6 起只允许按契约分配，不能复用旧号 |

> `H_S_DROP` 不是当前 41 节点中的节点；本页示例中的「drop 触发析构」只表示未来方言可能需要
> **附加约束或运行时 hook**。若未来某方言确需新增节点，必须单独走 RFC-M4-0x，不能借“方言标记”
> 绕过 41 节点稳定性承诺。M6 也不预造任何新节点。

## 二、接口与校验顺序

规划接口（M6 实现；当前仓内不存在这些方言函数）：

```c
/* 现有基础校验器保持不变：T1–T12 仍是唯一基础关口。 */
int hir_verify(const HirFunction *fn, HirDiag *dg);

/* 规划：基础校验通过后，再按方言执行附加约束。 */
int hir_verify_dialect_c(const HirFunction *fn, HirDiag *dg);
int hir_verify_dialect_cpp(const HirFunction *fn, HirDiag *dg);
int hir_verify_dialect_rust(const HirFunction *fn, HirDiag *dg);
/* 未知方言无处理器：拒绝（非零诊断），不得落到「无约束」放行。 */
```

**顺序硬规则**：

1. 任何方言都必须先过基础 `hir_verify`（T1–T12）；
2. 方言校验是附加层，**不得放宽、覆盖或跳过**基础 T 规则；
3. 方言规则命中（如 Rust-dialect 的穷尽性约束、Drop hook 条件）由该方言专属
   `hir_verify_dialect_*()` 给出诊断；基础规则与之独立；
4. 未知方言 / 缺失处理器的方言是硬错，不允许静默回退 C 语义。

## 三、字段与元数据边界

- `dialect` 是节点级标记（M6 开工 RFC 定字段布局与文本编码）；默认值为 0（C）。
- 节点构造 API（SDK 的 `hir_*`）携带/继承方言；手工 `HirNode` 只允许测试内部使用。
- 方言所需的附加元数据（例如穷尽性标志、hook 属性）若无法放在现有节点字段中，
  必须由 M6 的方言 RFC 明确定义存放点；**不得改变既有节点语义或悄悄增加 `HirOp`**。
- 后端/发射器若需按方言分派，只允许在「方言校验后的附加语义」或运行时 hook 边界分派；
  同一 HIR 节点在 `DIALECT_C` / `DIALECT_CPP` 下的既有语义保持一致。
- `DIALECT_C` 与 `DIALECT_CPP` 的 M6 接线必须保持现有 C/C++ 产物逐字节不变；
  HIR 文本格式若需携带方言，走 RFC-M4-02 文本版本/装载器扩展，不先改 `hirl_boot`。

## 四、各语言方言的约束示例（设计边界）

| 方言 | 可附加的约束（示意） | 不允许（需另走 RFC） |
|---|---|---|
| `DIALECT_C` | 以现有 C 语义为准；可把 C 前端当前准入/校验条件标成方言内约束 | 借 C 方言放宽基础 T1–T12 |
| `DIALECT_CPP` | 保留 C++ 前端到 HIR 的现有语义；如模板/RAII 降级后的附加不变量 | 修改 `H_TYPE`/语句节点语义；把 C++ 语义塞进新节点 |
| `DIALECT_RUST`（预留） | 模式分派穷尽性、所有权/借用检查后的 IR 级不变量、drop/panic 的运行时 hook 绑定要求（借用检查本身在 Layer 0 sema 完成，不在 HIR 做） | 以 `H_S_DROP` 等不存在节点绕过 41 节点表；在 HIR 里重做 borrow checker |
| 其他未来方言 | 由各自 `hir_verify_dialect_<lang>()` 追加语言特有约束；复用 Type ADT 与 41 节点 | 新建一套平行的 HIR/后端/ABI |

## 五、验收与门禁（M6 开工时建，当前不建空壳）

- **基础不弱化锁**：每个方言构造「基础合法但方言非法」「方言合法但基础非法」两类样本，
  证明基础 T1–T12 仍先拒；变异体证明方言校验不能放行基础违规。
- **节点稳定性锁**：41 节点枚举名与数值不变；新 `HirOp` 出现即红；
  RFC 未受理不得新增节点。
- **字节恒等**：M6 接线后 C/C++ 既有套件（`hir_dual`、`cpp_ir_dual`、`diffid`、Golden 130）逐字节不变。
- **形态矩阵**：每个方言至少 3 正例 + 3 边界例（含未知方言、跨方言节点混用、缺失附加元数据），
  并由对应 `hir_verify_dialect_*()` 给出稳定诊断。
- **堆与文档**：`dialect` 字段若使 `HirNode`/`HirFunction` 布局变大，必须重测 `selfhost_heap`
  与堆账（不得越过红线）；同步更新 `docs/INVARIANTS.md` 与 `docs/hard-gates.md` 条目。

## 六、当前边界

本页只定义 M6 的契约与设计边界：**当前没有 `dialect` 字段、没有 `hir_verify_dialect_*()` 代码、
没有新节点、没有改 `cc/hir.h` / `cc/hir.c` / 现有 ABI/HIR 文本**。M6 开工时按 RFC 流程落字段、
校验器与锁；M5 保持 C/C++ 主线（S18–S25、W5.2/W5.3），不因本页改变现有产物与里程碑闸门。

## 七、W5.2/W5.3 施工前置：C 前端私有编码冻结清单（防碰撞）

> 依据 2026-12-23 用户核账修正：以下均为 `cc/cc.c` 内部借用既有 `HirNode` 字段/枚举的私有编码，
> **不是**本页的方言字段（`dialect`）或 HIR 公共节点语义；完整表见
> [`hir-private-conventions.md`](hir-private-conventions.md)（2026-12-24 原地升级为**唯一权威表**，含生产者/消费者/边界/断言列）。W5.2 统一词法/预处理/诊断层与
> W5.3 合并 sema/parser 模式分派**不得复用**这些值；需要同类语义必须走规范扩展/RFC，不得把私有
> 编码当公共契约。本次只补文档登记，不改 `cc/hir.h`/`cc/hir.c`/`cc/cc.c`（避免影响堆与自举）。

| 位置 | 私有值 | 含义 / 现状 | 引入 |
|---|---|---|---|
| `H_S_COPY` | `u.slot=1` | 声明聚合体拷贝标记（legacy `N_DECL` 顺序：源地址→目标槽、无结果临时；`0` 为赋值拷贝） | S19（`4e0910f`） |
| `H_BIN` | `sub=-1` | 值语境三目（`a=cond,b=then,c=els`） | F3-a-21（S19 前既有） |
| `H_BIN` | `sub=-2` | `rwcopy` 包装（`&*p` / 解引用地址规范化，只带 `a`） | F3-a-31（S19 前既有） |
| `H_BIN` | `sub=-9` | 复合字面量私有值包装（`a=H_FRAME` 临时槽地址，`b=H_S_SEQ` 零填+初始化链，`ty`=表达式类型） | S22 |
| `H_S_STORE` | `sub=6` | 直接 char 数组串声明（同 sub=4 拷贝但起始 TDN 当前水位、拷后 `CG.TDN=0`；镜像 legacy `N_DECL` 直接串分支） | S22 |
