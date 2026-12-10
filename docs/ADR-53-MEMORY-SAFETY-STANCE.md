# ADR-53：内存安全的外部能力边界——不重写 Rust、不内化 guest sanitizer、补两样

- **状态**：✅ 已确认（2026-12-10 用户定案；同日入档）
- **关联**：[`arch/memory-safety-model.md`](arch/memory-safety-model.md)（图与三对应）、
  [`OWNERSHIP.md`](OWNERSHIP.md)（登记表）、[`INVARIANTS.md`](INVARIANTS.md) §三 H-8 / §七 O-1、S-1、
  [`hard-gates.md`](hard-gates.md) G-MEM-1、[`M5-pending.md`](M5-pending.md)
- **一句话**：Rust 可以学，但要分清学什么；sanitizer 现在测的是 `trirv_cc` 自己，不是 guest 程序——两件事都别越界承诺。

## 决策一：不重写 Rust；按「C 路径」补两样

**决策**：`trirv_cc` 保持 C 实现。借鉴 Rust 思想的目标限定为**编译器自身数据结构**（第 1 层），
落地两样：① `docs/OWNERSHIP.md` 所有权登记表 + 三条锁；② HIR 层 3 的窄口径冲突访问检测（第 2 层）。
**不承诺**「达到 Rust 水平」；统一表述为「所有权登记 + 冲突检测 + ASan，三段式，不是借用检查器」。

**理由**：

1. 「编译器源码用 Rust 写」与 M3 收敛直接冲突：换语言 = 全链路重写 + 自举链路重做 + 三列差分重做，功能上零收益。
2. 「给被编译的 C 程序加强制借用检查」不可行：C 语义没有生命周期参数、没有移动语义、没有借用规则，
   加检查等于发明一门新语言，产物不再是 C。
3. 「给编译器内部建可机检的所有权规则」可行，且**已经在做**：Arena、逃逸纪律、标准锁都是 Rust 思想的手工版。
   缺的只有两样——借用冲突的静态检查、成文的生命周期登记。补这两样是低成本高确定性收益。

**不可达边界（写进 ADR，防止以后被当作欠账）**：编译期完全静态证明「无悬垂指针」需要语言层支持。
C 能做到的是「运行时检测 + 静态扫描 + 锁」。这是语言层差距，不是工具层差距，**不列 M5/M6 欠账**。

**参照**：Rust 借用检查器三件事（所有权唯一 / 借用规则 / 生命周期）→ C 里分别落在 Arena、视图与下标、
逃逸纪律 + 登记表（逐条对应见架构页 §二）。行业同类做法：大型 C 项目以「池 + 约定 + 静态扫描」替代所有权类型系统。

## 决策二：不内化 guest sanitizer；分阶段判断

**决策**：M3 不把 sanitizer 内化到 `trirv_cc`（不给 guest 程序提供 `-fsanitize=` 能力）。
「guest sanitizer 可行性评估」列入 [`M5-pending.md`](M5-pending.md)；完整 ASan 独立立项，不进 M3 / M4 验收。

**理由**：

1. **现状不是内化**：现在跑的是宿主 GCC/Clang 的 `-fsanitize=address,undefined` 编 `cc/trirv_cc.c`
   得到的 ASan 版二进制（`tools/gate_fast.sh:15`；`tests/run_all_tests.py:104`、`--san` 在 408），
   检测对象是 `trirv_cc` 自身。`trirv_cc` 不支持 `-fsanitize=` 开关，不给 guest 插桩。
2. **三进制 guest 环境不是加开关**：影子内存映射（2^26 tryte 非字节）、红区对齐（9 tryte 非字节）、
   插桩粒度（tryte）、运行时库（无 `libasan`）、栈回溯（帧格式不同）、性能（VM 解释 + 插桩）六项全要重设计，
   是独立子系统。
3. **宿主 sanitizer 抓不到三进制语义陷阱**：DEF-SEG-01——`1<<12` 在宿主 selftest 是 4096 全绿，
   在 guest 是 `3^12 = 531,441`。所以「ASan/UBSan 0」不能推出「guest 程序安全」。
4. **当前收益边际**：宿主 ASan + guest 自检（`TRV_TOK_SELFTEST`、堆探针、形态矩阵、diffid、L3）
   已覆盖 M3 的主要风险；M5（模板 / RAII / 异常）与服务化（daemon、LSP）才是必须期。

**最小可行路线（若 M5 前评估通过）**：第一步 guest 端边界检查（扩 HIR 层 1，不新建运行时）；
第二步分配器元数据「已释放」标记做轻量 UAF；第三步完整 ASan 独立立项。

**参照**：GCC/Clang 的 ASan 是编译器 + 运行时库两件套；guest 环境两者都缺，只能自建或借宿主（跨层语义不同）。
`--san` 实测已显示插桩把 L3 从 271s 放大到 600s 超时，性能是硬约束。

## 口径更正（随本 ADR 一并落）

| 说法 | 准确口径 |
|---|---|
| 「ASan/UBSan 0 报错」 | `trirv_cc` **自身**跑这些输入时没触发宿主 sanitizer。**不是** guest 程序无内存错误（ADR-51 §8.5 已更正的同一件事） |
| 「trirv_cc 有 sanitizer」 | 没有。它是**被检测对象**，不是**提供者** |
| 「Arena 管所有节点」 | 只对负载。`Node` 本体在 `calloc` 上，靠 `ast_release_flush` 显式 `free`（OWNERSHIP §二.4） |
| 「ADT 侧表已挂 TypeCtx」 | **未建**（A10）。设计已定，落地待 M3-3c 之后 |

## 不做什么（防扩散）

- 不重写 `trirv_cc`；不引入 Rust 工具链；不做「C + 借用注解」的新方言。
- 不在 M3 期间新建 guest 运行时 sanitizer；不把 `--san` 当成 guest 检测能力对外表述。
- 不用「借用检查器」命名层 3——它只做同帧同偏移的冲突访问检测，抓不到跨函数别名与生命周期。
