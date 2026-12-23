# RFC-M4-07：VLA 与枚举常量数组维度的 HIR 边界

状态：**草案（未受理；2026-12-23 用户裁决：方案 B 否决；方案 A 暂缓至 RFC-M4-06 Phase 2 裁决后；当前维持 13 边界）** ｜ 提交：2026-12-23 ｜ 来源线：M4/W2.2-S28 ｜ 相关：S28-0 盘点、
`docs/arch/s28-enum-vla-recon.md`、`docs/hard-gates.md` G-DIFFID、`cc/hir.h` H_S_ALLOCA

## 一、输入特征

`cpp/c/cpp_ir.h:22`：`enum { IR_MAXARGS = 64 };`；`cpp_ir_expr.c:1152` 与 `cpp_ir_stmt.c:333/
367/729/1232/1769/1812` 的 6 个函数（`ir_call`、`ir_ctor_after_new`、`ir_hoist_one`、`ir_stmt1`、
`ir_emit_thunks`、`ir_emit_ctors`）使用 `int args[IR_MAXARGS]`（或 `bargs/margs`）。共 6 个函数、
13 个引用点，当前全部 HIR 回退（全表 2412 中回退 13：`_Complex` 7 + enum-VLA 6）。

最小例：
```c
enum { N = 64 };
int f(void){ int a[N]; a[0] = 1; return a[0]; }
```

## 二、现有契约为什么表达不了

- 不是“缺节点”本身：`cc/hir.h:187` 已声明 `H_S_ALLOCA`（“变长数组：按 a 个 tryte 抬高 sp，
  结果槽号在 u.slot；退出统一经 s0 恢复”），但枚举仅有注释；C 前端 `cc/cc.c` 无
  `H_S_ALLOCA` 的 lowering/发射；`hr_tree_struct_bad` 只认树内 12 种语句；`hir_verify`
  对 `H_S_ALLOCA` 无专门校验规则。
- 解析期 `is_vla_decl_ahead`（`cc/cc.c:4977`）把 `[...]` 内任何 `TK_ID` 视为运行期维度；枚举
  常量 `IR_MAXARGS` 在 `parse_primary` 虽折叠为 `N_NUM=64`，但 `parse_vla_decl` 仍把
  `v->is_vla=1`、`dvla_dims` 设为 AST 表达式，`v->adt=type_array(...,-1,1)`。
- 旧路径（`gen_vla_decl` `cc/cc.c:12753`、`gen_stmt N_BLOCK` `:12836`、帧预留 `:17385`）按运行期
  VLA 生成栈抬升/基址/`__vla_mark` 压弹；HIR 准入在 `hir_decl_stmt_ok:14173`、`hr_lower:16862`
  等统一拒 VLA。即 **同一 AST 被解析成 VLA，旧路径有实现、HIR 路径没有**。

## 三、建议的变更（需裁决，非本草案实施）

**选项 A（parser 常量维度修复 + 基线迁移）**：让 `is_vla_decl_ahead`/`parse_decl_simple_adt`
把枚举常量（或任意整数常量表达式）维度识别为定长数组。影响：6 函数模式 0 输出由运行期 VLA
变为定长槽/不同帧布局，`cpp/c/cpp_ir_expr.c`/`cpp_ir_stmt.c` 目标文件与冻结基线
`tools/diffid.py BASE_COMMIT=92937f5` 不同；必须先走 diffid 基线前移协议（独立迁移笔、登记
变更输入与差异面、两层回归），非 S28 低风险片可吞。**裁决：暂缓至 RFC-M4-06 Phase 2 裁决后**
（若决定退役 legacy，现在迁冻结基线是重复劳作）。
**选项 B（VLA HIR 专项，复用 H_S_ALLOCA）**：保留 parser/旧路径不变，在 C 前端实现 VLA 的
HIR lowering/发射与块 mark 生命周期（`H_S_ALLOCA` 补 `hr_tree_struct_bad`、发射、槽表/T11 语义），
使双轨字节保持相同。工作量与堆/L3 风险显著大于当前 0.56 点堆余量，应另立专项与 RFC 评审。
**裁决：否决（2026-12-23）**——当前堆 32.44%，距 33% 仅 0.56 点，小于单次 `add_label`
倍增 294,912 tryte，补 VLA-HIR 有直接击穿 33% 风险。
**选项 C（仅 HIR 固定化、不改旧路径）**：不可行——模式 0/IR 两轨字节必不同，违反
G-HIR-DUALTRACK 与 `tests/hir_general_c.py` 双轨恒等。

## 四、对 C 侧影响的判据核对

| 判据 | 结论（当前未实施） | 证据 |
|---|---|---|
| 1 C 侧产物不变 | A：**不成立**（6 函数旧路径产物变）；B：待设计 | `gen_vla_decl` 与定长数组发射路径不同 |
| 2 堆不越线 | **已实测临界**：S26 heap 16,305,714/50,266,112=32.44%（复核 16,306,327；同属 32.44%），距 33% 仅 281,490–282,103 tryte（0.56 点）< 单次 `add_label` 294,912 tryte；方案 B 有击穿 33% 风险 | `tmp/w24/s26_heap.log`、账本 S26 |
| 3 合自举子集 | 未测（A 无新 C 依赖；B 发射需遵守 BOOT 子集） | — |
| 4 有生产者也有消费者 | 6 函数生产者均在 `cpp/c`；消费者为 `cc/cc.c` HIR 路径 | 本页 §一/二 |
| 5 不新增第二套语义 | 需确认（B 仅镜像既有 legacy VLA 语义；A 改变现有语义口径） | — |
| 6 带回归护栏 | 待建（A 需 diffid 迁移证据+6 函数红锁；B 需 VLA Emitter/字节锁） | — |

## 五、替代路径

- 保持现状（13 残余回退 = `_Complex` 7 + enum-VLA 6）并诚实登记，不在 S28 声称完成；
  这是不触红线的唯一已证路径。
- 若未来先做 **A**：先以旧基线 `92937f5` 对候选量出 6 函数差异面，记录 diffid 迁移步骤再前移；
  若未来做 **B**：先立 VLA-HIR 专项，绑定堆/L3 硬闸门（heap 空间已仅 0.56 点）。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 2026-12-23 | 草案提交，未受理；S28 停在只读盘点，不改码 | 选项 A 触 diffid 冻结基线；选项 B 超低风险/需专项；用户红线优先 | 本笔（`docs/arch/s28-enum-vla-recon.md`） |
| 2026-12-23 | **方案 B 否决；方案 A 暂缓至 RFC-M4-06 Phase 2 之后；维持 13 边界**（`_Complex` 7 + enum-VLA 6） | 堆 32.44% 已临界（余 0.56 点 < `add_label` 294,912 tryte），方案 B 会击穿 33%；方案 A 改冻结基线，若 Phase 2 决定退役 legacy 则重复劳作；当前维持诚实边界，不宣称 100% | 文档提交（`docs/arch/w22-remaining-reorder.md` §15、本 RFC） |
