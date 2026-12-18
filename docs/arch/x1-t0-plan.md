# X1-T0 实现预备：Typed-HIR 生产者/消费者边界与最小切片（只读 + RFC 草案，2026-12-17）

**结论先写**：X1-T0 目前**不能在 M4 领地内单独开工**。`tricpp`（`cpp/c`）只产 C 文本；
`trirv_cc`（`cc/cc.c`）的 HIR 降级与发射全部是文件内 `static`，没有 `HirModule` 的构造者或
消费者，也没有任何外部 HIR 输入模式；`cc/hir.c` 未链进 `tricpp`。仅在 `cpp/` 加
`TRV_CPP_IR=1` 只会得到无人消费的产物或静默回退 C 文本——违反 G-NOT-VACUOUS。因此本轮只落
计划 + [`RFC-M4-02`](../rfc/RFC-M4-02-Typed-HIR输入边界.md)（要求 M3 侧提供消费者边界），
不改代码、不加测试。基线：工作树 `tmp/wt-x1`、分支 `par/x1-impl`、HEAD `7899e79`。

## 一、只读清点（实测）

### 1.1 现有管线与边界

| 环节 | 代码位置（HEAD `7899e79`） | 事实 |
|---|---|---|
| C++ 降级输出 | `cpp/c/cpp_lower_tu.c:228` `lower_tu_run`；`cpp_lower_emit.c:61` `lo_emit_unit`；`:295` `fputs(lo_out())` | 只拼 C 文本字符串；`l_expr`（`cpp_lower_expr.c:8`）与 `l_stmts`（`cpp_lower_stmt.c:139`）返回 `char*`，没有 IR 数据节点 |
| C 前端下降 | `cc/cc.c:18086` `parse_program` → `:16121` `lower_function_now` → `:14955` `gen_func` → `:12612` `gen_stmt_r` | `trirv_cc` 只接受 C 源文件（`main :17958`）；预处理/词法/语法之后才生成代码 |
| HIR 树构造 | `cc/cc.c:13875` `hir_tree_lower`、`:14615` `hr_lower` | 从 C AST 建 `HirNode`；全部 `static` |
| HIR 发射 | `cc/cc.c:14087` `hr_emit_expr`、`:14856` `hr_build_slots`、`:14873` `hr_slot_check_walk`、`:14938` `gen_tree_body_via_hir` | 全部 `static`；依赖 `CG.LOC` / `CG` / `SYM` 全局态 |
| HIR 双轨开关 | `cc/cc.c:15193-15218` `TRV_HIR_EXPR=1` | 是 `gen_func` 内部的「C AST → HIR」双轨，不是外部 HIR 输入；开关只认 `"1"`（DEF-HIR-SWITCH-01） |
| 契约结构 | `cc/hir.h:196-227` `HirFunction` / `HirObject` / `HirModule`；`cc/hir.c:215` `hir_verify` | `HirModule` 无生产者、无消费者；`hir_verify` 返回 `-1`（未实现） |
| `tricpp` 构建 | `tests/_build_cache.py:99-100,139-141`；`tests/selfhost_build.py:58-62`；`tests/selfhost_l2_tcc.py:61-63`；`tools/gate_diff.sh:41` | 只编 `cpp/c/*.c` + `cc/type.c` + `cc/arena.c`；`cc/hir.c` **未链入**（`hir.h` 只在缓存键里） |

没有序列化 HIR 格式、没有 `hir_io`、没有 `--hir` 输入模式；`HirCtx` 与构造器都在 `cc/hir.c`。

### 1.2 T0 语料实测

分级口径见 [`M4-TYPE-MAP-FEASIBILITY.md`](../M4-TYPE-MAP-FEASIBILITY.md) §六（无模板/继承/虚函数/异常）；
按该口径做关键词扫描，复现正例五级 **42 / 5 / 7 / 6 / 17 = 77**。

- **T0**：42 文件；降级 C 共 1,012 行；206 个函数（`HIRSTATS total`）；47 个 struct 定义；
  105 条顶层对象声明（47 个 `char <X>_ti[]` + 47 个 `<X>_tiid` + 11 个其余全局）；
  47 个字符串字面量全部在 `_ti` 数组初始化里；4 个文件需链 libc（`test15_new`、`test19_dtor`、
  `test23_ops_ptr`、`test30_newdel`）。
