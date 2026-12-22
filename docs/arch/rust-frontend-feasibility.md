# Rust 前端可行性（RF-1 预留 5，只文档化 + 只读评估提纲）

状态：**RF-1 文档（2026-12-22；只文档化 `HirModule` 接口与可行性格栅；不写 Rust 前端/类型/节点/语法）** ｜ 来源：ADR-59 预留 5、[`workstreams.md`](workstreams.md) RF 线 ｜ 相关：[`hir-frontend-interface.md`](hir-frontend-interface.md)、[`hir-node-extensibility.md`](hir-node-extensibility.md)、[`type-adt-extensibility.md`](type-adt-extensibility.md)

## 一、结论（不做 / 要做）

- **不做（现在）**：不写 Rust 代码、不加 Rust 类型/节点/语法、不引入 rustc/gccrs 借壳、不把 LLVM 适配当
  Rust 移植前置、不改 `cpp/c` 或 `cc/cc.c`、不做外部仓库实测声明。
- **要做（本页）**：记录 `HirModule`/`HirFunction`/`HirNode` 的现状接口面，给出 RF-3（M7+）两条候选路线的
  只读评估提纲、前置条件和拒收判据；数字只作量级假设，待 RF-3 实测更新。

## 二、现状接口面（`HirModule`，2026-12-22 核对）

- `cc/hir.h` 的 `HirModule { HirFunction **fns; int nfns; HirObject **objs; int nobjs; }`；
  `HirFunction { name, fty, is_static, nslots, slots, body }`；`HirNode` 值与语句共用一个结构（41 个枚举名：
  `HirOp` 20 + `HirStmtOp` 21）；**没有** `HirExpr`/`HirStmt` 独立结构。
- `HirObject`/`HirInit` 承载模块对象和静态初值；`HirCall` 承载 `fty`、`sret_buf`、实参；`HirSlot` 承载帧槽类型/种类/对齐。
- 对外文本边界：`HIR 1`（[`RFC-M4-02`](../rfc/RFC-M4-02-Typed-HIR输入边界.md)）经 `trirv_cc --hir` 消费；
  没有独立 Rust 前端、没有进程内 `HirModule` 调用方（`RFC-M4-02` 已把文本消费者接入，见
  [`hir-frontend-interface.md`](hir-frontend-interface.md)）。
- 校验/发射消费者：`hir_verify`（T1–T12、阶段方言）、`hir_conv_classify`（唯一转换判据）、`hr_emit_*`
  （0 AST/0 `expr_type_adt`）；运行期目标为 45-trit VM、TF45 浮点、无 GC、`fork/exec` 等 OS 服务不在 guest。
- 版图事实：当前主线是 C/C++（`trirv_cc` + `cpp/c`），M4 收尾与 M5 前端合流优先；Rust 只在 M7+ 探索，
  RF-2（M6）只冻结契约，不等于实现。

## 三、两条候选路线（只读提纲）

### 路线 A：移植 mrustc（C++ 写的 Rust→C 编译器）

- **候选链路**：mrustc → C（/C++）→ 现有 `trirv_cc`（或未来统一前端）→ `.trv`。
- **要核对的点（RF-3 实测前均为未验）**：mrustc 源码的语言子集/依赖（是否需 `g++` 新标准、内存与构建时长、
  是否依赖 `fork/exec` 或 POSIX 服务）；其生成的 C 能否落入 `trirv_cc` 的 C 子集与 45-trit 目标模型；
  `core`/`std` 的最小可编译范围；代码体积/自举/堆上限；许可与长期维护成本。
- **风险**：mrustc 本身是二进制兼容/宿主 GCC 生态产物，可能会带入大量宿主假定（位宽、x86/ELF、libc）；
  即使能编出 C，语义（尤其整数宽度/位运算/浮点）需按 TriRV 目标模型逐项验证，不能按宿主结果判对。

### 路线 B：自研 Rust 子集前端（C 写，按 M5 合流后前端）

