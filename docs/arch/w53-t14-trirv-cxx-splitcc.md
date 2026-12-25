# T1.4 后续规划：`trirv-cxx` 命名与 SPLIT-CC 入口设计（文档，2026-12-25）

状态：**`trirv-cxx` 为对外推荐名，argv[0] 薄别名已落地并随冷缓存全量验证（`81d7c11`：driver 路由 + `build_cxx_driver()` + p0 16/0、p1 17/0、`w53_hir_oracle` 8/0，全量 308/0 1017.2s，见 [`w53-t5-cold-cache-result.md`](w53-t5-cold-cache-result.md)）；SPLIT-CC 仍为规划草案**。
T1.4 已把 C++ v1 收口为单轨 Typed-HIR + `-fno-exceptions`（见
`adr-no-exceptions-single-hir.md`）；本页固定对外命令面与 SPLIT-CC 入口的分层边界，
其中命名迁移第 1–2 步已实现，SPLIT-CC 供后续切片。

## 一、现状（T1.4 后）

| 名称/入口 | 现状 | 归属 |
|---|---|---|
| `cc/bin/trirv_cc` | C 编译器宿主入口（未改 `cc/cc.c`；`--hir` 可消费 Typed-HIR） | C 后端/统一 HIR 消费者 |
| `tmp/build_cache/tricpp-unified-<key>` / `trirv-cxx-unified-<key>` | `build_cport()` / `build_cxx_driver()` 生成的宿主薄别名（argv[0] 以 `tricpp` 或 `trirv-cxx` 开头 → C++ 主入口） | 宿主 unified 驱动 |
| `tools/trirv_driver.c` | 宿主单入口路由：`--lang=c/c++`、`--hir`、后缀、argv[0] 兼容名（`tricpp*` + `trirv-cxx*`） | driver 模块雏形 |
| guest `tricpp.trv` | tri-tcc / trirv_cc 构建的独立 guest 二元镜像；guest `--text` 已删 | guest 自举/测试 |
| `cpp/c/cpp_ir_emit` + `cpp_ir_stmt/expr/gate` | 唯一 C++ 前端 lowering（产出 HIR 1 模块文本） | 未来 `fe_cpp` 模块 |

**命名目标**：对外 C++ 驱动统一叫 **`trirv-cxx`**；`tricpp` 只保留为兼容别名（薄路由），
不是第二条编译器。C 侧保留 `trirv_cc`（构建产物名 `cc/bin/trirv_cc`），后续可规划
`trirv-cc` 对称命令，但本期不改现有构建/自举名称。

### 1.1 `trirv-cxx` 命令面协议（建议）

```
trirv-cxx [--version | --help] input.cpp output.hir
```

- 路由：统一驱动按 `argv[0]` 基名匹配 `trirv-cxx*` 或 `tricpp*` → C++ 模式；`--lang=c++`
  同样到达 C++ 入口（优先级：`--lang` > `--hir` > 后缀 > argv[0]）。
- 输入：`.cpp/.cc/.cxx/.C`；输出：单轨 HIR 文本（`.hir`），不再接受/产出 `.c`。
- 旧开关 `--text` 与 `TRV_CPP_IR=0`：任何路径均明确报错 `--text / TRV_CPP_IR=0 removed;
  use default HIR path` 并退出 2，不静默回落；`TRV_CPP_IR=1`/未设同义。
- `--version`：实施阶段保留 `tricpp <TRICPP_VERSION>` 兼容输出字面（现有冻结断言无需
  重冻）；另增 `--name`/`--version` 的 `trirv-cxx` 标识作为下一批可选变更，不破坏现有
  测试。
- 退出码：成功 0；语法/词法/语义/准入门禁拒绝 1 或 2（沿用现状）；参数/IO 错误 2。
- 宿主入口 `build_cport()` 仍生成内容寻址缓存二进制；`trirv-cxx` 作为额外内容寻址薄别名
  （复制同一 unified 驱动，argv[0] 路由），不新增逻辑、不引入第二编译器路径。
- guest 自举镜像：`tricpp.trv` 名字暂保留（自举脚本/标准锁/冻结测试用）；新增
  `trirv-cxx` 不改变 guest 双镜像策略（guest 单入口仍是 SPLIT-CC 后待实测 ≤33% 的事项）。

### 1.2 命名迁移步骤（后续批）

1. ✅ 已实现：在 `tools/trirv_driver.c` 增加 `trirv-cxx*` argv[0] 识别（与 `tricpp*` 同路由），
   p0/p1 锁覆盖两类别名与 `--lang=c++` 三入口逐字节一致。
2. ✅ 已实现：`tests/_build_cache.py` 增设 `build_cxx_driver()`（复用
   `build_unified_driver` 内容键）；README 将 `trirv-cxx` 标为推荐名，旧测试继续用
   `build_cport()` 兼容。
3. 所有新用户文档/示例改用 `trirv-cxx`；`tricpp` 保留至少一个发布周期为薄别名；不做
   任何 legacy 语义回退。

## 二、SPLIT-CC 入口设计（6 模块骨架，承接架构蓝图）

目标（`architecture-blueprint-2026-12-24.md` / `w52-execution-plan.md`）：