- **C 侧双轨对 T0 的覆盖**：`TRV_HIR_EXPR=1` 实测 **188 / 206 = 91.3%**；**18 个函数在 15 个文件回退**。
  全函数走 IR：**27 文件 / 124 函数**；部分：**15 文件 / 82 函数**（64 IR + 18 回退）。
  参考：T1 33/33、T1p 33/34、T2 47/47、T3 188/193。
- **T0 的 18 个回退标签**（同一函数可多标签）：`bin:mul-lit-chain` 7、`var-local:agg` 7、
  `call-param:agg` 3、`call-ret:agg` 3、`fn:return-type:agg` 3、`fn:sret` 3、`incdec` 2、
  `assign:self-mention` 1、`bin:ptr-arith` 1、`assign-expr:*` 2、`member:*` 2、
  `call-arg-expr:bin` 1、`assign-lvalue:deref:agg` 1。
- **全函数走 IR 的 27 个 T0 文件**：`test01_counter`、`test04_ref`、`test05_refparam`、
  `test06_const`、`test08b_lifetime`、`test10_lifetime`、`test11_default`、`test12_freefunc`、
  `test13_namespaces`、`test14_externc`、`test15_new`、`test19_dtor`、`test20_static`、
  `test22_nested`、`test30_newdel`、`test31c_dynamic`、`test48_div_zero`、`test50_default_methods`、
  `test51_operator_more`、`test56_namespace_free`、`test58_ctor_dtor_log`、`test60_raii_dup`、
  `test61_block_dtor`、`test69_switch`、`test70_char_literal`、`test71_bool_literal`、
  `test74_nonblock_body`。
- **部分覆盖的 15 个 T0 文件（ir/total）**：`test02_vector(4/5)`、`test07_overload(4/5)`、
  `test16_operators(8/9)`、`test17_ctor_expr(4/6)`、`test18_struct_assign(4/6)`、
  `test23_ops_ptr(6/7)`、`test29_copy(7/8)`、`test57_fwd_method(4/5)`、
  `test59_class_byvalue(3/5)`、`test66_compound_assign(3/4)`、`test67_incdec(4/5)`、
  `test68_ternary(3/4)`、`test73_loop_ctrl(2/3)`、`test75_switch_raii(2/3)`、
  `test77_member_init(6/7)`。

### 1.3 契约缺口（外部生产者需要、`cc/hir.h` 现在没定）

1. **生产者/消费者接口**缺失：无 `HirModule` 级入口；`gen_func`（`:14955`）的帧布局靠 AST 侧
   `collect_decls`（`:12932`）、`max_args`、`call_argblk_walk`、`sret_slot_walk`、
   `farith_slot_walk`、`collect_fn_consts` 等 walker，`hr_emit_expr` 单吃一个 `HirNode*` 不能
   驱动整函数；外层 `trirv_cc` 没有非 C 输入路径。
2. **模块级信息**：`HirModule` 只有 `fns` 与 `objs`。缺完整 struct 布局表（`tricpp` 的类
   `TypeStruct` 在 `cpp_types.c` 里是不完整的，成员布局在 sema `ClassInfo`）、字符串池
   （T0 的 47 个字符串都在 `_ti` 全局数组里，可先落字节；T2/T3 需要通例）、参数名/链接名等。
3. **槽表语义**：`HirSlot` 只有 `ty/kind/align`；`H_LOCAL`/`H_FRAME` 的槽号当前就是 `CG.LOC`
   下标（`cc/cc.c:14846-14866`），隐藏槽（`__sretptr`、VMT stride、`__argbase`）与槽顺序
   未写进契约。
4. **节点编码是私下约定**，不在 `cc/hir.h`：`H_S_STORE.c` 作声明初始化标记（`cc/cc.c:13908`）；
   `H_S_EVAL.sub=1/2` + `u.slot=±1` 表前置/后置自增（`:13867`）；`H_S_STORE.sub=1` 表解引用地址
   （`:13861`）；`H_CONST.sub=-1` 表 sizeof 折叠（`:14648`）；`H_BIN.sub=-1` 表三目（`:14659`）；
   `H_CALL.sub=1` 表间接调用（`:14696`）；`H_BIN.sub=-2` 表 rwcopy（`:14728`）。
5. `hir_verify` 未实现（`cc/hir.c:215` 返回 `-1`）。
6. 转换判据 `hir_conv_classify` 在 `cc/hir.c`，`tricpp` 没有链接它；M4 生产者若直接写转换
   逻辑会形成第二套语义（判据 5 违规）。

