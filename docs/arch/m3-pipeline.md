# M3 流水线总图（Parse → Lower → HIR → Emit → Free）

状态：2026-12-10 建，行号取自 `6df1b58` 的 `cc/trirv_cc.c`（源码指纹 `ac935f5d8b0c44bd`，12,922 行）。
**HIR 一段现在是「记录缓冲 + 待建的校验关口」**，不是独立多轮 IR Pass 的重型架构；校验器（M3-3c）落地前，
这一段只做规范化与校验，不做变换。硬门禁：[`G-M3-1`](../hard-gates.md)、[`G-M3-2`](../hard-gates.md)。

## 图上有一处与标题的顺序不同

标题按「Parse → Lower → HIR → Emit → Free」叫。实际代码里 **Free 是函数级的，不在 Emit 之后**：M3-04 起每个函数
下降完就释放它的 AST（`lower_function_now`，11701–11708 行），全部函数都下降完才进整程序的 Emit。
所以图分两层：上面是每个函数转一圈的环，下面是整程序一次的尾段。

```text
 源文件 (.c)
     │
     ▼
 parse_program ──► 每个外部声明 ──► 函数定义？──否──► 全局 / 原型（等尾段）
                                       │是
                                       ▼
 ┌ ① Parse（函数级）─────────────── L6809–7013 ────────────────────────────────────┐
 │ 形参表（ptypes / params / padts，同步翻倍）→ parse_block → hoist_static_walk     │
 │ → strings_collect → defer_scan；节点带语义类型 Type*（trirv_type.c 驻留）          │
 └──────────────────────────────────────┬──────────────────────────────────────────┘
                                        ▼  能立即下降的函数：lower_function_now（L7035）
 ┌ ② Lower（函数级）lower_function_now ─ L11662 ───────────────────────────────────┐
 │ rec_block_begin（11665）→ emit_label → gen_func（11671；gen_stmt / eval / eval_r）│
 │   发射点 ─► 记录（typed，96.4%）      emitf ─► 文本行 ─► 记录（0.4%）              │
 │   详细分叉见 m3-record-buffer.md                                                    │
 │ → goto_check（11675）→ 未定义引用预扫 → …                                           │
 └──────────────────────────────────────┬──────────────────────────────────────────┘
                                        ▼
 ┌ ⑤ Free（函数级，M3-04 流式）── L11701–11713 ────────────────────────────────────┐
 │ ast_release(fbody) → ast_release_flush → 函数负载 Arena 整体回收                   │
 │ （AST 先死、记录后死；RAW 解耦）                                                     │
 └──────────────────────────────────────┬──────────────────────────────────────────┘
                                        ▼
 ┌ 封块 rec_block_end_keep(fnsidx)（11709）──► FBLOCKS[fnsidx] ─────────────────────┐
 │ 侧表随下降结束清尾：vmt_drop_fn、volp_drop_fn（11712–11713）                        │
 └──────────────────────────────────────┬──────────────────────────────────────────┘
                                        ▼
 ┌ ③ HIR 校验关口【待建，M3-3c】插在封块之后、清尾之前或之后皆可，只读记录 ───────────┐
 │ hir_verify_function(RecBlock*, TypeCtx*, DiagSink*)                              │
 │   层 1（记录级）：每条记录有 kind、kind 合法、字段自洽                              │
 │   层 2（函数级）：标签定义唯一、引用可解析；帧槽下标在帧内                          │
 │   TRI_CLOSED 放行 / TRI_REJECT 诊断并拒绝 / TRI_PARTIAL 待定不阻断                  │
 └──────────────────────────────────────┬──────────────────────────────────────────┘
                                        ▼  该函数的记录块
            …… 下一个函数回到 ①（需要延迟下降的函数在 parse_program 之后补降：L12718，同一条路）……

 全部函数下降完（main）：
 ┌ 尾段（整程序一次）── L12733–12882 ───────────────────────────────────────────────┐
 │ 全局初值 AST 释放（12733–12735）→ _start 合成块（12737–12752）                      │
 │ → relabel_fns_order（12753）→ rec_block_append_fblocks（12754）                     │
 │ → drop_jump_to_next（12755）                                                         │
 │ → TRVO 导入的汇编体：out_emit_line → rec_from_line（12763–12765）                   │
 │ → rec_concat_blocks：块按序拼成扁平 RECF（12766）                                    │
 │ → 【待建】优化 Pass 插入点，前后各一道校验 —— 见 m3-optimization-pass.md            │
 │   （现有：TRV_PEEP 才开的窥孔原型 peephole，12778，默认关闭）                         │
 │ → rec_finalize（12779）                                                             │
 └──────────────────────────────────────┬──────────────────────────────────────────┘
                                        ▼
 ┌ ④ Emit ── L12787–12882 ─────────────────────────────────────────────────────────┐
 │ 定输出格式 → assemble_all（12798；指令记录按字段编码）→ reloc_resolve（12799）       │
 │ → cg_out_release（12800）→ write_trv2（12882）或 TRVO 导出（12856–12869，不汇编）    │
 └──────────────────────────────────────────────────────────────────────────────────┘
                                        ▼  .trv / .trvo
```