```
lex/pp      →  fe_c / fe_cpp  →  hir  →  opt  →  be_trirv  →  driver
```

入口收口原则：

| 层 | 入口/接口（设计） | 边界约束 |
|---|---|---|
| driver | `tools/trirv_driver.c`（宿主 unified）与 guest 薄镜像；`main.c` < 100 行 | 只做 argv/语言/`--hir`/后缀/argv[0] 路由与退出码映射；不解析 C/C++ |
| `fe_cpp` | `cpp/c` 单轨生产者：`cpp_ir_emit(Sema*, Node* tu, const char *out_path)` | 只生产 HIR 1 文本 + `CPPIR fns/nodes` 诊断；不调用任何 C-text emitter；带 EH TU 确定性拒绝 |
| `fe_c` | `cc/cc.c` 的 C 前端（现仍在 unity） | 未来拆出时不得与 `fe_cpp` 共享可变状态；以统一 Type* / HIR 1 文本为界 |
| `hir` | `cc/hir.{h,c}` 类型/HIR 校验与既有节点；`cc/cc.c` 的 `--hir` 装载器 | 不改 HIR 节点/私有编码/ABI；`--hir` 消费 `HIR 1`；本地错误拒绝、无产物 |
| `opt` | 预留优化 Pass 接口（`hir_pass_gate` / 空链） | 不改默认输出；每次改动带字节锁与 `DIAG_ASM rounds` 观察 |
| `be_trirv` | `cc.c` 代码生成/汇编/TRV2 writer（后续 SPLIT 各文件） | 输出字节恒等 `diffid`；不引入第二前端 |
| `lex/pp` | 已落地的共享 Lex 内核/诊断内核（`cc/lex_kernel.h`/`diag_kernel.h`）与 C++ 词法适配 | 与 C 列共享协议，不改变词法冻结快照 |

### 2.1 入口契约（先于拆分冻结）

- **宿主输入/输出**：`trirv-cxx input.cpp output.hir` 只产出 HIR；`trirv_cc --hir input.hir
  output.trv` 只消费 HIR；`trirv_cc` 默认 C 前端不自动识别 `.cpp`（混合路由只由 driver 做）。
- **文件级接口**：`driver` 通过 `exec/spawn`（宿主）或同一进程函数表（`TRV_UNIFIED_INPROCESS`）
  传 `argv`，不依赖全局编译状态；退出码传播、stderr 格式保持现行锁契约。
- **流式边界**：`fe_cpp` 当前先整 TU 读入内存（单轨 HIR 文本累积）；逐函数流式/Phase Arena
  作为 `fe_cpp` 内部实现替换，不改变 HIR 文本与外部入口契约。
- **命令别名**：`trirv-cxx`、`tricpp` 都是 `driver` 的 argv[0] 路由名，不是独立二进制；
  `--version/--help` 由对应前端/驱动保持确定性输出。
- **不做什么**：不改 `cc/hir.h` 节点集/私有编码，不在 SPLIT-CC 中重引入 C 文本路径，不把
  C++ 前端改挂到 legacy cfront 外部编译器；`-fno-exceptions` 与单轨 HIR 是 v1 边界，EH 需
  另立 RFC。

### 2.2 拆分验收门（每个模块切片）

- `diffid` 0 差异（目标文件层 + 最终链接层，ASan/UBSan 0）；
- 自举固定点/L3 通过；`selfhost_std_lock` 全绿；`unsafe_block_lock` 不超基线；
- 堆峰值 `<33%`（生产 lazy 口径；按 `selfhost_heap` / phase probe 实测记录），C2 ≤70e9 且
  开销比 ≤1.25×；BASE-A2 ≤353 / fixed_char_buf ≤182；
- 记录 `DIAG_ASM rounds`（怀疑 6→8 类悬崖按硬熔断 #6 停手）；
- 不触碰 `cc/cc.c`/`cc/hir.h`/`cc/hir.c`/HIR 私有编码的模块切片无需 C2；需要触碰时任
  务另立 RFC 并按边界 #5 停手报批。

## 三、执行顺序建议

1. T1.4 全量门禁通过并推送后，先做 `trirv-cxx` argv[0] 别名 + 测试锁（改动只在 driver/
   构建缓存/测试，不动 C++ sema/HIR）。
2. 再按蓝图 SPLIT-CC 切片（`lex/pp` 已有基础 → `fe_cpp` 边界清理 → `hir`/`opt`/`be_trirv`
   物理拆分），每片单独 diffid/L3/std_lock/堆读数。
3. 任何需要 `cc/cc.c` 或 HIR 私有编码的步骤先出 RFC；与 G4 Arena/逐函数流式排序按蓝图依赖，
   不在本 ADR 授权范围内。

## 四、一句话

对外 C++ 驱动收口为 **`trirv-cxx`**（`tricpp` 仅兼容薄别名），入口只路由到单轨 HIR；
SPLIT-CC 以 `driver → fe_cpp → hir → opt → be_trirv` 为边界，每模块 diffid/L3/std_lock/堆
逐项验收，不触碰 HIR 节点/私有编码与 legacy 回退。
