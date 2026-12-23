# S28-0 只读盘点：enum-VLA 6（`const` 枚举维数组的 VLA 误判）（2026-12-23）

状态：**S28-0 只读盘点完成并停在停点**（不改 `cc/cc.c`；按用户红线“低风险且 diffid 0 才做，否则停/
草案 RFC”）。**2026-12-23 用户裁决：方案 B 否决；方案 A 暂缓至 RFC-M4-06 Phase 2 裁决后；当前维持
13 边界**。**2026-12-24 归属澄清：S28 根因是 `parser × sema` 符号表视图不一致（不是纯词法/预处理/诊断层），
归 W5.3（合并 sema/parser）或 Phase 2 解除 diffid 冻结后单笔，不塞进 W5.2。**基线 HEAD `21c6da4`（S26-5 门禁镜像修正；`cc/cc.c` 与 S26-4 同为 22,435 行 /
sha16 `da11ffff46764cdb`）。

## 一、6 个目标与基线读数

| 文件 | 函数 | 源码数组声明 |
|---|---|---|
| `cpp/c/cpp_ir_expr.c:1152` | `ir_call` | `int args[IR_MAXARGS];` |
| `cpp/c/cpp_ir_stmt.c:333` | `ir_ctor_after_new` | `int args[IR_MAXARGS];` |
| `cpp/c/cpp_ir_stmt.c:367` | `ir_hoist_one` | `int args[IR_MAXARGS];` |
| `cpp/c/cpp_ir_stmt.c:729` | `ir_stmt1` | `int args[IR_MAXARGS];` |
| `cpp/c/cpp_ir_stmt.c:1232` | `ir_emit_thunks` | `int args[IR_MAXARGS];` |
| `cpp/c/cpp_ir_stmt.c:1769/1812` | `ir_emit_ctors` | `int bargs/margs[IR_MAXARGS];` |

`IR_MAXARGS` 是 `cpp/c/cpp_ir.h:22` 的枚举常量 `= 64`（非运行期变量）；`cpp/c` 共 47 个 `.c`
（diffid 输入之一层）。基线全表 `tmp/w24/s26_survey_after.json`：**2,412 函数 / IR 2,399 /
回退 13**；6 函数 `ir=0`、`hb=11111`，事件含 `hir_decl_stmt_ok#2`（`v->is_vla` 拒）及随后的
`hir_expr_tree#39`/`hir_call_fast_ok#15` 等从属事件；具体见 `w22-remaining-reorder.md` §13。

## 二、根因（parser → 旧路径 → HIR 拒绝，三层）

1. **解析期误判**：`cc/cc.c:4977 is_vla_decl_ahead` 扫 `[...]` 内 token；`:5008` 行把任意
   `TK_ID`（含枚举常量名 `IR_MAXARGS`）、`sizeof` 标成运行期维度（`runtime=1`）；`parse_stmt_r`
   `:5223` 因此走 `parse_vla_decl`（`:5021`）。该函数用 `parse_expr` 解析维度（枚举名在
   `parse_primary` 内已成 `N_NUM=64`），但仍强制 `v->is_vla=1`、`dvla_dims` 与
   `type_array(...,-1,1)`；即 **AST 实际有常量维度，却按 VLA 标记**。
2. **旧路径 VLA 代码生成**：`collect_decls`（`:13168`）置 `v->is_vla=1; v->spilled=1`，并为
   每个作用域建 `__vla_mark` 槽；`gen_stmt N_DECL`（`:12914`）调 `gen_vla_decl`（`:12753-12785`）
   发运行期栈抬高/基址计算/对齐指令；块进退 `gen_stmt N_BLOCK`（`:12836-12849`）压/弹
   `__vla_mark`；帧内为 VLA 预留 `18+9*(nd+1)` 槽（`:17385`）。
