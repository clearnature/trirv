# 记录缓冲与 typed API 数据流

状态：2026-12-10 建，行号取自 `6df1b58` 的 `cc/cc.c`。对应不变量：H-1（typed 记录字段自洽）、H-4（rec_text 只生成不解析）、
H-5（HIR 不变量），见 [`INVARIANTS.md`](../INVARIANTS.md) §三。比例数字取自 M3.5 预检探针（蓝图 §4.2 闸门 2，
2026-12-10，源码 `f4bcfe7`：自举输入 174,885 条记录）；批 1 没动发射路径，但没有重测，**不是 `6df1b58` 的实测值**。

## 一条记录长什么样

一个 `long long`（guest 9 tryte），三进制位域自低往高排（打包只用 `*` / `%`，自举子集不用位运算）：

| trit | 字段 | 含义 |
|---|---|---|
| 0..4 | kind | 0 EMPTY、1 LABEL、2 RAW、3 RAW_SYM、4 SYM、5 DELETED、8 + 指令表下标 = 指令 |
| 5..19 | A | atom id（标签 / 符号名）、立即数 + `REC_BIAS`、RAW 原文 id |
| 20..29 | B | b0（低 5 trit）、b1（高 5 trit）：寄存器号 |
| 30..36 | C | c0（5 trit）+ f0 / f1 |

打包 `rec_pack`（7408），解包 `rec_kind` / `rec_a` / `rec_b` / `rec_c`（7414–7422）。立即数范围 ±797161（3^13 的中点），
超出范围 A 字段放不下——发射点遇到就回退文本路。

## 数据流

```text
 发射点（gen_stmt / eval / eval_r / gen_glob_data / _start 合成块 …）
   │
   ├─ typed 发射（B2b-1）                                   自举输入占 96.4%
   │    emit_rr / emit_rr1 / emit_ri / emit_ri_sym / emit_ldst / emit_branch / emit_jal / emit_label / emit_lui / emit0
   │    （7830–7931）：按指令表核形态、核寄存器号与立即数范围 → rec_pack → rec_push
   │    形态不符 ──回退──► 拼成规整文本 ──► rec_from_line（同下）
   │
   └─ [历史] emitf(fmt, …)（7818，W2.4-③c 已退役）          原自举输入占 0.4%
        vsnprintf 成文本 ──► rec_from_line（7791）
          ├─ 空行 ─────────────────────────────► EMPTY
          ├─ 以空白开头 ───────────────────────► RAW（原文进 RAW_TXT 池）
          ├─ `名字:` 且无空白 ─────────────────► LABEL（名字进 atom 表）
          ├─ rec_try（7697）按指令表切字段 ──► rec_pack ──► rec_text 还原 ──► 与原文逐字节相同才收
          └─ 其余 ─────────────────────────────► RAW            自举输入 RAW 回退 0 次

 TRVO 导入的汇编体（LINK.TVO_OUT）── out_emit_line（7939）──► rec_from_line      （main，12763–12765）
      ▼
 记录流：slab 增长（每块 2187 条）；rec_push（7487）；上限默认 4,000,000 条（TRV_REC_MAX），超限 exit(125)
      ▼
 每个函数封成一块：rec_block_begin（7514）→ … → rec_block_end_keep(fnsidx)（7532）→ FBLOCKS[fnsidx]
      ▼
 整程序：_start 块 + rec_block_append_fblocks（7551）→ rec_concat_blocks（7567）→ 扁平 RECF slab 视图（CG.RECF_SLABS；P2 起，访问入口 rec_getv / rec_setv）
      ▼
 ┌ 消费端 ───────────────────────────────────────────────────────────────────────────────┐
 │ assemble_all（11969）：三阶段——计数轮定点（标签 + &符号行展开）→ 最终编码轮（未定义标签硬错误）│
 │   指令记录（kind ≥ 8）  ──► rec_encode（11914）：按字段 encR / encI / encS / encU / TC 压缩     │
 │   LABEL 记录           ──► add_label（atom 名）                                            │
 │   RAW / RAW_SYM / SYM  ──► rec_text ──► 文本：标签行 / &符号展开 / asm_line（11081）          │
 │ TRVO 导出（12856–12869）：rec_text ──► tvo_export_line ──► `LINE …`（不汇编）                 │
 │ 诊断原文：rec_encode 每条都做一次 rec_text 写进 ASM.CURASM（11921；自编译 1,944,220 次）        │
 │ TRV_DUMP_ASM / 第 3 个位置参数：rec_text 逐条写文本                                         │
 │ 窥孔原型 peephole（11782，TRV_PEEP 才开）：rec_text 还原成文本行再处理（默认关闭）             │
 └────────────────────────────────────────────────────────────────────────────────────────┘
```

96.4% + 0.4% 之外的约 3.2% 是标签等非指令记录，预检探针没有单列。

## 三对应

| 环节 | 代码位置 | 不变量 | 违反检测 |
|---|---|---|---|
| typed 发射 → `rec_pack` | `emit_*`（7830–7931）、`rec_pack`（7408） | H-1 typed 记录字段自洽 | **待补检测**：校验器层 1 逐条核 kind ∈ 指令表、寄存器号 < 32、立即数在偏置范围内、atom id < NATOM、RAW id < NRAW。现在只有发射点自己核范围 + 间接的差分恒等 / L3 |
| `rec_from_line`（原 `emitf` 文本路已于 W2.4-③c 退役，10 处 JALR/LIT 改 typed+NA） | 7791–7825 | H-1（往返校验保证字段与原文一致） | 自带的往返校验（不一致落 RAW）；`tests/emitf_text_lock.py` 5/0 锁零新增文本发射 |
| 记录数上限 | `rec_push`（7487–7506） | G-1 定长 / 上限表纪律（硬报错） | 无机检（`TRV_REC_MAX` 可压到很小来手测） |
| 封块与拼接 | 7514–7596 | 块内顺序 = 发射顺序；拼接后扁平视图与逐块拼接等价 | L3 固定点、差分恒等 |
| `rec_encode` | 11914–11967 | H-1；写侧规范断言（蓝图 §2.1 L4 → 产物） | TRV2 规范审计、`cc_bin_binding` |
| `rec_text` | 7606 | **H-4 只生成不解析**：文本 → 记录的唯一入口是 `rec_from_line`（7791），它只吃 `emitf` 的文本、typed 发射的回退文本和 TRVO 导入体；**校验器不得把记录还原成文本再解析** | 待补检测（M3-3c：校验器源码里出现 `rec_text` 调用即违规，可进锁） |

## 现状里的两处尾巴（M3.5 预检已登记，未处理）

- `rec_encode` 为了诊断原文每条记录都生成一次文本（`rec_text` 每条记录 11.1 次），是编码段的纯开销。
- 窥孔原型把全部记录物化成文本再处理，只在 `TRV_PEEP` 下运行，正确性未达交付标准；优化 Pass 的正规插入点见
  `m3-optimization-pass.md`。
