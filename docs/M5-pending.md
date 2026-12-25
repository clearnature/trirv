# M5 未完成清单（M5-pending）

> **口径（BASE-A3，2026-12-22）**：本页的覆盖/通过/完成数为**语料内已测**（所列套件与提交），不代表全语言正确；
> 口径与证据表见 [`arch/silent-miscompile-catalog.md`](arch/silent-miscompile-catalog.md) §6。

> **2026-12-22 用户裁决**：W5-1 在 377K token 实测 **50.86% 撞 50% 硬红线**；**W5.1 范围收缩为「token 段内存治理」**。
> **分期裁决（2026-12-22）**：**W5.1a（token 段治理）完成**——2 段=368,640 tryte ≤5M、全量 281/281 PASS；
> **W5.1b-3（postasm 相位内存治理：`CG.RECF_SLABS` / `assemble_all` prog / 标签表）完成**——T1/T2/T3
> 将 377K 总峰值从 46.29% 降至 **19,404,756 = 38.60% ≤40%**（余量 1.40 点 / 701,688 tryte）。**2026-12-24 进度**：W4.1d 已收口（heap 27.976% ≤28.00% 入口达成）；W5.2 首片 `701cb39`/`05c0d91` 已落地并推送（heap 27.950%，全量 302/302 1524.2s）；W5.2 余片进行中、W5.3 仍阻塞于 W5.2；旧 ≤48%/≤48.5% 口径已撤销，统一每片 `diffid` 0 + 堆实测、撞 **33% 硬停**（见 [`arch/w52-execution-plan.md`](arch/w52-execution-plan.md)）。
> **2026-12-25 更新**：W5.3 收口与 T1.4（单轨 HIR + cfront 退役）已推送（`f297d4c`/`f68c537`，全量 308/0 593.9s）；`trirv-cxx` argv[0] 薄别名已落 `81d7c11`；T5 冷缓存并发全量 308/0 1017.2s（见 [`arch/w53-t5-cold-cache-result.md`](arch/w53-t5-cold-cache-result.md)）。本页其余未销项仍按 M5 清单推进；SPLIT-CC / M4-1b `cc_host` / Tier 0–2 未做，不提前宣称完成。
> 见 [`arch/w5.1-token-segment-recon.md`](arch/w5.1-token-segment-recon.md)、[`arch/w51b-postasm-result.md`](arch/w51b-postasm-result.md)、
> [`arch/w51b-postasm-other-breakdown.md`](arch/w51b-postasm-other-breakdown.md)、[`arch/w5.1b-postasm-inventory.md`](arch/w5.1b-postasm-inventory.md)、
> [`arch/w5-merge-wall-measurement.md`](arch/w5-merge-wall-measurement.md)。**G2 tokenizer 已按 2026-12-23 用户指示移除**
> （目录与 zip 已删除，不再做 license 确认、不再作为待办；记录见 [`arch/g2-tokenizer-license.md`](arch/g2-tokenizer-license.md)）。
> W3.4 路径 B：**17 份异常 TU 暂时豁免到 M5**；
> **M5 阶段实现 RFC-M4-01**（受理状态保持，X2 验收不含异常）；W3.1 虚根选方案 A（`docs/arch/t2b3-vroot-layout.md`）。

规则（用户 2026-12-10 裁决）：M5 的图与不变量**增量建**，每建一块就在这里销一项；**清单清零才算 M5 的图建完**。
一项算销掉的条件 = 三对应齐了：图里有位置、[`INVARIANTS.md`](INVARIANTS.md) 有条目（含违反检测方式）、
[`tests/matrix/`](../tests/matrix/README.md) 有对应形状。缺一不算。
**命名空间（2026-12-20 用户裁决，[`ADR-59`](ADR-59-MILESTONE-AND-WORKSTREAMS.md)）**：本页标题里的 M5 就是蓝图 §4.2 的里程碑
「前端合流去 cfront」，语义不变。下文「极简证明内核（M5 探索项）」一节属于**工作线** KC 线（功能维度）在 M5 期间的探索段，
不是 M5 的又一层定义；工作线的定义、阶段与交叉表见 [`arch/workstreams.md`](arch/workstreams.md)。