3. **HIR 一律拒绝**：`hir_decl_stmt_ok` `:14173` 拒绝 `v->is_vla`；`hir_expr_tree` 的局部数组/
   取址/赋值路径（`:13712/:13795/:13850` 等）拒绝 VLA；`hr_lower` `:16862` 拒绝 VLA 局部；
   `H_S_ALLOCA` 在 `cc/hir.h:187` 仅有枚举/注释（“按 a 个 tryte 抬高 sp，结果槽号在 u.slot；
   退出统一经 s0 恢复”），`cc/cc.c` 无 C 前端 lowering/发射，`hr_tree_struct_bad` 也不接受它。

## 三、两条候选路线与红线判定

- **A. 修 parser：枚举常量维度按定长数组**（`is_vla_decl_ahead` 用编译期常量评估/枚举表识别）：
  会改变 6 个函数在 **模式 0 旧路径**的代码生成（动态 VLA 序列 → 定长槽/不同帧布局），而
  `cpp/c/cpp_ir_expr.c`/`cpp_ir_stmt.c` 是 diffid 输入（47 个 `cpp/c/*.c` 全列）；候选与冻结
  基线 `92937f5` 的目标文件必然不同 → **diffid 差异 ≠0**，触用户硬红线；且不是仅靠
  `cc/hir.c` 放宽能补的（用户红线禁止放宽 `cc/hir.c`；新 HIR 节点触发 RFC-M4-07）。
- **B. HIR 侧镜像 VLA（不改 parser/旧路径，保持双轨字节身份）**：可用既有 `H_S_ALLOCA`
  方向，但需在 C 前端补：`hir_decl_stmt_ok`/`hir_expr_tree` 的 VLA 准入、`hr_lower` 对
  `N_DECL is_vla` 发分配序列/基址槽/维度求值、`N_BLOCK` 的 `__vla_mark` 压弹、
  `H_LOCAL/H_FRAME` 的 VLA 基址读取与 T11 校验、`H_S_ALLOCA` 在 `hr_tree_struct_bad` 与
  T1–T12/装载器中的语义。体量/风险超出本片“低风险 diffid 0”口径（且条件维度虽为常量，
  旧路径仍是运行期 VLA 形态，不能简单固定槽）。
- **结论**：按用户自治红线，**S28 不改 `cc/cc.c`、不跑全量**；13 个残余回退维持
  `_Complex` 7 + enum-VLA 6 的诚实边界，不出“完成”声明。详细契约取舍与后续建议见
  [`docs/rfc/RFC-M4-07-VLA与枚举常量数组边界.md`](../rfc/RFC-M4-07-VLA与枚举常量数组边界.md)。

## 四、停点与后续

- **停点**：S28 停在此（未进入 S28-1/2/3）。2026-12-23 用户裁决落定：
  - **方案 B（补 VLA-HIR `H_S_ALLOCA`）否决**：当前堆 32.44%，距 33% 仅 0.56 点（约 28.1–28.2 万
    tryte，小于单次 `add_label` 倍增 294,912 tryte = 0.59 点），补 VLA-HIR 有直接击穿 33% 的
    风险，且投入产出比倒挂（W4.1b 后堆为 14,984,109 = 29.81%，裁决仍维持：13 边界不变）；
  - **方案 A（parser 常量维度修复 + diffid 基线迁移）暂缓**：留待 RFC-M4-06 Phase 2 裁决之后
    （若决定退役 legacy，现在迁一次冻结基线是重复劳作）；
  - **当前维持 13 边界**（`_Complex` 7 + enum-VLA 6），不宣称 100%。
- `S26-5` 隔离全量（295 套，源 `21c6da4`，869.5 s）PASS；S28 未动码，无新增门禁。最终残余
  13 = `_Complex` 7 + enum-VLA 6，待产品裁决 RFC-M4-07 选项 A/B。

- **2026-12-24 归属**：`parser` 按 `TK_ID` 判 VLA 与 `sema` 枚举常量表（`IR_MAXARGS=64`）视图不一致 →
  归 **W5.3（合并 sema/parser）或 Phase 2 解除 `diffid` 冻结后单笔**；**不归 W5.2 纯词法/预处理/诊断**。