## 二、T0 架构选择

| 方案 | 内容 | 代价 / 判定 |
|---|---|---|
| A 进程内链接 | `tricpp` 链接 `cc/cc.c` 抽取出的发射器，直接调 `HirModule` API | 要把 18k 行 unity 里的 static 发射器和全局态从 `cc.c` 抽成库；与 `main`/`cg_init` 冲突；三列自举构建（宿主 / trirv_cc / tri-tcc）都要改；堆和构建面大。**不取** |
| B 规范文本 HIR + `trirv_cc --hir` | `tricpp` 写确定性 `.hir` 文本；M3 侧新增 `trirv_cc --hir <in.hir> <out.trv>` 消费，流式读入 `HirModule` 后走既有发射 | 进程边界与现有管线同形；可 diff；函数级流式；复用既有 `HirModule`/`hr_emit_expr`/`gen_func` 帧布局；`tricpp` 保持自举。**推荐** |
| C 二进制 HIR 容器 | 同 B，但用二进制记录 | 解析/消费侧同等 M3 成本，格式不可审阅、不可 diff。**不取** |
| D 留在 C 文本路径 | 不加开关 | 无 X1，不存在直出侧。**不取** |

**推荐边界（方案 B）**：

```text
tricpp (M4, TRV_CPP_IR=1)
  └─ cpp/c HIR 生产者 → 规范文本 .hir（HIR 1）
        └─ trirv_cc --hir in.hir out.trv [-l lib.trvo]（M3 消费者）
              hir_io 载入 → HirModule + 类型/struct/全局表
              → gen_func_hir（按 HirSlot 建 CG.LOC，复用帧布局/寄存器分配/序言尾声）
              → 既有 hr_emit_expr → 既有 assemble/write_trv2
```

### M4（`cpp/`）与 M3（`cc/`）分工

| 线 | 要改什么 |
|---|---|
| **M4 生产者** | 新增 `cpp/c` HIR 构造模块（按 `cpp/ARCHITECTURE.md` 每文件 ≤300 行，不动 C 文本默认路径）；`tricpp.c` 在 `TRV_CPP_IR=1` 时调用并写 `.hir`，stderr 输出计数 `CPPIR fns=<n> nodes=<m>`；对当前级不支持的形态**非零失败、不写 C 文本**（禁止静默回退）；复用 `hir_conv_classify` 与共享 `Type` ADT（需 `cc/hir.c` 进入 tricpp 构建列，见 RFC）；新增 `tests/cpp_ir_dual.py` |
| **M3 消费者** | `trirv_cc` 新增 `--hir` 输入模式与文本解析器（流式，不整文件缓冲）；建 `TypeCtx`（含 struct 表的 `type_struct_complete`）与 `SYM.GLOBS`/字符串段；新增 `gen_func_hir` 复用 `hr_emit_expr` 与 `gen_func` 的帧布局/寄存器分配/序言尾声/标签创建顺序；在 `cc/hir.h` 与 `typed-hir.md` 把 §1.3 的私下节点编码、槽顺序、模块表写进契约（**不扩 `HirStmtOp`、不新增构造器函数符号**：RFC-M4-01 §七-1 实测 +840k 台阶）；`hir_verify` 仍待 M3-10 F4 |
| **共享/构建** | `cc/hir.c`（及 `wide.h`）链进 `tricpp` 的构建列表：`tests/_build_cache.py` `SHARED_SRCS`、`tests/selfhost_build.py`、`tests/selfhost_l2_tcc.py`、`tools/gate_diff.sh`（同批由 M3/主集成侧改，或把 `hir_conv_classify` 归入共享类型层后者由 RFC 决定）；按批跑 `selfhost_heap.py` + `heap_phase_probe.py` |

## 三、T0 → T1 → T1p → T2 分级切片