骨架在 [`docs/arch/m5-skeleton.md`](arch/m5-skeleton.md)，硬门禁在 [`docs/hard-gates.md`](hard-gates.md) §M5。

## 图

| 状态 | 项 | 完成条件 |
|---|---|---|
| [ ] | 图 1 模板实例化流水线 | 定义 → 实参推导 → 实例化 → 进 HIR 的顺序画全；每一步的合法性检查点标出 |
| [ ] | 图 2 重载决议流程 | 候选集、转换序列排序、歧义报错点；每个环节带代码位置 |
| [ ] | 图 3 RAII 析构链 | 成员 / 基类 / 数组三条逆序链；与析构包装器、`__init_stage` 的关系画进去 |
| [ ] | 图 4 异常传播路径 | throw → 栈展开 → 析构调用 → catch 匹配 → terminate |
| [ ] | 图 5 命名修饰规则 | 每种符号的编码规则；跨单元对应关系 |
| [ ] | 图 6 概念约束 | 约束检查在实例化之前的位置 |
| [ ] | 共享 Typed-HIR 直射的目标形态图 | `tricpp` 直接发射 Typed-HIR、删掉 C 文本这一跳之后，流水线总图要重画（现在画是提前） |

## M5 预留的类型 API

`type.c` 里有 24 个给 C++ 前端预留的函数（class / vslot / super / ref / memptr / type_error；名单见
[`INVARIANTS.md`](INVARIANTS.md) §六），现在不得被生产路径调用（锁 L11）。M5 落对应特性时逐组评估。

| 状态 | 组 | 完成条件 |
|---|---|---|
| [ ] | class（含非平凡析构） | 评估 8 个函数够不够用；接进生产路径的那一笔把它们从锁的 `M5_RESERVE` 名单移出，覆盖率并入生产列 |
| [ ] | vslot | 同上（4 个） |
| [ ] | super | 同上（5 个） |
| [ ] | ref | 同上（3 个） |
| [ ] | memptr | 同上（3 个） |
| [ ] | type_error | 同上（1 个）；评估与 `type_is_error` 的关系 |

## 不变量

| 状态 | 编号 | 陈述（规划） | 检测 |
|---|---|---|---|
| [ ] | N-M5-1 | 模板实例化后 HIR 合法 | 待补（依赖 M3-3c 的校验器） |
| [ ] | N-M5-2 | 重载决议唯一性 | 待补 |
| [ ] | N-M5-3 | 析构顺序确定性 | 待补 |
| [ ] | N-M5-4 | 异常安全 | 待补 |
| [ ] | N-M5-5 | ODR | 待补 |
| [ ] | N-M5-6 | 命名修饰全局唯一 | 待补 |
| [ ] | N-M5-7 | 概念约束在实例化前检查 | 待补 |
| [ ] | N-M5-8 | 模板实例化内存上限 | 待补 |

## 服务化前置：`type_ctx_free` 接入

**为什么挂在 M5**：daemon / LSP / 多轮驻留是 M5 起的场景。单次 CLI 进程退出即回收，不阻塞 M3 / M4。

| 状态 | 项 | 完成条件 |
|---|---|---|
| [ ] | `type_ctx_free` 接入 | `main` 收尾 + 「每轮编译结束」两处调用；登记见 [`OWNERSHIP.md`](OWNERSHIP.md) §8。当前全仓 **0 处调用点**（只有定义 `type.c:117`） |
| [ ] | 多轮不增长机检 | 连续 N 轮（N ≥ 20）编译同一输入，堆峰值不随轮数单调上升；阈值随 `--san` 一并测 |

## guest sanitizer 可行性评估（销项标准）

**「评估」= 出一份报告回答下列五项，结论可以是「不做，因为 X」，但必须有数据。没有报告的「评估」不算销项。**
（决策依据 [`ADR-53`](ADR-53-MEMORY-SAFETY-STANCE.md)：M3 / M4 不内化；本节只管「M5 前要不要」。）

