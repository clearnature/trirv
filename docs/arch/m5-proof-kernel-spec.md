# 极简证明内核（KC 线）阶段 0 规格草案

状态：**探索规格（M5 前置，不阻塞主线）**；仓内无内核代码。对应工作线：KC-1（M5 探索）/ KC-2（M6 最小可行）。
来源与裁决：[`../M5-pending.md`](../M5-pending.md)「极简证明内核」节、[`workstreams.md`](workstreams.md) §四、ADR-59 命名隔离。

## 0. 非阻塞与边界声明

- 本文件只定义规格，**不新增 cc.c / hir.h / type.h 的 Rust/KC 类型或节点**，不改任何里程碑语义（M4 = C23 完整 +
  C++ 前端统一；M5 = 前端合流去 cfront；M6 = 语言特性完备化）。
- 主线（T2 虚表/RTTI → X2 → W4 → M4 收官）优先；阶段 0 排在 M4 之后，阶段 1–4 按 M5 排期。
- TCB 如实声明：**C 工具链 + kernel C 实现**；不做元验证（没有 Charon + Aeneas → Lean 4 一层）；内存安全靠
  ASan/UBSan + Style-as-Lock（禁 setjmp/longjmp、禁 goto、free 后置空、定长表超限硬报错）；kernel soundness
  用测试 + Frama-C ACSL 抽样，**不声称“绝对可信”**。`witness_extractor` 在 TCB 之外（untrusted），靠结构/数值对账兜底。

## 1. 定位

| 做 | 不做 |
|---|---|
| 编译期依赖类型断言（`_Static_assert` 增强） | 通用 theorem proving / 替代 HIR 校验器 |
| 编译器不变量证明（数组边界、对齐、虚表槽序） | CompCert 式验证编译器自身 |
| **可计算见证**：存在性检查通过后提取为可执行函数（`#eval witness 5 → (0, 18)`） | 把 proof term 全部降级成 static_assert |

`_Proof` 断言型检查通过后丢弃；`_Witness` 见证型进 codegen（普通函数路径），不拆函数、不拆 if、不改变 Sigma 结构。

## 2. 表示与类型系统（mini-CIC）

- **项表示**：locally nameless（de Bruijn 绑定变量 + 局部自由变量），节点种类：
  `BVAR / FVAR / CONST / APP / LAM / PI / LET / LIT / SORT / PROJ`；不引入 pair/proj 以外的隐式语法；
  每个 `checkDecl` 独立 arena，检查完释放（镜像流式释放）。
- **类型构造**：Pi、Sigma、归纳类型（`Nat`、`Vec`、`Fin`、`Bool`）、直谓非累积宇宙、`let`。
- **字面量**：唯一合法编码 `{0,1,2}`（作为 kernel 项字面量，不等同于 VM 平衡三进制整数编码；不做技术对齐）。
- **归约**：β、δ（opaque 默认不展开）、ι、let；三进制原语（`3^k` 模除、tryte 分块、进位链）嵌入
  `static const` 表并与 kernel 版本绑定，结果须独立复验。
- **禁**：REWRITE、Classical 公理、`--cubical`（`I`/`PathP`）、`unsafe`、`partial`、`postulate`、tactic 语言；
  只收显式 proof term（sema 可把有限 tactic 展开为显式项，kernel 不解析 tactic）。
- **四个核心入口**：`pk_whnf` / `pk_infer` / `pk_is_def_eq` / `pk_check_decl`；`checkDecl` 之外无检查入口。
- **拒收条件**：`is_def_eq(infer(val), decl_type)` 失败；归纳类型负位置；依赖成环；公理/`unsafe`/`partial`；
  结构递归不递减且无显式 fuel（fuel 为编译期常量）；见证型声明不可执行（依赖 Classical.choice 或非构造性）。

## 3. 集成点与提取语义

```
lex → parse → sem → proof_kernel（pk_check_decl）
                      ├── _Proof 型    → 检查通过 → 丢弃
                      └── _Witness 型  → 检查通过 → witness_extractor → 降级 HIR → 既有 HIR 检查/codegen/emit
```

- 一遍检查 + 分流；`witness_extractor` 是 `proof_kernel` 出口，不是第二套检查器。
- 源码形态（阶段 0 定稿前为候选）：`_Proof foo : P := term;`、`_Witness foo : T := term;`、
  `_Static_Proof P;`；`--emit-witness` 仅额外输出独立产物，默认 `_Witness` 已进普通 codegen。
- **提取语义**：Sigma → 一个函数返回 pair；`Bool.rec` → 条件只求值一次；嵌套 Sigma → 嵌套 pair；
  λ → HIR 函数；投影 → HIR 投影/成员。**永不**拆成 `witness_t`/`witness_s` 或拆开 if 两分支。
- 对账两层：**结构对账**（HIR 形态对 proof term 结构，如 Sigma→pair、Bool.rec→if；一个函数 + 一个 if）与
  **数值对账**（`#eval witness n` 逐值一致，n=0 → (2,0)，n=5 → (0,18)；从同一函数取 pair）。
  `cpp_ir_dual.py` / `hir_dual.py` 各加一类对账；结构对账优先，数值对账必要不充分。

## 4. 落地阶段（每阶段验证）

| 阶段 | 内容 | 验证 |
|---|---|---|
| 0 规格 | 本文件 + 规则表（≤200 行） | 文档评审 |
| 1 极小 kernel | ≤1K 行 C；`_Static_assert` 依赖类型有限子集 | Nat/Vec/Fin 最小类型系统通过 |
| 2 原语 | `3^k` 模除 / tryte 分块归约 | 负控制集（假 refl、篡改常量、循环依赖）全拒 |
| 3 编译期 pass | `_Proof`/`_Witness` 注解 + sema 降级 + kernel | K-01~K-07（按需调整） |
| 4 可计算见证 | `witness_extractor` 整项提取 + 双层对账 | 结构对账 + `#eval witness n` 数值对账；n=5 → (0,18) |

总大小目标：≤3,000 行 C（参照 Lean4Lean kernel 量级，仅作量级参照，未在仓内核实）。

## 5. 落笔时核对的仓内事实（避免把示意名当库存）

- 仓内**无** `HirTrit`、`H_PAIR`、`H_PAIR3`、`H_PROJ`、`H_IF`（`cc/hir.h` 只有 `H_S_IF`、聚合体返回路径）；
  缺节点走 RFC-M4-03。`cc/arena.[ch]` 存在，可作 arena 参照。
- 仓内无 `float/trirv_float.py`；浮点 oracle 是 `float/float.py` 一族（“表驱动 + 独立复验”策略对应）。
- Style-as-Lock 现有 `tests/safety_rails.py`（ADR-57）；禁位运算/行数帽是否粒度化由阶段 0 逐条对表。
- 示例 `pk_check_decl` / `hir_emit_fn` / `witness_t` / `witness_s` 均未入库；数值 `(0,18)` 可手算：
  `t² + 3s² = 4·3ⁿ`，n 偶 `(2·3^(n/2),0)`，n 奇 `(0,2·3^((n−1)/2))`。

## 6. 明确不做（永久/阶段边界）

full CIC、通用 theorem proving、替代 HIR 校验器、CompCert 路线、Rust kernel、形式化验证 C kernel 全部、
通用 tactic 语言；提取上不做 Sigma 拆函数、不拆 if、不做可配置拆法、不以 `witness_t`+`witness_s` 冒充见证语义。
