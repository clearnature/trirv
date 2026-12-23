# 语言接入契约层与前端 SDK（Layer 1）——多语言移植设计

状态：**设计基线（2026-12-23 用户裁决；M6/M7 规划，当前只文档，不建代码、不改 HIR/ABI）** ｜
对应蓝图：[`ARCH-ROUTE-B-BLUEPRINT.md`](../ARCH-ROUTE-B-BLUEPRINT.md) §十、§4.2 多语言接入路线 ｜
相关：[`hir-dialect.md`](hir-dialect.md)、[`typed-hir.md`](typed-hir.md)、[`workstreams.md`](workstreams.md)

## 一、决策：降本 ≠ 建「全语言超级 IR」

LLVM / MLIR 十五年的教训是：单一 IR 无法覆盖所有语言抽象层——强行让一个大 IR 表达全部语言语义，
会让 IR 越来越重、语义清晰度下降，最终每种语言仍要写自己的前端。本项目的选择相反：

> **不建超级 IR，不建 LIR 层，不改 HIR 41 个节点语义。**  
> 把「每种语言必须自己写的」与「所有语言可以共享的」分开：共享部分做成**语言接入契约层（Layer 1）**
> 与**前端 SDK**，让新语言只写自己的前端特有部分。

| 语言前端的组成 | 是否必须该语言自己写 | 落点 |
|---|---|---|
| lexer / parser | 是（语法不同） | Layer 0，每语言一份 |
| 类型系统（Type ADT 扩展） | 是（类型语义不同） | Layer 0；只允许复用现有 `TypeKind` 或末尾新增，走 RFC |
| 语义分析（sema） | 是（如 Rust 借用检查、Java 泛型擦除等） | Layer 0，语言特有检查在 IR 之前 |
| IR 构造 | 否（可复用 SDK） | Layer 1，前端 SDK 的 HIR 构造 API |
| IR 校验器 | 否（可复用 SDK + 方言钩子） | Layer 1；基础 T1–T12 校验 + 方言校验 |
| 代码生成 | 否（已共享） | Layer 2 HIR → Layer 3 RecBlock / 后端 |
| 运行时接口 | 否（可复用 SDK；可选实现） | Layer 1 的 Hook 接口（`alloc`/`free`/`throw`/`spawn`） |
| ABI | 否（共享 STD-TRV-ABI-01） | 现有 ABI 契约 |
| 合规测试套件 | 否（可复用） | Layer 1 验收套件（M6 建） |

## 二、四层接入架构（语言接入视角）

> 本图的 Layer 0–4 是**语言接入视角**，不替换蓝图 §2.1 / §2.4 的现有 C/C++ 五层实现分层；
> 图中标「M6 建」「M7 建」的环节**当前不存在**，M5 期间不写代码、不改 HIR 节点/ABI。

```text
Layer 0 · 语言前端（每语言一份，必须自己写）
  ├── lexer / parser
  ├── 类型系统（Type ADT 扩展）
  └── 语义分析（语言特有：借用检查、泛型擦除、模式穷尽检查等）
        ↓ 降级
Layer 1 · 语言接入契约层（SDK 提供；M6 建）
  ├── IR 构造 SDK（HirModule / HirFunction / HirExpr / HirStmt 构造 API）
  ├── 类型系统 SDK（Type ADT 基类 + 类型互操作）
  ├── IR 校验 SDK（复用基础校验器 + 方言校验钩子）
  ├── 运行时接口 SDK（GC / 异常 / 并发 hook，可选）
  └── 合规测试套件（语言接入验收标准）
        ↓
Layer 2 · Typed-HIR（现有 41 节点；方言标记为 M6 规划，不新增节点）
  C-dialect / C++-dialect / 未来语言 dialect（仅附加约束）
        ↓
Layer 3 · RecBlock / 后端（完全共享）
        ↓
Layer 4 · VM / 运行时（共享 + 可插拔 hook）
  trirv_vm + 可插拔运行时组件
```

## 三、五个接口契约（I1–I5）

任何新语言前端只需要实现语言特有部分；I4 是 SDK 调用，不允许绕开 SDK 手搓 IR 节点。