| # | 必须回答 | 合格答案的样子 |
|---|---|---|
| 1 | 影子内存方案 | guest 地址空间 2^26 tryte（不是字节）；影子多大、放哪、怎么映射、和 9-tryte 对象对齐怎么配；给出一张地址映射表 |
| 2 | 红区对齐 | 9 tryte 对齐下的红区边界与越界判定规则；与二进制 ASan 按字节红区的差异点逐条列 |
| 3 | 插桩粒度 | 按 tryte 插桩的检查逻辑；插在 HIR 层还是编码后；每条访存的开销估算 |
| 4 | 运行时库 | guest 没有 `libasan`：报告、栈回溯、红区管理分别怎么实现；栈帧格式差异导致的回溯改动 |
| 5 | 性能开销 | **实测数据**（不是估算）：一个代表语料在开 / 关插桩下的运行时间比；若 > 3× 要写「为何仍可接受」或「不做」 |

**销项判定**：五项全有答案 → 可销；任一空着 → 不可销。结论为「不做」时，报告必须同时给出**替代覆盖清单**
（形态矩阵 / 定向探针 / 宿主 ASan 各自覆盖什么、不覆盖什么），否则视为「不做的理由不成立」。


## 硬门禁

| 状态 | 编号 | 名称 |
|---|---|---|
| [ ] | G-M5-1 | 模板实例化后 HIR 合法性 |
| [ ] | G-M5-2 | 模板实例化内存上限 |
| [ ] | G-M5-3 | 异常安全校验 |
| [ ] | G-M5-4 | ODR / 命名修饰唯一 |

## 形态矩阵

| 状态 | 模块 | 完成条件 |
|---|---|---|
| [ ] | 模板 | `tests/matrix/` 下建模块矩阵（≥ 3 正例 + 3 边界例） |
| [ ] | 重载决议 | 同上 |
| [ ] | RAII / 异常 | 同上（现有 C++ 侧的 Golden 与析构体语料接入模块矩阵索引） |
| [ ] | 命名修饰 | 同上 |

## 内存安全与 sanitizer（M5-pending；[`arch/memory-safety-model.md`](arch/memory-safety-model.md)）

M3 / M4 不内化 guest sanitizer。M5 是第一个「大概率需要」的里程碑：模板实例化、RAII、异常会产生大量
动态分配与生命周期问题，人工检查项跟不上。**评估可以不落地，但不许直接开工**（决策见 [`ADR-53`](ADR-53-MEMORY-SAFETY-STANCE.md)）。

| 状态 | 项 | 完成条件 |
|---|---|---|
| [ ] | guest sanitizer 可行性评估 | 按上文「销项标准」的**五项**逐个给结论（影子内存映射 2^26 tryte、9-tryte 红区对齐、tryte 级插桩、guest 运行时库**含栈回溯**、性能开销实测）。结论落一份 ADR，含「做 / 不做 / 只做前两步」 |
| [ ] | 第一步：guest 端边界检查 | 扩 HIR 校验器层 1（定长表访问前检查；数组检查可选，开销另测），不新建运行时；有超限例机检 |
| [ ] | 第二步：轻量 UAF | 分配器元数据加「已释放」标记，free 后访问报错；无影子内存；开销实测入账本 |
| [ ] | 第三步：完整 ASan 独立立项 | 影子内存 + 红区 + 栈回溯 + guest 运行时库；独立里程碑，不在 M5 验收内 |
| [ ] | 借用冲突检测（H-8）随 M5 复核 | M5 的模板 / 异常会让「同帧同偏移」判据产生新形态；评估误报率，必要时扩口径或降级为只统计 |
| [ ] | 所有权登记表（`OWNERSHIP.md`）随 M5 扩展 | 模板实例化缓存、异常表、析构链新增的跨函数对象逐项登记（G-MEM-1 第 1 条） |