| 级 | 文件 / 函数 | C 侧双轨覆盖 | 内容与门槛 |
|---|---|---|---|
| **T0a（wedge）** | `test48_div_zero.cpp`：1 文件 / 1 函数 / 1 局部 / 5 行降级 C | 1/1 | 第一个非真空实现片：`int main(void){ int z=0; return (7/z); }`，HIR 只需 `H_CONST/H_LOCAL/H_BIN/H_S_STORE/H_S_RETURN`；模式 0/1 最终 `.trv` 逐字节相同 + 两侧计数 >0 |
| **T0b** | 27 个全函数 IR 的 T0 文件 / 124 函数（名单见 §1.2） | 124/124 | 加上 `H_SYM`/`H_LOAD`/`H_FRAME`/`H_CALL`/`H_INDEX`/`H_MEMBER`/`H_CONV`/`H_S_IF`/`H_S_LOOP`/`H_S_SWITCH` 与 libc 链（4 文件）；逐文件逐字节相同；**是内部里程碑，不等于 T0 收口**。**已落地（2026-12-18，`6a7055e`+`643db93`）：27 文件/124 函数/2195 节点两轨逐字节相同，`cpp_ir_dual` 541/0；生产者准入门禁 `cpp_ir_gate.c` + 装载器 `hirl_shape_ok`；堆 45.90%** |
| **T0c（T0 收口）** | 15 个部分覆盖 T0 文件 / 82 函数（64 IR + 18 回退） | 188/206 = 91.3% | 依赖 M3 F3-a 余下形状：聚合体 ABI/局部（`var-local:agg`、`call-param:agg`、`call-ret:agg`、`fn:return-type:agg`、`fn:sret`）、`mul-lit-chain`、`incdec`、`self-mention`、`ptr-arith`、`assign-expr`、`member`、`deref-agg`、`call-arg-expr:bin`；这 18 个函数不解决，T0 不能算全绿 |
| **T1** | 5 文件 / 33 函数（继承） | 33/33 | `this_`、基类子对象偏移；预计不新增节点，模块全局与 T0b 同形 |
| **T1p** | 7 文件 / 34 函数（模板） | 33/34 | 实例化发生在 sema；1 个回退 `test72 main`（`bin:mul-lit-chain`，与 T0c/MULLIT 同族）；门槛 34/34 |
| **T2** | 6 文件 / 47 函数（虚函数） | 47/47 | 新增虚表全局（`struct X_v *` 函数指针数组，符号+加数初始化）、RTTI 辅助全局（`__dc_N`/`__cm_N`）；`HirInit.sym`+加数、重定位序必须与 C 路径一致 |
| **T3** | 17 文件 / 193 函数（异常） | 188/193 | 不进 X1；按 `RFC-M4-01`（已受理、未实现）另批 |

## 四、逐字节验证与 G-NOT-VACUOUS

1. **双轨口径**（`tests/cpp_ir_dual.py`，沿用 `hir_dual.py` 的逐例断言模式）：
   - 模式 0：`TRV_CPP_IR=0`（或未设）→ `tricpp` 写 `.c` → `trirv_cc` 默认模式 → `.trv`；
   - 模式 1：`TRV_CPP_IR=1` → `tricpp` 写 `.hir`（不写 `.c`）→ `trirv_cc --hir in.hir out.trv` → `.trv`；
   - 两路使用同一 `-I`/`-l libc.trvo` 参数；比较最终 `.trv` 的完整 SHA256（`.trvo` 不作为判据）；
     同时核对 mode 1 退出码/产物与 Golden 冻结值（或 mode 0 产物）一致。
2. **防真空计数（必须同时为绿）**：
   - `TRV_CPP_IR=1` 时 `tricpp` stderr 打印 `CPPIR fns=<N> nodes=<M>`；断言 N 等于该文件的期望函数数，
     M > 0，且 scratch 目录无 `.c`、有 `.hir`；模式 0 不得出现 `CPPIR`。
   - `trirv_cc --hir` 打印 `HIRCONS fns=<N2> nodes=<M2>`；断言 N2 == N、M2 == M（至少 >0），
     且 `--hir` 读取的是 `HIR 1` 文本；无 C 源输入。
   - 负例：给默认 `trirv_cc` 喂 `.hir` 必须非零失败且不留 `.trv`；给 `trirv_cc --hir` 喂 `.c` 必须失败；
     畸形/未知 op 的 `.hir` 必须失败；`TRV_CPP_IR=1` 跑未支持形态必须非零失败且不写 C 文本或 `.trv`
     （不允许静默回退）。
   - 变异红自证：在 scratch `.hir` 副本里改一个节点的 `op`/槽号，编译必须失败或产物改变，
     证明测试不是在比较两份相同输入。
3. 字节恒等不仅靠同一 `hr_emit_expr`：`gen_func_hir` 必须按同一槽顺序/类型建 `CG.LOC`，
   按同一顺序调 `newlbl`，并复用 `gen_func` 的帧大小、寄存器分配、序言/尾声、参数装载与
   `A0_DIRECT`/`FUNC_EPILOGUE` 状态；首批 T0a 逐字节相同后才开 T0b。

