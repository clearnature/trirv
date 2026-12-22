# Type ADT 扩展点（RF-1 预留 1，只文档化）

状态：**RF-1 文档（2026-12-22；只文档化扩展点，不加类型、不改代码）** ｜ 来源：ADR-59 预留 1、[`workstreams.md`](workstreams.md) RF 线 ｜ 相关：`cc/type.h`、`cc/type.c`、[`typed-hir.md`](typed-hir.md)

## 一、结论（不做 / 要做）

- **不做（现在）**：不加 Rust 类型、`TY_REF` / `TY_GENERIC` / `TY_TRAIT` / 生命周期标注槽位、不扩 `TypeKind`、
  不改 `type.c` / `type.h` / `hir.h` / ABI、不写 Rust 前端代码。
- **要做（本页）**：把既有 `Type*` 的事实边界、未来扩种类的程序与影响面写清，作为 RF-2 契约冻结和
  RF-3 前端探索的输入；不把「示意名」误写成已存在的枚举值。

## 二、现状（仓内核对，`cc/type.h`）

- `TypeKind` 共 **33** 个枚举值：`TY_VOID` … `TY_OPAQUE`（M1 ② 的 `TY_LVAL_REF`/`TY_RVAL_REF`/`TY_MEMPTR`/`TY_ERROR`
  与 M2-3b C1 的 `TY_OPAQUE` 都接在末尾；既有数值不变）。
- **没有预留区间**；新增种类的既有约定是**接在枚举末尾**，既有值不变（ADR-59 §六/§八 已校正「预留区间」的旧说法）。
- 类型节点由 `TypeCtx` 分配，`TypeCtx` 可绑定调用方 `Arena`（`type_ctx_new(Arena *persistent)`）；类型比较/转换
  规则集中在 `type.c`（`type_compatible`、`type_usual_arith`、`type_struct_same`、`type_size`、`type_align` 等），
  类/虚表元数据经不透明 `TypeClass` / `type_class_*` 挂载，不进 `type_same`/`type_compatible`。
- `TypeField` 含 `name/type/offset/bit_pos/bit_size`；`TypeStruct` 含 `tag/fields/nfields/complete` 与 `cls`。
- C/C++ 共享 / 对外的字符串桥只有声明期使用：`type_from_string` / `type_to_string` 是桥，不是值语义来源；
  HIR 侧的值类型、转换、布局由 `cc/hir.h` 的 `HirConv`/`hir_conv_classify` 与 `typed-hir.md` 规定。
- 验证基线：`cc/type` 白盒与三列锁（`tests/type_coverage.py`）、`tests/cc_hir_verify_lock.py`、
  `tests/abi_lock.py` 40/0；当前 `trirv_cc` 全量门禁 280 套（2026-12-22 隔离 worktree `push_w24d @a943feb`，`tmp/push-full-20261222-w24d.log`）。

## 三、未来扩种类的程序（若 RF-3/TSP 需要时）

1. **先 RFC**：`cc/type.h` 是共享契约文件（`docs/rfc/README.md`）；任何 `TypeKind`/字段增删改先走
   `docs/rfc/` 的模板，写清生产者、消费者、校验规则、C 侧产物不变与堆预算，M3 侧受理后同批更新
   `typed-hir.md` / `INVARIANTS.md` / 相关锁。
2. **放置**：新值接在 `TY_OPAQUE` 之后（保持既有 33 个数值不变），同步 `type.h` 注释与 `type.c` 所有 switch
   （`type_size`/`type_align`/`type_to_string`/`type_compatible`/`type_kind` 等）；不得改变既有类型的布局或大小。
3. **三类面同时落**：C 前端/host `type.c`、HIR 校验器 `hir.c`/`hir_verify`、目标 ABI `abi/abi.json` 与
   `docs/ARCH-ROUTE-B-BLUEPRINT.md` 的 STD-TRV-ABI-01；任一面缺失即锁红。
4. **回归护栏**：扩展矩阵（新种类 × 初始化/赋值/转换/返回/参数/静态初值）+ 宿主/模式 0/IR 三列或双轨逐字节
   + 负例（非法转换必须有诊断且不写产物）+ `abi_lock` 变异红 + L3 固定点/堆实测。
5. **示意名不入库**：`TY_REF` / `TY_GENERIC` / `TY_TRAIT`、生命周期标注等只可作为 RF-3 讨论名出现；
   未立 RFC 前不得在 `cc/type.h` 出现。

## 四、已知边界（不冒充扩展点）

- `TY_ERROR` 是解析/语义错误哨兵，不是可用目标类型；`TY_OPAQUE` 只是按名引用（va_list/auto/未知名），
  没有成员布局，不能承载 Rust 泛型/ trait 对象语义。
- 模板/引用/成员指针已在 C++ 语义容量内（`TY_LVAL_REF` 等），它们不等同于 Rust 借用/生命周期检查；
  TSP 与 RF 都不得把「有类型节点」写成「已有安全性检查」。
- 45-trit 目标、TF45 raw、本征位运算与 ABI 度量属目标模型（`abi/abi.json`），不随扩展点改变。

## 五、未决（留给 RF-2）

- Rust 胖指针/枚举布局/drop 标志是否需要新的 `TypeKind` 或只在外围描述符表达；
- 生命周期/借用信息由前端私有还是进入共享 `Type`（若进入，必须另立 RFC 并先做堆/ABI 影响实测）；
- 泛型实例化是否在共享类型层表达，还是像 C++ 模板一样在各自前端实例化后只送具体类型。