| 接口 | 由谁实现 | 内容 | 复杂度 |
|---|---|---|---|
| **I1 · 词法/语法** | 语言前端 | lexer/parser；契约不管具体语法，只要求产出符合该语言语义的 AST/类型标注 | 语言特有 |
| **I2 · Type ADT 扩展** | 语言前端 + 类型 SDK | 通过 `TypeCtx` 的 `intern()` 接口注册类型；**只允许复用现有 `TypeKind`，或按 RFC 在末尾新增 `TypeKind`（既有数值不变）**；不得建立第二套类型系统 | 小（受契约约束） |
| **I3 · 语义分析** | 语言前端 | 语言特有检查（借用检查、泛型擦除、所有权/生命周期、模块可见性等）；必须在降级到 HIR 之前完成 | 语言特有 |
| **I4 · HIR 构造** | 前端调用 SDK | 调用 SDK 的 `hir_*` 构造 API 产生 HIR；不得手搓 `ir_node()` 或依赖未公开内部结构；产物必须过 `hir_verify` | 小 |
| **I5 · 运行时接口** | 语言前端（可选） | 若语言有运行时，实现 Hook 接口（`alloc`/`free`/`throw`/`spawn` 等）；无运行时的静态语言可不实现 | 小（可选） |

**契约核心**：

1. 前端只做 **I1–I3**（语言特有部分）；
2. **I4 是 SDK 调用**，不是手写节点构造；
3. **I5 是可选的运行时 hook**，没有运行时的语言不强制；
4. 每个新语言接入必须通过合规测试套件（M6 建；M5/M6 当前不创建空壳测试文件）。

## 四、前端 SDK（M6 建；当前不存在）

**规划落点**：独立目录 `cc/frontend_sdk/`（M6 默认方案）；若改为并入 `cc/hir.c` 的公开 API 层，
M6 开工前须按 RFC 决定，不在本文档之外先行改 `cc/hir.h` / `cc/hir.c`。当前仓内已有基础件
`HirCtx`/`HirNode`/`hir_*` 构造器、`TypeCtx`/`Type`/`type_*` 与 `hir_verify`；SDK 是在其上加稳定封装，
下列 API 名为规划名，不是当前已存在符号。

| SDK 模块 | 规划接口（M6） | 使用者 |
|---|---|---|
| **IR 构造 SDK** | `hir_module_new()` / `hir_function_new()` / `hir_expr_const()` / `hir_stmt_if()` 等统一入口，底层复用 `cc/hir.c` 构造器；禁止手搓内部节点 | 所有语言前端 |
| **类型系统 SDK** | `type_ctx_new()` / `type_intern()` / `type_compatible()` / `type_size()` 等公开封装；类型驻留/兼容性仍只有一份语义 | 所有语言前端 |
| **IR 校验 SDK** | `hir_verify_stage()` / `hir_verify_record()` / 既有 `hir_verify()` 复用；接入方言校验钩子 | 所有语言前端 |
| **运行时 hook SDK** | `Hook` 接口：`rt_alloc` / `rt_free` / `rt_throw` / `rt_spawn` 等（可插拔，按语言启用） | 有运行时的语言 |
| **合规测试套件** | `tests/language_onboarding_compliance.py`（M6 建；规划中，当前不存在）：每个新语言接入必须通过 | 所有语言前端 |

**硬约束**：

- **API 稳定性**：SDK 公开 API 是稳定契约，变更走 RFC；不得随某个前端私用而破坏其他语言。
- **与手搓等价**：SDK 产物必须与手搓同形/等价（同语义、同字节），防止「SDK 是二等公民」；
  M6 用双轨对拍与变异自证，不复刻第二套构造语义。
- **覆盖要求**：SDK 测试覆盖 ≥ 现有 C/C++ 前端路径；先红锁后实现，不通过不得宣布 M6 该子项完成。
- **不改变现有 C/C++ 路径**：`cc/cc.c`、`cpp/c` 现有产物字节与 HIR 41 节点语义保持；新 SDK 不得成为
  C/C++ 现有路径的隐藏依赖，也不得改变 ABI。

## 五、HIR 方言标记（不增节点；M6 建校验）

采用 **方案 A：每个 HIR 节点可带 `dialect` 标记**（`DIALECT_C` / `DIALECT_CPP` / 未来语言 dialect；
默认 C），不采用独立 HIR 变体（方案 B）或通用低层 LIR（方案 C）。方言是**额外约束**，不是新操作：

