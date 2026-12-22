# HIR 节点扩展点（RF-1 预留 2，只文档化）

状态：**RF-1 文档（2026-12-22；只文档化扩展流程，不加节点、不改 `cc/hir.[ch]`）** ｜ 来源：ADR-59 预留 2、[`workstreams.md`](workstreams.md) RF 线 ｜ 相关：[`typed-hir.md`](typed-hir.md)、[`RFC-M4-03`](../rfc/RFC-M4-03-值位置自增与HIR值形态.md)、[`RFC-M4-04`](../rfc/RFC-M4-04-符号表与Typed-HIR的AST边界.md)

## 一、结论（不做 / 要做）

- **不做（现在）**：不加 Rust 节点、不改 `HirOp` / `HirStmtOp` / `HirNode` / `HirFunction` / `HirModule` 布局，
  不新增构造器符号，不改变 `HIR 1` 文本格式（`RFC-M4-02`）。
- **要做（本页）**：记录 v1 的冻结面、下一个节点的 RFC 程序、必须同时改的消费者/校验器/文本/锁。

## 二、现状（`cc/hir.h`，2026-12-22 源码核对）

- 节点枚举名共 **41** 个：`HirOp` **20**（含哨兵 `H_NONE`；含 `H_INCDEC`）+ `HirStmtOp` **21**
  （结构化语句 8 + 具名跳转 2 + 叶语句 8 + 控制流降级后 3；`H_STMT_BASE = 64` 以与值节点分域）。
- 值节点带 `ty`（指针/整数/浮点等）；语句节点 `ty` 为 NULL；`sub` 复用 `HirBinOp` / `HirCmpOp` / `HirConv` /
  `HirLoopKind` 与文档化的私有编码；`HirCall` 带 `fty`/`sret_buf`/`args`。
- 类型规则由 `docs/arch/typed-hir.md` 与 `HirConv` 定义；`HirConv` 的合法性唯一入口是
  `hir_conv_classify(Type *from, Type *to, int ctx)`（`cc/hir.c`）。
- 校验器：`hir_verify` / `hir_verify_stage`（层 1–3、阶段 S0–S3 见 [`hir-verify-infrastructure.md`](hir-verify-infrastructure.md)；
  `cc/cc.c` 的 `hirl_verify_sink`、`hirl_shape_ok` 兼管文本结构域）。
- 生产者/消费者：C 前端预标注降低 `hir_tree_lower` → `hr_lower`；X1 生产者 `cpp/c` 写 `HIR 1` 文本，
  消费者 `trirv_cc --hir` 的 `hirl_boot` 装载（见 [`hir-frontend-interface.md`](hir-frontend-interface.md)）；
  发射器 `hr_emit_*` 只按节点种类与 `ty` 选指令（`hir_backend_purity_lock.py` 锁 0 AST/0 `expr_type_adt`）。
- 当前回归锚：`hir_dual` 1144/0、`cpp_ir_dual` 2057/0、`x1_preflight` 513/513、`hir_general_c` 231/0（95.0% IR）、
  `cc_hir_verify_lock` 34/0、`hir_backend_purity_lock`、`tests/cc_hir_f4_lock.py` 25/0。

## 三、新增一个 HIR 节点的 RFC 程序

1. **先立 RFC**：`docs/rfc/template`（[`TEMPLATE.md`](../rfc/TEMPLATE.md)）六节填全，索引号取
   `docs/rfc/README.md` 的下一个空号（现登记到 `RFC-M4-04` 草案；不预设下一号用途）。写清：最小源例、出现次数、
   现有节点为何表达不了、建议字段、生产者与消费者同批落点、C 侧产物不变/堆/自举子集/不新增第二套语义/回归护栏六项证据。
2. **放置**：新值节点接在 `HirOp` 末尾（`H_INCDEC` 之后）、新语句节点接在 `HirStmtOp` 末尾；既有枚举数值不变。
   尽量复用 `sub`/`quals`/`u` 的既有编码，不扩 `HirNode` 主字段（每字都计入自举堆）；私有编码必须写进
   `cc/hir.h` 注释契约。
3. **同批改动面**：
   - `cc/hir.h`（枚举/字段/注释契约）、`docs/arch/typed-hir.md` 节点表、`docs/INVARIANTS.md`；
   - `cc/hir.c` 的 `hir_verify` 各层规则 + T6–T12 的类型关口 + `hir_conv_classify`（不改判据入口，只加该节点相关分支）；
   - `cc/cc.c` 的发射器 `hr_emit_*` / 降低侧（若 C 路径也产该节点）；HIR 发射器区必须保持 0 AST `Node*`；
   - 文本契约 `cc/hir.h` 的 `HIR 1` 行格式、`hirl_node_line` / `hirl_edges_add` / `hirl_shape_ok`
     （仅当节点要出现在 `--hir` 输入里）；X1 生产者 `cpp/c/cpp_ir_emit.c` + `cpp_ir_gate.c`（若 X1 也产）；
   - 锁：`tests/hir_dual` / `tests/cpp_ir_dual` / `tests/hir_general_c` 的新形态、负例与 `--red` 变异；
     `tests/cc_hir_verify_lock.py`（规则）、`tests/cc_hir_f4_lock.py`（若触 T6–T12）、`tests/hir_backend_purity_lock.py`。
4. **禁止**：绕过 RFC 直接改枚举/字段；只加生产者不接消费/校验；只加 parser 宽容分支而不加负例；把 Rust 类型名
   或语法壳塞成 HIR 节点；用新节点复制一套转换/折叠/布局语义（判据仍只在 `hir_conv_classify` 与后端一处）。

## 四、已知扩展边界

- `H_INCDEC`（RFC-M4-03）与 `H_BIN` 私有 sub 是既有复用示例；新增节点前先核对能否用既有 op + `sub` + `ty` + `a/b/c`
  表达——能表达则不立新节点。
- `HirModule` / `HirFunction` 无 `HirExpr` / `HirStmt` 独立结构（值与语句共用 `HirNode`）；不要为 Rust 预设
  并要求加并行结构。
- 模板/泛型/异常等前端专属机制必须先降到共享节点；共享 IR 目前没有模板/借用/生命周期节点，若确需新节点则按 §三。

## 五、未决（RF-2 / 未来 RFC）

- Rust 胖指针/enum 判别/drop 标志/panic 出口是否需要节点或只落在 ABI 扩展条款（见
  [`STD-TRV-ABI-01-extensibility.md`](STD-TRV-ABI-01-extensibility.md)）；本页不预判、不加节点。
- 新节点触发的堆增量按 `net lines × 1,940 tryte/行` 估算上界并实测 `selfhost_heap.py`/`heap_phase_probe.py`；
  超线停下按分片重审。