**不销项说明**：本节前三项即使「评估结论 = 不做」，也算销项——条件是结论有数据、有 ADR、写清触发复查的条件
（例如「服务化 / daemon 模式立项时必须重开」）。

## 极简证明内核（M5 探索项；2026-12-20 用户裁决，不阻塞主线）

独立模块、C 实现、M5 阶段探索。主线（T2 虚表/RTTI → X2 → W4 → M4 收官）优先；阶段 0（规格）排在 M4 之后。

**2026-12-20 审计更正（两次，用户裁决）**：第一版把 kernel 定位成「编译期依赖类型断言增强」、`_Proof` 全部编译期消失——
等于把 proof term 降级成 `static_assert`，丢了 Sovereign 路线的实质（存在性必须给出可执行算法）。下文按裁决改写：
定位加「可计算见证提取」；`_Proof` 分断言型 / 见证型两类；加 `witness_extractor`（kernel 的出口之一）；提取器保留原结构
（Sigma → pair、`Bool.rec` → if）；TCB 差异明写「不做元验证」。

### 定位：编译期依赖类型断言 + 可计算见证提取（不是 proof assistant）

| 用途候选 | 裁决 |
|---|---|
| 编译期依赖类型断言（`_Static_assert` 增强） | 做 |
| 编译器不变量证明（数组边界、类型对齐、虚表槽序） | 做（需依赖类型） |
| **可计算见证**（带计算内容的存在性证明：检查通过后提取成可执行函数，`#eval witness 5 → (0, 18)`） | 做——**路线的灵魂**，不是附属 |
| 通用 theorem proving | 不做（Agda / Lean 的活） |
| 替代 HIR 校验器 | 不做（HIR 校验器做运行时语义检查，kernel 做编译期类型级证明，不重复） |
| 验证编译器自身正确性（CompCert 式） | 不做（外挂证明，不是内嵌 kernel） |

### C 实现的 TCB 现实（如实记）

C kernel 的 TCB = C 工具链 + kernel 代码本身，比 Rust kernel（Sovereign 蓝图）**更宽**——C 没有内存安全。
**不做元验证**（没有 Charon + Aeneas → Lean 4 那一层）：kernel 自身的 soundness 不证明，只靠测试 + Frama-C 抽样。
这一条要在设计文档与 README 里明写，不能只写「足够可信」。

| TCB 差异 | 后果 / 补偿 |
|---|---|
| 没有 Rust 借用检查器的保证 | 内存安全靠 ASan/UBSan + 纪律（Style-as-Lock：禁 `goto` / 禁位运算 / 单函数行数帽 / `free` 后置空） |
| 没有元验证 | kernel 自身 soundness 不证明——测试 + Frama-C ACSL 抽样；抽样优先 `pk_whnf` / `pk_is_def_eq` / `pk_check_decl`，I/O 不抽 |
| 溢出 / 定长表超限 | 一律硬中止，不静默（TriRV 既有纪律） |
| `witness_extractor` 提取的代码不依赖 kernel | kernel 只是检查器；提取出的可执行代码显式存在，可以直接跑、对拍、独立验证——**TCB 宽不影响可执行结果** |

其余补偿：极小化（≤3K 行 C，人能 audit）；arena + 错误码（不用裸 malloc、不用异常）。口径是「足够可信」，不是「绝对可信」。

### 设计要点（mini-CIC，不是 full CIC）

- **保留**：Pi、Sigma、归纳类型（`Nat` / `Vec` / `Fin` / `Bool`）、直谓非累积宇宙、`let`、三进制字面量 `{0,1,2}`。
  **禁止**：REWRITE 语义、Classical 公理、`--cubical`（`I` / `PathP`）、`unsafe` / `partial`、`postulate`、
  tactic 语言（只收显式 proof term）。字面量唯一合法编码是 `{0,1,2}`，平衡三进制 `{-1,0,1}` 不收
  （这是 kernel 项层面的字面量编码；与 VM 的平衡三进制机器整数是两个编码要求，不混谈、不做技术对齐）。