## 五、堆预算评估

- **当前基线**：`selfhost_heap.py` 峰值 **21,499,596 / 50,266,112 = 42.77%**。
  - 绝对上限 ≤48.5% = 24,379,064，余量 **2,879,468 tryte（约 2.88M）**；
  - 49% 暂停带 = 24,630,395，余量 **3,130,798 tryte**。
- **计量范围**：`selfhost_heap.py` 测的是 `trirv_cc` 自编译 `cc/cc.c`；M4 只改 `cpp/c` 不动该峰值，
  但 M3 消费者新增在 `cc/cc.c` 的解析器/`gen_func_hir` 会动它。每个消费者批必须跑
  `selfhost_heap.py` + `heap_phase_probe.py`，由主集成侧把读数入账（M4 分支不写 `progress-ledger.json`）。
- **估算**：文本解析器 + `gen_func_hir` + 模块表约 300–600 净行；沿用 M3-06/F3-a 实测单位成本
  720–1,940 tryte/行（中位 1,430）→ 约 **+0.43M…+1.16M tryte**（中位约 +0.86M），在 2.88M 余量内，
  但会吃掉 15%–40% 余量。~~建议首批（T0a + 解析骨架）设 ≤200k 增量~~ **2026-12-17 修订：原「≤200k」
  与本段 300–600 行 +0.43M…+1.16M 的估算自相矛盾（已作废）；改为按 `净增源码行 × 1,940 tryte/行`
  估算上界、实测 ≤上界×1.2 且绝对峰值 ≤48.5%。首批 T0a 实测源码净增 649 行（全源码口径；消费侧净增 528、增删合计 538）/ Δ +643,365（991 tryte/行，
  峰值 22,162,347 = 44.09%），在估算上界内，大请求站点 18 个不变。**；若增量跨 48.5% 或单次
  >64KB 分配（G-ALLOC-CLIFF）立即停下回报，不硬上。
- **契约面风险**：不得扩 `HirStmtOp` 或新增构造器函数符号（RFC-M4-01 §七-1 五形态实测 +840k 台阶）；
  文本节点编码复用现有 `HirNode` 字段即可，不引入新枚举。
- **Tricpp 侧**：现有探针不测 guest `tricpp` 的堆（`selfhost_heap.py` 只测 `cc.c`）。若生产者链入
  `cc/hir.c`，必须为 guest `tricpp` 加 `brk` 探针（或在 `TRV_CPP_IR=1` 下用 VM 堆计数）并实测 T0；
  按 [`ir-heap-probe.md`](ir-heap-probe.md) 的 V1 流式上界（10 tryte/节点，最大函数 2,779 节点 =
  250,110 tryte ≈ 0.50% 容量）估算 T0 单函数 IR 很小，但必须实测，不能以估算代替。
- **预算口径待确认**：X1 合同 §二-3 写「≤ F2-b 剩余预算」（历史读数 159,773 tryte，已过时），
  当前 M3 现场规则是「绝对峰值 ≤48.5% + 相对片前增量预算」。建议 M3/用户确认 X1 消费者批按
  后者执行（绝对 ≤48.5%，首批增量 ≤200k——**2026-12-17 修订为行数模型上界 ×1.2**），并在 RFC 受理时回写合同。

## 六、待决事项

1. **M3 侧消费者边界与 RFC-M4-02 受理是开工前置**：没有它，M4 侧不存在非真空的 T0 切片。
2. **T0c 的 18 个回退函数**属于 M3 F3-a 余下形状（聚合体 ABI/局部、MULLIT 等）；是否允许 X1 先以
   T0b（27 文件/124 函数）作阶段报表、但明确「T0 未收口」，需 M3/用户裁决；不得把 T0b 写成 T0 全绿。
3. `hir_verify` 未实现（返回 `-1`）：X1 可以做逐字节恒等，但不得对外声称「类型关口覆盖」；
   类型关口归 M3-10 F4。
4. 命名说明：任务口头提到「RFC-X1-01」，仓库 `docs/rfc/README.md` 的命名规则是
   `RFC-<来源线>-<两位序号>`（M4 线用 M4 编号），故本轮新建 **RFC-M4-02**。
5. 本轮无代码改动；代码实现待 RFC 受理后与 M3 消费者同批（生产者 M4 + 消费者 M3）。