- **候选链路**：Rust 子集源码 → 自研 lexer/parser/sema + 借用/生命周期轻量检查 → 降级 C 或直接 Typed-HIR
  （经 [`hir-frontend-interface.md`](hir-frontend-interface.md) 的 `--hir` 接入）。
- **范围假设**：无过程宏/无 async/无 trait 对象（或极小子集）；先覆盖函数、结构体、枚举、模式匹配、方法、
  基础泛型单态化、引用借用检查子集；标准库只做一个 no_std 风格最小 `core`。
- **工作量量级（仅假设，非承诺）**：参考 `cpp/c` 的 C 移植经验（已交付的 C++ 声明子集前端），自研一个可用
  Rust 子集前端预计是 **数万行 C**（工作线给的 5–10 万行 C 量级作为起算上界）；分阶段验收、按堆/字节门槛裁切。
  若 RF-3 阶段无法在目标 VM/堆余量内证明可行，按 NO-GO 处理，不硬塞。

### 路线 C（不做）：借壳 rustc/gccrs 前端或把 LLVM 适配当 Rust 前置

- 直接调用 rustc/LLVM 会引入宿主二进制与 LLVM 依赖，违反自举/纯三进制目标；把 LLVM 移植作为 Rust 前置会把
  LLVM 线（M5 调研，ADR-18 现在不启动）错误绑定成阻塞项。明确不做。

## 四、Aeneas / Charon 借鉴（只读条目，未验证版本）

- **借鉴点**：Aeneas 这类"Rust 子集→函数式/低层表示"项目对子集边界、借用/所有权降级、MIR 级别信息保留
  有可参考的划分；Charon 这类提取器提示「先定义清晰 IR 边界再谈验证」。
- **不照搬**：它们的目标多为验证/函数式翻译，不是 45-trit VM 的 C/HIR 降级；TriRV 不需要先把 Rust 编译成
  证明对象，也不引入其依赖/工具链。
- **本页未做**：未联网核对版本/API/许可，未在仓库引任何依赖；若 RF-3 推进，做只读调研报告并实测，再定借鉴清单。

## 五、RF-2 契约冻结表（M6 只冻结，不实现）

RF-2 要冻结的是**契约文本**，不是代码；候选条款（当前均未写进 `abi/abi.json` / `cc/type.h` / `cc/hir.h`）：

| 候选条款 | 现状 | 冻结时须回答 |
|---|---|---|
| 胖指针布局 | 无字段；`Type*` 只有普通指针 | 数据/元数据（vtable/len）各占几字、对齐、与 `HirCall`/`HirNode` 的承载 |
| enum 布局 | 无 Rust enum；只有 C `TY_ENUM`/`TY_UNION` | 判别 tagging、niche、字段对齐、与 `abi.json` 的度量 |
| `dyn Trait` | 无节点/无类型 | 胖指针指向的 vtable 结构、调用约定、是否只到 RF-3 再实现 |
| drop 标志 | 无 | 谁插入 drop、是否用 `HirSlot`/隐藏参数、与 C++ 析构降级的边界 |
| panic/unwind 出口 | 无；`RFC-M4-01` 仍属异常展开方向 | 非局部出口怎么在 HIR/ABI 表示，是否与 C++ EH 共用 |
| 生命周期/借用边界 | 无 Rust 类型；`TY_LVAL_REF` 只是 C++ 引用 | 检查只在前端私有还是进共享 `Type`；不把检查伪装成现有 C++ 语义 |
| 无 GC 下生命周期边界 | 无 | 运行期无引用计数/追踪；释放点与 RAII/drop 的责任划分 |

## 六、拒收/停线判据（RF-3）

- 需要向 `cc/cc.c` 加 Rust 专属类型/节点/语法才能继续 → 先 RFC，否则停。
- 引入宿主 rustc/LLVM/二进制依赖，或目标产物需内核/OS 新服务 → 无 RFC 不做。
- 堆/字节门槛（按当时账本红线）实测超线，或自举/三列不可过 → 退回子集/NO-GO，不降标准。
- 不能证明「独立前端→`--hir`→同一后端」双轨恒等与负例拒绝 → 不宣称可行。