- **表示**：locally nameless（de Bruijn 绑定变量 + 局部自由变量）；节点种类 BVAR / FVAR / CONST / APP /
  LAM / PI / LET / LIT / SORT / PROJ；独立 arena，每个 `checkDecl` 一个 arena、检查完整池释放（镜像流式释放）；
  单线程，不需要 `Arc`。
- **四个核心函数**：`pk_whnf` / `pk_infer` / `pk_is_def_eq` / `pk_check_decl`。`checkDecl` 之外没有检查入口。
- **归约**：β、δ（opaque 默认不展开）、ι、let，外加**三进制原语**（`3^k` 模除、tryte 分块、进位链——从 ISA
  语义直接提取的原生归约，不是 REWRITE）。原语表**嵌入内核**（`static const`）并与 kernel 版本绑定，不引用外部表；
  原语归约的结果须能被 kernel 独立复验（镜像浮点 oracle 的「表驱动 + 独立复验」策略）。
- **`pk_check_decl` 的拒收条件**：类型对齐失败（`is_def_eq(infer(val), decl_type)`）、归纳类型负位置出现
  （严格正性）、依赖成环、任何公理、`unsafe` / `partial`、递归非结构递减且无显式 fuel。两处要点：**无公理检查是显式的**
  ——既拒 `postulate` / `axiom` 声明，也拒 proof term 内部对假声明的引用；**fuel 是编译期常量**，不是运行时参数。
- **见证型声明的 term 必须可执行**（比断言型的无公理检查更严）：构造性——inductive + 递归 + λ，不出现
  `Classical.choice` 一类的经典选择（提取出的「选出的值」没有算法内容）；结构递归；不依赖 Classical 公理。tactic 不可执行，
  所以只收显式 term——`by (norm_num; ring)` 这类写法须在 sema 阶段展开成显式等式链，kernel 只吃显式 term。

### `_Proof` 与 `_Witness`：断言型消失，见证型进 codegen（集成点）

源码里用编译期注解标记：块形态 `_Proof <名> : <类型> := <proof term>;` / `_Witness <名> : <类型> := <value term>;`，
简形态 `_Static_Proof <谓词>(…) ;`。区别不在关键字本身，在**声明的形状**：

| 声明形状 | 语义 | 是否进入 codegen |
|---|---|---|
| `_Proof foo : <Prop> := <proof term>`（纯命题的证明，无值定义） | 断言 | 否——检查通过后丢弃，等同 `static_assert` |
| `_Witness foo : <Type> := <value term>`（有计算内容的存在性证明：Sigma、返回一个值） | 可计算见证 | 是——proof term 里的函数定义降级到 HIR，走原有 codegen |

- 区分方式：按关键字显式区分，或按类型驱动（`_Proof` 检查 type : Prop，`_Witness` 检查 type : Type 且带计算内容）
  两者都行——前者对用户更显式，后者贴 Coq 的 Prop / Type 之分。阶段 0 选定一种。
- `_Witness` **默认**进入 codegen（就是普通可执行函数），不需要额外选项。`--emit-witness` 是「额外输出独立产物」
  （`trirv_cc --emit-witness witness.c → witness_exec.trt`），供 `#eval` 式的命令行调用。
- 一遍检查 + 分流，不是两遍：`witness_extractor` 不是独立的一层，是 `proof_kernel` 的出口之一——

```
lex → parse → sem → proof_kernel（pk_check_decl）
                       ├── _Proof 型 → 检查通过 → 丢弃
                       └── _Witness 型 → 检查通过 → witness_extractor（提取 proof term 里的函数定义）→ 降级 HIR
                                                                         ↓
                                                         HIR 检查 → codegen → emit
```

- 不是「新增 codegen 路径」：提取出的定义与普通 C 函数一样走 HIR → codegen。提取器在 TCB 之外（untrusted），
  靠结构对账 + 数值对账 + L4 差分兜底。