## 三对应：段 ↔ 代码 ↔ 不变量 ↔ 检测

行号是 `6df1b58`。`H-n` 是 [`INVARIANTS.md`](../INVARIANTS.md) §三「M3 剩余」的编号。

| 段 | 代码位置 | 不变量 | 违反检测 | 形态矩阵 |
|---|---|---|---|---|
| ① Parse | `parse_program`、形参表 6809–6956、`hoist_static_walk` 后 7016–7018；初始化列表见 `parse_initval_r` / `parse_init_item` | H-2 定长表引用 ≤ 容量；H-7 叶子字段视图 | H-2：`trirv_cc_param_count.py`；ALND 与 TRVO 导入形参表**待补检测**。H-7：`aggregate-init-engine.md` 的表 | `tests/matrix/declarator.c`、`type_qualifier.c`、`boundary.c`、`aggregate_init.c` |
| ② Lower | `lower_function_now`、`gen_func`、`gen_stmt`、`eval_r`；`emit_*` / `emitf` → `rec_from_line` | H-1 typed 记录字段自洽；H-4 rec_text 只生成不解析 | H-1：**待补检测**（校验器层 1；现在只有间接的差分恒等 + L3）。H-4：`asm_line` 在编码段 0 次（M3.5 预检探针） | 差分恒等、L3 |
| ③ HIR 关口【待建】 | 插入点 `lower_function_now` 11709 之后 | H-5 HIR 不变量；H-3 标签；HIR 校验器接口 | **待补检测**（M3-3c）；H-3 现由 `trirv_cc_trvo_link.py` I 组间接守着 | 待建（校验器的能红自证） |
| 尾段拼接 | `rec_block_append_fblocks`、`drop_jump_to_next`、`rec_concat_blocks`、`rec_finalize` | H-6 Pass 前后合法 + 产物不变 | 差分恒等 44 例 + L3 固定点（`drop_jump_to_next` 恒开，产物已冻结在基线里） | 差分恒等的输入集 |
| ④ Emit | `assemble_all`、`rec_encode`、`reloc_resolve`、`write_trv2` | 写侧规范断言（蓝图 §2.1 L4 → 产物） | TRV2 规范审计、`trirv_cc_bin_binding` | —— |
| ⑤ Free | `ast_release*`、`arena_destroy`、`volp_drop_fn` | H-2（侧表清尾）；`INVARIANTS.md` I-8 所有权 | 堆探针、L3 固定点、ASan 版编译器 | —— |

## 开 M3-3c 之前要先定的一件事

记录里**没有类型字段**：一条记录只有 kind、atom id / 立即数、寄存器号（见 `m3-record-buffer.md` 的字段表）。
层 1 原文里的「类型匹配、操作数合法性」若指语义类型，校验器光看 `RecBlock` + `TypeCtx` 拿不到「这条指令的操作数
应该是什么类型」——类型现在留在 AST 节点上，而 AST 在关口之前已经释放（⑤ 在 ③ 之前）。
三条路，接口定稿时选一条并写进 `INVARIANTS.md`：

- 甲：层 1 只做结构校验（kind 合法、字段自洽、寄存器号与立即数在范围内），类型匹配交给后续层，需要另建侧表；
- 乙：关口挪到 Free 之前（② 与 ⑤ 之间），校验器多收一个 AST 根；
- 丙：发射时把语义类型记进侧表，按记录序号对齐，校验器读侧表。

按「HIR 标为校验 / 规范化契约关口，不写成重型架构」的裁决，**推荐甲**：先做不依赖 AST 的结构校验，层 1 的类型部分
等侧表有了再加。这一条待用户裁决，不在本页自作主张。