- **41 节点语义不变**：方言不增加节点、不改变既有 `HirOp` / `HirStmtOp` 语义。
- **方言校验**：`docs/arch/hir-dialect.md` 定义每个方言专属的 `hir_verify_dialect_*()`；基础
  `hir_verify` T1–T12 先过，再做方言附加检查；方言不得放宽基础规则。
- **后端按方言附加约束**：只在方言校验/可选元数据层面分派；不得把方言变成第二套 codegen。
- **详细契约**：见 [`hir-dialect.md`](hir-dialect.md)。当前 `cc/hir.h` / `cc/hir.c` 不改；新增
  `dialect` 字段需 M6 RFC，并重跑 HIR 文本兼容、双轨字节恒等与堆实测。

## 六、参考前端（M7 建，当前不实现）

选择 **BASIC 子集**作为参考前端：特性覆盖足够（goto / 字符串 / 数组 / 过程）、复杂度低。
它的价值是证明契约完整、给未来前端作者当模板、用真实接入暴露契约遗漏；不选 Lua（动态类型/GC
会先引入额外 hook 面）、不选 Brainfuck（过简单，无法验证契约完整性）。M7 产出三件套：

1. 语言接入文档（从本页派生该语言接入记录）；
2. 参考实现（BASIC 前端，仅作为 Layer 0 示例）；
3. 合规测试通过记录（`tests/language_onboarding_compliance.py`，M6 已建）。

## 七、逐语言接入成本估算（规划估算，不是实测/承诺）

| 语言 | 前端必须写 | SDK 复用 | 估算工作量 |
|---|---|---|---|
| **BASIC** | lexer/parser + 简单类型系统 | 全 SDK | 2–4 周 |
| **Ada（部分）** | lexer/parser + 范围类型 + 异常语义 | 全 SDK + 异常 hook | 2–3 月 |
| **D（部分）** | lexer/parser + 模板 + RAII | 全 SDK + Drop hook | 3–6 月 |
| **Rust** | lexer/parser + 借用检查 + MIR 降级 | 全 SDK + Drop/panic hook | 6–12 月（借用检查是大头） |
| **Go** | lexer/parser + goroutine 降级 + channel | 全 SDK + 并发 hook | 6–12 月 |
| **仓颉** | lexer/parser + async 降级 + type class | 全 SDK + async hook | 6–12 月 |
| **Java** | 不接入（需独立 JVM 模型） | — | — |
| **JS / TS** | 不接入（需独立 JS 引擎） | — | — |
| **asm** | 不是语言前端（ISA 层内联汇编边界） | — | — |

对比无 SDK：每种语言都要自写 IR 构造、校验、后端对接，成本约 ×3–5；按契约用 SDK 只需写前端特有部分，
成本约 ×1。上表是接入顺序与量级规划，不构成「全语言」承诺。

## 八、明确不做与执行顺序

**不做**：超级 IR；LIR 层；「全语言」承诺；在 M5/S18–S25 建 SDK 或参考前端；为多语言修改现有 HIR 41 节点；
强制每种语言写完整编译器。Java / JS / TS 需独立 VM 模型或因语义/运行时差距不接入；asm 属于 ISA 层边界，不是语言前端。

| 阶段 | 工作 |
|---|---|
| **M5（当前）** | 保持 C/C++ 定位：S18–S25 清回退、W5.2/W5.3 源码层前端合流；TSP/KC/RF 按工作线推进；不建本页 SDK/参考前端 |
| **M6** | 建语言接入契约层（Layer 1）+ 前端 SDK + HIR `dialect` 字段与方言校验 + 合规测试套件 + 参考前端接口设计（不实现 BASIC 参考前端） |
| **M7** | 建 BASIC 参考前端，验证契约完整性；验证通过后才把「语言接入契约稳定」写成承诺 |
| **M7+** | 按需接入第二个/更多语言（候选 Ada/D 等）；不做全语言承诺 |

**当前状态**：本页为 M6/M7 的预先设计；仓内没有 `cc/frontend_sdk/`、`tests/language_onboarding_compliance.py`、
`dialect` 字段或参考前端代码；不改变 M5/M6 既有里程碑语义与当前 C/C++ 产物。