- 简形态 `_Static_Proof` 与阶段 1 说的「`_Static_Assert` 增强」如何在语法上归一，由阶段 0 规格定。
- 挂点注记：决策文档写的挂点是「sem 与 HIR 检查之间」。现行主干里 HIR 校验器只在 X1 的 `--hir` 装载路径上跑，
  默认编译流没有独立的 HIR 检查 pass——实际挂点以阶段 0 规格为准，不照抄。

### 提取语义：保留原结构（Sigma → pair，`Bool.rec` → if）

审计文稿里的提取器示例把返回 Sigma 的 `witness(n)` 拆成 `witness_t` / `witness_s` 两个函数（各自判断 `n % 2`，条件
重复求值），把 `Bool.rec` 的 if 拆成两个独立分支——裁定为 **extraction 语义的根本错误**，不是实现 bug，不采纳。
`_Witness` 的语义是「返回 pair 的函数」，不是「两个各自返回 TInt 的函数」；Sigma 有三个分量、Sigma 里带证明、
`Bool.rec` 嵌套时，「拆法」本身就是歧义——那是打散重造，不是提取。

正确形态 = 一个函数、一个 if、返回 pair（**类型驱动**：`_Witness` 的类型决定返回值形态）：

```c
/* witness : TNat → (TInt, TInt) */
struct witness_pair { TInt t; TInt s; };
struct witness_pair witness(TNat n) {
    struct witness_pair r;
    if (rem(n, 2) == 0) { r.t = mul(2, pow3(div(n, 2))); r.s = 0; }
    else { r.t = 0; r.s = mul(2, pow3(div(n - 1, 2))); }
    return r;
}
```

- 提取器整项提取为 HIR，不拆：`Bool.rec` 的消去 → if-then-else（条件只求值一次）；`pair(t, s)` → pair 构造；
  λ → HIR 的函数；proof term 里直接出现的分量投影 `proj(p, i)` → 投影。
- 返回形态由类型定：`Sigma (t s : TInt)` → pair；`Sigma (a b c : …)` → 三元组；嵌套 Sigma → 嵌套 pair；
  非 Sigma（单值）→ 普通返回。
- 对账两层，缺一不可。**结构对账**：提取出的 HIR 形态对 proof term 的结构（Sigma → pair、`Bool.rec` → if），产出
  「两个函数」而不是「一个函数 + pair」即失败。**数值对账**：`#eval witness n` 返回的 pair 与期望一致，数值必须从
  **同一个函数**取（把 `witness_t(n)` / `witness_s(n)` 拼成 `(t, s)` 再对期望是事后拼凑）。数值对账必要不充分，
  结构对账才是 extraction 正确性的证据。落点：`cpp_ir_dual.py` / `hir_dual.py` 各加一类对账。

### 落地路线

| 阶段 | 内容 | 时机 | 每阶段验证 |
|---|---|---|---|
| 0 规格设计 | Expr / 归约 / 检查规则文档 ≤200 行 | M4 后（W4 完成后） | 文档评审 |
| 1 极小可行 kernel | ≤1K 行 C，只做 `_Static_assert` 增强（依赖类型有限子集） | M5 前段 | `Nat` + `Vec` + `Fin` 最小类型系统通过 |
| 2 三进制原语 | `3^k` 模除 / tryte 分块的归约原语 | M5 中段 | 负控制集（假 `refl`、篡改常量、循环依赖）全部拒收 |
| 3 编译期 pass | `_Proof` / `_Witness` 注解 + sema 降级 + kernel 调用（一遍检查 + 分流） | M5 后段 | K-01~K-07（对齐 Sovereign 蓝图的 K 维度清单）按需调整 |
| 4 可计算见证 | `witness_extractor`：`_Witness` 整项提取为 HIR（不拆 Sigma、不拆 if）+ 结构对账 / 数值对账 | M5 后段，排在阶段 3 之后（时机待排） | `#eval witness n` 返回的 pair 逐值一致（n = 0 → (2, 0)，n = 5 → (0, 18)）；结构对账：一个函数 + 一个 if + pair 返回 |

