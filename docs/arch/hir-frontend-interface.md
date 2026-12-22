# HIR 外部前端接入点（RF-1 预留 4，只文档化）

状态：**RF-1 文档（2026-12-22；只文档化接入点，不改接口/不接新前端）** ｜ 来源：ADR-59 预留 4、[`workstreams.md`](workstreams.md) RF 线 ｜ 相关：[`RFC-M4-02`](../rfc/RFC-M4-02-Typed-HIR输入边界.md)、[`RFC-M4-04`](../rfc/RFC-M4-04-符号表与Typed-HIR的AST边界.md)、[`typed-hir.md`](typed-hir.md)

## 一、结论（不做 / 要做）

- **不做（现在）**：不接 Rust/其他独立前端，不改 `--hir` 文本契约，不新增环境变量别名，不把独立前端做成
  `trirv_cc` 的进程内库。
- **要做（本页）**：说明唯一接入点是什么、怎样算接上、怎样证明不是假绿；给未来独立前端（RF-3/M7+ 或 TSP 工具）
  一份可执行清单。

## 二、唯一接入点（现状）

```text
独立前端（例如 cpp/c 的 TRV_CPP_IR=1 生产者）
    │ 写 HIR 1 规范文本（.hir）
    ▼
trirv_cc --hir in.hir out.trv [-l lib.trvo ...]
    │ hirl_boot 流式装载 → 逐函数 hir_verify → 全局/字符串/函数表
    │ 复用 gen_func_hir 帧布局 / 寄存器 / 序言尾声 / 发射器 / TRV2 写侧
    ▼
out.trv（可执行）或明确拒绝（非零、无产物）
```

- 生产者开关属于生产者自己（当前 `TRV_CPP_IR=1` 是 `tricpp` 侧开关）；**消费者唯一入口是命令行 `--hir`**，
  不新增环境变量别名（`RFC-M4-02` 复核要点 3）。
- 当前实现锚点（`cc/cc.c`）：`hirl_main` 收 `-l` 并拒绝 `--hir` 产出 `.trvo`；`hirl_boot` 读文本并打印
  `HIRCONS fns=<N> nodes=<M>`；`hirl_endfunc` 逐函数收尾；`hir_verify` 违规非零、不写 `.trv`；
  `gen_func_hir` 按 `HirFunction`/`HirlRec` 生成后复用 `hr_emit_expr`。
- 文本格式（`cc/hir.h` 注释契约 + `RFC-M4-02` 实现批已定稿）：`HIR 1` 头；模块级 `STRUCT` / `STR` / `GLOB`；
  函数块 `FUNC` → `PARAM`* / `SLOT`* / `NODE`* / `ROOT` → `ENDFUNC`；`END`；类型 token 递归
  `void/int/char/schar/uchar/bool/ptr/ptr(<ty>)/const(<ty>)/struct(<tag>)/union(<tag>)/array(<n>,<ty>)`；
  未知行/未知 op/字段越界/不可达节点/重复函数/RETURN 类型不自洽全部报错。
- 已知保护：`tests/cpp_ir_dual.py`（生产/消费双轨逐字节）、`tests/cpp_ir_gate_negative.py`（畸形/未知 op/
  类型违规负例）、`tests/x1_preflight.py`（77 降级 C / 513 函数 513/513）、`tests/cc_hir_verify_lock.py` 34/0、
  `tests/cc_hir_f4_lock.py` 25/0、`tests/hir_type_annot_lock.py`（C 前端侧）。
- 当前实测（2026-12-22，全量门禁 281/281，隔离 worktree `push_w51b @363556e`）：`cpp_ir_dual` 2057/0，`x1_preflight` 513/513，`hir_dual` 1144/0；
  `--hir` 路径的 HIR 文本格式与 C 侧 AST→HIR 路径共用同一套 `HirNode`/`hir_verify`/`hr_emit_*`，不另造语义。

## 三、接入前置清单（未来独立前端）

1. **类型约定**：用 `cc/type.h` 的 `Type*`（经构建链入本前端）或给出等价类型 token 映射；不得自带第二套
   `type_size`/对齐/转换规则；转换合法性只调 `hir_conv_classify`（`cc/hir.c`）。
2. **生产者范围**：只生成 `cc/hir.h` 已登记 op/sub/字段；当前无模板/借用/生命周期/异常专属节点（若确实需要，
   先按 [`hir-node-extensibility.md`](hir-node-extensibility.md) 立 RFC，不加“壳节点”）。
3. **文本与校验**：按 `HIR 1` 写模块；`--hir` 会逐函数 `hir_verify`，任何违规拒绝且不留产物；新增节点/编码须
   同步 `hirl_node_line`/`hirl_shape_ok`/负例，不能只让自己的解析器过。
4. **产物恒等**：以现有 C 文本路径或 golden 为基线时，最终 `.trv` 逐字节相同（`cpp_ir_dual` 模式 0/1 合同）；
   没有 C 文本基线的独立前端，必须给出目标 VM 运行结果与金标对照（退出码/输出），并防真空（确认走了 `--hir`
   而不是静默回退）。
5. **构建与自举**：若编进 `tricpp`/共享 CMake/Make，更新 `tests/_build_cache.py`/`tests/selfhost_build.py`/
   `tests/selfhost_l2_tcc.py`/`tools/gate_diff.sh` 的源文件列；遵守自举子集（纯 ISO C、无 VLA、无二元位运算、
   无自举链接单元外符号、单函数 ≤500 行）。
6. **测试落点**：独立双轨/负例/变异锁入 `tests/run_all_tests.py`；跑 `diffid` 52/52+4/4+ASan 0、L3 固定点与全量门禁；
   若改 `cc/hir.h`/`cc/hir.c` 或 ABI，先见 `docs/rfc/README.md`。

## 四、边界与未决

- `RFC-M4-04`（草案）只动 `cc/cc.c` 内部函数表 `SymFn` 去装载器 `Node*`，**不改本接入点文本/CLI/ABI**；
  若复核后范围变化，以 RFC 裁决为准。
- 接入点不是进程内库、不是 Rust/LLVM 专用 ABI、不承诺异常展开语义（异常节点另属 `RFC-M4-01` 的 M3 侧范围）；
  LLVM 移植与 Rust 前端是独立路径，不通过本接入点互为前置。
- 当前 `--hir` 只产出可执行 `.trv`，拒绝 `.trvo`；若未来要导出 `.trvo` 类型串通道须另立 RFC。
