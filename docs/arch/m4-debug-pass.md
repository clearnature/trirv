# N-M4-7：调试信息与优化 Pass 的交互（W3.8 收官）

状态：**完成（W3.8）**。本页回答 `docs/arch/m4-skeleton.md` 图 4 的第 5 条边界：
`debugger/` 与产物的关系、产物是否带调试信息、优化 Pass 与调试的约定。
机检锁：[`tests/debug_info_boundary_lock.py`](../../tests/debug_info_boundary_lock.py)。
口径：语料内已测。

## 1. 现状（读码 + 实测）

| 事实 | 证据 / 位置 | 结论 |
|---|---|---|
| 产物容器 TRV1/TRV2 只有指令流（TRV2 为 tryte 流 + 偏移表）与数据段表；**没有调试信息段 / 行号表 / 符号表段** | `tools/trv2_cmp.py` 的 `load()`；`debugger/dbg.py` 的 `read_trv()`；`cc/cc.c` 的 `write_trv2`；`tests/debug_info_boundary_lock.py` 的 `trv_layout_ok` 检查精确到 EOF | 调试器不需要也不读取产物内 debug 段；产物不携带源码位置表 |
| `debugger/dbg.py` 直接加载最终 `.trv`（TRV1/TRV2），以 `isa`/`vm` 提供断点、单步、寄存器/内存查看、反汇编 | `debugger/dbg.py` `TriRVDebugger`；`debugger/test_dbg.py` 18/0；`debug_info_boundary_lock.py` 用真实编译器产物跑 `d` 与 `c` | 调试对象 = **最终产物**（含所有已启用 Pass 的结果） |
| `TRV_DUMP_ASM` / `TRV_DUMP_LOC` / `TRV_DUMP_CC` 只 `fprintf(stderr, ...)`；`TRV_MAP` 是独立 sidecar 映射文件（不进产物字节） | `cc/cc.c` 的对应 `getenv` 分支（`TRV_DUMP_*` 处）；`tests/debug_info_boundary_lock.py` 开/关 `TRV_DUMP_ASM`+`TRV_DUMP_LOC` 比对产物逐字节相同、stderr 确有额外内容 | 转储开关是编译期诊断通道，不是产物调试段 |
| 默认优化 Pass 链为空；`TRV_PEEP` 目孔原型默认关闭（历史研究开关，不承诺可调试性）；`rec_concat_blocks` 后已有 `hir_pass_gate` 前/后独立校验（`HIRV_DG_PASS_PRE/POST`） | `docs/arch/m3-optimization-pass.md`；`tests/hir_pass_gate_lock.py` 7/0（`--red` 8/0）；`cc/cc.c` `hir_pass_gate`/`hir_pass_chain` | 当前默认无 Pass 改变记录流；无 Pass 产物逐字节不变 |

## 2. 约定（N-M4-7）

1. **调试器只从最终产物读事实**：断点/单步/寄存器/内存/反汇编以 TRV1/TRV2 中实际存在的
   指令与数据为准；不依赖、不假定产物内有调试信息。调试器不因编译开关（`TRV_DUMP_*`、
   `TRV_MAP`、`TRV_VERIFY`）而改变读取对象。
2. **转储开关是 side-channel**：`TRV_DUMP_ASM`、`TRV_DUMP_LOC`、`TRV_DUMP_CC` 只写 stderr；
   `TRV_MAP` 只写独立 sidecar 文件。任何 `TRV_DUMP_*`/`TRV_MAP` 不得改变 `.trv`/`.trvo`
   字节；未来新增调试转储同样遵守。当前由 `debug_info_boundary_lock.py` 机检（TRV_DUMP_ASM +
   TRV_DUMP_LOC 产物逐字节相同、stderr 增量存在）。
3. **优化 Pass 的边界**：Pass 在 `rec_concat_blocks` 后的记录流上工作，前/后必须各过
   `hir_verify_stage(NULL, HIR_S2_CONCAT, HIRV_DG_PASS_PRE/POST)`；空链保持不变。Pass 改变的是
   **最终产物**，因此调试器看到的是 Pass 后指令，这是已知语义，不需要/不应该伪造 Pass 前的
   行号或调试段。
4. **未来若加行号/符号调试信息**：必须是可选独立 sidecar（类似 `TRV_MAP` 的独立文件）或
   版本化的显式可选容器字段（先走 RFC/ABI 变更流程），不得默认进入 TRV1/TRV2；每个 Pass 必须
   保持 sidecar 与最终记录流的对应关系，或在 Pass 后显式重建/失效标注，绝不能静默留旧行号。
5. **当前不宣称**：不在产物内提供 source-level stepping/变量类型表；不宣称 `TRV_PEEP`
   原型可安全用于生产（它默认关闭且未转正）；不把 `TRV_DUMP_*` 输出当作稳定接口。

## 3. 检测与对应

- **不变量**：`docs/INVARIANTS.md` **N-M4-7**（陈述 / 违反检测 / 状态）。
- **机检**：`tests/debug_info_boundary_lock.py`：
  ① TRV1/TRV2 结构精确到 EOF（追加调试字节/尾部段必报）；
  ② 默认 vs `TRV_DUMP_ASM=1 TRV_DUMP_LOC=1` 产物逐字节相同、转储确有额外 stderr；
  ③ `debugger/dbg.py` 从真实编译器产物启动、反汇编并执行到 exit=7（与 VM 同值）；
  ④ `--red` 注入追加调试段、字节漂移、无转储输出三类假象，必须先真生效再被判据报出。
- **相关既有锁**：`tests/hir_pass_gate_lock.py`（Pass 前/后校验、假 Pass 必红）、
  `debugger/test_dbg.py`（调试器 MVP 18 项）、`tests/cc_hir_verify_lock.py`（`TRV_PEEP` 路径）。
- **M4-pending 销项**：图 4「调试信息与优化 Pass 的交互（N-M4-7）」= 本页 +
  `tests/debug_info_boundary_lock.py`。