大小目标：≤3,000 行 C（决策文档给的参考值「Lean4Lean kernel 约 3K 行」未在本仓核实，只作量级参照）。

### 明确不做

full CIC、通用 theorem proving、替代 HIR 校验器、CompCert 路线、Rust kernel、形式化验证 C kernel 全部、通用 tactic 语言。

提取语义上**明确不做**：不接受「Sigma 拆成两个函数」当 extraction 语义（打散重造）；不接受「if 拆成两分支」（丢 if 结构、
条件重复求值）；不只做数值对账不做结构对账（掩盖提取结构的错误）；不把「拆法」做成用户可选（extraction 语义是固定的，
不可配置）；不把 `witness_t` + `witness_s` 当 Sovereign 语义（违背 `#eval witness 5 → (0, 18)`）。

### 与 Sovereign 蓝图的对照（实现路线不同，实质相同）

Sovereign = Rust，独立内核 + Agda 导出重放，元验证走 Charon + Aeneas → Lean 4；TriRV = C，内嵌内核 + 编译期检查，
**不做元验证**（ASan + Frama-C 抽样，范围见上）。**相同点是实质**：可计算见证——存在性证明 = 可执行算法，
`#eval witness 5 → (0, 18)`，提取保留结构；β/δ/ι/let + 三进制原语；字面量 `{0,1,2}` 唯一合法。

### 落笔时核对的仓内事实（2026-12-20）

- 决策文档示意代码里的 `HirTrit trits[9]`：**仓库现无 `HirTrit` 类型**（`cc/` 0 命中），是示意名；复用 9-tryte 字的载体由阶段 0 定。
- `cc/arena.[ch]` 存在，可作 arena 基础设施的参照；kernel 用独立 arena。
- 决策文档写的 `float/trirv_float.py`：仓内无此名（浮点 oracle 在 `float/float.py` 一族），策略表述按「表驱动 + 独立复验」理解。
- Style-as-Lock 的机检现状是 `tests/safety_rails.py`（ADR-57：禁 setjmp/longjmp、goto 棘轮、free 后同语句、构建告警棘轮）；「禁位运算」「行数帽」两条是否已有机检，阶段 0 逐条对表。
- （审计更正时追加）两次审计里的「示例」——`pk_check_decl` / `hir_emit_fn` / `witness_t` / `witness_s`、「SLL 单指令 ×3」
  的汇编、`#eval` 数值——**均未入库**（`git grep` 0 命中）：内核没有代码，示例的汇编与运行数值无法在仓内复现。
  见证公式可手算核对：n 偶 `(2·3^(n/2), 0)`、n 奇 `(0, 2·3^((n−1)/2))`，`t² + 3s² = 4·3ⁿ` 成立，n = 5 → `(0, 18)`。
- （审计更正时追加）`H_PAIR` / `H_PAIR3` / `H_PROJ` / `H_IF` 是审计文稿里的示意名：仓内 Typed-HIR（`cc/hir.h`）有语句
  `H_S_IF`，没有 pair / 投影节点；pair 返回对应聚合体 ABI 的结构体返回路径。对应关系由阶段 0 定（缺节点走 RFC-M4-03）。

## 后续里程碑预留（不属 M5 清单；防遗忘）

| 状态 | 项 | 说明 |
|---|---|---|
| [ ] | **Layer 1 语言接入契约层——M6 建** | 2026-12-23 用户决策，文档见蓝图 §十、[`arch/language-onboarding-contract.md`](arch/language-onboarding-contract.md)、[`arch/hir-dialect.md`](arch/hir-dialect.md)。M5 保持 C/C++ 定位，不建 SDK / `dialect` 字段 / 合规测试 / BASIC 参考前端；**M6 入口条件 = W5.3 完成并获用户放行**；M6 建契约层 + SDK + 方言校验 + 合规测试 + 参考前端接口设计，M7 建 BASIC 参考前端 |

## 批次排期

未排。M5 依赖 M3、M4（M3.5 排在 M5 之前）。排期时在本节列出批次、每批销哪几项。
